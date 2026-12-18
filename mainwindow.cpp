#include <QGroupBox>
#include <QScrollArea>
#include <QScrollBar>
#include <QScopeGuard>
#ifdef BLUEV8_NATIVE_PCAN
#include "connections/pcandiagnostics.h"
#include "connections/pcanbasicconnection.h"
#endif
#include <QBoxLayout>
#include <QComboBox>
#include <QLabel>
#include <QEvent>
#include <QLineEdit>
#include "mainwindow.h"
#include "appupdate.h"
#include "bluev8settingsdialog.h"
#include "buildinfo.h"
#include <QProgressDialog>
#include "displaysettings.h"
#include "connections/pcansendsink.h"
#include "connections/pcandriverprompt.h"
#include "sendsessionwindow.h"
#include "ui_mainwindow.h"
#include "readinesspanel.h"
#include "systemload.h"
#include "leftstatspanel.h"
#include "capturesessionspanel.h"
#include "vehiclestate.h"
#include "connections/capturelocation.h"
#include "can_structs.h"
#include <QEventLoop>
#ifdef Q_OS_WIN
#include <qt_windows.h> // issue #18 7586310248: WM_QUERYENDSESSION, ShutdownBlockReasonCreate
#endif
#include <QDateTime>
#include <QFileDialog>
#include <QFileInfo>
#include <QtSerialPort/QSerialPortInfo>
#include "connections/canconmanager.h"
#include "bus_protocols/handler_factory.h"
#include "connections/connectionwindow.h"
#include "helpwindow.h"
#include "utility.h"
#include "filterutility.h"
#include "github/githubaccountdialog.h"
#include "github/githubbrowserdialog.h"
#include "github/githubhelp.h"
#include "lognotesdialog.h"
#include "lognotespanel.h"
#include "markerpresetsdialog.h"

#include <QClipboard>
#include <QInputDialog>
#include <QTimer>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QPointer>
#include <QHeaderView>
#include <QPushButton>
#include <QTableView>
#include <QVBoxLayout>
#include <QMutex>
#include "captureerrorslot.h"
#include "afm/afmsimpanel.h"
#include "r2dialogs.h"
#include "sessionzip.h"
#include "connections/capturelocation.h"
#include <QFileDialog>
#include <QLineEdit>
#include <QUrl>
#include <QDesktopServices>
#include <QDir>
#include <QMessageBox>
#include <memory>
/*
Some notes on things I'd like to put into the program but haven't put on github (yet)

Allow scripts to read/write signals from DBC files
allow scripts to load DBC files in support of the script - maybe the graphing system too.
*/

QString MainWindow::loadedFileName = "";
MainWindow *MainWindow::selfRef = nullptr;

namespace {
struct CaptureUiState {
    QPointer<CANConnection> owner;
    bool busy = false;
    QString error;
    QPointer<CANConnection> errorSource;
    QMetaObject::Connection errorLink;
    // Written directly from the emitting thread (see CaptureErrorSlot): an error storm
    // never queues GUI events and a stalled GUI never blocks the emitter.
    std::shared_ptr<CaptureErrorSlot> backend = std::make_shared<CaptureErrorSlot>();
    quint64 errorBase = 0; // backend->count when the current session was started
    // Issue #2: folder shown when Start was last clicked. While the connection still reports it,
    // that Start made no new session, so the folder is labelled as the previous session.
    QString priorDirectory;
    // Issue #4 7533294804: the logic Start Capture starts on its send session once that runs.
    QPointer<CANConnection> logicSession;
    AfmLogicPackage sessionLogic;
    // Issue #15 item 6: successful Starts from the Start button since this program started (shown
    // on the button). A Start counts once its session has started: startPending is the accepted
    // Start's request number on startPendingOn until its outcome is known; a refused or failed
    // Start, or one whose logic did not start on its send session, is not counted.
    int starts = 0;
    QPointer<CANConnection> startPendingOn;
    quint64 startPending = 0;
    // savvycan-cap#7: the send session's counts and records go in the status line's tool tip.
    QPointer<SendSessionWindow> sendWindow;
};
// Issue #15 items 5, 6: the Start button is large, green, with the Start count beside the word
// Start; Stop (and Retry Stop) red; disabled, grey whatever it says.
enum class CaptureButton { Start, Stop, Other };
QString startLabel(int starts) { return QObject::tr("Start (%1)").arg(starts); }
QString stopLabel(int starts) { return QObject::tr("Stop (%1)").arg(starts); } // issue #22 7783328597
void setCaptureButton(QPushButton* button, const QString& text, CaptureButton kind)
{
    button->setText(text);
    const char* const colors[][3] = {{"#2e7d32", "#388e3c", "#1b5e20"},  // Start: background, hover, pressed
                                     {"#c62828", "#d32f2f", "#8e0000"},  // Stop
                                     {"#e0e0e0", "#eeeeee", "#bdbdbd"}}; // other (only shown disabled)
    const auto* c = colors[int(kind)];
    const QString style = QStringLiteral(
        "QPushButton { font: bold 14pt; min-height: 40px; padding: 4px 12px; border-radius: 6px;"
        " border: 1px solid %3; color: %4; background-color: %1; }"
        " QPushButton:hover { background-color: %2; }"
        " QPushButton:pressed { background-color: %3; }"
        " QPushButton:disabled { color: #8a8a8a; background-color: #dcdcdc; border-color: #b0b0b0; }")
        .arg(QLatin1String(c[0]), QLatin1String(c[1]), QLatin1String(c[2]),
             kind == CaptureButton::Other ? QStringLiteral("black") : QStringLiteral("white"));
    if (button->styleSheet() != style) button->setStyleSheet(style); // the controls refresh every tick
}
void bindCaptureErrors(CaptureUiState& state, CANConnection* connection)
{
    if (state.errorSource == connection && (state.errorLink || !connection)) return;
    QObject::disconnect(state.errorLink);
    state.errorLink = {};
    state.errorSource = connection;
    // A fresh slot per source: a late write from a previous source cannot reach it.
    state.backend = std::make_shared<CaptureErrorSlot>();
    state.errorBase = 0;
    if (!connection) return;
    state.errorLink = QObject::connect(connection, &CANConnection::error,
        [slot = state.backend](const QString& message) { slot->record(message); });
}
CANConnection* captureConnection(int& count)
{
    CANConnection* selected = nullptr; count = 0;
    for (auto* connection : CANConManager::getInstance()->getConnections()) {
        if (connection->captureControlState().supported) { selected = connection; ++count; }
    }
    return count == 1 ? selected : nullptr;
}
// savvycan-cap#7: the capture status is one line on the left (its first line shows); the whole text,
// then the send session's own lines (counts, last result, records), are in its tool tip. A send or
// diagnostics record that is not complete is named on the line itself.
void showCaptureStatus(Ui::MainWindow* ui, const CaptureUiState& state, const QString& status)
{
    const QString send = state.sendWindow ? state.sendWindow->statusText() : QString();
    const QString shown = state.sendWindow && state.sendWindow->recordProblem()
                              ? QObject::tr("Send session record not complete (hover for details); ") + status : status;
    ui->lblTraceCaptureStatus->setText(shown);
    const QString tip = send.isEmpty() ? shown : shown + QStringLiteral("\n\n") + send;
    ui->lblTraceCaptureStatus->setToolTip(QStringLiteral("<div style=\"white-space:pre-wrap\">%1</div>").arg(tip.toHtmlEscaped()));
}
void refreshCaptureControls(Ui::MainWindow* ui, CaptureUiState& state, bool simulationBusy)
{
    // Issue #15 item 6: the accepted Start counts once its session has started (and the logic of a
    // send session started on it: sessionLogic is cleared only then, or the Start is uncounted).
    if (state.startPending && !state.sessionLogic.isValid()) {
        const auto started = state.startPendingOn ? state.startPendingOn->captureControlState()
                                                  : CANConnection::CaptureControlState{};
        if (!state.startPendingOn || started.startCompleted >= state.startPending) { // removed: not counted
            if (state.startPendingOn && started.startCompleted == state.startPending && started.startSucceeded)
                ++state.starts;
            state.startPending = 0;
        }
    }
    int count = 0; auto* connection = captureConnection(count);
    if (state.owner != connection) { state.owner = connection; state.error.clear(); state.priorDirectory.clear(); }
    bindCaptureErrors(state, connection);
    bool otherConnections = false;
    for (auto* candidate : CANConManager::getInstance()->getConnections())
        if (candidate->getType() != CANCon::PCAN_BASIC) { otherConnections = true; break; }
    const bool displayControl = count == 0 || otherConnections;
    ui->btnCaptureToggle->setVisible(displayControl);
    ui->btnCaptureToggle->setEnabled(displayControl);
    ui->btnCaptureToggle->setToolTip(count ? QObject::tr("Pauses the display of other connections only; use Start/Stop for PCAN") : QString());
    ui->btnTraceCapture->setEnabled(connection != nullptr);
    if (!connection) {
        ui->leVehicleState->setEnabled(count == 0);
        setCaptureButton(ui->btnTraceCapture, startLabel(state.starts), CaptureButton::Start);
        showCaptureStatus(ui, state, count ? QObject::tr("Keep only one PCAN connection") : QObject::tr("Set up a PCAN connection first"));
        ui->lblTraceCaptureDirectory->clear(); return;
    }
    const auto info = connection->captureControlState();
    const bool starting = info.startInFlight;
    const bool stopping = !info.retirementReady && (info.releaseUnknown || info.stopPending);
    QString traceClose;
    switch (info.traceClosure) {
    case CANConnection::TraceClosure::NotStarted: traceClose = QObject::tr("not started"); break;
    case CANConnection::TraceClosure::Active: traceClose = QObject::tr("still ON"); break;
    case CANConnection::TraceClosure::ConfirmedOff: traceClose = QObject::tr("OFF confirmed"); break;
    default: traceClose = QStringLiteral("UNKNOWN"); break;
    }
    ui->btnTraceCapture->setEnabled(!info.stopInFlight && !starting && !state.busy && !info.retirementReady);
    // Capture and AFM simulation exclude each other: no new capture until the run has ended.
    const bool simulationBlocks = simulationBusy && !info.active && !stopping && !starting;
    if (simulationBlocks) ui->btnTraceCapture->setEnabled(false);
    // Issue #4: an open AFM live-input session records nothing and belongs to the simulation;
    // the AFM panel ends it. A failed release still shows the usual retry below.
    const bool liveOpen = info.liveInput && (info.active || starting) && !info.stopInFlight;
    // Issue #4 7534909702: with "Send frames" checked, Start starts a send session and Stop ends it.
    const auto send = connection->sendSession();
    const bool sendOpen = liveOpen && send && !send->isClosed();
    // savvycan-cap#4 7814518588: also greyed while Start is busy (the check before Start, the AFM logic
    // question), as the Start click left it; the 250 ms refresh enabled it again there before.
    ui->leVehicleState->setEnabled(!info.active && !stopping && !starting && !info.retirementReady && !state.busy);
    if ((info.active || stopping || starting) && !info.liveInput && ui->leVehicleState->text() != info.scenario)
        ui->leVehicleState->setText(info.scenario);
    if (liveOpen && !sendOpen) setCaptureButton(ui->btnTraceCapture, QObject::tr("Send Logic Live Input"), CaptureButton::Other);
    else if (starting) setCaptureButton(ui->btnTraceCapture, QObject::tr("Starting…"), CaptureButton::Other);
    else if (info.stopInFlight) setCaptureButton(ui->btnTraceCapture, QObject::tr("Stopping…"), CaptureButton::Other);
    else if (stopping) setCaptureButton(ui->btnTraceCapture, QObject::tr("Retry Stop"), CaptureButton::Stop);
    else if (info.active) setCaptureButton(ui->btnTraceCapture, stopLabel(state.starts), CaptureButton::Stop);
    else setCaptureButton(ui->btnTraceCapture, startLabel(state.starts), CaptureButton::Start);
    if (liveOpen && !sendOpen) ui->btnTraceCapture->setEnabled(false);
    // A latched non-fatal failure (error frame, bus warning, overrun) does not stop the capture:
    // the headline must say whether Trace is still confirmed ON, so a valid capture is not abandoned.
    QString failed;
    if (info.failed) {
        failed = (info.liveInput && !info.active) ? QObject::tr("Send Logic live input ended with an error; not recording") :
                 info.traceOn ? QObject::tr("Capture continues; an error occurred") :
                 info.active ? QObject::tr("Capture error; Trace state UNKNOWN/stale") : QObject::tr("Capture error; not recording");
        if (info.storageSuspect) failed += QObject::tr("; storage suspect");
        failed += QObject::tr(" (hover for details); integrity not confirmed");
    }
    QString status = starting ? QObject::tr("Starting; not recording yet") :
                     stopping ? QObject::tr("Stop not complete; please retry Stop") : info.failed ? failed :
                     (info.startCompleted && !info.startSucceeded) ? (info.liveInput ?
                         QObject::tr("Send Logic live input failed to start; see the diagnostics log") : QObject::tr("Start failed; see the diagnostics log, then retry")) :
                     (info.active && info.storageSuspect) ? QObject::tr("Capturing; storage suspect (hover for details), recording reliability not confirmed") :
                     info.traceReady ? QObject::tr("Trace Ready, recording; integrity not verified") :
                     info.active ? QObject::tr("Capturing; Trace state UNKNOWN/stale") :
                     info.traceClosure == CANConnection::TraceClosure::ConfirmedOff ? QObject::tr("Stopped; not recording") :
                     QObject::tr("Not capturing; not recording");
    if (starting) status = QObject::tr("Starting; not recording yet #%1 / %2 ms; %3 %4 ms")
        .arg(info.startRequest).arg(info.startAgeMs).arg(info.operation).arg(info.operationAgeMs);
    // A send session records TRC like a capture (maintainer 2026-12-08); only the AFM live
    // input runs without Trace.
    const bool noTrace = info.liveInput && info.traceClosure == CANConnection::TraceClosure::NotStarted;
    if (liveOpen && noTrace) {
        status = (starting ? QObject::tr("Send Logic live input starting") : QObject::tr("Send Logic running: PCAN live input")) +
                 QObject::tr(" (Trace not used, no TRC recorded; stop it in the Send Logic panel)");
        if (info.failed) status += QObject::tr("; an error occurred (hover for details), input integrity not confirmed");
    } else if (liveOpen && !starting && !info.failed) {
        status = QObject::tr("Capturing and sending (Send frames): ") + status + QObject::tr(" (Stop ends it and the logic)");
    }
    if (info.jsInput && info.active && !info.stopInFlight)
        status += QObject::tr("; logic running on this capture (passive JS; Trace records every frame)");
    else if (info.active && !info.liveInput && !info.stopInFlight)
        status += QObject::tr("; capture only, no logic running (none verified installed, or switched off)");
    if (info.stopInFlight) {
        status = QObject::tr("Stopping #%1 / %2 ms; %3 %4 ms; device release %5 / diagnostics %6 / naming %7")
            .arg(info.stopRequest).arg(info.stopAgeMs)
            .arg(info.operation)
            .arg(info.operationAgeMs).arg(info.deviceReleased ? QObject::tr("confirmed") : QObject::tr("not confirmed"))
            .arg(info.diagnosticsComplete ? QObject::tr("complete") : QObject::tr("not complete"))
            .arg(info.namingComplete && info.deviceReleased ? QObject::tr("complete") : QObject::tr("not complete"));
        if (info.stopAgeMs > 2000) status += QObject::tr("; possible timeout, Stop not yet confirmed");
    } else if (!state.error.isEmpty()) status = state.error;
    if (stopping && !info.stopInFlight) status += QObject::tr("; device release %1 / diagnostics %2 / naming %3")
        .arg(info.deviceReleased ? QObject::tr("confirmed") : QObject::tr("not confirmed"))
        .arg(info.diagnosticsComplete ? QObject::tr("complete") : QObject::tr("not complete"))
        .arg(info.namingComplete ? QObject::tr("complete") : QObject::tr("not complete"));
    status += QObject::tr("; device release %1; Trace closed: %2").arg(info.deviceReleased ? QObject::tr("confirmed") : QObject::tr("not confirmed")).arg(traceClose);
    if (info.retirementReady) status += QObject::tr("; connection retired");
    if (!noTrace) status += QObject::tr("; recorded from Trace Ready to the Stop request; before Start and the end after Stop are not guaranteed; nothing is recorded between sessions");
    {
        const auto e = state.backend->snapshot(); // copy under the lock, format outside it
        const quint64 total = e.count - state.errorBase;
        if (total) {
            status += QObject::tr("\nBackend errors (%1 this session)").arg(total);
            if (e.textIndex > state.errorBase)
                status += QObject::tr("; #%1: %2").arg(e.textIndex - state.errorBase).arg(e.text);
        }
    }
    if (!info.health.isEmpty()) status += '\n' + info.health;

    if (simulationBlocks) status = QObject::tr("Send Logic running; capture cannot start; ") + status;
    showCaptureStatus(ui, state, status);
    const QString folderLink = QUrl::fromLocalFile(info.directory).toString(QUrl::FullyEncoded).toHtmlEscaped();
    const bool previousSession = !starting && !info.directory.isEmpty() && info.directory == state.priorDirectory;
    ui->lblTraceCaptureDirectory->setText(info.directory.isEmpty() ? QString() : previousSession ?
        QObject::tr("<a href=\"%1\">Open its folder</a>: Previous session (files kept); this Start did not create "
                    "a new session").arg(folderLink) :
        QObject::tr("Saved in: <a href=\"%1\">Open Capture Folder</a>").arg(folderLink));
    ui->lblTraceCaptureDirectory->setToolTip(info.directory);
}
}

MainWindow *MainWindow::getReference()
{
    return selfRef;
}

namespace {
// Issue #2: the optional trial/video fields (and the Vehicle State dropdowns, issue #4 7552123787)
// follow the Vehicle State box (editable only while no capture is starting, running or stopping)
// without touching the capture-control logic. `also`, when given, must hold too (call sync() when it
// changes): savvycan-cap#4 17:13, Listen-Only is greyed while Send frames is checked.
class EnabledMirror final : public QObject
{
public:
    EnabledMirror(QWidget* source, QList<QWidget*> targets, std::function<bool()> also = {})
        : QObject(source), mSource(source), mTargets(std::move(targets)), mAlso(std::move(also))
    {
        source->installEventFilter(this);
        sync();
    }
    bool eventFilter(QObject* watched, QEvent* event) override
    {
        if (watched == mSource && event->type() == QEvent::EnabledChange) sync();
        return false;
    }
    void sync()
    {
        const bool on = mSource->isEnabled() && (!mAlso || mAlso());
        for (auto* w : mTargets) w->setEnabled(on);
    }
private:
    QWidget* mSource;
    QList<QWidget*> mTargets;
    std::function<bool()> mAlso;
};
QBoxLayout* layoutHolding(QWidget* root, QWidget* widget)
{
    for (auto* layout : root->findChildren<QBoxLayout*>())
        if (layout->indexOf(widget) >= 0) return layout;
    return nullptr;
}
}

