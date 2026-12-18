#include <QtTest>
#include <QTemporaryDir>
#include <QJsonDocument>
#include <QThread>
#include <QProcess>
#include <QApplication>
#include <QSaveFile>
#include <QUuid>
#include <deque>
#include <map>
#include <atomic>
#include "connections/pcanbasicconnection.h"
#include "connections/capturenaming.h"
#include "connections/pcansendsink.h"
#include "connections/jsonllog.h"
#include "bus_protocols/diagnosticnotes.h"
#include <QJsonArray>
#include <QJsonObject>
#include "sendsessionwindow.h"
#include <QRadioButton>
#include <QCheckBox>
#include <QLineEdit>
#include <QPushButton>
#include "framefileio.h"
#include "connections/canconnectionmodel.h"
#include "connections/canconmanager.h"
#include "bus_protocols/isotp_handler.h"
#include "bus_protocols/obd2_poller.h"
#include "bus_protocols/uds_handler.h"
#include "bus_protocols/diagnosticsettings.h"
#include "afm/afmrunsettings.h"
#include <QAction>
#include <QMenu>
#include <QScopeGuard>
#include <QSemaphore>
#include <QSettings>
#include <QPointer>
#include <QRegularExpression>
#include <QMessageBox>
#include <QScrollBar>
#include <QTableWidget>
#include <QVBoxLayout>
#include "connections/connectionwindow.h"
#include "connections/canconfactory.h"
#include "ui_connectionwindow.h"

#include "fake_pcan_api.h"
// Issue #2 preflight (Claude Code): runtime discovery, system checks, panel and dialog.
#include "connections/pcanruntime.h"
#include "connections/capturelocation.h"
#include "connections/newconnectiondialog.h"
#include "systemreadiness.h"
#include "readinesspanel.h"
#include "sessionacceptance.h"
#include "capturesessionspanel.h"
#include "fake_s3.h"
#include <QLockFile>
#include <QRandomGenerator>
#include "sessionzip.h"
#include "third_party/miniz/miniz.h"
#include "r2dialogs.h"
#include "systemload.h"
#include <QCryptographicHash>
#include <QLabel>
#include <QPushButton>
#include <QRadioButton>
#include <QtEndian>
#include <utility>
#include "../qtest_serialized_messages.h"
// Configuration-only substitute for another backend; no device I/O is performed.
class SavedBusConnection final : public CANConnection
{
public:
    SavedBusConnection(QString port, QString driver, int serialSpeed, int bitrate,
                       bool fd, int dataRate, bool listenOnly, bool active, bool configured=true)
        : CANConnection(port,driver,CANCon::SERIALBUS,serialSpeed,bitrate,fd,dataRate,1,4,false,listenOnly,active)
    { setConfigured(0,configured); }
protected:
    void piStarted() override {}
    void piStop() override {}
    void piSuspend(bool) override {}
    void piSetBusSettings(int i, CANBus b) override { setBusConfig(i,b); }
    bool piGetBusSettings(int i, CANBus& b) override { return getBusConfig(i,b); }
    bool piSendFrame(const CommFrame&) override { return false; }
};
// Child destruction must occur in its current affinity after worker handoff.
class AffinityProbe final : public QObject
{
public:
    AffinityProbe(QObject* parent, bool& result) : QObject(parent), sameThread(result) {}
    ~AffinityProbe() override { sameThread = thread() == QThread::currentThread(); }
private:
    bool& sameThread;
};
// The SDK boundary is injected; the actual ConnectionWindow create/Reset/save/restore,
// model, connection and worker implementations remain production code.
static std::function<std::shared_ptr<FakeApi>()> guiApiFactory;
static std::function<CANConnection*(QString,QString,int,int,bool,int,bool,bool)> guiSerialFactory;
static QList<std::shared_ptr<FakeApi>> guiApis;
static QString guiCaptureRoot;
CANConnection* CanConFactory::create(CANCon::type type, QString port, QString driver,
                                     int serialSpeed, int bitrate, bool fd, int dataRate, bool listenOnly, bool active)
{
    if (type==CANCon::SERIALBUS && guiSerialFactory)
        return guiSerialFactory(port,driver,serialSpeed,bitrate,fd,dataRate,listenOnly,active);
    if (type!=CANCon::PCAN_BASIC || fd || !active || !guiApiFactory) return nullptr;
    auto api=guiApiFactory(); guiApis.append(api);
    return new PCANBasicConnection(port,bitrate,guiCaptureRoot,api);
}
#ifdef Q_OS_WIN
#include <qt_windows.h>
#include <psapi.h>
#pragma comment(lib, "psapi.lib")
#else
#include <time.h>
#endif
// Issue #2 System Load acceptance: this process's CPU time and memory.
static qint64 processCpuMs()
{
#ifdef Q_OS_WIN
    FILETIME created, exited, kernel, user;
    if (!GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user)) return -1;
    const auto ticks = [](const FILETIME& f) { return (quint64(f.dwHighDateTime) << 32) | f.dwLowDateTime; };
    return qint64((ticks(kernel) + ticks(user)) / 10000);
#else
    timespec ts{};
    if (clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &ts) != 0) return -1;
    return qint64(ts.tv_sec) * 1000 + ts.tv_nsec / 1000000;
#endif
}
static qint64 processMemoryBytes() // Windows: private bytes; elsewhere: resident set
{
#ifdef Q_OS_WIN
    PROCESS_MEMORY_COUNTERS_EX m{};
    if (!GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&m), sizeof(m))) return -1;
    return qint64(m.PrivateUsage);
#else
    QFile f(QStringLiteral("/proc/self/status"));
    if (!f.open(QIODevice::ReadOnly)) return -1;
    for (const auto& line : f.readAll().split('\n'))
        if (line.startsWith("VmRSS:")) return line.mid(6).trimmed().split(' ').value(0).toLongLong() * 1024;
    return -1;
#endif
}
static void worker(PCANBasicConnection& c, const std::function<void()>& f)
{
    if (c.thread()==QThread::currentThread()) f();
    else QMetaObject::invokeMethod(&c,f,Qt::BlockingQueuedConnection);
}
static QVariantMap savedConnectionSettings()
{
    QSettings cfg; cfg.sync(); cfg.beginGroup("connections");
    QVariantMap values;
    for (const auto& key : cfg.allKeys()) values.insert(key,cfg.value(key));
    return values;
}
static void seedSavedSerialConnections(QSettings& cfg)
{
    cfg.setValue("connections/portNames",QStringList({"saved-first","saved-second"}));
    cfg.setValue("connections/driverNames",QStringList({"first-driver","second-driver"}));
    cfg.setValue("connections/devTypes",QVariantList({int(CANCon::SERIALBUS),int(CANCon::SERIALBUS)}));
    cfg.setValue("connections/serialSpeeds",QVariantList({57600,115200}));
    cfg.setValue("connections/busSpeeds",QVariantList({125000,250000}));
    cfg.setValue("connections/CanFds",QVariantList({0,0}));
    cfg.setValue("connections/DataRates",QVariantList({0,0}));
    cfg.setValue("connections/listenOnlys",QVariantList({1,0}));
    cfg.setValue("connections/actives",QVariantList({0,1}));
    cfg.setValue("connections/futureSetting","preserve unknown connection setting");
}

// Faults are confined to the diagnostic sink, never the SDK/events/Trace.
class DiagnosticSink final : public QFile
{
public:
    DiagnosticSink(const QString& path, bool shortWrite, QSemaphore* entered=nullptr, QSemaphore* resume=nullptr)
        : QFile(path), mShort(shortWrite), mEntered(entered), mResume(resume) {}
protected:
    qint64 writeData(const char* data, qint64 size) override {
        if (mEntered) { mEntered->release(); mResume->acquire(); mEntered=nullptr; }
        return QFile::writeData(data, mShort ? size/2 : size);
    }
private:
    bool mShort;
    QSemaphore* mEntered;
    QSemaphore* mResume;
};

// Issue #2: read-only probe double. Records every GetValue; Initialize/Set are counted by FakeApi.
class ProbeApi : public FakeApi
{
public:
    TPCANStatus countStatus = PCAN_ERROR_OK, conditionStatus = PCAN_ERROR_OK, versionStatus = PCAN_ERROR_OK;
    DWORD count = 1, condition = PCAN_CHANNEL_AVAILABLE;
    QList<std::pair<TPCANHandle, TPCANParameter>> gets;
    TPCANStatus get(TPCANHandle h, TPCANParameter p, void* v, DWORD n) override {
        gets.append({h, p});
        switch (p) {
        case PCAN_API_VERSION:
        case PCAN_CHANNEL_VERSION: {
            if (p == PCAN_CHANNEL_VERSION && versionStatus != PCAN_ERROR_OK) return versionStatus;
            qstrncpy(static_cast<char*>(v), p == PCAN_API_VERSION ? "5.1.0.1194" : "PCAN-USB fake driver 1.2.3", n);
            return PCAN_ERROR_OK;
        }
        case PCAN_ATTACHED_CHANNELS_COUNT:
            if (countStatus != PCAN_ERROR_OK) return countStatus;
            *static_cast<DWORD*>(v) = count; return PCAN_ERROR_OK;
        case PCAN_ATTACHED_CHANNELS: {
            if (n < count * sizeof(TPCANChannelInformation)) return PCAN_ERROR_ILLPARAMVAL;
            auto* channels = static_cast<TPCANChannelInformation*>(v);
            for (DWORD i = 0; i < count; ++i) {
                channels[i] = TPCANChannelInformation{};
                channels[i].channel_handle = PCAN_USBBUS1 + i;
                qstrncpy(channels[i].device_name, "PCAN-USB", MAX_LENGTH_HARDWARE_NAME);
                channels[i].device_id = 7;
                channels[i].channel_condition = condition;
            }
            return PCAN_ERROR_OK;
        }
        case PCAN_CHANNEL_CONDITION:
            if (conditionStatus != PCAN_ERROR_OK) return conditionStatus;
            *static_cast<DWORD*>(v) = condition; return PCAN_ERROR_OK;
        default: return FakeApi::get(h, p, v, n);
        }
    }
};
static void writePe(const QString& path, quint16 machine)
{
    QByteArray bytes(0x100, '\0');
    bytes[0] = 'M'; bytes[1] = 'Z';
    qToLittleEndian<quint32>(0x80, bytes.data() + 0x3C);
    std::memcpy(bytes.data() + 0x80, "PE\0\0", 4);
    qToLittleEndian<quint16>(machine, bytes.data() + 0x84);
    QFile file(path); QVERIFY(file.open(QIODevice::WriteOnly)); QCOMPARE(file.write(bytes), qint64(bytes.size()));
}
static Readiness::Item item(const QString& key, Readiness::Level level)
{
    return {key, key, level, QStringLiteral("detail of ") + key, level >= Readiness::Level::Warning ? QStringLiteral("fix ") + key : QString()};
}
static QList<Readiness::Item> pcanItems(Readiness::Level runtime, Readiness::Level device)
{
    return {item("pcan_runtime", runtime), item("pcan_driver", Readiness::Level::Ok), item("pcan_device", device)};
}

// Issue #4 7538044052: R2 for the Capture Sessions tests. The in-process FakeS3 is the bucket set
// now; its key is in a store of this test only (never the PC's Credential Manager); small parts.
struct SessionsR2 {
    FakeS3 s3;
    QMap<QString, R2::Credentials> store;
    R2::CredentialStore::Backend backend;
    explicit SessionsR2(qint64 part = 64 * 1024) {
        backend.save = [this](const QString& t, const R2::Credentials& c, QString*) { store.insert(t, c); return true; };
        backend.load = [this](const QString& t, QString*) -> std::optional<R2::Credentials> {
            if (!store.contains(t)) return std::nullopt;
            return store.value(t);
        };
        backend.remove = [this](const QString& t, QString*) { store.remove(t); return true; };
        R2::CredentialStore::setBackendForTest(&backend);
        s3.settings().save();
        R2::CredentialStore::save(s3.settings().credentialTarget(), s3.credentials());
        R2UploadDialog::optionsForTest = [part] {
            R2::Uploader::Options o;
            o.partSize = o.singleRequestMax = part;
            o.parallel = 2; o.backoffBaseMs = 10; o.backoffMaxMs = 40; o.maxAttempts = 4; o.transferTimeoutMs = 5000;
            return o;
        };
        R2UploadDialog::setCaptureBusy(false);
    }
    ~SessionsR2() {
        R2UploadDialog::setCaptureBusy(false);
        R2UploadDialog::optionsForTest = {};
        R2::CredentialStore::setBackendForTest(nullptr);
        QSettings().remove("R2");
    }
};

class PcanTest : public QObject
{
    Q_OBJECT
    QTemporaryDir isolatedSettings;
    static void removeConnection(ConnectionWindow& window) {
        window.handleRemoveConn();
        QTRY_VERIFY_WITH_TIMEOUT(window.mPendingCaptureActions.isEmpty(),4000);
        QCoreApplication::sendPostedEvents(nullptr,QEvent::DeferredDelete);
    }
    static void resetConnection(ConnectionWindow& window) {
        window.handleResetConn();
        QTRY_VERIFY_WITH_TIMEOUT(window.mPendingCaptureActions.isEmpty(),4000);
        if (window.connModel->rowCount()) {
            auto* current = window.connModel->getAtIdx(0);
            if (current->captureControlState().supported)
                QTRY_VERIFY_WITH_TIMEOUT(!current->captureControlState().startInFlight,4000);
        }
        QCoreApplication::sendPostedEvents(nullptr,QEvent::DeferredDelete);
    }
    static bool startAndWait(PCANBasicConnection& connection, const QString& scenario) {
        if (!connection.startCapture(scenario)) return false;
        QElapsedTimer timer; timer.start();
        while (connection.captureControlState().startInFlight && timer.elapsed() < 4000)
            QTest::qWait(10);
        const auto state = connection.captureControlState();
        return !state.startInFlight && state.startSucceeded && state.startCompleted == state.startRequest;
    }
    // 【Claude Code（Opus 5.5）】Issue #4: what a live-input session hands to its sink (the
    // AFM simulation's input), recorded on the reader thread.
    struct RecordingSink : CANConnection::LiveInputSink {
        void offer(const CommFrame& frame) override { QMutexLocker lock(&mutex); frames.append(frame); }
        QVector<CommFrame> taken() { QMutexLocker lock(&mutex); return frames; }
        QMutex mutex; QVector<CommFrame> frames;
    };
    // 【Claude Code（Opus 5.5）】Issue #4 plan 2: the AFM simulation's live-input session.
    static bool liveStartAndWait(PCANBasicConnection& connection,
                                 std::shared_ptr<RecordingSink> sink = std::make_shared<RecordingSink>()) {
        if (!connection.startLiveInput(sink)) return false;
        if (!QTest::qWaitFor([&] { return !connection.captureControlState().startInFlight; },4000)) return false;
        const auto state = connection.captureControlState();
        return state.startSucceeded && state.startCompleted == state.startRequest && state.liveInput;
    }
    // Any Trace parameter written to the SDK. Call on the connection's worker thread.
    static QList<TPCANParameter> traceSets(const FakeApi& api) {
        QList<TPCANParameter> found;
        for (auto p : api.sets)
            if (p==PCAN_TRACE_LOCATION || p==PCAN_TRACE_SIZE || p==PCAN_TRACE_CONFIGURE || p==PCAN_TRACE_STATUS) found.append(p);
        return found;
    }
    static void clearConnections(ConnectionWindow& window) {
        while (window.connModel->rowCount()) {
            QPointer<CANConnection> connection(window.connModel->getAtIdx(0));
            QVERIFY(connection);
            auto state = connection->captureControlState();
            if (state.supported && state.startInFlight)
                QVERIFY(QTest::qWaitFor([&] { return !connection || !connection->captureControlState().startInFlight; },4000));
            if (!connection) continue;
            state = connection->captureControlState();
            if (state.supported && state.stopInFlight)
                QVERIFY(QTest::qWaitFor([&] { return !connection || !connection->captureControlState().stopInFlight; },4000));
            if (!connection) continue;
            state = connection->captureControlState();
            if (state.supported && !state.retirementReady)
                QVERIFY(connection->requestCaptureShutdown());
            if (state.supported)
                QVERIFY(QTest::qWaitFor([&] { return !connection || connection->captureControlState().retirementReady; },4000));
            if (!connection) continue;
            window.ui->tableConnections->selectRow(0);
            const int rows = window.connModel->rowCount();
            removeConnection(window);
            QVERIFY(QTest::qWaitFor([&] { return window.connModel->rowCount() == rows - 1; },4000));
            QVERIFY(connection.isNull());
        }
    }
    static QByteArray journal(PCANBasicConnection& c) {
        // Do not poll session.json while QSaveFile commits: Windows sharing can
        // deny its rename. Join the stopped test Diagnostics before opening it.
        if (c.mDiagnostics && !c.mDiagnostics->wait(2500)) return {};
        QFile f(QDir(c.sessionDirectory()).filePath("session.json"));
        if (!f.open(QIODevice::ReadOnly)) return {};
        return f.readAll();
    }
    // ---- Issue #4 7511654223: manual sending / diagnostics through the active PCAN session ----
    class WriteApi : public FakeApi
    {
    public:
        bool supportsWrite() const override { return true; }
        TPCANStatus write(TPCANHandle, TPCANMsg* message) override
        {
            checkThread();
            ++calls;
            writeEntered.release();
            if (holdCall.exchange(false)) (void)heldCall.tryAcquire(1, 8000);
            QMutexLocker lock(&mutex);
            TPCANStatus result = defaultResult;
            if (!script.empty()) { result = script.front(); script.pop_front(); }
            if (result == PCAN_ERROR_OK) {
                sent.append(*message);
                if (onSent) onSent(*message); // device thread, as the reads
            }
            return result;
        }
        std::function<void(const TPCANMsg&)> onSent;
        int sentCount() { QMutexLocker lock(&mutex); return sent.size(); }
        QMutex mutex;
        std::deque<TPCANStatus> script;
        TPCANStatus defaultResult = PCAN_ERROR_OK;
        QList<TPCANMsg> sent;
        std::atomic<int> calls{0};
        std::atomic<bool> holdCall{false};
        QSemaphore writeEntered, heldCall;
    };
    static CommFrame canFrame(quint32 id, const QByteArray& data, bool extended = false) {
        CommFrame f; f.setFrameType(CommFrame::CANDataFrame); f.setFrameId(id);
        f.setExtendedFrameFormat(extended); f.setPayload(data); f.setBus(0);
        return f;
    }
    static bool sendStartAndWait(PCANBasicConnection& c, const std::shared_ptr<PcanSendSink>& sink) {
        if (!c.startSendSession(sink)) return false;
        if (!QTest::qWaitFor([&] { return !c.captureControlState().startInFlight; },4000)) return false;
        const auto s = c.captureControlState();
        return s.startSucceeded && s.active && s.liveInput;
    }
    static bool stopAndWait(PCANBasicConnection& c) {
        if (c.captureControlState().active) (void)c.requestCaptureStop();
        return QTest::qWaitFor([&] { const auto s=c.captureControlState(); return !s.stopInFlight && !s.active && !s.startInFlight; },6000);
    }
    static QByteArray sessionEvents(PCANBasicConnection& c) {
        QFile f(QDir(c.captureControlState().directory).filePath("events.txt"));
        return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
    }
    // The fake ECU: when requestId is written, replyId answers on the next read.
    static void answerOn(WriteApi& api, quint32 requestId, quint32 replyId, const QByteArray& reply) {
        api.onSent = [&api, requestId, replyId, reply](const TPCANMsg& m) {
            if (m.ID != requestId) return;
            // A send session has the driver's echo on (issue #17): the request's echo, read before the
            // answer (issue #19 round 2: an answer counts only after its request's echo).
            FakeApi::Record e; e.msg = m; e.msg.MSGTYPE = BYTE(m.MSGTYPE | PCAN_MESSAGE_ECHO); e.stamp = {1234, 1, 100};
            api.records.push_back(e);
            FakeApi::Record r; r.msg.ID = replyId; r.msg.LEN = BYTE(reply.size());
            std::copy(reply.cbegin(), reply.cend(), r.msg.DATA); r.stamp = {1234, 1, 567};
            api.records.push_back(r);
#ifdef Q_OS_WIN
            if (api.receiveEvent) SetEvent(api.receiveEvent);
#endif
        };
    }
    static PcanSendSink::Settings fastRetry(int retries = 3, int backoffMs = 1) {
        PcanSendSink::Settings s; s.retries = retries; s.backoffMs = backoffMs; return s;
    }

private slots:
    void initTestCase() {
        BlueV8Test::serializeQtTestMessages();
        QVERIFY(isolatedSettings.isValid());
        QCoreApplication::setOrganizationName("BlueV8D2Regression");
        QCoreApplication::setApplicationName("IsolatedPcanQtTest");
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,isolatedSettings.path());
        QSettings cfg; cfg.setValue("Main/SaveRestoreConnections",false);
        cfg.setValue("Main/SaveRestorePositions",false); cfg.setValue("Main/TimeClock",false);
    }
private:
    static QByteArray contents(const QString& path) {
        QFile f(path); if (!f.open(QIODevice::ReadOnly)) return {}; return f.readAll();
    }
    static QString sessionPath(const QString& root) {
        const auto path=QDir(root).filePath(QUuid::createUuid().toString(QUuid::WithoutBraces));
        QDir().mkpath(path); return path;
    }
    static QJsonObject recoverable(const QString& path) {
        return {{"schema",2},{"session_id",QFileInfo(path).fileName()}, {"recovery_protocol",1},
            {"lock_file","active.lock"},{"closed_normally",false},{"interrupted",false},
            {"recovery_status","not_needed"},{"original_field","preserve"}};
    }
    static bool metadata(const QString& directory,const QJsonObject& o) {
        QSaveFile f(QDir(directory).filePath("session.json")); const auto bytes=QJsonDocument(o).toJson();
        return f.open(QIODevice::WriteOnly) && f.write(bytes)==bytes.size() && f.commit();
    }
private slots:
    void diagnosticsProcessLockAndRecovery() {
        QTemporaryDir root;
        const auto held=sessionPath(root.path()), scanner=sessionPath(root.path());
        QProcess child;
        auto cleanup=qScopeGuard([&] { if(child.state()!=QProcess::NotRunning) { child.kill(); child.waitForFinished(3000); } });
        child.start(QCoreApplication::applicationFilePath(),{"--diag-lock-helper",held});
        QVERIFY(child.waitForStarted(3000)); QVERIFY(child.waitForReadyRead(5000));
        QVERIFY(child.readAllStandardOutput().contains("LOCKED"));
        const auto file=QDir(held).filePath("session.json"); const auto before=contents(file);
        QVERIFY(!before.isEmpty());
        auto state=std::make_shared<PcanHealth::State>();
        PcanDiagnostics inspector(scanner,{{"session_id",QFileInfo(scanner).fileName()}},state,[] { return 0; },3);
        QVERIFY(!inspector.recoverSession(QFileInfo(held)));
        QCOMPARE(contents(file),before); // live QProcess still owns the lock on Windows/macOS
        child.kill(); QVERIFY(child.waitForFinished(3000));
        QVERIFY(QFile::exists(QDir(held).filePath("active.lock"))); // real crashed owner, not a fabricated PID
        inspector.start(); QCOMPARE(inspector.waitUntilReady(1000),PcanDiagnostics::Startup::Ready);
        QTRY_VERIFY_WITH_TIMEOUT(QJsonDocument::fromJson(contents(file)).object()["interrupted"].toBool(),4000);
        inspector.requestStop(); QVERIFY(inspector.wait(2000));
        const auto after=contents(file); const auto recovered=QJsonDocument::fromJson(after).object();
        QVERIFY(!recovered["closed_normally"].toBool()); QVERIFY(recovered["diagnostic_incomplete"].toBool());
        QCOMPARE(recovered["recovery_status"].toString(),QString("recovered_interrupted"));
        QVERIFY(!recovered["recovered_at_utc"].toString().isEmpty()); QVERIFY(!recovered.contains("ended_utc"));
        QCOMPARE(recovered["original_field"].toString(),QString("preserve"));
        PcanDiagnostics again(scanner,{},state,[] { return 0; },3);
        QVERIFY(!again.recoverSession(QFileInfo(held))); QCOMPARE(contents(file),after);
    }
    void diagnosticsRecoveryCompatibility() {
        QTemporaryDir root;
        const auto scanner=sessionPath(root.path()); auto state=std::make_shared<PcanHealth::State>();
        PcanDiagnostics d(scanner,{},state,[] { return 0; },3);
        for (const auto* name : {"old","closed","recovered","wrong-id","wrong-lock","invalid-json"}) {
            const auto path=sessionPath(root.path()); auto o=recoverable(path);
            const QString fault=QString::fromLatin1(name);
            if(fault=="old") o.remove("recovery_protocol");
            if(fault=="closed") o["closed_normally"]=true;
            if(fault=="recovered") { o["interrupted"]=true; o["recovery_status"]="recovered_interrupted"; }
            if(fault=="wrong-id") o["session_id"]="wrong";
            if(fault=="wrong-lock") o["lock_file"]="elsewhere.lock";
            QVERIFY(metadata(path,o));
            const auto file=QDir(path).filePath("session.json");
            if(fault=="invalid-json") { QFile f(file); QVERIFY(f.open(QIODevice::WriteOnly)); f.write("{"); }
            const auto before=contents(file); QVERIFY(!d.recoverSession(QFileInfo(path))); QCOMPARE(contents(file),before);
        }
        const auto outer=sessionPath(root.path()), nested=sessionPath(outer); QVERIFY(metadata(nested,recoverable(nested)));
        QVERIFY(!d.recoverSession(QFileInfo(nested))); // direct children only
        // Successful locking is insufficient: the second validation must still reject normal closure.
        const auto normal=sessionPath(root.path()); auto o=recoverable(normal); o["closed_normally"]=true;
        QVERIFY(metadata(normal,o)); QVERIFY(!d.recoverSession(QFileInfo(normal)));
    }
    void diagnosticsRecoveryStartName() {
        // Issue #4 7540360218: a session that crashed keeps its folder's name at Start; its
        // session.json names that folder (session_folder_at_start), so it is recovered as before.
        // A session.json naming another folder is not this folder's.
        QTemporaryDir root;
        const auto scanner=sessionPath(root.path()); auto state=std::make_shared<PcanHealth::State>();
        PcanDiagnostics d(scanner,{},state,[] { return 0; },3);
        const QString id="20261209T034425000-"+QUuid::createUuid().toString(QUuid::WithoutBraces);
        const auto crashed=QDir(root.path()).filePath("20261209_11-44-25_listen_S01"); QVERIFY(QDir().mkpath(crashed));
        auto o=recoverable(crashed); o["session_id"]=id; o["session_folder_at_start"]=QFileInfo(crashed).fileName();
        QVERIFY(metadata(crashed,o));
        const auto other=QDir(root.path()).filePath("20261209_11-44-27_send_S02"); QVERIFY(QDir().mkpath(other));
        QVERIFY(metadata(other,o)); // names the first folder
        const auto before=contents(QDir(other).filePath("session.json"));
        QVERIFY(!d.recoverSession(QFileInfo(other))); QCOMPARE(contents(QDir(other).filePath("session.json")),before);
        QVERIFY(d.recoverSession(QFileInfo(crashed)));
        const auto recovered=QJsonDocument::fromJson(contents(QDir(crashed).filePath("session.json"))).object();
        QCOMPARE(recovered["recovery_status"].toString(),QString("recovered_interrupted"));
        QCOMPARE(recovered["session_id"].toString(),id);
        QVERIFY(QFileInfo(crashed).isDir()); // recovery never renames
    }
    // Issue #18 7586310248 b: as the program opens, a session a crash left (session.json not closed,
    // active.lock free) is marked interrupted and renamed as Stop names it, its duration to the last
    // TRC record (a volume without a record and a cut-off last line do not count); without a TRC
    // record, to its files' last change. Sessions marked earlier under their name at Start are renamed;
    // a session whose lock is held and one closed normally are not touched.
    void recoverInterruptedAtOpen() {
        QTemporaryDir root; QVERIFY(root.isValid());
        const QDateTime start(QDate(1899, 12, 30).addDays(46365), QTime(12, 0)); // local, as $STARTTIME
        const auto folder = [&](const QString& name, int sequence, const QDateTime& localStart) {
            const QString path = QDir(root.path()).filePath(name);
            if (!QDir().mkpath(path)) return QJsonObject();
            QJsonObject o = recoverable(path);
            o["session_id"] = "20261209T040000000-" + QUuid::createUuid().toString(QUuid::WithoutBraces);
            o["session_folder_at_start"] = name; o["capture_sequence"] = sequence;
            o["capture_started_local"] = CaptureNaming::localIso(localStart);
            o["started_utc"] = localStart.toUTC().toString(Qt::ISODateWithMs);
            o["js_logic_versions"] = QJsonArray{"1.2.0"};
            return o;
        };
        // Traced send session: volume 3 has no record yet, volume 2 ends with a cut-off line.
        const QString traced = QDir(root.path()).filePath("20261209_12-00-00_send_S03");
        auto a = folder(QFileInfo(traced).fileName(), 3, start);
        a["capture_scenario"] = "Idle 750"; a["trace_filename_prefix"] = "x_Idle_750_";
        QVERIFY(metadata(traced, a));
        writeFile(QDir(traced).filePath("x_Idle_750_PCAN_USBBUS1_1.trc"), trcHeader("46365.5") + trcRecord(1, 30000.0));
        writeFile(QDir(traced).filePath("x_Idle_750_PCAN_USBBUS1_2.trc"),
                  trcHeader("46365.5") + trcRecord(2, 40000.0) + trcRecord(3, 65432.1) + trcRecord(4, 99999.0).left(15));
        writeFile(QDir(traced).filePath("x_Idle_750_PCAN_USBBUS1_3.trc"), trcHeader("46365.5"));
        // Trace-off listen session: no TRC; its files last changed 12 s after Start.
        const QDateTime start2 = start.addSecs(3600);
        const QString live = QDir(root.path()).filePath("20261209_13-00-00_listen_S04");
        QVERIFY(metadata(live, folder(QFileInfo(live).fileName(), 4, start2)));
        writeFile(QDir(live).filePath("health.jsonl"), "{}\n");
        for (const QString& name : {QStringLiteral("health.jsonl"), QStringLiteral("session.json")}) {
            QFile f(QDir(live).filePath(name)); QVERIFY(f.open(QIODevice::ReadWrite));
            QVERIFY(f.setFileTime(start2.addSecs(name == "health.jsonl" ? 12 : 1), QFileDevice::FileModificationTime));
        }
        // Marked earlier by a session's diagnostics thread, still under its name at Start.
        const QString marked = QDir(root.path()).filePath("20261209_14-00-00_listen_S05");
        auto m = folder(QFileInfo(marked).fileName(), 5, start.addSecs(7200));
        m["interrupted"] = true; m["recovery_status"] = "recovered_interrupted"; m["trace_filename_prefix"] = "";
        m["capture_scenario"] = "";
        QVERIFY(metadata(marked, m));
        writeFile(QDir(marked).filePath("PCAN_USBBUS1_1.trc"), trcHeader("46365.5") + trcRecord(1, 7205000.0));
        // Held by a running session, and closed normally: not touched.
        const QString held = QDir(root.path()).filePath("20261209_15-00-00_listen_S06");
        QVERIFY(metadata(held, folder(QFileInfo(held).fileName(), 6, start.addSecs(10800))));
        QLockFile lock(QDir(held).filePath("active.lock")); QVERIFY(lock.tryLock(0));
        const QString closed = QDir(root.path()).filePath("20261209_16-00-00_listen_S07");
        auto c = folder(QFileInfo(closed).fileName(), 7, start.addSecs(14400)); c["closed_normally"] = true;
        QVERIFY(metadata(closed, c));
        const QByteArray heldBefore = contents(QDir(held).filePath("session.json")),
                         closedBefore = contents(QDir(closed).filePath("session.json"));

        QStringList errors;
        const QStringList renamed = PcanDiagnostics::recoverInterrupted(root.path(), &errors);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join('\n')));
        const QString tracedNow = QDir(root.path()).filePath(
            CaptureNaming::finalName(start, "Idle 750", {"1.2.0"}, true, 3, 65432));
        const QString liveNow = QDir(root.path()).filePath(CaptureNaming::finalName(start2, {}, {"1.2.0"}, false, 4, 12000));
        const QString markedNow = QDir(root.path()).filePath(CaptureNaming::finalName(start.addSecs(7200), {}, {"1.2.0"}, false, 5, 5000));
        QCOMPARE(renamed, (QStringList{tracedNow, liveNow, markedNow}));
        QVERIFY2(tracedNow.endsWith("_Idle_750_jsv1.2_send_S03_65s"), qPrintable(tracedNow));
        QVERIFY(!QFileInfo::exists(traced) && !QFileInfo::exists(live) && !QFileInfo::exists(marked));
        const auto t = QJsonDocument::fromJson(contents(QDir(tracedNow).filePath("session.json"))).object();
        QVERIFY(t["interrupted"].toBool()); QVERIFY(!t["closed_normally"].toBool()); QVERIFY(!t.contains("ended_utc"));
        QCOMPARE(t["recovery_status"].toString(), QString("recovered_interrupted"));
        QCOMPARE(t["recovered_duration_s"].toInteger(), 65);
        QCOMPARE(t["recovered_duration_from"].toString(), QString("last TRC record"));
        QCOMPARE(t["original_field"].toString(), QString("preserve"));
        QVERIFY(!QFileInfo::exists(QDir(tracedNow).filePath("active.lock")));
        const auto l = QJsonDocument::fromJson(contents(QDir(liveNow).filePath("session.json"))).object();
        QCOMPARE(l["recovered_duration_s"].toInteger(), 12);
        QCOMPARE(l["recovered_duration_from"].toString(), QString("last file change (no TRC record)"));
        const auto k = QJsonDocument::fromJson(contents(QDir(markedNow).filePath("session.json"))).object();
        QCOMPARE(k["recovered_duration_s"].toInteger(), 5);
        QCOMPARE(contents(QDir(held).filePath("session.json")), heldBefore);
        QCOMPARE(contents(QDir(closed).filePath("session.json")), closedBefore);
        QVERIFY(contents(QDir(root.path()).filePath("capture-sessions.log")).contains("interrupted session marked and renamed"));
        // Once only: nothing left to recover.
        QVERIFY(PcanDiagnostics::recoverInterrupted(root.path(), &errors).isEmpty()); QVERIFY(errors.isEmpty());
        lock.unlock();
        // The Capture Result panel does it as it opens and lists the folder under its new name.
        QVERIFY(PcanDiagnostics::recoverInterrupted(root.path()).size() == 1); // the one the lock held
        const QString crash = QDir(root.path()).filePath("20261209_17-00-00_listen_S08");
        QVERIFY(metadata(crash, folder(QFileInfo(crash).fileName(), 8, start.addSecs(18000))));
        writeFile(QDir(crash).filePath("PCAN_USBBUS1_1.trc"), trcHeader("46365.5") + trcRecord(1, 18007000.0));
        const QString crashNow = QDir(root.path()).filePath(CaptureNaming::finalName(start.addSecs(18000), {}, {"1.2.0"}, false, 8, 7000));
        const RootGuard guard(root.path());
        CaptureSessionsPanel panel;
        QTRY_VERIFY_WITH_TIMEOUT(panel.sessions().contains(QDir::cleanPath(crashNow)), 5000);
    }
    void diagnosticsRecoverySkipsLinks() {
        QTemporaryDir root, outside;
        const auto target=sessionPath(outside.path()), scanner=sessionPath(root.path());
        QVERIFY(metadata(target,recoverable(target))); const auto file=QDir(target).filePath("session.json");
        const auto before=contents(file); auto state=std::make_shared<PcanHealth::State>();
        PcanDiagnostics d(scanner,{},state,[] { return 0; },3);
        const auto link=QDir(root.path()).filePath(QFileInfo(target).fileName());
#ifdef Q_OS_WIN
        QCOMPARE(QProcess::execute("cmd.exe",{"/C","mklink","/D",QDir::toNativeSeparators(link),QDir::toNativeSeparators(target)}),0);
#else
        QVERIFY(QFile::link(target,link));
#endif
        QVERIFY(QFileInfo(link).isSymbolicLink()); QVERIFY(!d.recoverSession(QFileInfo(link))); QCOMPARE(contents(file),before);
#ifdef Q_OS_WIN
        const auto target2=sessionPath(outside.path()); QVERIFY(metadata(target2,recoverable(target2)));
        const auto file2=QDir(target2).filePath("session.json"); const auto before2=contents(file2);
        const auto junction=QDir(root.path()).filePath(QFileInfo(target2).fileName());
        QCOMPARE(QProcess::execute("cmd.exe",{"/C","mklink","/J",QDir::toNativeSeparators(junction),QDir::toNativeSeparators(target2)}),0);
        QVERIFY(QFileInfo(junction).isJunction()); QVERIFY(!d.recoverSession(QFileInfo(junction))); QCOMPARE(contents(file2),before2);
#endif
    }
    void diagnosticsEndReason_data() {
        QTest::addColumn<QString>("fault"); QTest::addColumn<QString>("reason");
        QTest::newRow("normal")<<QString("none")<<QString("normal_stop");
        QTest::newRow("startup")<<QString("startup")<<QString("startup_failure");
        QTest::newRow("capture")<<QString("capture")<<QString("capture_failure");
        QTest::newRow("release")<<QString("release")<<QString("resource_release_unknown");
        QTest::newRow("diagnostic-unavailable")<<QString("diagnostics")<<QString("normal_stop");
    }
    void diagnosticsEndReason() {
        QFETCH(QString,fault); QFETCH(QString,reason); QTemporaryDir dir; auto api=std::make_shared<FakeApi>();
        if(fault=="startup") api->loadOK=false;
        PCANBasicConnection c("PCAN_USBBUS1",500000,dir.path(),api,4);
        if(fault=="diagnostics") c.mDiagnosticSink=[](const QString&)->std::unique_ptr<QIODevice>{return {};};
        c.start();
        worker(c,[&] {
            if(fault=="capture") { api->readHook=[] { QThread::msleep(50); }; FakeApi::Record r; r.result=PCAN_ERROR_ILLHW; api->records.push_back(r); c.drain(); }
            if(fault=="release") api->uninitResult=PCAN_ERROR_ILLHW;
        });
        c.stop(); const auto stoppedAt=PcanHealth::nowMs();
        QVERIFY(c.mDiagnostics->wait(2000));
        const auto file=QDir(c.sessionDirectory()).filePath("session.json");
        const auto final=QJsonDocument::fromJson(contents(file)).object();
        QCOMPARE(final["end_reason"].toString(),reason);
        if(fault=="capture") QVERIFY(final["final_state"].toObject()["max_drain_ms"].toInteger()>=50);
        QVERIFY(!final["ended_utc"].toString().isEmpty()); QVERIFY(final["ended_mono_ms"].toInteger()<=stoppedAt);
        const auto end=final["ended_utc"]; c.stop();
        QCOMPARE(QJsonDocument::fromJson(contents(file)).object()["ended_utc"],end);
        if(fault=="release") worker(c,[&] { api->uninitResult=PCAN_ERROR_OK; c.retryResourceRelease(); });
        QVERIFY(c.prepareForDestruction());
    }
    void stopTraceConfirmation_data() {
        QTest::addColumn<QString>("fault"); QTest::addColumn<bool>("queued");
        for (const auto* fault: {"none","set","get","on"})
            for(bool queued: {false,true})
                QTest::newRow(qPrintable(QString(fault)+(queued?"-queued":"-sync"))) << QString(fault) << queued;
    }
    void stopTraceConfirmation() {
        QFETCH(QString,fault); QFETCH(bool,queued); QTemporaryDir dir; auto api=std::make_shared<FakeApi>();
        PCANBasicConnection c("PCAN_USBBUS1",500000,dir.path(),api); c.start();
        worker(c,[&] {
            if(fault=="set") api->failSet=PCAN_TRACE_STATUS;
            if(fault=="get") api->failGet=PCAN_TRACE_STATUS;
            if(fault=="on") api->traceStaysOn=true;
        });
        const bool good=fault=="none";
        if(queued) {
            QVERIFY(c.requestCaptureStop()); QTRY_VERIFY_WITH_TIMEOUT(!c.captureControlState().stopInFlight,3000);
        } else QCOMPARE(c.stopCapture(),good);
        const auto state=c.captureControlState();
        QVERIFY(state.deviceReleased); QVERIFY(state.diagnosticsComplete);
        QCOMPARE(state.stopPending,!good); QCOMPARE(state.namingComplete,good);
        QCOMPARE(state.traceClosure,good ? CANConnection::TraceClosure::ConfirmedOff :
            fault=="on" ? CANConnection::TraceClosure::Active : CANConnection::TraceClosure::Unknown);
        QCOMPARE(startAndWait(c,"next"),good); QCOMPARE(api->initializes.load(),good ? 2 : 1);
        if(good) QVERIFY(c.stopCapture());
        QVERIFY(!api->wrongThread.load());
    }
    void traceRetryWhileReleaseUnknown() {
        QTemporaryDir dir; auto api=std::make_shared<FakeApi>();
        PCANBasicConnection c("PCAN_USBBUS1",500000,dir.path(),api); c.start();
        worker(c,[&] { api->failSet=PCAN_TRACE_STATUS; api->uninitResult=PCAN_ERROR_ILLHW; });
        QVERIFY(c.requestCaptureStop()); QTRY_VERIFY_WITH_TIMEOUT(!c.captureControlState().stopInFlight,3000);
        QVERIFY(c.captureControlState().stopPending); QVERIFY(!c.captureControlState().deviceReleased);
        QCOMPARE(c.captureControlState().traceClosure,CANConnection::TraceClosure::Unknown);
        worker(c,[&] { api->failSet=-1; api->uninitResult=PCAN_ERROR_OK; });
        QVERIFY(c.requestCaptureStop()); QTRY_VERIFY_WITH_TIMEOUT(!c.captureControlState().stopInFlight,3000);
        QVERIFY(!c.captureControlState().stopPending); QVERIFY(c.captureControlState().deviceReleased);
        QCOMPARE(c.captureControlState().traceClosure,CANConnection::TraceClosure::ConfirmedOff);
        QVERIFY(startAndWait(c,"retry")); QVERIFY(c.stopCapture()); QVERIFY(!api->wrongThread.load());
    }
    void traceRetryPersistsFinalEvidence() {
        QTemporaryDir dir; auto api=std::make_shared<FakeApi>();
        PCANBasicConnection c("PCAN_USBBUS1",500000,dir.path(),api); c.start();
        const auto session=c.sessionDirectory();
        worker(c,[&] { api->failSet=PCAN_TRACE_STATUS; api->uninitResult=PCAN_ERROR_ILLHW; });
        QVERIFY(c.requestCaptureStop()); QTRY_VERIFY_WITH_TIMEOUT(!c.captureControlState().stopInFlight,3000);
        const auto first=QJsonDocument::fromJson(journal(c)).object();
        QVERIFY(first["final_state"].toObject()["resource_release_unknown"].toBool());
        QCOMPARE(first["trace_final"].toObject()["state"].toString(),QString("unknown"));
        const auto healthBefore=contents(QDir(session).filePath("health.jsonl"));
        worker(c,[&] { api->failSet=-1; api->uninitResult=PCAN_ERROR_OK; });
        QVERIFY(c.requestCaptureStop()); QTRY_VERIFY_WITH_TIMEOUT(!c.captureControlState().stopInFlight,3000);
        const auto final=QJsonDocument::fromJson(journal(c)).object();
        QVERIFY(!final["final_state"].toObject()["resource_release_unknown"].toBool());
        QCOMPARE(final["trace_final"].toObject()["state"].toString(),QString("confirmed_off"));
        QCOMPARE(final["first_end_evidence"],first["first_end_evidence"]);
        QVERIFY(final["first_end_evidence"].toObject()["resource_release_unknown"].toBool());
        QCOMPARE(final["first_end_evidence"].toObject()["trace_final"].toObject()["state"].toString(),QString("unknown"));
        QVERIFY(!final["first_end_evidence"].toObject()["last_failure"].toString().isEmpty());
        QCOMPARE(final["ended_utc"],first["ended_utc"]);
        QCOMPARE(final["end_reason"],first["end_reason"]);
        QCOMPARE(contents(QDir(renamed(session)).filePath("health.jsonl")),healthBefore);
        QVERIFY(final["final_state"].toObject()["capture_failure"].toBool());
        QVERIFY(c.prepareForDestruction()); QVERIFY(!api->wrongThread.load());
    }
    void diagnosticsFinalRefreshFailureRetainsOriginal() {
        QTemporaryDir dir; auto state=std::make_shared<PcanHealth::State>();
        PcanDiagnostics d(dir.path(),{},state,[] { return 0; },3);
        d.start(); QVERIFY(d.waitUntilReady(1000)==PcanDiagnostics::Startup::Ready);
        d.requestStop(); QVERIFY(d.wait(2000));
        const auto metadata=QDir(dir.path()).filePath("session.json");
        const auto before=contents(metadata);
        QLockFile blocker(QDir(dir.path()).filePath("active.lock")); blocker.setStaleLockTime(0);
        QVERIFY(blocker.tryLock(0)); ++state->finalRevision;
        QVERIFY(d.refreshFinalState()); QVERIFY(d.wait(2000));
        QCOMPARE(contents(metadata),before); QVERIFY(state->incomplete); QVERIFY(state->writeErrors>0);
        blocker.unlock(); state->releaseUnknown=true; ++state->finalRevision;
        QVERIFY(d.refreshFinalState()); QVERIFY(d.wait(2000));
        const auto final=QJsonDocument::fromJson(contents(metadata)).object();
        QVERIFY(final["final_state"].toObject()["resource_release_unknown"].toBool());
        QVERIFY(final["diagnostic_incomplete"].toBool());
    }
    void shutdownFileFailureStillRequiresSafeOwnership_data() {
        QTest::addColumn<bool>("blockedDiagnostics");
        QTest::newRow("release-unknown")<<false;
        QTest::newRow("diagnostics-blocked")<<true;
    }
    void shutdownFileFailureStillRequiresSafeOwnership() {
        QFETCH(bool,blockedDiagnostics); QTemporaryDir dir; auto api=std::make_shared<FakeApi>();
        api->traceOutputEnabled=false; api->data(1);
        PCANBasicConnection c("PCAN_USBBUS1",500000,dir.path(),api);
        QSemaphore entered,resume;
        if (blockedDiagnostics) c.mDiagnosticSink=[&](const QString& path)->std::unique_ptr<QIODevice> {
            return std::make_unique<DiagnosticSink>(path,false,&entered,&resume);
        };
        auto cleanup=qScopeGuard([&] {
            resume.release();
            QTest::qWaitFor([&] { return !c.captureControlState().stopInFlight; },4000);
            worker(c,[&] { api->uninitResult=PCAN_ERROR_OK; });
            if (!c.captureControlState().retirementReady) {
                c.requestCaptureShutdownWithFileFailure();
                QTest::qWaitFor([&] { return c.captureControlState().retirementReady; },4000);
            }
        });
        c.start();
        if (blockedDiagnostics) QVERIFY(entered.tryAcquire(1,1000));
        else worker(c,[&] { api->uninitResult=PCAN_ERROR_ILLHW; });
        QVERIFY(c.requestCaptureShutdownWithFileFailure());
        QTRY_VERIFY_WITH_TIMEOUT(!c.captureControlState().stopInFlight,4000);
        QVERIFY(!c.captureControlState().retirementReady); QVERIFY(!c.startCapture("unsafe"));
        if (blockedDiagnostics) { QVERIFY(c.captureControlState().deviceReleased); QVERIFY(!c.captureControlState().diagnosticsComplete); }
        else { QVERIFY(c.resourceReleaseUnknown()); QVERIFY(!c.mHealth->traceFilesAbandoned.load()); }
        resume.release(); worker(c,[&] { api->uninitResult=PCAN_ERROR_OK; });
        QVERIFY(c.requestCaptureShutdownWithFileFailure());
        QTRY_VERIFY_WITH_TIMEOUT(c.captureControlState().retirementReady,4000);
        QVERIFY(c.captureControlState().namingPending); QVERIFY(c.hasCaptureFailure());
        QVERIFY(!QFile::exists(QDir(c.sessionDirectory()).filePath("PCAN_USBBUS1.trc")));
        QVERIFY(!api->wrongThread.load());
    }
    void guiLifecycleSlowDiagnostics() {
        QTemporaryDir dir; auto api=std::make_shared<FakeApi>();
        ConnectionWindow window; window.rxBroadcastGVRET->close(); window.rxBroadcastKayak->close();
        auto* c=new PCANBasicConnection("PCAN_USBBUS1",500000,dir.path(),api);
        QSemaphore entered,resume;
        c->mDiagnosticSink=[&](const QString& path)->std::unique_ptr<QIODevice> {
            return std::make_unique<DiagnosticSink>(path,false,&entered,&resume);
        };
        window.connModel->add(c); window.ui->tableConnections->selectRow(0);
        QPointer<PCANBasicConnection> old=c;
        auto cleanup=qScopeGuard([&] {
            resume.release();
            if(old) QTRY_VERIFY_WITH_TIMEOUT(!old->captureControlState().stopInFlight,4000);
            clearConnections(window);
        });
        c->start(); QVERIFY(entered.tryAcquire(1,1000));
        QElapsedTimer latency; latency.start(); window.handleRemoveConn(); QVERIFY(latency.elapsed()<250);
        QTRY_VERIFY_WITH_TIMEOUT(c->captureControlState().deviceReleased,1000);
        QVERIFY(c->captureControlState().stopInFlight); QVERIFY(old);
        QTRY_VERIFY_WITH_TIMEOUT(!c->captureControlState().stopInFlight,3500);
        QTRY_VERIFY_WITH_TIMEOUT(window.mPendingCaptureActions.isEmpty(),1000);
        QVERIFY(old); QVERIFY(c->captureControlState().stopPending); QVERIFY(!c->mRetired);
        QCOMPARE(c->captureControlState().stopRequest,quint64(1)); // no automatic SDK retry
        resume.release(); QTRY_VERIFY_WITH_TIMEOUT(c->mDiagnostics->isFinished(),1500);
        window.handleRemoveConn(); QTRY_VERIFY_WITH_TIMEOUT(old.isNull(),3000);
        QCOMPARE(api->uninitializes.load(),1); QVERIFY(!api->wrongThread.load());
    }
    void guiLifecycleBlocked_data() {
        QTest::addColumn<QString>("action"); QTest::addColumn<bool>("read");
        for(const auto* action: {"remove","reset","destructor"})
            for(bool read: {true,false})
                QTest::newRow(qPrintable(QString(action)+(read?"-read":"-uninit"))) << QString(action) << read;
    }
    void guiLifecycleBlocked() {
        QFETCH(QString,action); QFETCH(bool,read);
        QTemporaryDir dir; guiCaptureRoot=dir.path(); guiApis.clear();
        guiApiFactory=[] { return std::make_shared<FakeApi>(); };
        auto* window=new ConnectionWindow; window->rxBroadcastGVRET->close(); window->rxBroadcastKayak->close();
        auto* c=static_cast<PCANBasicConnection*>(window->create(CANCon::PCAN_BASIC,"PCAN_USBBUS1",{},0,500000,false,0,true,true));
        QVERIFY(c); window->connModel->add(c); window->ui->tableConnections->selectRow(0);
        auto api=guiApis.first(); QPointer<PCANBasicConnection> old=c;
        QPointer<QThread> oldWorker=c->thread(); QSemaphore entered,resume;
        std::atomic<bool> first{true};
        auto block=[&] { if(first.exchange(false)) { entered.release(); resume.acquire(); } };
        auto cleanup=qScopeGuard([&] {
            resume.release();
            if(old) QTRY_VERIFY_WITH_TIMEOUT(!old->captureControlState().stopInFlight,4000);
            if(window) { clearConnections(*window); delete window; }
            if(old) {
                auto* manager=CANConManager::getInstance(); manager->remove(old); delete old.data();
            }
            guiApiFactory={}; guiApis.clear(); guiCaptureRoot.clear();
        });
        if(read) {
            QMetaObject::invokeMethod(c,[&] { api->readHook=block; c->drain(); },Qt::QueuedConnection);
            QVERIFY(entered.tryAcquire(1,1000));
        } else worker(*c,[&] { api->uninitializeHook=block; });
        QElapsedTimer latency; latency.start();
        if(action=="remove") window->handleRemoveConn();
        else if(action=="reset") window->handleResetConn();
        else { delete window; window=nullptr; }
        QVERIFY(latency.elapsed()<250); QVERIFY(old); QVERIFY(oldWorker);
        if(!read) QVERIFY(entered.tryAcquire(1,1000));
        QVERIFY(old->captureControlState().stopInFlight); QVERIFY(!old->captureControlState().retirementReady);
        QVERIFY(!old->requestCaptureStop()); QVERIFY(!old->startCapture("forbidden"));
        int ticks=0; QTimer timer; connect(&timer,&QTimer::timeout,this,[&] { ++ticks; }); timer.start(20);
        QTRY_VERIFY_WITH_TIMEOUT(ticks>=5,500);
        resume.release();
        if(action=="destructor") {
            QTRY_VERIFY_WITH_TIMEOUT(old->captureControlState().retirementReady,3000);
            ConnectionWindow owner; owner.rxBroadcastGVRET->close(); owner.rxBroadcastKayak->close();
            owner.ui->tableConnections->selectRow(0); removeConnection(owner);
        } else QTRY_VERIFY_WITH_TIMEOUT(old.isNull(),3000);
        QCoreApplication::sendPostedEvents(nullptr,QEvent::DeferredDelete);
        QVERIFY(old.isNull()); QVERIFY(oldWorker.isNull()); QCOMPARE(api->uninitializes.load(),1);
        QVERIFY(!api->wrongThread.load());
        if(action=="reset") QCOMPARE(guiApis.size(),2);
    }
    void failedStartDoesNotReportPreviousSession() {
        // Issue #2: a new Start that cannot create its own session folder reports no folder,
        // never the previous session's; the previous session's files stay where they were.
        QTemporaryDir dir; QVERIFY(dir.isValid()); auto api=std::make_shared<FakeApi>();
        PCANBasicConnection c("PCAN_USBBUS1",500000,dir.path(),api);
        QVERIFY(startAndWait(c,"first")); QVERIFY(c.stopCapture());
        const QString first=c.sessionDirectory(); QVERIFY(!first.isEmpty());
        QCOMPARE(c.captureControlState().directory,first);
        const QByteArray firstJournal=contents(QDir(first).filePath("session.json")); QVERIFY(!firstJournal.isEmpty());
        // A plain file where the capture root should be: the new session folder cannot be made.
        const QString blocker=QDir(dir.path()).filePath("not-a-folder");
        { QFile f(blocker); QVERIFY(f.open(QIODevice::WriteOnly)); }
        worker(c,[&] { c.mCaptureRoot=blocker; });
        QVERIFY(c.startCapture("second"));
        QTRY_VERIFY_WITH_TIMEOUT(!c.captureControlState().startInFlight,4000);
        auto state=c.captureControlState();
        QVERIFY(!state.startSucceeded); QCOMPARE(state.startCompleted,state.startRequest);
        QVERIFY(state.failed); QVERIFY(state.directory.isEmpty()); QVERIFY(c.sessionDirectory().isEmpty());
        QCOMPARE(api->initializes.load(),1); // the failed attempt never reached the SDK
        QCOMPARE(contents(QDir(first).filePath("session.json")),firstJournal);
        // The next Start that works reports its own new folder.
        worker(c,[&] { c.mCaptureRoot=dir.path(); });
        QVERIFY(startAndWait(c,"third"));
        const QString third=c.sessionDirectory();
        QVERIFY(!third.isEmpty()); QVERIFY(third!=first); QCOMPARE(c.captureControlState().directory,third);
        // Issue #4 7540360218: a Start that never got a folder takes no session number.
        QCOMPARE(QJsonDocument::fromJson(contents(QDir(third).filePath("session.json"))).object()["capture_sequence"].toInt(),
                 QJsonDocument::fromJson(firstJournal).object()["capture_sequence"].toInt()+1);
        QVERIFY(c.stopCapture()); QVERIFY(QDir(first).exists()); QVERIFY(!api->wrongThread.load());
    }
    // ---- Issue #4 7540360218: session folders are named
    // <local yyyyMMdd_HH-mm-ss>_<scenario>_<send|listen>_S<nn>_<seconds>s (capturenaming.h).
    // Where a session folder known by its name at Start is now (renamed after Stop).
    static QString renamed(const QString& atStart) { return CaptureNaming::currentPath(atStart); }
    static QJsonObject sessionJson(const QString& folder) {
        return QJsonDocument::fromJson(contents(QDir(folder).filePath("session.json"))).object();
    }
    static void restartSessionNumbers() { // as a program just started
        QMutexLocker lock(&CaptureNaming::state().mutex);
        CaptureNaming::state().lastSequence=0;
    }
    // The first Start and every later Start/Stop of a run give the same files and the same naming;
    // the number counts the sessions since the program started. Each way a session ends renames it:
    // synchronous Stop, the main window's Stop request, the connection removed while capturing.
    void sessionFolderNames() {
        QTemporaryDir dir; QVERIFY(dir.isValid());
        restartSessionNumbers();
        auto api=std::make_shared<FakeApi>(); api->continuousData=true; // a TRC file in every session
        PCANBasicConnection c("PCAN_USBBUS1",500000,dir.path(),api);
        // CI #262 (50053638672) once saw the first Stop return false, which never happened locally
        // in 40 runs: a failing Stop says why (each refusal emits error()).
        QMutex errorsMutex; QStringList errors;
        QObject::connect(&c,&CANConnection::error,[&](const QString& m) { QMutexLocker l(&errorsMutex); errors<<m; });
        const auto why=[&] { QMutexLocker l(&errorsMutex); return errors.isEmpty() ? QStringLiteral("no error() emitted") : errors.join(" | "); };
        QString appStarted;
        QList<QStringList> layouts;
        for (int i=1;i<=3;++i) {
            QElapsedTimer elapsed; elapsed.start();
            QVERIFY(startAndWait(c,"  Cruise restart  both "));
            const QString atStart=c.sessionDirectory(), startName=QFileInfo(atStart).fileName();
            QVERIFY2(QRegularExpression(QStringLiteral("^\\d{8}_\\d{2}-\\d{2}-\\d{2}_listen_S0%1$").arg(i)).match(startName).hasMatch(),
                     qPrintable(startName));
            QCOMPARE(c.captureControlState().directory,atStart);
            QVERIFY(CaptureNaming::renamePending(atStart));
            QTest::qWait(i==2 ? 1700 : 300);
            if (i==1) QVERIFY2(c.stopCapture(),qPrintable(why()));
            else if (i==2) {
                QVERIFY2(c.requestCaptureStop(),qPrintable(why()));
                QTRY_VERIFY2_WITH_TIMEOUT(!c.captureControlState().stopInFlight,qPrintable(why()),6000);
            } else QVERIFY2(c.prepareForDestruction(),qPrintable(why()));
            const qint64 ms=elapsed.elapsed();
            bool pending=true;
            const QString folder=CaptureNaming::currentPath(atStart,&pending), name=QFileInfo(folder).fileName();
            QVERIFY(!pending); QVERIFY(!QFileInfo::exists(atStart)); QVERIFY(QFileInfo(folder).isDir());
            if (i<3) {
                QCOMPARE(c.sessionDirectory(),folder);
                const auto state=c.captureControlState();
                QCOMPARE(state.directory,folder); QVERIFY(state.namingComplete); QVERIFY(!state.stopPending);
            }
            const auto o=sessionJson(folder);
            QCOMPARE(o["capture_sequence"].toInt(),i);
            QCOMPARE(o["session_folder_at_start"].toString(),startName);
            if (i==1) appStarted=o["app_started_utc"].toString();
            QVERIFY(QDateTime::fromString(appStarted,Qt::ISODateWithMs).isValid());
            QCOMPARE(o["app_started_utc"].toString(),appStarted); // one run, one start time
            const auto m=QRegularExpression(QStringLiteral("^(\\d{8}_\\d{2}-\\d{2}-\\d{2})_Cruise_restart_both_listen_S(\\d{2})_(\\d+)s$")).match(name);
            QVERIFY2(m.hasMatch(),qPrintable(name));
            QCOMPARE(m.captured(1),QDateTime::fromString(o["started_utc"].toString(),Qt::ISODateWithMs).toLocalTime().toString("yyyyMMdd_HH-mm-ss"));
            QCOMPARE(m.captured(2).toInt(),i);
            const qint64 seconds=m.captured(3).toLongLong(); // the session's own duration, within the measured interval
            QVERIFY2(seconds*1000<=ms+500 && seconds*1000>=ms-1500,qPrintable(QString("%1 s, measured %2 ms").arg(seconds).arg(ms)));
            // Issue #16: session.json has the start and end (local, with the offset), the duration the
            // name gives, and the JS Logic versions run (none here).
            QCOMPARE(o["capture_duration_s"].toInteger(),seconds);
            QCOMPARE(CaptureNaming::durationSeconds(o["capture_duration_ms"].toInteger(-1)),seconds);
            QCOMPARE(o["capture_duration_ms"].toInteger(),o["ended_mono_ms"].toInteger()-o["started_mono_ms"].toInteger());
            const QDateTime startedLocal=QDateTime::fromString(o["capture_started_local"].toString(),Qt::ISODateWithMs),
                            endedLocal=QDateTime::fromString(o["capture_ended_local"].toString(),Qt::ISODateWithMs);
            QCOMPARE(startedLocal,QDateTime::fromString(o["started_utc"].toString(),Qt::ISODateWithMs));
            QCOMPARE(endedLocal,QDateTime::fromString(o["ended_utc"].toString(),Qt::ISODateWithMs));
            QCOMPARE(startedLocal.offsetFromUtc(),startedLocal.toLocalTime().offsetFromUtc());
            QCOMPARE(startedLocal.toLocalTime().toString("yyyyMMdd_HH-mm-ss"),m.captured(1));
            QVERIFY(o["js_logic_versions"].isArray()); QVERIFY(o["js_logic_versions"].toArray().isEmpty());
            QVERIFY(!name.contains("jsv"));
            const QString uuid=o["session_id"].toString().right(36);
            QVERIFY(!QUuid(uuid).isNull()); QVERIFY(!name.contains(uuid)); // the UUID stays inside
            QVERIFY(!QFile::exists(QDir(folder).filePath("active.lock")));
            QVERIFY(o["closed_normally"].toBool());
            QStringList files=QDir(folder).entryList(QDir::Files,QDir::Name);
            const QString prefix=o["trace_filename_prefix"].toString();
            QVERIFY(prefix.startsWith(o["session_id"].toString().section('-',0,0)+"_Cruise restart both_"));
            QVERIFY2(files.contains(prefix+"PCAN_USBBUS1.trc"),qPrintable(files.join(", ")));
            files.replaceInStrings(prefix,"<prefix>");
            layouts<<files;
            QCOMPARE(layouts.last(),layouts.first()); // the same files as the first session
        }
        // A restarted program counts from S01 again; a name in use beside it is never shared.
        restartSessionNumbers();
        auto api2=std::make_shared<FakeApi>();
        PCANBasicConnection d("PCAN_USBBUS1",500000,dir.path(),api2);
        QVERIFY(startAndWait(d,"Cruise restart both"));
        QCOMPARE(sessionJson(d.sessionDirectory())["capture_sequence"].toInt(),1);
        QVERIFY(d.stopCapture());
        QVERIFY2(QFileInfo(d.sessionDirectory()).fileName().contains("_Cruise_restart_both_listen_S01_"),qPrintable(d.sessionDirectory()));
        QVERIFY(d.prepareForDestruction());
    }
    // Issue #16: <time>_<Vehicle State>_jsv<version>_<send|listen>_S<nn>_<seconds>s. The JS part
    // leaves out only a .0 patch; a session no logic ran in has none, one with two logic versions both.
    // A name too long shortens only the Vehicle State, at a character boundary (to nothing if need be).
    // savvycan-cap#3 12:49 ("ack按钮加在 开始采集的下面？ 有ack 就ack"): with ACK checked a capture's PCAN
    // acknowledges (listen-only OFF before and after initialize) and can send nothing; its folder says
    // "ack" and its session.json pcan_acknowledges. Unchecked: listen-only, "listen". The AFM live input
    // stays listen-only whatever the choice.
    void ackCapture() {
        QTemporaryDir dir; QVERIFY(dir.isValid());
        auto api=std::make_shared<FakeApi>(); api->continuousData=true;
        PCANBasicConnection c("PCAN_USBBUS1",500000,dir.path(),api);
        c.setCaptureAcknowledges(true);
        QVERIFY(startAndWait(c,"KeyRun ack"));
        QString atStart=c.sessionDirectory();
        QVERIFY2(QRegularExpression(QStringLiteral("_ack_S\\d{2}$")).match(QFileInfo(atStart).fileName()).hasMatch(),qPrintable(atStart));
        QVERIFY(!api->listenBeforeInit);
        worker(c,[&] { QCOMPARE(api->values[PCAN_LISTEN_ONLY],DWORD(PCAN_PARAMETER_OFF)); });
        QVERIFY(c.submitFrame(canFrame(0x7E0,QByteArray::fromHex("0209025555555555"))).state!=TransmitState::Queued);
        QTest::qWait(300);
        QVERIFY(c.stopCapture());
        QString folder=CaptureNaming::currentPath(atStart);
        QVERIFY2(QFileInfo(folder).fileName().contains("_KeyRun_ack_ack_S"),qPrintable(folder));
        QJsonObject o=sessionJson(folder);
        QCOMPARE(o.value("pcan_acknowledges"),QJsonValue(true));
        QVERIFY2(o.value("mode").toString().contains("acknowledging"),qPrintable(o.value("mode").toString()));
        QVERIFY(contents(QDir(folder).filePath("events.txt")).contains("Classic CAN acknowledging (listen-only OFF, nothing sent)"));

        c.setCaptureAcknowledges(false);
        QVERIFY(startAndWait(c,"KeyRun"));
        atStart=c.sessionDirectory();
        QVERIFY2(QFileInfo(atStart).fileName().contains("_listen_S"),qPrintable(atStart));
        QVERIFY(api->listenBeforeInit);
        worker(c,[&] { QCOMPARE(api->values[PCAN_LISTEN_ONLY],DWORD(PCAN_PARAMETER_ON)); });
        QTest::qWait(300);
        QVERIFY(c.stopCapture());
        folder=CaptureNaming::currentPath(atStart);
        o=sessionJson(folder);
        QCOMPARE(o.value("pcan_acknowledges"),QJsonValue(false));
        QCOMPARE(o.value("mode"),QJsonValue("passive Classic CAN"));

        c.setCaptureAcknowledges(true);
        QVERIFY(liveStartAndWait(c));
        QVERIFY(api->listenBeforeInit);
        worker(c,[&] { QCOMPARE(api->values[PCAN_LISTEN_ONLY],DWORD(PCAN_PARAMETER_ON)); });
        QVERIFY(c.requestCaptureStop());
        QTRY_VERIFY_WITH_TIMEOUT(!c.captureControlState().stopInFlight,3000);
        QVERIFY(c.prepareForDestruction());
    }
    void sessionNameParts() {
        const QDateTime local(QDate(2026,12,9),QTime(11,44,25));
        QCOMPARE(CaptureNaming::finalName(local,"DoorUnlock KeyRun Idle",{"1.5.0"},true,1,120000),
                 QString("20261209_11-44-25_DoorUnlock_KeyRun_Idle_jsv1.5_send_S01_120s"));
        QCOMPARE(CaptureNaming::finalName(local,QStringLiteral("车门解锁 钥匙运行 怠速"),{"1.5.2"},false,2,7400),
                 QStringLiteral("20261209_11-44-25_车门解锁_钥匙运行_怠速_jsv1.5.2_listen_S02_7s"));
        QCOMPARE(CaptureNaming::finalName(local,"Idle",{},false,3,499),QString("20261209_11-44-25_Idle_listen_S03_0s"));
        // savvycan-cap#3: a capture with ACK checked.
        QCOMPARE(CaptureNaming::finalName(local,"Idle",{},false,3,499,CaptureNaming::kMaxNameUnits-CaptureNaming::kBesideTailUnits,{{},{},true}),
                 QString("20261209_11-44-25_Idle_ack_S03_0s"));
        QCOMPARE(CaptureNaming::startName(local,false,7,true),QString("20261209_11-44-25_ack_S07"));
        QCOMPARE(CaptureNaming::parseStart("20261209_11-44-25_Idle_ack_S03_0s"),local);
        QCOMPARE(CaptureNaming::parseStart("20261209_11-44-25_ack_S07-2"),local);
        QVERIFY(CaptureNaming::finalName(local,"Idle",{},true,3,499,CaptureNaming::kMaxNameUnits-CaptureNaming::kBesideTailUnits,{{},{},true}).endsWith("_send_S03_0s"));
        QCOMPARE(CaptureNaming::finalName(local,"",{"1.5.0"},true,4,1500),QString("20261209_11-44-25_jsv1.5_send_S04_2s"));
        QCOMPARE(CaptureNaming::finalName(local,"Idle",{"1.5.0","1.6.0","1.5.0"},true,5,1000),
                 QString("20261209_11-44-25_Idle_jsv1.5+1.6_send_S05_1s"));
        const QList<QPair<QString,QString>> versions{{"1.5.0","1.5"},{"2.0.0","2.0"},{"1.10.00","1.10"},{"1.5.2","1.5.2"},
                                                     {"1.5","1.5"},{"1.5.0.0","1.5.0.0"},{"1.5.","1.5."}};
        for (const auto& v : versions) QCOMPARE(CaptureNaming::logicVersionPart(v.first),v.second);
        // The sessions list and the old names still read them.
        for (const char* name : {"20261209_11-44-25_DoorUnlock_KeyRun_Idle_jsv1.5_send_S01_120s",
                                 "20261209_11-44-25_车门解锁_钥匙运行_怠速_jsv1.5.2_listen_S02_7s-2",
                                 "20261209_11-44-25_jsv1.5_send_S04_2s", "20261209_11-44-25_Cruise_restart_both_send_S01_120s",
                                 "20261209_11-44-25_Idle_disabler-Boost_jsv1.5_grp-Idle+Cylinders+Diag_send_S01_120s"})
            QCOMPARE(CaptureNaming::parseStart(QString::fromUtf8(name)),local);

        // The default limit: 255 less the ZIP's upload record beside the folder. Only the Vehicle
        // State is cut, never inside a character (here a surrogate pair).
        const int max=CaptureNaming::kMaxNameUnits-CaptureNaming::kBesideTailUnits;
        const QString car=QString::fromUtf8("\xF0\x9F\x9A\x97");
        QString cars; for (int i=0;i<150;++i) cars+=car;
        const QString cut=CaptureNaming::finalName(local,"ab"+cars,{"1.5.0"},true,1,120000);
        QCOMPARE(cut,QString("20261209_11-44-25_ab"+cars.left(2*96)+"_jsv1.5_send_S01_120s")); // 195 units left: 2 + 96 pairs
        QCOMPARE(cut.size(),max-1);
        const QString chinese=CaptureNaming::finalName(local,QString(300,QChar(0x95E8)),{"1.5.0"},false,2,7000);
        QCOMPARE(chinese,QString("20261209_11-44-25_"+QString(195,QChar(0x95E8))+"_jsv1.5_listen_S02_7s"));
        QCOMPARE(chinese.size(),max);
        QCOMPARE(CaptureNaming::finalName(local,"A B C",{},true,1,0,18+5+1+11),QString("20261209_11-44-25_A_B_C_send_S01_0s"));
        QCOMPARE(CaptureNaming::finalName(local,"A B C",{},true,1,0,18+2+1+11),QString("20261209_11-44-25_A_send_S01_0s")); // no _ left at the cut
        // The fixed parts alone too long: no Vehicle State, the rest as it is.
        QCOMPARE(CaptureNaming::finalName(local,"Idle",{"1.5.0"},true,1,120000,30),QString("20261209_11-44-25_jsv1.5_send_S01_120s"));
        // savvycan-cap#2: the AFM disabler before the JS part, the Send Logic groups on at any time
        // after it (grp-none: the logic has groups, all were off); a session without either has no
        // part. Where a limit needs it the groups give way after the Vehicle State.
        const auto changes=[](const QList<QStringList>& sets) {
            QJsonArray a; for (const QStringList& on : sets) a.append(QJsonObject{{"at","x"},{"on",QJsonArray::fromStringList(on)}});
            return a;
        };
        const int whole=CaptureNaming::kMaxNameUnits-CaptureNaming::kBesideTailUnits;
        QCOMPARE(CaptureNaming::finalName(local,"Idle",{"1.5.0"},true,1,120000,whole,{"Boost",changes({{"Idle","Cylinders"},{"Idle"},{"Idle","Diag"}})}),
                 QString("20261209_11-44-25_Idle_disabler-Boost_jsv1.5_grp-Idle+Cylinders+Diag_send_S01_120s"));
        QCOMPARE(CaptureNaming::finalName(local,"Idle",{"1.5.0"},true,1,1000,whole,{"None",changes({{}})}),
                 QString("20261209_11-44-25_Idle_disabler-None_jsv1.5_grp-none_send_S01_1s"));
        QCOMPARE(CaptureNaming::finalName(local,"Idle",{},false,2,1000,whole,{"UNKNOWN",{}}),QString("20261209_11-44-25_Idle_listen_S02_1s"));
        QCOMPARE(CaptureNaming::finalName(local,"",{},false,2,1000,whole,{"MaxCylinder",{}}),QString("20261209_11-44-25_disabler-MaxCylinder_listen_S02_1s"));
        const QJsonArray idleCyl=changes({{"Idle","Cylinders"}}); // grp-Idle+Cylinders: 18 units
        QCOMPARE(CaptureNaming::finalName(local,"A B C",{},true,1,0,18+5+1+18+1+11,{{},idleCyl}),QString("20261209_11-44-25_A_B_C_grp-Idle+Cylinders_send_S01_0s"));
        QCOMPARE(CaptureNaming::finalName(local,"A B C",{},true,1,0,18+18+1+11,{{},idleCyl}),QString("20261209_11-44-25_grp-Idle+Cylinders_send_S01_0s"));
        QCOMPARE(CaptureNaming::finalName(local,"A B C",{},true,1,0,18+8+1+11,{{},idleCyl}),QString("20261209_11-44-25_grp-Idle_send_S01_0s"));
        QCOMPARE(CaptureNaming::finalName(local,"A B C",{},true,1,0,18+11,{{},idleCyl}),QString("20261209_11-44-25_send_S01_0s"));

        // The limits a folder's name has in a root: 255 less the upload record beside it, and MAX_PATH
        // for its files (at least the session check's acceptance.json) and its ZIP's upload record.
        QCOMPARE(CaptureNaming::maxSessionName("C:/x",10,0),qMin(max,259-4-1-21));
        QCOMPARE(CaptureNaming::maxSessionName("C:/x",10,2),qMin(max,259-4-1-21)-2);
        const QString deep="C:/"+QString(197,'a');
        QCOMPARE(CaptureNaming::maxSessionName(deep,10,0),259-200-1-21);
        QCOMPARE(CaptureNaming::maxSessionName(deep,40,0),259-200-1-41);
        QCOMPARE(CaptureNaming::traceScenarioRoom("C:/x",QString(100,'n')),259-4-1-100-16-1-41);
        QCOMPARE(CaptureNaming::traceScenarioRoom(deep,QString(100,'n')),0);
    }
    // Issue #16: a session with a Vehicle State far too long for a name. Its folder (and so its ZIP
    // and R2 object) keeps the time, kind, number and duration and as much of the Vehicle State as the
    // limits leave: no file in it passes MAX_PATH, no name 255, and its ZIP and upload record fit
    // beside it. session.json keeps the whole Vehicle State. The TRC names keep the session ID and
    // what room is left of the Vehicle State after the folder's name.
    void sessionNameLongVehicleState() {
        QTemporaryDir dir; QVERIFY(dir.isValid());
        restartSessionNumbers();
        auto api=std::make_shared<FakeApi>(); api->continuousData=true; // a TRC file
        PCANBasicConnection c("PCAN_USBBUS1",500000,dir.path(),api);
        auto finish=qScopeGuard([&] { c.prepareForDestruction(); });
        const QString state=QStringList(60,QStringLiteral("车门解锁 钥匙运行 怠速")).join(' ');
        QVERIFY(state.size()>700);
        QVERIFY(startAndWait(c,state));
        const QString atStart=c.sessionDirectory();
        QVERIFY(QRegularExpression("^\\d{8}_\\d{2}-\\d{2}-\\d{2}_listen_S01$").match(QFileInfo(atStart).fileName()).hasMatch());
        QTest::qWait(300);
        QVERIFY(c.stopCapture());
        const QString folder=QDir(renamed(atStart)).absolutePath(), name=QFileInfo(folder).fileName();
        QVERIFY(folder!=QDir(atStart).absolutePath()); QVERIFY(QFileInfo(folder).isDir());
        const auto m=QRegularExpression("^(\\d{8}_\\d{2}-\\d{2}-\\d{2})_(.+)_listen_S01_(\\d+)s$").match(name);
        QVERIFY2(m.hasMatch(),qPrintable(name));
        const QString kept=m.captured(2);
        QVERIFY(CaptureNaming::scenarioPart(state).startsWith(kept)); QVERIFY(!kept.endsWith('_'));
        QVERIFY2(kept.size()>=20,qPrintable(name));
        const int limit=CaptureNaming::maxSessionName(QFileInfo(folder).absolutePath(),CaptureNaming::longestName(folder),0);
        QVERIFY2(name.size()<=limit && name.size()>=limit-1,qPrintable(QString("%1 of %2").arg(name.size()).arg(limit)));
        const int folderUnits=int(QDir::toNativeSeparators(folder).size());
        QVERIFY(name.size()+CaptureNaming::kBesideTailUnits<=CaptureNaming::kMaxNameUnits);
        QVERIFY(folderUnits+CaptureNaming::kBesideTailUnits<=CaptureNaming::kMaxPathUnits); // <name>_99.zip.r2upload.json
        const QStringList files=QDir(folder).entryList(QDir::Files);
        for (const QString& file : files) QVERIFY2(folderUnits+1+file.size()<=CaptureNaming::kMaxPathUnits,qPrintable(file));
        QVERIFY(folderUnits+1+CaptureNaming::kLateRecordUnits<=CaptureNaming::kMaxPathUnits); // acceptance.json, written later
        const auto o=sessionJson(folder);
        QCOMPARE(o["capture_scenario"].toString(),state);
        QCOMPARE(o["vehicle_state"].toString(),state);
        const QString prefix=o["trace_filename_prefix"].toString(), id=o["session_id"].toString().section('-',0,0)+"_";
        QVERIFY2(prefix.startsWith(id),qPrintable(prefix));
        QVERIFY2(state.startsWith(prefix.mid(id.size()).chopped(prefix.size()>id.size() ? 1 : 0)),qPrintable(prefix));
        QVERIFY2(files.contains(prefix+"PCAN_USBBUS1.trc"),qPrintable(files.join(", ")));
    }
    void sessionFolderNameTaken() {
        // A name in use (a folder, a ZIP, its .partial or upload record: SessionZip::targetPath
        // numbers ZIPs <name>_N.zip) is never shared; the session gets -2. Nothing there is touched.
        QTemporaryDir dir; QVERIFY(dir.isValid()); auto api=std::make_shared<FakeApi>();
        PCANBasicConnection c("PCAN_USBBUS1",500000,dir.path(),api);
        QVERIFY(startAndWait(c,"Taken"));
        const QString atStart=c.sessionDirectory();
        const auto o=sessionJson(atStart);
        const QDateTime local=QDateTime::fromString(o["started_utc"].toString(),Qt::ISODateWithMs).toLocalTime();
        const int number=o["capture_sequence"].toInt();
        QStringList taken;
        for (int s=0;s<=5;++s) { // every name a session of 0 to 5 s would get
            const QString name=CaptureNaming::finalName(local,"Taken",{},false,number,s*1000);
            taken<<name;
            const QStringList beside{QString(),name+".zip",name+"_2.zip.partial",name+".zip.r2upload.json"};
            if (s%4==0) QVERIFY(QDir(dir.path()).mkdir(name));
            else writeFile(QDir(dir.path()).filePath(beside[s%4]),"not this session's");
        }
        QVERIFY(c.stopCapture());
        const QString folder=c.sessionDirectory(), name=QFileInfo(folder).fileName();
        QVERIFY2(name.endsWith("s-2") && taken.contains(name.chopped(2)),qPrintable(name));
        QVERIFY(QFile::exists(QDir(folder).filePath("session.json")));
        QVERIFY(QDir(QDir(dir.path()).filePath(taken[0])).isEmpty());
        QCOMPARE(contents(QDir(dir.path()).filePath(taken[1]+".zip")),QByteArray("not this session's"));
        // The name at Start too: the next session's (any start second in the next few) is taken.
        const QDateTime now=QDateTime::currentDateTime();
        for (int s=0;s<=4;++s) QVERIFY(QDir(dir.path()).mkdir(CaptureNaming::startName(now.addSecs(s),false,number+1)));
        QVERIFY(startAndWait(c,"Taken"));
        QVERIFY2(QFileInfo(c.sessionDirectory()).fileName().endsWith(QStringLiteral("_listen_S%1-2").arg(number+1,2,10,QLatin1Char('0'))),
                 qPrintable(c.sessionDirectory()));
        QVERIFY(c.stopCapture());
        QVERIFY2(QRegularExpression("_Taken_listen_S\\d{2,}_\\d+s$").match(c.sessionDirectory()).hasMatch(),qPrintable(c.sessionDirectory()));
        QVERIFY(c.prepareForDestruction());
    }
    void sessionFolderRenameFailureKeepsName() {
#ifndef Q_OS_WIN
        QSKIP("uses Windows' refusal to rename a folder with an open file");
#else
        // The folder cannot be renamed (a file in it is open elsewhere): it keeps its name at Start,
        // complete; why is reported and logged beside the sessions. The next session is named as usual.
        QTemporaryDir dir; QVERIFY(dir.isValid()); auto api=std::make_shared<FakeApi>();
        PCANBasicConnection c("PCAN_USBBUS1",500000,dir.path(),api);
        QVERIFY(startAndWait(c,"Held open"));
        const QString atStart=c.sessionDirectory();
        QFile holder(QDir(atStart).filePath("opened-elsewhere.txt"));
        QVERIFY(holder.open(QIODevice::WriteOnly));
        QSignalSpy errors(&c,&CANConnection::error);
        QVERIFY(c.stopCapture());
        holder.close();
        QCOMPARE(c.sessionDirectory(),atStart); QVERIFY(QFileInfo(atStart).isDir());
        bool pending=true;
        QCOMPARE(CaptureNaming::currentPath(atStart,&pending),atStart); QVERIFY(!pending);
        QVERIFY(sessionJson(atStart)["closed_normally"].toBool());
        QStringList messages;
        for (const auto& e : std::as_const(errors)) messages<<e.at(0).toString();
        QVERIFY2(messages.join('\n').contains("not renamed"),qPrintable(messages.join('\n')));
        const QByteArray log=contents(QDir(dir.path()).filePath("capture-sessions.log"));
        QVERIFY2(log.contains(QFileInfo(atStart).fileName().toUtf8()+" ") && log.contains("not renamed") && log.contains("ERROR"),log.constData());
        QVERIFY(startAndWait(c,"Held open")); QVERIFY(c.stopCapture());
        QVERIFY2(QFileInfo(c.sessionDirectory()).fileName().contains("_Held_open_listen_S"),qPrintable(c.sessionDirectory()));
        QVERIFY(c.prepareForDestruction());
#endif
    }
    // Issue #19 item 7: the final session.json write fails at Stop: the folder keeps its name at
    // Start (renamed, the next start would not recognize it). The next Start writes it again; once
    // written the folder gets its name. Never written: it keeps its name at Start for good, logged,
    // and a later start recovers it as interrupted.
    void sessionFolderFinalSaveFailedKeepsName() {
        QTemporaryDir dir; QVERIFY(dir.isValid()); auto api=std::make_shared<FakeApi>();
        PCANBasicConnection c("PCAN_USBBUS1",500000,dir.path(),api);
        auto finish=qScopeGuard([&] { c.prepareForDestruction(); });
        std::atomic<bool> fail{true};
        QVERIFY(startAndWait(c,"Disk full"));
        const QString first=c.sessionDirectory();
        c.mDiagnostics->mFailFinalSaveForTest=[&] { return fail.load(); };
        QVERIFY(c.stopCapture());
        QTest::qWait(200);
        QVERIFY(QFileInfo(first).isDir()); QCOMPARE(c.sessionDirectory(),first);
        QVERIFY(!sessionJson(first)["closed_normally"].toBool());
        fail=false; // the disk is back
        QVERIFY(startAndWait(c,"Disk full"));
        QTRY_VERIFY_WITH_TIMEOUT(!QFileInfo(first).exists(),3000);
        const QString renamed=CaptureNaming::currentPath(first);
        QVERIFY2(QFileInfo(renamed).fileName().contains("_Disk_full_listen_S"),qPrintable(renamed));
        QVERIFY(sessionJson(renamed)["closed_normally"].toBool());
        // Never written.
        const QString second=c.sessionDirectory();
        c.mDiagnostics->mFailFinalSaveForTest=[] { return true; };
        QVERIFY(c.stopCapture());
        QVERIFY(startAndWait(c,"Disk full"));
        QVERIFY(c.stopCapture());
        QVERIFY(QFileInfo(second).isDir()); QVERIFY(!CaptureNaming::renamePending(second));
        const auto o=sessionJson(second);
        QVERIFY(!o["closed_normally"].toBool());
        QCOMPARE(o["session_folder_at_start"].toString(),QFileInfo(second).fileName());
        const QByteArray log=contents(QDir(dir.path()).filePath("capture-sessions.log"));
        QVERIFY2(log.contains(QFileInfo(second).fileName().toUtf8()+" ") && log.contains("final session.json could not be written"),log.constData());
        auto state=std::make_shared<PcanHealth::State>();
        PcanDiagnostics d(sessionPath(dir.path()),{},state,[] { return 0; },3);
        QVERIFY(d.recoverSession(QFileInfo(second)));
        QCOMPARE(sessionJson(second)["recovery_status"].toString(),QString("recovered_interrupted"));
    }
    void sendSessionFolderWaitsForItsRecords() {
        // A send session's window writes its records after Stop: the folder is renamed once the
        // window released it, with "send" and the session's scenario. A folder never released (its
        // connection removed first) keeps its name at Start.
        QTemporaryDir dir; QVERIFY(dir.isValid()); auto api=std::make_shared<WriteApi>(); api->continuousData=true; // a TRC file
        PCANBasicConnection c("PCAN_USBBUS1",500000,dir.path(),api,16);
        auto finish=qScopeGuard([&] { (void)stopAndWait(c); c.prepareForDestruction(); });
        auto sink=std::make_shared<PcanSendSink>(PcanSendSink::Mode::IsolatedBench,fastRetry());
        sink->setScenario("Bench check");
        c.setCaptureLabels("BlueV8",{}); // savvycan-cap#2: the AFM disabler chosen
        QVERIFY(sendStartAndWait(c,sink));
        // Issue #16: the JS Logic run on the session starts after it (AfmSimPanel::startSending); a
        // version run twice is named once. savvycan-cap#2: its groups on at its start and each change.
        sink->addLogicVersion("1.5.0"); sink->addLogicVersion("1.5.0");
        sink->addLogicGroups({"Idle","Cylinders"}); sink->addLogicGroups({"Idle"},true);
        const QString atStart=c.sessionDirectory();
        QVERIFY2(QRegularExpression("^\\d{8}_\\d{2}-\\d{2}-\\d{2}_send_S\\d{2,}$").match(QFileInfo(atStart).fileName()).hasMatch(),qPrintable(atStart));
        QVERIFY(stopAndWait(c));
        QTest::qWait(100);
        QCOMPARE(c.sessionDirectory(),atStart); QVERIFY(CaptureNaming::renamePending(atStart));
        c.releaseSessionFolder(std::make_shared<PcanSendSink>(PcanSendSink::Mode::IsolatedBench,fastRetry())); // another session's
        QTest::qWait(100);
        QVERIFY(CaptureNaming::renamePending(atStart)); QVERIFY(QFileInfo(atStart).isDir());
        c.releaseSessionFolder(sink);
        QTRY_VERIFY_WITH_TIMEOUT(!CaptureNaming::renamePending(atStart),3000);
        const QString folder=CaptureNaming::currentPath(atStart);
        QCOMPARE(c.sessionDirectory(),folder);
        QVERIFY2(QRegularExpression("^\\d{8}_\\d{2}-\\d{2}-\\d{2}_Bench_check_disabler-BlueV8_jsv1\\.5_grp-Idle\\+Cylinders_send_S\\d{2,}_\\d+s$").match(QFileInfo(folder).fileName()).hasMatch(),
                 qPrintable(folder));
        const auto o=sessionJson(folder);
        QCOMPARE(o["js_logic_versions"].toArray(),QJsonArray({"1.5.0"}));
        QCOMPARE(o["afm_disabler"].toString(),QString("BlueV8"));
        const QJsonArray groups=o["send_logic_groups"].toArray();
        QCOMPARE(groups.size(),2);
        QCOMPARE(groups[0].toObject()["on"].toArray(),QJsonArray({"Idle","Cylinders"}));
        QCOMPARE(groups[1].toObject()["on"].toArray(),QJsonArray({"Idle"}));
        // Issue #23 7804476605: each entry says whether Engage was pressed.
        QCOMPARE(groups[0].toObject()["engaged"],QJsonValue(false));
        QCOMPARE(groups[1].toObject()["engaged"],QJsonValue(true));
        for (const QJsonValue& g : groups) QVERIFY(QDateTime::fromString(g.toObject()["at"].toString(),Qt::ISODateWithMs).isValid());
        QVERIFY(QFile::exists(QDir(folder).filePath(o["trace_filename_prefix"].toString()+"PCAN_USBBUS1.trc")));
        QString kept;
        {
            auto api2=std::make_shared<WriteApi>();
            PCANBasicConnection d("PCAN_USBBUS1",500000,dir.path(),api2,16);
            QVERIFY(sendStartAndWait(d,std::make_shared<PcanSendSink>(PcanSendSink::Mode::IsolatedBench,fastRetry())));
            kept=d.sessionDirectory();
            QVERIFY(stopAndWait(d)); QVERIFY(d.prepareForDestruction());
            QVERIFY(CaptureNaming::renamePending(kept));
        }
        QCOMPARE(CaptureNaming::currentPath(kept),kept); QVERIFY(!CaptureNaming::renamePending(kept));
        QVERIFY(QFile::exists(QDir(kept).filePath("session.json")));
    }
    void captureSessionsListOldAndNewNames() {
        // The list has the folders named before and after, by start time; a folder still to be
        // renamed (a send session's waiting for its records) is neither uploaded nor deleted.
        SessionsR2 r2;
        QTemporaryDir root; QVERIFY(root.isValid());
        const RootGuard guard(root.path());
        const QDateTime t0(QDate(2026,12,9),QTime(1,0),QTimeZone::UTC);
        const QString old1=makeCheckedSession(root.path(),sessionName(t0));
        const QString new1=makeCheckedSession(root.path(),CaptureNaming::finalName(t0.addSecs(60).toLocalTime(),"Cruise restart both",{},true,1,120000));
        const QString old2=makeCheckedSession(root.path(),sessionName(t0.addSecs(120)));
        const QString new2=makeCheckedSession(root.path(),CaptureNaming::copyName(CaptureNaming::finalName(t0.addSecs(180).toLocalTime(),"",{},false,2,4400),2));
        const QString crashed=makeCheckedSession(root.path(),CaptureNaming::startName(t0.addSecs(240).toLocalTime(),false,3));
        QVERIFY(QDir(root.path()).mkdir("20261209_not-a-session"));
        QCOMPARE(QFileInfo(new1).fileName(),QFileInfo(new1).fileName().left(17)+"_Cruise_restart_both_send_S01_120s");
        CaptureSessionsPanel panel;
        QCOMPARE(panel.sessions(),(QStringList{old1,new1,old2,new2,crashed}));
        QCOMPARE(panel.cellText(new1,CaptureSessionsPanel::DateTimeColumn),when(t0.addSecs(60)));
        QCOMPARE(panel.cellText(new2,CaptureSessionsPanel::DateTimeColumn),when(t0.addSecs(180)));
        QCOMPARE(panel.cellText(crashed,CaptureSessionsPanel::DateTimeColumn),when(t0.addSecs(240)));
        QVERIFY(panel.uploadButton(new1)->isEnabled()); QVERIFY(panel.deleteButton(new1)->isEnabled());
        int number=0;
        const QString pending=CaptureNaming::createSessionFolder(QDir(root.path()),t0.addSecs(300).toLocalTime(),true,&number,nullptr);
        QVERIFY(!pending.isEmpty()); QVERIFY(CaptureNaming::renamePending(pending));
        panel.refresh();
        QVERIFY(panel.sessions().contains(QDir::cleanPath(pending)));
        QVERIFY(!panel.uploadButton(pending)->isEnabled()); QVERIFY(!panel.deleteButton(pending)->isEnabled());
        QVERIFY(!panel.upload(pending));
        CaptureNaming::settle(pending,pending);
        panel.refresh();
        QVERIFY(panel.deleteButton(pending)->isEnabled());
    }
    void startCaptureAsyncLifecycle() {
        QTemporaryDir dir; auto api = std::make_shared<FakeApi>();
        PCANBasicConnection c("PCAN_USBBUS1",500000,dir.path(),api,4);
        QSemaphore entered, resume;
        worker(c,[&] { api->initializedHook = [&] { entered.release(); resume.acquire(); }; });
        QElapsedTimer latency; latency.start();
        QVERIFY(c.startCapture("async-start"));
        QVERIFY(latency.elapsed() < 250);
        QVERIFY(c.captureControlState().startInFlight);
        QVERIFY(!c.startCapture("duplicate"));
        QVERIFY(!c.requestCaptureStop());
        QVERIFY(!c.requestCaptureRetirement());
        QVERIFY(!c.requestCaptureShutdown());
        QVERIFY(entered.tryAcquire(1,1000));
        int ticks = 0; QTimer timer; connect(&timer,&QTimer::timeout,this,[&] { ++ticks; }); timer.start(20);
        QTRY_VERIFY_WITH_TIMEOUT(ticks >= 5,500);
        resume.release();
        QTRY_VERIFY_WITH_TIMEOUT(!c.captureControlState().startInFlight,3000);
        QVERIFY(c.captureControlState().startSucceeded);
        QCOMPARE(c.getStatus(),CANCon::CONNECTED);
        QVERIFY(c.stopCapture());
        worker(c,[&] { api->initializedHook = {}; });

        worker(c,[&] { api->initResult = PCAN_ERROR_ILLHW; });
        QVERIFY(c.startCapture("failed-start"));
        QTRY_VERIFY_WITH_TIMEOUT(!c.captureControlState().startInFlight,3000);
        QVERIFY(!c.captureControlState().startSucceeded);
        QCOMPARE(c.captureControlState().startCompleted,c.captureControlState().startRequest);
        worker(c,[&] { api->initResult = PCAN_ERROR_OK; });
        QVERIFY(startAndWait(c,"retry-start"));
        QVERIFY(c.stopCapture());
        QVERIFY(!api->wrongThread.load());
    }
    // 【Claude Code（Opus 5.5）】Issue #4 plan 2: the same listen-only session and sole reader,
    // with Trace never touched, nothing recorded, a clean release, and capture still usable.
    // ---- Issue #4 7511654223: manual sending / diagnostics through the active PCAN session ----
    // Issue #4 7536403933: the lines of a JSON-lines record (header, entries, overflow, final).
    static QList<QJsonObject> jsonLines(const QString& path)
    {
        QList<QJsonObject> lines;
        QFile f(path);
        if (!f.open(QIODevice::ReadOnly)) return lines;
        for (const QByteArray& line : f.readAll().split('\n'))
            if (!line.trimmed().isEmpty()) lines.append(QJsonDocument::fromJson(line).object());
        return lines;
    }
    // The record lines of the sink's send-session.jsonl in folder (opened there first if it was
    // not), after it is closed.
    static QList<QJsonObject> closedSendRecords(PcanSendSink& sink, const QString& folder)
    {
        if (!sink.record().counters().opened && !sink.openRecord(folder)) return {};
        sink.finishRecord(QStringLiteral("test"));
        if (!sink.record().waitFinished(10000)) return {};
        return ofType(jsonLines(QDir(folder).filePath(PcanSendSink::recordFileName())), QStringLiteral("record"));
    }
    static QList<QJsonObject> ofType(const QList<QJsonObject>& lines, const QString& type)
    {
        QList<QJsonObject> out;
        for (const QJsonObject& o : lines) if (o.value("type").toString() == type) out.append(o);
        return out;
    }
    // Issue #4 7536403933: the noteworthy-frame records are appended to send-session.jsonl by its
    // own writer thread (only new lines, never the whole file again; no count limit): a header,
    // one record line each in seq order (records made before the folder is known wait in the
    // queue), and a final line with the counters. A full queue (default 10000, a setting) drops
    // records without waiting for the disk and says how many (an overflow line, the final line);
    // the counters still see every frame.
    void sendRecordsAppendedToJsonl() {
        QCOMPARE(PcanSendSink::Settings().recordQueue, 10000);
        QCOMPARE(JsonlLog::DefaultQueueCapacity, 10000);
        QCOMPARE(PcanSendSink::recordFileName(), QStringLiteral("send-session.jsonl"));
        const CommFrame invalid = canFrame(0x800, QByteArray(1, 0x01), false); // over 11 bits: refused
        QTemporaryDir dir;
        PcanSendSink bench(PcanSendSink::Mode::IsolatedBench, {});
        for (int i = 0; i < 1005; ++i) QCOMPARE(bench.submit(invalid), PcanSendSink::Submit::Rejected); // before the folder
        QString error;
        QVERIFY2(bench.openRecord(dir.path(), &error), qPrintable(error));
        QVERIFY(!bench.openRecord(dir.path(), &error)); // once
        for (int i = 0; i < 1005; ++i) QCOMPARE(bench.submit(invalid), PcanSendSink::Submit::Rejected);
        bench.finishRecord(QStringLiteral("test end"), QJsonObject{{"file", "diagnostics.jsonl"}});
        QVERIFY(bench.record().waitFinished(10000));
        const QList<QJsonObject> lines = jsonLines(QDir(dir.path()).filePath("send-session.jsonl"));
        QCOMPARE(lines.size(), 1 + 2010 + 1);
        QCOMPARE(lines.first()["type"].toString(), QStringLiteral("header"));
        QCOMPARE(lines.first()["mode"].toString(), QStringLiteral("send"));
        QCOMPARE(lines.first()["settings"].toObject()["record_queue"].toInt(), 10000);
        QCOMPARE(lines.first()["queue_capacity"].toInt(), 10000);
        const QList<QJsonObject> records = ofType(lines, QStringLiteral("record"));
        QCOMPARE(records.size(), 2010);
        QCOMPARE(records.first()["id"].toString(), QStringLiteral("0x800"));
        QCOMPARE(records.first()["seq"].toInt(), 1);
        QCOMPARE(records.last()["seq"].toInt(), 2010);
        const QJsonObject fin = lines.last();
        QCOMPARE(fin["type"].toString(), QStringLiteral("final"));
        QCOMPARE(fin["reason"].toString(), QStringLiteral("test end"));
        QVERIFY(fin["complete"].toBool());
        QCOMPARE(fin["entries_written"].toInt(), 2010);
        QCOMPARE(fin["counters"].toObject()["refused"].toInt(), 2010);
        QCOMPARE(fin["diagnostics"].toObject()["file"].toString(), QStringLiteral("diagnostics.jsonl"));
        QCOMPARE(bench.counters().rejected, quint64(2010));

        // The writer is held (a disk that does not keep up): 16 wait, 4 are dropped and said so.
        PcanSendSink::Settings few; few.recordQueue = 16;
        PcanSendSink limited(PcanSendSink::Mode::IsolatedBench, few); // not "small": a macro in the Windows headers
        limited.record().holdWriterForTest = true;
        QTemporaryDir second;
        QVERIFY2(limited.openRecord(second.path(), &error), qPrintable(error));
        for (int i = 0; i < 20; ++i) QCOMPARE(limited.submit(invalid), PcanSendSink::Submit::Rejected); // never waits
        QCOMPARE(limited.record().counters().dropped, quint64(4));
        limited.record().holdWriterForTest = false;
        limited.finishRecord(QStringLiteral("test end"));
        QVERIFY(limited.record().waitFinished(10000));
        const QList<QJsonObject> held = jsonLines(QDir(second.path()).filePath("send-session.jsonl"));
        QCOMPARE(ofType(held, QStringLiteral("record")).size(), 16);
        const QList<QJsonObject> overflow = ofType(held, QStringLiteral("overflow"));
        QCOMPARE(overflow.size(), 1);
        QCOMPARE(overflow.first()["dropped"].toInt(), 4);
        QCOMPARE(held.last()["type"].toString(), QStringLiteral("final"));
        QVERIFY(!held.last()["complete"].toBool());
        QCOMPARE(held.last()["dropped_queue_full"].toInt(), 4);
        QCOMPARE(limited.counters().rejected, quint64(20));
    }
    // Issue #4 7535146172: lower bounds only, no upper limits; the send rate 0 = unlimited (the
    // default); the vehicle rate and burst are gone (an older build's saved keys are ignored).
    // Issue #4 7536403933: the send rate is at most 10000; the record queue (default 10000) replaces
    // the "Send records kept" limit.
    void sendSettingsRangesAndPersistence() {
        PcanSendSink::Settings defaults;
        QCOMPARE(defaults.retries, 3); QCOMPARE(defaults.backoffMs, 10); QCOMPARE(defaults.writeTimeoutMs, 500);
        QCOMPARE(defaults.queueCapacity, 256); QCOMPARE(defaults.maxFramesPerSecond, 0);
        PcanSendSink::Settings low; low.retries = -1; low.backoffMs = 0; low.writeTimeoutMs = 1;
        low.queueCapacity = 1; low.maxFramesPerSecond = -5;
        const auto l = low.clamped();
        QCOMPARE(l.retries, 0); QCOMPARE(l.backoffMs, 1); QCOMPARE(l.writeTimeoutMs, 50);
        QCOMPARE(l.queueCapacity, 16); QCOMPARE(l.maxFramesPerSecond, 0);
        PcanSendSink::Settings high; high.retries = 99; high.backoffMs = 60000; high.writeTimeoutMs = 600000;
        high.queueCapacity = 5000000; high.maxFramesPerSecond = 100000; high.recordQueue = 1000000;
        high.deliveryBuffer = 5000000;
        const auto h = high.clamped(); // kept as set, but the rate and the two frame queues (7537201658)
        QCOMPARE(h.retries, 99); QCOMPARE(h.backoffMs, 60000); QCOMPARE(h.writeTimeoutMs, 600000);
        QCOMPARE(h.queueCapacity, 1000000); QCOMPARE(h.maxFramesPerSecond, 10000); QCOMPARE(h.recordQueue, 1000000);
        QCOMPARE(h.deliveryBuffer, 1000000);
        QCOMPARE(PcanSendSink::Settings::MaxRate, 10000);
        PcanSendSink::Settings few; few.recordQueue = 1;
        QCOMPARE(few.clamped().recordQueue, 16);
        QSettings().remove("ActiveSend");
        QCOMPARE(PcanSendSink::Settings::load().retries, 3);
        PcanSendSink::Settings custom; custom.retries = 0; custom.backoffMs = 50; custom.writeTimeoutMs = 2000;
        custom.queueCapacity = 64; custom.maxFramesPerSecond = 20; custom.recordQueue = 500;
        custom.save();
        const auto loaded = PcanSendSink::Settings::load();
        QCOMPARE(loaded.retries, 0); QCOMPARE(loaded.backoffMs, 50); QCOMPARE(loaded.writeTimeoutMs, 2000);
        QCOMPARE(loaded.queueCapacity, 64); QCOMPARE(loaded.maxFramesPerSecond, 20); QCOMPARE(loaded.recordQueue, 500);
        QCOMPARE(QSettings().value("ActiveSend/RecordQueue").toInt(), 500);
        QSettings().setValue("ActiveSend/MaxFramesPerSecond", 50000); // hand-edited over the maximum: lowered to it
        QCOMPARE(PcanSendSink::Settings::load().maxFramesPerSecond, 10000);
        QSettings().setValue("ActiveSend/Retries", 42); // hand-edited: no upper limit
        QSettings().setValue("ActiveSend/BackoffMs", 0); // under the lower bound: raised to it
        QCOMPARE(PcanSendSink::Settings::load().retries, 42);
        QCOMPARE(PcanSendSink::Settings::load().backoffMs, 1);
        QSettings().remove("ActiveSend");
        // Issue #17: the ACK error stop threshold, default 100, 1 to 10000, saved and given to the
        // device worker with the write policy.
        QCOMPARE(defaults.ackErrorStop, 100);
        QCOMPARE(PcanSendSink::Settings::MinAckErrorStop, 1); QCOMPARE(PcanSendSink::Settings::MaxAckErrorStop, 10000);
        PcanSendSink::Settings ack; ack.ackErrorStop = 0;
        QCOMPARE(ack.clamped().ackErrorStop, 1);
        ack.ackErrorStop = 10001;
        QCOMPARE(ack.clamped().ackErrorStop, 10000);
        QCOMPARE(PcanSendSink(PcanSendSink::Mode::IsolatedBench, defaults).writePolicy().ackErrorStop, 100);
        ack.ackErrorStop = 7;
        ack.save();
        QCOMPARE(QSettings().value("ActiveSend/AckErrorStop").toInt(), 7);
        QCOMPARE(PcanSendSink::Settings::load().ackErrorStop, 7);
        QCOMPARE(PcanSendSink(PcanSendSink::Mode::IsolatedBench, PcanSendSink::Settings::load()).writePolicy().ackErrorStop, 7);
        QSettings().setValue("ActiveSend/AckErrorStop", 0); // hand-edited under the lower bound: raised to it
        QCOMPARE(PcanSendSink::Settings::load().ackErrorStop, 1);
        QSettings().remove("ActiveSend");
    }
    // Issue #4 7526447639: the diagnostic timing settings (File > BlueV8 Settings, Diagnostics).
    // The defaults are the values fixed before; values out of range are clamped on save and load
    // (no upper end above an existing bound); the OBD-II Poller and its ISO-TP handler use the saved
    // ones (DiagnosticSettings::applyTo, as the OBD-II window does at each Start).
    void diagnosticSettingsRangesAndUse() {
        QSettings().remove("Diagnostics");
        auto restore = qScopeGuard([] { QSettings().remove("Diagnostics"); });
        const DiagnosticSettings d;
        QCOMPARE(d.isotpResponseWindowMs, 5000); QCOMPARE(d.obdReplyTimeoutMs, 50); QCOMPARE(d.obdPendingTimeoutMs, 5000);
        QCOMPARE(d.obdSendTimeoutMs, 1000); QCOMPARE(d.udsSendTimeoutMs, 5000);
        // Issue #4 7535146172 part 2: former fixed values, defaults unchanged.
        QCOMPARE(d.isotpFlowControlMs, 1000); QCOMPARE(d.recordCloseWaitMs, 5000); // 5 s: issue #4 7537201658
        QCOMPARE(d.recordQueue, 10000); // issue #4 7536403933 (was 4096)
        DiagnosticSettings low; low.isotpResponseWindowMs = 0; low.obdReplyTimeoutMs = 1; low.obdPendingTimeoutMs = -1;
        low.obdSendTimeoutMs = 49; low.udsSendTimeoutMs = 0;
        low.isotpFlowControlMs = 0; low.recordQueue = 1; low.recordCloseWaitMs = -1;
        const auto l = low.clamped();
        QCOMPARE(l.isotpFlowControlMs, 50); QCOMPARE(l.recordQueue, 16); QCOMPARE(l.recordCloseWaitMs, 0);
        QCOMPARE(l.isotpResponseWindowMs, 50); QCOMPARE(l.obdReplyTimeoutMs, 50); QCOMPARE(l.obdPendingTimeoutMs, 50);
        QCOMPARE(l.obdSendTimeoutMs, 50); QCOMPARE(l.udsSendTimeoutMs, 50);
        DiagnosticSettings high; high.isotpResponseWindowMs = 60000; high.obdReplyTimeoutMs = 5001; high.obdPendingTimeoutMs = 99999;
        high.obdSendTimeoutMs = 10000; high.udsSendTimeoutMs = 1 << 30;
        high.recordCloseWaitMs = 30001;
        const auto h = high.clamped();
        QCOMPARE(h.recordCloseWaitMs, 30000); // issue #4 7536403933: the close wait is at most 30 s
        QCOMPARE(DiagnosticSettings::MaxCloseWaitMs, 30000);
        // Issue #4 7535146172: no upper limits (the timeouts).
        QCOMPARE(h.isotpResponseWindowMs, 60000); QCOMPARE(h.obdReplyTimeoutMs, 5001); QCOMPARE(h.obdPendingTimeoutMs, 99999);
        QCOMPARE(h.obdSendTimeoutMs, 10000); QCOMPARE(h.udsSendTimeoutMs, 1 << 30);
        QCOMPARE(DiagnosticSettings::load().obdReplyTimeoutMs, 50); // nothing saved: the defaults
        QCOMPARE(DiagnosticSettings::load().isotpResponseWindowMs, 5000);
        DiagnosticSettings custom; custom.isotpResponseWindowMs = 1000; custom.obdReplyTimeoutMs = 300;
        custom.obdPendingTimeoutMs = 800; custom.obdSendTimeoutMs = 2000; custom.udsSendTimeoutMs = 3000;
        custom.save();
        const auto loaded = DiagnosticSettings::load();
        QCOMPARE(loaded.isotpResponseWindowMs, 1000); QCOMPARE(loaded.obdReplyTimeoutMs, 300);
        QCOMPARE(loaded.obdPendingTimeoutMs, 800); QCOMPARE(loaded.obdSendTimeoutMs, 2000); QCOMPARE(loaded.udsSendTimeoutMs, 3000);
        QSettings().setValue("Diagnostics/Obd2ReplyTimeoutMs", 20000); // hand-edited: kept (no upper limit)
        QSettings().setValue("Diagnostics/UdsScanDriverResultMs", 1); // below the minimum: clamped on load
        QCOMPARE(DiagnosticSettings::load().obdReplyTimeoutMs, 20000);
        QCOMPARE(DiagnosticSettings::load().udsSendTimeoutMs, 50);
        custom.save();
        // Issue #17: diagnostic attempts (the first included), default 3, 1 to 10.
        QCOMPARE(d.requestAttempts, 3);
        QCOMPARE(DiagnosticSettings::MinAttempts, 1); QCOMPARE(DiagnosticSettings::MaxAttempts, 10);
        DiagnosticSettings attempts; attempts.requestAttempts = 0;
        QCOMPARE(attempts.clamped().requestAttempts, 1);
        attempts.requestAttempts = 11;
        QCOMPARE(attempts.clamped().requestAttempts, 10);
        QCOMPARE(DiagnosticSettings::load().requestAttempts, 3);
        attempts.requestAttempts = 5;
        attempts.save();
        QCOMPARE(QSettings().value("Diagnostics/RequestAttempts").toInt(), 5);
        QCOMPARE(DiagnosticSettings::load().requestAttempts, 5);
        QSettings().setValue("Diagnostics/RequestAttempts", 99); // hand-edited over the maximum: lowered to it
        QCOMPARE(DiagnosticSettings::load().requestAttempts, 10);
        custom.save();

        QVector<CommFrame> model;
        quint64 nextId = 0;
        ISOTP_HANDLER isotp(model, ISOTP_HANDLER::TicketSendCallback([&](const CommFrame&) {
                                SendTicket t; t.state = TransmitState::Queued; t.id = ++nextId; return t; }),
                            [] { return 1; }, [](ISOTP_HANDLER*) { return QMetaObject::Connection(); }, 0);
        qint64 now = 0;
        Obd2Poller poller(&isotp, [&] { return now; });
        DiagnosticSettings::load().applyTo(poller);
        int timedOut = 0; QStringList notSent;
        QObject ctx;
        connect(&poller, &Obd2Poller::requestTimedOut, &ctx, [&] { ++timedOut; });
        connect(&poller, &Obd2Poller::requestNotSent, &ctx, [&](quint32, const QByteArray&, const QString& why) { notSent << why; });
        const auto accepted = [&](quint64 id) { SendTicket r; r.id = id; r.state = TransmitState::Accepted; r.detail = "test"; isotp.transmitResult(r); };
        const auto answer = [&](const char* hex) {
            CommFrame f; f.setFrameType(CommFrame::CANDataFrame); f.setBus(0); f.setFrameId(0x7E8); f.setReceived(true);
            QByteArray p = QByteArray::fromHex(hex); p.prepend(char(p.size())); p.append(QByteArray(8 - p.size(), char(0xAA)));
            f.setPayload(p);
            isotp.rapidFrames({f});
        };
        // P2: 300 ms from the driver taking the request, not the default 50 ms.
        QVERIFY(poller.request(0x7E8, QByteArray::fromHex("010C")));
        accepted(nextId);
        now = 299; poller.service(); QCOMPARE(timedOut, 0);
        now = 301; poller.service(); QCOMPARE(timedOut, 1);
        // P2*: 800 ms after "response pending", not the default 5000 ms.
        now += 100; QVERIFY(poller.request(0x7E8, QByteArray::fromHex("010D")));
        accepted(nextId);
        answer("7F0178");
        const qint64 pendingAt = now;
        now = pendingAt + 799; poller.service(); QCOMPARE(timedOut, 1);
        now = pendingAt + 801; poller.service(); QCOMPARE(timedOut, 2);
        // Driver-result wait: 2000 ms, not the default 1000 ms.
        now += 100; QVERIFY(poller.request(0x7E8, QByteArray::fromHex("010E")));
        const quint64 unanswered = nextId;
        now += 1500; poller.service(); QVERIFY(notSent.isEmpty());
        now += 501; poller.service();
        QCOMPARE(notSent.size(), 1); QVERIFY2(notSent[0].contains("within 2000 ms"), qPrintable(notSent[0]));
        // ISO-TP response window: an answer is tied to the request for 1000 ms (real time), not 5000 ms,
        // from the driver result (7533156359 item 2).
        accepted(unanswered);
        QVERIFY(isotp.awaitingAnswer(unanswered));
        QTest::qWait(1100);
        QVERIFY(!isotp.awaitingAnswer(unanswered));
    }
    // Issue #4 7522363555 item 4: a frame taken from the queue whose write returned before the
    // driver was called (Stop came in between, or the session failed) is settled exactly once,
    // as not sent; a write that settled it itself (writeFinished) is not settled again.
    void sendDequeuedTicketSettledOnce() {
        using R = CANConnection::LiveWriteResult;
        PcanSendSink::Settings s; s.maxFramesPerSecond = 2000;
        PcanSendSink sink(PcanSendSink::Mode::IsolatedBench, s);
        quint64 first = 0, second = 0, third = 0;
        QCOMPARE(sink.submit(canFrame(0x100, "a"), &first), PcanSendSink::Submit::Queued);
        QCOMPARE(sink.submit(canFrame(0x100, "b"), &second), PcanSendSink::Submit::Queued);
        QCOMPARE(sink.submit(canFrame(0x100, "c"), &third), PcanSendSink::Submit::Queued);
        int writes = 0;
        // The first is sent and settled by the write; during the second, Stop closes sending
        // before the driver is called (as writeActiveFrame's entry check returns Closed).
        sink.flushOutputs([&](const CommFrame& f) {
            ++writes;
            if (writes == 1) {
                CANConnection::LiveWriteOutcome o; o.result = R::Accepted; o.attempts = 1;
                sink.writeFinished(f, o);
                return R::Accepted;
            }
            sink.close("stopped by the operator");
            return R::Closed;
        });
        QCOMPARE(writes, 2);
        const auto results = sink.takeDelivery().results;
        QMap<quint64, QList<CANConnection::TransmitState>> by;
        for (const auto& r : results) by[r.id].append(r.state);
        QCOMPARE(by.value(first), QList<CANConnection::TransmitState>{CANConnection::TransmitState::Accepted});
        QCOMPARE(by.value(second), QList<CANConnection::TransmitState>{CANConnection::TransmitState::NotSent});
        QCOMPARE(by.value(third), QList<CANConnection::TransmitState>{CANConnection::TransmitState::NotSent}); // by close()
        QCOMPARE(results.size(), 3);
        const auto c = sink.counters();
        QCOMPARE(c.accepted, quint64(1)); QCOMPARE(c.notSent, quint64(2)); QCOMPARE(c.unknown, quint64(0));
        // A failure before the driver call (an invalid frame ends the session) is not sent either.
        PcanSendSink failing(PcanSendSink::Mode::IsolatedBench, s);
        quint64 bad = 0;
        QCOMPARE(failing.submit(canFrame(0x100, "d"), &bad), PcanSendSink::Submit::Queued);
        failing.flushOutputs([&](const CommFrame&) { return R::Failed; });
        const auto failed = failing.takeDelivery().results;
        QCOMPARE(failed.size(), 1); QCOMPARE(failed[0].id, bad);
        QCOMPARE(failed[0].state, CANConnection::TransmitState::NotSent);
        QCOMPARE(failing.counters().notSent, quint64(1)); QCOMPARE(failing.counters().failed, quint64(0));
        // A write that settled its frame itself (driver called, sending then closed) is settled once.
        PcanSendSink once(PcanSendSink::Mode::IsolatedBench, s);
        quint64 one = 0;
        QCOMPARE(once.submit(canFrame(0x100, "e"), &one), PcanSendSink::Submit::Queued);
        once.flushOutputs([&](const CommFrame& f) {
            CANConnection::LiveWriteOutcome o; o.result = R::Closed; o.attempts = 1;
            once.writeFinished(f, o);
            return R::Closed;
        });
        QCOMPARE(once.takeDelivery().results.size(), 1); QCOMPARE(once.counters().notSent, quint64(1));
    }
    void sendQueueAndRateBounds() {
        PcanSendSink::Settings s; s.queueCapacity = 16; s.maxFramesPerSecond = 2000;
        PcanSendSink queue(PcanSendSink::Mode::IsolatedBench, s);
        for (int i = 0; i < 16; ++i) QCOMPARE(queue.submit(canFrame(0x100, QByteArray(1, char(i)))), PcanSendSink::Submit::Queued);
        QCOMPARE(queue.submit(canFrame(0x100, "x")), PcanSendSink::Submit::QueueFull);
        QCOMPARE(queue.counters().queueFull, quint64(1));
        queue.close("stop");
        QCOMPARE(queue.counters().notSent, quint64(16)); // dropped on close, never sent later
        QCOMPARE(queue.submit(canFrame(0x100, "x")), PcanSendSink::Submit::Closed);

        PcanSendSink::Settings r; r.maxFramesPerSecond = 5;
        PcanSendSink rate(PcanSendSink::Mode::IsolatedBench, r);
        qint64 now = 1000;
        rate.nowMs = [&] { return now; };
        for (int i = 0; i < 5; ++i) QCOMPARE(rate.submit(canFrame(0x100, "a")), PcanSendSink::Submit::Queued);
        QCOMPARE(rate.submit(canFrame(0x100, "a")), PcanSendSink::Submit::RateLimited);
        now += 200; // one frame's worth at 5 frames/s
        QCOMPARE(rate.submit(canFrame(0x100, "a")), PcanSendSink::Submit::Queued);
        QCOMPARE(rate.submit(canFrame(0x100, "a")), PcanSendSink::Submit::RateLimited);
        QCOMPARE(rate.counters().rateLimited, quint64(2));
        QCOMPARE(rate.submit(canFrame(0x800, "a")), PcanSendSink::Submit::Rejected); // 11-bit ID out of range
        QCOMPARE(rate.submit(canFrame(0x100, QByteArray(9, 'a'))), PcanSendSink::Submit::Rejected);
    }
    // Issue #4 7535146172: one send rate for the session ("Send rate limit"), 1 s burst; 0 (the
    // default) = unlimited: only the queue bounds what is waiting.
    void sendRateLimit() {
        const auto burst = [](PcanSendSink& sink, qint64& now) {
            sink.nowMs = [&now] { return now; };
            int queued = 0;
            while (sink.submit(canFrame(0x7DF, QByteArray::fromHex("02010C"))) == PcanSendSink::Submit::Queued) ++queued;
            return queued;
        };
        PcanSendSink::Settings unlimited; unlimited.queueCapacity = 300;
        PcanSendSink open(PcanSendSink::Mode::IsolatedBench, unlimited);
        QCOMPARE(open.effectiveRate(), 0); QCOMPARE(open.effectiveBurst(), 0);
        qint64 now = 1000;
        QCOMPARE(burst(open, now), 300); // the whole queue at once
        QCOMPARE(open.submit(canFrame(0x7DF, QByteArray::fromHex("02010C"))), PcanSendSink::Submit::QueueFull);
        QCOMPARE(open.counters().rateLimited, quint64(0));
        int calls = 0;
        open.setWake([](int) {});
        open.flushOutputs([&](const CommFrame& f) {
            ++calls;
            CANConnection::LiveWriteOutcome o; o.result = CANConnection::LiveWriteResult::Accepted; o.attempts = 1;
            open.writeFinished(f, o);
            return CANConnection::LiveWriteResult::Accepted;
        });
        QCOMPARE(calls, 300); // and to the driver at once
        QCOMPARE(open.counters().writeWaits, quint64(0));
        QJsonObject settings = open.header().value("settings").toObject();
        QCOMPARE(settings.value("max_frames_per_second").toInt(), 0);
        QCOMPARE(settings.value("effective_frames_per_second").toInt(), 0);
        QVERIFY(!settings.contains("vehicle_frames_per_second") && !settings.contains("vehicle_burst"));

        PcanSendSink::Settings set; set.maxFramesPerSecond = 20;
        PcanSendSink limited(PcanSendSink::Mode::IsolatedBench, set);
        QCOMPARE(limited.effectiveRate(), 20); QCOMPARE(limited.effectiveBurst(), 20);
        now = 1000;
        QCOMPARE(burst(limited, now), 20); // a 1 s burst, then RateLimited
        QCOMPARE(limited.submit(canFrame(0x7DF, QByteArray::fromHex("02010C"))), PcanSendSink::Submit::RateLimited);
        now += 100; // 100 ms at 20 frames/s: 2 more
        QCOMPARE(burst(limited, now), 2);
        now += 10000; // a long pause refills only the burst
        QCOMPARE(burst(limited, now), 20);
        settings = limited.header().value("settings").toObject();
        QCOMPARE(settings.value("max_frames_per_second").toInt(), 20);
        QCOMPARE(settings.value("effective_frames_per_second").toInt(), 20);
        QCOMPARE(settings.value("effective_burst").toInt(), 20);
        QCOMPARE(limited.header().value("mode").toString(), QStringLiteral("send"));
    }
    // Issue #10: a set rate holds for the driver calls, not only for admission. Frames admitted
    // over 2 s while the device worker was away go to the driver at most 20 at once, then 20 a
    // second (rate 20 here; 0 = unlimited is in sendRateLimit); a driver call that ran long leaves no tokens behind; Stop still settles
    // a frame held back as not sent.
    void sendWritesPacedAfterBacklog() {
        using R = CANConnection::LiveWriteResult;
        const CommFrame request = canFrame(0x7DF, QByteArray::fromHex("02010C"));
        qint64 now = 1000;
        PcanSendSink::Settings paced; paced.maxFramesPerSecond = 20;
        const int rate = paced.maxFramesPerSecond, burstSize = paced.maxFramesPerSecond;
        PcanSendSink sink(PcanSendSink::Mode::IsolatedBench, paced);
        sink.nowMs = [&now] { return now; };
        QList<int> wakes;
        sink.setWake([&](int delayMs) { wakes.append(delayMs); });
        int queued = 0;
        for (int ms = 0; ms <= 2000; ms += 5, now += 5)
            if (sink.submit(request) == PcanSendSink::Submit::Queued) ++queued;
        QVERIFY2(queued >= 59 && queued <= 61, qPrintable(QString::number(queued))); // 20 + 2 s at 20/s
        QCOMPARE(wakes, QList<int>{0}); // one wake for the batch; the worker did not come
        QList<qint64> at;
        const auto accept = [&](PcanSendSink& s, const CommFrame& f) {
            CANConnection::LiveWriteOutcome o; o.result = R::Accepted; o.attempts = 1;
            s.writeFinished(f, o);
            return R::Accepted;
        };
        const auto write = [&](const CommFrame& f) { at.append(now); return accept(sink, f); };
        sink.flushOutputs(write);
        QCOMPARE(at.size(), burstSize); // not the whole backlog at once
        for (int guard = 0; at.size() < queued && guard < 1000; ++guard) {
            QVERIFY(wakes.size() > 1 && wakes.last() > 0);
            now += wakes.last(); // the owner's timer
            sink.flushOutputs(write);
        }
        QCOMPARE(at.size(), queued);
        for (int i = 0; i < at.size(); ++i)
            for (int j = i; j < at.size(); ++j)
                QVERIFY2(j - i + 1 <= burstSize + rate * (at[j] - at[i]) / 1000.0 + 1e-9,
                         qPrintable(QString("%1 frames in %2 ms").arg(j - i + 1).arg(at[j] - at[i])));
        QVERIFY(sink.counters().writeWaits > 0);
        QCOMPARE(sink.counters().accepted, quint64(queued));
        QCOMPARE(sink.summary().value("counters").toObject().value("write_waits").toInt(), int(sink.counters().writeWaits));

        PcanSendSink slow(PcanSendSink::Mode::IsolatedBench, paced);
        slow.nowMs = [&now] { return now; };
        slow.setWake([](int) {});
        now = 1000;
        int behind = 0;
        while (slow.submit(request) == PcanSendSink::Submit::Queued) ++behind;
        now += 100;
        while (slow.submit(request) == PcanSendSink::Submit::Queued) ++behind;
        QCOMPARE(behind, 22);
        int calls = 0;
        slow.flushOutputs([&](const CommFrame& f) {
            if (++calls == 1) now += 1000; // the first CAN_Write returns after 1 s
            return accept(slow, f);
        });
        QCOMPARE(calls, burstSize); // the slow one and 19 right after it, not 21
        slow.close("stopped by the operator");
        QCOMPARE(slow.counters().notSent, quint64(2));
        now += 1000;
        slow.flushOutputs([&](const CommFrame& f) { ++calls; return accept(slow, f); });
        QCOMPARE(calls, burstSize);
    }
    // Issue #10, through the device worker and the Fake PCAN: a backlog that built up during a
    // CAN_Write held for 1 s reaches the driver within the set rate (20/s here), then all of it.
    void sendBacklogPacedOnTheBus() {
        QElapsedTimer clock; clock.start();
        QList<qint64> at; // when the fake driver took each frame (device thread, under api->mutex)
        QTemporaryDir dir; auto api = std::make_shared<WriteApi>();
        { QMutexLocker lock(&api->mutex); api->onSent = [&](const TPCANMsg&) { at.append(clock.elapsed()); }; }
        PCANBasicConnection c("PCAN_USBBUS1",500000,dir.path(),api,16);
        auto finish=qScopeGuard([&] { api->heldCall.release(); (void)stopAndWait(c); c.prepareForDestruction(); });
        PcanSendSink::Settings s; s.writeTimeoutMs = 5000; // a slow driver call here, not UNKNOWN
        s.maxFramesPerSecond = 20;
        const int rate = s.maxFramesPerSecond, burstSize = s.maxFramesPerSecond;
        auto sink = std::make_shared<PcanSendSink>(PcanSendSink::Mode::IsolatedBench, s);
        QVERIFY(sendStartAndWait(c, sink));
        const CommFrame request = canFrame(0x7DF, QByteArray::fromHex("02010C"));
        api->holdCall = true;
        QCOMPARE(sink->submit(request), PcanSendSink::Submit::Queued);
        QVERIFY(api->writeEntered.tryAcquire(1, 3000));
        int queued = 1;
        QElapsedTimer held; held.start();
        while (held.elapsed() < 1000) {
            if (sink->submit(request) == PcanSendSink::Submit::Queued) ++queued;
            QTest::qWait(5);
        }
        QVERIFY2(queued > burstSize + rate / 2, qPrintable(QString::number(queued))); // more than one burst
        api->heldCall.release();
        QTRY_COMPARE_WITH_TIMEOUT(api->sentCount(), queued, 8000);
        QList<qint64> times;
        { QMutexLocker lock(&api->mutex); times = at; }
        // In any stretch of time at most the burst and the rate's share of it (+1: ms clock).
        for (int i = 0; i < times.size(); ++i)
            for (int j = i; j < times.size(); ++j)
                QVERIFY2(j - i + 1 <= burstSize + rate * (times[j] - times[i]) / 1000.0 + 1,
                         qPrintable(QString("%1 frames in %2 ms").arg(j - i + 1).arg(times[j] - times[i])));
        QVERIFY(sink->counters().writeWaits > 0);
        QCOMPARE(sink->counters().accepted, quint64(queued));
    }
    void sendRefusedWithoutSession() {
        QTemporaryDir dir; auto api = std::make_shared<WriteApi>();
        PCANBasicConnection c("PCAN_USBBUS1",500000,dir.path(),api,16);
        auto finish=qScopeGuard([&] { c.prepareForDestruction(); });
        QVERIFY(!c.sendFrame(canFrame(0x123, "ab")));
        QVERIFY(!c.sendFrames({canFrame(0x123, "ab")}));
        QVERIFY(liveStartAndWait(c)); // passive live input: still no sending
        QVERIFY(!c.sendFrame(canFrame(0x123, "ab")));
        QVERIFY(stopAndWait(c));
        QCOMPARE(api->calls.load(), 0);
    }
    void sendThroughActiveSession() {
        QTemporaryDir dir; auto api = std::make_shared<WriteApi>();
        PCANBasicConnection c("PCAN_USBBUS1",500000,dir.path(),api,16);
        auto finish=qScopeGuard([&] { (void)stopAndWait(c); c.prepareForDestruction(); });
        auto sink = std::make_shared<PcanSendSink>(PcanSendSink::Mode::IsolatedBench, fastRetry());
        QVERIFY(sendStartAndWait(c, sink));
        QCOMPARE(c.sendSession(), sink);
        worker(c,[&] { QCOMPARE(api->values[PCAN_LISTEN_ONLY],DWORD(PCAN_PARAMETER_OFF)); });
        QVERIFY(c.sendFrame(canFrame(0x123, QByteArray::fromHex("0102"))));
        QVERIFY(c.sendFrames({canFrame(0x18DA10F1, QByteArray::fromHex("0322F190"), true), canFrame(0x7FF, {})}));
        QTRY_COMPARE_WITH_TIMEOUT(sink->counters().accepted, quint64(3), 3000);
        QCOMPARE(api->calls.load(), 3);
        QCOMPARE(api->sentCount(), 3);
        { QMutexLocker lock(&api->mutex);
          QCOMPARE(quint32(api->sent[0].ID), 0x123u); QCOMPARE(int(api->sent[0].LEN), 2);
          QCOMPARE(int(api->sent[1].MSGTYPE), int(PCAN_MESSAGE_EXTENDED)); QCOMPARE(int(api->sent[2].LEN), 0); }
        QCOMPARE(sink->counters().lastResult, QStringLiteral("accepted"));
        QVERIFY(stopAndWait(c));
        QVERIFY(sink->isClosed());
        QVERIFY(!c.sendSession());
        QVERIFY(!c.sendFrame(canFrame(0x123, "ab"))); // after Stop nothing is taken
        QCOMPARE(api->calls.load(), 3);
    }
    void sendRetriesOnlyWhenNotTaken() {
        QTemporaryDir dir; auto api = std::make_shared<WriteApi>();
        api->script = {PCAN_ERROR_QXMTFULL, PCAN_ERROR_XMTFULL, PCAN_ERROR_OK};
        PCANBasicConnection c("PCAN_USBBUS1",500000,dir.path(),api,16);
        auto finish=qScopeGuard([&] { (void)stopAndWait(c); c.prepareForDestruction(); });
        auto sink = std::make_shared<PcanSendSink>(PcanSendSink::Mode::IsolatedBench, fastRetry(3, 1));
        QVERIFY(sendStartAndWait(c, sink));
        QVERIFY(c.sendFrame(canFrame(0x321, "z")));
        QTRY_COMPARE_WITH_TIMEOUT(sink->counters().accepted, quint64(1), 3000);
        const auto n = sink->counters();
        QCOMPARE(api->calls.load(), 3); QCOMPARE(api->sentCount(), 1); // one frame on the bus, never two
        QCOMPARE(n.acceptedAfterRetry, quint64(1)); QCOMPARE(n.retries, quint64(2)); QCOMPARE(n.failed, quint64(0));
        QCOMPARE(n.lastResult, QStringLiteral("accepted after 3 attempts"));
        QVERIFY(c.captureControlState().active); QVERIFY(!c.captureControlState().failed);
        QVERIFY(stopAndWait(c));
        QVERIFY(sessionEvents(c).contains("session begin; active Classic CAN send session: the frames the JS logic sends"));
        const QString folder = c.captureControlState().directory;
        const auto records = closedSendRecords(*sink, folder);
        QCOMPARE(records.size(), 1);
        QCOMPARE(records[0]["id"].toString(), QStringLiteral("0x321")); QCOMPARE(records[0]["attempts"].toInt(), 3);
        QCOMPARE(records[0]["status"].toString(), QStringLiteral("0x0"));
        const auto lines = jsonLines(QDir(folder).filePath("send-session.jsonl"));
        QCOMPARE(lines.first().value("mode").toString(), QStringLiteral("send"));
        QCOMPARE(lines.first().value("settings").toObject().value("retries").toInt(), 3);
        const auto counts = lines.last().value("counters").toObject();
        QCOMPARE(counts.value("accepted").toInt(), 1); QCOMPARE(counts.value("retries").toInt(), 2);
        QCOMPARE(counts.value("accepted_after_retry").toInt(), 1);
        QVERIFY(lines.last().value("complete").toBool());
    }
    void sendRetryLimitAndHardErrors_data() {
        QTest::addColumn<int>("status"); QTest::addColumn<int>("retries"); QTest::addColumn<int>("calls");
        QTest::newRow("qxmtfull-exhausted") << int(PCAN_ERROR_QXMTFULL) << 3 << 4;
        QTest::newRow("no-retries") << int(PCAN_ERROR_QXMTFULL) << 0 << 1;
        QTest::newRow("busoff-not-retried") << int(PCAN_ERROR_BUSOFF) << 3 << 1;
        QTest::newRow("illhandle-not-retried") << int(PCAN_ERROR_ILLHW) << 3 << 1;
        QTest::newRow("unknown-status-not-retried") << int(PCAN_ERROR_UNKNOWN) << 3 << 1;
    }
    void sendRetryLimitAndHardErrors() {
        QFETCH(int, status); QFETCH(int, retries); QFETCH(int, calls);
        QTemporaryDir dir; auto api = std::make_shared<WriteApi>();
        api->defaultResult = TPCANStatus(status);
        PCANBasicConnection c("PCAN_USBBUS1",500000,dir.path(),api,16);
        auto finish=qScopeGuard([&] { (void)stopAndWait(c); c.prepareForDestruction(); });
        auto sink = std::make_shared<PcanSendSink>(PcanSendSink::Mode::IsolatedBench, fastRetry(retries, 1));
        QVERIFY(sendStartAndWait(c, sink));
        QVERIFY(c.sendFrames({canFrame(0x321, "a"), canFrame(0x322, "b")}));
        QTRY_COMPARE_WITH_TIMEOUT(sink->counters().failed, quint64(1), 3000);
        QTRY_VERIFY_WITH_TIMEOUT(!c.captureControlState().active, 3000); // the fault stops the session
        QVERIFY(sink->isClosed());
        QCOMPARE(api->calls.load(), calls); // the second frame is never attempted
        QCOMPARE(api->sentCount(), 0);
        QCOMPARE(sink->counters().lastStatus, quint32(status));
        QVERIFY(sink->counters().notSent >= 1);
        QVERIFY(!c.sendFrame(canFrame(0x321, "a")));
        QCOMPARE(api->calls.load(), calls);
    }
    void sendUnknownIsNeverResent_data() {
        QTest::addColumn<int>("late");
        QTest::newRow("late-accepted") << int(PCAN_ERROR_OK);
        QTest::newRow("late-not-taken") << int(PCAN_ERROR_QXMTFULL);
        QTest::newRow("late-error") << int(PCAN_ERROR_BUSOFF);
    }
    void sendUnknownIsNeverResent() {
        QFETCH(int, late);
        QTemporaryDir dir; auto api = std::make_shared<WriteApi>();
        api->holdCall = true; api->defaultResult = TPCANStatus(late);
        PCANBasicConnection c("PCAN_USBBUS1",500000,dir.path(),api,16);
        auto finish=qScopeGuard([&] { api->heldCall.release(); (void)stopAndWait(c); c.prepareForDestruction(); });
        PcanSendSink::Settings s = fastRetry(3, 1); s.writeTimeoutMs = 50;
        auto sink = std::make_shared<PcanSendSink>(PcanSendSink::Mode::IsolatedBench, s);
        QVERIFY(sendStartAndWait(c, sink));
        QVERIFY(c.sendFrames({canFrame(0x321, "a"), canFrame(0x322, "b")}));
        QVERIFY(api->writeEntered.tryAcquire(1, 3000));
        QTRY_VERIFY_WITH_TIMEOUT(sink->markUnknownIfOverdue(c.captureControlState()) || sink->unknownRecorded(), 3000);
        QVERIFY(sink->isClosed());
        QCOMPARE(sink->counters().unknown, quint64(1));
        QVERIFY(sink->counters().lastResult.startsWith("UNKNOWN"));
        QVERIFY(!sink->markUnknownIfOverdue(c.captureControlState())); // once only
        QCOMPARE(sink->submit(canFrame(0x323, "c")), PcanSendSink::Submit::Closed);
        QVERIFY(c.requestCaptureStop()); // the owner's watchdog stops the session; Stop waits for the call
        QTest::qWait(100);
        QVERIFY(c.captureControlState().stopInFlight || c.captureControlState().stopPending);
        api->heldCall.release(); // the call returns late
        QVERIFY(stopAndWait(c));
        const auto n = sink->counters();
        QCOMPARE(api->calls.load(), 1); // never resent, the queued second frame never written
        QCOMPARE(api->sentCount(), late == PCAN_ERROR_OK ? 1 : 0);
        QCOMPARE(n.lateAccepted, quint64(late == PCAN_ERROR_OK ? 1 : 0));
        QCOMPARE(n.lateFailed, quint64(late == PCAN_ERROR_OK ? 0 : 1));
        QCOMPARE(n.accepted, quint64(0)); QCOMPARE(n.retries, quint64(0));
        QVERIFY(n.lastResult.startsWith("UNKNOWN resolved late"));
        const auto records = closedSendRecords(*sink, c.captureControlState().directory);
        QCOMPARE(records.size(), 2);
        QVERIFY(records[0]["result"].toString().startsWith("UNKNOWN: CAN_Write did not return within 50 ms"));
        QVERIFY(records[1]["result"].toString().startsWith("UNKNOWN resolved late"));
        QCOMPARE(records[1]["id"].toString(), QStringLiteral("0x321")); QCOMPARE(records[1]["attempts"].toInt(), 1);
        QCOMPARE(records[1]["status"].toString(), QStringLiteral("0x%1").arg(quint32(late), 0, 16));
    }
    // Issue #4 7535146172 part 2: "Stop sending after UNKNOWN" off. The overdue call is UNKNOWN
    // (recorded, its ticket UNKNOWN, never resent) but the session goes on: the frame behind it is
    // written once the call returns, and the late result is recorded.
    void sendUnknownGoesOnWhenStopOff() {
        QTemporaryDir dir; auto api = std::make_shared<WriteApi>();
        api->holdCall = true;
        PCANBasicConnection c("PCAN_USBBUS1",500000,dir.path(),api,16);
        auto finish=qScopeGuard([&] { api->heldCall.release(); (void)stopAndWait(c); c.prepareForDestruction(); });
        PcanSendSink::Settings s = fastRetry(3, 1); s.writeTimeoutMs = 50; s.stopOnUnknown = false;
        QVERIFY(PcanSendSink::Settings().stopOnUnknown); // the default stops
        auto sink = std::make_shared<PcanSendSink>(PcanSendSink::Mode::IsolatedBench, s);
        QVERIFY(sendStartAndWait(c, sink));
        QVERIFY(c.sendFrames({canFrame(0x321, "a"), canFrame(0x322, "b")}));
        QVERIFY(api->writeEntered.tryAcquire(1, 3000));
        QTRY_VERIFY_WITH_TIMEOUT([&] { (void)sink->markUnknownIfOverdue(c.captureControlState()); return sink->counters().unknown == 1; }(), 3000);
        QVERIFY(!sink->isClosed()); QVERIFY(!sink->unknownRecorded());
        QVERIFY(sink->counters().lastResult.contains("sending goes on"));
        QVERIFY(!sink->markUnknownIfOverdue(c.captureControlState())); // once per call, and never a stop
        QCOMPARE(sink->counters().unknown, quint64(1));
        api->heldCall.release(); // the call returns late; the second frame follows
        QTRY_COMPARE_WITH_TIMEOUT(api->sentCount(), 2, 3000);
        QTRY_COMPARE_WITH_TIMEOUT(sink->counters().accepted, quint64(1), 3000);
        const auto n = sink->counters();
        QCOMPARE(api->calls.load(), 2); // the UNKNOWN frame was not resent
        QCOMPARE(n.lateAccepted, quint64(1));
        QVERIFY(c.captureControlState().active);
        QCOMPARE(sink->submit(canFrame(0x323, "c")), PcanSendSink::Submit::Queued);
        QTRY_COMPARE_WITH_TIMEOUT(api->sentCount(), 3, 3000);
        QCOMPARE(sink->header()["settings"].toObject()["stop_on_unknown"].toBool(), false);
        const auto records = closedSendRecords(*sink, c.captureControlState().directory);
        QVERIFY(records.size() >= 2);
        QVERIFY(records[0]["result"].toString().startsWith("UNKNOWN: CAN_Write did not return within 50 ms"));
        QVERIFY(records[1]["result"].toString().startsWith("UNKNOWN resolved late"));
    }
    // ---- Issue #4 audit 7514603428: diagnostic answers and send results ----
    void sendDiagnosticAnswersBypassDisplay() {
        QTemporaryDir dir; auto api = std::make_shared<WriteApi>();
        answerOn(*api, 0x7E0, 0x7E8, QByteArray::fromHex("04410C1AF8555555"));
        PCANBasicConnection c("PCAN_USBBUS1",500000,dir.path(),api,16);
        auto* manager = CANConManager::getInstance();
        manager->add(&c);
        auto finish=qScopeGuard([&] { (void)stopAndWait(c); manager->remove(&c); c.prepareForDestruction(); });
        int display = 0, protocol = 0;
        QList<SendTicket> results;
        auto answers = [](const QVector<CommFrame>& frames) { int n = 0; for (const auto& f : frames) n += f.frameId() == 0x7E8; return n; };
        QObject ctx;
        connect(manager, &CANConManager::framesReceived, &ctx, [&](CANConnection*, QVector<CommFrame>& f) { display += answers(f); });
        connect(manager, &CANConManager::protocolFramesReceived, &ctx, [&](CANConnection*, const QVector<CommFrame>& f) { protocol += answers(f); });
        connect(manager, &CANConManager::frameTransmitResult, &ctx, [&](const SendTicket& r) { results.append(r); });
        auto sink = std::make_shared<PcanSendSink>(PcanSendSink::Mode::IsolatedBench, fastRetry());
        QVERIFY(sendStartAndWait(c, sink));
        QVERIFY(manager->protocolFramesBySession(&c));
        c.suspend(true); // display paused: the answer still reaches the diagnostic handlers
        const SendTicket t = manager->submitFrame(canFrame(0x7E0, QByteArray::fromHex("02010C5555555555")));
        QCOMPARE(t.state, TransmitState::Queued); QVERIFY(t.id != 0);
        QTRY_COMPARE_WITH_TIMEOUT(protocol, 1, 3000);
        QTRY_COMPARE_WITH_TIMEOUT(results.size(), 1, 3000);
        QCOMPARE(results[0].id, t.id); QCOMPARE(results[0].state, TransmitState::Accepted);
        QTest::qWait(200);
        QCOMPARE(display, 0);
        QVERIFY(c.captureControlState().displayDropped >= 1);
        c.suspend(false); // display on: each answer still reaches the handlers once, not twice
        QCOMPARE(manager->submitFrame(canFrame(0x7E0, QByteArray::fromHex("02010D5555555555"))).state, TransmitState::Queued);
        QTRY_COMPARE_WITH_TIMEOUT(protocol, 2, 3000);
        QTRY_COMPARE_WITH_TIMEOUT(display, 1, 3000);
        QVERIFY(stopAndWait(c));
        QTest::qWait(200);
        QCOMPARE(protocol, 2); QCOMPARE(display, 1); // also nothing given again after Stop
        QCOMPARE(sink->counters().receiveDropped, quint64(0));
        QVERIFY(sink->counters().received >= 2);
    }
    void sendDeliveryIsBounded() {
        PcanSendSink sink(PcanSendSink::Mode::IsolatedBench, fastRetry());
        int wakes = 0;
        sink.setDeliveryWake([&] { ++wakes; });
        const int buffer = PcanSendSink::Settings().deliveryBuffer;
        QCOMPARE(buffer, 8192); // the default of the setting (issue #4 7535146172 part 2)
        for (int i = 0; i < buffer + 5; ++i) sink.offer(canFrame(0x7E8, "ab")); // the GUI is not taking them
        QCOMPARE(wakes, 1); // one wake until the owner takes the delivery
        const auto n = sink.counters();
        QCOMPARE(n.received, quint64(buffer + 5));
        QCOMPARE(n.receiveDropped, quint64(5));
        QCOMPARE(sink.takeDelivery().frames.size(), buffer);
        sink.offer(canFrame(0x7E8, "cd"));
        QCOMPARE(wakes, 2);
        QCOMPARE(sink.takeDelivery().frames.size(), 1);
        QCOMPARE(sink.summary().value("counters").toObject().value("receive_dropped").toInt(), 5);
        QTemporaryDir dir;
        const auto records = closedSendRecords(sink, dir.path());
        QVERIFY(!records.isEmpty() && records.constLast()["result"].toString().startsWith("receive delivery full"));
    }
    void sendTicketsCarryFinalState() {
        auto* manager = CANConManager::getInstance();
        QMap<quint64, QList<TransmitState>> results;
        QObject ctx;
        connect(manager, &CANConManager::frameTransmitResult, &ctx, [&](const SendTicket& r) { results[r.id].append(r.state); });
        {   // refused without a session, refused as not a valid frame, then a driver failure
            QTemporaryDir dir; auto api = std::make_shared<WriteApi>();
            PCANBasicConnection c("PCAN_USBBUS1",500000,dir.path(),api,16);
            manager->add(&c);
            auto finish=qScopeGuard([&] { (void)stopAndWait(c); manager->remove(&c); c.prepareForDestruction(); });
            SendTicket t = manager->submitFrame(canFrame(0x7E0, QByteArray::fromHex("02010C")));
            QCOMPARE(t.state, TransmitState::Refused); QCOMPARE(t.id, quint64(0)); QVERIFY(t.detail.contains("send session"));
            auto sink = std::make_shared<PcanSendSink>(PcanSendSink::Mode::IsolatedBench, fastRetry());
            QVERIFY(sendStartAndWait(c, sink));
            t = manager->submitFrame(canFrame(0x800, QByteArray::fromHex("01"))); // over 11 bits: not a valid frame
            QCOMPARE(t.state, TransmitState::Refused); QVERIFY(t.detail.startsWith("refused:"));
            { QMutexLocker lock(&api->mutex); api->script = {PCAN_ERROR_BUSOFF}; }
            t = manager->submitFrame(canFrame(0x7E0, QByteArray::fromHex("02010C5555555555")));
            QCOMPARE(t.state, TransmitState::Queued);
            QTRY_VERIFY_WITH_TIMEOUT(results.contains(t.id), 3000);
            QCOMPARE(results[t.id], QList<TransmitState>{TransmitState::Failed});
            QTRY_VERIFY_WITH_TIMEOUT(!c.captureControlState().active, 4000); // a driver error ends the session
            QCOMPARE(manager->submitFrame(canFrame(0x7E0, QByteArray::fromHex("02010C"))).state, TransmitState::Refused);
            QCOMPARE(api->calls.load(), 1);
        }
        {   // UNKNOWN, then the late result of the same call; the frame queued behind it is not sent
            QTemporaryDir dir; auto api = std::make_shared<WriteApi>();
            api->holdCall = true;
            PCANBasicConnection c("PCAN_USBBUS1",500000,dir.path(),api,16);
            manager->add(&c);
            auto finish=qScopeGuard([&] { api->heldCall.release(); (void)stopAndWait(c); manager->remove(&c); c.prepareForDestruction(); });
            PcanSendSink::Settings s = fastRetry(3, 1); s.writeTimeoutMs = 50;
            auto sink = std::make_shared<PcanSendSink>(PcanSendSink::Mode::IsolatedBench, s);
            QVERIFY(sendStartAndWait(c, sink));
            const SendTicket held = manager->submitFrame(canFrame(0x321, "a"));
            const SendTicket behind = manager->submitFrame(canFrame(0x322, "b"));
            QCOMPARE(held.state, TransmitState::Queued); QCOMPARE(behind.state, TransmitState::Queued);
            QVERIFY(api->writeEntered.tryAcquire(1, 3000));
            QTRY_VERIFY_WITH_TIMEOUT(sink->markUnknownIfOverdue(c.captureControlState()) || sink->unknownRecorded(), 3000);
            QTRY_VERIFY_WITH_TIMEOUT(results.contains(held.id) && results.contains(behind.id), 3000);
            QCOMPARE(results[held.id], QList<TransmitState>{TransmitState::Unknown});
            QCOMPARE(results[behind.id], QList<TransmitState>{TransmitState::NotSent});
            QVERIFY(c.requestCaptureStop());
            api->heldCall.release(); // the call returns late
            QVERIFY(stopAndWait(c));
            QTRY_COMPARE_WITH_TIMEOUT(results[held.id].size(), 2, 3000);
            QCOMPARE(results[held.id], (QList<TransmitState>{TransmitState::Unknown, TransmitState::LateAccepted}));
            QCOMPARE(api->calls.load(), 1); // never resent; the queued one never written
        }
    }
    void obd2ReplyTimeoutStartsWhenDriverTakesRequest() {
        QVector<CommFrame> model;
        quint64 nextId = 0; int sends = 0; TransmitState next = TransmitState::Queued;
        ISOTP_HANDLER isotp(model, ISOTP_HANDLER::TicketSendCallback([&](const CommFrame&) {
                                ++sends; SendTicket t; t.state = next;
                                if (next == TransmitState::Queued) t.id = ++nextId; else t.detail = "test refusal";
                                return t; }),
                            [] { return 1; }, [](ISOTP_HANDLER*) { return QMetaObject::Connection(); }, 0);
        qint64 now = 0;
        Obd2Poller poller(&isotp, [&] { return now; });
        poller.setReplyTimeout(50); poller.setSendTimeout(1000);
        QStringList notSent; int timedOut = 0;
        QObject ctx;
        connect(&poller, &Obd2Poller::requestNotSent, &ctx, [&](quint32, const QByteArray&, const QString& why) { notSent << why; });
        connect(&poller, &Obd2Poller::requestTimedOut, &ctx, [&] { ++timedOut; });
        auto result = [&](quint64 id, TransmitState state) { SendTicket r; r.id = id; r.state = state; r.detail = "test"; isotp.transmitResult(r); };
        // Queued: waiting in the send queue or for the driver is not the ECU's reply time.
        QVERIFY(poller.request(0x7E8, QByteArray::fromHex("010C")));
        QCOMPARE(sends, 1);
        now = 500; poller.service();
        QCOMPARE(timedOut, 0); QVERIFY(notSent.isEmpty());
        result(1, TransmitState::Accepted); // the driver took it at 500 ms: the reply time starts
        now = 540; poller.service(); QCOMPARE(timedOut, 0);
        now = 551; poller.service(); QCOMPARE(timedOut, 1); QVERIFY(notSent.isEmpty());
        // No driver result within the send timeout: UNKNOWN, not resent.
        QVERIFY(poller.request(0x7E8, QByteArray::fromHex("010D")));
        QCOMPARE(sends, 2);
        now += 1001; poller.service();
        QCOMPARE(notSent.size(), 1); QVERIFY(notSent[0].contains("no driver result"));
        // Driver failure: the request ends, never resent.
        now += 100; QVERIFY(poller.request(0x7E8, QByteArray::fromHex("010E")));
        QCOMPARE(sends, 3);
        result(99, TransmitState::Failed); // another ticket: ignored
        QCOMPARE(notSent.size(), 1);
        result(3, TransmitState::Failed);
        QCOMPARE(notSent.size(), 2); QVERIFY(notSent[1].startsWith("failed"));
        // Refused: reported at once, nothing sent.
        next = TransmitState::Refused;
        now += 100; QVERIFY(poller.request(0x7E8, QByteArray::fromHex("010F")));
        QCOMPARE(notSent.size(), 3); QVERIFY(notSent[2].contains("test refusal"));
        QCOMPARE(sends, 4);
        now += 2000; poller.service();
        QCOMPARE(sends, 4); QCOMPARE(poller.stats().notSent, 3); QCOMPARE(poller.stats().timeouts, 1);
    }
    void obd2RequestAnswerLoopThroughSession() {
        QTemporaryDir dir; auto api = std::make_shared<WriteApi>();
        answerOn(*api, 0x7E0, 0x7E8, QByteArray::fromHex("04410C1AF8555555"));
        PCANBasicConnection c("PCAN_USBBUS1",500000,dir.path(),api,16);
        auto* manager = CANConManager::getInstance();
        manager->add(&c);
        auto finish=qScopeGuard([&] { (void)stopAndWait(c); manager->remove(&c); c.prepareForDestruction(); });
        QVector<CommFrame> model;
        // As HandlerFactory::createISOTPHandler, without the main window.
        ISOTP_HANDLER isotp(model, ISOTP_HANDLER::TicketSendCallback([](const CommFrame& f) { return CANConManager::getInstance()->submitFrame(f); }),
                            [] { return CANConManager::getInstance()->getNumBuses(); },
                            [](ISOTP_HANDLER* h) {
                                return QObject::connect(CANConManager::getInstance(), &CANConManager::protocolFramesReceived, h,
                                                        [h](CANConnection*, const QVector<CommFrame>& f) { h->rapidFrames(f); });
                            }, 0);
        connect(manager, &CANConManager::frameTransmitResult, &isotp, &ISOTP_HANDLER::transmitResult);
        connect(manager, &CANConManager::frameConfirmed, &isotp, &ISOTP_HANDLER::frameConfirmed);
        auto sink = std::make_shared<PcanSendSink>(PcanSendSink::Mode::IsolatedBench, fastRetry());
        QVERIFY(sendStartAndWait(c, sink));
        c.suspend(true); // display paused for the whole exchange
        Obd2Poller poller(&isotp);
        poller.setReplyTimeout(500);
        QList<quint8> updated; int timedOut = 0, notSent = 0;
        QObject ctx;
        connect(&poller, &Obd2Poller::pidUpdated, &ctx, [&](quint32 ecu, quint8 pid) { if (ecu == 0x7E8) updated << pid; });
        connect(&poller, &Obd2Poller::requestTimedOut, &ctx, [&] { ++timedOut; });
        connect(&poller, &Obd2Poller::requestNotSent, &ctx, [&] { ++notSent; });
        QVERIFY(poller.request(0x7E8, QByteArray::fromHex("010C")));
        QTRY_COMPARE_WITH_TIMEOUT(updated.size(), 1, 3000);
        QCOMPARE(updated[0], quint8(0x0C));
        QCOMPARE(timedOut, 0); QCOMPARE(notSent, 0);
        QCOMPARE(poller.stats().replies, 1);
        QCOMPARE(sink->counters().accepted, quint64(1));
        { QMutexLocker lock(&api->mutex); QCOMPARE(api->sent.size(), 1); QCOMPARE(quint32(api->sent[0].ID), 0x7E0u);
          QCOMPARE(QByteArray(reinterpret_cast<const char*>(api->sent[0].DATA), 3), QByteArray::fromHex("02010C")); }
    }
    void sendStopDuringRetryBackoff() {
        QTemporaryDir dir; auto api = std::make_shared<WriteApi>();
        api->defaultResult = PCAN_ERROR_QXMTFULL;
        PCANBasicConnection c("PCAN_USBBUS1",500000,dir.path(),api,16);
        auto finish=qScopeGuard([&] { (void)stopAndWait(c); c.prepareForDestruction(); });
        auto sink = std::make_shared<PcanSendSink>(PcanSendSink::Mode::IsolatedBench, fastRetry(5, 100));
        QVERIFY(sendStartAndWait(c, sink));
        QVERIFY(c.sendFrame(canFrame(0x321, "a")));
        QVERIFY(api->writeEntered.tryAcquire(1, 3000));
        sink->close("Stop"); // as the session owner does before requesting Stop
        QVERIFY(stopAndWait(c));
        const auto n = sink->counters();
        QVERIFY2(api->calls.load() <= 2, qPrintable(QString::number(api->calls.load()))); // the 100 ms backoff ends at once
        QCOMPARE(api->sentCount(), 0);
        QCOMPARE(n.failed, quint64(0)); QCOMPARE(n.accepted, quint64(0)); QCOMPARE(n.notSent, quint64(1));
        QVERIFY(!c.captureControlState().failed);
    }

    // Issue #4 7526447639 / 7533130257: the send, AFM and diagnostic parameters are set in File >
    // BlueV8 Settings (tested in p1/tst_ui.cpp, bluev8SettingsWindow); this window only opens it.
    void sendSessionWindowModesAndUnknownStop() {
        QTemporaryDir dir; auto api = std::make_shared<WriteApi>();
        auto* c = new PCANBasicConnection("PCAN_USBBUS1",500000,dir.path(),api,16);
        auto* manager = CANConManager::getInstance(); manager->add(c);
        auto finish=qScopeGuard([&] {
            api->heldCall.release(); (void)stopAndWait(*c);
            manager->remove(c); if (c->prepareForDestruction()) delete c;
            QSettings().remove("ActiveSend");
        });
        SendSessionWindow window;
        // Issue #4 7534909702: "Send frames", checked by default, is the only choice: no modes,
        // confirmations or Start/Stop of its own (the main window's Start/Stop start and end it).
        auto* sendFrames = window.findChild<QCheckBox*>("sendFrames");
        QVERIFY(sendFrames && sendFrames->isChecked() && window.sendingChosen());
        for (const char* name : {"startButton", "stopButton", "modePassive", "modeBench", "modeVehicle",
                                 "confirmBench", "confirmAuthorized", "confirmStationary", "confirmRisk"})
            QVERIFY2(!window.findChild<QWidget*>(QLatin1String(name)), name);
        // Issue #4 7522385094 / 7523539011: this (BlueV8) window has no OBD-II button; daily
        // diagnostics go through JS. SavvyCAN's own OBD-II Poller (Send Frames menu) is kept.
        QStringList tools;
        for (auto* b : window.findChildren<QPushButton*>()) tools << b->text();
        QVERIFY2(!tools.join(' ').contains("OBD-II"), qPrintable(tools.join(", ")));
        // Issue #4 7533210212: no shortcuts to the manual sending tools either (the JS logic sends);
        // the Frame Sender and the UDS Scanner stay in SavvyCAN's own menus.
        QVERIFY2(!tools.join(' ').contains("Frame Sender") && !tools.join(' ').contains("UDS Scanner"), qPrintable(tools.join(", ")));
        QSignalSpy settingsAsked(&window, &SendSessionWindow::openSettings);
        window.findChild<QPushButton*>("openSettings")->click();
        QCOMPARE(settingsAsked.count(), 1);
        QCOMPARE(SendSessionWindow::sendConnection(), static_cast<CANConnection*>(c));
        QString why;
        QVERIFY2(window.readyToStart(&why), qPrintable(why));
        {
            PcanSendSink::Settings saved; // as File > BlueV8 Settings saves them
            saved.writeTimeoutMs = 50;
            saved.retries = 2;
            saved.save();
        }
        QVERIFY(window.startSession(QStringLiteral("bench")));
        QTRY_VERIFY_WITH_TIMEOUT(c->captureControlState().active && !c->captureControlState().startInFlight, 4000);
        QVERIFY(window.running());
        QVERIFY(!sendFrames->isEnabled()); // fixed while sending
        QVERIFY(!window.readyToStart()); // one session at a time
        QCOMPARE(window.session()->mode(), PcanSendSink::Mode::IsolatedBench);
        QCOMPARE(window.session()->settings().writeTimeoutMs, 50); // the saved settings, read at Start
        api->holdCall = true;
        // Any valid Classic CAN frame goes out (no read-only list), a clear-DTC request included.
        QVERIFY(c->sendFrame(canFrame(0x7E0, QByteArray::fromHex("0414FFFFFF"))));
        QVERIFY(api->writeEntered.tryAcquire(1, 3000));
        // The window's watchdog marks UNKNOWN and requests Stop by itself.
        QTRY_VERIFY_WITH_TIMEOUT(window.session()->unknownRecorded(), 3000);
        QTRY_VERIFY_WITH_TIMEOUT(c->captureControlState().stopInFlight || c->captureControlState().stopPending, 3000);
        QVERIFY(!c->sendFrame(canFrame(0x7DF, QByteArray::fromHex("02010D"))));
        api->heldCall.release();
        QTRY_VERIFY_WITH_TIMEOUT(!window.running(), 6000);
        QCOMPARE(api->calls.load(), 1);
        // send-session.jsonl is closed after the session (and its diagnostics record) ends.
        const QString sendPath = QDir(c->captureControlState().directory).filePath("send-session.jsonl");
        auto lastLine = [&] { const auto l = jsonLines(sendPath); return l.isEmpty() ? QJsonObject() : l.constLast(); };
        QTRY_COMPARE_WITH_TIMEOUT(lastLine().value("type").toString(), QStringLiteral("final"), 6000);
        QCOMPARE(jsonLines(sendPath).constFirst().value("mode").toString(), QStringLiteral("send"));
        const auto counts = lastLine().value("counters").toObject();
        QCOMPARE(counts.value("unknown").toInt(), 1); QCOMPARE(counts.value("late_accepted").toInt(), 1);
        QVERIFY(window.statusText().contains("UNKNOWN")); // savvycan-cap#7: in the capture status tool tip
        QTRY_VERIFY(sendFrames->isEnabled());
        QCOMPARE(c->captureControlState().active, false);
    }
    // Issue #4 7516969432: the send session's diagnostics record.
    static QList<QJsonObject> diagnosticsLines(const QString& folder) {
        QList<QJsonObject> out;
        QFile f(QDir(folder).filePath("diagnostics.jsonl"));
        if (!f.open(QIODevice::ReadOnly)) return out;
        for (const auto& line : f.readAll().split('\n')) {
            const auto d = QJsonDocument::fromJson(line);
            if (d.isObject()) out << d.object();
        }
        return out;
    }
    // The record itself: entries wait for the folder, the queue is bounded, an overflow and a
    // write failure are counted and visible, and only the final line makes a record complete.
    void diagnosticsLogBoundedAndFinal() {
        QTemporaryDir dir; QVERIFY(dir.isValid());
        auto folderFor = [&](const char* name) { QDir(dir.path()).mkpath(name); return dir.filePath(name); };
        QString error;
        {
            const QString folder = folderFor("ok");
            JsonlLog log(DiagnosticsRecord::fileName());
            log.add(QJsonObject{{"event", "early"}}); // before the session folder is known
            QVERIFY2(log.open(folder, DiagnosticsRecord::header("send"), &error), qPrintable(error));
            QVERIFY(!log.open(folder, DiagnosticsRecord::header("send"), &error)); // one record per session
            for (int i = 0; i < 100; ++i) log.add(QJsonObject{{"event", "e"}, {"n", i}});
            QVERIFY(!log.finished());
            log.finish("test done");
            QVERIFY(log.waitFinished(5000));
            log.add(QJsonObject{{"event", "late"}}); // after the end: not counted, not written
            const auto all = diagnosticsLines(folder);
            QCOMPARE(all.size(), 103); // header, 101 entries, final
            QCOMPARE(all.first().value("type").toString(), QStringLiteral("header"));
            QCOMPARE(all.first().value("mode").toString(), QStringLiteral("send"));
            QCOMPARE(all.first().value("session_folder").toString(), QStringLiteral("ok"));
            QCOMPARE(all[1].value("event").toString(), QStringLiteral("early"));
            for (int i = 1; i <= 101; ++i) QCOMPARE(all[i].value("seq").toInt(), i);
            const QJsonObject fin = all.last();
            QCOMPARE(fin.value("type").toString(), QStringLiteral("final"));
            QCOMPARE(fin.value("reason").toString(), QStringLiteral("test done"));
            QCOMPARE(fin.value("entries_added").toInt(), 101); QCOMPARE(fin.value("entries_written").toInt(), 101);
            QVERIFY(fin.value("complete").toBool());
            const QJsonObject sum = log.summary();
            QCOMPARE(sum.value("file").toString(), QStringLiteral("diagnostics.jsonl"));
            QVERIFY(sum.value("complete").toBool()); QVERIFY(sum.value("finalized").toBool());
            QCOMPARE(sum.value("entries_written").toInt(), 101);
        }
        {
            // The queue is bounded. With the writer held back, what does not fit is counted and
            // marked in the file; the gap in seq shows which entries are missing.
            const QString folder = folderFor("full");
            // Issue #4 7535146172 part 2: the capacity is a setting (default 10000 since issue #4
            // 7536403933, was 4096); here 64.
            QCOMPARE(JsonlLog::DefaultQueueCapacity, 10000);
            const int capacity = 64, extra = 10;
            JsonlLog log(DiagnosticsRecord::fileName(), capacity);
            log.holdWriterForTest = true;
            QVERIFY2(log.open(folder, DiagnosticsRecord::header("send"), &error), qPrintable(error));
            for (int i = 0; i < capacity + extra; ++i) log.add(QJsonObject{{"n", i}});
            QCOMPARE(log.counters().dropped, quint64(extra));
            QCOMPARE(log.counters().written, quint64(0));
            log.holdWriterForTest = false;
            QTRY_COMPARE_WITH_TIMEOUT(log.counters().written, quint64(capacity), 5000);
            log.add(QJsonObject{{"n", "after"}});
            log.finish("full test");
            QVERIFY(log.waitFinished(5000));
            const auto all = diagnosticsLines(folder);
            QCOMPARE(all.size(), capacity + 4); // header, the queued entries, overflow marker, one more, final
            const QJsonObject marker = all[capacity + 1];
            QCOMPARE(marker.value("type").toString(), QStringLiteral("overflow"));
            QCOMPARE(marker.value("dropped").toInt(), extra);
            QCOMPARE(all[capacity].value("seq").toInt(), capacity);
            QCOMPARE(all[capacity + 2].value("seq").toInt(), capacity + extra + 1);
            const QJsonObject fin = all.last();
            QCOMPARE(fin.value("type").toString(), QStringLiteral("final"));
            QCOMPARE(fin.value("dropped_queue_full").toInt(), extra);
            QCOMPARE(fin.value("entries_added").toInt(), capacity + extra + 1);
            QCOMPARE(fin.value("entries_written").toInt(), capacity + 1);
            QVERIFY(!fin.value("complete").toBool());
            QVERIFY(!log.summary().value("complete").toBool());
        }
        {
            // A write failure: what follows is counted as lost and no final line claims the rest.
            const QString folder = folderFor("fail");
            JsonlLog log(DiagnosticsRecord::fileName());
            QVERIFY2(log.open(folder, DiagnosticsRecord::header("send"), &error), qPrintable(error));
            log.failAfterLinesForTest = 3; // the header and two entries
            for (int i = 0; i < 5; ++i) log.add(QJsonObject{{"n", i}});
            log.finish("fail test");
            QVERIFY(log.waitFinished(5000));
            const auto n = log.counters();
            QVERIFY(n.writeFailed); QVERIFY(n.finished); QVERIFY(!n.error.isEmpty());
            QCOMPARE(n.written, quint64(2)); QCOMPARE(n.lost, quint64(3));
            const auto all = diagnosticsLines(folder);
            QCOMPARE(all.size(), 3);
            QVERIFY(all.last().value("type").toString() != QStringLiteral("final"));
            const QJsonObject sum = log.summary();
            QVERIFY(sum.value("write_failed").toBool()); QVERIFY(!sum.value("complete").toBool());
            QCOMPARE(sum.value("lost_write_failed").toInt(), 3);
        }
        {
            // No session folder was ever known: nothing is written, and the summary says so.
            JsonlLog log(DiagnosticsRecord::fileName());
            log.add(QJsonObject{{"n", 1}});
            log.finish("never opened");
            QVERIFY(log.finished());
            const QJsonObject sum = log.summary();
            QVERIFY(!sum.value("opened").toBool()); QVERIFY(!sum.value("complete").toBool());
            QCOMPARE(sum.value("entries_added").toInt(), 1); QCOMPARE(sum.value("entries_written").toInt(), 0);
            // An existing record is never overwritten.
            JsonlLog second(DiagnosticsRecord::fileName());
            QVERIFY(!second.open(folderFor("ok"), DiagnosticsRecord::header("send"), &error));
            QVERIFY2(error.contains("cannot create"), qPrintable(error));
            QVERIFY(second.counters().writeFailed);
            QCOMPARE(diagnosticsLines(folderFor("ok")).size(), 103);
        }
        // The handlers' side: nothing without a session; with one, time, source and event are added.
        QVERIFY(!DiagnosticNotes::active());
        QList<QJsonObject> got;
        DiagnosticNotes::setSink([&](QJsonObject e) { got << e; });
        QVERIFY(DiagnosticNotes::active());
        DiagnosticNotes::note("obd2", "result", QJsonObject{{"pid", "0x0C"}});
        DiagnosticNotes::setSink({});
        QVERIFY(!DiagnosticNotes::active());
        DiagnosticNotes::note("obd2", "result", QJsonObject{{"pid", "0x0D"}});
        QCOMPARE(got.size(), 1);
        QCOMPARE(got[0].value("source").toString(), QStringLiteral("obd2"));
        QCOMPARE(got[0].value("event").toString(), QStringLiteral("result"));
        QCOMPARE(got[0].value("pid").toString(), QStringLiteral("0x0C"));
        QVERIFY(!got[0].value("utc").toString().isEmpty());
        // Vehicle identification never reaches the record, as text or as hex: only its length does.
        const QByteArray identifier("TESTVIN0000000001");
        for (const char* prefix : {"490201", "62F190", "62F18C"}) {
            QJsonObject o;
            DiagnosticNotes::putPayload(o, QByteArray::fromHex(prefix) + identifier);
            const QByteArray text = QJsonDocument(o).toJson().toUpper();
            QCOMPARE(o.value("payload").toString(), QStringLiteral("REDACTED"));
            QCOMPARE(o.value("payload_bytes").toInt(), 20);
            QVERIFY(!o.value("payload_redacted").toString().isEmpty());
            QVERIFY(!text.contains("TESTVIN")); QVERIFY(!text.contains("54 45 53 54"));
        }
        QJsonObject plain;
        DiagnosticNotes::putPayload(plain, QByteArray::fromHex("410C1AF8"), "answer");
        QCOMPARE(plain.value("answer").toString(), QStringLiteral("41 0C 1A F8"));
        QCOMPARE(DiagnosticNotes::hexId(0x7E8), QStringLiteral("0x7E8"));
        QCOMPARE(DiagnosticNotes::hexByte(0x0C), QStringLiteral("0x0C"));
    }
    // A send session (Trace off) is judged by its records: no TRC file is expected, and
    // send-session.jsonl and diagnostics.jsonl are checked, hashed and packed with the session.
    void acceptanceSendSessionRecords() {
        QTemporaryDir root; QVERIFY(root.isValid());
        const QString folder = QDir(root.path()).filePath("send-a"); QVERIFY(QDir().mkpath(folder));
        const QJsonObject session{{"session_id", "send-a"}, {"trace_filename_prefix", "20261208T100000000_"},
            {"mode", "active Classic CAN send session: the frames the JS logic sends (Send frames)"},
            {"trace", "not used: Trace never enabled; no TRC file is recorded"}};
        writeFile(QDir(folder).filePath("session.json"), QJsonDocument(session).toJson());
        writeFile(QDir(folder).filePath("health.jsonl"), "{}\n");
        const QString sendPath = QDir(folder).filePath("send-session.jsonl"), recordPath = QDir(folder).filePath("diagnostics.jsonl");
        const QByteArray header = "{\"type\":\"header\",\"schema\":1}\n";
        const QByteArray entry = "{\"seq\":1,\"source\":\"isotp\",\"event\":\"request\"}\n";
        auto finalLine = [](bool complete, int written, int dropped) {
            return QJsonDocument(QJsonObject{{"type", "final"}, {"reason", "session ended"}, {"entries_written", written},
                {"dropped_queue_full", dropped}, {"lost_write_failed", 0}, {"complete", complete}}).toJson(QJsonDocument::Compact) + '\n';
        };
        // send-session.jsonl (issue #4 7536403933): a header, one record line, and (closed) a final
        // line with the counters and the summary of diagnostics.jsonl.
        auto sendReport = [](const QJsonObject& diagnostics, qint64 receiveDropped = 0, qint64 resultsDropped = 0,
                             bool counters = true, bool closed = true, int dropped = 0) {
            QByteArray out = QJsonDocument(QJsonObject{{"type", "header"}, {"schema", 2}, {"mode", "send"}}).toJson(QJsonDocument::Compact) + '\n';
            out += QJsonDocument(QJsonObject{{"type", "record"}, {"seq", 1}, {"id", "0x123"}}).toJson(QJsonDocument::Compact) + '\n';
            if (!closed) return out;
            QJsonObject fin{{"type", "final"}, {"reason", "session ended"}, {"entries_written", 1}, {"dropped_queue_full", dropped},
                            {"lost_write_failed", 0}, {"complete", dropped == 0}};
            if (counters) fin.insert("counters", QJsonObject{{"received", 10}, {"receive_dropped", receiveDropped}, {"results_dropped", resultsDropped}});
            if (!diagnostics.isEmpty()) fin.insert("diagnostics", diagnostics);
            return out + QJsonDocument(fin).toJson(QJsonDocument::Compact) + '\n';
        };
        // The session says it sent, but neither record is there: UNKNOWN, not a pass.
        auto r = Acceptance::checkSession(folder);
        QVERIFY(row(r, "TRC volumes") && row(r, "Trace closed") && row(r, "Send session record") && row(r, "Diagnostics record"));
        QCOMPARE(row(r, "TRC volumes")->mark, Acceptance::Mark::Info); // Trace off: no TRC file is expected
        QCOMPARE(row(r, "Trace closed")->mark, Acceptance::Mark::Info);
        QCOMPARE(row(r, "Send session record")->mark, Acceptance::Mark::Unknown);
        QCOMPARE(row(r, "Diagnostics record")->mark, Acceptance::Mark::Unknown);
        // Both records complete: both pass and both are hashed as inputs of the check.
        writeFile(sendPath, sendReport(QJsonObject()));
        writeFile(recordPath, header + entry + finalLine(true, 1, 0));
        r = Acceptance::checkSession(folder);
        QCOMPARE(row(r, "Send session record")->mark, Acceptance::Mark::Pass);
        QVERIFY2(row(r, "Send session record")->detail.contains("1 frame record"), qPrintable(row(r, "Send session record")->detail));
        QCOMPARE(row(r, "Diagnostics record")->mark, Acceptance::Mark::Pass);
        QStringList inputs; for (const auto& in : r.inputs) inputs << in.name;
        QVERIFY(inputs.contains("send-session.jsonl")); QVERIFY(inputs.contains("diagnostics.jsonl"));
        // Packed with the session, in the manifest, and the acceptance result covers them.
        QString error; QVERIFY2(Acceptance::save(r, &error), qPrintable(error));
        auto zip = SessionZip::pack(folder);
        QVERIFY2(zip.ok, qPrintable(zip.error));
        QStringList names; for (const auto& e : zip.entries) names << e.name;
        for (const char* name : {"session.json", "health.jsonl", "acceptance.json", "send-session.jsonl", "diagnostics.jsonl"})
            QVERIFY2(names.contains(QLatin1String(name)), name);
        QVERIFY2(zip.acceptance == QStringLiteral("current"), qPrintable(zip.acceptance + ": " + zip.acceptanceDetail));
        QList<SessionZip::Entry> listed;
        QVERIFY2(SessionZip::verify(zip.zipPath, &error, &listed), qPrintable(error));
        QStringList listedNames; for (const auto& e : listed) listedNames << e.name;
        QVERIFY(listedNames.contains("send-session.jsonl")); QVERIFY(listedNames.contains("diagnostics.jsonl"));
        QVERIFY(SessionZip::isFinalZip(zip.zipPath));
        // A record changed after the check is not what was checked, and the ZIP says so.
        writeFile(recordPath, header + entry + entry + finalLine(true, 2, 0));
        zip = SessionZip::pack(folder);
        QVERIFY2(zip.ok, qPrintable(zip.error));
        QCOMPARE(zip.acceptance, QStringLiteral("stale"));
        QVERIFY2(zip.acceptanceDetail.contains("diagnostics.jsonl"), qPrintable(zip.acceptanceDetail));
        // Issue #4 7522133770 item 2: a complete record of a session that lost received frames or
        // send results on the way to the handlers is not complete evidence; each loss is named.
        writeFile(recordPath, header + entry + finalLine(true, 1, 0));
        writeFile(sendPath, sendReport(QJsonObject(), 2, 0));
        r = Acceptance::checkSession(folder);
        QCOMPARE(row(r, "Diagnostics record")->mark, Acceptance::Mark::Fail);
        QVERIFY2(row(r, "Diagnostics record")->detail.contains("NOT complete: 2 received frame(s)")
                 && row(r, "Diagnostics record")->detail.contains("0 send result(s)"), qPrintable(row(r, "Diagnostics record")->detail));
        writeFile(sendPath, sendReport(QJsonObject(), 0, 4));
        r = Acceptance::checkSession(folder);
        QCOMPARE(row(r, "Diagnostics record")->mark, Acceptance::Mark::Fail);
        QVERIFY2(row(r, "Diagnostics record")->detail.contains("4 send result(s) not given"), qPrintable(row(r, "Diagnostics record")->detail));
        // Without the delivery counters a closed record is INCOMPLETE, never a pass.
        writeFile(sendPath, sendReport(QJsonObject(), 0, 0, false));
        r = Acceptance::checkSession(folder);
        QCOMPARE(row(r, "Diagnostics record")->mark, Acceptance::Mark::Unknown);
        QVERIFY2(row(r, "Diagnostics record")->detail.contains("INCOMPLETE"), qPrintable(row(r, "Diagnostics record")->detail));
        writeFile(sendPath, sendReport(QJsonObject()));
        // Entries that did not fit the queue: the record is closed, and it is a failure; delivery
        // losses are added to it.
        writeFile(recordPath, header + entry + finalLine(false, 1, 3));
        r = Acceptance::checkSession(folder);
        QCOMPARE(row(r, "Diagnostics record")->mark, Acceptance::Mark::Fail);
        QVERIFY2(row(r, "Diagnostics record")->detail.contains("3 not recorded"), qPrintable(row(r, "Diagnostics record")->detail));
        writeFile(sendPath, sendReport(QJsonObject(), 5, 1));
        r = Acceptance::checkSession(folder);
        QVERIFY2(row(r, "Diagnostics record")->detail.contains("3 not recorded")
                 && row(r, "Diagnostics record")->detail.contains("also 5 received frame(s)"), qPrintable(row(r, "Diagnostics record")->detail));
        writeFile(sendPath, sendReport(QJsonObject()));
        // No final line: UNKNOWN; a failure when the send report says that writing failed.
        writeFile(recordPath, header + entry);
        r = Acceptance::checkSession(folder);
        QCOMPARE(row(r, "Diagnostics record")->mark, Acceptance::Mark::Unknown);
        writeFile(sendPath, sendReport(QJsonObject{{"write_failed", true}, {"error", "disk full"}}));
        r = Acceptance::checkSession(folder);
        QCOMPARE(row(r, "Diagnostics record")->mark, Acceptance::Mark::Fail);
        QVERIFY(row(r, "Diagnostics record")->detail.contains("disk full"));
        // A send record that cannot be read is a failure; one without its final line (cut off, or
        // still being written) is UNKNOWN; one closed with records missing (queue full) fails.
        writeFile(sendPath, "not json");
        r = Acceptance::checkSession(folder);
        QCOMPARE(row(r, "Send session record")->mark, Acceptance::Mark::Fail);
        writeFile(sendPath, sendReport(QJsonObject(), 0, 0, true, false));
        r = Acceptance::checkSession(folder);
        QCOMPARE(row(r, "Send session record")->mark, Acceptance::Mark::Unknown);
        QVERIFY2(row(r, "Send session record")->detail.contains("no final line"), qPrintable(row(r, "Send session record")->detail));
        writeFile(sendPath, sendReport(QJsonObject(), 0, 0, true, true, 7));
        r = Acceptance::checkSession(folder);
        QCOMPARE(row(r, "Send session record")->mark, Acceptance::Mark::Fail);
        QVERIFY2(row(r, "Send session record")->detail.contains("7 not recorded (queue full)"), qPrintable(row(r, "Send session record")->detail));
        // A Trace session is judged as before: received frames without any TRC file fail.
        QJsonObject traced = session; traced.remove("trace"); traced.remove("mode");
        traced["final_state"] = QJsonObject{{"received_frame_count", 5}};
        QVERIFY(QFile::remove(sendPath)); QVERIFY(QFile::remove(recordPath));
        writeFile(QDir(folder).filePath("session.json"), QJsonDocument(traced).toJson());
        r = Acceptance::checkSession(folder);
        QVERIFY(row(r, "TRC volumes")->mark != Acceptance::Mark::Info);
        QVERIFY(!row(r, "Send session record")); QVERIFY(!row(r, "Diagnostics record"));
    }
    // Issue #19 item 6: a send session that starts and ends while the window's ticks do not run
    // (a busy GUI thread, a fault at once) still gets send-session.jsonl and diagnostics.jsonl in
    // its folder, with what was queued for them, and the folder is then released and named.
    void sendSessionRecordsWithoutActiveTick() {
        QTemporaryDir dir; auto api = std::make_shared<WriteApi>();
        api->traceContent = trcHeader() + trcRecord(1, 0.1, "Rx         07E8  8  04 41 0C 1A F8 55 55 55");
        auto* c = new PCANBasicConnection("PCAN_USBBUS1",500000,dir.path(),api,16);
        auto* manager = CANConManager::getInstance(); manager->add(c);
        auto finish=qScopeGuard([&] {
            (void)stopAndWait(*c);
            manager->remove(c); if (c->prepareForDestruction()) delete c;
            QSettings().remove("ActiveSend");
        });
        SendSessionWindow window;
        QObject ctx; QStringList recorded;
        connect(&window, &SendSessionWindow::sessionRecorded, &ctx, [&](const QString& f) { recorded << f; });
        QTimer* ticks = window.findChild<QTimer*>();
        QVERIFY(ticks);
        QVERIFY(window.startSession(QString()));
        ticks->stop(); // the GUI thread is busy for the whole session
        DiagnosticNotes::note(QStringLiteral("test"), QStringLiteral("early"), QJsonObject{{"detail", "queued before the folder was known"}});
        QTRY_VERIFY_WITH_TIMEOUT(c->captureControlState().active && !c->captureControlState().startInFlight, 4000);
        const QString folder = c->captureControlState().directory;
        QVERIFY(c->requestCaptureStop());
        QTRY_VERIFY_WITH_TIMEOUT(!c->captureControlState().active && !c->captureControlState().stopInFlight, 8000);
        QVERIFY(!QFile::exists(QDir(folder).filePath("diagnostics.jsonl")));
        ticks->start();
        QTRY_COMPARE_WITH_TIMEOUT(recorded.size(), 1, 8000);
        QCOMPARE(recorded[0], folder);
        QTRY_VERIFY_WITH_TIMEOUT(!CaptureNaming::renamePending(folder), 3000); // released and named
        const QString named = CaptureNaming::currentPath(folder);
        const auto lines = diagnosticsLines(named);
        QVERIFY(lines.size() >= 3);
        bool early = false;
        for (const auto& e : lines) early |= e.value("event").toString() == QStringLiteral("early");
        QVERIFY(early);
        QCOMPARE(lines.last().value("type").toString(), QStringLiteral("final"));
        QVERIFY(lines.last().value("complete").toBool());
        const auto send = jsonLines(QDir(named).filePath("send-session.jsonl"));
        QVERIFY(!send.isEmpty()); QCOMPARE(send.last().value("type").toString(), QStringLiteral("final"));
    }
    // The whole chain: a send session records its requests and answers by itself (display
    // suspended, no OBD-II window), closes the record once Stop is complete, and the Trace-off
    // session is then checked and packed with its records.
    void diagnosticsRecordedBySendSession() {
        QTemporaryDir dir; auto api = std::make_shared<WriteApi>();
        answerOn(*api, 0x7E0, 0x7E8, QByteArray::fromHex("04410C1AF8555555"));
        // The send session records TRC: the modelled driver writes a valid TRC 1.1 file, as PEAK does.
        api->traceContent = trcHeader() + trcRecord(1, 0.1, "Rx         07E8  8  04 41 0C 1A F8 55 55 55");
        auto* c = new PCANBasicConnection("PCAN_USBBUS1",500000,dir.path(),api,16);
        auto* manager = CANConManager::getInstance(); manager->add(c);
        auto finish=qScopeGuard([&] {
            (void)stopAndWait(*c);
            manager->remove(c); if (c->prepareForDestruction()) delete c;
            QSettings().remove("ActiveSend");
        });
        QVector<CommFrame> model;
        // As HandlerFactory::createISOTPHandler, without the main window.
        ISOTP_HANDLER isotp(model, ISOTP_HANDLER::TicketSendCallback([](const CommFrame& f) { return CANConManager::getInstance()->submitFrame(f); }),
                            [] { return CANConManager::getInstance()->getNumBuses(); },
                            [](ISOTP_HANDLER* h) {
                                return QObject::connect(CANConManager::getInstance(), &CANConManager::protocolFramesReceived, h,
                                                        [h](CANConnection*, const QVector<CommFrame>& f) { h->rapidFrames(f); });
                            }, 0);
        connect(manager, &CANConManager::frameTransmitResult, &isotp, &ISOTP_HANDLER::transmitResult);
        connect(manager, &CANConManager::frameConfirmed, &isotp, &ISOTP_HANDLER::frameConfirmed);
        SessionsR2 r2; // issue #4 7538044052: the ZIP is made by Upload
        CaptureSessionsPanel panel; QSignalSpy checked(&panel, &CaptureSessionsPanel::checked);
        SendSessionWindow window;
        QObject ctx; QStringList recorded;
        connect(&window, &SendSessionWindow::sessionRecorded, &ctx, [&](const QString& f) { recorded << f; });
        connect(&window, &SendSessionWindow::sessionRecorded, &panel, &CaptureSessionsPanel::sessionRecorded); // as the main window
        QVERIFY(window.startSession(QString())); // Send frames is checked by default (7534909702)
        QTRY_VERIFY_WITH_TIMEOUT(c->captureControlState().active && !c->captureControlState().startInFlight, 4000);
        QVERIFY(window.running());
        QString folder = c->captureControlState().directory;
        // The window opens the record as soon as it knows the session folder.
        QVERIFY(window.diagnostics());
        QTRY_VERIFY_WITH_TIMEOUT(window.diagnostics()->counters().opened, 3000);
        QVERIFY(QFile::exists(QDir(folder).filePath("diagnostics.jsonl")));
        panel.observe(c->captureControlState(), false);
        QCOMPARE(checked.count(), 0);
        c->suspend(true); // nothing is displayed for the whole exchange
        Obd2Poller poller(&isotp);
        poller.setReplyTimeout(300);
        QList<quint8> updated; int timedOut = 0;
        connect(&poller, &Obd2Poller::pidUpdated, &ctx, [&](quint32 ecu, quint8 pid) { if (ecu == 0x7E8) updated << pid; });
        connect(&poller, &Obd2Poller::requestTimedOut, &ctx, [&] { ++timedOut; });
        QVERIFY(poller.request(0x7E8, QByteArray::fromHex("010C")));
        QTRY_COMPARE_WITH_TIMEOUT(updated.size(), 1, 3000);
        QVERIFY(poller.request(0x7E9, QByteArray::fromHex("010D"))); // this ECU never answers
        QTRY_VERIFY_WITH_TIMEOUT((poller.service(), timedOut == 1), 4000);
        QVERIFY(recorded.isEmpty()); // not before the session has ended
        window.stop();
        QTRY_COMPARE_WITH_TIMEOUT(recorded.size(), 1, 8000);
        QCOMPARE(recorded[0], folder);
        // Issue #4 7540360218: the folder gets its name once the window has finished its records.
        QTRY_VERIFY_WITH_TIMEOUT(!CaptureNaming::renamePending(folder), 3000);
        folder = CaptureNaming::currentPath(folder);
        QVERIFY2(QFileInfo(folder).fileName().contains(QStringLiteral("_SendSession_send_S")), qPrintable(folder));
        QCOMPARE(c->captureControlState().directory, folder);
        QVERIFY(!window.running()); QVERIFY(window.diagnostics()->finished());

        const auto all = diagnosticsLines(folder);
        QVERIFY(all.size() >= 8);
        QCOMPARE(all.first().value("type").toString(), QStringLiteral("header"));
        QCOMPARE(all.first().value("mode").toString(), QStringLiteral("send"));
        qint64 ticket = 0, lastSeq = 0;
        bool sent = false, answered = false, parsed = false, timeout = false, ordered = true;
        for (int i = 1; i + 1 < all.size(); ++i) {
            const QJsonObject e = all[i];
            const QString what = e.value("source").toString() + QLatin1Char('/') + e.value("event").toString();
            if (e.value("utc").toString().isEmpty() || e.value("seq").toInteger() <= lastSeq) ordered = false;
            lastSeq = e.value("seq").toInteger();
            if (what == QStringLiteral("isotp/request") && !ticket) {
                ticket = e.value("ticket").toInteger();
                QCOMPARE(e.value("id").toString(), QStringLiteral("0x7E0"));
                QCOMPARE(e.value("payload").toString(), QStringLiteral("01 0C"));
            }
            if (what == QStringLiteral("isotp/transmit") && ticket && e.value("ticket").toInteger() == ticket) sent = true;
            if (what == QStringLiteral("isotp/response") && e.value("id").toString() == QStringLiteral("0x7E8")
                && e.value("payload").toString() == QStringLiteral("41 0C 1A F8")) answered = true;
            if (what == QStringLiteral("obd2/result") && ticket && e.value("ticket").toInteger() == ticket
                && e.value("pid").toString() == QStringLiteral("0x0C") && e.value("parsed").toBool()
                && !e.value("values").toArray().isEmpty()) parsed = true;
            if (what == QStringLiteral("obd2/timeout") && e.value("ecu").toString() == QStringLiteral("0x7E9")
                && e.value("request").toString() == QStringLiteral("01 0D")) timeout = true;
        }
        QVERIFY(ticket > 0); QVERIFY(ordered);
        QVERIFY(sent); QVERIFY(answered); QVERIFY(parsed); QVERIFY(timeout);
        const QJsonObject fin = all.last();
        QCOMPARE(fin.value("type").toString(), QStringLiteral("final"));
        QCOMPARE(fin.value("reason").toString(), QStringLiteral("session ended after Stop"));
        QVERIFY(fin.value("complete").toBool());
        QCOMPARE(fin.value("entries_written").toInteger(), qint64(all.size() - 2));

        // send-session.jsonl's final line (written after diagnostics.jsonl is closed) points at the
        // record and repeats none of its entries.
        const QString sendPath = QDir(folder).filePath("send-session.jsonl");
        auto sendLast = [&] { const auto l = jsonLines(sendPath); return l.isEmpty() ? QJsonObject() : l.constLast(); };
        QTRY_COMPARE_WITH_TIMEOUT(sendLast().value("type").toString(), QStringLiteral("final"), 6000);
        QVERIFY(sendLast().value("complete").toBool());
        const QJsonObject summary = sendLast().value("diagnostics").toObject();
        QCOMPARE(summary.value("file").toString(), QStringLiteral("diagnostics.jsonl"));
        QVERIFY(summary.value("complete").toBool()); QVERIFY(summary.value("finalized").toBool());
        QCOMPARE(summary.value("entries_written").toInteger(), fin.value("entries_written").toInteger());
        QVERIFY2(window.statusText().contains("Diagnostics record: diagnostics.jsonl"), qPrintable(window.statusText()));
        QVERIFY(!window.recordProblem());

        // Maintainer 2026-12-08: the send session records TRC as a capture does (Trace enabled,
        // verified, closed and named), so the session is checked with its TRC and its records.
        QFile sessionJson(QDir(folder).filePath("session.json"));
        QVERIFY(sessionJson.open(QIODevice::ReadOnly));
        const QJsonObject meta = QJsonDocument::fromJson(sessionJson.readAll()).object();
        sessionJson.close();
        QVERIFY2(meta.value("trace").toString().startsWith("PEAK segmented TRC 1.1"), qPrintable(meta.value("trace").toString()));
        QCOMPARE(meta.value("capture_scenario").toString(), QStringLiteral("SendSession"));
        QCOMPARE(meta.value("vehicle_state").toString(), QStringLiteral("SendSession"));
        worker(*c, [&] { QVERIFY(!c->mTrace); });
        QCOMPARE(c->captureControlState().traceClosure, CANConnection::TraceClosure::ConfirmedOff);
        QVERIFY(!QDir(folder).entryList({"*.trc"}, QDir::Files).isEmpty());
        // The ended session is checked once, with its TRC and records, and can be packed.
        QTRY_VERIFY_WITH_TIMEOUT((panel.observe(c->captureControlState(), false), checked.count() == 1), 8000);
        QCOMPARE(checked.at(0).at(0).toString(), folder);
        const auto r = panel.report();
        QVERIFY(row(r, "TRC volumes") && row(r, "Trace closed") && row(r, "Send session record") && row(r, "Diagnostics record"));
        QVERIFY2(row(r, "TRC volumes")->mark == Acceptance::Mark::Pass, qPrintable(row(r, "TRC volumes")->detail));
        QCOMPARE(row(r, "Trace closed")->mark, Acceptance::Mark::Pass);
        QCOMPARE(row(r, "Send session record")->mark, Acceptance::Mark::Pass);
        QVERIFY2(row(r, "Diagnostics record")->mark == Acceptance::Mark::Pass, qPrintable(row(r, "Diagnostics record")->detail));
        QStringList failed; // a send session that ended normally has nothing to fail on
        for (const auto& x : r.rows) if (x.mark == Acceptance::Mark::Fail) failed << x.title + ": " + x.detail;
        QVERIFY2(failed.isEmpty(), qPrintable(failed.join("; ")));
        panel.observe(c->captureControlState(), false); QTest::qWait(100);
        QCOMPARE(checked.count(), 1); // once per session
        // Issue #4 7538044052: Upload packs it with the check made above (verified by SHA-256, not made again).
        QSignalSpy uploaded(&panel, &CaptureSessionsPanel::uploadFinished);
        QVERIFY(panel.upload(folder));
        QTRY_COMPARE_WITH_TIMEOUT(uploaded.count(), 1, 30000);
        QVERIFY2(uploaded.at(0).at(1).toBool(), qPrintable(panel.error(folder)));
        QCOMPARE(checked.count(), 1);
        const auto zip = panel.zipResult();
        QStringList names; for (const auto& e : zip.entries) names << e.name;
        QVERIFY(names.contains("session.json")); QVERIFY(names.contains("acceptance.json"));
        QVERIFY(names.contains("send-session.jsonl")); QVERIFY(names.contains("diagnostics.jsonl"));
        QVERIFY2(zip.acceptance == QStringLiteral("current"), qPrintable(zip.acceptance + ": " + zip.acceptanceDetail));
        QVERIFY(SessionZip::verify(zip.zipPath)); QVERIFY(SessionZip::isFinalZip(zip.zipPath));
    }
    // Issue #4 7522133770 item 3: closing the record never waits without limit for a disk that
    // hangs. The writer is not killed: it keeps the record's state and ends the file when the
    // disk returns. Until then the file has no final line and the summary is not complete.
    void diagnosticsRecordStuckDiskBoundedClose() {
        QTemporaryDir dir; QSemaphore entered, resume;
        auto release = qScopeGuard([&] { resume.release(100); });
        auto log = std::make_unique<JsonlLog>(DiagnosticsRecord::fileName());
        QVERIFY(log->open(dir.path(), DiagnosticsRecord::header("send")));
        log->setWriteHookForTest([&] { entered.release(); resume.acquire(); });
        log->add(QJsonObject{{"n", 1}});
        QVERIFY(entered.tryAcquire(1, 2000)); // the writer is in the disk now
        const QJsonObject summary = log->summary();
        QVERIFY(!summary.value("finalized").toBool()); QVERIFY(!summary.value("complete").toBool());
        QElapsedTimer closing; closing.start();
        log.reset();
        QVERIFY2(closing.elapsed() < JsonlLog::DefaultCloseWaitMs + 1500, qPrintable(QString::number(closing.elapsed())));
        QVERIFY(closing.elapsed() >= JsonlLog::DefaultCloseWaitMs - 100);
        auto lines = diagnosticsLines(dir.path());
        QVERIFY(!lines.isEmpty()); QVERIFY(lines.last().value("type").toString() != QStringLiteral("final"));
        resume.release(100); // the disk returns: the writer writes what it had and the final line
        QTRY_VERIFY_WITH_TIMEOUT((lines = diagnosticsLines(dir.path()), !lines.isEmpty()
                                  && lines.last().value("type").toString() == QStringLiteral("final")), 3000);
        QCOMPARE(lines.last().value("reason").toString(), QStringLiteral("record closed"));
        QCOMPARE(lines.size(), 3);
        QTest::qWait(50); // the writer leaves the hook behind before the semaphores go
    }
    // Issue #4 7522133770 item 1: the diagnostics record keeps this handler's requests and the
    // answers that belong to them. Unrelated answers (another service, a wrong or answered ECU,
    // after the request ended, of an earlier record) stay out; answers that may belong are marked
    // uncertain and redacted; only a matched answer carries the request ticket.
    void diagnosticsAnswerAttribution() {
        QVector<CommFrame> model; quint64 nextTicket = 0;
        auto* isotp = new ISOTP_HANDLER(model, ISOTP_HANDLER::TicketSendCallback([&](const CommFrame&) {
                SendTicket t; t.id = ++nextTicket; t.state = TransmitState::Accepted; return t; }),
            [] { return 2; }, {}, 0);
        isotp->setProcessAll(true);
        UDS_HANDLER uds(isotp, [] { return 2; }, {}); // owns isotp
        connect(isotp, &ISOTP_HANDLER::newISOMessage, &uds, &UDS_HANDLER::gotISOTPFrame);
        QList<ISOTP_MESSAGE> delivered;
        connect(isotp, &ISOTP_HANDLER::newISOMessage, this, [&](const ISOTP_MESSAGE& m) { delivered << m; });
        QList<QJsonObject> got;
        auto done = qScopeGuard([] { DiagnosticNotes::setSink({}); });
        DiagnosticNotes::setSink([&](QJsonObject e) { got << e; });
        const auto answer = [&](quint32 id, const char* hex, int bus = 0) {
            CommFrame f; f.setFrameType(CommFrame::CANDataFrame); f.setBus(bus); f.setFrameId(id);
            f.setExtendedFrameFormat(id > 0x7FF); f.setReceived(true);
            QByteArray p = QByteArray::fromHex(hex); p.prepend(char(p.size())); p.append(QByteArray(8 - p.size(), char(0xAA)));
            f.setPayload(p);
            isotp->rapidFrames({f});
        };
        const auto responses = [&] {
            QList<QJsonObject> r;
            for (const auto& e : got) if (e.value("source") == "isotp" && e.value("event") == "response") r << e;
            return r;
        };
        const auto udsResults = [&] {
            QList<QJsonObject> r;
            for (const auto& e : got) if (e.value("source") == "uds" && e.value("event") == "result") r << e;
            return r;
        };
        using A = ISOTP_MESSAGE::Attribution;

        // A handler that never asked records nothing, though it passes everything on.
        answer(0x7E8, "620105AA");
        QVERIFY(responses().isEmpty()); QCOMPARE(delivered.size(), 1); QCOMPARE(delivered[0].attribution, A::Unrelated);

        // Physical request 0x7E0 22 01 05: another ECU's, another service's answer are not ours;
        // the first fitting one is (with the ticket); after it the request is answered.
        const SendTicket t1 = isotp->sendISOTPFrame(0, 0x7E0, QByteArray::fromHex("220105"));
        QVERIFY(t1.id);
        answer(0x7E9, "620105AA");       // other ECU of the standard pairs
        answer(0x7E8, "410C1AF8");       // other service
        answer(0x7E8, "620105AA", 1);    // other bus
        QVERIFY(responses().isEmpty()); QVERIFY(udsResults().isEmpty());
        answer(0x7E8, "620105AA");
        QCOMPARE(responses().size(), 1);
        QCOMPARE(responses()[0].value("attribution").toString(), QStringLiteral("matched"));
        QCOMPARE(responses()[0].value("request_ticket").toInteger(), qint64(t1.id));
        QCOMPARE(responses()[0].value("payload").toString(), QStringLiteral("62 01 05 AA"));
        QCOMPARE(udsResults().size(), 1);
        QCOMPARE(udsResults()[0].value("request_ticket").toInteger(), qint64(t1.id));
        QCOMPARE(delivered.last().attribution, A::Matched); QCOMPARE(delivered.last().requestTicket, t1.id);
        answer(0x7E8, "620105AA");       // a second, identical answer: the request was answered
        QCOMPARE(responses().size(), 1); QCOMPARE(udsResults().size(), 1);
        QCOMPARE(delivered.last().attribution, A::Unrelated); QCOMPARE(delivered.last().requestTicket, quint64(0));

        // Response pending (7F 22 78) keeps the request open; the final answer then ends it.
        const SendTicket t2 = isotp->sendISOTPFrame(0, 0x7E0, QByteArray::fromHex("220106"));
        answer(0x7E8, "7F2278");
        answer(0x7E8, "620106BB");
        answer(0x7E8, "620106BB");
        QCOMPARE(responses().size(), 3);
        QCOMPARE(responses()[1].value("payload").toString(), QStringLiteral("7F 22 78"));
        QCOMPARE(responses()[2].value("request_ticket").toInteger(), qint64(t2.id));
        const auto negative = udsResults()[1];
        QVERIFY(negative.value("negative").toBool()); QCOMPARE(negative.value("request_ticket").toInteger(), qint64(t2.id));

        // Functional 0x7DF: every ECU may answer while the window is open, none after it.
        isotp->setResponseWindow(150);
        const SendTicket t3 = isotp->sendISOTPFrame(0, 0x7DF, QByteArray::fromHex("010C"));
        answer(0x7E8, "410C1AF8"); answer(0x7EA, "410C0BB8");
        QCOMPARE(responses().size(), 5);
        QCOMPARE(responses()[3].value("request_ticket").toInteger(), qint64(t3.id));
        QCOMPARE(responses()[4].value("id").toString(), QStringLiteral("0x7EA"));
        QTest::qWait(250);
        answer(0x7E9, "410C1AF8");       // after the request ended
        QCOMPARE(responses().size(), 5);

        // An ID pair whose answer ID is not known: service and time fit, so it may be ours.
        isotp->setResponseWindow(5000);
        isotp->sendISOTPFrame(0, 0x740, QByteArray::fromHex("220107"));
        answer(0x760, "620107CC");
        QCOMPARE(responses().size(), 6);
        const auto uncertain = responses()[5];
        QCOMPARE(uncertain.value("attribution").toString(), QStringLiteral("uncertain"));
        QVERIFY(!uncertain.contains("request_ticket"));
        QCOMPARE(uncertain.value("payload").toString(), QStringLiteral("REDACTED"));
        QCOMPARE(uncertain.value("payload_bytes").toInt(), 4);
        QCOMPARE(udsResults().last().value("attribution").toString(), QStringLiteral("uncertain"));
        QVERIFY(!udsResults().last().contains("request_ticket"));

        // 29-bit physical: 0x18DA10F1 is answered by 0x18DAF110 only.
        const SendTicket t5 = isotp->sendISOTPFrame(0, 0x18DA10F1, QByteArray::fromHex("220108"));
        answer(0x18DAF111, "620108DD");
        QCOMPARE(responses().size(), 6);
        answer(0x18DAF110, "620108DD");
        QCOMPARE(responses().size(), 7);
        QCOMPARE(responses()[6].value("request_ticket").toInteger(), qint64(t5.id));

        // A request of one record is not answered in the next.
        isotp->sendISOTPFrame(0, 0x7E0, QByteArray::fromHex("220109"));
        QList<QJsonObject> next;
        DiagnosticNotes::setSink([&](QJsonObject e) { next << e; });
        answer(0x7E8, "620109EE");
        QVERIFY(next.isEmpty());
        QCOMPARE(delivered.last().attribution, A::Unrelated);
        const int before = got.size();
        DiagnosticNotes::setSink([&](QJsonObject e) { got << e; });
        QCOMPARE(got.size(), before);
    }
    // Issue #4 7533156359 item 1: two requests of one service, the first unanswered when the second
    // goes out. The first one's late answer is not the second's: the PID, DID or sub-function the
    // answer repeats tells them apart; when nothing does (a negative answer, the same request
    // twice, an answer too short to show it) the answer is uncertain, never matched.
    void isotpLateAnswerOfReplacedRequest() {
        QVector<CommFrame> model; quint64 nextTicket = 0;
        ISOTP_HANDLER isotp(model, ISOTP_HANDLER::TicketSendCallback([&](const CommFrame&) {
                SendTicket t; t.id = ++nextTicket; t.state = TransmitState::Accepted; return t; }),
            [] { return 1; }, {}, 0);
        isotp.setProcessAll(true);
        QList<ISOTP_MESSAGE> got;
        QObject ctx;
        connect(&isotp, &ISOTP_HANDLER::newISOMessage, &ctx, [&](const ISOTP_MESSAGE& m) { got << m; });
        const auto answer = [&](const char* hex) {
            CommFrame f; f.setFrameType(CommFrame::CANDataFrame); f.setBus(0); f.setFrameId(0x7E8); f.setReceived(true);
            QByteArray p = QByteArray::fromHex(hex); p.prepend(char(p.size())); p.append(QByteArray(8 - p.size(), char(0xAA)));
            f.setPayload(p);
            const int before = got.size();
            isotp.rapidFrames({f});
            return got.size() == before + 1 ? got.last() : ISOTP_MESSAGE();
        };
        using A = ISOTP_MESSAGE::Attribution;
        const auto send = [&](const char* hex) { return isotp.sendISOTPFrame(0, 0x7E0, QByteArray::fromHex(hex)); };
        // Answered before the next request: matched, as before.
        const SendTicket t0 = send("22F187");
        QCOMPARE(answer("62F18731").attribution, A::Matched); QCOMPARE(got.last().requestTicket, t0.id);
        // OBD-II 01 0C, then 01 0D before the 0C answer.
        send("010C");
        const SendTicket t2 = send("010D");
        ISOTP_MESSAGE m = answer("410C1AF8");
        QCOMPARE(m.attribution, A::Uncertain); QCOMPARE(m.requestTicket, quint64(0));
        m = answer("410D20");
        QCOMPARE(m.attribution, A::Matched); QCOMPARE(m.requestTicket, t2.id);
        // UDS 22 F190, then 22 F18C.
        send("22F190");
        const SendTicket t4 = send("22F18C");
        QCOMPARE(answer("62F19031").attribution, A::Uncertain);
        m = answer("62F18C31");
        QCOMPARE(m.attribution, A::Matched); QCOMPARE(m.requestTicket, t4.id);
        // A negative answer repeats only the service: either request may have it.
        send("220105");
        const SendTicket t6 = send("220106");
        QCOMPARE(answer("7F2231").attribution, A::Uncertain);
        m = answer("620106BB");
        QCOMPARE(m.attribution, A::Matched); QCOMPARE(m.requestTicket, t6.id);
        // Sub-function: 10 03, then 10 01.
        send("1003");
        const SendTicket t8 = send("1001");
        QCOMPARE(answer("5003003201F4").attribution, A::Uncertain);
        m = answer("5001003201F4");
        QCOMPARE(m.attribution, A::Matched); QCOMPARE(m.requestTicket, t8.id);
        // The same request twice: its answer may be either one's.
        send("220107");
        send("220107");
        QCOMPARE(answer("620107CC").attribution, A::Uncertain);
        // An answer too short to show the DID it repeats.
        isotp.setResponseWindow(100);
        send("22F186");
        QCOMPARE(answer("62F1").attribution, A::Uncertain);
        // A replaced request whose window ended is not kept.
        isotp.setResponseWindow(5000);
        QTest::qWait(200); // the 22 F186 above: its 100 ms window ends
        const SendTicket t12 = send("22F186");
        m = answer("62F18601");
        QVERIFY2(m.attribution == A::Matched, "the replaced 22 F186 had ended");
        QCOMPARE(m.requestTicket, t12.id);
    }
    // Issue #4 7533156359 item 2: the response window starts when the driver took the request (or its
    // call went UNKNOWN), not while it waits in the send queue; a request the driver failed or that
    // was not sent waits for nothing, and an answer is not its. Nothing is resent.
    void isotpResponseWindowFromDriverResult() {
        QVector<CommFrame> model; quint64 nextTicket = 0; int sends = 0;
        ISOTP_HANDLER isotp(model, ISOTP_HANDLER::TicketSendCallback([&](const CommFrame&) {
                ++sends; SendTicket t; t.id = ++nextTicket; t.state = TransmitState::Queued; return t; }),
            [] { return 1; }, {}, 0);
        isotp.setProcessAll(true);
        isotp.setResponseWindow(200);
        QList<ISOTP_MESSAGE> got; QList<SendTicket> results;
        QObject ctx;
        connect(&isotp, &ISOTP_HANDLER::newISOMessage, &ctx, [&](const ISOTP_MESSAGE& m) { got << m; });
        connect(&isotp, &ISOTP_HANDLER::sendResult, &ctx, [&](const SendTicket& r) { results << r; });
        const auto result = [&](quint64 id, TransmitState state) {
            SendTicket r; r.id = id; r.state = state; r.detail = "test"; isotp.transmitResult(r); };
        const auto answer = [&](const char* hex) {
            CommFrame f; f.setFrameType(CommFrame::CANDataFrame); f.setBus(0); f.setFrameId(0x7E8); f.setReceived(true);
            QByteArray p = QByteArray::fromHex(hex); p.prepend(char(p.size())); p.append(QByteArray(8 - p.size(), char(0xAA)));
            f.setPayload(p);
            isotp.rapidFrames({f});
            return got.last();
        };
        using A = ISOTP_MESSAGE::Attribution;
        const auto send = [&](const char* hex) { return isotp.sendISOTPFrame(0, 0x7E0, QByteArray::fromHex(hex)); };
        // Queued longer than the window: the driver has not taken it, it is still waiting.
        const SendTicket t1 = send("220105");
        QCOMPARE(t1.state, TransmitState::Queued);
        QTest::qWait(350);
        QVERIFY(isotp.awaitingAnswer(t1.id));
        result(t1.id, TransmitState::Accepted); // the window starts
        QVERIFY(isotp.awaitingAnswer(t1.id));
        ISOTP_MESSAGE m = answer("620105AA");
        QCOMPARE(m.attribution, A::Matched); QCOMPARE(m.requestTicket, t1.id);
        // From the driver result the window runs; without an answer the request ends.
        const SendTicket t2 = send("220106");
        result(t2.id, TransmitState::Accepted);
        QTest::qWait(350);
        QVERIFY(!isotp.awaitingAnswer(t2.id));
        QCOMPARE(answer("620106BB").attribution, A::Unrelated);
        // Issue #19 item 5 (was 7533156359: taken as its own): an answer before its driver result
        // and before its echo. The connection delivers a frame's driver result and echo before the
        // answers read after it, so the request may still be in the send queue (a late answer to an
        // earlier one): uncertain, not its answer. Its driver result then starts its window.
        const SendTicket t3 = send("220107");
        m = answer("620107CC");
        QCOMPARE(m.attribution, A::Uncertain);
        QVERIFY(isotp.awaitingAnswer(t3.id));
        result(t3.id, TransmitState::Accepted);
        m = answer("620107CD");
        QCOMPARE(m.attribution, A::Matched); QCOMPARE(m.requestTicket, t3.id);
        // The driver failed it, or it was not sent: it waits for nothing.
        for (const TransmitState end : {TransmitState::Failed, TransmitState::NotSent}) {
            const SendTicket t = send("220108");
            result(t.id, end);
            QVERIFY(!isotp.awaitingAnswer(t.id));
            QCOMPARE(answer("620108DD").attribution, A::Unrelated);
        }
        // UNKNOWN: it may be on the bus. The window starts, its answer is its own.
        const SendTicket t6 = send("220109");
        result(t6.id, TransmitState::Unknown);
        QVERIFY(isotp.awaitingAnswer(t6.id));
        m = answer("620109EE");
        QCOMPARE(m.attribution, A::Matched); QCOMPARE(m.requestTicket, t6.id);
        // UNKNOWN, then the late failure: it waits for nothing.
        const SendTicket t7 = send("22010A");
        result(t7.id, TransmitState::Unknown);
        result(t7.id, TransmitState::LateFailed);
        QVERIFY(!isotp.awaitingAnswer(t7.id));
        // UNKNOWN and no answer: the window from the UNKNOWN result ends it.
        const SendTicket t8 = send("22010B");
        result(t8.id, TransmitState::Unknown);
        QTest::qWait(350);
        QVERIFY(!isotp.awaitingAnswer(t8.id));
        // One frame per request, every driver result passed on.
        QCOMPARE(sends, 8);
        QCOMPARE(results.size(), 9);
    }
    // Issue #4 7533156359 item 3 (ISO 15765-2): a multi-frame request sends its consecutive frames
    // only after the receiver's flow control. Without one within N_Bs (1000 ms), after an overflow
    // or an invalid flow status, the rest is not sent and the request ends (reported with id 0;
    // SavvyCAN sent the rest anyway after 200 ms). A wait restarts N_Bs, and so does each block. A
    // new request ends an unfinished transfer: only its own frames go out.
    void isotpFlowControlWaitTimeoutAndAbort() {
        QVector<CommFrame> model; quint64 nextTicket = 0;
        QList<QByteArray> sent;
        ISOTP_HANDLER isotp(model, ISOTP_HANDLER::TicketSendCallback([&](const CommFrame& f) {
                sent << f.payload(); SendTicket t; t.id = ++nextTicket; t.state = TransmitState::Accepted; return t; }),
            [] { return 1; }, {}, 0);
        isotp.setProcessAll(true);
        QList<SendTicket> aborted;
        QObject ctx;
        connect(&isotp, &ISOTP_HANDLER::sendResult, &ctx, [&](const SendTicket& r) { if (!r.id) aborted << r; });
        const auto flow = [&](const char* hex) {
            CommFrame f; f.setFrameType(CommFrame::CANDataFrame); f.setBus(0); f.setFrameId(0x7E8); f.setReceived(true);
            QByteArray p = QByteArray::fromHex(hex); p.append(QByteArray(8 - p.size(), char(0xAA)));
            f.setPayload(p);
            isotp.rapidFrames({f});
        };
        // 20 bytes: a first frame and two consecutive frames.
        const auto request = [](int tag) {
            QByteArray r = QByteArray::fromHex("2E0105");
            for (int i = 0; i < 17; ++i) r.append(char(tag + i));
            return r;
        };
        const auto send = [&](int tag) { return isotp.sendISOTPFrame(0, 0x7E0, request(tag)); };
        // No flow control: after N_Bs the rest is not sent.
        const SendTicket t1 = send(0x00);
        QCOMPARE(sent.size(), 1); QCOMPARE(quint8(sent[0][0]), quint8(0x10));
        QTest::qWait(700);
        QCOMPARE(sent.size(), 1);
        QTRY_COMPARE_WITH_TIMEOUT(aborted.size(), 1, 2000);
        QCOMPARE(sent.size(), 1);
        QCOMPARE(aborted[0].state, TransmitState::Failed);
        QVERIFY2(aborted[0].detail.contains(QStringLiteral("no flow control within 1000 ms")), qPrintable(aborted[0].detail));
        QVERIFY(!isotp.awaitingAnswer(t1.id));
        // Clear to send: both consecutive frames follow; a complete transfer is not aborted.
        sent.clear();
        const SendTicket t2 = send(0x20);
        flow("300000");
        QTRY_COMPARE(sent.size(), 3);
        QCOMPARE(sent[1], QByteArray(1, char(0x21)).append(request(0x20).mid(6, 7)));
        QCOMPARE(sent[2], QByteArray(1, char(0x22)).append(request(0x20).mid(13, 7)));
        QTest::qWait(1200);
        QCOMPARE(aborted.size(), 1);
        QVERIFY(isotp.awaitingAnswer(t2.id));
        // Wait (flow status 1) restarts N_Bs; clear to send then sends the rest.
        sent.clear();
        send(0x40);
        QTest::qWait(600);
        flow("310000");
        QTest::qWait(600); // 1200 ms after the first frame, 600 ms after the wait
        QCOMPARE(sent.size(), 1); QCOMPARE(aborted.size(), 1);
        flow("300000");
        QTRY_COMPARE(sent.size(), 3);
        // Wait, then nothing: N_Bs after the wait the rest is not sent.
        sent.clear();
        send(0x60);
        flow("310000");
        QTRY_COMPARE_WITH_TIMEOUT(aborted.size(), 2, 2500);
        QCOMPARE(sent.size(), 1);
        // A block of one frame (block size 1), then nothing: the block is sent, the rest is not.
        sent.clear();
        send(0x80);
        flow("300100");
        QTRY_COMPARE(sent.size(), 2);
        QTRY_COMPARE_WITH_TIMEOUT(aborted.size(), 3, 2500);
        QCOMPARE(sent.size(), 2);
        // Overflow, and an invalid flow status: ended at once, nothing more sent.
        for (const char* status : {"320000", "370000"}) {
            sent.clear();
            const SendTicket t = send(0xA0);
            const qsizetype before = aborted.size();
            flow(status);
            QCOMPARE(aborted.size(), before + 1);
            QCOMPARE(aborted.last().state, TransmitState::Failed);
            QVERIFY2(aborted.last().detail.startsWith(QStringLiteral("ISO-TP transfer aborted")), qPrintable(aborted.last().detail));
            QVERIFY(!isotp.awaitingAnswer(t.id));
            QTest::qWait(300);
            QCOMPARE(sent.size(), 1);
        }
        // A flow control nobody waits for is ignored.
        flow("300000");
        QTest::qWait(100);
        QCOMPARE(sent.size(), 1);
        // A new request ends the unfinished transfer: only its own consecutive frames go out.
        sent.clear();
        const qsizetype before = aborted.size();
        send(0xC0);
        send(0xD0);
        flow("300000");
        QTRY_COMPARE(sent.size(), 4);
        QCOMPARE(sent[2], QByteArray(1, char(0x21)).append(request(0xD0).mid(6, 7)));
        QCOMPARE(sent[3], QByteArray(1, char(0x22)).append(request(0xD0).mid(13, 7)));
        QTest::qWait(1200);
        QCOMPARE(sent.size(), 4);
        QCOMPARE(aborted.size(), before);
    }
    // Issue #19 item 1: a transfer takes only the flow control of the ECU it is sent to (received,
    // its bus, not another ECU's answer ID); none of it is sent after its send session ended (Stop,
    // a new Start), from a flow control or a timer. Item 5: an answer to a request not yet known to
    // be on the bus (queued: no driver result, no echo) is uncertain, not its answer.
    void isotpFlowControlOwnerAndSession() {
        QVector<CommFrame> model; quint64 nextTicket = 0;
        QList<CommFrame> sent; TransmitState state = TransmitState::Accepted;
        bool echoed = true; // sent through the PCAN send session (round 2: only those end with it)
        ISOTP_HANDLER isotp(model, ISOTP_HANDLER::TicketSendCallback([&](const CommFrame& f) {
                sent << f; SendTicket t; t.id = ++nextTicket; t.state = state; t.echoed = echoed; return t; }),
            [] { return 2; }, {}, 0);
        isotp.setProcessAll(true);
        QList<SendTicket> aborted; QList<ISOTP_MESSAGE> got;
        QObject ctx;
        connect(&isotp, &ISOTP_HANDLER::sendResult, &ctx, [&](const SendTicket& r) { if (!r.id) aborted << r; });
        connect(&isotp, &ISOTP_HANDLER::newISOMessage, &ctx, [&](const ISOTP_MESSAGE& m) { got << m; });
        const auto resetNotes = qScopeGuard([] { DiagnosticNotes::setSink({}); });
        DiagnosticNotes::setSink([](QJsonObject) {});
        const auto receive = [&](int bus, quint32 id, const char* hex, bool received = true) {
            CommFrame f; f.setFrameType(CommFrame::CANDataFrame); f.setBus(bus); f.setFrameId(id); f.setReceived(received);
            QByteArray p = QByteArray::fromHex(hex); p.append(QByteArray(8 - p.size(), char(0xAA)));
            f.setPayload(p);
            isotp.rapidFrames({f});
        };
        QByteArray request = QByteArray::fromHex("2E0105");
        for (int i = 0; i < 17; ++i) request.append(char(i)); // a first frame and two consecutive frames
        // Another ECU's flow control (0x7E9 answers 0x7E1), one on the other bus, and the echo of a
        // flow control: none is taken; the target's own then is.
        isotp.sendISOTPFrame(0, 0x7E0, request);
        receive(0, 0x7E9, "300000");
        receive(1, 0x7E8, "300000");
        receive(0, 0x7E8, "300000", false);
        QTest::qWait(150);
        QCOMPARE(sent.size(), 1);
        receive(0, 0x7E8, "300000");
        QTRY_COMPARE(sent.size(), 3);
        QCOMPARE(aborted.size(), 0);
        // Stop (the record removed) while waiting for flow control: the late flow control sends nothing.
        sent.clear();
        isotp.sendISOTPFrame(0, 0x7E0, request);
        DiagnosticNotes::setSink({});
        receive(0, 0x7E8, "300000");
        QTest::qWait(150);
        QCOMPARE(sent.size(), 1);
        QCOMPARE(aborted.size(), 1); QCOMPARE(aborted[0].state, TransmitState::NotSent);
        QVERIFY2(aborted[0].detail.contains("send session it was begun in ended"), qPrintable(aborted[0].detail));
        // A new Start between consecutive frames (STmin 100 ms): the rest is not sent in the new session.
        sent.clear();
        DiagnosticNotes::setSink([](QJsonObject) {});
        isotp.sendISOTPFrame(0, 0x7E0, request);
        receive(0, 0x7E8, "300064");
        QTRY_COMPARE(sent.size(), 2);
        DiagnosticNotes::setSink({}); DiagnosticNotes::setSink([](QJsonObject) {});
        QTest::qWait(300);
        QCOMPARE(sent.size(), 2);
        QCOMPARE(aborted.size(), 2);

        // Item 5, on a connection without echoes. Queued (no driver result yet): a fitting answer is uncertain.
        using A = ISOTP_MESSAGE::Attribution;
        state = TransmitState::Queued; echoed = false;
        const SendTicket q1 = isotp.sendISOTPFrame(0, 0x7E0, QByteArray::fromHex("220105"));
        receive(0, 0x7E8, "0462010501");
        QCOMPARE(got.last().attribution, A::Uncertain);
        QVERIFY(isotp.awaitingAnswer(q1.id));
        SendTicket accepted; accepted.id = q1.id; accepted.state = TransmitState::Accepted;
        isotp.transmitResult(accepted); // the driver took it: the next answer is its answer
        receive(0, 0x7E8, "0462010502");
        QCOMPARE(got.last().attribution, A::Matched); QCOMPARE(got.last().requestTicket, q1.id);
        // Its echo, before its driver result, puts it on the bus too.
        const SendTicket q2 = isotp.sendISOTPFrame(0, 0x7E0, QByteArray::fromHex("220106"));
        isotp.frameConfirmed(q2.id, 1);
        receive(0, 0x7E8, "0462010601");
        QCOMPARE(got.last().attribution, A::Matched); QCOMPARE(got.last().requestTicket, q2.id);
    }
    // Issue #19 round 2 (Astra 7637495686). P1-1: through a PCAN send session (echoed tickets) the
    // driver result, the echo and the frames read come in one delivery, results and echoes first; an
    // old answer read before the request's echo is not its answer, the one read after it is. Before
    // the echo a fitting answer is uncertain. P1-2: flow control only for this handler's own request
    // still waiting: none with no request, after a refused one, or for another ECU. A transfer on a
    // connection without echoes (not the send session) goes on when the send session's record ends.
    void isotpEchoOrderAndFlowOwnership() {
        QVector<CommFrame> model; quint64 nextTicket = 0;
        QList<CommFrame> sent; TransmitState state = TransmitState::Queued; bool echoed = true;
        ISOTP_HANDLER isotp(model, ISOTP_HANDLER::TicketSendCallback([&](const CommFrame& f) {
                sent << f; SendTicket t; t.state = state; t.echoed = echoed && state == TransmitState::Queued;
                if (state != TransmitState::Refused) t.id = ++nextTicket;
                return t; }),
            [] { return 1; }, {}, 0);
        isotp.setProcessAll(true);
        isotp.setFlowCtrl(true);
        QList<ISOTP_MESSAGE> got;
        QObject ctx;
        connect(&isotp, &ISOTP_HANDLER::newISOMessage, &ctx, [&](const ISOTP_MESSAGE& m) { got << m; });
        const auto resetNotes = qScopeGuard([] { DiagnosticNotes::setSink({}); });
        DiagnosticNotes::setSink([](QJsonObject) {});
        const auto receive = [&](quint32 id, const char* hex, qint64 us) {
            CommFrame f; f.setFrameType(CommFrame::CANDataFrame); f.setBus(0); f.setFrameId(id); f.setReceived(true);
            f.setTimeStamp(CommFrame::TimeStamp(us / 1000000, us % 1000000));
            QByteArray p = QByteArray::fromHex(hex); p.append(QByteArray(8 - p.size(), char(0xAA)));
            f.setPayload(p);
            isotp.rapidFrames({f});
        };
        using A = ISOTP_MESSAGE::Attribution;
        // P1-1. Queued; its result and echo (at 2000 us) come before the frames of the same delivery.
        const SendTicket q = isotp.sendISOTPFrame(0, 0x7E0, QByteArray::fromHex("220105"));
        QVERIFY(q.echoed);
        receive(0x7E8, "0462010501", 500); // before the echo has come: uncertain
        QCOMPARE(got.last().attribution, A::Uncertain);
        SendTicket accepted; accepted.id = q.id; accepted.state = TransmitState::Accepted;
        isotp.transmitResult(accepted);
        isotp.frameConfirmed(q.id, 2000);
        receive(0x7E8, "0462010501", 1000); // the old answer, read before the request was on the bus
        QVERIFY(got.last().attribution != A::Matched);
        QVERIFY(isotp.awaitingAnswer(q.id));
        receive(0x7E8, "0462010502", 3000); // its answer
        QCOMPARE(got.last().attribution, A::Matched); QCOMPARE(got.last().requestTicket, q.id);
        // P1-2. No request waiting: an ECU's multi-frame first frame gets no flow control.
        sent.clear();
        receive(0x7E8, "1014620105010203", 4000);
        QCOMPARE(sent.size(), 0);
        // A refused request: none either.
        state = TransmitState::Refused;
        isotp.sendISOTPFrame(0, 0x7E0, QByteArray::fromHex("220106"));
        sent.clear();
        receive(0x7E8, "1014620106010203", 5000);
        QCOMPARE(sent.size(), 0);
        // Its own request waiting: flow control to 0x7E0; another ECU's first frame (0x7E9) gets none.
        state = TransmitState::Queued;
        const SendTicket r = isotp.sendISOTPFrame(0, 0x7E0, QByteArray::fromHex("220107"));
        isotp.frameConfirmed(r.id, 6000);
        sent.clear();
        receive(0x7E9, "1014620107010203", 6500);
        QCOMPARE(sent.size(), 0);
        receive(0x7E8, "1014620107010203", 7000);
        QCOMPARE(sent.size(), 1); QCOMPARE(sent[0].frameId(), quint32(0x7E0)); QCOMPARE(quint8(sent[0].payload().at(0)), quint8(0x30));
        // No echo comes (none at all): the driver result counts from the next delivery on. An answer
        // in the same delivery as the result stays uncertain; one delivered after it is its answer.
        const SendTicket u = isotp.sendISOTPFrame(0, 0x7E0, QByteArray::fromHex("220108"));
        SendTicket took; took.id = u.id; took.state = TransmitState::Accepted;
        isotp.transmitResult(took);
        receive(0x7E8, "0462010801", 7500); // same delivery
        QCOMPARE(got.last().attribution, A::Uncertain);
        QCoreApplication::processEvents(); // the delivery has ended
        receive(0x7E8, "0462010802", 7600);
        QCOMPARE(got.last().attribution, A::Matched); QCOMPARE(got.last().requestTicket, u.id);
        // A transfer on a connection without echoes is not the send session's: it goes on.
        state = TransmitState::Accepted; echoed = false;
        QByteArray request = QByteArray::fromHex("2E0105");
        for (int i = 0; i < 17; ++i) request.append(char(i));
        sent.clear();
        isotp.sendISOTPFrame(0, 0x7E0, request);
        DiagnosticNotes::setSink({}); // the send session's record ends
        receive(0x7E8, "300000", 8000);
        QTRY_COMPARE(sent.size(), 3);
    }
    // Issue #18 7586310248 (audit): a multi-frame request's window starts when its last frame is out,
    // not with its first frame (a slow flow control used it up); a multi-frame answer that begins
    // inside the window is its answer even when its last frame comes after the window; the flow
    // control for an answer to a functional request goes to the ECU's physical ID; a reserved STmin
    // counts as 127 ms.
    void isotpMultiFrameWindowsAndFlowControl() {
        QVector<CommFrame> model; quint64 nextTicket = 0;
        QList<CommFrame> sent; QList<qint64> sentAt; QElapsedTimer clock; clock.start();
        ISOTP_HANDLER isotp(model, ISOTP_HANDLER::TicketSendCallback([&](const CommFrame& f) {
                sent << f; sentAt << clock.elapsed(); SendTicket t; t.id = ++nextTicket; t.state = TransmitState::Accepted; return t; }),
            [] { return 1; }, {}, 0);
        isotp.setProcessAll(true);
        isotp.setFlowCtrl(true);
        isotp.setResponseWindow(200);
        QList<ISOTP_MESSAGE> got;
        QObject ctx;
        connect(&isotp, &ISOTP_HANDLER::newISOMessage, &ctx, [&](const ISOTP_MESSAGE& m) { got << m; });
        const auto receive = [&](quint32 id, const char* hex) {
            CommFrame f; f.setFrameType(CommFrame::CANDataFrame); f.setBus(0); f.setFrameId(id); f.setReceived(true);
            f.setExtendedFrameFormat(id > 0x7FF);
            QByteArray p = QByteArray::fromHex(hex); p.append(QByteArray(8 - p.size(), char(0xAA)));
            f.setPayload(p);
            isotp.rapidFrames({f});
        };
        using A = ISOTP_MESSAGE::Attribution;
        // 1. 20-byte request; its flow control comes after 300 ms (longer than the window).
        QByteArray request = QByteArray::fromHex("2E0105");
        for (int i = 0; i < 17; ++i) request.append(char(i));
        const SendTicket t1 = isotp.sendISOTPFrame(0, 0x7E0, request);
        QTest::qWait(300);
        QVERIFY(isotp.awaitingAnswer(t1.id)); // not all of it sent: no window yet
        receive(0x7E8, "300000");
        QTRY_COMPARE(sent.size(), 3);
        QVERIFY(isotp.awaitingAnswer(t1.id)); // the window starts with the last frame
        receive(0x7E8, "036E0105");
        QCOMPARE(got.last().attribution, A::Matched); QCOMPARE(got.last().requestTicket, t1.id);
        // 2. A 20-byte answer to a functional request: its first frame inside the window, its last
        // frame after it. The flow control goes to 0x7E0, the ECU's physical ID.
        sent.clear();
        const SendTicket t2 = isotp.sendISOTPFrame(0, 0x7DF, QByteArray::fromHex("0902"));
        QTest::qWait(150);
        receive(0x7E8, "1014490201544553");
        QCOMPARE(sent.size(), 2);
        QCOMPARE(sent.last().frameId(), quint32(0x7E0)); QVERIFY(!sent.last().hasExtendedFrameFormat());
        QCOMPARE(quint8(sent.last().payload().at(0)), quint8(0x30));
        QTest::qWait(150); // 300 ms after the request
        QVERIFY(isotp.awaitingAnswer(t2.id));
        receive(0x7E8, "2154564930303030");
        receive(0x7E8, "2230303030303031");
        QCOMPARE(got.last().payload().size(), 20);
        QCOMPARE(got.last().attribution, A::Matched); QCOMPARE(got.last().requestTicket, t2.id);
        // 29-bit functional request: the flow control goes to 0x18DA10F1 for an answer from 0x18DAF110.
        sent.clear();
        isotp.sendISOTPFrame(0, 0x18DB33F1, QByteArray::fromHex("0902"));
        receive(0x18DAF110, "1014490201544553");
        QCOMPARE(sent.size(), 2);
        QCOMPARE(sent.last().frameId(), quint32(0x18DA10F1)); QVERIFY(sent.last().hasExtendedFrameFormat());
        // 3. STmin 0xF0 (reserved): 127 ms between consecutive frames, not 240.
        sent.clear(); sentAt.clear();
        QByteArray longer = QByteArray::fromHex("2E0105");
        for (int i = 0; i < 24; ++i) longer.append(char(i));
        isotp.sendISOTPFrame(0, 0x7E0, longer); // a first frame and three consecutive frames
        receive(0x7E8, "3000F0");
        QTRY_COMPARE_WITH_TIMEOUT(sent.size(), 4, 2000);
        for (int i = 2; i < 4; ++i)
            QVERIFY2(sentAt[i] - sentAt[i - 1] >= 110 && sentAt[i] - sentAt[i - 1] < 200, qPrintable(QString::number(sentAt[i] - sentAt[i - 1])));
    }
    // Issue #4 7522363555 item 2: what the record redacts. By content (also a DID not first in a
    // read of several), by the request an answer was matched to (also truncated), and every
    // answer not matched to a request. Negative answers and other answers stay as hex.
    void diagnosticsRedaction() {
        const QByteArray vin("TESTVIN0000000001");
        const auto hidden = [&](const QJsonObject& o) {
            const QByteArray text = QJsonDocument(o).toJson().toUpper();
            return o.value("payload").toString() == QStringLiteral("REDACTED") && !o.value("payload_redacted").toString().isEmpty()
                   && !text.contains("TESTVIN") && !text.contains("54 45 53 54");
        };
        // By content.
        for (const char* prefix : {"490201", "490D01", "62F190", "62F18C", "62F198", "5A90", "2EF190", "62F1890102F190"}) {
            QJsonObject o; DiagnosticNotes::putPayload(o, QByteArray::fromHex(prefix) + vin);
            QVERIFY2(hidden(o), prefix);
            QCOMPARE(o.value("payload_bytes").toInt(), int(QByteArray::fromHex(prefix).size() + vin.size()));
        }
        // By the matched request: several DIDs, the identifying one second; a truncated answer.
        const QByteArray multi = QByteArray::fromHex("22F189F190");
        QJsonObject o1; DiagnosticNotes::putAnswer(o1, QByteArray::fromHex("62F1890102") + vin, multi, true);
        QVERIFY(hidden(o1));
        QJsonObject o2; DiagnosticNotes::putAnswer(o2, QByteArray::fromHex("62F1890102") + vin.left(3), multi, true);
        QVERIFY(hidden(o2));
        QJsonObject o3; DiagnosticNotes::putAnswer(o3, QByteArray::fromHex("4902") + vin.left(5), QByteArray::fromHex("0902"), true);
        QVERIFY(hidden(o3));
        // Not matched: redacted whatever it holds.
        QJsonObject o4; DiagnosticNotes::putAnswer(o4, QByteArray::fromHex("620105") + vin, QByteArray::fromHex("220105"), false);
        QVERIFY(hidden(o4));
        QCOMPARE(o4.value("payload_redacted").toString(), QStringLiteral("not matched to a request of this handler"));
        // Negative answers carry no data; other matched answers stay as hex.
        QJsonObject o5; DiagnosticNotes::putAnswer(o5, QByteArray::fromHex("7F2231"), multi, true);
        QCOMPARE(o5.value("payload").toString(), QStringLiteral("7F 22 31"));
        QJsonObject o6; DiagnosticNotes::putAnswer(o6, QByteArray::fromHex("7F2231"), multi, false);
        QCOMPARE(o6.value("payload").toString(), QStringLiteral("7F 22 31"));
        QJsonObject o7; DiagnosticNotes::putAnswer(o7, QByteArray::fromHex("620105AA"), QByteArray::fromHex("220105"), true);
        QCOMPARE(o7.value("payload").toString(), QStringLiteral("62 01 05 AA"));
        QJsonObject o8; DiagnosticNotes::putAnswer(o8, QByteArray::fromHex("410C1AF8"), QByteArray::fromHex("010C"), true);
        QCOMPARE(o8.value("payload").toString(), QStringLiteral("41 0C 1A F8"));
        // Requests: a read asks, it holds nothing; a write of the VIN holds it.
        QJsonObject r1; DiagnosticNotes::putPayload(r1, multi);
        QCOMPARE(r1.value("payload").toString(), QStringLiteral("22 F1 89 F1 90"));
        QJsonObject r2; DiagnosticNotes::putPayload(r2, QByteArray::fromHex("2EF190") + vin);
        QVERIFY(hidden(r2));
    }
    void liveInputSession() {
        QTemporaryDir dir; auto api = std::make_shared<FakeApi>();
        PCANBasicConnection c("PCAN_USBBUS1",500000,dir.path(),api,4);
        auto finish=qScopeGuard([&] { c.prepareForDestruction(); });
        QVERIFY(liveStartAndWait(c));
        auto state = c.captureControlState();
        QVERIFY(state.active); QVERIFY(state.liveInput); QVERIFY(!state.traceOn); QVERIFY(!state.stopPending);
        QCOMPARE(state.traceClosure,CANConnection::TraceClosure::NotStarted);
        QCOMPARE(api->initializes.load(),1);
        worker(c,[&] {
            QVERIFY(c.mReading); QVERIFY(!c.mTrace);
            QCOMPARE(api->values[PCAN_LISTEN_ONLY],DWORD(PCAN_PARAMETER_ON));
            api->data(3); c.drain();
        });
        for (int i=0;i<3;++i) {
            QVERIFY(c.getQueue().peek()); QCOMPARE(c.getQueue().peek()->frameId(),quint32(0x321)); c.getQueue().dequeue();
        }
        QVERIFY(!c.getQueue().peek());
        QCOMPARE(c.mHealth->received.load(),quint64(3));
        const QString directory = c.sessionDirectory();

        QVERIFY(c.requestCaptureStop());
        QTRY_VERIFY_WITH_TIMEOUT(!c.captureControlState().stopInFlight,3000);
        state = c.captureControlState();
        QVERIFY(!state.active); QVERIFY(state.deviceReleased); QVERIFY(!state.releaseUnknown);
        QVERIFY(!state.stopPending); QVERIFY(!state.failed); QVERIFY(state.liveInput);
        QCOMPARE(state.stopCompleted,state.stopRequest);
        QCOMPARE(state.traceClosure,CANConnection::TraceClosure::NotStarted);
        QCOMPARE(api->uninitializes.load(),1);
        const int reads = api->reads.load();
        worker(c,[&] {
            QVERIFY(!c.mReading);
            api->data(2); c.drain(); // the sole reader stays shut after Stop
            QVERIFY(traceSets(*api).isEmpty());
            QCOMPARE(api->values[PCAN_TRACE_STATUS],DWORD(PCAN_PARAMETER_OFF));
            api->records.clear();
        });
        QCOMPARE(api->reads.load(),reads);
        const auto meta = QJsonDocument::fromJson(journal(c)).object();
        QVERIFY(meta.value("mode").toString().contains("live input"));
        QVERIFY(meta.value("trace").toString().startsWith("not used"));
        QVERIFY(!meta.contains("trace_filename_prefix")); QVERIFY(!meta.contains("capture_scenario"));
        QVERIFY(!meta.contains("vehicle_state"));
        QVERIFY(QDir(directory).entryList({"*.trc"},QDir::Files).isEmpty());

        // A capture still works afterwards and is a normal Trace session.
        QVERIFY(startAndWait(c,"after-live"));
        state = c.captureControlState();
        QVERIFY(!state.liveInput); QCOMPARE(state.traceClosure,CANConnection::TraceClosure::Active);
        QCOMPARE(state.scenario,QString("after-live"));
        QVERIFY(c.stopCapture());
        QCOMPARE(c.captureControlState().traceClosure,CANConnection::TraceClosure::ConfirmedOff);

        // And a live session after that capture again leaves Trace alone.
        worker(c,[&] { api->sets.clear(); });
        QVERIFY(liveStartAndWait(c));
        QCOMPARE(c.captureControlState().traceClosure,CANConnection::TraceClosure::NotStarted);
        QVERIFY(c.stopCapture());
        worker(c,[&] { QVERIFY(traceSets(*api).isEmpty()); });
        QCOMPARE(api->uninitializes.load(),3);
        QVERIFY(!api->wrongThread.load());
    }
    void liveInputSessionFault_data() {
        QTest::addColumn<QString>("fault");
        for (const auto* name : {"busoff-read","busoff-status","read-error"}) QTest::newRow(name)<<QString(name);
    }
    // A device fault ends the live session like a capture: released, reader shut, failure kept.
    void liveInputSessionFault() {
        QFETCH(QString,fault); QTemporaryDir dir; auto api = std::make_shared<FakeApi>();
        PCANBasicConnection c("PCAN_USBBUS1",500000,dir.path(),api,4);
        auto finish=qScopeGuard([&] { c.prepareForDestruction(); });
        QVERIFY(liveStartAndWait(c));
        const auto started = c.captureControlState().startRequest;
        worker(c,[&] {
            if (fault=="busoff-status") { api->currentStatus=PCAN_ERROR_BUSOFF; return; } // seen by the monitor
            FakeApi::Record r; r.result = fault=="busoff-read" ? PCAN_ERROR_BUSOFF : PCAN_ERROR_ILLHW;
            api->records.push_back(r); c.drain();
        });
        QTRY_VERIFY_WITH_TIMEOUT(!c.captureControlState().active,3000);
        QTRY_COMPARE_WITH_TIMEOUT(api->uninitializes.load(),1,3000);
        const auto state = c.captureControlState();
        QVERIFY(state.failed); QVERIFY(state.liveInput); QCOMPARE(state.startRequest,started);
        QVERIFY(state.deviceReleased); QVERIFY(!state.releaseUnknown); QVERIFY(!state.stopPending);
        QCOMPARE(state.traceClosure,CANConnection::TraceClosure::NotStarted);
        worker(c,[&] { QVERIFY(!c.mReading); QVERIFY(traceSets(*api).isEmpty()); });
        QVERIFY(!api->wrongThread.load());
    }
    // 【Claude Code（Opus 5.5）】Issue #4 audit P0-1: the sink gets every frame of its session in
    // order, with its type, while the display queue (4 slots here) is full or paused; nothing
    // before the session or after its release; a capture session has no sink.
    void liveInputSinkIndependentOfDisplay() {
        QTemporaryDir dir; auto api = std::make_shared<FakeApi>();
        PCANBasicConnection c("PCAN_USBBUS1",500000,dir.path(),api,4);
        auto finish=qScopeGuard([&] { c.prepareForDestruction(); });
        auto sink = std::make_shared<RecordingSink>();
        QVERIFY(liveStartAndWait(c,sink));
        worker(c,[&] {
            api->data(10); c.drain();          // more than the display queue holds
            c.piSuspend(true);                 // display paused
            api->data(5);
            FakeApi::Record rtr; rtr.msg.ID=0x321; rtr.msg.MSGTYPE=PCAN_MESSAGE_RTR; rtr.msg.LEN=0;
            api->records.push_back(rtr);
            c.drain();
            c.piSuspend(false);
        });
        const QVector<CommFrame> frames = sink->taken();
        QCOMPARE(frames.size(),16);
        for (int i=0;i<15;++i) {
            QCOMPARE(frames[i].frameType(),CommFrame::CANDataFrame);
            QCOMPARE(frames[i].frameId(),quint32(0x321));
            QCOMPARE(quint8(frames[i].payload().at(0)),quint8(i<10 ? i : i-10));
            QVERIFY(frames[i].isReceived());
        }
        QCOMPARE(frames[15].frameType(),CommFrame::RemoteRequestFrame);
        QVERIFY(c.captureControlState().displayDropped >= 6); // the display lost frames, the sink none
        QVERIFY(c.requestCaptureStop());
        QTRY_VERIFY_WITH_TIMEOUT(!c.captureControlState().stopInFlight,3000);
        QVERIFY(c.captureControlState().deviceReleased);
        worker(c,[&] { QVERIFY(!c.mLiveSink); api->data(3); c.drain(); api->records.clear(); });
        QCOMPARE(sink->taken().size(),16);
        QVERIFY(startAndWait(c,"capture after live"));  // a capture never feeds the old sink
        worker(c,[&] { QVERIFY(!c.mLiveSink); api->data(2); c.drain(); });
        QCOMPARE(sink->taken().size(),16);
        QVERIFY(c.stopCapture());
        QVERIFY(!api->wrongThread.load());
    }
    // Trace found ON at a live start is not ours to keep: the start fails, release turns it
    // OFF and verifies, and the connection is left safe for a later session.
    void liveInputRefusesTraceAlreadyOn() {
        QTemporaryDir dir; auto api = std::make_shared<FakeApi>();
        api->values[PCAN_TRACE_STATUS]=PCAN_PARAMETER_ON;
        PCANBasicConnection c("PCAN_USBBUS1",500000,dir.path(),api,4);
        auto finish=qScopeGuard([&] { c.prepareForDestruction(); });
        QVERIFY(!c.startLiveInput(nullptr)); // a live session always has a sink
        QVERIFY(c.startLiveInput(std::make_shared<RecordingSink>()));
        QTRY_VERIFY_WITH_TIMEOUT(!c.captureControlState().startInFlight,3000);
        const auto state = c.captureControlState();
        QVERIFY(!state.startSucceeded); QVERIFY(!state.active); QVERIFY(state.failed); QVERIFY(state.liveInput);
        QVERIFY(state.deviceReleased); QVERIFY(!state.stopPending);
        QCOMPARE(state.traceClosure,CANConnection::TraceClosure::ConfirmedOff);
        QCOMPARE(api->uninitializes.load(),1);
        worker(c,[&] {
            const auto sets = traceSets(*api); // the closing OFF only
            QCOMPARE(sets.size(),1); QCOMPARE(int(sets.first()),int(PCAN_TRACE_STATUS));
            QCOMPARE(api->values[PCAN_TRACE_STATUS],DWORD(PCAN_PARAMETER_OFF));
        });
        QVERIFY(liveStartAndWait(c));
        QVERIFY(c.stopCapture());
        QVERIFY(!api->wrongThread.load());
    }
    // 【Claude Code（Opus 5.5）】Issue #4 7521941631: capture and passive JS in one session. Trace
    // is enabled and closed as for every capture, the one reader hands every frame to both the
    // sink and the display queue, the adapter stays listen-only, and the sink gets nothing after
    // Stop. A sink that stops taking frames (the JS ended or faulted) never affects the capture.
    void captureWithJsInput() {
        QTemporaryDir dir; auto api = std::make_shared<FakeApi>();
        PCANBasicConnection c("PCAN_USBBUS1",500000,dir.path(),api,16);
        auto finish=qScopeGuard([&] { c.prepareForDestruction(); });
        auto sink = std::make_shared<RecordingSink>();
        sink->addLogicVersion("1.5.2"); // issue #16: the passive JS logic runs before the capture starts
        QVERIFY(!c.startCaptureWithLiveInput("baseline-A", nullptr)); // a JS capture has a sink
        QVERIFY(!c.startCaptureWithLiveInput("   ", sink));           // and a scenario
        QVERIFY(c.startCaptureWithLiveInput("baseline-A", sink));
        QTRY_VERIFY_WITH_TIMEOUT(!c.captureControlState().startInFlight,4000);
        auto state = c.captureControlState();
        QVERIFY(state.startSucceeded); QVERIFY(state.active); QVERIFY(state.traceOn);
        QVERIFY(!state.liveInput); QVERIFY(state.jsInput);
        QCOMPARE(state.traceClosure,CANConnection::TraceClosure::Active);
        QCOMPARE(state.scenario,QString("baseline-A"));
        worker(c,[&] {
            QVERIFY(c.mReading); QVERIFY(c.mTrace);
            QCOMPARE(api->values[PCAN_LISTEN_ONLY],DWORD(PCAN_PARAMETER_ON)); // passive: nothing can be sent
            QCOMPARE(api->values[PCAN_TRACE_STATUS],DWORD(PCAN_PARAMETER_ON));
            api->data(5); c.drain();
        });
        QCOMPARE(sink->taken().size(),5);
        for (int i=0;i<5;++i) {
            QVERIFY(c.getQueue().peek()); QCOMPARE(c.getQueue().peek()->frameId(),quint32(0x321)); c.getQueue().dequeue();
        }
        QCOMPARE(c.mHealth->received.load(),quint64(5));
        const QString directory = c.sessionDirectory();

        QVERIFY(c.stopCapture());
        state = c.captureControlState();
        QVERIFY(!state.active); QVERIFY(state.deviceReleased); QVERIFY(!state.failed); QVERIFY(state.jsInput);
        QCOMPARE(state.traceClosure,CANConnection::TraceClosure::ConfirmedOff);
        worker(c,[&] { api->data(2); c.drain(); api->records.clear(); });
        QCOMPARE(sink->taken().size(),5); // nothing after Stop
        const auto meta = QJsonDocument::fromJson(journal(c)).object();
        QCOMPARE(meta.value("capture_scenario").toString(),QString("baseline-A"));
        QCOMPARE(meta.value("vehicle_state").toString(),QString("baseline-A")); // issue #4 7552123787
        QVERIFY(meta.value("trace").toString().startsWith("PEAK segmented TRC 1.1"));
        QVERIFY(meta.value("js_input").toString().contains("never the TRC"));
        QVERIFY(!QDir(renamed(directory)).entryList({"*.trc"},QDir::Files).isEmpty());
        // Issue #16: its name and session.json give the JS Logic version (1.5.2: no .0 patch to leave out).
        QVERIFY2(QRegularExpression("^\\d{8}_\\d{2}-\\d{2}-\\d{2}_baseline-A_jsv1\\.5\\.2_listen_S\\d{2,}_\\d+s$")
                     .match(QFileInfo(renamed(directory)).fileName()).hasMatch(), qPrintable(renamed(directory)));
        QCOMPARE(meta.value("js_logic_versions").toArray(),QJsonArray({"1.5.2"}));

        // The next plain capture has no sink and no JS flag.
        QVERIFY(startAndWait(c,"capture-only"));
        state = c.captureControlState();
        QVERIFY(!state.jsInput); QVERIFY(!state.liveInput);
        worker(c,[&] { api->data(1); c.drain(); });
        QCOMPARE(sink->taken().size(),5);
        QVERIFY(c.stopCapture());
        QVERIFY(!api->wrongThread.load());
    }
    void guiActionsRejectedDuringAsyncStart() {
        QTemporaryDir dir; guiCaptureRoot=dir.path(); guiApis.clear();
        guiApiFactory=[] { return std::make_shared<FakeApi>(); };
        ConnectionWindow window; window.rxBroadcastGVRET->close(); window.rxBroadcastKayak->close();
        QSemaphore entered, resume;
        QPointer<PCANBasicConnection> connection;
        auto cleanup=qScopeGuard([&] {
            resume.release();
            if (connection && connection->captureControlState().startInFlight)
                QTRY_VERIFY_WITH_TIMEOUT(!connection->captureControlState().startInFlight,4000);
            clearConnections(window);
            guiApiFactory={}; guiApis.clear(); guiCaptureRoot.clear();
        });
        connection=static_cast<PCANBasicConnection*>(
            window.create(CANCon::PCAN_BASIC,"PCAN_USBBUS1",{},0,500000,false,0,true,true,false));
        QVERIFY(connection); window.connModel->add(connection); window.ui->tableConnections->selectRow(0);
        worker(*connection,[&] { guiApis[0]->initializedHook=[&] { entered.release(); resume.acquire(); }; });
        QVERIFY(connection->startCapture("starting"));
        QVERIFY(entered.tryAcquire(1,1000));
        window.handleRemoveConn();
        window.handleResetConn();
        QCOMPARE(window.connModel->rowCount(),1);
        QVERIFY(connection->captureControlState().startInFlight);
        QVERIFY(window.mPendingCaptureActions.isEmpty());
        resume.release();
        QTRY_VERIFY_WITH_TIMEOUT(!connection->captureControlState().startInFlight,3000);
        QVERIFY(connection->captureControlState().active);
        removeConnection(window);
        QCOMPARE(window.connModel->rowCount(),0);
    }
    void stopQueueDispatchFailureRestoresState() {
        QTemporaryDir dir; auto api = std::make_shared<FakeApi>();
        PCANBasicConnection c("PCAN_USBBUS1",500000,dir.path(),api,4); c.start();
        QSignalSpy errors(&c,&CANConnection::error);
        worker(c,[&] { c.mRejectNextStopDispatchForTest = true; });
        QVERIFY(!c.requestCaptureStop());
        auto state = c.captureControlState();
        QVERIFY(state.active); QVERIFY(!state.stopInFlight); QVERIFY(!state.stopPending);
        QVERIFY(errors.count() > 0);
        QVERIFY(c.requestCaptureStop());
        QTRY_VERIFY_WITH_TIMEOUT(!c.captureControlState().stopInFlight,3000);
        QVERIFY(c.captureControlState().deviceReleased);
        QVERIFY(c.captureControlState().diagnosticsComplete);
        QVERIFY(!api->wrongThread.load());
    }
    void traceUnknownSafeShutdown() {
        QTemporaryDir dir; auto api = std::make_shared<FakeApi>();
        PCANBasicConnection c("PCAN_USBBUS1",500000,dir.path(),api,4); c.start();
        worker(c,[&] { api->failSet = PCAN_TRACE_STATUS; });
        QVERIFY(c.requestCaptureShutdown());
        QTRY_VERIFY_WITH_TIMEOUT(c.captureControlState().retirementReady,4000);
        const auto state = c.captureControlState();
        QVERIFY(state.deviceReleased); QVERIFY(state.diagnosticsComplete);
        QVERIFY(state.stopPending); QVERIFY(state.retirementReady);
        QCOMPARE(state.traceClosure,CANConnection::TraceClosure::Unknown);
        QVERIFY(!c.startCapture("must-not-reinitialize"));
        QCOMPARE(api->initializes.load(),1); QCOMPARE(api->uninitializes.load(),1);
        const auto final = QJsonDocument::fromJson(journal(c)).object();
        QCOMPARE(final["trace_final"].toObject()["state"].toString(),QString("unknown"));
        QVERIFY(!api->wrongThread.load());
    }
    void stopRequestRecordedWhileWorkerBlocked() {
        QTemporaryDir dir; auto api=std::make_shared<FakeApi>();
        QSemaphore entered, resume; std::atomic<bool> first{true};
        PCANBasicConnection c("PCAN_USBBUS1",500000,dir.path(),api);
        auto cleanup=qScopeGuard([&] {
            resume.release();
            QVERIFY(QTest::qWaitFor([&] { return !c.captureControlState().stopInFlight; },4000));
            c.prepareForDestruction();
        });
        c.start(); QVERIFY(c.captureControlState().active);
        worker(c,[&] { api->readHook=[&] { if(first.exchange(false)) { entered.release(); resume.acquire(); } }; });
        QVERIFY(entered.tryAcquire(1,1500));
        c.mRejectNextStopDispatchForTest=true; // atomic hook; Worker is deliberately blocked
        QVERIFY(!c.requestCaptureStop());
        QCOMPARE(c.mHealth->captureStopRequestedAt.load(),qint64(-1));
        QVERIFY(!c.captureControlState().stopInFlight); QVERIFY(!c.captureControlState().stopPending);
        const auto before=PcanHealth::nowMs();
        QVERIFY(c.requestCaptureStop());
        const auto accepted=c.mHealth->captureStopRequestedAt.load();
        QVERIFY(accepted>=before); QVERIFY(accepted<=PcanHealth::nowMs());
        QVERIFY(!c.requestCaptureStop());
        QCOMPARE(c.mHealth->captureStopRequestedAt.load(),accepted);
        const auto persisted=[&] {
            QFile file(c.sessionDirectory()+"/health.jsonl");
            if (!file.open(QIODevice::ReadOnly)) return false;
            for (const auto& line : file.readAll().split('\n')) {
                const auto sample=QJsonDocument::fromJson(line).object();
                if (sample["runtime_evidence"].toObject()["capture_stop_requested_mono_ms"].toInteger(-1)==accepted &&
                    sample["read_in_progress"].toBool()) return true;
            }
            return false;
        };
        QTRY_VERIFY_WITH_TIMEOUT(persisted(),3000); // real Diagnostics flush, before SDK Read returns
        QVERIFY(c.captureControlState().stopInFlight); QCOMPARE(api->uninitializes.load(),0);
        resume.release();
        QTRY_VERIFY_WITH_TIMEOUT(!c.captureControlState().stopInFlight,4000);
        const auto final=QJsonDocument::fromJson(journal(c)).object();
        QCOMPARE(final["final_state"].toObject()["capture_stop_requested_mono_ms"].toInteger(),accepted);
        QVERIFY(c.captureControlState().deviceReleased); QVERIFY(!api->wrongThread.load());
    }
    void diagnosticsFinalTrace_data() {
        QTest::addColumn<QString>("fault"); QTest::addColumn<QString>("state");
        QTest::newRow("off")<<QString("none")<<QString("confirmed_off");
        QTest::newRow("still-on")<<QString("on")<<QString("still_on");
        QTest::newRow("get-failure")<<QString("get")<<QString("unknown");
        QTest::newRow("close-failure")<<QString("set")<<QString("unknown");
    }
    void diagnosticsFinalTrace() {
        QFETCH(QString,fault); QFETCH(QString,state); QTemporaryDir dir; auto api=std::make_shared<FakeApi>();
        PCANBasicConnection c("PCAN_USBBUS1",500000,dir.path(),api,4); c.start();
        worker(c,[&] {
            if(fault=="on") api->traceStaysOn=true;
            if(fault=="get") api->failGet=PCAN_TRACE_STATUS;
            if(fault=="set") api->failSet=PCAN_TRACE_STATUS;
        });
        c.stop(); QCOMPARE(c.prepareForDestruction(),fault=="none");
        QVERIFY(c.mDiagnostics->wait(2000));
        const auto final=QJsonDocument::fromJson(contents(QDir(c.sessionDirectory()).filePath("session.json"))).object()["trace_final"].toObject();
        QCOMPARE(final["state"].toString(),state);
        QVERIFY(final["before_close"].toObject()["completed"].toBool());
        QVERIFY(final["close"].toObject()["completed"].toBool());
        const auto after=final["after_close"].toObject();
        if(fault=="set") { QVERIFY(!after["attempted"].toBool()); QVERIFY(after["readback"].isNull()); }
        else { QVERIFY(after["completed"].toBool()); QVERIFY(after["mono_ms"].toInteger()>=0); }
        if(fault=="get") { QVERIFY(!after["readback_valid"].toBool()); QVERIFY(after["readback"].isNull()); }
    }
    void traceStorageMonitorObservations() {
        QTemporaryDir root; QVERIFY(root.isValid());
        auto state = std::make_shared<PcanHealth::State>();
        PcanDiagnostics diagnostics(root.path(),
            QJsonObject{{"session_id", "storage-fake"}, {"trace_filename_prefix", "scenario_"}},
            state, [] { return 0; }, 8);
        const qint64 start = PcanHealth::nowMs();
        diagnostics.monitorStorage(start);
        QCOMPARE(state->storageFileState.load(), 1); // empty and idle is not SUSPECT
        QCOMPARE(state->traceVolumes.load(), quint64(0));
        QCOMPARE(state->traceBytes.load(), qint64(0));
        for (int cycle = 1; cycle <= 3; ++cycle) {
            state->received = quint64(cycle * 100);
            diagnostics.monitorStorage(start + cycle * 10000);
            QCOMPARE(state->storageFileState.load(), cycle == 3 ? 2 : 1);
        }
        QCOMPARE(state->traceLastGrowth.load(), qint64(-1));
        QCOMPARE(state->captureFailure.load(), false);
        QVERIFY(state->storageLastAlert.contains("SUSPECT"));
        QFile first(QDir(root.path()).filePath("PCAN_USBBUS1.trc"));
        QVERIFY(first.open(QIODevice::WriteOnly)); QCOMPARE(first.write("abc", 3), qint64(3)); first.close();
        diagnostics.monitorStorage(start + 40000);
        QCOMPARE(state->storageFileState.load(), 1);
        QCOMPARE(state->traceVolumes.load(), quint64(1));
        QCOMPARE(state->traceBytes.load(), qint64(3));
        QVERIFY(state->traceLastGrowth.load() >= 0);
        QFile second(QDir(root.path()).filePath("scenario_PCAN_USBBUS1_1.trc"));
        QVERIFY(second.open(QIODevice::WriteOnly)); QCOMPARE(second.write("defg", 4), qint64(4)); second.close();
        diagnostics.monitorStorage(start + 50000);
        QCOMPARE(state->traceVolumes.load(), quint64(2));
        QCOMPARE(state->traceBytes.load(), qint64(7));
        QCOMPARE(state->storageFileState.load(), 1);
        state->received = 400; diagnostics.monitorStorage(start + 60000);
        state->received = 400; diagnostics.monitorStorage(start + 70000);
        QCOMPARE(state->storageFileState.load(), 1); // idle traffic breaks consecutive growth criterion
        QVERIFY(QDir(root.path()).removeRecursively());
        diagnostics.monitorStorage(start + 80000);
        QCOMPARE(state->storageFileState.load(), 3); // query failure, not no growth
        QCOMPARE(state->traceBytes.load(), qint64(-1));
        QVERIFY(state->storageLastAlert.contains("query failed"));
        auto snapshot = diagnostics.sample(start + 80000);
        QCOMPARE(snapshot.value("trace_file_state").toInt(), 3);
        QVERIFY(snapshot.value("runtime_evidence").toObject().value("storage_last_alert")
            .toString().contains("query failed"));
        diagnostics.writeFailure("simulated health.jsonl write failure");
        QVERIFY(state->incomplete.load());
        QCOMPARE(state->writeErrors.load(), quint64(1));
        QVERIFY(state->storageLastAlert.contains("query failed")); // survives journal failure
        QCOMPARE(state->captureFailure.load(), false);
    }
    void traceReadySnapshotAndRecordingInterval() {
        QTemporaryDir root; auto api=std::make_shared<FakeApi>();
        PCANBasicConnection c("PCAN_USBBUS1",500000,root.path(),api);
        QVERIFY(!c.captureControlState().traceReady);
        c.start(); QVERIFY(c.captureControlState().traceReady);
        const auto readyAt=c.mHealth->traceReadyAt.load();
        QVERIFY(readyAt>=0); QCOMPARE(c.mHealth->captureStopRequestedAt.load(),qint64(-1));
        worker(c,[&] {
            c.mMonitor->stop();
            c.mHealth->traceChecked=PcanHealth::nowMs()-2000;
            QVERIFY(!c.captureControlState().traceReady);
            c.mHealth->traceChecked=PcanHealth::nowMs();
            ++c.mHealth->traceSequence;
            QVERIFY(!c.captureControlState().traceReady); // changing observation is UNKNOWN
            ++c.mHealth->traceSequence;
            c.mHealth->traceActive=false;
            QVERIFY(!c.captureControlState().traceReady);
            c.mHealth->traceActive=true;
        });
        QVERIFY(c.captureControlState().traceReady);
        const auto requestedAt=PcanHealth::nowMs();
        QVERIFY(c.requestCaptureStop());
        QVERIFY(!c.captureControlState().traceReady);
        QTRY_VERIFY_WITH_TIMEOUT(!c.captureControlState().stopInFlight,3000);
        const auto final=QJsonDocument::fromJson(journal(c)).object();
        const auto interval=final["final_state"].toObject();
        QCOMPARE(interval["trace_ready_mono_ms"].toInteger(),readyAt);
        QVERIFY(interval["capture_stop_requested_mono_ms"].toInteger()>=requestedAt);
        QVERIFY(final["coverage"].toString().contains("post-Stop tail excluded"));
        QVERIFY(startAndWait(c,"independent-next-session"));
        QCOMPARE(c.mHealth->captureStopRequestedAt.load(),qint64(-1));
        QVERIFY(c.stopCapture()); QVERIFY(c.prepareForDestruction());
    }
    void traceStorageBarrier_data() {
        QTest::addColumn<bool>("fatal");
        QTest::newRow("Stop") << false;
        QTest::newRow("fatal-drain") << true;
    }
    void traceStorageBarrier() {
        QFETCH(bool, fatal);
        QTemporaryDir root; auto api=std::make_shared<FakeApi>(); api->data(1);
        QSemaphore entered,resume;
        std::atomic<int> scans{0};
        PCANBasicConnection c("PCAN_USBBUS1",500000,root.path(),api);
        c.mDiagnosticSetupForTest=[&](PcanDiagnostics& d) {
            d.mStorageScanHook=[&] { ++scans; entered.release(); resume.acquire(); };
        };
        auto cleanup=qScopeGuard([&] {
            resume.release();
            QVERIFY(QTest::qWaitFor([&] { return !c.captureControlState().stopInFlight; },4000));
            c.stopCapture(); QVERIFY(c.prepareForDestruction());
        });
        c.start(); QVERIFY(c.captureControlState().active);
        QVERIFY(entered.tryAcquire(1,2000));
        QVERIFY(c.mHealth->storageInProgress.load());
        const QString session=c.sessionDirectory();
        const QString raw=QDir(session).filePath("PCAN_USBBUS1.trc");
        const QString named=c.mTracePrefix+"PCAN_USBBUS1.trc"; // from the session's ID, not its folder's name
        const QString target=QDir(session).filePath(named);
        QVERIFY(QFileInfo::exists(raw));
        if (fatal) {
            QVERIFY(QMetaObject::invokeMethod(&c,[&] {
                FakeApi::Record r; r.result=PCAN_ERROR_ILLHW; api->records.push_back(r); c.drain();
            },Qt::QueuedConnection));
        } else QVERIFY(c.requestCaptureStop());
        QTRY_COMPARE_WITH_TIMEOUT(api->uninitializes.load(),1,1000);
        // Device release has completed, while naming must still wait for the
        // admitted scan. No GUI wait, new scan, or premature final metadata.
        QVERIFY(QFileInfo::exists(raw)); QVERIFY(!QFileInfo::exists(target));
        QCOMPARE(scans.load(),1);
        const auto before=QJsonDocument::fromJson(contents(QDir(session).filePath("session.json"))).object();
        QVERIFY(!before["closed_normally"].toBool());
        resume.release();
        QTRY_VERIFY_WITH_TIMEOUT(!c.mHealth->storageInProgress.load(),2000);
        if (fatal) QTRY_COMPARE_WITH_TIMEOUT(c.getStatus(),CANCon::NOT_CONNECTED,2000);
        else QTRY_VERIFY_WITH_TIMEOUT(!c.captureControlState().stopInFlight,3000);
        QVERIFY(c.mDiagnostics->wait(2500));
        const QDir now(renamed(session)); // issue #4 7540360218: renamed after a Stop, kept after a failure
        QCOMPARE(now.path()==session,fatal);
        QVERIFY(!QFileInfo::exists(now.filePath("PCAN_USBBUS1.trc"))); QVERIFY(QFileInfo::exists(now.filePath(named)));
        const auto final=QJsonDocument::fromJson(contents(now.filePath("session.json"))).object();
        QVERIFY(final["closed_normally"].toBool());
        QCOMPARE(named,final["session_id"].toString().section('-',0,0)+"_Cruise_PCAN_USBBUS1.trc");
        const auto state=final["final_state"].toObject();
        QCOMPARE(state["storage_file_state"].toInt(),1);
        QCOMPARE(state["trace_volume_count"].toInteger(),qint64(1));
        QVERIFY(state["trace_total_bytes"].toInteger()>0);
        QVERIFY(state["storage_checked_ms"].toInteger()>=0);
        QVERIFY(!state["storage_query_in_progress"].toBool());
        QCOMPARE(final["end_reason"].toString(),fatal ? QString("capture_failure") : QString("normal_stop"));
        QCOMPARE(scans.load(),1); QVERIFY(!api->wrongThread.load());
    }
    void traceStorageFinalMetadata_data() {
        QTest::addColumn<bool>("queryFailure");
        QTest::newRow("normal") << false;
        QTest::newRow("query-failure") << true;
    }
    void traceStorageFinalMetadata() {
        QFETCH(bool,queryFailure); QTemporaryDir root;
        const QString session=root.filePath("session"); QVERIFY(QDir().mkpath(session));
        auto state=std::make_shared<PcanHealth::State>();
        PcanDiagnostics d(session,{},state,[]{return 0;},8);
        d.monitorStorage(PcanHealth::nowMs());
        QCOMPARE(state->storageFileState.load(),1);
        if (queryFailure) {
            QVERIFY(QDir(session).removeRecursively());
            d.monitorStorage(PcanHealth::nowMs());
            QVERIFY(QDir().mkpath(session)); // allow recording the actual query failure after recovery
        }
        const auto checked=state->storageChecked.load();
        d.start(); QVERIFY(d.waitUntilReady(1000)==PcanDiagnostics::Startup::Ready);
        d.requestStop(); QVERIFY(d.wait(2000));
        const auto final=QJsonDocument::fromJson(contents(QDir(session).filePath("session.json"))).object();
        const auto observation=final["final_state"].toObject();
        QCOMPARE(observation["storage_file_state"].toInt(),queryFailure ? 3 : 1);
        QCOMPARE(observation["storage_checked_ms"].toInteger(),checked);
        QVERIFY(observation.contains("storage_space_state"));
        QVERIFY(observation.contains("storage_bytes_available"));
        QVERIFY(observation.contains("trace_last_growth_ms"));
        QVERIFY(observation.contains("storage_last_alert"));
        if (queryFailure) {
            QVERIFY(observation["trace_volume_count"].isNull());
            QCOMPARE(observation["trace_total_bytes"].toInteger(),qint64(-1));
            QVERIFY(observation["storage_last_alert"].toString().contains("query failed"));
        } else {
            QCOMPARE(observation["trace_volume_count"].toInteger(),qint64(0));
            QCOMPARE(observation["trace_total_bytes"].toInteger(),qint64(0));
        }
    }
    void traceStorageStopDuringQuery() {
        QTemporaryDir root; auto state=std::make_shared<PcanHealth::State>();
        state->traceActive=true;
        QSemaphore entered,resume;
        PcanDiagnostics d(root.path(),{},state,[]{return 0;},8);
        d.mStorageScanHook=[&] { entered.release(); resume.acquire(); };
        auto cleanup=qScopeGuard([&] { resume.release(); d.requestStop(); QVERIFY(d.wait(2000)); });
        d.start(); QVERIFY(entered.tryAcquire(1,1500));
        QVERIFY(state->storageInProgress.load());
        QVERIFY(!d.quiesceStorage(0)); // bounded failure keeps the admitted query alive
        QCOMPARE(state->storageSpaceState.load(),0); // no partial observation publication
        d.requestStop(); QVERIFY(!d.wait(25));
        const auto pending=QJsonDocument::fromJson(contents(root.filePath("session.json"))).object();
        QVERIFY(!pending["closed_normally"].toBool());
        QCOMPARE(pending["final_state"].toObject()["storage_checked_ms"].toInteger(),qint64(-1));
        QCOMPARE(state->storageChecked.load(),qint64(-1));
        resume.release(); QVERIFY(d.wait(2000));
        QVERIFY(d.quiesceStorage(0));
        const auto final=QJsonDocument::fromJson(contents(root.filePath("session.json"))).object();
        QVERIFY(final["closed_normally"].toBool());
        const auto observation=final["final_state"].toObject();
        QCOMPARE(observation["storage_file_state"].toInt(),1); // Stop is not a query failure
        QVERIFY(observation["storage_checked_ms"].toInteger()>=0);
        QVERIFY(!observation["storage_query_in_progress"].toBool());
        QVERIFY(observation["storage_last_alert"].toString().isEmpty());
    }
    void traceStorageSlowQueryCooldown() {
        QTemporaryDir root; auto state=std::make_shared<PcanHealth::State>();
        PcanDiagnostics d(root.path(),{},state,[]{return 0;},8);
        qint64 now=100000;
        int scans=0;
        d.mStorageClockForTest=[&] { return now; };
        d.mStorageScanHook=[&] { ++scans; now+=15000; }; // controlled 15s query, no wall-clock sleep
        QVERIFY(d.storageDue(now));
        d.monitorStorage(now);
        QCOMPARE(scans,1); QCOMPARE(d.mLastStorageRun,now);
        QVERIFY(!d.storageDue(now)); QVERIFY(!d.storageDue(now+9999));
        QVERIFY(d.storageDue(now+10000));
        const auto last=state->storageChecked.load();
        QVERIFY(d.quiesceStorage(0));
        now+=10000; d.monitorStorage(now);
        QCOMPARE(scans,1); QCOMPARE(state->storageChecked.load(),last);
    }
    // Issue #2 "错误记录附最近空间观测及年龄，区分未测/过期": the text an error record carries.
    void storageContextForErrorRecord() {
        QTemporaryDir root; auto state=std::make_shared<PcanHealth::State>();
        PcanDiagnostics d(root.path(),{},state,[]{return 0;},8);
        qint64 now=100000;
        d.mStorageClockForTest=[&] { return now; };
        QCOMPARE(d.storageContext(),QString("disk space not measured yet"));
        d.monitorStorage(now); // a real query of the temporary folder, on the storage clock
        QVERIFY2(QRegularExpression("^disk free \\d+ MiB.*, observed 0 ms ago$").match(d.storageContext()).hasMatch(),
                 qPrintable(d.storageContext()));
        const qint64 MiB=1024*1024;
        state->storageSpaceState=1; state->storageBytesAvailable=2048*MiB;
        QCOMPARE(d.storageContext(),QString("disk free 2048 MiB, observed 0 ms ago"));
        now+=PcanHealth::storageStaleMs;
        QCOMPARE(d.storageContext(),QString("disk free 2048 MiB, observed 30000 ms ago"));
        now+=1;
        QCOMPARE(d.storageContext(),QString("disk free 2048 MiB, observed 30001 ms ago (STALE)"));
        now=state->storageChecked.load()+5;
        state->storageBytesAvailable=1024*MiB-1;
        QCOMPARE(d.storageContext(),QString("disk free 1023 MiB (below 1 GiB, may be insufficient), observed 5 ms ago"));
        state->storageSpaceState=2; state->storageBytesAvailable=100*MiB;
        QCOMPARE(d.storageContext(),QString("disk free 100 MiB (below 256 MiB, low), observed 5 ms ago"));
        state->storageSpaceState=3; state->storageBytesAvailable=-1;
        QCOMPARE(d.storageContext(),QString("disk space query failed, observed 5 ms ago"));
        state->storageSpaceState=1; // a negative byte count is never shown as a size
        QCOMPARE(d.storageContext(),QString("disk space query failed, observed 5 ms ago"));
    }
    // A capture failure's error signal and its persisted last_failure (session.json) both end with
    // the storage context, aged on the same clock that stamped the observation (60 s on: STALE).
    // While capturing, events.txt keeps only the latest sampled text, so it is not checked here.
    void captureFailureRecordsStorageContext() {
        QTemporaryDir root; auto api=std::make_shared<FakeApi>(); api->data(1);
        std::atomic<qint64> offset{0};
        PCANBasicConnection c("PCAN_USBBUS1",500000,root.path(),api);
        c.mDiagnosticSetupForTest=[&](PcanDiagnostics& d) {
            d.mStorageClockForTest=[&] { return PcanHealth::nowMs()+offset.load(); };
        };
        QStringList errors;
        connect(&c,&CANConnection::error,this,[&](const QString& e) { errors << e; },Qt::DirectConnection);
        auto cleanup=qScopeGuard([&] {
            QVERIFY(QTest::qWaitFor([&] { return !c.captureControlState().stopInFlight; },4000));
            c.stopCapture(); QVERIFY(c.prepareForDestruction());
        });
        c.start(); QVERIFY(c.captureControlState().active);
        QTRY_VERIFY_WITH_TIMEOUT(c.mHealth->storageChecked.load()>=0 && !c.mHealth->storageInProgress.load(),3000);
        offset=60000;
        QVERIFY(QMetaObject::invokeMethod(&c,[&] {
            FakeApi::Record r; r.result=PCAN_ERROR_ILLHW; api->records.push_back(r); c.drain();
        },Qt::BlockingQueuedConnection));
        QTRY_COMPARE_WITH_TIMEOUT(c.getStatus(),CANCon::NOT_CONNECTED,3000);
        const QRegularExpression context("completeness FAILED/UNKNOWN; disk (free \\d+ MiB[^,]*|space query failed), observed 6\\d{4} ms ago \\(STALE\\)$");
        QTRY_VERIFY_WITH_TIMEOUT(c.mDiagnostics==nullptr || c.mDiagnostics->isFinished(),3000);
        const auto session=QJsonDocument::fromJson(contents(QDir(c.sessionDirectory()).filePath("session.json"))).object();
        const QString recorded=session["first_end_evidence"]["last_failure"].toString();
        QVERIFY2(context.match(recorded).hasMatch(),qPrintable(QJsonDocument(session).toJson()));
        bool signalled=false;
        for (const QString& e : errors) signalled=signalled || context.match(e).hasMatch();
        QVERIFY2(signalled,qPrintable(errors.join('\n')));
        QVERIFY(!api->wrongThread.load());
    }
    void traceStorageEmptyVolumeDoesNotProveGrowth() {
        QTemporaryDir root; auto state=std::make_shared<PcanHealth::State>();
        PcanDiagnostics d(root.path(),{},state,[]{return 0;},8);
        QFile first(root.filePath("PCAN_USBBUS1.trc"));
        QVERIFY(first.open(QIODevice::WriteOnly)); QCOMPARE(first.write("bytes"),qint64(5)); first.close();
        d.monitorStorage(PcanHealth::nowMs());
        for (int cycle=1; cycle<=3; ++cycle) {
            if (cycle==2) { QFile empty(root.filePath("PCAN_USBBUS1_1.trc")); QVERIFY(empty.open(QIODevice::WriteOnly)); }
            state->received=quint64(cycle);
            d.monitorStorage(PcanHealth::nowMs());
            QCOMPARE(state->storageFileState.load(),cycle==3 ? 2 : 1);
        }
        QCOMPARE(state->traceVolumes.load(),quint64(2));
        QCOMPARE(state->traceBytes.load(),qint64(5));
        // File creation alone is not demonstrated SDK write progress.
        QVERIFY(!state->captureFailure.load());
    }
    void diagnosticsAdditionalMetrics() {
        QTemporaryDir dir; auto api=std::make_shared<FakeApi>(); api->data(2);
        for(const auto type : {PCAN_MESSAGE_STATUS,PCAN_MESSAGE_ERRFRAME,PCAN_MESSAGE_RTR}) {
            FakeApi::Record r; r.msg.MSGTYPE=type; r.msg.LEN=0; api->records.push_back(r);
        }
        PCANBasicConnection c("PCAN_USBBUS1",500000,dir.path(),api,4); c.start();
        worker(c,[&] { api->readHook=[] { QThread::msleep(5); }; c.drain(); api->readHook={}; });
        QTRY_VERIFY_WITH_TIMEOUT(c.mDiagnostics->history().size()>=2,2000);
        const auto sample=c.mDiagnostics->history().last();
        QCOMPARE(sample["data_frames"].toInteger(),qint64(2)); QCOMPARE(sample["status_frames"].toInteger(),qint64(1));
        QCOMPARE(sample["error_frames"].toInteger(),qint64(1)); QCOMPARE(sample["rtr_frames"].toInteger(),qint64(1));
        QVERIFY(sample["last_successful_read_ms"].toInteger()>=0);
        // #2 F2: the error frame arrived with CAN_Read OK, so it is no SDK error: last_error stays unset.
        QCOMPARE(sample["last_error"].toInteger(),qint64(0)); QCOMPARE(sample["last_error_ms"].toInteger(),qint64(-1));
        QVERIFY(sample["error_fields_stable"].toBool()); QVERIFY(sample["max_drain_ms"].toInteger()>=5);
        QCOMPARE(sample["queue_observed_peak_approx"].toInt(),3);
        c.getQueue().discardPending();
        QTRY_COMPARE_WITH_TIMEOUT(c.mDiagnostics->history().last()["queue_depth_approx"].toInt(),0,2000);
        QCOMPARE(c.mDiagnostics->history().last()["queue_observed_peak_approx"].toInt(),3);
        c.stop(); QVERIFY(c.prepareForDestruction());
    }
    void diagnosticsBlockedRead() {
        QTemporaryDir dir; auto api=std::make_shared<FakeApi>();
        PCANBasicConnection c("PCAN_USBBUS1",500000,dir.path(),api,4);
        c.start();
        QSemaphore entered, resume;
        std::atomic<bool> first{true};
        auto unblock=qScopeGuard([&] {
            resume.release();
            c.prepareForDestruction();
        });
        QMetaObject::invokeMethod(&c,[&] {
            api->readHook=[&] { if (first.exchange(false)) { entered.release(); resume.acquire(); } };
            c.drain();
        },Qt::QueuedConnection);
        QVERIFY(entered.tryAcquire(1,1000));
        QTRY_VERIFY_WITH_TIMEOUT(c.mDiagnostics->history().size()>=2,2500);
        const auto snapshot=c.mDiagnostics->history().last();
        QVERIFY(snapshot["read_in_progress"].toBool());
        QVERIFY(!snapshot["read_fields_stable"].toBool());
        QVERIFY(snapshot["read_in_progress_ms"].toInteger()>0);
        QVERIFY(snapshot["trace_check_age_ms"].toInteger()>0);
        resume.release(); unblock.dismiss();
        worker(c,[&] { api->readHook={}; });
        QVERIFY(c.mHealth->maxReadMs.load()>0);
        QVERIFY(c.mHealth->readEmpty.load()>0);
        QVERIFY(c.captureControlState().health.contains(QStringLiteral("reader progress")));
        QVERIFY(!api->wrongThread.load());
        c.stop(); QVERIFY(c.prepareForDestruction());
    }
    void diagnosticsPressureErrorsAndHeartbeat() {
        QTemporaryDir dir; auto api=std::make_shared<FakeApi>(); api->data(10);
        PCANBasicConnection c("PCAN_USBBUS1",500000,dir.path(),api,4);
        c.start(); PcanHealth::guiTickCompleted();
        worker(c,[&] {
            FakeApi::Record r; r.result=PCAN_ERROR_BUSWARNING; api->records.push_back(r); c.drain();
        });
        QTRY_VERIFY_WITH_TIMEOUT(c.mDiagnostics->history().size()>=3,3500);
        const auto snapshot=c.mDiagnostics->history().last();
        QCOMPARE(snapshot["queue_depth_approx"].toInt(),3);
        QCOMPARE(snapshot["queue_capacity"].toInt(),3);
        QCOMPARE(snapshot["display_dropped"].toInteger(),qint64(7));
        QCOMPARE(snapshot["received"].toInteger(),qint64(10));
        QCOMPARE(snapshot["read_errors"].toInteger(),qint64(1));
        QCOMPARE(snapshot["last_read_error"].toInteger(),qint64(PCAN_ERROR_BUSWARNING));
        QVERIFY(snapshot["read_empty"].toInteger()>0);
        QVERIFY(!c.captureControlState().health.contains(QStringLiteral("may be stalled")));
        QVERIFY(snapshot["gui_age_ms"].toInteger()>=1000);
        PcanHealth::guiTickCompleted();
        QTRY_VERIFY_WITH_TIMEOUT(c.mDiagnostics->history().last()["gui_completed_ms"].toInteger()>
                                snapshot["gui_completed_ms"].toInteger(),2000);
        c.stop(); QVERIFY(c.prepareForDestruction());
    }
    void diagnosticsRingAndSamplingGap() {
        QTemporaryDir dir; auto state=std::make_shared<PcanHealth::State>();
        LFQueue<int> queue; queue.setSize(4);
        PcanDiagnostics d(dir.path(),{},state,[&] { return queue.approximateDepth(); },queue.capacity());
        for (int i=0;i<3605;++i) d.retain(d.sample(100000+qint64(i)*1000));
        auto history=d.history(); QCOMPARE(history.size(),3600);
        QCOMPARE(history.first()["sequence"].toInteger(),qint64(6));
        QCOMPARE(history.last()["sequence"].toInteger(),qint64(3605));
        const auto gap=d.sample(100000+3604LL*1000+3500);
        QCOMPARE(gap["interval_ms"].toInteger(),qint64(3500));
        QCOMPARE(gap["missed_periods"].toInteger(),qint64(2));
        QCOMPARE(gap["missed_total"].toInteger(),qint64(2));
        // Observer never consumes, including across wraparound/discard.
        for(int i=0;i<3;++i) { *queue.get()=i; queue.queue(); }
        QCOMPARE(queue.approximateDepth(),3); QCOMPARE(*queue.peek(),0);
        queue.dequeue(); *queue.get()=3; queue.queue();
        QCOMPARE(queue.approximateDepth(),3); QCOMPARE(*queue.peek(),1);
        queue.discardPending(); QCOMPARE(queue.approximateDepth(),0);
    }
    void traceFinalization_data() {
        QTest::addColumn<QString>("fault");
        for (const auto* name : {"no-data","normal","missing","empty","mismatch","collision"})
            QTest::newRow(name) << QString(name);
    }
    void traceFinalization() {
        QFETCH(QString,fault);
        QTemporaryDir dir; auto api=std::make_shared<FakeApi>();
        api->traceOutputEnabled=false; // This test injects each Trace file condition explicitly.
        if (fault!="no-data") api->data(1);
        PCANBasicConnection c("PCAN_USBBUS1",500000,dir.path(),api);
        c.start();
        if (fault!="no-data") QTRY_VERIFY_WITH_TIMEOUT(c.mHealth->received.load()>=1,1000);
        const QString session=c.sessionDirectory();
        const QString original=QDir(session).filePath("PCAN_USBBUS1.trc");
        const QString prefix=c.mTracePrefix; // from the session's ID (issue #4 7540360218: not its folder's name)
        const QString target=QDir(session).filePath(prefix+"PCAN_USBBUS1.trc");
        auto write=[&](const QString& path,const QByteArray& data) {
            QFile f(path); return f.open(QIODevice::WriteOnly|QIODevice::Truncate) && f.write(data)==data.size();
        };
        if (fault=="normal") QVERIFY(write(original,"fake trace bytes"));
        if (fault=="empty") QVERIFY(write(original,{}));
        if (fault=="mismatch") QVERIFY(write(QDir(session).filePath("unexpected.trc"),"fake trace bytes"));
        if (fault=="collision") { QVERIFY(write(original,"fake trace bytes")); QVERIFY(write(target,"existing target")); }
        const bool first=c.stopCapture();
        if (fault=="no-data") {
            QVERIFY(first); QVERIFY(!c.hasCaptureFailure());
        } else if (fault=="normal") {
            QVERIFY(first); QVERIFY(QFileInfo::exists(QDir(renamed(session)).filePath(prefix+"PCAN_USBBUS1.trc")));
        } else {
            QVERIFY(!first); QVERIFY(c.captureControlState().stopPending);
            QVERIFY(c.hasCaptureFailure());
            QVERIFY(c.mTraceNamingPending.load());
            QString failure;
            { QMutexLocker lock(&c.mHealth->textMutex); failure=c.mHealth->lastFailure; }
            const QString expectedFailure=fault=="missing" ? "Trace file missing after" :
                fault=="empty" ? "Empty Trace volume after" :
                fault=="mismatch" ? "Trace filename mismatch" : "Trace file naming failed";
            QVERIFY2(failure.contains(expectedFailure),qPrintable(failure));
            if (fault=="missing") QVERIFY(write(original,"fake trace bytes"));
            if (fault=="empty") QVERIFY(write(original,"fake trace bytes"));
            if (fault=="mismatch") { QVERIFY(QFile::remove(QDir(session).filePath("unexpected.trc"))); QVERIFY(write(original,"fake trace bytes")); }
            if (fault=="collision") QVERIFY(QFile::remove(target));
            QVERIFY(c.stopCapture()); // explicit retry after correcting the file condition
            QVERIFY(!c.captureControlState().stopPending);
        }
        QVERIFY(c.prepareForDestruction());
        const auto o=sessionJson(renamed(session));
        QCOMPARE(o["trace_filename_prefix"].toString(),prefix); QCOMPARE(prefix,o["session_id"].toString().section('-',0,0)+"_Cruise_");
        QVERIFY(!api->wrongThread.load());
    }
    void diagnosticsDiskFailure_data() {
        QTest::addColumn<bool>("shortWrite");
        QTest::newRow("open-failure")<<false;
        QTest::newRow("short-write")<<true;
    }
    void diagnosticsDiskFailure() {
        QFETCH(bool,shortWrite);
        QTemporaryDir dir; auto api=std::make_shared<FakeApi>(); api->data(10);
        PCANBasicConnection c("PCAN_USBBUS1",500000,dir.path(),api,4);
        c.mDiagnosticSink=[&](const QString& path)->std::unique_ptr<QIODevice> {
            if (!shortWrite) return {};
            return std::make_unique<DiagnosticSink>(path,true);
        };
        QSignalSpy feedback(&c,&CANConnection::error);
        c.start();
        QTRY_VERIFY_WITH_TIMEOUT(c.mHealth->incomplete.load(),2000);
        QTRY_VERIFY_WITH_TIMEOUT(!feedback.isEmpty(),1000);
        QCOMPARE(c.mDiagnostics->waitUntilReady(0), shortWrite ? PcanDiagnostics::Startup::Ready : PcanDiagnostics::Startup::Failed);
        QCOMPARE(c.getStatus(),CANCon::CONNECTED);
        const auto before=api->reads.load();
        QTRY_VERIFY_WITH_TIMEOUT(api->reads.load()>before,1500);
        QVERIFY(c.mHealth->writeErrors.load()>0);
        QTRY_VERIFY_WITH_TIMEOUT(!c.mDiagnostics->history().isEmpty(),1000);
        QVERIFY(c.mDiagnostics->history().last()["diagnostic_incomplete"].toBool());
        const auto session=c.sessionDirectory();
        c.stop(); QVERIFY(c.prepareForDestruction());
        QFile metadata(QDir(renamed(session)).filePath("session.json")); QVERIFY(metadata.open(QIODevice::ReadOnly));
        const auto final=QJsonDocument::fromJson(metadata.readAll()).object();
        QVERIFY(final["diagnostic_incomplete"].toBool());
        QVERIFY(final["closed_normally"].toBool());
        QVERIFY(!api->wrongThread.load());
    }
    void diagnosticsSlowDiskAndSafeExit() {
        QTemporaryDir dir; auto api=std::make_shared<FakeApi>();
        PCANBasicConnection c("PCAN_USBBUS1",500000,dir.path(),api,4);
        QSemaphore entered, resume;
        c.mDiagnosticSink=[&](const QString& path)->std::unique_ptr<QIODevice> {
            return std::make_unique<DiagnosticSink>(path,false,&entered,&resume);
        };
        auto unblock=qScopeGuard([&] {
            resume.release();
            c.prepareForDestruction();
        });
        c.start(); QVERIFY(entered.tryAcquire(1,1000));
        const auto before=api->reads.load();
        QTRY_VERIFY_WITH_TIMEOUT(api->reads.load()>before,1000);
        QTest::qSleep(2100); // Two due samples are blocked behind the first health write.
        c.stop();
        QVERIFY(!c.prepareForDestruction()); // bounded join, object/queue remain alive
        QVERIFY(c.mDiagnostics->isRunning());
        QCOMPARE(api->uninitializes.load(),1);
        resume.release(); unblock.dismiss();
        QVERIFY(c.prepareForDestruction());
        QVERIFY(!c.mDiagnostics->isRunning());
        QCOMPARE(c.thread(),QThread::currentThread());
        QFile metadata(QDir(c.sessionDirectory()).filePath("session.json")); QVERIFY(metadata.open(QIODevice::ReadOnly));
        const auto final=QJsonDocument::fromJson(metadata.readAll()).object();
        QVERIFY(final["diagnostic_incomplete"].toBool());
        QVERIFY(final["tail_missed_periods"].toInteger()>=2);
        QVERIFY(final["missed_total"].toInteger()>=2);
    }
    void asyncStopSlowDiagnostics() {
        QTemporaryDir dir; auto api=std::make_shared<FakeApi>();
        PCANBasicConnection c("PCAN_USBBUS1",500000,dir.path(),api,2);
        QSemaphore entered,resume;
        c.mDiagnosticSink=[&](const QString& path)->std::unique_ptr<QIODevice> {
            return std::make_unique<DiagnosticSink>(path,false,&entered,&resume);
        };
        auto cleanup=qScopeGuard([&] { resume.release();
            QTRY_VERIFY_WITH_TIMEOUT(!c.captureControlState().stopInFlight,4000); c.prepareForDestruction(); });
        c.start(); QVERIFY(entered.tryAcquire(1,1000));
        worker(c,[&] {
            // Every former runtime journal path must advance while diagnostics blocks.
            c.mEvents.close();
            api->data(4); c.drain(); c.piSuspend(true); c.piSuspend(false);
            CANBus bus; QVERIFY(c.piGetBusSettings(0,bus)); bus.setListenOnly(false); c.piSetBusSettings(0,bus);
            FakeApi::Record loss; loss.result=PCAN_ERROR_OVERRUN|PCAN_ERROR_QOVERRUN;
            api->records.push_back(loss); api->data(2); c.drain();
            QCOMPARE(c.mHealth->readOK.load(),quint64(6)); // no journal-state batch break after a continuable error
        });
        QVERIFY(c.mHealth->readOK>=6); QCOMPARE(c.mHealth->overruns.load(),quint64(1));
        QCOMPARE(c.mHealth->queueOverruns.load(),quint64(1));
        QVERIFY(c.hasCaptureFailure()); QCOMPARE(c.getStatus(),CANCon::CONNECTED);
        QElapsedTimer elapsed; elapsed.start(); QVERIFY(c.requestCaptureStop()); QVERIFY(elapsed.elapsed()<250);
        QVERIFY(!c.requestCaptureStop()); QVERIFY(!c.startCapture("blocked")); QVERIFY(!c.prepareForDestruction());
        QTRY_VERIFY_WITH_TIMEOUT(c.captureControlState().deviceReleased,1000);
        QCOMPARE(api->uninitializes.load(),1); QVERIFY(c.captureControlState().stopInFlight);
        QVERIFY(!c.captureControlState().diagnosticsComplete);
        QTRY_VERIFY_WITH_TIMEOUT(!c.captureControlState().stopInFlight,3500);
        QVERIFY(c.captureControlState().stopPending); QVERIFY(!c.startCapture("blocked"));
        QElapsedTimer ownerGate; ownerGate.start();
        QVERIFY(!c.prepareForDestruction()); QVERIFY(ownerGate.elapsed()<250);
        QVERIFY(!c.mRetired); // incomplete Stop cannot retire the original owner
        resume.release(); QTRY_VERIFY_WITH_TIMEOUT(c.mDiagnostics->isFinished(),1500);
        QVERIFY(c.requestCaptureStop()); QTRY_VERIFY_WITH_TIMEOUT(!c.captureControlState().stopInFlight,1500);
        QVERIFY(!c.captureControlState().stopPending); QVERIFY(c.captureControlState().diagnosticsComplete);
        QCOMPARE(c.captureControlState().stopCompleted,c.captureControlState().stopRequest);
        QCOMPARE(api->uninitializes.load(),1); QVERIFY(!api->wrongThread.load());
    }
    void asyncStopBlocksOwnershipActions() {
        QTemporaryDir dir; guiCaptureRoot=dir.path(); guiApis.clear();
        guiApiFactory=[] { return std::make_shared<FakeApi>(); };
        ConnectionWindow window; window.rxBroadcastGVRET->close(); window.rxBroadcastKayak->close();
        auto* c=static_cast<PCANBasicConnection*>(window.create(CANCon::PCAN_BASIC,"PCAN_USBBUS1",{},0,500000,false,0,true,true));
        QVERIFY(c); window.connModel->add(c); window.ui->tableConnections->selectRow(0);
        const auto api=guiApis.first(); QSemaphore entered,resume;
        auto cleanup=qScopeGuard([&] { resume.release();
            QTRY_VERIFY_WITH_TIMEOUT(!c->captureControlState().stopInFlight,3000);
            removeConnection(window); guiApiFactory={}; guiApis.clear(); guiCaptureRoot.clear(); });
        worker(*c,[&] { api->uninitializeHook=[&] { entered.release(); resume.acquire(); }; });
        QVERIFY(c->requestCaptureStop()); QVERIFY(entered.tryAcquire(1,1000));
        QPointer<PCANBasicConnection> owner=c;
        QElapsedTimer latency; latency.start(); removeConnection(window); resetConnection(window);
        QVERIFY(latency.elapsed()<250); QVERIFY(!owner.isNull()); QCOMPARE(guiApis.size(),1);
        QCOMPARE(window.connModel->getAtIdx(0),static_cast<CANConnection*>(c));
        QVERIFY(c->captureControlState().operation.contains("CAN_Uninitialize"));
        QVERIFY(!c->prepareForDestruction());
        c->start(); c->stop(); // inherited entry points cannot queue blocking work either
        CANBus ignored; latency.restart(); QVERIFY(c->getBusSettings(0,ignored));
        QVERIFY(latency.elapsed()<250); QVERIFY(ignored.isListenOnly()); QCOMPARE(ignored.getSpeed(),500000);
        QCOMPARE(api->initializes.load(),1);
        resume.release(); QTRY_VERIFY_WITH_TIMEOUT(!c->captureControlState().stopInFlight,3000);
        worker(*c,[&] { api->uninitializeHook={}; });
        QCOMPARE(api->uninitializes.load(),1); QVERIFY(!api->wrongThread.load());
    }
    void fatalReleaseBeforeDiagnostics() {
        QTemporaryDir dir; auto api=std::make_shared<FakeApi>();
        PCANBasicConnection c("PCAN_USBBUS1",500000,dir.path(),api);
        QSemaphore entered,resume;
        c.mDiagnosticSink=[&](const QString& path)->std::unique_ptr<QIODevice> {
            return std::make_unique<DiagnosticSink>(path,false,&entered,&resume);
        };
        auto cleanup=qScopeGuard([&] { resume.release(); c.prepareForDestruction(); });
        c.start(); QVERIFY(entered.tryAcquire(1,1000));
        worker(c,[&] { c.mEvents.close(); FakeApi::Record r; r.result=PCAN_ERROR_ILLHW; api->records.push_back(r); c.drain(); });
        QCOMPARE(api->uninitializes.load(),1); QVERIFY(c.hasCaptureFailure());
        QCOMPARE(c.getStatus(),CANCon::NOT_CONNECTED); QVERIFY(c.mDiagnostics->isRunning());
        resume.release(); QVERIFY(c.prepareForDestruction());
    }
    void diagnosticsStartupTimeoutAndStartGate() {
        QTemporaryDir dir; auto api=std::make_shared<FakeApi>();
        QSemaphore entered, resume;
        std::atomic<bool> first{true};
        PCANBasicConnection c("PCAN_USBBUS1",500000,dir.path(),api,4);
        c.mDiagnosticSink=[&](const QString& path)->std::unique_ptr<QIODevice> {
            if (first.exchange(false)) { entered.release(); resume.acquire(); }
            return std::make_unique<QFile>(path);
        };
        auto unblock=qScopeGuard([&] { resume.release(); c.prepareForDestruction(); });
        c.start(); QVERIFY(entered.tryAcquire(1,1000));
        QVERIFY(c.mHealth->startupTimedOut.load()); QVERIFY(c.mHealth->incomplete.load());
        QCOMPARE(c.getStatus(),CANCon::CONNECTED);
        const auto reads=api->reads.load();
        QTRY_VERIFY_WITH_TIMEOUT(api->reads.load()>reads,1000);
        const auto original=c.sessionDirectory();
        c.stop(); c.start(); // Stalled old diagnostic setup prevents replacement, never mixes directories.
        QCOMPARE(c.sessionDirectory(),original); QCOMPARE(api->initializes.load(),1);
        resume.release();
        QVERIFY(c.mDiagnostics->wait(2000));
        c.start(); QVERIFY(c.sessionDirectory()!=original); QCOMPARE(api->initializes.load(),2);
        c.stop(); QVERIFY(c.prepareForDestruction()); unblock.dismiss();
        QFile metadata(QDir(renamed(original)).filePath("session.json")); QVERIFY(metadata.open(QIODevice::ReadOnly));
        const auto final=QJsonDocument::fromJson(metadata.readAll()).object();
        QVERIFY(final["startup_timed_out"].toBool()); QVERIFY(final["diagnostic_incomplete"].toBool());
    }
    void diagnosticsMetadataFailure() {
        QTemporaryDir dir; QVERIFY(QDir(dir.path()).mkdir("session.json"));
        auto state=std::make_shared<PcanHealth::State>();
        PcanDiagnostics d(dir.path(),{},state,[] { return 0; },3);
        QSignalSpy errors(&d,&PcanDiagnostics::diagnosticError);
        d.start(); QCOMPARE(d.waitUntilReady(1000),PcanDiagnostics::Startup::Failed);
        QTRY_VERIFY_WITH_TIMEOUT(!errors.isEmpty(),1000);
        QTRY_VERIFY_WITH_TIMEOUT(!d.history().isEmpty(),1500);
        QVERIFY(state->incomplete.load()); QVERIFY(state->writeErrors.load()>0);
        QVERIFY(d.history().last()["diagnostic_incomplete"].toBool());
        d.requestStop(); QVERIFY(d.wait(2000));
        QVERIFY(QFile::exists(QDir(dir.path()).filePath("health.jsonl")));
    }
    void diagnosticsSlowWriteGap() {
        QTemporaryDir dir; auto state=std::make_shared<PcanHealth::State>();
        QSemaphore entered, resume;
        PcanDiagnostics d(dir.path(),{},state,[] { return 0; },3,
            [&](const QString& path)->std::unique_ptr<QIODevice> {
                return std::make_unique<DiagnosticSink>(path,false,&entered,&resume);
            });
        auto unblock=qScopeGuard([&] { resume.release(); d.requestStop(); d.wait(); });
        d.start(); QCOMPARE(d.waitUntilReady(1000),PcanDiagnostics::Startup::Ready); QVERIFY(entered.tryAcquire(1,1000));
        QCOMPARE(d.history().size(),1); // Sample retained before the stalled disk write.
        QTest::qSleep(2200); resume.release();
        QTRY_VERIFY_WITH_TIMEOUT(d.history().size()>=2,1500);
        const auto snapshot=d.history().last();
        QVERIFY(snapshot["interval_ms"].toInteger()>=2200);
        QVERIFY(snapshot["missed_periods"].toInteger()>=1);
        QVERIFY(snapshot["previous_write_ms"].toInteger()>=2200);
        QVERIFY(snapshot["diagnostic_incomplete"].toBool());
        d.requestStop(); QVERIFY(d.wait(2000)); unblock.dismiss();
    }
    void diagnosticsSessionIsolation() {
        QTemporaryDir dir; auto api=std::make_shared<FakeApi>();
        PCANBasicConnection c("PCAN_USBBUS1",500000,dir.path(),api,4);
        c.start(); const auto old=c.sessionDirectory();
        QVERIFY(QFile::exists(QDir(old).filePath("session.json")));
        QVERIFY(QFile::exists(QDir(old).filePath("health.jsonl")));
        QCOMPARE(c.mDiagnostics->priority(),QThread::NormalPriority); // a busy PC must not starve it: Stop waits 2 s
        QTRY_VERIFY_WITH_TIMEOUT(c.mDiagnostics->history().size()>=2,2000);
        QString sessionIdentity;
        { QFile initial(QDir(old).filePath("session.json")); QVERIFY(initial.open(QIODevice::ReadOnly));
          const auto initialMetadata=QJsonDocument::fromJson(initial.readAll()).object();
          QVERIFY(!initialMetadata["closed_normally"].toBool());
          sessionIdentity=initialMetadata["session_id"].toString();
          // Issue #4 7540360218: the folder has its own name; session.json keeps the session's ID (UUID).
          QCOMPARE(initialMetadata["session_folder_at_start"].toString(),QFileInfo(old).fileName());
          QVERIFY(!QUuid(sessionIdentity.right(36)).isNull()); }
        c.stop(); c.start(); const auto next=c.sessionDirectory();
        QVERIFY(old!=next);
        QFile oldHealth(QDir(renamed(old)).filePath("health.jsonl")); QVERIFY(oldHealth.open(QIODevice::ReadOnly));
        const auto oldBytes=oldHealth.readAll();
        for (const auto& line : oldBytes.trimmed().split('\n')) {
            QJsonParseError error; const auto doc=QJsonDocument::fromJson(line,&error); QCOMPARE(error.error,QJsonParseError::NoError);
            QCOMPARE(doc.object()["session_id"].toString(),sessionIdentity);
        }
        QTRY_VERIFY_WITH_TIMEOUT(c.mDiagnostics->history().size()>=2,2000);
        oldHealth.seek(0); QCOMPARE(oldHealth.readAll(),oldBytes);
        c.stop(); QVERIFY(c.prepareForDestruction());
        QVERIFY(QFile::exists(QDir(renamed(next)).filePath("health.jsonl")));
    }
    void guiCreationAndReset_data() {
        QTest::addColumn<QString>("fault");
        for (const auto* name : {"dll","initialize","trace","none"}) QTest::newRow(name)<<QString(name);
    }
    void guiCreationAndReset() {
        QFETCH(QString,fault); QTemporaryDir dir;
        guiCaptureRoot=dir.path(); guiApis.clear();
        guiApiFactory=[&] {
            auto api=std::make_shared<FakeApi>();
            if (fault=="dll") api->loadOK=false;
            if (fault=="initialize") api->initResult=PCAN_ERROR_ILLHW;
            if (fault=="trace") api->failSet=PCAN_TRACE_STATUS;
            return api;
        };
        ConnectionWindow window;
        // This fixture does not listen for remote-device discovery or restore
        // saved adapters. No native CAN call can pass the injected factory.
        window.rxBroadcastGVRET->close(); window.rxBroadcastKayak->close();
        auto cleanup=qScopeGuard([&] {
            clearConnections(window);
            guiApiFactory={}; guiApis.clear(); guiCaptureRoot.clear();
        });
        auto* first=window.create(CANCon::PCAN_BASIC,"PCAN_USBBUS1",{},0,250000,false,0,true,true);
        QVERIFY(first); window.connModel->add(first); window.ui->tableConnections->selectRow(0);
        auto label=[&] { return window.connModel->data(window.connModel->index(0,5),Qt::DisplayRole).toString(); };
        QCOMPARE(window.connModel->data(window.connModel->index(0,3),Qt::DisplayRole).toInt(),250000);
        QTRY_VERIFY_WITH_TIMEOUT(!first->captureControlState().startInFlight,4000);
        const auto initialStart=first->captureControlState();
        QCOMPARE(initialStart.startCompleted,initialStart.startRequest);
        window.connModel->refresh();
        window.ui->tableConnections->selectRow(0); // model reset clears the current selection
        if (fault=="none") { QCOMPARE(first->getStatus(),CANCon::CONNECTED); QVERIFY(label().contains("completeness UNKNOWN")); }
        else { QCOMPARE(first->getStatus(),CANCon::NOT_CONNECTED); QVERIFY(label().startsWith("Not Connected")); QVERIFY(label().contains("FAILED/UNKNOWN")); }
        QPointer<CANConnection> old=first;
        resetConnection(window); QCoreApplication::processEvents();
        if (fault=="trace") {
            QVERIFY(!old.isNull()); QCOMPARE(guiApis.size(),1);
            QVERIFY(first->captureControlState().stopPending);
            QVERIFY(first->captureControlState().deviceReleased);
            QCOMPARE(first->captureControlState().traceClosure,CANConnection::TraceClosure::Unknown);
            return;
        }
        QVERIFY(old.isNull()); QCOMPARE(guiApis.size(),2); QCOMPARE(window.connModel->rowCount(),1);
        auto* reset=static_cast<PCANBasicConnection*>(window.connModel->getAtIdx(0));
        QCOMPARE(reset->requestedBitrate(),250000);
        QCOMPARE(window.connModel->data(window.connModel->index(0,3),Qt::DisplayRole).toInt(),250000);
        window.connModel->refresh();
        if (fault=="none") { QCOMPARE(reset->getStatus(),CANCon::CONNECTED); QVERIFY(label().contains("completeness UNKNOWN")); }
        else {
            // Reset after a failed Start creates a fresh idle connection; the
            // previous session failure must not be copied onto the replacement.
            QCOMPARE(reset->getStatus(),CANCon::NOT_CONNECTED);
            QVERIFY(label().startsWith("Not Connected"));
            QVERIFY(label().contains("completeness UNKNOWN"));
            QVERIFY(!label().contains("FAILED/UNKNOWN"));
        }
        QVERIFY(!label().contains("completeness COMPLETE"));
    }
    void guiResetPreservesIdleAndActive_data() {
        QTest::addColumn<bool>("wasActive");
        QTest::newRow("idle-reset-stays-idle") << false;
        QTest::newRow("active-reset-restores-scenario") << true;
    }
    void guiResetPreservesIdleAndActive() {
        QFETCH(bool,wasActive); QTemporaryDir dir;
        guiCaptureRoot=dir.path(); guiApis.clear();
        guiApiFactory=[] { return std::make_shared<FakeApi>(); };
        ConnectionWindow window; window.rxBroadcastGVRET->close(); window.rxBroadcastKayak->close();
        auto cleanup=qScopeGuard([&] {
            clearConnections(window);
            guiApiFactory={}; guiApis.clear(); guiCaptureRoot.clear();
        });
        auto* first=window.create(CANCon::PCAN_BASIC,"PCAN_USBBUS1",{},0,500000,false,0,true,true,false);
        QVERIFY(first); window.connModel->add(first); window.ui->tableConnections->selectRow(0);
        if (wasActive) QVERIFY(startAndWait(*static_cast<PCANBasicConnection*>(first),"急加速"));
        resetConnection(window);
        QCOMPARE(window.connModel->rowCount(),1); QCOMPARE(guiApis.size(),2);
        auto* replacement=static_cast<PCANBasicConnection*>(window.connModel->getAtIdx(0));
        QVERIFY(replacement);
        QCOMPARE(replacement->captureControlState().active,wasActive);
        QCOMPARE(replacement->getStatus(),wasActive ? CANCon::CONNECTED : CANCon::NOT_CONNECTED);
        QCOMPARE(guiApis.last()->initializes.load(),wasActive ? 1 : 0);
        if (wasActive) QCOMPARE(replacement->captureControlState().scenario,QString("急加速"));
    }
    void guiResetBlockedOnUncertainRelease() {
        QTemporaryDir dir; guiCaptureRoot=dir.path(); guiApis.clear();
        guiApiFactory=[] { return std::make_shared<FakeApi>(); };
        ConnectionWindow window; window.rxBroadcastGVRET->close(); window.rxBroadcastKayak->close();
        auto cleanup=qScopeGuard([&] {
            if (window.connModel->rowCount()) {
                auto* current=static_cast<PCANBasicConnection*>(window.connModel->getAtIdx(0));
                worker(*current,[&] { for (const auto& api : guiApis) api->uninitResult=PCAN_ERROR_OK; });
                window.ui->tableConnections->selectRow(0); removeConnection(window);
            }
            guiApiFactory={}; guiApis.clear(); guiCaptureRoot.clear();
        });
        auto* c=static_cast<PCANBasicConnection*>(window.create(CANCon::PCAN_BASIC,"PCAN_USBBUS1",{},0,250000,false,0,true,true));
        QVERIFY(c); window.connModel->add(c); window.ui->tableConnections->selectRow(0);
        worker(*c,[&] { guiApis[0]->uninitResult=PCAN_ERROR_ILLHW; });
        QPointer<PCANBasicConnection> old=c;
        resetConnection(window); QCoreApplication::processEvents();
        QVERIFY(!old.isNull()); QCOMPARE(window.connModel->getAtIdx(0),static_cast<CANConnection*>(c));
        QCOMPARE(guiApis.size(),1); QCOMPARE(guiApis[0]->initializes.load(),1); QCOMPARE(guiApis[0]->uninitializes.load(),1);
        QVERIFY(c->resourceReleaseUnknown()); QCOMPARE(c->getStatus(),CANCon::NOT_CONNECTED);
        const auto label=window.connModel->data(window.connModel->index(0,5),Qt::DisplayRole).toString();
        QVERIFY(label.contains("FAILED/UNKNOWN")); QVERIFY(label.contains("release UNKNOWN; Reset blocked"));
    }
    void guiRemoveQueuedContinuation() {
        QTemporaryDir dir; guiCaptureRoot=dir.path(); guiApis.clear();
        guiApiFactory=[] { return std::make_shared<FakeApi>(); };
        ConnectionWindow window; window.rxBroadcastGVRET->close(); window.rxBroadcastKayak->close();
        QSemaphore queued, resumeWorker, removeRequested;
        std::atomic<bool> continuationPendingDuringStop{false};
        bool childDestroyedOnOwner=false, queuedAtRemove=false, removed=false;
        auto* releaser=QThread::create([&] { removeRequested.acquire(); resumeWorker.release(); });
        auto cleanup=qScopeGuard([&] {
            removeRequested.release(); resumeWorker.release(); releaser->wait(); delete releaser;
            clearConnections(window);
            guiApiFactory={}; guiApis.clear(); guiCaptureRoot.clear();
        });
        auto* c=static_cast<PCANBasicConnection*>(window.create(CANCon::PCAN_BASIC,"PCAN_USBBUS1",{},0,500000,false,0,true,true));
        QVERIFY(c); window.connModel->add(c); window.ui->tableConnections->selectRow(0);
        QPointer<PCANBasicConnection> old=c; QPointer<QThread> oldWorker=c->thread();
        auto api=guiApis.first();
        QVERIFY(QMetaObject::invokeMethod(c,[c,api,&queued,&resumeWorker,&childDestroyedOnOwner,&continuationPendingDuringStop] {
            new AffinityProbe(c,childDestroyedOnOwner);
            c->mMonitor->stop(); // Exclude monitor drains from the pending observer.
            api->continuousData=true;
            api->readHook=[c,&continuationPendingDuringStop] {
                // Each continuation clears pending before it reads. Only the
                // GUI Stop's final drain can read while its successor is pending.
                if (c->mContinuation) continuationPendingDuringStop=true;
            };
            api->uninitializeHook=[raw=api.get()] { raw->continuousData=false; raw->readHook={}; };
            api->data(5000); c->drain();
            queued.release();
            resumeWorker.acquire();
        },Qt::QueuedConnection));
        QVERIFY(queued.tryAcquire(1,3000));
        // Continuous Fake input prevents the queued successor from exhausting
        // its tail before Remove posts its stop. The read hook proves that the
        // actual final stop drain sees a pending successor, without sleeps.
        queuedAtRemove=c->mContinuation;
        releaser->start(); removeRequested.release();
        removeConnection(window); removed=true;
        QVERIFY(queuedAtRemove); QVERIFY(removed); QVERIFY(old.isNull()); QVERIFY(oldWorker.isNull());
        QVERIFY(continuationPendingDuringStop);
        QVERIFY(childDestroyedOnOwner); QCOMPARE(window.connModel->rowCount(),0);
        QVERIFY(CANConManager::getInstance()->getConnections().isEmpty());
        const int reads=api->reads.load();
        QCoreApplication::processEvents(); QCoreApplication::sendPostedEvents(nullptr,QEvent::DeferredDelete);
        QCOMPARE(api->reads.load(),reads); QCOMPARE(api->uninitializes.load(),1); QVERIFY(!api->wrongThread);
    }
    void guiReleaseRetry_data() {
        QTest::addColumn<QString>("action");
        QTest::addColumn<bool>("replacementUnavailable");
        QTest::newRow("remove")<<QString("remove")<<false;
        QTest::newRow("reset")<<QString("reset")<<false;
        QTest::newRow("reset-factory-unavailable")<<QString("reset")<<true;
    }
    void guiReleaseRetry() {
        QFETCH(QString,action); QFETCH(bool,replacementUnavailable);
        QTemporaryDir dir; guiCaptureRoot=dir.path(); guiApis.clear();
        guiApiFactory=[] { return std::make_shared<FakeApi>(); };
        ConnectionWindow window; window.rxBroadcastGVRET->close(); window.rxBroadcastKayak->close();
        auto cleanup=qScopeGuard([&] {
            for (const auto& api : guiApis) api->uninitResult=PCAN_ERROR_OK;
            clearConnections(window);
            guiApiFactory={}; guiApis.clear(); guiCaptureRoot.clear();
        });
        auto* c=static_cast<PCANBasicConnection*>(window.create(CANCon::PCAN_BASIC,"PCAN_USBBUS1",{},0,250000,false,0,true,true));
        QVERIFY(c); window.connModel->add(c); window.ui->tableConnections->selectRow(0);
        auto api=guiApis.first(); QPointer<PCANBasicConnection> old=c; QPointer<QThread> oldWorker=c->thread();
        worker(*c,[&] { api->uninitResult=PCAN_ERROR_ILLHW; });
#ifdef Q_OS_WIN
        HANDLE retained=c->mReceiveEvent;
#endif
        auto act=[&] { if (action=="remove") removeConnection(window); else resetConnection(window); };
        for (int attempt=1; attempt<=2; ++attempt) {
            act();
            QCOMPARE(api->uninitializes.load(),attempt); QVERIFY(!old.isNull()); QVERIFY(!oldWorker.isNull());
            QCOMPARE(window.connModel->getAtIdx(0),static_cast<CANConnection*>(c));
            QCOMPARE(CANConManager::getInstance()->getConnections().size(),1); QCOMPARE(guiApis.size(),1);
            QVERIFY(c->resourceReleaseUnknown()); QCOMPARE(c->getStatus(),CANCon::NOT_CONNECTED);
            QVERIFY(window.connModel->data(window.connModel->index(0,5),Qt::DisplayRole).toString().contains("Remove/Reset retries release"));
            worker(*c,[&] {
                QVERIFY(c->mMonitor && !c->mMonitor->isActive());
#ifdef Q_OS_WIN
                QVERIFY(c->mNotifier && !c->mNotifier->isEnabled()); QCOMPARE(c->mNotifier->handle(),HANDLE(nullptr));
                DWORD flags=0; QVERIFY(GetHandleInformation(retained,&flags)); QCOMPARE(c->mReceiveEvent,static_cast<void*>(retained));
#endif
            });
        }
        worker(*c,[&] { api->uninitResult=PCAN_ERROR_OK; });
        if (replacementUnavailable) guiApiFactory={};
        act();
        if (replacementUnavailable) {
            QVERIFY(!old.isNull()); QVERIFY(oldWorker.isNull()); QCOMPARE(c->thread(),QThread::currentThread());
            QVERIFY(c->mRetired); QVERIFY(!c->resourceReleaseUnknown());
            c->start(); QCOMPARE(api->initializes.load(),1); // No retired capture runs in the GUI.
            guiApiFactory=[] { return std::make_shared<FakeApi>(); };
            act();
        }
        QVERIFY(old.isNull()); QVERIFY(oldWorker.isNull()); QCOMPARE(api->uninitializes.load(),3); QVERIFY(!api->wrongThread);
        if (action=="remove") { QCOMPARE(window.connModel->rowCount(),0); QCOMPARE(guiApis.size(),1); }
        else {
            QCOMPARE(window.connModel->rowCount(),1); QCOMPARE(guiApis.size(),2);
            auto* replacement=static_cast<PCANBasicConnection*>(window.connModel->getAtIdx(0));
            QCOMPARE(replacement->requestedBitrate(),250000); QCOMPARE(replacement->getStatus(),CANCon::CONNECTED);
            QCOMPARE(guiApis.last()->initializes.load(),1); QVERIFY(!guiApis.last()->wrongThread);
        }
    }
    void windowShutdownRetainsUnknownOwner() {
        QTemporaryDir dir; guiCaptureRoot=dir.path(); guiApis.clear();
        guiApiFactory=[] { return std::make_shared<FakeApi>(); };
        ConnectionWindow* window=nullptr;
        QPointer<PCANBasicConnection> old; QPointer<QThread> oldWorker;
        std::shared_ptr<FakeApi> api;
        auto cleanup=qScopeGuard([&] {
            if (!old.isNull()) {
                worker(*old,[&] { api->uninitResult=PCAN_ERROR_OK; });
                if (old->captureControlState().stopPending) {
                    old->requestCaptureStop();
                    QTRY_VERIFY_WITH_TIMEOUT(!old->captureControlState().stopInFlight,3000);
                }
                if (old->prepareForDestruction()) {
                    CANConManager::getInstance()->remove(old); delete old.data();
                }
            }
            delete window;
            guiApiFactory={}; guiApis.clear(); guiCaptureRoot.clear();
        });
        window=new ConnectionWindow; window->rxBroadcastGVRET->close(); window->rxBroadcastKayak->close();
        auto* c=static_cast<PCANBasicConnection*>(window->create(CANCon::PCAN_BASIC,"PCAN_USBBUS1",{},0,500000,false,0,true,true));
        QVERIFY(c); window->connModel->add(c);
        api=guiApis.first(); old=c; oldWorker=c->thread();
        worker(*c,[&] { api->uninitResult=PCAN_ERROR_ILLHW; });
        QTest::ignoreMessage(QtWarningMsg,"PCAN shutdown pending/unconfirmed; retaining connection owner without GUI wait");
        delete window; window=nullptr;
        QTRY_VERIFY_WITH_TIMEOUT(!c->captureControlState().stopInFlight,3000);
        QVERIFY(!old.isNull()); QVERIFY(!oldWorker.isNull()); QVERIFY(c->resourceReleaseUnknown());
        QVERIFY(CANConManager::getInstance()->getConnections().contains(c));
        ConnectionWindow owner; owner.rxBroadcastGVRET->close(); owner.rxBroadcastKayak->close();
        worker(*c,[&] { api->uninitResult=PCAN_ERROR_OK; });
        owner.ui->tableConnections->selectRow(0); removeConnection(owner);
        QVERIFY(old.isNull()); QVERIFY(oldWorker.isNull()); QCOMPARE(api->uninitializes.load(),2); QVERIFY(!api->wrongThread);
    }
    void stopStartWithStaleContinuation() {
        QTemporaryDir dir; auto api=std::make_shared<FakeApi>();
        PCANBasicConnection c("PCAN_USBBUS1",500000,dir.path(),api,10002);
        std::atomic<bool> observed{false}, newPendingSurvived{false};
        auto finish=qScopeGuard([&] { c.prepareForDestruction(); });
        c.start(); const auto firstSession=c.sessionDirectory();
        QTimer* monitor=c.mMonitor;
        worker(c,[&] {
            api->data(5000); c.drain(); QVERIFY(c.mContinuation);
            c.stop(); QCOMPARE(api->uninitializes.load(),1); QVERIFY(!c.mContinuation);
            c.start(); QCOMPARE(c.mMonitor,monitor); QCOMPARE(c.getStatus(),CANCon::CONNECTED);
            // Queue the observer between the old and new continuations.
            QTimer::singleShot(0,&c,[&] { newPendingSurvived=c.mContinuation; observed=true; });
            api->data(5000); c.drain(); QVERIFY(c.mContinuation);
        });
        QTRY_VERIFY_WITH_TIMEOUT(observed.load(),1000); QVERIFY(newPendingSurvived);
        QVERIFY(c.sessionDirectory()!=firstSession); QCOMPARE(api->initializes.load(),2);
        c.stop(); QCOMPARE(api->uninitializes.load(),2); QVERIFY(!api->wrongThread);
        worker(c,[&] { QVERIFY(c.mMonitor && !c.mMonitor->isActive()); });
    }
    void monitorCallbackRelease_data() {
        QTest::addColumn<bool>("traceFault");
        QTest::newRow("device-status")<<false;
        QTest::newRow("trace-inactive")<<true;
    }
    void monitorCallbackRelease() {
        QFETCH(bool,traceFault); QTemporaryDir dir; auto api=std::make_shared<FakeApi>();
        PCANBasicConnection c("PCAN_USBBUS1",500000,dir.path(),api);
        std::atomic<int> timeouts{0};
        auto finish=qScopeGuard([&] { c.prepareForDestruction(); });
        c.start(); QPointer<QTimer> source=c.mMonitor;
        worker(c,[&] {
            connect(c.mMonitor,&QTimer::timeout,&c,[&] { ++timeouts; },Qt::DirectConnection);
            if (traceFault) api->values[PCAN_TRACE_STATUS]=PCAN_PARAMETER_OFF;
            else api->currentStatus=PCAN_ERROR_ILLHW;
        });
        QTRY_VERIFY_WITH_TIMEOUT(timeouts.load()>0,1200);
        QCOMPARE(c.getStatus(),CANCon::NOT_CONNECTED); QVERIFY(c.hasCaptureFailure());
        QVERIFY(!source.isNull()); QCOMPARE(api->uninitializes.load(),1); QVERIFY(!api->wrongThread);
        worker(c,[&] {
            QCOMPARE(c.mMonitor,source.data()); QVERIFY(!c.mMonitor->isActive());
#ifdef Q_OS_WIN
            QVERIFY(c.mNotifier && !c.mNotifier->isEnabled()); QCOMPARE(c.mNotifier->handle(),HANDLE(nullptr));
            QCOMPARE(c.mReceiveEvent,static_cast<void*>(nullptr));
#endif
        });
    }
    void receiveEventFatalRead() {
#ifdef Q_OS_WIN
        QTemporaryDir dir; auto api=std::make_shared<FakeApi>();
        PCANBasicConnection c("PCAN_USBBUS1",500000,dir.path(),api);
        std::atomic<int> activations{0}; std::atomic<bool> detachedBeforeUninit{false};
        auto finish=qScopeGuard([&] { worker(c,[&] { api->uninitializeHook={}; }); c.prepareForDestruction(); });
        c.start(); QPointer<QWinEventNotifier> source=c.mNotifier;
        HANDLE owned=c.mReceiveEvent;
        // Keep the event identity alive: Windows may reuse a closed handle's
        // numeric value for a Diagnostics file before this assertion runs.
        using CompareHandles = BOOL (WINAPI*)(HANDLE,HANDLE);
        const auto compare=reinterpret_cast<CompareHandles>(
            GetProcAddress(GetModuleHandleW(L"kernelbase.dll"),"CompareObjectHandles"));
        QVERIFY(compare);
        HANDLE identity=nullptr;
        QVERIFY(DuplicateHandle(GetCurrentProcess(),owned,GetCurrentProcess(),&identity,0,FALSE,DUPLICATE_SAME_ACCESS));
        auto closeIdentity=qScopeGuard([&] { CloseHandle(identity); });
        QVERIFY(compare(owned,identity)); // positive control: this is the original event
        worker(c,[&] {
            c.mMonitor->stop(); // Only the actual receive event can deliver this fault.
            connect(c.mNotifier,&QWinEventNotifier::activated,&c,[&] { ++activations; },Qt::DirectConnection);
            api->uninitializeHook=[&] {
                DWORD flags=0;
                detachedBeforeUninit=!c.mNotifier->isEnabled() && c.mNotifier->handle()==nullptr &&
                    api->receiveEvent==nullptr && GetHandleInformation(owned,&flags);
            };
            FakeApi::Record r; r.result=PCAN_ERROR_ILLHW; api->records.push_back(r);
            QVERIFY(SetEvent(api->receiveEvent));
        });
        QTRY_VERIFY_WITH_TIMEOUT(activations.load()>0,1000);
        QCOMPARE(c.getStatus(),CANCon::NOT_CONNECTED); QVERIFY(c.hasCaptureFailure());
        QVERIFY(!source.isNull()); QVERIFY(detachedBeforeUninit);
        QCOMPARE(api->uninitializes.load(),1); QVERIFY(!api->wrongThread);
        worker(c,[&] {
            QVERIFY(!c.mNotifier->isEnabled()); QCOMPARE(c.mNotifier->handle(),HANDLE(nullptr));
            QCOMPARE(c.mReceiveEvent,static_cast<void*>(nullptr));
            DWORD flags=0;
            const bool numberStillValid=GetHandleInformation(owned,&flags);
            QVERIFY(!compare(owned,identity)); // an unclosed original event must fail
            qInfo() << "original_receive_handle_number_reused" << numberStillValid;
            api->uninitializeHook={};
        });
#else
        QSKIP("NOT RUN: actual Windows ReceiveEvent/QWinEventNotifier callback requires Windows x64");
#endif
    }
    void guiSaveRestoreFailedPcanKeepsRequestedBitrate_data() {
        QTest::addColumn<QString>("fault");
        for (const auto* name : {"dll","initialize","trace"}) QTest::newRow(name)<<QString(name);
    }
    void guiSaveRestoreFailedPcanKeepsRequestedBitrate() {
        QFETCH(QString,fault); QTemporaryDir dir; QVERIFY(dir.isValid());
        auto* manager=CANConManager::getInstance(); QVERIFY(manager->getConnections().isEmpty());
        QSettings cfg; cfg.remove("connections"); cfg.setValue("D2/unrelated","preserved");
        guiCaptureRoot=dir.path(); guiApis.clear();
        guiApiFactory=[&] {
            auto api=std::make_shared<FakeApi>();
            if (fault=="dll") api->loadOK=false;
            if (fault=="initialize") api->initResult=PCAN_ERROR_ILLHW;
            if (fault=="trace") api->failSet=PCAN_TRACE_STATUS;
            return api;
        };
        guiSerialFactory=[](QString port, QString driver, int serialSpeed, int bitrate,
                            bool fd, int dataRate, bool listenOnly, bool active) {
            return new SavedBusConnection(port,driver,serialSpeed,bitrate,fd,dataRate,listenOnly,active);
        };
        ConnectionWindow window; window.rxBroadcastGVRET->close(); window.rxBroadcastKayak->close();
        auto cleanup=qScopeGuard([&] {
            clearConnections(window);
            guiApiFactory={}; guiSerialFactory={}; guiApis.clear(); guiCaptureRoot.clear();
            cfg.remove("connections"); cfg.remove("D2/unrelated");
        });
        auto* failed=static_cast<PCANBasicConnection*>(window.create(CANCon::PCAN_BASIC,"PCAN_USBBUS1",{},0,250000,false,0,true,true));
        QVERIFY(failed); window.connModel->add(failed);
        CANBus bus; QVERIFY(!failed->getBusSettings(0,bus));
        QCOMPARE(failed->getStatus(),CANCon::NOT_CONNECTED); QVERIFY(failed->hasCaptureFailure());
        window.connModel->add(new SavedBusConnection("configured","other-driver",57600,125000,true,4000000,true,false));
        window.connModel->add(new SavedBusConnection("unconfigured","pending-driver",115200,100000,true,8000000,true,false,false));
        window.saveConnections(); cfg.sync();
        QCOMPARE(cfg.value("connections/portNames").toStringList(),QStringList({"PCAN_USBBUS1","configured","unconfigured"}));
        QCOMPARE(cfg.value("connections/driverNames").toStringList(),QStringList({failed->getDriver(),"other-driver","pending-driver"}));
        QCOMPARE(cfg.value("connections/devTypes").toList(),QVariantList({int(CANCon::PCAN_BASIC),int(CANCon::SERIALBUS),int(CANCon::SERIALBUS)}));
        QCOMPARE(cfg.value("connections/serialSpeeds").toList(),QVariantList({0,57600,115200}));
        QCOMPARE(cfg.value("connections/busSpeeds").toList(),QVariantList({250000,125000,0}));
        QCOMPARE(cfg.value("connections/CanFds").toList(),QVariantList({0,1,0}));
        QCOMPARE(cfg.value("connections/DataRates").toList(),QVariantList({0,4000000,0}));
        QCOMPARE(cfg.value("connections/listenOnlys").toList(),QVariantList({0,1,0}));
        QCOMPARE(cfg.value("connections/actives").toList(),QVariantList({1,0,1}));
        clearConnections(window);
        guiApiFactory=[] { return std::make_shared<FakeApi>(); };
        window.loadConnections();
        QCOMPARE(window.connModel->rowCount(),3); QCOMPARE(manager->getConnections().size(),3);
        auto* restored=static_cast<PCANBasicConnection*>(window.connModel->getAtIdx(0));
        QVERIFY(restored); QCOMPARE(restored->requestedBitrate(),250000);
        QCOMPARE(restored->getStatus(),CANCon::NOT_CONNECTED);
        QCOMPARE(guiApis.last()->initializes.load(),0); // restored settings do not start Trace
        QVERIFY(startAndWait(*restored,QStringLiteral("巡航")));
        QCOMPARE(restored->getStatus(),CANCon::CONNECTED); QVERIFY(!restored->hasCaptureFailure());
        QCOMPARE(guiApis.size(),2); QCOMPARE(guiApis.last()->initializedBitrate.load(),TPCANBaudrate(PCAN_BAUD_250K));
        QVERIFY(restored->getBusSettings(0,bus)); QCOMPARE(bus.getSpeed(),250000);
        QVERIFY(bus.isListenOnly()); QVERIFY(!bus.isCanFD()); QVERIFY(bus.isActive());
        auto* other=window.connModel->getAtIdx(1); QVERIFY(other); QVERIFY(other->getBusSettings(0,bus));
        QCOMPARE(other->getDriver(),QString("other-driver")); QCOMPARE(other->getSerialSpeed(),57600);
        QCOMPARE(bus.getSpeed(),125000); QCOMPARE(bus.getDataRate(),4000000);
        QVERIFY(bus.isCanFD()); QVERIFY(bus.isListenOnly()); QVERIFY(!bus.isActive());
        auto* pending=window.connModel->getAtIdx(2); QVERIFY(pending); QVERIFY(pending->getBusSettings(0,bus));
        QCOMPARE(bus.getSpeed(),500000); QVERIFY(!bus.isCanFD()); QVERIFY(!bus.isListenOnly()); QVERIFY(bus.isActive());
        QCOMPARE(cfg.value("D2/unrelated").toString(),QString("preserved"));
    }
    void guiLoadSkipsUnavailableBackend_data() {
        QTest::addColumn<bool>("backendAvailable");
        QTest::newRow("backend-unavailable")<<false;
        QTest::newRow("unsupported-pcan-fd")<<true;
    }
    void guiLoadSkipsUnavailableBackend() {
        QFETCH(bool,backendAvailable);
        auto* manager=CANConManager::getInstance(); QVERIFY(manager->getConnections().isEmpty());
        QSettings cfg; cfg.remove("connections");
        cfg.setValue("connections/portNames",QStringList({"PCAN_USBBUS1","valid-adapter","PCAN_USBBUS1"}));
        cfg.setValue("connections/driverNames",QStringList({"pcan","valid-driver","pcan"}));
        cfg.setValue("connections/devTypes",QVariantList({int(CANCon::PCAN_BASIC),int(CANCon::SERIALBUS),int(CANCon::PCAN_BASIC)}));
        cfg.setValue("connections/serialSpeeds",QVariantList({0,57600,0}));
        cfg.setValue("connections/busSpeeds",QVariantList({250000,125000,500000}));
        const int pcanFd=backendAvailable ? 1 : 0;
        cfg.setValue("connections/CanFds",QVariantList({pcanFd,1,pcanFd}));
        cfg.setValue("connections/DataRates",QVariantList({0,4000000,0}));
        cfg.setValue("connections/listenOnlys",QVariantList({1,1,1}));
        cfg.setValue("connections/actives",QVariantList({1,0,1}));
        cfg.setValue("connections/futureSetting","preserve unknown connection setting");
        const auto original=savedConnectionSettings(); QCOMPARE(original.size(),10);
        const auto restorePreference=cfg.value("Main/SaveRestoreConnections");
        cfg.setValue("Main/SaveRestoreConnections",true);
        guiApis.clear(); guiApiFactory={};
        if (backendAvailable) guiApiFactory=[] { return std::make_shared<FakeApi>(); };
        guiSerialFactory=[](QString port, QString driver, int serialSpeed, int bitrate,
                            bool fd, int dataRate, bool listenOnly, bool active) {
            return new SavedBusConnection(port,driver,serialSpeed,bitrate,fd,dataRate,listenOnly,active);
        };
        auto cleanup=qScopeGuard([&] {
            guiApiFactory={}; guiSerialFactory={}; guiApis.clear(); cfg.remove("connections");
            cfg.setValue("Main/SaveRestoreConnections",restorePreference);
        });
        const QRegularExpression warning("Cannot restore saved connection: backend unavailable or configuration unsupported; type=.*port=.*");
        QTest::ignoreMessage(QtWarningMsg,warning); QTest::ignoreMessage(QtWarningMsg,warning);
        {
            // Exercise automatic restore, including both unavailable entries and
            // the valid entry between them, before any test-triggered edits.
            ConnectionWindow window; window.rxBroadcastGVRET->close(); window.rxBroadcastKayak->close();
            QCOMPARE(window.connModel->rowCount(),1); QCOMPARE(manager->getConnections().size(),1);
            auto* restored=window.connModel->getAtIdx(0); QVERIFY(restored);
            QCOMPARE(restored->getType(),CANCon::SERIALBUS); QCOMPARE(restored->getPort(),QString("valid-adapter"));
            QCOMPARE(restored->getDriver(),QString("valid-driver")); QCOMPARE(restored->getSerialSpeed(),57600);
            CANBus bus; QVERIFY(restored->getBusSettings(0,bus)); QCOMPARE(bus.getSpeed(),125000);
            QCOMPARE(bus.getDataRate(),4000000); QVERIFY(bus.isCanFD()); QVERIFY(bus.isListenOnly()); QVERIFY(!bus.isActive());
            QVERIFY(guiApis.isEmpty());
            QVERIFY(QMetaObject::invokeMethod(manager,"refreshCanList",Qt::DirectConnection));
            auto* notice=window.findChild<QMessageBox*>("connectionRestoreWarning"); QVERIFY(notice);
            QCOMPARE(window.findChildren<QMessageBox*>("connectionRestoreWarning").size(),1);
            QTRY_VERIFY(notice->isVisible()); QCOMPARE(notice->icon(),QMessageBox::Warning);
            QVERIFY(notice->text().contains("preserved"));
            QVERIFY(notice->text().contains("not be saved automatically"));
            QCOMPARE(window.ui->label_4->text(),notice->text()); QVERIFY(window.ui->label_4->wordWrap());
            notice->accept(); QCoreApplication::processEvents();
            window.show(); QVERIFY(window.ui->label_4->isVisible());
            window.close(); window.show(); QVERIFY(window.ui->label_4->isVisible());
            window.ui->tableConnections->selectRow(0); removeConnection(window);
            window.connModel->add(new SavedBusConnection("this-session-only","new-driver",9600,500000,false,0,false,true));
            window.saveConnections();
            QCOMPARE(savedConnectionSettings(),original);
        }
        // Real destruction calls the production automatic save path. Do not
        // remove QSettings or connections in cleanup before checking this.
        QVERIFY(manager->getConnections().isEmpty());
        QCOMPARE(savedConnectionSettings(),original);
    }
    void guiMalformedSavedArraysPreserved_data() {
        QTest::addColumn<QString>("key");
        for (const auto* key : {"portNames","driverNames","devTypes","serialSpeeds","busSpeeds","CanFds","DataRates"})
            QTest::newRow(key)<<QString(key);
    }
    void guiMalformedSavedArraysPreserved() {
        QFETCH(QString,key);
        auto* manager=CANConManager::getInstance(); QVERIFY(manager->getConnections().isEmpty());
        QSettings cfg; cfg.remove("connections"); seedSavedSerialConnections(cfg);
        const auto path="connections/"+key;
        if (key=="portNames" || key=="driverNames") {
            auto values=cfg.value(path).toStringList(); values.removeLast(); cfg.setValue(path,values);
        } else {
            auto values=cfg.value(path).toList(); values.removeLast(); cfg.setValue(path,values);
        }
        const auto original=savedConnectionSettings(); QCOMPARE(original.size(),10);
        const auto restorePreference=cfg.value("Main/SaveRestoreConnections");
        cfg.setValue("Main/SaveRestoreConnections",true);
        int factoryCalls=0;
        guiSerialFactory=[&](QString port, QString driver, int serialSpeed, int bitrate,
                             bool fd, int dataRate, bool listenOnly, bool active) {
            ++factoryCalls;
            return new SavedBusConnection(port,driver,serialSpeed,bitrate,fd,dataRate,listenOnly,active);
        };
        auto cleanup=qScopeGuard([&] {
            guiSerialFactory={}; cfg.remove("connections");
            cfg.setValue("Main/SaveRestoreConnections",restorePreference);
        });
        {
            ConnectionWindow window; window.rxBroadcastGVRET->close(); window.rxBroadcastKayak->close();
            QCOMPARE(window.connModel->rowCount(),0); QCOMPARE(factoryCalls,0);
            auto* notice=window.findChild<QMessageBox*>("connectionRestoreWarning"); QVERIFY(notice);
            QTRY_VERIFY(notice->isVisible()); QCOMPARE(notice->icon(),QMessageBox::Warning);
            QVERIFY(notice->text().contains("preserved"));
            QVERIFY(notice->text().contains("not be saved automatically"));
            QCOMPARE(window.ui->label_4->text(),notice->text()); QVERIFY(window.ui->label_4->wordWrap());
            notice->accept(); QCoreApplication::processEvents();
            window.connModel->add(new SavedBusConnection("this-session-only","new-driver",9600,500000,false,0,false,true));
            window.saveConnections(); QCOMPARE(savedConnectionSettings(),original);
        }
        QVERIFY(manager->getConnections().isEmpty());
        QCOMPARE(savedConnectionSettings(),original);
    }
    void guiNormalRestoreStillSaves_data() {
        QTest::addColumn<QString>("format");
        for (const auto* format : {"complete","optional-missing","optional-short","empty"})
            QTest::newRow(format)<<QString(format);
    }
    void guiNormalRestoreStillSaves() {
        QFETCH(QString,format);
        auto* manager=CANConManager::getInstance(); QVERIFY(manager->getConnections().isEmpty());
        QSettings cfg; cfg.remove("connections");
        if (format!="empty") seedSavedSerialConnections(cfg);
        if (format=="optional-missing") {
            cfg.remove("connections/listenOnlys"); cfg.remove("connections/actives");
        } else if (format=="optional-short") {
            cfg.setValue("connections/listenOnlys",QVariantList{QVariant(1)});
            cfg.setValue("connections/actives",QVariantList{QVariant(0)});
        }
        const auto restorePreference=cfg.value("Main/SaveRestoreConnections");
        cfg.setValue("Main/SaveRestoreConnections",true);
        guiSerialFactory=[](QString port, QString driver, int serialSpeed, int bitrate,
                            bool fd, int dataRate, bool listenOnly, bool active) {
            return new SavedBusConnection(port,driver,serialSpeed,bitrate,fd,dataRate,listenOnly,active);
        };
        auto cleanup=qScopeGuard([&] {
            guiSerialFactory={}; cfg.remove("connections");
            cfg.setValue("Main/SaveRestoreConnections",restorePreference);
        });
        {
            ConnectionWindow window; window.rxBroadcastGVRET->close(); window.rxBroadcastKayak->close();
            QCOMPARE(window.connModel->rowCount(),format=="empty" ? 0 : 2);
            QVERIFY(!window.findChild<QMessageBox*>("connectionRestoreWarning"));
            if (format!="empty") {
                CANBus bus;
                QVERIFY(window.connModel->getAtIdx(0)->getBusSettings(0,bus));
                QCOMPARE(bus.isListenOnly(),format!="optional-missing");
                QCOMPARE(bus.isActive(),format=="optional-missing");
                QVERIFY(window.connModel->getAtIdx(1)->getBusSettings(0,bus));
                QVERIFY(!bus.isListenOnly()); QVERIFY(bus.isActive());
                clearConnections(window);
            }
            window.connModel->add(new SavedBusConnection("edited-connection","edited-driver",9600,500000,false,0,true,false));
        }
        // A complete/compatible/empty restore must retain the ordinary
        // destructor-save contract, including connection-list edits.
        QVERIFY(manager->getConnections().isEmpty()); cfg.sync();
        QCOMPARE(cfg.value("connections/portNames").toStringList(),QStringList({"edited-connection"}));
        QCOMPARE(cfg.value("connections/driverNames").toStringList(),QStringList({"edited-driver"}));
        QCOMPARE(cfg.value("connections/devTypes").toList(),QVariantList{QVariant(int(CANCon::SERIALBUS))});
        QCOMPARE(cfg.value("connections/serialSpeeds").toList(),QVariantList{QVariant(9600)});
        QCOMPARE(cfg.value("connections/busSpeeds").toList(),QVariantList{QVariant(500000)});
        QCOMPARE(cfg.value("connections/CanFds").toList(),QVariantList{QVariant(0)});
        // A zero request retains CANBus's existing 2 Mbps data-rate default.
        QCOMPARE(cfg.value("connections/DataRates").toList(),QVariantList{QVariant(2000000)});
        QCOMPARE(cfg.value("connections/listenOnlys").toList(),QVariantList{QVariant(1)});
        QCOMPARE(cfg.value("connections/actives").toList(),QVariantList{QVariant(0)});
    }
    void startFailures_data() {
        QTest::addColumn<QString>("fault");
        for (auto name : {"dll","occupied","listen_set","listen_get","listen_mismatch","post_listen","initialize","initialize_caution",
                          "receive_set","receive_get","receive_mismatch","rtr_set","rtr_get","rtr_mismatch",
                          "error_get","error_mismatch","status_get","status_mismatch","error_frames","status_frames","trace_location","trace_location_get","trace_location_mismatch","trace_location_unterminated","trace_location_full","trace_size","trace_configure","trace_enable","trace_verify"})
            QTest::newRow(name)<<QString(name);
    }
    void startFailures() {
        QFETCH(QString,fault); QTemporaryDir dir; QVERIFY(dir.isValid());
        auto api=std::make_shared<FakeApi>();
        if(fault=="dll") api->loadOK=false;
        if(fault=="occupied") api->values[PCAN_CHANNEL_CONDITION]=PCAN_CHANNEL_OCCUPIED;
        if(fault=="listen_set") api->failSet=PCAN_LISTEN_ONLY;
        if(fault=="listen_get") api->failGet=PCAN_LISTEN_ONLY;
        if(fault=="listen_mismatch") api->mismatch=PCAN_LISTEN_ONLY;
        if(fault=="post_listen") api->postListenMismatch=true;
        if(fault=="initialize") api->initResult=PCAN_ERROR_ILLHW;
        if(fault=="initialize_caution") api->initResult=PCAN_ERROR_CAUTION;
        if(fault=="error_frames") api->failSet=PCAN_ALLOW_ERROR_FRAMES;
        if(fault=="status_frames") api->failSet=PCAN_ALLOW_STATUS_FRAMES;
        if(fault=="trace_location") api->failSet=PCAN_TRACE_LOCATION;
        if(fault=="trace_location_get") api->failGet=PCAN_TRACE_LOCATION;
        if(fault=="trace_location_mismatch") api->mismatch=PCAN_TRACE_LOCATION;
        if(fault=="trace_location_unterminated") api->locationTerminator=FakeApi::LocationUnterminated;
        if(fault=="trace_location_full") api->locationTerminator=FakeApi::LocationFillsBuffer;
        if(fault=="trace_size") api->failSet=PCAN_TRACE_SIZE;
        if(fault=="trace_configure") api->failSet=PCAN_TRACE_CONFIGURE;
        if(fault=="trace_enable") api->failSet=PCAN_TRACE_STATUS;
        if(fault=="trace_verify") api->mismatch=PCAN_TRACE_STATUS;
        for (const auto entry : {qMakePair(QString("receive"),PCAN_RECEIVE_STATUS),
                                qMakePair(QString("rtr"),PCAN_ALLOW_RTR_FRAMES),
                                qMakePair(QString("error"),PCAN_ALLOW_ERROR_FRAMES),
                                qMakePair(QString("status"),PCAN_ALLOW_STATUS_FRAMES)}) {
            if (fault==entry.first+"_set") api->failSet=entry.second;
            if (fault==entry.first+"_get") api->failGet=entry.second;
            if (fault==entry.first+"_mismatch") api->mismatch=entry.second;
        }
        PCANBasicConnection c("PCAN_USBBUS1",500000,dir.path(),api);
        QStringList errors; QMutex mutex;
        QObject::connect(&c,&CANConnection::error,[&](const QString& m) { QMutexLocker l(&mutex); errors<<m; });
        c.start(); QCOMPARE(c.getStatus(),CANCon::NOT_CONNECTED); QVERIFY(c.hasCaptureFailure());
        { // #2 F2: an SDK error keeps its real code; an application check (SDK returned OK, or no
          // SDK call) is labelled as such and never stored or shown as a PCAN status code.
            const bool appCheck=fault=="dll" || fault=="occupied" || fault.endsWith("_mismatch") ||
                                fault=="post_listen" || fault=="trace_verify" ||
                                fault=="trace_location_unterminated" || fault=="trace_location_full";
            QString failure; { QMutexLocker l(&c.mHealth->textMutex); failure=c.mHealth->lastFailure; }
            QCOMPARE(failure.contains("application check failed"),appCheck);
            if (appCheck) QCOMPARE(quint32(c.mHealth->lastError.load()),quint32(PCAN_ERROR_OK));
            else QVERIFY(quint32(c.mHealth->lastError.load())!=quint32(PCAN_ERROR_OK));
            QMutexLocker l(&mutex);
            QVERIFY(!errors.isEmpty());
            QCOMPARE(errors.first().contains("(PCAN 0x"),!appCheck);
            QVERIFY(!errors.first().contains("(PCAN 0x00000000)"));
        }
        c.stop(); QVERIFY(!api->wrongThread);
        const bool before=fault=="dll" || fault=="occupied" || fault.startsWith("listen_");
        QCOMPARE(api->initializes.load(),before ? 0 : 1);
        QCOMPARE(api->uninitializes.load(),(before || fault=="initialize") ? 0 : 1);
        const QByteArray session=journal(c);
        // first_end_evidence is latched once at the first terminal event. latest_event is not:
        // for trace_verify the second stop() re-runs Trace naming and replaces it, so which
        // text the last session.json save carries depends on timing.
        const QJsonObject saved=QJsonDocument::fromJson(session).object();
        QVERIFY(!saved.isEmpty());
        QCOMPARE(saved["first_end_evidence"].toObject()["capture_failure"].toBool(),true);
        QCOMPARE(saved["end_reason"].toString(),QString("startup_failure"));
        if (fault!="trace_verify") QVERIFY(session.contains("FAILED/UNKNOWN"));
        QVERIFY(c.getQueue().peek()==nullptr);
        if (fault.startsWith("trace_location_")) {
            QVERIFY(!api->sets.contains(PCAN_TRACE_SIZE)); // refused before any further Trace setup
            QVERIFY(c.mHealth->lastFailure.contains("Verify Trace location"));
            // #2 F4: only an SDK-written terminator ends the readback (sentinel-filled buffer).
            if (fault=="trace_location_unterminated" || fault=="trace_location_full")
                QVERIFY(c.mHealth->lastFailure.contains("actual=<unterminated>"));
        }
    }
    // ---- Issue #2 session check (sessionacceptance.*, capturesessionspanel.*). Synthetic data only.
    static QByteArray trcHeader(const QByteArray& start = "46363.5") {
        return ";$FILEVERSION=1.1\r\n;$STARTTIME=" + start + "\r\n;\r\n;   Message Number\r\n"
               ";---+--   ----+----  --+--  ----+---  +  -+ -- -- -- -- -- -- --\r\n";
    }
    static QByteArray trcRecord(qint64 n, double ms, const QByteArray& rest = "Rx         0123  8  00 11 22 33 44 55 66 77") {
        return QByteArray::number(n).rightJustified(6, ' ') + ")" + QByteArray::number(ms, 'f', 1).rightJustified(12, ' ') + "  " + rest + "\r\n";
    }
    static void writeFile(const QString& path, const QByteArray& data) {
        QFile f(path); QVERIFY(f.open(QIODevice::WriteOnly)); QCOMPARE(f.write(data), qint64(data.size()));
    }
    static QByteArray sha(const QString& path) {
        QFile f(path); if (!f.open(QIODevice::ReadOnly)) return {};
        QCryptographicHash h(QCryptographicHash::Sha256); h.addData(&f); return h.result();
    }
    static const Acceptance::Row* row(const Acceptance::Report& r, const QString& title) {
        for (const auto& x : r.rows) if (x.title == title) return &x;
        return nullptr;
    }
    void acceptanceVolumeValid() {
        QTemporaryDir dir; QVERIFY(dir.isValid());
        QByteArray data = trcHeader();
        data += trcRecord(1, 0.0);
        data += trcRecord(2, 0.5, "Rx     18FF0001  3  01 02 03");
        data += trcRecord(3, 0.5, "Rx         0456  2  RTR");
        data += trcRecord(4, 1.2, "Error  00000001  4  00 00 00 00");
        data += trcRecord(5, 1.9, "Warng  FFFFFFFF  4  00 00 00 08");
        const QString path = dir.filePath("PCAN_USBBUS1_1.trc"); writeFile(path, data);
        const auto v = Acceptance::checkVolume(path);
        QCOMPARE(v.version, QString("1.1")); QVERIFY(v.startValid); QCOMPARE(v.startTime, QString("46363.5"));
        QCOMPARE(v.records, qint64(5)); QCOMPARE(v.dataFrames, qint64(2)); QCOMPARE(v.remoteFrames, qint64(1));
        QCOMPARE(v.errorRecords, qint64(1)); QCOMPARE(v.warningRecords, qint64(1));
        QCOMPARE(v.malformed, qint64(0)); QCOMPARE(v.numberGaps, qint64(0)); QCOMPARE(v.timeBackwards, qint64(0));
        QCOMPARE(v.firstNumber, qint64(1)); QCOMPARE(v.lastNumber, qint64(5)); QCOMPARE(v.bytes, qint64(data.size()));
        QVERIFY(v.lastLineComplete); QCOMPARE(v.issueCount, qint64(0));
    }
    // Issue #22 7781531899: "header missing or wrong" said neither which nor whether the file held data.
    void acceptanceHeaderProblemNamesTheCause_data() {
        QTest::addColumn<QByteArray>("data"); QTest::addColumn<QString>("expected");
        const QByteArray record = trcRecord(1, 0.0);
        QTest::newRow("empty") << QByteArray()
            << "PCAN_USBBUS1_1.trc is empty (0 bytes); frames received in this session: 7";
        QTest::newRow("no header") << record << "PCAN_USBBUS1_1.trc (*, 1 records): no $FILEVERSION line, no $STARTTIME line";
        QTest::newRow("version") << QByteArray(trcHeader()).replace("=1.1", "=2.0") + record
            << "PCAN_USBBUS1_1.trc (*, 1 records): file version is 2.0, not 1.1";
        QTest::newRow("no start time") << ";$FILEVERSION=1.1\r\n" + record << "PCAN_USBBUS1_1.trc (*, 1 records): no $STARTTIME line";
        QTest::newRow("bad start time") << trcHeader("soon") + record << "PCAN_USBBUS1_1.trc (*, 1 records): $STARTTIME is not a number";
        QTest::newRow("fine") << trcHeader() + record << "every volume has $FILEVERSION=1.1 and a $STARTTIME";
    }
    void acceptanceHeaderProblemNamesTheCause() {
        QFETCH(QByteArray, data); QFETCH(QString, expected);
        QTemporaryDir dir; QVERIFY(dir.isValid());
        writeFile(dir.filePath("PCAN_USBBUS1_1.trc"), data);
        writeFile(dir.filePath("session.json"), R"({"final_state":{"received":7}})");
        const auto r = Acceptance::checkSession(dir.path());
        const auto* x = row(r, "TRC 1.1 headers"); QVERIFY(x);
        QCOMPARE(x->mark, qstrcmp(QTest::currentDataTag(), "fine") ? Acceptance::Mark::Fail : Acceptance::Mark::Pass);
        const QStringList parts = expected.split('*'); // '*': the file size
        QVERIFY2(x->detail.startsWith(parts.first()) && x->detail.endsWith(parts.last()), qPrintable(x->detail));
    }
    void acceptanceVolumeProblems() {
        QTemporaryDir dir; QVERIFY(dir.isValid());
        QByteArray data = trcHeader();
        data += trcRecord(1, 10.0);                          // line 6
        data += trcRecord(2, 11.0, "Rx  0123  9  00");       // line 7: bad DLC
        data += trcRecord(5, 12.0);                          // line 8: 2..4 skipped (line 7 is not a record)
        data += trcRecord(6, 11.5);                          // line 9: time goes back
        data += trcRecord(6, 13.0);                          // line 10: number repeated
        data += QByteArray(5000, 'x') + "\r\n";              // line 11: over-long line
        data += trcRecord(7, 14.0).chopped(2);               // line 12: no line end
        const QString path = dir.filePath("cut.trc"); writeFile(path, data);
        const auto v = Acceptance::checkVolume(path);
        QCOMPARE(v.malformed, qint64(2)); QCOMPARE(v.numberGaps, qint64(3)); QCOMPARE(v.numberBackwards, qint64(1));
        // Issue #18 7586310248 c: the cut-off last line (line 12) is left out, not counted as a record.
        QCOMPARE(v.timeBackwards, qint64(1)); QVERIFY(!v.lastLineComplete); QCOMPARE(v.records, qint64(4));
        QCOMPARE(v.cutBytes, qint64(trcRecord(7, 14.0).size() - 2)); QCOMPARE(v.bytes, qint64(data.size()));
        QList<qint64> lines; for (const auto& i : v.issues) lines << i.line;
        QCOMPARE(lines, (QList<qint64>{7, 8, 9, 10, 11, 12}));
        {   // Issue #4 7535146172 part 2: problems listed per volume is a setting (default 20); all are counted.
            QSettings().setValue("Capture/AcceptanceIssuesPerVolume", 2);
            auto restore = qScopeGuard([] { QSettings().remove("Capture/AcceptanceIssuesPerVolume"); });
            const auto two = Acceptance::checkVolume(path);
            QCOMPARE(two.issues.size(), 2); QCOMPARE(two.issueCount, v.issueCount);
        }
        // Headers missing entirely.
        const QString bare = dir.filePath("bare.trc"); writeFile(bare, trcRecord(1, 0.0));
        const auto b = Acceptance::checkVolume(bare);
        QVERIFY(b.version.isEmpty()); QVERIFY(b.startTime.isEmpty()); QCOMPARE(b.records, qint64(1)); QCOMPARE(b.issueCount, qint64(3));
    }
    void acceptanceSessionReport() {
        QTemporaryDir dir; QVERIFY(dir.isValid());
        const QString prefix = "20261207T100000000_cruise_";
        QJsonObject session{{"session_id", "s-1"}, {"trace_filename_prefix", prefix}, {"end_reason", "normal_stop"},
            {"started_utc", "2026-12-07T10:00:00.000Z"}, {"ended_utc", "2026-12-07T10:01:00.000Z"},
            {"trace_final", QJsonObject{{"state", "confirmed_off"}}}, {"diagnostic_incomplete", false},
            {"startup_timed_out", false}, {"write_errors", 0}, {"closed_normally", true},
            {"runtime_evidence", QJsonObject{{"read_overrun_occurrences", 0}, {"read_qoverrun_occurrences", 0}}},
            {"final_state", QJsonObject{{"received", 4}, {"capture_failure", false}, {"resource_release_unknown", false},
                                        {"error_frames", 0}, {"trace_total_bytes", 10}}}};
        writeFile(dir.filePath("session.json"), QJsonDocument(session).toJson());
        writeFile(dir.filePath("health.jsonl"), "{\"runtime_evidence\":{\"read_overrun_occurrences\":0,\"read_qoverrun_occurrences\":0}}\n");
        const QString one = dir.filePath(prefix + "PCAN_USBBUS1_1.trc"), two = dir.filePath(prefix + "PCAN_USBBUS1_2.trc");
        writeFile(one, trcHeader("46363.5") + trcRecord(1, 0.0) + trcRecord(2, 1.0));
        writeFile(two, trcHeader("46363.6") + trcRecord(1, 0.0) + trcRecord(2, 3.0));
        const QByteArray oneHash = sha(one), twoHash = sha(two);
        auto r = Acceptance::checkSession(dir.path());
        QVERIFY(r.sessionJsonRead); QCOMPARE(r.sessionId, QString("s-1"));
        QCOMPARE(r.trace.volumes.size(), 2); QCOMPARE(r.trace.totalRecords(), qint64(4)); QCOMPARE(r.failures(), 0);
        for (const char* title : {"Ended", "Trace closed", "Device released", "Diagnostics", "Driver overruns", "Bus errors"})
            QCOMPARE(row(r, title)->mark, Acceptance::Mark::Pass);
        QVERIFY(row(r, "Driver overruns")->detail.contains("session.json final"));
        QCOMPARE(row(r, "Records vs frames received")->mark, Acceptance::Mark::Pass);
        QCOMPARE(row(r, "Between volumes")->mark, Acceptance::Mark::Unknown); // SDK seam semantics not verified
        QCOMPARE(row(r, "Size recorded during capture")->mark, Acceptance::Mark::Info);
        QVERIFY(row(r, "Size recorded during capture")->detail.contains(QString::number(r.trace.totalBytes())));
        QVERIFY(r.headline().contains("Completeness not proven"));
        QString error; QVERIFY(Acceptance::save(r, &error));
        const auto saved = QJsonDocument::fromJson(contents(dir.filePath("acceptance.json"))).object();
        QCOMPARE(saved["trc_total_records"].toInteger(), qint64(4));
        QVERIFY(saved["completeness"].toString().startsWith("UNKNOWN"));
        QCOMPARE(sha(one), oneHash); QCOMPARE(sha(two), twoHash); // originals only read
        { // #2 F5: a failed/unrun storage query (-1) is UNKNOWN, never a byte count.
            auto edited = QJsonDocument::fromJson(contents(dir.filePath("session.json"))).object();
            auto fin = edited["final_state"].toObject(); fin["trace_total_bytes"] = -1; edited["final_state"] = fin;
            writeFile(dir.filePath("session.json"), QJsonDocument(edited).toJson());
            const auto u = Acceptance::checkSession(dir.path());
            const QString detail = row(u, "Size recorded during capture")->detail;
            QVERIFY(detail.contains("UNKNOWN")); QVERIFY(!detail.contains("-1 bytes"));
            writeFile(dir.filePath("session.json"), QJsonDocument(session).toJson());
        }

        // A missing middle volume, a foreign TRC and a count mismatch are reported, never repaired.
        QVERIFY(QFile::rename(two, dir.filePath(prefix + "PCAN_USBBUS1_3.trc")));
        writeFile(dir.filePath("other.trc"), trcHeader() + trcRecord(1, 0.0));
        r = Acceptance::checkSession(dir.path());
        QCOMPARE(r.trace.missingIndexes, QList<int>{2});
        QCOMPARE(row(r, "Volume sequence")->mark, Acceptance::Mark::Fail);
        QCOMPARE(r.trace.unexpectedFiles, QStringList{"other.trc"});
        QCOMPARE(row(r, "Other TRC files")->mark, Acceptance::Mark::Unknown);
        QVERIFY(r.headline().contains("problem"));
        QVERIFY(QFile::exists(dir.filePath(prefix + "PCAN_USBBUS1_3.trc")));

        // Received frames but no TRC at all is a failure; an overrun is a failure.
        for (const auto& f : QDir(dir.path()).entryList({"*.trc"})) QVERIFY(QFile::remove(dir.filePath(f)));
        session["runtime_evidence"] = QJsonObject{{"read_overrun_occurrences", 0}, {"read_qoverrun_occurrences", 2}};
        writeFile(dir.filePath("session.json"), QJsonDocument(session).toJson());
        r = Acceptance::checkSession(dir.path());
        QCOMPARE(row(r, "TRC volumes")->mark, Acceptance::Mark::Fail);
        QCOMPARE(row(r, "Driver overruns")->mark, Acceptance::Mark::Fail);
        // No session.json: capture state UNKNOWN, still a report.
        QVERIFY(QFile::remove(dir.filePath("session.json")));
        r = Acceptance::checkSession(dir.path());
        QVERIFY(!r.sessionJsonRead); QCOMPARE(row(r, "Session record")->mark, Acceptance::Mark::Unknown);
    }
    // Audit of issue #2: a field that is missing or of the wrong type is never read as a pass.
    void acceptanceMissingFieldsNotPass() {
        QTemporaryDir dir; QVERIFY(dir.isValid());
        const QString prefix = "20261207T110000000_cruise_";
        QJsonObject session{{"session_id", "s-2"}, {"trace_filename_prefix", prefix}, {"end_reason", "normal_stop"},
            {"trace_final", QJsonObject{{"state", "confirmed_off"}}},
            {"final_state", QJsonObject{{"received", "2"}, {"resource_release_unknown", "false"}}}};
        writeFile(dir.filePath("session.json"), QJsonDocument(session).toJson());
        writeFile(dir.filePath(prefix + "PCAN_USBBUS1.trc"), trcHeader() + trcRecord(1, 0.0) + trcRecord(2, 1.0));
        auto r = Acceptance::checkSession(dir.path());
        QVERIFY(r.sessionJsonRead); QCOMPARE(r.failures(), 0);
        QCOMPARE(row(r, "Ended")->mark, Acceptance::Mark::Unknown);           // capture_failure absent
        QCOMPARE(row(r, "Device released")->mark, Acceptance::Mark::Unknown); // a string, not a bool
        QCOMPARE(row(r, "Diagnostics")->mark, Acceptance::Mark::Unknown);
        QVERIFY(row(r, "Diagnostics")->detail.contains("diagnostic_incomplete"));
        QCOMPARE(row(r, "Bus errors")->mark, Acceptance::Mark::Unknown);      // error_frames absent
        QCOMPARE(row(r, "Driver overruns")->mark, Acceptance::Mark::Unknown); // neither file has counters
        QVERIFY(!row(r, "Records vs frames received"));                       // "2" is not a count
        // Zero overruns in the last periodic sample do not cover the end of the capture.
        writeFile(dir.filePath("health.jsonl"), "{\"runtime_evidence\":{\"read_overrun_occurrences\":0,\"read_qoverrun_occurrences\":0}}\n");
        r = Acceptance::checkSession(dir.path());
        QCOMPARE(row(r, "Driver overruns")->mark, Acceptance::Mark::Unknown);
        QVERIFY(row(r, "Driver overruns")->detail.contains("no final runtime evidence"));
        // session.json written at Start (closed_normally false) is not final evidence either.
        session["closed_normally"] = false;
        session["runtime_evidence"] = QJsonObject{{"read_overrun_occurrences", 0}, {"read_qoverrun_occurrences", 0}};
        writeFile(dir.filePath("session.json"), QJsonDocument(session).toJson());
        r = Acceptance::checkSession(dir.path());
        QCOMPARE(row(r, "Driver overruns")->mark, Acceptance::Mark::Unknown);
        // The final record wins over an older clean sample: the overrun came after it.
        session["closed_normally"] = true;
        session["runtime_evidence"] = QJsonObject{{"read_overrun_occurrences", 1}, {"read_qoverrun_occurrences", 0}};
        writeFile(dir.filePath("session.json"), QJsonDocument(session).toJson());
        r = Acceptance::checkSession(dir.path());
        QCOMPARE(row(r, "Driver overruns")->mark, Acceptance::Mark::Fail);
        QVERIFY(row(r, "Driver overruns")->detail.contains("session.json final"));
        // Final record with a counter of the wrong type: UNKNOWN, not a pass.
        session["runtime_evidence"] = QJsonObject{{"read_overrun_occurrences", 0}, {"read_qoverrun_occurrences", "0"}};
        writeFile(dir.filePath("session.json"), QJsonDocument(session).toJson());
        r = Acceptance::checkSession(dir.path());
        QCOMPARE(row(r, "Driver overruns")->mark, Acceptance::Mark::Unknown);
        QVERIFY(r.headline().contains("Completeness not proven"));
    }
    // The Version 1.1 example of PEAK's "PEAK CAN TRC File Format" (2025-08-04), p. 6, verbatim.
    void acceptanceVolumePeakExample() {
        QTemporaryDir dir; QVERIFY(dir.isValid());
        const QByteArray data =
            ";$FILEVERSION=1.1\r\n;$STARTTIME=37704.5364870833\r\n;\r\n;   C:\\TraceFile.trc\r\n"
            ";---+--   ----+----  --+--  ----+---  +  -+ -- -- -- -- -- -- --\r\n"
            "     1)      1059.9  Rx         0300  7  00 00 00 00 04 00 00  \r\n"
            "     2)      1283.2  Rx         0300  7  00 00 00 00 04 00 00  \r\n"
            "     3)      1298.9  Tx         0400  2  00 00  \r\n"
            "     4)      1323.0  Rx         0300  7  00 00 00 00 06 00 00  \r\n"
            "     5)      1346.8  Warng  FFFFFFFF  4  00 00 00 04  BUSLIGHT \r\n"
            "     6)      1349.2  Error      0008  4  00 19 08 08 \r\n"
            "     7)      1352.7  Rx         0100  3  RTR \r\n";
        const QString path = dir.filePath("PCAN_USBBUS1.trc"); writeFile(path, data);
        auto v = Acceptance::checkVolume(path);
        QCOMPARE(v.records, qint64(7)); QCOMPARE(v.malformed, qint64(0)); QCOMPARE(v.issueCount, qint64(0));
        QCOMPARE(v.dataFrames, qint64(3 + 1)); QCOMPARE(v.warningRecords, qint64(1)); QCOMPARE(v.errorRecords, qint64(1));
        QCOMPARE(v.remoteFrames, qint64(1)); QCOMPARE(v.overrunWarnings, qint64(0)); // BUSLIGHT is not OVERRUN
        // OVERRUN (0x00000002, p. 4): the controller lost frames, a failure of the session check.
        writeFile(path, data + "     8)      1360.0  Warng  FFFFFFFF  4  00 00 00 06  BUSLIGHT OVERRUN\r\n");
        v = Acceptance::checkVolume(path);
        QCOMPARE(v.overrunWarnings, qint64(1)); QCOMPARE(v.issueCount, qint64(1));
        const auto r = Acceptance::checkSession(dir.path());
        QCOMPARE(row(r, "Overrun warnings in TRC")->mark, Acceptance::Mark::Fail);
    }
    // Damaged or non-1.1 record lines: each is counted as malformed where it is, never as a record.
    void acceptanceCorruptRecords_data() {
        QTest::addColumn<QByteArray>("line");
        QTest::addColumn<QString>("why");
        QTest::newRow("zero-filled block") << QByteArray(64, '\0') << "too few fields";
        QTest::newRow("binary garbage") << QByteArray("\xff\xfe\x01\x02 \x80\x81 \x90 \xa0 \xb0 \xc0") << "message number";
        QTest::newRow("record cut short") << QByteArray("     7)      1352.7  Rx         0300  7  00 00") << "fewer data bytes";
        QTest::newRow("no parenthesis") << QByteArray("     7       1352.7  Rx         0300  0") << "no ')'";
        QTest::newRow("11-bit ID above 07FF") << QByteArray("     7)      1352.7  Rx         0800  0") << "ID is neither";
        QTest::newRow("3-digit ID") << QByteArray("     7)      1352.7  Rx          300  0") << "ID is neither";
        QTest::newRow("Warng with a CAN ID") << QByteArray("     7)      1352.7  Warng      0300  4  00 00 00 04") << "Warng ID";
        QTest::newRow("Error frame as RTR") << QByteArray("     7)      1352.7  Error      0008  4  RTR") << "bad status record";
        QTest::newRow("unknown type") << QByteArray("     7)      1352.7  Xx         0300  0") << "unknown record type";
        QTest::newRow("version 1.0 ERROR word") << QByteArray("     7)      1352.7      0008  4  ERROR 00 19 08 08") << "unknown record type";
        QTest::newRow("comma decimal") << QByteArray("     7)      1352,7  Rx         0300  0") << "time offset";
    }
    void acceptanceCorruptRecords() {
        QFETCH(QByteArray, line); QFETCH(QString, why);
        QTemporaryDir dir; QVERIFY(dir.isValid());
        const QString prefix = "20261207T120000000_cruise_";
        const QString path = dir.filePath(prefix + "PCAN_USBBUS1.trc");
        writeFile(path, trcHeader() + trcRecord(6, 1.0) + line + "\r\n" + trcRecord(7, 2.0));
        const auto v = Acceptance::checkVolume(path);
        QCOMPARE(v.records, qint64(2)); QCOMPARE(v.malformed, qint64(1));
        QVERIFY(!v.issues.isEmpty()); QCOMPARE(v.issues.first().line, qint64(7));
        QVERIFY2(v.issues.first().what.contains(why), qPrintable(v.issues.first().what));
        writeFile(dir.filePath("session.json"), QJsonDocument(QJsonObject{{"trace_filename_prefix", prefix}}).toJson());
        const auto r = Acceptance::checkSession(dir.path());
        QCOMPARE(row(r, "Record format")->mark, Acceptance::Mark::Fail);
        QVERIFY(r.headline().contains("problem"));
        QVERIFY(QFile::exists(path)); // reported, never repaired
    }
    void acceptancePanelAfterStop() {
        // End to end with the Fake backend: the panel checks a session once, only after it has fully ended.
        // Issue #4 7538044052: its row is there from the start; Upload reuses the check and sends the ZIP.
        SessionsR2 r2;
        QTemporaryDir dir; QVERIFY(dir.isValid()); auto api = std::make_shared<FakeApi>();
        PCANBasicConnection c("PCAN_USBBUS1", 500000, dir.path(), api);
        CaptureSessionsPanel panel; QSignalSpy checked(&panel, &CaptureSessionsPanel::checked);
        QVERIFY(startAndWait(c, "panel"));
        panel.observe(c.captureControlState());
        QVERIFY(!panel.checking()); QCOMPARE(checked.count(), 0);
        const QString session = c.sessionDirectory();
        QVERIFY(panel.sessions().contains(QDir::cleanPath(session))); // listed while it is captured
        QVERIFY(!panel.uploadButton(session)->isEnabled()); QVERIFY(!panel.deleteButton(session)->isEnabled());
        writeFile(QDir(session).filePath("PCAN_USBBUS1_1.trc"), trcHeader() + trcRecord(1, 0.0));
        QVERIFY(c.stopCapture());
        // Issue #4 7540360218: renamed at Stop; the ZIP and the R2 object have the same name.
        const QString folder = c.sessionDirectory(), name = QFileInfo(folder).fileName();
        QVERIFY2(QRegularExpression("^\\d{8}_\\d{2}-\\d{2}-\\d{2}_panel_listen_S\\d{2,}_\\d+s$").match(name).hasMatch(), qPrintable(name));
        QVERIFY(!QFileInfo::exists(session));
        panel.observe(c.captureControlState());
        QTRY_COMPARE_WITH_TIMEOUT(checked.count(), 1, 5000);
        QCOMPARE(checked.at(0).at(0).toString(), folder);
        QVERIFY(QFile::exists(QDir(folder).filePath("acceptance.json")));
        QCOMPARE(panel.report().trace.volumes.size(), 1);
        QVERIFY(panel.report().trace.volumes[0].name.endsWith("PCAN_USBBUS1_1.trc")); // renamed at Stop
        panel.observe(c.captureControlState()); QTest::qWait(100);
        QCOMPARE(checked.count(), 1); // once per folder
        const QString check = panel.cellText(folder, CaptureSessionsPanel::CheckColumn);
        QVERIFY2(check == "PASS", qPrintable(check));
        QCOMPARE(panel.cellText(folder, CaptureSessionsPanel::ZipColumn), QString("\u2014"));
        QCOMPARE(panel.cellText(folder, CaptureSessionsPanel::ActionColumn), QString("Upload / Delete"));
        auto* upload = panel.uploadButton(folder);
        QVERIFY(upload && upload->isEnabled());
        QSignalSpy done(&panel, &CaptureSessionsPanel::uploadFinished);
        upload->click();
        QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 30000);
        QVERIFY2(done.at(0).at(1).toBool(), qPrintable(panel.error(folder)));
        QCOMPARE(checked.count(), 1); // the check above was reused
        QVERIFY(SessionZip::verify(panel.zipResult().zipPath));
        QCOMPARE(panel.cellText(folder, CaptureSessionsPanel::ZipColumn), QString("Done"));
        QCOMPARE(panel.cellText(folder, CaptureSessionsPanel::UploadColumn), QString("Uploaded"));
        QStringList names; for (const auto& e : panel.zipResult().entries) names << e.name;
        QVERIFY(names.contains("acceptance.json")); QVERIFY(names.contains("session.json"));
        QCOMPARE(QFileInfo(panel.zipResult().zipPath).fileName(), name + ".zip");
        QVERIFY(r2.s3.objects.contains(R2::objectKeyFor(r2.s3.settings(), name + ".zip")));
        QVERIFY(!api->wrongThread.load());
    }
    static QString makeZipSession(const QString& root, const QString& name) {
        const QString folder = QDir(root).filePath(name);
        if (!QDir().mkpath(folder)) return {};
        const QString prefix = QStringLiteral("20261207T100000000_冷车_");
        QJsonObject session{{"session_id", name}, {"trace_filename_prefix", prefix}};
        writeFile(QDir(folder).filePath("session.json"), QJsonDocument(session).toJson());
        writeFile(QDir(folder).filePath("health.jsonl"), "{}\n");
        writeFile(QDir(folder).filePath("events.txt"), "session begin\n");
        writeFile(QDir(folder).filePath("acceptance.json"), "{}\n");
        writeFile(QDir(folder).filePath("active.lock"), "lock");                 // never packed
        writeFile(QDir(folder).filePath("other.trc"), trcHeader());              // foreign: never packed
        QByteArray big = trcHeader();
        for (int i = 1; i <= 250000; ++i) big += trcRecord(i, i * 0.1);           // ~20 MB, many read chunks
        writeFile(QDir(folder).filePath(prefix + "PCAN_USBBUS1_1.trc"), big);
        writeFile(QDir(folder).filePath(prefix + "PCAN_USBBUS1_2.trc"), trcHeader() + trcRecord(1, 0.0));
        return folder;
    }
    void sessionZipPackAndVerify() {
        QTemporaryDir root; QVERIFY(root.isValid());
        const QString folder = makeZipSession(root.path(), "session-a");
        QVERIFY(!folder.isEmpty());
        QHash<QString, QByteArray> before;
        for (const auto& f : QDir(folder).entryList(QDir::Files)) before.insert(f, sha(QDir(folder).filePath(f)));
        qint64 lastDone = -1, lastTotal = -1;
        const auto r = SessionZip::pack(folder, [&](qint64 d, qint64 t) { QVERIFY(d >= lastDone); lastDone = d; lastTotal = t; });
        QVERIFY2(r.ok, qPrintable(r.error));
        QCOMPARE(r.zipPath, QDir(root.path()).filePath("session-a.zip"));
        QVERIFY(QFile::exists(r.zipPath)); QVERIFY(!QFile::exists(r.zipPath + ".partial"));
        QCOMPARE(lastDone, lastTotal);
        QStringList names; for (const auto& e : r.entries) names << e.name;
        QCOMPARE(names, (QStringList{QStringLiteral("20261207T100000000_冷车_PCAN_USBBUS1_1.trc"),
                                     QStringLiteral("20261207T100000000_冷车_PCAN_USBBUS1_2.trc"),
                                     "session.json", "health.jsonl", "events.txt", "acceptance.json"}));
        for (const auto& e : r.entries) QCOMPARE(QByteArray::fromHex(e.sha256), before.value(e.name));
        QVERIFY(r.zipBytes < r.entries[0].bytes / 3); // TRC text compresses
        QString error; QList<SessionZip::Entry> listed;
        QVERIFY2(SessionZip::verify(r.zipPath, &error, &listed), qPrintable(error));
        QCOMPARE(listed.size(), 6);
        for (const auto& f : QDir(folder).entryList(QDir::Files)) QCOMPARE(sha(QDir(folder).filePath(f)), before.value(f));
        QCOMPARE(QDir(folder).entryList(QDir::Files).size(), before.size()); // nothing added to the session folder
        // A second ZIP never overwrites the first.
        const auto again = SessionZip::pack(folder);
        QVERIFY2(again.ok, qPrintable(again.error));
        QCOMPARE(again.zipPath, QDir(root.path()).filePath("session-a_2.zip"));
        QVERIFY(SessionZip::verify(r.zipPath));
    }
    void sessionZipFailuresKeepOriginals() {
        QTemporaryDir root; QVERIFY(root.isValid());
        const QString folder = makeZipSession(root.path(), "session-b");
        const QString trc = QDir(folder).filePath(QStringLiteral("20261207T100000000_冷车_PCAN_USBBUS1_1.trc"));
        const QByteArray original = sha(trc);
        auto noZip = [&] { return QDir(root.path()).entryList({"*.zip", "*.partial"}, QDir::Files).isEmpty(); };
        auto r = SessionZip::pack(folder, {}, nullptr, [](const QString&) { return qint64(1024); });
        QVERIFY(!r.ok); QVERIFY(r.error.contains("free space")); QVERIFY(noZip());
        {   // Issue #4 7537201658: the check is always on; the switch an earlier build saved is ignored.
            QSettings().setValue("Capture/ZipCheckFreeSpace", false);
            auto on = qScopeGuard([] { QSettings().remove("Capture/ZipCheckFreeSpace"); });
            const auto unchecked = SessionZip::pack(folder, {}, nullptr, [](const QString&) { return qint64(1024); });
            QVERIFY(!unchecked.ok); QVERIFY(unchecked.error.contains("free space")); QVERIFY(noZip());
        }
        std::atomic_bool cancel{true};
        r = SessionZip::pack(folder, {}, &cancel);
        QVERIFY(!r.ok); QVERIFY(r.canceled); QVERIFY(noZip());
        std::atomic_bool later{false};
        r = SessionZip::pack(folder, [&](qint64 d, qint64) { if (d > 1000000) later = true; }, &later);
        QVERIFY(!r.ok); QVERIFY(r.canceled); QVERIFY(noZip());
        QString error;
        QVERIFY(SessionZip::sessionFiles(root.path(), &error).isEmpty()); QVERIFY(error.contains("session.json"));
        // A damaged ZIP is caught by the check.
        r = SessionZip::pack(folder); QVERIFY2(r.ok, qPrintable(r.error));
        QFile zip(r.zipPath); QVERIFY(zip.open(QIODevice::ReadWrite));
        QVERIFY(zip.seek(2000)); char b = 0; QVERIFY(zip.getChar(&b)); QVERIFY(zip.seek(2000)); QVERIFY(zip.putChar(char(b ^ 0x5a))); zip.close();
        QVERIFY(!SessionZip::verify(r.zipPath, &error)); QVERIFY(!error.isEmpty());
        QCOMPARE(sha(trc), original);
    }
    // Audit of issue #2: a small checked session folder (no capture needed).
    static QString makeCheckedSession(const QString& root, const QString& name) {
        const QString folder = QDir(root).filePath(name);
        if (!QDir().mkpath(folder)) return {};
        const QString prefix = QStringLiteral("20261207T130000000_cruise_");
        writeFile(QDir(folder).filePath("session.json"), QJsonDocument(QJsonObject{{"session_id", name}, {"trace_filename_prefix", prefix}}).toJson());
        writeFile(QDir(folder).filePath("health.jsonl"), "{}\n");
        writeFile(QDir(folder).filePath(prefix + "PCAN_USBBUS1_1.trc"), trcHeader() + trcRecord(1, 0.0) + trcRecord(2, 1.0));
        writeFile(QDir(folder).filePath(prefix + "PCAN_USBBUS1_2.trc"), trcHeader() + trcRecord(1, 0.0));
        return folder;
    }
    // The ZIP says whether its session check was made from exactly the packed bytes.
    void sessionZipAcceptanceLink() {
        QTemporaryDir root; QVERIFY(root.isValid());
        const QString folder = makeCheckedSession(root.path(), "linked"); QVERIFY(!folder.isEmpty());
        const QString prefix = QStringLiteral("20261207T130000000_cruise_");
        auto check = [&] { const auto report = Acceptance::checkSession(folder); QVERIFY(Acceptance::save(report)); };
        auto pack = [&] { const auto r = SessionZip::pack(folder); [&] { QVERIFY2(r.ok, qPrintable(r.error)); }(); return r; };
        // No check yet: the ZIP is still made (evidence), marked missing.
        auto r = pack(); QCOMPARE(r.acceptance, QString("missing")); QCOMPARE(r.folder, folder);
        check();
        const auto saved = QJsonDocument::fromJson(contents(QDir(folder).filePath("acceptance.json"))).object();
        QCOMPARE(saved["schema"].toInt(), 2); QCOMPARE(saved["inputs"].toArray().size(), 4); // 2 TRC + session.json + health.jsonl
        r = pack(); QCOMPARE(r.acceptance, QString("current")); QVERIFY(r.acceptanceDetail.contains("completeness UNKNOWN"));
        // The manifest inside the ZIP carries the same verdict.
        { const QByteArray bytes = contents(r.zipPath);
          mz_zip_archive zip; mz_zip_zero_struct(&zip);
          QVERIFY(mz_zip_reader_init_mem(&zip, bytes.constData(), size_t(bytes.size()), 0));
          size_t size = 0; void* data = mz_zip_reader_extract_file_to_heap(&zip, "manifest.json", &size, 0); QVERIFY(data);
          const auto manifest = QJsonDocument::fromJson(QByteArray(static_cast<const char*>(data), qsizetype(size))).object();
          mz_free(data); mz_zip_reader_end(&zip);
          QCOMPARE(manifest["acceptance"].toObject()["status"].toString(), QString("current")); }
        // A TRC volume changed after the check: stale, named.
        const QString one = QDir(folder).filePath(prefix + "PCAN_USBBUS1_1.trc");
        writeFile(one, contents(one) + trcRecord(3, 2.0));
        r = pack(); QCOMPARE(r.acceptance, QString("stale")); QVERIFY(r.acceptanceDetail.contains("PCAN_USBBUS1_1.trc"));
        check(); r = pack(); QCOMPARE(r.acceptance, QString("current"));
        // A volume that appeared after the check was never checked.
        writeFile(QDir(folder).filePath(prefix + "PCAN_USBBUS1_3.trc"), trcHeader() + trcRecord(1, 0.0));
        r = pack(); QCOMPARE(r.acceptance, QString("stale")); QVERIFY(r.acceptanceDetail.contains("not checked"));
        // A check by an older version (no hashes) is not taken as this ZIP's check.
        check(); writeFile(QDir(folder).filePath("acceptance.json"), "{\"schema\":1,\"failures\":0}\n");
        r = pack(); QCOMPARE(r.acceptance, QString("stale")); QVERIFY(r.acceptanceDetail.contains("no file hashes"));
        QVERIFY(QFile::remove(QDir(folder).filePath("acceptance.json")));
        r = pack(); QCOMPARE(r.acceptance, QString("missing"));
    }
    // Only finished session ZIPs are uploaded (issue #2 audit): read from the central directory.
    void sessionZipFinalOnly() {
        QTemporaryDir root; QVERIFY(root.isValid());
        const QString folder = makeCheckedSession(root.path(), "final");
        const auto r = SessionZip::pack(folder); QVERIFY2(r.ok, qPrintable(r.error));
        QString why;
        QVERIFY2(SessionZip::isFinalZip(r.zipPath, &why), qPrintable(why));
        const QString partial = r.zipPath + ".partial";
        QVERIFY(QFile::copy(r.zipPath, partial));
        QVERIFY(!SessionZip::isFinalZip(partial, &why)); QVERIFY(why.contains(".partial"));
        QVERIFY(!SessionZip::isFinalZip(root.filePath("none.zip"), &why)); QVERIFY(why.contains("does not exist"));
        const QString notZip = root.filePath("random.zip"); writeFile(notZip, QByteArray(4096, 'x'));
        QVERIFY(!SessionZip::isFinalZip(notZip, &why)); QVERIFY(why.contains("not a readable ZIP"));
        // A ZIP without manifest.json was not made by Pack ZIP.
        mz_zip_archive zip; mz_zip_zero_struct(&zip);
        QVERIFY(mz_zip_writer_init_heap(&zip, 0, 0));
        QVERIFY(mz_zip_writer_add_mem(&zip, "PCAN_USBBUS1.trc", "x", 1, 0));
        void* buffer = nullptr; size_t size = 0;
        QVERIFY(mz_zip_writer_finalize_heap_archive(&zip, &buffer, &size));
        const QString foreign = root.filePath("foreign.zip");
        writeFile(foreign, QByteArray(static_cast<const char*>(buffer), qsizetype(size)));
        mz_zip_writer_end(&zip);
        QVERIFY(!SessionZip::isFinalZip(foreign, &why)); QVERIFY(why.contains("manifest.json"));
        // Audit 7488363509 item 5: the manifest's structure must match the central directory.
        const auto makeZip = [&](const QString& name, const QList<QPair<QByteArray, QByteArray>>& entries) {
            mz_zip_archive z; mz_zip_zero_struct(&z);
            if (!mz_zip_writer_init_heap(&z, 0, 0)) return QString();
            for (const auto& e : entries)
                if (!mz_zip_writer_add_mem(&z, e.first.constData(), e.second.constData(), size_t(e.second.size()), 0)) return QString();
            void* b = nullptr; size_t n = 0;
            if (!mz_zip_writer_finalize_heap_archive(&z, &b, &n)) return QString();
            const QString path = root.filePath(name);
            writeFile(path, QByteArray(static_cast<const char*>(b), qsizetype(n)));
            mz_zip_writer_end(&z);
            return path;
        };
        const QByteArray sessionJson = "{}", sha(64, 'a');
        const auto manifestOf = [&](int schema, qint64 bytes) {
            return QJsonDocument(QJsonObject{{"schema", schema}, {"tool", "BlueV8 session ZIP (issue #2)"}, {"session_folder", "S"},
                {"files", QJsonArray{QJsonObject{{"name", "session.json"}, {"bytes", bytes}, {"sha256", QString::fromLatin1(sha)}}}}}).toJson();
        };
        const QByteArray sums = sha + "  session.json\n";
        QString z = makeZip("bad-json.zip", {{"manifest.json", "{not json"}, {"SHA256SUMS.txt", sums}, {"session.json", sessionJson}});
        QVERIFY(!SessionZip::isFinalZip(z, &why)); QVERIFY2(why.contains("not valid JSON"), qPrintable(why));
        z = makeZip("schema.zip", {{"manifest.json", manifestOf(2, 2)}, {"SHA256SUMS.txt", sums}, {"session.json", sessionJson}});
        QVERIFY(!SessionZip::isFinalZip(z, &why)); QVERIFY2(why.contains("schema"), qPrintable(why));
        z = makeZip("extra.zip", {{"manifest.json", manifestOf(1, 2)}, {"SHA256SUMS.txt", sums}, {"session.json", sessionJson}, {"x.trc", "x"}});
        QVERIFY(!SessionZip::isFinalZip(z, &why)); QVERIFY2(why.contains("ZIP holds"), qPrintable(why));
        z = makeZip("size.zip", {{"manifest.json", manifestOf(1, 3)}, {"SHA256SUMS.txt", sums}, {"session.json", sessionJson}});
        QVERIFY(!SessionZip::isFinalZip(z, &why)); QVERIFY2(why.contains("size in the ZIP differs"), qPrintable(why));
        z = makeZip("nosums.zip", {{"manifest.json", manifestOf(1, 2)}, {"session.json", sessionJson}});
        QVERIFY(!SessionZip::isFinalZip(z, &why)); QVERIFY2(why.contains("SHA256SUMS"), qPrintable(why));
        // Review 7488908618 item 3: a duplicate cannot stand in for a missing file (same count).
        const QByteArray twoFiles = QJsonDocument(QJsonObject{{"schema", 1}, {"tool", "BlueV8 session ZIP (issue #2)"}, {"session_folder", "S"},
            {"files", QJsonArray{QJsonObject{{"name", "session.json"}, {"bytes", 2}, {"sha256", QString::fromLatin1(sha)}},
                                 QJsonObject{{"name", "a.trc"}, {"bytes", 2}, {"sha256", QString::fromLatin1(sha)}}}}}).toJson();
        z = makeZip("duplicate.zip", {{"manifest.json", twoFiles}, {"SHA256SUMS.txt", sums}, {"session.json", sessionJson}, {"session.json", sessionJson}});
        QVERIFY(!z.isEmpty());
        QVERIFY(!SessionZip::isFinalZip(z, &why)); QVERIFY2(why.contains("twice"), qPrintable(why));
        // Structure only: a well-formed ZIP whose hashes are wrong passes here and fails verify().
        z = makeZip("structure-ok.zip", {{"manifest.json", manifestOf(1, 2)}, {"SHA256SUMS.txt", sums}, {"session.json", sessionJson}});
        QVERIFY2(SessionZip::isFinalZip(z, &why), qPrintable(why));
        QVERIFY(!SessionZip::verify(z, &why));
    }
private:
    // ---- Issue #4 7538044052: Capture Sessions (capturesessionspanel.*).
    // The tests list a capture root of their own; the setting is restored afterwards.
    struct RootGuard {
        QString before;
        explicit RootGuard(const QString& root) : before(QSettings().value(CaptureLocation::settingKey()).toString()) {
            CaptureLocation::setRoot(root);
        }
        ~RootGuard() { CaptureLocation::setRoot(before); }
    };
    // As PCANBasicConnection names a session folder: UTC start, then a UUID.
    static QString sessionName(const QDateTime& utc) {
        return utc.toString("yyyyMMddTHHmmsszzz") + "-" + QUuid::createUuid().toString(QUuid::WithoutBraces);
    }
    static QString when(const QDateTime& utc) { return utc.toLocalTime().toString("MM-dd HH:mm:ss"); }
    static bool saveCheck(const QString& folder, bool pass = true) {
        const auto r = Acceptance::checkSession(folder);
        return Acceptance::save(r) && (r.failures() == 0) == pass;
    }
    static QString rowText(const CaptureSessionsPanel& panel, const QString& folder) {
        QStringList cells;
        for (auto column : {CaptureSessionsPanel::DateTimeColumn, CaptureSessionsPanel::CheckColumn, CaptureSessionsPanel::ZipColumn,
                            CaptureSessionsPanel::UploadColumn, CaptureSessionsPanel::ActionColumn})
            cells << panel.cellText(folder, column);
        return cells.join(" | ");
    }
    static bool uploadAndWait(CaptureSessionsPanel& panel, const QString& folder) {
        QSignalSpy done(&panel, &CaptureSessionsPanel::uploadFinished);
        if (!panel.upload(folder) || !done.wait(30000)) return false;
        return done.first().at(1).toBool();
    }
    // A TRC volume whose ZIP stays large (random data bytes): several upload parts.
    static QByteArray noisyTrc(int records, quint32 seed) {
        QRandomGenerator random(seed);
        QByteArray out = trcHeader();
        for (int i = 1; i <= records; ++i) {
            QByteArrayList bytes;
            for (int k = 0; k < 8; ++k) bytes << QByteArray::number(random.bounded(256), 16).rightJustified(2, '0').toUpper();
            out += trcRecord(i, i * 0.1, "Rx         0123  8  " + bytes.join(' '));
        }
        return out;
    }
    static QStringList besideZips(const QString& folder) { // the session's files beside its folder
        const QString name = QFileInfo(folder).fileName();
        return QDir(QFileInfo(folder).absolutePath()).entryList({name + "*"}, QDir::Files, QDir::Name);
    }

private slots:
    // The panel: each row has its own ZIP (one session's ZIP is not another's), and a new session is
    // still checked when an earlier ZIP was winding down. Issue #4 7538044052: ZIPs are made by
    // Upload, so the ZIP stage of an Upload stands in for the former ZIP button.
    void acceptancePanelZipOwnership() {
        SessionsR2 r2;
        QTemporaryDir root; QVERIFY(root.isValid());
        const RootGuard guard(root.path());
        const QDateTime t0(QDate(2026, 12, 9), QTime(1, 0), QTimeZone::UTC);
        const QString a = makeCheckedSession(root.path(), sessionName(t0)), b = makeCheckedSession(root.path(), sessionName(t0.addSecs(60)));
        CaptureSessionsPanel panel;
        QSignalSpy checked(&panel, &CaptureSessionsPanel::checked), finished(&panel, &CaptureSessionsPanel::uploadFinished);
        QVERIFY(panel.checkFolder(a));
        QTRY_COMPARE_WITH_TIMEOUT(checked.count(), 1, 5000);
        QCOMPARE(panel.cellText(a, CaptureSessionsPanel::CheckColumn), QString("PASS")); // with the check, not one tick later
        QVERIFY(panel.uploadButton(a)->isEnabled());
        QVERIFY(panel.upload(a));
        QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 30000);
        QVERIFY2(finished.at(0).at(1).toBool(), qPrintable(panel.error(a)));
        QCOMPARE(panel.zipResult().acceptance, QString("current"));
        QCOMPARE(checked.count(), 1);
        QCOMPARE(rowText(panel, a), when(t0) + " | PASS | Done | Uploaded | Delete");
        QCOMPARE(rowText(panel, b), when(t0.addSecs(60)) + " | Not checked | \u2014 | \u2014 | Upload / Delete"); // a's ZIP is not b's
        QVERIFY(panel.checkFolder(b));
        QTRY_COMPARE_WITH_TIMEOUT(checked.count(), 2, 5000);
        QCOMPARE(rowText(panel, b), when(t0.addSecs(60)) + " | PASS | \u2014 | \u2014 | Upload / Delete");
        // A ZIP canceled by a new capture may still be winding down when that capture ends:
        // the new session's automatic check must not be skipped.
        const QString big = makeZipSession(root.path(), sessionName(t0.addSecs(120)));
        panel.refresh(); // a new folder on the disk
        const auto zipStage = [&] {
            const QString z = panel.cellText(big, CaptureSessionsPanel::ZipColumn);
            return z.startsWith("Packing") || z == QString("Verifying\u2026");
        };
        QVERIFY(panel.upload(big)); QTRY_VERIFY_WITH_TIMEOUT(zipStage(), 30000);
        CANConnection::CaptureControlState busy; busy.supported = busy.active = true;
        panel.observe(busy);
        CANConnection::CaptureControlState idle; idle.supported = true; idle.directory = a;
        panel.observe(idle);
        QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 2, 10000); QVERIFY(!finished.at(1).at(1).toBool());
        QVERIFY2(panel.error(big).contains("capture has priority"), qPrintable(panel.error(big)));
        QVERIFY(QDir(root.path()).entryList({"*.zip*"}, QDir::Files).filter(QFileInfo(big).fileName()).isEmpty()); // nothing half-made
        QCOMPARE(checked.count(), 3); // big's own check had finished before its ZIP was canceled
        panel.observe(idle);
        QTRY_COMPARE_WITH_TIMEOUT(checked.count(), 4, 5000);
        QCOMPARE(checked.at(3).at(0).toString(), a);
        panel.observe(idle); QTest::qWait(100); QCOMPARE(checked.count(), 4); // still once per session
        // Issue #4 audit 7488364927: live work the capture state does not show yet (an AFM run
        // starting, the pre-Start check) stops a ZIP at once and blocks new file work; a Trace-off
        // live session is never checked as a TRC session, while its busy state still applies.
        QVERIFY(panel.upload(big)); QTRY_VERIFY_WITH_TIMEOUT(zipStage(), 30000);
        panel.setLiveBusy(true);
        QVERIFY(panel.captureBusy());
        QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 3, 10000); QVERIFY(!finished.at(2).at(1).toBool());
        QTRY_VERIFY_WITH_TIMEOUT(!panel.working(), 10000);
        QVERIFY(!panel.checkFolder(b)); QVERIFY(!panel.upload(b)); QVERIFY(!panel.working());
        QVERIFY(!panel.uploadButton(b)->isEnabled()); QVERIFY(!panel.uploadButton(big)->isEnabled());
        CANConnection::CaptureControlState live; live.supported = live.active = live.liveInput = true; live.directory = b;
        panel.setLiveBusy(false);
        panel.observe(live, false);
        QVERIFY(panel.captureBusy()); // the live session itself is busy even though it is not checked
        QVERIFY(!panel.deleteButton(b)->isEnabled());
        live.active = false;
        panel.observe(live, false); QVERIFY(!panel.captureBusy());
        QTest::qWait(300); QCOMPARE(checked.count(), 4); // the Trace-off session was not checked
        idle.directory = b;
        panel.observe(idle); QTRY_COMPARE_WITH_TIMEOUT(checked.count(), 5, 5000); // a TRC session still is
        // Codex 7489070158: the only PCAN connection is removed right after its retirement was seen
        // busy. The main window then observes an empty state (no connection): busy clears at once
        // and an earlier session can be checked and uploaded again.
        panel.observe(busy); QVERIFY(panel.captureBusy()); QVERIFY(!panel.uploadButton(b)->isEnabled());
        panel.observe(CANConnection::CaptureControlState(), false);
        QVERIFY(!panel.captureBusy());
        QTest::qWait(100); QCOMPARE(checked.count(), 5); // nothing auto-checked without a connection
        QVERIFY(panel.checkFolder(a)); QTRY_COMPARE_WITH_TIMEOUT(checked.count(), 6, 5000);
        QTRY_VERIFY_WITH_TIMEOUT(panel.uploadButton(b)->isEnabled(), 5000); // file work allowed again
    }
    // Section 3: one row per session, rebuilt from the disk (so also after a restart), oldest first.
    void captureSessionsRestoreAfterRestart() {
        QTemporaryDir root; QVERIFY(root.isValid());
        const RootGuard guard(root.path());
        const QDateTime t0(QDate(2026, 12, 9), QTime(1, 10, 25), QTimeZone::UTC);
        const QString prefix = "20261207T130000000_cruise_";
        const QString uploaded = makeCheckedSession(root.path(), sessionName(t0));
        const QString interrupted = makeCheckedSession(root.path(), sessionName(t0.addSecs(60)));
        const QString failed = makeCheckedSession(root.path(), sessionName(t0.addSecs(120)));
        const QString unchecked = makeCheckedSession(root.path(), sessionName(t0.addSecs(180)));
        QVERIFY(QFile::rename(QDir(failed).filePath(prefix + "PCAN_USBBUS1_2.trc"), QDir(failed).filePath(prefix + "PCAN_USBBUS1_3.trc")));
        QVERIFY(saveCheck(uploaded)); QVERIFY(saveCheck(interrupted)); QVERIFY(saveCheck(failed, false));
        const auto zu = SessionZip::pack(uploaded), zi = SessionZip::pack(interrupted);
        QVERIFY2(zu.ok && zi.ok, qPrintable(zu.error + zi.error));
        const R2::Settings r2 = R2::Settings::load();
        R2::UploadState done; done.fileName = QFileInfo(zu.zipPath).fileName(); done.bytes = zu.zipBytes;
        done.endpoint = r2.endpoint; done.bucket = r2.bucket; done.completeSent = true; done.completedUtc = "2026-12-09T01:20:00Z";
        QVERIFY(done.save(zu.zipPath));
        R2::UploadState partial; partial.fileName = QFileInfo(zi.zipPath).fileName(); partial.bytes = 1000;
        partial.endpoint = r2.endpoint; partial.bucket = r2.bucket; partial.uploadId = "u1";
        partial.parts.insert(1, {1, "\"e1\"", 320});
        QVERIFY(partial.save(zi.zipPath));
        const QString half = QDir(root.path()).filePath(QFileInfo(unchecked).fileName() + ".zip.partial");
        writeFile(half, "PK\x03\x04 cut off"); // a crash while packing
        QVERIFY(QDir(root.path()).mkpath("notes")); writeFile(QDir(root.path()).filePath("readme.txt"), "x");
        QStringList before;
        {
            CaptureSessionsPanel panel;
            QCOMPARE(panel.sessions(), (QStringList{QDir::cleanPath(uploaded), QDir::cleanPath(interrupted), QDir::cleanPath(failed),
                                                    QDir::cleanPath(unchecked)}));
            QCOMPARE(rowText(panel, uploaded), when(t0) + " | PASS | Done | Uploaded | Delete");
            QCOMPARE(rowText(panel, interrupted), when(t0.addSecs(60)) + " | PASS | Done | Interrupted 32% | Resume Upload / Delete");
            const QString check = panel.cellText(failed, CaptureSessionsPanel::CheckColumn);
            QVERIFY2(check.startsWith("FAIL\n") && check.contains("Volume sequence"), qPrintable(check)); // the failed item itself
            QCOMPARE(panel.cellText(failed, CaptureSessionsPanel::ZipColumn), QString("\u2014"));
            QCOMPARE(panel.cellText(failed, CaptureSessionsPanel::UploadColumn), QString("\u2014"));
            QCOMPARE(panel.cellText(failed, CaptureSessionsPanel::ActionColumn), QString("Upload / Delete"));
            QCOMPARE(rowText(panel, unchecked), when(t0.addSecs(180)) + " | Not checked | \u2014 | \u2014 | Upload / Delete"); // .partial is never Done
            for (const QString& f : panel.sessions()) before << rowText(panel, f);
        }
        CaptureSessionsPanel restarted; // BlueV8 started again
        QStringList after;
        for (const QString& f : restarted.sessions()) after << rowText(restarted, f);
        QCOMPARE(after, before);
    }
    // Section 4: one click runs Check, ZIP and Upload. A PASS check is reused once its SHA-256 list
    // matches the files; files changed since are checked again.
    void captureSessionsUploadChain() {
        SessionsR2 r2;
        QTemporaryDir root; QVERIFY(root.isValid());
        const RootGuard guard(root.path());
        const QDateTime t0(QDate(2026, 12, 9), QTime(2, 0), QTimeZone::UTC);
        const QString s = makeCheckedSession(root.path(), sessionName(t0));
        QVERIFY(saveCheck(s));
        const QByteArray savedCheck = contents(QDir(s).filePath("acceptance.json"));
        CaptureSessionsPanel panel; QSignalSpy checked(&panel, &CaptureSessionsPanel::checked);
        QCOMPARE(rowText(panel, s), when(t0) + " | PASS | \u2014 | \u2014 | Upload / Delete");
        QSignalSpy done(&panel, &CaptureSessionsPanel::uploadFinished);
        panel.uploadButton(s)->click();
        QCOMPARE(panel.uploadButton(s)->text(), QString("Uploading")); QVERIFY(!panel.uploadButton(s)->isEnabled());
        QVERIFY(!panel.deleteButton(s)->isEnabled());
        QVERIFY(done.wait(30000)); QVERIFY2(done.first().at(1).toBool(), qPrintable(panel.error(s)));
        QCOMPARE(checked.count(), 0); // verified against its SHA-256 list, not checked again
        QCOMPARE(contents(QDir(s).filePath("acceptance.json")), savedCheck);
        QCOMPARE(rowText(panel, s), when(t0) + " | PASS | Done | Uploaded | Delete");
        const QString zip = QDir(root.path()).filePath(QFileInfo(s).fileName() + ".zip");
        QCOMPARE(panel.zipResult().zipPath, zip); QCOMPARE(panel.zipResult().acceptance, QString("current"));
        bool ok = false; const auto state = R2::UploadState::load(zip, &ok);
        QVERIFY(ok && !state.completedUtc.isEmpty());
        QCOMPARE(r2.s3.objects.value(state.key).data, contents(zip));
        // Same size, other bytes since the check: the SHA-256 list no longer matches, so it is checked again.
        const QString t = makeCheckedSession(root.path(), sessionName(t0.addSecs(60)));
        QVERIFY(saveCheck(t));
        const QString volume = QDir(t).filePath("20261207T130000000_cruise_PCAN_USBBUS1_1.trc");
        QByteArray bytes = contents(volume);
        const int at = bytes.lastIndexOf("77"); QVERIFY(at > 0); bytes.replace(at, 2, "78");
        writeFile(volume, bytes);
        panel.refresh();
        QVERIFY2(uploadAndWait(panel, t), qPrintable(panel.error(t)));
        QCOMPARE(checked.count(), 1); QCOMPARE(checked.at(0).at(0).toString(), t);
        bool found = false;
        for (const auto& e : panel.zipResult().entries)
            if (e.name == QFileInfo(volume).fileName()) found = e.sha256 == sha(volume).toHex();
        QVERIFY(found); // the ZIP holds the bytes checked now
        QCOMPARE(rowText(panel, t), when(t0.addSecs(60)) + " | PASS | Done | Uploaded | Delete");
    }
    // Issue #21 audit: with the built-in key still locked, Upload asks the password and waits for it. The
    // window outlives the question; Cancel ends this Upload and says why, the password lets it go on.
    void captureSessionsUploadAsksForThePassword() {
#ifndef Q_OS_WIN
        QSKIP("only the Windows build carries credentials");
#else
        SessionsR2 r2;
        r2.store.clear(); // no R2 key of the operator's own
        // unit_tests/d2/tst_r2.cpp, sealedCredentialsUnlock: made-up values sealed with this made-up password.
        BuiltInCredentials::setSealedForTest(QByteArray::fromHex("29f30929a1c1ef89bc2e38be3d6ec43fe4996865443d8b229a478ffd8e1ba4bbf50c855bde4182ba84b5a3ec0e0ecf67d2a81c8c1335a7fb341378e6be0f4e5efd0663a135e3a3d961dd9abbab0aaa99f0d69a400f59d069830a8ba4cd0e7b07d8704d091494aabd45ca00651c90c652a8819e65f46caa45"));
        const auto cleanup = qScopeGuard([] { BuiltInCredentials::setSealedForTest({}); });
        QTemporaryDir root; QVERIFY(root.isValid());
        const RootGuard guard(root.path());
        const QString s = makeCheckedSession(root.path(), sessionName(QDateTime(QDate(2026, 12, 15), QTime(2, 0), QTimeZone::UTC)));
        QVERIFY(saveCheck(s));
        CaptureSessionsPanel panel;
        QSignalSpy done(&panel, &CaptureSessionsPanel::uploadFinished);
        const auto window = [] { return qobject_cast<BuiltInUnlockDialog*>(QApplication::activeModalWidget()); };

        panel.uploadButton(s)->click();
        QTRY_VERIFY_WITH_TIMEOUT(window(), 30000);
        QPointer<BuiltInUnlockDialog> dialog = window();
        panel.observe({}); // the main window's tick does not end the waiting Upload
        QTest::qWait(50);
        QVERIFY(dialog && dialog->isVisible() && done.isEmpty() && panel.uploadDialog());
        dialog->reject();
        QCOMPARE(done.count(), 1); QVERIFY(!done.first().at(1).toBool());
        QVERIFY2(panel.error(s).contains("password was not entered"), qPrintable(panel.error(s)));
        QTRY_VERIFY(!dialog);

        done.clear();
        panel.uploadButton(s)->click();
        QTRY_VERIFY_WITH_TIMEOUT(window(), 30000);
        dialog = window();
        dialog->findChild<QLineEdit*>("builtInPassword")->setText(QStringLiteral("correct horse battery staple 测试"));
        dialog->findChild<QPushButton*>("builtInUnlockButton")->click();
        QVERIFY(!BuiltInCredentials::locked());
        QVERIFY(panel.uploadDialog() && panel.uploadDialog()->running()); // sent with the built-in key
        QVERIFY(done.count() || done.wait(30000)); // the fake R2 knows other keys: how it ends is not the point here
#endif
    }
    // Section 4: a failed or interrupted check is made again; a FAIL stops the Upload with its error.
    void captureSessionsRecheckAfterFail() {
        SessionsR2 r2;
        QTemporaryDir root; QVERIFY(root.isValid());
        const RootGuard guard(root.path());
        const QDateTime t0(QDate(2026, 12, 9), QTime(3, 0), QTimeZone::UTC);
        const QString prefix = "20261207T130000000_cruise_";
        const QString s = makeCheckedSession(root.path(), sessionName(t0));
        const QString two = QDir(s).filePath(prefix + "PCAN_USBBUS1_2.trc"), three = QDir(s).filePath(prefix + "PCAN_USBBUS1_3.trc");
        QVERIFY(QFile::rename(two, three));
        QVERIFY(saveCheck(s, false));
        CaptureSessionsPanel panel; QSignalSpy checked(&panel, &CaptureSessionsPanel::checked);
        // savvycan-cap#7 ("检测错误的行 也可以上传，不要禁止上传，方便排错"): Upload checks it again (not taken
        // from the saved FAIL) and uploads it although it FAILs; its ZIP holds the check with its problems.
        QVERIFY(uploadAndWait(panel, s));
        QCOMPARE(checked.count(), 1);
        const QString check = panel.cellText(s, CaptureSessionsPanel::CheckColumn);
        QVERIFY2(check.startsWith("FAIL\n") && check.contains("Volume sequence"), qPrintable(check));
        QCOMPARE(panel.cellText(s, CaptureSessionsPanel::ZipColumn), QString("Done"));
        QCOMPARE(panel.cellText(s, CaptureSessionsPanel::UploadColumn), QString("Uploaded"));
        QVERIFY(panel.error(s).isEmpty());
        QCOMPARE(panel.zipResult().acceptance, QString("current"));
        const QString detail = panel.zipResult().acceptanceDetail;
        QVERIFY2(detail.contains(" problem(s)") && !detail.contains(": 0 problem(s)"), qPrintable(detail));
        // A FAIL repaired by the operator is checked again at its Upload and passes.
        const QString f = makeCheckedSession(root.path(), sessionName(t0.addSecs(30)));
        const QString fTwo = QDir(f).filePath(prefix + "PCAN_USBBUS1_2.trc"), fThree = QDir(f).filePath(prefix + "PCAN_USBBUS1_3.trc");
        QVERIFY(QFile::rename(fTwo, fThree));
        QVERIFY(saveCheck(f, false));
        QVERIFY(QFile::rename(fThree, fTwo)); // repaired
        panel.refresh();
        QVERIFY(panel.cellText(f, CaptureSessionsPanel::CheckColumn).startsWith("FAIL"));
        QVERIFY(uploadAndWait(panel, f));
        QCOMPARE(checked.count(), 2);
        QCOMPARE(rowText(panel, f), when(t0.addSecs(30)) + " | PASS | Done | Uploaded | Delete");
        QVERIFY(panel.error(f).isEmpty());
        // An interrupted check (canceled) counts as not checked and is made again.
        const QString u = makeCheckedSession(root.path(), sessionName(t0.addSecs(60)));
        QVERIFY(saveCheck(u));
        auto o = QJsonDocument::fromJson(contents(QDir(u).filePath("acceptance.json"))).object();
        o["canceled"] = true;
        writeFile(QDir(u).filePath("acceptance.json"), QJsonDocument(o).toJson());
        panel.refresh();
        QCOMPARE(panel.cellText(u, CaptureSessionsPanel::CheckColumn), QString("Not checked"));
        QVERIFY(uploadAndWait(panel, u));
        QCOMPARE(checked.count(), 3); QCOMPARE(checked.at(2).at(0).toString(), u);
        QCOMPARE(rowText(panel, u), when(t0.addSecs(60)) + " | PASS | Done | Uploaded | Delete");
    }
    // Issue #18 7586310248 c: a TRC volume whose last line was cut off (a power loss, a forced end) does not
    // stop the Upload: that line is left out of the check and the ZIP; the original file is only read.
    void captureSessionsCutTraceTail() {
        SessionsR2 r2;
        QTemporaryDir root; QVERIFY(root.isValid());
        const RootGuard guard(root.path());
        const QDateTime t0(QDate(2026, 12, 9), QTime(3, 30), QTimeZone::UTC);
        const QString prefix = "20261207T130000000_cruise_";
        const QString s = makeCheckedSession(root.path(), sessionName(t0));
        const QString two = QDir(s).filePath(prefix + "PCAN_USBBUS1_2.trc");
        const QByteArray whole = contents(two), cut = trcRecord(2, 1.0).left(20); // no line end
        writeFile(two, whole + cut);
        const auto report = Acceptance::checkSession(s);
        QCOMPARE(report.failures(), 0);
        QCOMPARE(row(report, "Files readable and ended")->mark, Acceptance::Mark::Unknown);
        QVERIFY2(row(report, "Files readable and ended")->detail.contains("PCAN_USBBUS1_2.trc (20 bytes)"),
                 qPrintable(row(report, "Files readable and ended")->detail));
        QCOMPARE(report.trace.volumes.at(1).cutBytes, qint64(20)); QCOMPARE(report.trace.totalRecords(), qint64(3));
        CaptureSessionsPanel panel;
        QVERIFY2(uploadAndWait(panel, s), qPrintable(panel.error(s)));
        QCOMPARE(rowText(panel, s), when(t0) + " | PASS | Done | Uploaded | Delete");
        QCOMPARE(contents(two), whole + cut);
        const QByteArray bytes = contents(QDir(root.path()).filePath(QFileInfo(s).fileName() + ".zip"));
        mz_zip_archive zip; mz_zip_zero_struct(&zip);
        QVERIFY(mz_zip_reader_init_mem(&zip, bytes.constData(), size_t(bytes.size()), 0));
        const auto extract = [&zip](const QByteArray& name) {
            size_t size = 0; void* data = mz_zip_reader_extract_file_to_heap(&zip, name.constData(), &size, 0);
            const QByteArray out = data ? QByteArray(static_cast<const char*>(data), qsizetype(size)) : QByteArray();
            mz_free(data); return out;
        };
        QCOMPARE(extract((prefix + "PCAN_USBBUS1_2.trc").toUtf8()), whole);
        const auto manifest = QJsonDocument::fromJson(extract("manifest.json")).object();
        mz_zip_reader_end(&zip);
        QCOMPARE(manifest["acceptance"].toObject()["status"].toString(), QString("current"));
        qint64 leftOut = -1;
        for (const auto& f : manifest["files"].toArray())
            if (f.toObject()["name"].toString() == prefix + "PCAN_USBBUS1_2.trc") leftOut = f.toObject()["cut_off_bytes_left_out"].toInteger(-1);
        QCOMPARE(leftOut, qint64(20));
    }
    // Sections 4 and 5: a .zip.partial left by a crash is never Done and is packed again; a valid ZIP
    // of the session as it is now is reused; one that no longer matches is replaced. One ZIP per session.
    void captureSessionsRepackPartial() {
        SessionsR2 r2;
        QTemporaryDir root; QVERIFY(root.isValid());
        const RootGuard guard(root.path());
        const QDateTime t0(QDate(2026, 12, 9), QTime(4, 0), QTimeZone::UTC);
        const QString s = makeCheckedSession(root.path(), sessionName(t0));
        QVERIFY(saveCheck(s));
        const QString name = QFileInfo(s).fileName();
        writeFile(QDir(root.path()).filePath(name + ".zip.partial"), "PK\x03\x04 cut off");
        CaptureSessionsPanel panel;
        QCOMPARE(panel.cellText(s, CaptureSessionsPanel::ZipColumn), QString("\u2014"));
        QVERIFY2(uploadAndWait(panel, s), qPrintable(panel.error(s)));
        QCOMPARE(besideZips(s), (QStringList{name + ".zip", name + ".zip.r2upload.json"}));
        QVERIFY(SessionZip::verify(QDir(root.path()).filePath(name + ".zip")));
        // A finished ZIP that verifies and holds the session as it is now: reused as it is.
        const QString t = makeCheckedSession(root.path(), sessionName(t0.addSecs(60)));
        QVERIFY(saveCheck(t));
        const auto packed = SessionZip::pack(t); QVERIFY2(packed.ok, qPrintable(packed.error));
        const QByteArray zipBytes = contents(packed.zipPath);
        const QDateTime modified = QFileInfo(packed.zipPath).lastModified();
        panel.refresh();
        QCOMPARE(panel.cellText(t, CaptureSessionsPanel::ZipColumn), QString("Done"));
        QVERIFY2(uploadAndWait(panel, t), qPrintable(panel.error(t)));
        QCOMPARE(contents(packed.zipPath), zipBytes); QCOMPARE(QFileInfo(packed.zipPath).lastModified(), modified);
        QCOMPARE(besideZips(t), (QStringList{QFileInfo(t).fileName() + ".zip", QFileInfo(t).fileName() + ".zip.r2upload.json"}));
        // A ZIP made before a record was added, and a broken second one: packed again, one ZIP left.
        const QString u = makeCheckedSession(root.path(), sessionName(t0.addSecs(120)));
        QVERIFY(saveCheck(u));
        const QString uName = QFileInfo(u).fileName();
        QVERIFY(SessionZip::pack(u).ok);
        writeFile(QDir(u).filePath("events.txt"), "note added after the ZIP\n");
        writeFile(QDir(root.path()).filePath(uName + "_2.zip"), "not a ZIP");
        panel.refresh();
        QVERIFY2(uploadAndWait(panel, u), qPrintable(panel.error(u)));
        QCOMPARE(besideZips(u), (QStringList{uName + ".zip", uName + ".zip.r2upload.json"}));
        QStringList names; for (const auto& e : panel.zipResult().entries) names << e.name;
        QVERIFY(names.contains("events.txt"));
        QCOMPARE(rowText(panel, u), when(t0.addSecs(120)) + " | PASS | Done | Uploaded | Delete");
    }
    // Section 6: an interrupted upload keeps its ZIP and record; Resume Upload sends only the parts
    // R2 does not have, and the ZIP is never packed again. A capture pauses it; Stop continues it.
    void captureSessionsResumeUpload() {
        const qint64 part = 64 * 1024;
        SessionsR2 r2(part);
        QTemporaryDir root; QVERIFY(root.isValid());
        const RootGuard guard(root.path());
        const QDateTime t0(QDate(2026, 12, 9), QTime(5, 0), QTimeZone::UTC);
        const QString prefix = "20261207T130000000_cruise_";
        const QString a = makeCheckedSession(root.path(), sessionName(t0)), b = makeCheckedSession(root.path(), sessionName(t0.addSecs(60)));
        for (const QString& f : {a, b}) {
            writeFile(QDir(f).filePath(prefix + "PCAN_USBBUS1_1.trc"), noisyTrc(40000, f == a ? 1 : 2));
            QVERIFY(saveCheck(f));
        }
        const auto stallFromPart3 = [](const FakeS3::Request& r) {
            return r.kind == "PART" && r.part >= 3 ? FakeS3::Fault{FakeS3::FaultKind::Stall} : FakeS3::Fault{};
        };
        const auto sentParts = [&r2](const QString& key) {
            QList<int> parts;
            for (const auto& line : r2.s3.log)
                if (line.startsWith("PART " + key.toUtf8() + ' ')) parts << line.mid(line.lastIndexOf(' ') + 1).toInt();
            std::sort(parts.begin(), parts.end());
            return parts;
        };
        const QRegularExpression percent("^\\d+%$");
        // a: a capture starts while it is uploaded (the main window pauses uploads), then stops.
        const QString zipA = QDir(root.path()).filePath(QFileInfo(a).fileName() + ".zip");
        {
            r2.s3.fault = stallFromPart3;
            CaptureSessionsPanel panel; QSignalSpy done(&panel, &CaptureSessionsPanel::uploadFinished);
            QVERIFY(panel.upload(a));
            QTRY_VERIFY2_WITH_TIMEOUT(R2::UploadState::load(zipA).parts.size() == 2,
                                      qPrintable(rowText(panel, a) + " | " + panel.error(a) + " | " + r2.s3.log.join(',')), 30000);
            QTRY_VERIFY_WITH_TIMEOUT(percent.match(panel.cellText(a, CaptureSessionsPanel::UploadColumn)).hasMatch(), 5000);
            QCOMPARE(panel.cellText(a, CaptureSessionsPanel::ActionColumn), QString("Uploading / Delete"));
            R2UploadDialog::setCaptureBusy(true);
            QTRY_VERIFY_WITH_TIMEOUT(panel.cellText(a, CaptureSessionsPanel::UploadColumn).startsWith("Interrupted "), 10000);
            QCOMPARE(panel.cellText(a, CaptureSessionsPanel::ActionColumn), QString("Uploading / Delete")); // waits for Stop
            QCOMPARE(done.count(), 0);
            const QByteArray zipBytes = contents(zipA);
            const auto kept = R2::UploadState::load(zipA);
            r2.s3.fault = {}; r2.s3.log.clear();
            R2UploadDialog::setCaptureBusy(false);
            QVERIFY(done.wait(30000)); QVERIFY2(done.first().at(1).toBool(), qPrintable(panel.error(a)));
            QCOMPARE(r2.s3.count("CREATE"), 0);
            const int parts = int((zipBytes.size() + part - 1) / part); QVERIFY2(parts >= 5, qPrintable(QString::number(parts)));
            QList<int> missing; for (int n = 3; n <= parts; ++n) missing << n;
            QCOMPARE(sentParts(kept.key), missing);
            QCOMPARE(contents(zipA), zipBytes);
            QCOMPARE(r2.s3.objects.value(kept.key).data, zipBytes);
            QCOMPARE(rowText(panel, a), when(t0) + " | PASS | Done | Uploaded | Delete");
        }
        // b: BlueV8 is closed while it is uploaded; started again, the row offers Resume Upload.
        const QString zipB = QDir(root.path()).filePath(QFileInfo(b).fileName() + ".zip");
        {
            r2.s3.fault = stallFromPart3;
            CaptureSessionsPanel panel;
            QVERIFY(panel.upload(b));
            QTRY_VERIFY2_WITH_TIMEOUT(R2::UploadState::load(zipB).parts.size() == 2,
                                      qPrintable(rowText(panel, b) + " | " + panel.error(b) + " | " + r2.s3.log.join(',')), 30000);
        }
        QTRY_VERIFY_WITH_TIMEOUT(R2UploadDialog::networkBusyReason(nullptr).isEmpty(), 10000);
        bool ok = false; const auto kept = R2::UploadState::load(zipB, &ok);
        QVERIFY(ok && !kept.uploadId.isEmpty()); QCOMPARE(kept.parts.keys(), (QList<int>{1, 2}));
        const QByteArray zipBytes = contents(zipB);
        r2.s3.fault = {}; r2.s3.log.clear();
        CaptureSessionsPanel panel; QSignalSpy checked(&panel, &CaptureSessionsPanel::checked);
        const int shown = int(qMin<qint64>(1000, (kept.parts[1].bytes + kept.parts[2].bytes) * 1000 / kept.bytes)) / 10;
        QCOMPARE(rowText(panel, b), when(t0.addSecs(60)) + QString(" | PASS | Done | Interrupted %1% | Resume Upload / Delete").arg(shown));
        QSignalSpy done(&panel, &CaptureSessionsPanel::uploadFinished);
        panel.uploadButton(b)->click();
        QCOMPARE(panel.uploadButton(b)->text(), QString("Uploading"));
        QVERIFY(done.wait(30000)); QVERIFY2(done.first().at(1).toBool(), qPrintable(panel.error(b)));
        QCOMPARE(checked.count(), 0);
        QCOMPARE(contents(zipB), zipBytes); // resumed, never packed again
        QCOMPARE(besideZips(b), (QStringList{QFileInfo(b).fileName() + ".zip", QFileInfo(b).fileName() + ".zip.r2upload.json"}));
        QCOMPARE(r2.s3.count("CREATE"), 0); QVERIFY(r2.s3.count("LIST") >= 1);
        const int parts = int((zipBytes.size() + part - 1) / part);
        QList<int> missing; for (int n = 3; n <= parts; ++n) missing << n;
        QCOMPARE(sentParts(kept.key), missing);
        QCOMPARE(r2.s3.objects.value(kept.key).data, zipBytes);
        QCOMPARE(rowText(panel, b), when(t0.addSecs(60)) + " | PASS | Done | Uploaded | Delete");
    }
    // Issue #19 item 4: the ZIP of an interrupted upload is whole, but the session's files changed
    // since it was packed (a valid record rewritten). Resume does not upload it as the session: it
    // and its record are kept as they were, the session is packed again as _2 and that is uploaded;
    // Uploaded then stands for the files as they are now.
    void captureSessionsStaleResumeKept() {
        const qint64 part = 64 * 1024;
        SessionsR2 r2(part);
        QTemporaryDir root; QVERIFY(root.isValid());
        const RootGuard guard(root.path());
        const QDateTime t0(QDate(2026, 12, 11), QTime(6, 0), QTimeZone::UTC);
        const QString prefix = "20261207T130000000_cruise_"; // makeCheckedSession's Trace prefix
        const QString c = makeCheckedSession(root.path(), sessionName(t0));
        const QString trc = QDir(c).filePath(prefix + "PCAN_USBBUS1_1.trc");
        writeFile(trc, noisyTrc(40000, 1));
        QVERIFY(saveCheck(c));
        const QString name = QFileInfo(c).fileName();
        const QString zip = QDir(root.path()).filePath(name + ".zip"), zip2 = QDir(root.path()).filePath(name + "_2.zip");
        {
            r2.s3.fault = [](const FakeS3::Request& r) {
                return r.kind == "PART" && r.part >= 3 ? FakeS3::Fault{FakeS3::FaultKind::Stall} : FakeS3::Fault{};
            };
            CaptureSessionsPanel panel;
            QVERIFY(panel.upload(c));
            QTRY_VERIFY2_WITH_TIMEOUT(R2::UploadState::load(zip).parts.size() == 2,
                                      qPrintable(rowText(panel, c) + " | " + panel.error(c) + " | " + r2.s3.log.join(',')), 30000);
        }
        QTRY_VERIFY_WITH_TIMEOUT(R2UploadDialog::networkBusyReason(nullptr).isEmpty(), 10000);
        const QByteArray oldZip = contents(zip), oldRecord = contents(R2::UploadState::pathFor(zip));
        const auto old = R2::UploadState::load(zip);
        QVERIFY(!old.uploadId.isEmpty());
        writeFile(trc, noisyTrc(40000, 7)); // a valid TRC, other content: the check passes again
        r2.s3.fault = {}; r2.s3.log.clear();
        CaptureSessionsPanel panel; QSignalSpy done(&panel, &CaptureSessionsPanel::uploadFinished);
        panel.uploadButton(c)->click();
        QVERIFY(done.wait(60000)); QVERIFY2(done.first().at(1).toBool(), qPrintable(panel.error(c)));
        QCOMPARE(contents(zip), oldZip); QCOMPARE(contents(R2::UploadState::pathFor(zip)), oldRecord); // kept as they were
        QVERIFY(SessionZip::isFinalZip(zip2));
        QList<SessionZip::Entry> entries; QString why;
        QVERIFY2(SessionZip::verify(zip2, &why, &entries), qPrintable(why));
        bool found = false;
        for (const auto& e : entries)
            if (e.name == QFileInfo(trc).fileName()) { found = true; QCOMPARE(e.sha256, R2::SigV4::sha256Hex(contents(trc))); }
        QVERIFY(found);
        const auto now = R2::UploadState::load(zip2);
        QVERIFY(!now.completedUtc.isEmpty());
        QCOMPARE(r2.s3.objects.value(now.key).data, contents(zip2));
        QVERIFY(!r2.s3.objects.contains(old.key)); // the old ZIP's upload was not continued
        QCOMPARE(rowText(panel, c), when(t0) + " | PASS | Done | Uploaded | Delete");
        const QString log = QString::fromUtf8(contents(QDir(root.path()).filePath("capture-sessions.log")));
        QVERIFY2(log.contains(" INFO " + name + " " + name + ".zip: the ZIP of an unfinished upload does not hold the session files"),
                 qPrintable(log));
    }
    // Issue #19 round 2 (P2-6): an upload paused for a capture continues after Stop through the same
    // check as Upload: the session files unchanged, the same ZIP's upload continues (its parts kept);
    // changed meanwhile (a record restored), the session is packed again and that ZIP is uploaded.
    void captureSessionsResumeAfterCaptureChecks() {
        const qint64 part = 64 * 1024;
        for (const bool change : {false, true}) {
            SessionsR2 r2(part);
            QTemporaryDir root; QVERIFY(root.isValid());
            const RootGuard guard(root.path());
            const QDateTime t0(QDate(2026, 12, 11), QTime(change ? 8 : 7, 0), QTimeZone::UTC);
            const QString c = makeCheckedSession(root.path(), sessionName(t0));
            const QString trc = QDir(c).filePath("20261207T130000000_cruise_PCAN_USBBUS1_1.trc");
            writeFile(trc, noisyTrc(40000, 1));
            QVERIFY(saveCheck(c));
            const QString name = QFileInfo(c).fileName();
            const QString zip = QDir(root.path()).filePath(name + ".zip"), zip2 = QDir(root.path()).filePath(name + "_2.zip");
            r2.s3.fault = [](const FakeS3::Request& r) {
                return r.kind == "PART" && r.part >= 3 ? FakeS3::Fault{FakeS3::FaultKind::Stall} : FakeS3::Fault{};
            };
            CaptureSessionsPanel panel; QSignalSpy done(&panel, &CaptureSessionsPanel::uploadFinished);
            const auto idle = qScopeGuard([&] { R2UploadDialog::setCaptureBusy(false); });
            QVERIFY(panel.upload(c));
            QTRY_VERIFY_WITH_TIMEOUT(R2::UploadState::load(zip).parts.size() == 2, 30000);
            panel.setLiveBusy(true); R2UploadDialog::setCaptureBusy(true); // a capture begins: paused
            QTRY_VERIFY_WITH_TIMEOUT(panel.uploadDialog() && panel.uploadDialog()->pausedForCapture() &&
                                     !panel.uploadDialog()->running(), 30000);
            const QString key = R2::UploadState::load(zip).key;
            if (change) writeFile(trc, noisyTrc(40000, 7)); // a valid TRC, other content
            r2.s3.fault = {};
            R2UploadDialog::setCaptureBusy(false); panel.setLiveBusy(false); // Stop
            QVERIFY(done.wait(60000)); QVERIFY2(done.first().at(1).toBool(), qPrintable(panel.error(c)));
            if (!change) {
                QVERIFY(!QFileInfo::exists(zip2));
                QVERIFY(!R2::UploadState::load(zip).completedUtc.isEmpty());
                QCOMPARE(r2.s3.objects.value(key).data, contents(zip));
            } else {
                QVERIFY(SessionZip::isFinalZip(zip2));
                const auto now = R2::UploadState::load(zip2);
                QVERIFY(!now.completedUtc.isEmpty());
                QCOMPARE(r2.s3.objects.value(now.key).data, contents(zip2));
                QVERIFY(!r2.s3.objects.contains(key)); // the stale ZIP's upload was not continued
                QVERIFY(R2::UploadState::load(zip).completedUtc.isEmpty());
            }
        }
    }
    // 7539704374: a ZIP whose upload was interrupted and that no longer verifies (cut short since)
    // is packed and uploaded again; capture-sessions.log in the capture folder says which ZIP was
    // dropped and why, as it does for a broken or outdated finished ZIP and a .zip.partial.
    void captureSessionsLogsDroppedZip() {
        const qint64 part = 64 * 1024;
        SessionsR2 r2(part);
        QTemporaryDir root; QVERIFY(root.isValid());
        const RootGuard guard(root.path());
        const QDateTime t0(QDate(2026, 12, 9), QTime(7, 0), QTimeZone::UTC);
        const QString s = makeCheckedSession(root.path(), sessionName(t0));
        writeFile(QDir(s).filePath("20261207T130000000_cruise_PCAN_USBBUS1_1.trc"), noisyTrc(40000, 3));
        QVERIFY(saveCheck(s));
        const QString name = QFileInfo(s).fileName();
        const QString zip = QDir(root.path()).filePath(name + ".zip");
        const QString logPath = QDir(root.path()).filePath("capture-sessions.log");
        const auto logLines = [&logPath] { return QString::fromUtf8(contents(logPath)).split('\n', Qt::SkipEmptyParts); };
        r2.s3.fault = [](const FakeS3::Request& r) {
            return r.kind == "PART" && r.part >= 3 ? FakeS3::Fault{FakeS3::FaultKind::Stall} : FakeS3::Fault{};
        };
        {
            CaptureSessionsPanel panel;
            QVERIFY(panel.upload(s));
            QTRY_VERIFY2_WITH_TIMEOUT(R2::UploadState::load(zip).parts.size() == 2, qPrintable(panel.error(s)), 30000);
        }
        QTRY_VERIFY_WITH_TIMEOUT(R2UploadDialog::networkBusyReason(nullptr).isEmpty(), 10000);
        const auto kept = R2::UploadState::load(zip);
        QVERIFY(!kept.uploadId.isEmpty());
        QVERIFY(!QFileInfo::exists(logPath));
        const QByteArray zipBytes = contents(zip);
        writeFile(zip, zipBytes.left(zipBytes.size() / 2)); // cut short after the upload stopped
        r2.s3.fault = {}; r2.s3.log.clear();
        CaptureSessionsPanel panel;
        QCOMPARE(panel.cellText(s, CaptureSessionsPanel::ActionColumn), QString("Resume Upload / Delete"));
        QVERIFY2(uploadAndWait(panel, s), qPrintable(panel.error(s)));
        QCOMPARE(besideZips(s), (QStringList{name + ".zip", name + ".zip.r2upload.json"}));
        QVERIFY(SessionZip::verify(zip));
        QCOMPARE(r2.s3.count("CREATE"), 1); // the new ZIP is a new upload
        QCOMPARE(rowText(panel, s), when(t0) + " | PASS | Done | Uploaded | Delete");
        QStringList lines = logLines();
        QCOMPARE(lines.size(), 1);
        QVERIFY2(lines[0].contains(" ERROR " + name + " " + name + ".zip: the ZIP of an unfinished upload no longer verifies (") &&
                     lines[0].contains(kept.uploadId),
                 qPrintable(lines[0]));
        // A ZIP made before a record changed, a broken second one and a .zip.partial: logged in turn.
        const QString u = makeCheckedSession(root.path(), sessionName(t0.addSecs(60)));
        QVERIFY(saveCheck(u));
        const QString uName = QFileInfo(u).fileName();
        QVERIFY(SessionZip::pack(u).ok);
        writeFile(QDir(u).filePath("events.txt"), "note added after the ZIP\n");
        writeFile(QDir(root.path()).filePath(uName + "_2.zip"), "not a ZIP");
        writeFile(QDir(root.path()).filePath(uName + "_3.zip.partial"), "PK\x03\x04 cut off");
        panel.refresh();
        QVERIFY2(uploadAndWait(panel, u), qPrintable(panel.error(u)));
        QCOMPARE(besideZips(u), (QStringList{uName + ".zip", uName + ".zip.r2upload.json"}));
        lines = logLines();
        QCOMPARE(lines.size(), 4);
        QVERIFY2(lines[1].contains(" INFO " + uName + " " + uName + ".zip: it does not hold the session files as they are now"), qPrintable(lines[1]));
        QVERIFY2(lines[2].contains(" ERROR " + uName + " " + uName + "_2.zip: it does not verify ("), qPrintable(lines[2]));
        QVERIFY2(lines[3].contains(" INFO " + uName + " " + uName + "_3.zip.partial: left by an interrupted pack"), qPrintable(lines[3]));
    }
    // Section 6: Uploaded only after R2 has confirmed the object (HEAD: size and SHA-256).
    void captureSessionsUploadedOnlyAfterVerify() {
        SessionsR2 r2;
        QTemporaryDir root; QVERIFY(root.isValid());
        const RootGuard guard(root.path());
        const QDateTime t0(QDate(2026, 12, 9), QTime(6, 0), QTimeZone::UTC);
        const QString s = makeCheckedSession(root.path(), sessionName(t0));
        QVERIFY(saveCheck(s));
        // The bytes arrive, but the check of the object afterwards fails.
        r2.s3.fault = [&s3 = r2.s3](const FakeS3::Request& r) {
            return r.kind == "HEAD" && s3.objects.contains(r.key) ? FakeS3::Fault{FakeS3::FaultKind::Status, 500} : FakeS3::Fault{};
        };
        CaptureSessionsPanel panel;
        QVERIFY(!uploadAndWait(panel, s));
        QCOMPARE(r2.s3.objects.size(), 1);
        const QString zip = QDir(root.path()).filePath(QFileInfo(s).fileName() + ".zip");
        bool ok = false; const auto state = R2::UploadState::load(zip, &ok);
        QVERIFY(ok && state.completeSent && state.completedUtc.isEmpty());
        const QString upload = panel.cellText(s, CaptureSessionsPanel::UploadColumn);
        QVERIFY2(upload.startsWith("Interrupted 100%\n"), qPrintable(upload)); // not Uploaded, with the reason
        QVERIFY(!panel.error(s).isEmpty());
        QCOMPARE(panel.cellText(s, CaptureSessionsPanel::ActionColumn), QString("Resume Upload / Delete"));
        // The check succeeds now: Uploaded, without sending the ZIP again.
        r2.s3.fault = {}; r2.s3.log.clear();
        QVERIFY2(uploadAndWait(panel, s), qPrintable(panel.error(s)));
        QCOMPARE(r2.s3.count("PUT"), 0); QCOMPARE(r2.s3.count("PART"), 0); QVERIFY(r2.s3.count("HEAD") >= 1);
        QCOMPARE(rowText(panel, s), when(t0) + " | PASS | Done | Uploaded | Delete");
        QVERIFY(panel.error(s).isEmpty());
    }
    // Issue #22 7781783595, 7783328597: Select All ticks every session not uploaded yet, Upload Selected
    // uploads the ticked ones, oldest first. One uploaded has no box; one whose check is FAIL is not
    // ticked by Select All.
    void captureSessionsUploadSelected() {
        SessionsR2 r2;
        QTemporaryDir root; QVERIFY(root.isValid());
        const RootGuard guard(root.path());
        const QDateTime t0(QDate(2026, 12, 16), QTime(2, 0), QTimeZone::UTC);
        const QString prefix = "20261207T130000000_cruise_";
        QStringList s;
        for (int i = 0; i < 4; ++i) s << makeCheckedSession(root.path(), sessionName(t0.addSecs(60 * i)));
        QVERIFY(saveCheck(s[0])); QVERIFY(saveCheck(s[3])); // s[2] is not checked yet
        QVERIFY(QFile::rename(QDir(s[1]).filePath(prefix + "PCAN_USBBUS1_2.trc"), QDir(s[1]).filePath(prefix + "PCAN_USBBUS1_3.trc")));
        QVERIFY(saveCheck(s[1], false));
        CaptureSessionsPanel panel;
        QVERIFY(uploadAndWait(panel, s[0]));
        const int before = int(r2.s3.objects.size());
        QSignalSpy done(&panel, &CaptureSessionsPanel::uploadFinished);
        auto* table = panel.findChild<QTableWidget*>("tblCaptureSessions"); QVERIFY(table);
        QCOMPARE(panel.uploadSelectedButton()->text(), QString("Upload Selected (0)"));
        QVERIFY(!panel.uploadSelectedButton()->isEnabled()); QVERIFY(panel.uploadSelectedText().isEmpty());
        QCOMPARE(panel.selectAllButton()->text(), QString("Select All"));
        panel.selectAllButton()->click();
        QVERIFY(!panel.selected(s[0])); QVERIFY(!panel.selected(s[1])); QVERIFY(panel.selected(s[2])); QVERIFY(panel.selected(s[3]));
        QCOMPARE(table->item(0, 0)->checkState(), Qt::Unchecked); // uploaded: a box for Delete Selected (#23 7803651042), not ticked by Select All
        QCOMPARE(table->item(1, 0)->checkState(), Qt::Unchecked); QCOMPARE(table->item(2, 0)->checkState(), Qt::Checked);
        QCOMPARE(panel.selectAllButton()->text(), QString("Select None"));
        panel.selectAllButton()->click(); QVERIFY(!panel.selected(s[2]) && !panel.selected(s[3]));
        table->item(2, 0)->setCheckState(Qt::Checked); QVERIFY(panel.selected(s[2])); // by its own box
        QCOMPARE(panel.uploadSelectedButton()->text(), QString("Upload Selected (1)"));
        panel.refresh(); QVERIFY(panel.selected(s[2])); // kept when the list is read again
        table->item(2, 0)->setCheckState(Qt::Unchecked); QVERIFY(!panel.selected(s[2]));
        panel.selectAllButton()->click();
        QCOMPARE(panel.uploadSelectedButton()->text(), QString("Upload Selected (2)"));
        panel.uploadSelectedButton()->click();
        QVERIFY(panel.uploadingSelected());
        QCOMPARE(panel.uploadSelectedButton()->text(), QString("Stop Upload"));
        QVERIFY(!panel.selectAllButton()->isEnabled()); QVERIFY(!(table->item(3, 0)->flags() & Qt::ItemIsUserCheckable));
        QCOMPARE(panel.uploadSelectedText(), QString("0 of 2 uploaded"));
        QTRY_VERIFY_WITH_TIMEOUT(!panel.uploadingSelected(), 60000);
        QCOMPARE(done.count(), 2);
        QCOMPARE(done.at(0).at(0).toString(), s[2]); QVERIFY(done.at(0).at(1).toBool());
        QCOMPARE(done.at(1).at(0).toString(), s[3]); QVERIFY(done.at(1).at(1).toBool());
        for (int i : {0, 2, 3}) QCOMPARE(rowText(panel, s[i]), when(t0.addSecs(60 * i)) + " | PASS | Done | Uploaded | Delete");
        QCOMPARE(panel.cellText(s[1], CaptureSessionsPanel::UploadColumn), QString("\u2014"));
        QVERIFY(besideZips(s[1]).isEmpty());
        QCOMPARE(int(r2.s3.objects.size()), before + 2);
        QCOMPARE(panel.uploadSelectedText(), QString("Done: 2 of 2 uploaded"));
        QCOMPARE(panel.uploadSelectedButton()->text(), QString("Upload Selected (0)"));
        QVERIFY(!panel.selectAllButton()->isEnabled()); // only the FAIL is left
        QVERIFY(table->item(1, 0)->flags() & Qt::ItemIsUserCheckable);
        // savvycan-cap#7: Hide FAIL rows hides it (not ticked while hidden); Select FAIL ticks it; it is
        // uploaded (checked again, FAIL, its ZIP holds the check).
        auto* hide = panel.hideFailedBox(); QVERIFY(hide && !hide->isChecked());
        QVERIFY(panel.selectFailedButton()->isEnabled());
        panel.setSelected(s[1], true); QVERIFY(panel.selected(s[1]));
        hide->setChecked(true);
        QVERIFY(table->isRowHidden(1)); QVERIFY(!table->isRowHidden(0) && !table->isRowHidden(2) && !table->isRowHidden(3));
        QVERIFY(!panel.selected(s[1])); // hiding unticks it: nothing hidden is uploaded
        QVERIFY(!panel.selectFailedButton()->isEnabled());
        panel.setSelected(s[1], true); QVERIFY(!panel.selected(s[1]));
        // Review L6: the Select menu's count of the day leaves the hidden row out.
        auto* days = panel.findChild<QMenu*>("menuSelectDay"); QVERIFY(days);
        emit days->aboutToShow();
        QCOMPARE(days->actions().size(), 1); QVERIFY2(days->actions().at(0)->text().endsWith(" (3)"), qPrintable(days->actions().at(0)->text()));
        hide->setChecked(false);
        QVERIFY(!table->isRowHidden(1));
        emit days->aboutToShow();
        QVERIFY2(days->actions().at(0)->text().endsWith(" (4)"), qPrintable(days->actions().at(0)->text()));
        // Review L6 (guard): Upload Selected never uploads a hidden row, even one still ticked (the rows
        // not redrawn yet when it was hidden).
        panel.setSelected(s[1], true); QVERIFY(panel.selected(s[1]));
        { const QSignalBlocker quiet(hide); hide->setChecked(true); }
        QVERIFY(panel.selected(s[1]));
        panel.uploadSelected();
        QVERIFY(!panel.uploadingSelected());
        QCOMPARE(done.count(), 2); QCOMPARE(int(r2.s3.objects.size()), before + 2);
        hide->setChecked(false);
        panel.setSelected(s[1], false);
        panel.selectFailedButton()->click();
        QVERIFY(panel.selected(s[1])); QVERIFY(!panel.selected(s[0]) && !panel.selected(s[2]) && !panel.selected(s[3]));
        QCOMPARE(panel.uploadSelectedButton()->text(), QString("Upload Selected (1)"));
        panel.uploadSelectedButton()->click();
        QTRY_VERIFY_WITH_TIMEOUT(!panel.uploadingSelected(), 60000);
        QCOMPARE(panel.uploadSelectedText(), QString("Done: 1 of 1 uploaded"));
        QVERIFY2(rowText(panel, s[1]).startsWith(when(t0.addSecs(60)) + " | FAIL\n"), qPrintable(rowText(panel, s[1])));
        QVERIFY(rowText(panel, s[1]).endsWith(" | Done | Uploaded | Delete"));
        QCOMPARE(int(r2.s3.objects.size()), before + 3);
        QVERIFY(!panel.selectFailedButton()->isEnabled()); // uploaded: nothing left to tick
        hide->setChecked(true);
        QVERIFY(table->isRowHidden(1));
    }
    // Issue #23 7803651042: the Capture Result window's menus. Select lists the days the sessions were
    // started (a folder it cannot read is left out) and ticks one day's sessions, uploaded or not; Delete
    // Selected asks once for all the ticked ones; one that cannot be deleted now keeps its tick and says
    // why in its row. Open Capture Folder opens the capture root.
    void captureResultMenus() {
        SessionsR2 r2;
        QTemporaryDir root; QVERIFY(root.isValid());
        const RootGuard guard(root.path());
        const QDateTime day1(QDate(2026, 12, 15), QTime(12, 0)), day2(QDate(2026, 12, 16), QTime(12, 0)); // local
        QStringList s;
        for (const QDateTime& t : {day1, day1.addSecs(60), day2, day2.addSecs(60)})
            s << makeCheckedSession(root.path(), sessionName(t.toUTC()));
        for (const QString& folder : s) QVERIFY(saveCheck(folder));
        QVERIFY(QDir(root.path()).mkdir("not a session"));
        CaptureSessionsPanel panel;
        QVERIFY(uploadAndWait(panel, s[0]));
        QCOMPARE(panel.days(), QList<QDate>({day1.date(), day2.date()}));
        auto* select = panel.findChild<QMenu*>("menuSelectDay"); QVERIFY(select);
        emit select->aboutToShow();
        QCOMPARE(select->actions().size(), 2);
        QCOMPARE(select->actions().at(0)->text(), QString("2026-12-15 (2)"));
        QCOMPARE(select->actions().at(1)->text(), QString("2026-12-16 (2)"));
        select->actions().at(1)->trigger();
        QVERIFY(!panel.selected(s[0]) && !panel.selected(s[1]) && panel.selected(s[2]) && panel.selected(s[3]));
        select->actions().at(0)->trigger(); // only that day's
        QVERIFY(panel.selected(s[0]) && panel.selected(s[1]) && !panel.selected(s[2]) && !panel.selected(s[3]));
        QCOMPARE(panel.uploadSelectedButton()->text(), QString("Upload Selected (1)")); // s[0] is uploaded

        QString asked;
        bool answer = false;
        CaptureSessionsPanel::answerForTest = [&](const QString& question) { asked = question; return answer; };
        auto reset = qScopeGuard([] { CaptureSessionsPanel::answerForTest = nullptr; CaptureSessionsPanel::openFolderForTest = nullptr; });
        auto* del = panel.findChild<QAction*>("actionDeleteSelected"); QVERIFY(del && del->isEnabled());
        del->trigger(); // No: nothing is deleted
        QVERIFY2(asked.startsWith("Delete these 2 capture sessions?\n\n"), qPrintable(asked));
        QVERIFY(asked.contains(day1.toString("yyyy-MM-dd HH:mm:ss")) && asked.contains(day1.addSecs(60).toString("yyyy-MM-dd HH:mm:ss")));
        QVERIFY(!asked.contains("2026-12-16"));
        QVERIFY(QDir(s[0]).exists() && QDir(s[1]).exists());
        answer = true;
        QCOMPARE(panel.deleteSelected(), 2);
        QVERIFY(!QDir(s[0]).exists() && !QDir(s[1]).exists() && QDir(s[2]).exists());
        QCOMPARE(panel.sessions().size(), 2);
        QCOMPARE(panel.days(), QList<QDate>({day2.date()}));
        QVERIFY(!del->isEnabled()); // nothing ticked

        // One being checked is not deleted: it stays ticked and its row says why; the other goes.
        panel.selectDay(day2.date());
        QVERIFY(panel.checkFolder(s[3]));
        QCOMPARE(panel.deleteSelected(), 1);
        QVERIFY(asked.contains("1 of the ticked sessions cannot be deleted now"));
        QVERIFY(!QDir(s[2]).exists() && QDir(s[3]).exists());
        QVERIFY(panel.selected(s[3]));
        QCOMPARE(panel.error(s[3]), QString("This session is being checked: delete it when the check has finished."));
        QTRY_VERIFY_WITH_TIMEOUT(!panel.working(), 30000);

        QString opened;
        CaptureSessionsPanel::openFolderForTest = [&opened](const QString& folder) { opened = folder; };
        auto* open = panel.findChild<QPushButton*>("btnOpenCaptureFolder"); QVERIFY(open);
        open->click();
        QCOMPARE(QDir::cleanPath(opened), QDir::cleanPath(root.path()));
        QVERIFY(panel.uploadMenu() && panel.uploadMenu()->title() == QString("Upload to R2"));
    }
    // A session whose upload fails keeps its error in its row and the next goes on; without an R2 key, which
    // every session would miss, Upload Selected ends at the first and says why.
    void captureSessionsUploadSelectedAfterFailure() {
        SessionsR2 r2;
        QTemporaryDir root; QVERIFY(root.isValid());
        const RootGuard guard(root.path());
        const QDateTime t0(QDate(2026, 12, 16), QTime(3, 0), QTimeZone::UTC);
        const QString prefix = "20261207T130000000_cruise_";
        QStringList s;
        for (int i = 0; i < 3; ++i) s << makeCheckedSession(root.path(), sessionName(t0.addSecs(60 * i)));
        QVERIFY(QFile::rename(QDir(s[0]).filePath(prefix + "PCAN_USBBUS1_2.trc"), QDir(s[0]).filePath(prefix + "PCAN_USBBUS1_3.trc")));
        const QString refused = QFileInfo(s[1]).fileName();
        r2.s3.fault = [refused](const FakeS3::Request& r) {
            return r.key.contains(refused) ? FakeS3::Fault{FakeS3::FaultKind::Status, 403, "AccessDenied"} : FakeS3::Fault{};
        };
        {
            CaptureSessionsPanel panel; QSignalSpy done(&panel, &CaptureSessionsPanel::uploadFinished);
            panel.selectAll(); panel.uploadSelectedButton()->click();
            QTRY_VERIFY_WITH_TIMEOUT(!panel.uploadingSelected(), 60000);
            QCOMPARE(done.count(), 3);
            QCOMPARE(panel.uploadSelectedText(), QString("Done: 2 of 3 uploaded, 1 failed (see its row)"));
            // savvycan-cap#7: a FAIL check does not stop its upload; its row says FAIL and why.
            QVERIFY(panel.cellText(s[0], CaptureSessionsPanel::CheckColumn).contains("Volume sequence"));
            QCOMPARE(panel.cellText(s[0], CaptureSessionsPanel::UploadColumn), QString("Uploaded"));
            QVERIFY(!panel.error(s[1]).isEmpty());
            QCOMPARE(panel.cellText(s[2], CaptureSessionsPanel::UploadColumn), QString("Uploaded"));
        }
        r2.s3.fault = {};
        r2.store.clear();
        const QString t = makeCheckedSession(root.path(), sessionName(t0.addSecs(300)));
        CaptureSessionsPanel panel; QSignalSpy done(&panel, &CaptureSessionsPanel::uploadFinished);
        panel.selectAll(); panel.uploadSelectedButton()->click();
        QTRY_VERIFY_WITH_TIMEOUT(!panel.uploadingSelected(), 60000);
        QCOMPARE(done.count(), 1); QCOMPARE(done.at(0).at(0).toString(), s[1]); // t was not tried
        QVERIFY(besideZips(t).isEmpty());
        QVERIFY2(panel.uploadSelectedText().startsWith("Stopped: 0 of 2 uploaded") && panel.uploadSelectedText().contains("key"),
                 qPrintable(panel.uploadSelectedText()));
    }
    // A capture comes first: nothing starts while it runs, the session just captured is checked before
    // the next upload, and one interrupted at its check goes on. Stop lets the running one finish.
    void captureSessionsUploadSelectedAndCapture() {
        SessionsR2 r2;
        QTemporaryDir root; QVERIFY(root.isValid());
        const RootGuard guard(root.path());
        const QDateTime t0(QDate(2026, 12, 16), QTime(4, 0), QTimeZone::UTC);
        QStringList s;
        for (int i = 0; i < 3; ++i) s << makeCheckedSession(root.path(), sessionName(t0.addSecs(60 * i)));
        const QString captured = makeCheckedSession(root.path(), sessionName(t0.addSecs(600)));
        CaptureSessionsPanel panel;
        QSignalSpy done(&panel, &CaptureSessionsPanel::uploadFinished), checked(&panel, &CaptureSessionsPanel::checked);
        const auto idle = qScopeGuard([&] { R2UploadDialog::setCaptureBusy(false); });
        CANConnection::CaptureControlState info;
        info.directory = captured; info.active = true;
        info.deviceReleased = info.diagnosticsComplete = info.namingComplete = false;
        R2UploadDialog::setCaptureBusy(true); panel.observe(info);
        panel.selectAll(); QVERIFY(!panel.selected(captured));
        panel.uploadSelectedButton()->click();
        QTest::qWait(700);
        QVERIFY(panel.uploadingSelected()); QVERIFY(!panel.working()); QCOMPARE(done.count(), 0);
        QVERIFY2(panel.uploadSelectedText().contains("waiting for the capture to stop"), qPrintable(panel.uploadSelectedText()));
        info.active = false; // Stop, its files not final yet: the uploads still wait for its check
        R2UploadDialog::setCaptureBusy(false); panel.observe(info);
        QTest::qWait(700);
        QVERIFY(!panel.working()); QCOMPARE(checked.count(), 0); QCOMPARE(done.count(), 0);
        info.deviceReleased = info.diagnosticsComplete = info.namingComplete = true;
        panel.observe(info);
        QTRY_VERIFY_WITH_TIMEOUT(checked.count() >= 1, 30000);
        QCOMPARE(checked.at(0).at(0).toString(), captured); QCOMPARE(done.count(), 0);
        // The next capture begins while the first session of the list is being checked or packed.
        QTRY_VERIFY_WITH_TIMEOUT(panel.working(), 30000);
        panel.setLiveBusy(true); R2UploadDialog::setCaptureBusy(true);
        QTest::qWait(700);
        QVERIFY(panel.uploadingSelected());
        for (const auto& call : done) QVERIFY(call.at(1).toBool() || call.at(0).toString() == s[0]);
        // Stop Upload once the next upload is under way: that one ends, no other starts.
        R2UploadDialog::setCaptureBusy(false); panel.setLiveBusy(false);
        QTRY_VERIFY_WITH_TIMEOUT(panel.cellText(s[0], CaptureSessionsPanel::UploadColumn) == "Uploaded", 30000);
        QTRY_VERIFY_WITH_TIMEOUT(panel.working() || !panel.uploadingSelected(), 30000);
        panel.uploadSelectedButton()->click();
        QVERIFY(!panel.uploadSelectedButton()->isEnabled() || !panel.uploadingSelected());
        QTRY_VERIFY_WITH_TIMEOUT(!panel.uploadingSelected(), 30000);
        QCOMPARE(panel.cellText(s[1], CaptureSessionsPanel::UploadColumn), QString("Uploaded"));
        QCOMPARE(panel.cellText(s[2], CaptureSessionsPanel::UploadColumn), QString("\u2014"));
        QCOMPARE(panel.uploadSelectedText(), QString("Stopped: 2 of 3 uploaded"));
        QVERIFY(panel.selected(s[2])); // still ticked
        panel.selectAll(); panel.uploadSelectedButton()->click(); // goes on with what is left: s[2] and the session captured
        QTRY_VERIFY_WITH_TIMEOUT(!panel.uploadingSelected(), 60000);
        QCOMPARE(panel.uploadSelectedText(), QString("Done: 2 of 2 uploaded"));
        for (const QString& folder : panel.sessions()) QCOMPARE(panel.cellText(folder, CaptureSessionsPanel::UploadColumn), QString("Uploaded"));
    }
    // Issue #22 7783328597: the list is a window of its own, opened by a button on the main window, which
    // shows only the latest session's check. The list does not jump when it is read again.
    void captureSessionsWindow() {
        SessionsR2 r2;
        QTemporaryDir root; QVERIFY(root.isValid());
        const RootGuard guard(root.path());
        const QDateTime t0(QDate(2026, 12, 16), QTime(5, 0), QTimeZone::UTC);
        QWidget main; main.show();
        CaptureSessionsPanel panel(&main); panel.setWindowFlags(Qt::Window); panel.resize(900, 250);
        QWidget* row = panel.launcher(&main); row->resize(800, 30); row->show();
        auto* open = row->findChild<QPushButton*>("btnCaptureResult");
        auto* latest = row->findChild<QLabel*>("lblCaptureResultLatest"); QVERIFY(open && latest);
        QCOMPARE(latest->text(), QString("No captures yet")); QVERIFY(!panel.isVisible());
        QStringList s;
        for (int i = 0; i < 30; ++i) { s << makeCheckedSession(root.path(), sessionName(t0.addSecs(60 * i))); QVERIFY(saveCheck(s.last())); }
        panel.refresh();
        QCOMPARE(latest->text(), "Latest: " + when(t0.addSecs(60 * 29)) + "  PASS"); QVERIFY(latest->styleSheet().isEmpty());
        open->click();
        QVERIFY(panel.isVisible()); QVERIFY(panel.isWindow()); QCOMPARE(panel.windowTitle(), QString("Capture Result"));
        auto* bar = panel.findChild<QTableWidget*>("tblCaptureSessions")->verticalScrollBar();
        QTRY_VERIFY(bar->maximum() > 5); QTRY_COMPARE(bar->value(), bar->maximum()); // opens at the latest
        bar->setValue(bar->maximum() / 2); const int at = bar->value(); QVERIFY(at > 0);
        const QString newest = makeCheckedSession(root.path(), sessionName(t0.addSecs(3600)));
        QVERIFY(QFile::rename(QDir(newest).filePath("20261207T130000000_cruise_PCAN_USBBUS1_2.trc"),
                              QDir(newest).filePath("20261207T130000000_cruise_PCAN_USBBUS1_3.trc")));
        QVERIFY(saveCheck(newest, false));
        panel.refresh(); QTest::qWait(50);
        QCOMPARE(bar->value(), at);
        QVERIFY2(latest->text().startsWith("Latest: " + when(t0.addSecs(3600)) + "  FAIL: ") && latest->text().contains("Volume sequence"),
                 qPrintable(latest->text()));
        QVERIFY(latest->styleSheet().contains("color")); QCOMPARE(latest->toolTip(), latest->text());
        CANConnection::CaptureControlState info; info.active = true; info.directory = newest;
        const auto idle = qScopeGuard([] { R2UploadDialog::setCaptureBusy(false); });
        panel.observe(info);
        QVERIFY(latest->text().endsWith("capturing"));
        panel.close(); QVERIFY(!panel.isVisible());
        open->click(); QVERIFY(panel.isVisible());
    }
    // Section 7: Delete asks first; a session being captured or uploaded is not deleted; the folder,
    // its ZIP(s), .zip.partial and .r2upload.json go, nothing else, and nothing on R2.
    void captureSessionsDelete() {
        SessionsR2 r2;
        QTemporaryDir root; QVERIFY(root.isValid());
        const RootGuard guard(root.path());
        const QDateTime t0(QDate(2026, 12, 9), QTime(7, 0), QTimeZone::UTC);
        const QString a = makeCheckedSession(root.path(), sessionName(t0)), b = makeCheckedSession(root.path(), sessionName(t0.addSecs(60)));
        const QString c = makeCheckedSession(root.path(), sessionName(t0.addSecs(120))), d = makeCheckedSession(root.path(), sessionName(t0.addSecs(180)));
        for (const QString& f : {a, b, d}) QVERIFY(saveCheck(f));
        QVERIFY(SessionZip::pack(b).ok);
        const QString aName = QFileInfo(a).fileName();
        writeFile(QDir(root.path()).filePath("notes.txt"), "kept");
        QStringList asked; bool answer = false;
        CaptureSessionsPanel::answerForTest = [&](const QString& q) { asked << q; return answer; };
        const auto resetAnswer = qScopeGuard([] { CaptureSessionsPanel::answerForTest = {}; });
        CaptureSessionsPanel panel;
        QVERIFY(uploadAndWait(panel, a));
        writeFile(QDir(root.path()).filePath(aName + ".zip.partial"), "PK\x03\x04 cut off");
        writeFile(QDir(root.path()).filePath(aName + "_2.zip"), "older ZIP");
        QVERIFY(QDir(a).mkpath("extra")); writeFile(QDir(a).filePath("extra/inner.txt"), "x");
        panel.refresh();
        QCOMPARE(besideZips(a), (QStringList{aName + ".zip", aName + ".zip.partial", aName + ".zip.r2upload.json", aName + "_2.zip"}));
        QCOMPARE(r2.s3.objects.size(), 1);
        // No: nothing is deleted.
        QVERIFY(!panel.deleteSession(a));
        QCOMPARE(asked.size(), 1);
        QVERIFY2(asked[0].contains(when(t0)) && asked[0].contains("R2 are not deleted"), qPrintable(asked[0]));
        QVERIFY(QFileInfo::exists(a)); QCOMPARE(besideZips(a).size(), 4);
        // Yes: the folder and its ZIPs, .partial and record; the other sessions, files and R2 stay.
        answer = true;
        panel.deleteButton(a)->click();
        QCOMPARE(asked.size(), 2);
        QVERIFY(!QFileInfo::exists(a)); QVERIFY(besideZips(a).isEmpty());
        QVERIFY(!panel.sessions().contains(QDir::cleanPath(a)));
        QVERIFY(QFileInfo::exists(b)); QVERIFY(QFile::exists(QDir(root.path()).filePath(QFileInfo(b).fileName() + ".zip")));
        QVERIFY(QFile::exists(QDir(root.path()).filePath("notes.txt")));
        QCOMPARE(r2.s3.objects.size(), 1); QCOMPARE(r2.s3.count("DELETE"), 0); QCOMPARE(r2.s3.count("ABORT"), 0);
        // Being captured: refused without asking; after Stop it can be deleted.
        CANConnection::CaptureControlState live; live.supported = live.active = true; live.directory = c;
        panel.observe(live, false);
        asked.clear();
        QVERIFY(!panel.deleteButton(c)->isEnabled());
        QVERIFY(!panel.deleteSession(c)); QVERIFY(asked.isEmpty());
        QVERIFY2(panel.error(c).contains("being captured"), qPrintable(panel.error(c))); QVERIFY(QFileInfo::exists(c));
        CANConnection::CaptureControlState stopped; stopped.supported = true; stopped.directory = c;
        panel.observe(stopped, false);
        QVERIFY(panel.deleteButton(c)->isEnabled());
        QVERIFY(panel.deleteSession(c)); QVERIFY(!QFileInfo::exists(c));
        // Captured by another BlueV8 (its active.lock is held): refused, not even its ZIP is deleted.
        {
            QLockFile other(QDir(b).filePath("active.lock")); QVERIFY(other.tryLock(0));
            asked.clear();
            QVERIFY(!panel.deleteSession(b)); QCOMPARE(asked.size(), 1);
            QVERIFY2(panel.error(b).contains("active.lock"), qPrintable(panel.error(b)));
            QVERIFY(QFileInfo::exists(b)); QVERIFY(QFile::exists(QDir(root.path()).filePath(QFileInfo(b).fileName() + ".zip")));
        }
        // Being uploaded: refused without asking.
        r2.s3.fault = [](const FakeS3::Request& r) { return r.kind == "PUT" ? FakeS3::Fault{FakeS3::FaultKind::Stall} : FakeS3::Fault{}; };
        QVERIFY(panel.upload(d));
        QTRY_VERIFY_WITH_TIMEOUT(r2.s3.count("PUT") == 1, 30000);
        asked.clear();
        QVERIFY(!panel.deleteButton(d)->isEnabled());
        QVERIFY(!panel.deleteSession(d)); QVERIFY(asked.isEmpty());
        QVERIFY2(panel.error(d).contains("being uploaded"), qPrintable(panel.error(d))); QVERIFY(QFileInfo::exists(d));
    }
    // Issue #18 7586310248 (audit): the ZIP Upload to R2 > Folder makes of a session folder (no
    // manifest, under the session's name) is that window's: the panel's Upload neither resumes nor
    // deletes it (nor its R2 record), and its upload does not make the session Uploaded; the session's
    // own ZIP takes the next name. Delete names the folder's files that no session ZIP holds.
    void captureSessionsLeaveFolderZip() {
        SessionsR2 r2;
        QTemporaryDir root; QVERIFY(root.isValid());
        const RootGuard guard(root.path());
        const QDateTime t0(QDate(2026, 12, 9), QTime(8, 0), QTimeZone::UTC);
        const QString s = makeCheckedSession(root.path(), sessionName(t0));
        QVERIFY(saveCheck(s));
        const QString name = QFileInfo(s).fileName();
        const QString plain = QDir(root.path()).filePath(name + ".zip");
        QVERIFY(SessionZip::packFolder(s).ok);
        QVERIFY(QFileInfo::exists(plain)); QVERIFY(SessionZip::isPlainZip(plain));
        QVERIFY(!SessionZip::isPlainZip(QDir(s).filePath("session.json"))); // not a ZIP: not another window's
        const R2::Settings settings = R2::Settings::load();
        for (const bool done : {false, true}) {
            R2::UploadState state;
            state.fileName = name + ".zip"; state.bytes = QFileInfo(plain).size();
            state.endpoint = settings.endpoint; state.bucket = settings.bucket; state.key = "folder/" + name + ".zip";
            state.uploadId = done ? QString() : QStringLiteral("folder-upload"); state.partSize = 64 * 1024;
            if (done) { state.completeSent = true; state.completedUtc = QStringLiteral("2026-12-09T08:10:00Z"); }
            QVERIFY(state.save(plain));
            const QByteArray zipBytes = contents(plain), record = contents(R2::UploadState::pathFor(plain));
            CaptureSessionsPanel panel;
            QCOMPARE(panel.cellText(s, CaptureSessionsPanel::ActionColumn), QString("Upload / Delete"));
            QVERIFY2(uploadAndWait(panel, s), qPrintable(panel.error(s)));
            QCOMPARE(contents(plain), zipBytes); QCOMPARE(contents(R2::UploadState::pathFor(plain)), record);
            const QString own = QDir(root.path()).filePath(name + "_2.zip");
            QVERIFY(SessionZip::isFinalZip(own));
            QVERIFY(!R2::UploadState::load(own).completedUtc.isEmpty());
            QCOMPARE(rowText(panel, s), when(t0) + " | PASS | Done | Uploaded | Delete");
            QVERIFY(!QFileInfo::exists(QDir(root.path()).filePath("capture-sessions.log"))); // nothing dropped
            QVERIFY(QFile::remove(own)); QVERIFY(QFile::remove(R2::UploadState::pathFor(own)));
        }
        // Delete names what is in no session ZIP: a file added to the folder and a subfolder.
        writeFile(QDir(s).filePath("copied_PCAN_USBBUS2_1.trc"), "foreign");
        QVERIFY(QDir(s).mkpath("photos"));
        QStringList asked;
        CaptureSessionsPanel::answerForTest = [&](const QString& q) { asked << q; return false; };
        const auto resetAnswer = qScopeGuard([] { CaptureSessionsPanel::answerForTest = {}; });
        CaptureSessionsPanel panel;
        QVERIFY(!panel.deleteSession(s));
        QCOMPARE(asked.size(), 1);
        QVERIFY2(asked[0].contains("in no session ZIP and are deleted too:\ncopied_PCAN_USBBUS2_1.trc\nphotos/"), qPrintable(asked[0]));
        QVERIFY2(!asked[0].contains("session.json") && !asked[0].contains("acceptance.json"), qPrintable(asked[0]));
        // Issue #19 item 8: confirmed, Delete removes the session but keeps Folder's ZIP and its
        // upload record beside it (named in the question), as the Upload chain does.
        // Issue #19 round 2 (P1-4): a ZIP holding a manifest.json of the operator's own is still not a
        // session ZIP; only BlueV8 Pack ZIP's manifest makes one.
        {
            QTemporaryDir other; QVERIFY(other.isValid());
            const QString own = QDir(other.path()).filePath("Vehicle test");
            QVERIFY(QDir().mkpath(own));
            writeFile(QDir(own).filePath("manifest.json"), R"({"vehicle":"test"})");
            writeFile(QDir(own).filePath("notes.txt"), "x");
            const auto packed = SessionZip::packFolder(own);
            QVERIFY(packed.ok);
            QVERIFY(SessionZip::isPlainZip(packed.zipPath));
        }
        QVERIFY2(asked[0].contains("Kept: not made by this session's Upload (Upload to R2 > Folder):\n" + name + ".zip\n" +
                                   name + ".zip.r2upload.json"), qPrintable(asked[0]));
        const QByteArray zipBytes = contents(plain), record = contents(R2::UploadState::pathFor(plain));
        CaptureSessionsPanel::answerForTest = [](const QString&) { return true; };
        QVERIFY2(panel.deleteSession(s), qPrintable(panel.error(s)));
        QVERIFY(!QFileInfo::exists(s));
        QCOMPARE(contents(plain), zipBytes);
        QCOMPARE(contents(R2::UploadState::pathFor(plain)), record);
    }
    void traceLocationReadbackEquivalentPath() {
        // Windows path semantics: case, separator style and a trailing separator are not a mismatch.
        QTemporaryDir dir; QVERIFY(dir.isValid());
        auto api=std::make_shared<FakeApi>();
        api->initializedHook=[raw=api.get()] {
            raw->mismatch=PCAN_TRACE_LOCATION;
            raw->getHook=[raw](TPCANParameter p) {
                if (p==PCAN_TRACE_LOCATION) raw->locationReadback=QDir::toNativeSeparators(raw->location).toUpper()+'/';
            };
        };
        PCANBasicConnection c("PCAN_USBBUS1",500000,dir.path(),api);
        c.start(); QCOMPARE(c.getStatus(),CANCon::CONNECTED); QVERIFY(!c.hasCaptureFailure());
        QVERIFY(api->sets.contains(PCAN_TRACE_STATUS));
        c.stop(); QCOMPARE(c.getStatus(),CANCon::NOT_CONNECTED);
    }
    void finalDrainNotRecordedAfterEarlierFailure() {
        // Stop after a startup failure has no final drain and must not replace the closed session's final event.
        QTemporaryDir dir; auto api=std::make_shared<FakeApi>(); api->mismatch=PCAN_LISTEN_ONLY;
        PCANBasicConnection c("PCAN_USBBUS1",500000,dir.path(),api);
        c.start(); QVERIFY(c.hasCaptureFailure());
        QString before; { QMutexLocker lock(&c.mHealth->textMutex); before=c.mHealth->latestEvent; }
        c.stop();
        QCOMPARE(c.mHealth->finalDrainExit.load(),0);
        QString after; { QMutexLocker lock(&c.mHealth->textMutex); after=c.mHealth->latestEvent; }
        QCOMPARE(after,before); QVERIFY(after.contains("FAILED/UNKNOWN"));
    }
    void finalDrainOutcomeRecorded_data() {
        QTest::addColumn<int>("frames"); QTest::addColumn<QString>("exit"); QTest::addColumn<int>("reads");
        QTest::newRow("empty_observed")<<10<<"queue_empty_observed"<<11;
        QTest::newRow("call_limit")<<5000<<"read_call_limit_reached"<<4096;
    }
    void finalDrainOutcomeRecorded() {
        QFETCH(int,frames); QFETCH(QString,exit); QFETCH(int,reads);
        QTemporaryDir dir; auto api=std::make_shared<FakeApi>();
        PCANBasicConnection c("PCAN_USBBUS1",500000,dir.path(),api,6002); c.start();
        worker(c,[&] { c.mMonitor->stop(); api->data(frames); c.stop(); });
        QCOMPARE(QString(PcanHealth::finalDrainName(c.mHealth->finalDrainExit.load())),exit);
        QCOMPARE(c.mHealth->finalDrainReads.load(),reads);
        QCOMPARE(c.hasCaptureFailure(),exit=="read_call_limit_reached");
        QVERIFY(c.captureControlState().health.contains(exit=="read_call_limit_reached" ? "the tail may not be in the Trace" : "saw an empty queue"));
        QVERIFY(c.mDiagnostics->wait(2000));
        const auto evidence=QJsonDocument::fromJson(contents(QDir(c.sessionDirectory()).filePath("session.json")))
            .object()["runtime_evidence"].toObject();
        QCOMPARE(evidence["final_drain_exit"].toString(),exit);
        QCOMPARE(evidence["final_drain_reads"].toInt(),reads);
    }
    void finalDrainReleasePublishedBeforeStopRequest() {
        // A BUSOFF inside the final drain releases the device there. Diagnostics must see
        // the final-drain outcome before its stop request, not rely on a later refresh.
        QTemporaryDir dir; auto api=std::make_shared<FakeApi>();
        PCANBasicConnection c("PCAN_USBBUS1",500000,dir.path(),api,6002); c.start();
        QCOMPARE(c.getStatus(),CANCon::CONNECTED);
        int exitAtStop=-1, readsAtStop=-1, stopRequests=0;
        c.mDiagnostics->mStopRequestedHookForTest=[&] {
            ++stopRequests; exitAtStop=c.mHealth->finalDrainExit.load(); readsAtStop=c.mHealth->finalDrainReads.load();
        };
        int drainReads=0;
        worker(c,[&] {
            c.mMonitor->stop();
            api->data(5);
            FakeApi::Record busoff; busoff.result=PCAN_ERROR_BUSOFF; busoff.msg.MSGTYPE=PCAN_MESSAGE_STATUS;
            api->records.push_back(busoff);
            api->data(5); // after the BUSOFF: must stay unread
            const int before=api->reads.load();
            c.stop();
            drainReads=api->reads.load()-before;
        });
        QCOMPARE(drainReads,6);
        QCOMPARE(api->records.size(),size_t(5));
        QCOMPARE(stopRequests,1);
        QCOMPARE(exitAtStop,3);
        QCOMPARE(readsAtStop,drainReads);
        QCOMPARE(QString(PcanHealth::finalDrainName(c.mHealth->finalDrainExit.load())),QString("ended_by_error_or_release"));
        QCOMPARE(c.mHealth->finalDrainReads.load(),drainReads);
        QVERIFY(c.hasCaptureFailure());
        QVERIFY(c.mDiagnostics->wait(2000));
        const auto session=QJsonDocument::fromJson(contents(QDir(c.sessionDirectory()).filePath("session.json"))).object();
        const auto evidence=session["runtime_evidence"].toObject();
        QCOMPARE(evidence["final_drain_exit"].toString(),QString("ended_by_error_or_release"));
        QCOMPARE(evidence["final_drain_reads"].toInt(),drainReads);
        // final_state carries no final-drain fields; its read counters must match the Fake's calls.
        const auto fs=session["final_state"].toObject();
        QVERIFY(!fs.contains("final_drain_exit") && !fs.contains("final_drain_reads"));
        QCOMPARE(fs["read_errors"].toInt(),1);
        QCOMPARE(fs["read_ok"].toInt()+fs["read_empty"].toInt()+fs["read_errors"].toInt(),api->reads.load());
    }
    void applicationCheckKeepsEarlierSdkError() {
        // #2 F2: a later readback mismatch (SDK returned OK) must not overwrite the earlier real SDK error.
        QTemporaryDir dir; auto api=std::make_shared<FakeApi>();
        PCANBasicConnection c("PCAN_USBBUS1",500000,dir.path(),api); c.start();
        QCOMPARE(c.getStatus(),CANCon::CONNECTED);
        quint32 code=0; qint64 at=-1, atAfter=-2; QString failure;
        worker(c,[&] {
            c.fail("injected SDK status",PCAN_ERROR_BUSHEAVY,false);
            at=c.mHealth->lastErrorAt.load();
            c.fail("injected readback mismatch",PCAN_ERROR_OK,false);
            code=quint32(c.mHealth->lastError.load()); atAfter=c.mHealth->lastErrorAt.load();
            QMutexLocker l(&c.mHealth->textMutex); failure=c.mHealth->lastFailure;
        });
        QCOMPARE(code,quint32(PCAN_ERROR_BUSHEAVY));
        QCOMPARE(atAfter,at);
        QVERIFY(failure.contains("injected readback mismatch") && failure.contains("application check failed"));
        QVERIFY(c.hasCaptureFailure());
        c.stop();
    }
    void healthSummaryStorageUnknownNotPartial() {
        // #2 F5: storage state 3 (query failed) may hold a partial volume count; the GUI
        // summary must show UNKNOWN like the JSON contract (null count, -1 bytes).
        QTemporaryDir dir; auto api=std::make_shared<FakeApi>();
        PCANBasicConnection c("PCAN_USBBUS1",500000,dir.path(),api);
        auto state=std::make_shared<PcanHealth::State>();
        state->storageChecked=PcanHealth::nowMs(); state->storageSpaceState=1; state->storageBytesAvailable=-1;
        state->storageFileState=3; state->traceVolumes=2; state->traceBytes=-1;
        QString text=c.healthSummary(state);
        QVERIFY(text.contains("volumes UNKNOWN / UNKNOWN bytes")); QVERIFY(text.contains("free UNKNOWN;"));
        QVERIFY(!text.contains("volumes 2")); QVERIFY(!text.contains("-1 bytes"));
        state->storageFileState=0; // not observed yet
        QVERIFY(c.healthSummary(state).contains("volumes UNKNOWN"));
        state->storageFileState=1; state->traceBytes=4096; state->storageBytesAvailable=qint64(512)*1024*1024;
        text=c.healthSummary(state);
        QVERIFY(text.contains("volumes 2 / 4096 bytes")); QVERIFY(text.contains("free 512MiB"));
    }
    void storageSuspectInCaptureState() {
        // A latched storage advisory must reach the capture snapshot so the GUI never
        // keeps showing an unqualified "Trace Ready" while raw storage is suspect.
        QTemporaryDir dir; auto api=std::make_shared<FakeApi>();
        PCANBasicConnection c("PCAN_USBBUS1",500000,dir.path(),api); c.start();
        QCOMPARE(c.getStatus(),CANCon::CONNECTED); QVERIFY(!c.captureControlState().storageSuspect);
        c.mHealth->storageAlertLatched=int(PcanHealth::State::StorageNoGrowth);
        QVERIFY(c.captureControlState().storageSuspect);
        c.stop();
    }
    void finalDrainLimitEmitsError() {
        // The final-drain loss verdict is also emitted on CANConnection::error for the GUI.
        QTemporaryDir dir; auto api=std::make_shared<FakeApi>();
        PCANBasicConnection c("PCAN_USBBUS1",500000,dir.path(),api,6002); c.start();
        QStringList errors; QMutex mutex;
        QObject::connect(&c,&CANConnection::error,[&](const QString& m) { QMutexLocker l(&mutex); errors<<m; });
        worker(c,[&] { c.mMonitor->stop(); api->data(5000); c.stop(); });
        QMutexLocker l(&mutex);
        QVERIFY(std::any_of(errors.cbegin(),errors.cend(),[](const QString& m) { return m.contains("read-call limit"); }));
    }
    void traceStorageLongPathProbe_data() {
        QTest::addColumn<bool>("unc");
        QTest::newRow("drive")<<false; QTest::newRow("unc_localhost")<<true;
    }
    void traceStorageLongPathProbe() {
        // #2 F3: a session path past MAX_PATH. Qt's scan lists the volume; the Win32 size
        // probe must not turn that into a storage query failure (state 3). SDK Trace path
        // limits are a separate, hardware-side question and are not exercised here.
#ifndef Q_OS_WIN
        QSKIP("Win32 MAX_PATH probe behaviour is Windows-only");
#else
        QFETCH(bool,unc);
        QTemporaryDir root; QVERIFY(root.isValid());
        QString dirPath=QFileInfo(root.path()).absoluteFilePath();
        while (dirPath.size()<280) dirPath+='/'+QString(60,QChar('d'));
        QVERIFY(QDir().mkpath(dirPath));
        { QFile f(QDir(dirPath).filePath("PCAN_USBBUS1_1.trc")); QVERIFY(f.open(QIODevice::WriteOnly)); QCOMPARE(f.write("0123456789"),qint64(10)); }
        QString probeDir=dirPath;
        if (unc) { // C:/x -> //localhost/C$/x
            probeDir=QStringLiteral("//localhost/")+dirPath.left(1)+QStringLiteral("$")+dirPath.mid(2);
            if (!QFileInfo(QDir(probeDir).filePath("PCAN_USBBUS1_1.trc")).isFile())
                QSKIP("administrative share //localhost/<drive>$ not reachable here; UNC unverified");
        }
        const QString file=QDir::toNativeSeparators(QDir(probeDir).filePath("PCAN_USBBUS1_1.trc"));
        QVERIFY(file.size()>=MAX_PATH);
        { // Evidence only: what the unprefixed Win32 call does on this machine.
            const HANDLE h=CreateFileW(reinterpret_cast<const wchar_t*>(file.utf16()),GENERIC_READ,
                FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
            const DWORD error=h==INVALID_HANDLE_VALUE ? GetLastError() : ERROR_SUCCESS;
            if (h!=INVALID_HANDLE_VALUE) CloseHandle(h);
            qInfo("F3 %s length=%d unprefixed CreateFileW=%s (Win32 error %lu)", unc ? "unc" : "drive",
                  int(file.size()), error==ERROR_SUCCESS ? "ok" : "failed", ulong(error));
        }
        auto state=std::make_shared<PcanHealth::State>();
        PcanDiagnostics d(probeDir, QJsonObject{{"session_id","long-path"},{"trace_filename_prefix","scenario_"}},
                          state, [] { return 0; }, 8);
        d.monitorStorage(PcanHealth::nowMs());
        QCOMPARE(state->traceSizeQueryFailures.load(),quint64(0));
        QCOMPARE(state->storageFileState.load(),1);
        QCOMPARE(state->traceBytes.load(),qint64(10));
        QCOMPARE(state->traceVolumes.load(),quint64(1));
#endif
    }
    void traceStorageRegressionLatched() {
        QTemporaryDir root; QVERIFY(root.isValid());
        auto state = std::make_shared<PcanHealth::State>();
        PcanDiagnostics d(root.path(), QJsonObject{{"session_id","storage-fake"},{"trace_filename_prefix","scenario_"}},
                          state, [] { return 0; }, 8);
        const auto write=[&](const QString& name, const QByteArray& data) {
            QFile f(QDir(root.path()).filePath(name)); QVERIFY(f.open(QIODevice::WriteOnly|QIODevice::Truncate));
            QCOMPARE(f.write(data),qint64(data.size()));
        };
        const qint64 start=PcanHealth::nowMs();
        write("PCAN_USBBUS1_1.trc","0123456789"); write("PCAN_USBBUS1_2.trc","abcdef");
        d.monitorStorage(start);
        QCOMPARE(state->storageFileState.load(),1); QCOMPARE(state->traceBytes.load(),qint64(16));
        QCOMPARE(state->storageAlertLatched.load(),0); QCOMPARE(state->storageAlertFirstMs.load(),qint64(-1));
        QCOMPARE(state->traceSizeQueryFailures.load(),quint64(0)); // readable volumes: handle size query succeeds
        write("PCAN_USBBUS1_2.trc","ab"); // truncated
        d.monitorStorage(start+10000);
        QCOMPARE(state->storageFileState.load(),2);
        QCOMPARE(state->storageAlertLatched.load(),int(PcanHealth::State::StorageRegression));
        QVERIFY(state->storageAlertFirstMs.load()>=0);
        QVERIFY(state->storageLastAlert.contains("decreased"));
        const auto first=state->storageAlertFirstMs.load();
        write("PCAN_USBBUS1_2.trc","abcdefghijkl"); // growth resumes: current state recovers, latch stays
        d.monitorStorage(start+20000);
        QCOMPARE(state->storageFileState.load(),1);
        QCOMPARE(state->storageAlertLatched.load(),int(PcanHealth::State::StorageRegression));
        QCOMPARE(state->storageAlertFirstMs.load(),first);
        QVERIFY(QFile::remove(QDir(root.path()).filePath("PCAN_USBBUS1_1.trc"))); // volume count drops
        write("PCAN_USBBUS1_2.trc",QByteArray(64,'x')); // even with more total bytes
        d.monitorStorage(start+30000);
        QCOMPARE(state->storageFileState.load(),2);
        const auto observation=d.storageObservation();
        QCOMPARE(observation["storage_alert_latched"].toInt(),int(PcanHealth::State::StorageRegression));
        QCOMPARE(observation["storage_alert_first_ms"].toInteger(),first);
        QCOMPARE(state->captureFailure.load(),false); // advisory history, not an acquisition verdict
    }
    void traceStorageNoGrowthAndQueryFailureLatched() {
        QTemporaryDir root; QVERIFY(root.isValid());
        auto state = std::make_shared<PcanHealth::State>();
        PcanDiagnostics d(root.path(), QJsonObject{{"session_id","storage-fake"},{"trace_filename_prefix","scenario_"}},
                          state, [] { return 0; }, 8);
        const qint64 start=PcanHealth::nowMs();
        d.monitorStorage(start);
        for (int cycle=1; cycle<=3; ++cycle) { state->received=quint64(cycle*100); d.monitorStorage(start+cycle*10000); }
        QCOMPARE(state->storageFileState.load(),2);
        QCOMPARE(state->storageAlertLatched.load(),int(PcanHealth::State::StorageNoGrowth));
        QVERIFY(QDir(root.path()).removeRecursively());
        d.monitorStorage(start+40000);
        QCOMPARE(state->storageFileState.load(),3);
        QCOMPARE(state->storageAlertLatched.load(),
                 int(PcanHealth::State::StorageNoGrowth | PcanHealth::State::StorageQueryFailed));
    }
    void traceStorageEmptyVolumeIsValid() {
        // A successful size query of 0 bytes is a real empty volume, not a failure.
        QTemporaryDir root; QVERIFY(root.isValid());
        auto state = std::make_shared<PcanHealth::State>();
        PcanDiagnostics d(root.path(), QJsonObject{{"session_id","storage-fake"},{"trace_filename_prefix","scenario_"}},
                          state, [] { return 0; }, 8);
        { QFile f(QDir(root.path()).filePath("PCAN_USBBUS1_1.trc")); QVERIFY(f.open(QIODevice::WriteOnly)); }
        d.monitorStorage(PcanHealth::nowMs());
        QCOMPARE(state->storageFileState.load(),1); QCOMPARE(state->traceBytes.load(),qint64(0));
        QCOMPARE(state->traceVolumes.load(),quint64(1)); QCOMPARE(state->traceSizeQueryFailures.load(),quint64(0));
        QCOMPARE(state->storageAlertLatched.load(),0);
    }
    void traceStorageSizeQueryFailureNotRegression() {
        // Stands in for an open handle whose size query fails (Qt 6.8.3 QFileDevice::size()
        // would return 0 there) and for a failed open: either is a query-failed cycle, -1/null.
        QTemporaryDir root; QVERIFY(root.isValid());
        auto state = std::make_shared<PcanHealth::State>();
        PcanDiagnostics d(root.path(), QJsonObject{{"session_id","storage-fake"},{"trace_filename_prefix","scenario_"}},
                          state, [] { return 0; }, 8);
        const auto write=[&](const QString& name, const QByteArray& data) {
            QFile f(QDir(root.path()).filePath(name)); QVERIFY(f.open(QIODevice::WriteOnly|QIODevice::Truncate));
            QCOMPARE(f.write(data),qint64(data.size()));
        };
        write("PCAN_USBBUS1_1.trc","0123456789"); write("PCAN_USBBUS1_2.trc","abcdef");
        const qint64 start=PcanHealth::nowMs();
        d.monitorStorage(start);
        QCOMPARE(state->storageFileState.load(),1); QCOMPARE(state->traceBytes.load(),qint64(16));
        d.mTraceSizeProbeForTest=[](const QString& path) { return path.endsWith("_2.trc") ? qint64(-1) : QFileInfo(path).size(); };
        d.monitorStorage(start+10000);
        QCOMPARE(state->storageFileState.load(),3); QCOMPARE(state->traceSizeQueryFailures.load(),quint64(1));
        QCOMPARE(state->storageAlertLatched.load(),int(PcanHealth::State::StorageQueryFailed)); // no Regression
        const auto observation=d.storageObservation();
        QVERIFY(observation["trace_volume_count"].isNull());
        QCOMPARE(observation["trace_total_bytes"].toInteger(),qint64(-1));
        QCOMPARE(observation["trace_size_query_failures"].toInteger(),qint64(1));
        QVERIFY(state->storageLastAlert.contains("size query failed (PCAN_USBBUS1_2.trc: test hook)"));
        d.mTraceSizeProbeForTest=nullptr; // queries succeed again; the reset baseline reports no regression
        d.monitorStorage(start+20000);
        QCOMPARE(state->storageFileState.load(),1); QCOMPARE(state->traceBytes.load(),qint64(16));
        QCOMPARE(state->storageAlertLatched.load(),int(PcanHealth::State::StorageQueryFailed));
    }
    void traceStorageLockedVolumeIsQueryFailure() {
#ifndef Q_OS_WIN
        QSKIP("Windows sharing semantics only");
#else
        // Real Win32 path: a volume held open without read sharing cannot be measured.
        QTemporaryDir root; QVERIFY(root.isValid());
        auto state = std::make_shared<PcanHealth::State>();
        PcanDiagnostics d(root.path(), QJsonObject{{"session_id","storage-fake"},{"trace_filename_prefix","scenario_"}},
                          state, [] { return 0; }, 8);
        const QString path=QDir(root.path()).filePath("PCAN_USBBUS1_1.trc");
        { QFile f(path); QVERIFY(f.open(QIODevice::WriteOnly)); QCOMPARE(f.write("0123456789"),qint64(10)); }
        const HANDLE exclusive=CreateFileW(reinterpret_cast<const wchar_t*>(QDir::toNativeSeparators(path).utf16()),
            GENERIC_READ, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        QVERIFY(exclusive!=INVALID_HANDLE_VALUE);
        d.monitorStorage(PcanHealth::nowMs());
        CloseHandle(exclusive);
        QCOMPARE(state->storageFileState.load(),3); QCOMPARE(state->traceSizeQueryFailures.load(),quint64(1));
        QVERIFY(state->storageLastAlert.contains("open error 32")); // ERROR_SHARING_VIOLATION
        d.monitorStorage(PcanHealth::nowMs());
        QCOMPARE(state->storageFileState.load(),1); QCOMPARE(state->traceBytes.load(),qint64(10));
#endif
    }
    void finalDrainEvidenceGatedByExit() {
        // State-level replay of the point between piStop's two stores (count, then exit) on the
        // real Diagnostics sampling code. Not a multi-threaded Qt concurrency reproduction.
        QTemporaryDir root; QVERIFY(root.isValid());
        auto state = std::make_shared<PcanHealth::State>();
        PcanDiagnostics d(root.path(), QJsonObject{{"session_id","drain-fake"}}, state, [] { return 0; }, 8);
        state->finalDrainReads=11; // count stored, exit not yet published
        auto evidence=d.sample(PcanHealth::nowMs())["runtime_evidence"].toObject();
        QCOMPARE(evidence["final_drain_exit"].toString(),QString("not_run"));
        QCOMPARE(evidence["final_drain_reads"].toInt(),-1);
        state->finalDrainExit=1;
        evidence=d.sample(PcanHealth::nowMs())["runtime_evidence"].toObject();
        QCOMPARE(evidence["final_drain_exit"].toString(),QString("queue_empty_observed"));
        QCOMPARE(evidence["final_drain_reads"].toInt(),11);
    }
    void unsafeFlushReservationCounterexample() {
        // Deterministic replay of the old manager's flush between get()/queue().
        // No concurrent memory access: this demonstrates the broken index contract.
        LFQueue<CommFrame> q; QVERIFY(q.setSize(4));
        q.get()->setFrameId(0x111); q.queue();
        auto* reserved=q.get(); QVERIFY(reserved); reserved->setFrameId(0x222);
        q.flush(); q.queue();
        QVERIFY(q.peek()); QCOMPARE(q.peek()->frameId(),quint32(0x111));
        QVERIFY(q.peek()->frameId()!=quint32(0x222));
        qInfo("COUNTEREXAMPLE old flush publishes the wrong slot while producer holds a reservation");
    }
    void resetTimeBasisDuringPcanReservation() {
        QTemporaryDir dir; auto api=std::make_shared<FakeApi>();
        PCANBasicConnection c("PCAN_USBBUS1",500000,dir.path(),api,4);
        auto* manager=CANConManager::getInstance(); manager->add(&c);
        auto remove=qScopeGuard([&] { manager->remove(&c); });
        c.start();
        worker(c,[&] { c.getQueue().get()->setFrameId(0x111); c.getQueue().queue(); });
        QSemaphore reserved, resume;
        bool slotPresent=false;
        // The callback really runs on PCAN's producer thread and holds its slot.
        QVERIFY(QMetaObject::invokeMethod(&c,[&] {
            auto* slot=c.getQueue().get(); slotPresent=slot!=nullptr;
            if (slot) slot->setFrameId(0x222);
            reserved.release(); resume.acquire();
            if (slot) c.getQueue().queue();
        },Qt::QueuedConnection));
        bool resumed=false;
        auto unblock=qScopeGuard([&] { if (!resumed) resume.release(); worker(c,[] {}); });
        QVERIFY(reserved.tryAcquire(1,3000)); QVERIFY(slotPresent);
        manager->resetTimeBasis();
        QVERIFY(!c.getQueue().peek());
        resume.release(); resumed=true; worker(c,[] {});
        QVERIFY(c.getQueue().peek()); QCOMPARE(c.getQueue().peek()->frameId(),quint32(0x222));
        c.getQueue().dequeue(); QVERIFY(!c.getQueue().peek());
        // Exercise index wrap/fullness after the reset as well.
        for (int i=0;i<8;++i) {
            worker(c,[&] { auto* slot=c.getQueue().get(); QVERIFY(slot); slot->setFrameId(quint32(i)); c.getQueue().queue(); });
            QVERIFY(c.getQueue().peek()); QCOMPARE(c.getQueue().peek()->frameId(),quint32(i)); c.getQueue().dequeue();
        }
        QCOMPARE(api->initializes.load(),1); QCOMPARE(api->values[PCAN_TRACE_STATUS],DWORD(PCAN_PARAMETER_ON));
        QCOMPARE(c.getStatus(),CANCon::CONNECTED); QVERIFY(!c.hasCaptureFailure());
        c.stop(); QVERIFY(journal(c).contains("completeness=UNKNOWN"));
    }
    void creationAndStartupState_data() {
        QTest::addColumn<QString>("fault");
        for (const auto* name : {"dll","initialize","trace","directory","none"}) QTest::newRow(name)<<QString(name);
    }
    void creationAndStartupState() {
        QFETCH(QString,fault); QTemporaryDir dir; QTemporaryFile file; QVERIFY(file.open());
        auto api=std::make_shared<FakeApi>();
        if (fault=="dll") api->loadOK=false;
        if (fault=="initialize") api->initResult=PCAN_ERROR_ILLHW;
        if (fault=="trace") api->failSet=PCAN_TRACE_STATUS;
        PCANBasicConnection c("PCAN_USBBUS1",250000,fault=="directory" ? file.fileName() : dir.path(),api);
        CANConnectionModel model; model.add(&c); auto remove=qScopeGuard([&] { model.remove(&c); });
        QSignalSpy states(&c,&CANConnection::status);
        auto label=[&] { return model.data(model.index(0,5),Qt::DisplayRole).toString(); };
        QCOMPARE(c.requestedBitrate(),250000); QCOMPARE(model.data(model.index(0,3),Qt::DisplayRole).toInt(),250000);
        QCOMPARE(c.getStatus(),CANCon::NOT_CONNECTED); QVERIFY(label().startsWith("Not Connected"));
        CANBus bus; QVERIFY(!c.getBusSettings(0,bus)); QCOMPARE(api->initializes.load(),0);
        c.start();
        if (fault=="none") { QCOMPARE(c.getStatus(),CANCon::CONNECTED); QVERIFY(label().contains("completeness UNKNOWN")); }
        else {
            QCOMPARE(c.getStatus(),CANCon::NOT_CONNECTED); QVERIFY(c.hasCaptureFailure());
            QVERIFY(label().startsWith("Not Connected")); QVERIFY(label().contains("FAILED/UNKNOWN"));
            QVERIFY(!c.getBusSettings(0,bus));
            for (const auto& args : states) QVERIFY(qvariant_cast<CANConStatus>(args[0]).conStatus!=CANCon::CONNECTED);
        }
        c.stop(); QCOMPARE(c.requestedBitrate(),250000);
        QCOMPARE(model.data(model.index(0,3),Qt::DisplayRole).toInt(),250000);
        QVERIFY(label().startsWith("Not Connected"));
    }
    void receiveConfigurationFromDisabledState() {
        QTemporaryDir dir; auto api=std::make_shared<FakeApi>();
        api->values[PCAN_RECEIVE_STATUS]=PCAN_PARAMETER_OFF;
        api->values[PCAN_ALLOW_RTR_FRAMES]=PCAN_PARAMETER_OFF;
        PCANBasicConnection c("PCAN_USBBUS1",500000,dir.path(),api); c.start();
        QCOMPARE(c.getStatus(),CANCon::CONNECTED);
        worker(c,[&] {
            for (auto p : {PCAN_RECEIVE_STATUS,PCAN_ALLOW_RTR_FRAMES,PCAN_ALLOW_ERROR_FRAMES,PCAN_ALLOW_STATUS_FRAMES}) {
                QVERIFY(api->sets.contains(p)); QCOMPARE(api->values[p],DWORD(PCAN_PARAMETER_ON));
            }
            FakeApi::Record r; r.msg.ID=0x123; r.msg.MSGTYPE=PCAN_MESSAGE_RTR; r.msg.LEN=8;
            api->records.push_back(r); c.drain();
        });
        QVERIFY(c.getQueue().peek()); QCOMPARE(c.getQueue().peek()->frameType(),CommFrame::RemoteRequestFrame);
        c.stop(); QVERIFY(!api->wrongThread);
    }
    void preTraceArrivalRemainsUnknown() {
        QTemporaryDir dir; auto api=std::make_shared<FakeApi>(); bool beforeTrace=false;
        api->initializedHook=[&] { beforeTrace=api->values[PCAN_TRACE_STATUS]!=PCAN_PARAMETER_ON; api->data(1); };
        PCANBasicConnection c("PCAN_USBBUS1",500000,dir.path(),api); c.start();
        QVERIFY(beforeTrace); QVERIFY(c.getQueue().peek());
        c.stop(); auto log=journal(c);
        QVERIFY(log.contains("startup and post-Stop tail excluded")); QVERIFY(log.contains("completeness=UNKNOWN"));
        QVERIFY(!log.contains("completeness=COMPLETE"));
    }
    void boundedStopLeavesTailUnknown() {
        QTemporaryDir dir; auto api=std::make_shared<FakeApi>();
        PCANBasicConnection c("PCAN_USBBUS1",500000,dir.path(),api,6002); c.start();
        int pending=-1, drained=-1;
        worker(c,[&] { api->data(5000); const int before=api->reads; c.stop(); drained=api->reads-before; pending=int(api->records.size()); });
        QCOMPARE(drained,4096); QCOMPARE(pending,904); QCOMPARE(api->uninitializes.load(),1);
        // Unread frames that arrived before Stop are a possible loss: never a clean stop.
        QCOMPARE(c.getStatus(),CANCon::NOT_CONNECTED); QVERIFY(c.hasCaptureFailure());
        QVERIFY(c.captureControlState().failed);
        QVERIFY(c.captureControlState().health.contains("unread tail before Stop possible"));
        const auto log=journal(c); QVERIFY(log.contains("startup and post-Stop tail excluded"));
        QVERIFY(log.contains("completeness=UNKNOWN"));
    }
    void releaseFaults_data() {
        QTest::addColumn<QString>("fault");
        for (const auto* name : {"trace_disable","trace_readback","uninitialize","unregister_event"}) QTest::newRow(name)<<QString(name);
    }
    void releaseFaults() {
        QFETCH(QString,fault);
#ifndef Q_OS_WIN
        if (fault=="unregister_event") QSKIP("Windows receive event ownership only");
#endif
        QTemporaryDir dir; auto api=std::make_shared<FakeApi>();
        auto c=std::make_unique<PCANBasicConnection>("PCAN_USBBUS1",500000,dir.path(),api); c->start();
        worker(*c,[&] {
            if (fault=="trace_disable") api->failSet=PCAN_TRACE_STATUS;
            if (fault=="trace_readback") api->mismatch=PCAN_TRACE_STATUS;
            if (fault=="uninitialize") api->uninitResult=PCAN_ERROR_ILLHW;
#ifdef Q_OS_WIN
            if (fault=="unregister_event") api->failSet=PCAN_RECEIVE_EVENT;
#endif
        });
#ifdef Q_OS_WIN
        HANDLE retained=c->mReceiveEvent;
#endif
        QCOMPARE(c->stopCapture(),fault!="trace_disable" && fault!="uninitialize");
        QVERIFY(c->hasCaptureFailure()); QCOMPARE(c->getStatus(),CANCon::NOT_CONNECTED);
        QCOMPARE(c->captureControlState().deviceReleased,fault!="uninitialize");
        QCOMPARE(c->captureControlState().traceClosure,fault=="trace_disable" ?
            CANConnection::TraceClosure::Unknown : CANConnection::TraceClosure::ConfirmedOff);
        if (fault=="trace_disable") {
            QVERIFY(!c->startCapture("unsafe")); QCOMPARE(api->initializes.load(),1);
        }
#ifdef Q_OS_WIN
        if (fault=="uninitialize") {
            DWORD flags=0; QVERIFY(GetHandleInformation(retained,&flags));
            QCOMPARE(c->mReceiveEvent,static_cast<void*>(retained));
        } else { QCOMPARE(c->mReceiveEvent,static_cast<void*>(nullptr)); }
#endif
        QVERIFY(journal(*c).contains("FAILED/UNKNOWN"));
        if (fault=="uninitialize") {
            const auto session=c->sessionDirectory(); c->start();
            QCOMPARE(api->initializes.load(),1); QCOMPARE(c->sessionDirectory(),session);
            QVERIFY(QJsonDocument::fromJson(journal(*c)).object()["final_state"].toObject()["resource_release_unknown"].toBool());
            worker(*c,[&] { api->uninitResult=PCAN_ERROR_OK; });
            QVERIFY(c->stopCapture()); QVERIFY(!c->resourceReleaseUnknown());
#ifdef Q_OS_WIN
            QCOMPARE(c->mReceiveEvent,static_cast<void*>(nullptr));
#endif
            c.reset(); QCOMPARE(api->uninitializes.load(),2);
        }
    }
    void journalWriteFailures_data() {
        QTest::addColumn<QString>("phase");
        for (const auto* name : {"startup","display_drop","stop"}) QTest::newRow(name)<<QString(name);
    }
    void journalWriteFailures() {
        QFETCH(QString,phase); QTemporaryDir dir; auto api=std::make_shared<FakeApi>();
        PCANBasicConnection c("PCAN_USBBUS1",500000,dir.path(),api,2);
        auto denyWrites=[&] { c.mEvents.close(); QVERIFY(c.mEvents.open(QIODevice::ReadOnly)); };
        if (phase=="startup") api->initializedHook=denyWrites;
        QSignalSpy errors(&c,&CANConnection::error);
        c.start();
        if (phase=="display_drop") worker(c,[&] { denyWrites(); api->data(3); c.drain(); });
        if (phase=="stop") { worker(c,denyWrites); c.stop(); }
        if (phase != "stop") {
            QCOMPARE(c.getStatus(),CANCon::CONNECTED); QVERIFY(!c.hasCaptureFailure());
            const auto before=api->reads.load();
            worker(c,[&] { api->data(2); c.drain(); });
            QVERIFY(api->reads.load()>before); QCOMPARE(api->uninitializes.load(),0);
        }
        QVERIFY(errors.isEmpty());
        c.stop(); QCOMPARE(api->uninitializes.load(),1); QVERIFY(!c.hasCaptureFailure());
    }
    void receiveAndBackpressure() {
        QTemporaryDir dir; auto api=std::make_shared<FakeApi>(); api->data(10000);
        PCANBasicConnection c("PCAN_USBBUS1",500000,dir.path(),api,4);
        c.start(); QTRY_VERIFY_WITH_TIMEOUT(api->reads.load()>=10001,3000);
        QCOMPARE(c.getStatus(),CANCon::CONNECTED); QCOMPARE(c.displayDroppedFrames(),quint64(9997));
        QVERIFY(api->listenBeforeInit);
        auto* frame=c.getQueue().peek(); QVERIFY(frame); QCOMPARE(frame->frameId(),quint32(0x321));
        QCOMPARE(frame->payload(),QByteArray::fromHex("0055"));
        QCOMPARE(frame->timeStamp().seconds(),qint64(0));
        QCOMPARE(frame->timeStamp().microSeconds(),qint64(4294968530567LL));
        c.getQueue().dequeue();
        worker(c,[&] { api->data(1); });
        QTRY_VERIFY_WITH_TIMEOUT(api->reads.load()>=10003,1000);
        c.stop(); QVERIFY(!api->wrongThread); QCOMPARE(api->uninitializes.load(),1);
        QCOMPARE(QJsonDocument::fromJson(journal(c)).object()["final_state"].toObject()["display_dropped"].toInteger(),qint64(9997));
        QVERIFY(journal(c).contains("completeness=UNKNOWN"));
    }
    void guiBlockedReaderBackpressure_data() {
        QTest::addColumn<int>("blockMs");
        QTest::addColumn<quint64>("minimumReadDelta");
        QTest::newRow("1s") << 1000 << quint64(150);
        QTest::newRow("5s") << 5000 << quint64(750);
    }
    void guiBlockedReaderBackpressure() {
        QFETCH(int,blockMs); QFETCH(quint64,minimumReadDelta);
        QTemporaryDir dir; QVERIFY(dir.isValid());
        auto api=std::make_shared<FakeApi>();
        quint64 nextSequence=0;
        auto appendFrames=[&](int count) {
            for(int i=0;i<count;++i) {
                FakeApi::Record record;
                record.msg.ID=0x321; record.msg.LEN=8;
                const quint64 sequence=nextSequence++;
                for(int byte=0;byte<8;++byte)
                    record.msg.DATA[byte]=BYTE((sequence>>(byte*8))&0xff);
                record.stamp={1234,1,567};
                api->records.push_back(record);
            }
        };
        appendFrames(100);
        std::atomic<bool> producing{true};
        std::atomic<qint64> nextBurstAt{PcanHealth::nowMs()+60000};
        api->readHook=[&] {
            if(!producing.load(std::memory_order_relaxed) || !api->records.empty()) return;
            const auto now=PcanHealth::nowMs();
            if(now>=nextBurstAt.load(std::memory_order_relaxed)) {
                nextBurstAt.store(now+200,std::memory_order_relaxed);
                appendFrames(100);
            }
        };

        PCANBasicConnection c("PCAN_USBBUS1",500000,dir.path(),api,128);
        auto* manager=CANConManager::getInstance();
        manager->add(&c);
        quint64 delivered=0, invalidPayloads=0;
        QVector<quint64> deliveredSequences;
        const auto framesConnection=QObject::connect(manager,&CANConManager::framesReceived,this,
            [&](CANConnection* source,QVector<CommFrame>& frames) {
                if(source!=&c) return;
                delivered+=quint64(frames.size());
                for(const auto& frame:frames) {
                    const auto payload=frame.payload();
                    if(payload.size()!=8) { ++invalidPayloads; continue; }
                    quint64 sequence=0;
                    for(int byte=0;byte<8;++byte)
                        sequence|=quint64(static_cast<quint8>(payload.at(byte)))<<(byte*8);
                    deliveredSequences.append(sequence);
                }
            },Qt::DirectConnection);
        auto cleanup=qScopeGuard([&] {
            producing.store(false,std::memory_order_relaxed);
            QObject::disconnect(framesConnection);
            manager->remove(&c);
            c.stop();
            c.prepareForDestruction();
        });

        c.start();
        QCOMPARE(c.getStatus(),CANCon::CONNECTED);
        QCOMPARE(c.captureControlState().traceClosure,CANConnection::TraceClosure::Active);
        QTRY_VERIFY_WITH_TIMEOUT(delivered>=100,1500);
        QTRY_COMPARE_WITH_TIMEOUT(c.getQueue().approximateDepth(),0,1000);
        QCOMPARE(delivered,quint64(100));
        QCOMPARE(c.displayDroppedFrames(),quint64(0));

        // Keep the normal GUI consumer ahead of the producer; only the deliberate
        // main-thread stall should fill this small display queue.
        nextBurstAt.store(PcanHealth::nowMs()+200,std::memory_order_relaxed);
        const auto readBefore=c.mHealth->readOK.load();
        const auto receivedBefore=c.mHealth->received.load();
        const auto droppedBefore=c.displayDroppedFrames();
        const auto deliveredBefore=delivered;
        QCOMPARE(c.getQueue().approximateDepth(),0);

        QThread::msleep(static_cast<unsigned long>(blockMs));
        const auto readDuringBlock=c.mHealth->readOK.load();
        producing.store(false,std::memory_order_relaxed);
        // Settle any in-flight Fake burst while the GUI thread remains blocked.
        worker(c,[&] { c.drain(); });
        const auto depthDuringBlock=c.getQueue().approximateDepth();
        const auto droppedDuringBlock=c.displayDroppedFrames();
        QCOMPARE(delivered,deliveredBefore);
        QVERIFY(readDuringBlock-readBefore>=minimumReadDelta);
        QVERIFY(droppedDuringBlock>droppedBefore);
        QCOMPARE(depthDuringBlock,c.getQueue().capacity());

        QTRY_COMPARE_WITH_TIMEOUT(c.getQueue().approximateDepth(),0,1500);
        const auto readAfter=c.mHealth->readOK.load();
        const auto receivedAfter=c.mHealth->received.load();
        const auto droppedAfter=c.displayDroppedFrames();
        const auto deliveredAfter=delivered;
        QCOMPARE(readAfter-readBefore,receivedAfter-receivedBefore);
        QCOMPARE(receivedAfter-receivedBefore,
                 (droppedAfter-droppedBefore)+(deliveredAfter-deliveredBefore));
        QCOMPARE(invalidPayloads,quint64(0));
        QCOMPARE(quint64(deliveredSequences.size()),delivered);
        QVERIFY(deliveredSequences.size()>=100);
        QCOMPARE(deliveredSequences.first(),quint64(0));
        for(qsizetype i=1;i<deliveredSequences.size();++i)
            QCOMPARE(deliveredSequences.at(i),deliveredSequences.at(i-1)+1);

        c.stop();
        QVERIFY(c.prepareForDestruction());
        QCOMPARE(api->uninitializes.load(),1);
        QVERIFY(!api->wrongThread.load());
        manager->remove(&c);
        QObject::disconnect(framesConnection);
        cleanup.dismiss();
    }
    void receiveAcrossSecondBoundary() {
        QTemporaryDir dir; auto api=std::make_shared<FakeApi>();
        for (const auto us : {999999LL,1000000LL,1000001LL}) {
            FakeApi::Record record; record.msg.ID=0x321;
            record.stamp.millis=DWORD(us/1000); record.stamp.micros=WORD(us%1000);
            api->records.push_back(record);
        }
        PCANBasicConnection c("PCAN_USBBUS1",500000,dir.path(),api,4);
        c.start(); QTRY_VERIFY_WITH_TIMEOUT(api->reads.load()>=4,1000);
        for (const auto us : {999999LL,1000000LL,1000001LL}) {
            auto* frame=c.getQueue().peek(); QVERIFY(frame);
            QCOMPARE(frame->timeStamp().seconds(),qint64(0));
            QCOMPARE(frame->timeStamp().microSeconds(),qint64(us));
            c.getQueue().dequeue();
        }
        QVERIFY(!c.getQueue().peek()); c.stop(); QVERIFY(!api->wrongThread);
    }
    void visibleIntegrityAndDrops() {
        QTemporaryDir dir; auto api=std::make_shared<FakeApi>(); api->data(5);
        PCANBasicConnection c("PCAN_USBBUS1",500000,dir.path(),api,4);
        CANConnectionModel model;
        model.add(&c);
        auto remove=qScopeGuard([&] { model.remove(&c); });
        c.start();
        QCOMPARE(model.data(model.index(0,0),Qt::DisplayRole).toString(),QString("PCAN-Basic passive"));
        auto label=model.data(model.index(0,5),Qt::DisplayRole).toString();
        QVERIFY(label.contains("completeness UNKNOWN")); QVERIFY(label.contains("display dropped 2"));
        worker(c,[&] { api->currentStatus=PCAN_ERROR_QOVERRUN; });
        QTRY_VERIFY_WITH_TIMEOUT(c.hasCaptureFailure(),1200);
        label=model.data(model.index(0,5),Qt::DisplayRole).toString(); QVERIFY(label.contains("FAILED/UNKNOWN"));
        c.stop();
    }
    // Issue #4 7537201658: the TRC file size is the "TRC file size" setting (Capture/TraceSegmentMb,
    // 1-100 MB, default 100), read when a capture starts.
    void traceSegmentSizeIsASetting() {
        QSettings().setValue("Capture/TraceSegmentMb", 20);
        auto restore = qScopeGuard([] { QSettings().remove("Capture/TraceSegmentMb"); });
        QTemporaryDir dir; auto api=std::make_shared<FakeApi>();
        PCANBasicConnection c("PCAN_USBBUS1",500000,dir.path(),api);
        c.start();
        worker(c,[&] { QCOMPARE(api->values[PCAN_TRACE_SIZE],DWORD(20)); });
        c.stop();
        QSettings().setValue("Capture/TraceSegmentMb", 500); // out of range (saved by hand): the driver's maximum
        c.start();
        worker(c,[&] { QCOMPARE(api->values[PCAN_TRACE_SIZE],DWORD(100)); });
        c.stop();
    }
    void traceConfigurationAndIndependentSessions() {
        QTemporaryDir dir; auto api=std::make_shared<FakeApi>();
        PCANBasicConnection c("PCAN_USBBUS1",500000,dir.path(),api);
        c.start(); const auto first=c.sessionDirectory();
        QCOMPARE(api->location,QDir::toNativeSeparators(first));
        worker(c,[&] {
            QCOMPARE(api->values[PCAN_TRACE_CONFIGURE],DWORD(TRACE_FILE_SEGMENTED));
            QCOMPARE(api->values[PCAN_TRACE_SIZE],DWORD(100));
            QCOMPARE(api->values[PCAN_TRACE_STATUS],DWORD(PCAN_PARAMETER_ON));
            QCOMPARE(api->values[PCAN_ALLOW_ERROR_FRAMES],DWORD(PCAN_PARAMETER_ON));
            QCOMPARE(api->values[PCAN_ALLOW_STATUS_FRAMES],DWORD(PCAN_PARAMETER_ON));
        });
        c.start(); QCOMPARE(c.sessionDirectory(),first); // idempotent while active
        c.stop(); c.stop(); QCOMPARE(api->uninitializes.load(),1);
        c.start(); QVERIFY(c.sessionDirectory()!=first); c.stop(); QCOMPARE(api->uninitializes.load(),2);
        QVERIFY(QFile::exists(QDir(renamed(first)).filePath("events.txt")));
    }
    // Issue #4 7538044052: captureControlState().received is the health "Received" count shown on the
    // main window's left side: every frame read from the driver in the latest session, from 0 again in
    // a new session; a send session's local echoes are not counted.
    void captureStateReceivedCount() {
        {
            QTemporaryDir dir; auto api=std::make_shared<FakeApi>(); api->data(5);
            PCANBasicConnection c("PCAN_USBBUS1",500000,dir.path(),api,16);
            QCOMPARE(c.captureControlState().received,quint64(0));
            c.start();
            QTRY_COMPARE_WITH_TIMEOUT(c.captureControlState().received,quint64(5),3000);
            QVERIFY2(c.captureControlState().health.startsWith(QStringLiteral("Received 5;")),qPrintable(c.captureControlState().health));
            worker(c,[&] { api->data(3); c.drain(); });
            QTRY_COMPARE_WITH_TIMEOUT(c.captureControlState().received,quint64(8),3000);
            c.stop();
            QCOMPARE(c.captureControlState().received,quint64(8)); // the latest session's, after it ended
            api->data(2);
            c.start(); // a new session counts from 0
            QTRY_COMPARE_WITH_TIMEOUT(c.captureControlState().received,quint64(2),3000);
            c.stop(); QVERIFY(c.prepareForDestruction());
        }
        QTemporaryDir dir; auto api=std::make_shared<WriteApi>();
        PCANBasicConnection c("PCAN_USBBUS1",500000,dir.path(),api,16);
        auto finish=qScopeGuard([&] { (void)stopAndWait(c); c.prepareForDestruction(); });
        PcanSendSink::Settings s;
        auto sink=std::make_shared<PcanSendSink>(PcanSendSink::Mode::IsolatedBench, s);
        QVERIFY(sendStartAndWait(c, sink));
        QCOMPARE(c.captureControlState().received,quint64(0));
        worker(c,[&] {
            FakeApi::Record r; r.msg.ID=0x7E8; r.msg.LEN=1; r.msg.MSGTYPE=PCAN_MESSAGE_STANDARD|PCAN_MESSAGE_ECHO;
            api->records.push_back(r); // a local echo of a frame this session sent
            r.msg.MSGTYPE=PCAN_MESSAGE_STANDARD; api->records.push_back(r); api->records.push_back(r);
            c.drain();
        });
        QTRY_COMPARE_WITH_TIMEOUT(c.captureControlState().received,quint64(2),3000);
        QTest::qWait(100);
        QCOMPARE(c.captureControlState().received,quint64(2));
    }
    // Issue #4 7552123787 item 5: captureControlState().stats, the main window's statistics, from the
    // reader's counters: diagnostic IDs read and written, remote/error/status/echo/invalid frames,
    // overruns, CAN_Read and CAN_Write error statuses. Overload is N/A (-1): PCAN-Basic does not
    // report it. Before the first session all are 0; each session has its own counters.
    void captureStateFrameStats() {
        {
            QTemporaryDir dir; auto api=std::make_shared<FakeApi>();
            PCANBasicConnection c("PCAN_USBBUS1",500000,dir.path(),api,64);
            auto none=c.captureControlState().stats;
            QCOMPARE(none.session,quint64(0)); QCOMPARE(none.diagnosticRequestRx,qint64(0)); QCOMPARE(none.diagnosticResponseRx,qint64(0));
            QCOMPARE(none.writeError,qint64(0));
            QCOMPARE(none.overload,qint64(-1));
            FakeApi::Record r; r.msg.ID=0x7E8; r.msg.LEN=2; api->records.push_back(r); // diagnostic answer
            r.msg.ID=0x18DAF110; r.msg.MSGTYPE=PCAN_MESSAGE_EXTENDED; r.msg.LEN=8; api->records.push_back(r); // 29-bit diagnostic answer
            r.msg.ID=0x18DA10F1; api->records.push_back(r); // issue #18: a 29-bit request (to ECU 0x10 from the tester 0xF1)
            r.msg.ID=0x123; r.msg.MSGTYPE=PCAN_MESSAGE_STANDARD; api->records.push_back(r); // not diagnostic
            r.msg.ID=0x7E0; r.msg.MSGTYPE=PCAN_MESSAGE_RTR; r.msg.LEN=0; api->records.push_back(r); // remote, not diagnostic
            r={}; r.msg.MSGTYPE=PCAN_MESSAGE_STATUS; r.msg.DATA[3]=PCAN_ERROR_BUSLIGHT; r.result=PCAN_ERROR_BUSLIGHT; api->records.push_back(r);
            r={}; r.msg.MSGTYPE=PCAN_MESSAGE_ERRFRAME; r.msg.LEN=4; api->records.push_back(r);
            r={}; r.result=PCAN_ERROR_QOVERRUN; api->records.push_back(r);
            r={}; r.result=PCAN_ERROR_OVERRUN; api->records.push_back(r);
            r={}; r.msg.ID=0x7E8; r.msg.LEN=1; r.msg.MSGTYPE=PCAN_MESSAGE_ECHO; api->records.push_back(r); // invalid when passive
            c.start();
            QTRY_COMPARE_WITH_TIMEOUT(c.captureControlState().stats.invalid,qint64(1),3000);
            const auto s=c.captureControlState().stats;
            QVERIFY(s.session!=0);
            QCOMPARE(s.diagnosticResponseRx,qint64(2)); QCOMPARE(s.diagnosticRequestRx,qint64(1)); QCOMPARE(s.diagnosticTx,qint64(0)); // issue #18
            QCOMPARE(s.remote,qint64(1)); QCOMPARE(s.error,qint64(1)); QCOMPARE(s.status,qint64(1));
            QCOMPARE(s.echo,qint64(1)); QCOMPARE(s.invalid,qint64(1)); QCOMPARE(s.overload,qint64(-1));
            QCOMPARE(s.overrun,qint64(1)); QCOMPARE(s.queueOverrun,qint64(1));
            QCOMPARE(s.readError,qint64(3)); QCOMPARE(s.writeError,qint64(0));
            // The existing counters these come from, unchanged.
            QCOMPARE(c.captureControlState().rxOverruns,qint64(1)); QCOMPARE(c.captureControlState().rxQueueOverruns,qint64(1));
            c.stop();
            QCOMPARE(c.captureControlState().stats.diagnosticResponseRx,qint64(2)); // the latest session's, after it ended
            r={}; r.msg.ID=0x7DF; r.msg.LEN=3; api->records.push_back(r);
            c.start(); // a new session: its own counters
            QTRY_COMPARE_WITH_TIMEOUT(c.captureControlState().received,quint64(1),3000);
            const auto next=c.captureControlState().stats;
            QVERIFY(next.session!=0 && next.session!=s.session);
            QCOMPARE(next.diagnosticRequestRx,qint64(1)); QCOMPARE(next.diagnosticResponseRx,qint64(0)); QCOMPARE(next.remote,qint64(0)); QCOMPARE(next.readError,qint64(0));
            c.stop(); QVERIFY(c.prepareForDestruction());
        }
        // A send session: frames the driver took with a diagnostic ID, every CAN_Write error status
        // (a retried "transmit full" too), and the driver's echoes, which are not frames read.
        QTemporaryDir dir; auto api=std::make_shared<WriteApi>();
        PCANBasicConnection c("PCAN_USBBUS1",500000,dir.path(),api,16);
        auto finish=qScopeGuard([&] { (void)stopAndWait(c); c.prepareForDestruction(); });
        auto sink=std::make_shared<PcanSendSink>(PcanSendSink::Mode::IsolatedBench, fastRetry(3, 1));
        QVERIFY(sendStartAndWait(c, sink));
        QVERIFY(c.sendFrame(canFrame(0x7E0, QByteArray::fromHex("02010C"))));
        QVERIFY(c.sendFrame(canFrame(0x123, "a")));
        QTRY_COMPARE_WITH_TIMEOUT(sink->counters().accepted, quint64(2), 3000);
        { QMutexLocker lock(&api->mutex); api->script = {PCAN_ERROR_QXMTFULL, PCAN_ERROR_OK}; }
        QVERIFY(c.sendFrame(canFrame(0x18DA10F1, QByteArray::fromHex("0322F190"), true)));
        QTRY_COMPARE_WITH_TIMEOUT(sink->counters().accepted, quint64(3), 3000);
        worker(c,[&] {
            FakeApi::Record r; r.msg.ID=0x7E0; r.msg.LEN=3; r.msg.MSGTYPE=PCAN_MESSAGE_STANDARD|PCAN_MESSAGE_ECHO;
            api->records.push_back(r);
            c.drain();
        });
        QTRY_COMPARE_WITH_TIMEOUT(c.captureControlState().stats.echo,qint64(1),3000);
        const auto s=c.captureControlState().stats;
        QCOMPARE(s.diagnosticTx,qint64(2)); QCOMPARE(s.writeError,qint64(1));
        QCOMPARE(s.diagnosticRequestRx,qint64(0)); QCOMPARE(s.diagnosticResponseRx,qint64(0)); QCOMPARE(s.invalid,qint64(0));
        QCOMPARE(s.txAccepted,qint64(3)); QCOMPARE(s.txConfirmed,qint64(0)); // issue #17: that echo is of none of them
        QCOMPARE(c.captureControlState().received,quint64(0));
        QVERIFY(c.captureControlState().active); QVERIFY(!c.captureControlState().failed);
    }
    // Issue #17: a send session enables the driver's echo (PCAN_ALLOW_ECHO_FRAMES); the echo of a
    // frame the driver took confirms it was sent on the bus (TX Confirmed; frameConfirmed with its
    // ticket and PCAN time). An echo is no received frame: not counted as read, not displayed, not
    // given to the session's receivers (JS logic, diagnostic handlers). health.jsonl samples the counts.
    void sendEchoConfirmsFrames() {
        QTemporaryDir dir; auto api=std::make_shared<WriteApi>();
        PCANBasicConnection c("PCAN_USBBUS1",500000,dir.path(),api,16);
        auto finish=qScopeGuard([&] { (void)stopAndWait(c); c.prepareForDestruction(); });
        std::atomic<bool> echo{true};
        std::atomic<int> sentNo{0};
        api->onSent=[&](const TPCANMsg& m) { // device thread
            const int n=++sentNo;
            if (!echo) return;
            FakeApi::Record r; r.msg=m; r.msg.MSGTYPE|=PCAN_MESSAGE_ECHO; r.stamp={DWORD(1000+n), 0, WORD(100+n)};
            api->records.push_back(r);
#ifdef Q_OS_WIN
            if (api->receiveEvent) SetEvent(api->receiveEvent);
#endif
        };
        QSignalSpy confirmed(CANConManager::getInstance(), &CANConManager::frameConfirmed);
        auto sink=std::make_shared<PcanSendSink>(PcanSendSink::Mode::IsolatedBench, fastRetry(3, 1));
        QVERIFY(sendStartAndWait(c, sink));
        worker(c,[&] { QVERIFY(api->sets.contains(PCAN_ALLOW_ECHO_FRAMES)); QCOMPARE(api->values[PCAN_ALLOW_ECHO_FRAMES],DWORD(PCAN_PARAMETER_ON)); });
        quint64 t1=0, t2=0, t3=0;
        QCOMPARE(sink->submit(canFrame(0x7E0, QByteArray::fromHex("0322F190")), &t1), PcanSendSink::Submit::Queued);
        QCOMPARE(sink->submit(canFrame(0x18DA10F1, QByteArray::fromHex("021003"), true), &t2), PcanSendSink::Submit::Queued);
        QTRY_COMPARE_WITH_TIMEOUT(c.captureControlState().stats.txConfirmed, qint64(2), 3000);
        QTRY_COMPARE_WITH_TIMEOUT(confirmed.size(), 2, 3000);
        QCOMPARE(confirmed[0][0].toULongLong(), t1); QCOMPARE(confirmed[0][1].toLongLong(), qint64(1001*1000+101));
        QCOMPARE(confirmed[1][0].toULongLong(), t2); QCOMPARE(confirmed[1][1].toLongLong(), qint64(1002*1000+102));
        // A frame without its echo (not seen on the bus) is passed by the next frame's echo: never confirmed.
        echo=false;
        QCOMPARE(sink->submit(canFrame(0x123, "a"), &t3), PcanSendSink::Submit::Queued);
        QTRY_COMPARE_WITH_TIMEOUT(c.captureControlState().stats.txAccepted, qint64(3), 3000);
        echo=true;
        QCOMPARE(sink->submit(canFrame(0x124, "b")), PcanSendSink::Submit::Queued);
        QTRY_COMPARE_WITH_TIMEOUT(c.captureControlState().stats.txConfirmed, qint64(3), 3000);
        // An echo of no frame of this session: counted as an echo only.
        worker(c,[&] {
            FakeApi::Record r; r.msg.ID=0x555; r.msg.LEN=1; r.msg.MSGTYPE=PCAN_MESSAGE_STANDARD|PCAN_MESSAGE_ECHO;
            api->records.push_back(r); c.drain();
        });
        QTRY_COMPARE_WITH_TIMEOUT(c.captureControlState().stats.echo, qint64(4), 3000);
        const auto s=c.captureControlState().stats;
        QCOMPARE(s.txAccepted, qint64(4)); QCOMPARE(s.txConfirmed, qint64(3)); QCOMPARE(s.diagnosticTx, qint64(2));
        QCOMPARE(s.diagnosticResponse, qint64(0)); QCOMPARE(s.diagnosticTimeout, qint64(0));
        QCOMPARE(c.captureControlState().received, quint64(0)); // echoes are not frames read
        QVERIFY(!c.getQueue().peek());                           // nor displayed
        const auto counters=sink->counters();
        QCOMPARE(counters.received, quint64(0));                 // nor given to the session's receivers
        QCOMPARE(counters.confirmed, quint64(3)); QCOMPARE(counters.echoMissing, quint64(1));
        QCOMPARE(counters.echoUnmatched, quint64(1));
        QTRY_COMPARE_WITH_TIMEOUT(confirmed.size(), 3, 3000);
        QVERIFY(confirmed[2][0].toULongLong() != t3);
        QCOMPARE(confirmed[2][1].toLongLong(), qint64(1004*1000+104));
        QVERIFY(c.captureControlState().active); QVERIFY(!c.captureControlState().failed);
        const QString folder=c.sessionDirectory();
        const auto sampled=[&] {
            QFile file(QDir(folder).filePath("health.jsonl"));
            if (!file.open(QIODevice::ReadOnly)) return false;
            for (const auto& line : file.readAll().split('\n')) {
                const auto o=QJsonDocument::fromJson(line).object();
                if (o["tx_accepted"].toInteger(-1)==4 && o["tx_confirmed"].toInteger(-1)==3 &&
                    o["diagnostic_responses"].toInteger(-1)==0 && o["tx_ack_errors"].toInteger(-1)==0) return true;
            }
            return false;
        };
        QTRY_VERIFY_WITH_TIMEOUT(sampled(), 5000);
        QVERIFY(stopAndWait(c));
        const auto summary=sink->summary()["counters"].toObject();
        QCOMPARE(summary["confirmed"].toInt(), 3); QCOMPARE(summary["echo_missing"].toInt(), 1);
        QCOMPARE(sink->header()["settings"].toObject()["ack_error_stop"].toInt(), 100);
    }
    // Issue #22 7786569171: a frame sent and confirmed by its echo is announced for display (framesSent),
    // as sent and on the manager's bus; one without an echo is not. No received frame comes of either.
    void sentFramesAreForDisplayOnly() {
        QTemporaryDir dir; auto api=std::make_shared<WriteApi>();
        PCANBasicConnection c("PCAN_USBBUS1",500000,dir.path(),api,16);
        auto* manager=CANConManager::getInstance();
        manager->add(&c);
        auto finish=qScopeGuard([&] { (void)stopAndWait(c); manager->remove(&c); c.prepareForDestruction(); });
        std::atomic<bool> echo{false};
        api->onSent=[&](const TPCANMsg& m) { // device thread
            if (!echo) return;
            FakeApi::Record r; r.msg=m; r.msg.MSGTYPE|=PCAN_MESSAGE_ECHO; r.stamp={DWORD(1000), 0, WORD(0)};
            api->records.push_back(r);
#ifdef Q_OS_WIN
            if (api->receiveEvent) SetEvent(api->receiveEvent);
#endif
        };
        QSignalSpy protocol(manager, &CANConManager::protocolFramesReceived);
        QVector<CommFrame> shown;
        qsizetype received=0;
        QObject context;
        connect(manager, &CANConManager::framesReceived, &context, [&](CANConnection*, QVector<CommFrame>& f) { received += f.size(); });
        connect(manager, &CANConManager::framesSent, &context, [&](const QVector<CommFrame>& f) { shown += f; });
        auto sink=std::make_shared<PcanSendSink>(PcanSendSink::Mode::IsolatedBench, fastRetry(3, 1));
        QVERIFY(sendStartAndWait(c, sink));
        QCOMPARE(sink->submit(canFrame(0x321, "a")), PcanSendSink::Submit::Queued);
        QTRY_COMPARE_WITH_TIMEOUT(c.captureControlState().stats.txAccepted, qint64(1), 3000);
        echo=true;
        QCOMPARE(sink->submit(canFrame(0x7E0, QByteArray::fromHex("0322F190"))), PcanSendSink::Submit::Queued); // no ticket
        QTRY_COMPARE_WITH_TIMEOUT(shown.size(), 1, 3000);
        QCOMPARE(shown[0].frameId(), quint32(0x7E0)); QCOMPARE(shown[0].payload(), QByteArray::fromHex("0322F190"));
        QVERIFY(!shown[0].isReceived());
        QCOMPARE(shown[0].getBus(), manager->getBusBase(&c));
        QVERIFY(stopAndWait(c));
        QCOMPARE(shown.size(), 1);
        QCOMPARE(protocol.size(), 0);
        QCOMPARE(c.captureControlState().received, quint64(0));
        QCOMPARE(received, qsizetype(0));
    }
    // Issue #17: transmit ACK errors (PCAN error frames, transmit direction, ACK slot) in a row stop
    // the send session at the threshold: sending closes and the channel is released, which ends the
    // controller's resending; the reason, counts and times are recorded (session.json, the error
    // signal, the send session's result). An echo (a frame acknowledged) starts the count again;
    // other error frames are not transmit ACK errors.
    void ackErrorsStopSendSession() {
        QTemporaryDir dir; auto api=std::make_shared<WriteApi>();
        PCANBasicConnection c("PCAN_USBBUS1",500000,dir.path(),api,64);
        auto finish=qScopeGuard([&] { (void)stopAndWait(c); c.prepareForDestruction(); });
        QStringList errors;
        QObject ctx; connect(&c,&CANConnection::error,&ctx,[&](const QString& e) { errors << e; });
        auto settings=fastRetry(3, 1); settings.ackErrorStop=5;
        auto sink=std::make_shared<PcanSendSink>(PcanSendSink::Mode::IsolatedBench, settings);
        QVERIFY(sendStartAndWait(c, sink));
        const auto errorFrame=[](BYTE direction, BYTE position) {
            FakeApi::Record r; r.msg.ID=8; r.msg.MSGTYPE=PCAN_MESSAGE_ERRFRAME; r.msg.LEN=4;
            r.msg.DATA[0]=direction; r.msg.DATA[1]=position; r.msg.DATA[3]=128; r.stamp={2000,0,0};
            return r;
        };
        const auto push=[&](const std::vector<FakeApi::Record>& records) {
            worker(c,[&] { for (const auto& r : records) api->records.push_back(r); c.drain(); });
        };
        push({errorFrame(0,25), errorFrame(0,25), errorFrame(0,25), errorFrame(0,25)});
        QCOMPARE(c.mHealth->txAckErrors.load(), quint64(4));
        QVERIFY(c.captureControlState().active); QVERIFY(!sink->isClosed());
        FakeApi::Record echo; echo.msg.ID=0x7E0; echo.msg.LEN=1; echo.msg.MSGTYPE=PCAN_MESSAGE_STANDARD|PCAN_MESSAGE_ECHO;
        push({echo, errorFrame(1,25), errorFrame(0,24), errorFrame(0,25), errorFrame(0,25), errorFrame(0,25), errorFrame(0,25)});
        QCOMPARE(c.mHealth->txAckErrors.load(), quint64(8));
        QCOMPARE(c.mHealth->ackErrorStreak.load(), quint64(4));
        QVERIFY(c.captureControlState().active); QVERIFY(!sink->isClosed());
        QCOMPARE(api->uninitializes.load(), 0);
        push({errorFrame(0,25)}); // the fifth in a row
        QTRY_VERIFY_WITH_TIMEOUT(!c.captureControlState().active, 3000);
        QCOMPARE(api->uninitializes.load(), 1);
        QVERIFY(sink->isClosed());
        QVERIFY2(sink->counters().lastResult.startsWith("ACK error stop: 5 transmit ACK errors in a row (threshold 5"),
                 qPrintable(sink->counters().lastResult));
        QVERIFY(!c.sendFrame(canFrame(0x7E0, "x"))); // sending is closed
        QTRY_VERIFY_WITH_TIMEOUT(errors.join('|').contains("ACK error stop: 5 transmit ACK errors"), 3000);
        const auto meta=QJsonDocument::fromJson(journal(c)).object();
        QCOMPARE(meta["end_reason"].toString(), QStringLiteral("ack_error_stop"));
        QVERIFY(meta["first_end_evidence"].toObject()["last_failure"].toString().startsWith("ACK error stop"));
        const auto stop=meta["ack_error_stop"].toObject();
        QCOMPARE(stop["consecutive_ack_errors"].toInt(), 5); QCOMPARE(stop["threshold"].toInt(), 5);
        QCOMPARE(stop["ack_errors_total"].toInt(), 9);
        QCOMPARE(stop["first_pcan_us"].toInteger(), qint64(2000000)); QCOMPARE(stop["last_pcan_us"].toInteger(), qint64(2000000));
        QVERIFY(!stop["utc"].toString().isEmpty() && !stop["cause"].toString().isEmpty());
        QVERIFY(stop["result"].toString().contains("session released"));
    }
    void transmitRejectedBeforeEcho() {
        QTemporaryDir dir; auto api=std::make_shared<FakeApi>();
        PCANBasicConnection c("PCAN_USBBUS1",500000,dir.path(),api);
        CANConnection* base=&c; CommFrame frame;
        QVERIFY(!base->sendFrame(frame)); QVERIFY(!base->sendFrames({frame,frame}));
        c.start(); QVERIFY(!base->sendFrame(frame)); QVERIFY(!base->sendFrames({frame,frame}));
        worker(c,[&] { QVERIFY(!base->sendFrame(frame)); QVERIFY(!base->sendFrames({frame})); });
        QVERIFY(!c.getQueue().peek()); c.stop();
    }
    void errors_data() {
        QTest::addColumn<quint32>("code"); QTest::addColumn<bool>("fatal");
        QTest::newRow("controller_overrun")<<quint32(PCAN_ERROR_OVERRUN)<<false;
        QTest::newRow("driver_overrun")<<quint32(PCAN_ERROR_QOVERRUN)<<false;
        QTest::newRow("combined_overrun_empty")<<quint32(PCAN_ERROR_QOVERRUN|PCAN_ERROR_QRCVEMPTY)<<true;
        QTest::newRow("busoff")<<quint32(PCAN_ERROR_BUSOFF)<<true;
        QTest::newRow("disconnect")<<quint32(PCAN_ERROR_ILLHW)<<true;
    }
    void errors() {
        QFETCH(quint32,code); QFETCH(bool,fatal); QTemporaryDir dir; auto api=std::make_shared<FakeApi>();
        FakeApi::Record r; r.result=code; api->records.push_back(r); api->data(1);
        PCANBasicConnection c("PCAN_USBBUS1",500000,dir.path(),api); c.start();
        QCOMPARE(c.hasCaptureFailure(),true); QCOMPARE(c.getStatus(),fatal ? CANCon::NOT_CONNECTED : CANCon::CONNECTED);
        if(!fatal) QVERIFY(c.getQueue().peek()); // loss indicators must not starve reception
        c.stop(); QVERIFY(journal(c).contains(QByteArray::number(code,16).rightJustified(8,'0')));
    }
    void healthFramesAndRemote() {
        QTemporaryDir dir; auto api=std::make_shared<FakeApi>();
        FakeApi::Record r; r.msg.MSGTYPE=PCAN_MESSAGE_STATUS; r.msg.LEN=0; r.msg.DATA[3]=PCAN_ERROR_BUSLIGHT;
        r.result=PCAN_ERROR_BUSLIGHT; r.stamp={44,2,99}; api->records.push_back(r);
        r={}; r.msg.MSGTYPE=PCAN_MESSAGE_ERRFRAME; r.msg.LEN=4; r.msg.DATA[2]=12; r.msg.DATA[3]=34; api->records.push_back(r);
        r={}; r.msg.MSGTYPE=PCAN_MESSAGE_RTR|PCAN_MESSAGE_EXTENDED; r.msg.ID=0x1fffffff; r.msg.LEN=8; api->records.push_back(r);
        PCANBasicConnection c("PCAN_USBBUS1",500000,dir.path(),api); c.start();
        auto* frame=c.getQueue().peek(); QVERIFY(frame); QCOMPARE(frame->frameType(),CommFrame::ErrorFrame); c.getQueue().dequeue();
        frame=c.getQueue().peek(); QVERIFY(frame); QCOMPARE(frame->payload().toHex(),QByteArray("00000c2200000000")); c.getQueue().dequeue();
        frame=c.getQueue().peek(); QVERIFY(frame); QCOMPARE(frame->frameType(),CommFrame::RemoteRequestFrame);
        QCOMPARE(frame->payload().size(),8); QCOMPARE(frame->frameId(),quint32(0x1fffffff));
        c.stop(); const auto evidence=QJsonDocument::fromJson(journal(c)).object();
        QCOMPARE(evidence["runtime_evidence"].toObject()["raw_health_text_not_saved"].toInteger(),qint64(2));
        QVERIFY(evidence["diagnostic_incomplete"].toBool());
        QVERIFY(evidence["event_preservation"].toString().contains("raw text not saved"));
    }
    void sessionMetadataAndTimeBase() {
        // Issue #2: build/software, host time zone, clock meanings, PCAN identity (UNKNOWN when the
        // SDK refuses), optional operator labels, and first/last frame clock pairs.
        QTemporaryDir dir; auto api=std::make_shared<FakeApi>();
        api->texts[PCAN_API_VERSION]="4.10.1.968"; api->texts[PCAN_CHANNEL_VERSION]="PCAN-USB driver 8.20.0";
        api->texts[PCAN_HARDWARE_NAME]="PCAN-USB";
        api->values[PCAN_DEVICE_ID]=7; api->failGet=PCAN_FIRMWARE_VERSION;
        FakeApi::Record r; r.msg.ID=0x100; r.msg.LEN=1; r.stamp={10,0,500}; api->records.push_back(r); // {millis, millis_overflow, micros}
        r.stamp={3010,0,250}; api->records.push_back(r);
        PCANBasicConnection c("PCAN_USBBUS1",500000,dir.path(),api);
        c.setCaptureLabels("  Carbyte  ", "GX010123.MP4");
        c.start();
        QTRY_VERIFY_WITH_TIMEOUT(c.mHealth->received.load()==2,2000);
        QTRY_VERIFY_WITH_TIMEOUT(contents(QDir(c.sessionDirectory()).filePath("health.jsonl")).contains("\"clock_last_frame\":{"),4000);
        c.stop(); const auto o=QJsonDocument::fromJson(journal(c)).object();
        QCOMPARE(o["afm_disabler"].toString(),QString("Carbyte"));
        QCOMPARE(o["send_logic_groups"].toArray(),QJsonArray()); // no logic sent in it
        QCOMPARE(o["video_name"].toString(),QString("GX010123.MP4"));
        const auto software=o["software"].toObject();
        QVERIFY(!software["build_sha"].toString().isEmpty());
        QCOMPARE(software["qt_runtime"].toString(),QString::fromLatin1(qVersion()));
        const auto host=o["host_time"].toObject();
        QCOMPARE(host["utc"].toString(),o["started_utc"].toString());
        QVERIFY(host.contains("utc_offset_s")); QVERIFY(!host["time_zone_id"].toString().isEmpty());
        QCOMPARE(QDateTime::fromString(host["local"].toString(),Qt::ISODateWithMs).toUTC(),
                 QDateTime::fromString(host["utc"].toString(),Qt::ISODateWithMs));
        QVERIFY(o["clock_domains"].toObject().contains("pcan_us"));
        const auto id=o["pcan_identity"].toObject();
        QCOMPARE(id["api_version"].toString(),QString("4.10.1.968"));
        QCOMPARE(id["channel_version"].toString(),QString("PCAN-USB driver 8.20.0"));
        QCOMPARE(id["hardware_name"].toString(),QString("PCAN-USB"));
        QCOMPARE(id["device_id"].toInteger(),qint64(7));
        QVERIFY(id["firmware_version"].toString().startsWith("UNKNOWN (status"));
        QVERIFY(id["device_guid"].toString().startsWith("UNKNOWN"));
        QVERIFY(id.contains("dll_path")); QVERIFY(id.contains("dll_file_version")); QVERIFY(id.contains("dll_signer"));
        const auto first=o["clock_first_frame"].toObject(), last=o["clock_last_frame"].toObject();
        QCOMPARE(first["pcan_us"].toInteger(),qint64(10*1000+500));
        QCOMPARE(last["pcan_us"].toInteger(),qint64(3010*1000+250));
        QVERIFY(first["host_mono_ms"].toInteger()>0);
        QVERIFY(last["host_mono_ms"].toInteger()>=first["host_mono_ms"].toInteger());
        QVERIFY(o["started_mono_ms"].toInteger()<=first["host_mono_ms"].toInteger());
    }
    void sessionMetadataWithoutLabelsOrFrames() {
        QTemporaryDir dir; auto api=std::make_shared<FakeApi>();
        PCANBasicConnection c("PCAN_USBBUS1",500000,dir.path(),api); c.start(); c.stop();
        const auto o=QJsonDocument::fromJson(journal(c)).object();
        QCOMPARE(o["afm_disabler"].toString(),QString("UNKNOWN"));
        QCOMPARE(o["video_name"].toString(),QString("UNKNOWN"));
        QVERIFY(o["clock_first_frame"].isNull()); QVERIFY(o["clock_last_frame"].isNull());
        QVERIFY(o["pcan_identity"].toObject()["api_version"].toString().startsWith("UNKNOWN (status"));
    }
    void watchdogTraceFailure() {
        QTemporaryDir dir; auto api=std::make_shared<FakeApi>();
        PCANBasicConnection c("PCAN_USBBUS1",500000,dir.path(),api); c.start();
        worker(c,[&] { api->values[PCAN_TRACE_STATUS]=PCAN_PARAMETER_OFF; });
        QTRY_COMPARE_WITH_TIMEOUT(c.getStatus(),CANCon::NOT_CONNECTED,1200);
        c.stop(); QVERIFY(c.hasCaptureFailure()); QVERIFY(journal(c).contains("Trace inactive/failed"));
        QCOMPARE(api->uninitializes.load(),1);
    }
    void watchdogDisconnect() {
        QTemporaryDir dir; auto api=std::make_shared<FakeApi>();
        PCANBasicConnection c("PCAN_USBBUS1",500000,dir.path(),api); c.start();
        worker(c,[&] { api->currentStatus=PCAN_ERROR_ILLHW; });
        QTRY_COMPARE_WITH_TIMEOUT(c.getStatus(),CANCon::NOT_CONNECTED,1200);
        c.stop(); QVERIFY(journal(c).contains("CAN_GetStatus"));
    }
    void displaySuspendKeepsReceiver() {
        QTemporaryDir dir; auto api=std::make_shared<FakeApi>();
        PCANBasicConnection c("PCAN_USBBUS1",500000,dir.path(),api); c.start(); c.suspend(true);
        worker(c,[&] { api->data(20); });
        QTRY_COMPARE_WITH_TIMEOUT(c.displayDroppedFrames(),quint64(20),1200);
        QVERIFY(!c.getQueue().peek()); QCOMPARE(c.getStatus(),CANCon::CONNECTED);
        c.suspend(false); c.stop(); QVERIFY(QJsonDocument::fromJson(journal(c)).object()["runtime_evidence"].toObject()["display_was_suspended"].toBool());
    }
    void settingsRejectionJournalFailureKeepsCapture_data() {
        QTest::addColumn<bool>("readOnly");
        QTest::newRow("read-only")<<true;
        QTest::newRow("closed")<<false;
    }
    void settingsRejectionJournalFailureKeepsCapture() {
        QFETCH(bool,readOnly); QTemporaryDir dir; QVERIFY(dir.isValid());
        auto api=std::make_shared<FakeApi>();
        PCANBasicConnection c("PCAN_USBBUS1",500000,dir.path(),api);
        c.start(); QCOMPARE(c.getStatus(),CANCon::CONNECTED);
        CANBus bus; QVERIFY(c.getBusSettings(0,bus));
        worker(c,[&] { c.mEvents.close(); if (readOnly) QVERIFY(c.mEvents.open(QIODevice::ReadOnly)); });
        bus.setListenOnly(false);
        c.setBusSettings(0,bus);
        int trace=-1, uninitialized=-1;
        worker(c,[&] { trace=int(api->values[PCAN_TRACE_STATUS]); uninitialized=api->uninitializes.load(); });
        qInfo("D2_SETTINGS_JOURNAL_DIAGNOSTIC capture_failure=%d connected=%d trace_status=%d uninitializes=%d",
              int(c.hasCaptureFailure()),int(c.getStatus()==CANCon::CONNECTED),trace,uninitialized);
        QVERIFY(!c.hasCaptureFailure()); QCOMPARE(c.getStatus(),CANCon::CONNECTED);
        QCOMPARE(uninitialized,0); QCOMPARE(trace,int(PCAN_PARAMETER_ON));
        QVERIFY(!c.resourceReleaseUnknown()); QCOMPARE(c.requestedBitrate(),500000);
        QVERIFY(c.getBusSettings(0,bus)); QVERIFY(bus.isListenOnly());
        c.stop(); QCOMPARE(api->uninitializes.load(),1); QVERIFY(!api->wrongThread);
    }
    void immutablePassiveSettings() {
        QTemporaryDir dir; auto api=std::make_shared<FakeApi>();
        PCANBasicConnection c("PCAN_USBBUS1",500000,dir.path(),api); c.start();
        CANBus bus; QVERIFY(c.getBusSettings(0,bus)); QVERIFY(bus.isListenOnly());
        bus.setListenOnly(false); bus.setCanFD(true); c.setBusSettings(0,bus);
        QVERIFY(c.getBusSettings(0,bus)); QVERIFY(bus.isListenOnly()); QVERIFY(!bus.isCanFD());
        QCOMPARE(c.getStatus(),CANCon::CONNECTED); QVERIFY(!c.hasCaptureFailure());
        QCOMPARE(api->uninitializes.load(),0);
        QCOMPARE(api->initializes.load(),1); c.stop();
    }
    void invalidChannelAndBitrate() {
        QTemporaryDir dir;
        for(const auto port : {QString("PCAN_USBBUS2"),QString("PCAN_USBBUS1")}) {
            auto api=std::make_shared<FakeApi>();
            PCANBasicConnection c(port,port.endsWith('2') ? 500000 : 123456,dir.path(),api); c.start(); c.stop();
            QVERIFY(c.hasCaptureFailure()); QCOMPARE(api->initializes.load(),0);
        }
    }
    void sessionDirectoryFailure() {
        QTemporaryFile file; QVERIFY(file.open()); auto api=std::make_shared<FakeApi>();
        PCANBasicConnection c("PCAN_USBBUS1",500000,file.fileName(),api); c.start(); c.stop();
        QVERIFY(c.hasCaptureFailure()); QCOMPARE(api->initializes.load(),0);
    }
    void failedReleaseIsRecorded() {
        QTemporaryDir dir; auto api=std::make_shared<FakeApi>();
        PCANBasicConnection c("PCAN_USBBUS1",500000,dir.path(),api); c.start();
        worker(c,[&] { api->uninitResult=PCAN_ERROR_ILLHW; }); c.stop();
        QVERIFY(c.hasCaptureFailure()); QVERIFY(QJsonDocument::fromJson(journal(c)).object()["final_state"].toObject()["resource_release_unknown"].toBool());
        worker(c,[&] { api->uninitResult=PCAN_ERROR_OK; }); // destructor retries cleanup once
    }
    void journalFailureKeepsCapture() {
        QTemporaryDir dir; auto api=std::make_shared<FakeApi>();
        PCANBasicConnection c("PCAN_USBBUS1",500000,dir.path(),api); c.start();
        // Closed startup journal cannot block runtime display control/Reader.
        worker(c,[&] { c.mEvents.close(); });
        c.suspend(true);
        QCOMPARE(c.getStatus(),CANCon::CONNECTED); QVERIFY(!c.hasCaptureFailure());
        worker(c,[&] { api->data(2); c.drain(); }); QCOMPARE(c.displayDroppedFrames(),quint64(2));
        QCOMPARE(api->uninitializes.load(),0); c.stop(); QCOMPARE(api->uninitializes.load(),1);
    }
    void destructorReleasesWithoutExplicitStop() {
        QTemporaryDir dir; auto api=std::make_shared<FakeApi>();
        {
            PCANBasicConnection c("PCAN_USBBUS1",500000,dir.path(),api); c.start();
            QCOMPARE(api->uninitializes.load(),0);
        }
        QCOMPARE(api->uninitializes.load(),1); QVERIFY(!api->wrongThread);
    }
    void trc11Records() {
        QTemporaryFile file; QVERIFY(file.open());
        file.write(";$FILEVERSION=1.1\n1) 1059.9 Rx 0300 2 11 22\n2) 1283.2 Tx 0400 0\n3) 1346.8 Warng FFFFFFFF 4 00 00 00 04 BUSLIGHT\n4) 1349.2 Error 0008 4 00 19 08 08\n5) 1352.7 Rx 0100 3 RTR\n6) 1353.0 Rx 1FFFFFFF 1 FF\n"); file.flush();
        QVector<CommFrame> frames; QVERIFY(FrameFileIO::loadPCANFile(file.fileName(),&frames)); QCOMPARE(frames.size(),6);
        const qint64 expectedUs[]={1059900,1283200,1346800,1349200,1352700,1353000};
        for (int i=0; i<frames.size(); ++i) {
            QVERIFY(frames[i].isValid());
            QCOMPARE(frames[i].timeStamp().seconds(),qint64(0));
            QCOMPARE(frames[i].timeStamp().microSeconds(),expectedUs[i]);
        }
        QVERIFY(frames[0].isReceived()); // getter name checked by real compilation
        QCOMPARE(frames[1].frameType(),CommFrame::CANDataFrame);
        QVERIFY(!frames[1].isReceived());
        QCOMPARE(frames[2].frameType(),CommFrame::ErrorFrame); QCOMPARE(frames[2].payload().toHex(),QByteArray("ffffffff00000004"));
        QCOMPARE(frames[3].frameType(),CommFrame::ErrorFrame); QCOMPARE(frames[3].payload().toHex(),QByteArray("0000000800190808"));
        QCOMPARE(frames[4].frameType(),CommFrame::RemoteRequestFrame); QCOMPARE(frames[4].payload().size(),3);
        QCOMPARE(frames[5].frameId(),quint32(0x1fffffff)); QVERIFY(frames[5].hasExtendedFrameFormat());
    }
    void trc11AcrossSecondBoundary() {
        QTemporaryFile file; QVERIFY(file.open());
        file.write(";$FILEVERSION=1.1\n1) 999.999 Rx 0300 0\n2) 1000.000 Rx 0300 0\n3) 1000.001 Rx 0300 0\n"); file.flush();
        QVector<CommFrame> frames; QVERIFY(FrameFileIO::loadPCANFile(file.fileName(),&frames)); QCOMPARE(frames.size(),3);
        for (int i=0; i<frames.size(); ++i) {
            QCOMPARE(frames[i].timeStamp().seconds(),qint64(0));
            QCOMPARE(frames[i].timeStamp().microSeconds(),qint64(999999+i));
        }
    }
    void trc11Malformed_data() {
        QTest::addColumn<QByteArray>("line");
        QTest::newRow("truncated")<<QByteArray("1) 1 Rx 0123 2 00");
        QTest::newRow("bad_dlc")<<QByteArray("1) 1 Rx 0123 9 RTR");
        QTest::newRow("bad_byte")<<QByteArray("1) 1 Rx 0123 1 XX");
        QTest::newRow("bad_time")<<QByteArray("1) NaN Rx 0123 0");
        QTest::newRow("not_can_id")<<QByteArray("1) 1 Rx FFFFFFFF 0");
    }
    void trc11Malformed() {
        QFETCH(QByteArray,line); QTemporaryFile file; QVERIFY(file.open()); file.write(";$FILEVERSION=1.1\n"+line+"\n"); file.flush();
        QVector<CommFrame> frames; QVERIFY(!FrameFileIO::loadPCANFile(file.fileName(),&frames)); QVERIFY(frames.isEmpty());
    }
    void windowsNativeDllLoader() {
#ifdef Q_OS_WIN
        if (qEnvironmentVariableIntValue("BLUEV8_PCAN_DLL_SMOKE") != 1)
            QSKIP("Set BLUEV8_PCAN_DLL_SMOKE=1 and supply the pinned x64 DLL for this loader check");
        QTemporaryDir dir;
        // Exercise the actual NativeApi/QLibrary constructor and six export resolutions.
        // No start(): no Initialize/GetValue/device operation is called on the native DLL.
        PCANBasicConnection c("PCAN_USBBUS1",500000,dir.path());
        QVERIFY(c.mApi);
        QVERIFY2(c.mApi->available(), qPrintable(c.mApi->loadError()));
        QCOMPARE(c.getStatus(), CANCon::NOT_CONNECTED);
#else
        QSKIP("Native PCANBasic.dll loading requires Windows x64");
#endif
    }
    void windowsReceiveEvent() {
#ifdef Q_OS_WIN
        QTemporaryDir dir; auto api=std::make_shared<FakeApi>();
        PCANBasicConnection c("PCAN_USBBUS1",500000,dir.path(),api);
        auto finish=qScopeGuard([&] { c.prepareForDestruction(); });
        QWinEventNotifier* notifier=nullptr;
        for (int session=0; session<2; ++session) {
            c.start();
            if (!notifier) notifier=c.mNotifier;
            else QCOMPARE(c.mNotifier,notifier);
            const int before=api->reads;
            worker(c,[&] { api->data(1); QVERIFY(SetEvent(api->receiveEvent)); });
            QTRY_VERIFY_WITH_TIMEOUT(api->reads.load()>before,150); c.stop();
            QCOMPARE(api->receiveEvent,HANDLE(nullptr));
            worker(c,[&] { QVERIFY(!c.mNotifier->isEnabled()); QCOMPARE(c.mNotifier->handle(),HANDLE(nullptr)); });
        }
        QCOMPARE(api->initializes.load(),2); QCOMPARE(api->uninitializes.load(),2); QVERIFY(!api->wrongThread);
#else
        QSKIP("Windows HANDLE/QWinEventNotifier requires a Windows x64 runtime");
#endif
    }

private slots:
    // ---- Issue #2: Windows start/connection/pre-capture preflight (Claude Code) ----
    void preflightPeMachineAndSearchOrder() {
        QTemporaryDir dir; QVERIFY(dir.isValid());
        const QString x64 = dir.filePath("x64.dll"), x86 = dir.filePath("x86.dll"), arm = dir.filePath("arm.dll"), text = dir.filePath("text.dll");
        writePe(x64, 0x8664); writePe(x86, 0x014c); writePe(arm, 0xAA64);
        { QFile f(text); QVERIFY(f.open(QIODevice::WriteOnly)); f.write("not a dll"); }
        QCOMPARE(PcanRuntime::peMachine(x64), quint16(0x8664));
        QCOMPARE(PcanRuntime::peMachine(x86), quint16(0x014c));
        QCOMPARE(PcanRuntime::peMachine(arm), quint16(0xAA64));
        QString error;
        QCOMPARE(PcanRuntime::peMachine(text, &error), quint16(0)); QVERIFY(error.contains("MZ"));
        QCOMPARE(PcanRuntime::peMachine(dir.filePath("missing.dll"), &error), quint16(0));
        // Issue #4 7522363555 item 7: System32 (PEAK's installer) first, then the application
        // folder; never PATH or the current directory.
        QCOMPARE(PcanRuntime::candidatePaths("C:/BlueV8", "C:/Windows/System32"),
                 QStringList({"C:/Windows/System32/PCANBasic.dll", "C:/BlueV8/PCANBasic.dll"}));
        QCOMPARE(PcanRuntime::candidatePaths("C:/Windows/system32", "C:/Windows/System32"),
                 QStringList({"C:/Windows/System32/PCANBasic.dll"}));
        QCOMPARE(PcanRuntime::candidatePaths("C:/BlueV8", QString()), QStringList({"C:/BlueV8/PCANBasic.dll"}));
        QCOMPARE(PcanRuntime::classifyLoadError(126), PcanRuntime::Problem::DependencyMissing);
        QCOMPARE(PcanRuntime::classifyLoadError(193), PcanRuntime::Problem::WrongArchitecture);
        QCOMPARE(PcanRuntime::classifyLoadError(2), PcanRuntime::Problem::NotFound);
        QCOMPARE(PcanRuntime::classifyLoadError(5), PcanRuntime::Problem::LoadFailed);
    }
    void preflightLocateClassifiesEveryFailure() {
        using PcanRuntime::Problem;
        QTemporaryDir app, system; QVERIFY(app.isValid() && system.isValid());
        const QStringList candidates = PcanRuntime::candidatePaths(app.path(), system.path());
        const QString sys = candidates[0], local = candidates[1];
        QCOMPARE(sys, QDir::cleanPath(system.filePath("PCANBasic.dll")));
        QStringList loaded, verified;
        PcanRuntime::LoadAttempt result{true, 0, {}, {}, QStringLiteral("10.1.2.3")};
        const auto loader = [&](const QString& path) { loaded << path; auto r = result; if (r.loaded && r.loadedPath.isEmpty()) r.loadedPath = path; return r; };
        QStringList untrusted; // paths whose signature fails
        const auto verifier = [&](const QString& path) {
            verified << path;
            return untrusted.contains(path) ? PcanRuntime::Trust{false, {}, QStringLiteral("no valid Authenticode signature")}
                                            : PcanRuntime::Trust{true, QStringLiteral("PEAK-System Technik GmbH"), {}};
        };
        // Missing everywhere (the field failure): both locations reported.
        auto report = PcanRuntime::locate(candidates, loader, verifier);
        QCOMPARE(report.problem, Problem::NotFound); QCOMPARE(report.searched.size(), 2); QVERIFY(loaded.isEmpty());
        QVERIFY(PcanRuntime::describe(report).contains("System32") || PcanRuntime::describe(report).contains(QDir::toNativeSeparators(system.path())));
        // Installed by PEAK in System32: used, with signer, real path and version recorded.
        writePe(sys, 0x8664);
        report = PcanRuntime::locate(candidates, loader, verifier);
        QCOMPARE(report.problem, Problem::None); QCOMPARE(report.path, sys); QCOMPARE(loaded, QStringList{sys});
        QCOMPARE(report.signer, QStringLiteral("PEAK-System Technik GmbH"));
        QCOMPARE(report.loadedPath, QDir::toNativeSeparators(sys)); QCOMPARE(report.fileVersion, QStringLiteral("10.1.2.3"));
        // A copy beside the exe does not take precedence over PEAK's installed one.
        writePe(local, 0x8664); loaded.clear();
        report = PcanRuntime::locate(candidates, loader, verifier);
        QCOMPARE(report.path, sys); QCOMPARE(loaded, QStringList{sys});
        // System32 copy not signed by PEAK: never loaded; the signed copy beside the exe is used.
        untrusted = {sys}; loaded.clear();
        report = PcanRuntime::locate(candidates, loader, verifier);
        QCOMPARE(report.problem, Problem::None); QCOMPARE(report.path, local); QCOMPARE(loaded, QStringList{local});
        QVERIFY(report.searched.first().contains("not used"));
        // Neither signed: Untrusted, nothing loaded at all.
        untrusted = {sys, local}; loaded.clear();
        report = PcanRuntime::locate(candidates, loader, verifier);
        QCOMPARE(report.problem, Problem::Untrusted); QCOMPARE(report.path, sys); QVERIFY(loaded.isEmpty());
        QVERIFY(PcanRuntime::describe(report).contains("not a verified PEAK-System file"));
        // No verifier at all: nothing is trusted.
        untrusted.clear();
        QCOMPARE(PcanRuntime::locate(candidates, loader, {}).problem, Problem::Untrusted);
        // Windows mapped another file than the one checked: not used.
        result.loadedPath = QDir::cleanPath(app.filePath("elsewhere/PCANBasic.dll"));
        report = PcanRuntime::locate(candidates, loader, verifier);
        QCOMPARE(report.problem, Problem::Untrusted); QVERIFY(report.detail.contains("not this verified file"));
        result.loadedPath.clear();
        QVERIFY(PcanRuntime::isPeakSigner("PEAK-System Technik GmbH")); QVERIFY(!PcanRuntime::isPeakSigner("Someone Else"));
        QVERIFY(PcanRuntime::isPeakSigner("PEAK - System Technik GmbH")); // the certificate's own spelling
        QVERIFY(!PcanRuntime::isPeakSigner("PEAK-System Technik GmbH Evil")); QVERIFY(!PcanRuntime::isPeakSigner("PEAK"));
        QVERIFY(!PcanRuntime::isPeakSigner(QString()));
        // Only a wrong-architecture file: WrongArchitecture, with its path; never checked or loaded.
        QVERIFY(QFile::remove(local)); writePe(sys, 0x014c); loaded.clear(); verified.clear();
        report = PcanRuntime::locate(candidates, loader, verifier);
        QCOMPARE(report.problem, Problem::WrongArchitecture); QCOMPARE(report.path, sys); QVERIFY(loaded.isEmpty());
        QVERIFY(report.searched.first().contains("32-bit x86"));
        // x64 file whose dependency is missing / other load failures / missing exports.
        writePe(sys, 0x8664);
        result = {false, 126, {}, {}, {}};
        report = PcanRuntime::locate(candidates, loader, verifier);
        QCOMPARE(report.problem, Problem::DependencyMissing); QCOMPARE(report.osError, 126u); QCOMPARE(report.path, sys);
        result = {false, 193, {}, {}, {}};
        QCOMPARE(PcanRuntime::locate(candidates, loader, verifier).problem, Problem::WrongArchitecture);
        result = {false, 5, {}, {}, {}};
        QCOMPARE(PcanRuntime::locate(candidates, loader, verifier).problem, Problem::LoadFailed);
        result = {true, 0, {"CAN_Read", "CAN_SetValue"}, {}, {}};
        report = PcanRuntime::locate(candidates, loader, verifier);
        QCOMPARE(report.problem, Problem::MissingExports); QCOMPARE(report.missingExports, QStringList({"CAN_Read", "CAN_SetValue"}));
        // Version not readable: UNKNOWN, still used.
        result = {true, 0, {}, {}, {}};
        report = PcanRuntime::locate(candidates, loader, verifier);
        QCOMPARE(report.problem, Problem::None); QCOMPARE(report.fileVersion, QStringLiteral("UNKNOWN"));
        QCOMPARE(PcanRuntime::requiredExports().size(), 6);
#ifndef Q_OS_WIN
        QCOMPARE(PcanRuntime::dll().problem, Problem::NotSupported);
#endif
    }
    void preflightProbeIsReadOnlyAndClassifies() {
        using Readiness::Level;
        PcanRuntime::DllReport loaded; loaded.problem = PcanRuntime::Problem::None; loaded.path = "C:/Windows/System32/PCANBasic.dll";
        const QSet<TPCANParameter> readOnly{PCAN_API_VERSION, PCAN_ATTACHED_CHANNELS_COUNT, PCAN_ATTACHED_CHANNELS,
                                            PCAN_CHANNEL_CONDITION, PCAN_CHANNEL_VERSION};
        auto run = [&](ProbeApi& api) {
            const auto items = PcanRuntime::probe(&api, loaded);
            [&] {
                QCOMPARE(api.initializes.load(), 0); QVERIFY(api.sets.isEmpty());
                for (const auto& get : api.gets) QVERIFY2(readOnly.contains(get.second), qPrintable(QString::number(get.second)));
            }();
            return items;
        };
        { // Adapter plugged in and free.
            ProbeApi api; const auto items = run(api);
            QCOMPARE(items.size(), 3);
            QCOMPARE(items[0].level, Level::Ok); QVERIFY(items[0].detail.contains("5.1.0.1194"));
            QCOMPARE(items[1].level, Level::Ok); QVERIFY(items[1].detail.contains("PCAN-USB")); QVERIFY(items[1].detail.contains("1.2.3"));
            QCOMPARE(items[2].level, Level::Ok);
            for (const auto& i : items) QVERIFY(!PcanRuntime::blocksStart(i));
        }
        { // Not plugged in: saveable, but Start is blocked before a session folder exists.
            ProbeApi api; api.count = 0; api.condition = PCAN_CHANNEL_UNAVAILABLE;
            const auto items = run(api);
            QCOMPARE(items[1].level, Level::Ok); QCOMPARE(items[2].level, Level::Warning);
            QVERIFY(items[2].action.contains("Plug in")); QVERIFY(PcanRuntime::blocksStart(items[2]));
        }
        { // Occupied by PCAN-View or another program.
            ProbeApi api; api.condition = PCAN_CHANNEL_PCANVIEW;
            auto items = run(api); QCOMPARE(items[2].level, Level::Warning); QVERIFY(items[2].detail.contains("PCAN-View"));
            ProbeApi other; other.condition = PCAN_CHANNEL_OCCUPIED;
            items = run(other); QCOMPARE(items[2].level, Level::Warning); QVERIFY(PcanRuntime::blocksStart(items[2]));
        }
        { // Driver not installed/loaded: dependency, not a device problem.
            ProbeApi api; api.countStatus = PCAN_ERROR_NODRIVER; api.conditionStatus = PCAN_ERROR_NODRIVER;
            const auto items = run(api);
            QCOMPARE(items[1].level, Level::ActionRequired); QVERIFY(items[1].action.contains(PcanRuntime::driverSetupUrl()));
            QCOMPARE(items[2].level, Level::Unknown);
        }
        { // Older runtime without the attached-channel query; version unknown: no false alarm.
            ProbeApi api; api.countStatus = PCAN_ERROR_ILLPARAMTYPE; api.versionStatus = PCAN_ERROR_ILLPARAMTYPE;
            const auto items = run(api);
            QCOMPARE(items[1].level, Level::Ok); QVERIFY(items[1].detail.contains("UNKNOWN")); QCOMPARE(items[2].level, Level::Ok);
            ProbeApi none; none.countStatus = PCAN_ERROR_ILLPARAMTYPE; none.conditionStatus = PCAN_ERROR_ILLPARAMTYPE;
            const auto unknown = run(none);
            QCOMPARE(unknown[1].level, Level::Unknown); QCOMPARE(unknown[2].level, Level::Unknown);
            QVERIFY(!PcanRuntime::blocksStart(unknown[2]));
        }
        { // DLL missing: no SDK call at all, exact reason and the PEAK download.
            ProbeApi api; PcanRuntime::DllReport missing; missing.problem = PcanRuntime::Problem::DependencyMissing;
            missing.path = "C:/BlueV8/PCANBasic.dll"; missing.searched = {"C:\\BlueV8\\PCANBasic.dll: dependency missing"};
            const auto items = PcanRuntime::probe(&api, missing);
            QVERIFY(api.gets.isEmpty()); QCOMPARE(api.initializes.load(), 0);
            QCOMPARE(items[0].level, Level::ActionRequired); QVERIFY(items[0].detail.contains("depends on"));
            QVERIFY(items[0].action.contains("Device Driver Setup")); QVERIFY(PcanRuntime::blocksStart(items[0]));
            QCOMPARE(items[1].level, Level::Unknown); QCOMPARE(items[2].level, Level::Unknown);
            PcanRuntime::DllReport arch; arch.problem = PcanRuntime::Problem::WrongArchitecture; arch.path = "C:/BlueV8/PCANBasic.dll";
            QVERIFY(PcanRuntime::probe(&api, arch)[0].action.contains("not the x64 library"));
            // A loaded report but an adapter that could not resolve its functions.
            api.loadOK = false;
            QCOMPARE(PcanRuntime::probe(&api, loaded)[0].level, Level::ActionRequired);
        }
    }
    void preflightSystemThresholdsAndFolder() {
        using namespace Readiness;
        QCOMPARE(spaceItem(lowSpaceBytes, "C:\\").level, Level::Ok);
        QCOMPARE(spaceItem(lowSpaceBytes - 1, "C:\\").level, Level::Warning);
        QCOMPARE(spaceItem(criticalSpaceBytes, "C:\\").level, Level::Warning);
        QCOMPARE(spaceItem(criticalSpaceBytes - 1, "C:\\").level, Level::Severe);
        QCOMPARE(spaceItem(0, "C:\\").level, Level::Severe);
        QCOMPARE(spaceItem(-1, "C:\\").level, Level::Unknown);
        QVERIFY(spaceItem(lowSpaceBytes - 1, "C:\\").detail.contains(QString::number(lowSpaceBytes - 1))); // actual bytes shown
        QCOMPARE(spaceItem(2 * lowSpaceBytes, "C:\\", lowSpaceBytes + 1).level, Level::Warning); // ZIP reserve counted
        QCOMPARE(spaceAlert(lowSpaceBytes - 1), Level::Warning); QCOMPARE(spaceAlert(-1), Level::Unknown);

        QTemporaryDir dir; QVERIFY(dir.isValid());
        auto folder = checkCaptureFolder(dir.path());
        QCOMPARE(folder.level, Level::Ok);
        QCOMPARE(QDir(dir.path()).entryList(QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot), QStringList()); // probe removed
        const QString later = dir.filePath("not/yet/captures");
        folder = checkCaptureFolder(later);
        QCOMPARE(folder.level, Level::Ok); QVERIFY(folder.detail.contains("will be created")); QVERIFY(!QFileInfo::exists(later));
        { QFile f(dir.filePath("file")); QVERIFY(f.open(QIODevice::WriteOnly)); }
        QCOMPARE(checkCaptureFolder(dir.filePath("file")).level, Level::ActionRequired);
        QCOMPARE(checkCaptureFolder(QString()).level, Level::ActionRequired);
#ifndef Q_OS_WIN
        const QString locked = dir.filePath("locked"); QVERIFY(QDir().mkdir(locked));
        QVERIFY(QFile::setPermissions(locked, QFileDevice::ReadOwner | QFileDevice::ExeOwner));
        auto restore = qScopeGuard([&] { QFile::setPermissions(locked, QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner); });
        QTemporaryFile probe(QDir(locked).filePath("x-XXXXXX"));
        if (probe.open()) QSKIP("running with privileges that ignore folder permissions");
        folder = checkCaptureFolder(locked);
        QCOMPARE(folder.level, Level::ActionRequired); QVERIFY(folder.action.contains("Change"));
        QCOMPARE(checkCaptureFolder(QDir(locked).filePath("captures")).level, Level::ActionRequired);
#endif
        QCOMPARE(checkDiskSpace(dir.filePath("missing/sub")).key, QStringLiteral("disk_space"));
        QVERIFY(checkDiskSpace(dir.filePath("missing/sub")).level != Level::ActionRequired);
    }
    void preflightPowerRules() {
        using namespace Readiness;
        auto power = [](int battery, int percent, int ac, bool charging = false) {
            Power p; p.supported = true; p.queried = true; p.battery = battery; p.percent = percent; p.ac = ac; p.charging = charging; return p;
        };
        QCOMPARE(powerItem(Power{}).level, Level::NotApplicable);
        Power failed; failed.supported = true;
        QCOMPARE(powerItem(failed).level, Level::Unknown); QVERIFY(!batteryBelow(failed, 100));
        QCOMPARE(powerItem(power(0, -1, 1)).level, Level::NotApplicable); // desktop: N/A, no error
        QVERIFY(powerItem(power(0, -1, 1)).detail.contains("desktop")); QVERIFY(!batteryBelow(power(0, 10, 0), 50));
        // Issue #22 7783328597: the check fails only below 20% and not plugged in; the notice starts below 50%.
        QCOMPARE(batteryNoticePercent, 50); QCOMPARE(batteryFailPercent, 20);
        for (int percent : {100, 59, 49, 20}) {
            QCOMPARE(powerItem(power(1, percent, 0)).level, Level::Ok); QVERIFY(powerItem(power(1, percent, 0)).action.isEmpty());
        }
        QCOMPARE(powerItem(power(1, 19, 0)).level, Level::Severe); QVERIFY(powerItem(power(1, 19, 0)).action.contains("20%"));
        QVERIFY(!ready({powerItem(power(1, 19, 0))})); QVERIFY(ready({powerItem(power(1, 20, 0))}));
        QVERIFY(!batteryBelow(power(1, 50, 0), 50)); QVERIFY(batteryBelow(power(1, 49, 0), 50));
        // Plugged in: never, whatever the charge.
        QCOMPARE(powerItem(power(1, 5, 1, true)).level, Level::Ok); QVERIFY(!batteryBelow(power(1, 5, 1, true), 50));
        QVERIFY(powerItem(power(1, 5, 1, true)).detail.contains("charging"));
        // Unknown states alone never fail; a known low charge does, plugged in or not unknown.
        QCOMPARE(powerItem(power(1, -1, 0)).level, Level::Unknown); QVERIFY(!batteryBelow(power(1, -1, 0), 50));
        QCOMPARE(powerItem(power(-1, -1, -1)).level, Level::Unknown);
        QCOMPARE(powerItem(power(1, 50, -1)).level, Level::Unknown);
        QCOMPARE(powerItem(power(1, 10, -1)).level, Level::Severe);
#ifndef Q_OS_WIN
        QVERIFY(!queryPower().supported);
#endif
    }
    void preflightPanelBeforeStart() {
        using Readiness::Level;
        QTemporaryDir dir; QVERIFY(dir.isValid());
        CaptureLocation::setRoot(dir.path());
        auto cleanup = qScopeGuard([] { CaptureLocation::setRoot(QString()); PcanRuntime::setCheckForTest({}); });
        QList<Readiness::Item> pcan = pcanItems(Level::Ok, Level::Ok), system{item("capture_folder", Level::Ok), item("disk_space", Level::Ok), item("power", Level::NotApplicable)};
        std::atomic<int> refreshes{0};
        PcanRuntime::setCheckForTest([&](bool refresh) { if (refresh) ++refreshes; return pcan; });
        ReadinessPanel panel;
        QStringList shown; int answer = QMessageBox::No;
        panel.messageForTest = [&](const QString& title, const QString& text, bool question) { shown << title + "|" + text; return question ? answer : 0; };
        QString folderSeen;
        panel.systemChecksForTest = [&](const QString& folder) { folderSeen = folder; return system; };
        Readiness::Power power; // not this PC's own battery
        panel.powerForTest = [&] { return power; };
        auto start = [&](CANConnection* connection = nullptr) {
            int result = -1; shown.clear();
            panel.checkBeforeStart(connection, [&](bool go) { result = go; });
            [&] { QTRY_VERIFY_WITH_TIMEOUT(result >= 0, 4000); }();
            return result;
        };
        QCOMPARE(start(), 1); QVERIFY(shown.isEmpty()); QCOMPARE(folderSeen, dir.path()); QVERIFY(refreshes.load() >= 1);
        QCOMPARE(panel.items().size(), 6);
        pcan = pcanItems(Level::ActionRequired, Level::Unknown);
        QCOMPARE(start(), 0); QCOMPARE(shown.size(), 1); QVERIFY(shown[0].startsWith("Capture not started")); QVERIFY(shown[0].contains("fix pcan_runtime"));
        pcan = pcanItems(Level::Ok, Level::Warning); // adapter not plugged in
        QCOMPARE(start(), 0); QVERIFY(shown[0].contains("pcan_device"));
        pcan = pcanItems(Level::Ok, Level::Unknown); // unknown condition: Start's own checks decide
        QCOMPARE(start(), 1); QVERIFY(shown.isEmpty());
        pcan = pcanItems(Level::Ok, Level::Ok);
        system[1] = item("disk_space", Level::Warning); system[2] = item("power", Level::Severe);
        // Maintainer 7535439840 (issue #4): the "Start the capture anyway?" question stays; it is the warning.
        answer = QMessageBox::No;
        QCOMPARE(start(), 0); QCOMPARE(shown.size(), 1); QVERIFY(shown[0].startsWith("Start capture?"));
        QVERIFY(shown[0].contains("fix disk_space")); QVERIFY(!shown[0].contains("fix power"));
        answer = QMessageBox::Yes;
        QCOMPARE(start(), 1);
        // Issue #22 7783328597: a low battery never asks and never holds up Start; one notice says it.
        system[1] = item("disk_space", Level::Ok);
        QCOMPARE(start(), 1); QVERIFY(shown.isEmpty());
        power.supported = power.queried = true; power.battery = 1; power.ac = 0; power.percent = 43;
        QCOMPARE(start(), 1); QTRY_COMPARE(shown.size(), 1);
        QVERIFY(shown[0].startsWith("Battery|")); QVERIFY(shown[0].contains("43%"));
        QCOMPARE(start(), 1); QTest::qWait(50); QVERIFY(shown.isEmpty()); // closed less than 30 minutes ago
        power = {};
        system[0] = item("capture_folder", Level::ActionRequired); // not writable: no question, refused
        QCOMPARE(start(), 0); QVERIFY(shown[0].startsWith("Capture not started"));
        // A connection whose adapter could not load PCANBasic.dll at creation is refused even
        // when the runtime is installed now: it asks for a restart instead of failing at Start.
        system = {item("capture_folder", Level::Ok), item("disk_space", Level::Ok), item("power", Level::Ok)};
        auto api = std::make_shared<FakeApi>(); api->loadOK = false;
        PCANBasicConnection connection("PCAN_USBBUS1", 500000, dir.path(), api);
        QCOMPARE(start(&connection), 0); QVERIFY(shown[0].contains("Close and reopen BlueV8"));
        api->loadOK = true;
        QCOMPARE(start(&connection), 1); QCOMPARE(api->initializes.load(), 0); QVERIFY(api->sets.isEmpty());
        QVERIFY(QDir(dir.path()).entryList(QDir::Dirs | QDir::NoDotAndDotDot).isEmpty()); // no session folder
        // Issue #22: the default connection is made before the PEAK driver is installed on a new PC.
        // Recheck, or Start's own check, loads the runtime into it; no restart of BlueV8.
        auto* manager = CANConManager::getInstance();
        for (const bool recheck : {true, false}) {
            auto late = std::make_shared<FakeApi>(); late->loadOK = false;
            PCANBasicConnection early("PCAN_USBBUS1", 500000, dir.path(), late);
            manager->add(&early);
            auto removeEarly = qScopeGuard([&] { manager->remove(&early); });
            pcan = pcanItems(Level::ActionRequired, Level::Unknown); // not installed yet: not tried
            QCOMPARE(start(&early), 0); QCOMPARE(late->reloads, 0); QVERIFY(!early.supportsActiveLiveInput());
            late->installed = true;
            pcan = pcanItems(Level::Ok, Level::Ok);
            if (recheck) {
                panel.refresh(true);
                QTRY_VERIFY_WITH_TIMEOUT(!panel.checking(), 4000);
                QVERIFY(early.runtimeAvailable());
            }
            QCOMPARE(start(&early), 1); QVERIFY(shown.isEmpty()); QVERIFY(early.runtimeAvailable());
            QCOMPARE(late->reloads, 1); QCOMPARE(late->initializes.load(), 0);
        }
        // The startup summary never opens a dialog.
        shown.clear(); panel.refresh();
        QTRY_VERIFY_WITH_TIMEOUT(!panel.checking(), 4000);
        QVERIFY(shown.isEmpty());
        // Issue #4 7552123787: "Ready: Yes" / "Ready: No" with an alert icon; Details lists the items.
        QVERIFY(panel.findChild<QLabel*>("lblReadinessSummary")->text().contains("Ready: Yes"));
        QVERIFY(panel.findChild<QLabel*>("lblReadinessAlert")->isHidden());
        QVERIFY(panel.findChild<QPushButton*>("btnReadinessDetails"));
        system[2] = item("power", Level::Warning);
        panel.refresh();
        QTRY_VERIFY_WITH_TIMEOUT(!panel.checking(), 4000);
        QVERIFY(panel.findChild<QLabel*>("lblReadinessSummary")->text().contains("Ready: No"));
        QVERIFY(!panel.findChild<QLabel*>("lblReadinessSummary")->text().contains("power")); // the item is in Details
        QVERIFY(panel.findChild<QLabel*>("lblReadinessSummary")->toolTip().contains("power"));
        QVERIFY(!panel.findChild<QLabel*>("lblReadinessAlert")->isHidden());
        QVERIFY(!panel.findChild<QLabel*>("lblReadinessAlert")->pixmap().isNull());
        QVERIFY(shown.isEmpty());
        system[2] = item("power", Level::Unknown); // unknown is not a warning
        panel.refresh();
        QTRY_VERIFY_WITH_TIMEOUT(!panel.checking(), 4000);
        QVERIFY(panel.findChild<QLabel*>("lblReadinessSummary")->text().contains("Ready: Yes"));
        QVERIFY(panel.findChild<QLabel*>("lblReadinessAlert")->isHidden());
        QCOMPARE(Readiness::summary({}), QStringLiteral("Ready: checking…"));
        QVERIFY(Readiness::ready({})); QVERIFY(!Readiness::ready({item("x", Level::ActionRequired)}));
        QVERIFY(!Readiness::ready({item("x", Level::Severe)})); QVERIFY(Readiness::ready({item("x", Level::NotApplicable)}));
        // Issue #4 7538044052: no separate Capture Folder row (the folder is set in BlueV8 Settings).
        for (const char* gone : {"lblCaptureFolder", "btnOpenCaptureFolder", "btnCopyCaptureFolder",
                                 "btnChangeCaptureFolder", "btnOpenLegacyCaptures"})
            QVERIFY2(!panel.findChild<QWidget*>(gone), gone);
    }
    void preflightMonitorAlertsOnlyOnChange() {
        using Readiness::Level;
        QTemporaryDir dir; QVERIFY(dir.isValid());
        CaptureLocation::setRoot(dir.path());
        auto cleanup = qScopeGuard([] { CaptureLocation::setRoot(QString()); });
        ReadinessPanel panel;
        QStringList alerts;
        panel.messageForTest = [&](const QString&, const QString& text, bool) { alerts << text; return 0; };
        bool active = true; qint64 space = 10 * Readiness::lowSpaceBytes;
        Readiness::Power power; power.supported = power.queried = true; power.battery = 1; power.percent = 90; power.ac = 1;
        panel.captureActiveForTest = [&] { return active; };
        panel.spaceForTest = [&](const QString&) { return space; };
        panel.powerForTest = [&] { return power; };
        auto tick = [&] {
            const int before = alerts.size();
            panel.monitorTick();
            [&] { QTRY_VERIFY_WITH_TIMEOUT(!panel.monitoring(), 4000); }();
            return alerts.size() - before;
        };
        QCOMPARE(tick(), 0);
        space = Readiness::lowSpaceBytes - 1;                   // crosses 1 GiB: one alert
        QCOMPARE(tick(), 1); QVERIFY(alerts.last().contains(QString::number(Readiness::lowSpaceBytes - 1)));
        QVERIFY(alerts.last().contains("no data is deleted"));
        space = Readiness::lowSpaceBytes / 2;                   // same level: quiet
        QCOMPARE(tick(), 0);
        space = Readiness::criticalSpaceBytes - 1;              // crosses 256 MiB: one more
        QCOMPARE(tick(), 1);
        QCOMPARE(tick(), 0);
        // Issue #22 7783328597: below 50% and not plugged in, one notice; after it is closed none for 30
        // minutes, not for a lower charge or the next capture either.
        QCOMPARE(panel.batteryQuietMs, qint64(30 * 60 * 1000));
        power.ac = 0; power.percent = 50; QCOMPARE(tick(), 0);
        power.percent = 49; QCOMPARE(tick(), 1); QVERIFY(alerts.last().contains("49%"));
        power.percent = 14; QCOMPARE(tick(), 0);
        space = -1; QCOMPARE(tick(), 0);                        // a failed query is not an alert
        active = false; QCOMPARE(tick(), 0);                    // capture ended: the space alert is reset
        space = Readiness::criticalSpaceBytes - 1;
        active = true; QCOMPARE(tick(), 1); QVERIFY(alerts.last().contains("Disk space")); // next capture alerts again
        panel.batteryQuietMs = 0; QCOMPARE(tick(), 1); QVERIFY(alerts.last().contains("14%"));
        power.ac = 1; QCOMPARE(tick(), 0);                      // plugged in
    }
    // Issue #22 7783328597: the notice is a window beside the program, not in its way: not modal, the main
    // window stays usable and focused; only one at a time, and the 30 minutes run from when it is closed.
    void batteryNoticeBlocksNothing() {
        QWidget window; auto* layout = new QVBoxLayout(&window);
        auto* stop = new QPushButton("Stop", &window); layout->addWidget(stop);
        ReadinessPanel panel(&window); layout->addWidget(&panel);
        window.show(); QVERIFY(QTest::qWaitForWindowExposed(&window));
        Readiness::Power power; power.supported = power.queried = true; power.battery = 1; power.ac = 0; power.percent = 30;
        const auto boxes = [&] { return window.findChildren<QMessageBox*>("batteryNotice").size(); };
        panel.batteryNotice(power); QCOMPARE(boxes(), 1);
        QPointer<QMessageBox> box = window.findChild<QMessageBox*>("batteryNotice");
        QVERIFY(box->isVisible()); QCOMPARE(box->windowModality(), Qt::NonModal); QVERIFY(!box->isModal());
        QVERIFY(!QApplication::activeModalWidget());
        int stops = 0; connect(stop, &QPushButton::clicked, &window, [&] { ++stops; });
        QTest::mouseClick(stop, Qt::LeftButton); QCOMPARE(stops, 1);
        panel.batteryQuietMs = 0; panel.batteryNotice(power); QCOMPARE(boxes(), 1); // still open: no second one
        panel.batteryQuietMs = 30 * 60 * 1000;
        box->close(); QTRY_VERIFY(!box);
        panel.batteryNotice(power); QCOMPARE(boxes(), 0);
        panel.batteryQuietMs = 0; panel.batteryNotice(power); QCOMPARE(boxes(), 1);
    }
    // Audit of issue #2: the capture folder cannot change from the pre-Start check until the
    // session is finalized; the session is created where it was checked, and the space monitor
    // watches the drive the session writes to.
    void preflightCaptureFolderFixedForSession() {
        using Readiness::Level;
        QTemporaryDir dir; QVERIFY(dir.isValid());
        const QString checked = dir.filePath("checked"), later = dir.filePath("later");
        QVERIFY(QDir().mkpath(checked)); QVERIFY(QDir().mkpath(later));
        CaptureLocation::setRoot(checked);
        auto cleanup = qScopeGuard([] { CaptureLocation::setRoot(QString()); PcanRuntime::setCheckForTest({}); });
        PcanRuntime::setCheckForTest([](bool) { return pcanItems(Level::Ok, Level::Ok); });
        ReadinessPanel panel;
        QStringList shown;
        panel.messageForTest = [&](const QString& title, const QString&, bool) { shown << title; return 0; };
        panel.powerForTest = [] { return Readiness::Power{}; };
        bool busy = false;
        panel.captureBusyForTest = [&] { return busy; };
        QVERIFY(!panel.captureFolderLocked());
        // While the pre-Start check runs, the folder is fixed.
        std::atomic_bool release{false};
        panel.systemChecksForTest = [&](const QString&) {
            while (!release.load()) QThread::msleep(5);
            return QList<Readiness::Item>{item("capture_folder", Level::Ok), item("disk_space", Level::Ok), item("power", Level::Ok)};
        };
        int result = -1;
        panel.checkBeforeStart(nullptr, [&](bool go) { result = go; busy = go; }); // go: the Start is now in flight
        QVERIFY(panel.captureFolderLocked());
        panel.chooseCaptureFolder(); // refused before any dialog opens
        QCOMPARE(shown, QStringList{"Capture folder fixed"});
        QCOMPARE(panel.sessionRoot(), checked);
        release = true;
        QTRY_COMPARE_WITH_TIMEOUT(result, 1, 4000);
        // The Start it triggered keeps the folder fixed until the session is finalized.
        QVERIFY(panel.captureFolderLocked());
        shown.clear(); panel.chooseCaptureFolder(); QCOMPARE(shown, QStringList{"Capture folder fixed"});
        QCOMPARE(CaptureLocation::root(), checked);
        // The space monitor looks at the running session's folder, not the setting.
        QString watched;
        panel.captureActiveForTest = [] { return true; };
        panel.captureDirectoryForTest = [&] { return later; };
        panel.spaceForTest = [&](const QString& folder) { watched = folder; return qint64(10) * Readiness::lowSpaceBytes; };
        panel.powerForTest = [] { return Readiness::Power{}; };
        panel.monitorTick(); QTRY_VERIFY_WITH_TIMEOUT(!panel.monitoring(), 4000);
        QCOMPARE(watched, later);
        panel.captureDirectoryForTest = [] { return QString(); }; // not known yet: the checked folder
        panel.monitorTick(); QTRY_VERIFY_WITH_TIMEOUT(!panel.monitoring(), 4000);
        QCOMPARE(watched, checked);
        // Finalized: the folder can be changed again.
        busy = false;
        QVERIFY(!panel.captureFolderLocked());
        // The real lock condition: a PCAN session that is running locks, a stopped one does not.
        panel.captureBusyForTest = {};
        auto api = std::make_shared<FakeApi>();
        auto* connection = new PCANBasicConnection("PCAN_USBBUS1", 500000, QString(), api);
        CANConManager::getInstance()->add(connection);
        auto removeConnection = qScopeGuard([&] {
            CANConManager::getInstance()->remove(connection);
            if (connection->captureControlState().active) connection->stopCapture();
            delete connection;
        });
        // The session goes where the check approved, even if the setting changed in between.
        connection->setNextSessionRoot(checked);
        CaptureLocation::setRoot(later);
        QVERIFY(startAndWait(*connection, "fixed-folder"));
        QVERIFY(connection->sessionDirectory().startsWith(checked + "/"));
        QVERIFY(QDir(later).entryList(QDir::Dirs | QDir::NoDotAndDotDot).isEmpty());
        QVERIFY(panel.captureFolderLocked());
        QVERIFY(connection->stopCapture());
        QTRY_VERIFY_WITH_TIMEOUT(!panel.captureFolderLocked(), 4000);
        QVERIFY(!api->wrongThread.load());
    }
    void preflightDriverDownloadPrompt() {
        using Readiness::Level;
        auto cleanup = qScopeGuard([] { PcanRuntime::setCheckForTest({}); });
        ReadinessPanel panel;
        panel.systemChecksForTest = [](const QString&) { return QList<Readiness::Item>{}; };
        auto check = [&](Level api, Level driver, Level device) {
            PcanRuntime::setCheckForTest([=](bool) {
                return QList<Readiness::Item>{item("pcan_runtime", api), item("pcan_driver", driver),
                                              item("pcan_device", device)};
            });
            panel.refresh(true);
            QTRY_VERIFY_WITH_TIMEOUT(!panel.checking(), 4000);
        };
        auto prompt = [&] { return panel.findChild<QMessageBox*>("pcanDriverPrompt"); };
        check(Level::Ok, Level::Ok, Level::Warning);
        QVERIFY(!prompt()); // unplugged or busy adapter
        check(Level::Ok, Level::Unknown, Level::Unknown);
        QVERIFY(!prompt());
        check(Level::ActionRequired, Level::Unknown, Level::Unknown);
        QVERIFY(prompt() && prompt()->isVisible() && !prompt()->isModal());
        QVERIFY(prompt()->text().contains("PCAN-Basic"));
        bool hasDownload = false;
        for (auto *button : prompt()->buttons())
            if (button->text() == QStringLiteral("Download Driver")) hasDownload = true;
        QVERIFY(hasDownload);
        prompt()->close();
        QTRY_VERIFY(!prompt());
        check(Level::ActionRequired, Level::Unknown, Level::Unknown);
        QVERIFY(!prompt());
        check(Level::Ok, Level::Ok, Level::Ok);
        check(Level::Ok, Level::ActionRequired, Level::Unknown);
        QVERIFY(prompt() && prompt()->text().contains("driver"));
        check(Level::Ok, Level::Ok, Level::Ok);
        QTRY_VERIFY(!prompt());
    }

    void preflightConnectionDialogShowsDependencyState() {
        using Readiness::Level;
        auto cleanup = qScopeGuard([] { PcanRuntime::setCheckForTest({}); });
        QList<Readiness::Item> pcan = pcanItems(Level::ActionRequired, Level::Unknown);
        PcanRuntime::setCheckForTest([&](bool) { return pcan; });
        QVector<QString> gvret, kayak;
        NewConnectionDialog dialog(&gvret, &kayak);
        auto* radio = dialog.findChild<QRadioButton*>("rbPCANBasic");
        auto* ok = dialog.findChild<QPushButton*>("btnOK");
        QVERIFY(radio && ok); QVERIFY(radio->isEnabled());
        QVERIFY(radio->isChecked());
        QCOMPARE(dialog.getPortName(), QStringLiteral("PCAN_USBBUS1"));
        QTRY_VERIFY_WITH_TIMEOUT(!dialog.pcanCheckRunning(), 4000);
        QVERIFY(dialog.pcanCheckText().contains("Dependency missing"));
        QVERIFY(dialog.pcanCheckText().contains("fix pcan_runtime"));
        QVERIFY(dialog.pcanCheckText().contains(PcanRuntime::driverSetupUrl()));
        QVERIFY(dialog.pcanCheckBlocksStart()); QVERIFY(ok->text().contains("dependency missing"));
        QCOMPARE(dialog.getConnectionType(), CANCon::PCAN_BASIC); QVERIFY(ok->isEnabled()); // config can still be saved
        pcan = pcanItems(Level::Ok, Level::Warning);
        dialog.findChild<QLabel*>("lblPcanCheck")->linkActivated("recheck");
        QTRY_VERIFY_WITH_TIMEOUT(!dialog.pcanCheckRunning(), 4000);
        QVERIFY(dialog.pcanCheckText().contains("Device not ready")); QVERIFY(ok->text().contains("device not detected"));
        pcan = pcanItems(Level::Ok, Level::Ok);
        dialog.findChild<QLabel*>("lblPcanCheck")->linkActivated("recheck");
        QTRY_VERIFY_WITH_TIMEOUT(!dialog.pcanCheckRunning(), 4000);
        QVERIFY(!dialog.pcanCheckBlocksStart()); QCOMPARE(ok->text(), QStringLiteral("Create New Connection"));
        dialog.findChild<QRadioButton*>("rbGVRET")->click();
        QCOMPARE(dialog.getConnectionType(), CANCon::GVRET_SERIAL);
        QVERIFY(dialog.pcanCheckText().isEmpty()); QCOMPARE(ok->text(), QStringLiteral("Create New Connection"));
    }
    void preflightFieldDefaultsAndCaptureFolder() {
        QSettings cfg;
        const auto saved = cfg.value("Main/SaveRestoreConnections");
        auto restore = qScopeGuard([&] {
            QSettings s; s.setValue("Main/SaveRestoreConnections", saved); s.remove("Main/FieldDefaultsVersion");
            s.remove("LogNotes/AskOnCapture"); CaptureLocation::setRoot(QString());
        });
        // Values written by an earlier build's first start are switched once ...
        cfg.remove("Main/FieldDefaultsVersion");
        cfg.setValue("Main/SaveRestoreConnections", false); cfg.setValue("LogNotes/AskOnCapture", true);
        CaptureLocation::applyFieldDefaults();
        QCOMPARE(cfg.value("Main/SaveRestoreConnections").toBool(), true);
        QCOMPARE(cfg.value("LogNotes/AskOnCapture").toBool(), false);
        // ... and a later explicit choice is kept.
        cfg.setValue("Main/SaveRestoreConnections", false); cfg.setValue("LogNotes/AskOnCapture", true);
        CaptureLocation::applyFieldDefaults();
        QCOMPARE(cfg.value("Main/SaveRestoreConnections").toBool(), false);
        QCOMPARE(cfg.value("LogNotes/AskOnCapture").toBool(), true);
        // Default capture folder beside the executable; a chosen one persists; empty resets.
        QCOMPARE(CaptureLocation::root(), QDir::cleanPath(QCoreApplication::applicationDirPath() + "/captures"));
        QTemporaryDir dir; QVERIFY(dir.isValid());
        CaptureLocation::setRoot(dir.path() + "/x/../chosen");
        QCOMPARE(CaptureLocation::root(), QDir::cleanPath(dir.path() + "/chosen"));
        // A connection created without an explicit root writes its session there.
        auto api = std::make_shared<FakeApi>();
        PCANBasicConnection connection("PCAN_USBBUS1", 500000, QString(), api);
        QVERIFY(startAndWait(connection, "Cruise"));
        QVERIFY(connection.sessionDirectory().startsWith(QDir::cleanPath(dir.path() + "/chosen") + "/"));
        QVERIFY(connection.stopCapture());
        CaptureLocation::setRoot(QString());
        QCOMPARE(CaptureLocation::root(), CaptureLocation::defaultRoot());
    }
    // Issue #22: the PCAN-Basic connection is in the list from the first start, and only there
    // when the list would be empty. It is not started.
    void defaultPcanConnectionInEmptyList() {
        guiApis.clear();
        QSettings cfg;
        auto restore = qScopeGuard([] {
            guiApiFactory = {}; guiSerialFactory = {}; guiApis.clear();
            QSettings s; s.setValue("Main/SaveRestoreConnections", false); s.remove("connections");
        });
        guiApiFactory = [] { return std::make_shared<FakeApi>(); };
        guiCaptureRoot = QString();
        cfg.setValue("Main/SaveRestoreConnections", true);
        // A first start (nothing saved), and a PC where an earlier version saved an empty list.
        for (const bool emptySaved : {false, true}) {
            cfg.remove("connections");
            if (emptySaved)
                for (const char* key : {"portNames", "driverNames", "devTypes", "serialSpeeds", "busSpeeds",
                                        "DataRates", "CanFds", "listenOnlys", "actives"})
                    cfg.setValue(QStringLiteral("connections/") + key, QVariantList());
            ConnectionWindow window; window.rxBroadcastGVRET->close(); window.rxBroadcastKayak->close();
            QCOMPARE(window.connModel->rowCount(), 1);
            auto* connection = window.connModel->getAtIdx(0);
            QCOMPARE(connection->getType(), CANCon::PCAN_BASIC);
            QCOMPARE(connection->getPort(), QStringLiteral("PCAN_USBBUS1"));
            QCOMPARE(static_cast<PCANBasicConnection*>(connection)->requestedBitrate(), 500000);
            QVERIFY(!connection->captureControlState().active);
            QCOMPARE(guiApis.last()->initializes.load(), 0);
            QCOMPARE(QSettings().value("connections/portNames").toStringList(), QStringList{"PCAN_USBBUS1"});
            QCOMPARE(QSettings().value("connections/busSpeeds").toList(), QVariantList{500000});
            QVERIFY(!window.findChild<QMessageBox*>("connectionRestoreWarning"));
            clearConnections(window);
        }
        // Saved connections stay as they are: no PCAN is added to them.
        cfg.remove("connections"); seedSavedSerialConnections(cfg);
        guiSerialFactory = [](QString port, QString driver, int serial, int bus, bool fd, int data, bool listen, bool active) {
            return new SavedBusConnection(port, driver, serial, bus, fd, data, listen, active);
        };
        {
            ConnectionWindow window; window.rxBroadcastGVRET->close(); window.rxBroadcastKayak->close();
            QCOMPARE(window.connModel->rowCount(), 2);
            for (int i = 0; i < 2; ++i) QCOMPARE(window.connModel->getAtIdx(i)->getType(), CANCon::SERIALBUS);
            clearConnections(window);
        }
        // One that cannot be restored is not replaced either, and the saved list is kept.
        cfg.remove("connections"); seedSavedSerialConnections(cfg); guiSerialFactory = {};
        const QVariantMap kept = savedConnectionSettings();
        {
            ConnectionWindow window; window.rxBroadcastGVRET->close(); window.rxBroadcastKayak->close();
            QCOMPARE(window.connModel->rowCount(), 0);
        }
        QCOMPARE(savedConnectionSettings(), kept);
        // Preferences: connections are not loaded at start.
        cfg.remove("connections"); cfg.setValue("Main/SaveRestoreConnections", false);
        ConnectionWindow window; window.rxBroadcastGVRET->close(); window.rxBroadcastKayak->close();
        QCOMPARE(window.connModel->rowCount(), 0);
    }
    void preflightConnectionsSavedImmediately() {
        guiApis.clear();
        QSettings cfg;
        auto restore = qScopeGuard([] { QSettings s; s.setValue("Main/SaveRestoreConnections", false); s.remove("connections"); });
        cfg.remove("connections");
        cfg.setValue("Main/SaveRestoreConnections", true);
        guiApiFactory = [] { return std::make_shared<FakeApi>(); };
        guiCaptureRoot = QString();
        QVariantMap saved;
        {
            ConnectionWindow window; window.rxBroadcastGVRET->close(); window.rxBroadcastKayak->close();
            QCOMPARE(window.connModel->rowCount(), 1); // the default connection (issue #22)
            clearConnections(window);
            auto* connection = window.create(CANCon::PCAN_BASIC, "PCAN_USBBUS1", "", 0, 250000, false, 0, true, true, false);
            QVERIFY(connection);
            window.connModel->add(connection);
            window.persistConnections(); // what handleNewConn does after add
            QCOMPARE(QSettings().value("connections/portNames").toStringList(), QStringList{"PCAN_USBBUS1"});
            QCOMPARE(QSettings().value("connections/busSpeeds").toList().value(0).toInt(), 250000);
            // Restored configuration is not started: no SDK initialization, no capture.
            QCOMPARE(connection->captureControlState().active, false);
            clearConnections(window);
            QCOMPARE(QSettings().value("connections/portNames").toStringList(), QStringList());
            window.connModel->add(window.create(CANCon::PCAN_BASIC, "PCAN_USBBUS1", "", 0, 500000, false, 0, true, true, false));
            window.persistConnections();
            // Keep what was saved, as after a crash or a killed process, then release the
            // fixture's global connection so the next window starts from the settings alone.
            saved = savedConnectionSettings();
            clearConnections(window);
        } // the closing window saves its (now empty) list, as before issue #2
        {
            QSettings writer; writer.beginGroup("connections");
            for (auto it = saved.begin(); it != saved.end(); ++it) writer.setValue(it.key(), it.value());
        }
        ConnectionWindow restored; restored.rxBroadcastGVRET->close(); restored.rxBroadcastKayak->close();
        QCOMPARE(restored.connModel->rowCount(), 1);
        auto* connection = restored.connModel->getAtIdx(0);
        QCOMPARE(connection->getType(), CANCon::PCAN_BASIC);
        QCOMPARE(static_cast<PCANBasicConnection*>(connection)->requestedBitrate(), 500000);
        QVERIFY(!connection->captureControlState().active);
        for (const auto& api : guiApis) QCOMPARE(api->initializes.load(), 0);
        clearConnections(restored);
    }

private slots:
    // ---- Issue #2: System Load monitor (Claude Code) ----
    void systemLoadUnknownIsNeverSafe() {
        using namespace BlueV8Load;
        QCOMPARE(diskNumberOfInstance("1 D: E:"), 1); QCOMPARE(diskNumberOfInstance("0 C:"), 0);
        QCOMPARE(diskNumberOfInstance("10 X:"), 10); QCOMPARE(diskNumberOfInstance("_Total"), -1);
        QCOMPARE(diskNumberOfInstance(""), -1);
        QCOMPARE(busyPercent(100, 1000, 150, 2000).value, 95.0);
        QVERIFY(!busyPercent(0, 1000, 0, 1000).known()); // nothing elapsed
        QVERIFY(!busyPercent(0, 1000, 2000, 1500).known()); // idle beyond total
        QCOMPARE(latencyMs(0.004, 0).state, State::NotApplicable); // no I/O: N/A, not 0 ms
        QCOMPARE(latencyMs(0.004, 4096).value, 4.0);
        QCOMPARE(level(Metric::of(59.9), cpuThresholds()), Level::Ok);
        QCOMPARE(level(Metric::of(60), cpuThresholds()), Level::Warn);
        QCOMPARE(level(Metric::of(85), cpuThresholds()), Level::High);
        QCOMPARE(level(Metric::of(69.9), memoryThresholds()), Level::Ok);
        QCOMPARE(level(Metric::of(90), memoryThresholds()), Level::High);
        QCOMPARE(level(Metric::of(70), diskActiveThresholds()), Level::Warn);
        QCOMPARE(level(Metric::of(14.9), writeLatencyThresholds()), Level::Ok);
        QCOMPARE(level(Metric::of(50), writeLatencyThresholds()), Level::High);
        QCOMPARE(level(Metric{}, cpuThresholds()), Level::Unknown);
        QCOMPARE(level(Metric::na(), writeLatencyThresholds()), Level::Unknown);

        auto& shared = BlueV8Load::shared();
        auto reset = qScopeGuard([&] { shared.enabled = false; publish(Snapshot{}); });
        shared.enabled = false;
        QCOMPARE(healthJson(nowMs()).value("state").toString(), QString("off"));
        QVERIFY(healthJson(nowMs()).value("upload").isObject()); // upload state is logged even when off
        shared.enabled = true; publish(Snapshot{});
        QCOMPARE(healthJson(nowMs()).value("state").toString(), QString("no_sample_yet"));
        Snapshot s; s.sequence = 1; s.observedMs = nowMs(); s.cpu = Metric::of(12.34); s.memory = Metric::of(91);
        s.writeLatencyMs = Metric::na(); s.writeBytesPerSec = Metric::of(0); s.diskWhy = "network drive Z:\\";
        s.writesPerSec = Metric::of(41.26); // issue #22: IOPS in the log
        publish(s);
        auto o = healthJson(nowMs());
        QCOMPARE(o.value("state").toString(), QString("on"));
        QCOMPARE(o.value("cpu_pct").toDouble(), 12.3);
        QCOMPARE(o.value("read_latency_ms").toString(), QString("UNKNOWN"));
        QCOMPARE(o.value("write_latency_ms").toString(), QString("N/A"));
        QCOMPARE(o.value("writes_per_s").toDouble(), 41.3);
        QCOMPARE(o.value("reads_per_s").toString(), QString("UNKNOWN"));
        QCOMPARE(o.value("disk").toString(), QString("UNKNOWN"));
        QVERIFY(o.value("disk_unknown_reason").toString().contains("network"));
        // A stale snapshot is never logged or shown as current values.
        s.observedMs = nowMs() - staleAfterMs(s.intervalMs) - 10; publish(s);
        o = healthJson(nowMs());
        QCOMPARE(o.value("state").toString(), QString("stale")); QVERIFY(!o.contains("cpu_pct"));
        QVERIFY(summaryHtml(s, true, nowMs(), {}, false).contains(QString::fromUtf8("stale")));
        QVERIFY(!summaryHtml(s, true, nowMs(), {}, false).contains("#2e7d32"));
        // The health writer never waits for the sampler: a held lock means "skipped".
        shared.mutex.lock();
        QElapsedTimer t; t.start();
        o = healthJson(nowMs());
        shared.mutex.unlock();
        QCOMPARE(o.value("state").toString(), QString("skipped_busy"));
        QVERIFY(t.elapsed() < 50);
        // Upload state with start and end.
        networkStarted(true);
        o = healthJson(nowMs()).value("upload").toObject();
        QVERIFY(o.value("active").toBool()); QVERIFY(o.value("upload").toBool());
        networkEnded();
        o = healthJson(nowMs()).value("upload").toObject();
        QVERIFY(!o.value("active").toBool());
        QVERIFY(o.value("ended_mono_ms").toInteger() >= o.value("started_mono_ms").toInteger());
        // Main-window line: thresholds as colors, unknown in grey, reused capture counters.
        s.observedMs = nowMs(); s.cpu = Metric::of(90);
        Capture capture; capture.valid = true; capture.overruns = 3; capture.queueOverruns = 1;
        capture.queueDepth = 5; capture.queueCapacity = 64;
        const QString html = summaryHtml(s, true, nowMs(), capture, true);
        QVERIFY(html.contains("#c62828")); // CPU 90% and memory 91%: high
        QVERIFY(html.contains("UNKNOWN")); QVERIFY(html.contains("N/A"));
        QVERIFY(html.contains("<b>Receive OVERRUN</b> 3")); QVERIFY(html.contains("<b>QOVERRUN</b> 1"));
        QVERIFY(html.contains("<b>Backlog</b> 5/64")); QVERIFY(html.contains("R2"));
        // Issue #4 7552123787: the drive only, and no Read / Write words; issue #15 item 2: shown as D:\,
        // issue #22 7772193321: as Active(D:\), names bold, the transfer rate named, no "System Load".
        QVERIFY(html.contains("<b>Active(disk UNKNOWN)</b> ")); // not mapped
        QVERIFY2(html.startsWith("<b>CPU</b> "), qPrintable(html)); QVERIFY(!html.contains("System Load"));
        QVERIFY(html.contains("<b>Memory</b> ")); QVERIFY(html.contains("<b>Queue</b> "));
        QVERIFY(!html.contains("Read/write")); QVERIFY(!html.contains("Capture disk"));
        QVERIFY(html.contains("<b>Latency</b> ")); QVERIFY(html.contains("<b>Speed</b> ")); QVERIFY(html.contains(" MB/s"));
        s.disk = QStringLiteral("D: (PhysicalDisk 1)");
        const QString mapped = summaryHtml(s, true, nowMs(), capture, false);
        QVERIFY2(mapped.contains(QStringLiteral("<b>Active(D:\\)</b> ")), qPrintable(mapped));
        QVERIFY(!mapped.contains("PhysicalDisk"));
        QCOMPARE(driveShown(QStringLiteral("C: (PhysicalDisk 0)")), QStringLiteral("C:\\"));
        QCOMPARE(driveShown(QStringLiteral("d:")), QStringLiteral("d:\\"));
        QCOMPARE(driveShown(QStringLiteral("C:\\mnt\\data (PhysicalDisk 2)")), QStringLiteral("C:\\mnt\\data")); // mounted in a folder
        s.disk.clear();
        QVERIFY(!summaryHtml(Snapshot{}, false, nowMs(), {}, false).contains("#2e7d32"));
        // Issue #22 7783328597: the battery's charge; below 20% and not plugged in it blinks.
        Snapshot b; b.sequence = 1; b.observedMs = nowMs();
        QVERIFY(!summaryHtml(b, true, nowMs(), {}, false).contains("Battery")); // a PC without one
        b.batteryPercent = 55; QVERIFY(!batteryLow(b, nowMs()));
        QVERIFY(summaryHtml(b, true, nowMs(), {}, false).contains("<b>Battery</b> <span style=\"color:#2e7d32\">55%</span>"));
        b.batteryPercent = 20; QVERIFY(!batteryLow(b, nowMs()));
        QVERIFY(summaryHtml(b, true, nowMs(), {}, false).contains("<span style=\"color:#ef6c00\">20%</span>"));
        b.batteryPercent = 19; QVERIFY(batteryLow(b, nowMs()));
        QVERIFY(summaryHtml(b, true, nowMs(), {}, false).contains("<span style=\"color:#c62828\">19%</span>"));
        QVERIFY(summaryHtml(b, true, nowMs(), {}, false, true).contains("background-color:#c62828\">19%</span>"));
        b.pluggedIn = true; QVERIFY(!batteryLow(b, nowMs()));
        QVERIFY(summaryHtml(b, true, nowMs(), {}, false, true).contains("<span style=\"color:#2e7d32\">19%</span> (plugged in)"));
        b.pluggedIn = false; b.observedMs = nowMs() - 60000; QVERIFY(!batteryLow(b, nowMs())); // stale: no old value
        QVERIFY(!summaryHtml(b, true, nowMs(), {}, false, true).contains("Battery"));
        {
            const auto unset = qScopeGuard([] { Sampler::testPower() = {}; });
            static std::atomic_int percent; percent = 12;
            Sampler::testPower() = [] { Readiness::Power p; p.supported = p.queried = true; p.battery = 1; p.ac = 0; p.percent = percent; return p; };
            SystemLoadBar bar(nullptr, 100); bar.setMonitoring(true);
            const auto lit = [&] { return bar.text().contains("background-color"); };
            QTRY_VERIFY_WITH_TIMEOUT(bar.text().contains("12%"), 20000);
            for (int phase = 0; phase < 2; ++phase) { QTRY_VERIFY(lit()); QTRY_VERIFY(!lit() && bar.text().contains("12%")); }
            percent = 60; QTRY_VERIFY_WITH_TIMEOUT(bar.text().contains("60%"), 20000);
            for (int k = 0; k < 12; ++k) { QVERIFY(!lit()); QTest::qWait(100); } // no longer blinks
        }
    }
    void systemLoadSamplerMapsCaptureDisk() {
        using namespace BlueV8Load;
        QTemporaryDir dir; QVERIFY(dir.isValid());
        auto reset = qScopeGuard([] { shared().enabled = false; publish(Snapshot{}); });
        shared().enabled = true; publish(Snapshot{});
        Sampler sampler(200);
        sampler.setFolder(dir.path());
        sampler.start(QThread::LowestPriority);
        Snapshot s;
        QTRY_VERIFY_WITH_TIMEOUT(tryLatest(&s) && s.sequence >= 4, 8000);
        QElapsedTimer stop; stop.start();
        sampler.requestStop();
        QVERIFY(sampler.wait(3000));
        const qint64 stopMs = stop.elapsed();
        const auto text = [](const Metric& m, int decimals = 1) { return json(m, decimals).toVariant().toString(); };
        qInfo().noquote() << QString("System Load sample: cpu=%1 memory=%2 disk='%3' why='%4' active=%5 read_latency=%6 "
                                     "write_latency=%7 read_Bps=%8 write_Bps=%9 queue=%10 reads=%11 writes=%12")
            .arg(text(s.cpu), text(s.memory), s.disk, s.diskWhy, text(s.diskActive), text(s.readLatencyMs, 2),
                 text(s.writeLatencyMs, 2), text(s.readBytesPerSec, 0), text(s.writeBytesPerSec, 0))
            .arg(text(s.queueLength, 2), text(s.readsPerSec), text(s.writesPerSec))
            << QString("sample_ms=%1 failures=%2 sampler_cpu_ms=%3 stop_ms=%4").arg(s.sampleMs).arg(s.failures).arg(s.samplerCpuMs).arg(stopMs);
        QVERIFY(s.cpu.known()); QVERIFY(s.memory.known());
        QVERIFY(stopMs < 1000);
#ifdef Q_OS_WIN
        // The temporary folder is on a local fixed disk on the runner: mapped to its PhysicalDisk.
        QVERIFY2(s.disk.contains("PhysicalDisk"), qPrintable(s.diskWhy));
        QVERIFY2(s.diskActive.known(), qPrintable(s.diskWhy));
        QVERIFY(s.readBytesPerSec.known()); QVERIFY(s.writeBytesPerSec.known()); QVERIFY(s.queueLength.known());
        QVERIFY(s.readsPerSec.known()); QVERIFY(s.writesPerSec.known());
        // Latency is a value when bytes moved that way, N/A when none did; never UNKNOWN here.
        QVERIFY(s.readLatencyMs.state != State::Unknown); QVERIFY(s.writeLatencyMs.state != State::Unknown);
#else
        QVERIFY(s.disk.isEmpty()); QVERIFY(!s.diskActive.known()); QVERIFY(!s.diskWhy.isEmpty());
#endif
        // No capture folder: the disk is UNKNOWN with a reason, CPU and memory still measured.
        publish(Snapshot{}); // drop the first sampler's latest: only the new sampler's own samples count
        Sampler none(200);
        none.start(QThread::LowestPriority);
        QTRY_VERIFY_WITH_TIMEOUT(tryLatest(&s) && s.sequence >= 2, 5000);
        none.requestStop(); QVERIFY(none.wait(3000));
        QVERIFY(s.disk.isEmpty()); QVERIFY(!s.diskWhy.isEmpty()); QVERIFY(!s.diskActive.known());
    }
    // Audit 7488363509 items 3 and 4: one sampler thread at a time, a stopped run's late sample is
    // never published, and disk values for an earlier capture folder are UNKNOWN at once.
    void systemLoadSingleSamplerAndFolderChange() {
        using namespace BlueV8Load;
        const QVariant saved = QSettings().value(SystemLoadBar::settingKey());
        struct Gate { QSemaphore entered, release; std::atomic<int> maxLive{0}; std::atomic<bool> blockNext{false}; };
        const auto gate = std::make_shared<Gate>(); // the sampler thread may outlive a failed check
        auto& maxLive = gate->maxLive;
        auto& blockNext = gate->blockNext;
        auto restore = qScopeGuard([&, gate] {
            gate->release.release(4);
            Sampler::testSampleHook() = nullptr;
            if (saved.isValid()) QSettings().setValue(SystemLoadBar::settingKey(), saved);
            else QSettings().remove(SystemLoadBar::settingKey());
            shared().enabled = false; publish(Snapshot{});
        });
        Sampler::testSampleHook() = [gate] {
            const int live = shared().liveSamplers.load();
            int seen = gate->maxLive.load();
            while (live > seen && !gate->maxLive.compare_exchange_weak(seen, live)) {}
            if (gate->blockNext.exchange(false)) { gate->entered.release(); gate->release.tryAcquire(1, 15000); } // a slow system call
        };
        QTemporaryDir a, b; QVERIFY(a.isValid()); QVERIFY(b.isValid());
        {
            SystemLoadBar bar(nullptr, 200);
            bar.setMonitoring(true);
            bar.setCaptureFolder(a.path());
            Snapshot s;
            QTRY_VERIFY_WITH_TIMEOUT(tryLatest(&s) && s.sequence >= 2 && s.folderEpoch == shared().folderEpoch.load(), 5000);
            // Item 4: the folder moves; until a sample for it exists, the disk is UNKNOWN everywhere.
            const quint64 before = shared().folderEpoch.load();
            blockNext = true;
            bar.setCaptureFolder(b.path());
            QCOMPARE(shared().folderEpoch.load(), before + 1);
            QVERIFY(gate->entered.tryAcquire(1, 5000));
            QVERIFY(tryLatest(&s)); QVERIFY(s.sequence > 0); QVERIFY(s.folderEpoch <= before);
            auto o = healthJson(nowMs());
            QCOMPARE(o.value("state").toString(), QString("on"));
            QCOMPARE(o.value("disk").toString(), QString("UNKNOWN"));
            QCOMPARE(o.value("disk_unknown_reason").toString(), folderChangedReason());
            QCOMPARE(o.value("disk_active_pct").toString(), QString("UNKNOWN"));
            QCOMPARE(o.value("write_latency_ms").toString(), QString("UNKNOWN"));
            QVERIFY(o.contains("cpu_pct")); // CPU and memory are not tied to the folder
            bar.refresh();
            QVERIFY(!bar.text().contains("PhysicalDisk"));
            // Item 3: off while that sample is stuck, then on again at once.
            bar.setMonitoring(false);
            QVERIFY(!shared().enabled.load());
            bar.setMonitoring(true);
            QVERIFY(bar.monitoring()); QVERIFY(bar.waitingForOldSampler());
            QTest::qWait(600); // three intervals: no second thread starts while the old one is stuck
            QCOMPARE(shared().liveSamplers.load(), 1);
            QVERIFY(tryLatest(&s)); QCOMPARE(s.sequence, quint64(0)); // the old values were cleared
            QCOMPARE(healthJson(nowMs()).value("state").toString(), QString("no_sample_yet"));
            bar.refresh();
            QVERIFY(bar.text().contains(QString::fromUtf8("Restarts once the previous sample ends")));
            gate->release.release();
            // The stuck sample ends and is dropped; only then the new sampler starts.
            QTRY_VERIFY_WITH_TIMEOUT(!bar.waitingForOldSampler(), 5000);
            QTRY_VERIFY_WITH_TIMEOUT(tryLatest(&s) && s.sequence >= 1, 5000);
            QCOMPARE(s.generation, shared().generation.load());
            QCOMPARE(s.folderEpoch, shared().folderEpoch.load());
            QCOMPARE(maxLive.load(), 1);
        }
        QTRY_COMPARE_WITH_TIMEOUT(shared().liveSamplers.load(), 0, 5000);
    }
    // Acceptance (maintainer, issue #2): Fake PCAN synthetic load with the monitor off, on, off.
    // Reports the sampler's own CPU, the process CPU and memory difference, frames read/dropped,
    // overruns and Stop time. Short runs on a shared CI machine: the numbers are indicative only.
    void systemLoadOnOffSyntheticCapture() {
        struct Run { bool monitor; quint64 produced = 0, received = 0, left = 0, displayDropped = 0, overruns = 0;
            qint64 wallMs = 0, cpuMs = 0, stopMs = 0, samplerCpuMs = -1, memoryDelta = 0; QStringList states; };
        auto runOnce = [&](bool monitor, Run& r) {
            r.monitor = monitor;
            QTemporaryDir dir; QVERIFY(dir.isValid());
            SystemLoadBar bar(nullptr, 2000);
            bar.setMonitoring(false);
            bar.setCaptureFolder(dir.path());
            auto api = std::make_shared<FakeApi>();
            std::atomic<bool> producing{true};
            std::atomic<quint64> produced{0};
            qint64 nextBurst = 0;
            api->readHook = [&] { // Reader thread: 200 frames every 100 ms, about 2000 frames/s
                if (!producing.load(std::memory_order_relaxed) || !api->records.empty()) return;
                const auto now = PcanHealth::nowMs();
                if (now < nextBurst) return;
                nextBurst = now + 100;
                api->data(200); produced += 200;
            };
            PCANBasicConnection c("PCAN_USBBUS1", 500000, dir.path(), api, 4096);
            auto* manager = CANConManager::getInstance();
            manager->add(&c);
            auto cleanup = qScopeGuard([&] { producing = false; manager->remove(&c); c.stop(); c.prepareForDestruction(); });
            const qint64 memory0 = processMemoryBytes();
            if (monitor) bar.setMonitoring(true);
            QElapsedTimer wall; wall.start();
            const qint64 cpu0 = processCpuMs();
            c.start();
            QCOMPARE(c.getStatus(), CANCon::CONNECTED);
            QTest::qWait(5000); // the GUI thread runs normally: display consumer, bar refresh
            r.memoryDelta = processMemoryBytes() - memory0;
            producing = false;
            QElapsedTimer stop; stop.start();
            c.stop();
            r.stopMs = stop.elapsed();
            r.cpuMs = processCpuMs() - cpu0;
            r.wallMs = wall.elapsed();
            BlueV8Load::Snapshot s;
            if (monitor && BlueV8Load::tryLatest(&s)) r.samplerCpuMs = s.samplerCpuMs;
            bar.setMonitoring(false);
            r.produced = produced; r.left = api->records.size();
            const auto final = QJsonDocument::fromJson(journal(c)).object().value("final_state").toObject();
            r.received = quint64(final.value("received").toInteger());
            r.displayDropped = quint64(final.value("display_dropped").toInteger());
            r.overruns = c.mHealth->overruns.load() + c.mHealth->queueOverruns.load();
            QFile health(QDir(c.sessionDirectory()).filePath("health.jsonl"));
            QVERIFY(health.open(QIODevice::ReadOnly));
            for (const auto& line : health.readAll().split('\n'))
                if (!line.isEmpty()) r.states << QJsonDocument::fromJson(line).object().value("system_load").toObject().value("state").toString();
        };
        Run off1{false}, on{true}, off2{false};
        runOnce(false, off1); if (QTest::currentTestFailed()) return;
        runOnce(true, on); if (QTest::currentTestFailed()) return;
        runOnce(false, off2); if (QTest::currentTestFailed()) return;
        const int cpus = qMax(1, QThread::idealThreadCount());
        const auto pct = [cpus](qint64 cpuMs, qint64 wallMs) { return wallMs > 0 ? 100.0 * double(cpuMs) / double(wallMs) / cpus : 0.0; };
        for (const Run* r : {&off1, &on, &off2})
            qInfo().noquote() << QString("System Load %1: produced=%2 received=%3 left=%4 display_dropped=%5 overruns=%6 "
                                         "process_cpu=%7% of machine (%8 ms / %9 ms, %10 CPUs) memory_delta=%11 KiB stop_ms=%12 sampler_cpu_ms=%13 states=%14")
                .arg(r->monitor ? "ON " : "OFF").arg(r->produced).arg(r->received).arg(r->left).arg(r->displayDropped).arg(r->overruns)
                .arg(pct(r->cpuMs, r->wallMs), 0, 'f', 3).arg(r->cpuMs).arg(r->wallMs).arg(cpus)
                .arg(r->memoryDelta / 1024).arg(r->stopMs).arg(r->samplerCpuMs).arg(r->states.join(','));
        const double samplerPct = on.samplerCpuMs >= 0 ? pct(on.samplerCpuMs, on.wallMs) : -1;
        const double processDelta = pct(on.cpuMs, on.wallMs) - (pct(off1.cpuMs, off1.wallMs) + pct(off2.cpuMs, off2.wallMs)) / 2;
        const qint64 memoryExtra = on.memoryDelta - (off1.memoryDelta + off2.memoryDelta) / 2;
        qInfo().noquote() << QString("System Load acceptance: sampler thread CPU %1 percentage points of the machine; "
                                     "process CPU on-minus-off %2 points (noisy); memory on-minus-off %3 KiB (noisy)")
            .arg(samplerPct, 0, 'f', 4).arg(processDelta, 0, 'f', 3).arg(memoryExtra / 1024);
        for (const Run* r : {&off1, &on, &off2}) {
            QVERIFY(r->produced > 0);
            QCOMPARE(r->received + r->left, r->produced); // the Reader read every frame offered
            QCOMPARE(r->overruns, quint64(0));
            QVERIFY(r->stopMs < 3000);
            QVERIFY(!r->states.isEmpty());
        }
        // The health line says whether the monitor was on, and never shows values while off.
        QVERIFY(!off1.states.contains("on")); QVERIFY(!off2.states.contains("on"));
        QVERIFY(on.states.contains("on"));
        QVERIFY(on.displayDropped <= qMax(off1.displayDropped, off2.displayDropped));
        QVERIFY2(samplerPct >= 0 && samplerPct < 0.5, qPrintable(QString::number(samplerPct)));
    }

};
int main(int argc, char** argv)
{
    if (argc == 3 && QByteArray(argv[1]) == "--diag-lock-helper") {
        QCoreApplication app(argc,argv);
        const QString directory=QString::fromLocal8Bit(argv[2]);
        auto state=std::make_shared<PcanHealth::State>();
        PcanDiagnostics d(directory,{{"session_id",QFileInfo(directory).fileName()},
            {"started_utc",QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs)}, {"original_field","preserve"}},state,[] { return 0; },3);
        d.start();
        if (d.waitUntilReady(2000)!=PcanDiagnostics::Startup::Ready) { d.requestStop(); d.wait(); return 2; }
        fputs("LOCKED\n",stdout); fflush(stdout);
        return app.exec(); // parent deliberately kills this process; no orderly diagnostic cleanup
    }
    QApplication app(argc,argv);
    PcanTest test;
    return QTest::qExec(&test,argc,argv);
}
#include "tst_pcan.moc"
