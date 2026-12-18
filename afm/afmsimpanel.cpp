#include "afm/afmsimpanel.h"
#include "afm/afmdiagbridge.h"
#include "bus_protocols/diagnosticsettings.h"

#include "connections/canconmanager.h"
#include "connections/pcansendsink.h"
#include "github/githubclient.h"
#include "github/githubsettings.h"
#include "r2client.h"
#include "r2dialogs.h"

#include <QDebug>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QLineEdit>
#include <QMessageBox>
#include <QRegularExpression>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QCheckBox>
#include <QJsonDocument>
#include <QHBoxLayout>
#include <QLabel>
#include <QMenu>
#include <QMouseEvent>
#include <QPointer>
#include <QPushButton>
#include <QToolButton>
#include <QWidgetAction>
#include <QSet>
#include <QSettings>
#include <QStandardPaths>
#include <QThread>
#include <QVBoxLayout>

namespace {
constexpr char TrustSetting[] = "AFM/TrustedSigningKey";
constexpr char GroupsOffSetting[] = "AFM/GroupsOff"; // issue #23: the send groups turned off, by name

// Issue #23: a click on a group turns it on or off and leaves the menu open, so several groups
// are set in one go; anything else closes it as usual.
class StayOpenMenu : public QMenu
{
public:
    using QMenu::QMenu;

protected:
    void mouseReleaseEvent(QMouseEvent *event) override
    {
        QAction *action = actionAt(event->pos());
        if (action && action->isEnabled() && action->isCheckable()) {
            action->trigger();
            return;
        }
        QMenu::mouseReleaseEvent(event);
    }
};

bool validSigningKey(const QString &keyId, const QString &publicKey)
{
    // Use the same Key ID syntax as the signing tool. Check the full hex string
    // before decoding: QByteArray::fromHex silently ignores invalid characters.
    static const QRegularExpression idFormat(QRegularExpression::anchoredPattern(QStringLiteral("[A-Za-z0-9._-]{1,64}")));
    static const QRegularExpression keyFormat(QRegularExpression::anchoredPattern(QStringLiteral("[0-9A-Fa-f]{64}")));
    return idFormat.match(keyId).hasMatch() && keyFormat.match(publicKey).hasMatch();
}

QString modeName(AfmSimPanel::Mode mode)
{
    switch (mode) {
    case AfmSimPanel::Mode::Shadow: return QStringLiteral("shadow");
    case AfmSimPanel::Mode::SendSession: return QStringLiteral("send-session");
    default: return QStringLiteral("bench-offline");
    }
}

QJsonArray toArray(const QStringList &list)
{
    QJsonArray array;
    for (const QString &item : list) array.append(item);
    return array;
}
}

QList<AfmTrustedKey> AfmSimPanel::configuredSigningKeys()
{
    QSettings settings;
    settings.setFallbacksEnabled(false);
    const QLatin1String setting(TrustSetting);
    if (!settings.contains(setting)) return AfmLogic::builtInKeys();

    const QVariantMap configured = settings.value(setting).toMap();
    const QString keyId = configured.value(QStringLiteral("keyId")).toString();
    const QString publicKey = configured.value(QStringLiteral("publicKey")).toString();
    if (!validSigningKey(keyId, publicKey)) return {};
    return {{keyId, QByteArray::fromHex(publicKey.toLatin1())}};
}

AfmSimPanel::Config AfmSimPanel::defaultConfig(std::function<QVector<CommFrame>()> offlineFrames)
{
    Config config;
    config.dataDirectory = QDir(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation))
                               .filePath(QStringLiteral("afm-sim"));
    // Establish trust once per process so a change cannot reuse already verified logic
    // from the previous trust configuration.
    static const QList<AfmTrustedKey> processKeys = configuredSigningKeys();
    config.keys = processKeys;
    config.offlineFrames = std::move(offlineFrames);
    QSettings settings;
    const QString owner = settings.value(QStringLiteral("AFM/UpdateOwner"), QLatin1String(AfmLogic::ChannelOwner)).toString();
    const QString repo = settings.value(QStringLiteral("AFM/UpdateRepo"), QLatin1String(AfmLogic::ChannelRepo)).toString();
    const QString ref = settings.value(QStringLiteral("AFM/UpdateRef"), QLatin1String(AfmLogic::ChannelRef)).toString();
    const QString path = settings.value(QStringLiteral("AFM/UpdatePath"), QLatin1String(AfmLogic::ChannelPath)).toString();
    // Issue #4 7523944624: the channel is private. The GitHub token set by hand (GitHub account
    // dialog) comes first, else this build's default read-only token; none: anonymous (fails).
    config.updateOnStart = settings.value(QStringLiteral("AFM/UpdateOnStart"), true).toBool();
    static const std::shared_ptr<AfmLogicStore> processStore = std::make_shared<AfmLogicStore>(config.keys);
    config.store = processStore;
    config.developerControls = settings.value(QStringLiteral("AFM/DeveloperControls"), false).toBool();
    config.loadRun = &AfmRunSettings::load; // issue #4 7526447639: the saved settings, read at each Start
    config.needsPassword = [owner, repo] {
        return BuiltInCredentials::gitHubTokenLocked(GitHubSettings::token(), GitHubSettings::apiUrl(), owner, repo);
    };
    config.fetch = [owner, repo, ref, path](std::function<void(const QByteArray &, const QString &)> done) {
        auto *client = new GitHubClient;
        const QString apiUrl = GitHubSettings::apiUrl();
        client->setApiUrl(apiUrl);
        // Issue #4 7526447639: the saved download limits, read at each download.
        const AfmRunSettings limits = AfmRunSettings::load();
        client->setTimeout(limits.downloadIdleS * 1000); // 7524658816: a stalled download ends with an error
        client->setDeadline(limits.downloadDeadlineS * 1000); // 7525872004: and so does one that never finishes
        const QString token = BuiltInCredentials::gitHubToken(GitHubSettings::token(), apiUrl, owner, repo);
        if (!token.isEmpty()) client->setToken(token);
        client->download(owner, repo, ref, path, [client, done](const QByteArray &data, const QString &error) {
            client->deleteLater();
            done(data, error);
        });
    };
    return config;
}

QString AfmSimPanel::startBlocker(const QList<CANConnection *> &connections, const CANConnection *owned)
{
    int backends = 0;
    for (CANConnection *connection : connections) {
        const auto state = connection->captureControlState();
        if (state.supported) {
            // A run is on the capture of exactly one capture backend.
            if (++backends > 1) return tr("more than one PCAN capture connection; keep only one");
            if (connection == owned) continue;
            if (state.active || state.startInFlight || state.stopInFlight || state.stopPending)
                return tr("a capture is running or still stopping");
            if (state.releaseUnknown || !state.deviceReleased || state.retirementInFlight)
                return tr("capture device release is not confirmed (UNKNOWN)");
            if (state.traceClosure != CANConnection::TraceClosure::NotStarted
                && state.traceClosure != CANConnection::TraceClosure::ConfirmedOff)
                return tr("Trace OFF is not confirmed (UNKNOWN)");
        } else if (connection->getStatus() != CANCon::CONNECTED) {
            return tr("connection %1 is not connected (disconnected or UNKNOWN)").arg(connection->getPort());
        }
    }
    return {};
}

CANConnection *AfmSimPanel::runningSendSession(const QList<CANConnection *> &connections)
{
    for (CANConnection *connection : connections) {
        const auto sink = connection->sendSession();
        if (!sink || sink->isClosed()) continue;
        const auto state = connection->captureControlState();
        if (state.active && !state.startInFlight && !state.stopInFlight && !state.stopPending) return connection;
    }
    return nullptr;
}

