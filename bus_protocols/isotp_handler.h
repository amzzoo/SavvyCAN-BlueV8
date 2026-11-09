#pragma once

#include <Qt>
#include <QObject>
#include <QTimer>
#include <QHash>
#include "can_structs.h"
#include "isotp_message.h"
#include "canfilter.h"


class ISOTP_HANDLER : public QObject
{
    Q_OBJECT

    using CanSendCallback = std::function<void(const CommFrame& pFrame)>;

public:
    using GetNoOfBusesCallback = std::function<int(void)>;
    template <typename handler>
    using PendingConnection = std::function<QMetaObject::Connection(handler*)>; // lambda to call connect() in setReception()

    ISOTP_HANDLER(const QVector<CommFrame> &modelFrames,
                  CanSendCallback sendCb,
                  GetNoOfBusesCallback getBusesCb,
                  PendingConnection<ISOTP_HANDLER> pendingConn
                );
    ~ISOTP_HANDLER();

    void setExtendedAddressing(bool mode);
    void setReception(bool mode); //set whether to accept and forward frames or not
    void setEmitPartials(bool mode);
    void sendISOTPFrame(int bus, int ID, QByteArray data);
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

signals:
    void newISOMessage(ISOTP_MESSAGE msg);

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

    CanSendCallback canSendCallback;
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
