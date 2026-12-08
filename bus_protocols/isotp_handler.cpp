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
    if (!flow) emit sendResult(result);
}

SendTicket ISOTP_HANDLER::sendISOTPFrame(int bus, int ID, QByteArray data)
{
    const SendTicket ticket = sendISOTPFrameUnrecorded(bus, ID, data);
    requestTicket = ticket.id;
    // The request answers are tied to (attribute()); a refused one was never on the bus.
    if (ticket.state != TransmitState::Refused)
        pending = Pending{true, ticket.id, bus, quint32(ID), data.left(16), steadyMs() + responseWindowMs, DiagnosticNotes::session()};
    else
        pending.open = false;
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
} // namespace

qint64 ISOTP_HANDLER::steadyMs()
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

ISOTP_MESSAGE::Attribution ISOTP_HANDLER::attribute(const ISOTP_MESSAGE &msg, quint64 *ticket, bool consume)
{
    using A = ISOTP_MESSAGE::Attribution;
    if (ticket) *ticket = 0;
    if (!msg.isReceived() || !pending.open) return A::Unrelated;
    const qint64 now = steadyMs();
    if (now > pending.deadline || pending.session != DiagnosticNotes::session()) { pending.open = false; return A::Unrelated; }
    if (int(msg.getBus()) != pending.bus) return A::Unrelated;
    const QByteArray &answer = msg.payload();
    if (answer.isEmpty() || pending.request.isEmpty()) return A::Unrelated;
    const quint8 service = quint8(pending.request[0]);
    const bool negative = quint8(answer[0]) == 0x7F;
    if (negative ? (answer.size() < 2 || quint8(answer[1]) != service) : quint8(answer[0]) != quint8(service + 0x40))
        return A::Unrelated;
    const Pair pair = answerIdFits(pending.id, msg.frameId());
    if (pair == Pair::Wrong) return A::Unrelated;
    if (pair == Pair::Unknown) return A::Uncertain;
    if (ticket) *ticket = pending.ticket;
    if (!consume) return A::Matched;
    if (negative && answer.size() >= 3 && quint8(answer[2]) == 0x78) pending.deadline = now + responseWindowMs; // still to come
    else if (!functionalRequest(pending.id)) pending.open = false; // answered
    return A::Matched;
}

bool ISOTP_HANDLER::awaitingAnswer(quint64 ticket)
{
    if (!pending.open || pending.ticket != ticket) return false;
    if (steadyMs() > pending.deadline || pending.session != DiagnosticNotes::session()) {
        pending.open = false;
        return false;
    }
    return true;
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
        waitingForFlow = true;
        frameTimer.setInterval(200); //wait a while for the flow frame to come in
        frameTimer.setTimerType(Qt::PreciseTimer);
        frameTimer.start();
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

        //The sending ID is set to the last ID we used to send from this class which is
        //very likely to be correct. But, caution, there is a chance that it isn't. Beware.
        if (issueFlowMsgs && lastSenderID > 0 && lastSenderBus==static_cast<uint32_t>(frame.getBus()))
        {
            CommFrame outFrame;
            outFrame.setBus(lastSenderBus);
            outFrame.setExtendedFrameFormat(false);
            outFrame.setFrameId(lastSenderID);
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
        switch (frameLen) //actually flow control type in this case
        {
        case 0: //continue to send frames but maybe change inter-frame delay
            waitingForFlow = false;
            //canData[1] contains number of frames to send before waiting for next flow control
            framesUntilFlow = canData[frameInfo.cfAndSfPciOffset];
            if (framesUntilFlow == 0) framesUntilFlow = -1; //-1 means don't count frames and just keep going
            //canData[2] contains the interframe delay to use (0xF1 through 0xF9 are special through - 100 to 900us)
            if (canData[frameInfo.cfAndSfPciOffset + 1] < 0xF1) frameTimer.start(canData[frameInfo.cfAndSfPciOffset + 1]); //set proper delay between frames
            else frameTimer.start(1); //can't do sub-millisecond sending with this code so just use 1ms timing
            break;
        case 1: //wait - do not send any more frames until other side says so
            waitingForFlow = true;
            frameTimer.stop(); //quit sending frames for now
            break;
        case 2: //overflow or abort. Assume this means abort and quit sending
            frameTimer.stop();
            sendingFrames.clear();
            waitingForFlow = false;
            break;
        }
        waitingForFlow = false;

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

void ISOTP_HANDLER::frameTimerTick()
{
    CommFrame frame;
    if (!waitingForFlow)
    {
        if (!sendingFrames.isEmpty())
        {
            frame = sendingFrames.takeFirst();
            const SendTicket ticket = sendFrameTracked(frame);
            if (DiagnosticNotes::active())
                DiagnosticNotes::note(QStringLiteral("isotp"), QStringLiteral("consecutive_frame"),
                    QJsonObject{{"handler", noteHandler}, {"request_ticket", qint64(requestTicket)},
                                {"ticket", qint64(ticket.id)}, {"state", transmitStateName(ticket.state)},
                                {"detail", ticket.detail}, {"frames_left", int(sendingFrames.size())}});
            if (ticket.state == TransmitState::Refused)
            {
                //a later frame of the message was not admitted: the rest is not sent
                frameTimer.stop();
                sendingFrames.clear();
                SendTicket aborted = ticket;
                aborted.id = 0;
                aborted.detail = QStringLiteral("ISO-TP transfer aborted, consecutive frame not admitted: ") + ticket.detail;
                DiagnosticNotes::note(QStringLiteral("isotp"), QStringLiteral("aborted"),
                    QJsonObject{{"handler", noteHandler}, {"request_ticket", qint64(requestTicket)},
                                {"state", transmitStateName(aborted.state)}, {"detail", aborted.detail}});
                emit sendResult(aborted);
                return;
            }
            if (framesUntilFlow > -1) framesUntilFlow--;
            if (framesUntilFlow == 0) //stop sending and wait for another flow control message
            {
                frameTimer.stop(); //we absolutely will not send anything until other side says to.
                waitingForFlow = true;
            }
        }
        else //no more frames to send
        {
            frameTimer.stop();
        }
    }
    else //while waiting for a flow frame we didn't get one during timeout period. Try to send anyway with default timeout
    {
        waitingForFlow = false;
        framesUntilFlow = -1; //don't count frames, just keep sending
        frameTimer.setInterval(20); //pretty slow sending which should be OK as a default
    }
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