AfmSimPanel::AfmSimPanel(Config config, QWidget *parent)
    // Maintainer 7535439840 (issue #4): the panel sends frames and is not tied to AFM: "Send Logic".
    : QGroupBox(tr("Send Logic"), parent),
      mConfig(std::move(config)),
      mStoreHolder(mConfig.store ? mConfig.store : std::make_shared<AfmLogicStore>(mConfig.keys)),
      mStore(*mStoreHolder)
{
    qRegisterMetaType<AfmSimSummary>();

    versionLabel = new QLabel(this);
    modeLabel = new QLabel(this);
    statusLabel = new QLabel(this);
    for (QLabel *label : {versionLabel, modeLabel, statusLabel}) {
        label->setWordWrap(true);
        label->setTextFormat(Qt::PlainText);
    }
    // Issue #4 7521941631: default work view is capture + JS when a logic is installed. The JS
    // is passive (listen-only capture, nothing sent); unchecked, the capture runs alone.
    withCaptureBox = new QCheckBox(tr("Run the logic (passive, nothing sent) with Trace Capture"), this);
    withCaptureBox->setChecked(true);
    updateButton = new QPushButton(tr("Update AFM Logic"), this);
    groupsButton = new QToolButton(this);
    groupsButton->setObjectName(QStringLiteral("afmGroupsButton"));
    groupsButton->setPopupMode(QToolButton::InstantPopup);
    groupsButton->setMenu(new StayOpenMenu(groupsButton));
    mGroupsOff = QSettings().value(QLatin1String(GroupsOffSetting)).toStringList();
    // savvycan-cap#4 7836276567: the checks take effect only on Apply, all at once.
    {
        auto *row = new QWidget; // owned by the action
        auto *rowLayout = new QHBoxLayout(row);
        rowLayout->setContentsMargins(6, 2, 6, 2);
        groupsApplyButton = new QPushButton(tr("Apply"), row);
        groupsApplyButton->setObjectName(QStringLiteral("afmGroupsApply"));
        groupsCancelButton = new QPushButton(tr("Cancel"), row);
        groupsCancelButton->setObjectName(QStringLiteral("afmGroupsCancel"));
        rowLayout->addWidget(groupsApplyButton);
        rowLayout->addWidget(groupsCancelButton);
        mGroupsApplyAction = new QWidgetAction(this);
        mGroupsApplyAction->setDefaultWidget(row);
        connect(groupsApplyButton, &QPushButton::clicked, this, &AfmSimPanel::applyGroups);
        connect(groupsCancelButton, &QPushButton::clicked, this, &AfmSimPanel::cancelGroups);
        // Opened or closed, the menu shows the groups on: checks not applied are dropped.
        const auto drop = [this] {
            mStaged = false;
            refreshGroups();
        };
        connect(groupsButton->menu(), &QMenu::aboutToShow, this, drop);
        connect(groupsButton->menu(), &QMenu::aboutToHide, this, drop);
    }
    startButton = new QPushButton(tr("Start Sending"), this);
    stopButton = new QPushButton(tr("Stop Sending"), this);
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(4, 4, 4, 4);
    // Issue #23 7803651042 ("软件宽度照这个来", V242.249 at 977 wide): Groups under Update AFM Logic,
    // not beside it, so the panel is no wider than before.
    groupsButton->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    for (QWidget *widget : std::initializer_list<QWidget *>{versionLabel, modeLabel, withCaptureBox, updateButton, groupsButton})
        layout->addWidget(widget);
    for (QWidget *widget : std::initializer_list<QWidget *>{startButton, stopButton, statusLabel})
        layout->addWidget(widget);
    // Issue #4 7522801141: the daily view runs the logic with Trace Capture only; the replay
    // Start/Stop stays for development (AFM/DeveloperControls). Issue #4 7537201658: the
    // development Start only replays the loaded frames (the live, virtual bus and ACTIVE bench
    // modes were removed).
    for (QWidget *widget : std::initializer_list<QWidget *>{modeLabel, withCaptureBox, startButton, stopButton})
        widget->setVisible(mConfig.developerControls);
    // savvycan-cap#7 ("点击开始采集后，按钮位置不要动"): the daily view sits above Start, so its mode and status
    // lines keep one line's height whatever they say (the whole text is in the tool tip), and the mode
    // line, shown while a send session runs, keeps its place while hidden.
    if (!mConfig.developerControls) {
        for (QLabel *label : {modeLabel, statusLabel}) {
            label->setWordWrap(false);
            label->setAlignment(Qt::AlignLeft | Qt::AlignTop);
            label->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
            label->setFixedHeight(label->fontMetrics().lineSpacing());
        }
        QSizePolicy keep = modeLabel->sizePolicy();
        keep.setRetainSizeWhenHidden(true);
        modeLabel->setSizePolicy(keep);
    }

    if (mConfig.developerControls) {
        auto *trustButton = new QPushButton(tr("AFM Signing Key…"), this);
        layout->insertWidget(layout->count() - 1, trustButton);
        connect(trustButton, &QPushButton::clicked, this, &AfmSimPanel::editSigningKey);
    }

    connect(updateButton, &QPushButton::clicked, this, &AfmSimPanel::updateLogic);
    connect(startButton, &QPushButton::clicked, this, &AfmSimPanel::startSending);
    connect(stopButton, &QPushButton::clicked, this, &AfmSimPanel::stopSending);
    auto *manager = CANConManager::getInstance();
    connect(manager, &CANConManager::framesReceived, this, &AfmSimPanel::framesReceived);
    connect(manager, &CANConManager::protocolFramesReceived, this, &AfmSimPanel::sessionFramesReceived);
    connect(manager, &CANConManager::connectionListChanged, this, [this, manager] {
        if (mState == State::Running && manager->getConnections() != mConnectionSet)
            requestStop(tr("the connections changed"));
    });
    connect(&mTimer, &QTimer::timeout, this, &AfmSimPanel::watch);
    mTimer.start(100);

    const QString legacy = AfmLogicStore::removeLegacyCache(mConfig.dataDirectory);
    statusLabel->setText(legacy.isEmpty() ? tr("Stopped") : tr("Stopped; %1").arg(legacy));
    refresh();
    // Issue #4 7523944624: at program start the logic is downloaded and verified without a click.
    if (mConfig.updateOnStart && !mStore.startupFetchDone) {
        mStore.startupFetchDone = true;
        QTimer::singleShot(0, this, &AfmSimPanel::updateLogic);
    }
}

AfmSimPanel::~AfmSimPanel()
{
    mTimer.stop();
    delete mDiagBridge; // before the panel it asks whether the run may send
    mDiagBridge = nullptr;
    if (!mThread) return;
    // Application exit during a run: end it without onStop, keep its record. A ThreadStuck
    // run is recorded already and its worker may be deleted by now: only a live run's is touched.
    if (mState == State::Running || mState == State::Stopping) disconnect(mWorker, nullptr, this, nullptr);
    mShared->stopping = true;
    mShared->interrupt();
    const AfmSimSummary summary = mShared->snapshot();
    // The capture is the main window's: it is not ended here.
    if (mState == State::Running && mLiveUsed && mLiveSource) mLiveAtStop = mLiveSource->captureControlState();
    const bool ended = endThread(5000);
    if (mState != State::Running && mState != State::Stopping) return; // its stop record is written
    QString error;
    appendRecord(stopRecord(summary, mState == State::Stopping ? mStopReason : tr("application closed")), &error);
    if (!ended) qWarning() << "AFM simulation thread still running at exit";
}

QString AfmSimPanel::recordPath() const
{
    return QDir(mConfig.dataDirectory).filePath(QStringLiteral("sessions.jsonl"));
}

AfmSimPanel::LogicStats AfmSimPanel::logicStats() const
{
    LogicStats stats;
    if (!mShared) return stats; // no run yet; mShared stays the last run's after it ends
    const AfmSimSummary now = mShared->snapshot();
    stats.hasRun = true;
    stats.running = isBusy();
    stats.jsReceived = now.inputFrames;
    stats.filtered = now.filtered;
    stats.dropped = now.inputDropped;
    stats.inputFilter = now.inputFilter;
    return stats;
}

