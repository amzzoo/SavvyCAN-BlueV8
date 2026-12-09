#ifndef AFMSIMPANEL_H
#define AFMSIMPANEL_H

#include "afm/afmlogic.h"
#include "afm/afmrunsettings.h"
#include "afm/afmsimworker.h"

#include "connections/canconnection.h"

#include <QDateTime>
#include <QGroupBox>
#include <QJsonObject>
#include <QPointer>
#include <QTimer>
#include <functional>
#include <memory>
#include <optional>

class AfmDiagBridge;
class PcanSendSink;
class QCheckBox;
class QComboBox;
class QLabel;
class QPushButton;
class QThread;

// The AFM simulation module inside the capture tool (issue #4): Update AFM Logic,
// Start Sending, Stop Sending.
//
// A run has one input, chosen explicitly (inputBox) and never mixed:
// - Live: only frames received during this run. With a PCAN capture backend present (only
//   one is allowed), Start opens a Trace-off session. The reader hands frames straight
//   to the simulation, independent of
//   the display queue; Stop releases it and the run counts as ended only once the release
//   is confirmed. The run stops if that session fails or ends.
// - Replay: the loaded frame list as it is at Start, on its own timestamps.
//
// Simulation and capture exclude each other. A run starts only when every capture is
// confirmed ended and its device released. Capture waits until that run has ended.
// The hardware default is Shadow. Virtualcan and explicitly armed PCAN bench modes
// consume a bounded output queue. Records summarize each run without storing frames.
//
// Active vehicle diagnostics by the logic (maintainer 2026-12-08): with a PCAN send session
// running (Start with Send frames checked, issue #4 7534909702: startOnSendSession), the run is on
// that session (SendSession mode): its input is the frames the session receives, and every
// sim.output goes to the session like a Frame Sender frame. The session's own rules decide
// what is sent (an authorized vehicle session: read-only diagnostic requests only, its rate
// limit, UNKNOWN closes it and nothing is resent). Its Stop, fault or UNKNOWN ends the run;
// the run's Stop leaves the session open.
class AfmSimPanel : public QGroupBox
{
    Q_OBJECT
public:
    enum class Mode { BenchOffline, BenchVirtual, Shadow, BenchPcanActive, SendSession };
    using Fetch = std::function<void(std::function<void(const QByteArray &data, const QString &error)>)>;

    struct Config
    {
        QString dataDirectory;  // sessions.jsonl (logic is never stored here, 7523944624)
        QList<AfmTrustedKey> keys;
        Fetch fetch;            // downloads the logic package
        // Issue #4 7523944624: the verified logic, kept in memory for this process. Shared so a
        // panel built again in the same process reuses it; null: a store of this panel's own.
        std::shared_ptr<AfmLogicStore> store;
        bool updateOnStart = false; // download once when the program starts (defaultConfig: on)
        std::function<QVector<CommFrame>()> offlineFrames; // the loaded frame list, replayed at Start
        // The call limit, thread-end wait and input/output queues of a run (AfmRunSettings; its
        // download limits are the fetch's). Issue #4 7526447639: with loadRun set (defaultConfig:
        // the saved settings) each Start replaces them with what it returns.
        AfmRunSettings run;
        std::function<AfmRunSettings()> loadRun;
        // ACTIVE PCAN bench: a longer CAN_Write closes output admission and reports the pending SDK
        // result as UNKNOWN. With loadRun set, each Start takes AfmRunSettings::benchWriteTimeoutMs.
        int pcanWriteTimeoutMs = 2000;
        // Issue #4 7522801141: the run controls (input, bench, with-capture option, Start/Stop,
        // mode) are for development and bench tests only; the daily view is the logic status,
        // Update Logic and the main window's capture. Setting AFM/DeveloperControls shows them.
        bool developerControls = false;
    };
    enum class Input { Live, Replay }; // inputBox index
    // Application data folder, built-in keys, the update channel and its credentials.
    static Config defaultConfig(std::function<QVector<CommFrame>()> offlineFrames);
    static Mode modeFor(const QList<CANConnection *> &connections);
    // Why a run may not start now (or, with owned, may not go on); empty when it may.
    // owned: this run's own live-input session, judged by liveInputProblem() instead.
    static QString startBlocker(const QList<CANConnection *> &connections, const CANConnection *owned = nullptr);
    // The connection whose send session is running (open, not stopping), or null.
    static CANConnection *runningSendSession(const QList<CANConnection *> &connections);

    explicit AfmSimPanel(Config config, QWidget *parent = nullptr);
    ~AfmSimPanel() override;

    // Running, or stopping and not yet confirmed ended (logic, thread and PCAN release):
    // capture must not start and the frame list is not refreshed.
    bool isBusy() const { return mState != State::Idle; }
    // Issue #4 7521941631: capture and passive JS in one PCAN session. The main window calls
    // this right before its own capture Start. With "Run JS with capture" checked and a logic
    // installed, it starts a passive live run whose input is the capture's frames and returns
    // the sink for startCaptureWithLiveInput; the capture (Trace ON) stays the main window's.
    // Returns null with *refused empty when no JS is wanted (capture only), or with *refused
    // set when the JS run cannot start (the capture should not start either). Without a
    // verified logic, or while a newer one downloads, it asks first (7524658816/7524744899);
    // No sets *cancelled and the capture does not start.
    std::shared_ptr<CANConnection::LiveInputSink> startWithCapture(QString *refused, bool *cancelled = nullptr);
    // Issue #4 7534909702: Start with Send frames checked (the send session panel in the capture
    // controls). logicForStart asks the capture's logic question and returns the logic the run will
    // use: invalid when the session runs without it ("Run the logic with Trace Capture" unchecked,
    // no verified logic and Yes to going on without it); *cancelled: No, nothing starts. Once the
    // send session runs, startOnSendSession starts that logic on it (SendSession mode, as Start
    // Sending did); it never opens a session of its own. False with *refused: it did not start.
    AfmLogicPackage logicForStart(bool *cancelled);
    bool startOnSendSession(const AfmLogicPackage &logic, QString *refused);
    // Tests: answers the capture question instead of a dialog (true: Yes).
    static inline std::function<bool(const QString &question)> answerForTest;
    // The capture Start result for the run startWithCapture began: its request id, or 0 when
    // the capture was not accepted (the JS run then stops).
    void captureStartRequested(quint64 request);
    // This run takes its input from the main window's capture: ending the run never stops
    // that capture, and the capture is not this panel's to hold.
    bool runsWithCapture() const { return mState != State::Idle && mCaptureOwned; }
    QString recordPath() const;

