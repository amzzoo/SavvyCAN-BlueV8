#ifndef CAPTURESETTINGS_H
#define CAPTURESETTINGS_H

#include <QSettings>
#include <algorithm>
#include <limits>

// Issue #4 7535146172 part 2: fixed values of the capture and its session tools, now settings in
// File > BlueV8 Settings (QSettings group "Capture"), defaults unchanged. Only the TRC segment size
// (issue #4 7537201658) touches the TRC files, which the PCAN driver writes itself.
struct CaptureSettings
{
    // Used when the PCAN connection is created (start BlueV8 again, or remove and add it).
    int displayQueue = 4000;      // received frames waiting for the display and the JS input; more are counted as dropped
    int readsPerBatch = 4096;     // CAN_Read calls per batch before the worker serves Stop and the health checks again
    // Used by the next acceptance check. (The free-space check before a ZIP is always on, #4 7537201658.)
    int acceptanceIssues = 100;   // (#4 7536403933) problems listed per TRC volume in the acceptance report (all are counted)
    // Used by the next capture: the PCAN driver starts a new TRC file after this many MB (PCAN_TRACE_SIZE).
    int traceSegmentMb = 100;     // (#4 7537201658) 1-100, the driver's range
    static constexpr int NoMax = std::numeric_limits<int>::max();
    // Issue #4 7537201658: the display queue at most 1,000,000 frames, a batch at most 65,536 reads.
    static constexpr int MinDisplayQueue = 16, MaxDisplayQueue = 1000000, MinReadsPerBatch = 1, MaxReadsPerBatch = 65536,
        MinAcceptanceIssues = 0, MaxAcceptanceIssues = NoMax, MinTraceSegmentMb = 1, MaxTraceSegmentMb = 100;

    CaptureSettings clamped() const
    {
        CaptureSettings s = *this;
        s.displayQueue = std::clamp(s.displayQueue, int(MinDisplayQueue), int(MaxDisplayQueue));
        s.readsPerBatch = std::clamp(s.readsPerBatch, int(MinReadsPerBatch), int(MaxReadsPerBatch));
        s.acceptanceIssues = std::clamp(s.acceptanceIssues, int(MinAcceptanceIssues), int(MaxAcceptanceIssues));
        s.traceSegmentMb = std::clamp(s.traceSegmentMb, int(MinTraceSegmentMb), int(MaxTraceSegmentMb));
        return s;
    }

    static CaptureSettings load() // QSettings, clamped
    {
        QSettings q;
        const CaptureSettings d;
        CaptureSettings s;
        s.displayQueue = q.value("Capture/DisplayQueue", d.displayQueue).toInt();
        s.readsPerBatch = q.value("Capture/ReadsPerBatch", d.readsPerBatch).toInt();
        s.acceptanceIssues = q.value("Capture/AcceptanceIssuesPerVolume", d.acceptanceIssues).toInt();
        s.traceSegmentMb = q.value("Capture/TraceSegmentMb", d.traceSegmentMb).toInt();
        return s.clamped();
    }

    void save() const
    {
        const CaptureSettings s = clamped();
        QSettings q;
        q.setValue("Capture/DisplayQueue", s.displayQueue);
        q.setValue("Capture/ReadsPerBatch", s.readsPerBatch);
        q.setValue("Capture/AcceptanceIssuesPerVolume", s.acceptanceIssues);
        q.setValue("Capture/TraceSegmentMb", s.traceSegmentMb);
    }
};

#endif // CAPTURESETTINGS_H
