#ifndef AFMSIMPANEL_H
#define AFMSIMPANEL_H

#include "afm/afmlogic.h"
#include "afm/afmrunsettings.h"
#include "afm/afmsimworker.h"

#include "connections/canconnection.h"

#include <QDateTime>
#include <QGroupBox>
#include <QJsonArray>
#include <QJsonObject>
#include <QPointer>
#include <QTimer>
#include <functional>
#include <memory>

class AfmDiagBridge;
class PcanSendSink;
class QCheckBox;
class QLabel;
class QPushButton;
class QThread;
class QToolButton;
class QWidgetAction;

// The AFM simulation module inside the capture tool (issue #4): Update AFM Logic,
// Start Sending, Stop Sending.
//
// A run has one input, never mixed:
// - With Trace Capture (Shadow mode, issue #4 7521941631): the main window's capture Start
//   runs the logic on the frames received during that capture (the PCAN reader hands them
//   straight to the simulation, independent of the display queue; other connections' frames
//   come by the manager). Nothing is sent. The run stops when the capture ends.
// - Replay (BenchOffline mode, the development Start): the loaded frame list as it is at
//   Start, on its own timestamps. Outputs are counted, never sent.
// Issue #4 7537201658 (maintainer: "删三留 Replay"): the development modes ACTIVE PCAN bench,
// Shadow (a Trace-off live session of the panel's own) and Virtual bus were removed.
//
// A replay starts only when every capture is confirmed ended and its device released; capture
// waits until that run has ended. Records summarize each run without storing frames.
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
    // BenchOffline: replay (record "bench-offline"); Shadow: with Trace Capture (record "shadow").
    enum class Mode { BenchOffline, Shadow, SendSession };
    using Fetch = std::function<void(std::function<void(const QByteArray &data, const QString &error)>)>;

    struct Config
    {
        QString dataDirectory;  // sessions.jsonl (logic is never stored here, 7523944624)
        QList<AfmTrustedKey> keys;
        Fetch fetch;            // downloads the logic package
        std::function<bool()> needsPassword; // issue #21: the default token is locked; asked before the fetch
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
        // Issue #4 7522801141: the run controls (with-capture option, replay Start/Stop, mode)
        // are for development only; the daily view is the logic status,
        // Update Logic and the main window's capture. Setting AFM/DeveloperControls shows them.
        bool developerControls = false;
    };
    // Application data folder, built-in keys, the update channel and its credentials.
    static Config defaultConfig(std::function<QVector<CommFrame>()> offlineFrames);
    // Why a run may not start now (or, with owned, may not go on); empty when it may.
    // owned: the send session the run is on, judged by watch() instead.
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
    // Issue #4 7538044052: the Send Logic counters for the main window's left side, read-only from
    // the run's own counters (AfmSimShared::snapshot()): live during a run, after it the last run's.
    struct LogicStats
    {
        bool hasRun = false;    // a run has started in this panel
        bool running = false;   // that run has not fully ended yet (isBusy())
        quint64 jsReceived = 0; // frames given to onFrame (after the onFrameFilter)
        quint64 filtered = 0;   // frames the onFrameFilter kept from onFrame
        quint64 dropped = 0;    // live frames lost because the run's input queue was full
        QString inputFilter;    // the run's filter rules (AfmFrameFilter::describe()); empty until it loaded the logic
    };
    LogicStats logicStats() const;

    void updateLogic();
    void startSending();
    void stopSending();

    QCheckBox *withCaptureBox; // issue #4 7521941631: run the passive JS with the capture
    QPushButton *updateButton, *startButton, *stopButton;
    // Issue #23 7803210799: beside Update AFM Logic, the send groups of the logic (its sendGroups),
    // one check each, also while it runs; remembered (AFM/GroupsOff). savvycan-cap#4 7836276567: the
    // checks change nothing until Apply, which turns them on and off all at once (a switch from one
    // group to another leaves no gap); Cancel, or closing the menu, keeps the groups as they are.
    QToolButton *groupsButton;
    QPushButton *groupsApplyButton, *groupsCancelButton; // the last row of the Groups menu
    QLabel *versionLabel, *modeLabel, *statusLabel;

signals:
    void busyChanged(bool busy);
    // Issue #4 audit: emitted with true just before a run opens anything (so file work and uploads
    // stop first), and with false when that start is refused before busyChanged(true).
    void liveStarting(bool starting);

private:
    friend class TestP1Afm;
    // Stopping: the logic is ending. Releasing: it ended; its thread is ending.
    // ThreadStuck: the simulation thread did not end in threadEndMs.
    enum class State { Idle, Running, Stopping, Releasing, ThreadStuck };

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
    void settle();
    void watch();
    void refresh();
    // Issue #23: the menu lists the running logic's groups, else the installed one's.
    void refreshGroups();
    void stageGroup(const QString &group, bool on); // a check in the menu: kept until Apply
    void applyGroups();
    void cancelGroups();
    void groupsChanged(); // a running logic's groups on changed: tell it, and record it
    QStringList groupsOn(const QStringList &declared) const; // the declared groups not turned off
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
    bool mLive = false, mTransmit = false; // this run's input and output (only a send session's run transmits)
    QString mStopText; // the stop summary shown once the run has fully ended
    quint64 mReplayFrames = 0, mSent = 0, mSuppressed = 0, mSendFailed = 0;
    // The capture this run takes its input from (Shadow mode).
    bool mLiveUsed = false;           // the run is on a PCAN capture
    QPointer<CANConnection> mLiveSource;
    quint64 mLiveStartRequest = 0;    // its Start request id: a different id is not ours
    bool mCaptureOwned = false;       // this run's input is the main window's capture (Trace ON)
    bool mStartingWithCapture = false; // inside startWithCapture()
    bool mStartingWithSession = false; // inside startOnSendSession()
    std::shared_ptr<CANConnection::LiveInputSink> mCaptureSink; // handed out by startWithCapture()
    // The logic this run loaded: an update during a capture applies to the next capture, and
    // the run's records keep naming the logic that actually ran.
    QString mRunLogicVersion, mRunLogicSha256;
    // Issue #23: that logic's groups, those on now, and each change while it ran (stop record).
    QStringList mRunGroups, mRunGroupsOn, mMenuGroups;
    // savvycan-cap#4 7836276567: the menu's checks since it opened, while they are not applied.
    QStringList mStagedOn;
    bool mStaged = false;
    QWidgetAction *mGroupsApplyAction = nullptr; // holds Apply and Cancel
    QStringList mGroupsOff; // AFM/GroupsOff, read once at construction: groups never turned off are on
    QJsonArray mGroupChanges;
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
