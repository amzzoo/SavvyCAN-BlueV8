#include "pcanbasicconnection.h"
#include "capturelocation.h"
#include "capturenaming.h"
#include "capturesettings.h"
#include "pcanruntime.h"
#include "pcansendsink.h"
#include "canconmanager.h"
#include "../bus_protocols/diagnosticids.h"
#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QLibrary>
#include <QStandardPaths>
#include <QUuid>
#include <QThread>
#include <QScopeGuard>
#include <QPointer>
#include <QRegularExpression>
#include <algorithm>
#ifdef Q_OS_WIN
#include <QWinEventNotifier>
#endif

namespace {
constexpr TPCANStatus lossBits = PCAN_ERROR_OVERRUN | PCAN_ERROR_QOVERRUN;
constexpr TPCANStatus busBits = PCAN_ERROR_ANYBUSERR;
// The TRC names come from the session's own ID (its UTC start), whatever its folder is called.
// Issue #16: of the scenario they keep at most room UTF-16 units (CaptureNaming::traceScenarioRoom:
// their paths stay within Windows' limits); with no room the prefix is the ID alone.
// savvycan-cap#2: the sink's Send Logic groups as session.json's send_logic_groups.
QJsonArray groupsRecord(const QList<CANConnection::LiveInputSink::GroupsOn>& groups)
{
    QJsonArray out;
    for (const auto& g : groups)
        out.append(QJsonObject{{"at", CaptureNaming::localIso(g.utc)}, {"on", QJsonArray::fromStringList(g.on)},
                               {"engaged", g.engaged}});
    return out;
}
QString tracePrefix(const QString& sessionId, const QString& scenario, int room = CaptureNaming::kMaxNameUnits)
{
    QString safe = scenario;
    for (qsizetype i = 0; i < safe.size(); ++i)
        if (safe[i].unicode() < 32 || QStringLiteral("<>:\"/\\|?*").contains(safe[i])) safe[i] = '_';
    while (safe.endsWith('.') || safe.endsWith(' ')) safe.chop(1);
    if (safe.isEmpty()) safe = QStringLiteral("Custom");
    safe = CaptureNaming::shortened(safe, room);
    while (safe.endsWith('.') || safe.endsWith(' ')) safe.chop(1);
    return sessionId.section('-', 0, 0) + '_' + (safe.isEmpty() ? QString() : safe + '_');
}
void finishTraceObservation(PcanHealth::TraceOperation& op, TPCANStatus status, DWORD value, bool readback)
{
    op.result = status; op.value = value; op.valueValid = readback && status == PCAN_ERROR_OK;
    op.monoMs = PcanHealth::nowMs(); op.completed = true;
}
TPCANBaudrate baudrate(int speed)
{
    switch (speed) {
    case 1000000: return PCAN_BAUD_1M;
    case 500000: return PCAN_BAUD_500K;
    case 250000: return PCAN_BAUD_250K;
    case 125000: return PCAN_BAUD_125K;
    case 100000: return PCAN_BAUD_100K;
    case 83333: return PCAN_BAUD_83K;
    case 50000: return PCAN_BAUD_50K;
    case 20000: return PCAN_BAUD_20K;
    case 10000: return PCAN_BAUD_10K;
    default: return 0;
    }
}
#ifdef Q_OS_WIN
class NativeApi final : public PCANBasicApi
{
    // Absolute path verified by PcanRuntime (issue #4 7522363555 item 7): the System32 copy
    // installed by PEAK Device Driver Setup, else one beside SavvyCAN.exe, either signed by
    // PEAK-System. Nothing is loaded when no file passed (the report's path then names the
    // file that failed). No PATH/current-directory DLL search.
    QLibrary dll{PcanRuntime::dll().problem == PcanRuntime::Problem::None ? PcanRuntime::dll().path : QString()};
    decltype(&CAN_Initialize) init = nullptr;
    decltype(&CAN_Uninitialize) uninit = nullptr;
    decltype(&CAN_Read) receive = nullptr;
    decltype(&CAN_Write) transmit = nullptr;
    decltype(&CAN_GetStatus) state = nullptr;
    decltype(&CAN_GetValue) getValue = nullptr;
    decltype(&CAN_SetValue) setValue = nullptr;
public:
    NativeApi() { resolve(); }
    bool reload() override {
        if (available()) return true;
        const auto report = PcanRuntime::dll();
        if (report.problem != PcanRuntime::Problem::None) return false;
        dll.setFileName(report.path);
        resolve();
        return available();
    }
    void resolve() {
        if (!dll.load()) return;
        init = reinterpret_cast<decltype(init)>(dll.resolve("CAN_Initialize"));
        uninit = reinterpret_cast<decltype(uninit)>(dll.resolve("CAN_Uninitialize"));
        receive = reinterpret_cast<decltype(receive)>(dll.resolve("CAN_Read"));
        transmit = reinterpret_cast<decltype(transmit)>(dll.resolve("CAN_Write"));
        state = reinterpret_cast<decltype(state)>(dll.resolve("CAN_GetStatus"));
        getValue = reinterpret_cast<decltype(getValue)>(dll.resolve("CAN_GetValue"));
        setValue = reinterpret_cast<decltype(setValue)>(dll.resolve("CAN_SetValue"));
    }
    bool available() const override { return init && uninit && receive && state && getValue && setValue; }
    QString loadError() const override {
        const auto report = PcanRuntime::dll();
        return report.problem != PcanRuntime::Problem::None ? PcanRuntime::describe(report)
            : "PCANBasic.dll: " + dll.errorString() + "; all six native exports required";
    }
    TPCANStatus initialize(TPCANHandle c, TPCANBaudrate b) override { return init(c,b,0,0,0); }
    TPCANStatus uninitialize(TPCANHandle c) override { return uninit(c); }
    TPCANStatus read(TPCANHandle c, TPCANMsg* m, TPCANTimestamp* t) override { return receive(c,m,t); }
    TPCANStatus status(TPCANHandle c) override { return state(c); }
    bool supportsWrite() const override { return transmit != nullptr; }
    TPCANStatus write(TPCANHandle c, TPCANMsg* m) override { return transmit(c,m); }
    TPCANStatus get(TPCANHandle c, TPCANParameter p, void* v, DWORD n) override { return getValue(c,p,v,n); }
    TPCANStatus set(TPCANHandle c, TPCANParameter p, void* v, DWORD n) override { return setValue(c,p,v,n); }
};
#endif
}

std::shared_ptr<PCANBasicApi> PcanRuntime::nativeApi()
{
#ifdef Q_OS_WIN
    return std::make_shared<NativeApi>();
#else
    return {};
#endif
}

PCANBasicConnection::PCANBasicConnection(QString port, int speed, QString root,
                                       std::shared_ptr<PCANBasicApi> api, int queueSize)
    : CANConnection(port, "PCAN-Basic native (passive)", CANCon::PCAN_BASIC, 0,
                    speed, false, 0, 1, queueSize, true, true, true),
      mApi(std::move(api)), mCaptureRoot(std::move(root))
{
#ifdef Q_OS_WIN
    if (!mApi) mApi = std::make_shared<NativeApi>();
#endif
}
CANConnection::CaptureControlState PCANBasicConnection::captureControlState() const
{
    CaptureControlState info;
    info.supported = true; info.active = getStatus() == CANCon::CONNECTED;
    info.failed = mFailure.load(); info.releaseUnknown = mReleaseUnknown.load();
    info.stopPending = mCaptureStopPending.load() || mTraceNamingPending.load() || (!info.active && !traceClosureSafe()); info.displayDropped = mDisplayDropped.load();
    info.stopInFlight = mStopInFlight.load();
    info.startInFlight = mStartInFlight.load(); info.startSucceeded = mStartSucceeded.load();
    info.retirementInFlight = mRetirementInFlight.load();
    info.liveInput = mLiveInput.load();
    info.jsInput = mCaptureJs.load();
    info.stopRequest = mStopRequest.load(); info.stopCompleted = mStopCompleted.load();
    info.startRequest = mStartRequest.load(); info.startCompleted = mStartCompleted.load();
    info.deviceReleased = mDeviceReleased.load(); info.diagnosticsComplete = mDiagnosticsComplete.load();
    info.traceClosure = mTraceClosure.load();
    info.retirementReady = mRetirementReady.load();
    info.busConfigured = mBusSettingsValid.load();
    info.busSettings = mBusData[0].mBus; // immutable requested PCAN settings
    info.namingPending = mTraceNamingPending.load();
    info.namingComplete = traceClosureSafe() && !mTraceNamingPending.load() && !mNamingInProgress.load();
    const auto now = PcanHealth::nowMs();
    if (info.stopInFlight) info.stopAgeMs = qMax<qint64>(0, now - mStopRequestedAt.load());
    if (info.startInFlight) info.startAgeMs = qMax<qint64>(0, now - mStartRequestedAt.load());
    const auto health = std::atomic_load(&mHealth); // lifetime survives worker session replacement
    info.health = healthSummary(health);
    {
        // Issue #4 7552123787 item 5: the existing reader counters and the ones it keeps for the
        // statistics. PCAN-Basic delivers no overload frames: overload stays -1 (N/A).
        auto& s = info.stats;
        const auto n = [&health](std::atomic<quint64> PcanHealth::State::*counter) {
            return health ? qint64(((*health).*counter).load()) : qint64(0);
        };
        s.session = health ? health->serial : 0;
        s.diagnosticRequestRx = n(&PcanHealth::State::diagnosticRequestRx); // issue #18
        s.diagnosticResponseRx = n(&PcanHealth::State::diagnosticResponseRx);
        s.diagnosticTx = n(&PcanHealth::State::diagnosticTx);
        s.remote = n(&PcanHealth::State::rtrFrames); s.error = n(&PcanHealth::State::errorFrames);
        s.echo = n(&PcanHealth::State::echoFrames); s.invalid = n(&PcanHealth::State::invalidFrames);
        s.status = n(&PcanHealth::State::statusFrames);
        s.overrun = n(&PcanHealth::State::overruns); s.queueOverrun = n(&PcanHealth::State::queueOverruns);
        s.readError = n(&PcanHealth::State::readErrors); s.writeError = n(&PcanHealth::State::canWriteErrors);
        // Issue #17
        s.txAccepted = n(&PcanHealth::State::txAccepted); s.txConfirmed = n(&PcanHealth::State::txConfirmed);
        s.diagnosticResponse = n(&PcanHealth::State::diagResponses); s.diagnosticTimeout = n(&PcanHealth::State::diagTimeouts);
    }
    if (health) {
        info.received = health->received.load(); // issue #4 7538044052: the main window's PCAN count
        info.rxOverruns = qint64(health->overruns.load());
        info.rxQueueOverruns = qint64(health->queueOverruns.load());
        auto& queue = const_cast<PCANBasicConnection*>(this)->getQueue(); // read-only telemetry
        info.queueDepth = queue.approximateDepth();
        info.queueCapacity = queue.capacity();
        const auto traceSequence = health->traceSequence.load();
        const auto checked = health->traceChecked.load();
        const bool on = health->traceActive.load() && health->traceStatus.load() == PCAN_ERROR_OK;
        info.storageSuspect = health->storageAlertLatched.load() != 0;
        info.traceOn = info.active && !info.startInFlight && !info.stopInFlight &&
            info.traceClosure == TraceClosure::Active && checked >= 0 && now - checked <= 1500 && on &&
            !(traceSequence & 1) && traceSequence == health->traceSequence.load();
        info.traceReady = info.traceOn && !info.failed;
        const auto before = health->operationSequence.load();
        const auto op = health->operation.load(); const auto started = health->operationStarted.load();
        if (!(before & 1) && before == health->operationSequence.load()) {
            info.operation = QString::fromLatin1(PcanHealth::operationName(op));
            info.activeWriteInFlight = op == PcanHealth::Operation::Write;
            if (started >= 0 && op != PcanHealth::Operation::Idle) info.operationAgeMs = qMax<qint64>(0, now-started);
        } else info.operation = QStringLiteral("UNKNOWN");
    }
    if (info.stopInFlight) info.operation.prepend(mStopWorkerRequest.load() == info.stopRequest ?
        QStringLiteral("Stop step: ") : QStringLiteral("Stop queued; worker: "));
    QMutexLocker lock(&mCaptureMetadataMutex);
    info.scenario = mCaptureScenario; info.directory = mSessionDirectory;
    return info;
}

bool PCANBasicConnection::startCapture(const QString& input)
{
    const QString scenario = input.simplified();
    if (scenario.isEmpty()) { // issue #16: any length (only the names shorten it, where Windows needs)
        emit error("Capture scenario (Vehicle State) is empty"); return false;
    }
    return requestStart(scenario);
}

// Issue #4 plan 2: the same session, reader and release path as a capture, with Trace
// never enabled. The capture scenario is left untouched; nothing is recorded.
bool PCANBasicConnection::startLiveInput(std::shared_ptr<LiveInputSink> sink)
{
    if (!sink) return false;
    return requestStart(QString(), std::move(sink));
}

