// BlueV8 D2; Codex-assisted. Native PCAN-Basic, Classic CAN. Capture is always passive.
#ifndef PCANBASICCONNECTION_H
#define PCANBASICCONNECTION_H
#include "canconnection.h"
#include "pcandiagnostics.h"
#include "capturenaming.h"
#include <QFile>
#include <QElapsedTimer>
#include <QTimer>
#include <atomic>
#include <memory>
#ifdef Q_OS_WIN
#include <qt_windows.h>
#include <QWinEventNotifier>
#elif defined(BLUEV8_PCAN_FAKE)
#include "pcan_windows_types.h" // Test-only Windows scalar shim; NOT Windows ABI validation.
#else
#error PCANBasicConnection requires Windows x64 or the explicit test target
#endif
#include <PCANBasic.h> // Supplied separately by PEAK; never copy the SDK into the source tree.

// Small injection seam: both the DLL adapter and Fake use the official SDK types.
class PcanSendSink;

class PCANBasicApi
{
public:
    virtual ~PCANBasicApi() = default;
    virtual bool available() const = 0;
    // Issue #22: looks for the library again after a failed load. Never called during a session.
    virtual bool reload() { return available(); }
    virtual QString loadError() const = 0;
    virtual TPCANStatus initialize(TPCANHandle, TPCANBaudrate) = 0;
    virtual TPCANStatus uninitialize(TPCANHandle) = 0;
    virtual TPCANStatus read(TPCANHandle, TPCANMsg*, TPCANTimestamp*) = 0;
    virtual TPCANStatus status(TPCANHandle) = 0;
    virtual bool supportsWrite() const { return false; }
    virtual TPCANStatus write(TPCANHandle, TPCANMsg*) { return PCAN_ERROR_ILLOPERATION; }
    virtual TPCANStatus get(TPCANHandle, TPCANParameter, void*, DWORD) = 0;
    virtual TPCANStatus set(TPCANHandle, TPCANParameter, void*, DWORD) = 0;
};

