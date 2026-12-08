#ifndef AFMDIAGBRIDGE_H
#define AFMDIAGBRIDGE_H

#include "afm/afmsimworker.h"
#include "bus_protocols/isotp_message.h"
#include "connections/sendticket.h"

#include <QHash>
#include <QObject>
#include <QTimer>
#include <QVector>
#include <functional>
#include <memory>

class CANConnection;
class ISOTP_HANDLER;
class UDS_HANDLER;
class UDS_MESSAGE;

// Issue #4 7528165437: the logic's isotp/uds calls on the PCAN send session the run uses
// (SendSession mode), on the existing C++ ISO-TP and UDS handlers: they do the framing, the
// flow control and the diagnostics record; every frame goes to the session like a Frame
// Sender frame, so its read-only rules decide what is sent. GUI thread; one per run, deleted
// at Stop (deleteLater: Stop may come from inside one of its calls); a child of the panel.
//
// One request at a time is tied to its answer (the ISO-TP handler's rule): a new request
// replaces the one still waiting, which then gets a timeout result.
class AfmDiagBridge : public QObject
{
    Q_OBJECT
public:
    // busBase, buses: the session's global bus numbers. responseWindowMs: the ISO-TP response
    // window (DiagnosticSettings, issue #4 7526447639). allowed: whether the run may send now.
    AfmDiagBridge(std::shared_ptr<AfmSimShared> shared, CANConnection *session, int busBase, int buses,
                  int responseWindowMs, std::function<bool()> allowed, QObject *parent = nullptr);
    ~AfmDiagBridge() override;

    void run(const QVector<AfmDiagCommand> &commands);

private:
    struct Filter { int bus; quint32 id, mask; };
    SendTicket submit(const CommFrame &frame);
    void applyFilters();
    void send(const AfmDiagCommand &command);
    void sendResult(const SendTicket &ticket);
    void isoMessage(const ISOTP_MESSAGE &message);
    void udsMessage(const UDS_MESSAGE &message);
    void checkTimeout();
    void result(quint64 request, const QString &protocol, const QString &event, const QString &state,
                const QString &detail);
    static bool matches(const QVector<Filter> &filters, const ISOTP_MESSAGE &message);

    std::shared_ptr<AfmSimShared> mShared;
    CANConnection *mSession; // compared only
    const int mBusBase, mBuses;
    std::function<bool()> mAllowed;
    QVector<CommFrame> mNoFrames; // the ISO-TP handler keeps a reference to a frame list
    ISOTP_HANDLER *mIso = nullptr; // owned by mUds
    UDS_HANDLER *mUds = nullptr;
    QVector<Filter> mIsoFilters, mUdsFilters;
    struct Current {
        quint64 request = 0;
        QString protocol;
        quint64 ticket = 0;
        bool open = false, answered = false;
    } mCurrent;
    struct Issued { quint64 request; QString protocol; };
    QHash<quint64, Issued> mTickets; // first-frame tickets whose final state is still to come
    struct Received { QString attribution; quint64 request; };
    const Received *mReceiving = nullptr; // the ISO-TP message being handed to UDS
    QTimer mTimer;
};

#endif // AFMDIAGBRIDGE_H