bool PCANBasicConnection::startCaptureWithLiveInput(const QString& input, std::shared_ptr<LiveInputSink> sink)
{
    if (!sink) return false;
    const QString scenario = input.simplified();
    if (scenario.isEmpty()) { // issue #16: any length (only the names shorten it, where Windows needs)
        emit error("Capture scenario (Vehicle State) is empty"); return false;
    }
    return requestStart(scenario, {}, {}, std::move(sink));
}

bool PCANBasicConnection::reloadRuntime()
{
    if (runtimeAvailable()) return true;
    const auto info = captureControlState();
    if (!mApi || info.active || info.startInFlight || info.stopInFlight || info.stopPending || info.releaseUnknown)
        return false;
    return mApi->reload();
}

bool PCANBasicConnection::supportsActiveLiveInput() const
{
    return mApi && mApi->available() && mApi->supportsWrite();
}

bool PCANBasicConnection::startActiveLiveInput(std::shared_ptr<ActiveLiveInputSink> sink)
{
    if (!sink || !sink->writesAllowed() || !supportsActiveLiveInput()) return false;
    return requestStart(QString(), sink, sink);
}

void PCANBasicConnection::flushActiveOutput(quint64 request)
{
    if (QThread::currentThread() != thread() || request != mStartRequest || !mActiveSink ||
        mCaptureStopPending || !mReading) return;
    // A failed SDK write can release the session inside this batch.
    const auto sink = mActiveSink;
    sink->flushOutputs([this, request](const CommFrame& frame) { return writeActiveFrame(request, frame); });
}

CANConnection::LiveWriteResult PCANBasicConnection::writeActiveFrame(quint64 request, const CommFrame& frame)
{
    if (!mActiveSink || !mActiveSink->writesAllowed() || request != mStartRequest ||
        !mInitialized || !mReading || mClosing || mCaptureStopPending || mFailure)
        return LiveWriteResult::Closed;

    const QByteArray payload = frame.payload();
    if (!frame.isValid() || frame.frameType() != CommFrame::CANDataFrame ||
        frame.hasFlexibleDataRateFormat() || frame.getBus() != 0 || payload.size() > 8) {
        fail("Invalid active Classic CAN output", PCAN_ERROR_OK);
        return LiveWriteResult::Failed;
    }

    TPCANMsg message{};
    message.ID = frame.frameId();
    message.MSGTYPE = frame.hasExtendedFrameFormat() ? PCAN_MESSAGE_EXTENDED : PCAN_MESSAGE_STANDARD;
    message.LEN = static_cast<BYTE>(payload.size());
    std::copy(payload.cbegin(), payload.cend(), message.DATA);

    // Issue #4 7511654223: retry only when the status proves the driver did not take the
    // frame (its transmit queue or controller buffer was full), within the sink's bound, and
    // never once sending is closed. Any other status ends the session. A call that does not
    // return is the owner's watchdog's (UNKNOWN); here its late result is only recorded.
    const auto sink = mActiveSink; // a failure below can release the session and reset mActiveSink
    const LiveWritePolicy policy = sink->writePolicy();
    const int retries = std::max(policy.retries, 0), backoffMs = std::max(policy.backoffMs, 0); // no upper limit (7535146172)
    LiveWriteOutcome outcome;
    const auto finish = [&](LiveWriteResult result) {
        outcome.result = result;
        sink->writeFinished(frame, outcome);
        return result;
    };
    const auto closed = [&] { return mCaptureStopPending || mClosing || !sink->writesAllowed(); };
    for (;;) {
        // Stop can close admission from the GUI while this worker prepares or retries the message.
        if (closed()) return finish(LiveWriteResult::Closed);
        operation(PcanHealth::Operation::Write);
        QElapsedTimer call;
        call.start();
        const auto status = mApi->write(mChannel, &message);
        const qint64 callMs = call.elapsed();
        operation(PcanHealth::Operation::Idle);
        // Issue #4 7552123787 item 5: what the driver took with a diagnostic ID, and every error status.
        if (status != PCAN_ERROR_OK) ++mHealth->canWriteErrors;
        else {
            ++mHealth->txAccepted; // issue #17
            if (DiagnosticIds::isDiagnostic(message.ID, frame.hasExtendedFrameFormat())) ++mHealth->diagnosticTx;
        }
        ++outcome.attempts;
        outcome.lastStatus = quint32(status);
        outcome.longestCallMs = std::max(outcome.longestCallMs, callMs);
        if (policy.timeoutMs > 0 && callMs >= policy.timeoutMs &&
            !event(QString("CAN_Write returned after %1 ms (limit %2 ms, result was UNKNOWN until now): status=0x%3 ID=0x%4; not resent")
                       .arg(callMs).arg(policy.timeoutMs).arg(quint32(status), 0, 16).arg(message.ID, 0, 16))) {
            release();
            return finish(LiveWriteResult::Failed);
        }
        if (status == PCAN_ERROR_OK) {
            if (outcome.attempts > 1 &&
                !event(QString("CAN_Write accepted after %1 attempts ID=0x%2").arg(outcome.attempts).arg(message.ID, 0, 16))) {
                release();
                return finish(LiveWriteResult::Failed);
            }
            return finish(LiveWriteResult::Accepted);
        }
        const bool notTaken = status == PCAN_ERROR_QXMTFULL || status == PCAN_ERROR_XMTFULL;
        if (notTaken && closed()) return finish(LiveWriteResult::Closed); // not taken, and sending is closed: never retried
        if (!notTaken || outcome.attempts > retries) {
            fail(QString("CAN_Write (active session) after %1 attempt(s) ID=0x%2").arg(outcome.attempts).arg(message.ID, 0, 16), status);
            return finish(LiveWriteResult::Failed);
        }
        if (!event(QString("CAN_Write not taken (status=0x%1, transmit full) attempt %2 of %3 ID=0x%4; retry in %5 ms")
                       .arg(quint32(status), 0, 16).arg(outcome.attempts).arg(retries + 1).arg(message.ID, 0, 16).arg(backoffMs))) {
            release();
            return finish(LiveWriteResult::Failed);
        }
        for (int waited = 0; waited < backoffMs && !closed(); waited += 5) QThread::msleep(std::min(5, backoffMs - waited));
    }
}

bool PCANBasicConnection::startSendSession(std::shared_ptr<PcanSendSink> sink)
{
    if (!sink || sink->isClosed() || !supportsActiveLiveInput()) return false;
    // The device worker drains the queue for the session that owns this sink only.
    QPointer<PCANBasicConnection> self(this);
    std::weak_ptr<PcanSendSink> weak = sink;
    // Issue #10: delayMs > 0 is the rate limit holding the next frame back (pcansendsink.h).
    sink->setWake([self, weak](int delayMs) {
        if (!self) return;
        QMetaObject::invokeMethod(self.data(), [self, weak, delayMs] {
            const auto flush = [self, weak] {
                const auto owner = weak.lock();
                if (self && owner && self->mActiveSink == owner) self->flushActiveOutput(self->mStartRequest.load());
            };
            if (!self) return;
            if (delayMs > 0) QTimer::singleShot(delayMs, Qt::PreciseTimer, self.data(), flush);
            else flush();
        }, Qt::QueuedConnection);
    });
    // Issue #4 audit 7514603428: received frames and transmit results reach the protocol
    // handlers through the session (CANConManager::protocolFramesReceived), not the display queue.
    sink->setDeliveryWake([self, weak] {
        QMetaObject::invokeMethod(CANConManager::getInstance(), [self, weak] {
            const auto owner = weak.lock();
            if (!owner) return;
            auto delivery = owner->takeDelivery();
            auto* manager = CANConManager::getInstance();
            // Results first: a frame's driver result precedes any answer to it; then (issue #17)
            // the echo confirmations, which also precede the answers read after them.
            manager->deliverTransmitResults(delivery.results);
            manager->deliverConfirmations(delivery.confirmations);
            if (self) manager->deliverSentFrames(self.data(), std::move(delivery.sent));
            if (self) manager->deliverProtocolFrames(self.data(), std::move(delivery.frames));
        }, Qt::QueuedConnection);
    });
    const auto previous = std::atomic_exchange(&mSendSink, sink);
    if (previous && previous != sink) previous->close(QStringLiteral("replaced by a new send session"));
    if (startActiveLiveInput(sink)) return true;
    std::shared_ptr<PcanSendSink> expected = sink;
    std::atomic_compare_exchange_strong(&mSendSink, &expected, std::shared_ptr<PcanSendSink>());
    sink->close(QStringLiteral("send session did not start"));
    return false;
}

CANConnection::SendTicket PCANBasicConnection::submitFrame(const CommFrame& frame)
{
    SendTicket ticket;
    const auto sink = std::atomic_load(&mSendSink);
    if (!sink) {
        ticket.detail = QStringLiteral("PCAN sends only through a send session (Start with Send frames checked)");
        return ticket;
    }
    switch (sink->submit(frame, &ticket.id)) {
    case PcanSendSink::Submit::Queued:
        ticket.state = TransmitState::Queued;
        ticket.echoed = true; // a send session always has the driver's echo on (issue #17)
        ticket.detail = QStringLiteral("queued for the device worker; not sent yet");
        break;
    case PcanSendSink::Submit::Closed: ticket.detail = QStringLiteral("sending is closed (Stop, fault or UNKNOWN)"); break;
    case PcanSendSink::Submit::Rejected: ticket.detail = QStringLiteral("refused: ") + sink->counters().lastRejection; break;
    case PcanSendSink::Submit::QueueFull: ticket.detail = QStringLiteral("refused: send queue full"); break;
    case PcanSendSink::Submit::RateLimited: ticket.detail = QStringLiteral("refused: rate limit"); break;
    }
    return ticket;
}

bool PCANBasicConnection::submitActiveFrames(const QList<CommFrame>& frames)
{
    const auto sink = std::atomic_load(&mSendSink);
    if (!sink || frames.isEmpty()) return false;
    return sink->submitAll(frames);
}

bool PCANBasicConnection::requestStart(const QString& scenario, std::shared_ptr<LiveInputSink> sink,
                                       std::shared_ptr<ActiveLiveInputSink> activeSink,
                                       std::shared_ptr<LiveInputSink> captureSink)
{
    const bool liveInput = bool(sink);
    if (liveInput) captureSink.reset(); // a live session has its own sink
    // Maintainer 2026-12-08 (Windows session): a send session (active diagnostics) records TRC
    // as a capture does, under this scenario name; piStarted() enables Trace for it.
    const auto send = std::atomic_load(&mSendSink);
    const bool sendSession = activeSink && send && activeSink.get() == send.get();
    // savvycan-cap#3: only a capture acknowledges by choice; a send session does anyway, the AFM live
    // input never.
    bool ack = false;
    if (!liveInput && !activeSink) { QMutexLocker metadata(&mCaptureMetadataMutex); ack = mAcknowledge; }
    quint64 request = 0;
    bool previousLive = false, previousJs = false;
    {
        QMutexLocker control(&mControlMutex);
        if (mStartInFlight || mStopInFlight || mCaptureStopPending || mTraceNamingPending ||
            mRetirementReady || mReleaseUnknown || !traceClosureSafe() || getStatus() == CANCon::CONNECTED)
            return false;
        mStartInFlight = true;
        mStartSucceeded = false;
        mStartRequestedAt = PcanHealth::nowMs();
        request = ++mStartRequest;
        previousLive = mLiveInput.exchange(liveInput);
        previousJs = mCaptureJs.exchange(bool(captureSink));
        if (!liveInput || sendSession) {
            QMutexLocker metadata(&mCaptureMetadataMutex);
            // Issue #4 7533294804: a send session started by Start Capture has the capture's scenario.
            mCaptureScenario = !sendSession ? scenario
                             : send->scenario().isEmpty() ? QStringLiteral("SendSession") : send->scenario();
        }
    }

    // Issue #4 audit 7514603428: a send session's frames reach the protocol handlers through the
    // session; every other session's through the display path. Switched before any frame of
    // this session is read (the manager hands over what is queued first); restored if refused.
    auto* manager = CANConManager::getInstance();
    const bool switchProtocol = QThread::currentThread() == manager->thread();
    const bool previousBySession = switchProtocol && manager->protocolFramesBySession(this);
    if (switchProtocol) manager->setProtocolFramesBySession(this, sendSession);

    const bool accepted = QMetaObject::invokeMethod(this, [this, request, sink, activeSink, captureSink, ack] {
        if (mStartRequest.load() == request && !mRetired && !mStopInFlight &&
            !mCaptureStopPending && !mReleaseUnknown && traceClosureSafe() &&
            (!activeSink || activeSink->writesAllowed())) {
            mStartLiveSink = sink;
            mStartActiveSink = activeSink;
            mStartCaptureSink = captureSink;
            mStartAck = ack;
            start(); // runs on the existing Worker; SDK initialization never blocks the GUI
            mStartAck = false;
            mStartCaptureSink.reset();
            mStartActiveSink.reset();
            mStartLiveSink.reset();
        } else {
            emit error("PCAN Start request canceled by lifecycle state; no new session was started");
        }
        const bool started = mCaptureStarted && getStatus() == CANCon::CONNECTED && !mFailure.load();
        {
            QMutexLocker control(&mControlMutex);
            mStartSucceeded = started;
            mStartCompleted = request;
            mStartRequestedAt = -1;
            mStartInFlight = false;
        }
        if (!started) emit error("PCAN Start did not reach active state; inspect session/health diagnostics before retry");
        emit captureStartFinished(request);
    }, Qt::QueuedConnection);

    if (!accepted) {
        {
            QMutexLocker control(&mControlMutex);
            mStartInFlight = false;
            mStartRequestedAt = -1;
            mLiveInput = previousLive; // no Start happened: keep describing the latest session
            mCaptureJs = previousJs;
        }
        if (switchProtocol) manager->setProtocolFramesBySession(this, previousBySession);
        emit error("Unable to queue PCAN Start request; no SDK call was made");
        return false;
    }
    return true; // accepted; captureStartFinished reports the actual outcome
}