class PCANBasicConnection final : public CANConnection
{
    Q_OBJECT
public:
    explicit PCANBasicConnection(QString port = "PCAN_USBBUS1", int bitrate = 500000,
                                QString captureRoot = {}, std::shared_ptr<PCANBasicApi> api = {},
                                int displayQueueSize = 4000);
    ~PCANBasicConnection() override;
    // Issue #4 7535146172 part 2: CAN_Read calls per batch (CaptureSettings, default 4096);
    // set before Start.
    void setReadsPerBatch(int reads) { mReadsPerBatch = reads < 1 ? 1 : reads; }
    CaptureControlState captureControlState() const override;
    bool startCapture(const QString& scenario) override;
    bool startLiveInput(std::shared_ptr<LiveInputSink> sink) override;
    bool startCaptureWithLiveInput(const QString& scenario, std::shared_ptr<LiveInputSink> sink) override;
    bool supportsActiveLiveInput() const override;
    bool startActiveLiveInput(std::shared_ptr<ActiveLiveInputSink> sink) override;
    // Issue #4 7511654223: an active session that sends what sendFrame(s) are given (manual
    // sending and diagnostics) through sink. Same Start/Stop and single-session rules.
    bool startSendSession(std::shared_ptr<PcanSendSink> sink) override;
    std::shared_ptr<PcanSendSink> sendSession() const override { return std::atomic_load(&mSendSink); }
    // Issue #4 7540360218: that send session's window has finished its records in the session folder.
    void releaseSessionFolder(std::shared_ptr<PcanSendSink> sink) override;
    void countDiagnosticOutcome(bool response) override; // issue #17
    bool submitActiveFrames(const QList<CommFrame>& frames) override;
    SendTicket submitFrame(const CommFrame& frame) override;
    void flushActiveOutput(quint64 request) override;
    // Issue #2: the related video file name (optional) for the next session.json; savvycan-cap#2:
    // the AFM disabler chosen (it replaced the trial number) for its session.json and folder name.
    // Recorded as given; nothing is published. Call before startCapture().
    void setCaptureLabels(const QString& disabler, const QString& videoName);
    // savvycan-cap#3 12:49 ("ack按钮加在 开始采集的下面？ 有ack 就ack"): with ACK checked, the next capture
    // (Trace ON; not a send session, which acknowledges anyway, nor the AFM live input) opens the PCAN
    // with listen-only OFF: it acknowledges the frames it receives and sends none. Its folder name has
    // "ack" for "listen", its session.json pcan_acknowledges. Call before startCapture().
    void setCaptureAcknowledges(bool on);
    // Issue #2 audit: the folder the pre-Start check approved; the next session is created in
    // it even if the setting changes meanwhile. Ignored when a root was given at construction.
    void setNextSessionRoot(const QString& root);
    bool stopCapture() override;
    bool requestCaptureStop() override;
    bool requestCaptureRetirement() override;
    bool requestCaptureShutdown() override;
    bool requestCaptureShutdownWithFileFailure() override;
    quint64 displayDroppedFrames() const { return mDisplayDropped.load(); }
    bool hasCaptureFailure() const { return mFailure.load(); }
    bool resourceReleaseUnknown() const { return mReleaseUnknown.load(); }
    // Explicit retry, serialized in the worker; never starts/reconnects capture.
    bool retryResourceRelease();
    // Legacy synchronous preparation for controlled non-GUI callers/tests.
    // GUI owners requestCaptureRetirement(), then require retirementReady before
    // delete/replace; they never call this to wait on SDK/diagnostic cleanup.
    bool prepareForDestruction();
    // Immutable requested setting, available even when initialization failed.
    // This says nothing about device/Trace readiness; use getStatus() for that.
    int requestedBitrate() const { return mBusData[0].mBus.getSpeed(); }
    // Whether this connection's SDK adapter loaded: at construction, or by reloadRuntime().
    bool runtimeAvailable() const { return mApi && mApi->available(); }
    // Issue #22: a connection made before the PEAK driver was installed loads the library once it
    // is there, without a restart. GUI thread; does nothing while a session is open or unconfirmed.
    bool reloadRuntime();
    QString sessionDirectory() const { QMutexLocker lock(&mCaptureMetadataMutex); return mSessionDirectory; }
protected:
    void piStarted() override;
    void piStop() override;
    void piSuspend(bool) override;
    void piSetBusSettings(int, CANBus) override;
    bool piGetBusSettings(int i, CANBus& b) override { return getBusConfig(i, b); }
    bool piSendFrame(const CommFrame&) override { return false; }
    bool piSendFrames(const QList<CommFrame>&) override { return false; }
private:
#ifdef BLUEV8_PCAN_TEST_HOOKS
    friend class PcanTest;
#endif
    bool requestStart(const QString& scenario, std::shared_ptr<LiveInputSink> sink = {},
                      std::shared_ptr<ActiveLiveInputSink> activeSink = {},
                      std::shared_ptr<LiveInputSink> captureSink = {});
    LiveWriteResult writeActiveFrame(quint64 request, const CommFrame& frame);
    bool queueStop(bool retire, bool allowUnconfirmedTraceShutdown = false, bool allowIncompleteFiles = false);
    bool traceClosureSafe() const;
    void drain();
    bool finishDiagnostics();
    void monitor();
    bool event(const QString&, TPCANStatus = PCAN_ERROR_OK);
    void fail(const QString&, TPCANStatus, bool stopCapture = true);
    bool setChecked(TPCANParameter, DWORD, const char*);
    bool configureTraceFiles(); // worker only, capture sessions: location/size/segmented 1.1
    void publishStatus(CANCon::status);
    void release(const char* reason = "capture_failure");
    void stopOnAckErrors(quint64 streak, int threshold, qint64 lastUs); // issue #17, Reader
    void publishFinalDrain(int exit, int reads);
    void recordError(TPCANStatus);
    void operation(PcanHealth::Operation);
    QString healthSummary(const std::shared_ptr<PcanHealth::State>&) const;
    void accept(const TPCANMsg&, const TPCANTimestamp&, TPCANStatus);
    bool finalizeTraceNames(); // worker only, after verified Trace close and device release
    // Issue #4 7540360218 (capturenaming.h): a session folder still to get its name after Stop.
    struct SessionFolder {
        QString startPath, path, scenario;
        QStringList logic; // issue #16: the JS Logic versions run in it (jsv)
        CaptureNaming::NameLabels labels; // savvycan-cap#2: its AFM disabler and Send Logic groups
        QDateTime localStart;
        bool send = false;
        int sequence = 0;
        qint64 startedMono = -1, endedMono = -1;
        bool current = false; // the latest session: renamed only once its writers are all closed
        std::weak_ptr<PcanSendSink> heldBy; // a send session's, until its window released it
        bool held = false;
        // Issue #19 item 7: its final session.json was never written: it keeps its name at Start
        // (recovered as interrupted at the next start, readRecoveryMetadata).
        bool keepName = false;
    };
    // Renames each folder in mFolders that nothing writes in any more (worker, or the owner while
    // the worker is idle, as finishDiagnostics()).
    void nameSessionFolders();
    QMutex mFolderMutex; // mFolders, and one rename at a time; taken before mCaptureMetadataMutex
    QList<SessionFolder> mFolders;
    QString mTracePrefix; // TRC names of the current session; guarded like mCaptureScenario
    std::shared_ptr<PCANBasicApi> mApi;
    std::shared_ptr<PcanHealth::State> mHealth;
    std::unique_ptr<PcanDiagnostics> mDiagnostics;
#ifdef BLUEV8_PCAN_TEST_HOOKS
    PcanDiagnostics::SinkFactory mDiagnosticSink;
    std::function<void(PcanDiagnostics&)> mDiagnosticSetupForTest;
#endif
    QString mCaptureRoot, mSessionDirectory;
    mutable QMutex mCaptureMetadataMutex;
    QMutex mControlMutex; // serialize Start/Stop acceptance without holding it during SDK work
    QString mCaptureScenario = QStringLiteral("Cruise");
    QString mDisabler, mVideoName; // operator labels (issue #2, savvycan-cap#2); guarded like mCaptureScenario
    bool mAcknowledge = false; // ACK checked (savvycan-cap#3); guarded like mCaptureScenario
    QString mNextSessionRoot;     // issue #2 audit; guarded like mCaptureScenario
    std::atomic<bool> mCaptureStopPending{false}, mStopInFlight{false};
    std::atomic<bool> mStartInFlight{false}, mStartSucceeded{false}, mRetirementInFlight{false};
    std::atomic<quint64> mStartRequest{0}, mStartCompleted{0};
    std::atomic<qint64> mStartRequestedAt{-1};
    std::atomic<bool> mDeviceReleased{true}, mDiagnosticsComplete{true};
    std::atomic<bool> mRetirementReady{false}, mBusSettingsValid{false};
    std::atomic<TraceClosure> mTraceClosure{TraceClosure::NotStarted};
    std::atomic<quint64> mStopRequest{0}, mStopCompleted{0}, mStopWorkerRequest{0};
    std::atomic<qint64> mStopRequestedAt{-1};
    bool mRuntimeLogging = false;
    std::atomic<bool> mTraceNamingPending{false}, mNamingInProgress{false};
    QFile mEvents;
    QElapsedTimer mClock;
    QTimer* mMonitor = nullptr;
    TPCANHandle mChannel = PCAN_USBBUS1;
    // mReading: the session is active and the sole reader may run. mTrace: this session
    // enabled Trace and must disable it on release. A live-input session reads without Trace.
    bool mInitialized = false, mReading = false, mTrace = false, mDraining = false, mContinuation = false;
    bool mLiveSession = false;    // worker only: the current/latest session runs without Trace
    // Worker only: the live-input session's frame sink, set by its Start and dropped on release.
    std::shared_ptr<LiveInputSink> mStartLiveSink, mLiveSink;
    // Worker only: a capture's passive JS sink (Trace stays ON); becomes mLiveSink at Start.
    std::shared_ptr<LiveInputSink> mStartCaptureSink;
    bool mStartAck = false; // worker only: the queued capture Start acknowledges (savvycan-cap#3)
    std::shared_ptr<ActiveLiveInputSink> mStartActiveSink, mActiveSink;
    std::shared_ptr<PcanSendSink> mSendSink; // atomic_load/atomic_store: read by any sender thread
    std::atomic<bool> mLiveInput{false}; // GUI snapshot: accepted Start or latest session is live input
    std::atomic<bool> mCaptureJs{false}; // GUI snapshot: accepted Start or latest session is a capture with JS
    bool mClosing = false;
    bool mRetired = false;
    bool mCaptureStarted = false;
    bool mDiagnosticStopPending = false;
    int mLastDrainExit = 0, mLastDrainReads = 0; // worker only; see PcanHealth::State::finalDrainExit
    bool mFinalDrain = false; // piStop's drain is running and its outcome is not yet published
    int mDrainReads = 0;      // CAN_Read calls of the running batch, for a release inside it
    std::atomic<int> mReadsPerBatch{4096};
    int mTraceSegmentMb = 100; // worker only: the TRC file size of this session (configureTraceFiles)
    quint64 mGeneration = 0;
    TPCANStatus mLastStatus = PCAN_ERROR_OK;
    quint64 mReportedDisplayDropped = 0;
    std::atomic<quint64> mDisplayDropped{0};
    std::atomic<bool> mFailure{false};
    std::atomic<bool> mReleaseUnknown{false};
#ifdef BLUEV8_PCAN_TEST_HOOKS
    std::atomic<bool> mRejectNextStopDispatchForTest{false};
#endif
#ifdef Q_OS_WIN
    void* mReceiveEvent = nullptr;
    QWinEventNotifier* mNotifier = nullptr;
#endif
};
#endif
