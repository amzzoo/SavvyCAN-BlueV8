// BlueV8 D2-DIAG-01; Codex-assisted. No PCAN API or CAN payload access.
#ifndef PCANDIAGNOSTICS_H
#define PCANDIAGNOSTICS_H
#include <QThread>
#include <QLockFile>
#include <QFileInfo>
#include <QDateTime>
#include <QJsonObject>
#include <QIODevice>
#include <QMutex>
#include <QWaitCondition>
#include <atomic>
#include <functional>
#include <memory>
#include <deque>

namespace PcanHealth {
qint64 nowMs(); // process-wide steady clock, shared with the GUI
// Issue #2: a storage observation older than this is STALE (the check runs every 10 s,
// so three missed cycles).
constexpr qint64 storageStaleMs = 30000;
void guiTickCompleted();
struct TraceOperation {
    std::atomic<bool> attempted{false}, completed{false}, valueValid{false};
    std::atomic<quint32> result{0}, value{0};
    std::atomic<qint64> startedMs{-1}, monoMs{-1};
};
enum class Operation { Idle, Read, Write, TraceCheck, StatusCheck, TraceOff, EventUnregister, Uninitialize, Naming, JournalClose, Diagnostics };
const char* operationName(Operation);
const char* finalDrainName(int exit);
struct State;
// Issue #2: for an error record: the latest disk space observation and its age, telling
// "not measured yet" and STALE apart. now must be on the clock that set storageChecked.
QString storageContext(const State& state, qint64 now);
inline quint64 nextSerial() { static std::atomic<quint64> last{0}; return ++last; }
struct State {
    std::atomic<quint64> operationSequence{0}, traceSequence{0};
    std::atomic<Operation> operation{Operation::Idle};
    std::atomic<qint64> operationStarted{-1};
    std::atomic<quint64> overruns{0}, queueOverruns{0}, rawHealthNotSaved{0}, sampledEvents{0};
    std::atomic<bool> displayWasSuspended{false}, traceFilesAbandoned{false};
    std::atomic<quint64> finalRevision{0}; // published after a terminal/retry observation
    std::atomic<qint64> traceReadyAt{-1}, captureStopRequestedAt{-1};
    mutable QMutex textMutex;
    QString latestEvent, lastFailure; // bounded latest observations, never a journal/queue
    // Independent filesystem observations. Advisory only; never a Trace integrity verdict.
    std::atomic<int> storageSpaceState{0}, storageFileState{0}; // 0 unknown, 1 ok/observed, 2 low/suspect, 3 query failed
    std::atomic<qint64> storageChecked{-1}, storageBytesAvailable{-1}, traceBytes{-1}, traceLastGrowth{-1};
    std::atomic<quint64> traceVolumes{0};
    std::atomic<bool> storageInProgress{false};
    QString storageLastAlert; // guarded by textMutex; retained if health.jsonl becomes unwritable
    // Sticky storage advisory history: bits are only ever added, never cleared, so a
    // transient episode stays machine-readable after later observations recover.
    // Distinct from captureFailure (acquisition failed) and incomplete (diagnostic
    // evidence gap); a set bit is suspicion, not proof of lost frames.
    enum StorageAlert : int { StorageLowSpace = 1, StorageQueryFailed = 2, StorageNoGrowth = 4, StorageRegression = 8 };
    std::atomic<int> storageAlertLatched{0};
    std::atomic<qint64> storageAlertFirstMs{-1};
    // Failed volume handle size queries. Each makes its cycle a query failure; directory
    // metadata is never substituted for the size.
    std::atomic<quint64> traceSizeQueryFailures{0};
    // Outcome of the bounded final drain at Stop. 0 not run, 1 empty queue observed,
    // 2 read-call limit reached (unread tail possible, not proven), 3 ended by error/release.
    // finalDrainExit is the publication gate: published once per session after
    // finalDrainReads, so read the count only after a non-zero exit.
    std::atomic<int> finalDrainExit{0}, finalDrainReads{-1};