void AfmSimPanel::editSigningKey()
{
    QSettings settings;
    settings.setFallbacksEnabled(false);
    const QLatin1String setting(TrustSetting);
    const QVariantMap configured = settings.value(setting).toMap();

    QDialog dialog(this);
    dialog.setWindowTitle(tr("AFM Signing Key"));
    auto *layout = new QFormLayout(&dialog);
    auto *keyIdField = new QLineEdit(configured.value(QStringLiteral("keyId")).toString(), &dialog);
    auto *publicKeyField = new QLineEdit(configured.value(QStringLiteral("publicKey")).toString(), &dialog);
    layout->addRow(tr("Key ID"), keyIdField);
    layout->addRow(tr("Ed25519 public key (hex)"), publicKeyField);
    auto *help = new QLabel(tr("Leave both fields empty to restore the built-in keys. Changes apply after restarting SavvyCAN."), &dialog);
    help->setWordWrap(true);
    layout->addRow(help);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel, &dialog);
    layout->addRow(buttons);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, [&] {
        const QString keyId = keyIdField->text().trimmed();
        const QString publicKey = publicKeyField->text().trimmed();
        const bool restoreDefaults = keyId.isEmpty() && publicKey.isEmpty();
        if (!restoreDefaults && !validSigningKey(keyId, publicKey)) {
            QMessageBox::warning(&dialog, tr("Invalid AFM Signing Key"),
                                 tr("Enter a Key ID (1–64 letters, digits, dots, underscores or hyphens) "
                                    "and a 32-byte Ed25519 public key (64 hexadecimal characters)."));
            return;
        }
        const QString confirmation = restoreDefaults
            ? tr("Restore the built-in AFM signing keys after restarting SavvyCAN?")
            : tr("Trust only AFM signing key %1 after restarting SavvyCAN?").arg(keyId);
        if (QMessageBox::warning(&dialog, dialog.windowTitle(), confirmation,
                                 QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes)
            return;

        if (restoreDefaults) settings.remove(setting);
        else settings.setValue(setting, QVariantMap{{QStringLiteral("keyId"), keyId},
                                                   {QStringLiteral("publicKey"), publicKey.toLower()}});
        settings.sync();
        if (settings.status() != QSettings::NoError) {
            QMessageBox::warning(&dialog, dialog.windowTitle(), tr("Could not save the AFM signing key setting."));
            return;
        }
        dialog.accept();
    });
    if (dialog.exec() == QDialog::Accepted)
        statusLabel->setText(tr("Signing key setting saved. Restart SavvyCAN to apply it."));
}

void AfmSimPanel::updateLogic()
{
    // A running simulation keeps the logic it started with (its own copy of the script); a
    // newly verified version is used from the next Start (7523944624).
    // Issue #4 7524658816: Update during a download starts a new one. Each request has its own
    // number and only the newest one's answer is used: an older answer, whenever it comes, is
    // dropped (the old download ends by itself, at the latest at its timeout).
    if (mConfig.keys.isEmpty() || !mConfig.fetch) {
        statusLabel->setText(tr("Update unavailable: no trusted signing key; keeping %1 (capture only)")
                                 .arg(mStore.describe()));
        return;
    }
    const bool again = mUpdating;
    const quint64 request = ++mUpdateRequest;
    mUpdating = true;
    mUpdateNote = again ? tr("Downloading the AFM logic again (the earlier download is ignored)…")
                        : tr("Checking for AFM logic…");
    QPointer<AfmSimPanel> self(this);
    const auto fetch = [self, request] {
        self->mConfig.fetch([self, request](const QByteArray &data, const QString &error) {
            if (self && request == self->mUpdateRequest) self->finishUpdate(data, error);
        });
    };
    const bool ask = mConfig.needsPassword && mConfig.needsPassword();
    if (ask) mUpdateNote = tr("Waiting for the BlueV8 password…");
    statusLabel->setText(mUpdateNote);
    refresh();
    if (!ask) return fetch();
    BuiltInUnlockDialog::request(window(), [self, request, fetch](bool unlocked) {
        if (!self || request != self->mUpdateRequest) return;
        if (!unlocked) return self->finishUpdate({}, tr("the BlueV8 password was not entered (Update AFM Logic asks again)"));
        self->mUpdateNote = tr("Checking for AFM logic…");
        self->statusLabel->setText(self->mUpdateNote);
        fetch();
    });
}

void AfmSimPanel::finishUpdate(const QByteArray &data, const QString &error)
{
    mUpdating = false;
    QString message;
    AfmLogicStore::Result result = AfmLogicStore::Result::Rejected;
    if (!error.isEmpty())
        message = tr("Update failed: %1; keeping %2").arg(error, mStore.describe());
    else
        result = mStore.install(data, &message);
    mUpdateFailed = result == AfmLogicStore::Result::Rejected; // for the capture question
    if (!mStore.hasLogic()) message += tr(" (no verified logic in this session: capture only)");
    else if (result == AfmLogicStore::Result::Installed && mState != State::Idle)
        message += tr(" (the running simulation keeps v%1; the new version is used from the next Start)").arg(mRunLogicVersion);
    mUpdateNote = message;
    statusLabel->setText(message);
    QJsonObject record{{QStringLiteral("event"), QStringLiteral("update")},
                       {QStringLiteral("result"), result == AfmLogicStore::Result::Installed ? QStringLiteral("installed")
                                                  : result == AfmLogicStore::Result::AlreadyCurrent ? QStringLiteral("current")
                                                                                                     : QStringLiteral("rejected")},
                       {QStringLiteral("message"), message}};
    QString recordError;
    if (!appendRecord(record, &recordError)) {
        mUpdateNote = message + tr("\nWARNING: record not written: %1").arg(recordError);
        statusLabel->setText(mUpdateNote);
    }
    refresh();
}

