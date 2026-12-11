#include "isotp_handler.h"
#include "diagnosticnotes.h"
#include <QDebug>
#include <QJsonObject>
#include <atomic>
#include <chrono>

#define CAN_FRAME_SIZE  8
#define FF_PCI_SIZE 2

ISOTP_HANDLER::ISOTP_HANDLER(const QVector<CommFrame> &modelFrames,
                             CanSendCallback sendCb,
                             GetNoOfBusesCallback getBusesCb,
                             PendingConnection<ISOTP_HANDLER> pendingConn )
    : ISOTP_HANDLER(modelFrames,
                    TicketSendCallback([sendCb](const CommFrame &frame) {
                        sendCb(frame);
                        SendTicket ticket;
                        ticket.state = TransmitState::Accepted;
                        ticket.detail = QStringLiteral("handed to the send callback (no confirmation on this path)");
                        return ticket;
                    }),
                    getBusesCb, pendingConn, 0)
{
}

ISOTP_HANDLER::ISOTP_HANDLER(const QVector<CommFrame> &modelFrames,
                             TicketSendCallback sendCb,
                             GetNoOfBusesCallback getBusesCb,
                             PendingConnection<ISOTP_HANDLER> pendingConn,
                             int)
    : modelFrames(modelFrames),
      canSendCallback(sendCb),
      getNoOfBusesCallback(getBusesCb),
      pendingConnection(pendingConn)
{
    useExtendedAddressing = false;
    isReceiving = false;
    issueFlowMsgs = false;
    processAll = false;
    sendPartialMessages = false;
    lastSenderBus = 0;
    lastSenderID = 0;
    padByte = (char)0xAA;
    static std::atomic<int> handlers{0};
    noteHandler = ++handlers;

    connect(&frameTimer, &QTimer::timeout, this, &ISOTP_HANDLER::frameTimerTick);
    updateIsoTpCanFrameInfo();
}

ISOTP_HANDLER::~ISOTP_HANDLER()
{
    disconnect(&frameTimer, &QTimer::timeout, this, &ISOTP_HANDLER::frameTimerTick);
}

void ISOTP_HANDLER::setPadByte(char newpad)
{
    padByte = newpad;
}

void ISOTP_HANDLER::setExtendedAddressing(bool mode)
{
    if (useExtendedAddressing != mode) messageBuffer.clear();
    useExtendedAddressing = mode;
    updateIsoTpCanFrameInfo();
}

void ISOTP_HANDLER::setFlowCtrl(bool state)
{
    issueFlowMsgs = state;
}

void ISOTP_HANDLER::setReception(bool mode)
{
    if (isReceiving == mode) return;
    isReceiving = mode;

    if (isReceiving) {
        if (pendingConnection)
            connection = pendingConnection(this);
        qDebug() << "Enabling reception in ISOTP handler";
    } else {
        if (connection)
            QObject::disconnect(connection);
        qDebug() << "Disabling reception in ISOTP handler";
    }
}

SendTicket ISOTP_HANDLER::sendFrameTracked(const CommFrame &frame)
{
    SendTicket ticket = canSendCallback(frame);
    if (ticket.pending() && ticket.id) issuedTickets.insert(ticket.id);
    return ticket;
}

void ISOTP_HANDLER::transmitResult(const SendTicket &result)
{
    if (!result.id) return;
    const bool flow = flowTickets.contains(result.id);
    if (!flow && !issuedTickets.contains(result.id)) return;
    if (DiagnosticNotes::active()) {
        QJsonObject o{{"handler", noteHandler}, {"ticket", qint64(result.id)},
                      {"state", transmitStateName(result.state)}, {"detail", result.detail}};
        if (flow) o.insert("flow_control", true);
        DiagnosticNotes::note(QStringLiteral("isotp"), QStringLiteral("transmit"), o);
    }
    // UNKNOWN may still be followed by the late result of the same call.
    if (result.state != TransmitState::Unknown) { issuedTickets.remove(result.id); flowTickets.remove(result.id); }
    if (flow) return;
    requestTransmitted(result);
    emit sendResult(result);
}

// Issue #4 7533156359 item 2: a request waits for its answer from when the driver took it, or
// its call went UNKNOWN (it may be on the bus); waiting in the send queue or for the driver is not
// the ECU's time. One the driver failed, or that was not sent, waits for nothing. Never resent.
void ISOTP_HANDLER::requestTransmitted(const SendTicket &result)
{
    const auto update = [&](Pending &p) {
        if (!p.open || (p.ticket != result.id && (!p.lastFrame || p.lastFrame != result.id))) return;
        // A multi-frame request still being sent: its first frame's result starts no window yet.
        if (p.sending && (result.state == TransmitState::Accepted || result.state == TransmitState::Unknown ||
                          result.state == TransmitState::LateAccepted)) return;
        switch (result.state) {
        case TransmitState::Accepted:
        case TransmitState::Unknown:
        case TransmitState::LateAccepted:
            if (!p.deadline) p.deadline = steadyMs() + responseWindowMs;
            if (p.needsEcho && !p.resultSettled) {
                // Round 2: frames of the same delivery come after this result, read no matter when:
                // they stay uncertain. From the next event on (the next delivery) it counts.
                const quint64 ticket = result.id;
                QMetaObject::invokeMethod(this, [this, ticket] {
                    const auto settle = [ticket](Pending &q) { if (q.ticket == ticket || q.lastFrame == ticket) q.resultSettled = true; };
                    settle(pending);
                    for (Pending &q : replaced) settle(q);
                }, Qt::QueuedConnection);
            }
            break;
        case TransmitState::Failed:
        case TransmitState::NotSent:
        case TransmitState::LateFailed:
            p.open = false;
            break;
        case TransmitState::Refused:
        case TransmitState::Queued:
            break;
        }
    };
    update(pending);
    for (Pending &p : replaced) update(p);
}

