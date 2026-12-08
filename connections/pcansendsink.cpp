#include "pcansendsink.h"
#include <QScopeGuard>

#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSaveFile>
#include <QSettings>
#include <algorithm>
#include <cmath>

namespace {
qint64 monotonicMs()
{
    static QElapsedTimer clock = [] { QElapsedTimer t; t.start(); return t; }();
    return clock.elapsed();
}

bool isDiagnosticRequestId(const CommFrame& frame)
{
    const quint32 id = frame.frameId();
    if (!frame.hasExtendedFrameFormat())
        return id == 0x7DF || (id >= 0x7E0 && id <= 0x7E7); // OBD-II / ISO 15765-4 11-bit requests
    return id == 0x18DB33F1 || (id & 0xFFFF00FFu) == 0x18DA00F1u; // 29-bit functional / physical from tester F1
}
} // namespace

PcanSendSink::Settings PcanSendSink::Settings::clamped() const
{
    Settings s = *this;
    s.retries = std::clamp(s.retries, MinRetries, MaxRetries);
    s.backoffMs = std::clamp(s.backoffMs, MinBackoffMs, MaxBackoffMs);
    s.writeTimeoutMs = std::clamp(s.writeTimeoutMs, MinWriteTimeoutMs, MaxWriteTimeoutMs);
    s.queueCapacity = std::clamp(s.queueCapacity, MinQueue, MaxQueue);
    s.maxFramesPerSecond = std::clamp(s.maxFramesPerSecond, MinRate, MaxRate);
    s.vehicleFramesPerSecond = std::clamp(s.vehicleFramesPerSecond, MinVehicleRate, MaxVehicleRate);
    s.vehicleBurst = std::clamp(s.vehicleBurst, MinVehicleBurst, MaxVehicleBurst);
    return s;
}

PcanSendSink::Settings PcanSendSink::Settings::load()
{
    QSettings q;
    const Settings d;
    Settings s;
    s.retries = q.value("ActiveSend/Retries", d.retries).toInt();
    s.backoffMs = q.value("ActiveSend/BackoffMs", d.backoffMs).toInt();
    s.writeTimeoutMs = q.value("ActiveSend/WriteTimeoutMs", d.writeTimeoutMs).toInt();
    s.queueCapacity = q.value("ActiveSend/QueueCapacity", d.queueCapacity).toInt();
    s.maxFramesPerSecond = q.value("ActiveSend/MaxFramesPerSecond", d.maxFramesPerSecond).toInt();
    s.vehicleFramesPerSecond = q.value("ActiveSend/VehicleFramesPerSecond", d.vehicleFramesPerSecond).toInt();
    s.vehicleBurst = q.value("ActiveSend/VehicleBurst", d.vehicleBurst).toInt();
    return s.clamped();
}

void PcanSendSink::Settings::save() const
{
    const Settings s = clamped();
    QSettings q;
    q.setValue("ActiveSend/Retries", s.retries);
    q.setValue("ActiveSend/BackoffMs", s.backoffMs);
    q.setValue("ActiveSend/WriteTimeoutMs", s.writeTimeoutMs);
    q.setValue("ActiveSend/QueueCapacity", s.queueCapacity);
    q.setValue("ActiveSend/MaxFramesPerSecond", s.maxFramesPerSecond);
    q.setValue("ActiveSend/VehicleFramesPerSecond", s.vehicleFramesPerSecond);
    q.setValue("ActiveSend/VehicleBurst", s.vehicleBurst);
}

PcanSendSink::PcanSendSink(Mode mode, const Settings& settings)
    : nowMs(monotonicMs), mMode(mode), mSettings(settings.clamped())
{
}

