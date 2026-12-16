#pragma once
// Issue #4 7511654223: the one shared transmit path for manual sending and diagnostics on
// PCAN. It is an ActiveLiveInputSink, so it runs on the existing active PCAN session (its
// Start/Stop, single-session lock, device worker, CAN_Write and event log); it adds a bounded
// queue, a rate guard (0 = unlimited) and per-frame write records (send-session.jsonl). The existing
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
#include <memory>
#include "canconnection.h"
#include "jsonllog.h"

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
        int queueCapacity = 256;      // frames waiting for the device worker; 16 to 1,000,000 (#4 7537201658)
        int maxFramesPerSecond = 0;   // admission and driver-call rate (1 s burst); 0 = unlimited; at most 10000
        // Issue #4 7535146172 part 2: the former fixed values, now settings (defaults unchanged).
        bool stopOnUnknown = true;    // UNKNOWN closes sending and stops the session; off: the frame is
                                      // still never resent, later frames go out once the call returns
        // Issue #4 7536403933: noteworthy-frame records waiting for the send-session.jsonl writer;
        // a full queue drops (counted, an "overflow" line), so a slow disk never holds the capture back.
        int recordQueue = JsonlLog::DefaultQueueCapacity;
        int deliveryBuffer = 8192;    // received frames / send results waiting for the diagnostic windows
        // Issue #17: this many transmit ACK errors in a row (no echo of a sent frame between them)
        // stop the session: sending closes and the channel is released, which ends the controller's
        // resending of the frame nobody acknowledges. 1 to 10000 (about 3 s of resending at 500 kbit/s).
        int ackErrorStop = 100;
        // Issue #4 7535146172: no upper limits (the old ones were the former fixed values).
        static constexpr int NoMax = std::numeric_limits<int>::max();
        static constexpr int MinRetries = 0, MaxRetries = NoMax, MinBackoffMs = 1, MaxBackoffMs = NoMax,
            MinWriteTimeoutMs = 50, MaxWriteTimeoutMs = NoMax, MinQueue = 16, MaxQueue = 1000000,
            MinRate = 0, MaxRate = 10000 /* issue #4 7536403933 */, MinRecordQueue = 16, MaxRecordQueue = NoMax, MinDeliveryBuffer = 16,
            MaxDeliveryBuffer = 1000000, // the two frame queues: at most 1,000,000 (#4 7537201658)
            MinAckErrorStop = 1, MaxAckErrorStop = 10000; // issue #17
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
        // Issue #17: accepted frames whose echo came back (sent on the bus); accepted frames passed
        // by a later frame's echo or dropped from the bounded wait (no echo seen); echoes that
        // matched no waiting frame; confirmations the delivery had no room for.
        quint64 confirmed = 0, echoMissing = 0, echoUnmatched = 0, confirmationsDropped = 0;
        quint32 lastStatus = 0;
        QString lastResult, lastRejection;
    };

    // One noteworthy frame result: refused, retried, failed, not sent or UNKNOWN. Plain first-try
    // acceptances are only counted. Each is a line of send-session.jsonl, through a queue of
    // Settings::recordQueue entries: when the disk does not keep up, more are dropped and counted.
    // recordCloseWaitMs: how long destroying an unfinished record waits for its writer.
    PcanSendSink(Mode mode, const Settings& settings, int recordCloseWaitMs = JsonlLog::DefaultCloseWaitMs);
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
    // Issue #4 7536403933: send-session.jsonl in the session folder, the session's noteworthy frame
    // results (refused, retried, failed, not sent, UNKNOWN), appended as they happen by its own
    // writer thread (JsonlLog; only new lines, never the whole file again): a header (mode,
    // settings, rules), a "record" line for each, and a final line with summary() and
    // "diagnostics", the summary of the session's diagnostics.jsonl (issue #4 7516969432: where
    // the requests and answers are and whether that record is complete). Records made before
    // openRecord wait in the record's queue.
    static QString recordFileName() { return QStringLiteral("send-session.jsonl"); }
    const JsonlLog& record() const { return *mRecord; }
    JsonlLog& record() { return *mRecord; }
    QJsonObject header() const;  // mode, settings and rules
    QJsonObject summary() const; // counters, last status and result, closed
    bool openRecord(const QString& sessionDirectory, QString* error = nullptr); // GUI thread, once
    // Issue #19 item 6: the folder its connection made for its session (any thread), for a window
    // that did not see the session active (it started and ended between two of its ticks).
    void setSessionFolder(const QString& folder) { QMutexLocker lock(&mMutex); mSessionFolder = folder; }
    QString sessionFolder() const { QMutexLocker lock(&mMutex); return mSessionFolder; }
    // Any thread, once the session has ended: the final line gets summary() and the diagnostics summary.
    void finishRecord(const QString& reason, const QJsonObject& diagnostics = QJsonObject());

    // Issue #4 audit 7514603428: what the owner's GUI thread hands to the protocol handlers,
    // independent of the display queue (paused or full display never drops it): every frame
    // the session received, and the final state of every ticket. Bounded; overflow is counted
    // (received frames: receiveDropped, a record on the first). The wake runs on the reader or
    // device thread at most once until takeDelivery is called.
    struct Delivery
    {
        QVector<CommFrame> frames;
        QList<CANConnection::SendTicket> results;
        QList<SendConfirmation> confirmations; // issue #17: after results, before frames
        QVector<CommFrame> sent; // issue #22 7786569171: the frames confirmed, for the frame table only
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
    // Issue #17: the echo is matched to the oldest accepted frames waiting for theirs (the driver
    // sends in order; the first EchoSearch are looked at). Earlier ones it passes are counted as
    // echoMissing. At most MaxUnconfirmed wait; the oldest goes first (echoMissing).
    bool echoed(const CommFrame& echo) override;
    void stopSending(const QString& why) override; // a record line, then close(why)
    static constexpr int EchoSearch = 16, MaxUnconfirmed = 32768;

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
    void awaitEcho(quint64 ticket, const CommFrame& frame); // under mMutex

    const Mode mMode;
    const Settings mSettings;
    QString mScenario; // GUI thread, before the session starts
    mutable QMutex mMutex;
    QString mSessionFolder;
    struct Pending { CommFrame frame; quint64 ticket = 0; };
    std::deque<Pending> mQueue;
    quint64 mInFlight = 0; // ticket the device worker is writing
    qint64 mInFlightSinceMs = 0; // when it left the queue (nowMs), before its driver call began
    quint64 mUnknownInFlight = 0; // stopOnUnknown off: the ticket marked UNKNOWN, until its call returns
    QVector<CommFrame> mReceived;
    QList<CANConnection::SendTicket> mResults;
    QList<SendConfirmation> mConfirmations;
    QVector<CommFrame> mSent; // at most the delivery buffer; only shown, so more are left out uncounted
    struct Unconfirmed { quint64 ticket = 0; quint32 id = 0; bool extended = false; QByteArray data; };
    std::deque<Unconfirmed> mUnconfirmed; // accepted, echo still to come (device worker)
    std::function<void()> mDeliveryWake;
    bool mDeliveryPending = false;
    Counters mCounters;
    const std::unique_ptr<JsonlLog> mRecord; // send-session.jsonl
    std::function<void(int)> mWake;
    bool mWakePending = false;
    Bucket mAdmission, mWrites; // under mMutex
    std::atomic<bool> mClosed{false}, mUnknown{false};
};
