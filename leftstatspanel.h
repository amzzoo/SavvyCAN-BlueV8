// BlueV8 issue #4 7538044052; Claude Code. Main window, left side: the PCAN driver's read
// statistics and the Send Logic counters. It shows the existing counters it is given and
// counts nothing itself (f/s is the difference of a count over time).
// Issue #4 7552123787 items 4, 5, 7: each PCAN statistic shows its count and f/s, N/A when the
// driver cannot report it; the numbers change once a second (issue #15 item 7: by default; UI
// Statistics Refresh in BlueV8 Settings, which the Send Logic counters follow too, 7559491139);
// Clear starts the counts shown here from 0 (the connection's counters, acceptance and logs are
// not touched). Issue #18: in two parts, read and sent: the PCAN box has the frames read (the
// diagnostic ones as requests and answers) and the send confirmation; the diagnostic frames sent
// and the Send Logic requests' outcomes are a row under Send Logic, with Clear as before.
#ifndef LEFTSTATSPANEL_H
#define LEFTSTATSPANEL_H
#include "afm/afmsimpanel.h"
#include "connections/canconnection.h"
#include <QWidget>
#include <vector>

class QLabel;
class QPlainTextEdit;
class QPushButton;
class QToolButton;

class LeftStatsPanel : public QWidget
{
    Q_OBJECT
public:
    explicit LeftStatsPanel(QWidget* parent = nullptr);

    // Call periodically (the main window's GUI tick) with the PCAN capture connection's state,
    // or nullptr when there is none ("-" everywhere). The numbers change when the connection
    // comes or goes, on Clear, and otherwise at most once every refreshMs(): each statistic's
    // count in the latest session (since Clear when that came later) and its f/s, the change of
    // the count since the previous refresh over the time measured between them.
    void updatePcan(const CANConnection::CaptureControlState* state);
    // As above at nowMs on a monotonic millisecond clock (tests).
    void updatePcan(const CANConnection::CaptureControlState* state, qint64 nowMs);
    static constexpr qint64 RefreshMs = 1000; // the default
    // Issue #15 item 7: UI Statistics Refresh in BlueV8 Settings, from the next refresh on (at least 1 ms).
    void setRefreshMs(qint64 ms) { mRefreshInterval = qMax<qint64>(1, ms); }
    qint64 refreshMs() const { return mRefreshInterval; }
    // The Clear button: the counts shown start again from 0 at the latest values given.
    void clearPcan();
    // Call periodically (the GUI tick) with AfmSimPanel::logicStats(): JS Received, Filtered, Dropped
    // and the input filter rules. Issue #15 (7559491139): the three counters change as the PCAN
    // statistics, at most once every refreshMs(), to the latest values given; the first values and a
    // run that starts or ends are shown at once. The input filter rules are shown at once.
    void updateLogic(const AfmSimPanel::LogicStats& stats);
    // As above at nowMs on a monotonic millisecond clock (tests).
    void updateLogic(const AfmSimPanel::LogicStats& stats, qint64 nowMs);
    // The PCAN group: the main window shows it above the frame table and this panel below it.
    QWidget* pcanBox() const { return mPcanBox; }

private:
    struct Metric
    {
        qint64 CANConnection::CaptureControlState::FrameStats::*field = nullptr; // null: state->received
        QLabel *count = nullptr, *rate = nullptr;
        qint64 latest = -1;   // the latest value given; -1 N/A
        qint64 previous = 0;  // at the previous refresh (0 when the session began after it)
        qint64 base = 0;      // Clear: the value it was clicked at, in this session
        qint64 rateShown = 0; // f/s on screen
    };
    void showPcan(bool available);
    void showLogicCounts(const AfmSimPanel::LogicStats& stats);
    void showLogicFilter(const AfmSimPanel::LogicStats& stats);
    QWidget* mPcanBox;
    QPushButton* mClear;
    std::vector<Metric> mMetrics;
    bool mAvailable = false;
    quint64 mSession = 0;
    qint64 mRefreshMs = -1; // the previous refresh
    qint64 mRefreshInterval = RefreshMs;
    qint64 mLogicRefreshMs = -1; // the Send Logic counters' previous refresh; -1 none yet
    bool mLogicHasRun = false, mLogicRunning = false; // as last given
    QLabel *mJsReceived, *mFiltered, *mDropped;
    QToolButton* mFilterToggle;
    QPlainTextEdit* mFilterText;
};

#endif // LEFTSTATSPANEL_H