    std::atomic<quint64> readSequence{0}, readOK{0}, readEmpty{0}, readErrors{0}, received{0}, dropped{0};
    std::atomic<qint64> readStart{-1}, readComplete{-1}, maxReadMs{0}, readerProgress{-1}, traceChecked{-1};
    std::atomic<quint32> lastReadError{0}, lastError{0}, traceStatus{0};
    std::atomic<bool> readInProgress{false}, readerActive{false}, traceActive{false}, captureFailure{false};
    std::atomic<bool> incomplete{false}, startupTimedOut{false}, releaseUnknown{false};
    std::atomic<quint64> writeErrors{0};
    std::atomic<quint64> dataFrames{0}, statusFrames{0}, errorFrames{0}, rtrFrames{0}, errorSequence{0};
    // Issue #4 7552123787 item 5, for the main window's statistics only (not written to
    // health.jsonl or session.json): frames read with a diagnostic ID (bus_protocols/diagnosticids.h),
    // requests and answers apart (issue #18), and the driver took for sending with one; echo frames
    // the driver delivered; frames refused as not Classic/passive; CAN_Write calls that returned an
    // error status (writeErrors above counts failed writes of the diagnostic record, not CAN_Write).
    std::atomic<quint64> diagnosticRequestRx{0}, diagnosticResponseRx{0}, diagnosticTx{0};
    std::atomic<quint64> echoFrames{0}, invalidFrames{0}, canWriteErrors{0};
    // Issue #17, send sessions (also in health.jsonl): txAccepted, frames CAN_Write took (any ID);
    // txConfirmed, those whose echo (PCAN_ALLOW_ECHO_FRAMES) came back, i.e. sent on the bus;
    // diagResponses / diagTimeouts, diagnostic requests of the Send Logic (isotp/uds) answered /
    // confirmed sent and not answered within the response window, per attempt (AfmDiagBridge);
    // txAckErrors, error frames reporting an ACK error of a frame being sent; ackErrorStreak,
    // those since the last echo (Reader only), which stops the session at the threshold.
    std::atomic<quint64> txAccepted{0}, txConfirmed{0}, diagResponses{0}, diagTimeouts{0}, txAckErrors{0};
    std::atomic<quint64> ackErrorStreak{0};
    std::atomic<qint64> ackErrorStreakFirstUs{-1};
    // Different for each State: tells a new session's counters from the previous session's.
    const quint64 serial = nextSerial();
    std::atomic<qint64> lastReadOK{-1}, lastErrorAt{-1}, maxDrainMs{0};
    TraceOperation traceBeforeClose, traceClose, traceAfterClose;
    // Issue #2 time base. Written only by the Reader (observeClock); read by the diagnostics thread.
    // The last accepted frame's PCAN-Basic timestamp (microseconds since Windows boot) and this
    // process's steady clock right after it was read; clockSequence is odd while they change.
    std::atomic<quint64> clockSequence{0};
    std::atomic<qint64> clockPcanUs{-1}, clockHostMs{-1};
    std::atomic<qint64> firstClockPcanUs{-1}, firstClockHostMs{-1}; // first frame of the session, set once
    QJsonObject pcanIdentity; // guarded by textMutex; PcanRuntime::identity() after CAN_Initialize
};
// Reader thread only, per accepted frame: a few atomic stores, no I/O.
inline void observeClock(State& s, qint64 pcanUs, qint64 hostMs)
{
    s.clockSequence.fetch_add(1);
    s.clockPcanUs = pcanUs;
    s.clockHostMs = hostMs;
    s.clockSequence.fetch_add(1);
    if (s.firstClockHostMs.load(std::memory_order_relaxed) < 0) {
        s.firstClockPcanUs = pcanUs; // published before the host value that marks it set
        s.firstClockHostMs = hostMs;
    }
}
// Issue #2 session metadata that needs no PCAN API: software build, host time zone at a given
// UTC instant, and what each clock in session.json/health.jsonl/TRC means.
QJsonObject softwareInfo();
QJsonObject hostTime(const QDateTime& utc);
QJsonObject clockDomains();
}

