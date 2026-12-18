#include "sendsessionwindow.h"

#include "bus_protocols/diagnosticnotes.h"
#include "connections/canconmanager.h"
#include "connections/canconnection.h"
#include "bus_protocols/diagnosticsettings.h"
#include "connections/jsonllog.h"
#include "connections/capturenaming.h"
#include "connections/pcansendsink.h"

#include <QCheckBox>
#include <QHBoxLayout>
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
                               "acknowledges frames on the bus). Unchecked: Start only captures, listen-only unless "
                               "Listen-Only beside it is unchecked."));
    // savvycan-cap#4 17:13: a row of its own; the main window puts Listen-Only beside it.
    auto* sendRow = new QHBoxLayout;
    sendRow->addWidget(mSendFrames);
    sendRow->addStretch(1);
    layout->addLayout(sendRow);
    // Issue #4 7533130257: the send-session settings (with the AFM and diagnostic parameters) are in
    // File > BlueV8 Settings, Send and diagnostics; a session uses the saved ones from its Start.
    // savvycan-cap#4 7836375586: the main window puts Restart beside it; the text is short so the row
    // stays within the right panel's width (issue #23 7803651042).
    auto* settings = new QPushButton(tr("Send settings…"), this);
    settings->setObjectName(QStringLiteral("openSettings"));
    settings->setToolTip(tr("File > BlueV8 Settings, Send and diagnostics"));
    auto* settingsRow = new QHBoxLayout;
    settingsRow->addWidget(settings);
    settingsRow->addStretch(1);
    layout->addLayout(settingsRow);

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
        // The records are closed with the window: what is queued and the final lines are written
        // (each writer is given the close wait), diagnostics.jsonl first, so send-session.jsonl
        // gets its last summary.
        endRecord(QStringLiteral("window closed"));
        mLog->waitFinished(mLog->closeWaitMs()); // BlueV8 Settings, default 2000 ms, at most 30 s (issue #4 7536403933)
        finishSendRecord();
        mSink->record().waitFinished(mLog->closeWaitMs());
        if (mConnectionUsed) mConnectionUsed->releaseSessionFolder(mSink); // issue #4 7540360218
    }
}

void SendSessionWindow::openRecords(const QString& directory)
{
    mSessionDirectory = directory;
    mMessage.clear(); // "Starting…" is over
    mRecordOpenFailed = false;
    QString error;
    if (!mSink->openRecord(mSessionDirectory, &error)) {
        mMessage = tr("send-session.jsonl not written: %1").arg(error);
        mRecordOpenFailed = true;
    }
    if (mLog && !mLog->open(mSessionDirectory, DiagnosticsRecord::header(PcanSendSink::modeName(mSink->mode())), &error)) {
        mMessage += (mMessage.isEmpty() ? QString() : QStringLiteral("\n")) + tr("diagnostics.jsonl not written: %1").arg(error);
        mRecordOpenFailed = true;
    }
}

void SendSessionWindow::endRecord(const QString& reason)
{
    DiagnosticNotes::setSink({});
    mEndReason = reason;
    if (mLog) mLog->finish(reason);
}

