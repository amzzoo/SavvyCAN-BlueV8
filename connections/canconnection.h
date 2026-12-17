#ifndef CANCONNECTION_H
#define CANCONNECTION_H

#include <Qt>
#include <QObject>
#include <QDateTime>
#include <QMutex>
#include <QStringList>
#include <memory>
#include <functional>
#include "utils/lfqueue.h"
#include "can_structs.h"
#include "canbus.h"
#include "canconconst.h"
#include "sendticket.h"

struct BusData;

class CANConnection : public QObject
{
    Q_OBJECT

protected:

    /**
     * @brief CANConnection constructor
     * @param pPort: string containing port name
     * @param pDriver: string containing driver name - Really only used for SerialBus connections
     * @param pType: the type of connection @ref CANCon::type
     * @param pSerialSpeed: for devices with variable serial speed this is that speed.
     * @param pBusSpeed: set an initial speed when opening this connection
     * @param pNumBuses: the number of buses the device has
     * @param pQueueLen: the length of the lock free queue to use
     * @param pUseThread: if set to true, object will be execute in a dedicated thread
     */
    CANConnection(QString pPort,
                  QString pDriver,
                  CANCon::type pType,
                  int pSerialSpeed,
                  int pBusSpeed,
                  bool pCanFd,
                  int pDataRate,
                  int pNumBuses,
                  int pQueueLen,
                  bool pUseThread,
                  bool pListenOnly = false,
                  bool pActive = true);

public:

    // Optional session control. Other backends retain their existing behavior.
    // Snapshots must be safe on the GUI thread; control methods serialize with
    // the backend worker. Trace file completeness is not implied by active.
    enum class TraceClosure { NotStarted, Active, ConfirmedOff, Unknown };
    struct CaptureControlState {
        bool supported = false, active = false, failed = false;
        bool traceReady = false; // fresh confirmed Trace ON; never a file-integrity verdict
        bool traceOn = false; // as traceReady but ignoring a latched failure: "still recording", not "reliable"
        bool storageSuspect = false; // latched storage advisory this session; suspicion, not proof of loss
        bool releaseUnknown = false, stopPending = false, stopInFlight = false;
        bool startInFlight = false, startSucceeded = false, retirementInFlight = false;
        bool deviceReleased = true, diagnosticsComplete = true, namingComplete = true;
        bool namingPending = false;
        quint64 stopRequest = 0, stopCompleted = 0, startRequest = 0, startCompleted = 0;
        bool activeWriteInFlight = false;
        qint64 stopAgeMs = -1, startAgeMs = -1, operationAgeMs = -1;
        QString operation, health;
        TraceClosure traceClosure = TraceClosure::NotStarted;
        bool retirementReady = false, busConfigured = false;
        CANBus busSettings;
        QString scenario, directory;
        quint64 displayDropped = 0;
        // Issue #4 7538044052: frames read from the driver in the latest session, the health
        // "Received" count (a send session's local echoes are not counted). 0 for other backends.
        quint64 received = 0;
        // Issue #4: the latest session (or the accepted Start) is a live-input session for the
        // AFM simulation: same listen-only session and reader, Trace never enabled, no TRC file.
        bool liveInput = false;
        // Issue #4 7521941631: the latest session (or the accepted Start) is a capture (Trace
        // ON, TRC recorded as usual) whose frames also go to a passive JS sink.
        bool jsInput = false;

        // Issue #2 System Load: the existing receive overrun counters and receive queue backlog.
        qint64 rxOverruns = -1, rxQueueOverruns = -1;
        int queueDepth = -1, queueCapacity = -1;

