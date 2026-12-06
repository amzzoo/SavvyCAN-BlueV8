#ifndef AFMSIMPANEL_H
#define AFMSIMPANEL_H

#include "afm/afmlogic.h"
#include "afm/afmsimworker.h"

#include "connections/canconnection.h"

#include <QDateTime>
#include <QGroupBox>
#include <QJsonObject>
#include <QPointer>
#include <QTimer>
#include <functional>
#include <memory>

class QComboBox;
class QLabel;
class QPushButton;
class QThread;

// The AFM simulation module inside the capture tool (issue #4): Update AFM Logic,
// Start Sending, Stop Sending.
//
// A run has one input, chosen explicitly (inputBox) and never mixed:
// - Live: only frames received during this run. With a PCAN capture backend present (only
//   one is allowed), Start opens its live-input session (listen-only, Trace OFF, nothing
//   recorded) whose reader hands every frame straight to the simulation, independent of
//   the display queue; Stop releases it and the run counts as ended only once the release
//   is confirmed. The run stops if that session fails or ends.
// - Replay: the loaded frame list as it is at Start, on its own timestamps.
//
// Simulation and capture exclude each other. A run starts only when every capture is
// confirmed ended and its device released, and capture cannot start until the run has
// confirmed its end. With any vehicle or hardware connection present the run is SHADOW
// ONLY: outputs are counted and never transmitted. Outputs the logic asks for are sent
// only in BENCH mode, where every connection is a Qt virtualcan bus (to bus 0, the first
// of them), through a bounded queue whose losses are counted. Nothing is written per
// frame: one start and one stop record per run (and one PCAN release record).
class AfmSimPanel : public QGroupBox
{
    Q_OBJECT
public:
    enum class Mode { BenchOffline, BenchVirtual, Shadow };
    using Fetch = std::function<void(std::function<void(const QByteArray &data, const QString &error)>)>;

    struct Config
    {
        QString dataDirectory;  // logic/ and sessions.jsonl
        QList<AfmTrustedKey> keys;
        Fetch fetch;            // downloads the logic package
        std::function<QVector<CommFrame>()> offlineFrames; // the loaded frame list, replayed at Start
        int inputCapacity = 100000;
        int outputCapacity = 4096; // Bench virtualcan outputs waiting for the GUI to send
        int callLimitMs = 250;  // longer JavaScript calls are interrupted
        int threadEndMs = 5000; // longer and the thread is reported stuck (retried, never dropped)
    };
    enum class Input { Live, Replay }; // inputBox index
    // Application data folder, built-in keys and the public update channel.
    static Config defaultConfig(std::function<QVector<CommFrame>()> offlineFrames);
    static Mode modeFor(const QList<CANConnection *> &connections);
    // Why a run may not start now (or, with owned, may not go on); empty when it may.
    // owned: this run's own live-input session, judged by liveInputProblem() instead.
    static QString startBlocker(const QList<CANConnection *> &connections, const CANConnection *owned = nullptr);

    explicit AfmSimPanel(Config config, QWidget *parent = nullptr);
    ~AfmSimPanel() override;

    // Running, or stopping and not yet confirmed ended (logic, thread and PCAN release):
    // capture must not start and the frame list is not refreshed.
    bool isBusy() const { return mState != State::Idle; }
    QString recordPath() const;

    void updateLogic();
    void startSending();
    void stopSending();

    QComboBox *inputBox;
    QPushButton *updateButton, *startButton, *stopButton;
    QLabel *versionLabel, *modeLabel, *statusLabel;

signals:
    void busyChanged(bool busy);

private:
    friend class TestP1Afm;
    // Stopping: the logic is ending. Releasing: it ended; this run's PCAN session is not yet
    // confirmed released. ThreadStuck: the simulation thread did not end in threadEndMs.
    enum class State { Idle, Running, Stopping, Releasing, ThreadStuck };
    enum class Release { Confirmed, Superseded, Removed, Pending, Unknown };

    void framesReceived(CANConnection *connection, QVector<CommFrame> &frames);
    void sendOutputs();
    void faulted(const QString &error);
    void finished(const AfmSimSummary &summary);
    void closeRun(const AfmSimSummary &summary, unsigned long threadWaitMs);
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
    AfmLogicStore mStore;
    State mState = State::Idle;
    bool mUpdating = false;
    Mode mMode = Mode::BenchOffline;
    QList<CANConnection *> mConnectionSet; // compared only, never dereferenced
    QString mStopReason, mFault;
    QThread *mThread = nullptr;
    AfmSimWorker *mWorker = nullptr;
    std::shared_ptr<AfmSimShared> mShared;
    QTimer mTimer;
    QDateTime mStarted;
    qint64 mStopRequestedMs = -1;
    bool mLive = false, mTransmit = false; // this run's input and output
    QString mStopText; // the stop summary shown once the run has fully ended
    quint64 mReplayFrames = 0, mSent = 0, mSuppressed = 0, mSendFailed = 0;
    // The PCAN live-input session this run opened (issue #4 plan 2).
    bool mLiveUsed = false;           // this run asked for one
    QPointer<CANConnection> mLiveSource;
    quint64 mLiveStartRequest = 0;    // its Start request id: a different id is not ours
    bool mLiveReleasePending = false; // Stop not yet accepted by the backend; retried by watch()
    qint64 mLiveRetryMs = -1;         // last Stop retry for a release that stayed UNKNOWN
    CANConnection::CaptureControlState mLiveAtStop; // counters when the run stopped taking input
};

#endif // AFMSIMPANEL_H
