#pragma once

#include <Qt>
#include <QObject>
#include <QTimer>
#include <QHash>
#include "can_structs.h"
#include "isotp_message.h"
#include "canfilter.h"
#include "connections/sendticket.h"
#include <QSet>


class ISOTP_HANDLER : public QObject
{
    Q_OBJECT

    using CanSendCallback = std::function<void(const CommFrame& pFrame)>;

public:
    // Issue #4 audit 7514603428: a send path that says what became of the frame. The callback
    // form above has no such answer: its frames are reported Accepted (no confirmation).
    using TicketSendCallback = std::function<SendTicket(const CommFrame& pFrame)>;
    using GetNoOfBusesCallback = std::function<int(void)>;
    template <typename handler>
    using PendingConnection = std::function<QMetaObject::Connection(handler*)>; // lambda to call connect() in setReception()

    ISOTP_HANDLER(const QVector<CommFrame> &modelFrames,
                  CanSendCallback sendCb,
                  GetNoOfBusesCallback getBusesCb,
                  PendingConnection<ISOTP_HANDLER> pendingConn
                );
    ISOTP_HANDLER(const QVector<CommFrame> &modelFrames,
                  TicketSendCallback sendCb,
                  GetNoOfBusesCallback getBusesCb,
                  PendingConnection<ISOTP_HANDLER> pendingConn,
                  int /*ticketed*/);
    ~ISOTP_HANDLER();

    void setExtendedAddressing(bool mode);
    void setReception(bool mode); //set whether to accept and forward frames or not
    void setEmitPartials(bool mode);
    // The ticket of the first frame (single or first frame): Refused (with why) when it was not
    // admitted (then nothing else of the message is sent), Queued when its final state follows
    // through sendResult, or a final state. Queued or refused is never "sent".
    SendTicket sendISOTPFrame(int bus, int ID, QByteArray data);
    void setProcessAll(bool state);
    void setFlowCtrl(bool state);
    void addFilter(int pBusId, uint32_t ID, uint32_t mask);
    void removeFilter(int pBusId, uint32_t ID, uint32_t mask);
    void clearAllFilters();
    void setPadByte(char newpad);
    // Issue #4 7522133770: how long after a request (or after an ECU's "response pending") an
    // answer is still tied to it. 5000 ms, the UDS P2* limit; issue #4 7526447639: adjustable
    // (DiagnosticSettings), never above it.
    static constexpr int DefaultResponseWindowMs = 5000;
    void setResponseWindow(int ms) { responseWindowMs = ms; }
    // Issue #4 7533156359 item 3: how long a multi-frame request waits for the receiver's flow
    // control after its first frame or a block (N_Bs, ISO 15765-2); without one the rest is not sent.
    // N_Bs. Issue #4 7535146172 part 2: a setting (Diagnostics/IsoTpFlowControlMs), this default.
    static constexpr int DefaultFlowControlTimeoutMs = 1000;
    void setFlowControlTimeout(int ms) { flowControlTimeoutMs = ms; }
    // Whether a received message answers the request this handler is waiting for. Physical
    // requests (0x7E0-0x7E7, 0x18DAttss) wait for one final answer, functional ones (0x7DF,
    // 0x18DBttss) for answers until the window ends; a new request replaces the old one.
    // Issue #4 7533156359 item 2: the window starts when the driver took the request (or its call
    // went UNKNOWN); before that, in the send queue, it does not run, and a request the driver
    // failed or that was not sent waits for nothing.
    // Matched: bus, ID pair, service, the request parameter the answer repeats (PID, DID,
    // sub-function; 7533156359 item 1) and time all fit, and no earlier request still inside its
    // window could have it. Uncertain: it may answer this request or an earlier one still inside
    // its window, but that is not certain (unknown ID pair, answer too short to show the repeated
    // parameter, or an earlier request fits as well). Unrelated: anything else, also after the
    // request was answered or timed out, and after the diagnostics record changed.
    // consume false: only look (an answer thrown away does not end the wait).
    ISOTP_MESSAGE::Attribution attribute(const ISOTP_MESSAGE& msg, quint64* ticket = nullptr, bool consume = true);
    // Issue #4 7528165437: whether the request with this first-frame ticket is still waiting for
    // an answer (open, inside its window, same diagnostics record); a request whose window ended
    // is closed here. One still waiting for its driver result is waiting.
    bool awaitingAnswer(quint64 ticket);
    // Issue #19 item 2: the ticket of the last consecutive frame of the multi-frame request with
    // this first-frame ticket once all of it was handed to the driver; 0 for a single frame or
    // while its frames are still being sent.
    quint64 lastFrameTicket(quint64 requestTicket) const;
    bool multiFrameRequest(quint64 requestTicket) const;

public slots:
    void updatedFrames(int);
    void rapidFrames(const QVector<CommFrame>& pFrames);
    void frameTimerTick();
    // Final states from the connection (CANConManager::frameTransmitResult); only those of
    // tickets this handler issued are passed on through sendResult.
    void transmitResult(const SendTicket& result);
    // Issue #19 item 5: the driver's echo of a frame (CANConManager::frameConfirmed): the request
    // whose (last) frame it is is on the bus at pcanUs, whatever its driver result says later.
    void frameConfirmed(quint64 ticket, qint64 pcanUs);

signals:
    void newISOMessage(ISOTP_MESSAGE msg);
    // The final state of a Queued ticket from sendISOTPFrame, or (id 0) a multi-frame
    // transfer aborted: a later frame was not admitted (Refused), or the flow control did not
    // come, said overflow or was invalid (Failed; 7533156359 item 3).
    void sendResult(const SendTicket& result);

private:
    struct ReceptionKey {
        uint32_t id;
        int bus;
        bool extended;
        bool received;
        int address; // -1 for normal addressing, otherwise the address byte
        bool operator==(const ReceptionKey &other) const noexcept {
            return id == other.id && bus == other.bus && extended == other.extended &&
                   received == other.received && address == other.address;
        }
        friend size_t qHash(const ReceptionKey &key, size_t seed = 0) noexcept {
            return qHashMulti(seed, key.id, key.bus, key.extended, key.received, key.address);
        }
    };
    QHash<ReceptionKey, ISOTP_MESSAGE> messageBuffer;
    QList<CommFrame> sendingFrames;
    QList<CANFilter> filters;
    const QVector<CommFrame> &modelFrames;
    bool useExtendedAddressing;
    bool isReceiving;
    bool waitingForFlow = false;
    int framesUntilFlow = -1;
    qint64 flowDeadline = 0; // while waitingForFlow: when the flow control is overdue
    // Issue #19 item 1: the transfer being sent belongs to the request sent from this bus and ID
    // in this diagnostics record (DiagnosticNotes::session()); a flow control from another ECU or
    // bus is not its, and none of it is sent once that record ended (Stop, a new Start).
    int transferBus = -1;
    quint32 transferId = 0;
    quint64 transferSession = 0;
    bool transferInSession = false; // round 2: sent through the PCAN send session (echoed ticket); others are not its
    bool transferEnded();
    void waitForFlow();
    void abortTransfer(TransmitState state, const QString& detail);
    void firstFrameReceived(const ISOTP_MESSAGE& msg, quint8 service); // issue #18 7586310248 (audit)
    bool processAll;
    bool issueFlowMsgs;
    bool sendPartialMessages;
    QTimer frameTimer;
    uint32_t lastSenderID;
    uint32_t lastSenderBus;
    char padByte;