QString PcanSendSink::vehicleRejection(const CommFrame& frame)
{
    if (!frame.isValid() || frame.frameType() != CommFrame::CANDataFrame || frame.hasFlexibleDataRateFormat())
        return QStringLiteral("not a Classic CAN data frame");
    if (!isDiagnosticRequestId(frame))
        return QStringLiteral("ID 0x%1 is not a diagnostic request ID (0x7DF, 0x7E0-0x7E7, 0x18DB33F1, 0x18DAxxF1)")
            .arg(frame.frameId(), 0, 16);
    const QByteArray d = frame.payload();
    if (d.isEmpty() || d.size() > 8) return QStringLiteral("payload must be 1 to 8 bytes");
    const int type = quint8(d[0]) >> 4;
    if (type == 3) { // ISO-TP flow control from the tester, needed to read multi-frame answers
        if ((quint8(d[0]) & 0x0F) > 2) return QStringLiteral("invalid ISO-TP flow control status");
        return {};
    }
    if (type != 0) return QStringLiteral("only single-frame requests are allowed (multi-frame requests are not checked as read-only)");
    const int length = quint8(d[0]) & 0x0F;
    if (length < 1 || length > 7 || d.size() < length + 1) return QStringLiteral("invalid ISO-TP single frame length");
    const quint8 service = quint8(d[1]);
    const quint8 sub = length >= 2 ? quint8(d[2]) : 0;
    switch (service) {
    case 0x01: case 0x02: case 0x03: case 0x06: case 0x07: case 0x09: case 0x0A:
        return {}; // OBD-II read services (current data, freeze frame, DTCs, tests, vehicle info, permanent DTCs)
    case 0x22: case 0x19:
        return {}; // UDS ReadDataByIdentifier, ReadDTCInformation
    case 0x3E:
        if (length == 2 && (sub == 0x00 || sub == 0x80)) return {}; // TesterPresent
        return QStringLiteral("TesterPresent must be 3E 00 or 3E 80");
    case 0x10:
        if (length == 2 && (sub == 0x01 || sub == 0x81)) return {}; // default session only
        return QStringLiteral("only the default diagnostic session (10 01) is allowed");
    default:
        return QStringLiteral("service 0x%1 is not a read-only service (clearing, writing, routines, security access, "
                              "communication or I/O control are refused)").arg(service, 2, 16, QLatin1Char('0'));
    }
}

void PcanSendSink::setWake(std::function<void(int)> wake)
{
    QMutexLocker lock(&mMutex);
    mWake = std::move(wake);
    mWakePending = false;
}

int PcanSendSink::effectiveRate() const
{
    return mMode == Mode::VehicleReadOnly ? mSettings.vehicleFramesPerSecond : mSettings.maxFramesPerSecond;
}

int PcanSendSink::effectiveBurst() const
{
    return mMode == Mode::VehicleReadOnly ? mSettings.vehicleBurst : mSettings.maxFramesPerSecond; // bench: a 1 s burst
}

bool PcanSendSink::Bucket::take(qint64 now, int rate, int burst, int* waitMs)
{
    if (atMs < 0) tokens = burst;
    else if (now > atMs) tokens = std::min(double(burst), tokens + double(now - atMs) * rate / 1000.0);
    atMs = std::max(atMs, now);
    if (tokens >= 1.0) {
        tokens -= 1.0;
        return true;
    }
    if (waitMs) *waitMs = std::max(1, int(std::ceil((1.0 - tokens) * 1000.0 / rate)));
    return false;
}

namespace { std::atomic<quint64> gNextTicket{0}; }

void PcanSendSink::setDeliveryWake(std::function<void()> wake)
{
    std::function<void()> now;
    {
        QMutexLocker lock(&mMutex);
        mDeliveryWake = std::move(wake);
        mDeliveryPending = false;
        if (!mReceived.isEmpty() || !mResults.isEmpty()) now = deliveryWake();
    }
    if (now) now();
}

std::function<void()> PcanSendSink::deliveryWake()
{
    if (mDeliveryPending || !mDeliveryWake) return {};
    mDeliveryPending = true;
    return mDeliveryWake;
}

