#include "afm/afmdiagbridge.h"

#include "bus_protocols/diagnosticsettings.h"
#include "bus_protocols/isotp_handler.h"
#include "bus_protocols/uds_handler.h"
#include "connections/canconmanager.h"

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

bool ends(TransmitState state)
{
    return state == TransmitState::Refused || state == TransmitState::Failed || state == TransmitState::NotSent
        || state == TransmitState::LateFailed;
}
} // namespace

AfmDiagBridge::AfmDiagBridge(std::shared_ptr<AfmSimShared> shared, CANConnection *session, int busBase, int buses,
                             int responseWindowMs, std::function<bool()> allowed, QObject *parent)
    : QObject(parent), mShared(std::move(shared)), mSession(session), mBusBase(busBase), mBuses(buses), mAllowed(std::move(allowed))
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
    if (ticket.pending() && ticket.id) mTickets.insert(ticket.id, {command.request, command.protocol()});
    result(command.request, command.protocol(), QStringLiteral("send"), transmitStateName(ticket.state), ticket.detail);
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
    result(issued.request, issued.protocol, QStringLiteral("send"), transmitStateName(ticket.state), ticket.detail);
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
    ++mShared->diagTimeouts;
    result(mCurrent.request, mCurrent.protocol, QStringLiteral("timeout"), {},
           QStringLiteral("no answer within the response window"));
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