void ISOTP_HANDLER::dropEnded(qint64 now)
{
    const quint64 session = DiagnosticNotes::session();
    replaced.removeIf([&](const Pending &p) { return !p.open || (p.deadline && now > p.deadline) || p.session != session; });
}

quint64 ISOTP_HANDLER::lastFrameTicket(quint64 ticket) const
{
    return ticket && pending.ticket == ticket && pending.multiFrame && !pending.sending ? pending.lastFrame : 0;
}

bool ISOTP_HANDLER::multiFrameRequest(quint64 ticket) const
{
    return ticket && pending.ticket == ticket && pending.multiFrame;
}

void ISOTP_HANDLER::frameConfirmed(quint64 ticket, qint64 pcanUs)
{
    if (!ticket) return;
    const auto update = [&](Pending &p) {
        if (!p.open || p.sending) return;
        if (p.multiFrame ? p.lastFrame != ticket : p.ticket != ticket) return;
        p.echoUs = pcanUs; // on the bus at pcanUs (round 2: answers read before it are not its)
        if (!p.deadline) p.deadline = steadyMs() + responseWindowMs; // its window starts now at the latest
    };
    update(pending);
    for (Pending &p : replaced) update(p);
}

bool ISOTP_HANDLER::transferEnded()
{
    // Round 2: only a transfer sent through the PCAN send session belongs to its diagnostics record;
    // one on another connection goes on when that session ends.
    if (!transferInSession || transferSession == DiagnosticNotes::session()) return false;
    abortTransfer(TransmitState::NotSent, QStringLiteral("the send session it was begun in ended: the rest is not sent"));
    return true;
}

SendTicket ISOTP_HANDLER::sendISOTPFrame(int bus, int ID, QByteArray data)
{
    // Issue #4 7533156359 item 3: one transfer at a time. What is left of an unfinished multi-frame
    // request (waiting for flow control) is not sent after a new request: it would go out in the
    // middle of the new message. That request never reached the receiver whole: no answer comes.
    if (waitingForFlow || !sendingFrames.isEmpty()) {
        frameTimer.stop();
        sendingFrames.clear();
        waitingForFlow = false;
        if (pending.ticket == requestTicket) pending.open = false;
        DiagnosticNotes::note(QStringLiteral("isotp"), QStringLiteral("aborted"),
            QJsonObject{{"handler", noteHandler}, {"request_ticket", qint64(requestTicket)},
                        {"detail", "ISO-TP transfer aborted, replaced by a new request: the rest is not sent"}});
    }
    // Issue #4 7533156359 item 1: an earlier request still waiting keeps its window, so that its
    // late answer is not taken for this one's (attribute()).
    const qint64 now = steadyMs();
    dropEnded(now);
    if (pending.open && (!pending.deadline || now <= pending.deadline) && pending.session == DiagnosticNotes::session())
        replaced.append(pending);
    pending.open = false;
    const SendTicket ticket = sendISOTPFrameUnrecorded(bus, ID, data);
    requestTicket = ticket.id;
    // The request answers are tied to (attribute()); a refused one was never on the bus. Its
    // window starts now when the driver took the frame at once, else with its driver result.
    if (ticket.state != TransmitState::Refused) {
        const bool multiFrame = data.size() >= 8;
        pending = Pending{true, ticket.id, bus, quint32(ID), data.left(16),
                          ticket.pending() || multiFrame ? 0 : steadyMs() + responseWindowMs, DiagnosticNotes::session()};
        pending.sending = multiFrame; // its window starts with its last frame (frameTimerTick)
        pending.multiFrame = multiFrame;
        pending.needsEcho = ticket.echoed;
    }
    if (DiagnosticNotes::active()) {
        // The raw request and what became of its first (or only) frame. The final state of a
        // Queued ticket follows as a "transmit" entry with the same ticket number.
        QJsonObject o{{"handler", noteHandler}, {"bus", bus}, {"id", DiagnosticNotes::hexId(quint32(ID))},
                      {"bytes", int(data.size())}, {"multi_frame", data.size() >= 8},
                      {"ticket", qint64(ticket.id)}, {"state", transmitStateName(ticket.state)}, {"detail", ticket.detail}};
        DiagnosticNotes::putPayload(o, data);
        DiagnosticNotes::note(QStringLiteral("isotp"), QStringLiteral("request"), o);
    }
    return ticket;
}