std::function<void()> PcanSendSink::pushResult(quint64 id, CANConnection::TransmitState state, const QString& detail)
{
    if (!id) return {};
    if (mResults.size() >= MaxResults) { ++mCounters.resultsDropped; return {}; }
    CANConnection::SendTicket result;
    result.id = id;
    result.state = state;
    result.detail = detail;
    mResults.append(result);
    return deliveryWake();
}

PcanSendSink::Delivery PcanSendSink::takeDelivery()
{
    QMutexLocker lock(&mMutex);
    Delivery delivery;
    delivery.frames.swap(mReceived);
    delivery.results.swap(mResults);
    mDeliveryPending = false;
    return delivery;
}

void PcanSendSink::offer(const CommFrame& frame)
{
    std::function<void()> wake;
    {
        QMutexLocker lock(&mMutex);
        ++mCounters.received;
        if (mReceived.size() >= MaxReceived) {
            if (++mCounters.receiveDropped == 1)
                addRecord(&frame, 0, 0, QStringLiteral("receive delivery full (%1 frames waiting): received frames "
                                                       "not given to the diagnostic windows are counted as receiveDropped").arg(MaxReceived));
        } else {
            mReceived.append(frame);
        }
        wake = deliveryWake();
    }
    if (wake) wake();
}

PcanSendSink::Submit PcanSendSink::submit(const CommFrame& frame, quint64* ticket)
{
    std::function<void()> wake;
    Submit result;
    {
        QMutexLocker lock(&mMutex);
        result = submitLocked(frame, ticket, wake);
    }
    if (wake) wake();
    return result;
}

bool PcanSendSink::submitAll(const QList<CommFrame>& frames)
{
    std::function<void()> wake;
    bool all = !frames.isEmpty();
    {
        QMutexLocker lock(&mMutex);
        for (const CommFrame& frame : frames) all = submitLocked(frame, nullptr, wake) == Submit::Queued && all;
    }
    if (wake) wake();
    return all;
}

PcanSendSink::Submit PcanSendSink::submitLocked(const CommFrame& frame, quint64* ticket, std::function<void()>& wake)
{
    if (ticket) *ticket = 0;
    {
        ++mCounters.submitted;
        if (mClosed.load()) { ++mCounters.closed; return Submit::Closed; }
        QString why;
        if (!frame.isValid() || frame.frameType() != CommFrame::CANDataFrame || frame.hasFlexibleDataRateFormat()
            || frame.payload().size() > 8 || frame.frameId() > (frame.hasExtendedFrameFormat() ? 0x1FFFFFFFu : 0x7FFu))
            why = QStringLiteral("not a valid Classic CAN data frame");
        else if (mMode == Mode::VehicleReadOnly)
            why = vehicleRejection(frame);
        if (!why.isEmpty()) {
            ++mCounters.rejected;
            mCounters.lastRejection = why;
            addRecord(&frame, 0, 0, QStringLiteral("refused: ") + why);
            return Submit::Rejected;
        }
        if (int(mQueue.size()) >= mSettings.queueCapacity) { ++mCounters.queueFull; return Submit::QueueFull; }
        if (!mAdmission.take(nowMs(), effectiveRate(), effectiveBurst())) { ++mCounters.rateLimited; return Submit::RateLimited; }
        Pending queued{frame, ++gNextTicket};
        queued.frame.setBus(0);
        mQueue.push_back(queued);
        if (ticket) *ticket = queued.ticket;
        ++mCounters.queued;
        if (!mWakePending && mWake) {
            mWakePending = true;
            wake = [w = mWake] { w(0); };
        }
    }
    return Submit::Queued;
}

void PcanSendSink::close(const QString& why)
{
    std::function<void()> wake;
    {
        QMutexLocker lock(&mMutex);
        if (mClosed.exchange(true)) return;
        mCounters.notSent += mQueue.size();
        const QString detail = QStringLiteral("not sent: sending closed before the driver was called (%1)")
                                   .arg(why.isEmpty() ? QStringLiteral("UNKNOWN stop") : why);
        for (const Pending& pending : mQueue)
            if (auto w = pushResult(pending.ticket, CANConnection::TransmitState::NotSent, detail)) wake = w;
        mQueue.clear();
        if (!why.isEmpty() && !mUnknown.load()) mCounters.lastResult = why;
        mWake = nullptr;
    }
    if (wake) wake();
}

