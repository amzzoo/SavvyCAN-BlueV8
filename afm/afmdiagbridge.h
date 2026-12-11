#ifndef AFMDIAGBRIDGE_H
#define AFMDIAGBRIDGE_H

#include "afm/afmsimworker.h"
#include "bus_protocols/isotp_message.h"
#include "connections/sendticket.h"

#include <QHash>
#include <QJsonObject>
#include <QObject>
#include <QPointer>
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
//
// Issue #17: a request whose first frame the driver's echo confirmed sent on the bus and that got
// no answer within the response window is a diagnostic timeout; it is sent again at once, up to
// requestAttempts in all (the first included), and the logic gets its timeout only after the
// last. A matched answer is a diagnostic response. Both are counted in the session's statistics
// and written to diagnostics.jsonl (source "send_logic") with the send and answer times.
class AfmDiagBridge : public QObject
{
    Q_OBJECT
public:
    // busBase, buses: the session's global bus numbers. responseWindowMs: the ISO-TP response
    // window (DiagnosticSettings, issue #4 7526447639). allowed: whether the run may send now.
    AfmDiagBridge(std::shared_ptr<AfmSimShared> shared, CANConnection *session, int busBase, int buses,
                  int responseWindowMs, std::function<bool()> allowed, QObject *parent = nullptr,
                  int requestAttempts = 1);
    ~AfmDiagBridge() override;

    void run(const QVector<AfmDiagCommand> &commands);

private:
    struct Filter { int bus; quint32 id, mask; };
    SendTicket submit(const CommFrame &frame);
    void applyFilters();
    void send(const AfmDiagCommand &command);
    void transmit(const AfmDiagCommand &command, int attempt);
    void confirmed(quint64 ticket, qint64 pcanUs);
    void note(const QString &event, QJsonObject fields) const;
    QString attemptText(int attempt, const QString &detail) const;
    void sendResult(const SendTicket &ticket);
    void isoMessage(const ISOTP_MESSAGE &message);
    void udsMessage(const UDS_MESSAGE &message);
    void checkTimeout();
    void result(quint64 request, const QString &protocol, const QString &event, const QString &state,
                const QString &detail);
    static bool matches(const QVector<Filter> &filters, const ISOTP_MESSAGE &message);

    std::shared_ptr<AfmSimShared> mShared;
    CANConnection *mSession; // compared only
    QPointer<CANConnection> mCounting; // issue #17: the session's statistics
    const int mBusBase, mBuses;
    const int mAttempts, mResponseWindowMs;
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
        int attempt = 1;
        bool confirmed = false; // issue #17: the echo of its first frame came back
        qint64 sentUs = -1;     // that echo's PCAN timestamp
        // Issue #19 item 2: a multi-frame request is on the bus whole only when the echo of its
        // last consecutive frame came back too; only then is it sent again on a timeout.
        bool multiFrame = false, lastConfirmed = false;
        AfmDiagCommand command; // sent again on a timeout
    } mCurrent;
    struct Issued { quint64 request; QString protocol; int attempt; };
    QHash<quint64, Issued> mTickets; // first-frame tickets whose final state is still to come
    struct Received { QString attribution; quint64 request; };
    const Received *mReceiving = nullptr; // the ISO-TP message being handed to UDS
    QTimer mTimer;
};

#endif // AFMDIAGBRIDGE_H