void AfmSimPanel::startSending()
{
    if (mState != State::Idle) return;
    mUpdateNote.clear(); // a run shows only the updates made while it runs
    const QList<CANConnection *> connections = CANConManager::getInstance()->getConnections();
    // Active vehicle diagnostics by the logic: a live run on the running PCAN send session.
    CANConnection *session = !mStartingWithCapture ? runningSendSession(connections) : nullptr;
    const std::shared_ptr<PcanSendSink> sessionSink = session ? session->sendSession() : nullptr;
    if (!sessionSink) session = nullptr;
    // Issue #4 7537201658: live input only with Trace Capture (startWithCapture) or on a send
    // session; otherwise the development Start replays the loaded frames.
    const bool live = mStartingWithCapture || session;
    // With a capture the operator has already chosen to go on with the current version (7524744899).
    QString why = mUpdating && !mStartingWithCapture && !mStartingWithSession ? tr("an update is in progress")
                : !mStore.hasLogic() && !mPinnedLogic.isValid() ? tr("no verified AFM logic is installed")
                                                                 : startBlocker(connections, session);
    // Started with a send session, it runs on that session or not at all (never a session of its own).
    if (why.isEmpty() && mStartingWithSession && !session) why = tr("the send session is not running");
    if (!why.isEmpty()) {
        statusLabel->setText(tr("Not started: %1").arg(why));
        return;
    }
    const Mode mode = session ? Mode::SendSession : live ? Mode::Shadow : Mode::BenchOffline;
    // Replay takes the loaded frames as they are now; live takes none of them.
    const QVector<CommFrame> replay = !live && mConfig.offlineFrames ? mConfig.offlineFrames() : QVector<CommFrame>();
    // Issue #4 7526447639: the run settings and the ISO-TP response window saved in the PCAN Send
    // and Diagnostics Session window apply from this Start; the start record names them.
    if (mConfig.loadRun) mConfig.run = mConfig.loadRun();
    const DiagnosticSettings diagnosticSettings = DiagnosticSettings::load();
    const int responseWindowMs = diagnosticSettings.isotpResponseWindowMs;
    const int requestAttempts = diagnosticSettings.requestAttempts; // issue #17
    auto shared = std::make_shared<AfmSimShared>(mConfig.run.inputQueue, mConfig.run.outputQueue, mConfig.run.maxNotes,
                                                 mConfig.run.maxInsufficient, mConfig.run.tickUs);
    CANConnection *pcan = nullptr; // startBlocker allows at most one capture backend
    QString captureDirectory;
    int busBase = 0, pcanBusBase = 0;
    for (CANConnection *connection : connections) {
        const auto state = connection->captureControlState();
        if (state.supported) {
            pcan = connection;
            captureDirectory = state.directory;
            pcanBusBase = busBase;
        }
        busBase += connection->getNumBuses();
    }
    // Only a run with Trace Capture takes the capture's frames; a replay and a send session's run
    // open nothing (capture stays excluded while a replay runs).
    if (!mStartingWithCapture) pcan = nullptr;
    emit liveStarting(true); // before the capture opens: background file work and uploads stop now
    QString error;
    if (pcan) {
        shared->setBusOffset(pcanBusBase);
        // The device thread hands the capture's input to shared, ahead of the display queue. The
        // main window starts the capture (Trace ON) with this sink (startWithCapture).
        mCaptureSink = shared;
    }
    const QString pcanMode = pcan ? QStringLiteral("capture session (Trace ON, started by Trace Capture; listen-only, or acknowledging when ACK "
                                                  "was checked: session.json pcan_acknowledges), JS input")
                           : session ? QStringLiteral("the running PCAN send session (%1): its received frames in, outputs to it")
                                           .arg(sessionSink->sessionMode())
                                     : QStringLiteral("n/a");
    // Issue #4 7524744899: a run started after the capture question runs the version the
    // question named, even if a download installed a newer one while it was open.
    const AfmLogicPackage logic = mPinnedLogic.isValid() ? mPinnedLogic : mStore.current();
    mRunLogicVersion = logic.version;
    mRunLogicSha256 = logic.sha256;
    // Issue #23: the run starts with the groups on as the menu has them.
    mRunGroups = logic.groups;
    mRunGroupsOn = groupsOn(mRunGroups);
    mGroupChanges = QJsonArray();
    shared->setActiveGroups(mRunGroupsOn);
    QJsonObject record{{QStringLiteral("event"), QStringLiteral("start")},
                       {QStringLiteral("logicVersion"), mRunLogicVersion},
                       {QStringLiteral("logicSha256"), mRunLogicSha256},
                       {QStringLiteral("mode"), modeName(mode)},
                       {QStringLiteral("input"), live ? QStringLiteral("live") : QStringLiteral("replay")},
                       {QStringLiteral("loadedFrames"), replay.size()},
                       {QStringLiteral("pcanLiveInput"), pcanMode},
                       {QStringLiteral("lastCaptureDirectory"), captureDirectory}};
    if (pcan) record.insert(QStringLiteral("pcanStartRequest"), qint64(0)); // the capture starts after this record
    if (!mRunGroups.isEmpty()) {
        QJsonObject groups{{QStringLiteral("declared"), QJsonArray::fromStringList(mRunGroups)},
                           {QStringLiteral("on"), QJsonArray::fromStringList(mRunGroupsOn)}};
        record.insert(QStringLiteral("groups"), groups);
    }
    QJsonObject runSettings{{QStringLiteral("callLimitMs"), mConfig.run.callLimitMs},
                            {QStringLiteral("threadEndMs"), mConfig.run.threadEndMs},
                            {QStringLiteral("inputQueue"), mConfig.run.inputQueue},
                            {QStringLiteral("outputQueue"), mConfig.run.outputQueue},
                            {QStringLiteral("tickUs"), mConfig.run.tickUs}}; // the onTick period (#4 7536403933)
    if (session) {
        record.insert(QStringLiteral("sendSessionMode"), PcanSendSink::modeName(sessionSink->mode()));
        record.insert(QStringLiteral("pcanPort"), session->getPort());
        runSettings.insert(QStringLiteral("isotpResponseWindowMs"), responseWindowMs);
        runSettings.insert(QStringLiteral("diagnosticAttempts"), requestAttempts);
    }
    record.insert(QStringLiteral("settings"), runSettings);
    mLiveSource = pcan;
    mLiveStartRequest = 0; // captureStartRequested() sets it
    mCaptureOwned = pcan != nullptr; // the capture is the main window's to stop
    if (!appendRecord(record, &error)) {
        shared->stopping = true;
        mCaptureSink.reset(); // not started: startWithCapture refuses, and the capture does not start
        mCaptureOwned = false;
        statusLabel->setText(tr("Not started: the simulation record cannot be written (%1)").arg(error));
        emit liveStarting(false);
        return;
    }

    mMode = mode;
    mLive = live;
    mTransmit = mode == Mode::SendSession;
    mSessionConnection = session;
    mSessionSink = sessionSink;
    mSessionBusBase = pcanBusBase;
    mSessionRefusal.clear();
    mConnectionSet = connections;
    mStopReason.clear();
    mFault.clear();
    mStopText.clear();
    mStopRequestedMs = -1;
    mThreadQuitRequestedMs = -1;
    mLiveUsed = pcan != nullptr;
    mLiveAtStop = {};
    mReplayFrames = quint64(replay.size());
    mSent = mSuppressed = mSendFailed = 0;
    mStarted = QDateTime::currentDateTimeUtc();
    mShared = shared;
    mThread = new QThread;
    mThread->setObjectName(QStringLiteral("AFM simulation"));
    mWorker = new AfmSimWorker(mShared);
    mWorker->moveToThread(mThread);
    connect(mThread, &QThread::finished, mWorker, &QObject::deleteLater);
    connect(mWorker, &AfmSimWorker::outputsReady, this, &AfmSimPanel::sendOutputs);
    // A report is taken only for the run it belongs to: a thread that was given up on (watch())
    // can still deliver one after a later run has started.
    const std::shared_ptr<AfmSimShared> run = mShared;
    connect(mWorker, &AfmSimWorker::faulted, this, [this, run](const QString &error) {
        if (run == mShared) faulted(error);
    });
    connect(mWorker, &AfmSimWorker::finished, this, [this, run](const AfmSimSummary &summary) {
        if (run == mShared) finished(summary);
    });
    const bool diagnostics = mode == Mode::SendSession;
    if (diagnostics)
        mDiagBridge = new AfmDiagBridge(mShared, session, pcanBusBase, session->getNumBuses(), responseWindowMs,
                                        [this] { return sessionWritable(); }, this, requestAttempts);
    mThread->start();
    const QString script = logic.script;
    const QStringList groups = logic.groups;
    AfmSimWorker *worker = mWorker;
    const bool transmit = mTransmit;
    QMetaObject::invokeMethod(worker, [worker, script, replay, live, transmit, diagnostics, groups] {
        worker->begin(script, replay, live, transmit, diagnostics, groups);
    }, Qt::QueuedConnection);
    // Issue #16: the PCAN session this run takes its input from (the capture it starts with, or the
    // send session it runs on) names this version in its folder name and session.json.
    shared->addLogicVersion(logic.version);
    if (sessionSink) sessionSink->addLogicVersion(logic.version);
    // savvycan-cap#2: the send session also names the groups this logic sends with (each change below).
    if (sessionSink && !mRunGroups.isEmpty()) sessionSink->addLogicGroups(mRunGroupsOn);
    mState = State::Running;
    emit busyChanged(true);
    refresh();
}

void AfmSimPanel::stopSending()
{
    requestStop(tr("stopped by the user"));
}

void AfmSimPanel::requestStop(const QString &reason)
{
    if (mState != State::Running) return;
    mState = State::Stopping;
    mStopReason = reason;
    mStopRequestedMs = AfmSimShared::nowMs();
    mShared->stopping = true; // from here on no input is taken and no output is sent
    endDiagnostics();         // nor any diagnostic request
    // No more input is taken from here on: these are the counters the record uses.
    if (mLiveUsed && mLiveSource) mLiveAtStop = mLiveSource->captureControlState();
    AfmSimWorker *worker = mWorker;
    QMetaObject::invokeMethod(worker, [worker] { worker->finish(); }, Qt::QueuedConnection);
    refresh();
}

