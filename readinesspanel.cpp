// BlueV8 issue #2; Claude Code.
#include "readinesspanel.h"
#include <QScopeGuard>
#include "connections/canconmanager.h"
#include "connections/capturelocation.h"
#ifdef BLUEV8_NATIVE_PCAN
#include "connections/pcanbasicconnection.h"
#include "connections/pcandriverprompt.h"
#include "connections/pcanruntime.h"
#endif
#include <QApplication>
#include <QClipboard>
#include <QDesktopServices>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QStorageInfo>
#include <QStyle>
#include <QTextBrowser>
#include <QThread>
#include <QUrl>
#include <QVBoxLayout>
#include <memory>

using Readiness::Item;
using Readiness::Level;

namespace {
constexpr int monitorIntervalMs = 30000;

QString levelColor(Level level)
{
    switch (level) {
    case Level::ActionRequired: return QStringLiteral("#b00020");
    case Level::Severe: return QStringLiteral("#c04000");
    case Level::Warning: return QStringLiteral("#a06000");
    case Level::Ok: return QStringLiteral("#1b7a1b");
    default: return QStringLiteral("#555555");
    }
}

#ifdef BLUEV8_NATIVE_PCAN
// Issue #22: the default connection exists before the PEAK driver on a new PC. Once the check finds
// the runtime, the connections that could not load it do so now; no restart of BlueV8.
void reloadRuntime(const QList<Item>& items)
{
    const Item* runtime = Readiness::find(items, QStringLiteral("pcan_runtime"));
    if (!runtime || runtime->level != Level::Ok) return;
    for (auto* connection : CANConManager::getInstance()->getConnections())
        if (connection->getType() == CANCon::PCAN_BASIC)
            static_cast<PCANBasicConnection*>(connection)->reloadRuntime();
}
#endif

QList<Item> gather(const QString& folder, bool refreshRuntime,
                   const std::function<QList<Item>(const QString&)>& checks)
{
    QList<Item> items;
#ifdef BLUEV8_NATIVE_PCAN
    items << PcanRuntime::check(refreshRuntime);
#else
    Q_UNUSED(refreshRuntime);
#endif
    items << (checks ? checks(folder) : Readiness::systemChecks(folder));
    return items;
}

QString itemLines(const QList<Item>& items)
{
    QStringList lines;
    for (const auto& item : items) {
        lines << QStringLiteral("• %1 — %2: %3").arg(Readiness::levelText(item.level), item.title, item.detail);
        if (!item.action.isEmpty()) lines << QStringLiteral("   What to do: %1").arg(item.action);
    }
    return lines.join('\n');
}
}

ReadinessPanel::ReadinessPanel(QWidget* parent) : QWidget(parent)
{
    setObjectName(QStringLiteral("readinessPanel"));
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(2);

    auto* statusRow = new QHBoxLayout;
    // Issue #4 7552123787: "Ready: Yes" or "Ready: No" with an alert icon; Details shows the items.
    mAlertIcon = new QLabel(this);
    mAlertIcon->setObjectName(QStringLiteral("lblReadinessAlert"));
    const int iconSize = style()->pixelMetric(QStyle::PM_SmallIconSize, nullptr, this);
    mAlertIcon->setPixmap(style()->standardIcon(QStyle::SP_MessageBoxWarning, nullptr, this).pixmap(iconSize, iconSize));
    mAlertIcon->hide();
    mSummary = new QLabel(this);
    mSummary->setObjectName(QStringLiteral("lblReadinessSummary"));
    mSummary->setTextFormat(Qt::RichText);
    mSummary->setWordWrap(true);
    mSummary->setTextInteractionFlags(Qt::TextSelectableByMouse);
    auto* details = new QPushButton(tr("Details…"), this);
    details->setObjectName(QStringLiteral("btnReadinessDetails"));
    mRecheck = new QPushButton(tr("Recheck"), this);
    mRecheck->setObjectName(QStringLiteral("btnReadinessRecheck"));
    statusRow->addWidget(mAlertIcon);
    statusRow->addWidget(mSummary, 1);
    statusRow->addWidget(details);
    statusRow->addWidget(mRecheck);
    layout->addLayout(statusRow);
    // Issue #4 7538044052: no separate Capture Folder row; the folder is set in BlueV8 Settings.

    connect(details, &QPushButton::clicked, this, &ReadinessPanel::showDetails);
    connect(mRecheck, &QPushButton::clicked, this, [this] { refresh(true); });

    mMonitor.setInterval(monitorIntervalMs);
    connect(&mMonitor, &QTimer::timeout, this, &ReadinessPanel::monitorTick);
    mMonitor.start();

    setItems({});
}