bool PCANBasicConnection::traceClosureSafe() const
{
    const auto closure = mTraceClosure.load();
    return closure == TraceClosure::NotStarted || closure == TraceClosure::ConfirmedOff;
}
bool PCANBasicConnection::requestCaptureStop() { return queueStop(false); }
bool PCANBasicConnection::requestCaptureRetirement() { return queueStop(true); }
bool PCANBasicConnection::requestCaptureShutdown() { return queueStop(true, true); }

bool PCANBasicConnection::requestCaptureShutdownWithFileFailure() { return queueStop(true, true, true); }

bool PCANBasicConnection::queueStop(bool retire, bool allowUnconfirmedTraceShutdown, bool allowIncompleteFiles)
{
    bool previousPending = false;
    bool rejectDispatch = false;
    quint64 request = 0;
    {
        QMutexLocker control(&mControlMutex);
        if (mRetirementReady || mStartInFlight || mStopInFlight) return false;
        mStopInFlight = true;
        previousPending = mCaptureStopPending.exchange(true);
        mStopRequestedAt = PcanHealth::nowMs();
        request = ++mStopRequest;
        mRetirementInFlight = retire;
#ifdef BLUEV8_PCAN_TEST_HOOKS
        rejectDispatch = mRejectNextStopDispatchForTest.exchange(false);
#endif
    }

    // Both callers publish the same accepted request. The Worker publishes
    // before it can finish Diagnostics; the caller publishes without waiting
    // for a blocked SDK call. Failed dispatch never publishes a timestamp.
    const auto recordStop = [health = std::atomic_load(&mHealth), at = mStopRequestedAt.load()] {
        if (health) {
            qint64 unset = -1;
            health->captureStopRequestedAt.compare_exchange_strong(unset, at);
        }
    };
    auto* owner = QCoreApplication::instance()->thread();
    const bool accepted = !rejectDispatch && QMetaObject::invokeMethod(this, [this, request, retire, allowUnconfirmedTraceShutdown, allowIncompleteFiles, owner, recordStop] {
        mStopWorkerRequest = request;
        recordStop();
        if (mReleaseUnknown) retryResourceRelease();
        else stop();
        const bool released = !mReleaseUnknown.load() && !mInitialized && !mTrace && mDeviceReleased.load();
        if (released && traceClosureSafe() && mTraceNamingPending) finalizeTraceNames();
        const bool namingPending = released && traceClosureSafe() && mTraceNamingPending;
        operation(PcanHealth::Operation::Diagnostics);
        const bool acknowledgedFiles = retire && allowIncompleteFiles && released && mTraceNamingPending;
        if (acknowledgedFiles && mHealth) {
            mFailure = true; mHealth->captureFailure = true;
            mHealth->traceFilesAbandoned = true;
            ++mHealth->finalRevision;
            event("User acknowledged incomplete Trace files for shutdown; originals retained; completeness FAILED/UNKNOWN");
        }
        const bool diagnostics = namingPending && !acknowledgedFiles ? false : finishDiagnostics();
        operation(PcanHealth::Operation::Idle);
        const bool traceSafe = traceClosureSafe();
        const bool captureStopped = released && traceSafe && diagnostics && !mTraceNamingPending;
        const bool retirementSafe = released && diagnostics && (!mTraceNamingPending || acknowledgedFiles) &&
            (traceSafe || allowUnconfirmedTraceShutdown);
        // Issue #4 7540360218: the folder gets its name before the Stop is reported (it is renamed
        // only once every writer has closed; otherwise it keeps its name at Start until then).
        nameSessionFolders();
        mCaptureStopPending = !captureStopped;
        if (released && !traceSafe)
            emit error("Device released; Trace OFF remains unconfirmed; UNKNOWN evidence retained; new capture refused");
        mStopCompleted = request;
        if (retire && retirementSafe) {
            mRetired = true; ++mGeneration; mContinuation = false;
            auto* worker = thread();
            connect(worker, &QThread::finished, this, [this, request] {
                mRetirementReady = true;
                mRetirementInFlight = false;
                mStopInFlight = false;
                emit captureControlFinished(request);
            }, Qt::QueuedConnection);
            if (mDiagnostics) mDiagnostics->moveToThread(owner);
            if (handoffWorkerForDestruction(owner)) return;
            mRetired = false; mCaptureStopPending = true;
        }
        {
            QMutexLocker control(&mControlMutex);
            mRetirementInFlight = false;
            mStopInFlight = false;
        }
        emit captureControlFinished(request);
    }, Qt::QueuedConnection);
    if (!accepted) {
        {
            QMutexLocker control(&mControlMutex);
            mStopInFlight = false;
            mRetirementInFlight = false;
            mCaptureStopPending = previousPending;
            mStopRequestedAt = -1;
        }
        emit error("Unable to queue PCAN Stop/retirement request; prior state restored; retry explicitly");
        return false;
    }
    recordStop();
    return true;
}

bool PCANBasicConnection::stopCapture()
{
    bool previousPending = false;
    {
        QMutexLocker control(&mControlMutex);
        if (mStopInFlight || mStartInFlight || mRetirementReady) return false;
        mStopInFlight = true;
        previousPending = mCaptureStopPending.exchange(true);
        mStopRequestedAt = PcanHealth::nowMs();
    }

    bool released = false;
    auto action = [this, &released] {
        if (mHealth) {
            qint64 unset = -1;
            mHealth->captureStopRequestedAt.compare_exchange_strong(unset, mStopRequestedAt.load());
        }
        if (mReleaseUnknown) retryResourceRelease();
        else stop();
        released = !mReleaseUnknown.load() && !mInitialized && !mTrace && mDeviceReleased.load();
        if (released && traceClosureSafe() && mTraceNamingPending) released = finalizeTraceNames();
    };
    const bool accepted = QThread::currentThread() == thread() ||
        QMetaObject::invokeMethod(this, action, Qt::BlockingQueuedConnection);
    if (!accepted) {
        {
            QMutexLocker control(&mControlMutex);
            mStopInFlight = false;
            mCaptureStopPending = previousPending;
            mStopRequestedAt = -1;
        }
        emit error("Unable to dispatch synchronous PCAN Stop; prior state restored");
        return false;
    }
    if (QThread::currentThread() == thread()) action();
    const bool namingPending = mTraceNamingPending.load();
    const bool diagnostics = namingPending ? false : finishDiagnostics();
    const bool finished = released && traceClosureSafe() && diagnostics && !namingPending;
    if (finished) nameSessionFolders(); // issue #4 7540360218
    {
        QMutexLocker control(&mControlMutex);
        mCaptureStopPending = !finished;
        mStopInFlight = false;
        mStopRequestedAt = -1;
    }
    return finished;
}

PCANBasicConnection::~PCANBasicConnection()
{
    // Compatibility cleanup for already-quiescent stack/legacy callers. Actual
    // owners prepare BEFORE entering delete, so no callback races this destructor.
    if (!prepareForDestruction()) {
        qCritical("PCAN destroyed without successful prepare; resource release UNKNOWN");
        // Legacy raw destruction cannot return ownership. Wait rather than free
        // state still in use; normal owners use prepareForDestruction first.
        if (mDiagnostics) { mDiagnostics->requestStop(); mDiagnostics->wait(); }
        finishWorkerForDestruction();
    }
    // Issue #4 7540360218: a folder not renamed by now (writers not confirmed closed, or a send
    // session's window still holding it) keeps its name at Start.
    QMutexLocker folders(&mFolderMutex);
    for (const SessionFolder& f : std::as_const(mFolders)) CaptureNaming::settle(f.startPath, f.path);
}

bool PCANBasicConnection::retryResourceRelease()
{
    if (QThread::currentThread() != thread() && mStopInFlight) return false;
    bool released = false;
    auto retry = [this, &released] {
        if (mReleaseUnknown) {
            event("explicit worker resource release retry");
            release();
        }
        released = !mReleaseUnknown.load();
    };
    if (QThread::currentThread() == thread()) retry();
    else if (!QMetaObject::invokeMethod(this, retry, Qt::BlockingQueuedConnection)) return false;
    return released;
}

bool PCANBasicConnection::finishDiagnostics()
{
    if (!mDiagnostics) { mDiagnosticsComplete = true; return true; }
    mDiagnostics->requestStop();
    // Only called by the owner before destruction or before the next acquisition.
    // A blocked disk retains this connection/queue until an explicit retry succeeds.
    mDiagnosticsComplete = mDiagnostics->wait(2000);
    if (mDiagnosticsComplete && mDiagnostics->refreshFinalState())
        mDiagnosticsComplete = mDiagnostics->wait(2000);
    if (mDiagnosticsComplete) return true;
    emit error("PCAN diagnostics still closing; object retained; retry Remove/Reset after disk recovery");
    return false;
}

void PCANBasicConnection::nameSessionFolders()
{
    QStringList failures;
    {
        QMutexLocker folders(&mFolderMutex);
        // The latest session's writers: Trace (SDK), events.txt, and the diagnostics thread
        // (session.json, health.jsonl, active.lock).
        const bool closed = !mInitialized && !mTrace && !mReleaseUnknown && traceClosureSafe() && !mTraceNamingPending &&
                            !mNamingInProgress && !mEvents.isOpen() && mDiagnosticsComplete &&
                            (!mDiagnostics || !mDiagnostics->isRunning());
        for (qsizetype i = 0; i < mFolders.size();) {
            const SessionFolder f = mFolders.at(i);
            if (f.held || (f.current && !closed)) { ++i; continue; }
            // Issue #19 item 7: its final session.json is not written (yet): renamed, the next start
            // would not recognize it (its name no longer that at Start) and could not recover it.
            if (f.current && mDiagnostics && mDiagnostics->finalSaveFailed()) { ++i; continue; }
            if (f.keepName) {
                CaptureNaming::settle(f.startPath, f.startPath);
                const QString why = QStringLiteral("session folder keeps its name at Start: its final session.json could not be "
                                                   "written, the next start of BlueV8 marks it interrupted");
                CaptureNaming::appendLog(QFileInfo(f.startPath).absolutePath(), QStringLiteral("ERROR"), QFileInfo(f.startPath).fileName(),
                                         QFileInfo(f.startPath).fileName(), why);
                failures << QStringLiteral("Session folder %1: %2").arg(QDir::toNativeSeparators(f.startPath), why);
                mFolders.removeAt(i);
                continue;
            }
            const QDir parent = QFileInfo(f.startPath).dir();
            const qint64 endedMono = f.endedMono >= 0 ? f.endedMono : PcanHealth::nowMs();
            // Issue #16: as long as the paths of its files (the longest name in it now), its ZIP and
            // upload record allow; only the Vehicle State is shortened for that.
            const int longest = CaptureNaming::longestName(f.startPath);
            const auto nameFor = [&](int copy) {
                const QString suffix = CaptureNaming::copyName(QString(), copy);
                return CaptureNaming::finalName(f.localStart, f.scenario, f.logic, f.send, f.sequence, endedMono - f.startedMono,
                                                CaptureNaming::maxSessionName(parent.path(), longest, int(suffix.size())),
                                                f.labels) + suffix;
            };
            const QString base = nameFor(1);
            QString target, why;
            for (int copy = 1; copy <= CaptureNaming::kMaxCopies && target.isEmpty(); ++copy) {
                const QString path = parent.filePath(nameFor(copy));
                if (CaptureNaming::nameTaken(parent, QFileInfo(path).fileName())) continue;
                if (CaptureNaming::renameFolder(f.startPath, path, &why)) target = path;
                else if (!QFileInfo::exists(path)) break; // the folder itself cannot be renamed now
            }
            if (target.isEmpty() && why.isEmpty()) why = QStringLiteral("no free name");
            if (!target.isEmpty()) {
                { QMutexLocker lock(&mCaptureMetadataMutex); if (mSessionDirectory == f.startPath) mSessionDirectory = target; }
                if (mDiagnostics && mDiagnostics->directory() == f.startPath) mDiagnostics->setDirectory(target);
                CaptureNaming::settle(f.startPath, target);
            } else {
                // Its files are complete under the name it has: only the name is not final.
                CaptureNaming::settle(f.startPath, f.startPath);
                CaptureNaming::appendLog(parent.path(), QStringLiteral("ERROR"), QFileInfo(f.startPath).fileName(), base,
                                         QStringLiteral("session folder not renamed; it keeps its name: ") + why);
                failures << QStringLiteral("Session folder %1 not renamed to %2 (%3); its files are complete under its name at Start")
                                .arg(QDir::toNativeSeparators(f.startPath), base, why);
            }
            mFolders.removeAt(i);
        }
    }
    for (const QString& message : std::as_const(failures)) emit error(message);
}