bool PcanSendSink::markUnknownIfOverdue(const CANConnection::CaptureControlState& state)
{
    if (mUnknown.load() || !state.activeWriteInFlight || state.operationAgeMs < mSettings.writeTimeoutMs)
        return false;
    if (mUnknown.exchange(true)) return false;
    std::function<void()> wake;
    {
        QMutexLocker lock(&mMutex);
        ++mCounters.unknown;
        mCounters.lastResult = QStringLiteral("UNKNOWN: CAN_Write did not return within %1 ms; not resent, sending closed")
                                   .arg(mSettings.writeTimeoutMs);
        addRecord(nullptr, 0, 0, mCounters.lastResult);
        wake = pushResult(mInFlight, CANConnection::TransmitState::Unknown, mCounters.lastResult);
    }
    if (wake) wake();
    close(QString());
    return true;
}

PcanSendSink::Counters PcanSendSink::counters() const
{
    QMutexLocker lock(&mMutex);
    return mCounters;
}

void PcanSendSink::flushOutputs(const std::function<CANConnection::LiveWriteResult(const CommFrame&)>& write)
{
    for (;;) {
        CommFrame frame;
        std::function<void(int)> later;
        int waitMs = 0;
        {
            QMutexLocker lock(&mMutex);
            if (mQueue.empty() || mClosed.load()) { mWakePending = false; return; }
            // Issue #10: the admission limit alone does not bound the bus. Frames admitted while
            // the device worker was busy would all reach the driver at once when it gets back to
            // the queue; the same limit therefore also applies here, to the driver calls. A frame
            // that must wait stays first in the queue (Stop still settles it as not sent) and the
            // owner calls again when it may go; mWakePending stays set until then.
            if (!mWrites.take(nowMs(), effectiveRate(), effectiveBurst(), &waitMs)) {
                ++mCounters.writeWaits;
                later = mWake;
                if (!later) mWakePending = false;
            } else {
                frame = mQueue.front().frame;
                mInFlight = mQueue.front().ticket;
                mQueue.pop_front();
            }
        }
        if (waitMs) {
            if (later) later(waitMs);
            return;
        }
        const quint64 ticket = mInFlight;
        const auto result = write(frame);
        // Issue #4 7522363555 item 4: a write that returned before calling the driver (Stop or a
        // failure came after this frame left the queue) did not call writeFinished. The frame is
        // then settled here, once, as not sent: it is no longer in the queue close() settles.
        std::function<void()> wake;
        {
            QMutexLocker lock(&mMutex);
            // Issue #10: no tokens build up while the driver call runs; a call that took long
            // may have put its frame on the bus only as it returned.
            mWrites.atMs = std::max(mWrites.atMs, nowMs());
            if (ticket && mInFlight == ticket) {
                mInFlight = 0;
                ++mCounters.notSent;
                const QString detail = QStringLiteral("not sent: sending closed before the driver was called");
                if (!mUnknown.load()) mCounters.lastResult = detail;
                wake = pushResult(ticket, CANConnection::TransmitState::NotSent, detail);
            }
        }
        if (wake) wake();
        if (result != CANConnection::LiveWriteResult::Accepted) return; // the session is failing or closing
    }
}

CANConnection::LiveWritePolicy PcanSendSink::writePolicy() const
{
    return {mSettings.retries, mSettings.backoffMs, mSettings.writeTimeoutMs};
}

