// BlueV8 issue #4 7533130257; Claude Code. See bluev8settingsdialog.h.
#include "bluev8settingsdialog.h"

#include "afm/afmrunsettings.h"
#include "bus_protocols/diagnosticsettings.h"
#include "connections/capturelocation.h"
#include "connections/pcansendsink.h"
#include "github/githubaccountdialog.h"
#include "r2dialogs.h"

#include <QDialogButtonBox>
#include <QDir>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QPointer>
#include <QPushButton>
#include <QScrollArea>
#include <QSettings>
#include <QTabWidget>
#include <QVBoxLayout>

std::function<void()> BlueV8SettingsDialog::changeCaptureFolder;

namespace {
QPointer<BlueV8SettingsDialog> gShared; // the window every entry opens

QLabel* heading(QWidget* parent, const QString& text)
{
    auto* label = new QLabel(text, parent);
    QFont font = label->font();
    font.setBold(true);
    label->setFont(font);
    return label;
}

int pageIndex(BlueV8SettingsDialog::Page page)
{
    switch (page) {
    case BlueV8SettingsDialog::Page::Accounts: return 0;
    case BlueV8SettingsDialog::Page::Capture: return 1;
    case BlueV8SettingsDialog::Page::Send: return 2;
    }
    return 0;
}
} // namespace