MainWindow::MainWindow(QWidget *parent) :
    QMainWindow(parent),
    ui(new Ui::MainWindow)
{
    ui->setupUi(this);
    // savvycan-cap#7 ("点击开始采集后，按钮位置不要动"): the capture status is one line on the left, its
    // height fixed whatever the text (the first line shows; the whole text is in its tool tip). It was
    // a wrapping block above Start (issue #4 7538044052) that pushed Start down when a session started.
    ui->lblTraceCaptureStatus->setTextFormat(Qt::PlainText);
    ui->lblTraceCaptureStatus->setAlignment(Qt::AlignLeft | Qt::AlignTop);
    ui->lblTraceCaptureStatus->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    ui->lblTraceCaptureStatus->setFixedHeight(ui->lblTraceCaptureStatus->fontMetrics().lineSpacing());
    ui->lblTraceCaptureDirectory->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    // Issue #4 7552123787: Vehicle State replaced the capture scenario. The box's final text is the
    // capture's scenario (folder, ZIP and R2 names, session.json); the four dropdowns above it write
    // the checked options into it. Issue #16: no 80-character limit (QLineEdit's own maximum, 32767).
    VehicleState::keep(ui->leVehicleState); // issue #22 7783328597: opens with the last text
    auto* vehicleStatePicker = new VehicleStatePicker(ui->leVehicleState, this);
    if (auto* row = layoutHolding(ui->centralWidget, ui->leVehicleState))
        row->insertWidget(row->indexOf(ui->leVehicleState), vehicleStatePicker);
    {
        // savvycan-cap#2 (maintainer 2026-12-17): the trial number became a dropdown of the AFM
        // disabler (闭缸器) fitted for the capture: session.json afm_disabler and the session's folder,
        // ZIP and R2 names (disabler-<choice>). Issue #2: the related video file name, optional,
        // written to session.json as typed (UNKNOWN when empty); never uploaded or published by itself.
        auto* disablerRow = new QWidget(this);
        disablerRow->setObjectName(QStringLiteral("captureDisablerRow"));
        auto* disablerLayout = new QHBoxLayout(disablerRow);
        disablerLayout->setContentsMargins(0, 0, 0, 0);
        auto* disablerLabel = new QLabel(tr("AFM disabler"), disablerRow);
        auto* disabler = new QComboBox(disablerRow);
        disabler->setObjectName(QStringLiteral("cbCaptureDisabler"));
        disabler->addItems({QStringLiteral("Boost"), QStringLiteral("MaxCylinder"), QStringLiteral("Carbyte"),
                            QStringLiteral("BlueV8"), QStringLiteral("None")});
        disabler->setCurrentText(QStringLiteral("None"));
        VehicleState::keepDisabler(disabler); // savvycan-cap#4 7814518588: opens with the last choice
        disabler->setToolTip(tr("The AFM disabler fitted for this capture, or None. Saved in session.json "
                                "(afm_disabler) and in the session's folder, ZIP and R2 names (disabler-<name>)."));
        disablerLabel->setBuddy(disabler);
        disablerLayout->addWidget(disablerLabel);
        disablerLayout->addWidget(disabler, 1);
        auto* video = new QLineEdit(this);
        video->setObjectName(QStringLiteral("leCaptureVideoName"));
        video->setPlaceholderText(tr("Related video file name (optional)"));
        video->setMaxLength(200);
        video->setToolTip(tr("Optional name of a video recorded alongside, saved in session.json. The video itself is not copied or uploaded."));
        if (auto* row = layoutHolding(ui->centralWidget, ui->leVehicleState)) {
            const int at = row->indexOf(ui->leVehicleState);
            row->insertWidget(at + 1, disablerRow);
            row->insertWidget(at + 2, video);
        }
        new EnabledMirror(ui->leVehicleState, {vehicleStatePicker, disablerRow, video});
    }
    // Issue #2: readiness summary; checked at startup without blocking. Placed on the left below (savvycan-cap#7).
    readinessPanel = new ReadinessPanel(this);
    readinessPanel->refresh();
    // Issue #4 7533130257: the capture folder is changed from File > BlueV8 Settings, Capture, by the
    // readiness panel's own folder check (7538044052 removed the separate Capture Folder row).
    BlueV8SettingsDialog::changeCaptureFolder = [this] { readinessPanel->chooseCaptureFolder(); };
    // Issue #4 7538044052: Capture Result (issue #15; was Capture Sessions, then Capture Status: check
    // after Stop, Upload, Delete). Issue #22 7783328597: a window of its own; its button and the latest
    // check are on the left above Send Logic. Issue #2: each stopped session is checked once, in the
    // background.
    sessionsPanel = new CaptureSessionsPanel(this);
    // No minimize button: a minimized window of the main window has no taskbar button to open it again.
    sessionsPanel->setWindowFlags(Qt::Window | Qt::WindowTitleHint | Qt::WindowSystemMenuHint |
                                  Qt::WindowMaximizeButtonHint | Qt::WindowCloseButtonHint);
    sessionsPanel->resize(1100, 600);
    // Issue #2: System Load, its own low-priority sampler thread; at the top (issue #4 7538044052).
    systemLoadBar = new SystemLoadBar(this);
    ui->verticalLayout_2->insertWidget(0, systemLoadBar);
    // Issue #4 7534491302: the height the status panels above do not need goes to the frame list
    // and the capture controls (Start, AFM, Send frames), not to empty space between panels.
    ui->verticalLayout_2->setStretchFactor(ui->splitterMain, 1);
    {
        // Issue #2: the capture controls (wrapped Stop/health text, readiness, capture sessions) can
        // need more height than the screen has; the right panel then scrolls instead of being
        // squeezed until the capture button is 0 px high and can no longer be clicked.
        auto* scroll = new QScrollArea;
        scroll->setObjectName(QStringLiteral("rightPanelScroll"));
        scroll->setWidgetResizable(true);
        scroll->setFrameShape(QFrame::NoFrame);
        scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        QWidget* panel = ui->splitterMain->replaceWidget(ui->splitterMain->indexOf(ui->rightPanelWidget), scroll);
        scroll->setWidget(panel);
    }
    // The session link is opened here so a failure is reported with the real path.
    connect(ui->lblTraceCaptureDirectory, &QLabel::linkActivated, this, [this](const QString& link) {
        const QString path = QUrl(link).toLocalFile();
        if (!QDesktopServices::openUrl(QUrl(link)))
            QMessageBox::warning(this, tr("Cannot open folder"),
                                 tr("Windows could not open the folder. Its full path is:\n%1").arg(QDir::toNativeSeparators(path)));
    });
    auto captureUi = std::make_shared<CaptureUiState>();
    // Issue #2 audit: only finished session ZIPs are uploaded, from every entry point.
    R2UploadDialog::finalZipCheck = [](const QString& zip, QString* why) { return SessionZip::isFinalZip(zip, why); };
    auto afmStarting = std::make_shared<bool>(false); // AFM about to open its session (issue #4 audit)
    mCaptureStarting = [captureUi, afmStarting] { return captureUi->busy || *afmStarting; }; // review H1
    auto captureTick = std::make_shared<std::function<void()>>();
    *captureTick = [this, captureUi, afmStarting] {
        int count = 0;
        // Issue #4 audit: every live session counts, Trace-off AFM included; only the TRC check is
        // skipped for it. The pre-Start check and an AFM run starting count before the state shows them.
        bool captureBusy = captureUi->busy || *afmStarting || (afmPanel && afmPanel->isBusy());
        bool checkSession = false, haveConnection = false;
        CANConnection::CaptureControlState observed;
        BlueV8Load::Capture load;
        static QString savedRoot; static qint64 savedRootAt = -1; // QSettings read at most every 2 s
        if (savedRootAt < 0 || BlueV8Load::nowMs() - savedRootAt > 2000) { savedRoot = CaptureLocation::root(); savedRootAt = BlueV8Load::nowMs(); }
        QString activeFolder; // the running session's own folder, when there is one
        if (auto* connection = captureConnection(count)) {
            const auto info = connection->captureControlState();
            observed = info; haveConnection = true;
            checkSession = !info.liveInput; // a Trace-off live session has no TRC to accept
            captureBusy = captureBusy || info.active || info.startInFlight || info.stopInFlight ||
                          info.stopPending || info.releaseUnknown;
            if (info.active && !info.directory.isEmpty()) activeFolder = info.directory;
            load.valid = info.rxOverruns >= 0;
            load.overruns = info.rxOverruns; load.queueOverruns = info.rxQueueOverruns;
            load.queueDepth = info.queueDepth; load.queueCapacity = info.queueCapacity;
            load.displayDropped = qint64(info.displayDropped);
        }
        // Codex 7489394445: file work and R2 wait for every capture backend, not only the single
        // one selected for the controls; a second PCAN configured while a session runs does not
        // hide that session. The automatic TRC check still follows only the selected connection.
        if (!captureBusy)
            for (auto* other : CANConManager::getInstance()->getConnections()) {
                const auto s = other->captureControlState();
                if (s.supported && (s.active || s.startInFlight || s.stopInFlight || s.stopPending || s.releaseUnknown)) {
                    captureBusy = true; break;
                }
            }
        // Issue #2 audit 7510993006: the pre-Start check fixes the session's root (readiness sessionRoot)
        // and keeps it after Stop. Only while something is live (check, Start, capture, Stop, release
        // UNKNOWN) is the disk that fixed target; idle, it is the root configured now, so a root
        // changed after Stop is watched at once (the bar's folder epoch makes old disk values UNKNOWN).
        const QString fixedRoot = readinessPanel->sessionRoot();
        const QString loadFolder = !activeFolder.isEmpty() ? activeFolder
                                   : (captureBusy && !fixedRoot.isEmpty()) ? fixedRoot : savedRoot;
        systemLoadBar->setCaptureFolder(loadFolder);
        systemLoadBar->setCapture(load);
        sessionsPanel->setLiveBusy(captureBusy); // file checks and ZIPs stop for any live session
        // Codex 7489070158: observed every tick, with or without a connection, so a connection
        // removed right after its retirement cannot leave the panel's busy state latched.
        sessionsPanel->observe(observed, haveConnection && checkSession);
        R2UploadDialog::setCaptureBusy(captureBusy); // capture first: uploads pause, resume after Stop
        // Issue #4 7533294804 / 7534909702: the logic of a Start with "Send frames" starts once its
        // session runs. If it cannot, the session is ended too (as a capture does not start without its logic).
        if (captureUi->sessionLogic.isValid()) {
            CANConnection* session = captureUi->logicSession.data();
            const bool sessionOpen = session && sendSessionWindow && sendSessionWindow->running();
            if (!sessionOpen || AfmSimPanel::runningSendSession(CANConManager::getInstance()->getConnections()) == session) {
                const AfmLogicPackage logic = captureUi->sessionLogic;
                captureUi->sessionLogic = AfmLogicPackage();
                captureUi->logicSession.clear();
                QString refused;
                if (sessionOpen && afmPanel && !afmPanel->startOnSendSession(logic, &refused)) {
                    captureUi->startPending = 0; // issue #15 item 6: this Start did not succeed
                    captureUi->error = tr("Send session stopped: the logic did not start on it (%1)").arg(refused);
                    sendSessionWindow->stop();
                }
            }
        }
    };
    connect(&updateTimer, &QTimer::timeout, this, [captureTick] { (*captureTick)(); });
    connect(&updateTimer, &QTimer::timeout, this, &MainWindow::continueCloseAfterStop); // issue #18 7586310248
    connect(&updateTimer, &QTimer::timeout, this, [this, captureUi] { refreshCaptureControls(ui, *captureUi, afmPanel && afmPanel->isBusy()); });
    auto captureClicked = std::make_shared<std::function<void(bool)>>();
    connect(ui->btnTraceCapture, &QPushButton::clicked, this, [captureClicked] { (*captureClicked)(false); });
    *captureClicked = [this, captureUi, again = std::weak_ptr<std::function<void(bool)>>(captureClicked)](bool preflightPassed) {
        if (captureUi->busy) return;
        int count = 0; auto* connection = captureConnection(count);
        if (!connection) { refreshCaptureControls(ui, *captureUi, afmPanel && afmPanel->isBusy()); return; }
        if (captureUi->owner != connection) { captureUi->owner = connection; captureUi->error.clear(); }
        const auto info = connection->captureControlState();
        if (info.stopInFlight || info.startInFlight) return;
        // Issue #4 7533294804 / 7534909702: a send session (started by Start) is ended by Stop.
        const bool sendSession = sendSessionWindow && sendSessionWindow->running();
        if (info.liveInput && info.active && !sendSession) { // the AFM simulation owns this session
            captureUi->error.clear(); // AFM already supplies the live session status and Stop guidance.
            refreshCaptureControls(ui, *captureUi, afmPanel && afmPanel->isBusy()); return;
        }
        const bool stopping = info.active || info.releaseUnknown || info.stopPending;
        if (!stopping && !preflightPassed) captureUi->priorDirectory = info.directory;
        const QString scenario = ui->leVehicleState->text().simplified();
        if (!stopping && afmPanel && afmPanel->isBusy()) {
            captureUi->error = tr("Send Logic running; stop it first"); refreshCaptureControls(ui, *captureUi, true); return;
        }
        if (!stopping && scenario.isEmpty()) {
            captureUi->error = tr("Choose or type a Vehicle State"); refreshCaptureControls(ui, *captureUi, afmPanel && afmPanel->isBusy()); return;
        }
        // Issue #4 7534909702: with "Send frames", Start needs the one PCAN connection that can transmit
        // and the last send session's records closed (readyToStart says which is missing).
        QString sendRefused;
        if (!stopping && sendSessionWindow && sendSessionWindow->sendingChosen() && !sendSessionWindow->readyToStart(&sendRefused)) {
            captureUi->error = tr("Not started: %1").arg(sendRefused);
            refreshCaptureControls(ui, *captureUi, afmPanel && afmPanel->isBusy()); return;
        }
        if (!stopping && !preflightPassed) {
            // Capture first (issue #2 audit): any upload, file check or ZIP stops now, before the check.
            R2UploadDialog::setCaptureBusy(true);
            sessionsPanel->setLiveBusy(true);
            // Issue #2: capture folder, disk, power and PCAN runtime/adapter before any session
            // folder is made. Read-only on the PCAN side; Stop is never delayed by this.
            captureUi->busy = true; captureUi->error = tr("Checking the PC and the PCAN adapter before Start…");
            ui->btnTraceCapture->setEnabled(false); ui->leVehicleState->setEnabled(false);
            showCaptureStatus(ui, *captureUi, captureUi->error);
            readinessPanel->checkBeforeStart(connection, [this, captureUi, again, checked = QPointer<CANConnection>(connection)](bool go) {
                captureUi->busy = false; captureUi->error.clear();
                int count = 0;
                const auto self = again.lock();
                if (go && self && checked && captureConnection(count) == checked) (*self)(true);
                else refreshCaptureControls(ui, *captureUi, afmPanel && afmPanel->isBusy());
            });
            return;
        }
        captureUi->busy = true; captureUi->error.clear();
        bindCaptureErrors(*captureUi, connection);
        // A new session starts with no backend errors; Stop keeps them visible. The GUI never
        // writes the slot: it only moves its own baseline.
        if (!stopping) captureUi->errorBase = captureUi->backend->count.load();
        ui->btnTraceCapture->setEnabled(false); ui->leVehicleState->setEnabled(false);
        showCaptureStatus(ui, *captureUi, stopping ? tr("Stopping…") : tr("Starting…"));
        // The GUI owns queue consumption; discard only old published display
        // records before starting a new session, never the producer's index.
        if (!stopping) connection->getQueue().discardPending();
#ifdef BLUEV8_NATIVE_PCAN
        if (!stopping && connection->getType() == CANCon::PCAN_BASIC) {
            const auto* disabler = findChild<QComboBox*>(QStringLiteral("cbCaptureDisabler"));
            const auto* video = findChild<QLineEdit*>(QStringLiteral("leCaptureVideoName"));
            static_cast<PCANBasicConnection*>(connection)->setCaptureLabels(disabler ? disabler->currentText() : QString(),
                                                                             video ? video->text() : QString());
            // savvycan-cap#3 / #4 17:13: acknowledges only with Listen-Only found and unchecked.
            const auto* listenOnly = findChild<QCheckBox*>(QStringLiteral("cbCaptureListenOnly"));
            static_cast<PCANBasicConnection*>(connection)->setCaptureAcknowledges(listenOnly && !listenOnly->isChecked());
            static_cast<PCANBasicConnection*>(connection)->setNextSessionRoot(readinessPanel->sessionRoot());
        }
#endif
        // Issue #4 7534909702: with "Send frames" checked (the default) Start starts the send session
        // (Trace ON, the capture's scenario and labels) and, once it runs, the logic on it; Stop ends
        // the logic first, then the session. Unchecked: the capture below, listen-only.
        if (stopping && sendSession) {
            captureUi->logicSession.clear();
            captureUi->sessionLogic = AfmLogicPackage();
            if (afmPanel) afmPanel->stopSending(); // no request after this
            sendSessionWindow->stop();
            captureUi->busy = false; refreshCaptureControls(ui, *captureUi, afmPanel && afmPanel->isBusy()); return;
        }
        if (!stopping && sendSessionWindow && sendSessionWindow->sendingChosen()) {
            bool cancelled = false;
            const QPointer<CANConnection> chosen(connection);
            const AfmLogicPackage logic = afmPanel ? afmPanel->logicForStart(&cancelled) : AfmLogicPackage();
            int now = 0;
            if (cancelled || !chosen || captureConnection(now) != chosen.data()) {
                captureUi->error = cancelled ? tr("Not started: cancelled at the AFM logic question")
                                             : tr("Not started: the capture connection changed during the AFM logic question; press Start again");
            } else if (!sendSessionWindow->startSession(scenario)) {
                captureUi->error = tr("Not started: %1").arg(sendSessionWindow->message());
            } else {
                captureUi->startPendingOn = connection; // issue #15 item 6: counted once it has started
                captureUi->startPending = connection->captureControlState().startRequest;
                if (logic.isValid()) {
                    captureUi->logicSession = connection;
                    captureUi->sessionLogic = logic;
                }
            }
            captureUi->busy = false; refreshCaptureControls(ui, *captureUi, afmPanel && afmPanel->isBusy()); return;
        }
        // Issue #4 7521941631: capture + passive JS in one session (Trace ON, one reader). The AFM
        // panel decides whether JS runs (its "with Trace Capture" option and an installed logic).
        std::shared_ptr<CANConnection::LiveInputSink> js;
        if (!stopping && afmPanel) {
            QString refused;
            bool cancelled = false;
            const QPointer<CANConnection> chosen(connection);
            js = afmPanel->startWithCapture(&refused, &cancelled);
            if (cancelled) { // 7524658816: No at the AFM logic question starts nothing
                captureUi->error = tr("Not started: cancelled at the AFM logic question");
                captureUi->busy = false; refreshCaptureControls(ui, *captureUi, afmPanel->isBusy()); return;
            }
            if (!refused.isEmpty()) {
                captureUi->error = tr("Not started: %1. To capture without the logic, uncheck \"Run the logic with Trace Capture\" in the AFM panel").arg(refused);
                captureUi->busy = false; refreshCaptureControls(ui, *captureUi, afmPanel->isBusy()); return;
            }
            // Issue #4 7525872004: the AFM question is modal, and the connection window's Remove or
            // Reset can finish while it is open. Start only the device that was chosen, if it is
            // still the capture connection (its own Start refuses it when busy); otherwise nothing
            // starts and a JS run prepared for it ends as not started.
            int now = 0;
            CANConnection* const current = captureConnection(now);
            if (!chosen || current != chosen.data()) {
                if (js) afmPanel->captureStartRequested(0);
                // The message belongs to the connection shown now, so the refresh keeps it.
                if (captureUi->owner != current) { captureUi->owner = current; captureUi->priorDirectory.clear(); }
                captureUi->error = tr("Not started: the capture connection changed during the AFM logic question; press Start again");
                captureUi->busy = false; refreshCaptureControls(ui, *captureUi, afmPanel->isBusy()); return;
            }
        }
        const bool ok = stopping ? connection->requestCaptureStop()
                      : js ? connection->startCaptureWithLiveInput(scenario, js) : connection->startCapture(scenario);
        if (js) afmPanel->captureStartRequested(ok ? connection->captureControlState().startRequest : 0);
        if (ok && !stopping) { // issue #15 item 6: counted once it has started
            captureUi->startPendingOn = connection;
            captureUi->startPending = connection->captureControlState().startRequest;
        }
        if (!ok) captureUi->error = stopping ? tr("Stop not complete; please retry Stop") : tr("Start failed; check the connection status");
        captureUi->busy = false; refreshCaptureControls(ui, *captureUi, afmPanel && afmPanel->isBusy());
    };
    // Issue #4: the AFM simulation module sits with the capture controls.
    afmPanel = new AfmSimPanel(AfmSimPanel::defaultConfig([this] { return *model->getListReference(); }),
                               ui->rightPanelWidget);
    ui->verticalLayout->insertWidget(ui->verticalLayout->indexOf(ui->btnCaptureToggle), afmPanel);
    // Issue #4 7534909702: "Send frames" (checked by default) sits with the capture controls; the
    // main window's Start/Stop start and end the capture, the send session and the logic.
    sendSessionWindow = new SendSessionWindow(ui->rightPanelWidget);
    sendSessionWindow->setWindowFlags(Qt::Widget);
    captureUi->sendWindow = sendSessionWindow;
    ui->verticalLayout->insertWidget(ui->verticalLayout->indexOf(ui->btnCaptureToggle), sendSessionWindow);
    connect(sendSessionWindow, &SendSessionWindow::openSettings, this,
            [this] { BlueV8SettingsDialog::showShared(this, BlueV8SettingsDialog::Page::Send); });
    if (auto* sendFrames = sendSessionWindow->findChild<QCheckBox*>(QStringLiteral("sendFrames"))) {
        // savvycan-cap#4 17:13 ("ack checkbox放在send frame旁边吧 改成 Listen-Only"); was "ACK" beside Start
        // (savvycan-cap#3 12:49). Checked (each time the program starts): a capture's PCAN is listen-only as
        // before; unchecked: it acknowledges the frames it receives (listen-only OFF) and sends none. Fixed
        // for a session from its Start, like the labels; greyed while Send frames is checked, since a send
        // session acknowledges (and transmits) whatever this box shows.
        auto* listenOnly = new QCheckBox(tr("Listen-Only"), this);
        listenOnly->setObjectName(QStringLiteral("cbCaptureListenOnly"));
        listenOnly->setChecked(true);
        listenOnly->setToolTip(tr("Checked: the capture's PCAN only listens: it acknowledges nothing and sends nothing. "
                                  "Unchecked: it acknowledges every frame it receives (listen-only off) and sends nothing; "
                                  "with a wrong bitrate it then disturbs the bus with error frames. "
                                  "Greyed while Send frames is checked: a Start with Send frames acknowledges and sends. "
                                  "Saved in session.json (pcan_acknowledges) and in the folder name (listen or ack)."));
        if (auto* row = layoutHolding(sendSessionWindow, sendFrames))
            row->insertWidget(row->indexOf(sendFrames) + 1, listenOnly);
        auto* mirror = new EnabledMirror(ui->leVehicleState, {listenOnly}, [sendFrames] { return !sendFrames->isChecked(); });
        connect(sendFrames, &QCheckBox::toggled, mirror, &EnabledMirror::sync);
    }
    // savvycan-cap#4 7836375586 ("restart 按钮就放在 send setting button 旁边吧"): Restart right of the
    // Send settings button, the same as File > Restart.
    if (auto* openSettings = sendSessionWindow->findChild<QPushButton*>(QStringLiteral("openSettings"))) {
        auto* restart = new QPushButton(tr("Restart"), this);
        restart->setObjectName(QStringLiteral("btnRestart"));
        restart->setToolTip(tr("Close the program as the window's X does, then start it again (File > Restart)"));
        if (auto* row = layoutHolding(sendSessionWindow, openSettings))
            row->insertWidget(row->indexOf(openSettings) + 1, restart);
        connect(restart, &QPushButton::clicked, this, &MainWindow::restartApp);
    }
    {
        // Issue #4 7538044052: the right panel, top to bottom: Vehicle State (its dropdowns and box,
        // 7552123787), AFM disabler (savvycan-cap#2), video file name, Send Logic, Send frames, Start/Stop,
        // then SavvyCAN's display controls and filters. Capture Result (the capture sessions) is on the
        // left (7552123787); so are the capture status, its folder and system readiness (savvycan-cap#7).
        QWidget* const order[] = {ui->lblVehicleState, vehicleStatePicker,
                                  ui->leVehicleState,
                                  findChild<QWidget*>(QStringLiteral("captureDisablerRow")),
                                  findChild<QLineEdit*>(QStringLiteral("leCaptureVideoName")),
                                  afmPanel, sendSessionWindow, ui->btnTraceCapture};
        int at = ui->verticalLayout->indexOf(ui->lblVehicleState);
        for (QWidget* w : order) {
            if (auto* from = layoutHolding(ui->centralWidget, w)) from->removeWidget(w);
            ui->verticalLayout->insertWidget(at++, w);
        }
        // SavvyCAN's logging message goes with its display controls, below.
        ui->verticalLayout->removeWidget(ui->lblContMsg);
        ui->verticalLayout->insertWidget(ui->verticalLayout->indexOf(ui->btnCaptureToggle), ui->lblContMsg);
        // The frame table's own statistics are not shown (SavvyCAN's counters stay, hidden).
        for (QWidget* w : {ui->label, ui->lbNumFrames, ui->label_6, ui->lbFPS}) w->hide();
        // Issue #15 items 5, 6: its size and colour from the start (the controls refresh on the tick),
        // and wide enough for each text refreshCaptureControls gives it in the larger font: the
        // panel scrolls only vertically, so a longer text would be cut off.
        int widest = 0;
        for (const QString& text : {QObject::tr("Send Logic Live Input"), QObject::tr("Starting…"), QObject::tr("Stopping…"),
                                    QObject::tr("Retry Stop"), stopLabel(9999), startLabel(9999)}) {
            setCaptureButton(ui->btnTraceCapture, text, CaptureButton::Start);
            widest = qMax(widest, ui->btnTraceCapture->sizeHint().width());
        }
        ui->btnTraceCapture->setMinimumWidth(widest);
        setCaptureButton(ui->btnTraceCapture, startLabel(captureUi->starts), CaptureButton::Start);
        // Wide enough for every control placed above; it scrolls vertically, never horizontally.
        auto* scroll = findChild<QScrollArea*>(QStringLiteral("rightPanelScroll"));
        scroll->setMinimumWidth(ui->rightPanelWidget->minimumSizeHint().width() + scroll->verticalScrollBar()->sizeHint().width());
    }
    {
        // Issue #4 7538044052, left side: the PCAN driver's read counts above the frame table, the
        // Send Logic counters (JS Received, Filtered, Dropped, input filter) below it. Both show
        // existing counters, read on the GUI tick. 7552123787: Capture Result between the frame table
        // and Send Logic (issue #22 7783328597: its button and the latest check, no table).
        leftStats = new LeftStatsPanel(this);
        QWidget* pcan = leftStats->pcanBox();
        leftStats->layout()->removeWidget(pcan);
        auto* column = new QWidget;
        column->setObjectName(QStringLiteral("leftFramesColumn"));
        auto* columnLayout = new QVBoxLayout(column);
        columnLayout->setContentsMargins(0, 0, 0, 0);
        ui->splitterLeft->replaceWidget(ui->splitterLeft->indexOf(ui->canFramesView), column);
        columnLayout->addWidget(pcan);
        // Issue #15 item 4: the frame table gets all the height the fixed panels leave.
        columnLayout->addWidget(ui->canFramesView, 1);
        auto* legend = new QLabel(column); // issue #22 7786588058: what the table's colours say
        legend->setObjectName(QStringLiteral("lblFrameColours"));
        const auto coloured = [](const QColor& colour, const QString& text) {
            return QStringLiteral("<span style=\"color:%1\">%2</span>").arg(colour.name(), text);
        };
        legend->setText(QStringList{coloured(CommFrameModel::sentColor(), tr("Blue: sent by BlueV8")),
                                    coloured(CommFrameModel::answerColor(), tr("Orange: answer to our request (Rx ?: maybe not)")),
                                    coloured(CommFrameModel::requestColor(), tr("Red: diagnostic request of another device")),
                                    QStringLiteral("<span style=\"color:#000000;background-color:%1\">&nbsp;%2&nbsp;</span>")
                                        .arg(CommFrameLiveView::newFrameColor().name(),
                                             tr("New ID: row blinks twice; new frame: Time blinks")), // savvycan-cap#7 7836529139
                                    QStringLiteral("<span style=\"color:#000000;background-color:%1\">&nbsp;%2&nbsp;</span>")
                                        .arg(CommFrameLiveView::newSinceSendingColor().name(), tr("Appeared after sending started")),
                                    tr("Faded: stopped")}.join(QStringLiteral(" · ")));
        legend->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        columnLayout->addWidget(legend);
        // Issue #23 7802501983: hide the rows of the frames BlueV8 sent; show only the received IDs that
        // appeared after BlueV8 last started sending an ID. Connected to the table once it has its model.
        auto* showSent = new QCheckBox(tr("Show sent frames (blue)"), column);
        showSent->setObjectName(QStringLiteral("cbShowSentFrames"));
        showSent->setChecked(true);
        auto* onlyNew = new QCheckBox(column);
        onlyNew->setObjectName(QStringLiteral("cbOnlyNewSinceSending"));
        onlyNew->setToolTip(tr("Only the received IDs that appeared, or came back after stopping, after BlueV8 last "
                               "started sending an ID it was not sending"));
        // Issue #23 7803210799: hundreds of IDs sent are hundreds of rows; a second window lists only them.
        auto* sentWindow = new QPushButton(tr("Sent Frames Window"), column);
        sentWindow->setObjectName(QStringLiteral("btnSentFramesWindow"));
        sentWindow->setToolTip(tr("A second window with only the frames this program sends, one row per ID"));
        // Issue #23 7803651042 ("软件宽度照这个来", V242.249 at 977 wide): two rows, so they make the
        // column no wider than the counts under it.
        auto* liveFilters = new QVBoxLayout;
        liveFilters->setContentsMargins(0, 0, 0, 0);
        auto* sentRow = new QHBoxLayout;
        sentRow->addWidget(showSent);
        sentRow->addWidget(sentWindow);
        sentRow->addStretch(1);
        liveFilters->addLayout(sentRow);
        liveFilters->addWidget(onlyNew);
        columnLayout->addLayout(liveFilters);
        columnLayout->addWidget(sessionsPanel->launcher(column));
        // savvycan-cap#7: moved here from above Start (which they pushed down when a session started): the
        // capture status (one line, the rest in its tool tip), the session folder and system readiness.
        auto* captureStatus = new QWidget(column);
        captureStatus->setObjectName(QStringLiteral("captureStatusPanel"));
        auto* statusRows = new QVBoxLayout(captureStatus);
        statusRows->setContentsMargins(0, 0, 0, 0);
        statusRows->setSpacing(2);
        for (QWidget* w : {static_cast<QWidget*>(ui->lblTraceCaptureStatus), static_cast<QWidget*>(ui->lblTraceCaptureDirectory)})
            if (auto* from = layoutHolding(ui->centralWidget, w)) from->removeWidget(w);
        statusRows->addWidget(ui->lblTraceCaptureStatus);
        auto* folderRow = new QHBoxLayout;
        folderRow->addWidget(ui->lblTraceCaptureDirectory, 1);
        folderRow->addWidget(readinessPanel);
        statusRows->addLayout(folderRow);
        columnLayout->addWidget(captureStatus);
        columnLayout->addWidget(leftStats);
        connect(&updateTimer, &QTimer::timeout, this, [this, pcanBox = static_cast<QGroupBox*>(pcan)] {
            int count = 0;
            CANConnection* connection = captureConnection(count);
            const auto state = connection ? connection->captureControlState() : CANConnection::CaptureControlState{};
            // savvycan-cap#7: the connection's name (was "Connection: …" above Start).
            pcanBox->setTitle(connection ? tr("PCAN: %1").arg(connection->getPort()) : tr("PCAN"));
            leftStats->updatePcan(connection ? &state : nullptr);
            leftStats->updateLogic(afmPanel->logicStats());
        });
    }
    // Issue #4 7516969432: its records are checked and can be packed like any session once final.
    connect(sendSessionWindow, &SendSessionWindow::sessionRecorded, sessionsPanel, &CaptureSessionsPanel::sessionRecorded);
    // Issue #4 audit: file work and uploads stop before the AFM run opens anything, and come back as
    // soon as it is refused or has ended (not only on the next UI tick).
    connect(afmPanel, &AfmSimPanel::liveStarting, this, [this, afmStarting, captureTick](bool starting) {
        *afmStarting = starting;
        if (starting) { sessionsPanel->setLiveBusy(true); R2UploadDialog::setCaptureBusy(true); }
        else (*captureTick)();
    });
    connect(afmPanel, &AfmSimPanel::busyChanged, this, [this, captureUi, afmStarting, captureTick](bool busy) {
        *afmStarting = false;
        (*captureTick)();
        refreshCaptureControls(ui, *captureUi, busy);
        if (!busy && mCloseAfterAfm) {
            mCloseAfterAfm = false;
            QTimer::singleShot(0, this, [this] { close(); });
        }
    });
#if QT_VERSION < QT_VERSION_CHECK( 6, 0, 0 )
    qRegisterMetaTypeStreamOperators<QVector<QString>>();
    qRegisterMetaTypeStreamOperators<QVector<int>>();
#endif

    useHex = true;
    useColorsByCanId = false;
    selfRef = this;

    // Issue #22 7780720498: the build number as the version's suffix, as on the release page.
    setWindowTitle(BlueV8Build::windowTitle());

    model = new CommFrameModel(this); // set parent to mainwindow to prevent canframemodel to change thread (might be done by setModel but just in case)

    // Issue #22 7786569171: live, the table shows a row for each ID; the model keeps every frame.
    CommFrameLiveView* proxyModel = new CommFrameLiveView;
    proxyModel->setSourceModel(model);

    ui->canFramesView->setModel(proxyModel);
    ui->canFramesView->setItemDelegateForColumn(int(Column::Data), new ChangedBytesDelegate(ui->canFramesView));
    connect(CANConManager::getInstance(), &CANConManager::framesSent, proxyModel, [this, proxyModel](const QVector<CommFrame>& frames) {
        if (!allowCapture) return; // the display is paused
        for (const CommFrame& frame : frames) proxyModel->addSent(frame);
    });
    {
        // Issue #23 7802501983: the two boxes under the table (made with the table's column above). The
        // second one names the time sending started, so it is clear what "new" is counted from.
        auto* showSent = findChild<QCheckBox*>(QStringLiteral("cbShowSentFrames"));
        auto* onlyNew = findChild<QCheckBox*>(QStringLiteral("cbOnlyNewSinceSending"));
        const auto onlyNewText = [onlyNew, proxyModel] {
            const qint64 started = proxyModel->sendingStartedMs();
            const QString text = started ? tr("Only new since sending started at %1")
                                               .arg(QDateTime::fromMSecsSinceEpoch(started).toString(QStringLiteral("HH:mm:ss")))
                                         : tr("Only new since sending started (nothing sent yet)");
            if (onlyNew->text() != text) onlyNew->setText(text);
        };
        onlyNewText();
        connect(showSent, &QCheckBox::toggled, proxyModel, &CommFrameLiveView::setShowSent);
        connect(onlyNew, &QCheckBox::toggled, proxyModel, &CommFrameLiveView::setOnlyNewSinceSending);
        connect(&updateTimer, &QTimer::timeout, onlyNew, onlyNewText);

        // Issue #23 7803210799: the second window. Its own view of the same list keeps only the rows of
        // the frames this program sends; it refreshes with the main table (the GUI tick).
        auto* sentButton = findChild<QPushButton*>(QStringLiteral("btnSentFramesWindow"));
        auto sentWindow = std::make_shared<QPointer<QWidget>>();
        connect(sentButton, &QPushButton::clicked, this, [this, sentWindow] {
            if (!*sentWindow) {
                auto* window = new QWidget(this, Qt::Window);
                window->setObjectName(QStringLiteral("sentFramesWindow"));
                window->setAttribute(Qt::WA_DeleteOnClose);
                window->setWindowTitle(tr("Frames this program sends"));
                auto* table = new QTableView(window);
                table->setObjectName(QStringLiteral("sentFramesView"));
                auto* sent = new CommFrameLiveView(table);
                sent->setOnlySent(true);
                sent->setSourceModel(model);
                table->setModel(sent);
                table->setItemDelegateForColumn(int(Column::Data), new ChangedBytesDelegate(table));
                table->setFont(ui->canFramesView->font());
                table->verticalHeader()->setVisible(false);
                table->setSelectionBehavior(QAbstractItemView::SelectRows);
                table->horizontalHeader()->setStretchLastSection(true);
                connect(CANConManager::getInstance(), &CANConManager::framesSent, sent, [this, sent](const QVector<CommFrame>& frames) {
                    if (!allowCapture) return; // the display is paused
                    for (const CommFrame& frame : frames) sent->addSent(frame);
                });
                connect(&updateTimer, &QTimer::timeout, sent, &CommFrameLiveView::refreshLive);
                auto* layout = new QVBoxLayout(window);
                layout->setContentsMargins(4, 4, 4, 4);
                layout->addWidget(table);
                window->resize(ui->canFramesView->width(), 400);
                *sentWindow = window;
            }
            (*sentWindow)->show();
            (*sentWindow)->raise();
            (*sentWindow)->activateWindow();
        });
    }

    CaptureLocation::applyFieldDefaults(); // before any settings are read or written below
    settingsDialog = new MainSettingsDialog(); //instantiate the settings dialog so it can initialize settings if this is the first run or the config file was deleted.
    settingsDialog->updateSettings(); //write out all the settings. If this is the first run it'll write defaults out.

    readSettings();

    QHeaderView *verticalHeader = ui->canFramesView->verticalHeader();
    verticalHeader->setSectionResizeMode(QHeaderView::Fixed);
    QSettings settings;
    int fontSize = settings.value("Main/FontSize", 9).toUInt();
    QFont sysFont;
    if(settings.value("Main/FontFixedWidth", false).toBool())
        sysFont = QFontDatabase::systemFont(QFontDatabase::FixedFont); //get default fixed width font
    else
        sysFont = QFont();  //get default font
    sysFont.setPointSize(fontSize);
    verticalHeader->setDefaultSectionSize(sysFont.pixelSize());
    verticalHeader->setFont(QFont());
    ui->canFramesView->setFont(sysFont);

    QHeaderView *HorzHdr = ui->canFramesView->horizontalHeader();
    HorzHdr->setFont(QFont());
    HorzHdr->setStretchLastSection(true); //causes the data column to automatically fill the tableview
    connect(HorzHdr, SIGNAL(sectionClicked(int)), this, SLOT(headerClicked(int)));

    lastGraphingWindow = nullptr;
    frameInfoWindow = nullptr;
    playbackWindow = nullptr;
    flowViewWindow = nullptr;
    frameSenderWindow = nullptr;
    dbcMainEditor = nullptr;
    comparatorWindow = nullptr;
    settingsDialog = nullptr;
    udsFirmwareUploaderWindow = nullptr;
    discreteStateWindow = nullptr;
    connectionWindow = nullptr;
    scriptingWindow = nullptr;
    rangeWindow = nullptr;
    dbcFileWindow = nullptr;
    fuzzingWindow = nullptr;
    udsScanWindow = nullptr;
    obd2Window = nullptr;
    motorctrlConfigWindow = nullptr;
    isoWindow = nullptr;
    snifferWindow = nullptr;
    bisectWindow = nullptr;
    signalViewerWindow = nullptr;
    temporalGraphWindow = nullptr;
    dbcComparatorWindow = nullptr;
    canBridgeWindow = nullptr;
    searchWindow = nullptr;
    actNextPreset = nullptr; //made with the Log Notes panel, below
    actUndoMarker = nullptr;
    dbcHandler = DBCHandler::getReference();
    bDirty = false;
    inhibitFilterUpdate = false;
    rxFrames = 0;
    framesPerSec = 0;
    continuousLogging = false;
    continuousLoggingUseFilter = false;
    continuousLogFlushCounter = 0;
    continuousFrameCount = 0;
    continuousFirstUs = continuousLastUs = 0;
    connectedBusCount = 0;

    //handlers for all menu entries
    connect(ui->actionSetup, SIGNAL(triggered(bool)), SLOT(showConnectionSettingsWindow()));
    connect(ui->actionOpen_Log_File, &QAction::triggered, this, &MainWindow::handleLoadFile);
    connect(ui->actionLoad_Log_File_from_GitHub, &QAction::triggered, this, &MainWindow::handleLoadFromGitHub);
    connect(ui->actionGitHub_Account, &QAction::triggered, this, &MainWindow::showGitHubAccount);
    connect(ui->actionSave_Log_File_to_GitHub, &QAction::triggered, this, &MainWindow::handleSaveToGitHub);
    gitHubHelp() = [](const QString &page) { HelpWindow::getRef()->showHelp(page); };
    connect(ui->actionGraph_Dta, &QAction::triggered, this, &MainWindow::showGraphingWindow);
    connect(ui->actionFrame_Data_Analysis, &QAction::triggered, this, &MainWindow::showFrameDataAnalysis);
    connect(ui->actionSave_Log_File, &QAction::triggered, this, &MainWindow::handleSaveFile);
    connect(ui->actionSave_Filtered_Log_File, &QAction::triggered, this, &MainWindow::handleSaveFilteredFile);
    connect(ui->actionLog_Notes, &QAction::triggered, this, &MainWindow::editLogNotes);
    connect(ui->actionAdd_Marker, &QAction::triggered, this, &MainWindow::addLogMarker);
    connect(ui->btnAddMarker, &QAbstractButton::clicked, this, &MainWindow::addLogMarker);
    connect(ui->actionLoad_Filter_Definition, &QAction::triggered, this, &MainWindow::handleLoadFilters);
    connect(ui->actionSave_Filter_Definition, &QAction::triggered, this, &MainWindow::handleSaveFilters);
    connect(ui->action_Playback, &QAction::triggered, this, &MainWindow::showPlaybackWindow);
    connect(ui->actionFlow_View, &QAction::triggered, this, &MainWindow::showFlowViewWindow);
    connect(ui->action_Custom, &QAction::triggered, this, &MainWindow::showFrameSenderWindow);
    connect(ui->actionExit_Application, &QAction::triggered, this, &MainWindow::exitApp);
    // savvycan-cap#7 (maintainer 22:49): File > Restart closes as X does, then starts the program again.
    auto* restartAction = new QAction(tr("Restart"), this);
    restartAction->setObjectName(QStringLiteral("actionRestart"));
    ui->menuFile->insertAction(ui->actionExit_Application, restartAction);
    connect(restartAction, &QAction::triggered, this, &MainWindow::restartApp);
    connect(ui->actionFuzzy_Scope, &QAction::triggered, this, &MainWindow::showFuzzyScopeWindow);
    connect(ui->actionRange_State_2, &QAction::triggered, this, &MainWindow::showRangeWindow);
    connect(ui->actionSave_Decoded_Frames, &QAction::triggered, this, &MainWindow::handleSaveDecoded);
    connect(ui->actionSave_Decoded_Frames_CSV, &QAction::triggered, this, &MainWindow::handleSaveDecodedCsv);
    connect(ui->actionCrop_Log, &QAction::triggered, this, &MainWindow::handleCropLog);
    connect(ui->actionSingle_Multi_State_2, &QAction::triggered, this, &MainWindow::showSingleMultiWindow);
    connect(ui->actionFile_Comparison, &QAction::triggered, this, &MainWindow::showComparisonWindow);
    connect(ui->actionDBC_Comparison, &QAction::triggered, this, &MainWindow::showDBCComparisonWindow);
    connect(ui->actionScripting_INterface, &QAction::triggered, this, &MainWindow::showScriptingWindow);
    connect(ui->actionPreferences, &QAction::triggered, this, &MainWindow::showSettingsDialog);
    auto* peakDriver = new QAction(tr("Download PEAK PCAN Driver (Windows)"), this);
    peakDriver->setObjectName(QStringLiteral("actionDownloadPcanDriver"));
    ui->menuFile->insertAction(ui->actionGitHub_Account, peakDriver);
    connect(peakDriver, &QAction::triggered, this, [this] { PcanDriverPrompt::download(this); });
    {
        // Issue #2: upload to the private R2 bucket (r2dialogs.h). Issue #4 7552123787: "Upload to R2",
        // a folder (packed into a ZIP, then uploaded) or any ZIP (uploaded as it is).
        auto* uploadMenu = new QMenu(tr("Upload to R2"), this);
        uploadMenu->menuAction()->setObjectName(QStringLiteral("actionUploadToR2"));
        auto* uploadFolderAction = uploadMenu->addAction(tr("Folder…"));
        uploadFolderAction->setObjectName(QStringLiteral("actionUploadFolderToR2"));
        auto* uploadZipAction = uploadMenu->addAction(tr("ZIP…"));
        uploadZipAction->setObjectName(QStringLiteral("actionUploadZipToR2"));
        // Issue #23 7803651042: the same two in the Capture Result window's Upload to R2 menu.
        sessionsPanel->uploadMenu()->addAction(uploadFolderAction);
        sessionsPanel->uploadMenu()->addAction(uploadZipAction);
        // Issue #4 7533130257: the one entry for BlueV8's own settings (R2, capture folder, send and
        // diagnostic parameters, with SavvyCAN's GitHub account beside R2). SavvyCAN's own entries
        // (Preferences, GitHub Account) stay as they are.
        auto* settingsAction = new QAction(tr("BlueV8 Settings…"), this);
        settingsAction->setObjectName(QStringLiteral("actionBlueV8Settings"));
        ui->menuFile->insertMenu(ui->actionGitHub_Account, uploadMenu);
        ui->menuFile->insertAction(ui->actionGitHub_Account, settingsAction);
        connect(settingsAction, &QAction::triggered, this,
                [this] { BlueV8SettingsDialog::showShared(this, BlueV8SettingsDialog::Page::Accounts); });
        R2UploadDialog::openSettings = [this](QWidget*) {
            BlueV8SettingsDialog::showShared(this, BlueV8SettingsDialog::Page::Accounts);
        };
        const auto openUpload = [this](R2UploadDialog::Manual kind, const QString& path) {
            if (path.isEmpty()) return;
            auto* dialog = new R2UploadDialog(kind, path, this);
            dialog->setAttribute(Qt::WA_DeleteOnClose);
            dialog->show();
        };
        connect(uploadFolderAction, &QAction::triggered, this, [this, openUpload] {
            openUpload(R2UploadDialog::Manual::Folder,
                       QFileDialog::getExistingDirectory(this, tr("Choose a folder to upload"), CaptureLocation::root()));
        });
        connect(uploadZipAction, &QAction::triggered, this, [this, openUpload] {
            openUpload(R2UploadDialog::Manual::Zip, QFileDialog::getOpenFileName(this, tr("Choose a ZIP to upload"),
                                                                                 CaptureLocation::root(), tr("ZIP (*.zip)")));
        });
    }
    connect(ui->actionUDS_Firmware_Update, &QAction::triggered, this, &MainWindow::showUDSFirmwareUploaderWindow);
    connect(ui->actionDBC_File_Manager, &QAction::triggered, this, &MainWindow::showDBCFileWindow);
    connect(ui->actionFuzzing, &QAction::triggered, this, &MainWindow::showFuzzingWindow);
    connect(ui->actionUDS_Scanner, &QAction::triggered, this, &MainWindow::showUDSScanWindow);
    connect(ui->actionOBD2_Poller, &QAction::triggered, this, &MainWindow::showObd2Window);
    connect(ui->actionISO_TP_Decoder, &QAction::triggered, this, &MainWindow::showISOInterpreterWindow);
    connect(ui->actionSniffer, &QAction::triggered, this, &MainWindow::showSnifferWindow);
    connect(ui->actionMotorControlConfig, &QAction::triggered, this, &MainWindow::showMCConfigWindow);
    connect(ui->actionCapture_Bisector, &QAction::triggered, this, &MainWindow::showBisectWindow);
    connect(ui->actionSignal_Viewer, &QAction::triggered, this, &MainWindow::showSignalViewer);
    connect(ui->actionSave_Continuous_Logfile, &QAction::triggered, this, &MainWindow::handleContinousLogging);
    connect(ui->actionSave_Continuous_Filtered_Logfile, &QAction::triggered, this, &MainWindow::handleContinousLoggingFiltered);
    connect(ui->actionTemporal_Graph, &QAction::triggered, this, &MainWindow::showTemporalGraphWindow);
    connect(ui->actionCAN_Bridge, &QAction::triggered, this, &MainWindow::showCANBridgeWindow);
    connect(ui->actionFrame_Search, &QAction::triggered, this, &MainWindow::showSearchWindow);

    //handlers fror interactions with the main can frame view table
    connect(ui->canFramesView, &QAbstractItemView::clicked, this, &MainWindow::gridClicked);
    connect(ui->canFramesView, &QAbstractItemView::doubleClicked, this, &MainWindow::gridDoubleClicked);
    ui->canFramesView->setContextMenuPolicy(Qt::CustomContextMenu);

    copyAct = new QAction(tr("Copy"), this);
    copyAct->setShortcut(QKeySequence::Copy);
    connect(copyAct, &QAction::triggered, this, &MainWindow::copyFromTable);
    ui->canFramesView->addAction(copyAct);
    connect(ui->canFramesView, &QAbstractItemView::customContextMenuRequested, this, &MainWindow::gridContextMenuRequest);

    connect(model, &CommFrameModel::updatedFiltersList, this, &MainWindow::updateFilterList);
    connect(CANConManager::getInstance(), &CANConManager::framesReceived, model,
            [this](CANConnection* connection, const QVector<CommFrame>& frames) {
        // The AFM simulation does not refresh the frame list (a replay reads it); a JS run on a
        // capture takes its input from the session, so the capture's list refreshes as usual.
        // Issue #4 7533294804: nor does a run on a send session, which is the capture of its Start.
        if (afmPanel && afmPanel->isBusy() && !afmPanel->runsWithCapture() && !(sendSessionWindow && sendSessionWindow->running())) return;
        model->addFrames(connection, frames);
    });
    //new implementation for continuous logging
    connect(CANConManager::getInstance(), &CANConManager::framesReceived, this, &MainWindow::logReceivedFrame);

    connect(ui->cbAutoScroll, &QAbstractButton::toggled, this, &MainWindow::interpretAutoScroll);
    connect(ui->cbInterpret, &QAbstractButton::toggled, this, &MainWindow::interpretToggled);
    connect(ui->cbOverwrite, &QAbstractButton::toggled, this, &MainWindow::overwriteToggled);
    connect(ui->cbChangingOnly, &QAbstractButton::toggled, this, &MainWindow::changingOnlyToggled);
    connect(ui->cbPersistentFilters, &QAbstractButton::toggled, this, &MainWindow::presistentFiltersToggled);
    connect(ui->listFilters, &QListWidget::itemChanged, this, &MainWindow::filterListItemChanged);
    connect(ui->listBusFilters, &QListWidget::itemChanged, this, &MainWindow::busFilterListItemChanged);
    connect(ui->listDirFilters, &QListWidget::itemChanged, this, &MainWindow::dirFilterListItemChanged);
    connect(ui->listLengthFilters, &QListWidget::itemChanged, this, &MainWindow::lengthFilterListItemChanged);

    connect(ui->btnCaptureToggle, &QAbstractButton::clicked, this, &MainWindow::toggleCapture);
    connect(ui->btnClearFrames, &QAbstractButton::clicked, this, &MainWindow::clearFrames);
    connect(ui->btnNormalize, &QAbstractButton::clicked, this, &MainWindow::normalizeTiming);
    connect(ui->btnFilterAll, &QAbstractButton::clicked, this, &MainWindow::filterSetAll);
    connect(ui->btnFilterNone, &QAbstractButton::clicked, this, &MainWindow::filterClearAll);
    connect(ui->btnExpandAll, &QAbstractButton::clicked, this, &MainWindow::expandAllRows);
    connect(ui->btnCollapseAll, &QAbstractButton::clicked, this, &MainWindow::collapseAllRows);

    connect(ui->tableSimpleSender, SIGNAL(cellChanged(int,int)), this, SLOT(onSenderCellChanged(int,int)));

    //Frame count column should be hidden by default. Only used in overwrite mode
    ui->canFramesView->hideColumn((int)Column::FrameCount);
    //If overwrite mode was restored from settings, show the column again
    if (ui->cbOverwrite->isChecked()) {
        ui->canFramesView->showColumn((int)Column::FrameCount);
    }

    lbStatusConnected.setText(tr("Connected to 0 buses"));
    lbHelp.setText(tr("Press F1 on any screen for help"));
    lbHelp.setAlignment(Qt::AlignCenter);
    QFont boldFont;
    boldFont.setBold(true);
    lbHelp.setFont(boldFont);
    updateFileStatus();
    //lbStatusDatabase.setText(tr("No DBC database loaded"));
    ui->statusBar->insertWidget(0, &lbStatusConnected, 1);
    ui->statusBar->insertWidget(1, &lbStatusFilename, 1);
    ui->statusBar->insertWidget(2, &lbHelp, 1);
    //ui->statusBar->addWidget(&lbStatusDatabase);
    ui->lblRemoteConn->setVisible(false);
    ui->lineRemoteKey->setVisible(false);

    ui->lbFPS->setText("0");
    ui->lbNumFrames->setText("0");

    // Prevent annoying accidental horizontal scrolling when filter list is populated with long interpreted message names
    ui->listFilters->horizontalScrollBar()->setEnabled(false);
    // Allow drag-select and Shift/Ctrl+click multi-selection in the ID filter list
    ui->listFilters->setSelectionMode(QAbstractItemView::ExtendedSelection);
    ui->listFilters->installEventFilter(this);

    // Wrapping filter lists: items reflow on resize and height is recalculated via event filter
    ui->listBusFilters->setWrapping(true);
    ui->listBusFilters->setResizeMode(QListView::Adjust);
    ui->listDirFilters->setWrapping(true);
    ui->listDirFilters->setResizeMode(QListView::Adjust);
    ui->listLengthFilters->setWrapping(true);
    ui->listLengthFilters->setResizeMode(QListView::Adjust);
    ui->listBusFilters->installEventFilter(this);
    ui->listDirFilters->installEventFilter(this);
    ui->listLengthFilters->installEventFilter(this);

    // Restore or default splitterLeft after the window has real geometry.
    // QTimer::singleShot(0) defers to first event loop tick.
    QTimer::singleShot(0, this, [this]() {
        QSettings s;
        QByteArray state = s.value("Main/SplitterLeft").toByteArray();
        if (!state.isEmpty()) {
            ui->splitterLeft->restoreState(state);
        } else {
            int h = ui->splitterLeft->height();
            if (h > 0)
                ui->splitterLeft->setSizes({h * 3 / 4, h / 4}); // 75% frame table, 25% send panel
        }
    });

    ui->leSearchFilter->setClearButtonEnabled(true);
    connect(ui->leSearchFilter, &QLineEdit::textChanged, this, &MainWindow::onSearchFilterChanged);

    //Log Notes panel, hidden until a log with notes is loaded or it's turned on in the File menu
    logNotesPanel = new LogNotesPanel(this);
    addDockWidget(Qt::RightDockWidgetArea, logNotesPanel);
    logNotesPanel->setVisible(QSettings().value("LogNotes/PanelVisible", false).toBool());
    connect(logNotesPanel, &LogNotesPanel::editRequested, this, &MainWindow::editLogNotes);
    connect(logNotesPanel, &LogNotesPanel::addMarkerRequested, this, &MainWindow::addLogMarker);
    connect(logNotesPanel, &LogNotesPanel::markerActivated, this, &MainWindow::goToLogTime);
    QAction *showNotesAction = logNotesPanel->toggleViewAction();
    showNotesAction->setText(tr("Show Log Notes Panel"));
    const QList<QAction *> fileActions = ui->menuFile->actions();
    ui->menuFile->insertAction(fileActions.value(int(fileActions.indexOf(ui->actionLog_Notes)) + 1), showNotesAction);

    //marker presets: after Add Marker in the File menu. Their keys work in every SavvyCAN window (e.g. with a graph
    //in front), so they're application shortcuts; MarkerPresetsDialog only lets keys nothing else uses be picked.
    actNextPreset = new QAction(tr("Add Next Preset Marker"), this);
    actNextPreset->setShortcutContext(Qt::ApplicationShortcut);
    connect(actNextPreset, &QAction::triggered, this, &MainWindow::addNextPresetMarker);
    actUndoMarker = new QAction(tr("Undo Last Marker"), this);
    actUndoMarker->setShortcutContext(Qt::ApplicationShortcut);
    connect(actUndoMarker, &QAction::triggered, this, &MainWindow::undoLastMarker);
    QAction *actPresets = new QAction(tr("Marker Presets..."), this);
    connect(actPresets, &QAction::triggered, this, &MainWindow::showMarkerPresets);
    const QList<QAction *> menuActions = ui->menuFile->actions();
    QAction *afterAddMarker = menuActions.value(int(menuActions.indexOf(ui->actionAdd_Marker)) + 1);
    ui->menuFile->insertActions(afterAddMarker, { actNextPreset, actUndoMarker, actPresets });
    connect(logNotesPanel, &LogNotesPanel::presetActivated, this, &MainWindow::addPresetMarker);
    connect(logNotesPanel, &LogNotesPanel::undoMarkerRequested, this, &MainWindow::undoLastMarker);
    connect(logNotesPanel, &LogNotesPanel::presetsRequested, this, &MainWindow::showMarkerPresets);
    markerPresets = MarkerPresets::load();
    applyMarkerPresets();
    updateLogNotesPanel();

    connect(&updateTimer, &QTimer::timeout, this, &MainWindow::tickGUIUpdate);
    connect(&updateTimer, &QTimer::timeout, this, &MainWindow::checkPendingCaptureClose);
    updateTimer.setInterval(250);
    updateTimer.start();

    elapsedTime = new QElapsedTimer;
    elapsedTime->start();
    // Issue #15 item 7: the frame table on its own timer (UI Frame Refresh); the display values are
    // taken now and after each BlueV8 Settings Save.
    connect(&frameRefreshTimer, &QTimer::timeout, this, &MainWindow::refreshFrameTable);
    applyDisplaySettings();
    frameRefreshTimer.start();
    BlueV8SettingsDialog::displaySaved = [this] { applyDisplaySettings(); };

    isConnected = false;
    allowCapture = true;

    //create a temporary frame to be able to capture the correct
    //default height of an item in the table. Need to do this in case
    //of scaling or font differences between different computers.
    CommFrame temp;
    temp.setBus(0);
    temp.setFrameId(0x100);
    temp.setReceived(true);
    temp.setTimeStamp(CommFrame::TimeStamp(0, 100000000));
    model->addFrame(temp, true);
    ui->canFramesView->resizeRowToContents(0);      // Resize the row to fit the contents so we get a proper height value
    qApp->processEvents();
    refreshFrameTable(); //force a GUI refresh so that the row exists to measure
    normalRowHeight = ui->canFramesView->rowHeight(0);
    if (normalRowHeight == 0) normalRowHeight = 30; //should not be necessary but provides a sane number if something stupid happened.
    qDebug() << "normal row height = " << normalRowHeight;
    model->clearFrames();

    ui->canFramesView->verticalHeader()->setDefaultSectionSize(normalRowHeight);    // Set the default height for all rows to the height that was calculated

    //connect(CANConManager::getInstance(), CANConManager::connectionStatusUpdated, this, MainWindow::connectionStatusUpdated);
    connect(CANConManager::getInstance(), SIGNAL(connectionStatusUpdated(int)), this, SLOT(connectionStatusUpdated(int)));

    //Automatically create the connection window so it can be updated even if we never opened it.
    connectionWindow = new ConnectionWindow();
    connect(this, SIGNAL(suspendCapturing(bool)), connectionWindow, SLOT(setSuspendAll(bool)));

    //these either are unfinished/not working or are not for general use. But,they exist
    //so if you want to enable them and play with them then go for it.
    //ui->actionFirmware_Update->setVisible(false);
    ui->actionMotorControlConfig->setVisible(false);
    ui->actionSingle_Multi_State_2->setVisible(false);

    QStringList headers;
    headers << "En" << "Bus" << "ID" << "Ext" << "Rem" << "Data"
            << "Interval" << "Count";
    ui->tableSimpleSender->setColumnCount(8);
    ui->tableSimpleSender->setColumnWidth(SIMP_COL::SC_COL_EN, 70);
    ui->tableSimpleSender->setColumnWidth(SIMP_COL::SC_COL_BUS, 70);
    ui->tableSimpleSender->setColumnWidth(SIMP_COL::SC_COL_ID, 70);
    ui->tableSimpleSender->setColumnWidth(SIMP_COL::SC_COL_EXT, 70);
    ui->tableSimpleSender->setColumnWidth(SIMP_COL::SC_COL_REM, 70);
    ui->tableSimpleSender->setColumnWidth(SIMP_COL::SC_COL_DATA, 300);
    ui->tableSimpleSender->setColumnWidth(SIMP_COL::SC_COL_INTERVAL, 100);
    ui->tableSimpleSender->setColumnWidth(SIMP_COL::SC_COL_COUNT, 100);
    ui->tableSimpleSender->setHorizontalHeaderLabels(headers);

    createSenderRow();

    frameSender = new FrameSenderObject(model->getListReference());

    frameSender->initialize(); //creates the thread and sets things up
    frameSender->startSending(); //start the timer in the object so enabled things can send

    installEventFilter(this);
}

