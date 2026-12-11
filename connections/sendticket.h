#pragma once
// Issue #4 audit 7514603428: what became of one frame handed to a connection for sending.
// Shared by the connections, CANConManager and the protocol handlers (no other dependency).
#include <QString>
#include <QtGlobal>

// Queued means admitted to a bounded queue only: not sent. The final state (Accepted = the
// driver took it; Failed; NotSent = sending closed first; Unknown = the driver call did not
// return in time, never resent; LateAccepted/LateFailed = what such a call returned later)
// arrives with the same id through CANConManager::frameTransmitResult.
enum class TransmitState { Refused, Queued, Accepted, Failed, NotSent, Unknown, LateAccepted, LateFailed };

struct SendTicket
{
    TransmitState state = TransmitState::Refused;
    quint64 id = 0;  // non-zero for Queued; the later result carries it
    QString detail;  // why refused, or how it ended
    // Issue #19 round 2: the driver's echo of this frame will come (CANConManager::frameConfirmed):
    // a PCAN send session, which always has echoes on. Its echo time is when it was on the bus.
    bool echoed = false;

    // The frame is known to be on its way to the bus (the driver took it).
    bool accepted() const { return state == TransmitState::Accepted || state == TransmitState::LateAccepted; }
    // Admitted, final state still to come.
    bool pending() const { return state == TransmitState::Queued; }
};

// Issue #17: the driver's echo of an accepted frame came back (PCAN_ALLOW_ECHO_FRAMES): the frame
// with ticket id was sent on the bus at pcanUs (PCAN-Basic timestamp, microseconds, the clock of
// the received frames). Arrives through CANConManager::frameConfirmed, after the ticket's Accepted.
struct SendConfirmation
{
    quint64 id = 0;
    qint64 pcanUs = -1;
};

inline QString transmitStateName(TransmitState state)
{
    switch (state) {
    case TransmitState::Refused: return QStringLiteral("refused");
    case TransmitState::Queued: return QStringLiteral("queued");
    case TransmitState::Accepted: return QStringLiteral("accepted");
    case TransmitState::Failed: return QStringLiteral("failed");
    case TransmitState::NotSent: return QStringLiteral("not sent");
    case TransmitState::Unknown: return QStringLiteral("UNKNOWN");
    case TransmitState::LateAccepted: return QStringLiteral("late accepted");
    case TransmitState::LateFailed: return QStringLiteral("late failed");
    }
    return QStringLiteral("UNKNOWN");
}