        // Issue #4 7552123787 item 5: the latest session's counters for the main window's
        // statistics (0 before the first session). -1: the driver cannot report it (N/A).
        struct FrameStats {
            quint64 session = 0; // changes when a new session's counters begin (0: none yet)
            // Issue #18: diagnostic frames read, requests and answers apart; diagnosticTx, sent.
            qint64 diagnosticRequestRx = -1, diagnosticResponseRx = -1, diagnosticTx = -1, remote = -1, error = -1, overload = -1,
                   echo = -1, invalid = -1, status = -1, overrun = -1, queueOverrun = -1,
                   readError = -1, writeError = -1;
            // Issue #17 (PCAN send session): driver took / echo confirmed sent; diagnostic requests
            // answered / confirmed sent and not answered in time (per attempt).
            qint64 txAccepted = -1, txConfirmed = -1, diagnosticResponse = -1, diagnosticTimeout = -1;
        };
        FrameStats stats;
    };
    virtual CaptureControlState captureControlState() const { return {}; }
    // True means the asynchronous Start request was accepted; captureStartFinished reports its outcome.
    virtual bool startCapture(const QString&) { return false; }
    // Issue #4: receives a live-input session's frames on the reader's thread, before and
    // independent of the display queue (display pause or overflow never reaches it).
    // offer() must be thread-safe and must not block.
    class LiveInputSink
    {
    public:
        virtual ~LiveInputSink() = default;
        virtual void offer(const CommFrame& frame) = 0;
        // Issue #16: the JS Logic versions run on this sink's session, in the order they started
        // (the AFM panel adds each as its run starts); any thread. The session's folder name (jsv)
        // and session.json (js_logic_versions) give them.
        void addLogicVersion(const QString& version)
        {
            QMutexLocker lock(&mLogicMutex);
            if (!version.isEmpty() && !mLogicVersions.contains(version)) mLogicVersions << version;
        }
        QStringList logicVersions() const { QMutexLocker lock(&mLogicMutex); return mLogicVersions; }
        // savvycan-cap#2: the Send Logic groups on while a logic sends on this sink's session, at the
        // run's start and at each change (the AFM panel adds them, only for a logic with sendGroups);
        // any thread. The session's folder name (grp) and session.json (send_logic_groups) give them.
        // engaged (issue #23 7804476605): the manual switch, Send Logic > Engage.
        struct GroupsOn { QDateTime utc; QStringList on; bool engaged = false; };
        void addLogicGroups(const QStringList& on, bool engaged = false)
        {
            QMutexLocker lock(&mLogicMutex);
            mLogicGroups.append({QDateTime::currentDateTimeUtc(), on, engaged});
        }
        QList<GroupsOn> logicGroups() const { QMutexLocker lock(&mLogicMutex); return mLogicGroups; }
    private:
        mutable QMutex mLogicMutex;
        QStringList mLogicVersions;
        QList<GroupsOn> mLogicGroups;
    };
    enum class LiveWriteResult { Accepted, Failed, Closed };
    // Issue #4 7511654223: how the device worker treats driver write results for one sink.
    // Only results that prove the driver did not take the frame (its transmit queue or
    // buffer was full) are retried, at most `retries` times with `backoffMs` between tries.
    // Every other error ends the session. A call that has not returned is never retried:
    // its result is UNKNOWN (the owner's watchdog closes admission after timeoutMs) and the
    // late result, when it comes, is only recorded.
    // Issue #17: ackErrorStop, consecutive transmit ACK errors (no echo between them) that stop the session.
    struct LiveWritePolicy { int retries = 0; int backoffMs = 0; int timeoutMs = 0; int ackErrorStop = 100; };
    struct LiveWriteOutcome
    {
        LiveWriteResult result = LiveWriteResult::Closed;
        quint32 lastStatus = 0;  // driver status of the last attempt (0 = OK)
        int attempts = 0;        // driver calls made for this frame
        qint64 longestCallMs = 0;
    };
    // An explicitly armed session. The device worker drains the owner's bounded output
    // queue through write; writesAllowed is polled across threads to close admission.
    class ActiveLiveInputSink : public LiveInputSink
    {
    public:
        virtual bool writesAllowed() const = 0;
        virtual void flushOutputs(const std::function<LiveWriteResult(const CommFrame&)>& write) = 0;
        virtual LiveWritePolicy writePolicy() const { return {}; }
        // Session metadata "mode" and the session-begin event for this sink's session.
        virtual QString sessionMode() const { return QStringLiteral("active Classic CAN isolated bench (AFM)"); }
        // Device worker, after the last driver call for frame has returned.
        virtual void writeFinished(const CommFrame& frame, const LiveWriteOutcome& outcome) { (void)frame; (void)outcome; }
        // Issue #17, device worker: the driver's echo of a frame it put on the bus (ID, data, PCAN
        // timestamp). True: it was one of the frames writeFinished reported accepted (confirmed).
        virtual bool echoed(const CommFrame& echo) { (void)echo; return false; }
        // Issue #17, device worker: the session stops sending for why (before it is released).
        virtual void stopSending(const QString& why) { (void)why; }
    };
    // Issue #4 7511654223: frames given to sendFrame(s) on a connection that sends only
    // through an armed active session (PCAN). False: no such session, or it refused them.
    virtual bool submitActiveFrames(const QList<CommFrame>& frames) { (void)frames; return false; }

