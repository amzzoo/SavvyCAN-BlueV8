#ifndef CAPTURESETTINGS_H
#define CAPTURESETTINGS_H

#include <QSettings>
#include <algorithm>
#include <limits>

// Issue #4 7535146172 part 2: fixed values of the capture and its session tools, now settings in
// File > BlueV8 Settings (QSettings group "Capture"), defaults unchanged. None of them touches the
// TRC files, which the PCAN driver writes itself.
struct CaptureSettings
{
    // Used when the PCAN connection is created (start BlueV8 again, or remove and add it).
    int displayQueue = 4000;      // received frames waiting for the display and the JS input; more are counted as dropped
    int readsPerBatch = 4096;     // CAN_Read calls per batch before the worker serves Stop and the health checks again
    // Used by the next ZIP / acceptance check.
    bool zipCheckFreeSpace = true; // before a ZIP: refuse when the volume lacks the size + max(64 MiB, 2 %)
    int acceptanceIssues = 100;   // (#4 7536403933) problems listed per TRC volume in the acceptance report (all are counted)
    static constexpr int NoMax = std::numeric_limits<int>::max();
    static constexpr int MinDisplayQueue = 16, MaxDisplayQueue = NoMax, MinReadsPerBatch = 1, MaxReadsPerBatch = NoMax,
        MinAcceptanceIssues = 0, MaxAcceptanceIssues = NoMax;

    CaptureSettings clamped() const
    {
        CaptureSettings s = *this;
        s.displayQueue = std::clamp(s.displayQueue, int(MinDisplayQueue), int(MaxDisplayQueue));
        s.readsPerBatch = std::clamp(s.readsPerBatch, int(MinReadsPerBatch), int(MaxReadsPerBatch));
        s.acceptanceIssues = std::clamp(s.acceptanceIssues, int(MinAcceptanceIssues), int(MaxAcceptanceIssues));
        return s;
    }

    static CaptureSettings load() // QSettings, clamped
    {
        QSettings q;
        const CaptureSettings d;
        CaptureSettings s;
        s.displayQueue = q.value("Capture/DisplayQueue", d.displayQueue).toInt();
        s.readsPerBatch = q.value("Capture/ReadsPerBatch", d.readsPerBatch).toInt();
        s.zipCheckFreeSpace = q.value("Capture/ZipCheckFreeSpace", d.zipCheckFreeSpace).toBool();
        s.acceptanceIssues = q.value("Capture/AcceptanceIssuesPerVolume", d.acceptanceIssues).toInt();
        return s.clamped();
    }

    void save() const
    {
        const CaptureSettings s = clamped();
        QSettings q;
        q.setValue("Capture/DisplayQueue", s.displayQueue);
        q.setValue("Capture/ReadsPerBatch", s.readsPerBatch);
        q.setValue("Capture/ZipCheckFreeSpace", s.zipCheckFreeSpace);
        q.setValue("Capture/AcceptanceIssuesPerVolume", s.acceptanceIssues);
    }
};

#endif // CAPTURESETTINGS_H