namespace {
enum class Pair { Known, Wrong, Unknown };
// Issue #4 7522133770: the answer IDs of the standard diagnostic addressing (ISO 15765-4).
Pair answerIdFits(quint32 request, quint32 answer)
{
    if (request <= 0x7FF && answer <= 0x7FF) {
        if (request == 0x7DF) return answer >= 0x7E8 && answer <= 0x7EF ? Pair::Known : Pair::Unknown;
        if (request >= 0x7E0 && request <= 0x7E7) {
            if (answer == request + 8) return Pair::Known;
            return answer >= 0x7E8 && answer <= 0x7EF ? Pair::Wrong : Pair::Unknown;
        }
        return Pair::Unknown;
    }
    if (request > 0x7FF && answer > 0x7FF) {
        const quint32 kind = request & 0xFFFF0000u, target = (request >> 8) & 0xFF, source = request & 0xFF;
        const bool answerPhysical = (answer & 0xFFFF0000u) == 0x18DA0000u;
        const quint32 answerTarget = (answer >> 8) & 0xFF, answerSource = answer & 0xFF;
        if (kind == 0x18DB0000u) return answerPhysical && answerTarget == source ? Pair::Known : Pair::Unknown;
        if (kind == 0x18DA0000u) {
            if (answerPhysical && answerTarget == source) return answerSource == target ? Pair::Known : Pair::Wrong;
            return Pair::Unknown;
        }
    }
    return Pair::Unknown;
}
bool functionalRequest(quint32 id) { return id == 0x7DF || (id > 0x7FF && (id & 0xFFFF0000u) == 0x18DB0000u); }
// Issue #18 7586310248 (audit): each ECU answers a functional request from its physical ID; the flow
// control for its multi-frame answer goes to that ECU's physical request ID (ISO 15765-4), not to
// the functional ID. Otherwise to the ID last sent from, as SavvyCAN did.
quint32 flowControlId(quint32 sender, quint32 answer)
{
    if (sender == 0x7DF && answer >= 0x7E8 && answer <= 0x7EF) return answer - 8;
    if (sender > 0x7FF && (sender & 0xFFFF0000u) == 0x18DB0000u && (answer & 0xFFFF0000u) == 0x18DA0000u)
        return (sender & 0xFF000000u) | 0x00DA0000u | ((answer & 0xFFu) << 8) | ((answer >> 8) & 0xFFu);
    return sender;
}

enum class Fit { No, Unsure, Yes };
// Issue #4 7533156359 item 1: the request parameter a positive answer repeats: the PID, TID, MID
// or InfoType (SAE J1979; one of those asked for), the sub-function (ISO 14229-1; bit 7 only asks
// for no answer), the data or routine identifier (a read of several: one of those asked for), the
// block sequence counter. Unsure when the answer or the request is too short to show it; services
// that repeat nothing give Yes.
Fit echoFits(const QByteArray &request, const QByteArray &answer)
{
    int size = 0, step = 0; // step: the parameters asked for repeat every step bytes (any may come first)
    quint8 firstMask = 0xFF;
    switch (quint8(request[0])) {
    case 0x01: case 0x05: case 0x06: case 0x08: case 0x09: size = 1; step = 1; break;
    case 0x02: size = 1; step = 2; break; // PID, frame number pairs
    case 0x22: size = 2; step = 2; break;
    case 0x24: case 0x2E: case 0x2F: size = 2; break;
    case 0x36: size = 1; break;
    case 0x31: size = 3; firstMask = 0x7F; break; // sub-function and routine identifier
    case 0x10: case 0x11: case 0x19: case 0x27: case 0x28: case 0x2C: case 0x3E: case 0x85: case 0x87:
        size = 1; firstMask = 0x7F; break;
    default: return Fit::Yes;
    }
    if (request.size() < 1 + size || answer.size() < 1 + size) return Fit::Unsure;
    const auto repeats = [&](int at) {
        for (int i = 0; i < size; ++i) {
            const quint8 mask = i ? 0xFF : firstMask;
            if ((quint8(request[at + i]) & mask) != (quint8(answer[1 + i]) & mask)) return false;
        }
        return true;
    };
    if (!step) return repeats(1) ? Fit::Yes : Fit::No;
    for (int at = 1; at + size <= request.size(); at += step)
        if (repeats(at)) return Fit::Yes;
    return Fit::No;
}
// Whether an answer may be the one to a request: bus, service, ID pair, repeated parameter and time.
Fit answerFits(int bus, quint32 id, const QByteArray &request, qint64 deadline, const ISOTP_MESSAGE &msg, qint64 now)
{
    if (deadline && now > deadline) return Fit::No;
    if (int(msg.getBus()) != bus) return Fit::No;
    const QByteArray &answer = msg.payload();
    if (answer.isEmpty() || request.isEmpty()) return Fit::No;
    const quint8 service = quint8(request[0]);
    const bool negative = quint8(answer[0]) == 0x7F;
    if (negative ? (answer.size() < 2 || quint8(answer[1]) != service) : quint8(answer[0]) != quint8(service + 0x40))
        return Fit::No;
    const Pair pair = answerIdFits(id, msg.frameId());
    if (pair == Pair::Wrong) return Fit::No;
    const Fit echo = negative ? Fit::Yes : echoFits(request, answer); // a negative answer repeats only the service
    if (echo == Fit::No) return Fit::No;
    return pair == Pair::Known && echo == Fit::Yes ? Fit::Yes : Fit::Unsure;
}
} // namespace

