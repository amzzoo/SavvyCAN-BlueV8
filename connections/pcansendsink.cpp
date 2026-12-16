#include "pcansendsink.h"
#include <QScopeGuard>

#include <QDateTime>
#include <QElapsedTimer>
#include <QSettings>
#include <algorithm>
#include <cmath>

namespace {
qint64 monotonicMs()
{
    static QElapsedTimer clock = [] { QElapsedTimer t; t.start(); return t; }();
    return clock.elapsed();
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
    s.recordQueue = std::clamp(s.recordQueue, MinRecordQueue, MaxRecordQueue);
    s.deliveryBuffer = std::clamp(s.deliveryBuffer, MinDeliveryBuffer, MaxDeliveryBuffer);
    s.ackErrorStop = std::clamp(s.ackErrorStop, MinAckErrorStop, MaxAckErrorStop);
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
    s.stopOnUnknown = q.value("ActiveSend/StopOnUnknown", d.stopOnUnknown).toBool();
    s.recordQueue = q.value("ActiveSend/RecordQueue", d.recordQueue).toInt();
    s.deliveryBuffer = q.value("ActiveSend/DeliveryBuffer", d.deliveryBuffer).toInt();
    s.ackErrorStop = q.value("ActiveSend/AckErrorStop", d.ackErrorStop).toInt();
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
    q.setValue("ActiveSend/StopOnUnknown", s.stopOnUnknown);
    q.setValue("ActiveSend/RecordQueue", s.recordQueue);
    q.setValue("ActiveSend/DeliveryBuffer", s.deliveryBuffer);
    q.setValue("ActiveSend/AckErrorStop", s.ackErrorStop);
}

PcanSendSink::PcanSendSink(Mode mode, const Settings& settings, int recordCloseWaitMs)
    : nowMs(monotonicMs), mMode(mode), mSettings(settings.clamped()),
      mRecord(std::make_unique<JsonlLog>(recordFileName(), mSettings.recordQueue, recordCloseWaitMs))
{
}

void PcanSendSink::setWake(std::function<void(int)> wake)
{
    QMutexLocker lock(&mMutex);
    mWake = std::move(wake);
    mWakePending = false;
}

int PcanSendSink::effectiveRate() const
{
    return mSettings.maxFramesPerSecond;
}

int PcanSendSink::effectiveBurst() const
{
    return mSettings.maxFramesPerSecond; // a 1 s burst
}

bool PcanSendSink::Bucket::take(qint64 now, int rate, int burst, int* waitMs)
{
    if (rate <= 0) { if (waitMs) *waitMs = 0; return true; } // 0: unlimited (issue #4 7535146172)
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
        if (!mReceived.isEmpty() || !mResults.isEmpty() || !mConfirmations.isEmpty()) now = deliveryWake();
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
    // Issue #19 round 2: a driver result is never dropped (one per frame written, which the send rate
    // bounds): a request whose result was lost would wait for it until replaced. Only received frames
    // are bounded by the delivery buffer.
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
    delivery.confirmations.swap(mConfirmations);
    delivery.sent.swap(mSent);
    mDeliveryPending = false;
    return delivery;
}

void PcanSendSink::offer(const CommFrame& frame)
{
    std::function<void()> wake;
    {
        QMutexLocker lock(&mMutex);
        ++mCounters.received;
        if (mReceived.size() >= mSettings.deliveryBuffer) {
            if (++mCounters.receiveDropped == 1)
                addRecord(&frame, 0, 0, QStringLiteral("receive delivery full (%1 frames waiting): received frames "
                                                       "not given to the diagnostic windows are counted as receiveDropped").arg(mSettings.deliveryBuffer));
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
    // Issue #18 7586310248 (audit): state is a snapshot. The overdue call may have returned since, and
    // the next frame's call begun: only a frame still in flight and out of the queue at least as long
    // as the timeout can be the overdue call's (its driver call began after it left the queue).
    const auto overdue = [this] {
        return mInFlight != 0 && nowMs() - mInFlightSinceMs >= qint64(mSettings.writeTimeoutMs);
    };
    if (!mSettings.stopOnUnknown) {
        // Issue #4 7535146172 part 2, "Stop sending after UNKNOWN" off: the call is still UNKNOWN
        // and its frame is never resent, but sending stays open; the frames behind it go out once
        // the call returns (its late result is recorded as below). Returns false: no stop.
        std::function<void()> wake;
        {
            QMutexLocker lock(&mMutex);
            if (!overdue() || mInFlight == mUnknownInFlight) return false; // marked once per call
            mUnknownInFlight = mInFlight;
            ++mCounters.unknown;
            mCounters.lastResult = QStringLiteral("UNKNOWN: CAN_Write did not return within %1 ms; not resent, sending goes on "
                                                  "(Stop sending after UNKNOWN is off)").arg(mSettings.writeTimeoutMs);
            addRecord(nullptr, 0, 0, mCounters.lastResult);
            wake = pushResult(mInFlight, CANConnection::TransmitState::Unknown, mCounters.lastResult);
        }
        if (wake) wake();
        return false;
    }
    std::function<void()> wake;
    {
        QMutexLocker lock(&mMutex);
        if (!overdue() || mUnknown.exchange(true)) return false;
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
                mInFlightSinceMs = nowMs();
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
    return {mSettings.retries, mSettings.backoffMs, mSettings.writeTimeoutMs, mSettings.ackErrorStop};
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
    const bool lateUnknown = mUnknown.load() || (ticket != 0 && ticket == mUnknownInFlight);
    if (lateUnknown && outcome.attempts > 0) {
        mUnknownInFlight = 0;
        // UNKNOWN is marked only while a driver call is running. With the stop on it closes sending,
        // so the only frame finishing after it is that call; with the stop off, mUnknownInFlight
        // names it. Either way: record its late result, resend nothing.
        if (outcome.result == R::Accepted) {
            ++mCounters.lateAccepted;
            awaitEcho(ticket, frame);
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
        awaitEcho(ticket, frame);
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

void PcanSendSink::awaitEcho(quint64 ticket, const CommFrame& frame)
{
    if (int(mUnconfirmed.size()) >= MaxUnconfirmed) { // no echo for this long: never one, keep the bound
        mUnconfirmed.pop_front();
        ++mCounters.echoMissing;
    }
    mUnconfirmed.push_back({ticket, quint32(frame.frameId()), frame.hasExtendedFrameFormat(), frame.payload()});
}

bool PcanSendSink::echoed(const CommFrame& echo)
{
    std::function<void()> wake;
    auto deliver = qScopeGuard([&] { if (wake) wake(); }); // after the lock below is released
    QMutexLocker lock(&mMutex);
    const int look = std::min(int(mUnconfirmed.size()), int(EchoSearch));
    for (int i = 0; i < look; ++i) {
        const Unconfirmed& sent = mUnconfirmed[size_t(i)];
        if (sent.id != quint32(echo.frameId()) || sent.extended != echo.hasExtendedFrameFormat() || sent.data != echo.payload())
            continue;
        const quint64 ticket = sent.ticket;
        mCounters.echoMissing += quint64(i); // the driver echoes in sending order: these were passed
        mUnconfirmed.erase(mUnconfirmed.begin(), mUnconfirmed.begin() + i + 1);
        ++mCounters.confirmed;
        if (mSent.size() < mSettings.deliveryBuffer) {
            CommFrame own = echo;
            own.setReceived(false);
            mSent.append(own);
            wake = deliveryWake();
        }
        if (ticket) {
            if (mConfirmations.size() >= mSettings.deliveryBuffer) ++mCounters.confirmationsDropped;
            else {
                mConfirmations.append({ticket, echo.timeStamp().microSeconds()});
                if (!wake) wake = deliveryWake();
            }
        }
        return true;
    }
    ++mCounters.echoUnmatched;
    return false;
}

void PcanSendSink::stopSending(const QString& why)
{
    {
        QMutexLocker lock(&mMutex);
        addRecord(nullptr, 0, 0, why);
    }
    close(why);
}

QString PcanSendSink::modeName(Mode mode)
{
    (void)mode;
    return QStringLiteral("send");
}

QString PcanSendSink::sessionMode() const
{
    return QStringLiteral("active Classic CAN send session: the frames the JS logic sends (Send frames)");
}

void PcanSendSink::addRecord(const CommFrame* frame, int attempts, quint32 status, const QString& result)
{
    // Into the record's bounded queue; never waits for the disk (issue #4 7536403933).
    QJsonObject r{{"type", "record"}, {"utc", QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs)},
                  {"attempts", attempts}, {"status", QStringLiteral("0x%1").arg(status, 0, 16)}, {"result", result}};
    if (frame) {
        r.insert("id", QStringLiteral("0x%1").arg(frame->frameId(), 0, 16));
        r.insert("extended", frame->hasExtendedFrameFormat());
        r.insert("data", QString::fromLatin1(frame->payload().toHex(' ')));
    }
    mRecord->add(std::move(r));
}

QJsonObject PcanSendSink::header() const
{
    return {
        {"schema", 2},
        {"tool", "BlueV8 send session record (issue #4 7511654223, 7536403933)"},
        {"mode", modeName(mMode)},
        {"session_mode", sessionMode()},
        {"settings", QJsonObject{{"retries", mSettings.retries}, {"backoff_ms", mSettings.backoffMs},
                                 {"write_timeout_ms", mSettings.writeTimeoutMs}, {"queue_capacity", mSettings.queueCapacity},
                                 {"max_frames_per_second", mSettings.maxFramesPerSecond},
                                 {"stop_on_unknown", mSettings.stopOnUnknown}, {"record_queue", mSettings.recordQueue},
                                 {"delivery_buffer", mSettings.deliveryBuffer}, {"ack_error_stop", mSettings.ackErrorStop},
                                 {"effective_frames_per_second", effectiveRate()}, {"effective_burst", effectiveBurst()}}},
        {"rate_rule", "the effective rate and burst bound both admission and the CAN_Write calls: a frame admitted while the device worker was busy waits in the queue for its turn (counted as write_waits) and is not sent with the backlog at once"},
        {"retry_rule", "only PCAN_ERROR_QXMTFULL / PCAN_ERROR_XMTFULL (driver did not take the frame); a call that does not return is UNKNOWN and never resent"},
        {"confirm_rule", "an accepted frame is confirmed sent on the bus when the driver's echo of it comes back (PCAN_ALLOW_ECHO_FRAMES); ack_error_stop transmit ACK errors in a row without an echo between them close sending and stop the session (issue #17)"},
        {"receive_rule", "every received frame of the session goes to the diagnostic windows through this session, not the display queue (display pause or overflow does not drop it); overflow of the bounded delivery is counted as receive_dropped"},
        {"note", "one JSON object per line: this header, a record line for each noteworthy frame result (refused, retried, failed, not sent, UNKNOWN) in seq order (a gap in seq is a record dropped because the queue was full; an overflow line says how many), and once the session ended a final line with the send counters and the diagnostics.jsonl summary"},
    };
}

QJsonObject PcanSendSink::summary() const
{
    QMutexLocker lock(&mMutex);
    const Counters& c = mCounters;
    return {
        {"counters", QJsonObject{{"submitted", qint64(c.submitted)}, {"queued", qint64(c.queued)}, {"refused", qint64(c.rejected)},
                                 {"queue_full", qint64(c.queueFull)}, {"rate_limited", qint64(c.rateLimited)},
                                 {"after_close", qint64(c.closed)}, {"accepted", qint64(c.accepted)},
                                 {"accepted_after_retry", qint64(c.acceptedAfterRetry)}, {"retries", qint64(c.retries)},
                                 {"failed", qint64(c.failed)}, {"not_sent", qint64(c.notSent)}, {"unknown", qint64(c.unknown)},
                                 {"late_accepted", qint64(c.lateAccepted)}, {"late_failed", qint64(c.lateFailed)},
                                 {"received", qint64(c.received)}, {"receive_dropped", qint64(c.receiveDropped)},
                                 {"results_dropped", qint64(c.resultsDropped)}, {"write_waits", qint64(c.writeWaits)},
                                 // Issue #17: echo confirmation (sent on the bus)
                                 {"confirmed", qint64(c.confirmed)}, {"echo_missing", qint64(c.echoMissing)},
                                 {"echo_unmatched", qint64(c.echoUnmatched)},
                                 {"confirmations_dropped", qint64(c.confirmationsDropped)}}},
        {"last_status", QStringLiteral("0x%1").arg(c.lastStatus, 0, 16)},
        {"last_result", c.lastResult},
        {"closed", mClosed.load()},
    };
}

bool PcanSendSink::openRecord(const QString& sessionDirectory, QString* error)
{
    if (sessionDirectory.isEmpty()) { if (error) *error = QStringLiteral("no session folder"); return false; }
    return mRecord->open(sessionDirectory, header(), error);
}

void PcanSendSink::finishRecord(const QString& reason, const QJsonObject& diagnostics)
{
    QJsonObject fields = summary();
    if (!diagnostics.isEmpty()) fields.insert("diagnostics", diagnostics);
    mRecord->finish(reason, fields);
}
