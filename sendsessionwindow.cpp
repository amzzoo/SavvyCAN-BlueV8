#include "sendsessionwindow.h"

#include "bus_protocols/diagnosticnotes.h"
#include "connections/canconmanager.h"
#include "connections/canconnection.h"
#include "bus_protocols/diagnosticsettings.h"
#include "connections/diagnosticslog.h"
#include "connections/pcansendsink.h"

#include <QCheckBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QTimer>
#include <QVBoxLayout>

SendSessionWindow::SendSessionWindow(QWidget* parent) : QDialog(parent)
{
    setWindowTitle(tr("PCAN Send and Diagnostics Session"));
    auto* layout = new QVBoxLayout(this);

    // Issue #4 7534909702 (maintainer): one choice, no modes or confirmations. Checked (the
    // default): Start also sends what the signed JS logic sends; unchecked: Start only captures.
    mSendFrames = new QCheckBox(tr("Send frames"), this);
    mSendFrames->setObjectName(QStringLiteral("sendFrames"));
    mSendFrames->setChecked(true);
    mSendFrames->setToolTip(tr("Checked: Start captures and sends the frames of the signed JS logic (the PCAN transmits and "
                               "acknowledges frames on the bus). Unchecked: Start only captures, listen-only."));
    layout->addWidget(mSendFrames);
    // Issue #4 7533130257: the send-session settings (with the AFM and diagnostic parameters) are in
    // File > BlueV8 Settings, Send and diagnostics; a session uses the saved ones from its Start.
    auto* settings = new QPushButton(tr("Send settings (BlueV8 Settings)…"), this);
    settings->setObjectName(QStringLiteral("openSettings"));
    auto* settingsRow = new QHBoxLayout;
    settingsRow->addWidget(settings);
    settingsRow->addStretch(1);
    layout->addLayout(settingsRow);

    mConnection = new QLabel(this);
    mConnection->setWordWrap(true);
    layout->addWidget(mConnection);
    mStatus = new QLabel(this);
    mStatus->setObjectName(QStringLiteral("statusLabel"));
    mStatus->setWordWrap(true);
    mStatus->setTextInteractionFlags(Qt::TextSelectableByMouse);
    layout->addWidget(mStatus);

    connect(settings, &QPushButton::clicked, this, &SendSessionWindow::openSettings);
    mTimer = new QTimer(this);
    mTimer->setInterval(50); // the UNKNOWN watchdog; the rest is refreshed every 5th tick
    connect(mTimer, &QTimer::timeout, this, &SendSessionWindow::tick);
    mTimer->start();
    refresh();
}

SendSessionWindow::~SendSessionWindow()
{
    // Closing the window never leaves a session sending unattended.
    if (running()) stop();
    if (mLog && !mRecordFinal) {
        // The record is closed with the window: what is queued and the final line are written
        // (the writer is given a moment), then the report gets the record's last summary.
        endRecord(QStringLiteral("window closed"));
        mLog->waitFinished(mLog->closeWaitMs()); // BlueV8 Settings, default 2000 ms (issue #4 7535146172)
        saveReport();
    }
}

void SendSessionWindow::endRecord(const QString& reason)
{
    DiagnosticNotes::setSink({});
    if (mLog) mLog->finish(reason);
}

CANConnection* SendSessionWindow::sendConnection(QString* why)
{
    QList<CANConnection*> capable;
    int captureBackends = 0;
    for (CANConnection* c : CANConManager::getInstance()->getConnections()) {
        if (!c->captureControlState().supported) continue;
        ++captureBackends;
        if (c->supportsActiveLiveInput()) capable.append(c);
    }
    if (capable.size() == 1 && captureBackends == 1) return capable.first();
    if (why) {
        if (capable.isEmpty()) *why = tr("No PCAN connection that can transmit (PCAN_USBBUS1 with the official PCANBasic.dll).");
        else *why = tr("More than one PCAN connection: keep exactly one.");
    }
    return nullptr;
}

bool SendSessionWindow::running() const
{
    return mSink && !mSessionEnded;
}

bool SendSessionWindow::sendingChosen() const
{
    return mSendFrames->isChecked();
}

bool SendSessionWindow::readyToStart(QString* why) const
{
    QString reason;
    if (running() || !mRecordFinal) // the last session's records are closed first
        reason = tr("The last send session's records are still being closed; Start again in a moment.");
    else
        sendConnection(&reason);
    if (why) *why = reason;
    return reason.isEmpty();
}

void SendSessionWindow::reject()
{
    if (isWindow()) QDialog::reject(); // shown in the capture controls, Escape does not hide it
}

bool SendSessionWindow::startSession(const QString& scenario)
{
    QString why;
    if (!readyToStart(&why)) { mMessage = why; refresh(); return false; }
    CANConnection* connection = sendConnection();
    const PcanSendSink::Settings settings = PcanSendSink::Settings::load(); // File > BlueV8 Settings
    // Any valid Classic CAN frame the logic sends (no read-only list: 7534909702).
    auto sink = std::make_shared<PcanSendSink>(PcanSendSink::Mode::IsolatedBench, settings);
    sink->setScenario(scenario);
    if (!connection->startSendSession(sink)) {
        mMessage = tr("Start refused: stop any capture or simulation on this PCAN connection first.");
        refresh();
        return false;
    }
    mSink = sink;
    mConnectionUsed = connection;
    mSessionDirectory.clear();
    mSessionEnded = mStopRequested = false;
    // Issue #4 7516969432: the session's own record of its diagnostic requests and answers.
    // The handlers add to it whether or not a window shows the result; entries wait in its
    // bounded queue until the session folder is known (tick()).
    const DiagnosticSettings diagnostics = DiagnosticSettings::load(); // File > BlueV8 Settings
    mLog = std::make_shared<DiagnosticsLog>(diagnostics.recordQueue, diagnostics.recordCloseWaitMs);
    mRecordFinal = false;
    DiagnosticNotes::setSink([log = mLog](QJsonObject entry) { log->add(std::move(entry)); });
    mMessage = tr("Starting…");
    refresh();
    return true;
}