MainWindow::~MainWindow()
{
    // The settings hooks call into this window.
    BlueV8SettingsDialog::changeCaptureFolder = nullptr;
    BlueV8SettingsDialog::displaySaved = nullptr;
    R2UploadDialog::openSettings = nullptr;
    // Child removal/destruction can deliver events after the Ui helper is freed.
    removeEventFilter(this);
    ui->listFilters->removeEventFilter(this);
    ui->listBusFilters->removeEventFilter(this);
    ui->listDirFilters->removeEventFilter(this);
    ui->listLengthFilters->removeEventFilter(this);
    updateTimer.stop();
    frameRefreshTimer.stop();
    if (continuousLogging && !FrameFileIO::closeContinuousNative())
        qWarning() << "Continuous log finalization failed:" << FrameFileIO::continuousLogError();
    frameSender->finalize();
    delete frameSender;
    killEmAll(); //Ride the lightning
    delete ui;
    delete model;
    delete elapsedTime;
    delete dbcHandler;
}

//kill every sub window that could be open. At the moment a hard coded list
//but eventually each window should be registered and be able to be iterated.
void MainWindow::killEmAll()
{
    foreach (GraphingWindow *win, graphWindows)
    {
        killWindow(win);
    }
    killWindow(frameInfoWindow);
    killWindow(playbackWindow);
    killWindow(flowViewWindow);
    killWindow(frameSenderWindow);
    killWindow(comparatorWindow);
    killWindow(dbcMainEditor);
    killWindow(settingsDialog);
    killWindow(discreteStateWindow);
    killWindow(scriptingWindow);
    killWindow(rangeWindow);
    killWindow(dbcFileWindow);
    killWindow(fuzzingWindow);
    killWindow(udsScanWindow);
    killWindow(obd2Window);
    killWindow(isoWindow);
    killWindow(snifferWindow);
    killWindow(bisectWindow);
    killWindow(udsFirmwareUploaderWindow);
    killWindow(motorctrlConfigWindow);
    killWindow(signalViewerWindow);
    killWindow(temporalGraphWindow);
    killWindow(canBridgeWindow);

    //trying to kill this window can cause a fault to happen. It's closed last just in case.
    killWindow(connectionWindow);
}