    // Issue #4 audit 7514603428 (see sendticket.h).
    using TransmitState = ::TransmitState;
    using SendTicket = ::SendTicket;
    // Connection-local bus. Default: the legacy sendFrame, whose true is the only confirmation
    // such a connection gives (Accepted, no id); false is Refused.
    virtual SendTicket submitFrame(const CommFrame& frame);
    // Starts that session (PCAN only). Same Start/Stop and single-session rules as capture.
    virtual bool startSendSession(std::shared_ptr<class PcanSendSink> sink) { (void)sink; return false; }
    // The send session started last (null: none); it may have ended (PcanSendSink::isClosed).
    virtual std::shared_ptr<class PcanSendSink> sendSession() const { return {}; }
    // Issue #4 7540360218: the send session's window has finished its records (send-session.jsonl,
    // diagnostics.jsonl) in the session folder, which may now get its name after Stop.
    virtual void releaseSessionFolder(std::shared_ptr<class PcanSendSink> sink) { (void)sink; }
    // Issue #17, any thread: a diagnostic request sent in the current session was answered
    // (response) or, confirmed sent, got no answer in time; counted in its statistics (PCAN).
    virtual void countDiagnosticOutcome(bool response) { (void)response; }
    virtual bool supportsActiveLiveInput() const { return false; }
    virtual bool startActiveLiveInput(std::shared_ptr<ActiveLiveInputSink>) { return false; }
    // Device worker only. The queued notification belongs to this Start ID.
    virtual void flushActiveOutput(quint64) {}

    // Issue #4: as startCapture, but Trace stays OFF (nothing recorded). The AFM simulation owns
    // this session: it starts it at Start and ends it with requestCaptureStop at Stop. Every
    // frame the session reads also goes to sink, which the session holds until it is released.
    virtual bool startLiveInput(std::shared_ptr<LiveInputSink> sink) { (void)sink; return false; }
    // Issue #4 7521941631: a normal capture (startCapture: Trace ON, the same naming, Stop and
    // acceptance) whose every frame read also goes to sink, a passive JS consumer, on the same
    // reader. The sink never affects Trace: what it filters or drops is its own business.
    virtual bool startCaptureWithLiveInput(const QString& scenario, std::shared_ptr<LiveInputSink> sink)
    { (void)scenario; (void)sink; return false; }
    // Legacy synchronous control for non-GUI callers.
    virtual bool stopCapture() { return false; }
    // True means accepted only. Completion is reported by the snapshot IDs.
    virtual bool requestCaptureStop() { return false; }
    virtual bool requestCaptureRetirement() { return false; }
    // Shutdown may retire a released device while preserving an unconfirmed Trace state.
    // This never claims Trace OFF and never authorizes another capture session.
    virtual bool requestCaptureShutdown() { return requestCaptureRetirement(); }
    // Explicit user acknowledgement for shutdown only; device release is still required.
    virtual bool requestCaptureShutdownWithFileFailure() { return false; }

    /**
     * @brief CANConnection destructor
     */

    virtual ~CANConnection();

    /**
     * @brief getNumBuses
     * @return returns the number of buses of the device
     */
    int getNumBuses() const;

    /**
     * @brief getserialSpeed
     * @return returns the serial speed of the device
     */
    int getSerialSpeed() const;

    /**
     * @brief getPort
     * @return returns the port name of the device
     */
    QString getPort();

    /**
     * @brief getDriver
     * @return returns the name of the driver used for this device
     */
    QString getDriver();


    /**
     * @brief getQueue
     * @return the lock free queue of the device
     */
    LFQueue<CommFrame>& getQueue();

    /**
     * @brief getType
     * @return the @ref CANCon::type of the device
     */
    CANCon::type getType();

    /**
     * @brief getStatus
     * @return the @ref CANCon::status of the device (either connected or not)
     */
    CANCon::status getStatus() const;

