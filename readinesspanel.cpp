// BlueV8 issue #2; Claude Code.
#include "readinesspanel.h"
#include <QScopeGuard>
#include "connections/canconmanager.h"
#include "connections/capturelocation.h"
#ifdef BLUEV8_NATIVE_PCAN
#include "connections/pcanbasicconnection.h"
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
    mSummary = new QLabel(this);
    mSummary->setObjectName(QStringLiteral("lblReadinessSummary"));
    mSummary->setTextFormat(Qt::RichText);
    mSummary->setWordWrap(true);
    mSummary->setTextInteractionFlags(Qt::TextSelectableByMouse);
    auto* details = new QPushButton(tr("Details…"), this);
    details->setObjectName(QStringLiteral("btnReadinessDetails"));
    mRecheck = new QPushButton(tr("Recheck"), this);
    mRecheck->setObjectName(QStringLiteral("btnReadinessRecheck"));
    statusRow->addWidget(mSummary, 1);
    statusRow->addWidget(details);
    statusRow->addWidget(mRecheck);
    layout->addLayout(statusRow);

    auto* folderRow = new QHBoxLayout;
    mFolder = new QLabel(this);
    mFolder->setObjectName(QStringLiteral("lblCaptureFolder"));
    mFolder->setTextFormat(Qt::PlainText);
    mFolder->setWordWrap(true);
    mFolder->setTextInteractionFlags(Qt::TextSelectableByMouse);
    auto* open = new QPushButton(tr("Open Capture Folder"), this);
    open->setObjectName(QStringLiteral("btnOpenCaptureFolder"));
    auto* copy = new QPushButton(tr("Copy Path"), this);
    copy->setObjectName(QStringLiteral("btnCopyCaptureFolder"));
    auto* change = new QPushButton(tr("Change…"), this);
    change->setObjectName(QStringLiteral("btnChangeCaptureFolder"));
    mChange = change;
    mLegacy = new QPushButton(tr("Old Captures"), this);
    mLegacy->setObjectName(QStringLiteral("btnOpenLegacyCaptures"));
    mLegacy->setToolTip(tr("Captures made by earlier BlueV8 builds. They are kept where they are."));
    folderRow->addWidget(mFolder, 1);
    folderRow->addWidget(open);
    folderRow->addWidget(copy);
    folderRow->addWidget(change);
    folderRow->addWidget(mLegacy);
    layout->addLayout(folderRow);

    connect(details, &QPushButton::clicked, this, &ReadinessPanel::showDetails);
    connect(mRecheck, &QPushButton::clicked, this, [this] { refresh(true); });
    connect(open, &QPushButton::clicked, this, &ReadinessPanel::openCaptureFolder);
    connect(copy, &QPushButton::clicked, this, [] {
        QApplication::clipboard()->setText(QDir::toNativeSeparators(CaptureLocation::root()));
    });
    connect(change, &QPushButton::clicked, this, &ReadinessPanel::captureFolderSettingsRequested);
    connect(mLegacy, &QPushButton::clicked, this, [this] {
        const QString legacy = CaptureLocation::legacyRoot();
        if (!QDesktopServices::openUrl(QUrl::fromLocalFile(legacy)))
            message(tr("Cannot open folder"), tr("Windows could not open the folder. Its full path is:\n%1")
                    .arg(QDir::toNativeSeparators(legacy)), false);
    });

    mMonitor.setInterval(monitorIntervalMs);
    connect(&mMonitor, &QTimer::timeout, this, &ReadinessPanel::monitorTick);
    mMonitor.start();
    mLockTimer.setInterval(500);
    connect(&mLockTimer, &QTimer::timeout, this, &ReadinessPanel::updateFolderLock);
    mLockTimer.start();

    updateFolder();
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
    updateFolder();
    ++mPending;
    mRecheck->setEnabled(false);
    mSummary->setText(tr("System readiness: checking…"));
    auto checks = systemChecksForTest;
    runInBackground<QList<Item>>([folder, refreshRuntime, checks] {
        return gather(folder, refreshRuntime, checks);
    }, [this](const QList<Item>& items) {
        --mPending;
        mRecheck->setEnabled(mPending == 0);
        setItems(items);
    });
}

