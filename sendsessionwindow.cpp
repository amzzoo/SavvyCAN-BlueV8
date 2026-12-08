#include "sendsessionwindow.h"

#include "afm/afmrunsettings.h"
#include "bus_protocols/diagnosticnotes.h"
#include "bus_protocols/diagnosticsettings.h"
#include "connections/canconmanager.h"
#include "connections/canconnection.h"
#include "connections/diagnosticslog.h"
#include "connections/pcansendsink.h"

#include <QButtonGroup>
#include <QCheckBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QRadioButton>
#include <QSpinBox>
#include <QTimer>
#include <QVBoxLayout>

namespace {
QSpinBox* spin(QWidget* parent, const char* name, int minimum, int maximum, int value, const QString& suffix,
               const QString& help)
{
    auto* box = new QSpinBox(parent);
    box->setObjectName(QLatin1String(name));
    box->setRange(minimum, maximum);
    box->setValue(value);
    box->setSuffix(suffix);
    box->setToolTip(help);
    return box;
}

QLabel* heading(QWidget* parent, const QString& text)
{
    auto* label = new QLabel(text, parent);
    QFont font = label->font();
    font.setBold(true);
    label->setFont(font);
    return label;
}

QCheckBox* check(QWidget* parent, const char* name, const QString& text)
{
    auto* box = new QCheckBox(text, parent);
    box->setObjectName(QLatin1String(name));
    return box;
}
} // namespace