void SendSessionWindow::finishSendRecord()
{
    if (mSink) mSink->finishRecord(mEndReason, mLog ? mLog->summary() : QJsonObject()); // once; later calls do nothing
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

bool SendSessionWindow::exitWaits() const
{
    if (running()) return true;
    if (!mSessionEnded || !mEnded.isValid()) return false; // no session, or one that never ran
    // A writer stuck in the disk or a folder not renamed: not waited for longer (the window's close
    // then waits for the records as before, and the folder keeps its name at Start).
    const qint64 wait = qMax(mLog ? mLog->closeWaitMs() : 0, JsonlLog::DefaultCloseWaitMs);
    if (mEnded.elapsed() >= 3 * wait) return false;
    if (!mRecordFinal) return true;
    return mConnectionUsed && !mSessionDirectory.isEmpty() && CaptureNaming::renamePending(mSessionDirectory);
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
    const DiagnosticSettings diagnostics = DiagnosticSettings::load();      // File > BlueV8 Settings
    // Any valid Classic CAN frame the logic sends (no read-only list: 7534909702).
    auto sink = std::make_shared<PcanSendSink>(PcanSendSink::Mode::IsolatedBench, settings, diagnostics.recordCloseWaitMs);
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
    mLog = std::make_shared<JsonlLog>(DiagnosticsRecord::fileName(), diagnostics.recordQueue, diagnostics.recordCloseWaitMs);
    mEndReason.clear();
    mRecordFinal = false;
    DiagnosticNotes::setSink([log = mLog](QJsonObject entry) { log->add(std::move(entry)); });
    mMessage = tr("Starting…");
    mRecordOpenFailed = false; // a new session, its records not opened yet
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

void SendSessionWindow::tick()
{
    if (mSink && !mSessionEnded) {
        if (!mConnectionUsed) {
            mSink->close(tr("connection removed"));
            mSessionEnded = true;
            mEnded.start();
            endRecord(QStringLiteral("connection removed"));
        } else {
            const auto state = mConnectionUsed->captureControlState();
            if (mSessionDirectory.isEmpty() && state.active && !state.directory.isEmpty()) openRecords(state.directory);
            if (mSink->markUnknownIfOverdue(state)) {
                // UNKNOWN: never resend; stop the session (Stop waits for the call to return).
                mStopRequested = true;
                mConnectionUsed->requestCaptureStop();
                refresh();
            }
            if (!state.startInFlight && !state.active && !state.stopInFlight) {
                // Issue #19 item 6: started and ended between two ticks (a fault at once, a busy GUI
                // thread): its records still go in its folder, with what was queued for them.
                if (mSessionDirectory.isEmpty() && !mSink->sessionFolder().isEmpty())
                    openRecords(CaptureNaming::currentPath(mSink->sessionFolder()));
                mSink->close(tr("session ended"));
                mSessionEnded = true;
                mEnded.start();
                // Stop is complete: no more entries, the writer finishes the record (final line).
                endRecord(mStopRequested ? QStringLiteral("session ended after Stop") : QStringLiteral("session ended"));
                refresh();
            }
        }
    }
    if (mLog && !mRecordFinal && mSessionEnded && mLog->finished()) {
        // diagnostics.jsonl is closed: send-session.jsonl gets its summary on its final line;
        // once that is written the folder can be checked and packed (with its TRC files, see
        // CaptureSessionsPanel).
        finishSendRecord();
        if (mSink->record().finished()) {
            mRecordFinal = true;
            // Issue #4 7540360218: the folder may now get its name after Stop; the panel finds it
            // there (CaptureNaming::currentPath) once it is renamed.
            if (mConnectionUsed) mConnectionUsed->releaseSessionFolder(mSink);
            if (!mSessionDirectory.isEmpty()) emit sessionRecorded(mSessionDirectory);
            refresh();
        }
    }
    if (++mTicks % 5 == 0) refresh();
}

void SendSessionWindow::refresh()
{
    mSendFrames->setEnabled(!running());
    QString text;
    bool problem = mRecordOpenFailed;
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
        if (!mSessionDirectory.isEmpty()) text += tr("\nRecords in: %1").arg(mSessionDirectory);
        // Shown so a record that is not complete is never mistaken for a complete one (a full
        // queue drops entries and says how many: issue #4 7536403933).
        const auto describe = [this, &problem](const QString& title, const JsonlLog& log) {
            const auto d = log.counters();
            problem = problem || d.dropped || d.writeFailed;
            if (d.opened)
                return tr("\n%1: %2, %3 entries written%4%5%6")
                    .arg(title, log.fileName())
                    .arg(d.written)
                    .arg(d.dropped ? tr(", %1 NOT recorded (queue full)").arg(d.dropped) : QString(),
                         d.writeFailed ? tr(", WRITE FAILED: %1 (%2 lost)").arg(d.error).arg(d.lost) : QString(),
                         d.finished ? tr(", closed") : QString());
            return d.writeFailed ? tr("\n%1 NOT written: %2").arg(title, d.error) : QString();
        };
        text += describe(tr("Send record"), mSink->record());
        if (mLog) text += describe(tr("Diagnostics record"), *mLog);
    }
    if (!mMessage.isEmpty())
        text = mMessage + (text.isEmpty() ? QString() : QStringLiteral("\n") + text);
    mStatusText = text;
    mRecordProblem = problem;
}