qint64 ISOTP_HANDLER::steadyMs()
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

ISOTP_MESSAGE::Attribution ISOTP_HANDLER::attribute(const ISOTP_MESSAGE &msg, quint64 *ticket, bool consume)
{
    using A = ISOTP_MESSAGE::Attribution;
    if (ticket) *ticket = 0;
    if (!msg.isReceived()) return A::Unrelated;
    const qint64 now = steadyMs();
    dropEnded(now);
    if (pending.open && ((pending.deadline && now > pending.deadline) || pending.session != DiagnosticNotes::session()))
        pending.open = false;
    Fit fit = pending.open ? answerFits(pending.bus, pending.id, pending.request, pending.deadline, msg, now) : Fit::No;
    // Issue #19 item 5 and round 2: an answer is a request's answer only once the request is known to
    // be on the bus. Sent through a PCAN send session (needsEcho): once its echo came, and only an
    // answer read after that echo (the bus order; one delivery holds results, echoes and frames, so
    // their delivery order does not tell). Before its echo, a fitting answer is uncertain. Elsewhere
    // (no echo): once its driver result came.
    if (pending.open && pending.needsEcho) {
        const qint64 answerUs = qint64(msg.timeStamp().seconds()) * 1000000 + msg.timeStamp().microSeconds();
        if (pending.echoUs >= 0) { if (answerUs < pending.echoUs) fit = Fit::No; } // read before it was on the bus
        else if (fit == Fit::Yes && !pending.resultSettled) fit = Fit::Unsure; // no echo: its result, a delivery before
    } else if (fit == Fit::Yes && !pending.deadline) fit = Fit::Unsure;
    // Issue #4 7533156359 item 1: an earlier request still inside its window may have this answer.
    bool earlier = false;
    for (const Pending &p : std::as_const(replaced))
        earlier = earlier || answerFits(p.bus, p.id, p.request, p.deadline, msg, now) != Fit::No;
    if (fit == Fit::No) return earlier ? A::Uncertain : A::Unrelated;
    if (fit == Fit::Unsure || earlier) return A::Uncertain;
    const QByteArray &answer = msg.payload();
    const bool negative = quint8(answer[0]) == 0x7F;
    if (ticket) *ticket = pending.ticket;
    if (!consume) return A::Matched;
    if (negative && answer.size() >= 3 && quint8(answer[2]) == 0x78) pending.deadline = now + responseWindowMs; // still to come
    else if (!functionalRequest(pending.id)) pending.open = false; // answered
    return A::Matched;
}

bool ISOTP_HANDLER::awaitingAnswer(quint64 ticket)
{
    if (!pending.open || pending.ticket != ticket) return false;
    if ((pending.deadline && steadyMs() > pending.deadline) || pending.session != DiagnosticNotes::session()) {
        pending.open = false;
        return false;
    }
    return true;
}

// Issue #18 7586310248 (audit): a multi-frame answer that begins inside the open request's window
// is not cut off by the window's end while its consecutive frames arrive: from its first frame it
// has a whole window again (whether it is the answer is judged when it is complete).
void ISOTP_HANDLER::firstFrameReceived(const ISOTP_MESSAGE &msg, quint8 service)
{
    if (!pending.open || !pending.deadline || pending.request.isEmpty()) return; // 0: no window running yet
    const qint64 now = steadyMs();
    if (now > pending.deadline || pending.session != DiagnosticNotes::session() || int(msg.getBus()) != pending.bus) return;
    if (service != quint8(quint8(pending.request.at(0)) + 0x40) || answerIdFits(pending.id, msg.frameId()) == Pair::Wrong) return;
    pending.deadline = qMax(pending.deadline, now + responseWindowMs);
}

void ISOTP_HANDLER::deliver(const ISOTP_MESSAGE &received)
{
    ISOTP_MESSAGE msg = received;
    msg.attribution = attribute(msg, &msg.requestTicket);
    // Issue #4 7522133770: the record keeps answers to this handler's request and, marked and
    // redacted, answers that may be; answers that are not (other services, after the request was
    // answered or timed out) stay only in the raw capture. A handler that only listens adds nothing.
    if (msg.attribution != ISOTP_MESSAGE::Attribution::Unrelated && DiagnosticNotes::active()) {
        const bool matched = msg.attribution == ISOTP_MESSAGE::Attribution::Matched;
        const int bytes = int(msg.payload().size());
        QJsonObject o{{"handler", noteHandler}, {"bus", int(msg.getBus())}, {"id", DiagnosticNotes::hexId(msg.frameId())},
                      {"bytes", bytes}, {"announced_bytes", int(msg.reportedLength)},
                      {"complete", int(msg.reportedLength) <= bytes},
                      {"attribution", matched ? QStringLiteral("matched") : QStringLiteral("uncertain")}};
        if (matched) o.insert("request_ticket", qint64(msg.requestTicket));
        DiagnosticNotes::putAnswer(o, msg.payload(), pending.request, matched);
        DiagnosticNotes::note(QStringLiteral("isotp"), QStringLiteral("response"), o);
    }
    emit newISOMessage(msg);
}