void PcanSendSink::writeFinished(const CommFrame& frame, const CANConnection::LiveWriteOutcome& outcome)
{
    using R = CANConnection::LiveWriteResult;
    std::function<void()> wake;
    auto deliver = qScopeGuard([&] { if (wake) wake(); }); // after the lock below is released
    QMutexLocker lock(&mMutex);
    const quint64 ticket = mInFlight;
    mInFlight = 0;
    if (outcome.attempts > 1) mCounters.retries += quint64(outcome.attempts - 1);
    if (outcome.attempts > 0) mCounters.lastStatus = outcome.lastStatus;
    if (mUnknown.load() && outcome.attempts > 0) {
        // UNKNOWN is marked only while a driver call is running and closes sending, so the only
        // frame finishing after it is the call the watchdog gave up on: record it, send nothing.
        if (outcome.result == R::Accepted) {
            ++mCounters.lateAccepted;
            mCounters.lastResult = QStringLiteral("UNKNOWN resolved late: driver accepted the frame after %1 ms; not resent")
                                       .arg(outcome.longestCallMs);
        } else {
            ++mCounters.lateFailed;
            mCounters.lastResult = QStringLiteral("UNKNOWN resolved late: driver status 0x%1 after %2 ms; not resent")
                                       .arg(outcome.lastStatus, 0, 16).arg(outcome.longestCallMs);
        }
        addRecord(&frame, outcome.attempts, outcome.lastStatus, mCounters.lastResult);
        wake = pushResult(ticket, outcome.result == R::Accepted ? CANConnection::TransmitState::LateAccepted : CANConnection::TransmitState::LateFailed,
                          mCounters.lastResult);
        return;
    }
    switch (outcome.result) {
    case R::Accepted:
        ++mCounters.accepted;
        if (outcome.attempts > 1) ++mCounters.acceptedAfterRetry;
        mCounters.lastResult = outcome.attempts > 1 ? QStringLiteral("accepted after %1 attempts").arg(outcome.attempts)
                                                    : QStringLiteral("accepted");
        if (outcome.attempts > 1) addRecord(&frame, outcome.attempts, outcome.lastStatus, mCounters.lastResult);
        wake = pushResult(ticket, CANConnection::TransmitState::Accepted, mCounters.lastResult);
        break;
    case R::Failed:
        ++mCounters.failed;
        mCounters.lastResult = QStringLiteral("failed: driver status 0x%1 after %2 attempt(s); session stopped")
                                   .arg(outcome.lastStatus, 0, 16).arg(outcome.attempts);
        addRecord(&frame, outcome.attempts, outcome.lastStatus, mCounters.lastResult);
        wake = pushResult(ticket, CANConnection::TransmitState::Failed, mCounters.lastResult);
        break;
    case R::Closed:
        ++mCounters.notSent;
        if (!mUnknown.load())
            mCounters.lastResult = QStringLiteral("not sent: sending closed after %1 attempt(s)").arg(outcome.attempts);
        if (outcome.attempts > 0)
            addRecord(&frame, outcome.attempts, outcome.lastStatus,
                      QStringLiteral("not sent: sending closed after %1 attempt(s), each not taken by the driver").arg(outcome.attempts));
        wake = pushResult(ticket, CANConnection::TransmitState::NotSent,
                          QStringLiteral("not sent: sending closed after %1 attempt(s), none taken by the driver").arg(outcome.attempts));
        break;
    }
}

QString PcanSendSink::modeName(Mode mode)
{
    return mode == Mode::VehicleReadOnly ? QStringLiteral("vehicle-diagnostics-read-only") : QStringLiteral("isolated-bench");
}

QString PcanSendSink::sessionMode() const
{
    return mMode == Mode::VehicleReadOnly
        ? QStringLiteral("active Classic CAN send session: authorized vehicle diagnostics, read-only requests only")
        : QStringLiteral("active Classic CAN send session: isolated non-vehicle bench, raw frames and diagnostics");
}

void PcanSendSink::addRecord(const CommFrame* frame, int attempts, quint32 status, const QString& result)
{
    if (mRecords.size() >= MaxRecords) { ++mDroppedRecords; return; }
    Record r;
    r.utc = QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs);
    if (frame) { r.id = frame->frameId(); r.extended = frame->hasExtendedFrameFormat(); r.data = frame->payload(); }
    r.attempts = attempts;
    r.status = status;
    r.result = result;
    mRecords.append(r);
}

