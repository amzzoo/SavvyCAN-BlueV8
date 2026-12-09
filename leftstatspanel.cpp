// BlueV8 issue #4 7538044052; Claude Code. See leftstatspanel.h.
#include "leftstatspanel.h"
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QToolButton>
#include <QVBoxLayout>

#include <chrono>
#include <utility>

namespace {
QLabel* valueLabel(const QString& name, QWidget* parent)
{
    auto* label = new QLabel(parent);
    label->setObjectName(name);
    label->setTextInteractionFlags(Qt::TextSelectableByMouse);
    return label;
}

using Stats = CANConnection::CaptureControlState::FrameStats;
// Issue #4 7552123787 item 5: the PCAN statistics in screen order; the first is the existing
// Frames read (state->received). Issue #17: the send confirmation counts in a third column of the
// box, so it is no taller. Issue #18: two parts, what is read and what is sent. The box shows the
// diagnostic frames read (requests and answers apart); the diagnostic frames sent and the Send
// Logic requests' outcomes are under Send Logic, one row (Place::Logic).
enum class Place { Left, Middle, Right, Logic };
struct MetricDef
{
    const char *object, *name, *tip;
    qint64 Stats::*field;
    Place place;
};
const MetricDef metricDefs[] = {
    {"pcanFramesRead", QT_TRANSLATE_NOOP("LeftStatsPanel", "Frames read"),
     QT_TRANSLATE_NOOP("LeftStatsPanel", "Frames the PCAN driver delivered in the latest capture session"), nullptr, Place::Left},
    {"pcanDiagnosticRequestRx", QT_TRANSLATE_NOOP("LeftStatsPanel", "Diagnostic"),
     QT_TRANSLATE_NOOP("LeftStatsPanel", "Diagnostic request frames read from the bus (0x7DF, 0x7E0-0x7E7, 0x18DBxxxx, 0x18DAxxxx "
                                         "except 0x18DAF1xx). The frames this program sends are not read: see Diagnostic Tx under Send Logic"),
     &Stats::diagnosticRequestRx, Place::Left},
    {"pcanDiagnosticResponseRx", QT_TRANSLATE_NOOP("LeftStatsPanel", "Diagnostic Response"),
     QT_TRANSLATE_NOOP("LeftStatsPanel", "Diagnostic answer frames read from the bus (0x7E8-0x7EF, 0x18DAF1xx), to any tester"),
     &Stats::diagnosticResponseRx, Place::Left},
    {"pcanRemote", QT_TRANSLATE_NOOP("LeftStatsPanel", "Remote"),
     QT_TRANSLATE_NOOP("LeftStatsPanel", "Remote request (RTR) frames read"), &Stats::remote, Place::Left},
    {"pcanError", QT_TRANSLATE_NOOP("LeftStatsPanel", "Error"),
     QT_TRANSLATE_NOOP("LeftStatsPanel", "CAN error frames read"), &Stats::error, Place::Left},
    {"pcanOverload", QT_TRANSLATE_NOOP("LeftStatsPanel", "Overload"),
     QT_TRANSLATE_NOOP("LeftStatsPanel", "Overload frames (N/A: the PCAN-Basic driver does not report them)"), &Stats::overload, Place::Left},
    {"pcanEcho", QT_TRANSLATE_NOOP("LeftStatsPanel", "Echo"),
     QT_TRANSLATE_NOOP("LeftStatsPanel", "Echo frames (copies of sent frames) the driver delivered"), &Stats::echo, Place::Left},
    {"pcanInvalid", QT_TRANSLATE_NOOP("LeftStatsPanel", "Invalid"),
     QT_TRANSLATE_NOOP("LeftStatsPanel", "Frames refused as not Classic CAN (CAN FD, too long, an ID out of range, an echo in a passive session)"),
     &Stats::invalid, Place::Middle},
    {"pcanStatus", QT_TRANSLATE_NOOP("LeftStatsPanel", "PCAN Status"),
     QT_TRANSLATE_NOOP("LeftStatsPanel", "PCAN status frames (bus state) read"), &Stats::status, Place::Middle},
    {"pcanOverrun", QT_TRANSLATE_NOOP("LeftStatsPanel", "Overrun"),
     QT_TRANSLATE_NOOP("LeftStatsPanel", "Reads that reported a receive overrun (PCAN_ERROR_OVERRUN)"), &Stats::overrun, Place::Middle},
    {"pcanQueueOverrun", QT_TRANSLATE_NOOP("LeftStatsPanel", "Queue Overrun"),
     QT_TRANSLATE_NOOP("LeftStatsPanel", "Reads that reported a receive queue overrun (PCAN_ERROR_QOVERRUN)"), &Stats::queueOverrun, Place::Middle},
    {"pcanReadError", QT_TRANSLATE_NOOP("LeftStatsPanel", "Read Error"),
     QT_TRANSLATE_NOOP("LeftStatsPanel", "CAN_Read calls that returned an error status"), &Stats::readError, Place::Middle},
    {"pcanWriteError", QT_TRANSLATE_NOOP("LeftStatsPanel", "Write Error"),
     QT_TRANSLATE_NOOP("LeftStatsPanel", "CAN_Write calls that returned an error status"), &Stats::writeError, Place::Middle},
    // Issue #17 (a PCAN send session)
    {"pcanTxAccepted", QT_TRANSLATE_NOOP("LeftStatsPanel", "TX Accepted"),
     QT_TRANSLATE_NOOP("LeftStatsPanel", "Frames the driver took for sending (CAN_Write returned OK)"),
     &Stats::txAccepted, Place::Right},
    {"pcanTxConfirmed", QT_TRANSLATE_NOOP("LeftStatsPanel", "TX Confirmed"),
     QT_TRANSLATE_NOOP("LeftStatsPanel", "Frames taken for sending whose echo came back from the driver: sent on the bus"),
     &Stats::txConfirmed, Place::Right},
    // Issue #18: under Send Logic.
    {"pcanDiagnosticTx", QT_TRANSLATE_NOOP("LeftStatsPanel", "Diagnostic Tx"),
     QT_TRANSLATE_NOOP("LeftStatsPanel", "Frames with a diagnostic CAN ID the driver took for sending (0x7DF, 0x7E0-0x7EF, "
                                         "0x18DAxxxx, 0x18DBxxxx)"), &Stats::diagnosticTx, Place::Logic},
    {"pcanDiagnosticResponse", QT_TRANSLATE_NOOP("LeftStatsPanel", "Diagnostic Response"),
     QT_TRANSLATE_NOOP("LeftStatsPanel", "Send Logic diagnostic requests (isotp/uds) that got their answer"),
     &Stats::diagnosticResponse, Place::Logic},
    {"pcanDiagnosticTimeout", QT_TRANSLATE_NOOP("LeftStatsPanel", "Diagnostic Timeout"),
     QT_TRANSLATE_NOOP("LeftStatsPanel", "Send Logic diagnostic requests confirmed sent on the bus that got no answer within the "
                                         "ISO-TP response window, each attempt (sent again up to Diagnostic attempts in all)"),
     &Stats::diagnosticTimeout, Place::Logic},
};
}