template <typename Result, typename Work, typename Done>
void ReadinessPanel::runInBackground(Work work, Done done)
{
    // The checks touch the disk and the PCAN driver: never on the GUI thread.
    auto result = std::make_shared<Result>();
    QThread* thread = QThread::create([result, work]() mutable { *result = work(); });
    connect(thread, &QThread::finished, this, [result, done]() mutable { done(*result); });
    connect(thread, &QThread::finished, thread, &QObject::deleteLater);
    thread->start(QThread::LowPriority);
}

void ReadinessPanel::refresh(bool refreshRuntime)
{
    const QString folder = CaptureLocation::root(); // QSettings on the GUI thread
    ++mPending;
    mRecheck->setEnabled(false);
    mSummary->setText(Readiness::summary({}));
    mAlertIcon->hide();
    auto checks = systemChecksForTest;
    runInBackground<QList<Item>>([folder, refreshRuntime, checks] {
        return gather(folder, refreshRuntime, checks);
    }, [this](const QList<Item>& items) {
        --mPending;
        mRecheck->setEnabled(mPending == 0);
        setItems(items);
#ifdef BLUEV8_NATIVE_PCAN
        reloadRuntime(items);
        PcanDriverPrompt::update(window(), items);
#endif
    });
}

void ReadinessPanel::setItems(const QList<Item>& items)
{
    mItems = items;
    const Level level = items.isEmpty() ? Level::Unknown : Readiness::worst(items);
    mSummary->setText(QStringLiteral("<b style='color:%1'>%2</b>")
                          .arg(levelColor(level), Readiness::summary(items).toHtmlEscaped()));
    mAlertIcon->setVisible(!items.isEmpty() && !Readiness::ready(items));
    mSummary->setToolTip(Readiness::plainText(items));
    if (mDetailsText) mDetailsText->setHtml(Readiness::html(items));
    emit itemsChanged();
}