BlueV8SettingsDialog::BlueV8SettingsDialog(Page page, QWidget* parent) : QDialog(parent)
{
    setWindowTitle(tr("BlueV8 Settings"));
    setObjectName(QStringLiteral("BlueV8SettingsDialog"));
    auto* layout = new QVBoxLayout(this);
    mPages = new QTabWidget(this);
    mPages->setObjectName(QStringLiteral("settingsPages"));
    layout->addWidget(mPages);

    // ---- Accounts and keys: the existing GitHub account and R2 key windows, shown here.
    auto* accounts = new QWidget;
    auto* accountsLayout = new QVBoxLayout(accounts);
    accountsLayout->addWidget(heading(accounts, tr("GitHub (AFM logic channel, logs and DBC files)")));
    mGitHub = new GitHubAccountDialog(accounts);
    embed(mGitHub);
    accountsLayout->addWidget(mGitHub);
    accountsLayout->addWidget(heading(accounts, tr("Cloudflare R2 (capture upload)")));
    mR2 = new R2SettingsDialog(accounts);
    embed(mR2);
    if (auto* own = mR2->findChild<QPushButton*>(QStringLiteral("r2Save"))) own->hide(); // this window's Save saves it
    accountsLayout->addWidget(mR2);
    accountsLayout->addStretch(1);
    auto* scroll = new QScrollArea;
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setWidget(accounts);
    mPages->addTab(scroll, tr("Accounts and keys"));

    // ---- Capture: the folder is changed by the readiness panel's own check (its lock, the folder check).
    auto* capture = new QWidget;
    auto* captureLayout = new QVBoxLayout(capture);
    auto* folderRow = new QHBoxLayout;
    mFolder = new QLabel(capture);
    mFolder->setObjectName(QStringLiteral("captureFolder"));
    mFolder->setWordWrap(true);
    mFolder->setTextInteractionFlags(Qt::TextSelectableByMouse);
    mChangeFolder = new QPushButton(tr("Change…"), capture);
    mChangeFolder->setObjectName(QStringLiteral("changeCaptureFolder"));
    mChangeFolder->setToolTip(tr("Choose the folder new capture sessions are written to. Not while a capture is being "
                                 "checked, running or finalized; a folder that cannot be used is refused with the reason."));
    mChangeFolder->setEnabled(bool(changeCaptureFolder));
    folderRow->addWidget(mFolder, 1);
    folderRow->addWidget(mChangeFolder);
    captureLayout->addLayout(folderRow);
    captureLayout->addStretch(1);
    mPages->addTab(capture, tr("Capture"));

    // ---- Send and diagnostics: the parameters that were in the send window's "Advanced send
    // settings" (issue #4 7526447639, 7530183624), with their QSettings keys and ranges.
    auto* send = new QWidget;
    auto* sendLayout = new QVBoxLayout(send);
    auto* intro = new QLabel(tr("Leave a field empty to keep its value. Each field shows the value in use, its default "
                                "and its range."), send);
    intro->setWordWrap(true);
    sendLayout->addWidget(intro);
    // Issue #4 7534491302: two columns (send session and AFM logic | diagnostics), so each field is
    // wide enough for the value in use, its default and its range without a very wide window.
    auto* columns = new QHBoxLayout;
    sendLayout->addLayout(columns);
    auto* left = new QVBoxLayout;
    columns->addLayout(left);

    auto* form = new QFormLayout;
    left->addLayout(form);
    form->addRow(heading(send, tr("Send session (next Start)")));
    const PcanSendSink::Settings d;
    using S = PcanSendSink::Settings;
    addNumber(send, form, "retries", QStringLiteral("ActiveSend/Retries"), tr("Retries (transmit full only)"),
              S::MinRetries, S::MaxRetries, d.retries, QString(),
              tr("Extra CAN_Write calls, only when the driver reports its transmit queue or buffer full (the frame "
                 "was not taken). Default %1, range %2-%3. Any other error stops the session; a call that does "
                 "not return is UNKNOWN and is never resent.").arg(d.retries).arg(S::MinRetries).arg(S::MaxRetries),
              [] { return S::load().retries; });
    addNumber(send, form, "backoffMs", QStringLiteral("ActiveSend/BackoffMs"), tr("Retry wait"), S::MinBackoffMs,
              S::MaxBackoffMs, d.backoffMs, tr("ms"),
              tr("Wait before each retry. Default %1 ms, range %2-%3 ms.").arg(d.backoffMs).arg(S::MinBackoffMs).arg(S::MaxBackoffMs),
              [] { return S::load().backoffMs; });
    addNumber(send, form, "writeTimeoutMs", QStringLiteral("ActiveSend/WriteTimeoutMs"), tr("CAN_Write timeout"),
              S::MinWriteTimeoutMs, S::MaxWriteTimeoutMs, d.writeTimeoutMs, tr("ms"),
              tr("A CAN_Write call running longer is UNKNOWN: sending closes and the session stops; the frame is "
                 "never resent. Default %1 ms, range %2-%3 ms.").arg(d.writeTimeoutMs).arg(S::MinWriteTimeoutMs).arg(S::MaxWriteTimeoutMs),
              [] { return S::load().writeTimeoutMs; });
    addNumber(send, form, "queueCapacity", QStringLiteral("ActiveSend/QueueCapacity"), tr("Queue"), S::MinQueue,
              S::MaxQueue, d.queueCapacity, tr("frames"),
              tr("Frames waiting to be written; more are refused. Default %1, range %2-%3.").arg(d.queueCapacity).arg(S::MinQueue).arg(S::MaxQueue),
              [] { return S::load().queueCapacity; });
    addNumber(send, form, "maxFramesPerSecond", QStringLiteral("ActiveSend/MaxFramesPerSecond"), tr("Bench rate limit"),
              S::MinRate, S::MaxRate, d.maxFramesPerSecond, tr("frames/s"),
              tr("Isolated bench sessions only: frames admitted per second (1 s burst); more are refused. "
                 "Default %1, range %2-%3. A vehicle session uses the vehicle rate below.").arg(d.maxFramesPerSecond).arg(S::MinRate).arg(S::MaxRate),
              [] { return S::load().maxFramesPerSecond; });
    addNumber(send, form, "vehicleFramesPerSecond", QStringLiteral("ActiveSend/VehicleFramesPerSecond"),
              tr("Vehicle rate limit"), S::MinVehicleRate, S::MaxVehicleRate, d.vehicleFramesPerSecond, tr("frames/s"),
              tr("Vehicle read-only sessions: frames admitted and written per second; more are refused. Default %1, "
                 "range %2-%3: the upper end is what the bus load and diagnostic safety basis in "
                 "docs/pcan-send-session.md \"Vehicle rate limit\" covers.").arg(d.vehicleFramesPerSecond).arg(S::MinVehicleRate).arg(S::MaxVehicleRate),
              [] { return S::load().vehicleFramesPerSecond; });
    addNumber(send, form, "vehicleBurst", QStringLiteral("ActiveSend/VehicleBurst"), tr("Vehicle burst"),
              S::MinVehicleBurst, S::MaxVehicleBurst, d.vehicleBurst, tr("frames"),
              tr("Vehicle read-only sessions: most frames sent at once before the rate applies. Default %1, "
                 "range %2-%3 (docs/pcan-send-session.md \"Vehicle rate limit\").").arg(d.vehicleBurst).arg(S::MinVehicleBurst).arg(S::MaxVehicleBurst),
              [] { return S::load().vehicleBurst; });
    auto* fixed = new QLabel(tr("Always on: stop on any driver error, UNKNOWN stop, bounded queue and rate."), send);
    fixed->setWordWrap(true);
    form->addRow(fixed);

    const AfmRunSettings a;
    using A = AfmRunSettings;
    auto* afmForm = new QFormLayout;
    left->addSpacing(12);
    left->addLayout(afmForm);
    left->addStretch(1);
    afmForm->addRow(heading(send, tr("AFM logic (next run; downloads: next download)")));
    addNumber(send, afmForm, "afmCallLimitMs", QStringLiteral("AFM/CallLimitMs"), tr("Call limit"), A::MinCallLimitMs,
              A::MaxCallLimitMs, a.callLimitMs, tr("ms"),
              tr("A logic call (onFrame, onTick, onStop, ...) running longer is interrupted and the run stops "
                 "as a fault. Default %1 ms, range %2-%3 ms (the upper end is the existing limit). From the "
                 "next AFM run.").arg(a.callLimitMs).arg(A::MinCallLimitMs).arg(A::MaxCallLimitMs),
              [] { return A::load().callLimitMs; });
    addNumber(send, afmForm, "afmThreadEndMs", QStringLiteral("AFM/ThreadEndMs"), tr("Thread end wait"),
              A::MinThreadEndMs, A::MaxThreadEndMs, a.threadEndMs, tr("ms"),
              tr("After Stop, how long the simulation thread may take to end before it is shown as stuck "
                 "(still watched, Start stays disabled until it ends); a call that does not return after its "
                 "interrupt ends the run after 2 x call limit + this. Default %1 ms, range %2-%3 ms. From the "
                 "next AFM run.").arg(a.threadEndMs).arg(A::MinThreadEndMs).arg(A::MaxThreadEndMs),
              [] { return A::load().threadEndMs; });
    addNumber(send, afmForm, "afmInputQueue", QStringLiteral("AFM/InputQueue"), tr("Input queue"), A::MinInputQueue,
              A::MaxInputQueue, a.inputQueue, tr("frames"),
              tr("Frames waiting for the logic; more are dropped and counted (input.dropped, INCOMPLETE). "
                 "Default %1, range %2-%3. From the next AFM run.").arg(a.inputQueue).arg(A::MinInputQueue).arg(A::MaxInputQueue),
              [] { return A::load().inputQueue; });
    addNumber(send, afmForm, "afmOutputQueue", QStringLiteral("AFM/OutputQueue"), tr("Output queue"),
              A::MinOutputQueue, A::MaxOutputQueue, a.outputQueue, tr("frames"),
              tr("Logic outputs waiting to be sent (and diagnostic requests and results waiting); more are "
                 "dropped and counted (queueDropped). Default %1, range %2-%3, as the send queue. From the next "
                 "AFM run.").arg(a.outputQueue).arg(A::MinOutputQueue).arg(A::MaxOutputQueue),
              [] { return A::load().outputQueue; });
    addNumber(send, afmForm, "afmDownloadIdleS", QStringLiteral("AFM/DownloadIdleTimeoutS"), tr("Download idle timeout"),
              A::MinDownloadIdleS, A::MaxDownloadIdleS, a.downloadIdleS, tr("s"),
              tr("A logic download that receives nothing for this long fails; the logic in use is kept. "
                 "Default %1 s, range %2-%3 s. From the next download.").arg(a.downloadIdleS).arg(A::MinDownloadIdleS).arg(A::MaxDownloadIdleS),
              [] { return A::load().downloadIdleS; });
    addNumber(send, afmForm, "afmDownloadDeadlineS", QStringLiteral("AFM/DownloadDeadlineS"), tr("Download deadline"),
              A::MinDownloadDeadlineS, A::MaxDownloadDeadlineS, a.downloadDeadlineS, tr("s"),
              tr("A logic download not finished after this long fails, even while data still arrives; the "
                 "logic in use is kept. Default %1 s, range %2-%3 s. From the next download.")
                  .arg(a.downloadDeadlineS).arg(A::MinDownloadDeadlineS).arg(A::MaxDownloadDeadlineS),
              [] { return A::load().downloadDeadlineS; });

    const DiagnosticSettings g;
    using G = DiagnosticSettings;
    auto* diagForm = new QFormLayout;
    columns->addLayout(diagForm);
    diagForm->addRow(heading(send, tr("Diagnostics (next OBD-II Poller or UDS Scanner Start, next AFM run)")));
    addNumber(send, diagForm, "isotpResponseWindowMs", QStringLiteral("Diagnostics/IsoTpResponseWindowMs"),
              tr("ISO-TP response window"), G::MinMs, G::MaxMs, g.isotpResponseWindowMs, tr("ms"),
              tr("How long after a diagnostic request (or after an ECU's \"response pending\") an answer is "
                 "still tied to it; later answers are unrelated, and an AFM request then times out. Default %1 ms, "
                 "range %2-%3 ms (the upper end is the UDS P2* limit). From the next Start of the OBD-II Poller or "
                 "the UDS Scanner and the next AFM run; other windows when next opened.")
                  .arg(g.isotpResponseWindowMs).arg(G::MinMs).arg(G::MaxMs),
              [] { return G::load().isotpResponseWindowMs; });
    addNumber(send, diagForm, "obdReplyTimeoutMs", QStringLiteral("Diagnostics/Obd2ReplyTimeoutMs"),
              tr("OBD-II P2 (answer wait)"), G::MinMs, G::MaxMs, g.obdReplyTimeoutMs, tr("ms"),
              tr("OBD-II Poller: how long it waits for an answer before the request counts as a timeout (P2). "
                 "Default %1 ms (ISO 15765-4), range %2-%3 ms. From the next Discover, Start polling or Read VIN.")
                  .arg(g.obdReplyTimeoutMs).arg(G::MinMs).arg(G::MaxMs),
              [] { return G::load().obdReplyTimeoutMs; });
    addNumber(send, diagForm, "obdPendingTimeoutMs", QStringLiteral("Diagnostics/Obd2PendingTimeoutMs"),
              tr("OBD-II P2* (after pending)"), G::MinMs, G::MaxMs, g.obdPendingTimeoutMs, tr("ms"),
              tr("OBD-II Poller: how long it waits after an ECU's \"response pending\" (P2*). Default %1 ms, "
                 "range %2-%3 ms. From the next Discover, Start polling or Read VIN.")
                  .arg(g.obdPendingTimeoutMs).arg(G::MinMs).arg(G::MaxMs),
              [] { return G::load().obdPendingTimeoutMs; });
    addNumber(send, diagForm, "obdSendTimeoutMs", QStringLiteral("Diagnostics/Obd2DriverResultMs"),
              tr("OBD-II driver result wait"), G::MinMs, G::MaxMs, g.obdSendTimeoutMs, tr("ms"),
              tr("OBD-II Poller: how long it waits for the driver to take a request (queue and CAN_Write); none "
                 "in time: not sent, outcome UNKNOWN, never resent. Default %1 ms, range %2-%3 ms. From the next "
                 "Discover, Start polling or Read VIN.").arg(g.obdSendTimeoutMs).arg(G::MinMs).arg(G::MaxMs),
              [] { return G::load().obdSendTimeoutMs; });
    addNumber(send, diagForm, "udsSendTimeoutMs", QStringLiteral("Diagnostics/UdsScanDriverResultMs"),
              tr("UDS Scanner driver result wait"), G::MinMs, G::MaxMs, g.udsSendTimeoutMs, tr("ms"),
              tr("UDS Scanner: how long it waits for the driver to take a request; none in time: outcome UNKNOWN, "
                 "never resent. Default %1 ms, range %2-%3 ms. From the next scan.")
                  .arg(g.udsSendTimeoutMs).arg(G::MinMs).arg(G::MaxMs),
              [] { return G::load().udsSendTimeoutMs; });

    auto* defaults = new QPushButton(tr("Restore defaults"), send);
    defaults->setObjectName(QStringLiteral("restoreDefaults"));
    defaults->setToolTip(tr("Puts each default in its field; Save then uses them."));
    auto* defaultsRow = new QHBoxLayout;
    defaultsRow->addWidget(defaults);
    defaultsRow->addStretch(1);
    sendLayout->addLayout(defaultsRow);
    sendLayout->addStretch(1);
    mPages->addTab(send, tr("Send and diagnostics"));

    mStatus = new QLabel(this);
    mStatus->setObjectName(QStringLiteral("settingsStatus"));
    mStatus->setWordWrap(true);
    mStatus->setTextInteractionFlags(Qt::TextSelectableByMouse);
    layout->addWidget(mStatus);
    auto* buttons = new QHBoxLayout;
    auto* save = new QPushButton(tr("Save"), this);
    save->setObjectName(QStringLiteral("settingsSave"));
    save->setDefault(true);
    auto* close = new QPushButton(tr("Close"), this);
    close->setObjectName(QStringLiteral("settingsClose"));
    buttons->addStretch(1);
    buttons->addWidget(save);
    buttons->addWidget(close);
    layout->addLayout(buttons);

    connect(defaults, &QPushButton::clicked, this, &BlueV8SettingsDialog::restoreDefaults);
    connect(save, &QPushButton::clicked, this, &BlueV8SettingsDialog::saveAll);
    connect(close, &QPushButton::clicked, this, &QDialog::reject);
    connect(mChangeFolder, &QPushButton::clicked, this, [this] {
        if (changeCaptureFolder) changeCaptureFolder();
        refreshCurrent();
    });
    refreshCurrent();
    showPage(page);
    resize(980, 720);
}

