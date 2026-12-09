#pragma once
// Issue #4 7511654223: the one shared transmit path for manual sending and diagnostics on
// PCAN. It is an ActiveLiveInputSink, so it runs on the existing active PCAN session (its
// Start/Stop, single-session lock, device worker, CAN_Write and event log); it adds a bounded
// queue, a rate guard (0 = unlimited) and per-frame write records. The existing
// frame sender, ISO-TP, UDS and OBD-II windows reach it through CANConnection::sendFrame.
#include <QJsonObject>
#include <QList>
#include <QMutex>
#include <QString>
#include <QVector>
#include <atomic>
#include <deque>
#include <functional>
#include <limits>
#include "canconnection.h"

class PcanSendSink final : public CANConnection::ActiveLiveInputSink
{
public:
    enum class Mode {
        // Issue #4 7534909702: one admission, any valid Classic CAN data frame (the read-only
        // vehicle mode and its list were removed, 7535146172). Recorded as "send".
        IsolatedBench,
    };
    enum class Submit { Queued, Closed, Rejected, QueueFull, RateLimited };

    // Advanced settings (QSettings group "ActiveSend"). clamped() enforces the lower bounds only.
    struct Settings
    {
        int retries = 3;              // extra CAN_Write calls, only after "transmit queue/buffer full"; at least 0
        int backoffMs = 10;           // wait before each retry, ms; at least 1
        int writeTimeoutMs = 500;     // a CAN_Write call running longer is UNKNOWN, ms; at least 50
        int queueCapacity = 256;      // frames waiting for the device worker; at least 16, no upper limit
        int maxFramesPerSecond = 0;   // admission and driver-call rate (1 s burst); 0 = unlimited
        // Issue #4 7535146172 part 2: the former fixed values, now settings (defaults unchanged).
        bool stopOnUnknown = true;    // UNKNOWN closes sending and stops the session; off: the frame is
                                      // still never resent, later frames go out once the call returns
        int recordLimit = 1000;       // noteworthy-frame records kept for send-session.json; later ones counted
        int deliveryBuffer = 8192;    // received frames / send results waiting for the diagnostic windows
        // Issue #4 7535146172: no upper limits (the old ones were the former fixed values).
        static constexpr int NoMax = std::numeric_limits<int>::max();
        static constexpr int MinRetries = 0, MaxRetries = NoMax, MinBackoffMs = 1, MaxBackoffMs = NoMax,
            MinWriteTimeoutMs = 50, MaxWriteTimeoutMs = NoMax, MinQueue = 16, MaxQueue = NoMax,
            MinRate = 0, MaxRate = NoMax, MinRecordLimit = 0, MaxRecordLimit = NoMax, MinDeliveryBuffer = 16,
            MaxDeliveryBuffer = NoMax;
        Settings clamped() const;
        static Settings load();  // QSettings, clamped
        void save() const;
    };

    struct Counters
    {
        quint64 submitted = 0, queued = 0, rejected = 0, queueFull = 0, rateLimited = 0, closed = 0;
        quint64 accepted = 0, acceptedAfterRetry = 0, retries = 0, failed = 0, notSent = 0;
        quint64 unknown = 0, lateAccepted = 0, lateFailed = 0;
        quint64 received = 0, receiveDropped = 0, resultsDropped = 0; // the delivery below
        quint64 writeWaits = 0; // times the device worker held a queued frame back for the rate limit
        quint32 lastStatus = 0;
        QString lastResult, lastRejection;
    };

    // One noteworthy frame result: refused, retried, failed, not sent or UNKNOWN. Plain first-try
    // acceptances are only counted. At most Settings::recordLimit are kept; later ones are counted as dropped.
    struct Record
    {
        QString utc;
        quint32 id = 0;
        bool extended = false;
        QByteArray data;
        int attempts = 0;
        quint32 status = 0;
        QString result;
    };
    // Per session, cumulative; past it records are only counted (records_dropped). Maintainer
    // 2026-12-08 (#4 7522881382): 1000, still bounded, no full per-frame writer.

    PcanSendSink(Mode mode, const Settings& settings);
    static QString modeName(Mode mode);

    Mode mode() const { return mMode; }
    Settings settings() const { return mSettings; }
    // Issue #4 7533294804: the capture scenario of a session started by Start Capture, the name
    // of its folder's TRC files (empty: "SendSession"). Set before startSendSession.
    void setScenario(const QString& scenario) { mScenario = scenario; }
    QString scenario() const { return mScenario; }

    // Any thread, never blocks: admits frames or says why not. Rejected frames are not queued.
    // A queued frame gets a process-wide ticket id (*ticket); its final state is delivered
    // with that id (takeDelivery).
    Submit submit(const CommFrame& frame, quint64* ticket = nullptr);
    // As submit for each frame, admitted under one lock with one wake after all of them, so the
    // device worker never starts on the first before the rest are admitted. True if all queued.
    bool submitAll(const QList<CommFrame>& frames);