    void updateLogic();
    void startSending();
    void stopSending();

    QComboBox *inputBox;
    QCheckBox *activeBenchBox;
    QCheckBox *withCaptureBox; // issue #4 7521941631: run the passive JS with the capture
    QPushButton *updateButton, *startButton, *stopButton;
    QLabel *versionLabel, *modeLabel, *statusLabel;

signals:
    void busyChanged(bool busy);
    // Issue #4 audit: emitted with true just before a run opens anything (so file work and uploads
    // stop first), and with false when that start is refused before busyChanged(true).
    void liveStarting(bool starting);

private:
    friend class TestP1Afm;
    // Stopping: the logic is ending. Releasing: it ended; this run's PCAN session is not yet
    // confirmed released. ThreadStuck: the simulation thread did not end in threadEndMs.
    enum class State { Idle, Running, Stopping, Releasing, ThreadStuck };
    enum class Release { Confirmed, Superseded, Removed, Pending, Unknown };

    void framesReceived(CANConnection *connection, QVector<CommFrame> &frames);
    void sessionFramesReceived(CANConnection *connection, const QVector<CommFrame> &frames);
    void sendOutputs();
    // SendSession mode: the run may still write to its send session.
    bool sessionWritable() const;
    void faulted(const QString &error);
    void finished(const AfmSimSummary &summary);
    void closeRun(AfmSimSummary summary);
    static QList<AfmTrustedKey> configuredSigningKeys();
    void editSigningKey();
    void finishUpdate(const QByteArray &data, const QString &error);
    void requestStop(const QString &reason);
    QString liveInputProblem() const;
    void releaseLiveInput();
    Release liveRelease() const;
    void settle();
    void watch();
    void refresh();
    bool endThread(unsigned long timeoutMs);
    QJsonObject stopRecord(const AfmSimSummary &summary, const QString &reason) const;
    bool appendRecord(QJsonObject record, QString *error) const;

    Config mConfig;
    std::shared_ptr<AfmLogicStore> mStoreHolder;
    AfmLogicStore &mStore;
    State mState = State::Idle;
    bool mUpdating = false;
    bool mUpdateFailed = false;  // the last download or install failed (for the capture question)
    QString mUpdateNote;         // the update's status during a run, shown under the RUNNING line
    quint64 mUpdateRequest = 0;  // the newest download; older answers are dropped
    AfmLogicPackage mPinnedLogic; // set only inside startWithCapture()/startOnSendSession(): the version the operator chose
    bool ask(const QString &question);
    Mode mMode = Mode::BenchOffline;
    QList<CANConnection *> mConnectionSet; // compared only, never dereferenced
    QString mStopReason, mFault;
    QThread *mThread = nullptr;
    AfmSimWorker *mWorker = nullptr;
    std::shared_ptr<AfmSimShared> mShared;
    QTimer mTimer;
    QDateTime mStarted;
    qint64 mStopRequestedMs = -1, mThreadQuitRequestedMs = -1;
    bool mActiveWriteTimedOut = false;
    bool mLive = false, mTransmit = false; // this run's input and output
    std::optional<AfmSimSummary> mStopAwaitingActiveOutput;
    QString mStopText; // the stop summary shown once the run has fully ended
    quint64 mReplayFrames = 0, mSent = 0, mSuppressed = 0, mSendFailed = 0;
    // The PCAN live-input session this run opened (issue #4 plan 2).
    bool mLiveUsed = false;           // this run asked for one
    QPointer<CANConnection> mArmedPcan;
    QPointer<CANConnection> mLiveSource;
    quint64 mLiveStartRequest = 0;    // its Start request id: a different id is not ours
    bool mLiveReleasePending = false; // Stop not yet accepted by the backend; retried by watch()
    bool mCaptureOwned = false;       // this run's input is the main window's capture (Trace ON)
    bool mStartingWithCapture = false; // inside startWithCapture()
    bool mStartingWithSession = false; // inside startOnSendSession()
    std::shared_ptr<CANConnection::LiveInputSink> mCaptureSink; // handed out by startWithCapture()
    // The logic this run loaded: an update during a capture applies to the next capture, and
    // the run's records keep naming the logic that actually ran.
    QString mRunLogicVersion, mRunLogicSha256;
    qint64 mLiveRetryMs = -1;         // last Stop retry for a release that stayed UNKNOWN
    CANConnection::CaptureControlState mLiveAtStop; // counters when the run stopped taking input
    // SendSession mode: the send session this run uses (not this panel's to start or stop).
    QPointer<CANConnection> mSessionConnection;
    std::shared_ptr<PcanSendSink> mSessionSink;
    int mSessionBusBase = 0;    // global bus number of its bus 0
    QString mSessionRefusal;    // the session's last reason for refusing an output
    AfmDiagBridge *mDiagBridge = nullptr; // the logic's isotp/uds calls on that session (7528165437)
    void endDiagnostics();
};

#endif // AFMSIMPANEL_H