    void processFrame(const CommFrame &frame);
    void checkNeedFlush(const ReceptionKey &key);
    void updateIsoTpCanFrameInfo();

    TicketSendCallback canSendCallback;
    SendTicket sendFrameTracked(const CommFrame& frame);
    QSet<quint64> issuedTickets;
    // Issue #4 7516969432: what goes to the send session's diagnostics record (diagnosticnotes.h).
    // sendISOTPFrame records the request around this; deliver() records an answer before the
    // windows get it. Only a handler that has sent a request records answers, so a window that
    // only listens adds nothing; "handler" tells the instances apart.
    SendTicket sendISOTPFrameUnrecorded(int bus, int ID, const QByteArray& data);
    void deliver(const ISOTP_MESSAGE& msg);
    QSet<quint64> flowTickets; // flow-control frames: recorded, never passed on through sendResult
    int noteHandler = 0;
    quint64 requestTicket = 0; // the request being transmitted (its consecutive frames)
    struct Pending {
        bool open = false;
        quint64 ticket = 0;
        int bus = 0;
        quint32 id = 0;
        QByteArray request;
        qint64 deadline = 0; // 0 while waiting for the driver result: the window has not started
        quint64 session = 0;
        // Issue #18 7586310248 (audit): a multi-frame request's window starts with the driver result
        // of its last consecutive frame, not of its first frame (sending: not all of it sent yet).
        bool sending = false;
        quint64 lastFrame = 0;
        bool multiFrame = false;
        // Issue #19 round 2: sent through a PCAN send session (its echo will come): an answer is its
        // answer only once that echo came, and only one read after it (echoUs, PCAN microseconds).
        bool needsEcho = false;
        qint64 echoUs = -1;
        // Its driver result (taken, or UNKNOWN) came in an earlier delivery than the answer: without
        // an echo (none came), the answers of later deliveries are its answers, as without a session.
        bool resultSettled = false;
    } pending;
    // Issue #4 7533156359 item 1: requests replaced by a newer one before their answer, kept until
    // their window ends so that a late answer to one is not taken for the newer request's.
    QList<Pending> replaced;
    void dropEnded(qint64 now);
    void requestTransmitted(const SendTicket& result);
    int responseWindowMs = DefaultResponseWindowMs;
    int flowControlTimeoutMs = DefaultFlowControlTimeoutMs;
    void notePartialDiscarded(const ISOTP_MESSAGE& msg);
    static qint64 steadyMs();
    GetNoOfBusesCallback getNoOfBusesCallback;

    PendingConnection<ISOTP_HANDLER> pendingConnection;
    QMetaObject::Connection connection;

    // Info about ISO-TP frame formats
    struct FrameInfo {
        int cfAndSfPciOffset;
        int sfFrameLen;
        int ffPciOffset;
        int ffFrameLen;
        int cfFrameLen;
    } frameInfo;
};