QString AfmSimPanel::liveInputProblem() const
{
    if (!mLiveSource) return tr("the PCAN connection was removed");
    const auto s = mLiveSource->captureControlState();
    if (s.startRequest != mLiveStartRequest) return tr("another session took over the PCAN connection");
    if (s.startInFlight) return {}; // still opening
    if (!s.startSucceeded) return tr("PCAN live input did not start (see the capture status)");
    if (!s.active || !s.jsInput) return tr("the capture ended (stopped, released or failed; see the capture status)");
    return {};
}

std::shared_ptr<CANConnection::LiveInputSink> AfmSimPanel::startWithCapture(QString *refused, bool *cancelled)
{
    if (refused) refused->clear();
    if (cancelled) *cancelled = false;
    if (!withCaptureBox->isChecked()) return {}; // capture only, chosen beforehand
    if (mState != State::Idle) {
        if (refused) *refused = tr("Send Logic is running; stop it first");
        return {};
    }
    const AfmLogicPackage asked = logicForStart(cancelled);
    if (!asked.isValid()) return {}; // capture only, or No
    mStartingWithCapture = true;
    mPinnedLogic = asked;
    mCaptureSink.reset();
    startSending();
    mPinnedLogic = AfmLogicPackage();
    mStartingWithCapture = false;
    auto sink = std::move(mCaptureSink);
    mCaptureSink.reset();
    if (!sink) {
        if (refused) *refused = tr("the logic did not start (see the Send Logic panel)");
        if (mState != State::Idle) stopSending(); // started without a sink: never leave it running
    }
    return sink;
}

AfmLogicPackage AfmSimPanel::logicForStart(bool *cancelled)
{
    if (cancelled) *cancelled = false;
    if (!withCaptureBox->isChecked()) return {}; // capture only, chosen beforehand
    // Issue #4 7524658816 / 7524744899: without a verified logic in this process, or with a
    // newer one still downloading, the operator decides; No starts nothing. The answer is for
    // what was asked: the logic as it was then (a download may finish while the question is open).
    const AfmLogicPackage asked = mStore.hasLogic() ? mStore.current() : AfmLogicPackage();
    QString question;
    if (!asked.isValid())
        question = tr("No verified AFM logic in this session (%1).\n\nStart the capture without the logic (capture only)?")
                       .arg(mUpdating ? tr("the download is still running")
                            : mUpdateFailed ? tr("the last download failed") : tr("no logic downloaded yet"));
    else if (mUpdating)
        question = tr("The logic update is not finished.\n\nContinue the capture with the current verified version v%1?\n"
                      "(A version downloaded now is used from the next Start.)").arg(asked.version);
    if (!question.isEmpty() && !ask(question)) {
        if (cancelled) *cancelled = true;
        return {};
    }
    return asked;
}

bool AfmSimPanel::startOnSendSession(const AfmLogicPackage &logic, QString *refused)
{
    if (refused) refused->clear();
    if (mState != State::Idle || !logic.isValid()) {
        if (refused) *refused = mState != State::Idle ? tr("Send Logic is running") : tr("no verified AFM logic");
        return false;
    }
    mStartingWithSession = true;
    mPinnedLogic = logic;
    startSending();
    mPinnedLogic = AfmLogicPackage();
    mStartingWithSession = false;
    if (mState == State::Idle) {
        if (refused) *refused = statusLabel->text();
        return false;
    }
    return true;
}

bool AfmSimPanel::ask(const QString &question)
{
    if (answerForTest) return answerForTest(question);
    return QMessageBox::question(this, tr("AFM logic"), question, QMessageBox::Yes | QMessageBox::No, QMessageBox::No)
           == QMessageBox::Yes;
}

void AfmSimPanel::captureStartRequested(quint64 request)
{
    if (!mCaptureOwned || mState != State::Running) return;
    mLiveStartRequest = request;
    if (!request) { // the capture was refused: the JS has no input
        mFault = tr("the capture did not start");
        stopSending();
    }
}

void AfmSimPanel::framesReceived(CANConnection *connection, QVector<CommFrame> &frames)
{
    // Replay takes no live frame; the capture's frames come through its sink instead.
    if (mState != State::Running || !mLive || (mLiveUsed && connection == mLiveSource.data())) return;
    // The send session's frames come by the session (sessionFramesReceived), not the display path.
    if (mMode == Mode::SendSession && connection == mSessionConnection.data()) return;
    mShared->push(frames);
}

// SendSession mode: the frames the send session received (bus numbers already global).
void AfmSimPanel::sessionFramesReceived(CANConnection *connection, const QVector<CommFrame> &frames)
{
    if (mState != State::Running || mMode != Mode::SendSession || !connection || connection != mSessionConnection.data())
        return;
    mShared->push(frames);
}

// SendSession mode: send what the logic asked for, once, to the send session. Anything taken
// while the run may not send (stopping, or the session ended) is counted as not sent. Other
// runs never send: their outputs are counted on the simulation thread, never queued here.
void AfmSimPanel::sendOutputs()
{
    if (!mShared) return;
    const QVector<AfmSimOutput> outputs = mShared->takeOutputs();
    if (mMode == Mode::SendSession) {
        // Each output goes to the send session as a Frame Sender frame does; the session's own
        // rules decide whether it is queued, and its report has the driver result.
        for (const AfmSimOutput &output : outputs) {
            if (!sessionWritable()) {
                ++mSuppressed;
                continue;
            }
            CommFrame frame;
            frame.setFrameId(output.id);
            frame.setExtendedFrameFormat(output.extended);
            frame.setPayload(output.data);
            frame.setBus(mSessionBusBase);
            const auto ticket = CANConManager::getInstance()->submitFrame(frame);
            if (ticket.state == TransmitState::Queued) {
                ++mSent;
            } else {
                ++mSendFailed;
                mSessionRefusal = ticket.detail;
            }
        }
        // Then the call's isotp/uds requests, on the same session (after its sim.output frames).
        const QVector<AfmDiagCommand> commands = mShared->takeDiagCommands();
        if (mDiagBridge) {
            mDiagBridge->run(commands);
        } else {
            for (const AfmDiagCommand &command : commands) mShared->diagNotSent += command.isSend();
        }
        return;
    }
    mSuppressed += quint64(outputs.size());
}

void AfmSimPanel::endDiagnostics()
{
    if (!mDiagBridge) return;
    mDiagBridge->deleteLater(); // nothing more reaches the logic: the run is stopping
    mDiagBridge = nullptr;
}

bool AfmSimPanel::sessionWritable() const
{
    return mState == State::Running && mTransmit && CANConManager::getInstance()->getConnections() == mConnectionSet
        && mSessionConnection && mSessionSink && !mSessionSink->isClosed()
        && mSessionConnection->sendSession() == mSessionSink;
}

void AfmSimPanel::faulted(const QString &error)
{
    mFault = error;
    requestStop(tr("logic fault"));
}

void AfmSimPanel::finished(const AfmSimSummary &summary)
{
    if (mState != State::Stopping && mState != State::Running) return;
    closeRun(summary);
}