    // Owner (any thread): wake the device worker when frames are queued, delayMs 0, at most once
    // per queued batch until the worker drains it. Issue #10: flushOutputs also calls it, on the
    // device thread, with delayMs > 0 when the next frame must wait for the rate limit; the
    // owner then calls flushOutputs again after that many ms.
    void setWake(std::function<void(int delayMs)> wake);
    // Closes admission for good: Stop, session end or UNKNOWN. Queued frames are dropped
    // (counted as not sent).
    void close(const QString& why);
    bool isClosed() const { return mClosed.load(); }

    // Watchdog (GUI thread): when the active write has run for writeTimeoutMs or longer,
    // records UNKNOWN, closes admission and returns true (once per session).
    bool markUnknownIfOverdue(const CANConnection::CaptureControlState& state);
    bool unknownRecorded() const { return mUnknown.load(); }

    Counters counters() const;
    QList<Record> records() const;
    // Mode, settings, counters and records as JSON; writeReport saves it as send-session.json in
    // the session folder (GUI thread, at Stop and while running). "diagnostics" (issue #4
    // 7516969432) is the summary of the session's diagnostics.jsonl: where the requests and
    // answers are and whether that record is complete; its entries are not repeated here.
    QJsonObject report() const;
    bool writeReport(const QString& sessionDirectory, QString* error = nullptr,
                     const QJsonObject& diagnostics = QJsonObject()) const;

    // Issue #4 audit 7514603428: what the owner's GUI thread hands to the protocol handlers,
    // independent of the display queue (paused or full display never drops it): every frame
    // the session received, and the final state of every ticket. Bounded; overflow is counted
    // (received frames: receiveDropped, a record on the first). The wake runs on the reader or
    // device thread at most once until takeDelivery is called.
    struct Delivery
    {
        QVector<CommFrame> frames;
        QList<CANConnection::SendTicket> results;
    };
    void setDeliveryWake(std::function<void()> wake);
    Delivery takeDelivery();

    // ActiveLiveInputSink
    void offer(const CommFrame& frame) override; // reader thread: into the delivery above
    bool writesAllowed() const override { return !mClosed.load(); }
    void flushOutputs(const std::function<CANConnection::LiveWriteResult(const CommFrame&)>& write) override;
    CANConnection::LiveWritePolicy writePolicy() const override;
    QString sessionMode() const override;
    void writeFinished(const CommFrame& frame, const CANConnection::LiveWriteOutcome& outcome) override;

    // For tests: a monotonic ms clock that can be replaced.
    std::function<qint64()> nowMs;

private:
    // A token bucket. take() is true and uses a token if one is there at now; otherwise it says
    // in *waitMs when the next one is.
    struct Bucket
    {
        double tokens = 0;
        qint64 atMs = -1;
        bool take(qint64 now, int rate, int burst, int* waitMs = nullptr);
    };
public:
    // Settings::maxFramesPerSecond with a 1 s burst; 0: unlimited (issue #4 7535146172).
    // The limit this session applies, rate a second and the largest burst: to admission (submit)
    // and, issue #10, to the driver calls (flushOutputs), so a backlog the device worker sends
    // late still reaches the bus within it.
    int effectiveRate() const;
    int effectiveBurst() const;
private:
    Submit submitLocked(const CommFrame& frame, quint64* ticket, std::function<void()>& wake); // under mMutex
    // Under mMutex; returns the wake to call after unlocking (empty if already pending).
    std::function<void()> pushResult(quint64 id, CANConnection::TransmitState state, const QString& detail);
    std::function<void()> deliveryWake(); // under mMutex
    void addRecord(const CommFrame* frame, int attempts, quint32 status, const QString& result); // under mMutex

    const Mode mMode;
    const Settings mSettings;
    QString mScenario; // GUI thread, before the session starts
    mutable QMutex mMutex;
    struct Pending { CommFrame frame; quint64 ticket = 0; };
    std::deque<Pending> mQueue;
    quint64 mInFlight = 0; // ticket the device worker is writing
    quint64 mUnknownInFlight = 0; // stopOnUnknown off: the ticket marked UNKNOWN, until its call returns
    QVector<CommFrame> mReceived;
    QList<CANConnection::SendTicket> mResults;
    std::function<void()> mDeliveryWake;
    bool mDeliveryPending = false;
    Counters mCounters;
    QList<Record> mRecords;
    quint64 mDroppedRecords = 0;
    std::function<void(int)> mWake;
    bool mWakePending = false;
    Bucket mAdmission, mWrites; // under mMutex
    std::atomic<bool> mClosed{false}, mUnknown{false};
};