void ReadinessPanel::setItems(const QList<Item>& items)
{
    mItems = items;
    const Level level = items.isEmpty() ? Level::Unknown : Readiness::worst(items);
    mSummary->setText(QStringLiteral("<b style='color:%1'>%2</b>")
                          .arg(levelColor(level), Readiness::summary(items).toHtmlEscaped()));
    mSummary->setToolTip(Readiness::plainText(items));
    if (mDetailsText) mDetailsText->setHtml(Readiness::html(items));
    emit itemsChanged();
}

void ReadinessPanel::updateFolder()
{
    const QString root = CaptureLocation::root();
    mFolder->setText(tr("Capture folder: %1").arg(QDir::toNativeSeparators(root)));
    mFolder->setToolTip(QDir::toNativeSeparators(root));
    const QString legacy = CaptureLocation::legacyRoot();
    mLegacy->setVisible(QFileInfo(legacy).isDir() && QDir(legacy).absolutePath() != QDir(root).absolutePath());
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

void ReadinessPanel::openCaptureFolder()
{
    const QString root = CaptureLocation::root();
    if (!QFileInfo(root).isDir()) {
        message(tr("No captures yet"),
                tr("The capture folder does not exist yet. It is created at the first Start:\n%1")
                    .arg(QDir::toNativeSeparators(root)), false);
        return;
    }
    if (!QDesktopServices::openUrl(QUrl::fromLocalFile(root)))
        message(tr("Cannot open folder"), tr("Windows could not open the folder. Its full path is:\n%1")
                .arg(QDir::toNativeSeparators(root)), false);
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

void ReadinessPanel::updateFolderLock()
{
    const bool locked = captureFolderLocked();
    mChange->setEnabled(!locked);
    mChange->setToolTip(locked ? tr("Fixed while a capture is checked, running or being finalized; change it after Stop.")
                               : tr("Choose where new captures are saved."));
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
    updateFolder();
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
    updateFolderLock();
    bool runtimeLoaded = true;
#ifdef BLUEV8_NATIVE_PCAN
    if (connection && connection->getType() == CANCon::PCAN_BASIC)
        runtimeLoaded = static_cast<PCANBasicConnection*>(connection)->runtimeAvailable();
#else
    Q_UNUSED(connection);
#endif
    ++mPending;
    mRecheck->setEnabled(false);
    auto checks = systemChecksForTest;
    runInBackground<QList<Item>>([folder, checks] {
        return gather(folder, true, checks); // a failed runtime search is repeated
    }, [this, done, runtimeLoaded](const QList<Item>& items) {
        // After done(): a Start it triggers is already in flight, so the folder stays fixed.
        const auto unlock = qScopeGuard([this] { mStartCheckPending = false; updateFolderLock(); });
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
            else if (item.level == Level::Warning || item.level == Level::Severe) warnings << item;
        }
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
            return;
        }
        done(true);
    });
}

void ReadinessPanel::monitorTick()
{
    if (mMonitorBusy) return;
    const bool active = captureActiveForTest ? captureActiveForTest() : activeCapture() != nullptr;
    if (!active) {
        // A new capture starts from a clean slate: alerts are per capture.
        mCaptureActive = false;
        mSpaceAlert = mPowerAlert = Level::Ok;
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
        const Level power = Readiness::powerAlert(o.power);
        if (power > mPowerAlert)
            alerts << tr("Laptop on battery at %1%: connect the AC adapter.").arg(o.power.percent);
        mPowerAlert = power;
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
        auto* box = new QMessageBox(QMessageBox::Warning, tr("Capture warning"), text, QMessageBox::Ok, window());
        box->setAttribute(Qt::WA_DeleteOnClose);
        box->open(); // non-modal: the capture and GUI keep running
    });
}