class PcanDiagnostics final : public QThread
{
    Q_OBJECT
public:
    enum class Startup { Waiting, Ready, Failed };
    using SinkFactory = std::function<std::unique_ptr<QIODevice>(const QString&)>;
    PcanDiagnostics(QString directory, QJsonObject metadata, std::shared_ptr<PcanHealth::State> state,
                    std::function<int()> depth, int capacity, SinkFactory sink = {});
    ~PcanDiagnostics() override; // owner must stop/join before destroying
    void requestStop();
    bool refreshFinalState(); // after join only; reuses this thread for a metadata-only update
    // Issue #19 item 7: the last final session.json write failed (closed_normally is not on disk);
    // refreshFinalState() tries it again. Its folder keeps its name at Start meanwhile, so that the
    // next start recovers it as interrupted if the write never succeeds.
    bool finalSaveFailed() const { return mFinalSaveFailed.load(); }
    // Issue #4 7540360218: the owner renamed the session folder (after join only); a later
    // refreshFinalState() writes session.json there.
    void setDirectory(const QString& directory) { if (!isRunning()) mDirectory = directory; }
    QString directory() const { return mDirectory; }
    bool quiesceStorage(unsigned long timeoutMs); // closes admission; caller is the released-device Worker
    Startup waitUntilReady(unsigned long timeoutMs);
    void markEnded(const QString& reason, const QString& utc = {}, qint64 monoMs = -1); // first actual terminal event, independent of disk latency
    // Issue #16: a session.json value known only as the session ends (the JS Logic versions run on
    // it); any thread, written with the next metadata commit. Call before markEnded.
    void addMetadata(const QString& key, const QJsonValue& value);
    // Issue #18 7586310248 b: as the program opens, the sessions in root an earlier run left unfinished
    // (a crash, power loss or kill: session.json not closed, active.lock free) are marked interrupted
    // and their folders get the name a Stop gives (Vehicle State, jsv, send/listen, S<nn>, duration);
    // the duration runs to the last TRC record, to the files' last change when no TRC has a record.
    // Folders marked so earlier but still under their name at Start are renamed too. Any thread.
    // Returns the folders renamed (their paths now); problems go to *errors and capture-sessions.log.
    static QStringList recoverInterrupted(const QString& root, QStringList* errors = nullptr);
signals:
    void diagnosticError(const QString& message);
public:
    QList<QJsonObject> history() const;
    QString storageContext() const; // the latest disk space observation and its age, on the storage clock
    std::shared_ptr<PcanHealth::State> state() const { return mState; }
protected:
    void run() override;
private:
#ifdef BLUEV8_PCAN_TEST_HOOKS
    friend class PcanTest;
    std::function<void()> mStorageScanHook;
    std::function<qint64()> mStorageClockForTest;
    std::function<qint64(const QString&)> mTraceSizeProbeForTest; // < 0 simulates a failed size query
    std::function<void()> mStopRequestedHookForTest; // first requestStop(), on the caller's thread
    std::function<bool()> mFailFinalSaveForTest; // true: the final session.json write fails (issue #19 item 7)
#endif
    QJsonObject sample(qint64 now);
    bool storageDue(qint64 now) const;
    qint64 storageNow() const;
    QJsonObject storageObservation() const;
    void monitorStorage(qint64 now); // same diagnostics thread; no Reader or GUI filesystem I/O
    void retain(const QJsonObject& snapshot);
    void writeFailure(const QString& reason);
    bool saveMetadata(bool finished);
    bool stopped() const;
    bool recoverSession(const QFileInfo& directory);
    QJsonObject finalTrace() const;
    QString mDirectory;
    QJsonObject mMetadata;
    const std::shared_ptr<PcanHealth::State> mState;
    const std::function<int()> mDepth;
    const int mCapacity;
    const SinkFactory mSinkFactory;
    mutable QMutex mMutex;
    QWaitCondition mWake, mReadyWake;
    mutable QMutex mStorageMutex;
    QWaitCondition mStorageIdle;
    bool mStorageEnabled = true, mStorageInFlight = false;
    bool mStop = false;
    Startup mStartup = Startup::Waiting;
    QString mEndedUtc, mEndReason;
    QJsonObject mFirstEndEvidence;
    QJsonObject mLateMetadata; // guarded by mMutex (addMetadata)
    bool mRefreshOnly = false;
    std::atomic<quint64> mFinalAttemptedRevision{0}; // the final state last written (issue #19: only once written)
    std::atomic<bool> mFinalSaveFailed{false};
    qint64 mEndedMono = -1;
    int mQueueObservedPeak = 0;
    quint64 mRecovered = 0;
    qint64 mStopRequestedAt = -1;
    quint64 mTailMissed = 0;
    std::deque<QJsonObject> mHistory;
    quint64 mSequence = 0, mMissed = 0;
    qint64 mLastSample = -1, mLastWriteMs = 0, mMaxWriteMs = 0;
    QString mLastWriteError;
    qint64 mLastStorageRun = -1, mPreviousTraceBytes = -1;
    quint64 mPreviousReceived = 0, mPreviousVolumes = 0;
    int mNoGrowthCycles = 0, mPreviousSpaceState = 0, mPreviousFileState = 0;
};
#endif
