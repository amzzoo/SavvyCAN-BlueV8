#ifndef FRAMESENDEROBJECT_H
#define FRAMESENDEROBJECT_H

#include <QElapsedTimer>
#include <QTimer>
#include <QHash>
#include <QThread>
#include <QDebug>
#include <QMutex>
#include "can_structs.h"
#include "connections/canconmanager.h"
#include "can_trigger_structs.h"
#include "dbc/dbchandler.h"

class FrameSenderObject : public QObject
{
    Q_OBJECT

public:
    FrameSenderObject(const QVector<CommFrame> *frames);
    ~FrameSenderObject();

    enum class RecordField { Enabled, Bus, Identifier, Extended, Remote, Payload, Triggers };
    bool getSendRecord(int idx, FrameSendData &record);
    void setSendRecordField(int idx, FrameSendData record, RecordField field);

    /**
     * @brief the frame list changed: -1 = all frames deleted, -2 = totally new set, n > 0 = n frames appended
     * @note call it on the thread that owns the frame list. That thread appends to the list, trims it at
     * the frame limit and clears it while frames arrive, so the list is read here and the sender thread
     * only ever gets copies.
     */
    void modelFramesChanged(int numFrames);

public slots:
    /**
     * @brief start the device. This calls piStarted
     * @note starts the working thread if required (piStart is called in the working thread context)
     */
    void initialize();

    /**
     * @brief stop the device. This calls piStop
     * @note if a working thread is used, piStop is called before exiting the working thread
     */
    void finalize();

    void startSending();
    void stopSending();

    void addSendRecord(FrameSendData record);
    void removeSendRecord(int idx);

signals:

private slots:
    void timerTriggered();

private:
    friend class TestP1UI;
    QList<CommFrame> sendingList;
    int currentPosition;
    QTimer *sendingTimer = nullptr;
    QElapsedTimer sendingElapsed;
    quint64 sendingLastTimeStamp = 0;
    int statusCounter;
    QList<FrameSendData> sendingData;
    QThread*            mThread_p;    
    QHash<int, CommFrame> frameCache; //hash with frame ID as the key and the most recent frame as the value
    const QVector<CommFrame> *modelFrames; //owned by the GUI thread; read only in modelFramesChanged
    QMetaObject::Connection modelConnection;
    QAtomicInt queuedFrames; //frames handed over that the sender thread has not taken yet
    int maxQueuedFrames = 1000000; //GUI thread only
    bool queueFullReported = false; //GUI thread only
    bool inhibitChanged = false;
    QMutex mutex;
    DBCHandler *dbcHandler;

    void doModifiers(int);
    int fetchOperand(int, ModifierOperand);
    CommFrame* lookupFrame(int, int);
    void updatedFrames(const QVector<CommFrame> &frames);
    void processIncomingFrame(CommFrame *frame);

    /**
     * @brief starts the device
     */
    void piStart();

    /**
     * @brief stops the device
     */
    void piStop();
};

#endif // FRAMESENDEROBJECT_H