void ISOTP_HANDLER::notePartialDiscarded(const ISOTP_MESSAGE &msg)
{
    if (!DiagnosticNotes::active()) return;
    const auto attribution = attribute(msg, nullptr, false);
    if (attribution == ISOTP_MESSAGE::Attribution::Unrelated) return;
    DiagnosticNotes::note(QStringLiteral("isotp"), QStringLiteral("response_discarded"),
        QJsonObject{{"handler", noteHandler}, {"bus", int(msg.getBus())},
                    {"id", DiagnosticNotes::hexId(msg.frameId())}, {"bytes", int(msg.payload().size())},
                    {"announced_bytes", int(msg.reportedLength)},
                    {"attribution", attribution == ISOTP_MESSAGE::Attribution::Matched ? QStringLiteral("matched") : QStringLiteral("uncertain")},
                    {"detail", "incomplete multi-frame answer, not passed on"}});
}

SendTicket ISOTP_HANDLER::sendISOTPFrameUnrecorded(int bus, int ID, const QByteArray& data)
{
    CommFrame frame;
    frame.setFrameType(CommFrame::CANDataFrame);
    int currByte = 0;
    int sequence = 1; //Initial Sequence number is 1
    SendTicket refused;
    if (bus < 0 || bus >= getNoOfBusesCallback()) {
        refused.detail = QStringLiteral("no bus %1").arg(bus);
        return refused;
    }
    if (data.isEmpty() || data.length() > 4095) {
        refused.detail = QStringLiteral("ISO-TP payload of %1 bytes cannot be sent").arg(data.length());
        return refused;
    }

    lastSenderID = ID;
    lastSenderBus = bus;

    frame.setBus(bus);
    frame.setFrameId(ID);
    if (ID > 0x7FF) frame.setExtendedFrameFormat(true);
    else frame.setExtendedFrameFormat(false);

    if (data.length() < 8)
    {
        QByteArray bytes(8, padByte);
        bytes.resize(8);
        bytes[0] = data.length();
        for (int i = 0; i < data.length(); i++) bytes[i + 1] = data[i];
        frame.setPayload(bytes);
        return sendFrameTracked(frame);
    }
    else //need to send a multi-part ISO_TP message - Respects timing and frame number based flow control
    {
        QByteArray bytes(8, padByte);
        bytes[0] = 0x10 + (data.length() / 256);
        bytes[1] = data.length() & 0xFF;
        for (int i = 0; i < 6; i++) bytes[2 + i] = data[currByte++];
        frame.setPayload(bytes);
        const SendTicket first = sendFrameTracked(frame);
        if (first.state == TransmitState::Refused) return first; //nothing else of this message is sent
        //Queue up the rest of the frames
        transferBus = bus;
        transferId = quint32(ID);
        transferSession = DiagnosticNotes::session();
        transferInSession = first.echoed;
        waitForFlow(); //the consecutive frames go out after the receiver's flow control
        while (currByte < data.length())
        {
            for (int b = 0; b < 8; b++) bytes[b] = padByte;
            bytes[0] = 0x20 + sequence; //Consecutive Frame starts from 0x20 + 1 (2: Frame type, 1: Sequence number)
            sequence = (sequence + 1) & 0xF;
            int bytesToGo = data.length() - currByte;
            if (bytesToGo > 7) bytesToGo = 7;
            for (int i = 0; i < bytesToGo; i++) bytes[1 + i] = data[currByte++];
            frame.setPayload(bytes);
            sendingFrames.append(frame);
            //canSendCallback(frame);
        }
        return first;
    }
}

//remember, negative numbers are special -1 = all frames deleted, -2 = totally new set of frames.
void ISOTP_HANDLER::updatedFrames(int numFrames)
{
    if (numFrames == -1) //all frames deleted. Kill the display
    {
        messageBuffer.clear();
    }
    else if (numFrames == -2) //all new set of frames. Reset
    {
        messageBuffer.clear();
        for (int i = 0; i < modelFrames.length(); i++) processFrame(modelFrames.at(i));
    }
    else //just got some new frames. See if they are relevant.
    {
        for (int i = modelFrames.count() - numFrames; i < modelFrames.count(); i++)
        {
            //processFrame(modelFrames.at(i));  //accepting these frames in rapidFrames instead
        }
    }
}


void ISOTP_HANDLER::rapidFrames(const QVector<CommFrame>& pFrames)
{
    if (pFrames.length() <= 0) return;

    qDebug() << "received " << QString::number(pFrames.count()) << " messages in ISOTP handler";

    foreach(const CommFrame& thisFrame, pFrames)
    {
        //only process frames that we've marked are ISOTP frames
        //unless processAll is true
        if (processAll) processFrame(thisFrame);
        else
        {
            for (int i = 0; i < filters.count(); i++)
            {
                if ((thisFrame.getBus() == filters[i].bus) && ((thisFrame.frameId() & filters[i].mask) == filters[i].ID))
                {
                    processFrame(thisFrame);
                    break;
                }
            }

        }
    }
}