void PCANBasicConnection::countDiagnosticOutcome(bool response)
{
    if (const auto health = std::atomic_load(&mHealth)) ++(response ? health->diagResponses : health->diagTimeouts);
}

void PCANBasicConnection::releaseSessionFolder(std::shared_ptr<PcanSendSink> sink)
{
    if (!sink) return;
    QMetaObject::invokeMethod(this, [this, sink] {
        {
            QMutexLocker folders(&mFolderMutex);
            for (SessionFolder& f : mFolders)
                if (f.held && !f.heldBy.owner_before(sink) && !sink.owner_before(f.heldBy)) f.held = false;
        }
        nameSessionFolders();
    }, Qt::QueuedConnection);
}

bool PCANBasicConnection::prepareForDestruction()
{
    // Shutdown retirement can be safe with Trace still UNKNOWN after confirmed
    // device release and diagnostic completion; do not reinterpret that as OFF.
    if (mRetired && mRetirementReady) return true;
    if (mStopInFlight || mCaptureStopPending || mTraceNamingPending) return false;
    if (!mInitialized && !traceClosureSafe()) return false;
    if (mRetired) {
        if (mRetirementReady) return true;
        const bool diagnostics = finishDiagnostics();
        if (diagnostics) nameSessionFolders(); // issue #4 7540360218
        const bool ready = diagnostics && finishWorkerForDestruction();
        if (ready) mRetirementReady = true;
        return ready;
    }
    // The owner must remain outside the worker so it can join it after handoff.
    if (QThread::currentThread() == thread()) return false;
    bool released = false;
    if (!QMetaObject::invokeMethod(this, [this, &released] {
            // A second GUI action is an explicit retry, not a second no-op stop().
            if (mReleaseUnknown && !retryResourceRelease()) return;
            stop();
            if (mReleaseUnknown || !traceClosureSafe() || mTraceNamingPending) return;
            mRetired = true;
            ++mGeneration;
            mContinuation = false;
            released = true;
        }, Qt::BlockingQueuedConnection) || !released) return false;
    const bool diagnostics = finishDiagnostics();
    if (diagnostics) nameSessionFolders(); // issue #4 7540360218
    const bool ready = diagnostics && finishWorkerForDestruction();
    if (ready) mRetirementReady = true;
    return ready;
}

void PCANBasicConnection::recordError(TPCANStatus code)
{
    // lastError holds real SDK returns only. An application-level failure (SDK returned
    // OK but a readback/condition was wrong, or no SDK call at all) must not replace it.
    if (!mHealth || code == PCAN_ERROR_OK) return;
    ++mHealth->errorSequence;
    mHealth->lastError = code; mHealth->lastErrorAt = PcanHealth::nowMs();
    ++mHealth->errorSequence;
}
void PCANBasicConnection::operation(PcanHealth::Operation op)
{
    if (!mHealth) return;
    ++mHealth->operationSequence;
    mHealth->operationStarted = PcanHealth::nowMs(); mHealth->operation = op;
    ++mHealth->operationSequence;
}

QString PCANBasicConnection::healthSummary(const std::shared_ptr<PcanHealth::State>& state) const
{
    if (!state) return {};
    const auto& h = *state; const auto now = PcanHealth::nowMs();
    const auto seq = h.readSequence.load(); const bool busy = h.readInProgress.load();
    const auto progress = h.readerProgress.load(); const auto complete = h.readComplete.load();
    const auto errors = h.readErrors.load(); const auto lastRead = h.lastReadError.load();
    const bool stable = !busy && !(seq & 1) && seq == h.readSequence.load();
    const auto traceSeq = h.traceSequence.load();
    const auto checked = h.traceChecked.load();
    const auto traceStatus = h.traceStatus.load(); const auto traceActive = h.traceActive.load();
    const bool traceStable = !(traceSeq & 1) && traceSeq == h.traceSequence.load();
    const auto age = checked < 0 ? -1 : qMax<qint64>(0, now-checked);
    const QString trace = mLiveInput.load() && mTraceClosure.load() == TraceClosure::NotStarted ? QStringLiteral("not used (AFM live input)") :
        !traceStable || age < 0 || age > 1500 ? QStringLiteral("UNKNOWN/stale") :
        traceStatus != PCAN_ERROR_OK ? QStringLiteral("UNKNOWN/error") :
        traceActive ? QStringLiteral("ON") : QStringLiteral("OFF");
    const auto errorSeq = h.errorSequence.load(); const auto code = h.lastError.load(); const auto at = h.lastErrorAt.load();
    const bool errorStable = !(errorSeq & 1) && errorSeq == h.errorSequence.load();
    QString text = QStringLiteral("Received %1; reader progress %2 ms ago / done %3 ms ago%4; Trace %5 checked %6 ms ago; read errors %7 (0x%8); OVERRUN %9 / QOVERRUN %10; last error %11; display dropped %12; integrity UNKNOWN")
        .arg(h.received.load()).arg(progress < 0 ? -1 : qMax<qint64>(0,now-progress))
        .arg(complete < 0 ? -1 : qMax<qint64>(0,now-complete)).arg(stable ? QString() : QStringLiteral(" [updating]"))
        .arg(trace).arg(age).arg(errors).arg(lastRead,8,16,QChar('0')).arg(h.overruns.load()).arg(h.queueOverruns.load())
        .arg(errorStable ? QStringLiteral("0x%1 @%2ms").arg(code,8,16,QChar('0')).arg(at) : QStringLiteral("UNKNOWN/updating"))
        .arg(h.dropped.load());
    if (h.readerActive && progress >= 0 && now-progress > 1500) text += QStringLiteral("; reader may be stalled/timed out");
    if (h.captureFailure) text += QStringLiteral("; capture error");
    if (h.incomplete) text += QStringLiteral("; diagnostic evidence incomplete");
    const int disk = h.storageSpaceState.load(), files = h.storageFileState.load();
    const qint64 checkedStorage = h.storageChecked.load();
    if (checkedStorage >= 0) {
        // Same contract as health.jsonl/session.json: volume count only for an observed
        // cycle (state 1/2; null otherwise), bytes/available -1 = UNKNOWN. A failed query
        // may have counted some volumes before failing; that partial count is not a result.
        const bool counted = files == 1 || files == 2;
        const qint64 bytes = h.traceBytes.load(), available = h.storageBytesAvailable.load();
        const QString unknown = QStringLiteral("UNKNOWN");
        text += QStringLiteral("; storage watch (observation only) disk %1 / TRC %2; free %3; volumes %4 / %5 bytes; checked %6 ms ago")
            .arg(disk == 2 ? QStringLiteral("low space") : disk == 3 ? QStringLiteral("query failed") :
                 disk == 1 ? QStringLiteral("OK") : QStringLiteral("UNKNOWN"))
            .arg(files == 2 ? QStringLiteral("SUSPECT") : files == 3 ? QStringLiteral("query failed") :
                 files == 1 ? QStringLiteral("no issue seen") : QStringLiteral("UNKNOWN"))
            .arg(available < 0 ? unknown : QString::number(available / (1024 * 1024)) + QStringLiteral("MiB"))
            .arg(counted ? QString::number(h.traceVolumes.load()) : unknown)
            .arg(counted && bytes >= 0 ? QString::number(bytes) : unknown)
            .arg(qMax<qint64>(0, now - checkedStorage));
        if (now - checkedStorage > PcanHealth::storageStaleMs) text += QStringLiteral(" (STALE)");
    }
    if (const int latched = h.storageAlertLatched.load()) {
        QStringList reasons;
        if (latched & PcanHealth::State::StorageLowSpace) reasons << QStringLiteral("low space");
        if (latched & PcanHealth::State::StorageQueryFailed) reasons << QStringLiteral("query failed");
        if (latched & PcanHealth::State::StorageNoGrowth) reasons << QStringLiteral("frames received but TRC not growing");
        if (latched & PcanHealth::State::StorageRegression) reasons << QStringLiteral("TRC bytes/volume count decreased");
        const qint64 first = h.storageAlertFirstMs.load();
        text += QStringLiteral("; storage suspect (latched, not cleared automatically): %1; first %2 ms ago")
            .arg(reasons.join('/')).arg(first < 0 ? -1 : qMax<qint64>(0, now - first));
    }
    if (const int exit = h.finalDrainExit.load()) {
        text += exit == 2 ? QStringLiteral("; final drain hit the read limit (%1 reads); the tail may not be in the Trace").arg(h.finalDrainReads.load())
              : exit == 1 ? QStringLiteral("; final drain saw an empty queue (%1 reads)").arg(h.finalDrainReads.load())
                          : QStringLiteral("; final drain ended on an error/release (%1 reads)").arg(h.finalDrainReads.load());
    }
    { QMutexLocker lock(&h.textMutex);
      if (!h.lastFailure.isEmpty()) text += QStringLiteral("; last failure: ") + h.lastFailure;
      if (!h.storageLastAlert.isEmpty()) text += QStringLiteral("; last storage alert: ") + h.storageLastAlert; }
    if (h.rawHealthNotSaved) text += QStringLiteral("; raw Status/Error text not saved line by line");
    return text;
}

