#include "afm/afmdiagbridge.h"

#include "bus_protocols/diagnosticnotes.h"
#include "bus_protocols/diagnosticsettings.h"
#include "bus_protocols/isotp_handler.h"
#include "bus_protocols/uds_handler.h"
#include "connections/canconmanager.h"

#include <algorithm>

namespace {
QString attributionName(ISOTP_MESSAGE::Attribution attribution)
{
    switch (attribution) {
    case ISOTP_MESSAGE::Attribution::Matched: return QStringLiteral("matched");
    case ISOTP_MESSAGE::Attribution::Uncertain: return QStringLiteral("uncertain");
    case ISOTP_MESSAGE::Attribution::Unrelated: break;
    }
    return QStringLiteral("unrelated");
}

qint64 pcanUs(const CommFrame::TimeStamp &t)
{
    return qint64(t.seconds()) * 1000000 + t.microSeconds();
}

bool ends(TransmitState state)
{
    return state == TransmitState::Refused || state == TransmitState::Failed || state == TransmitState::NotSent
        || state == TransmitState::LateFailed;
}
} // namespace

AfmDiagBridge::AfmDiagBridge(std::shared_ptr<AfmSimShared> shared, CANConnection *session, int busBase, int buses,
                             int responseWindowMs, std::function<bool()> allowed, QObject *parent, int requestAttempts)
    : QObject(parent), mShared(std::move(shared)), mSession(session), mCounting(session), mBusBase(busBase), mBuses(buses),
      mAttempts(std::max(1, requestAttempts)), mResponseWindowMs(responseWindowMs), mAllowed(std::move(allowed))
{
    CANConnection *const sessionConnection = session;
    mIso = new ISOTP_HANDLER(mNoFrames,
        ISOTP_HANDLER::TicketSendCallback([this](const CommFrame &frame) { return submit(frame); }),
        [] { return CANConManager::getInstance()->getNumBuses(); },
        [sessionConnection](ISOTP_HANDLER *handler) -> QMetaObject::Connection {
            // Only the run's send session: its received frames, numbered globally.
            return QObject::connect(CANConManager::getInstance(), &CANConManager::protocolFramesReceived, handler,
                                    [handler, sessionConnection](CANConnection *connection, const QVector<CommFrame> &frames) {
                                        if (connection == sessionConnection) handler->rapidFrames(frames);
                                    });
        }, 0);
    connect(CANConManager::getInstance(), &CANConManager::frameTransmitResult, mIso, &ISOTP_HANDLER::transmitResult);
    connect(CANConManager::getInstance(), &CANConManager::frameConfirmed, this, &AfmDiagBridge::confirmed);
    connect(CANConManager::getInstance(), &CANConManager::frameConfirmed, mIso, &ISOTP_HANDLER::frameConfirmed); // issue #19 item 5
    mUds = new UDS_HANDLER(mIso, [] { return CANConManager::getInstance()->getNumBuses(); }, {});
    connect(mIso, &ISOTP_HANDLER::sendResult, this, &AfmDiagBridge::sendResult);
    connect(mIso, &ISOTP_HANDLER::newISOMessage, this, &AfmDiagBridge::isoMessage);
    connect(mUds, &UDS_HANDLER::newUDSMessage, this, &AfmDiagBridge::udsMessage);
    mIso->setFlowCtrl(true);
    mIso->setReception(true);
    // The ISO-TP handler's response window decides when a request is no longer answered.
    mIso->setResponseWindow(responseWindowMs);
    mIso->setFlowControlTimeout(DiagnosticSettings::load().isotpFlowControlMs); // N_Bs (issue #4 7535146172)
    mTimer.setInterval(50);
    connect(&mTimer, &QTimer::timeout, this, &AfmDiagBridge::checkTimeout);
    mTimer.start();
}

AfmDiagBridge::~AfmDiagBridge()
{
    mTimer.stop();
    delete mUds; // deletes mIso
}

SendTicket AfmDiagBridge::submit(const CommFrame &frame)
{
    SendTicket refused;
    const int bus = int(frame.getBus());
    if (bus < mBusBase || bus >= mBusBase + mBuses)
        refused.detail = QStringLiteral("bus %1 is not on this run's send session (buses %2..%3)")
                             .arg(bus).arg(mBusBase).arg(mBusBase + mBuses - 1);
    else if (!mAllowed || !mAllowed())
        refused.detail = QStringLiteral("the send session is not open for this run");
    else
        return CANConManager::getInstance()->submitFrame(frame);
    return refused;
}

void AfmDiagBridge::run(const QVector<AfmDiagCommand> &commands)
{
    for (const AfmDiagCommand &command : commands) {
        switch (command.kind) {
        case AfmDiagCommand::IsoTpFilter: mIsoFilters.append(Filter{command.bus, command.id, command.mask}); applyFilters(); break;
        case AfmDiagCommand::IsoTpClear: mIsoFilters.clear(); applyFilters(); break;
        case AfmDiagCommand::UdsFilter: mUdsFilters.append(Filter{command.bus, command.id, command.mask}); applyFilters(); break;
        case AfmDiagCommand::UdsClear: mUdsFilters.clear(); applyFilters(); break;
        case AfmDiagCommand::IsoTpPadding: mIso->setPadByte(char(command.padding)); break;
        case AfmDiagCommand::IsoTpSend:
        case AfmDiagCommand::UdsSend: send(command); break;
        }
    }
}