// The logic has ended, or is given up on (watch()): the stop record is written and the run
// goes on to settle(), which waits for the thread and the PCAN session.
void AfmSimPanel::closeRun(AfmSimSummary summary)
{
    if (summary.fault.isEmpty()) summary.fault = mFault;
    endDiagnostics();
    sendOutputs(); // during Stop, whatever remains queued is counted as not sent
    if (!mTransmit) mSuppressed = summary.outputs; // counted only, never handed to the GUI
    QString error;
    const QJsonObject record = stopRecord(summary, mStopReason);
    const bool recorded = appendRecord(record, &error);
    const auto output = record.value(QStringLiteral("output")).toObject();
    const auto sent = output.value(QStringLiteral("sent")).toInteger();
    const auto notSent = output.value(QStringLiteral("notSent")).toInteger() +
                         output.value(QStringLiteral("sendFailed")).toInteger() + qint64(summary.outputDropped);
    const QString result = mMode == Mode::SendSession ? tr("queued to the send session %1").arg(sent)
                                                      : tr("sent %1").arg(sent);
    mStopText = tr("Stopped (%1). Input %2: %3 frames processed. Outputs %4: %5, not sent %6.")
                    .arg(mStopReason, record.value(QStringLiteral("input")).toObject()
                                          .value(QStringLiteral("verdict")).toString())
                    .arg(summary.inputFrames)
                    .arg(summary.outputs).arg(result).arg(notSent);
    if (!summary.inputFilter.isEmpty() && summary.inputFilter != QLatin1String("ALL"))
        mStopText += tr("\nonFrameFilter %1: %2 frames filtered (received, not given to onFrame)")
                         .arg(summary.inputFilter).arg(summary.filtered);
    if (summary.errorFrames || summary.remoteFrames || summary.invalidFrames)
        mStopText += tr("\nNot given to the logic: %1 error/status, %2 remote request, %3 invalid frames")
                         .arg(summary.errorFrames).arg(summary.remoteFrames).arg(summary.invalidFrames);
    if (!summary.insufficient.isEmpty())
        mStopText += tr("\nINSUFFICIENT INPUT (logic): %1").arg(summary.insufficient.join(QStringLiteral("; ")));
    if (!mSessionRefusal.isEmpty())
        mStopText += tr("\nRefused by the send session: %1 (last: %2)").arg(mSendFailed).arg(mSessionRefusal);
    if (mShared->diagRequests || mShared->diagOverflow)
        mStopText += tr("\nDiagnostics (isotp/uds): %1 requests, %2 refused, %3 answered, %4 timed out, %5 resent")
                         .arg(mShared->diagRequests.load()).arg(mShared->diagRefused.load())
                         .arg(mShared->diagAnswered.load()).arg(mShared->diagTimeouts.load())
                         .arg(mShared->diagResent.load());
    if (!summary.fault.isEmpty()) mStopText += tr("\nFAULT: %1").arg(summary.fault);
    if (!recorded) mStopText += tr("\nWARNING: stop record not written: %1").arg(error);
    mState = State::Releasing; // the logic has ended; the thread follows
    mThreadQuitRequestedMs = AfmSimShared::nowMs();
    mThread->quit(); // settle() checks completion asynchronously
    settle();
}

// Ends the run once its thread has ended. Until then it stays busy: Start and capture stay refused.
void AfmSimPanel::settle()
{
    if (mThread) {
        if (!mThread->wait(0ul)) { // also covers cleanup after QThread::finished
            if (AfmSimShared::nowMs() - mThreadQuitRequestedMs >= mConfig.run.threadEndMs)
                mState = State::ThreadStuck;
            const QString wait = mState == State::ThreadStuck
                ? tr("\nThe simulation thread has not ended yet; Start stays disabled until it does")
                : tr("\nWaiting for the simulation thread to exit…");
            statusLabel->setText(mStopText + wait);
            return;
        }
        delete mThread; // the worker was deleted on its own thread as it finished
        mThread = nullptr;
        mWorker = nullptr;
    }
    // The capture a run took its input from is the main window's: it goes on, or ends with its own Stop.
    mState = State::Idle;
    statusLabel->setText(mStopText);
    emit busyChanged(false);
    refresh();
}

// False: the thread did not end in time. It is kept (never dropped while it may still run)
// and settle() checks it again.
bool AfmSimPanel::endThread(unsigned long timeoutMs)
{
    mThread->quit();
    if (!mThread->wait(timeoutMs)) {
        qWarning() << "AFM simulation thread did not end in" << timeoutMs << "ms";
        return false;
    }
    delete mThread; // the worker was deleted on its own thread as it finished
    mThread = nullptr;
    mWorker = nullptr;
    return true;
}

QJsonObject AfmSimPanel::stopRecord(const AfmSimSummary &summary, const QString &reason) const
{
    // PCAN counters are used only when they belong to this run's own session.
    const bool pcanCounters = mLiveUsed && mLiveAtStop.supported && mLiveAtStop.startRequest == mLiveStartRequest;
    QString verdict;
    if (summary.inputFrames == 0 && summary.filtered)
        verdict = QStringLiteral("INSUFFICIENT: no input frames passed the logic's onFrameFilter");
    else if (summary.inputFrames == 0) verdict = QStringLiteral("INSUFFICIENT: no input frames");
    else if (summary.inputDropped) verdict = QStringLiteral("INCOMPLETE: live frames dropped (simulation input queue full)");
    else if (summary.unprocessed) verdict = QStringLiteral("PARTIAL: stopped before all input was processed");
    else if (!mLive) verdict = QStringLiteral("LOADED FRAMES PROCESSED (the source log's completeness is not verified)");
    else if (mLiveUsed && !pcanCounters) verdict = QStringLiteral("UNKNOWN: PCAN live-input counters unavailable");
    else if (mLiveUsed && !mLiveAtStop.startSucceeded) verdict = QStringLiteral("UNKNOWN: PCAN live input did not start");
    else if (mLiveUsed && mLiveAtStop.failed)
        verdict = QStringLiteral("UNKNOWN: PCAN reported errors during live input (see pcan.health)");
    else if (summary.errorFrames) verdict = QStringLiteral("UNKNOWN: CAN error/status frames received during the run");
    else if (mLiveUsed) verdict = QStringLiteral("UNKNOWN: PCAN live input; no loss counted, completeness not proven");
    else verdict = QStringLiteral("UNKNOWN: live input has no loss counter");
    QJsonObject input{{QStringLiteral("source"), mLive ? QStringLiteral("live") : QStringLiteral("replay")},
                            {QStringLiteral("loadedFrames"), qint64(mReplayFrames)},
                            {QStringLiteral("liveFrames"), qint64(summary.liveFrames)},
                            {QStringLiteral("processed"), qint64(summary.inputFrames)},
                            // onFrameFilter: what reached onFrame; filtered frames were received,
                            // recorded and kept the logic clock, they are not lost (not dropped)
                            {QStringLiteral("onFrameFilter"), summary.inputFilter},
                            {QStringLiteral("filtered"), qint64(summary.filtered)},
                            {QStringLiteral("dropped"), qint64(summary.inputDropped)},
                            {QStringLiteral("unprocessed"), qint64(summary.unprocessed)},
                            {QStringLiteral("errorFrames"), qint64(summary.errorFrames)},
                            {QStringLiteral("remoteFrames"), qint64(summary.remoteFrames)},
                            {QStringLiteral("invalidFrames"), qint64(summary.invalidFrames)},
                            {QStringLiteral("maxBacklog"), qint64(summary.maxBacklog)},
                            {QStringLiteral("maxLatencyMs"), double(summary.maxLatencyUs) / 1000.0},
                            {QStringLiteral("verdict"), verdict}};
    if (mLive) {
        // counts[i]: frames given to onFrame within bounds[i] ms of arriving (and over the
        // bound before); the last count is over the last bound.
        QJsonArray bounds, counts;
        for (const int bound : AfmSimShared::LatencyBoundsMs) bounds.append(bound);
        for (const quint64 count : summary.latency) counts.append(qint64(count));
        input.insert(QStringLiteral("latencyMs"), QJsonObject{{QStringLiteral("bounds"), bounds}, {QStringLiteral("counts"), counts}});
    }
    // produced = sent + sendFailed + notSent + queueDropped; overflow calls were refused.
    QJsonObject output{{QStringLiteral("produced"), qint64(summary.outputs)},
                             {QStringLiteral("overflow"), qint64(summary.outputOverflow)},
                             {QStringLiteral("queueDropped"), qint64(summary.outputDropped)},
                             {QStringLiteral("sent"), qint64(mSent)},
                             {QStringLiteral("notSent"), qint64(mSuppressed)},
                             {QStringLiteral("sendFailed"), qint64(mSendFailed)}};
    if (mMode == Mode::SendSession) {
        output.insert(QStringLiteral("sentMeaning"),
                      QStringLiteral("queued to the send session; its driver results are in its send-session.jsonl"));
        output.insert(QStringLiteral("sendFailedMeaning"), QStringLiteral("refused by the send session"));
        output.insert(QStringLiteral("lastRefusal"), mSessionRefusal);
        if (mSessionSink) output.insert(QStringLiteral("sendSessionMode"), PcanSendSink::modeName(mSessionSink->mode()));
    }
    QJsonObject record{{QStringLiteral("event"), QStringLiteral("stop")},
                       {QStringLiteral("logicVersion"), mRunLogicVersion},
                       {QStringLiteral("logicSha256"), mRunLogicSha256},
                       {QStringLiteral("mode"), modeName(mMode)},
                       {QStringLiteral("reason"), reason},
                       {QStringLiteral("durationMs"), mStarted.msecsTo(QDateTime::currentDateTimeUtc())},
                       {QStringLiteral("stopMs"), mStopRequestedMs < 0 ? qint64(-1) : AfmSimShared::nowMs() - mStopRequestedMs},
                       {QStringLiteral("input"), input},
                       {QStringLiteral("output"), output},
                       {QStringLiteral("ticks"), qint64(summary.ticks)},
                       // the onTick period at the end: the setting, or the logic's sim.setTickMs() (7537201658)
                       {QStringLiteral("tickUs"), mShared ? (mShared->tickUsInUse ? mShared->tickUsInUse.load() : mShared->tickUs()) : qint64(-1)},
                       {QStringLiteral("tickGaps"), qint64(summary.tickGaps)},
                       {QStringLiteral("insufficient"), toArray(summary.insufficient)},
                       {QStringLiteral("notes"), toArray(summary.notes)},
                       {QStringLiteral("fault"), summary.fault}};
    if (mShared && (mShared->diagRequests || mShared->diagOverflow))
        record.insert(QStringLiteral("diag"), QJsonObject{
            {QStringLiteral("requests"), qint64(mShared->diagRequests.load())},
            {QStringLiteral("refused"), qint64(mShared->diagRefused.load())},
            {QStringLiteral("answered"), qint64(mShared->diagAnswered.load())},
            {QStringLiteral("timeouts"), qint64(mShared->diagTimeouts.load())},
            {QStringLiteral("resent"), qint64(mShared->diagResent.load())}, // issue #17
            {QStringLiteral("eventsDropped"), qint64(mShared->diagEventsDropped.load())},
            {QStringLiteral("overflow"), qint64(mShared->diagOverflow.load())},
            {QStringLiteral("notSent"), qint64(mShared->diagNotSent.load())}});
    if (mLiveUsed) {
        QJsonObject pcan{{QStringLiteral("startRequest"), qint64(mLiveStartRequest)},
                         {QStringLiteral("countersAvailable"), pcanCounters}};
        if (pcanCounters) {
            pcan.insert(QStringLiteral("started"), mLiveAtStop.startSucceeded);
            pcan.insert(QStringLiteral("sessionDirectory"), mLiveAtStop.directory);
            // Display only: the simulation's input does not pass through the display queue.
            pcan.insert(QStringLiteral("displayDropped"), qint64(mLiveAtStop.displayDropped));
            pcan.insert(QStringLiteral("failed"), mLiveAtStop.failed);
            pcan.insert(QStringLiteral("health"), mLiveAtStop.health);
        }
        record.insert(QStringLiteral("pcan"), pcan);
    }
    // Issue #23: the groups on at the end and each change during the run (ms on the run clock).
    if (!mRunGroups.isEmpty()) {
        record.insert(QStringLiteral("groups"), QJsonObject{{QStringLiteral("on"), QJsonArray::fromStringList(mRunGroupsOn)},
                                                            {QStringLiteral("changes"), mGroupChanges}});
    }
    return record;
}