bool PCANBasicConnection::event(const QString& text, TPCANStatus code)
{
    if (code != PCAN_ERROR_OK) recordError(code);
    if (mRuntimeLogging) {
        // Latest sampled observation only. No disk I/O, queued log or writer on Reader.
        if (mHealth) { QMutexLocker lock(&mHealth->textMutex); mHealth->latestEvent = text;
            if (code != PCAN_ERROR_OK) mHealth->lastFailure = text;
            ++mHealth->sampledEvents; }
        return true;
    }
    const QByteArray line = QString("%1 mono_ms=%2 code=0x%3 %4\n")
        .arg(QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs))
        .arg(mClock.isValid() ? mClock.elapsed() : 0).arg(quint32(code),8,16,QChar('0')).arg(text).toUtf8();
    if (!mEvents.isOpen() || mEvents.write(line) != line.size() || !mEvents.flush()) {
        mFailure = true;
        if (mHealth) mHealth->captureFailure = true;
        emit error("PCAN events.txt write failed; capture completeness UNKNOWN: " + mEvents.errorString());
        return false;
    }
    return true;
}
void PCANBasicConnection::publishStatus(CANCon::status s)
{
    setStatus(s);
    CANConStatus info; info.conStatus = s; info.numHardwareBuses = 1;
    emit status(info);
}
void PCANBasicConnection::fail(const QString& reason, TPCANStatus code, bool stopCapture)
{
    // code is the SDK's own return. PCAN_ERROR_OK marks an application-level failure:
    // never substitute a synthetic PCAN code for it, and never present it as an SDK error.
    recordError(code);
    if (mHealth) mHealth->captureFailure = true;
    const bool alreadyFailed = mFailure.exchange(true);
    const QString text = code == PCAN_ERROR_OK ? reason + "; application check failed (no SDK error code)" : reason;
    // Issue #2: every error record (events.txt, last_failure in health.jsonl/session.json, the
    // error signal) carries the latest disk space observation and its age, so a write failure can
    // be told apart from a full disk, and a stale or missing observation shows. Atomics only:
    // fail() also runs on the Reader.
    const QString storage = "; " + (mDiagnostics ? mDiagnostics->storageContext()
        : mHealth ? PcanHealth::storageContext(*mHealth, PcanHealth::nowMs()) : QStringLiteral("disk space not measured yet"));
    if (mHealth) { QMutexLocker lock(&mHealth->textMutex); mHealth->lastFailure = text + storage; }
    event(text + "; capture completeness FAILED/UNKNOWN" + storage, code);
    emit error((code == PCAN_ERROR_OK ? text + "; completeness FAILED/UNKNOWN"
        : reason + QString(" (PCAN 0x%1); completeness FAILED/UNKNOWN").arg(quint32(code),8,16,QChar('0'))) + storage);
    if (stopCapture) release();
    else if (!alreadyFailed) publishStatus(getStatus()); // refresh the visible integrity warning
}
// Issue #17: the frame no node acknowledges is resent by the controller until the channel is
// released; closing sending alone would not end that. So the session ends here (the TRC files so
// far are kept and named as at any end), and why is written where every session end is: events.txt,
// last_failure in health.jsonl and session.json, end_reason "ack_error_stop" and "ack_error_stop"
// (the counts and times) in session.json, a record line in send-session.jsonl, and the error signal.
void PCANBasicConnection::stopOnAckErrors(quint64 streak, int threshold, qint64 lastUs)
{
    const qint64 firstUs = mHealth->ackErrorStreakFirstUs.load();
    const QString why = QString("ACK error stop: %1 transmit ACK errors in a row (threshold %2, BlueV8 Settings), no node "
                                "acknowledged the frame being sent; sending closed and the session stopped to end the "
                                "controller's resending; the Trace ends with the session (its files are kept)")
                            .arg(streak).arg(threshold);
    if (mActiveSink) mActiveSink->stopSending(why);
    if (mDiagnostics)
        mDiagnostics->addMetadata(QStringLiteral("ack_error_stop"), QJsonObject{
            {"consecutive_ack_errors", qint64(streak)}, {"threshold", threshold},
            {"first_pcan_us", firstUs}, {"last_pcan_us", lastUs},
            {"ack_errors_total", qint64(mHealth->txAckErrors.load())},
            {"utc", QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs)},
            {"cause", "transmit ACK errors (PCAN error frames: transmit direction, ACK slot) without an echo of a sent frame between them"},
            {"result", "sending closed (queued frames not sent); session released, which ends the controller's resending; Trace ended with the session, TRC files kept"}});
    { QMutexLocker lock(&mHealth->textMutex); mHealth->lastFailure = why; }
    event(why, PCAN_ERROR_OK);
    emit error(why);
    release("ack_error_stop");
}
bool PCANBasicConnection::setChecked(TPCANParameter p, DWORD value, const char* name)
{
    auto s = mApi->set(mChannel,p,&value,sizeof(value));
    if (s != PCAN_ERROR_OK) { fail(QString("Set %1").arg(name),s); return false; }
    DWORD actual = ~value;
    s = mApi->get(mChannel,p,&actual,sizeof(actual));
    if (s != PCAN_ERROR_OK) { fail(QString("Verify %1 readback (CAN_GetValue)").arg(name),s); return false; }
    if (actual != value) {
        fail(QString("Verify %1 requested=%2 actual=%3; SDK returned OK").arg(name).arg(value).arg(actual),PCAN_ERROR_OK);
        return false;
    }
    return true;
}
bool PCANBasicConnection::configureTraceFiles()
{
    // No DATA_LENGTH flag and CAN_Initialize (not FD): official trace format is 1.1.
    QByteArray location = QDir::toNativeSeparators(QFileInfo(mSessionDirectory).absoluteFilePath()).toLocal8Bit();
    if (QString::fromLocal8Bit(location) != QDir::toNativeSeparators(QFileInfo(mSessionDirectory).absoluteFilePath())) {
        fail("Trace path cannot be represented by native API ANSI path",PCAN_ERROR_OK); return false;
    }
    auto s = mApi->set(mChannel,PCAN_TRACE_LOCATION,location.data(),DWORD(location.size()+1));
    if (s != PCAN_ERROR_OK) { fail("Trace location",s); return false; }
    {
        // Read back the directory the SDK will actually write to; every other Trace
        // parameter is already verified by setChecked. Bounded buffer, terminator
        // required, compared with Windows path semantics (case/separators/trailing).
        // A non-NUL sentinel ensures the terminator came from the SDK.
        QByteArray readback(4096, '\x01');
        s = mApi->get(mChannel,PCAN_TRACE_LOCATION,readback.data(),DWORD(readback.size()));
        const qsizetype end = readback.indexOf('\0');
        const auto normalized = [](const QString& path) {
            return QDir::cleanPath(QDir::fromNativeSeparators(path));
        };
        const QString actual = end < 0 ? QString() : QString::fromLocal8Bit(readback.left(end));
        const QString requested = QString::fromLocal8Bit(location);
        if (s != PCAN_ERROR_OK) { fail("Verify Trace location readback (CAN_GetValue)",s); return false; }
        if (end < 0 || normalized(actual).compare(normalized(requested), Qt::CaseInsensitive) != 0) {
            fail("Verify Trace location requested=" + requested + " actual=" +
                 (end < 0 ? QStringLiteral("<unterminated>") : actual) + "; SDK returned OK", PCAN_ERROR_OK);
            return false;
        }
    }
    // Issue #4 7537201658: the TRC file size is a setting (Capture/TraceSegmentMb, 1-100 MB, default 100).
    mTraceSegmentMb = CaptureSettings::load().traceSegmentMb;
    return setChecked(PCAN_TRACE_SIZE,DWORD(mTraceSegmentMb),"Trace size MB") &&
           setChecked(PCAN_TRACE_CONFIGURE,TRACE_FILE_SEGMENTED,"Trace segmented 1.1");
}
void PCANBasicConnection::piStarted()
{
    if (mStopInFlight || mCaptureStopPending || !traceClosureSafe()) { emit error("PCAN Stop/Trace close unconfirmed; Start refused"); return; }
    if (mTraceNamingPending) { emit error("Trace file naming is incomplete; retry Stop before starting a new session"); return; }
    if (mRetired) { emit error("PCAN connection retired for destruction; create a new connection"); return; }
    if (mInitialized || mEvents.isOpen()) return; // no duplicate start/session ownership
    if (!finishDiagnostics()) { emit error("Previous PCAN diagnostics still closing; Start deferred"); return; }
    // Issue #4 7540360218: nothing of the previous session writes any more (a session ended by a
    // failure, never stopped, is named here); a send session's folder still waits for its window.
    {
        // Issue #19 item 7: finishDiagnostics() has just tried the final session.json again.
        const bool unsaved = mDiagnostics && mDiagnostics->finalSaveFailed();
        QMutexLocker folders(&mFolderMutex);
        for (SessionFolder& f : mFolders) { if (f.current && unsaved) f.keepName = true; f.current = false; }
    }
    nameSessionFolders();
    // Only the queued live-input Start sets this; every other start() is a capture.
    const bool live = bool(mStartLiveSink);
    const bool active = bool(mStartActiveSink);
    // Maintainer 2026-12-08 (Windows session, "主动诊断期间仍不记录 TRC ... 立即修改"): a send
    // session (Start with Send frames checked, issue #4 7534909702) enables and verifies Trace and
    // records TRC as a capture does. Only the AFM live input (listen-only or isolated bench
    // active) runs without Trace.
    const auto send = std::atomic_load(&mSendSink);
    const bool traced = !live || (active && send && mStartActiveSink.get() == send.get());
    mLiveSession = !traced; mLiveInput = live;
    // Issue #4 7521941631: a capture may hand its frames to a passive JS sink too; Trace is
    // still enabled and verified as for every capture.
    const bool js = !live && bool(mStartCaptureSink);
    const bool ack = !live && !active && mStartAck; // savvycan-cap#3: ACK checked, nothing sent
    mLiveSink = live ? mStartLiveSink : mStartCaptureSink;
    mActiveSink = mStartActiveSink;
    // An AFM live session never enables Trace: NotStarted ("not enabled") is its true state,
    // and stays a confirmed-safe closure for every existing check.
    if (!traced) mTraceClosure = TraceClosure::NotStarted;
    mDiagnostics.reset();
    std::atomic_store(&mHealth, std::make_shared<PcanHealth::State>());
    mRuntimeLogging = false; mDiagnosticsComplete = false;
    mCaptureStarted = false;
    ++mGeneration;
    // Issue #2: from here on this is a new attempt. If it fails before its own folder exists,
    // it reports no folder rather than the previous session's; that session stays on disk.
    { QMutexLocker lock(&mCaptureMetadataMutex); mSessionDirectory.clear(); }
    mClock.start(); mFailure = false; mDisplayDropped = 0; mReportedDisplayDropped = 0; mLastStatus = PCAN_ERROR_OK;
    QString root = mCaptureRoot;
    // Issue #4 7533294804: a session that records TRC (a capture, a send session started by Start
    // Capture) goes in the folder checked before Start and has the operator's labels.
    if (traced && root.isEmpty()) {
        QMutexLocker lock(&mCaptureMetadataMutex);
        root = mNextSessionRoot; // the Trace capture root checked before Start
    }
    if (root.isEmpty()) root = CaptureLocation::root(); // captures/ beside the exe unless the user chose a folder
    QDir dir(root);
    // Issue #4 7540360218 (capturenaming.h): the folder is named by the local start time, send or
    // listen and the session's number since this program started, and renamed with the scenario
    // and the duration once nothing writes in it after Stop. The session's ID (UTC start and a
    // UUID) stays in session.json; the TRC files are named from it as before.
    const QDateTime startedUtc = QDateTime::currentDateTimeUtc();
    const qint64 startedMono = PcanHealth::nowMs();
    const QString name = startedUtc.toString("yyyyMMddTHHmmsszzz") + "-" + QUuid::createUuid().toString(QUuid::WithoutBraces);
    int sequence = 0;
    QString why;
    const QString folder = dir.mkpath(".") ? CaptureNaming::createSessionFolder(dir, startedUtc.toLocalTime(), active, &sequence, &why, ack)
                                           : QString();
    if (folder.isEmpty()) {
        mFailure = true;
        emit error("Cannot create independent PCAN capture directory: " + root + (why.isEmpty() ? QString() : " (" + why + ")"));
        return;
    }
    // Issue #16: the JS Logic version the session runs (its folder's jsv part, session.json): a
    // capture's passive JS has it now; a logic started on a send session adds it later (release()).
    const QStringList logic = mLiveSink ? mLiveSink->logicVersions() : QStringList();
    // savvycan-cap#2: a capture's passive JS sends nothing, so it has no groups yet (a send session's
    // logic adds them after the session started; release() takes them all).
    const QJsonArray groups = mLiveSink ? groupsRecord(mLiveSink->logicGroups()) : QJsonArray();
    QString scenario, disabler, videoName;
    { QMutexLocker lock(&mCaptureMetadataMutex); mSessionDirectory = folder; scenario = mCaptureScenario;
      disabler = mDisabler; videoName = mVideoName;
      // Issue #16: the TRC names keep as much of the scenario as their paths leave beside the
      // folder's name after Stop, estimated now with its whole Vehicle State.
      const QString root = dir.absolutePath();
      const QString estimate = CaptureNaming::finalName(startedUtc.toLocalTime(), traced ? scenario : QString(), logic, active,
          sequence, 0, CaptureNaming::maxSessionName(root, CaptureNaming::kTraceFixedUnits, 0),
          {traced ? disabler : QString(), groups, ack});
      mTracePrefix = tracePrefix(name, scenario, CaptureNaming::traceScenarioRoom(root, estimate)); }
    {
        QMutexLocker folders(&mFolderMutex);
        SessionFolder f;
        f.startPath = f.path = folder;
        f.scenario = traced ? scenario : QString(); // a Trace-off live session has no scenario
        f.logic = logic;
        f.labels = {traced ? disabler : QString(), groups, ack}; // like the scenario
        f.localStart = startedUtc.toLocalTime();
        f.send = active; // Send frames checked (an AFM bench's active session sends too)
        f.sequence = sequence;
        f.startedMono = startedMono;
        f.current = true;
        // A send session's window writes its records after Stop: the folder waits for them.
        if (live && traced) { f.heldBy = send; f.held = true; }
        mFolders.append(f);
    }
    if (live && send) send->setSessionFolder(folder); // issue #19 item 6
    QJsonObject metadata{{"session_id", name}, {"started_utc", startedUtc.toString(Qt::ISODateWithMs)},
        {"started_mono_ms", startedMono}, {"port", getPort()}, {"bitrate", requestedBitrate()},
        // Issue #4 7540360218: when this program started, and this session's number since then (S<nn>).
        {"app_started_utc", CaptureNaming::appStartedUtc().toString(Qt::ISODateWithMs)}, {"capture_sequence", sequence},
        {"session_folder_at_start", QFileInfo(folder).fileName()},
        // Issue #16: the start in local time (the folder name's time); PcanDiagnostics adds the end
        // and the duration (capture_ended_local, capture_duration_s) when the session ends.
        {"capture_started_local", CaptureNaming::localIso(startedUtc)},
        // Issue #16: the JS Logic versions run in the session (the folder name's jsv); [] for none.
        {"js_logic_versions", QJsonArray::fromStringList(logic)},
        {"mode", ack ? "Classic CAN capture acknowledging received frames (listen-only OFF); nothing sent"
                     : "passive Classic CAN"},
        // savvycan-cap#3: whether the PCAN acknowledged frames (ACK checked, or a send session).
        {"pcan_acknowledges", active || ack},
        {"health_file", "health.jsonl"}, {"events_file", "events.txt"},
        {"clock", "process steady milliseconds; unrelated to PCAN timestamp epoch"},
        {"event_preservation", "latest sampled text only; intermediate events not journalled; Status/Error raw text not saved"},
        // Issue #2: software build, host time zone, clock meanings and optional operator labels.
        {"software", PcanHealth::softwareInfo()}, {"host_time", PcanHealth::hostTime(startedUtc)},
        {"clock_domains", PcanHealth::clockDomains()},
        // savvycan-cap#2: the AFM disabler chosen beside the Vehicle State (it replaced trial_id), and
        // the Send Logic groups on while a logic sent in the session (completed when it ends).
        {"afm_disabler", !traced || disabler.isEmpty() ? QStringLiteral("UNKNOWN") : disabler},
        {"send_logic_groups", groups},
        {"video_name", !traced || videoName.isEmpty() ? QStringLiteral("UNKNOWN") : videoName}};
    if (live) metadata.insert("mode", active ? mActiveSink->sessionMode()
                                             : QStringLiteral("passive Classic CAN live input for the AFM simulation (issue #4)"));
    if (!traced) {
        metadata.insert("trace", "not used: Trace never enabled; no TRC file is recorded");
        metadata.insert("coverage", "live input only: frames read from session start to the first accepted Stop request "
                                    "go to the display queue and the AFM simulation; nothing is recorded; completeness=UNKNOWN");
    } else {
        metadata.insert("capture_scenario", scenario);
        metadata.insert("vehicle_state", scenario); // issue #4 7552123787: the Vehicle State box, the same text
        metadata.insert("trace_filename_prefix", mTracePrefix);
        metadata.insert("trace", "PEAK segmented TRC 1.1; file presence/durability unverified");
        if (js) metadata.insert("js_input", "passive JS (AFM Shadow) also receives every frame read, from the same reader; "
                                            "its onFrameFilter and its faults affect only the JS, never the TRC");
        metadata.insert("coverage", "requested recording interval: confirmed Trace ON to first accepted Stop request; startup and post-Stop tail excluded; completeness=UNKNOWN");
    }
    PcanDiagnostics::SinkFactory diagnosticSink;
#ifdef BLUEV8_PCAN_TEST_HOOKS
    diagnosticSink = mDiagnosticSink;
#endif
    mDiagnostics = std::make_unique<PcanDiagnostics>(mSessionDirectory, metadata, mHealth,
        [this] { return getQueue().approximateDepth(); }, getQueue().capacity(), diagnosticSink);
#ifdef BLUEV8_PCAN_TEST_HOOKS
    if (mDiagnosticSetupForTest) mDiagnosticSetupForTest(*mDiagnostics);
#endif
    // Signal-only forwarding: error delivery never waits for the PCAN Reader event loop.
    connect(mDiagnostics.get(), &PcanDiagnostics::diagnosticError, this, &CANConnection::error, Qt::DirectConnection);
    // Below the Reader (HighPriority) but not below other programs: with every CPU busy a LowPriority
    // thread waits for seconds, and Start and Stop then run into their 2 s limits.
    mDiagnostics->start(QThread::NormalPriority);
    // Pre-acquisition handshake only. A failed/stalled diagnostic disk must not
    // prevent CAN acquisition; timeout is latched as incomplete evidence.
    if (mDiagnostics->waitUntilReady(2000) == PcanDiagnostics::Startup::Waiting) {
        mHealth->startupTimedOut = true;
        mHealth->incomplete = true;
        emit error("PCAN diagnostic file setup timed out; acquisition continues; diagnostic evidence incomplete");
    }
    mEvents.setFileName(QDir(mSessionDirectory).filePath("events.txt"));
    if (!mEvents.open(QIODevice::WriteOnly | QIODevice::NewOnly | QIODevice::Text)) {
        { QMutexLocker folders(&mFolderMutex); if (!mFolders.isEmpty() && mFolders.last().endedMono < 0) mFolders.last().endedMono = PcanHealth::nowMs(); }
        mFailure = true; mHealth->captureFailure = true; mDiagnostics->markEnded("startup_failure"); mDiagnostics->requestStop(); emit error("Cannot open PCAN events.txt: " + mEvents.errorString()); return;
    }
    if (!event(QString(active ? "session begin; " + mActiveSink->sessionMode() + (traced ? "; Trace 1.1 100us" : "; Trace not used")
                              : live ? "session begin; passive Classic CAN live input (AFM simulation); Trace not used"
                                     : QString(ack ? "session begin; Classic CAN acknowledging (listen-only OFF, nothing sent)"
                                                   : "session begin; passive Classic CAN") +
                                       (js ? "; Trace 1.1 100us; passive JS input attached" : "; Trace 1.1 100us")) +
               "; completeness UNKNOWN; port=" + getPort())) { release(); return; }
    mRuntimeLogging = true; // all subsequent event() calls are memory-only, including startup/fatal release
    if (!mApi || !mApi->available()) { fail(mApi ? mApi->loadError() : "No PCAN API",PCAN_ERROR_OK); return; }
    if (getPort() != "PCAN_USBBUS1" || !baudrate(mBusData[0].mBus.getSpeed())) {
        fail("Only PCAN_USBBUS1 and supported Classic bitrates allowed",PCAN_ERROR_OK); return;
    }
    DWORD condition = 0;
    auto s = mApi->get(mChannel,PCAN_CHANNEL_CONDITION,&condition,sizeof(condition));
    if (s != PCAN_ERROR_OK || condition != PCAN_CHANNEL_AVAILABLE) {
        fail("PCAN-USB channel unavailable or already occupied",s); return;
    }
    const DWORD listenOnly = active || ack ? PCAN_PARAMETER_OFF : PCAN_PARAMETER_ON;
    if (!setChecked(PCAN_LISTEN_ONLY, listenOnly, "listen-only BEFORE initialize")) return;
    if (active && !mActiveSink->writesAllowed()) { release("active_start_canceled"); return; }
    s = mApi->initialize(mChannel,baudrate(mBusData[0].mBus.getSpeed()));
    // CAUTION can mean initialization succeeded with an irregularity (e.g. bitrate).
    // Refuse capture, but still release that newly initialized channel.
    if (s == PCAN_ERROR_OK || s == PCAN_ERROR_CAUTION) { mInitialized = true; mDeviceReleased = false; }
    if (s != PCAN_ERROR_OK) { fail("CAN_Initialize",s); return; }
    DWORD listen = listenOnly == PCAN_PARAMETER_ON ? PCAN_PARAMETER_OFF : PCAN_PARAMETER_ON; // the readback must change it
    s = mApi->get(mChannel,PCAN_LISTEN_ONLY,&listen,sizeof(listen));
    if (s != PCAN_ERROR_OK) { fail("listen-only AFTER initialize readback",s); return; }
    if (listen != listenOnly) {
        fail("listen-only AFTER initialize verification; SDK returned OK",PCAN_ERROR_OK); return;
    }
    if (active && !mActiveSink->writesAllowed()) { release("active_start_canceled"); return; }
    { // Issue #2: versions and device identity for session.json; GetValue only, failures become UNKNOWN.
        const QJsonObject identity = PcanRuntime::identity(mApi.get(), mChannel);
        QMutexLocker lock(&mHealth->textMutex);
        mHealth->pcanIdentity = identity;
    }
    // RECEIVE_STATUS gates all message kinds and is pre-initializable. Do not
    // assume its documented ON default (or the RTR default) still holds.
    if (!setChecked(PCAN_RECEIVE_STATUS,PCAN_PARAMETER_ON,"receive status") ||
        !setChecked(PCAN_ALLOW_RTR_FRAMES,PCAN_PARAMETER_ON,"RTR frames") ||
        !setChecked(PCAN_ALLOW_ERROR_FRAMES,PCAN_PARAMETER_ON,"error frames") ||
        !setChecked(PCAN_ALLOW_STATUS_FRAMES,PCAN_PARAMETER_ON,"status frames")) return;
    // Issue #17: a send session confirms what was sent on the bus by the driver's echo of each frame.
    // Like the parameters above it is required: Start fails when the driver cannot give it.
    if (active && !setChecked(PCAN_ALLOW_ECHO_FRAMES,PCAN_PARAMETER_ON,"echo frames")) return;
    if (traced && !configureTraceFiles()) return;
#ifdef Q_OS_WIN
    mReceiveEvent = CreateEventW(nullptr,FALSE,FALSE,nullptr);
    if (!mReceiveEvent) { fail("CreateEvent failed Windows=" + QString::number(GetLastError()),PCAN_ERROR_OK); return; }
    s = mApi->set(mChannel,PCAN_RECEIVE_EVENT,&mReceiveEvent,sizeof(mReceiveEvent));
    if (s != PCAN_ERROR_OK) { fail("Register receive event",s); return; }
    if (!mNotifier) {
        mNotifier = new QWinEventNotifier(mReceiveEvent,this);
        connect(mNotifier,&QWinEventNotifier::activated,this,[this] { drain(); });
    } else {
        mNotifier->setHandle(mReceiveEvent);
        mNotifier->setEnabled(true);
    }
#endif
    if (!traced) {
        // Trace is never enabled here. Confirm the channel has it OFF, so nothing is recorded
        // behind this session. Anything else is UNKNOWN: release then turns it OFF and verifies.
        DWORD trace = PCAN_PARAMETER_ON;
        s = mApi->get(mChannel,PCAN_TRACE_STATUS,&trace,sizeof(trace));
        if (s != PCAN_ERROR_OK || trace != PCAN_PARAMETER_OFF) {
            mTraceClosure = TraceClosure::Unknown;
            fail("Trace OFF verification for live input",s); return;
        }
    } else {
        // Set the ownership flag before enabling: even a failed enable must attempt disable.
        mTrace = true; mTraceClosure = TraceClosure::Unknown;
        if (!setChecked(PCAN_TRACE_STATUS,PCAN_PARAMETER_ON,"Trace enable")) return;
        mTraceClosure = TraceClosure::Active;
        ++mHealth->traceSequence;
        mHealth->traceActive = true;
        mHealth->traceStatus = PCAN_ERROR_OK;
        mHealth->traceChecked = PcanHealth::nowMs();
        ++mHealth->traceSequence;
        mHealth->traceReadyAt = mHealth->traceChecked.load(); // SDK readiness, not GUI paint time or durability
    }
    if (active && !mActiveSink->writesAllowed()) { release("active_start_canceled"); return; }
    mReading = true;
    mHealth->readerActive = true;
    const QString bitrate = QString::number(mBusData[0].mBus.getSpeed());
    if (!event(!traced ? "Live input active; Trace not used, nothing recorded; bitrate=" + bitrate +
                      "; API times are Windows boot microseconds"
                    : "Trace active; bitrate=" + bitrate +
                      "; segmented=" + QString::number(mTraceSegmentMb) +
                      "MB; initial pre-Trace interval not covered; API times are Windows boot microseconds")) { release(); return; }
    mBusData[0].mConfigured = true; mBusSettingsValid = true;
    if (!mMonitor) {
        mMonitor = new QTimer(this);
        connect(mMonitor,&QTimer::timeout,this,&PCANBasicConnection::monitor);
    }
    mMonitor->start(250);
    mCaptureStarted = true;
    publishStatus(CANCon::CONNECTED);
    drain(); // catches frames queued before event registration
}