//forcefully close the window, kill it, and salt the earth
//note, for some stupid reason this function causes a seg fault
//it seems that when it runs just before the program closes it'll
//fault out when trying to close the connection window. I assume
//this could be because that window has long running threads open and doesn't
//close quickly or maybe cleanly. Investigate.
void MainWindow::killWindow(QDialog *win)
{
    if (win)
    {
        win->close();
        delete win;
        win = nullptr;
    }
}

void MainWindow::exitApp()
{
    mStartAfterClose = {}; // Exit after a Restart that is still closing: the last choice counts
    this->close(); // closeEvent finalizes logging and can reject the close on failure
}

// savvycan-cap#7 (maintainer 22:49): "点击重启，软件自动关闭再打开". The same executable with the
// same arguments, once the close has ended the program.
void MainWindow::restartApp()
{
    closeThenStart(QCoreApplication::applicationFilePath(), QCoreApplication::arguments().mid(1));
}

// The close is exactly X's: the live session is stopped and saved by the close rules, and every
// question can still cancel it, which also cancels the start.
void MainWindow::closeThenStart(const QString &program, const QStringList &arguments, const QByteArray &sha256)
{
    mStartAfterClose = {program, arguments, sha256};
    close();
}

void MainWindow::checkForUpdate()
{
    auto* updater = new AppUpdater(AppUpdate::parseVersion(BlueV8Build::version()), this);
    connect(updater, &AppUpdater::newerVersion, this, [this, updater] { offerUpdate(updater, AppUpdate::downloadPath()); });
    updater->check();
}

// Review H1 (guard): the update's close (as X: it ends the live session and shuts the PCAN connections)
// waits while something it would stop or cancel is under way: the Send Logic, a capture or send session
// (running, starting, stopping, or its records still being closed), the Start/Stop button's work, an
// Upload Selected or a check, ZIP or Upload of Capture Result, an R2 upload, an open dialog, or a close
// that is already running.
bool MainWindow::updateMustWait() const
{
    if (afmPanel && afmPanel->isBusy()) return true;
    if (mCaptureStarting && mCaptureStarting()) return true;
    for (auto* connection : CANConManager::getInstance()->getConnections()) {
        const auto s = connection->captureControlState();
        if (s.supported && (s.active || s.startInFlight || s.stopInFlight)) return true;
    }
    if (sendSessionWindow && sendSessionWindow->exitWaits()) return true;
    if (sessionsPanel && (sessionsPanel->uploadingSelected() || sessionsPanel->working())) return true;
    if (BlueV8Load::shared().networkActive.load()) return true;
    if (QApplication::activeModalWidget()) return true;
    return mClosePreflightInProgress || mClosePending || mCloseStopping || mCloseAfterAfm;
}

// savvycan-cap#7 (maintainer 22:48): "如果有新版本，启动软件后就弹出菜单问要不要下载更新". Download: the
// installer is downloaded and its SHA-256 checked against GitHub's; only a file that matches is
// started, after the program has closed (the installer cannot replace a running SavvyCAN.exe).
// Later: nothing; the next start asks again.
void MainWindow::offerUpdate(AppUpdater *updater, const QString &downloadPath)
{
    const QString version = updater->release().version;
    QMessageBox question(QMessageBox::Question, tr("BlueV8 Update"),
        tr("A new version %1 is available. Download the update?").arg(version), QMessageBox::NoButton, this);
    auto* download = question.addButton(tr("Download"), QMessageBox::AcceptRole);
    auto* later = question.addButton(tr("Later"), QMessageBox::RejectRole);
    question.setDefaultButton(later); // review M2: Enter does not start a download
    question.exec();
    if (question.clickedButton() != download) return;

    auto* progress = new QProgressDialog(tr("Downloading BlueV8 %1…").arg(version), QString(), 0, 0, this);
    progress->setObjectName(QStringLiteral("updateProgress"));
    progress->setWindowTitle(tr("BlueV8 Update"));
    progress->setCancelButton(nullptr);
    // Not modal: a modal QProgressDialog processes events inside setValue, where the end of the
    // download could delete it. The program stays usable while it downloads.
    progress->setWindowModality(Qt::NonModal);
    progress->setMinimumDuration(0);
    progress->setAutoClose(false);
    progress->setAutoReset(false);
    progress->show();
    connect(updater, &AppUpdater::downloadProgress, progress, [progress](qint64 received, qint64 total) {
        if (total <= 0) return;
        progress->setMaximum(100);
        progress->setValue(int(received * 100 / total));
    });
    QPointer<QProgressDialog> shown(progress);
    // The window goes when the download fails or the install starts: deleted at once (not deleteLater),
    // so it is not left on screen behind the warning below; that is not a cancel.
    const auto dismiss = [updater, shown] {
        if (!shown) return;
        shown->disconnect(updater);
        delete shown.data();
    };
    // Review M2: closing this window (X: canceled, Esc: rejected) cancels the download or the install
    // that waits for it (below): nothing closes or is installed, and the file is removed. Deleted, so
    // its reset() cannot show it again.
    const auto cancel = [updater, shown] {
        updater->cancel();
        if (shown) shown->deleteLater();
    };
    connect(progress, &QProgressDialog::canceled, updater, cancel);
    connect(progress, &QDialog::rejected, updater, cancel);
    connect(updater, &AppUpdater::downloaded, this, [this, updater, shown, dismiss, version](const QString &path) {
        if (!shown) return;
        const QByteArray sha256 = updater->release().sha256;
        // Review H1: the close that installs it never interrupts work (updateMustWait); until then this
        // window stays, says so in one line, and closing it cancels the install. Checked on every tick.
        shown->setLabelText(tr("BlueV8 %1 is ready; it installs once the current work has ended.").arg(version));
        const auto installWhenIdle = [this, dismiss, path, sha256] {
            if (updateMustWait()) return;
            const QString installer = path;
            const QByteArray digest = sha256;
            dismiss(); // also ends this check (the window is its context)
            closeThenStart(installer, {}, digest);
        };
        connect(&updateTimer, &QTimer::timeout, shown.data(), installWhenIdle);
        installWhenIdle();
    });
    connect(updater, &AppUpdater::downloadFailed, this, [this, dismiss, version](const QString &reason) {
        dismiss();
        QMessageBox::warning(this, tr("BlueV8 Update"), tr("BlueV8 %1 was not installed.\n\n%2").arg(version, reason));
    });
    updater->download(downloadPath);
}


