#ifndef AFMRUNSETTINGS_H
#define AFMRUNSETTINGS_H

#include <QSettings>
#include <algorithm>
#include <limits>

// Issue #4 7526447639: the AFM run and logic download parameters the operator can change, in
// File > BlueV8 Settings, Send and diagnostics (issue #4 7533130257). Saved in QSettings
// group "AFM", loaded clamped; a run uses them from its next Start, a download from the next
// download. The defaults are the values used before they were adjustable. Each upper end is
// that value: every one of them is a protection bound (the call interrupt, the stuck-thread
// report, the bounded queues, the download limits) and is not raised.
struct AfmRunSettings
{
    int callLimitMs = 250;         // a longer JavaScript call is interrupted; at least 0 (0: never interrupted)
    int threadEndMs = 5000;        // after Stop, longer and the thread is reported stuck (retried, never dropped); at least 100
    int inputQueue = 100000;       // frames waiting for the logic; more are dropped and counted; at least 1000
    int outputQueue = 4096;        // outputs (and diagnostic requests/results) waiting; at least 16
    int downloadIdleS = 30;        // a download that receives nothing this long fails; at least 1
    int downloadDeadlineS = 60;    // a download not finished after this long fails, data or not; at least 1
    // Issue #4 7535146172: no upper limits (they were the former fixed values); a call limit of 0
    // never interrupts a JS call. The download times are seconds held as int milliseconds.
    static constexpr int NoMax = std::numeric_limits<int>::max();
    static constexpr int MinCallLimitMs = 0, MaxCallLimitMs = NoMax, MinThreadEndMs = 100, MaxThreadEndMs = NoMax,
        MinInputQueue = 1000, MaxInputQueue = NoMax, MinOutputQueue = 16, MaxOutputQueue = NoMax,
        MinDownloadIdleS = 1, MaxDownloadIdleS = NoMax / 1000, MinDownloadDeadlineS = 1, MaxDownloadDeadlineS = NoMax / 1000;

    AfmRunSettings clamped() const
    {
        AfmRunSettings s = *this;
        s.callLimitMs = std::clamp(s.callLimitMs, MinCallLimitMs, MaxCallLimitMs);
        s.threadEndMs = std::clamp(s.threadEndMs, MinThreadEndMs, MaxThreadEndMs);
        s.inputQueue = std::clamp(s.inputQueue, MinInputQueue, MaxInputQueue);
        s.outputQueue = std::clamp(s.outputQueue, MinOutputQueue, MaxOutputQueue);
        s.downloadIdleS = std::clamp(s.downloadIdleS, MinDownloadIdleS, MaxDownloadIdleS);
        s.downloadDeadlineS = std::clamp(s.downloadDeadlineS, MinDownloadDeadlineS, MaxDownloadDeadlineS);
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
    }
};

#endif // AFMRUNSETTINGS_H