void PCANBasicConnection::setNextSessionRoot(const QString& root)
{
    QMutexLocker lock(&mCaptureMetadataMutex);
    mNextSessionRoot = root;
}

void PCANBasicConnection::setCaptureAcknowledges(bool on)
{
    QMutexLocker lock(&mCaptureMetadataMutex);
    mAcknowledge = on;
}

void PCANBasicConnection::setCaptureLabels(const QString& disabler, const QString& videoName)
{
    QMutexLocker lock(&mCaptureMetadataMutex);
    mDisabler = disabler.simplified().left(200);
    mVideoName = videoName.simplified().left(260);
}

void PCANBasicConnection::accept(const TPCANMsg& msg, const TPCANTimestamp& stamp, TPCANStatus rc)
{
    if (msg.MSGTYPE & PCAN_MESSAGE_ECHO) ++mHealth->echoFrames; // issue #4 7552123787: counted only
    const quint64 us = quint64(stamp.micros) + quint64(stamp.millis)*1000ULL + quint64(stamp.millis_overflow)*0x100000000ULL*1000ULL;
    if (mActiveSink && (msg.MSGTYPE & PCAN_MESSAGE_ECHO)) {
        // Issue #17: the echo of a frame this session sent says it went out on the bus. It is not
        // a received frame: not counted as received, not in the frame list, not given to the JS
        // logic. Issue #22 7786569171: the frame table shows it as sent.
        mHealth->ackErrorStreak = 0; // a frame was acknowledged
        mHealth->ackErrorStreakFirstUs = -1;
        if (msg.LEN <= 8 && !(msg.MSGTYPE & (PCAN_MESSAGE_RTR | PCAN_MESSAGE_FD | PCAN_MESSAGE_STATUS | PCAN_MESSAGE_ERRFRAME))) {
            CommFrame echo;
            echo.setFrameType(CommFrame::CANDataFrame);
            echo.setFrameId(msg.ID);
            echo.setExtendedFrameFormat(msg.MSGTYPE & PCAN_MESSAGE_EXTENDED);
            echo.setPayload(QByteArray(reinterpret_cast<const char*>(msg.DATA), msg.LEN));
            echo.setTimeStamp(CommFrame::TimeStamp(0, qint64(us)));
            if (mActiveSink->echoed(echo)) ++mHealth->txConfirmed;
        }
        return;
    }
    ++mHealth->received; // accepted API output, including health/RTR; not proof of Trace completeness
    PcanHealth::observeClock(*mHealth, qint64(us), PcanHealth::nowMs()); // issue #2 time base pairs
    // Exclusive classification matches the existing Status-before-Error handling.
    if (msg.MSGTYPE & PCAN_MESSAGE_STATUS) ++mHealth->statusFrames;
    else if (msg.MSGTYPE & PCAN_MESSAGE_ERRFRAME) ++mHealth->errorFrames;
    else if (msg.MSGTYPE & PCAN_MESSAGE_RTR) ++mHealth->rtrFrames;
    else ++mHealth->dataFrames;
    const bool health = msg.MSGTYPE & (PCAN_MESSAGE_ERRFRAME | PCAN_MESSAGE_STATUS);
    if (health) {
        ++mHealth->rawHealthNotSaved;
        mHealth->incomplete = true; // payload remains in display queue only, not a durable journal
        if (msg.MSGTYPE & PCAN_MESSAGE_STATUS) {
            const DWORD bits = (DWORD(msg.DATA[0])<<24) | (DWORD(msg.DATA[1])<<16) | (DWORD(msg.DATA[2])<<8) | msg.DATA[3];
            if (bits) { fail("status frame bits",bits,false); }
            if (bits & PCAN_ERROR_BUSOFF) { release(); return; }
        } else {
            fail("CAN error frame; raw counters retained",rc,false);
            // Issue #17: PCAN error frame: ID = error type, DATA[0] = direction (0 transmit),
            // DATA[1] = position in the bit stream (25 = ACK slot): nobody acknowledged the frame
            // being sent, and the controller sends it again by itself.
            if (mActiveSink && msg.ID != 0 && msg.LEN >= 2 && msg.DATA[0] == 0 && msg.DATA[1] == 25) {
                ++mHealth->txAckErrors;
                if (mHealth->ackErrorStreakFirstUs.load() < 0) mHealth->ackErrorStreakFirstUs = qint64(us);
                const quint64 streak = ++mHealth->ackErrorStreak;
                const int threshold = std::max(1, mActiveSink->writePolicy().ackErrorStop);
                if (streak >= quint64(threshold)) { stopOnAckErrors(streak, threshold, qint64(us)); return; }
            }
        }
    }
    if (!health && (msg.LEN > 8 || msg.ID > ((msg.MSGTYPE & PCAN_MESSAGE_EXTENDED) ? 0x1fffffffU : 0x7ffU) ||
                    (msg.MSGTYPE & (PCAN_MESSAGE_FD | PCAN_MESSAGE_ECHO)))) {
        ++mHealth->invalidFrames; // issue #4 7552123787
        fail("Unexpected non-Classic/passive message",rc); return;
    }
    if (const bool extended = (msg.MSGTYPE & PCAN_MESSAGE_EXTENDED) != 0;
        !health && !(msg.MSGTYPE & PCAN_MESSAGE_RTR) && DiagnosticIds::isDiagnostic(msg.ID, extended)) {
        // Issue #4 7552123787; issue #18: requests and answers apart.
        if (DiagnosticIds::isDiagnosticResponse(msg.ID, extended)) ++mHealth->diagnosticResponseRx;
        else ++mHealth->diagnosticRequestRx;
    }
    CommFrame frame;
    frame.setFrameType(health ? CommFrame::ErrorFrame : (msg.MSGTYPE & PCAN_MESSAGE_RTR) ? CommFrame::RemoteRequestFrame : CommFrame::CANDataFrame);
    if (health) frame.setError(CommFrame::UnknownError);
    else frame.setFrameId(msg.ID);
    frame.setExtendedFrameFormat(!health && (msg.MSGTYPE & PCAN_MESSAGE_EXTENDED));
    frame.setPayload(QByteArray(reinterpret_cast<const char*>(msg.DATA),health ? 8 : msg.LEN));
    frame.setTimeStamp(CommFrame::TimeStamp(0, qint64(us)));
    frame.setReceived(true); frame.setBus(0);
    // Issue #4: the live-input sink takes every frame of its session first; the display
    // queue below may be paused or full without affecting it.
    if (mLiveSink) mLiveSink->offer(frame);
    CommFrame* slot = isCapSuspended() ? nullptr : getQueue().get();
    if (slot) { *slot = frame; getQueue().queue(); }
    else {
        const auto dropped = ++mDisplayDropped;
        mHealth->dropped = dropped;
        if (dropped == 1 && !event("displayDroppedFrames first drop; receiver/official Trace continue")) release();
    }
}
void PCANBasicConnection::drain()
{
    if (!mInitialized || !mReading || mDraining || mClosing) return;
    const auto batchStarted = PcanHealth::nowMs();
    auto measureBatch = qScopeGuard([this, batchStarted] {
        mHealth->maxDrainMs = qMax(mHealth->maxDrainMs.load(), PcanHealth::nowMs() - batchStarted);
        // A fatal release inside this batch must publish its duration before the
        // diagnostic worker can commit final metadata.
        if (mDiagnosticStopPending && mDiagnostics) {
            mDiagnosticStopPending = false;
            if (!mTraceNamingPending) mDiagnostics->requestStop();
        }
    });
    mDraining = true;
#ifdef Q_OS_WIN
    if (mNotifier) mNotifier->setEnabled(false);
#endif
    bool empty = false;
    int reads = 0;
    mDrainReads = 0;
    // Issue #4 7535146172 part 2: the bound is the "reads per batch" setting (default 4096).
    const int batchReads = mReadsPerBatch.load();
    // Record how this batch ended and publish it when this is the final drain.
    auto recordExit = qScopeGuard([this, &empty, &reads, batchReads] {
        mLastDrainReads = reads;
        mLastDrainExit = empty ? 1 : (reads >= batchReads && mInitialized && mReading) ? 2 : 3;
        // Declared after measureBatch, so this runs first: publish before any deferred requestStop().
        publishFinalDrain(mLastDrainExit, mLastDrainReads);
    });
    // Yield only to this worker's event loop: stop/health checks must remain serviceable under load.
    for (int n=0; n<batchReads && mInitialized && mReading; ++n) {
        ++reads;
        mDrainReads = reads;
        TPCANMsg msg{}; TPCANTimestamp stamp{};
        mHealth->readerActive = true;
        mHealth->readerProgress = PcanHealth::nowMs();
        ++mHealth->readSequence; // odd while Read metrics are changing; sampler never retries
        operation(PcanHealth::Operation::Read);
        mHealth->readStart = PcanHealth::nowMs();
        mHealth->readInProgress = true;
        const auto s = mApi->read(mChannel,&msg,&stamp); // sole CAN_Read consumer
        operation(PcanHealth::Operation::Idle);
        const auto completed = PcanHealth::nowMs();
        mHealth->readComplete = completed;
        mHealth->maxReadMs = qMax(mHealth->maxReadMs.load(), completed - mHealth->readStart.load());
        if (s == PCAN_ERROR_OK) { ++mHealth->readOK; mHealth->lastReadOK = completed; }
        else if (s == PCAN_ERROR_QRCVEMPTY) ++mHealth->readEmpty;
        else { ++mHealth->readErrors; mHealth->lastReadError = s;
            if (s & PCAN_ERROR_OVERRUN) ++mHealth->overruns;
            if (s & PCAN_ERROR_QOVERRUN) ++mHealth->queueOverruns;
        }
        mHealth->readerProgress = completed;
        mHealth->readInProgress = false;
        ++mHealth->readSequence;
        if (s == PCAN_ERROR_QRCVEMPTY) { empty = true; break; }
        if (s != PCAN_ERROR_OK) {
            fail("CAN_Read status",s,false);
            // Only documented bus-status output is interpreted on a non-OK read.
            if (!(s & ~busBits) && (msg.MSGTYPE & PCAN_MESSAGE_STATUS)) accept(msg,stamp,s);
            if ((s & PCAN_ERROR_BUSOFF) || (s & ~(busBits | lossBits))) { release(); break; }
        } else accept(msg,stamp,s);
    }
    mDraining = false;
#ifdef Q_OS_WIN
    if (mNotifier && mInitialized && mReading && !mClosing) mNotifier->setEnabled(true);
#endif
    if (!empty && mInitialized && mReading && !mContinuation) {
        mContinuation = true;
        const auto generation = mGeneration;
        QTimer::singleShot(0,this,[this, generation] {
            if (generation != mGeneration || mRetired) return;
            mContinuation = false;
            drain();
        });
    }
}
void PCANBasicConnection::monitor()
{
    if (!mInitialized || mClosing) return;
    if (!mLiveSession) { // a capture must still have Trace ON; a live-input session has none
        DWORD active = 0;
        ++mHealth->traceSequence;
        operation(PcanHealth::Operation::TraceCheck);
        const auto s = mApi->get(mChannel,PCAN_TRACE_STATUS,&active,sizeof(active));
        operation(PcanHealth::Operation::Idle);
        mHealth->traceStatus = s;
        mHealth->traceActive = s == PCAN_ERROR_OK && active == PCAN_PARAMETER_ON;
        mHealth->traceChecked = PcanHealth::nowMs();
        ++mHealth->traceSequence;
        if (s != PCAN_ERROR_OK || active != PCAN_PARAMETER_ON) { fail("Trace inactive/failed",s); return; }
    }
    operation(PcanHealth::Operation::StatusCheck);
    const auto s = mApi->status(mChannel);
    operation(PcanHealth::Operation::Idle);
    if (s != PCAN_ERROR_OK && s != mLastStatus) fail("CAN_GetStatus",s,false);
    mLastStatus = s;
    if ((s & PCAN_ERROR_BUSOFF) || (s & ~(busBits | lossBits))) { release(); return; }
    drain(); // watchdog also covers a missed receive signal; never another reader thread
    const auto dropped = mDisplayDropped.load();
    if (mInitialized && dropped != mReportedDisplayDropped) {
        mReportedDisplayDropped = dropped;
        publishStatus(getStatus()); // at most 4 GUI updates/second; acquisition stays in this worker
    }
}
bool PCANBasicConnection::finalizeTraceNames()
{
    // Only inspect/rename after confirmed Trace OFF and successful device release.
    if (!mHealth || mInitialized || mTrace || mReleaseUnknown ||
        !mHealth->traceAfterClose.completed.load() || !mHealth->traceAfterClose.valueValid.load() ||
        mHealth->traceAfterClose.value.load() != PCAN_PARAMETER_OFF) return !mTraceNamingPending.load();

    mNamingInProgress = true;
    operation(PcanHealth::Operation::Naming);
    auto namingFinished = qScopeGuard([this] { operation(PcanHealth::Operation::Idle); mNamingInProgress = false; });
    // The device is already released. Close only storage-query admission and
    // wait for its in-flight observation; Diagnostics must still commit metadata
    // after naming. A timeout retains the owner for an explicit retry.
    if (mDiagnostics && !mDiagnostics->quiesceStorage(2000)) {
        mTraceNamingPending = true;
        const QString message = "Trace storage observation still in flight; naming deferred; retry Stop explicitly";
        event(message); emit error(message); return false;
    }
    const QRegularExpression original(QStringLiteral("^PCAN_USBBUS1(?:_[0-9]+)?\\.trc$"),
                                      QRegularExpression::CaseInsensitiveOption);
    const QDir dir(mSessionDirectory);
    const QString prefix = mTracePrefix;
    const QRegularExpression named(QStringLiteral("^%1PCAN_USBBUS1(?:_[0-9]+)?\\.trc$")
        .arg(QRegularExpression::escape(prefix)), QRegularExpression::CaseInsensitiveOption);
    if (!dir.exists() || !dir.isReadable()) {
        mTraceNamingPending = true; mFailure = true; mHealth->captureFailure = true;
        const QString message = "Trace directory unavailable for final verification: " + mSessionDirectory;
        event(message, PCAN_ERROR_RESOURCE); emit error(message); return false;
    }

    QFileInfoList volumes, alreadyNamed;
    QStringList unexpected;
    for (const auto& file : dir.entryInfoList(QDir::Files | QDir::NoSymLinks, QDir::Name)) {
        if (file.suffix().compare("trc", Qt::CaseInsensitive) != 0) continue;
        if (original.match(file.fileName()).hasMatch()) volumes.append(file);
        else if (named.match(file.fileName()).hasMatch()) alreadyNamed.append(file);
        else unexpected.append(file.absoluteFilePath());
    }
    if (volumes.isEmpty() && alreadyNamed.isEmpty()) {
        if (mHealth->received.load() == 0 && unexpected.isEmpty()) {
            mTraceNamingPending = false;
            if (mRuntimeLogging) event("Trace file check: no received frames and no .trc file; state=no_data_not_saved; completeness UNKNOWN");
            return true;
        }
        mTraceNamingPending = true; mFailure = true; mHealth->captureFailure = true;
        const QString message = unexpected.isEmpty()
            ? QString("Trace file missing after %1 received API frames: %2").arg(mHealth->received.load()).arg(mSessionDirectory)
            : "Trace filename mismatch in " + mSessionDirectory + "; found: " + unexpected.join(", ");
        event(message, PCAN_ERROR_RESOURCE); emit error(message); return false;
    }

    if (!unexpected.isEmpty()) {
        mTraceNamingPending = true; mFailure = true; mHealth->captureFailure = true;
        const QString message = "Unrecognized Trace filename(s) in " + mSessionDirectory + ": " + unexpected.join(", ");
        event(message, PCAN_ERROR_RESOURCE); emit error(message); return false;
    }
    const auto allVolumes = volumes + alreadyNamed;
    bool anyNonEmpty = false;
    for (const auto& file : allVolumes) if (file.size() > 0) { anyNonEmpty = true; break; }
    if (mHealth->received.load() == 0 && !anyNonEmpty) {
        mTraceNamingPending = false;
        if (mRuntimeLogging) event("Trace file check: no received frames and no non-empty .trc; state=no_data_not_saved; completeness UNKNOWN");
        return true;
    }
    for (const auto& file : allVolumes) {
        if (file.size() <= 0) {
            mTraceNamingPending = true; mFailure = true; mHealth->captureFailure = true;
            const QString message = "Empty Trace volume after received API frames: " + file.absoluteFilePath();
            event(message, PCAN_ERROR_RESOURCE); emit error(message); return false;
        }
    }
    for (const auto& file : volumes) {
        const QString target = dir.filePath(prefix + file.fileName());
        QFile source(file.absoluteFilePath());
        if (!source.rename(target)) {
            mTraceNamingPending = true; mFailure = true; mHealth->captureFailure = true;
            const QString message = "Trace file naming failed; source retained: " + file.absoluteFilePath() +
                "; target=" + target + "; reason=" + source.errorString();
            event(message, PCAN_ERROR_RESOURCE); emit error(message); return false;
        }
    }
    mTraceNamingPending = false;
    return true;
}