BlueV8SettingsDialog* BlueV8SettingsDialog::showShared(QWidget* parent, Page page)
{
    if (!gShared) {
        gShared = new BlueV8SettingsDialog(page, parent);
        gShared->setAttribute(Qt::WA_DeleteOnClose);
    }
    gShared->showPage(page);
    gShared->show();
    gShared->raise();
    gShared->activateWindow();
    return gShared;
}

void BlueV8SettingsDialog::showPage(Page page) { mPages->setCurrentIndex(pageIndex(page)); }

QString BlueV8SettingsDialog::statusText() const { return mStatus->text(); }

void BlueV8SettingsDialog::embed(QDialog* dialog)
{
    // Shown as a part of this window: its own Close would only hide the part, and so would Escape.
    dialog->setWindowFlags(Qt::Widget);
    for (auto* box : dialog->findChildren<QDialogButtonBox*>())
        if (auto* own = box->button(QDialogButtonBox::Close)) own->hide();
    if (auto* own = dialog->findChild<QPushButton*>(QStringLiteral("r2SettingsClose"))) own->hide();
    dialog->installEventFilter(this);
}

bool BlueV8SettingsDialog::eventFilter(QObject* watched, QEvent* event)
{
    if ((watched == mGitHub || watched == mR2) && event->type() == QEvent::KeyPress
        && static_cast<QKeyEvent*>(event)->key() == Qt::Key_Escape) {
        reject(); // closes this window, as Escape anywhere else in it does
        return true;
    }
    return QDialog::eventFilter(watched, event);
}

