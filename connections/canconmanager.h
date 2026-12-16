#ifndef CANCONMANAGER_H
#define CANCONMANAGER_H

#include <QObject>
#include <QTimer>
#include <QElapsedTimer>
#include <QHash>
#include <QSet>
#include <QMutex>

#include "canconnection.h"

class CANConManager : public QObject
{
    Q_OBJECT

public:
    static CANConManager* getInstance();
    virtual ~CANConManager();

    void add(CANConnection* pConn_p);
    void remove(CANConnection* pConn_p);
    void replace(int idx, CANConnection* pConn_p);
    // Reorder an existing connection without changing its ownership or state.
    // Call from the manager's owning thread, as for add/remove/replace.
    bool moveConnection(int from, int to);
    QList<CANConnection*>& getConnections();
    void stopAllConnections();

    CANConnection* getByName(const QString& pName) const;

    uint64_t getTimeBasis();
    uint64_t getElapsedUs(); // µs elapsed since last resetTimeBasis() — same reference as Tx timestamps
    void resetTimeBasis();

    int getNumBuses();
    int getBusBase(CANConnection *);

    /**
     * @brief sendFrame sends a single frame out the desired bus
     * @param pFrame - reference to a CommFrame struct that has been filled out for sending
     * @return bool specifying whether the send succeeded or not
     * @note Finds which CANConnection object is responsible for this bus and automatically converts bus number to pass properly to CANConnection
     */
    bool sendFrame(const CommFrame& pFrame);

    //just the multi-frame version of above function.
    bool sendFrames(const QList<CommFrame>& pFrames);
    // Issue #4 audit 7514603428: as sendFrame, but says what became of the frame (see
    // CANConnection::SendTicket). A Queued ticket's final state comes later through
    // frameTransmitResult with the same id. Never blocks.
    CANConnection::SendTicket submitFrame(const CommFrame& pFrame);

    // Issue #4 audit 7514603428: protocolFramesReceived carries the received frames the protocol
    // handlers (ISO-TP, UDS, OBD-II) use. It follows the display path, except for a connection
    // whose frames come by its session (a PCAN send session): then only deliverProtocolFrames
    // emits them, so a paused or full display never drops a diagnostic answer, and no frame is
    // given twice. Switching first hands over what the display queue already holds (GUI thread).
    void setProtocolFramesBySession(CANConnection* pConn_p, bool bySession);
    bool protocolFramesBySession(CANConnection* pConn_p) const { return mProtocolBySession.contains(pConn_p); }
    // GUI thread. Connection-local bus numbers; fixed up here as for the display path.
    void deliverProtocolFrames(CANConnection* pConn_p, QVector<CommFrame> frames);
    void deliverTransmitResults(const QList<CANConnection::SendTicket>& results);
    // Issue #17: echo confirmations of a PCAN send session (frameConfirmed), GUI thread.
    void deliverConfirmations(const QList<SendConfirmation>& confirmations);
    // Issue #22 7786569171: the frames so confirmed, to be shown as sent (framesSent); GUI thread,
    // connection-local bus numbers.
    void deliverSentFrames(CANConnection* pConn_p, QVector<CommFrame> frames);

    /**
     * @brief Add a new filter for the targetted frames. If a frame matches it will immediately be sent via the targettedFrameReceived signal
     * @param pBusId - Which bus to bond to. -1 for any, otherwise a bitfield of buses (but 0 = first bus, etc)
     * @param ID - 11 or 29 bit ID to match against
     * @param mask - 11 or 29 bit mask used for filter
     * @param receiver - Pointer to a QObject that wants to receive notification when filter is matched
     * @return true if filter was able to be added, false otherwise.
     */
    bool addTargettedFrame(int pBusId, uint32_t ID, uint32_t mask, QObject *receiver);

    /**
     * @brief Try to find a matching filter in the list and remove it, no longer targetting those frames
     * @param pBusId - Which bus to bond to. Doesn't have to match the call to addTargettedFrame exactly. You could disconnect just one bus for instance.
     * @param ID - 11 or 29 bit ID to match against
     * @param mask - 11 or 29 bit mask used for filter
     * @param receiver - Pointer to a QObject that wants to receive notification when filter is matched
     * @return true if filter was found and deleted, false otherwise.
     */
    bool removeTargettedFrame(int pBusId, uint32_t ID, uint32_t mask, QObject *receiver);

    bool removeAllTargettedFrames(QObject *receiver);

signals:
    void framesReceived(CANConnection* pConn_p, QVector<CommFrame>& pFrames);
    void protocolFramesReceived(CANConnection* pConn_p, const QVector<CommFrame>& pFrames);
    void frameTransmitResult(const CANConnection::SendTicket& result);
    // Issue #17: the frame with this ticket was sent on the bus at pcanUs (the driver's echo).
    void frameConfirmed(quint64 ticket, qint64 pcanUs);
    void framesSent(const QVector<CommFrame>& frames); // display only: not received frames, in no list
    void connectionStatusUpdated(int conns);
    void connectionListChanged();

private slots:
    void refreshCanList();
    void autoReconnectCheck(); // fires every 5 s from main thread; triggers autoReconnect() on stale connections

private:
    explicit CANConManager(QObject *parent = 0);
    void refreshConnection(CANConnection* pConn_p);

    static CANConManager*  mInstance;
    QList<CANConnection*>  mConns;
    QTimer                 mTimer;
    QTimer                 mAutoReconnectTimer;   // separate 5-second main-thread timer
    QElapsedTimer          mElapsedTimer;
    uint64_t               mTimestampBasis;
    uint32_t               mNumActiveBuses;
    bool                   useSystemTime;
    QVector<CommFrame>      buslessFrames;
    QVector<CommFrame>      tempFrames;
    QMutex                 mutex;
    QHash<CANConnection*, int>  mConnFrameCount;  // frames received in current 5-s window
    QHash<CANConnection*, bool> mConnHadFrames;   // true once a frame was seen since last connect
    QSet<CANConnection*>        mProtocolBySession;
    int                         mAutoReconnectTick = 0;
};

#endif // CANCONNECTIONMODEL_H