SendSessionWindow::SendSessionWindow(QWidget* parent) : QDialog(parent)
{
    setWindowTitle(tr("PCAN Send and Diagnostics Session"));
    auto* layout = new QVBoxLayout(this);

    auto* modes = new QGroupBox(tr("Mode"), this);
    auto* modeLayout = new QVBoxLayout(modes);
    mPassive = new QRadioButton(tr("Passive capture (default): listen-only, nothing is sent"), modes);
    mPassive->setObjectName(QStringLiteral("modePassive"));
    mBench = new QRadioButton(tr("Isolated bench: raw frames and diagnostic requests, NOT on a vehicle"), modes);
    mBench->setObjectName(QStringLiteral("modeBench"));
    mVehicle = new QRadioButton(tr("Vehicle diagnostics: authorized, read-only requests only"), modes);
    mVehicle->setObjectName(QStringLiteral("modeVehicle"));
    auto* group = new QButtonGroup(this);
    for (auto* b : {mPassive, mBench, mVehicle}) { group->addButton(b); modeLayout->addWidget(b); }
    mPassive->setChecked(true);
    mRisk = new QLabel(modes);
    mRisk->setWordWrap(true);
    modeLayout->addWidget(mRisk);
    mConfirmBench = check(modes, "confirmBench", tr("This PCAN is connected to an isolated bench, not to a vehicle"));
    mConfirmAuthorized = check(modes, "confirmAuthorized", tr("I am authorized by the vehicle's owner to run diagnostics on it"));
    mConfirmStationary = check(modes, "confirmStationary",
                               tr("The vehicle is stationary and secured (parked, parking brake on), not being driven"));
    mConfirmRisk = check(modes, "confirmRisk",
                         tr("I understand the PCAN now transmits and acknowledges frames on this bus, and I will Stop at "
                            "anything unexpected"));
    for (auto* b : {mConfirmBench, mConfirmAuthorized, mConfirmStationary, mConfirmRisk}) modeLayout->addWidget(b);
    layout->addWidget(modes);

    auto* advanced = new QGroupBox(tr("Advanced send settings (apply at the next Start)"), this);
    auto* advancedLayout = new QVBoxLayout(advanced);
    auto* columns = new QHBoxLayout;
    advancedLayout->addLayout(columns);
    auto* form = new QFormLayout;
    columns->addLayout(form);
    form->addRow(heading(advanced, tr("Send session (saved at its Start)")));
    const PcanSendSink::Settings d;
    using S = PcanSendSink::Settings;
    mRetries = spin(advanced, "retries", S::MinRetries, S::MaxRetries, d.retries, QString(),
                    tr("Extra CAN_Write calls, only when the driver reports its transmit queue or buffer full (the frame "
                       "was not taken). Default %1, range %2-%3. Any other error stops the session; a call that does "
                       "not return is UNKNOWN and is never resent.").arg(d.retries).arg(S::MinRetries).arg(S::MaxRetries));
    mBackoff = spin(advanced, "backoffMs", S::MinBackoffMs, S::MaxBackoffMs, d.backoffMs, tr(" ms"),
                    tr("Wait before each retry. Default %1 ms, range %2-%3 ms.").arg(d.backoffMs).arg(S::MinBackoffMs).arg(S::MaxBackoffMs));
    mTimeout = spin(advanced, "writeTimeoutMs", S::MinWriteTimeoutMs, S::MaxWriteTimeoutMs, d.writeTimeoutMs, tr(" ms"),
                    tr("A CAN_Write call running longer is UNKNOWN: sending closes and the session stops; the frame is "
                       "never resent. Default %1 ms, range %2-%3 ms.").arg(d.writeTimeoutMs).arg(S::MinWriteTimeoutMs).arg(S::MaxWriteTimeoutMs));
    mQueue = spin(advanced, "queueCapacity", S::MinQueue, S::MaxQueue, d.queueCapacity, tr(" frames"),
                  tr("Frames waiting to be written; more are refused. Default %1, range %2-%3.").arg(d.queueCapacity).arg(S::MinQueue).arg(S::MaxQueue));
    mRate = spin(advanced, "maxFramesPerSecond", S::MinRate, S::MaxRate, d.maxFramesPerSecond, tr(" frames/s"),
                 tr("Isolated bench sessions only: frames admitted per second (1 s burst); more are refused. "
                    "Default %1, range %2-%3. A vehicle session uses the vehicle rate below.").arg(d.maxFramesPerSecond).arg(S::MinRate).arg(S::MaxRate));
    mVehicleRate = spin(advanced, "vehicleFramesPerSecond", S::MinVehicleRate, S::MaxVehicleRate, d.vehicleFramesPerSecond, tr(" frames/s"),
                        tr("Vehicle read-only sessions: frames admitted and written per second; more are refused. Default %1, "
                           "range %2-%3: the upper end is what the bus load and diagnostic safety basis in "
                           "docs/pcan-send-session.md \"Vehicle rate limit\" covers.").arg(d.vehicleFramesPerSecond).arg(S::MinVehicleRate).arg(S::MaxVehicleRate));
    mVehicleBurst = spin(advanced, "vehicleBurst", S::MinVehicleBurst, S::MaxVehicleBurst, d.vehicleBurst, tr(" frames"),
                         tr("Vehicle read-only sessions: most frames sent at once before the rate applies. Default %1, "
                            "range %2-%3 (docs/pcan-send-session.md \"Vehicle rate limit\").").arg(d.vehicleBurst).arg(S::MinVehicleBurst).arg(S::MaxVehicleBurst));
    form->addRow(tr("Retries (transmit full only):"), mRetries);
    form->addRow(tr("Retry wait:"), mBackoff);
    form->addRow(tr("CAN_Write timeout:"), mTimeout);
    form->addRow(tr("Queue:"), mQueue);
    form->addRow(tr("Bench rate limit:"), mRate);
    form->addRow(tr("Vehicle rate limit:"), mVehicleRate);
    form->addRow(tr("Vehicle burst:"), mVehicleBurst);
    auto* fixed = new QLabel(tr("Always on: stop on any driver error, UNKNOWN stop, bounded queue and rate."), advanced);
    fixed->setWordWrap(true);
    form->addRow(fixed);

    // Issue #4 7526447639: the AFM run and download parameters and the diagnostic waits that were
    // fixed before. Each upper end is today's value or an existing bound above it; none is raised.
    const AfmRunSettings a;
    using A = AfmRunSettings;
    auto* afmForm = new QFormLayout;
    columns->addLayout(afmForm);
    afmForm->addRow(heading(advanced, tr("AFM logic (next run; downloads: next download)")));
    mAfmCallLimit = spin(advanced, "afmCallLimitMs", A::MinCallLimitMs, A::MaxCallLimitMs, a.callLimitMs, tr(" ms"),
                         tr("A logic call (onFrame, onTick, onStop, ...) running longer is interrupted and the run stops "
                            "as a fault. Default %1 ms, range %2-%3 ms (the upper end is the existing limit). From the "
                            "next AFM run.").arg(a.callLimitMs).arg(A::MinCallLimitMs).arg(A::MaxCallLimitMs));
    mAfmThreadEnd = spin(advanced, "afmThreadEndMs", A::MinThreadEndMs, A::MaxThreadEndMs, a.threadEndMs, tr(" ms"),
                         tr("After Stop, how long the simulation thread may take to end before it is shown as stuck "
                            "(still watched, Start stays disabled until it ends); a call that does not return after its "
                            "interrupt ends the run after 2 x call limit + this. Default %1 ms, range %2-%3 ms. From the "
                            "next AFM run.").arg(a.threadEndMs).arg(A::MinThreadEndMs).arg(A::MaxThreadEndMs));
    mAfmInputQueue = spin(advanced, "afmInputQueue", A::MinInputQueue, A::MaxInputQueue, a.inputQueue, tr(" frames"),
                          tr("Frames waiting for the logic; more are dropped and counted (input.dropped, INCOMPLETE). "
                             "Default %1, range %2-%3. From the next AFM run.").arg(a.inputQueue).arg(A::MinInputQueue).arg(A::MaxInputQueue));
    mAfmOutputQueue = spin(advanced, "afmOutputQueue", A::MinOutputQueue, A::MaxOutputQueue, a.outputQueue, tr(" frames"),
                           tr("Logic outputs waiting to be sent (and diagnostic requests and results waiting); more are "
                              "dropped and counted (queueDropped). Default %1, range %2-%3, as the send queue. From the next "
                              "AFM run.").arg(a.outputQueue).arg(A::MinOutputQueue).arg(A::MaxOutputQueue));
    mAfmDownloadIdle = spin(advanced, "afmDownloadIdleS", A::MinDownloadIdleS, A::MaxDownloadIdleS, a.downloadIdleS, tr(" s"),
                            tr("A logic download that receives nothing for this long fails; the logic in use is kept. "
                               "Default %1 s, range %2-%3 s. From the next download.").arg(a.downloadIdleS).arg(A::MinDownloadIdleS).arg(A::MaxDownloadIdleS));
    mAfmDownloadDeadline = spin(advanced, "afmDownloadDeadlineS", A::MinDownloadDeadlineS, A::MaxDownloadDeadlineS, a.downloadDeadlineS, tr(" s"),
                                tr("A logic download not finished after this long fails, even while data still arrives; the "
                                   "logic in use is kept. Default %1 s, range %2-%3 s. From the next download.")
                                    .arg(a.downloadDeadlineS).arg(A::MinDownloadDeadlineS).arg(A::MaxDownloadDeadlineS));
    afmForm->addRow(tr("Call limit:"), mAfmCallLimit);
    afmForm->addRow(tr("Thread end wait:"), mAfmThreadEnd);
    afmForm->addRow(tr("Input queue:"), mAfmInputQueue);
    afmForm->addRow(tr("Output queue:"), mAfmOutputQueue);
    afmForm->addRow(tr("Download idle timeout:"), mAfmDownloadIdle);
    afmForm->addRow(tr("Download deadline:"), mAfmDownloadDeadline);

    const DiagnosticSettings g;
    using G = DiagnosticSettings;
    auto* diagForm = new QFormLayout;
    columns->addLayout(diagForm);
    diagForm->addRow(heading(advanced, tr("Diagnostics (next OBD-II Poller or UDS Scanner Start, next AFM run)")));
    mIsoTpWindow = spin(advanced, "isotpResponseWindowMs", G::MinMs, G::MaxMs, g.isotpResponseWindowMs, tr(" ms"),
                        tr("How long after a diagnostic request (or after an ECU's \"response pending\") an answer is "
                           "still tied to it; later answers are unrelated, and an AFM request then times out. Default %1 ms, "
                           "range %2-%3 ms (the upper end is the UDS P2* limit). From the next Start of the OBD-II Poller or "
                           "the UDS Scanner and the next AFM run; other windows when next opened.")
                            .arg(g.isotpResponseWindowMs).arg(G::MinMs).arg(G::MaxMs));
    mObdReply = spin(advanced, "obdReplyTimeoutMs", G::MinMs, G::MaxMs, g.obdReplyTimeoutMs, tr(" ms"),
                     tr("OBD-II Poller: how long it waits for an answer before the request counts as a timeout (P2). "
                        "Default %1 ms (ISO 15765-4), range %2-%3 ms. From the next Discover, Start polling or Read VIN.")
                         .arg(g.obdReplyTimeoutMs).arg(G::MinMs).arg(G::MaxMs));
    mObdPending = spin(advanced, "obdPendingTimeoutMs", G::MinMs, G::MaxMs, g.obdPendingTimeoutMs, tr(" ms"),
                       tr("OBD-II Poller: how long it waits after an ECU's \"response pending\" (P2*). Default %1 ms, "
                          "range %2-%3 ms. From the next Discover, Start polling or Read VIN.")
                           .arg(g.obdPendingTimeoutMs).arg(G::MinMs).arg(G::MaxMs));
    mObdSend = spin(advanced, "obdSendTimeoutMs", G::MinMs, G::MaxMs, g.obdSendTimeoutMs, tr(" ms"),
                    tr("OBD-II Poller: how long it waits for the driver to take a request (queue and CAN_Write); none "
                       "in time: not sent, outcome UNKNOWN, never resent. Default %1 ms, range %2-%3 ms. From the next "
                       "Discover, Start polling or Read VIN.").arg(g.obdSendTimeoutMs).arg(G::MinMs).arg(G::MaxMs));
    mUdsSend = spin(advanced, "udsSendTimeoutMs", G::MinMs, G::MaxMs, g.udsSendTimeoutMs, tr(" ms"),
                    tr("UDS Scanner: how long it waits for the driver to take a request; none in time: outcome UNKNOWN, "
                       "never resent. Default %1 ms, range %2-%3 ms. From the next scan.")
                        .arg(g.udsSendTimeoutMs).arg(G::MinMs).arg(G::MaxMs));
    diagForm->addRow(tr("ISO-TP response window:"), mIsoTpWindow);
    diagForm->addRow(tr("OBD-II P2 (answer wait):"), mObdReply);
    diagForm->addRow(tr("OBD-II P2* (after pending):"), mObdPending);
    diagForm->addRow(tr("OBD-II driver result wait:"), mObdSend);
    diagForm->addRow(tr("UDS Scanner driver result wait:"), mUdsSend);

    auto* defaults = new QPushButton(tr("Restore defaults"), advanced);
    defaults->setObjectName(QStringLiteral("restoreDefaults"));
    auto* defaultsRow = new QHBoxLayout;
    defaultsRow->addWidget(defaults);
    defaultsRow->addStretch();
    advancedLayout->addLayout(defaultsRow);
    layout->addWidget(advanced);

    mConnection = new QLabel(this);
    mConnection->setWordWrap(true);
    layout->addWidget(mConnection);
    auto* buttons = new QHBoxLayout;
    mStart = new QPushButton(tr("Start send session"), this);
    mStart->setObjectName(QStringLiteral("startButton"));
    mStop = new QPushButton(tr("Stop"), this);
    mStop->setObjectName(QStringLiteral("stopButton"));
    buttons->addWidget(mStart);
    buttons->addWidget(mStop);
    layout->addLayout(buttons);
    auto* tools = new QHBoxLayout;
    mFrameSender = new QPushButton(tr("Frame Sender…"), this);
    mUds = new QPushButton(tr("UDS Scanner…"), this);
    for (auto* b : {mFrameSender, mUds}) tools->addWidget(b);
    layout->addLayout(tools);
    mStatus = new QLabel(this);
    mStatus->setObjectName(QStringLiteral("statusLabel"));
    mStatus->setWordWrap(true);
    mStatus->setTextInteractionFlags(Qt::TextSelectableByMouse);
    layout->addWidget(mStatus);

    loadSettings();
    connect(defaults, &QPushButton::clicked, this, &SendSessionWindow::restoreDefaults);
    for (auto* box : {mAfmCallLimit, mAfmThreadEnd, mAfmInputQueue, mAfmOutputQueue, mAfmDownloadIdle, mAfmDownloadDeadline,
                      mIsoTpWindow, mObdReply, mObdPending, mObdSend, mUdsSend})
        connect(box, &QSpinBox::valueChanged, this, &SendSessionWindow::saveRunSettings);
    for (auto* b : {mPassive, mBench, mVehicle})
        connect(b, &QRadioButton::toggled, this, &SendSessionWindow::refresh);
    for (auto* b : {mConfirmBench, mConfirmAuthorized, mConfirmStationary, mConfirmRisk})
        connect(b, &QCheckBox::toggled, this, &SendSessionWindow::refresh);
    connect(mStart, &QPushButton::clicked, this, &SendSessionWindow::start);
    connect(mStop, &QPushButton::clicked, this, &SendSessionWindow::stop);
    connect(mFrameSender, &QPushButton::clicked, this, &SendSessionWindow::openFrameSender);
    connect(mUds, &QPushButton::clicked, this, &SendSessionWindow::openUdsScanner);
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
        mLog->waitFinished(2000);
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

void SendSessionWindow::loadSettings()
{
    const auto s = PcanSendSink::Settings::load();
    mRetries->setValue(s.retries);
    mBackoff->setValue(s.backoffMs);
    mTimeout->setValue(s.writeTimeoutMs);
    mQueue->setValue(s.queueCapacity);
    mRate->setValue(s.maxFramesPerSecond);
    mVehicleRate->setValue(s.vehicleFramesPerSecond);
    mVehicleBurst->setValue(s.vehicleBurst);
    const auto a = AfmRunSettings::load();
    mAfmCallLimit->setValue(a.callLimitMs);
    mAfmThreadEnd->setValue(a.threadEndMs);
    mAfmInputQueue->setValue(a.inputQueue);
    mAfmOutputQueue->setValue(a.outputQueue);
    mAfmDownloadIdle->setValue(a.downloadIdleS);
    mAfmDownloadDeadline->setValue(a.downloadDeadlineS);
    const auto g = DiagnosticSettings::load();
    mIsoTpWindow->setValue(g.isotpResponseWindowMs);
    mObdReply->setValue(g.obdReplyTimeoutMs);
    mObdPending->setValue(g.obdPendingTimeoutMs);
    mObdSend->setValue(g.obdSendTimeoutMs);
    mUdsSend->setValue(g.udsSendTimeoutMs);
}

void SendSessionWindow::restoreDefaults()
{
    const PcanSendSink::Settings d;
    mRetries->setValue(d.retries);
    mBackoff->setValue(d.backoffMs);
    mTimeout->setValue(d.writeTimeoutMs);
    mQueue->setValue(d.queueCapacity);
    mRate->setValue(d.maxFramesPerSecond);
    mVehicleRate->setValue(d.vehicleFramesPerSecond);
    mVehicleBurst->setValue(d.vehicleBurst);
    const AfmRunSettings a; // saved as they change (saveRunSettings)
    mAfmCallLimit->setValue(a.callLimitMs);
    mAfmThreadEnd->setValue(a.threadEndMs);
    mAfmInputQueue->setValue(a.inputQueue);
    mAfmOutputQueue->setValue(a.outputQueue);
    mAfmDownloadIdle->setValue(a.downloadIdleS);
    mAfmDownloadDeadline->setValue(a.downloadDeadlineS);
    const DiagnosticSettings g;
    mIsoTpWindow->setValue(g.isotpResponseWindowMs);
    mObdReply->setValue(g.obdReplyTimeoutMs);
    mObdPending->setValue(g.obdPendingTimeoutMs);
    mObdSend->setValue(g.obdSendTimeoutMs);
    mUdsSend->setValue(g.udsSendTimeoutMs);
}

void SendSessionWindow::saveRunSettings()
{
    // Issue #4 7526447639: these are used at the next Start of an AFM run, a download, the OBD-II
    // Poller or the UDS Scanner, not of this window's session, so they are saved as they change.
    AfmRunSettings a;
    a.callLimitMs = mAfmCallLimit->value();
    a.threadEndMs = mAfmThreadEnd->value();
    a.inputQueue = mAfmInputQueue->value();
    a.outputQueue = mAfmOutputQueue->value();
    a.downloadIdleS = mAfmDownloadIdle->value();
    a.downloadDeadlineS = mAfmDownloadDeadline->value();
    a.save();
    DiagnosticSettings g;
    g.isotpResponseWindowMs = mIsoTpWindow->value();
    g.obdReplyTimeoutMs = mObdReply->value();
    g.obdPendingTimeoutMs = mObdPending->value();
    g.obdSendTimeoutMs = mObdSend->value();
    g.udsSendTimeoutMs = mUdsSend->value();
    g.save();
}

void SendSessionWindow::start()
{
    if (running() || !mRecordFinal) return; // the last session's records are closed first
    const bool vehicle = mVehicle->isChecked();
    const bool confirmed = vehicle ? (mConfirmAuthorized->isChecked() && mConfirmStationary->isChecked() && mConfirmRisk->isChecked())
                                   : (mBench->isChecked() && mConfirmBench->isChecked() && mConfirmRisk->isChecked());
    if (mPassive->isChecked() || !confirmed) { mMessage = tr("Choose a sending mode and confirm every condition first."); refresh(); return; }
    QString why;
    CANConnection* connection = sendConnection(&why);
    if (!connection) { mMessage = why; refresh(); return; }
    PcanSendSink::Settings settings;
    settings.retries = mRetries->value();
    settings.backoffMs = mBackoff->value();
    settings.writeTimeoutMs = mTimeout->value();
    settings.queueCapacity = mQueue->value();
    settings.maxFramesPerSecond = mRate->value();
    settings.vehicleFramesPerSecond = mVehicleRate->value();
    settings.vehicleBurst = mVehicleBurst->value();
    settings.save();
    auto sink = std::make_shared<PcanSendSink>(vehicle ? PcanSendSink::Mode::VehicleReadOnly : PcanSendSink::Mode::IsolatedBench,
                                               settings);
    if (!connection->startSendSession(sink)) {
        mMessage = tr("Start refused: stop any capture or simulation on this PCAN connection first.");
        refresh();
        return;
    }
    mSink = sink;
    mConnectionUsed = connection;
    mSessionDirectory.clear();
    mSessionEnded = mStopRequested = false;
    // Issue #4 7516969432: the session's own record of its diagnostic requests and answers.
    // The handlers add to it whether or not a window shows the result; entries wait in its
    // bounded queue until the session folder is known (tick()).
    mLog = std::make_shared<DiagnosticsLog>();
    mRecordFinal = false;
    DiagnosticNotes::setSink([log = mLog](QJsonObject entry) { log->add(std::move(entry)); });
    mMessage = tr("Starting…");
    refresh();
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
                // Every new session is confirmed again, after a fault or UNKNOWN most of all.
                for (auto* b : {mConfirmBench, mConfirmAuthorized, mConfirmStationary, mConfirmRisk}) b->setChecked(false);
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
    const bool vehicle = mVehicle->isChecked(), bench = mBench->isChecked();
    if (vehicle)
        mRisk->setText(tr("Only read-only diagnostic requests are sent: OBD-II services 01, 02, 03, 06, 07, 09, 0A and UDS 22, "
                          "19, 3E, 10 01, as ISO-TP single frames to 0x7DF/0x7E0-0x7E7 or 0x18DB33F1/0x18DAxxF1, plus ISO-TP "
                          "flow control. Raw frames, clearing codes, writes, routines, security access, communication or "
                          "I/O control and any engine or emission control are refused and recorded. Even reading puts the "
                          "PCAN on the bus: use it only with authorization, on a stationary vehicle, and within the law."));
    else if (bench)
        mRisk->setText(tr("Any valid Classic CAN frame is sent, including diagnostic writes. Only for ECUs or simulators "
                          "that are not connected to a vehicle."));
    else
        mRisk->setText(tr("Capture stays passive and listen-only from the main window. Nothing is sent from here."));
    mConfirmBench->setVisible(bench);
    mConfirmAuthorized->setVisible(vehicle);
    mConfirmStationary->setVisible(vehicle);
    mConfirmRisk->setVisible(bench || vehicle);
    const bool confirmed = vehicle ? (mConfirmAuthorized->isChecked() && mConfirmStationary->isChecked() && mConfirmRisk->isChecked())
                                   : (bench && mConfirmBench->isChecked() && mConfirmRisk->isChecked());
    QString why;
    CANConnection* connection = running() ? mConnectionUsed.data() : sendConnection(&why);
    mConnection->setText(connection ? tr("Connection: %1").arg(connection->getPort()) : why);
    const bool active = running();
    mStart->setEnabled(!active && mRecordFinal && confirmed && connection);
    mStop->setEnabled(active && !mStopRequested);
    for (QWidget* w : std::initializer_list<QWidget*>{mPassive, mBench, mVehicle, mConfirmBench, mConfirmAuthorized,
                                                      mConfirmStationary, mConfirmRisk, mRetries, mBackoff, mTimeout,
                                                      mQueue, mRate, mVehicleRate, mVehicleBurst})
        w->setEnabled(!active);
    // The Frame Sender sends raw frames: a vehicle session refuses them, so it is offered on the bench only.
    mFrameSender->setEnabled(active && mSink->mode() == PcanSendSink::Mode::IsolatedBench);
    mUds->setEnabled(active);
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