QList<PcanSendSink::Record> PcanSendSink::records() const
{
    QMutexLocker lock(&mMutex);
    return mRecords;
}

QJsonObject PcanSendSink::report() const
{
    QMutexLocker lock(&mMutex);
    const Counters& c = mCounters;
    QJsonArray records;
    for (const Record& r : mRecords)
        records.append(QJsonObject{{"utc", r.utc}, {"id", QStringLiteral("0x%1").arg(r.id, 0, 16)}, {"extended", r.extended},
                                   {"data", QString::fromLatin1(r.data.toHex(' '))}, {"attempts", r.attempts},
                                   {"status", QStringLiteral("0x%1").arg(r.status, 0, 16)}, {"result", r.result}});
    return {
        {"schema", 1},
        {"issue", "#4 7511654223"},
        {"mode", modeName(mMode)},
        {"session_mode", sessionMode()},
        {"settings", QJsonObject{{"retries", mSettings.retries}, {"backoff_ms", mSettings.backoffMs},
                                 {"write_timeout_ms", mSettings.writeTimeoutMs}, {"queue_capacity", mSettings.queueCapacity},
                                 {"max_frames_per_second", mSettings.maxFramesPerSecond},
                                 {"vehicle_frames_per_second", mSettings.vehicleFramesPerSecond},
                                 {"vehicle_burst", mSettings.vehicleBurst},
                                 {"effective_frames_per_second", effectiveRate()}, {"effective_burst", effectiveBurst()}}},
        {"rate_rule", "the effective rate and burst bound both admission and the CAN_Write calls: a frame admitted while the device worker was busy waits in the queue for its turn (counted as write_waits) and is not sent with the backlog at once"},
        {"retry_rule", "only PCAN_ERROR_QXMTFULL / PCAN_ERROR_XMTFULL (driver did not take the frame); a call that does not return is UNKNOWN and never resent"},
        {"counters", QJsonObject{{"submitted", qint64(c.submitted)}, {"queued", qint64(c.queued)}, {"refused", qint64(c.rejected)},
                                 {"queue_full", qint64(c.queueFull)}, {"rate_limited", qint64(c.rateLimited)},
                                 {"after_close", qint64(c.closed)}, {"accepted", qint64(c.accepted)},
                                 {"accepted_after_retry", qint64(c.acceptedAfterRetry)}, {"retries", qint64(c.retries)},
                                 {"failed", qint64(c.failed)}, {"not_sent", qint64(c.notSent)}, {"unknown", qint64(c.unknown)},
                                 {"late_accepted", qint64(c.lateAccepted)}, {"late_failed", qint64(c.lateFailed)},
                                 {"received", qint64(c.received)}, {"receive_dropped", qint64(c.receiveDropped)},
                                 {"results_dropped", qint64(c.resultsDropped)}, {"write_waits", qint64(c.writeWaits)}}},
        {"receive_rule", "every received frame of the session goes to the diagnostic windows through this session, not the display queue (display pause or overflow does not drop it); overflow of the bounded delivery is counted as receive_dropped"},
        {"last_status", QStringLiteral("0x%1").arg(c.lastStatus, 0, 16)},
        {"last_result", c.lastResult},
        {"closed", mClosed.load()},
        {"records", records},
        {"records_dropped", qint64(mDroppedRecords)},
    };
}

bool PcanSendSink::writeReport(const QString& sessionDirectory, QString* error, const QJsonObject& diagnostics) const
{
    if (sessionDirectory.isEmpty()) { if (error) *error = QStringLiteral("no session folder"); return false; }
    QSaveFile file(QDir(sessionDirectory).filePath(QStringLiteral("send-session.json")));
    QJsonObject content = report();
    if (!diagnostics.isEmpty()) content.insert("diagnostics", diagnostics);
    const QByteArray bytes = QJsonDocument(content).toJson();
    if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.commit()) {
        if (error) *error = file.errorString();
        return false;
    }
    return true;
}
