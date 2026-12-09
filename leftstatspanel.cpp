// BlueV8 issue #4 7538044052; Claude Code. See leftstatspanel.h.
#include "leftstatspanel.h"
#include <QFormLayout>
#include <QGroupBox>
#include <QLabel>
#include <QPlainTextEdit>
#include <QToolButton>
#include <QVBoxLayout>
#include <chrono>

namespace {
QLabel* valueLabel(const QString& name, QWidget* parent)
{
    auto* label = new QLabel(parent);
    label->setObjectName(name);
    label->setTextInteractionFlags(Qt::TextSelectableByMouse);
    return label;
}
}

LeftStatsPanel::LeftStatsPanel(QWidget* parent) : QWidget(parent)
{
    setObjectName(QStringLiteral("leftStatsPanel"));
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);

    auto* pcan = new QGroupBox(tr("PCAN"), this);
    auto* pcanForm = new QFormLayout(pcan);
    mPcanTotal = valueLabel(QStringLiteral("pcanFramesRead"), pcan);
    mPcanRate = valueLabel(QStringLiteral("pcanFramesPerSecond"), pcan);
    mPcanTotal->setToolTip(tr("Frames the PCAN driver delivered in the latest capture session"));
    mPcanRate->setToolTip(tr("Frames read from the PCAN driver per second, over about the last second"));
    pcanForm->addRow(tr("Frames read:"), mPcanTotal);
    pcanForm->addRow(tr("Frames per second:"), mPcanRate);
    mPcanBox = pcan;
    layout->addWidget(pcan);

    auto* logic = new QGroupBox(tr("Send Logic"), this);
    auto* logicLayout = new QVBoxLayout(logic);
    auto* logicForm = new QFormLayout;
    mJsReceived = valueLabel(QStringLiteral("logicJsReceived"), logic);
    mFiltered = valueLabel(QStringLiteral("logicFiltered"), logic);
    mDropped = valueLabel(QStringLiteral("logicDropped"), logic);
    mJsReceived->setToolTip(tr("Frames given to onFrame, after the input filter"));
    mFiltered->setToolTip(tr("Frames the input filter kept from onFrame"));
    mDropped->setToolTip(tr("Frames lost because the logic's input queue was full"));
    logicForm->addRow(tr("JS Received:"), mJsReceived);
    logicForm->addRow(tr("Filtered:"), mFiltered);
    logicForm->addRow(tr("Dropped:"), mDropped);
    logicLayout->addLayout(logicForm);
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
    logicLayout->addWidget(mFilterToggle);
    logicLayout->addWidget(mFilterText);
    layout->addWidget(logic);

    updatePcan(nullptr);
    updateLogic({});
}

void LeftStatsPanel::updatePcan(const CANConnection::CaptureControlState* state)
{
    using namespace std::chrono;
    updatePcan(state, duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count());
}

void LeftStatsPanel::updatePcan(const CANConnection::CaptureControlState* state, qint64 nowMs)
{
    if (!state || !state->supported) {
        mSamples.clear();
        mPcanTotal->setText(QStringLiteral("-"));
        mPcanRate->setText(QStringLiteral("-"));
        return;
    }
    const quint64 received = state->received;
    if (!mSamples.empty() && received < mSamples.back().second) {
        // A new session started its count again at 0: what it has read came after the last sample.
        const qint64 last = mSamples.back().first;
        mSamples.clear();
        mSamples.emplace_back(last, 0);
    }
    if (!mSamples.empty() && mSamples.back().first == nowMs) mSamples.pop_back(); // the newer count
    mSamples.emplace_back(nowMs, received);
    while (mSamples.size() > 2 && mSamples[1].first <= nowMs - 1000) mSamples.pop_front();
    const auto& first = mSamples.front();
    const qint64 span = nowMs - first.first;
    const quint64 rate = span > 0 ? quint64(qRound64(double(received - first.second) * 1000.0 / double(span))) : 0;
    mPcanTotal->setText(QString::number(received));
    mPcanRate->setText(QString::number(rate));
}

void LeftStatsPanel::updateLogic(const AfmSimPanel::LogicStats& stats)
{
    mJsReceived->setText(QString::number(stats.jsReceived));
    mFiltered->setText(QString::number(stats.filtered));
    mDropped->setText(QString::number(stats.dropped));
    // Issue #4 7538044052: Dropped above 0 is shown in red.
    const QString style = stats.dropped > 0 ? QStringLiteral("color: #c62828; font-weight: bold;") : QString();
    if (mDropped->styleSheet() != style) mDropped->setStyleSheet(style);
    QString text;
    if (!stats.hasRun) text = tr("No run yet.");
    else if (stats.inputFilter.isEmpty())
        text = stats.running ? tr("The run has not loaded the logic yet.") : tr("The last run did not load the logic.");
    else text = (stats.running ? tr("Current run:") : tr("Last run:")) + QLatin1Char('\n') + stats.inputFilter;
    if (mFilterText->toPlainText() != text) mFilterText->setPlainText(text);
}
