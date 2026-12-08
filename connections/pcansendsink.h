#pragma once
// Issue #4 7511654223: the one shared transmit path for manual sending and diagnostics on
// PCAN. It is an ActiveLiveInputSink, so it runs on the existing active PCAN session (its
// Start/Stop, single-session lock, device worker, CAN_Write and event log); it adds a bounded
// queue, a rate guard, the vehicle read-only policy and per-frame write records. The existing
// frame sender, ISO-TP, UDS and OBD-II windows reach it through CANConnection::sendFrame.
#include <QJsonObject>
#include <QList>
#include <QMutex>
#include <QString>
#include <QVector>
#include <atomic>
#include <deque>
#include <functional>
#include "canconnection.h"

class PcanSendSink final : public CANConnection::ActiveLiveInputSink
{
public:
    enum class Mode {
        IsolatedBench,   // non-vehicle bench: raw frames and diagnostic requests
        VehicleReadOnly, // authorized vehicle: only read-only diagnostic requests (see vehicleRejection)
    };
    enum class Submit { Queued, Closed, Rejected, QueueFull, RateLimited };

    // Advanced settings (QSettings group "ActiveSend"). Ranges are enforced by clamped();
    // fault stop, the bounded queue and the rate guard cannot be turned off.
    struct Settings
    {
        int retries = 3;              // extra CAN_Write calls, only after "transmit queue/buffer full"; 0..5
        int backoffMs = 10;           // wait before each retry, ms; 1..100
        int writeTimeoutMs = 500;     // a CAN_Write call running longer is UNKNOWN, ms; 50..5000
        int queueCapacity = 256;      // frames waiting for the device worker; 16..4096
        int maxFramesPerSecond = 200; // isolated bench: admission and driver-call rate (1 s burst); 1..2000
        // Vehicle read-only session (issue #4 7530183624): its own rate and burst, used as set.
        // The upper ends are the values docs/pcan-send-session.md "Vehicle rate limit" justifies.
        int vehicleFramesPerSecond = 50; // vehicle: admission and driver-call rate; 1..50
        int vehicleBurst = 10;           // vehicle: largest burst at once, frames; 1..10
        static constexpr int MinRetries = 0, MaxRetries = 5, MinBackoffMs = 1, MaxBackoffMs = 100,
            MinWriteTimeoutMs = 50, MaxWriteTimeoutMs = 5000, MinQueue = 16, MaxQueue = 4096,
            MinRate = 1, MaxRate = 2000, MinVehicleRate = 1, MaxVehicleRate = 50,
            MinVehicleBurst = 1, MaxVehicleBurst = 10;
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
    // acceptances are only counted. At most MaxRecords are kept; later ones are counted as dropped.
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
    static constexpr int MaxRecords = 1000;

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
    // Empty when frame may be sent in VehicleReadOnly mode, otherwise the reason it may not.
    static QString vehicleRejection(const CommFrame& frame);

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
    static constexpr int MaxReceived = 8192, MaxResults = 8192;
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
    // Issue #4 7530183624: a vehicle session applies Settings::vehicleFramesPerSecond and
    // vehicleBurst as set, a bench session maxFramesPerSecond with a 1 s burst; the bench rate
    // never reaches a vehicle session. Why the vehicle ranges: docs/pcan-send-session.md
    // "Vehicle rate limit".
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