void ISOTP_HANDLER::processFrame(const CommFrame &frame)
{
    uint64_t ID = frame.frameId();
    int frameType;
    int frameLen;
    int ln;
    ISOTP_MESSAGE msg;
    ISOTP_MESSAGE *pMsg;
    QByteArray dataBytes; // collects data bytes to form the ISOTP message

    // Cache the CAN frame payload once
    QByteArray frameDataBytes = frame.payload();
    // The address (when present) and first PCI byte must exist before decoding.
    if (frameDataBytes.size() < frameInfo.cfAndSfPciOffset) return;
    // Get the raw CAN data bytes
    const unsigned char *canData = reinterpret_cast<const unsigned char *>(frameDataBytes.constData());

    frameType = 0;
    frameLen = 0;

    // Extract frame type and length from PCI bytes
    if (useExtendedAddressing)
    {
        ID = ID << 8;
        ID += canData[0];             // extended address byte
        frameType = canData[1] >> 4;  // PCI first byte upper nibble = frame type
        frameLen = canData[1] & 0xF;  // PCI first byte lower nibble = length high nibble
    }
    else
    {
        frameType = canData[0] >> 4;
        frameLen = canData[0] & 0xF;
    }

    const ReceptionKey key{frame.frameId(), frame.getBus(), frame.hasExtendedFrameFormat(),
                           frame.isReceived(), useExtendedAddressing ? int(canData[0]) : -1};
    switch(frameType)
    {
    case 0: //single frame message
        if (frameLen == 0) return; //length of zero isn't valid.
        if (frameLen > frameInfo.sfFrameLen) return;
        if (frameLen > frameDataBytes.size() - frameInfo.cfAndSfPciOffset) return;
        checkNeedFlush(key);

        msg.setBus(frame.getBus());
        msg.setFrameType(CommFrame::FrameType::CANDataFrame);
        msg.setExtendedFrameFormat( frame.hasExtendedFrameFormat() );
        msg.setFrameId(ID);
        msg.setReceived(frame.isReceived());
        dataBytes.reserve(frameLen);
        msg.reportedLength = frameLen;
        msg.setTimeStamp(frame.timeStamp());
        msg.isMultiframe = false;

        qDebug() << "the framelen " << frameLen << " the payloadlen " << frame.payload().length();
        for (int j = 0; j < frameLen; j++)
        {
            if (frameDataBytes.length() > (j + frameInfo.cfAndSfPciOffset))
                dataBytes.append(canData[j + frameInfo.cfAndSfPciOffset]);
        }

        qDebug() << "Emitting single frame ISOTP message";
        msg.setPayload(dataBytes);
        deliver(msg);
        break;

    case 1: //first frame of a multi-frame message
        if (frameDataBytes.size() < CAN_FRAME_SIZE) return; //The first frame needs all 8 bytes.
        msg.setBus(frame.getBus());
        msg.setExtendedFrameFormat( frame.hasExtendedFrameFormat() );

        msg.setFrameId(ID);
        msg.setTimeStamp(frame.timeStamp());
        msg.setReceived(frame.isReceived());
        msg.isMultiframe = true;

        // Compute total message length
        frameLen = frameLen << 8; // upper nibble already in frameLen
        frameLen += useExtendedAddressing ? canData[2] : canData[1]; // add lower length byte
        frameLen &= 0xFFF; // mask to 12 bits
        if (frameLen <= frameInfo.sfFrameLen) return; // must actually require multiple frames
        checkNeedFlush(key);
        dataBytes.reserve(frameLen);
        msg.reportedLength = frameLen;

        for (int j = 0; j < frameInfo.ffFrameLen; j++)
        {
            dataBytes.append(canData[frameInfo.ffPciOffset + j]);
        }

        msg.lastSequence = 0; // the first consecutive frame must have sequence 1
        msg.setPayload(dataBytes);
        messageBuffer.insert(key, msg);
        if (msg.isReceived() && !dataBytes.isEmpty()) firstFrameReceived(msg, quint8(dataBytes.at(0)));

        //The sending ID is set to the last ID we used to send from this class which is
        //very likely to be correct. But, caution, there is a chance that it isn't. Beware.
        // Issue #19 round 2: flow control only for an answer to this handler's own request still
        // waiting (its bus, not another ECU's answer ID, this diagnostics record): never for another
        // tester's exchange, a request that was refused, or one of an ended session.
        if (issueFlowMsgs && msg.isReceived() && pending.open && pending.session == DiagnosticNotes::session() &&
            int(frame.getBus()) == pending.bus && answerIdFits(pending.id, quint32(frame.frameId())) != Pair::Wrong)
        {
            CommFrame outFrame;
            outFrame.setBus(pending.bus);
            const quint32 flowId = flowControlId(pending.id, quint32(ID));
            outFrame.setExtendedFrameFormat(flowId > 0x7FF);
            outFrame.setFrameId(flowId);
            QByteArray bytes(8, 0);
            bytes[0] = 0x30; //flow control, go ahead and send
            bytes[1] = 0; //dont ask again about flow control
            bytes[2] = 3; //separation time in milliseconds between messages.
            outFrame.setPayload(bytes);
            const SendTicket flow = canSendCallback(outFrame);
            if (DiagnosticNotes::active()) {
                if (flow.pending() && flow.id) {
                    if (flowTickets.size() >= 256) flowTickets.clear(); // bounded: results that never came
                    flowTickets.insert(flow.id);
                }
                DiagnosticNotes::note(QStringLiteral("isotp"), QStringLiteral("flow_control"),
                    QJsonObject{{"handler", noteHandler}, {"bus", int(outFrame.getBus())},
                                {"id", DiagnosticNotes::hexId(outFrame.frameId())}, {"answers", DiagnosticNotes::hexId(frame.frameId())},
                                {"ticket", qint64(flow.id)}, {"state", transmitStateName(flow.state)}, {"detail", flow.detail}});
            }
        }
        break;

    case 2: //subsequent frames for multi-frame messages
        pMsg = nullptr;
        if (messageBuffer.contains(key))
        {
            pMsg = &messageBuffer[key];
        }
        if (!pMsg) return;
        if (!pMsg->isMultiframe) return; //if we didn't get a frame type 1 (start of multiframe) first then ignore this frame.
        if (frameLen != ((pMsg->lastSequence + 1) & 0xF)) {
            // Never turn repeated or missing fragments into a complete message.
            // A fresh first frame is required to restart this stream.
            messageBuffer.remove(key);
            return;
        }

        dataBytes.clear();
        dataBytes.append(pMsg->payload());
        ln = pMsg->reportedLength - pMsg->payload().length();

        {
            int bytesToCopy = qMin(ln, frameInfo.cfFrameLen);
            if (bytesToCopy > frameDataBytes.size() - frameInfo.cfAndSfPciOffset) return;
            for (int j = 0; j < bytesToCopy; j++)
                dataBytes.append(canData[frameInfo.cfAndSfPciOffset + j]);
        }

        pMsg->setPayload(dataBytes);
        pMsg->lastSequence = frameLen;
        if (pMsg->reportedLength <= pMsg->payload().length())
        {
            qDebug() << "Emitting multiframe ISOTP message";
            checkNeedFlush(key);
        }
        break;

    case 3: //flow control messages
        if (frameDataBytes.size() < frameInfo.cfAndSfPciOffset + 2) return;
        // Issue #4 7533156359 item 3 (ISO 15765-2): only a transfer waiting for flow control takes
        // one; any other is ignored.
        if (!waitingForFlow) break;
        if (transferEnded()) break;
        // Issue #19 item 1: only the flow control of the ECU the transfer is sent to: received (not
        // an echo), on its bus, and not from another ECU's answer ID (answerIdFits: 0x7E0 takes
        // 0x7E8, 18DA<ta><sa> takes 18DA<sa><ta>; IDs outside those schemes cannot be told apart).
        if (!frame.isReceived() || int(frame.getBus()) != transferBus ||
            answerIdFits(transferId, quint32(frame.frameId())) == Pair::Wrong) {
            if (DiagnosticNotes::active())
                DiagnosticNotes::note(QStringLiteral("isotp"), QStringLiteral("flow_control_ignored"),
                    QJsonObject{{"handler", noteHandler}, {"request_ticket", qint64(requestTicket)},
                                {"bus", int(frame.getBus())}, {"id", DiagnosticNotes::hexId(quint32(frame.frameId()))},
                                {"detail", "not from the ECU the transfer is sent to"}});
            break;
        }
        switch (frameLen) //actually flow control type in this case
        {
        case 0: //continue to send frames but maybe change inter-frame delay
            waitingForFlow = false;
            //canData[1] contains number of frames to send before waiting for next flow control
            framesUntilFlow = canData[frameInfo.cfAndSfPciOffset];
            if (framesUntilFlow == 0) framesUntilFlow = -1; //-1 means don't count frames and just keep going
            //canData[2] contains the interframe delay to use (0xF1 through 0xF9 are special through - 100 to 900us)
            {
                // ISO 15765-2 STmin: 0x00-0x7F ms; 0xF1-0xF9 100-900 us (1 ms here: no sub-millisecond
                // sending); a reserved value counts as the longest, 127 ms (issue #18 7586310248 audit).
                const quint8 st = quint8(canData[frameInfo.cfAndSfPciOffset + 1]);
                frameTimer.start(st <= 0x7F ? st : st >= 0xF1 && st <= 0xF9 ? 1 : 0x7F);
            }
            break;
        case 1: //wait - do not send any more frames until other side says so, for at most N_Bs again
            waitForFlow();
            break;
        case 2: //overflow: the receiver cannot take the message, the rest is not sent
            abortTransfer(TransmitState::Failed, QStringLiteral("the receiver's flow control said overflow"));
            break;
        default: //not a flow status of ISO 15765-2: the rest is not sent
            abortTransfer(TransmitState::Failed, QStringLiteral("invalid flow control (flow status %1)").arg(frameLen));
            break;
        }
        break;
    }
}