void PCANBasicConnection::release(const char* reason)
{
    if (mClosing) return;
    // A release inside the final drain ends it as ended_by_error_or_release. Publish that
    // (count includes the read that caused it) before markEnded and the stop request,
    // so Diagnostics never commits final metadata ahead of the final-drain outcome.
    if (mDraining && mFinalDrain) publishFinalDrain(3, mDrainReads);
    const auto endedUtc = QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs);
    const auto endedMono = PcanHealth::nowMs();
    // Issue #16: the JS Logic versions that ran on the session's sink (a send session's logic starts
    // after the session; a capture's passive JS before it), for its name and session.json.
    const QStringList logic = mLiveSink ? mLiveSink->logicVersions() : QStringList();
    const QJsonArray groups = mLiveSink ? groupsRecord(mLiveSink->logicGroups()) : QJsonArray(); // savvycan-cap#2
    bool ending = false;
    {
        // Issue #4 7540360218: the duration in the folder's name ends at the session's first end.
        QMutexLocker folders(&mFolderMutex);
        if (!mFolders.isEmpty() && mFolders.last().current && mFolders.last().endedMono < 0) {
            mFolders.last().endedMono = endedMono;
            mFolders.last().logic = logic;
            mFolders.last().labels.groups = groups;
            ending = true;
        }
    }
    mClosing = true;
    mReading = false; // the session is over for the reader even if release stays UNKNOWN
    mActiveSink.reset();
    mLiveSink.reset(); // the simulation gets no frame after its session ends
    if (const auto send = std::atomic_exchange(&mSendSink, std::shared_ptr<PcanSendSink>()))
        send->close(QStringLiteral("session ended")); // sendFrame refuses from here on
    if (mHealth) { ++mHealth->traceSequence; mHealth->traceChecked = -1; }
    ++mGeneration;
    mContinuation = false;
    // A failure may run inside either source's event handler. Keep the stopped
    // QObject alive until its owner has quiesced the worker before destruction.
    if (mMonitor) mMonitor->stop();
