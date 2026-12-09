#include "afm/afmsimpanel.h"
#include "afm/afmdiagbridge.h"
#include "bus_protocols/diagnosticsettings.h"

#include "connections/canconmanager.h"
#include "connections/pcansendsink.h"
#include "github/githubclient.h"
#include "github/githubsettings.h"
#include "r2client.h"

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
#include <QComboBox>
#include <QCheckBox>
#include <QJsonDocument>
#include <QLabel>
#include <QPointer>
#include <QPushButton>
#include <QSettings>
#include <QStandardPaths>
#include <QThread>
#include <QVBoxLayout>

namespace {
constexpr char TrustSetting[] = "AFM/TrustedSigningKey";

bool validSigningKey(const QString &keyId, const QString &publicKey)
{
    // Use the same Key ID syntax as the signing tool. Check the full hex string
    // before decoding: QByteArray::fromHex silently ignores invalid characters.
    static const QRegularExpression idFormat(QRegularExpression::anchoredPattern(QStringLiteral("[A-Za-z0-9._-]{1,64}")));
    static const QRegularExpression keyFormat(QRegularExpression::anchoredPattern(QStringLiteral("[0-9A-Fa-f]{64}")));
    return idFormat.match(keyId).hasMatch() && keyFormat.match(publicKey).hasMatch();
}

bool isVirtualBench(CANConnection *connection)
{
    return connection->getType() == CANCon::SERIALBUS
           && connection->getDriver() == QLatin1String("virtualcan")
           && !connection->captureControlState().supported;
}

bool hasCaptureBackend(const QList<CANConnection *> &connections)
{
    for (CANConnection *connection : connections)
        if (connection->captureControlState().supported) return true;
    return false;
}

bool canArmActiveBench(const QList<CANConnection*>& connections, bool live)
{
    return live && connections.size() == 1 && connections.first()->captureControlState().supported
           && connections.first()->supportsActiveLiveInput();
}

QString modeName(AfmSimPanel::Mode mode)
{
    switch (mode) {
    case AfmSimPanel::Mode::Shadow: return QStringLiteral("shadow");
    case AfmSimPanel::Mode::BenchVirtual: return QStringLiteral("bench-virtualcan");
    case AfmSimPanel::Mode::BenchPcanActive: return QStringLiteral("bench-pcan-active");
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

AfmSimPanel::Mode AfmSimPanel::modeFor(const QList<CANConnection *> &connections)
{
    if (connections.isEmpty()) return Mode::BenchOffline;
    for (CANConnection *connection : connections)
        if (!isVirtualBench(connection)) return Mode::Shadow;
    return Mode::BenchVirtual;
}

QString AfmSimPanel::startBlocker(const QList<CANConnection *> &connections, const CANConnection *owned)
{
    int backends = 0;
    for (CANConnection *connection : connections) {
        const auto state = connection->captureControlState();
        if (state.supported) {
            // The run owns the live-input session of exactly one capture backend.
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
    inputBox = new QComboBox(this);
    inputBox->addItem(tr("Input: live (frames received during the run)")); // Input::Live
    inputBox->addItem(tr("Input: replay the loaded frames"));             // Input::Replay
    activeBenchBox = new QCheckBox(tr("Enable PCAN transmission for this run on an isolated, non-vehicle bench"), this);
    // Issue #4 7521941631: default work view is capture + JS when a logic is installed. The JS
    // is passive (listen-only capture, nothing sent); unchecked, the capture runs alone.
    withCaptureBox = new QCheckBox(tr("Run the logic (passive, nothing sent) with Trace Capture"), this);
    withCaptureBox->setChecked(true);
    updateButton = new QPushButton(tr("Update AFM Logic"), this);
    startButton = new QPushButton(tr("Start Sending"), this);
    stopButton = new QPushButton(tr("Stop Sending"), this);
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(4, 4, 4, 4);
    for (QWidget *widget : std::initializer_list<QWidget *>{versionLabel, modeLabel, inputBox, activeBenchBox, withCaptureBox, updateButton,
                                                            startButton, stopButton, statusLabel})
        layout->addWidget(widget);
    // Issue #4 7522801141: the daily view runs the logic with Trace Capture only; the separate
    // run controls stay for development and bench tests (AFM/DeveloperControls). Hidden is not
    // removed: every protection behind them is unchanged.
    for (QWidget *widget : std::initializer_list<QWidget *>{modeLabel, inputBox, activeBenchBox, withCaptureBox,
                                                            startButton, stopButton})
        widget->setVisible(mConfig.developerControls);

    if (mConfig.developerControls) {
        auto *trustButton = new QPushButton(tr("AFM Signing Key…"), this);
        layout->insertWidget(layout->count() - 1, trustButton);
        connect(trustButton, &QPushButton::clicked, this, &AfmSimPanel::editSigningKey);
    }

    connect(updateButton, &QPushButton::clicked, this, &AfmSimPanel::updateLogic);
    connect(startButton, &QPushButton::clicked, this, &AfmSimPanel::startSending);
    connect(stopButton, &QPushButton::clicked, this, &AfmSimPanel::stopSending);
    connect(inputBox, &QComboBox::currentIndexChanged, this, &AfmSimPanel::refresh);
    connect(activeBenchBox, &QCheckBox::toggled, this, [this](bool checked) {
        const auto& connections = CANConManager::getInstance()->getConnections();
        const bool live = inputBox->currentIndex() == int(Input::Live);
        mArmedPcan = checked && canArmActiveBench(connections, live) ? connections.first() : nullptr;
        refresh();
    });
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
    // The live-input session is released by the connection's own shutdown, not here.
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
    statusLabel->setText(mUpdateNote);
    refresh();
    QPointer<AfmSimPanel> self(this);
    mConfig.fetch([self, request](const QByteArray &data, const QString &error) {
        if (self && request == self->mUpdateRequest) self->finishUpdate(data, error);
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
    const bool live = mStartingWithCapture || mStartingWithSession || inputBox->currentIndex() == int(Input::Live);
    // Issue #4 7533294804: a run started with a send session is that session's (SendSession
    // mode); the development-only active bench option is not used for it.
    const bool active = !mStartingWithSession && activeBenchBox->isChecked();
    // Active vehicle diagnostics by the logic: a live run on the running PCAN send session.
    CANConnection *session = live && !active && !mStartingWithCapture ? runningSendSession(connections) : nullptr;
    const std::shared_ptr<PcanSendSink> sessionSink = session ? session->sendSession() : nullptr;
    if (!sessionSink) session = nullptr;
    // With a capture the operator has already chosen to go on with the current version (7524744899).
    QString why = mUpdating && !mStartingWithCapture && !mStartingWithSession ? tr("an update is in progress")
                : !mStore.hasLogic() && !mPinnedLogic.isValid() ? tr("no verified AFM logic is installed")
                : mLiveReleasePending ? tr("the previous run's PCAN live input is still being released")
                                      : startBlocker(connections, session);
    // Started with a send session, it runs on that session or not at all (never a session of its own).
    if (why.isEmpty() && mStartingWithSession && !session) why = tr("the send session is not running");
    // With a capture the JS is passive only: A/B/A2 baselines never get an active sink.
    if (why.isEmpty() && mStartingWithCapture && active)
        why = tr("the active bench option is checked; a run with Trace Capture is passive only");
    if (why.isEmpty() && active &&
        (!canArmActiveBench(connections, live) || connections.first() != mArmedPcan.data()))
        why = tr("active bench requires live input and exactly one write-capable PCAN connection");
    if (why.isEmpty() && live && connections.isEmpty())
        why = tr("live input needs a connection (to run on the loaded frames, choose replay)");
    if (!why.isEmpty()) {
        statusLabel->setText(tr("Not started: %1").arg(why));
        return;
    }
    const Mode mode = active ? Mode::BenchPcanActive : session ? Mode::SendSession : modeFor(connections);
    // Replay takes the loaded frames as they are now; live takes none of them.
    const QVector<CommFrame> replay = !live && mConfig.offlineFrames ? mConfig.offlineFrames() : QVector<CommFrame>();
    // Issue #4 7526447639: the run settings and the ISO-TP response window saved in the PCAN Send
    // and Diagnostics Session window apply from this Start; the start record names them.
    if (mConfig.loadRun) {
        mConfig.run = mConfig.loadRun();
        mConfig.pcanWriteTimeoutMs = mConfig.run.benchWriteTimeoutMs; // issue #4 7535146172 part 2
    }
    const int responseWindowMs = DiagnosticSettings::load().isotpResponseWindowMs;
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
    if (!live) pcan = nullptr; // a replay never opens a session; capture stays excluded while it runs
    if (session) pcan = nullptr; // the send session is running already: this run opens nothing
    emit liveStarting(true); // before the PCAN session opens: background file work and uploads stop now
    QString error;
    if (active) {
        // Persist the per-run choice before the adapter can leave listen-only mode.
        activeBenchBox->setChecked(false);
        const QJsonObject authorization{{QStringLiteral("event"), QStringLiteral("arm-isolated-bench")},
                                        {QStringLiteral("mode"), modeName(mode)},
                                        {QStringLiteral("port"), pcan->getPort()}};
        if (!appendRecord(authorization, &error)) {
            statusLabel->setText(tr("Not started: the isolated bench selection could not be recorded (%1)").arg(error));
            emit liveStarting(false);
            return;
        }
    }
    quint64 liveRequest = 0;
    if (pcan) {
        shared->setBusOffset(pcanBusBase);
        // The device thread hands this session's input to shared, ahead of the display queue.
        // With a capture, the main window starts the session (Trace ON) with this sink.
        if (mStartingWithCapture) mCaptureSink = shared;
        const bool accepted = mStartingWithCapture || (active ? pcan->startActiveLiveInput(shared) : pcan->startLiveInput(shared));
        if (!accepted) {
            statusLabel->setText(tr("Not started: the PCAN live-input session was refused (see the capture status)"));
            emit liveStarting(false);
            return;
        }
        if (!mStartingWithCapture) liveRequest = pcan->captureControlState().startRequest;
    }
    const QString pcanMode = mStartingWithCapture ? QStringLiteral("listen-only capture session (Trace ON, started by Trace Capture), JS input")
                           : active ? QStringLiteral("active isolated bench session, Trace OFF")
                           : session ? QStringLiteral("the running PCAN send session (%1): its received frames in, outputs to it")
                                           .arg(sessionSink->sessionMode())
                                   : pcan ? QStringLiteral("listen-only session, Trace OFF, nothing recorded")
                                          : QStringLiteral("n/a");
    // Issue #4 7524744899: a run started after the capture question runs the version the
    // question named, even if a download installed a newer one while it was open.
    const AfmLogicPackage logic = mPinnedLogic.isValid() ? mPinnedLogic : mStore.current();
    mRunLogicVersion = logic.version;
    mRunLogicSha256 = logic.sha256;
    QJsonObject record{{QStringLiteral("event"), QStringLiteral("start")},
                       {QStringLiteral("logicVersion"), mRunLogicVersion},
                       {QStringLiteral("logicSha256"), mRunLogicSha256},
                       {QStringLiteral("mode"), modeName(mode)},
                       {QStringLiteral("input"), live ? QStringLiteral("live") : QStringLiteral("replay")},
                       {QStringLiteral("loadedFrames"), replay.size()},
                       {QStringLiteral("pcanLiveInput"), pcanMode},
                       {QStringLiteral("lastCaptureDirectory"), captureDirectory}};
    if (pcan) record.insert(QStringLiteral("pcanStartRequest"), qint64(liveRequest));
    QJsonObject runSettings{{QStringLiteral("callLimitMs"), mConfig.run.callLimitMs},
                            {QStringLiteral("threadEndMs"), mConfig.run.threadEndMs},
                            {QStringLiteral("inputQueue"), mConfig.run.inputQueue},
                            {QStringLiteral("outputQueue"), mConfig.run.outputQueue},
                            {QStringLiteral("tickUs"), mConfig.run.tickUs}}; // the onTick period (#4 7536403933)
    if (session) {
        record.insert(QStringLiteral("sendSessionMode"), PcanSendSink::modeName(sessionSink->mode()));
        record.insert(QStringLiteral("pcanPort"), session->getPort());
        runSettings.insert(QStringLiteral("isotpResponseWindowMs"), responseWindowMs);
    }
    record.insert(QStringLiteral("settings"), runSettings);
    mLiveSource = pcan;
    mLiveStartRequest = liveRequest;
    mCaptureOwned = mStartingWithCapture && pcan;
    mLiveReleasePending = pcan != nullptr && !mCaptureOwned; // the capture is the main window's to stop
    if (!appendRecord(record, &error)) {
        shared->stopping = true;
        releaseLiveInput(); // retried by watch() while its Start is still in flight
        statusLabel->setText(tr("Not started: the simulation record cannot be written (%1)").arg(error));
        emit liveStarting(false);
        return;
    }

    mMode = mode;
    mLive = live;
    mTransmit = active || mode == Mode::BenchVirtual || mode == Mode::SendSession;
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
    mActiveWriteTimedOut = false;
    mStopAwaitingActiveOutput.reset();
    mLiveUsed = pcan != nullptr;
    mLiveRetryMs = -1;
    mLiveAtStop = {};
    mReplayFrames = quint64(replay.size());
    mSent = mSuppressed = mSendFailed = 0;
    mStarted = QDateTime::currentDateTimeUtc();
    mShared = shared;
    mThread = new QThread;
    mThread->setObjectName(QStringLiteral("AFM simulation"));
    mWorker = new AfmSimWorker(mShared, active);
    mWorker->moveToThread(mThread);
    connect(mThread, &QThread::finished, mWorker, &QObject::deleteLater);
    if (active) {
        // The PCAN object is the receiver, so Qt drops stale calls when it is destroyed.
        connect(mWorker, &AfmSimWorker::outputsReady, pcan, [pcan, liveRequest] {
            pcan->flushActiveOutput(liveRequest);
        }, Qt::QueuedConnection);
    } else {
        connect(mWorker, &AfmSimWorker::outputsReady, this, &AfmSimPanel::sendOutputs);
    }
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
                                        [this] { return sessionWritable(); }, this);
    mThread->start();
    const QString script = logic.script;
    AfmSimWorker *worker = mWorker;
    const bool transmit = mTransmit;
    QMetaObject::invokeMethod(worker, [worker, script, replay, live, transmit, diagnostics] {
        worker->begin(script, replay, live, transmit, diagnostics);
    }, Qt::QueuedConnection);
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
    releaseLiveInput();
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
    if (mCaptureOwned) {
        if (!s.active || !s.jsInput) return tr("the capture ended (stopped, released or failed; see the capture status)");
        return {};
    }
    if (!s.active || !s.liveInput) return tr("PCAN live input ended (released or failed; see the capture status)");
    if (mMode == Mode::BenchPcanActive && s.failed) return tr("active PCAN reported a bus or driver error");
    return {};
}

// Ends this run's live-input session once the run no longer takes input. The backend accepts
// Stop only between its own operations, so an unaccepted request is repeated by watch().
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

void AfmSimPanel::releaseLiveInput()
{
    if (!mLiveReleasePending || mState == State::Running) return;
    if (!mLiveSource) { mLiveReleasePending = false; return; }
    const auto s = mLiveSource->captureControlState();
    if (s.startRequest != mLiveStartRequest || s.retirementReady) { mLiveReleasePending = false; return; }
    if (s.startInFlight || s.stopInFlight) return;
    if (s.active || s.stopPending || s.releaseUnknown) {
        if (mLiveSource->requestCaptureStop()) mLiveReleasePending = false;
        return;
    }
    mLiveReleasePending = false; // it already ended and released itself
}

// Whether this run's PCAN session is over and its device confirmed released.
AfmSimPanel::Release AfmSimPanel::liveRelease() const
{
    // The capture outlives the JS run and is released by its own Stop in the main window.
    if (mCaptureOwned) return Release::Confirmed;
    if (!mLiveSource) return Release::Removed;
    const auto s = mLiveSource->captureControlState();
    // A later Start is accepted only after a confirmed release of the session before it.
    if (s.startRequest != mLiveStartRequest) return Release::Superseded;
    if (mLiveReleasePending || s.startInFlight || s.stopInFlight || s.active) return Release::Pending;
    // A failed release leaves stopPending set. Let the Unknown branch retry Stop.
    if (s.stopPending && !s.releaseUnknown) return Release::Pending;
    if (s.releaseUnknown || !s.deviceReleased || s.retirementInFlight
        || (s.traceClosure != CANConnection::TraceClosure::NotStarted
            && s.traceClosure != CANConnection::TraceClosure::ConfirmedOff))
        return Release::Unknown;
    return Release::Confirmed;
}

void AfmSimPanel::framesReceived(CANConnection *connection, QVector<CommFrame> &frames)
{
    // Replay takes no live frame; the PCAN session's frames come through its sink instead.
    if (mState != State::Running || !mLive || mMode == Mode::BenchPcanActive ||
        (mLiveUsed && connection == mLiveSource.data())) return;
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

// Bench virtualcan: send what the logic asked for, once, to bus 0. Anything taken while the
// run may not send (stopping, or the connections changed) is counted as not sent.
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
    if (outputs.isEmpty()) return;
    const QList<CANConnection *> connections = CANConManager::getInstance()->getConnections();
    if (mState != State::Running || !mTransmit || connections != mConnectionSet
        || modeFor(connections) != Mode::BenchVirtual) {
        mSuppressed += quint64(outputs.size());
        return;
    }
    // The manager marks the Tx echo so it is not taken back as input.
    for (const AfmSimOutput &output : outputs) {
        CommFrame frame;
        frame.setFrameId(output.id);
        frame.setExtendedFrameFormat(output.extended);
        frame.setPayload(output.data);
        frame.setBus(0);
        ++(CANConManager::getInstance()->sendFrame(frame) ? mSent : mSendFailed);
    }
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
    if (mMode == Mode::BenchPcanActive) {
        if (mShared->activeFlushRunning) {
            mStopAwaitingActiveOutput = summary;
            return; // the worker still owns an admitted SDK write; count its actual result
        }
        mShared->takeOutputs();
    } else {
        sendOutputs(); // during Stop, whatever remains queued is counted as not sent
    }
    if (!mTransmit) mSuppressed = summary.outputs; // counted only, never handed to the GUI
    QString error;
    const QJsonObject record = stopRecord(summary, mStopReason);
    const bool recorded = appendRecord(record, &error);
    const auto output = record.value(QStringLiteral("output")).toObject();
    const auto sent = output.value(QStringLiteral("sent")).toInteger();
    const auto notSent = output.value(QStringLiteral("notSent")).toInteger() +
                         output.value(QStringLiteral("sendFailed")).toInteger() + qint64(summary.outputDropped);
    const QString result = mMode == Mode::BenchPcanActive ? tr("driver accepted %1").arg(sent)
                         : mMode == Mode::SendSession ? tr("queued to the send session %1").arg(sent)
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
        mStopText += tr("\nDiagnostics (isotp/uds): %1 requests, %2 refused, %3 answered, %4 timed out")
                         .arg(mShared->diagRequests.load()).arg(mShared->diagRefused.load())
                         .arg(mShared->diagAnswered.load()).arg(mShared->diagTimeouts.load());
    if (!summary.fault.isEmpty()) mStopText += tr("\nFAULT: %1").arg(summary.fault);
    if (!recorded) mStopText += tr("\nWARNING: stop record not written: %1").arg(error);
    mState = State::Releasing; // the logic has ended; the thread and the PCAN session follow
    mThreadQuitRequestedMs = AfmSimShared::nowMs();
    mThread->quit(); // settle() checks completion asynchronously
    settle();
}

// Ends the run once its thread has ended and its PCAN session is confirmed released. Until
// then it stays busy: Start and capture stay refused, and an UNKNOWN release is retried.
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
    mState = State::Releasing;
    QString release;
    if (mLiveUsed) {
        switch (liveRelease()) {
        case Release::Pending:
            statusLabel->setText(mStopText + tr("\nPCAN live input: Stop requested; waiting for the device release to be confirmed"));
            return;
        case Release::Unknown: {
            // The existing safe retry: Stop again (serialized in the backend), at most once a second.
            const qint64 now = AfmSimShared::nowMs();
            const auto s = mLiveSource->captureControlState();
            if (!s.startInFlight && !s.stopInFlight && (mLiveRetryMs < 0 || now - mLiveRetryMs >= 1000)) {
                mLiveRetryMs = now;
                mLiveSource->requestCaptureStop();
            }
            statusLabel->setText(mStopText + tr("\nPCAN release UNKNOWN: retrying; Start stays disabled until it is confirmed"));
            return;
        }
        case Release::Confirmed: release = QStringLiteral("confirmed"); break;
        case Release::Superseded: release = QStringLiteral("confirmed (a later session started)"); break;
        case Release::Removed: release = QStringLiteral("UNKNOWN: the PCAN connection was removed"); break;
        }
        QJsonObject record{{QStringLiteral("event"), QStringLiteral("pcan-release")},
                           {QStringLiteral("startRequest"), qint64(mLiveStartRequest)},
                           {QStringLiteral("result"), release},
                           {QStringLiteral("afterStopMs"), mStopRequestedMs < 0 ? qint64(-1) : AfmSimShared::nowMs() - mStopRequestedMs}};
        QString error;
        if (!appendRecord(record, &error)) release += tr(" (WARNING: record not written: %1)").arg(error);
    }
    mState = State::Idle;
    statusLabel->setText(release.isEmpty() ? mStopText : mStopText + tr("\nPCAN live input released: %1").arg(release));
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
    const bool active = mMode == Mode::BenchPcanActive;
    const bool resultPending = active && mShared->activeFlushRunning;
    const quint64 sent = active ? mShared->driverAccepted.load() : mSent;
    const quint64 failed = active ? mShared->driverFailed.load() : mSendFailed;
    const quint64 accounted = sent + failed + summary.outputDropped;
    const quint64 activeNotSent = summary.outputs > accounted ? summary.outputs - accounted : 0;
    // produced = sent + sendFailed + notSent + queueDropped; overflow calls were refused.
    QJsonObject output{{QStringLiteral("produced"), qint64(summary.outputs)},
                             {QStringLiteral("overflow"), qint64(summary.outputOverflow)},
                             {QStringLiteral("queueDropped"), qint64(summary.outputDropped)},
                             {QStringLiteral("sent"), qint64(sent)},
                             {QStringLiteral("notSent"), qint64(active ? activeNotSent : mSuppressed)},
                             {QStringLiteral("sendFailed"), qint64(failed)}};
    if (active) {
        output.insert(QStringLiteral("sentMeaning"), QStringLiteral("CAN_Write accepted by driver; delivery unverified"));
        if (resultPending) output.insert(QStringLiteral("notSent"), QJsonValue::Null);
    }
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
            {QStringLiteral("eventsDropped"), qint64(mShared->diagEventsDropped.load())},
            {QStringLiteral("overflow"), qint64(mShared->diagOverflow.load())},
            {QStringLiteral("notSent"), qint64(mShared->diagNotSent.load())}});
    if (mLiveUsed) {
        QJsonObject pcan{{QStringLiteral("startRequest"), qint64(mLiveStartRequest)},
                         {QStringLiteral("countersAvailable"), pcanCounters},
                         {QStringLiteral("release"), QStringLiteral("see the pcan-release record")}};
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
    if ((mState == State::Running || mState == State::Stopping) &&
        mMode == Mode::BenchPcanActive && mLiveSource && !mActiveWriteTimedOut) {
        const auto pcan = mLiveSource->captureControlState();
        if (pcan.startRequest == mLiveStartRequest && pcan.activeWriteInFlight &&
            pcan.operationAgeMs >= mConfig.pcanWriteTimeoutMs) {
            mActiveWriteTimedOut = true;
            mFault = tr("PCAN driver write timed out; result UNKNOWN");
            requestStop(tr("PCAN driver write timeout"));
            QString error;
            if (!appendRecord({{QStringLiteral("event"), QStringLiteral("pcan-write-timeout")},
                               {QStringLiteral("result"), QStringLiteral("UNKNOWN")},
                               {QStringLiteral("pcanStartRequest"), qint64(mLiveStartRequest)},
                               {QStringLiteral("elapsedMs"), pcan.operationAgeMs}}, &error))
                mFault += tr("; timeout record not written (%1)").arg(error);
        }
    }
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
    if (mStopAwaitingActiveOutput && !mShared->activeFlushRunning) {
        const auto summary = std::move(*mStopAwaitingActiveOutput);
        mStopAwaitingActiveOutput.reset();
        closeRun(summary);
    }
    if (mState == State::Stopping && !mStopAwaitingActiveOutput && !mShared->ended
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
    releaseLiveInput();
    if (mState == State::Releasing || mState == State::ThreadStuck) settle();
    refresh();
}

void AfmSimPanel::refresh()
{
    const QList<CANConnection *> connections = CANConManager::getInstance()->getConnections();
    const bool idle = mState == State::Idle;
    const bool live = idle ? inputBox->currentIndex() == int(Input::Live) : mLive;
    const bool canArm = canArmActiveBench(connections, live);
    if (idle && activeBenchBox->isChecked() && (!canArm || connections.first() != mArmedPcan.data()))
        activeBenchBox->setChecked(false);
    activeBenchBox->setEnabled(idle && !mUpdating && canArm);
    withCaptureBox->setEnabled(idle && !mUpdating);
    activeBenchBox->setVisible(canArm && mConfig.developerControls);
    CANConnection *session = idle && live && !activeBenchBox->isChecked() ? runningSendSession(connections) : nullptr;
    const Mode mode = idle ? (activeBenchBox->isChecked() ? Mode::BenchPcanActive
                              : session ? Mode::SendSession : modeFor(connections)) : mMode;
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
        text = tr("SHADOW ONLY: a vehicle or hardware connection is present; nothing is transmitted");
        break;
    case Mode::BenchVirtual:
        text = tr("BENCH: Qt virtualcan only; outputs go to the virtual bus");
        break;
    case Mode::BenchPcanActive:
        text = tr("ACTIVE PCAN: Classic CAN transmission on an isolated, non-vehicle bench. Trace stays OFF.");
        break;
    default:
        text = tr("BENCH (offline): no connection; outputs are counted, not sent");
        break;
    }
    if (live && mode != Mode::BenchPcanActive && mode != Mode::SendSession && hasCaptureBackend(connections))
        text += tr("\nPCAN live input: Start opens a listen-only session with Trace OFF (nothing recorded); Stop releases it");
    modeLabel->setText(text);
    versionLabel->setText(tr("Logic: %1").arg(mStore.describe()));
    inputBox->setEnabled(idle);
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
        const bool active = mMode == Mode::BenchPcanActive;
        const quint64 sent = active ? mShared->driverAccepted.load() : mSent;
        const quint64 failed = active ? mShared->driverFailed.load() : mSendFailed;
        const QString progress = active ? tr("driver accepted %1").arg(sent)
                               : mMode == Mode::SendSession ? tr("queued to the send session %1").arg(sent)
                                                            : tr("sent %1").arg(sent);
        if (mMode == Mode::SendSession && !mSessionRefusal.isEmpty())
            pcan += tr("\nRefused by the send session: %1 (last: %2)").arg(failed).arg(mSessionRefusal);
        const QString processed = now.filtered ? tr("%1 frames processed, %2 filtered").arg(now.inputFrames).arg(now.filtered)
                                               : tr("%1 frames processed").arg(now.inputFrames);
        statusLabel->setText(tr("RUNNING (%1): %2; %3 outputs, %4, not sent %5")
                                 .arg(input, processed).arg(now.outputs).arg(progress)
                                 .arg(mTransmit ? mSuppressed + failed + now.outputDropped : now.outputs) + pcan
                             + (mUpdateNote.isEmpty() ? QString() : QStringLiteral("\n") + mUpdateNote)); // 7523944624: the update's result stays visible
    } else if (mState == State::Stopping) {
        if (mActiveWriteTimedOut && mShared->activeFlushRunning)
            statusLabel->setText(mFault + tr("\nWaiting for the driver before releasing the device. Start is disabled and closing waits for release."));
        else
            statusLabel->setText(mStopAwaitingActiveOutput
                ? tr("Stopping (%1); waiting for the PCAN device thread…").arg(mStopReason)
                : tr("Stopping (%1); waiting for the logic to end…").arg(mStopReason));
    }
}