//the close event can be trapped and ignored so put unsaved warnings in here so the user can abort the program closing if they forgot to save things.
void MainWindow::checkPendingCaptureClose()
{
    if (!mClosePending || mCloseTracePromptInProgress) return;
    bool waiting = false;
    QStringList failures;
    const auto failure = [](CANConnection* connection, const CANConnection::CaptureControlState& s) {
        return QObject::tr("%1: device release %2; diagnostics %3; Trace naming %4; operation %5\n%6")
            .arg(connection->getPort())
            .arg(s.deviceReleased ? QObject::tr("confirmed") : QObject::tr("UNKNOWN"))
            .arg(s.diagnosticsComplete ? QObject::tr("complete") : QObject::tr("pending"))
            .arg(s.namingComplete ? QObject::tr("complete") : QObject::tr("unconfirmed"))
            .arg(s.operation, s.health);
    };
    QList<QPointer<CANConnection>> connections;
    for (auto* connection : CANConManager::getInstance()->getConnections()) connections.append(connection);
    for (const auto& guarded : connections) {
        if (!guarded) continue; // modal risk confirmation may remove a connection
        auto* connection = guarded.data();
        // Subscribe before observing in-flight state. A Worker can complete
        // during the snapshot; queued delivery also prevents synchronous
        // completion from reentering this close transaction.
        const auto delivery = Qt::ConnectionType(Qt::QueuedConnection | Qt::UniqueConnection);
        connect(connection, &CANConnection::captureStartFinished,
                this, &MainWindow::checkPendingCaptureClose, delivery);
        connect(connection, &CANConnection::captureControlFinished,
                this, &MainWindow::checkPendingCaptureClose, delivery);
        const auto info = connection->captureControlState();
        if (!info.supported || info.retirementReady) continue;
        if (info.startInFlight) {
            waiting = true;
            continue;
        }
        if (info.stopInFlight) {
            if (info.retirementInFlight && !mCloseRetirementRequests.contains(connection)) {
                mCloseRetirementRequests.append(connection);
                connect(connection, &QObject::destroyed, this, [this, connection] {
                    mCloseRetirementRequests.removeAll(connection);
                });
            }
            waiting = true;
            continue;
        }
        if (mCloseRetirementRequests.contains(connection)) {
            if (info.deviceReleased && info.namingPending && !mCloseAcknowledgedTraceFiles.contains(connection)) {
                QPointer<CANConnection> retained(connection);
                mCloseTracePromptInProgress = true;
                const auto answer = QMessageBox::question(this, tr("Trace files incomplete"),
                    tr("The PCAN device has been released, but Trace files could not be finalized. "
                       "The recording remains failed or unverified. Existing files will be retained.\n%1\n"
                       "Exit with incomplete Trace files?").arg(info.directory),
                    QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
                mCloseTracePromptInProgress = false;
                if (answer != QMessageBox::Yes) {
                    mClosePending = false; mClosePrepared = false;
                    mCloseRetirementRequests.clear();
                    mStartAfterClose = {}; // savvycan-cap#7: no restart or update without the close
                    return;
                }
                if (!retained) continue;
                mCloseAcknowledgedTraceFiles.append(retained);
                if (retained->requestCaptureShutdownWithFileFailure()) { waiting = true; continue; }
            }
            failures.append(failure(connection, info));
            continue;
        }
        if (connection->requestCaptureShutdown()) {
            mCloseRetirementRequests.append(connection);
            connect(connection, &QObject::destroyed, this, [this, connection] {
                mCloseRetirementRequests.removeAll(connection);
            });
            waiting = true;
        } else {
            const auto after = connection->captureControlState();
            if (after.retirementReady) continue;
            if (after.startInFlight || after.stopInFlight) waiting = true;
            else failures.append(failure(connection, after));
        }
    }
    if (waiting) return;
    if (!failures.isEmpty()) {
        mClosePending = false;
        mClosePrepared = false;
        mCloseRetirementRequests.clear();
        mStartAfterClose = {};
        QMessageBox::warning(this, tr("PCAN shutdown incomplete"),
            tr("PCAN shutdown is not confirmed. The connection owner is retained. Resolve the reported error and close again.\n\n") + failures.join("\n\n"));
        return;
    }
    mClosePending = false;
    mCloseRetirementRequests.clear();
    QTimer::singleShot(0, this, [this] { close(); });
}

// Issue #18 7586310248: something of the live session is still to finish before the program may end:
// the Send Logic running, a Start or Stop in flight, a capture not yet asked to Stop, a send session's
// records being closed or its folder not yet renamed (SendSessionWindow::exitWaits). A Stop that did
// not complete is not waited for: the PCAN shutdown in closeEvent reports it, as before.
bool MainWindow::sessionToFinish() const
{
    if (afmPanel && afmPanel->isBusy()) return true;
    bool failed = false;
    for (auto* connection : CANConManager::getInstance()->getConnections()) {
        const auto s = connection->captureControlState();
        if (!s.supported) continue;
        if (s.startInFlight || s.stopInFlight) return true;
        if (s.active && !mExitStopped.contains(connection)) return true; // its Stop comes on the next tick
        if (s.active || s.stopPending || s.releaseUnknown) failed = true;
    }
    if (failed) return false;
    return sendSessionWindow && sendSessionWindow->exitWaits();
}

// Ends the live session as the Stop button does: the Send Logic first, then the send session or the
// capture. Each is asked once per close.
void MainWindow::stopForExit()
{
    if (afmPanel && afmPanel->isBusy()) {
        if (!mExitLogicStopped) { mExitLogicStopped = true; afmPanel->stopSending(); }
        return; // the session is stopped once the logic has ended
    }
    for (auto* connection : CANConManager::getInstance()->getConnections()) {
        const auto s = connection->captureControlState();
        if (!s.supported || !s.active || s.startInFlight || s.stopInFlight || mExitStopped.contains(connection)) continue;
        mExitStopped.append(connection);
        if (sendSessionWindow && sendSessionWindow->runsOn(connection)) sendSessionWindow->stop();
        else connection->requestCaptureStop();
    }
}

void MainWindow::continueCloseAfterStop()
{
    if (!mCloseStopping) return;
    if (sessionToFinish()) { stopForExit(); return; }
    mCloseStopping = false;
    QTimer::singleShot(0, this, [this] { close(); });
}

bool MainWindow::nativeEvent(const QByteArray &eventType, void *message, qintptr *result)
{
#ifdef Q_OS_WIN
    // Issue #18 7586310248: a Windows shutdown or sign-out first ends the live session as Stop does;
    // Windows waits (showing the reason) until its files are final, then ends the program.
    const MSG* msg = static_cast<const MSG*>(message);
    if (msg && msg->message == WM_QUERYENDSESSION && !mEndingSession && sessionToFinish()) {
        mEndingSession = true;
        if (!mCloseStopping) { mExitStopped.clear(); mExitLogicStopped = false; }
        const HWND window = reinterpret_cast<HWND>(winId());
        ShutdownBlockReasonCreate(window, L"BlueV8 is stopping the capture and saving its files");
        QEventLoop wait;
        QTimer poll;
        poll.setInterval(50);
        connect(&poll, &QTimer::timeout, &wait, [this, &wait] {
            if (sessionToFinish()) stopForExit();
            else wait.quit();
        });
        stopForExit();
        poll.start();
        wait.exec();
        ShutdownBlockReasonDestroy(window);
        mEndingSession = false;
    }
#endif
    return QMainWindow::nativeEvent(eventType, message, result);
}

void MainWindow::closeEvent(QCloseEvent *event)
{
    // Review L4: X (a close from the window system) is the operator's choice to exit, as File > Exit is,
    // also while the close of a Restart or an update still waits: the last choice counts.
    if (event->spontaneous()) mStartAfterClose = {};
    // A modal confirmation can process another close event. Only one preflight
    // or asynchronous retirement transaction may run at a time.
    if (mClosePreflightInProgress || mClosePending || mCloseStopping) { event->ignore(); return; }
    // Keep the driver and logic owners alive until the AFM session has ended.
    if (afmPanel && afmPanel->isBusy()) {
        mCloseAfterAfm = true;
        afmPanel->stopSending();
        event->ignore();
        return;
    }
    mClosePreflightInProgress = true;
    auto preflightFinished = qScopeGuard([this] { mClosePreflightInProgress = false; });
    if (!mClosePrepared) {
        mCloseConfirmedDBC.clear();
        mCloseAcknowledgedTraceFiles.clear();
        mExitStopped.clear();
        mExitLogicStopped = false;
    }
    const auto confirmed = [this](DBCFile* file) {
        for (const auto& approval : mCloseConfirmedDBC)
            if (approval.file == file && approval.revision == file->getDirtyRevision()) return true;
        return false;
    };
    const auto cancel = [&] { mClosePrepared = false; mStartAfterClose = {}; event->ignore(); };
    // Revalidate on the final close too. An unchanged approval survives the
    // asynchronous wait; edits to an already dirty DBC require a new decision.
    for (int i = 0; i < dbcHandler->getFileCount(); ++i) {
        QPointer<DBCFile> file = dbcHandler->getFileByIdx(i);
        if (file->getDirtyFlag() && !confirmed(file)) {
            const auto revision = file->getDirtyRevision();
            if (QMessageBox::question(this, "Unsaved DBC", "DBC File:\n" + file->getFilename() +
                "\nAppears to have unsaved changes\nReally close without saving?",
                QMessageBox::Yes | QMessageBox::No) != QMessageBox::Yes) { cancel(); return; }
            mCloseConfirmedDBC.append({file, revision});
        }
    }
    // A later CSV open can clear FrameFileIO's error. Preserve the failure
    // until an explicit exit decision; ask before closing any new active CSV.
    if (!mFailedCSVs.isEmpty()) {
        const auto failures = mFailedCSVs;
        QStringList details;
        for (const auto& failure : failures)
            details.append(failure.filename + '\n' + failure.error);
        if (QMessageBox::question(this, tr("CSV log incomplete"),
            tr("CSV logs failed and may be incomplete.\n%1\nClose anyway?").arg(details.join("\n\n")),
            QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes) { cancel(); return; }
        const auto lastShown = failures.last().id;
        mFailedCSVs.removeIf([lastShown](const FailedCSV& failure) { return failure.id <= lastShown; });
    }
    // Modal questions can process edits or DBC-list changes. Never use an
    // approval for a revision that changed while another question was open.
    for (int i = 0; i < dbcHandler->getFileCount(); ++i) {
        auto* file = dbcHandler->getFileByIdx(i);
        if (file->getDirtyFlag() && !confirmed(file)) { cancel(); return; }
    }
    if (!mFailedCSVs.isEmpty()) { cancel(); return; }
    // Revalidate the live CSV on the final close too. A failed close vetoes
    // this attempt; a later attempt acknowledges risk without repeating I/O.
    if (continuousLogging && !stopContinuousLog()) { cancel(); return; }
    mClosePrepared = true;
    // Issue #18 7586310248 (maintainer: X does not end the program at once, it handles the data first):
    // the live session is ended as Stop does and the window waits until its files are final: the
    // logic stopped, the capture stopped (TRC closed and named, session.json written), a send
    // session's records closed and its folder renamed. Then the PCAN connections are shut down below.
    if (sessionToFinish()) {
        mCloseStopping = true;
        event->ignore();
        stopForExit();
        return; // continueCloseAfterStop closes again on the update tick
    }

    for (auto* connection : CANConManager::getInstance()->getConnections()) {
        const auto info = connection->captureControlState();
        if (info.supported && !info.retirementReady) {
            mClosePending = true;
            event->ignore();
            checkPendingCaptureClose();
            return;
        }
    }
    mCloseRetirementRequests.clear();
    removeEventFilter(this);
    writeSettings();
    mStartAfterExit = mStartAfterClose; // savvycan-cap#7: main() starts it after the program ends
    event->accept();
    QApplication::quit();
}

bool MainWindow::eventFilter(QObject *obj, QEvent *event)
{
    // Space key on the ID filter list: toggle checkbox state for all selected items
    if (obj == ui->listFilters && event->type() == QEvent::KeyPress) {
        QKeyEvent *ke = static_cast<QKeyEvent*>(event);
        if (ke->key() == Qt::Key_Space) {
            QList<QListWidgetItem*> selected = ui->listFilters->selectedItems();
            if (!selected.isEmpty()) {
                Qt::CheckState newState = (selected.first()->checkState() == Qt::Checked)
                                          ? Qt::Unchecked : Qt::Checked;
                inhibitFilterUpdate = true;
                for (QListWidgetItem *item : selected)
                    item->setCheckState(newState);
                inhibitFilterUpdate = false;
                QList<QPair<int,bool>> updates;
                updates.reserve(selected.size());
                for (QListWidgetItem *item : selected)
                    updates.append({FilterUtility::getIdAsInt(item), newState == Qt::Checked});
                model->setFilterStatesBatch(updates);
                manageRowExpansion();
                return true;
            }
        }
    }
    // Recalculate height of wrapping filter lists when they are resized (panel drag etc.)
    if ((obj == ui->listBusFilters || obj == ui->listDirFilters || obj == ui->listLengthFilters)
        && event->type() == QEvent::Resize) {
        QListWidget *list = qobject_cast<QListWidget*>(obj);
        QTimer::singleShot(0, this, [this, list]() {
            if (list->count() > 0) {
                QRect r = list->visualItemRect(list->item(list->count() - 1));
                int h = r.bottom() + 1 + 2 * list->frameWidth();
                if (h > 0 && h != list->height()) list->setFixedHeight(h);
            }
        });
        return false;
    }
    if (event->type() == QEvent::KeyRelease) {
        QKeyEvent *keyEvent = static_cast<QKeyEvent *>(event);
        switch (keyEvent->key())
        {
        case Qt::Key_F1:
            HelpWindow::getRef()->showHelp("mainscreen.md");
            return true;
            break;
        }
        return false;
    } else {
        // standard event processing
        return QObject::eventFilter(obj, event);
    }
    return false;
}


void MainWindow::updateSettings()
{
    readUpdateableSettings();
    emit settingsUpdated();
}

void MainWindow::readSettings()
{
    QSettings settings;
    if (settings.value("Main/SaveRestorePositions", false).toBool())
    {
        resize(settings.value("Main/WindowSize", QSize(800, 750)).toSize());
        move(Utility::constrainedWindowPos(settings.value("Main/WindowPos", QPoint(100, 100)).toPoint()));

        // At least both times of a live row (issue #22 7786588058), whatever width was saved.
        ui->canFramesView->setColumnWidth(0, qMax(settings.value("Main/TimeColumn", 150).toInt(),
            ui->canFramesView->fontMetrics().horizontalAdvance(QStringLiteral("00:00:00 – 00:00:00")) + 16)); //time stamp
        ui->canFramesView->setColumnWidth(1, settings.value("Main/IDColumn", 70).toUInt()); //frame ID
        ui->canFramesView->setColumnWidth(2, settings.value("Main/ExtColumn", 40).toUInt()); //extended
        ui->canFramesView->setColumnWidth(3, settings.value("Main/RemColumn", 40).toUInt()); //remote
        ui->canFramesView->setColumnWidth(4, settings.value("Main/DirColumn", 40).toUInt()); //direction
        ui->canFramesView->setColumnWidth(5, settings.value("Main/BusColumn", 40).toUInt()); //bus
        ui->canFramesView->setColumnWidth(6, settings.value("Main/LengthColumn", 40).toUInt()); //length
        ui->canFramesView->setColumnWidth(7, settings.value("Main/AsciiColumn", 50).toUInt()); //ascii
        //readUpdateableSettings() runs after this, so read the flag straight from the settings here
        if (settings.value("Main/UseHexAndDec", false).toBool())
            ui->canFramesView->setColumnWidth(8, settings.value("Main/DataColumn", 300).toUInt()); //data

        QByteArray splitterMainState = settings.value("Main/SplitterMain").toByteArray();
        if (!splitterMainState.isEmpty())
            ui->splitterMain->restoreState(splitterMainState);
        else
            ui->splitterMain->setSizes({750, 250});

        // splitterLeft is restored/defaulted via deferred QTimer in constructor
    }
    else
    {
        ui->splitterMain->setSizes({750, 250});
        // splitterLeft is defaulted via deferred QTimer in constructor
    }

    if (settings.value("Main/AutoScroll", false).toBool())
    {
        ui->cbAutoScroll->setChecked(Qt::Checked);
    }

    if (settings.value("Main/Overwrite", false).toBool())
    {
        ui->cbOverwrite->setChecked(Qt::Checked);
        model->setOverwriteMode(true);
    }
    else
    {
        model->setOverwriteMode(false);
        rowExpansionActive = false;
    }

    if (settings.value("Main/PersistentFilters", false).toBool())
    {
        ui->cbPersistentFilters->setChecked(Qt::Checked);
        model->setClearMode(true);
    }

    if (settings.value("Main/Overwrite", false).toBool())
    {
        ui->cbOverwrite->setChecked(Qt::Checked);
        model->setOverwriteMode(true);
    }
    else
    {
        model->setOverwriteMode(false);
        rowExpansionActive = false;
    }

    if (settings.value("Main/ChangingOnly", false).toBool())
    {
        ui->cbChangingOnly->setChecked(Qt::Checked);
        model->setChangingOnly(true);
    }
    else
        model->setChangingOnly(false);

    if (settings.value("Main/PersistentFilters", false).toBool())
    {
        ui->cbPersistentFilters->setChecked(Qt::Checked);
        model->setClearMode(true);
    }
    else
        model->setClearMode(false);

    int fontSize = settings.value("Main/FontSize", 9).toUInt();
    QFont newFont = QFont(ui->canFramesView->font());
    newFont.setPointSize(fontSize);
    ui->canFramesView->setFont(newFont);

    readUpdateableSettings();
}


/*
 * TODO: The way the frame timing mode is specified is DEAD STUPID. There shouldn't be three boolean values
 * for this. Instead switch it all to an ENUM or something sane.
*/
void MainWindow::readUpdateableSettings()
{
    QSettings settings;
    useHex = settings.value("Main/UseHex", true).toBool();
    model->setHexMode(useHex);
    Utility::decimalMode = !useHex;

    useColorsByCanId = settings.value("Main/ColorsByCanId", false).toBool();
    model->setUseColorsByCanId(useColorsByCanId);
    useHexAndDec = settings.value("Main/UseHexAndDec", false).toBool();
    model->setHexAndDecMode(useHexAndDec);

    bool tempBool;
    TimeStyle ts = TS_MICROS;
    tempBool = settings.value("Main/TimeSeconds", false).toBool();
    if (tempBool) ts = TS_SECONDS;
    tempBool = settings.value("Main/TimeClock", false).toBool();
    if (tempBool) ts = TS_CLOCK;
    tempBool = settings.value("Main/TimeMillis", false).toBool();
    if (tempBool) ts = TS_MILLIS;
    model->setTimeStyle(ts);

    useFiltered = settings.value("Main/UseFiltered", false).toBool();
    model->setTimeFormat(settings.value("Main/TimeFormat", "MMM-dd HH:mm:ss.zzz").toString());
    ignoreDBCColors = settings.value("Main/IgnoreDBCColors", false).toBool();
    model->setIgnoreDBCColors(ignoreDBCColors);
    int bpl = settings.value("Main/BytesPerLine", 8).toInt();
    model->setBytesPerLine(bpl);

    CSVAbsTime = settings.value("Main/CSVAbsTime", false).toBool();

    if (settings.value("Main/FilterLabeling", false).toBool())
        ui->listFilters->setMaximumWidth(250);
    else
        ui->listFilters->setMaximumWidth(175);

    // Issue #15 item 3: SavvyCAN's simple send table below the frame table is not shown, whatever
    // Main/ShowSendPanel says (its Preferences box is hidden too); the frame table has its height.
    // Its code stays; with no row edited it has nothing to send. Send Frames > Frame Sender is unchanged.
    ui->tableSimpleSender->setVisible(false);

    updateFilterList();    
}    


void MainWindow::writeSettings()
{
    QSettings settings;

    if (settings.value("Main/SaveRestorePositions", false).toBool())
    {
        settings.setValue("Main/WindowSize", size());
        settings.setValue("Main/WindowPos", pos());
        settings.setValue("Main/TimeColumn", ui->canFramesView->columnWidth(0));
        settings.setValue("Main/IDColumn", ui->canFramesView->columnWidth(1));
        settings.setValue("Main/ExtColumn", ui->canFramesView->columnWidth(2));
        settings.setValue("Main/RemColumn", ui->canFramesView->columnWidth(3));
        settings.setValue("Main/DirColumn", ui->canFramesView->columnWidth(4));
        settings.setValue("Main/BusColumn", ui->canFramesView->columnWidth(5));
        settings.setValue("Main/LengthColumn", ui->canFramesView->columnWidth(6));
        settings.setValue("Main/AsciiColumn", ui->canFramesView->columnWidth(7));
        if (useHexAndDec)
            settings.setValue("Main/DataColumn", ui->canFramesView->columnWidth(8));
        settings.setValue("Main/SplitterMain", ui->splitterMain->saveState());
    }
    // Always save splitterLeft so send-panel height is restored on next launch
    settings.setValue("Main/SplitterLeft", ui->splitterLeft->saveState());
    settings.setValue("LogNotes/PanelVisible", logNotesPanel->isVisible());
}

void MainWindow::onSenderCellChanged(int row, int col)
{
    if (inhibitSenderChanged) return;
    qDebug() << "onCellChanged";
    if (row == ui->tableSimpleSender->rowCount() - 1)
    {
        createSenderRow();
    }

    processSenderCellChange(row, col);
}

void MainWindow::onSearchFilterChanged(const QString &text)
{
    // Apply search text to the model (filters main table rows)
    model->setSearchFilter(text);

    // Show/hide items in the filter list to match the search text
    QString stripped = text;
    if (stripped.startsWith("0x", Qt::CaseInsensitive))
        stripped = stripped.mid(2);

    for (int i = 0; i < ui->listFilters->count(); ++i) {
        QListWidgetItem *item = ui->listFilters->item(i);
        if (stripped.isEmpty())
            item->setHidden(false);
        else {
            QString idStr = FilterUtility::getId(item);
            // strip leading "0x" from the displayed id string too
            if (idStr.startsWith("0x", Qt::CaseInsensitive))
                idStr = idStr.mid(2);
            item->setHidden(!idStr.contains(stripped, Qt::CaseInsensitive));
        }
    }
}

void MainWindow::processSenderCellChange(int line, int col)
{
    qDebug() << "processSenderCellChange";
    FrameSendData record;
    FrameSendData *tempData = &record;
    FrameSenderObject::RecordField field;
    QStringList tokens;
    int tempVal;

    int numBuses = CANConManager::getInstance()->getNumBuses();
    QByteArray arr;

    if (!frameSender->getSendRecord(line, record))
    {
        qDebug() << "Need to set up a new entry in senders";
        FrameSendData dat;
        dat.enabled = false;
        dat.count = 0;
        dat.setFrameCount(0);
        dat.setBus(0);
        frameSender->addSendRecord(dat);
        if (!frameSender->getSendRecord(line, record)) return;
    }

    if (col < SIMP_COL::SC_COL_EN || col > SIMP_COL::SC_COL_INTERVAL) return;

    switch (col)
    {
    case SIMP_COL::SC_COL_EN: //Enable check box
        field = FrameSenderObject::RecordField::Enabled;
        if (ui->tableSimpleSender->item(line, 0)->checkState() == Qt::Checked)
        {
            tempData->enabled = true;
        }
        else tempData->enabled = false;
        qDebug() << "Setting enabled to " << tempData->enabled;
        break;
    case SIMP_COL::SC_COL_BUS: //Bus designation
        field = FrameSenderObject::RecordField::Bus;
        tempVal = Utility::ParseStringToNum(ui->tableSimpleSender->item(line, SIMP_COL::SC_COL_BUS)->text());
        if (tempVal < -1) tempVal = -1;
        if (tempVal >= numBuses) tempVal = numBuses - 1;
        tempData->setBus(tempVal);
        qDebug() << "Setting bus to " << tempVal;
        break;
    case SIMP_COL::SC_COL_ID: //ID field
        field = FrameSenderObject::RecordField::Identifier;
        tempVal = Utility::ParseStringToNum(ui->tableSimpleSender->item(line, SIMP_COL::SC_COL_ID)->text());
        if (tempVal < 0) tempVal = 0;
        if (tempVal > 0x7FFFFFFF) tempVal = 0x7FFFFFFF;
        tempData->setFrameId(tempVal);
        if (tempData->frameId() > 0x7FF) {
            tempData->setExtendedFrameFormat(true);
            ui->tableSimpleSender->blockSignals(true);
            ui->tableSimpleSender->item(line, ST_COLS::SENDTAB_COL_EXT)->setCheckState(Qt::Checked);
            ui->tableSimpleSender->blockSignals(false);
        }
        qDebug() << "setting ID to " << tempVal;
        break;
    case SIMP_COL::SC_COL_EXT:
        field = FrameSenderObject::RecordField::Extended;
        if (ui->tableSimpleSender->item(line, SIMP_COL::SC_COL_EXT)->checkState() == Qt::Checked) {
            tempData->setExtendedFrameFormat(true);
        } else {
            tempData->setExtendedFrameFormat(false);
        }
        break;
    case SIMP_COL::SC_COL_REM:
        field = FrameSenderObject::RecordField::Remote;
        if (ui->tableSimpleSender->item(line, SIMP_COL::SC_COL_REM)->checkState() == Qt::Checked) {
            tempData->setFrameType(CommFrame::RemoteRequestFrame);
        } else {
            tempData->setFrameType(CommFrame::CANDataFrame);
        }
        break;
    case SIMP_COL::SC_COL_DATA: //Data bytes
        field = FrameSenderObject::RecordField::Payload;
        //for (int i = 0; i < 8; i++) tempData->payload().data()[i] = 0;

#if QT_VERSION >= QT_VERSION_CHECK( 5, 14, 0 )
        tokens = ui->tableSimpleSender->item(line, SIMP_COL::SC_COL_DATA)->text().split(" ", Qt::SkipEmptyParts);
#else
        tokens = ui->tableSimpleSender->item(line, SIMP_COL::SC_COL_DATA)->text().split(" ", QString::SkipEmptyParts);
#endif
        arr.clear();
        arr.reserve(tokens.count());
        for (int j = 0; j < tokens.count(); j++)
        {
            arr.append((uint8_t)Utility::ParseStringToNum(tokens[j]));
        }
        tempData->setPayload(arr);
        break;
    case SIMP_COL::SC_COL_INTERVAL: //interval in ms
        field = FrameSenderObject::RecordField::Triggers;

        QString trigger = ui->tableSimpleSender->item(line, SIMP_COL::SC_COL_INTERVAL)->text().toUpper();

        Trigger thisTrigger;
        thisTrigger.bus = -1; //-1 means we don't care which
        thisTrigger.ID = -1; //the rest of these being -1 means nothing has changed it
        thisTrigger.maxCount = -1;
        thisTrigger.milliseconds = -1;
        thisTrigger.currCount = 0;
        thisTrigger.msCounter = 0;
        thisTrigger.triggerMask = 0;
        thisTrigger.readyCount = true;

        tempData->triggers.clear();
        tempData->triggers.reserve(1);

        if (trigger != "")
        {
            thisTrigger.milliseconds = Utility::ParseStringToNum(trigger);
            thisTrigger.triggerMask |= TriggerMask::TRG_MS;
        }

        if (thisTrigger.milliseconds < 1) thisTrigger.milliseconds = 1;

        tempData->triggers.append(thisTrigger);

        break;
    }
    frameSender->setSendRecordField(line, record, field);
}

void MainWindow::createSenderRow()
{
    int row = ui->tableSimpleSender->rowCount();
    ui->tableSimpleSender->insertRow(row);

    QTableWidgetItem *item = new QTableWidgetItem();
    item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
    item->setCheckState(Qt::Unchecked);
    inhibitSenderChanged = true;
    ui->tableSimpleSender->setItem(row, SIMP_COL::SC_COL_EN, item);

    item = new QTableWidgetItem();
    item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
    item->setCheckState(Qt::Unchecked);
    ui->tableSimpleSender->setItem(row, SIMP_COL::SC_COL_EXT, item);

    item = new QTableWidgetItem();
    item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
    item->setCheckState(Qt::Unchecked);
    ui->tableSimpleSender->setItem(row, SIMP_COL::SC_COL_REM, item);

    for (int i = 1; i <= SIMP_COL::SC_COL_COUNT; i++)
    {
        if (i != SIMP_COL::SC_COL_EXT && i != SIMP_COL::SC_COL_REM) {
            item = new QTableWidgetItem("");
            ui->tableSimpleSender->setItem(row, i, item);
        }
    }

    inhibitSenderChanged = false;
}

void MainWindow::updateConnectionSettings(QString connectionType, QString port, int speed0, int speed1)
{
    Q_UNUSED(connectionType);
    Q_UNUSED(port);
    Q_UNUSED(speed0);
    Q_UNUSED(speed1);
    //connType = connectionType;
    //portName = port;

    //canSpeed0 = speed0;
    //canSpeed1 = speed1;
    if (isConnected)
    {
        //emit updateBaudRates(speed0, speed1);
    }
}

void MainWindow::headerClicked(int logicalIndex)
{
    // Issue #22 7786569171: the live rows have their own order; the list behind them keeps its own too.
    if (auto* live = qobject_cast<CommFrameLiveView*>(ui->canFramesView->model()); live && live->isLive()) return;
    //ui->canFramesView->sortByColumn(logicalIndex);
    model->sortByColumn(logicalIndex);

    manageRowExpansion();
}

void MainWindow::expandAllRows()
{
    bool goAhead = false;
    int numRows = ui->canFramesView->model()->rowCount();

    if (numRows > 20000)
    {
        QMessageBox::StandardButton confirmDialog;
        confirmDialog = QMessageBox::question(this, "Really?", "It's not recommended to use this\non more than 20000 frames.\nIt can take a long time.\n\nYou have been warned!\nStill do it?",
                                  QMessageBox::Yes|QMessageBox::No);

        if (confirmDialog == QMessageBox::Yes) goAhead = true;
    }
    else goAhead = true;

    if (goAhead)
    {
        ui->canFramesView->resizeRowsToContents();

        rowExpansionActive = true;
    }
}

void MainWindow::manageRowExpansion()
{
    int numRows = ui->canFramesView->model()->rowCount();
    if(numRows < 20000)
    {
        if(rowExpansionActive && model->getInterpretMode())
            ui->canFramesView->resizeRowsToContents();
    }
    else
    {
        disableAutoRowExpansion();
    }
}

void MainWindow::disableAutoRowExpansion()
{
    rowExpansionActive = false;
}

void MainWindow::collapseAllRows()
{
    bool goAhead = false;
    int numRows = ui->canFramesView->model()->rowCount();

    if (numRows > 50000)
    {
        QMessageBox::StandardButton confirmDialog;
        confirmDialog = QMessageBox::question(this, "Really?", "It's not recommended to use this\non more than 50000 frames.\nIt can take a long time.\n\nYou have been warned!\nStill do it?",
                                  QMessageBox::Yes|QMessageBox::No);

        if (confirmDialog == QMessageBox::Yes) goAhead = true;
    }
    else goAhead = true;

    if (goAhead)
    {
        for (int i = 0; i < numRows; i++) ui->canFramesView->setRowHeight(i, normalRowHeight);

        rowExpansionActive = false;
    }
}

void MainWindow::gridClicked(QModelIndex idx)
{
    //qDebug() << "Grid Clicked";
    if (ui->canFramesView->rowHeight(idx.row()) > normalRowHeight)
    {
        ui->canFramesView->setRowHeight(idx.row(), normalRowHeight);
    }
    else {
        ui->canFramesView->resizeRowToContents(idx.row());
    }
}

void MainWindow::gridDoubleClicked(QModelIndex idx)
{
    qDebug() << "Grid double clicked";
    //grab ID and timestamp and send them away
    // The row's own frame: a row of the table is not one of the model's list while it shows live
    // frames (issue #22 7786569171), nor with a filter on.
    auto* table = qobject_cast<CommFrameLiveView*>(ui->canFramesView->model());
    const CommFrame* shown = table ? table->frameAt(idx) : nullptr;
    if (!shown) return;
    const CommFrame frame = *shown;
    emit sendCenterTimeID(frame.frameId(), frame.timeStamp().microSeconds() / 1000000.0);
}

void MainWindow::gridContextMenuRequest(QPoint pos)
{
    QModelIndex idx = ui->canFramesView->indexAt(pos); //figure out where in the view we clicked (row, column)
    qDebug() << "Pos: " << pos << " Row :" << idx.row() << " Col: " << idx.column();

    if (!idx.isValid()) return;

    QMenu *menu = new QMenu(this);
    menu->setAttribute(Qt::WA_DeleteOnClose);

    menu->addAction(copyAct);

    if (idx.column() == 8) //we're over the DATA column
    {
        contextMenuPosition = pos;
        menu->addSeparator();
        menu->addAction(tr("Add to a new graphing window"), this, SLOT(setupAddToNewGraph()));
        menu->addAction(tr("Add to latest graphing window"), this, SLOT(setupSendToLatestGraphWindow()));
    }

    menu->popup(ui->canFramesView->viewport()->mapToGlobal(pos));
}

void MainWindow::copyFromTable()
{
    copySelection();
}

void MainWindow::copySelection()
{
    QItemSelectionModel *selectionModel = ui->canFramesView->selectionModel();
    QModelIndexList selectedIndexes = selectionModel->selectedIndexes();

    if(selectedIndexes.isEmpty())
        return;

    // QModelIndex::operator< sorts by row and then by column.
    std::sort(selectedIndexes.begin(), selectedIndexes.end());

    QString selectedText;
    int currentRow = -1;
    int lastRow = selectedIndexes.last().row();

    for(const QModelIndex &current : selectedIndexes)
    {
        if (currentRow != -1 && current.row() != currentRow)
        {
            // remove last tab
            if (selectedText.endsWith(QLatin1Char('\t')))
                selectedText.chop(1);
            selectedText.append(QLatin1Char('\n'));
        }
        currentRow = current.row();

        QString cellText = current.data(Qt::DisplayRole).toString();

        // Replace newlines within a cell to avoid breaking the table structure in Excel
        cellText.replace(QLatin1Char('\n'), QLatin1String("  "));

        selectedText.append(cellText);

        if (current.row() != lastRow || current != selectedIndexes.last())
        {
            selectedText.append(QLatin1Char('\t'));
        }
    }

    // remove last tab if it exists
    if (selectedText.endsWith(QLatin1Char('\t')))
        selectedText.chop(1);

    QClipboard *clipboard = QApplication::clipboard();
    clipboard->setText(selectedText);
}

QString MainWindow::getSignalNameFromPosition(QPoint pos)
{
    //there's a bit of an issue to solve. The data column is one big string even if there are a number
    //of signals in there. So, the basic idea is to find out how tall the font is and where the user
    //clicked within the cell. Then find out which line that puts us over.
    QModelIndex idx = ui->canFramesView->indexAt(pos); //figure out where in the view we clicked (row, column)
    int fontHeight = ui->canFramesView->fontMetrics().height();
    int cellBaseY = ui->canFramesView->rowViewportPosition(idx.row());
    int lineOffset = (pos.y() - cellBaseY) / fontHeight;
    qDebug() << "Offset: " << lineOffset;
    QString lineText = idx.data().toString().split("\n")[lineOffset];
    qDebug() << "Line Text: " << lineText;
    return lineText.split(":")[0];
}

uint32_t MainWindow::getMessageIDFromPosition(QPoint pos)
{
    QModelIndex idx = ui->canFramesView->indexAt(pos); //figure out where in the view we clicked (row, column)
    QString idText = ui->canFramesView->model()->index(idx.row(), 1).data().toString();
    return Utility::ParseStringToNum(idText);
}

void MainWindow::setupAddToNewGraph()
{
    showGraphingWindow(); //creates a new window and sets it as latest
    setupSendToLatestGraphWindow(); //then call the other function to finish
}


void MainWindow::setupSendToLatestGraphWindow()
{
    if (!lastGraphingWindow) showGraphingWindow();
    GraphParams param;
    QString signalName = getSignalNameFromPosition(contextMenuPosition);
    param.ID = getMessageIDFromPosition(contextMenuPosition);
    DBC_MESSAGE *msg = dbcHandler->findMessage(param.ID);
    if(msg)
    {
        DBC_SIGNAL *sig = msg->sigHandler->findSignalByName(signalName);
        if(sig)
        {
            param.associatedSignal = sig;
            param.bias = sig->bias;
            param.intelFormat = sig->intelByteOrder;
            param.isSigned = sig->valType == SIGNED_INT ? true : false;
            param.numBits = sig->signalSize;
            param.scale = sig->factor;
            param.startBit = sig->startBit;
            param.stride = 1;
            param.graphName = sig->name;
            param.lineColor = QColor(QRandomGenerator::global()->bounded(160), QRandomGenerator::global()->bounded(160), QRandomGenerator::global()->bounded(160));
            param.lineWidth = 1;
            param.fillColor = QColor(128, 128, 128, 0);
            param.mask = 0xFFFFFFFFFFFFFFFFull;
            param.drawOnlyPoints = false;
            param.pointType = 0;

            lastGraphingWindow->createGraph(param); //add the new graph to the window
        }
        else
        {
            QMessageBox msgbox;
            QString boxmsg = "Cannot find ID 0x" + QStringLiteral("%1").arg(param.ID, 3, 16, QLatin1Char('0')) + " in DBC message " + msg->name + ". Not adding graph.";
            msgbox.setText(boxmsg);
            msgbox.exec();
        }
    }
    else
    {
        QMessageBox msgbox;
        QString boxmsg = "Cannot find ID 0x" + QStringLiteral("%1").arg(param.ID, 3, 16, QLatin1Char('0')) + " in DBC file(s). Not adding graph.";
        msgbox.setText(boxmsg);
        msgbox.exec();
    }
}

void MainWindow::interpretAutoScroll(bool state)
{
    QSettings settings;
    settings.setValue("Main/AutoScroll", state);
}

void MainWindow::interpretToggled(bool state)
{
    QSettings settings;
    settings.setValue("Main/Interpret", state);

    model->setInterpretMode(state);
    //ui->canFramesView->resizeRowsToContents();   //a VERY costly operation!
}

void MainWindow::overwriteToggled(bool state)
{
    QSettings settings;
    settings.setValue("Main/Overwrite", state);

    if (state)
    {
        QMessageBox::StandardButton confirmDialog;
        confirmDialog = QMessageBox::question(this, "Danger Will Robinson", "Enabling Overwrite mode will\ndelete your captured frames\nand replace them with one\nframe per ID.\n\nAre you ready to do that?",
                                      QMessageBox::Yes|QMessageBox::No);
        if (confirmDialog == QMessageBox::Yes)
        {
            model->setOverwriteMode(true);
            ui->canFramesView->showColumn((int)Column::FrameCount);
        }
        else ui->cbOverwrite->setCheckState(Qt::Unchecked);

    }
    else
    {
        rowExpansionActive = false;
        model->setOverwriteMode(false);
        ui->canFramesView->hideColumn((int)Column::FrameCount);
    }
}

void MainWindow::changingOnlyToggled(bool state)
{
    QSettings settings;
    settings.setValue("Main/ChangingOnly", state);
    model->setChangingOnly(state);
}

void MainWindow::presistentFiltersToggled(bool state)
{    
    QSettings settings;
    settings.setValue("Main/PersistentFilters", state);

    if (state)
    {
        model->setClearMode(true);
    }
    else
    {
        model->setClearMode(false);
    }
}

void MainWindow::updateFilterList()
{
    if (model == nullptr) return;
    const QMap<int, bool> *filters = model->getFiltersReference();
    const QMap<int, bool> *busFilters = model->getBusFiltersReference();
    if (filters == nullptr || busFilters == nullptr) return;

    qDebug() << "updateFilterList called on MainWindow";

    inhibitFilterUpdate = true;

    ui->listFilters->clear();
    ui->listBusFilters->clear();
    ui->listDirFilters->clear();
    ui->listLengthFilters->clear();

    if (filters->isEmpty()) return;

    QMap<int, bool>::const_iterator filterIter;
    for (filterIter = filters->begin(); filterIter != filters->end(); ++filterIter)
    {
        /*QListWidgetItem *thisItem = */FilterUtility::createCheckableFilterItem(filterIter.key(), filterIter.value(), ui->listFilters);
    }

    if (!busFilters->isEmpty())
    {
        for (filterIter = busFilters->begin(); filterIter != busFilters->end(); ++filterIter)
        {
            FilterUtility::createCheckableBusFilterItem(filterIter.key(), filterIter.value(), ui->listBusFilters);
        }
    }

    // Direction filters
    const QMap<int, bool> *dirFilters = model->getDirFiltersReference();
    if (dirFilters && !dirFilters->isEmpty())
    {
        for (filterIter = dirFilters->begin(); filterIter != dirFilters->end(); ++filterIter)
        {
            QString label = (filterIter.key() == 1) ? tr("Rx") : tr("Tx");
            QListWidgetItem *item = new QListWidgetItem(label, ui->listDirFilters);
            item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
            item->setCheckState(filterIter.value() ? Qt::Checked : Qt::Unchecked);
            item->setData(Qt::UserRole, filterIter.key());
        }
    }

    // Length filters
    const QMap<int, bool> *lengthFilters = model->getLengthFiltersReference();
    if (lengthFilters && !lengthFilters->isEmpty())
    {
        for (filterIter = lengthFilters->begin(); filterIter != lengthFilters->end(); ++filterIter)
        {
            FilterUtility::createCheckableBusFilterItem(filterIter.key(), filterIter.value(), ui->listLengthFilters);
        }
    }

    // Adjust height of the wrapping filter lists to fit their items (deferred so layout is done first)
    QTimer::singleShot(0, this, [this]() {
        auto fitH = [](QListWidget *list) {
            if (list->count() == 0) { list->setFixedHeight(0); return; }
            QRect r = list->visualItemRect(list->item(list->count() - 1));
            int h = r.bottom() + 1 + 2 * list->frameWidth();
            if (h > 0) list->setFixedHeight(h);
        };
        fitH(ui->listBusFilters);
        fitH(ui->listDirFilters);
        fitH(ui->listLengthFilters);
    });

    inhibitFilterUpdate = false;

    // Re-apply any active search filter text so items stay hidden/shown after the list is repopulated
    onSearchFilterChanged(ui->leSearchFilter->text());
}

void MainWindow::filterListItemChanged(QListWidgetItem *item)
{
    if (inhibitFilterUpdate) return;
    //qDebug() << item->text();

    // strip away possible filter label
    int ID = FilterUtility::getIdAsInt(item);
    bool isSet = false;
    if (item->checkState() == Qt::Checked) isSet = true;

    model->setFilterState(ID, isSet);

    manageRowExpansion();
}

void MainWindow::busFilterListItemChanged(QListWidgetItem *item)
{
    if (inhibitFilterUpdate) return;

    int ID = FilterUtility::getIdAsInt(item);
    bool isSet = (item->checkState() == Qt::Checked);

    model->setBusFilterState(ID, isSet);

    manageRowExpansion();
}

void MainWindow::dirFilterListItemChanged(QListWidgetItem *item)
{
    if (inhibitFilterUpdate) return;

    int dir = item->data(Qt::UserRole).toInt();
    bool isSet = (item->checkState() == Qt::Checked);

    model->setDirFilterState(dir, isSet);

    manageRowExpansion();
}

void MainWindow::lengthFilterListItemChanged(QListWidgetItem *item)
{
    if (inhibitFilterUpdate) return;

    int len = FilterUtility::getIdAsInt(item);
    bool isSet = (item->checkState() == Qt::Checked);

    model->setLengthFilterState(len, isSet);

    manageRowExpansion();
}



void MainWindow::filterSetAll()
{
    inhibitFilterUpdate = true;
    for (int i = 0; i < ui->listFilters->count(); i++)
    {
        ui->listFilters->item(i)->setCheckState(Qt::Checked);
    }
    inhibitFilterUpdate = false;
    model->setAllFilters(true);

    manageRowExpansion();
}

void MainWindow::filterClearAll()
{
    inhibitFilterUpdate = true;
    for (int i = 0; i < ui->listFilters->count(); i++)
    {
        ui->listFilters->item(i)->setCheckState(Qt::Unchecked);
    }
    inhibitFilterUpdate = false;
    model->setAllFilters(false);
}

void MainWindow::logReceivedFrame(CANConnection* conn, QVector<CommFrame> frames)
{
    Q_UNUSED(conn);
    if (!continuousLogging) return;

    if (!continuousLoggingUseFilter)
    {
        if (!FrameFileIO::writeContinuousNative(&frames, 0)) { continuousLogFailed(); return; }
        //for the continuous log's notes
        for (const CommFrame &frame : frames)
        {
            const qint64 us = frame.timeStamp().seconds() * 1000000 + frame.timeStamp().microSeconds();
            if (continuousFrameCount == 0 || us < continuousFirstUs) continuousFirstUs = us;
            if (continuousFrameCount == 0 || us > continuousLastUs) continuousLastUs = us;
            continuousFrameCount++;
        }
    }
    else
    {
        QVector<CommFrame> filtered;
        for (const CommFrame &f : std::as_const(frames))
        {
            if (model->passesFrameFilters(f))
                filtered.append(f);
        }
        if (!filtered.isEmpty() && !FrameFileIO::writeContinuousNative(&filtered, 0))
            continuousLogFailed();
    }
}

// Issue #15 item 7: every 250 ms as before, without the frame table (refreshFrameTable, on its own
// interval): the other windows (Frame Sender, bridge, graphs, scripts, ...) still hear of new frames
// here, and the filters, continuous logging and the GUI tick health stay on this tick.
void MainWindow::tickGUIUpdate()
{
    rxFrames = model->takeNewFrameCount();
    //if(rxFrames>0)
    //{
        if (rxFrames > 0)
        {
            bDirty = true;
            emit framesUpdated(rxFrames); //anyone care that frames were updated?
        }

        if (model->needsFilterRefresh()) updateFilterList();

        if (continuousLogging)
        {
//            const QVector<CommFrame> *modelFrames = model->getListReference();
//            FrameFileIO::writeContinuousNative(modelFrames, modelFrames->count() - rxFrames);

            continuousLogFlushCounter++;
            if ((continuousLogFlushCounter % 3) == 0)
            {
                if (ui->lblContMsg->text().length() > 2)
                {
                    ui->lblContMsg->setText("");
                }
                else
                {
                    ui->lblContMsg->setText("LOGGING");
                }
            }
            if (continuousLogFlushCounter > 8)
            {
                continuousLogFlushCounter = 0;
                if (!FrameFileIO::flushContinuousNative()) continuousLogFailed();
            }
        }

        //refresh the count for all the frame senders
        FrameSendData record;
        int numRows = ui->tableSimpleSender->rowCount();
        for (int i = 0; i < numRows; i++)
        {
            if (frameSender->getSendRecord(i, record))
            {
                ui->tableSimpleSender->item(i, SIMP_COL::SC_COL_COUNT)->setText(QString::number( record.count ));
            }
        }

        rxFrames = 0;
    //}
#ifdef BLUEV8_NATIVE_PCAN
    PcanHealth::guiTickCompleted();
#endif
}

// Issue #15 item 7: the frame table, its frame count and f/s, every UI Frame Refresh (BlueV8
// Settings; default 250 ms, as on the GUI tick before). Only the display: the model already holds
// the frames.
void MainWindow::refreshFrameTable()
{
    const int shown = model->sendBulkRefresh();
    const qint64 elapsed = elapsedTime->elapsed();
    if (elapsed > 0) {
        // in 64 bits: a long refresh interval can see more than int max / 1000 frames
        framesPerSec = int((qint64(framesPerSec) + qint64(shown) * 1000 / elapsed) / 2);
        elapsedTime->restart();
    }
    else
        framesPerSec = 0;
    ui->lbNumFrames->setText(QString::number(model->rowCount()));
    // Issue #22 7786569171: live, every row has its place and nothing scrolls.
    auto* table = qobject_cast<CommFrameLiveView*>(ui->canFramesView->model());
    const bool live = table && table->isLive();
    if (live && shown == 0) table->refreshLive(); // the times and colours go on
    if (shown > 0 && !live && ui->cbAutoScroll->isChecked()) ui->canFramesView->scrollToBottom();
    ui->lbFPS->setText(QString::number(framesPerSec));
    if (shown > 0) manageRowExpansion();
}

// Issue #15 item 7: BlueV8 Settings' display values, at start and after each Save. Maximum Frames is
// read by the model when it is made (start BlueV8 again); a SavvyCAN Preferences window made
// already shows the saved value, so closing it does not write its older one back.
void MainWindow::applyDisplaySettings()
{
    const DisplaySettings display = DisplaySettings::load();
    frameRefreshTimer.setInterval(display.frameRefreshMs);
    if (leftStats) leftStats->setRefreshMs(display.statisticsRefreshMs);
    if (settingsDialog)
        if (auto* spin = settingsDialog->findChild<QSpinBox*>(QStringLiteral("spinMaximumFrames"))) {
            const QSignalBlocker quiet(spin); // its valueChanged writes every Preferences value
            spin->setValue(display.maximumFrames);
        }
}

void MainWindow::gotFrames(int framesSinceLastUpdate)
{
    rxFrames += framesSinceLastUpdate;
    emit frameUpdateRapid(framesSinceLastUpdate);
}

void MainWindow::addFrameToDisplay(CommFrame &frame, bool autoRefresh = false)
{
    model->addFrame(frame, autoRefresh);
    if (autoRefresh)
    {
        if (ui->cbAutoScroll->isChecked()) ui->canFramesView->scrollToBottom();
        ui->lbNumFrames->setText(QString::number(model->rowCount()));
    }
}

//A sub-window is sending us a center on timestamp and ID signal
//try to find the relevant frame in the list and focus on it.
void MainWindow::gotCenterTimeID(uint32_t ID, double timestamp)
{
    int idx = model->getIndexFromTimeID(ID, timestamp);
    if (idx > -1)
    {
        // Live, the row of the frame's ID (issue #22 7786569171).
        auto* proxy = qobject_cast<QAbstractProxyModel*>(ui->canFramesView->model());
        const QModelIndex row = proxy ? proxy->mapFromSource(model->index(idx, 0)) : model->index(idx, 0);
        if (row.isValid()) ui->canFramesView->selectRow(row.row());
    }
}

void MainWindow::clearFrames()
{
    ui->canFramesView->scrollToTop();
    model->clearFrames();
    CANConManager::getInstance()->resetTimeBasis();
    ui->lbNumFrames->setText(QString::number(model->rowCount()));
    bDirty = false;
    loadedFileName = "";
    //a new capture: what the user typed carries over, what described the old log doesn't
    logNotes = logNotes.userFields();
    logNotesFile.clear();
    logNotesSource.clear();
    addedMarkers.clear();
    markerPresets.reset(); //the Next key starts again
    updateLogNotesPanel();
    updateFileStatus();
    emit framesUpdated(-1);
}

void MainWindow::normalizeTiming()
{
    model->normalizeTiming();
    emit framesUpdated(-2); //claim an all new set of frames because every frame was updated.
}

void MainWindow::handleCropLog()
{
    const QVector<CommFrame> *src = model->getListReference();
    if (src->isEmpty())
    {
        QMessageBox::information(this, tr("Crop Log"), tr("No frames loaded."));
        return;
    }

    CropLogDialog dlg(src, this);
    if (dlg.exec() != QDialog::Accepted)
        return;

    int startIdx = dlg.startIndex();
    int endIdx   = dlg.endIndex();
    QVector<CommFrame> cropped = src->mid(startIdx, endIdx - startIdx + 1);

    model->clearFrames();
    model->insertFrames(cropped);
    CANConManager::getInstance()->resetTimeBasis();
    ui->lbNumFrames->setText(QString::number(model->rowCount()));
    bDirty = true;
    emit framesUpdated(-2);
}

void MainWindow::handleLoadFile()
{
    QString filename;
    QString fullPath;
    QVector<CommFrame> tempFrames;

    QMessageBox::StandardButton confirmDialog;

    bool loadResult = FrameFileIO::loadFrameFile(filename, &tempFrames, &fullPath);

    if (!loadResult)
    {
        if (tempFrames.count() > 0) //only ask if at least one frame was decoded.
        {
            confirmDialog = QMessageBox::question(this, "Error Loading", "Do you want to salvage what could be loaded?",
                                      QMessageBox::Yes|QMessageBox::No);
            if (confirmDialog == QMessageBox::Yes) {
                loadResult = true;
            }
        }
    }

    if (loadResult)
    {
        disableAutoRowExpansion();
        ui->canFramesView->scrollToTop();
        model->clearFrames();
        model->insertFrames(tempFrames);
        loadedFileName = filename;
        model->recalcOverwrite();
        ui->lbNumFrames->setText(QString::number(model->rowCount()));
        if (ui->cbAutoScroll->isChecked()) ui->canFramesView->scrollToBottom();

        loadNotesOfLog(fullPath, QFileInfo(fullPath).fileName(), true);
        updateFileStatus();
        emit framesUpdated(-1);
    }
}

void MainWindow::handleDroppedFile(const QString &filename)
{
    loadLogFile(filename, 0, filename, false);
}

void MainWindow::handleLoadFromGitHub()
{
    GitHubBrowserDialog dialog(GitHubBrowserDialog::Logs, GitHubBrowserDialog::Open, FrameFileIO::loadFilters(), this);
    dialog.setCompanionSuffixes({ LogNotes::sidecarSuffix() }); //a log's notes file is downloaded with it
    if (dialog.exec() != QDialog::Accepted) return;
    //notes are read from the downloaded copy, but not written back to it
    if (loadLogFile(dialog.localFile(), dialog.fileTypeIndex(), dialog.origin().displayName(), true, false))
        gitHubLogOrigin = dialog.origin();
}

void MainWindow::handleSaveToGitHub()
{
    const QVector<CommFrame> *frames = model->getListReference();
    if (frames->isEmpty())
    {
        QMessageBox::information(this, tr("Save Log File to GitHub"), tr("There are no frames to save."));
        return;
    }

    GitHubBrowserDialog dialog(GitHubBrowserDialog::Logs, GitHubBrowserDialog::Save, FrameFileIO::saveFilters(), this);
    //the log's notes: asked when Save is pressed (the file type is known then), inside a GVRET log or in a notes file
    //committed with it. Saving again (after a conflict) starts from what was typed the first time.
    dialog.setCompanionSuffixes({ LogNotes::sidecarSuffix() });
    LogNotes notes = notesForSaving(frames, false);
    bool withNotes = false;
    dialog.setSaveWriter([this, frames, &notes, &withNotes, &dialog](const QString &localFile, int fileType, QString &error)
    {
        withNotes = notes.hasUserFields() || !notes.markers.isEmpty();
        if (LogNotesDialog::askOnSave())
        {
            LogNotesDialog notesDialog(LogNotesDialog::Saving, &dialog);
            notesDialog.setNotes(notes);
            notesDialog.setTarget(QFileInfo(localFile).fileName(), fileType == 0);
            notesDialog.exec();
            if (notesDialog.choice() == LogNotesDialog::Cancelled) return false; //no error: nothing is saved
            withNotes = notesDialog.choice() == LogNotesDialog::WithNotes;
            if (withNotes) notes = notesDialog.notes();
        }
        QString name = localFile;
        if (!FrameFileIO::saveFrameFileAs(name, fileType, frames))
        {
            error = tr("The log couldn't be written as that file type.");
            return false;
        }
        notes.logFile = QFileInfo(name).fileName();
        if (withNotes && !FrameFileIO::saveLogNotes(name, fileType, notes))
        {
            error = tr("The log's notes couldn't be written.");
            return false;
        }
        return true;
    });
    //back where it came from, if it came from GitHub; otherwise under its own name
    if (gitHubLogOrigin.isValid() && loadedFileName == gitHubLogOrigin.displayName())
        dialog.setSuggestion(gitHubLogOrigin, QString());
    else
    {
        const QString name = QFileInfo(loadedFileName).fileName();
        dialog.setSuggestion(GitHubOrigin(), name.isEmpty() || loadedFileName.startsWith("github:") ? "log" : name);
    }
    if (dialog.exec() != QDialog::Accepted) return;

    gitHubLogOrigin = dialog.origin();
    loadedFileName = gitHubLogOrigin.displayName();
    if (withNotes) LogNotesDialog::setLastNotes(notes);
    logNotes = withNotes ? notes : LogNotes();
    logNotesFile.clear(); //the cached copy isn't written back to
    logNotesSource = loadedFileName;
    updateLogNotesPanel();
    updateFileStatus();
}

void MainWindow::showGitHubAccount()
{
    GitHubAccountDialog dialog(this);
    dialog.exec();
}

//Loads a log file into the frame list as the file type at that index of FrameFileIO::loadFilters() (0 autodetects),
//showing it as displayName. reportFailure: say so when nothing at all could be loaded. notesWritable: File > Log
//Notes... may save the log's notes back into the file (or next to it).
bool MainWindow::loadLogFile(const QString &filename, int fileType, const QString &displayName, bool reportFailure,
                             bool notesWritable)
{
    QProgressDialog progress(qApp->activeWindow());
    progress.setWindowModality(Qt::WindowModal);
    progress.setLabelText("Loading file...");
    progress.setCancelButton(nullptr);
    progress.setRange(0,0);
    progress.setMinimumDuration(0);
    progress.show();
    
    QVector<CommFrame> loadedFrames;
    bool loadResult = FrameFileIO::loadFrameFileAs(filename, fileType, &loadedFrames);
    
    progress.cancel();
    
    if (!loadResult && reportFailure && loadedFrames.isEmpty())
    {
        QMessageBox::warning(this, tr("Error Loading"), tr("No frames could be loaded from %1. Perhaps it isn't "
                                                           "that type of file?").arg(displayName));
    }

    if (!loadResult)
    {
        if (loadedFrames.count() > 0) //only ask if at least one frame was decoded.
        {
            QMessageBox::StandardButton confirmDialog = QMessageBox::question(this, "Error Loading", "Do you want to salvage what could be loaded?",
                                      QMessageBox::Yes|QMessageBox::No);
            if (confirmDialog == QMessageBox::Yes)
            {
                loadResult = true;
            }
        }
    }

    if (loadResult)
    {
        disableAutoRowExpansion();
        ui->canFramesView->scrollToTop();
        model->clearFrames();
        model->insertFrames(loadedFrames);
        loadedFileName = displayName;
        model->recalcOverwrite();
        ui->lbNumFrames->setText(QString::number(model->rowCount()));
        if (ui->cbAutoScroll->isChecked()) ui->canFramesView->scrollToBottom();

        loadNotesOfLog(filename, displayName, notesWritable);
        updateFileStatus();
        emit framesUpdated(-1);
    }
    return loadResult;
}


void MainWindow::handleSaveFile()
{
    saveLog(model->getListReference(), false);
}

//One line per bus of the current connections, for the log notes: "0: GVRET COM11, 500 kbit/s"
static QStringList connectedBuses()
{
    auto rate = [](int bitsPerSecond)
    {
        if (bitsPerSecond % 1000 == 0) return QString("%1 kbit/s").arg(bitsPerSecond / 1000);
        return QString("%1 bit/s").arg(bitsPerSecond);
    };
    QStringList buses;
    CANConManager *manager = CANConManager::getInstance();
    for (CANConnection *conn : manager->getConnections())
    {
        QString type;
        switch (conn->getType())
        {
        case CANCon::KVASER: type = "KVASER"; break;
        case CANCon::SERIALBUS: type = conn->getDriver(); break;
        case CANCon::GVRET_SERIAL: type = "GVRET"; break;
        case CANCon::REMOTE: type = "Remote"; break;
        case CANCon::KAYAK: type = "socketcand"; break;
        case CANCon::MQTT: type = "MQTT"; break;
        case CANCon::LAWICEL: type = "LAWICEL"; break;
        case CANCon::CANSERVER: type = "CANserver"; break;
        case CANCon::CANLOGSERVER: type = "CanLogServer"; break;
        default: type = "?"; break;
        }
        const int base = manager->getBusBase(conn);
        for (int i = 0; i < conn->getNumBuses(); i++)
        {
            CANBus bus;
            if (!conn->getBusSettings(i, bus) || !bus.isActive()) continue;
            QString line = QString("%1: %2 %3, %4").arg(base + i).arg(type, conn->getPort(), rate(bus.getSpeed()));
            if (bus.isCanFD()) line += QString(", CAN FD data %1").arg(rate(bus.getDataRate()));
            if (bus.isListenOnly()) line += ", listen only";
            if (conn->getStatus() != CANCon::CONNECTED) line += ", not connected";
            buses.append(line);
        }
    }
    return buses;
}

//One line per loaded DBC or LDF file: "bmw_e90.dbc (bus 0)"
static QStringList loadedDbcFiles()
{
    QStringList files;
    DBCHandler *handler = DBCHandler::getReference();
    for (int i = 0; i < handler->getFileCount(); i++)
    {
        DBCFile *file = handler->getFileByIdx(i);
        if (!file) continue;
        if (file->getAssocBus() < 0) files.append(QString("%1 (all buses)").arg(file->getFilename()));
        else files.append(QString("%1 (bus %2)").arg(file->getFilename()).arg(file->getAssocBus()));
    }
    return files;
}

//The notes to save with these frames: the current ones (or the typed fields of the last ones saved), with the fields
//SavvyCAN knows filled in. Buses and DBC files describe the current setup, unless the notes came from a log file:
//then they describe that log's capture, and are only filled in where it had none.
LogNotes MainWindow::notesForSaving(const QVector<CommFrame> *frames, bool filtered) const
{
    LogNotes notes = logNotes;
    if (!notes.hasUserFields()) notes.setUserFields(LogNotesDialog::lastNotes());
    if (notes.author.isEmpty()) notes.author = qEnvironmentVariable("USERNAME", qEnvironmentVariable("USER"));

    const qint64 total = model->getListReference()->count();
    notes.setFrames(*frames, (filtered && frames->count() != total) ? total : -1);
    notes.saved = QDateTime::currentDateTime();
    notes.savvycanVersion = QString::number(VERSION);

    const bool fromLog = !logNotesSource.isEmpty();
    const QStringList buses = connectedBuses();
    if (!buses.isEmpty() && (!fromLog || notes.buses.isEmpty())) notes.buses = buses;
    const QStringList dbcFiles = loadedDbcFiles();
    if (!dbcFiles.isEmpty() && (!fromLog || notes.dbcFiles.isEmpty())) notes.dbcFiles = dbcFiles;
    return notes;
}

//Save Log File and Save Filtered Log File: pick the file, ask for the notes, save both
void MainWindow::saveLog(const QVector<CommFrame> *frames, bool filtered)
{
    QString path;
    int filterIndex;
    if (!FrameFileIO::pickSaveFile(path, filterIndex)) return;

    LogNotes notes = notesForSaving(frames, filtered);
    //without asking, the notes are saved if the user has typed any
    bool withNotes = notes.hasUserFields() || !notes.markers.isEmpty();
    if (LogNotesDialog::askOnSave())
    {
        LogNotesDialog dialog(LogNotesDialog::Saving, this);
        dialog.setNotes(notes);
        dialog.setTarget(QFileInfo(path).fileName(), filterIndex == 0);
        dialog.exec();
        if (dialog.choice() == LogNotesDialog::Cancelled) return;
        withNotes = dialog.choice() == LogNotesDialog::WithNotes;
        if (withNotes) notes = dialog.notes();
    }

    if (!FrameFileIO::saveFrameFileWithProgress(path, filterIndex, frames)) return;
    loadedFileName = QFileInfo(path).fileName();

    notes.logFile = QFileInfo(path).fileName();
    if (withNotes)
    {
        if (!FrameFileIO::saveLogNotes(path, filterIndex, notes))
            QMessageBox::warning(this, tr("Log Notes"), tr("The log was saved, but its notes couldn't be saved."));
        LogNotesDialog::setLastNotes(notes);
    }

    //a notes file next to the log is from an earlier log of that name: it would be read as this log's notes
    if ((!withNotes || filterIndex == 0) && QFile::exists(LogNotes::sidecarPath(path)))
    {
        if (QMessageBox::question(this, tr("Log Notes"),
                tr("There is a notes file %1 from an earlier log with this name, which would be shown as this log's "
                   "notes. Delete it?").arg(QFileInfo(LogNotes::sidecarPath(path)).fileName())) == QMessageBox::Yes)
            LogNotes::removeSidecar(path);
    }

    logNotes = withNotes ? notes : LogNotes();
    logNotesFile = path;
    logNotesSource = loadedFileName;
    updateLogNotesPanel();
    updateFileStatus();
}

//Reads the notes of a log just loaded (the empty notes if it has none)
void MainWindow::loadNotesOfLog(const QString &filename, const QString &displayName, bool writable)
{
    LogNotes notes;
    const bool found = !filename.isEmpty() && FrameFileIO::loadLogNotes(filename, notes);
    logNotes = found ? notes : LogNotes();
    logNotesFile = writable ? filename : QString();
    logNotesSource = displayName;
    addedMarkers.clear(); //Undo doesn't reach into another log's markers
    markerPresets.reset();
    updateLogNotesPanel();
    if (found) logNotesPanel->show();
}

//shows the current notes in the panel, and their markers in the graphs
void MainWindow::updateLogNotesPanel()
{
    reloadMarkerPresets();
    logNotesPanel->setNotes(logNotes, logNotesSource);
    logNotesPanel->setPresets(markerPresets);
    for (GraphingWindow *win : graphWindows) win->setLogMarkers(logNotes.markers);
}

bool MainWindow::anyBusConnected() const
{
    for (CANConnection *conn : CANConManager::getInstance()->getConnections())
        if (conn->getStatus() == CANCon::CONNECTED) return true;
    return false;
}

//Where a marker goes now. While capturing that's the newest frame; on a log that isn't being captured (no bus
//connected, or capturing suspended), the frame clicked in the list (or the newest one). False if there are no frames.
bool MainWindow::markerTime(qint64 &timeUs) const
{
    const QVector<CommFrame> *frames = model->getFilteredListReference();
    if (frames->isEmpty()) return false;
    auto timeOf = [](const CommFrame &frame)
    {
        return frame.timeStamp().seconds() * 1000000 + frame.timeStamp().microSeconds();
    };
    //the frame list selects single cells, so the clicked frame is the current index's row (selectedRows() is empty)
    const QModelIndex current = ui->canFramesView->currentIndex();
    bool capturing = anyBusConnected() && allowCapture;
    if (!capturing)
        for (auto* connection : CANConManager::getInstance()->getConnections())
            if (connection->getType() == CANCon::PCAN_BASIC && connection->getStatus() == CANCon::CONNECTED) {
                capturing = true; break;
            }
    // Live, the newest frame of the row's ID; one this program sent has the driver's time, not the list's.
    auto* table = qobject_cast<CommFrameLiveView*>(ui->canFramesView->model());
    const CommFrame* clicked = table ? table->frameAt(current) : nullptr;
    if (!capturing && clicked && (!table->isLive() || clicked->isReceived()) && ui->canFramesView->selectionModel()->isSelected(current))
        timeUs = timeOf(*clicked);
    else
    {
        //the newest frame: not always the last row (overwrite mode orders the list by ID)
        const QVector<CommFrame> *all = model->getListReference();
        timeUs = timeOf(all->isEmpty() ? frames->last() : all->first());
        for (const CommFrame &frame : *all) timeUs = qMax(timeUs, timeOf(frame));
    }
    return true;
}

//Ctrl+M, the Add Marker buttons: a marker with typed text
void MainWindow::addLogMarker()
{
    qint64 timeUs;
    if (!markerTime(timeUs))
    {
        QMessageBox::information(this, tr("Add Marker"), tr("There are no frames to mark yet."));
        return;
    }
    bool ok = false;
    QString text = QInputDialog::getText(this, tr("Add Marker"),
                                         tr("Marker at %1 s:").arg(LogNotes::formatSeconds(timeUs)),
                                         QLineEdit::Normal, QString(), &ok).trimmed();
    if (!ok) return;
    if (text.isEmpty()) text = tr("Marker %1").arg(logNotes.markers.count() + 1);
    addMarkerAt(timeUs, text, false);
}

void MainWindow::addMarkerAt(qint64 timeUs, const QString &text, bool byNextKey)
{
    LogMarker marker;
    marker.timeUs = timeUs;
    marker.text = text;
    logNotes.addMarker(marker);
    addedMarkers.append({ marker, byNextKey });
    saveMarkersBack();
    updateLogNotesPanel();
    updateFileStatus();
}

//a loaded log's markers are saved back at once, as File > Log Notes... does
void MainWindow::saveMarkersBack()
{
    if (logNotesFile.isEmpty() || !QFile::exists(logNotesFile)) return;
    if (logNotes.logFile.isEmpty()) logNotes.logFile = QFileInfo(logNotesFile).fileName();
    const bool saved = FrameFileIO::isNativeCSVFile(logNotesFile) ? logNotes.writeToNativeCSV(logNotesFile)
                                                                  : logNotes.writeSidecar(logNotesFile);
    if (!saved) QMessageBox::warning(this, tr("Markers"), tr("The markers couldn't be saved with %1.")
                                                            .arg(QFileInfo(logNotesFile).fileName()));
}

//a preset's key or button: its marker at once, no dialog
void MainWindow::addPresetMarker(int index)
{
    if (QApplication::activeModalWidget()) return; //a dialog is open, maybe editing these notes
    if (index < 0 || index >= markerPresets.presets.count()) return;
    qint64 timeUs;
    if (!markerTime(timeUs))
    {
        statusBar()->showMessage(tr("No frames to mark yet."), 4000);
        return;
    }
    const QString text = markerPresets.presets[index].text;
    addMarkerAt(timeUs, text, false);
    statusBar()->showMessage(tr("Marker \"%1\" at %2 s").arg(text, LogNotes::formatSeconds(timeUs)), 4000);
}

//the Next preset key: the presets in order, one per press
void MainWindow::addNextPresetMarker()
{
    if (QApplication::activeModalWidget()) return;
    const int index = markerPresets.next();
    if (index < 0)
    {
        statusBar()->showMessage(markerPresets.isEmpty() ? tr("No marker presets: set them up in File > Marker Presets...")
                                                         : tr("All the presets have been added; Ctrl+M adds another marker."),
                                 4000);
        return;
    }
    qint64 timeUs;
    if (!markerTime(timeUs))
    {
        statusBar()->showMessage(tr("No frames to mark yet."), 4000);
        return;
    }
    const QString text = markerPresets.presets[index].text;
    markerPresets.advance();
    addMarkerAt(timeUs, text, true);
    statusBar()->showMessage(tr("Marker \"%1\" at %2 s").arg(text, LogNotes::formatSeconds(timeUs)), 4000);
}

//removes the marker added last (by any key or button) since the log was loaded or the frames cleared
void MainWindow::undoLastMarker()
{
    if (QApplication::activeModalWidget()) return;
    if (addedMarkers.isEmpty())
    {
        statusBar()->showMessage(tr("No marker to undo."), 4000);
        return;
    }
    const AddedMarker last = addedMarkers.takeLast();
    for (int i = int(logNotes.markers.count()) - 1; i >= 0; i--)
        if (logNotes.markers[i] == last.marker)
        {
            logNotes.markers.removeAt(i);
            break;
        }
    if (last.byNextKey) markerPresets.stepBack();
    saveMarkersBack();
    updateLogNotesPanel();
    updateFileStatus();
    statusBar()->showMessage(tr("Removed the marker \"%1\"").arg(last.marker.text), 4000);
}

void MainWindow::showMarkerPresets()
{
    const QString scenario = logNotes.scenario.isEmpty() ? LogNotesDialog::lastNotes().scenario : logNotes.scenario;
    MarkerPresetsDialog dialog(markerPresets, scenario, this);
    if (dialog.exec() != QDialog::Accepted) return;
    markerPresets = dialog.presets();
    markerPresets.save();
    applyMarkerPresets();
    updateLogNotesPanel();
}

//the presets' keys (in every SavvyCAN window), and the Next and Undo keys on their menu entries
void MainWindow::applyMarkerPresets()
{
    qDeleteAll(presetShortcuts);
    presetShortcuts.clear();
    for (int i = 0; i < markerPresets.presets.count(); i++)
    {
        if (markerPresets.presets[i].key.isEmpty()) continue;
        presetShortcuts.append(new QShortcut(markerPresets.presets[i].key, this, this, [this, i]() { addPresetMarker(i); },
                                             Qt::ApplicationShortcut));
    }
    if (!actNextPreset || !actUndoMarker) return;
    actNextPreset->setShortcut(markerPresets.nextKey);
    actNextPreset->setEnabled(!markerPresets.isEmpty());
    actUndoMarker->setShortcut(markerPresets.undoKey);
}

//presets a template brought in (LogNotesDialog's Use) replace the ones in use; unchanged ones keep their place
void MainWindow::reloadMarkerPresets()
{
    const MarkerPresets saved = MarkerPresets::load();
    if (saved == markerPresets) return;
    markerPresets = saved;
    applyMarkerPresets();
}

//a marker double-clicked in the Log Notes panel: select the frame closest to its time
void MainWindow::goToLogTime(qint64 timeUs)
{
    const QVector<CommFrame> *frames = model->getFilteredListReference();
    int best = -1;
    qint64 bestDistance = 0;
    for (int i = 0; i < frames->count(); i++)
    {
        const CommFrame::TimeStamp stamp = frames->at(i).timeStamp();
        const qint64 distance = qAbs(stamp.seconds() * 1000000 + stamp.microSeconds() - timeUs);
        if (best < 0 || distance < bestDistance)
        {
            best = i;
            bestDistance = distance;
        }
    }
    if (best < 0) return;
    ui->cbAutoScroll->setChecked(false); //or the next frames would scroll it away
    // As in gotCenterTimeID: live, the row of the frame's ID.
    auto* proxy = qobject_cast<QAbstractProxyModel*>(ui->canFramesView->model());
    const QModelIndex target = proxy ? proxy->mapFromSource(model->index(best, 0)) : model->index(best, 0);
    if (!target.isValid()) return;
    ui->canFramesView->selectRow(target.row());
    ui->canFramesView->scrollTo(target, QAbstractItemView::PositionAtCenter);
}

//When capture starts (the first bus connects with no frames, or continuous logging starts): ask for the setup and
//scenario now, so they're written down before the test rather than after
void MainWindow::askCaptureNotes()
{
    LogNotes notes = notesForSaving(model->getListReference(), false);
    notes.frameCount = -1; //nothing captured yet
    notes.hasSpan = false;
    notes.saved = QDateTime();

    LogNotesDialog dialog(LogNotesDialog::Starting, this);
    dialog.setNotes(notes);
    dialog.setTarget(continuousLogging ? QFileInfo(FrameFileIO::continuousFileName()).fileName() : QString(), true);
    dialog.exec();
    if (dialog.choice() != LogNotesDialog::WithNotes) return;

    logNotes = dialog.notes();
    if (logNotes.hasUserFields()) LogNotesDialog::setLastNotes(logNotes);
    //these notes are for the capture, not for a log file that was open
    logNotesFile.clear();
    logNotesSource.clear();
    updateLogNotesPanel();
}

//File > Log Notes...: the notes of the loaded log, saved back into it (or next to it) straight away; with no log
//file, they're kept for the next save
void MainWindow::editLogNotes()
{
    LogNotes notes = logNotes.isEmpty() ? notesForSaving(model->getListReference(), false) : logNotes;
    const bool hasFile = !logNotesFile.isEmpty() && QFile::exists(logNotesFile);
    const bool insideLog = hasFile && FrameFileIO::isNativeCSVFile(logNotesFile);
    if (hasFile && notes.logFile.isEmpty()) notes.logFile = QFileInfo(logNotesFile).fileName();

    LogNotesDialog dialog(LogNotesDialog::Editing, this);
    dialog.setNotes(notes);
    dialog.setTarget(hasFile ? QFileInfo(logNotesFile).fileName() : QString(), insideLog);
    if (dialog.exec() != QDialog::Accepted) return;
    notes = dialog.notes();

    if (hasFile)
    {
        bool saved;
        if (insideLog) saved = notes.writeToNativeCSV(logNotesFile);
        else if (notes.isEmpty()) saved = LogNotes::removeSidecar(logNotesFile);
        else saved = notes.writeSidecar(logNotesFile);
        if (!saved) QMessageBox::warning(this, tr("Log Notes"), tr("The notes couldn't be saved with %1.")
                                                                  .arg(QFileInfo(logNotesFile).fileName()));
    }
    if (notes.hasUserFields()) LogNotesDialog::setLastNotes(notes);
    logNotes = notes;
    updateLogNotesPanel();
}

void MainWindow::continuousLogFailed()
{
    continuousLogging = false;
    FrameFileIO::closeContinuousNative(); // already closed: returns without another flush
    mFailedCSVs.append({++mCSVFailureRevision, FrameFileIO::continuousFileName(), FrameFileIO::continuousLogError()});
    ui->actionSave_Continuous_Logfile->setText(tr("Start Continuous Logging"));
    ui->actionSave_Continuous_Filtered_Logfile->setText(tr("Start Continuous Logging (Filtered)"));
    ui->lblContMsg->setText(tr("LOG FAILED - incomplete"));
    ui->lblContMsg->setToolTip(FrameFileIO::continuousLogError());
    auto *warning = new QMessageBox(QMessageBox::Warning, tr("Continuous Logging"),
        tr("Logging stopped. The file may be incomplete.\n%1\n%2")
            .arg(FrameFileIO::continuousFileName(), FrameFileIO::continuousLogError()),
        QMessageBox::Ok, this);
    warning->setAttribute(Qt::WA_DeleteOnClose);
    warning->setModal(false);
    warning->show();
}

bool MainWindow::stopContinuousLog()
{
    // Stop is idempotent: preserve a previous failure without repeating I/O or
    // opening another warning; an already successful Stop remains successful.
    if (!continuousLogging) return FrameFileIO::continuousLogError().isEmpty();
    continuousLogging = false;
    ui->actionSave_Continuous_Logfile->setText(tr("Start Continuous Logging"));
    ui->actionSave_Continuous_Filtered_Logfile->setText(tr("Start Continuous Logging (Filtered)"));
    if (!FrameFileIO::closeContinuousNative()) { continuousLogFailed(); return false; }
    ui->lblContMsg->clear();
    ui->lblContMsg->setToolTip({});
    return true;
}

void MainWindow::startContinuousLog(bool filtered)
{
    continuousLoggingUseFilter = filtered;
    continuousLogging = true;
    continuousLogFlushCounter = 0;
    continuousFrameCount = 0;
    continuousFirstUs = continuousLastUs = 0;
    ui->lblContMsg->setText(tr("LOGGING"));
    ui->lblContMsg->setToolTip({});
    (filtered ? ui->actionSave_Continuous_Filtered_Logfile : ui->actionSave_Continuous_Logfile)
        ->setText(filtered ? tr("Cease Continuous Logging (Filtered)") : tr("Cease Continuous Logging"));
}

void MainWindow::handleContinousLogging()
{
    if (continuousLogging)
    {
        const bool wasUnfiltered = !continuousLoggingUseFilter;
        if (!stopContinuousLog()) return;
        if (wasUnfiltered) { finishContinuousLogNotes(); return; }
    }
    if (!FrameFileIO::openContinuousNative())
    {
        if (!FrameFileIO::continuousLogError().isEmpty()) continuousLogFailed();
        return;
    }
    startContinuousLog(false);
    if (LogNotesDialog::askOnCapture()) askCaptureNotes();
}

void MainWindow::handleContinousLoggingFiltered()
{
    if (continuousLogging)
    {
        const bool wasFiltered = continuousLoggingUseFilter;
        if (!stopContinuousLog()) return;
        if (wasFiltered) return;
    }
    if (!FrameFileIO::openContinuousNative())
    {
        if (!FrameFileIO::continuousLogError().isEmpty()) continuousLogFailed();
        return;
    }
    startContinuousLog(true);
}

//Continuous logging stopped: the notes go at the end of the log it wrote, after asking for what was seen
void MainWindow::finishContinuousLogNotes()
{
    const QString path = FrameFileIO::continuousFileName();
    LogNotes notes = notesForSaving(model->getListReference(), false);
    notes.frameCount = continuousFrameCount;
    notes.unfilteredCount = -1;
    notes.hasSpan = continuousFrameCount > 0;
    notes.firstUs = continuousFirstUs;
    notes.lastUs = continuousLastUs;
    notes.logFile = QFileInfo(path).fileName();

    bool withNotes = notes.hasUserFields() || !notes.markers.isEmpty();
    if (LogNotesDialog::askOnCapture()) // issue #2: no notes dialog at Stop unless chosen
    {
        LogNotesDialog dialog(LogNotesDialog::Finishing, this);
        dialog.setNotes(notes);
        dialog.setTarget(notes.logFile, true);
        dialog.exec();
        withNotes = dialog.choice() == LogNotesDialog::WithNotes;
        if (withNotes) notes = dialog.notes();
    }
    if (!withNotes) return;

    if (!notes.writeToNativeCSV(path))
        QMessageBox::warning(this, tr("Log Notes"), tr("The notes couldn't be saved in %1.").arg(notes.logFile));
    LogNotesDialog::setLastNotes(notes);
    //the frames on screen are still the capture's, so the notes (and markers) stay with them
    logNotes = notes;
    logNotes.logFile.clear();
    updateLogNotesPanel();
}

void MainWindow::handleSaveFilteredFile()
{
    saveLog(model->getFilteredListReference(), true);
}

void MainWindow::handleSaveFilters()
{
    QString filename;
    QFileDialog dialog(this);
    QSettings settings;

    QStringList filters;
    filters.append(QString(tr("Filter list (*.ftl)")));

    dialog.setDirectory(settings.value("Filters/LoadSaveDirectory", dialog.directory().path()).toString());
    dialog.setFileMode(QFileDialog::AnyFile);
    dialog.setNameFilters(filters);
    dialog.setViewMode(QFileDialog::Detail);
    dialog.setAcceptMode(QFileDialog::AcceptSave);

    if (dialog.exec() == QDialog::Accepted)
    {
        filename = dialog.selectedFiles()[0];
        if (!filename.contains('.')) filename += ".ftl";
        if (dialog.selectedNameFilter() == filters[0]) model->saveFilterFile(filename);
        settings.setValue("Filters/LoadSaveDirectory", dialog.directory().path());
    }
}

void MainWindow::handleLoadFilters()
{
    QString filename;
    QFileDialog dialog(this);
    QSettings settings;

    QStringList filters;
    filters.append(QString(tr("Filter List (*.ftl)")));

    dialog.setDirectory(settings.value("Filters/LoadSaveDirectory", dialog.directory().path()).toString());
    dialog.setFileMode(QFileDialog::ExistingFile);
    dialog.setNameFilters(filters);
    dialog.setViewMode(QFileDialog::Detail);

    if (dialog.exec() == QDialog::Accepted)
    {
        filename = dialog.selectedFiles()[0];
        //right now there is only one file type that can be loaded here so just do it.
        model->loadFilterFile(filename);
        settings.setValue("Filters/LoadSaveDirectory", dialog.directory().path());
    }
}

void MainWindow::handleSaveDecoded()
{
    handleSaveDecodedMethod(false);
}

void MainWindow::handleSaveDecodedCsv()
{
    handleSaveDecodedMethod(true);
}

void MainWindow::handleSaveDecodedMethod(bool csv)
{
    QString filename;
    QFileDialog dialog(this);
    QSettings settings;

    QStringList filters;
    if (!csv) filters.append(QString(tr("Text File (*.txt *.TXT)")));
    else filters.append(QString(tr("CSV File (*.csv *.CSV)")));

    dialog.setDirectory(settings.value("FileIO/LoadSaveDirectory", dialog.directory().path()).toString());
    dialog.setFileMode(QFileDialog::AnyFile);
    dialog.setNameFilters(filters);
    dialog.setViewMode(QFileDialog::Detail);
    dialog.setAcceptMode(QFileDialog::AcceptSave);

    if (dialog.exec() == QDialog::Accepted)
    {
        filename = dialog.selectedFiles()[0];
        if (!filename.contains('.'))
        {
            if (!csv) filename += ".txt";
            else filename += ".csv";
        }

        if(csv)
            saveDecodedTextFileAsColumns(filename);
        else
            saveDecodedTextFile(filename);

        settings.setValue("FileIO/LoadSaveDirectory", dialog.directory().path());
    }
}

void MainWindow::saveDecodedTextFileAsColumns(QString filename)
{
    QFile *outFile = new QFile(filename);
    const QVector<CommFrame> *frames = model->getFilteredListReference();

    //const unsigned char *data;
    int dataLen;
    const CommFrame *frame;

    if (!outFile->open(QIODevice::WriteOnly | QIODevice::Text))
        return;
/*
Time: 205.173000   ID: 0x20E Std Bus: 0 Len: 8
Data Bytes: 88 10 00 13 BB 00 06 00
    SignalName	Value
*/
    QList<QPair<uint32_t, int>> msgsAndColumns;
    int columnsAdded = 0;
    int dataStartCol = 0;

    QString builderString;
    if (CSVAbsTime)
    {
        builderString += tr("Year") + "," + tr("Month") + "," + tr("Day") + "," + tr("Hour") + "," + tr("Minute") + "," + tr("Second") + "," + tr("Ms") + ",";
        dataStartCol += 7;
    }
    else
    {
        //time
        builderString += tr("Time") + ",";
        dataStartCol++;
    }
    //id
    builderString += tr("ID") + ",";
    dataStartCol++;
    //if (frame->hasExtendedFrameFormat()) builderString += tr(" Ext ");
    //else builderString += tr(" Std ");
    //bus
    builderString += tr("Bus") + ",";
    dataStartCol++;
    //len
    builderString += tr("DataLen") + ",";
    dataStartCol++;

    columnsAdded = dataStartCol;

    //loop through all the frames and the message data therein
    for (int c = 0; c < frames->count(); c++)
    {
        frame = &frames->at(c);
        //data = reinterpret_cast<const unsigned char *>(frame->payload().constData());
        dataLen = frame->payload().length();

        //add all column names
        if (dbcHandler != nullptr)
        {            
            DBC_MESSAGE *msg = dbcHandler->findMessage(*frame);
            if (msg != nullptr)
            {                
                QList<DBC_SIGNAL *> sigs = msg->sigHandler->getSignalsAsList();
                bool found = false;
                for (int j = 0; j < msg->sigHandler->getCount(); j++)
                {
                    if(j==0)
                    {
                        for(int m = 0; m < msgsAndColumns.count(); m++)
                        {
                            if(msgsAndColumns[m].first == msg->ID)
                                found = true;
                        }
                        if(found == false)
                            msgsAndColumns.append(QPair<uint32_t,int>(msg->ID, columnsAdded));
                    }

                    if(found == false)
                    {
                        QString temp;
                        if (sigs[j]->processAsText(*frame, temp))
                        {
                            builderString.append(sigs[j]->name);
                            builderString.append(",");
                            columnsAdded++;
                        }
                    }
                }
            }
        }
    }

    //add EOL
    builderString += "\n";
    //write out the header row
    outFile->write(builderString.toUtf8());

        //builderString = tr("Data Bytes: ");
        //for (int temp = 0; temp < dataLen; temp++)
        //{
        //    builderString += Utility::formatNumber(data[temp]) + " ";
        //}
        //builderString += "\n";
        //outFile->write(builderString.toUtf8());

    int dataColumnsAdded = 0;
    builderString = "";
    for (int c = 0; c < frames->count(); c++)
    {
        dataColumnsAdded = 0;
        frame = &frames->at(c);
        //data = reinterpret_cast<const unsigned char *>(frame->payload().constData());
        dataLen = frame->payload().length();

        QString builderString;
        if (CSVAbsTime)
        {
            QDateTime dt = QDateTime::fromMSecsSinceEpoch(frame->timeStamp().microSeconds() / 1000);
            builderString += QString::number(dt.date().year()) + "," + QString::number(dt.date().month()) + ",";
            builderString += QString::number(dt.date().day()) + "," + QString::number(dt.time().hour()) + ",";
            builderString += QString::number(dt.time().minute()) + "," + QString::number(dt.time().second()) + ",";
            builderString += QString::number(dt.time().msec()) + ",";
            dataColumnsAdded += 7;
        }
        else {
            builderString += QString::number((frame->timeStamp().microSeconds() / 1000000.0), 'f', 6) + ",";
            dataColumnsAdded++;
        }
        //id
        builderString += Utility::formatCANID(frame->frameId(), frame->hasExtendedFrameFormat()) + ",";
        dataColumnsAdded++;
        //if (frame->hasExtendedFrameFormat()) builderString += tr(" Ext ");
        //else builderString += tr(" Std ");
        //bus
        builderString += QString::number(frame->getBus()) + ",";
        dataColumnsAdded++;
        //len
        builderString += QString::number(dataLen) + ",";
        dataColumnsAdded++;

        if (dbcHandler != nullptr)
        {
            DBC_MESSAGE *msg = dbcHandler->findMessage(*frame);
            if (msg != nullptr)
            {
                QList<DBC_SIGNAL *> sigs = msg->sigHandler->getSignalsAsList();
                for (int j = 0; j < msg->sigHandler->getCount(); j++)
                {
                    if(j==0)
                    {
                        for(int i = 0; i<msgsAndColumns.count(); i++)
                        {
                            if(msgsAndColumns[i].first == msg->ID)
                            {
                                int startCol = msgsAndColumns[i].second;
                                while(dataColumnsAdded < startCol)
                                {
                                    builderString += ",";
                                    dataColumnsAdded++;
                                }
                            }
                        }
                    }

                    QString temp;
                    if (sigs[j]->processAsText(*frame, temp))
                    {
                        builderString.append(temp);
                        builderString.append(",");
                        dataColumnsAdded++;
                    }
                }
            }
            builderString.append("\n");
            outFile->write(builderString.toUtf8());
        }
    }
    outFile->close();
}

void MainWindow::saveDecodedTextFile(QString filename)
{
    QFile *outFile = new QFile(filename);
    const QVector<CommFrame> *frames = model->getFilteredListReference();

    const unsigned char *data;
    int dataLen;
    const CommFrame *frame;

    if (!outFile->open(QIODevice::WriteOnly | QIODevice::Text))
        return;
/*
Time: 205.173000   ID: 0x20E Std Bus: 0 Len: 8
Data Bytes: 88 10 00 13 BB 00 06 00
    SignalName	Value
*/
    for (int c = 0; c < frames->count(); c++)
    {
        frame = &frames->at(c);
        data = reinterpret_cast<const unsigned char *>(frame->payload().constData());
        dataLen = frame->payload().length();

        QString builderString;
        builderString += tr("Time: ") + QString::number((frame->timeStamp().microSeconds() / 1000000.0), 'f', 6);
        builderString += tr("    ID: ") + Utility::formatCANID(frame->frameId(), frame->hasExtendedFrameFormat());
        if (frame->hasExtendedFrameFormat()) builderString += tr(" Ext ");
        else builderString += tr(" Std ");
        builderString += tr("Bus: ") + QString::number(frame->getBus());
        builderString += " Len: " + QString::number(dataLen) + "\n";
        outFile->write(builderString.toUtf8());

        builderString = tr("Data Bytes: ");
        for (int temp = 0; temp < dataLen; temp++)
        {
            builderString += Utility::formatNumber(data[temp]) + " ";
        }
        builderString += "\n";
        outFile->write(builderString.toUtf8());

        builderString = "";
        if (dbcHandler != nullptr)
        {
            DBC_MESSAGE *msg = dbcHandler->findMessage(*frame);
            if (msg != nullptr)
            {
                QList<DBC_SIGNAL *> sigs = msg->sigHandler->getSignalsAsList();
                for (int j = 0; j < msg->sigHandler->getCount(); j++)
                {

                    QString temp;
                    if (sigs[j]->processAsText(*frame, temp))
                    {
                        builderString.append("\t" + temp);
                        builderString.append("\n");
                    }
                }
            }
            builderString.append("\n");
            outFile->write(builderString.toUtf8());
        }
    }
    outFile->close();
}

void MainWindow::toggleCapture()
{
    bool pcan = false, other = false;
    for (auto* connection : CANConManager::getInstance()->getConnections()) {
        if (connection->getType() == CANCon::PCAN_BASIC) pcan = true;
        else other = true;
    }
    if (pcan && !other) return; // PCAN sessions use Start/Stop, including programmatic button activation.
    allowCapture = !allowCapture;
    if (allowCapture)
        ui->btnCaptureToggle->setText(tr("Pause Display"));
    else
        ui->btnCaptureToggle->setText(tr("Resume Display"));

    emit suspendCapturing(!allowCapture);
}

void MainWindow::connectionStatusUpdated(int conns)
{
    lbStatusConnected.setText(tr("Connected to ") + QString::number(conns) + tr(" buses"));

    //capture starts: the first bus connected with nothing captured yet (continuous logging asks on its own)
    const bool firstConnection = connectedBusCount == 0 && conns > 0;
    connectedBusCount = conns;
    if (firstConnection && model->rowCount() == 0 && !continuousLogging && LogNotesDialog::askOnCapture())
        QTimer::singleShot(0, this, &MainWindow::askCaptureNotes); //not from inside the connection manager's signal
}

void MainWindow::updateFileStatus()
{
    QString output;
    if (model->rowCount() == 0)
    {
        output = tr("No packets loaded");
    }
    else
    {
        if (loadedFileName.length() > 2)
        {
            output = loadedFileName + " loaded";
            if (!logNotesSource.isEmpty() && !logNotes.isEmpty()) output += tr(", with notes");
        }
        else
        {
            output = tr("No file loaded");
        }

        if (bDirty)
        {
            output += " (X)";
        }
    }
    lbStatusFilename.setText(output);
}

CommFrameModel* MainWindow::getCommFrameModel()
{
    return model;
}


/*
 * All functions past this point set up the various other windows that can be opened
*/

void MainWindow::showSettingsDialog()
{
    if (!settingsDialog)
    {
        settingsDialog = new MainSettingsDialog();
        connect (settingsDialog, SIGNAL(updatedSettings()), this, SLOT(readUpdateableSettings()));
    }
    settingsDialog->show();
}

//always gets unfiltered list. You ask for the graphs so there is no need to send filtered frames
//now always creates a new window. This allows for multiple independent graphing windows
void MainWindow::showGraphingWindow()
{
/* could only allow the latest window to have these centering signals.
   if (lastGraphingWindow)
    {
        disconnect(lastGraphingWindow, SIGNAL(sendCenterTimeID(uint32_t,double)), this, SLOT(gotCenterTimeID(int32_t,double)));
        disconnect(this, SIGNAL(sendCenterTimeID(uint32_t,double)), lastGraphingWindow, SLOT(gotCenterTimeID(int32_t,double)));
        if (flowViewWindow)
        {
            disconnect(lastGraphingWindow, SIGNAL(sendCenterTimeID(uint32_t,double)), flowViewWindow, SLOT(gotCenterTimeID(int32_t,double)));
            disconnect(flowViewWindow, SIGNAL(sendCenterTimeID(uint32_t,double)), lastGraphingWindow, SLOT(gotCenterTimeID(int32_t,double)));
        }
    }
*/
    const QVector<CommFrame> *frames;
    if (!useFiltered)
        frames = model->getListReference();
    else
        frames = model->getFilteredListReference();
    lastGraphingWindow = new GraphingWindow(frames);
    graphWindows.append(lastGraphingWindow);
    lastGraphingWindow->setLogMarkers(logNotes.markers);

    connect(lastGraphingWindow, SIGNAL(sendCenterTimeID(uint32_t,double)), this, SLOT(gotCenterTimeID(uint32_t,double)));
    connect(this, SIGNAL(sendCenterTimeID(uint32_t,double)), lastGraphingWindow, SLOT(gotCenterTimeID(uint32_t,double)));

    if (flowViewWindow) //connect the two external windows together
    {
        connect(lastGraphingWindow, SIGNAL(sendCenterTimeID(uint32_t,double)), flowViewWindow, SLOT(gotCenterTimeID(uint32_t,double)));
        connect(flowViewWindow, SIGNAL(sendCenterTimeID(uint32_t,double)), lastGraphingWindow, SLOT(gotCenterTimeID(uint32_t,double)));
    }

    lastGraphingWindow->show();
}

void MainWindow::showTemporalGraphWindow()
{
    //only create an instance of the object if we dont have one. Otherwise just display the existing one.
    if (!temporalGraphWindow)
    {
        const QVector<CommFrame> *frames;
        if (!useFiltered)
            frames = model->getListReference();
        else
            frames = model->getFilteredListReference();

        if(frames->count() > 2000)
        {
            QMessageBox::StandardButton confirmDialog;
            confirmDialog = QMessageBox::question(this, "Danger Will Robinson", "There are a lot of frames (>2000) to plot, this may take a while or crash the app. Crash likely with more than 10k frames. Continue?",
                                          QMessageBox::Yes|QMessageBox::No);
            if (confirmDialog == QMessageBox::No)
            {
                return;
            }
        }

        temporalGraphWindow = new TemporalGraphWindow(frames);
    }

    temporalGraphWindow->show();
}

void MainWindow::showFrameDataAnalysis()
{
    //only create an instance of the object if we dont have one. Otherwise just display the existing one.
    if (!frameInfoWindow)
    {
        if (!useFiltered)
            frameInfoWindow = new FrameInfoWindow(model->getListReference());
        else
            frameInfoWindow = new FrameInfoWindow(model->getFilteredListReference());
    }
    frameInfoWindow->show();
}

void MainWindow::showISOInterpreterWindow()
{
    if (!isoWindow)
    {
        if (!useFiltered)
            isoWindow = new ISOTP_InterpreterWindow(model->getListReference());
        else
            isoWindow = new ISOTP_InterpreterWindow(model->getFilteredListReference());
    }
    isoWindow->show();
}

void MainWindow::showSnifferWindow()
{
    if (!snifferWindow)
        snifferWindow = new SnifferWindow(this);
    snifferWindow->show();
}

void MainWindow::showBisectWindow()
{
    if (!bisectWindow)
    {
        bisectWindow = new BisectWindow(model->getListReference());
    }
    bisectWindow->show();
}

void MainWindow::showCANBridgeWindow()
{
    if (!canBridgeWindow)
    {
        canBridgeWindow = new CANBridgeWindow(model->getListReference());
    }
    canBridgeWindow->show();
}

void MainWindow::showSearchWindow()
{
    if (!searchWindow)
    {
        searchWindow = new SearchWindow(model->getFilteredListReference(), dbcHandler);
        connect(searchWindow, &SearchWindow::jumpToFrameIndex, this, &MainWindow::jumpToSearchFrame);
        connect(this, &MainWindow::framesUpdated, searchWindow, &SearchWindow::updatedFrames);
        // Clear stale results whenever the filter changes (sendRefresh rebuilds filteredFrames)
        connect(model, &QAbstractItemModel::modelReset, searchWindow, [this]() {
            searchWindow->updatedFrames(0);
        });
    }
    searchWindow->show();
    searchWindow->raise();
}

void MainWindow::jumpToSearchFrame(int frameIndex)
{
    if (!model || frameIndex < 0 || frameIndex >= model->getFilteredListReference()->size())
        return;

    // frameIndex is a row in CommFrameModel (filteredFrames); map through the
    // sort proxy so the view scrolls to the correct visible row.
    QAbstractProxyModel *proxy = qobject_cast<QAbstractProxyModel *>(ui->canFramesView->model());
    QModelIndex srcIndex = model->index(frameIndex, 0);
    QModelIndex target = proxy ? proxy->mapFromSource(srcIndex) : srcIndex;
    if (target.isValid())
    {
        ui->canFramesView->scrollTo(target, QAbstractItemView::PositionAtCenter);
        ui->canFramesView->setCurrentIndex(target);
    }
}

void MainWindow::showFrameSenderWindow()
{
    if (!frameSenderWindow)
    {
        if (!useFiltered)
            frameSenderWindow = new FrameSenderWindow(model->getListReference());
        else
            frameSenderWindow = new FrameSenderWindow(model->getFilteredListReference());
    }
    frameSenderWindow->show();
}

void MainWindow::showPlaybackWindow()
{
    if (!playbackWindow)
    {
        if (!useFiltered)
            playbackWindow = new FramePlaybackWindow(model->getListReference());
        else
            playbackWindow = new FramePlaybackWindow(model->getFilteredListReference());
    }
    playbackWindow->show();
}

void MainWindow::showUDSFirmwareUploaderWindow()
{
    if (!udsFirmwareUploaderWindow)
    {
        udsFirmwareUploaderWindow = new UDSFirmwareUploaderWindow(model->getListReference());
    }
    udsFirmwareUploaderWindow->show();
}

void MainWindow::showComparisonWindow()
{
    if (!comparatorWindow)
    {
        comparatorWindow = new FileComparatorWindow();
    }
    comparatorWindow->show();
}

void MainWindow::showDBCComparisonWindow()
{
    if (!dbcComparatorWindow)
    {
        dbcComparatorWindow = new DBCComparatorWindow();
    }
    dbcComparatorWindow->show();
}

void MainWindow::showSingleMultiWindow()
{
    if (!discreteStateWindow)
    {
        discreteStateWindow = new DiscreteStateWindow(model->getListReference());
    }
    discreteStateWindow->show();
}

void MainWindow::showFuzzingWindow()
{
    if (!fuzzingWindow)
    {
        fuzzingWindow = new FuzzingWindow(model->getListReference());
    }
    fuzzingWindow->show();
}

void MainWindow::showMCConfigWindow()
{
    if (!motorctrlConfigWindow)
    {
        motorctrlConfigWindow = new MotorControllerConfigWindow(model->getListReference());
        //connect(motorctrlConfigWindow, SIGNAL(sendCommFrame(const CommFrame*,int)), worker, SLOT(sendFrame(const CommFrame*,int)));
        //connect(motorctrlConfigWindow, SIGNAL(sendFrameBatch(const QList<CommFrame>*)), worker, SLOT(sendFrameBatch(const QList<CommFrame>*)));
    }
    motorctrlConfigWindow->show();
}

void MainWindow::showUDSScanWindow()
{
    if (!udsScanWindow)
    {
        udsScanWindow = new UDSScanWindow(model->getListReference());
    }
    udsScanWindow->show();
}

void MainWindow::showObd2Window()
{
    if (!obd2Window)
    {
        ISOTP_HANDLER *isotp = HandlerFactory::createISOTPHandler();
        obd2Window = new Obd2Window(new Obd2Poller(isotp), CANConManager::getInstance()->getNumBuses());
        isotp->setParent(obd2Window); //deleted with the window, after the poller that uses it
        obd2Window->setHelpCallback([]() { HelpWindow::getRef()->showHelp("obd2.md"); });
        obd2Window->setListenOnlyCheck([](int bus) {
            int busBase = 0;
            for (CANConnection *conn : CANConManager::getInstance()->getConnections())
            {
                if (bus < busBase + conn->getNumBuses())
                {
                    CANBus settings;
                    return conn->getBusSettings(bus - busBase, settings) && settings.isListenOnly();
                }
                busBase += conn->getNumBuses();
            }
            return false;
        });
        obd2Window->setClockCheck([]() {
            //each adapter stamps its frames with its own clock unless the system clock is used for all of them
            return CANConManager::getInstance()->getConnections().count() > 1
                   && !QSettings().value("Main/TimeClock", false).toBool();
        });
        obd2Window->setDbcLoader([this](const QString &path, int bus, const QList<quint32> &ecus, QString *error) {
            return attachObd2Dbc(path, bus, ecus, error);
        });
        obd2Window->setGraphOpener([this](int bus, const QList<Obd2Window::GraphSignal> &sigs, QString *error) {
            return graphObd2Signals(bus, sigs, error);
        });
    }
    obd2Window->show();
    obd2Window->raise();
}

//Loads the DBC file the OBD-II Poller wrote and attaches it to its bus. A copy already loaded from that file is used
//as it is when it has every ECU, since graphs may point at its signals; otherwise it has to be removed first.
bool MainWindow::attachObd2Dbc(const QString &path, int bus, const QList<quint32> &ecus, QString *error)
{
    DBCHandler *dbc = DBCHandler::getReference();
    DBCFile *file = nullptr;
    for (int i = 0; i < dbc->getFileCount(); i++)
    {
        if (QFileInfo(dbc->getFileByIdx(i)->getFullFilename()) == QFileInfo(path)) file = dbc->getFileByIdx(i);
    }

    bool loadedNow = false;
    if (file)
    {
        for (quint32 ecu : ecus)
        {
            if (!file->messageHandler->findMsgByID(ecu))
            {
                *error = tr("%1 is already loaded, without ECU 0x%2. Remove it in the DBC File Manager first (close the "
                            "graphs using it), or save the DBC under another name.").arg(file->getFilename()).arg(ecu, 0, 16);
                return false;
            }
        }
    }
    else
    {
        file = dbc->loadDBCFile(path);
        if (!file)
        {
            *error = tr("%1 was written but couldn't be loaded.").arg(path);
            return false;
        }
        loadedNow = true;
    }
    file->setAssocBus(bus);
    if (loadedNow && dbcFileWindow) dbcFileWindow->addLoadedFile(file);
    DBCSettingsUpdated();
    return true;
}

//Opens a graph window with the OBD-II Poller's signals, decoded by the DBC on that bus. ECUs that haven't sent a
//frame yet are left out, unless nothing has been captured at all.
bool MainWindow::graphObd2Signals(int bus, const QList<Obd2Window::GraphSignal> &sigs, QString *error)
{
    QSet<quint32> idsSeen;
    for (const CommFrame &frame : *model->getListReference())
    {
        if (frame.getBus() == bus) idsSeen.insert(frame.frameId());
    }

    DBCHandler *dbc = DBCHandler::getReference();
    QList<DBC_SIGNAL *> found;
    bool described = false;
    for (const Obd2Window::GraphSignal &wanted : sigs)
    {
        DBC_SIGNAL *sig = nullptr;
        for (int i = 0; i < dbc->getFileCount() && !sig; i++)
        {
            DBCFile *file = dbc->getFileByIdx(i);
            if (file->getAssocBus() != -1 && file->getAssocBus() != bus) continue;
            DBC_MESSAGE *msg = file->messageHandler->findMsgByID(wanted.first);
            if (msg) sig = msg->sigHandler->findSignalByName(wanted.second);
        }
        if (!sig) continue;
        described = true;
        if (idsSeen.isEmpty() || idsSeen.contains(wanted.first)) found.append(sig);
    }
    if (!described)
    {
        *error = tr("No DBC file on bus %1 describes these PIDs. Click Make DBC... first.").arg(bus);
        return false;
    }
    if (found.isEmpty())
    {
        *error = tr("None of these ECUs has answered on bus %1 yet.").arg(bus);
        return false;
    }

    static const QColor colors[] = {QColor(31, 119, 180), QColor(214, 39, 40), QColor(44, 160, 44),
                                    QColor(255, 127, 14), QColor(148, 103, 189), QColor(140, 86, 75),
                                    QColor(227, 119, 194), QColor(23, 190, 207)};
    showGraphingWindow();
    int n = 0;
    for (DBC_SIGNAL *sig : found)
    {
        GraphParams params;
        params.ID = sig->parentMessage->ID;
        params.bus = bus;
        params.startBit = sig->startBit;
        params.numBits = sig->signalSize;
        params.intelFormat = sig->intelByteOrder;
        params.isSigned = (sig->valType == SIGNED_INT);
        params.scale = sig->factor;
        params.bias = sig->bias;
        params.associatedSignal = sig;
        params.graphName = sig->name;
        params.lineColor = colors[n++ % 8];
        lastGraphingWindow->createGraph(params);
    }
    return true;
}

void MainWindow::showScriptingWindow()
{
    if (!scriptingWindow)
    {
        scriptingWindow = new ScriptingWindow(model->getListReference());
    }
    scriptingWindow->show();
}

void MainWindow::showRangeWindow()
{
    if (!rangeWindow)
    {
        rangeWindow = new RangeStateWindow(model->getListReference());
    }
    rangeWindow->show();
}

void MainWindow::showFuzzyScopeWindow()
{
    //not done yet
}

void MainWindow::showFlowViewWindow()
{
    if (!flowViewWindow)
    {
        if (!useFiltered)
            flowViewWindow = new FlowViewWindow(model->getListReference());
        else
            flowViewWindow = new FlowViewWindow(model->getFilteredListReference());
        connect(flowViewWindow, SIGNAL(sendCenterTimeID(uint32_t,double)), this, SLOT(gotCenterTimeID(int32_t,double)));
        connect(this, SIGNAL(sendCenterTimeID(uint32_t,double)), flowViewWindow, SLOT(gotCenterTimeID(int32_t,double)));
    }

    if (lastGraphingWindow)
    {
        connect(lastGraphingWindow, SIGNAL(sendCenterTimeID(uint32_t,double)), flowViewWindow, SLOT(gotCenterTimeID(int32_t,double)));
        connect(flowViewWindow, SIGNAL(sendCenterTimeID(uint32_t,double)), lastGraphingWindow, SLOT(gotCenterTimeID(int32_t,double)));
    }

    flowViewWindow->show();
}


void MainWindow::DBCSettingsUpdated()
    {
    updateFilterList();
    model->sendRefresh();
    }

void MainWindow::showDBCFileWindow()
{
    if (!dbcFileWindow)
    {
        dbcFileWindow = new DBCLoadSaveWindow(model->getListReference());
        connect(dbcFileWindow, &DBCLoadSaveWindow::updatedDBCSettings, this, &MainWindow::DBCSettingsUpdated);
    }
    dbcFileWindow->show();
}

void MainWindow::showSignalViewer()
{
    if (!signalViewerWindow)
    {
        if (!useFiltered)
            signalViewerWindow = new SignalViewerWindow(model->getListReference());
        else
            signalViewerWindow = new SignalViewerWindow(model->getFilteredListReference());
    }
    signalViewerWindow->show();
}

void MainWindow::showConnectionSettingsWindow()
{
    if (!connectionWindow)
        connectionWindow = new ConnectionWindow();

    // Trigger a one-shot state probe on all SerialBus connections before showing the
    // window.  PCAN on macOS never emits stateChanged on USB unplug, so this is the
    // only time we can pay the cost of a brief disconnect+reconnect (user-visible action).
    for (CANConnection *conn : CANConManager::getInstance()->getConnections()) {
        if (conn->getType() == CANCon::SERIALBUS)
            QMetaObject::invokeMethod(conn, "probeConnectionState", Qt::QueuedConnection);
    }

    connectionWindow->show();
}