#ifdef Q_OS_WIN
    if (mNotifier) { mNotifier->setEnabled(false); mNotifier->setHandle(nullptr); }
#endif
    if (mInitialized) {
        if (mTrace || !traceClosureSafe()) {
            mTraceClosure = TraceClosure::Unknown;
            // A retry is a new observation, never reuse an earlier completed readback.
            for (auto* op : {&mHealth->traceBeforeClose, &mHealth->traceClose, &mHealth->traceAfterClose}) {
                op->completed = false; op->valueValid = false; op->attempted = false;
            }
            DWORD active = 0;
            mHealth->traceBeforeClose.startedMs = PcanHealth::nowMs();
            mHealth->traceBeforeClose.attempted = true;
            operation(PcanHealth::Operation::TraceCheck);
            auto s = mApi->get(mChannel,PCAN_TRACE_STATUS,&active,sizeof(active));
            finishTraceObservation(mHealth->traceBeforeClose, s, active, true);
            if (s != PCAN_ERROR_OK || active != PCAN_PARAMETER_ON) { mFailure = true; event("Final Trace status unexpected",s); }
            DWORD off = PCAN_PARAMETER_OFF;
            mHealth->traceClose.startedMs = PcanHealth::nowMs();
            mHealth->traceClose.attempted = true;
            operation(PcanHealth::Operation::TraceOff);
            s = mApi->set(mChannel,PCAN_TRACE_STATUS,&off,sizeof(off));
            finishTraceObservation(mHealth->traceClose, s, off, false);
            if (s == PCAN_ERROR_OK) {
                active = PCAN_PARAMETER_ON;
                mHealth->traceAfterClose.startedMs = PcanHealth::nowMs();
                mHealth->traceAfterClose.attempted = true;
                operation(PcanHealth::Operation::TraceCheck);
                s = mApi->get(mChannel,PCAN_TRACE_STATUS,&active,sizeof(active));
                finishTraceObservation(mHealth->traceAfterClose, s, active, true);
                if (s == PCAN_ERROR_OK) mTraceClosure = active == PCAN_PARAMETER_OFF ?
                    TraceClosure::ConfirmedOff : active == PCAN_PARAMETER_ON ? TraceClosure::Active : TraceClosure::Unknown;
                if (s != PCAN_ERROR_OK || active != PCAN_PARAMETER_OFF) {
                    mFailure = true; event("Trace disable verification failed",s);
                }
            } else { mFailure = true; event("Trace disable failed",s); }
            mTrace = false;
        }
#ifdef Q_OS_WIN
        if (mReceiveEvent) {
            HANDLE none = nullptr;
            operation(PcanHealth::Operation::EventUnregister);
            const auto s = mApi->set(mChannel,PCAN_RECEIVE_EVENT,&none,sizeof(none));
            if (s != PCAN_ERROR_OK) { mFailure = true; event("Receive event unregister failed",s); }
        }
#endif
        operation(PcanHealth::Operation::Uninitialize);
        const auto s = mApi->uninitialize(mChannel);
        operation(PcanHealth::Operation::Idle);
        if (s != PCAN_ERROR_OK) { mReleaseUnknown = true; mFailure = true; event("CAN_Uninitialize failed; resource release UNKNOWN",s); emit error("PCAN uninitialize failed; resource release UNKNOWN"); }
        else { mInitialized = false; mReleaseUnknown = false; mDeviceReleased = true; }
    }
#ifdef Q_OS_WIN
    // Do not free an event still potentially owned by the driver after failed uninitialize.
    if (mReceiveEvent && !mInitialized) { CloseHandle(mReceiveEvent); mReceiveEvent = nullptr; }
#endif
    // A live-input session asked for no Trace files; it has nothing to name or verify.
    if (!mInitialized && !mReleaseUnknown && !mLiveSession) finalizeTraceNames();
    publishStatus(CANCon::NOT_CONNECTED);
    if (mEvents.isOpen()) {
        event(QString("session stopped; displayDroppedFrames=%1; completeness=%2 (no end-to-end proof); release=%3")
              .arg(mDisplayDropped.load()).arg(mFailure ? "FAILED/UNKNOWN" : "UNKNOWN").arg(mInitialized ? "UNKNOWN" : "released"));
        operation(PcanHealth::Operation::JournalClose);
        mEvents.close();
        operation(PcanHealth::Operation::Idle);
    }
    if (mHealth) {
        mHealth->traceActive = false;
        // OFF is an observation only when the actual final readback confirmed it.
        mHealth->traceChecked = mHealth->traceAfterClose.valueValid && mHealth->traceAfterClose.value == PCAN_PARAMETER_OFF ?
            mHealth->traceAfterClose.monoMs.load() : -1;
        ++mHealth->traceSequence;
        mHealth->readerActive = false;
        mHealth->captureFailure = mFailure.load();
        mHealth->releaseUnknown = mReleaseUnknown.load();
    }
    if (mDiagnostics) {
        const QString endReason = mReleaseUnknown ? "resource_release_unknown" :
            !mCaptureStarted ? "startup_failure" : QString::fromLatin1(reason);
        ++mHealth->finalRevision;
        if (ending) mDiagnostics->addMetadata(QStringLiteral("js_logic_versions"), QJsonArray::fromStringList(logic));
        if (ending) mDiagnostics->addMetadata(QStringLiteral("send_logic_groups"), groups);
        mDiagnostics->markEnded(endReason, endedUtc, endedMono);
        if (mDraining) mDiagnosticStopPending = true;
        else if (!mTraceNamingPending) mDiagnostics->requestStop();
    }
    mClosing = false;
}
void PCANBasicConnection::publishFinalDrain(int exit, int reads)
{
    // Once per Stop. Facts only: reaching the call limit means an unread tail is possible,
    // not proven; an observed empty queue is not a completeness proof either.
    if (!mFinalDrain || !mHealth || !exit) return;
    mFinalDrain = false;
    mHealth->finalDrainReads = reads;
    mHealth->finalDrainExit = exit; // publication gate, stored after the count
    event(QString("final drain: %1; CAN_Read calls=%2").arg(PcanHealth::finalDrainName(exit)).arg(reads));
}
void PCANBasicConnection::piStop()
{
    // Drain the queue at the stop boundary; bounded so a live bus cannot prevent stop.
    if (mEvents.isOpen()) event("stop requested; bounded final drain; unread tail/arrivals at stop not guaranteed");
    // Only a Stop of an active capture has a final drain. After an earlier failure/release
    // the session is already closed; recording here would overwrite its final event.
    const bool active = mInitialized && mReading && !mClosing;
    mLastDrainExit = 0; mLastDrainReads = 0; // stays "not_run" if drain() returns early
    mFinalDrain = active; // drain() publishes the outcome itself, before any stop request
    drain();
    mFinalDrain = false;
    if (active && mHealth) {
        if (mLastDrainExit == 2) {
            // The bound stays (a Stop must finish), but frames that arrived before the
            // Stop request may remain unread and therefore absent from Trace. That is a
            // possible loss inside the requested interval: never present it as a clean stop.
            const QString message = QString("final drain reached read-call limit (%1 CAN_Read calls); "
                                            "unread tail before Stop possible").arg(mLastDrainReads);
            mFailure = true; mHealth->captureFailure = true;
            { QMutexLocker lock(&mHealth->textMutex); mHealth->lastFailure = message; }
            event(message + "; capture completeness FAILED/UNKNOWN");
            emit error(message + "; completeness FAILED/UNKNOWN");
        }
    }
    release("normal_stop");
}
void PCANBasicConnection::piSuspend(bool suspended)
{
    // Suspension affects display only. Never flush a concurrently read SPSC queue.
    setCapSuspended(suspended);
    if (suspended && mHealth) mHealth->displayWasSuspended = true;
    if (mInitialized && !event(suspended ? "display suspended; receive/Trace continue" : "display resumed")) release();
}
void PCANBasicConnection::piSetBusSettings(int index, CANBus bus)
{
    if (index != 0) return;
    // Settings are immutable during capture; no resets, auto-recovery or active mode.
    if (!bus.isListenOnly() || bus.isCanFD() || !bus.isActive() ||
        bus.getSpeed() != mBusData[0].mBus.getSpeed()) {
        if (mReading && !event("Rejected runtime bus setting change; passive capture unchanged")) {
            release();
            return;
        }
        emit error("PCAN capture settings are fixed; stop and create a new passive connection");
    }
}