void ISOTP_HANDLER::checkNeedFlush(const ReceptionKey &key)
{
    ISOTP_MESSAGE *msg;
    if (messageBuffer.contains(key))
    {
        msg = &messageBuffer[key];
        if (msg->reportedLength <= msg->payload().length())
        {
            qDebug() << "Flushing full frame" << QString::number(msg->frameId(), 16) << "  " << msg->reportedLength << "  " << msg->payload().length();
            if (msg->reportedLength > 0) deliver(*msg);
        }
        else
        {
            if (sendPartialMessages)
            {
                qDebug() << "Flushing a partial frame " << QString::number(msg->frameId(), 16) << "  " << msg->reportedLength << "  " << msg->payload().length();
                if (msg->reportedLength > 0) deliver(*msg);
            }
            else
            {
                qDebug() << "Have a partial message but sending of such is disabled. Throwing it away";
                notePartialDiscarded(*msg);
            }
        }
        messageBuffer.remove(key);
    }
}

// ISO 15765-2: after the first frame and after each block the sender waits for the receiver's
// flow control, for at most N_Bs.
void ISOTP_HANDLER::waitForFlow()
{
    waitingForFlow = true;
    flowDeadline = steadyMs() + flowControlTimeoutMs;
    frameTimer.setTimerType(Qt::PreciseTimer);
    frameTimer.start(flowControlTimeoutMs);
}