void BlueV8SettingsDialog::addNumber(QWidget* page, QFormLayout* form, const char* name, const QString& key,
                                     const QString& label, int minimum, int maximum, int defaultValue,
                                     const QString& unit, const QString& help, std::function<int()> current)
{
    auto* edit = new QLineEdit(page);
    edit->setObjectName(QLatin1String(name));
    edit->setToolTip(help);
    form->addRow(label + QLatin1Char(':'), edit);
    mNumbers.append({key, label, minimum, maximum, defaultValue, unit, edit, std::move(current)});
}

void BlueV8SettingsDialog::refreshCurrent()
{
    for (const Number& n : mNumbers) {
        const QString unit = n.unit.isEmpty() ? QString() : QLatin1Char(' ') + n.unit;
        n.edit->setPlaceholderText(tr("%1%2 (default %3, %4-%5)").arg(n.current()).arg(unit).arg(n.defaultValue)
                                       .arg(n.minimum).arg(n.maximum));
        // The whole text is shown (issue #4 7534491302: it was cut off in narrow fields).
        n.edit->setMinimumWidth(n.edit->fontMetrics().horizontalAdvance(n.edit->placeholderText()) + 32);
    }
    const QString root = CaptureLocation::root();
    mFolder->setText(root == CaptureLocation::defaultRoot()
                         ? tr("Capture folder: %1 (default: captures beside the program)").arg(QDir::toNativeSeparators(root))
                         : tr("Capture folder: %1").arg(QDir::toNativeSeparators(root)));
}