// The handler receives what either protocol's filters take; each callback gets only its own.
void AfmDiagBridge::applyFilters()
{
    mIso->clearAllFilters();
    for (const Filter &f : mIsoFilters) mIso->addFilter(f.bus, f.id, f.mask);
    for (const Filter &f : mUdsFilters) mIso->addFilter(f.bus, f.id, f.mask);
}

bool AfmDiagBridge::matches(const QVector<Filter> &filters, const ISOTP_MESSAGE &message)
{
    for (const Filter &f : filters)
        if (int(message.getBus()) == f.bus && (message.frameId() & f.mask) == f.id) return true;
    return false;
}

void AfmDiagBridge::send(const AfmDiagCommand &command)
{
    if (mCurrent.open && !mCurrent.answered) {
        ++mShared->diagTimeouts;
        result(mCurrent.request, mCurrent.protocol, QStringLiteral("timeout"), {},
               QStringLiteral("replaced by request %1 before an answer").arg(command.request));
    }
    transmit(command, 1);
}

void AfmDiagBridge::transmit(const AfmDiagCommand &command, int attempt)
{
    mCurrent = {};
    SendTicket ticket;
    if (command.kind == AfmDiagCommand::IsoTpSend) {
        ticket = mIso->sendISOTPFrame(command.bus, int(command.id), command.data);
    } else {
        UDS_MESSAGE message;
        message.setBus(command.bus);
        message.setFrameId(command.id);
        message.setExtendedFrameFormat(command.id > 0x7FF);
        message.service = command.service;
        message.subFuncLen = command.subFuncLen;
        message.subFunc = int(command.subFunc);
        message.setPayload(command.data);
        ticket = mUds->sendUDSFrame(message);
    }
    mCurrent = {command.request, command.protocol(), ticket.id, !ends(ticket.state), false};
    mCurrent.attempt = attempt;
    mCurrent.command = command;
    mCurrent.multiFrame = mIso->multiFrameRequest(ticket.id);
    if (ticket.pending() && ticket.id) mTickets.insert(ticket.id, {command.request, command.protocol(), attempt});
    result(command.request, command.protocol(), QStringLiteral("send"), transmitStateName(ticket.state),
           attemptText(attempt, ticket.detail));
}

QString AfmDiagBridge::attemptText(int attempt, const QString &detail) const
{
    if (attempt <= 1) return detail;
    return QStringLiteral("attempt %1 of %2 (sent again: no answer to the previous one)%3")
        .arg(attempt).arg(mAttempts).arg(detail.isEmpty() ? QString() : QStringLiteral(": ") + detail);
}

// Issue #17: the driver's echo of the current request's first frame: it is on the bus.
void AfmDiagBridge::confirmed(quint64 ticket, qint64 pcanUs)
{
    if (!ticket || !mCurrent.ticket) return;
    if (mCurrent.multiFrame && !mCurrent.lastConfirmed && ticket != mCurrent.ticket &&
        ticket == mIso->lastFrameTicket(mCurrent.ticket)) {
        mCurrent.lastConfirmed = true; // issue #19 item 2: all of it is on the bus
        note(QStringLiteral("sent_whole"), QJsonObject{{"last_frame_pcan_us", pcanUs}});
        return;
    }
    if (ticket != mCurrent.ticket || mCurrent.confirmed) return;
    mCurrent.confirmed = true;
    mCurrent.sentUs = pcanUs;
    note(QStringLiteral("sent"), QJsonObject{{"sent_pcan_us", pcanUs}});
}

// diagnostics.jsonl: the current request's number, attempt and ticket with fields.
void AfmDiagBridge::note(const QString &event, QJsonObject fields) const
{
    fields.insert("request", qint64(mCurrent.request));
    fields.insert("protocol", mCurrent.protocol);
    fields.insert("attempt", mCurrent.attempt);
    fields.insert("attempts", mAttempts);
    fields.insert("ticket", qint64(mCurrent.ticket));
    DiagnosticNotes::note(QStringLiteral("send_logic"), event, std::move(fields));
}

void AfmDiagBridge::sendResult(const SendTicket &ticket)
{
    if (!ticket.id) { // a multi-frame request stopped: a consecutive frame was not admitted
        if (!mCurrent.request) return;
        result(mCurrent.request, mCurrent.protocol, QStringLiteral("send"), transmitStateName(ticket.state), ticket.detail);
        mCurrent.open = false;
        return;
    }
    const auto it = mTickets.constFind(ticket.id);
    if (it == mTickets.constEnd()) return; // a consecutive frame: the request's state is its first frame's
    const Issued issued = *it;
    if (ticket.state != TransmitState::Unknown) mTickets.remove(ticket.id); // UNKNOWN may be followed by a late result
    result(issued.request, issued.protocol, QStringLiteral("send"), transmitStateName(ticket.state),
           attemptText(issued.attempt, ticket.detail));
    if (ends(ticket.state) && mCurrent.request == issued.request) mCurrent.open = false;
}