    /**
     * @brief setConsoleOutput
     * @param state - set whether to send debugging info to the console or not
     */
    void setConsoleOutput(bool state);


signals:
    void captureStartFinished(quint64 request);
    void captureControlFinished(quint64 request);
    /*not implemented yet */
    void error(const QString &);
    void deviceInfo(int, int); //First param = driver version (or version of whatever you want), second param a status byte

    //bus number, bus speed, status (bit 0 = enabled, 1 = single wire, 2 = listen only)
    //3 = Use value stored for enabled, 4 = use value passed for single wire, 5 = use value passed for listen only
    //6 = use value passed for speed. This allows bus status to be updated but set that some things aren't really
    //being passed. Just set for things that really are being updated.
    void busStatus(int, int, int);

    /**
     * @brief event sent when a frame matching a filter is received
     */
    void targettedFrameReceived(CommFrame frame);

    /**
     * @brief event emitted when the CANCon::status of the connection changes (connected->not_connected or the other way round)
     * @param pStatus: the new status of the device
     */
    void status(CANConStatus pStatus);

    /**
      * @brief Event sent when device has done something worthy of debugging output.
      * @param debugString: String based output to show for debugging purposes
      */
    void debugOutput(QString debugString);

public slots:

    /**
     * @brief start the device. This calls piStarted
     * @note starts the working thread if required (piStarted is called in the working thread context)
     */
    void start();

    /**
     * @brief stop the device. This calls piStop
     * @note if a working thread is used, piStop is called before exiting the working thread
     */
    void stop();

    /**
     * @brief Trigger a reconnect using the stored bus configuration.
     * Runs in the worker thread (posted via QueuedConnection from main thread).
     * Override in subclasses; default is a no-op.
     */
    virtual void autoReconnect() {}

    /**
     * @brief setBusSettings
     * @param pBusIdx: the index of the bus for which settings have to be set
     * @param pBus: the settings to set
     * @note this calls piSetBusSettings in the working thread context (if one has been started)
     */
    void setBusSettings(int pBusIdx, CANBus pBus);

    /**
     * @brief getBusSettings
     * @param pBusIdx: the index of the bus for which settings have to be retrieved
     * @param pBus: the CANBus struct to fill with information
     * @return true if operation succeeds, false if pBusIdx is invalid or bus has not been configured yet
     * @note this calls piGetBusSettings in the working thread context (if one has been started)
     */
    bool getBusSettings(int pBusIdx, CANBus& pBus);

    /**
     * @brief suspends/restarts data capture
     * @param pSuspend: suspends capture if true else restarts it
     * @note this calls piSuspend (in the working thread context if one has been started)
     * @note the caller shall not access the queue when capture is suspended,
     * @note the callee is expected to flush the queue
     */
    void suspend(bool pSuspend);

    /**
     * @brief provides device with the frame to send
     * @param pFrame: the frame to send
     * @return false if parameter is invalid (bus id for instance)
     * @note this calls piSendFrame (in the working thread context if one has been started)
     */
    bool sendFrame(const CommFrame& pFrame);

    /**
     * @brief provides device with a list of frames to send
     * @param pFrame: the list of frames to send
     * @return false if parameter is invalid (bus id for instance)
     * @note this calls piSendFrameBatch (in the working thread context if one has been started)
     */
    bool sendFrames(const QList<CommFrame>& pFrames);

    /**
     * @brief Add a new filter for the targetted frames. If a frame matches it will immediately be sent via the targettedFrameReceived signal
     * @param pBusId - Which bus to bond to. -1 for any, otherwise a bitfield of buses (but 0 = first bus, etc)
     * @param ID - 11 or 29 bit ID to match against
     * @param mask - 11 or 29 bit mask used for filter
     * @param receiver - Pointer to a QObject that wants to receive notification when filter is matched
     * @return true if filter was able to be added, false otherwise.
     */
    bool addTargettedFrame(int pBusId, uint32_t ID, uint32_t mask, QObject *receiver);

    /**
     * @brief Try to find a matching filter in the list and remove it, no longer targetting those frames
     * @param pBusId - Which bus to bond to. Doesn't have to match the call to addTargettedFrame exactly. You could disconnect just one bus for instance.
     * @param ID - 11 or 29 bit ID to match against
     * @param mask - 11 or 29 bit mask used for filter
     * @param receiver - Pointer to a QObject that wants to receive notification when filter is matched
     * @return true if filter was found and deleted, false otherwise.
     */
    bool removeTargettedFrame(int pBusId, uint32_t ID, uint32_t mask, QObject *receiver);

