#ifndef DISPLAYSETTINGS_H
#define DISPLAYSETTINGS_H

#include <QSettings>
#include <QSysInfo>
#include <algorithm>
#include <limits>

// BlueV8 issue #15 item 7; Claude Code. The main window's display values, in File > BlueV8 Settings
// (Capture page), defaults unchanged. They change only what the main window's frame list and table
// keep and show and how often its numbers change: the TRC files (written by the PCAN driver),
// sending (send session, Send Logic, Frame Sender) and diagnostics (fed by the connection, not by
// the table) do not read them, and the other windows still hear of new frames on the GUI tick.
struct DisplaySettings
{
    // SavvyCAN's own Main/MaximumFrames ("CAN Frame Pre-allocation Size" in its Preferences, same key
    // and range): frames the main window's list keeps (the oldest go first) and reserves room for;
    // the default when the PC cannot reserve that many (CommFrameModel, issue #15 7559491139).
    // Read when the main window is made (start BlueV8 again).
    int maximumFrames = defaultMaximumFrames();
    // From the next Save on:
    int liveRows = 50;              // the newest rows the frame table shows while frames come in
    int statisticsRefreshMs = 1000; // how often the left-side PCAN statistics (count, f/s) and Send Logic counters change
    int frameRefreshMs = 250;       // how often the frame table, its frame count and f/s are refreshed

    static constexpr int NoMax = std::numeric_limits<int>::max();
    // The statistics are read on the main window's GUI tick (every 250 ms), so they cannot change
    // more often. A frame refresh below 50 ms would keep the GUI thread busy; above a minute, or a
    // statistics refresh above a minute, the window would look stopped (a mistyped value).
    static constexpr int MinMaximumFrames = 100000, MaxMaximumFrames = 1000000000, MinLiveRows = 1, MaxLiveRows = NoMax,
        MinStatisticsRefreshMs = 250, MaxStatisticsRefreshMs = 60000, MinFrameRefreshMs = 50, MaxFrameRefreshMs = 60000;

    // As CommFrameModel and SavvyCAN's Preferences: a 32-bit build cannot reserve as much.
    static int defaultMaximumFrames() { return QSysInfo::WordSize > 32 ? 10000000 : 2000000; }

    DisplaySettings clamped() const
    {
        DisplaySettings s = *this;
        s.maximumFrames = std::clamp(s.maximumFrames, int(MinMaximumFrames), int(MaxMaximumFrames));
        s.liveRows = std::clamp(s.liveRows, int(MinLiveRows), int(MaxLiveRows));
        s.statisticsRefreshMs = std::clamp(s.statisticsRefreshMs, int(MinStatisticsRefreshMs), int(MaxStatisticsRefreshMs));
        s.frameRefreshMs = std::clamp(s.frameRefreshMs, int(MinFrameRefreshMs), int(MaxFrameRefreshMs));
        return s;
    }

    static DisplaySettings load() // QSettings, clamped
    {
        QSettings q;
        const DisplaySettings d;
        DisplaySettings s;
        s.maximumFrames = q.value("Main/MaximumFrames", d.maximumFrames).toInt();
        s.liveRows = q.value("Display/LiveRows", d.liveRows).toInt();
        s.statisticsRefreshMs = q.value("Display/StatisticsRefreshMs", d.statisticsRefreshMs).toInt();
        s.frameRefreshMs = q.value("Display/FrameRefreshMs", d.frameRefreshMs).toInt();
        return s.clamped();
    }
};

#endif // DISPLAYSETTINGS_H