void SendSessionWindow::stop()
{
    if (!mSink) return;
    mSink->close(tr("stopped by the operator"));
    mStopRequested = true;
    if (mConnectionUsed && mConnectionUsed->captureControlState().active) mConnectionUsed->requestCaptureStop();
    refresh();
}

void SendSessionWindow::saveReport()
{
    if (!mSink || mSessionDirectory.isEmpty()) return;
    QString error;
    if (!mSink->writeReport(mSessionDirectory, &error, mLog ? mLog->summary() : QJsonObject()))
        mMessage = tr("send-session.json not written: %1").arg(error);
}

void SendSessionWindow::tick()
{
    if (mSink && !mSessionEnded) {
        if (!mConnectionUsed) {
            mSink->close(tr("connection removed"));
            mSessionEnded = true;
            endRecord(QStringLiteral("connection removed"));
        } else {
            const auto state = mConnectionUsed->captureControlState();
            if (mSessionDirectory.isEmpty() && state.active && !state.directory.isEmpty()) {
                mSessionDirectory = state.directory;
                mMessage.clear(); // "Starting…" is over
                QString error;
                if (mLog && !mLog->open(mSessionDirectory, PcanSendSink::modeName(mSink->mode()), &error))
                    mMessage = tr("diagnostics.jsonl not written: %1").arg(error);
            }
            if (mSink->markUnknownIfOverdue(state)) {
                // UNKNOWN: never resend; stop the session (Stop waits for the call to return).
                mStopRequested = true;
                mConnectionUsed->requestCaptureStop();
                saveReport();
                refresh();
            }
            if (!state.startInFlight && !state.active && !state.stopInFlight) {
                mSink->close(tr("session ended"));
                mSessionEnded = true;
                // Stop is complete: no more entries, the writer finishes the record (final line).
                endRecord(mStopRequested ? QStringLiteral("session ended after Stop") : QStringLiteral("session ended"));
                saveReport();
                refresh();
            }
        }
    }
    if (mLog && !mRecordFinal && mSessionEnded && mLog->finished()) {
        // diagnostics.jsonl is closed: the report gets the record's last summary, and the
        // folder can be checked and packed (with its TRC files, see AcceptancePanel).
        mRecordFinal = true;
        saveReport();
        if (!mSessionDirectory.isEmpty()) emit sessionRecorded(mSessionDirectory);
        refresh();
    }
    if (++mTicks % 5 == 0) {
        if ((mTicks % 20) == 0 && running()) saveReport(); // about once a second while running
        refresh();
    }
}

void SendSessionWindow::refresh()
{
    QString why;
    CANConnection* connection = running() ? mConnectionUsed.data() : sendConnection(&why);
    mConnection->setText(connection ? tr("Connection: %1").arg(connection->getPort()) : why);
    mSendFrames->setEnabled(!running());
    QString text;
    if (mSink) {
        const auto c = mSink->counters();
        text = tr("%1 (%2)\nAccepted %3 (after retry %4), retries %5, failed %6, not sent %7, UNKNOWN %8 "
                  "(late accepted %9, late failed %10)\nRefused %11, queue full %12, rate limited %13\nLast: %14")
                   .arg(mSessionEnded ? tr("Session ended") : mStopRequested ? tr("Stopping") : tr("Sending enabled"),
                        PcanSendSink::modeName(mSink->mode()))
                   .arg(c.accepted).arg(c.acceptedAfterRetry).arg(c.retries).arg(c.failed).arg(c.notSent).arg(c.unknown)
                   .arg(c.lateAccepted).arg(c.lateFailed).arg(c.rejected).arg(c.queueFull).arg(c.rateLimited)
                   .arg(c.lastResult.isEmpty() ? tr("—") : c.lastResult);
        text += tr("\nReceived %1 (not delivered: %2)").arg(c.received).arg(c.receiveDropped);
        text += tr("\nAdmission limit: %1 frames/s, at most %2 at once").arg(mSink->effectiveRate()).arg(mSink->effectiveBurst());
        if (!c.lastRejection.isEmpty()) text += tr("\nLast refused: %1").arg(c.lastRejection);
        if (!mSessionDirectory.isEmpty()) text += tr("\nRecord: %1/send-session.json").arg(mSessionDirectory);
        if (mLog) {
            // Shown so a record that is not complete is never mistaken for a complete one.
            const auto d = mLog->counters();
            if (d.opened)
                text += tr("\nDiagnostics record: diagnostics.jsonl, %1 entries written%2%3%4")
                            .arg(d.written)
                            .arg(d.dropped ? tr(", %1 NOT recorded (queue full)").arg(d.dropped) : QString(),
                                 d.writeFailed ? tr(", WRITE FAILED: %1 (%2 lost)").arg(d.error).arg(d.lost) : QString(),
                                 d.finished ? tr(", closed") : QString());
            else if (d.writeFailed)
                text += tr("\nDiagnostics record NOT written: %1").arg(d.error);
        }
    }
    if (!mMessage.isEmpty())
        text = mMessage + (text.isEmpty() ? QString() : QStringLiteral("\n") + text);
    mStatus->setText(text);
}
