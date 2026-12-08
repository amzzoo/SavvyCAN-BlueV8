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

public slots:
    void updatedFrames(int);
    void rapidFrames(const QVector<CommFrame>& pFrames);
    void frameTimerTick();
    // Final states from the connection (CANConManager::frameTransmitResult); only those of
    // tickets this handler issued are passed on through sendResult.
    void transmitResult(const SendTicket& result);

signals:
    void newISOMessage(ISOTP_MESSAGE msg);
    // The final state of a Queued ticket from sendISOTPFrame, or (id 0) a multi-frame
    // transfer aborted because a later frame was not admitted.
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
    bool waitingForFlow;
    int framesUntilFlow;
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
    bool requestSent = false;
    quint64 requestTicket = 0;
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