void BlueV8SettingsDialog::restoreDefaults()
{
    for (const Number& n : mNumbers) n.edit->setText(QString::number(n.defaultValue));
    mStatus->setText(tr("The defaults are in the fields. Press Save to use them."));
}

bool BlueV8SettingsDialog::saveAll()
{
    // Everything is checked first: a refused value leaves every setting as it was.
    QList<QPair<const Number*, int>> typed;
    for (const Number& n : mNumbers) {
        const QString text = n.edit->text().trimmed();
        if (text.isEmpty()) continue; // kept
        bool ok = false;
        const int value = text.toInt(&ok);
        if (!ok || value < n.minimum || value > n.maximum) {
            showPage(Page::Send);
            n.edit->setFocus();
            mStatus->setText(tr("Nothing saved: %1 must be a whole number from %2 to %3, not \"%4\".")
                                 .arg(n.label).arg(n.minimum).arg(n.maximum).arg(text));
            return false;
        }
        typed.append({&n, value});
    }
    // R2: its own check and save (the key only as a complete pair; empty fields keep what is saved).
    if (!mR2->saveAll()) {
        showPage(Page::Accounts);
        mStatus->setText(tr("Nothing saved: R2: %1").arg(mR2->statusText()));
        return false;
    }
    QSettings settings;
    QStringList changed;
    for (const auto& [n, value] : typed) {
        settings.setValue(n->key, value); // the key the settings' own load() reads and clamps
        changed << n->label;
    }
    for (const Number& n : mNumbers) n.edit->clear();
    refreshCurrent();
    mStatus->setText(changed.isEmpty() ? tr("Saved. %1").arg(mR2->statusText())
                                       : tr("Saved: %1. %2").arg(changed.join(QStringLiteral(", ")), mR2->statusText()));
    emit saved();
    return true;
}