void AfmDiagBridge::isoMessage(const ISOTP_MESSAGE &message)
{
    Received received{attributionName(message.attribution), 0};
    if (message.attribution == ISOTP_MESSAGE::Attribution::Matched && mCurrent.request
        && message.requestTicket == mCurrent.ticket) {
        received.request = mCurrent.request;
        const QByteArray &p = message.payload();
        const bool responsePending = p.size() >= 3 && quint8(p[0]) == 0x7F && quint8(p[2]) == 0x78;
        if (!responsePending && !mCurrent.answered) {
            mCurrent.answered = true;
            ++mShared->diagAnswered;
            // Issue #17: a diagnostic response; its time (the answer's first frame) and how long after the send.
            if (mCounting) mCounting->countDiagnosticOutcome(true);
            const qint64 replyUs = pcanUs(message.timeStamp());
            QJsonObject o{{"reply_pcan_us", replyUs}, {"confirmed", mCurrent.confirmed}};
            if (mCurrent.confirmed) {
                o.insert("sent_pcan_us", mCurrent.sentUs);
                o.insert("response_ms", double(replyUs - mCurrent.sentUs) / 1000.0);
            }
            note(QStringLiteral("response"), o);
        }
    }
    if (matches(mIsoFilters, message)) {
        AfmDiagEvent event;
        event.kind = AfmDiagEvent::IsoTp;
        event.bus = int(message.getBus());
        event.id = quint32(message.frameId());
        event.data = message.payload();
        event.request = received.request;
        event.attribution = received.attribution;
        mShared->pushDiagEvent(event);
    }
    if (matches(mUdsFilters, message)) {
        mReceiving = &received;
        mUds->gotISOTPFrame(message); // records the parsed answer; newUDSMessage comes back at once
        mReceiving = nullptr;
    }
}

void AfmDiagBridge::udsMessage(const UDS_MESSAGE &message)
{
    if (!mReceiving) return;
    AfmDiagEvent event;
    event.kind = AfmDiagEvent::Uds;
    event.bus = int(message.getBus());
    event.id = quint32(message.frameId());
    event.service = message.service;
    event.subFunc = message.subFunc;
    event.data = message.payload(); // the whole ISO-TP payload, service byte first (as SavvyCAN)
    event.request = mReceiving->request;
    event.attribution = mReceiving->attribution;
    mShared->pushDiagEvent(event);
}

void AfmDiagBridge::checkTimeout()
{
    if (!mCurrent.open || mIso->awaitingAnswer(mCurrent.ticket)) return;
    mCurrent.open = false;
    if (mCurrent.answered) return;
    if (!mCurrent.confirmed) { // not known to be on the bus (no echo): not a diagnostic timeout, not resent
        ++mShared->diagTimeouts;
        result(mCurrent.request, mCurrent.protocol, QStringLiteral("timeout"), {},
               QStringLiteral("no answer within the response window; no echo: not confirmed sent on the bus, not sent again"));
        return;
    }
    if (mCurrent.multiFrame && !mCurrent.lastConfirmed) {
        // Issue #19 item 2: its first frame is on the bus, its last one not known to be (no echo,
        // or its driver call UNKNOWN): it may still go out; sent again it could reach the ECU twice.
        ++mShared->diagTimeouts;
        result(mCurrent.request, mCurrent.protocol, QStringLiteral("timeout"), {},
               QStringLiteral("no answer within the response window; no echo of the last frame of this multi-frame request: "
                              "not confirmed sent whole on the bus, not sent again"));
        return;
    }
    // Issue #17: confirmed sent, no answer in time: a diagnostic timeout; sent again at once while
    // attempts are left and the session takes it.
    if (mCounting) mCounting->countDiagnosticOutcome(false);
    const bool again = mCurrent.attempt < mAttempts && mAllowed && mAllowed();
    note(QStringLiteral("timeout"), QJsonObject{{"sent_pcan_us", mCurrent.sentUs}, {"window_ms", mResponseWindowMs},
                                                {"sent_again", again}});
    if (again) {
        ++mShared->diagResent;
        const AfmDiagCommand command = mCurrent.command;
        transmit(command, mCurrent.attempt + 1);
        return;
    }
    ++mShared->diagTimeouts;
    result(mCurrent.request, mCurrent.protocol, QStringLiteral("timeout"), {},
           QStringLiteral("no answer within the response window (attempt %1 of %2, confirmed sent on the bus)")
               .arg(mCurrent.attempt).arg(mAttempts));
}

void AfmDiagBridge::result(quint64 request, const QString &protocol, const QString &event, const QString &state,
                           const QString &detail)
{
    AfmDiagEvent e;
    e.kind = AfmDiagEvent::Result;
    e.request = request;
    e.protocol = protocol;
    e.event = event;
    e.state = state;
    e.detail = detail;
    mShared->pushDiagEvent(e);
}