bool AfmSimPanel::appendRecord(QJsonObject record, QString *error) const
{
    record.insert(QStringLiteral("time"), QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs));
    // A run's start and stop records name the logic that ran (see mRunLogicVersion).
    if (!record.contains(QStringLiteral("logicVersion"))) {
        record.insert(QStringLiteral("logicVersion"), mStore.current().version);
        record.insert(QStringLiteral("logicSha256"), mStore.current().sha256);
    }
    QFile file(recordPath());
    if (!QDir().mkpath(mConfig.dataDirectory) || !file.open(QIODevice::WriteOnly | QIODevice::Append)) {
        *error = file.errorString();
        return false;
    }
    const QByteArray line = QJsonDocument(record).toJson(QJsonDocument::Compact) + '\n';
    if (file.write(line) != line.size() || !file.flush()) {
        *error = file.errorString();
        return false;
    }
    return true;
}

void AfmSimPanel::watch()
{
    if (mState == State::Running || mState == State::Stopping) mShared->interruptIfOverdue(mConfig.run.callLimitMs);
    // The interrupt ends JavaScript. It does not reach inside one long built-in operation, and
    // nothing reaches a thread blocked elsewhere. Stop is normally answered within the call in
    // flight plus onStop, each held to the call limit; past that and the usual allowance for
    // the thread, the run is not left "Running" or "Stopping" for ever: a call that has not
    // returned stops the run as a fault, and a Stop that is not answered closes the run with
    // the counts as they stand. The thread is kept and watched (ThreadStuck), and whatever it
    // reports later is ignored. `ended` set: the answer is already queued for this thread.
    const qint64 allowanceMs = 2 * qint64(qMax(0, mConfig.run.callLimitMs)) + qMax(0, mConfig.run.threadEndMs);
    // Call limit 0 (issue #4 7535146172): a call is never cut short, so its length is not a fault;
    // after Stop only the time since Stop counts (below).
    const bool callHung = mConfig.run.callLimitMs > 0 && (mState == State::Running || mState == State::Stopping)
                          && mShared->callRunningMs() > allowanceMs;
    if (mState == State::Running && callHung) {
        mFault = tr("a logic call did not return after it was interrupted");
        requestStop(tr("logic fault"));
    }
    if (mState == State::Stopping && !mShared->ended
        && (callHung || AfmSimShared::nowMs() - mStopRequestedMs > allowanceMs)) {
        mShared->interrupt(); // given up on: whatever the logic would still run ends at once
        AfmSimSummary summary = mShared->snapshot();
        // What the thread took and has not delivered is known only to the thread: every frame
        // accepted for the run and not counted as delivered is taken as not processed. Replay:
        // an upper bound (a logged Tx frame is skipped without a count), never less.
        const quint64 accepted = mLive ? summary.liveFrames - summary.inputDropped : mReplayFrames;
        const quint64 seen = summary.inputFrames + summary.filtered + summary.errorFrames + summary.remoteFrames + summary.invalidFrames;
        summary.unprocessed = accepted > seen ? accepted - seen : 0;
        if (summary.fault.isEmpty()) summary.fault = mFault.isEmpty() ? tr("the logic did not end after Stop") : mFault;
        closeRun(summary);
    }
    if (mState == State::Running) {
        const QList<CANConnection *> connections = CANConManager::getInstance()->getConnections();
        QString why;
        if (connections != mConnectionSet) why = tr("the connections changed");
        else if (mLiveUsed) why = liveInputProblem();
        else if (mMode == Mode::SendSession && (!mSessionConnection || !mSessionSink || mSessionSink->isClosed()
                                                || mSessionConnection->sendSession() != mSessionSink))
            why = tr("the send session ended (Stop, fault or UNKNOWN)");
        if (why.isEmpty())
            why = startBlocker(connections, mMode == Mode::SendSession ? mSessionConnection.data() : mLiveSource.data());
        if (!why.isEmpty()) requestStop(why);
    }
    if (mState == State::Releasing || mState == State::ThreadStuck) settle();
    refresh();
}