LeftStatsPanel::LeftStatsPanel(QWidget* parent) : QWidget(parent)
{
    setObjectName(QStringLiteral("leftStatsPanel"));
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);

    auto* pcan = new QGroupBox(tr("PCAN"), this);
    auto* grid = new QGridLayout(pcan);
    grid->setHorizontalSpacing(8);
    grid->setVerticalSpacing(2);
    for (int half : {0, 4, 8}) {
        auto* count = new QLabel(tr("Count"), pcan);
        auto* rate = new QLabel(tr("f/s"), pcan); // issue #4 7552123787 item 4: was "Frames per second"
        count->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        rate->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        grid->addWidget(count, 0, half + 1);
        grid->addWidget(rate, 0, half + 2);
    }
    grid->setColumnMinimumWidth(3, 12);
    grid->setColumnMinimumWidth(7, 12);
    auto* logic = new QGroupBox(tr("Send Logic"), this);
    auto* logicLayout = new QVBoxLayout(logic);
    auto* logicDiagnostics = new QHBoxLayout; // issue #18: the diagnostic frames sent, one row
    int rows[3] = {0, 0, 0}, bottomLeft = 0;
    for (const MetricDef& def : metricDefs) {
        QWidget* box = def.place == Place::Logic ? static_cast<QWidget*>(logic) : pcan;
        Metric metric;
        metric.field = def.field;
        const QString object = QString::fromLatin1(def.object);
        metric.count = valueLabel(object, box);
        // The existing name of the Frames read rate stays.
        metric.rate = valueLabel(def.field ? object + QStringLiteral("Rate") : QStringLiteral("pcanFramesPerSecond"), box);
        const QString name = tr(def.name);
        metric.count->setToolTip(tr(def.tip));
        metric.rate->setToolTip(tr("%1 per second, over the last second").arg(name));
        metric.count->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        metric.rate->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        auto* label = new QLabel(name + QLatin1Char(':'), box);
        label->setToolTip(metric.count->toolTip());
        if (def.place == Place::Logic) {
            auto* unit = new QLabel(tr("f/s"), logic);
            unit->setToolTip(metric.rate->toolTip());
            logicDiagnostics->addWidget(label);
            logicDiagnostics->addWidget(metric.count);
            logicDiagnostics->addSpacing(8);
            logicDiagnostics->addWidget(metric.rate);
            logicDiagnostics->addWidget(unit);
            logicDiagnostics->addSpacing(24);
        } else {
            const int group = int(def.place), row = ++rows[group], column = 4 * group;
            grid->addWidget(label, row, column);
            grid->addWidget(metric.count, row, column + 1);
            grid->addWidget(metric.rate, row, column + 2);
            if (group == 0) bottomLeft = row;
        }
        mMetrics.push_back(metric);
    }
    logicDiagnostics->addStretch(1);
    // Issue #4 7552123787 item 7.
    mClear = new QPushButton(tr("Clear"), pcan);
    mClear->setObjectName(QStringLiteral("pcanStatsClear"));
    mClear->setToolTip(tr("Start the counts shown here and the diagnostic counts under Send Logic from 0. The "
                          "connection's own counters, the session records, acceptance and logs do not change."));
    grid->addWidget(mClear, bottomLeft, 4, 1, 3, Qt::AlignRight);
    connect(mClear, &QPushButton::clicked, this, &LeftStatsPanel::clearPcan);
    mPcanBox = pcan;
    layout->addWidget(pcan);

    mJsReceived = valueLabel(QStringLiteral("logicJsReceived"), logic);
    mFiltered = valueLabel(QStringLiteral("logicFiltered"), logic);
    mDropped = valueLabel(QStringLiteral("logicDropped"), logic);
    mJsReceived->setToolTip(tr("Frames given to onFrame, after the input filter"));
    mFiltered->setToolTip(tr("Frames the input filter kept from onFrame"));
    mDropped->setToolTip(tr("Frames lost because the logic's input queue was full"));
    // Collapsed by default; the rules are shown, never edited.
    mFilterToggle = new QToolButton(logic);
    mFilterToggle->setObjectName(QStringLiteral("inputFilterDetailsToggle"));
    mFilterToggle->setText(tr("Input Filter Details"));
    mFilterToggle->setCheckable(true);
    mFilterToggle->setChecked(false);
    mFilterToggle->setAutoRaise(true);
    mFilterToggle->setArrowType(Qt::RightArrow);
    mFilterToggle->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    mFilterText = new QPlainTextEdit(logic);
    mFilterText->setObjectName(QStringLiteral("inputFilterDetails"));
    mFilterText->setReadOnly(true);
    mFilterText->setUndoRedoEnabled(false);
    mFilterText->setMaximumHeight(mFilterText->fontMetrics().lineSpacing() * 6);
    mFilterText->setVisible(false);
    connect(mFilterToggle, &QToolButton::toggled, this, [this](bool open) {
        mFilterToggle->setArrowType(open ? Qt::DownArrow : Qt::RightArrow);
        mFilterText->setVisible(open);
    });
    // Issue #15 item 4: the counters and the Input Filter Details button on one row, so the frame table
    // above can be taller.
    auto* logicRow = new QHBoxLayout;
    for (const auto& [name, value] : {std::pair{tr("JS Received:"), mJsReceived}, std::pair{tr("Filtered:"), mFiltered},
                                      std::pair{tr("Dropped:"), mDropped}}) {
        auto* label = new QLabel(name, logic);
        label->setBuddy(value);
        logicRow->addWidget(label);
        logicRow->addWidget(value);
        logicRow->addSpacing(24);
    }
    logicRow->addStretch(1);
    logicRow->addWidget(mFilterToggle);
    logicLayout->addLayout(logicRow);
    logicLayout->addLayout(logicDiagnostics);
    logicLayout->addWidget(mFilterText);
    layout->addWidget(logic);

    updatePcan(nullptr);
    showLogicCounts({});
    showLogicFilter({});
}

