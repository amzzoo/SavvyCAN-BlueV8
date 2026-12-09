#ifndef AFMRUNSETTINGS_H
#define AFMRUNSETTINGS_H

#include <QSettings>
#include <algorithm>
#include <limits>

// Issue #4 7526447639: the AFM run and logic download parameters the operator can change, in
// File > BlueV8 Settings, Send and diagnostics (issue #4 7533130257). Saved in QSettings
// group "AFM", loaded clamped; a run uses them from its next Start, a download from the next
// download (the package sizes: the next download or load). The defaults are the values used
// before they were adjustable; no upper limits (issue #4 7535146172).
struct AfmRunSettings
{
    int callLimitMs = 250;         // a longer JavaScript call is interrupted; at least 0 (0: never interrupted)
    int threadEndMs = 5000;        // after Stop, longer and the thread is reported stuck (retried, never dropped); at least 100
    int inputQueue = 100000;       // frames waiting for the logic; more are dropped and counted; at least 1000
    int outputQueue = 4096;        // outputs (and diagnostic requests/results) waiting; at least 16
    int downloadIdleS = 30;        // a download that receives nothing this long fails; at least 1
    int downloadDeadlineS = 60;    // a download not finished after this long fails, data or not; at least 1
    // Issue #4 7535146172 part 2: former fixed values, now settings (defaults unchanged).
    int maxNotes = 50;             // sim.note entries kept per run (later ones not kept); at least 0
    int maxInsufficient = 20;      // distinct sim.flagInsufficient reasons kept per run; at least 0
    int maxPackageKiB = 65536;     // largest logic package accepted (download or file), 64 MiB (#4 7536403933); at least 1
    int maxScriptKiB = 65536;      // largest script in a package, 64 MiB (#4 7536403933); at least 1
    int tickUs = 1000;             // onTick period, µs (#4 7536403933): 1 ms; at least 100 (0.1 ms); = AfmSimShared's
    int benchWriteTimeoutMs = 2000; // AFM panel ACTIVE PCAN bench: a longer CAN_Write is UNKNOWN; at least 50
    // Issue #4 7535146172: no upper limits (they were the former fixed values); a call limit of 0
    // never interrupts a JS call. The download times are seconds held as int milliseconds.
    static constexpr int NoMax = std::numeric_limits<int>::max();
    static constexpr int MinCallLimitMs = 0, MaxCallLimitMs = NoMax, MinThreadEndMs = 100, MaxThreadEndMs = NoMax,
        MinInputQueue = 1000, MaxInputQueue = NoMax, MinOutputQueue = 16, MaxOutputQueue = NoMax,
        MinDownloadIdleS = 1, MaxDownloadIdleS = NoMax / 1000, MinDownloadDeadlineS = 1, MaxDownloadDeadlineS = NoMax / 1000,
        MinNotes = 0, MaxNotes = NoMax, MinInsufficient = 0, MaxInsufficient = NoMax, MinPackageKiB = 1,
        MaxPackageKiB = NoMax, MinScriptKiB = 1, MaxScriptKiB = NoMax, MinBenchWriteTimeoutMs = 50,
        MaxBenchWriteTimeoutMs = NoMax, MinTickUs = 100, MaxTickUs = NoMax;

    AfmRunSettings clamped() const
    {
        AfmRunSettings s = *this;
        s.callLimitMs = std::clamp(s.callLimitMs, MinCallLimitMs, MaxCallLimitMs);
        s.threadEndMs = std::clamp(s.threadEndMs, MinThreadEndMs, MaxThreadEndMs);
        s.inputQueue = std::clamp(s.inputQueue, MinInputQueue, MaxInputQueue);
        s.outputQueue = std::clamp(s.outputQueue, MinOutputQueue, MaxOutputQueue);
        s.downloadIdleS = std::clamp(s.downloadIdleS, MinDownloadIdleS, MaxDownloadIdleS);
        s.downloadDeadlineS = std::clamp(s.downloadDeadlineS, MinDownloadDeadlineS, MaxDownloadDeadlineS);
        s.maxNotes = std::clamp(s.maxNotes, MinNotes, MaxNotes);
        s.maxInsufficient = std::clamp(s.maxInsufficient, MinInsufficient, MaxInsufficient);
        s.maxPackageKiB = std::clamp(s.maxPackageKiB, MinPackageKiB, MaxPackageKiB);
        s.maxScriptKiB = std::clamp(s.maxScriptKiB, MinScriptKiB, MaxScriptKiB);
        s.benchWriteTimeoutMs = std::clamp(s.benchWriteTimeoutMs, MinBenchWriteTimeoutMs, MaxBenchWriteTimeoutMs);
        s.tickUs = std::clamp(s.tickUs, int(MinTickUs), int(MaxTickUs));
        return s;
    }

    static AfmRunSettings load() // QSettings, clamped
    {
        QSettings q;
        const AfmRunSettings d;
        AfmRunSettings s;
        s.callLimitMs = q.value("AFM/CallLimitMs", d.callLimitMs).toInt();
        s.threadEndMs = q.value("AFM/ThreadEndMs", d.threadEndMs).toInt();
        s.inputQueue = q.value("AFM/InputQueue", d.inputQueue).toInt();
        s.outputQueue = q.value("AFM/OutputQueue", d.outputQueue).toInt();
        s.downloadIdleS = q.value("AFM/DownloadIdleTimeoutS", d.downloadIdleS).toInt();
        s.downloadDeadlineS = q.value("AFM/DownloadDeadlineS", d.downloadDeadlineS).toInt();
        s.maxNotes = q.value("AFM/MaxNotes", d.maxNotes).toInt();
        s.maxInsufficient = q.value("AFM/MaxInsufficient", d.maxInsufficient).toInt();
        s.maxPackageKiB = q.value("AFM/MaxPackageKiB", d.maxPackageKiB).toInt();
        s.maxScriptKiB = q.value("AFM/MaxScriptKiB", d.maxScriptKiB).toInt();
        s.benchWriteTimeoutMs = q.value("AFM/BenchWriteTimeoutMs", d.benchWriteTimeoutMs).toInt();
        s.tickUs = q.value("AFM/TickUs", d.tickUs).toInt();
        return s.clamped();
    }

    void save() const
    {
        const AfmRunSettings s = clamped();
        QSettings q;
        q.setValue("AFM/CallLimitMs", s.callLimitMs);
        q.setValue("AFM/ThreadEndMs", s.threadEndMs);
        q.setValue("AFM/InputQueue", s.inputQueue);
        q.setValue("AFM/OutputQueue", s.outputQueue);
        q.setValue("AFM/DownloadIdleTimeoutS", s.downloadIdleS);
        q.setValue("AFM/DownloadDeadlineS", s.downloadDeadlineS);
        q.setValue("AFM/MaxNotes", s.maxNotes);
        q.setValue("AFM/MaxInsufficient", s.maxInsufficient);
        q.setValue("AFM/MaxPackageKiB", s.maxPackageKiB);
        q.setValue("AFM/MaxScriptKiB", s.maxScriptKiB);
        q.setValue("AFM/BenchWriteTimeoutMs", s.benchWriteTimeoutMs);
        q.setValue("AFM/TickUs", s.tickUs);
    }
};

#endif // AFMRUNSETTINGS_H