void AfmSimPanel::refresh()
{
    const bool idle = mState == State::Idle;
    withCaptureBox->setEnabled(idle && !mUpdating);
    // Idle: a running send session's (the main window starts the run on it), else the development
    // Start's, a replay (issue #4 7537201658).
    CANConnection *session = idle ? runningSendSession(CANConManager::getInstance()->getConnections()) : nullptr;
    const Mode mode = idle ? (session ? Mode::SendSession : Mode::BenchOffline) : mMode;
    const std::shared_ptr<PcanSendSink> sink = idle ? (session ? session->sendSession() : nullptr) : mSessionSink;
    // The run controls are for development. Issue #4 7533294804: a run on a send session is started
    // and stopped by the main window's Start/Stop Capture with the session; its mode is shown.
    modeLabel->setVisible(mConfig.developerControls || mode == Mode::SendSession);
    for (QWidget *widget : std::initializer_list<QWidget *>{startButton, stopButton})
        widget->setVisible(mConfig.developerControls);
    QString text;
    switch (mode) {
    case Mode::SendSession:
        text = tr("SEND SESSION (%1): the logic's input is the frames the running PCAN send session receives, and "
                  "its outputs go to that session, whose rules decide what is sent")
                   .arg(sink ? PcanSendSink::modeName(sink->mode()) : QStringLiteral("ended"));
        break;
    case Mode::Shadow:
        text = tr("WITH TRACE CAPTURE: the logic's input is the frames the capture receives; nothing is transmitted");
        break;
    default:
        text = tr("REPLAY: Start runs the logic on the loaded frames; outputs are counted, not sent");
        break;
    }
    modeLabel->setText(text);
    versionLabel->setText(tr("Logic: %1").arg(mStore.describe()));
    updateButton->setEnabled(true); // 7524658816: Update during a download starts it again
    startButton->setEnabled(idle && !mUpdating && mStore.hasLogic());
    stopButton->setEnabled(mState == State::Running);
    if (mState == State::Running) {
        const AfmSimSummary now = mShared->snapshot();
        QString pcan;
        if (mLiveUsed && mLiveSource) {
            const auto s = mLiveSource->captureControlState();
            pcan = s.startInFlight ? tr("\nPCAN live input: opening") : s.active ? tr("\nPCAN live input: active")
                                                                               : tr("\nPCAN live input: not active");
        }
        const QString input = mLive ? tr("live: %1 received, %2 dropped, %3 waiting").arg(now.liveFrames).arg(now.inputDropped).arg(now.unprocessed)
                                    : tr("replay of %1 loaded frames").arg(mReplayFrames);
        const QString progress = mMode == Mode::SendSession ? tr("queued to the send session %1").arg(mSent)
                                                            : tr("sent %1").arg(mSent);
        if (mMode == Mode::SendSession && !mSessionRefusal.isEmpty())
            pcan += tr("\nRefused by the send session: %1 (last: %2)").arg(mSendFailed).arg(mSessionRefusal);
        const QString processed = now.filtered ? tr("%1 frames processed, %2 filtered").arg(now.inputFrames).arg(now.filtered)
                                               : tr("%1 frames processed").arg(now.inputFrames);
        statusLabel->setText(tr("RUNNING (%1): %2; %3 outputs, %4, not sent %5")
                                 .arg(input, processed).arg(now.outputs).arg(progress)
                                 .arg(mTransmit ? mSuppressed + mSendFailed + now.outputDropped : now.outputs) + pcan
                             + (mUpdateNote.isEmpty() ? QString() : QStringLiteral("\n") + mUpdateNote)); // 7523944624: the update's result stays visible
    } else if (mState == State::Stopping) {
        statusLabel->setText(tr("Stopping (%1); waiting for the logic to end…").arg(mStopReason));
    }
    if (!mConfig.developerControls) // savvycan-cap#7: one line shows; the whole text on hover
        for (QLabel *label : {modeLabel, statusLabel}) {
            const QString tip = label->text().isEmpty() ? QString()
                : QStringLiteral("<div style=\"white-space:pre-wrap\">%1</div>").arg(label->text().toHtmlEscaped());
            if (label->toolTip() != tip) label->setToolTip(tip);
        }
    refreshGroups();
}

QStringList AfmSimPanel::groupsOn(const QStringList &declared) const
{
    QStringList on;
    for (const QString &group : declared)
        if (!mGroupsOff.contains(group)) on.append(group);
    return on;
}

void AfmSimPanel::refreshGroups()
{
    // A run keeps the groups of the logic it loaded; an update during it applies to the next run.
    const bool run = mState != State::Idle;
    const QStringList groups = run ? mRunGroups : mStore.current().groups;
    const QStringList on = run ? mRunGroupsOn : groupsOn(groups);
    QMenu *menu = groupsButton->menu();
    if (groups != mMenuGroups) {
        mMenuGroups = groups;
        mStaged = false; // another list: the checks start again from the groups on
        menu->clear();
        for (const QString &group : groups) {
            QAction *action = menu->addAction(QString(group).replace(QLatin1Char('&'), QLatin1String("&&")));
            action->setData(group);
            action->setCheckable(true);
            connect(action, &QAction::toggled, this, [this, group](bool checked) { stageGroup(group, checked); });
        }
        if (!groups.isEmpty()) {
            menu->addSeparator();
            menu->addAction(mGroupsApplyAction);
        }
    }
    const QStringList shown = mStaged ? mStagedOn : on;
    for (QAction *action : menu->actions()) {
        if (!action->isCheckable()) continue;
        const QSignalBlocker block(action);
        action->setChecked(shown.contains(action->data().toString()));
    }
    // savvycan-cap#4 7836276567: Apply only when the checks differ from the groups on.
    groupsApplyButton->setEnabled(mStaged && QSet<QString>(shown.begin(), shown.end()) != QSet<QString>(on.begin(), on.end()));
    groupsButton->setEnabled(!groups.isEmpty());
    groupsButton->setText(groups.isEmpty() ? tr("No groups in this logic")
                                           : tr("Groups (%1 of %2 on)").arg(on.size()).arg(groups.size()));
    groupsButton->setToolTip(groups.isEmpty() ? tr("The logic declares no send groups (sendGroups): it runs as a whole")
                                              : tr("The logic's send groups: check them, then Apply turns them on and off "
                                                   "all at once, also while it runs; Cancel keeps them as they are. "
                                                   "The choice is remembered"));
}

void AfmSimPanel::stageGroup(const QString &group, bool on)
{
    if (!mStaged) {
        mStagedOn = mState != State::Idle ? mRunGroupsOn : groupsOn(mMenuGroups);
        mStaged = true;
    }
    mStagedOn.removeAll(group);
    if (on) mStagedOn.append(group);
    refreshGroups();
}

void AfmSimPanel::applyGroups()
{
    if (mStaged) {
        mStaged = false;
        for (const QString &group : mMenuGroups) {
            mGroupsOff.removeAll(group);
            if (!mStagedOn.contains(group)) mGroupsOff.append(group);
        }
        QSettings().setValue(QLatin1String(GroupsOffSetting), mGroupsOff);
        // The running logic sees the whole choice from its next call; the stop record keeps one change.
        if (mState != State::Idle && mShared) {
            const QStringList on = groupsOn(mRunGroups);
            if (on != mRunGroupsOn) {
                mRunGroupsOn = on;
                groupsChanged();
            }
        }
    }
    groupsButton->menu()->hide();
    refreshGroups();
}

void AfmSimPanel::cancelGroups()
{
    mStaged = false;
    groupsButton->menu()->hide();
    refreshGroups();
}

void AfmSimPanel::groupsChanged()
{
    mShared->setActiveGroups(mRunGroupsOn);
    mGroupChanges.append(QJsonObject{{QStringLiteral("ms"), mShared->runUs() / 1000},
                                     {QStringLiteral("on"), QJsonArray::fromStringList(mRunGroupsOn)}});
    if (mSessionSink) mSessionSink->addLogicGroups(mRunGroupsOn);
}