void LeftStatsPanel::updatePcan(const CANConnection::CaptureControlState* state)
{
    using namespace std::chrono;
    updatePcan(state, duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count());
}

void LeftStatsPanel::updatePcan(const CANConnection::CaptureControlState* state, qint64 nowMs)
{
    if (!state || !state->supported) {
        mAvailable = false;
        mRefreshMs = -1;
        for (auto& m : mMetrics) m = Metric{m.field, m.count, m.rate};
        showPcan(false);
        return;
    }
    // A new session counts from 0 again: everything it counted came after the previous refresh
    // and after any Clear. Known by its counters' session, or (backends without one) a count
    // that went down.
    bool newSession = mAvailable && state->stats.session != mSession;
    std::vector<qint64> values;
    values.reserve(mMetrics.size());
    for (const auto& m : mMetrics) {
        const qint64 value = m.field ? state->stats.*m.field : qint64(state->received);
        if (mAvailable && value >= 0 && value < m.latest) newSession = true;
        values.push_back(value);
    }
    mSession = state->stats.session;
    for (size_t i = 0; i < mMetrics.size(); ++i) {
        auto& m = mMetrics[i];
        if (newSession) m.previous = m.base = 0;
        m.latest = values[i];
    }
    if (!mAvailable) { // the first values: counts now, f/s from the next refresh on
        mAvailable = true;
        for (auto& m : mMetrics) { m.previous = qMax<qint64>(m.latest, 0); m.rateShown = 0; }
        mRefreshMs = nowMs;
        showPcan(true);
        return;
    }
    if (nowMs - mRefreshMs < mRefreshInterval) return;
    const double span = double(nowMs - mRefreshMs);
    for (auto& m : mMetrics) {
        if (m.latest < 0) continue;
        m.rateShown = qRound64(double(m.latest - m.previous) * 1000.0 / span);
        m.previous = m.latest;
    }
    mRefreshMs = nowMs;
    showPcan(true);
}