// The rest of the multi-frame request being sent is not sent, and the request waits for no answer
// (the receiver never got it whole).
void ISOTP_HANDLER::abortTransfer(TransmitState state, const QString &detail)
{
    frameTimer.stop();
    sendingFrames.clear();
    waitingForFlow = false;
    if (pending.ticket == requestTicket) pending.open = false;
    SendTicket aborted;
    aborted.state = state;
    aborted.detail = QStringLiteral("ISO-TP transfer aborted, ") + detail;
    DiagnosticNotes::note(QStringLiteral("isotp"), QStringLiteral("aborted"),
        QJsonObject{{"handler", noteHandler}, {"request_ticket", qint64(requestTicket)},
                    {"state", transmitStateName(aborted.state)}, {"detail", aborted.detail}});
    emit sendResult(aborted);
}

void ISOTP_HANDLER::frameTimerTick()
{
    if ((waitingForFlow || !sendingFrames.isEmpty()) && transferEnded()) return; // issue #19 item 1
    if (waitingForFlow)
    {
        // Issue #4 7533156359 item 3: no flow control within N_Bs: the rest is not sent (SavvyCAN
        // sent it anyway at 20 ms intervals). A tick before then keeps waiting.
        const qint64 left = flowDeadline - steadyMs();
        if (left > 0) frameTimer.start(int(left));
        else abortTransfer(TransmitState::Failed, QStringLiteral("no flow control within %1 ms (N_Bs)").arg(flowControlTimeoutMs));
        return;
    }
    if (sendingFrames.isEmpty()) //no more frames to send
    {
        frameTimer.stop();
        return;
    }
    const CommFrame frame = sendingFrames.takeFirst();
    const SendTicket ticket = sendFrameTracked(frame);
    if (DiagnosticNotes::active())
        DiagnosticNotes::note(QStringLiteral("isotp"), QStringLiteral("consecutive_frame"),
            QJsonObject{{"handler", noteHandler}, {"request_ticket", qint64(requestTicket)},
                        {"ticket", qint64(ticket.id)}, {"state", transmitStateName(ticket.state)},
                        {"detail", ticket.detail}, {"frames_left", int(sendingFrames.size())}});
    if (ticket.state == TransmitState::Refused)
    {
        //a later frame of the message was not admitted: the rest is not sent
        abortTransfer(ticket.state, QStringLiteral("consecutive frame not admitted: ") + ticket.detail);
        return;
    }
    if (framesUntilFlow > -1) framesUntilFlow--;
    if (sendingFrames.isEmpty() && pending.open && pending.sending && pending.ticket == requestTicket) {
        // Issue #18 7586310248 (audit): the whole request is out; its window starts when the driver
        // took the last frame (now, or with its driver result in requestTransmitted).
        pending.sending = false;
        pending.lastFrame = ticket.id;
        pending.deadline = ticket.pending() ? 0 : steadyMs() + responseWindowMs;
    }
    if (sendingFrames.isEmpty()) frameTimer.stop(); //the whole message is sent
    else if (framesUntilFlow == 0) waitForFlow(); //the block is sent: nothing more until the receiver says so
}

void ISOTP_HANDLER::setProcessAll(bool state)
{
    processAll = state;
}

void ISOTP_HANDLER::addFilter(int pBusId, uint32_t ID, uint32_t mask)
{
    CANFilter filt;
    filt.ID = ID;
    filt.bus = pBusId;
    filt.mask = mask;

    filters.append(filt);
}

void ISOTP_HANDLER::removeFilter(int pBusId, uint32_t ID, uint32_t mask)
{
    for (int i = 0; i < filters.count(); i++)
    {
        if (filters[i].bus == pBusId && filters[i].ID == ID && filters[i].mask == mask) filters.removeAt(i);
    }
}

void ISOTP_HANDLER::clearAllFilters()
{
    filters.clear();
}

void ISOTP_HANDLER::updateIsoTpCanFrameInfo()
{
    frameInfo.cfAndSfPciOffset = useExtendedAddressing ? 2 : 1;
    frameInfo.sfFrameLen = CAN_FRAME_SIZE - frameInfo.cfAndSfPciOffset;

    frameInfo.ffPciOffset = useExtendedAddressing ? (1 + FF_PCI_SIZE) : FF_PCI_SIZE;
    frameInfo.ffFrameLen = CAN_FRAME_SIZE - frameInfo.ffPciOffset;

    frameInfo.cfFrameLen = CAN_FRAME_SIZE - frameInfo.cfAndSfPciOffset;
}

void setEmitPartials(bool mode);
