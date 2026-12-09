// BlueV8 issue #4 7538044052; Claude Code. Main window, left side: the PCAN driver's read
// statistics and the Send Logic counters. It shows the existing counters it is given and
// counts nothing itself (frames per second is the difference of the PCAN count over time).
#ifndef LEFTSTATSPANEL_H
#define LEFTSTATSPANEL_H
#include "afm/afmsimpanel.h"
#include "connections/canconnection.h"
#include <QWidget>
#include <deque>
#include <utility>

class QLabel;
class QPlainTextEdit;
class QToolButton;

class LeftStatsPanel : public QWidget
{
    Q_OBJECT
public:
    explicit LeftStatsPanel(QWidget* parent = nullptr);

    // Call periodically (the main window's GUI tick) with the PCAN capture connection's state,
    // or nullptr when there is none. Frames per second: the change of state->received over
    // about the last second, by the time measured between calls.
    void updatePcan(const CANConnection::CaptureControlState* state);
    // As above at nowMs on a monotonic millisecond clock (tests).
    void updatePcan(const CANConnection::CaptureControlState* state, qint64 nowMs);
    // AfmSimPanel::logicStats(): JS Received, Filtered, Dropped and the input filter rules.
    void updateLogic(const AfmSimPanel::LogicStats& stats);
    // The PCAN group: the main window shows it above the frame table and this panel below it.
    QWidget* pcanBox() const { return mPcanBox; }

private:
    QWidget* mPcanBox;
    QLabel *mPcanTotal, *mPcanRate;
    QLabel *mJsReceived, *mFiltered, *mDropped;
    QToolButton* mFilterToggle;
    QPlainTextEdit* mFilterText;
    std::deque<std::pair<qint64, quint64>> mSamples; // (ms, received), oldest at or before a second ago
};

#endif // LEFTSTATSPANEL_H
