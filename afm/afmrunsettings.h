#ifndef AFMRUNSETTINGS_H
#define AFMRUNSETTINGS_H

#include <QSettings>
#include <algorithm>

// Issue #4 7526447639: the AFM run and logic download parameters the operator can change, in
// the PCAN Send and Diagnostics Session window ("Advanced send settings"). Saved in QSettings
// group "AFM", loaded clamped; a run uses them from its next Start, a download from the next
// download. The defaults are the values used before they were adjustable. Each upper end is
// that value: every one of them is a protection bound (the call interrupt, the stuck-thread
// report, the bounded queues, the download limits) and is not raised.
struct AfmRunSettings
{
    int callLimitMs = 250;         // a longer JavaScript call is interrupted; 10..250 (10: the onTick period)
    int threadEndMs = 5000;        // after Stop, longer and the thread is reported stuck (retried, never dropped); 100..5000
    int inputQueue = 100000;       // frames waiting for the logic; more are dropped and counted; 1000..100000
    int outputQueue = 4096;        // outputs (and diagnostic requests/results) waiting; 16..4096, as the send queue
    int downloadIdleS = 30;        // a download that receives nothing this long fails; 1..30
    int downloadDeadlineS = 60;    // a download not finished after this long fails, data or not; 1..60
    static constexpr int MinCallLimitMs = 10, MaxCallLimitMs = 250, MinThreadEndMs = 100, MaxThreadEndMs = 5000,
        MinInputQueue = 1000, MaxInputQueue = 100000, MinOutputQueue = 16, MaxOutputQueue = 4096,
        MinDownloadIdleS = 1, MaxDownloadIdleS = 30, MinDownloadDeadlineS = 1, MaxDownloadDeadlineS = 60;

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
