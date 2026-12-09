#ifndef DIAGNOSTICSETTINGS_H
#define DIAGNOSTICSETTINGS_H

#include "bus_protocols/isotp_handler.h"
#include "bus_protocols/obd2_poller.h"
#include "connections/jsonllog.h"

#include <QSettings>
#include <algorithm>
#include <limits>

// Issue #4 7526447639: the diagnostic waits the operator can change, in File > BlueV8 Settings,
// Send and diagnostics (issue #4 7533130257). Saved in QSettings group
// "Diagnostics", loaded clamped. Used from the next Start: the OBD-II Poller's Discover, Start
// polling and Read VIN, the UDS Scanner's scan, an AFM run on a send session; ISO-TP handlers
// created later start with the response window. The defaults are the values used before they
// were adjustable. Each is at least 50 ms (the OBD-II P2, ISO 15765-4, and the shortest
// CAN_Write timeout); no upper limit (issue #4 7535146172, it was 5000 ms).
struct DiagnosticSettings
{
    int isotpResponseWindowMs = ISOTP_HANDLER::DefaultResponseWindowMs;   // an answer is tied to its request this long
    int obdReplyTimeoutMs = Obd2Poller::DEFAULT_REPLY_TIMEOUT_MS;         // OBD-II Poller P2
    int obdPendingTimeoutMs = Obd2Poller::DEFAULT_PENDING_TIMEOUT_MS;     // OBD-II Poller P2* (after "response pending")
    int obdSendTimeoutMs = Obd2Poller::DEFAULT_SEND_TIMEOUT_MS;           // OBD-II Poller: wait for the driver result
    int udsSendTimeoutMs = 5000;                                          // UDS Scanner: wait for the driver result
    // Issue #4 7535146172 part 2: former fixed values, now settings (defaults unchanged).
    int isotpFlowControlMs = ISOTP_HANDLER::DefaultFlowControlTimeoutMs;  // N_Bs: wait for flow control after a first frame
    int recordQueue = JsonlLog::DefaultQueueCapacity;                     // diagnostics.jsonl entries waiting for the disk
    int recordCloseWaitMs = JsonlLog::DefaultCloseWaitMs;                 // at the session end, wait for the writers
    // Issue #17: a Send Logic diagnostic request (isotp/uds) confirmed sent on the bus (the driver's
    // echo) and not answered within the response window is sent again at once, this many times in
    // all (the first one included). 1 to 10.
    int requestAttempts = 3;
    static constexpr int MinAttempts = 1, MaxAttempts = 10;
    // Issue #4 7536403933: the close wait (on the GUI thread) is at most 30 s.
    static constexpr int MinRecordQueue = 16, MinCloseWaitMs = 0, MaxCloseWaitMs = 30000;
    static constexpr int MinMs = 50, MaxMs = std::numeric_limits<int>::max(); // no upper limit (issue #4 7535146172)

    DiagnosticSettings clamped() const
    {
        DiagnosticSettings s = *this;
        for (int *ms : {&s.isotpResponseWindowMs, &s.obdReplyTimeoutMs, &s.obdPendingTimeoutMs, &s.obdSendTimeoutMs,
                        &s.udsSendTimeoutMs, &s.isotpFlowControlMs})
            *ms = std::clamp(*ms, MinMs, MaxMs);
        s.recordQueue = std::max(s.recordQueue, int(MinRecordQueue));
        s.recordCloseWaitMs = std::clamp(s.recordCloseWaitMs, int(MinCloseWaitMs), int(MaxCloseWaitMs));
        s.requestAttempts = std::clamp(s.requestAttempts, int(MinAttempts), int(MaxAttempts));
        return s;
    }

    static DiagnosticSettings load() // QSettings, clamped
    {
        QSettings q;
        const DiagnosticSettings d;
        DiagnosticSettings s;
        s.isotpResponseWindowMs = q.value("Diagnostics/IsoTpResponseWindowMs", d.isotpResponseWindowMs).toInt();
        s.obdReplyTimeoutMs = q.value("Diagnostics/Obd2ReplyTimeoutMs", d.obdReplyTimeoutMs).toInt();
        s.obdPendingTimeoutMs = q.value("Diagnostics/Obd2PendingTimeoutMs", d.obdPendingTimeoutMs).toInt();
        s.obdSendTimeoutMs = q.value("Diagnostics/Obd2DriverResultMs", d.obdSendTimeoutMs).toInt();
        s.udsSendTimeoutMs = q.value("Diagnostics/UdsScanDriverResultMs", d.udsSendTimeoutMs).toInt();
        s.isotpFlowControlMs = q.value("Diagnostics/IsoTpFlowControlMs", d.isotpFlowControlMs).toInt();
        s.recordQueue = q.value("Diagnostics/RecordQueue", d.recordQueue).toInt();
        s.recordCloseWaitMs = q.value("Diagnostics/RecordCloseWaitMs", d.recordCloseWaitMs).toInt();
        s.requestAttempts = q.value("Diagnostics/RequestAttempts", d.requestAttempts).toInt();
        return s.clamped();
    }

    void save() const
    {
        const DiagnosticSettings s = clamped();
        QSettings q;
        q.setValue("Diagnostics/IsoTpResponseWindowMs", s.isotpResponseWindowMs);
        q.setValue("Diagnostics/Obd2ReplyTimeoutMs", s.obdReplyTimeoutMs);
        q.setValue("Diagnostics/Obd2PendingTimeoutMs", s.obdPendingTimeoutMs);
        q.setValue("Diagnostics/Obd2DriverResultMs", s.obdSendTimeoutMs);
        q.setValue("Diagnostics/UdsScanDriverResultMs", s.udsSendTimeoutMs);
        q.setValue("Diagnostics/IsoTpFlowControlMs", s.isotpFlowControlMs);
        q.setValue("Diagnostics/RecordQueue", s.recordQueue);
        q.setValue("Diagnostics/RecordCloseWaitMs", s.recordCloseWaitMs);
        q.setValue("Diagnostics/RequestAttempts", s.requestAttempts);
    }

    // The OBD-II Poller's waits (its request rate stays the OBD-II window's own setting).
    void applyTo(Obd2Poller &poller) const
    {
        poller.setReplyTimeout(obdReplyTimeoutMs);
        poller.setPendingTimeout(obdPendingTimeoutMs);
        poller.setSendTimeout(obdSendTimeoutMs);
        poller.setResponseWindow(isotpResponseWindowMs);
        poller.setFlowControlTimeout(isotpFlowControlMs);
    }
};

#endif // DIAGNOSTICSETTINGS_H