void LeftStatsPanel::clearPcan()
{
    for (auto& m : mMetrics) if (m.latest >= 0) m.base = m.latest;
    if (mAvailable) showPcan(true);
}

void LeftStatsPanel::showPcan(bool available)
{
    for (const auto& m : mMetrics) {
        if (!available) {
            m.count->setText(QStringLiteral("-"));
            m.rate->setText(QStringLiteral("-"));
        } else if (m.latest < 0) { // the driver cannot report it: never a made-up 0
            m.count->setText(tr("N/A"));
            m.rate->setText(tr("N/A"));
        } else {
            m.count->setText(QString::number(m.latest - m.base));
            m.rate->setText(QString::number(m.rateShown));
        }
    }
}

void LeftStatsPanel::updateLogic(const AfmSimPanel::LogicStats& stats)
{
    using namespace std::chrono;
    updateLogic(stats, duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count());
}

void LeftStatsPanel::updateLogic(const AfmSimPanel::LogicStats& stats, qint64 nowMs)
{
    // Issue #15 (7559491139): as the PCAN statistics (updatePcan), on the same UI Statistics Refresh.
    // The counters only grow during a run and are read whole each time, so a refresh shows every
    // frame counted until then; a run that starts (from 0) or ends is shown at once, as a PCAN
    // connection that comes or goes.
    const bool runChanged = stats.hasRun != mLogicHasRun || stats.running != mLogicRunning;
    mLogicHasRun = stats.hasRun;
    mLogicRunning = stats.running;
    if (mLogicRefreshMs < 0 || runChanged || nowMs - mLogicRefreshMs >= mRefreshInterval) {
        mLogicRefreshMs = nowMs;
        showLogicCounts(stats);
    }
    showLogicFilter(stats);
}

void LeftStatsPanel::showLogicCounts(const AfmSimPanel::LogicStats& stats)
{
    mJsReceived->setText(QString::number(stats.jsReceived));
    mFiltered->setText(QString::number(stats.filtered));
    mDropped->setText(QString::number(stats.dropped));
    // Issue #4 7538044052: Dropped above 0 is shown in red.
    const QString style = stats.dropped > 0 ? QStringLiteral("color: #c62828; font-weight: bold;") : QString();
    if (mDropped->styleSheet() != style) mDropped->setStyleSheet(style);
}

void LeftStatsPanel::showLogicFilter(const AfmSimPanel::LogicStats& stats)
{
    QString text;
    if (!stats.hasRun) text = tr("No run yet.");
    else if (stats.inputFilter.isEmpty())
        text = stats.running ? tr("The run has not loaded the logic yet.") : tr("The last run did not load the logic.");
    else text = (stats.running ? tr("Current run:") : tr("Last run:")) + QLatin1Char('\n') + stats.inputFilter;
    if (mFilterText->toPlainText() != text) mFilterText->setPlainText(text);
}