int ReadinessPanel::message(const QString& title, const QString& text, bool question)
{
    if (messageForTest) return messageForTest(title, text, question);
    if (question)
        return QMessageBox::question(window(), title, text, QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
    QMessageBox box(QMessageBox::Warning, title, text, QMessageBox::Ok, window());
    box.setTextInteractionFlags(Qt::TextSelectableByMouse);
    return box.exec();
}

QMessageBox* ReadinessPanel::notice(const QString& title, const QString& text)
{
    // Not modal (open() would lock the main window, Stop included, until it is closed).
    auto* box = new QMessageBox(QMessageBox::Warning, title, text, QMessageBox::Ok, window());
    box->setAttribute(Qt::WA_DeleteOnClose);
    box->setAttribute(Qt::WA_ShowWithoutActivating);
    box->setWindowModality(Qt::NonModal);
    box->show();
    return box;
}

void ReadinessPanel::batteryNotice(const Readiness::Power& power)
{
    if (!Readiness::batteryBelow(power, Readiness::batteryNoticePercent) || mBatteryNotice) return;
    if (mBatteryClosed.isValid() && mBatteryClosed.elapsed() < batteryQuietMs) return;
    const QString title = tr("Battery"), text = tr("Battery at %1%, not plugged in: connect the AC adapter.\n"
                                                   "The capture is not affected by this message.").arg(power.percent);
    if (messageForTest) { messageForTest(title, text, false); mBatteryClosed.start(); return; }
    mBatteryNotice = notice(title, text);
    mBatteryNotice->setObjectName(QStringLiteral("batteryNotice"));
    connect(mBatteryNotice, &QDialog::finished, this, [this] { mBatteryClosed.start(); });
}

bool ReadinessPanel::captureBusy()
{
    for (auto* connection : CANConManager::getInstance()->getConnections()) {
        const auto c = connection->captureControlState();
        // stopPending covers Stop requested, Trace not yet confirmed closed and files not yet named.
        if (c.supported && (c.active || c.startInFlight || c.stopPending || c.stopInFlight || c.namingPending))
            return true;
    }
    return false;
}

bool ReadinessPanel::captureFolderLocked() const
{
    return mStartCheckPending || (captureBusyForTest ? captureBusyForTest() : captureBusy());
}

void ReadinessPanel::chooseCaptureFolder()
{
    auto refuse = [this] {
        message(tr("Capture folder fixed"),
                tr("A capture is being checked, running or finalized. Its folder stays as it is until the session "
                   "is stopped and finalized; change the folder after that."), false);
    };
    if (captureFolderLocked()) { refuse(); return; }
    const QString current = CaptureLocation::root();
    const QString start = QFileInfo(current).isDir() ? current : QFileInfo(current).path();
    const QString chosen = QFileDialog::getExistingDirectory(window(), tr("Choose capture folder"), start);
    if (chosen.isEmpty()) return;
    if (captureFolderLocked()) { refuse(); return; } // a Start may have begun while the dialog was open
    const Item check = Readiness::checkCaptureFolder(chosen);
    if (check.level == Level::ActionRequired) {
        message(tr("Folder not usable"), check.detail + "\n\n" + check.action, false);
        return;
    }
    CaptureLocation::setRoot(QDir::cleanPath(chosen) == CaptureLocation::defaultRoot() ? QString() : chosen);
    refresh(false);
}

void ReadinessPanel::showDetails()
{
    if (!mDetails) {
        auto* dialog = new QDialog(window());
        dialog->setObjectName(QStringLiteral("readinessDetails"));
        dialog->setWindowTitle(tr("System Readiness"));
        dialog->setAttribute(Qt::WA_DeleteOnClose);
        auto* layout = new QVBoxLayout(dialog);
        mDetailsText = new QTextBrowser(dialog);
        mDetailsText->setOpenExternalLinks(true);
        layout->addWidget(mDetailsText);
        auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close, dialog);
        auto* copy = buttons->addButton(tr("Copy Report"), QDialogButtonBox::ActionRole);
        auto* recheck = buttons->addButton(tr("Recheck"), QDialogButtonBox::ActionRole);
        connect(copy, &QPushButton::clicked, this, [this] { QApplication::clipboard()->setText(Readiness::plainText(mItems)); });
        connect(recheck, &QPushButton::clicked, this, [this] { refresh(true); });
        connect(buttons, &QDialogButtonBox::rejected, dialog, &QDialog::close);
        connect(dialog, &QObject::destroyed, this, [this] { mDetailsText = nullptr; });
        layout->addWidget(buttons);
        dialog->resize(720, 420);
        mDetails = dialog;
    }
    mDetailsText->setHtml(Readiness::html(mItems));
    mDetails->show(); // non-modal
    mDetails->raise();
    mDetails->activateWindow();
}

CANConnection* ReadinessPanel::activeCapture()
{
    for (auto* connection : CANConManager::getInstance()->getConnections()) {
        const auto capture = connection->captureControlState();
        if (capture.supported && capture.active && !capture.liveInput) return connection;
    }
    return nullptr;
}