    /**
     * @brief Removes all registered filters for the passed receiver
     * @param receiver - Pointer to a QObject that registered one or more filters
     * @return true if filter(s) was/were found and deleted, false otherwise.
     */
    bool removeAllTargettedFrames(QObject *receiver);

    void debugInput(QByteArray bytes);

protected:
    int mNumBuses; //protected to allow connected device to figure out how many buses are available
    QVector<BusData> mBusData;
    int mSerialSpeed;

    //determine if the passed frame is part of a filter or not.
    void checkTargettedFrame(CommFrame &frame);

    /**
     * @brief setStatus
     * @param pStatus: the status to set
     */
    void setStatus(CANCon::status pStatus);

    /**
     * @brief isConfigured
     * @param pBusId
     * @return true if bus is configured
     */
    bool isConfigured(int pBusId);

    /**
     * @brief setConfigured
     * @param pBusId
     * @param pConfigured
     * @note it is not necessary to call this function to set pBusId configured, it is enough to call @ref setBusConfig
     */
    void setConfigured(int pBusId, bool pConfigured);

    /**
     * @brief getBusConfig
     * @param pBusId
     * @param pBus
     * @return true if operation succeeds, false if pBusIdx is invalid or bus has not been configured yet
     */
    bool getBusConfig(int pBusId, CANBus& pBus);

    /**
     * @brief setBusConfig
     * @param pBusId: the index of the bus for which settings have to be set
     * @param pBus: the settings to set
     */
    void setBusConfig(int pBusId, CANBus& pBus);

    /**
     * @brief isCapSuspended
     * @return true if the capture is suspended
     */
    bool isCapSuspended();

    /**
     * @brief setCapSuspended
     * @param pIsSuspended
     */
    void setCapSuspended(bool pIsSuspended);

protected:
    bool useSystemTime;

    // Final destruction only: the subclass must first stop all event sources.
    // Hand affinity back to the calling owner, then join and dispose the worker.
    // Normal stop() deliberately leaves the worker available for start().
    bool finishWorkerForDestruction();
    // Worker-only final handoff. No GUI wait/join; finished deletes the QThread later.
    bool handoffWorkerForDestruction(QThread* owner);

    /**************************************************************/
    /***********     protected interface to implement       *******/
    /**************************************************************/

    /**
     * @brief starts the device
     */
    virtual void piStarted() = 0;

    /**
     * @brief stops the device
     */
    virtual void piStop() = 0;

    /**
     * @brief piSetBusSettings
     * @param pBusIdx: the index of the bus for which settings have to be set
     * @param pBus: the settings to set
     */
    virtual void piSetBusSettings(int pBusIdx, CANBus pBus) = 0;

    /**
     * @brief piGetBusSettings
     * @param pBusIdx: the index of the bus for which settings have to be retrieved
     * @param pBus: the CANBus struct to fill with information
     * @return true if operation succeeds, false if pBusIdx is invalid or bus has not been configured yet
     */
    virtual bool piGetBusSettings(int pBusIdx, CANBus& pBus) = 0;

    /**
     * @brief suspends/restarts data capture
     * @param pSuspend: suspends capture if true else restarts it
     * @note the caller will not access the queue when capture is suspended, so it is safe for callee to flush the queue
     */
    virtual void piSuspend(bool pSuspend) = 0;

    /**
     * @brief provides device with the frame to send
     * @param pFrame: the frame to send
     * @return false if parameter is invalid (bus id for instance)
     */
    virtual bool piSendFrame(const CommFrame&) = 0;

    /**
     * @brief provides device with a list of frames to send
     * @param pFrame: the list of frames to send
     * @return false if parameter is invalid (bus id for instance)
     * @note implementing this function is optional
     */
    virtual bool piSendFrames(const QList<CommFrame>&);

private:
    LFQueue<CommFrame>   mQueue;
    const QString       mPort;
    const QString       mDriver;
    const CANCon::type  mType;
    bool                mIsCapSuspended;
    QAtomicInt          mStatus;
    bool                mStarted;
    QThread*            mThread_p;
    // Protects mTargettedFrames across the worker-thread reader (checkTargettedFrame)
    // and the main-thread writers (add/removeTargettedFrame).
    QMutex              mTargettedMutex;
};

#endif // CANCONNECTION_H
