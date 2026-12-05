#include "afm/afmsimpanel.h"

#include "connections/canconmanager.h"
#include "github/githubclient.h"
#include "github/githubsettings.h"

#include <QDebug>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QPointer>
#include <QPushButton>
#include <QSettings>
#include <QStandardPaths>
#include <QThread>
#include <QVBoxLayout>

namespace {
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

QString modeName(AfmSimPanel::Mode mode)
{
    switch (mode) {
    case AfmSimPanel::Mode::Shadow: return QStringLiteral("shadow");
    case AfmSimPanel::Mode::BenchVirtual: return QStringLiteral("bench-virtualcan");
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

AfmSimPanel::Config AfmSimPanel::defaultConfig(std::function<QVector<CommFrame>()> offlineFrames)
{
    Config config;
    config.dataDirectory = QDir(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation))
                               .filePath(QStringLiteral("afm-sim"));
    config.keys = AfmLogic::builtInKeys();
    config.offlineFrames = std::move(offlineFrames);
    // The channel is configurable (AFM/Update* settings); trust is not: whatever the channel,
    // a package installs only with a signature from a key built into this program.
    QSettings settings;
    const QString owner = settings.value(QStringLiteral("AFM/UpdateOwner"), QLatin1String(AfmLogic::ChannelOwner)).toString();
    const QString repo = settings.value(QStringLiteral("AFM/UpdateRepo"), QLatin1String(AfmLogic::ChannelRepo)).toString();
    const QString ref = settings.value(QStringLiteral("AFM/UpdateRef"), QLatin1String(AfmLogic::ChannelRef)).toString();
    const QString path = settings.value(QStringLiteral("AFM/UpdatePath"), QLatin1String(AfmLogic::ChannelPath)).toString();
    const bool signIn = settings.value(QStringLiteral("AFM/UpdateUseGitHubSignIn"), false).toBool();
    config.fetch = [owner, repo, ref, path, signIn](std::function<void(const QByteArray &, const QString &)> done) {
        auto *client = new GitHubClient;
        client->setApiUrl(GitHubSettings::apiUrl());
        if (signIn) client->setToken(GitHubSettings::token()); // private channel only; public needs none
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

AfmSimPanel::AfmSimPanel(Config config, QWidget *parent)
    : QGroupBox(tr("AFM Simulation"), parent),
      mConfig(std::move(config)),
      mStore(QDir(mConfig.dataDirectory).filePath(QStringLiteral("logic")), mConfig.keys)
{
    qRegisterMetaType<AfmSimOutput>();
    qRegisterMetaType<QVector<AfmSimOutput>>();
    qRegisterMetaType<AfmSimSummary>();

    versionLabel = new QLabel(this);
    modeLabel = new QLabel(this);
    statusLabel = new QLabel(this);
    for (QLabel *label : {versionLabel, modeLabel, statusLabel}) {
        label->setWordWrap(true);
        label->setTextFormat(Qt::PlainText);
    }
    updateButton = new QPushButton(tr("Update AFM Logic"), this);
    startButton = new QPushButton(tr("Start Sending"), this);
    stopButton = new QPushButton(tr("Stop Sending"), this);
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(4, 4, 4, 4);
    for (QWidget *widget : std::initializer_list<QWidget *>{versionLabel, modeLabel, updateButton, startButton,
                                                            stopButton, statusLabel})
        layout->addWidget(widget);

    connect(updateButton, &QPushButton::clicked, this, &AfmSimPanel::updateLogic);
    connect(startButton, &QPushButton::clicked, this, &AfmSimPanel::startSending);
    connect(stopButton, &QPushButton::clicked, this, &AfmSimPanel::stopSending);
    connect(CANConManager::getInstance(), &CANConManager::framesReceived, this, &AfmSimPanel::framesReceived);
    connect(&mTimer, &QTimer::timeout, this, &AfmSimPanel::watch);
    mTimer.start(100);

    QString error;
    if (!mStore.load(&error) && !error.isEmpty())
        statusLabel->setText(tr("Installed logic not used: %1").arg(error));
    else
        statusLabel->setText(tr("Stopped"));
    refresh();
}

AfmSimPanel::~AfmSimPanel()
{
    mTimer.stop();
    if (!mThread) return;
    // Application exit during a run: end it without onStop, keep its record.
    disconnect(mWorker, nullptr, this, nullptr);
    mShared->stopping = true;
    mShared->interrupt();
    const AfmSimSummary summary = mShared->snapshot();
    // The live-input session is released by the connection's own shutdown, not here.
    if (mState == State::Running && mLiveUsed && mLiveSource) mLiveAtStop = mLiveSource->captureControlState();
    endThread(5000);
    QString error;
    appendRecord(stopRecord(summary, mState == State::Stopping ? mStopReason : tr("application closed")), &error);
}

QString AfmSimPanel::recordPath() const
{
    return QDir(mConfig.dataDirectory).filePath(QStringLiteral("sessions.jsonl"));
}

void AfmSimPanel::updateLogic()
{
    if (mState != State::Idle) {
        statusLabel->setText(tr("Update refused: stop the simulation first"));
        return;
    }
    if (mUpdating) return;
    if (mConfig.keys.isEmpty() || !mConfig.fetch) {
        statusLabel->setText(tr("Update unavailable: this build has no trusted signing key; keeping %1")
                                 .arg(mStore.describe()));
        return;
    }
    mUpdating = true;
    statusLabel->setText(tr("Checking for AFM logic…"));
    refresh();
    QPointer<AfmSimPanel> self(this);
    mConfig.fetch([self](const QByteArray &data, const QString &error) {
        if (self) self->finishUpdate(data, error);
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
    statusLabel->setText(message);
    QJsonObject record{{QStringLiteral("event"), QStringLiteral("update")},
                       {QStringLiteral("result"), result == AfmLogicStore::Result::Installed ? QStringLiteral("installed")
                                                  : result == AfmLogicStore::Result::AlreadyCurrent ? QStringLiteral("current")
                                                                                                     : QStringLiteral("rejected")},
                       {QStringLiteral("message"), message}};
    QString recordError;
    if (!appendRecord(record, &recordError))
        statusLabel->setText(message + tr("\nWARNING: record not written: %1").arg(recordError));
    refresh();
}

void AfmSimPanel::startSending()
{
    if (mState != State::Idle) return;
    const QList<CANConnection *> connections = CANConManager::getInstance()->getConnections();
    QString why = mUpdating ? tr("an update is in progress")
                : !mStore.hasLogic() ? tr("no verified AFM logic is installed")
                : mLiveReleasePending ? tr("the previous run's PCAN live input is still being released")
                                      : startBlocker(connections);
    if (!why.isEmpty()) {
        statusLabel->setText(tr("Not started: %1").arg(why));
        return;
    }
    const Mode mode = modeFor(connections);
    const QVector<CommFrame> offline = mConfig.offlineFrames ? mConfig.offlineFrames() : QVector<CommFrame>();
    CANConnection *pcan = nullptr; // startBlocker allows at most one capture backend
    QString captureDirectory;
    for (CANConnection *connection : connections) {
        const auto state = connection->captureControlState();
        if (!state.supported) continue;
        pcan = connection;
        captureDirectory = state.directory;
    }
    quint64 liveRequest = 0;
    if (pcan) {
        // Frames still queued from an earlier session are not this run's input.
        pcan->getQueue().discardPending();
        if (!pcan->startLiveInput()) {
            statusLabel->setText(tr("Not started: the PCAN live-input session was refused (see the capture status)"));
            return;
        }
        liveRequest = pcan->captureControlState().startRequest;
    }
    QJsonObject record{{QStringLiteral("event"), QStringLiteral("start")},
                       {QStringLiteral("mode"), modeName(mode)},
                       {QStringLiteral("loadedFrames"), offline.size()},
                       {QStringLiteral("pcanLiveInput"), pcan ? QStringLiteral("listen-only session, Trace OFF, nothing recorded")
                                                              : QStringLiteral("n/a")},
                       {QStringLiteral("lastCaptureDirectory"), captureDirectory}};
    if (pcan) record.insert(QStringLiteral("pcanStartRequest"), qint64(liveRequest));
    mLiveSource = pcan;
    mLiveStartRequest = liveRequest;
    mLiveReleasePending = pcan != nullptr;
    QString error;
    if (!appendRecord(record, &error)) {
        releaseLiveInput(); // retried by watch() while its Start is still in flight
        statusLabel->setText(tr("Not started: the simulation record cannot be written (%1)").arg(error));
        return;
    }

    mMode = mode;
    mConnectionSet = connections;
    mStopReason.clear();
    mFault.clear();
    mLiveUsed = pcan != nullptr;
    mLiveAtStop = {};
    mOfflineFrames = quint64(offline.size());
    mLiveFrames = mSent = mSuppressed = mSendFailed = 0;
    mStarted = QDateTime::currentDateTimeUtc();
    mShared = std::make_shared<AfmSimShared>(mConfig.inputCapacity);
    mThread = new QThread;
    mThread->setObjectName(QStringLiteral("AFM simulation"));
    mWorker = new AfmSimWorker(mShared);
    mWorker->moveToThread(mThread);
    connect(mThread, &QThread::finished, mWorker, &QObject::deleteLater);
    connect(mWorker, &AfmSimWorker::outputsReady, this, &AfmSimPanel::outputsReady);
    connect(mWorker, &AfmSimWorker::faulted, this, &AfmSimPanel::faulted);
    connect(mWorker, &AfmSimWorker::finished, this, &AfmSimPanel::finished);
    mThread->start();
    const QString script = mStore.current().script;
    AfmSimWorker *worker = mWorker;
    QMetaObject::invokeMethod(worker, [worker, script, offline] { worker->begin(script, offline); },
                              Qt::QueuedConnection);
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
    mShared->stopping = true; // from here on no output is sent
    // No more input is taken from here on: these are the counters the verdict uses.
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
    if (!s.active || !s.liveInput) return tr("PCAN live input ended (released or failed; see the capture status)");
    return {};
}

// Ends this run's live-input session once the run no longer takes input. The backend accepts
// Stop only between its own operations, so an unaccepted request is repeated by watch().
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

void AfmSimPanel::framesReceived(CANConnection *, QVector<CommFrame> &frames)
{
    if (mState != State::Running) return;
    mLiveFrames += quint64(mShared->push(frames));
    mWorker->wake();
}

void AfmSimPanel::outputsReady(const QVector<AfmSimOutput> &outputs)
{
    const QList<CANConnection *> connections = CANConManager::getInstance()->getConnections();
    if (mState != State::Running || mMode != Mode::BenchVirtual || connections != mConnectionSet
        || modeFor(connections) != Mode::BenchVirtual) {
        mSuppressed += quint64(outputs.size()); // Shadow, offline or stopping: never transmitted
        return;
    }
    // Bus 0: the first virtualcan connection. The manager marks the Tx echo so it is not
    // taken back as input.
    for (const AfmSimOutput &output : outputs) {
        CommFrame frame;
        frame.setFrameId(output.id);
        frame.setExtendedFrameFormat(output.extended);
        frame.setPayload(output.data);
        frame.setBus(0);
        ++(CANConManager::getInstance()->sendFrame(frame) ? mSent : mSendFailed);
    }
}

void AfmSimPanel::faulted(const QString &error)
{
    mFault = error;
    requestStop(tr("logic fault"));
}

void AfmSimPanel::finished(const AfmSimSummary &summary)
{
    if (mState == State::Idle) return;
    endThread(5000);
    QString error;
    const QJsonObject record = stopRecord(summary, mStopReason);
    const bool recorded = appendRecord(record, &error);
    mState = State::Idle;
    QString text = tr("Stopped (%1). Input %2: %3 frames processed. Outputs %4: sent %5, not sent %6.")
                       .arg(mStopReason, record.value(QStringLiteral("input")).toObject()
                                             .value(QStringLiteral("verdict")).toString())
                       .arg(summary.inputFrames)
                       .arg(summary.outputs).arg(mSent).arg(mSuppressed + mSendFailed);
    if (!summary.insufficient.isEmpty())
        text += tr("\nINSUFFICIENT INPUT (logic): %1").arg(summary.insufficient.join(QStringLiteral("; ")));
    if (!summary.fault.isEmpty()) text += tr("\nFAULT: %1").arg(summary.fault);
    if (!recorded) text += tr("\nWARNING: stop record not written: %1").arg(error);
    statusLabel->setText(text);
    emit busyChanged(false);
    refresh();
}

void AfmSimPanel::endThread(unsigned long timeoutMs)
{
    mThread->quit();
    if (!mThread->wait(timeoutMs)) {
        qWarning() << "AFM simulation thread did not end; leaving it allocated";
        mThread = nullptr;
        mWorker = nullptr;
        return;
    }
    delete mThread; // the worker was deleted on its own thread as it finished
    mThread = nullptr;
    mWorker = nullptr;
}

QJsonObject AfmSimPanel::stopRecord(const AfmSimSummary &summary, const QString &reason) const
{
    // PCAN counters are used only when they belong to this run's own session.
    const bool pcanCounters = mLiveUsed && mLiveAtStop.supported && mLiveAtStop.startRequest == mLiveStartRequest;
    QString verdict;
    if (summary.inputFrames == 0) verdict = QStringLiteral("INSUFFICIENT: no input frames");
    else if (summary.inputDropped) verdict = QStringLiteral("INCOMPLETE: live frames dropped (simulation queue full)");
    else if (pcanCounters && mLiveAtStop.displayDropped)
        verdict = QStringLiteral("INCOMPLETE: PCAN frames dropped before the simulation (display queue full or suspended)");
    else if (summary.unprocessed) verdict = QStringLiteral("PARTIAL: stopped before all input was processed");
    else if (mLiveUsed && !pcanCounters) verdict = QStringLiteral("UNKNOWN: PCAN live-input counters unavailable");
    else if (mLiveUsed && !mLiveAtStop.startSucceeded) verdict = QStringLiteral("UNKNOWN: PCAN live input did not start");
    else if (mLiveUsed && mLiveAtStop.failed)
        verdict = QStringLiteral("UNKNOWN: PCAN reported errors during live input (see pcan.health)");
    else if (mLiveUsed) verdict = QStringLiteral("UNKNOWN: PCAN live input; no loss counted, completeness not proven");
    else if (mLiveFrames) verdict = QStringLiteral("UNKNOWN: live input has no loss counter");
    else verdict = QStringLiteral("LOADED FRAMES PROCESSED (the source log's completeness is not verified)");
    const QJsonObject input{{QStringLiteral("loadedFrames"), qint64(mOfflineFrames)},
                            {QStringLiteral("liveFrames"), qint64(mLiveFrames)},
                            {QStringLiteral("processed"), qint64(summary.inputFrames)},
                            {QStringLiteral("dropped"), qint64(summary.inputDropped)},
                            {QStringLiteral("unprocessed"), qint64(summary.unprocessed)},
                            {QStringLiteral("verdict"), verdict}};
    const QJsonObject output{{QStringLiteral("produced"), qint64(summary.outputs)},
                             {QStringLiteral("overflow"), qint64(summary.outputOverflow)},
                             {QStringLiteral("sent"), qint64(mSent)},
                             {QStringLiteral("notSent"), qint64(mSuppressed)},
                             {QStringLiteral("sendFailed"), qint64(mSendFailed)}};
    QJsonObject record{{QStringLiteral("event"), QStringLiteral("stop")},
                       {QStringLiteral("mode"), modeName(mMode)},
                       {QStringLiteral("reason"), reason},
                       {QStringLiteral("durationMs"), mStarted.msecsTo(QDateTime::currentDateTimeUtc())},
                       {QStringLiteral("input"), input},
                       {QStringLiteral("output"), output},
                       {QStringLiteral("ticks"), qint64(summary.ticks)},
                       {QStringLiteral("insufficient"), toArray(summary.insufficient)},
                       {QStringLiteral("notes"), toArray(summary.notes)},
                       {QStringLiteral("fault"), summary.fault}};
    if (mLiveUsed) {
        QJsonObject pcan{{QStringLiteral("startRequest"), qint64(mLiveStartRequest)},
                         {QStringLiteral("countersAvailable"), pcanCounters}};
        if (pcanCounters) {
            pcan.insert(QStringLiteral("started"), mLiveAtStop.startSucceeded);
            pcan.insert(QStringLiteral("sessionDirectory"), mLiveAtStop.directory);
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
    record.insert(QStringLiteral("logicVersion"), mStore.current().version);
    record.insert(QStringLiteral("logicSha256"), mStore.current().sha256);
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
    if (mState != State::Idle) mShared->interruptIfOverdue(mConfig.callLimitMs);
    if (mState == State::Running) {
        const QList<CANConnection *> connections = CANConManager::getInstance()->getConnections();
        QString why;
        if (connections != mConnectionSet) why = tr("the connections changed");
        else if (mLiveUsed) why = liveInputProblem();
        if (why.isEmpty()) why = startBlocker(connections, mLiveSource.data());
        if (!why.isEmpty()) requestStop(why);
    }
    releaseLiveInput();
    refresh();
}

void AfmSimPanel::refresh()
{
    const QList<CANConnection *> connections = CANConManager::getInstance()->getConnections();
    const Mode mode = mState == State::Idle ? modeFor(connections) : mMode;
    QString text;
    switch (mode) {
    case Mode::Shadow:
        text = tr("SHADOW ONLY: a vehicle or hardware connection is present; nothing is transmitted");
        break;
    case Mode::BenchVirtual:
        text = tr("BENCH: Qt virtualcan only; outputs go to the virtual bus");
        break;
    default:
        text = tr("BENCH (offline): no connection; outputs are counted, not sent");
        break;
    }
    if (hasCaptureBackend(connections))
        text += tr("\nPCAN live input: Start opens a listen-only session with Trace OFF (nothing recorded); Stop releases it");
    modeLabel->setText(text);
    versionLabel->setText(tr("Logic: %1").arg(mStore.describe()));
    const bool idle = mState == State::Idle;
    updateButton->setEnabled(idle && !mUpdating);
    startButton->setEnabled(idle && !mUpdating && mStore.hasLogic());
    stopButton->setEnabled(mState == State::Running);
    if (mState == State::Running) {
        const AfmSimSummary now = mShared->snapshot();
        QString live;
        if (mLiveUsed && mLiveSource) {
            const auto s = mLiveSource->captureControlState();
            live = s.startInFlight ? tr("\nPCAN live input: opening") : s.active ? tr("\nPCAN live input: active")
                                                                               : tr("\nPCAN live input: not active");
        }
        statusLabel->setText(tr("RUNNING: %1 frames processed (%2 loaded, %3 live, %4 dropped); %5 outputs, sent %6, not sent %7")
                                 .arg(now.inputFrames).arg(mOfflineFrames).arg(mLiveFrames).arg(now.inputDropped)
                                 .arg(now.outputs).arg(mSent).arg(mSuppressed + mSendFailed) + live);
    } else if (mState == State::Stopping) {
        statusLabel->setText(tr("Stopping (%1); waiting for the logic to end…").arg(mStopReason));
    }
}