void ReadinessPanel::checkBeforeStart(CANConnection* connection, std::function<void(bool)> done)
{
    const QString folder = CaptureLocation::root();
    mSessionRoot = folder; // the session is created where it was checked
    mStartCheckPending = true;
    ++mPending;
    mRecheck->setEnabled(false);
    auto checks = systemChecksForTest;
    auto power = powerForTest;
    struct Checked { QList<Item> items; Readiness::Power power; };
    runInBackground<Checked>([folder, checks, power] {
        return Checked{gather(folder, true, checks), // a failed runtime search is repeated
                       power ? power() : Readiness::queryPower()};
    }, [this, done, target = QPointer<CANConnection>(connection)](const Checked& checked) {
        const QList<Item>& items = checked.items;
        // After done(): a Start it triggers is already in flight, so the folder stays fixed.
        const auto unlock = qScopeGuard([this] { mStartCheckPending = false; });
        --mPending;
        mRecheck->setEnabled(mPending == 0);
        setItems(items);
        QList<Item> blocking, warnings;
        for (const auto& item : items) {
            bool blocks = item.level == Level::ActionRequired;
#ifdef BLUEV8_NATIVE_PCAN
            blocks = blocks || PcanRuntime::blocksStart(item);
#endif
            if (blocks) blocking << item;
            // Issue #22 7783328597: the battery never asks before Start; batteryNotice says it.
            else if (item.key != QLatin1String("power") && (item.level == Level::Warning || item.level == Level::Severe)) warnings << item;
        }
        bool runtimeLoaded = true;
#ifdef BLUEV8_NATIVE_PCAN
        reloadRuntime(items);
        if (target && target->getType() == CANCon::PCAN_BASIC)
            runtimeLoaded = static_cast<PCANBasicConnection*>(target.data())->runtimeAvailable();
#endif
        const Item* runtime = Readiness::find(items, QStringLiteral("pcan_runtime"));
        if (!runtimeLoaded && runtime && runtime->level == Level::Ok) {
            Item restart{QStringLiteral("pcan_restart"), tr("PCAN connection created before the runtime was installed"),
                         Level::ActionRequired, tr("This connection could not load PCANBasic.dll when it was created."),
                         tr("Close and reopen BlueV8 (the saved connection is restored), then start again.")};
            blocking << restart;
        }
        if (!blocking.isEmpty()) {
            message(tr("Capture not started"),
                    tr("The capture was not started; nothing was recorded.\n\n%1").arg(itemLines(blocking)), false);
            done(false);
            return;
        }
        if (!warnings.isEmpty()) {
            const int answer = message(tr("Start capture?"),
                tr("Check before starting:\n\n%1\n\nStart the capture anyway?").arg(itemLines(warnings)), true);
            done(answer == QMessageBox::Yes);
            if (answer == QMessageBox::Yes) batteryNotice(checked.power);
            return;
        }
        done(true); // the Start first, then the notice
        batteryNotice(checked.power);
    });
}

void ReadinessPanel::monitorTick()
{
    if (mMonitorBusy) return;
    const bool active = captureActiveForTest ? captureActiveForTest() : activeCapture() != nullptr;
    if (!active) {
        // A new capture starts from a clean slate: alerts are per capture.
        mCaptureActive = false;
        mSpaceAlert = Level::Ok;
        return;
    }
    mCaptureActive = true;
    mMonitorBusy = true;
    // The drive the session actually writes to, not whatever the setting says now.
    QString folder = captureDirectoryForTest ? captureDirectoryForTest() : QString();
    if (folder.isEmpty() && !captureDirectoryForTest)
        if (auto* capture = activeCapture()) folder = capture->captureControlState().directory;
    if (folder.isEmpty()) folder = mSessionRoot;
    if (folder.isEmpty()) folder = CaptureLocation::root();
    auto space = spaceForTest;
    auto power = powerForTest;
    struct Observation { qint64 available = -1; QString volume; Readiness::Power power; };
    runInBackground<Observation>([folder, space, power] {
        Observation o;
        o.volume = QDir::toNativeSeparators(folder);
        if (space) o.available = space(folder);
        else {
            const QStorageInfo volume(folder);
            o.available = volume.isValid() && volume.isReady() ? volume.bytesAvailable() : -1;
            if (volume.isValid()) o.volume = QDir::toNativeSeparators(volume.rootPath());
        }
        o.power = power ? power() : Readiness::queryPower();
        return o;
    }, [this](const Observation& o) {
        mMonitorBusy = false;
        if (!mCaptureActive) return;
        QStringList alerts;
        // Only a change to a worse level alerts; recovery is shown quietly.
        const Level space = Readiness::spaceAlert(o.available);
        if (space != Level::Unknown && space > mSpaceAlert)
            alerts << tr("Disk space low: %1 left in the capture folder's drive.").arg(Readiness::formatBytes(o.available));
        if (space != Level::Unknown) mSpaceAlert = space;
        batteryNotice(o.power);
        // Keep the summary current without another full check.
        QList<Item> items = mItems;
        for (auto& item : items) {
            if (item.key == QLatin1String("disk_space") && o.available >= 0)
                item = Readiness::spaceItem(o.available, o.volume);
            if (item.key == QLatin1String("power")) item = Readiness::powerItem(o.power);
        }
        if (!items.isEmpty()) setItems(items);
        if (alerts.isEmpty()) return;
        const QString text = alerts.join('\n') + tr("\nThe capture continues; no data is deleted.");
        emit monitorAlert(text);
        if (messageForTest) { messageForTest(tr("Capture warning"), text, false); return; }
        notice(tr("Capture warning"), text);
    });
}
