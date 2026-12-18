// BlueV8 issue #4: the AFM simulation module (logic package, Update/Start/Stop, Shadow and
// Bench modes, capture exclusion). Production panel, worker, QJSEngine, manager and
// MainWindow; only the CAN connections (and, in the isolation build, the PCAN SDK) are fakes.
#include "bluev8settingsdialog.h"
#include "sendsessionwindow.h"
#include <QMenu>
#include <QTabWidget>
#include <QtTest>
#include <QEventLoop>
#include <QApplication>
#include <QCryptographicHash>
#include <QDirIterator>
#include <QCanBus>
#include <QCanBusDevice>
#include <QJSEngine>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QCloseEvent>
#include <QComboBox>
#include <QGridLayout>
#include <QGroupBox>
#include <QCheckBox>
#include <QRadioButton>
#include <QLabel>
#include <QScrollBar>
#include <QAction>
#include <QPushButton>
#include <QTableView>
#include <QMessageBox>
#include <QScopeGuard>
#include "github/githubsettings.h"
#include <QSemaphore>
#include <QStandardPaths>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QThread>
#include <QTimer>
#include <QUdpSocket>
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <memory>
#include "mainwindow.h"
#include "mainsettingsdialog.h"
#include <QRegularExpression>
#include "readinesspanel.h"
#include "capturesessionspanel.h"
#include "systemload.h"
#include "leftstatspanel.h"
#include "displaysettings.h"
#include "r2dialogs.h"
#include <QLineEdit>
#include <QSpinBox>
#include "vehiclestate.h"
#include <QPlainTextEdit>
#include <QToolButton>
#include <QDesktopServices>
#include <QUrl>
#include "connections/pcanruntime.h"
#include "ui_mainwindow.h"
#include "afm/afmlogic.h"
#include "afm/afmsimpanel.h"
#include "github/githubclient.h"
#include "connections/canconmanager.h"
#include "connections/connectionwindow.h"
#include "connections/serialbusconnection.h"
#include "third_party/monocypher/monocypher-ed25519.h"
#ifdef BLUEV8_PCAN_ISOLATION_TESTS
#include "fake_pcan_api.h"
#include "connections/pcansendsink.h"
#include "bus_protocols/diagnosticsettings.h"
#include "bus_protocols/diagnosticnotes.h"
#endif
#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <psapi.h>
#endif
#ifndef BLUEV8_AFM_EXAMPLES_DIR
#define BLUEV8_AFM_EXAMPLES_DIR ""
#endif

namespace {
// A CAN connection with a chosen type/driver that counts what would go on the wire, and an
// optionally faked capture state.
class FakeConnection : public CANConnection
{
public:
    FakeConnection(const QString &driver, CANCon::type type)
        : CANConnection(QStringLiteral("fake-") + driver, driver, type, 0, 500000, false, 0, 1, 65536, false)
    {
        setStatus(CANCon::CONNECTED);
    }
    void setConnected(bool connected) { setStatus(connected ? CANCon::CONNECTED : CANCon::NOT_CONNECTED); }
    CaptureControlState captureControlState() const override { return capture; }
    bool startCapture(const QString &scenario) override
    {
        ++captureStarts;
        capture.scenario = scenario;
        capture.active = true;
        capture.liveInput = false;
        capture.jsInput = false;
        capture.traceClosure = TraceClosure::Active;
        capture.startCompleted = ++capture.startRequest;
        capture.startSucceeded = true;
        return true;
    }
    // Issue #4 7521941631: a capture (Trace ON, as startCapture) whose frames also go to s.
    bool startCaptureWithLiveInput(const QString &scenario, std::shared_ptr<LiveInputSink> s) override
    {
        ++jsCaptureStarts;
        if (refuseJsCapture || !s) return false;
        startCapture(scenario);
        sink = std::move(s);
        capture.jsInput = true;
        return true;
    }
    // Accepted only between operations, like the backend.
    bool requestCaptureStop() override
    {
        if (capture.startInFlight || capture.stopInFlight) return false;
        ++captureStops;
        capture.active = false;
        sink.reset(); // a released session hands over nothing
        capture.releaseUnknown = false;
        capture.deviceReleased = true;
        capture.traceClosure = TraceClosure::ConfirmedOff;
        return true;
    }
    // The live session's frames, as its reader thread would hand them over.
    void offer(const QVector<CommFrame> &frames)
    {
        if (const auto s = sink)
            for (const CommFrame &f : frames) s->offer(f);
    }
    CaptureControlState capture;
    std::shared_ptr<LiveInputSink> sink;
    std::atomic<int> sends{0};
    int captureStarts = 0, captureStops = 0, jsCaptureStarts = 0;
    bool refuseJsCapture = false;
    QMutex sentMutex;
    QVector<CommFrame> sent;

protected:
    void piStarted() override {}
    void piStop() override {}
    void piSuspend(bool) override {}
    void piSetBusSettings(int i, CANBus b) override { setBusConfig(i, b); }
    bool piGetBusSettings(int i, CANBus &b) override { return getBusConfig(i, b); }
    bool piSendFrame(const CommFrame &f) override
    {
        ++sends;
        QMutexLocker lock(&sentMutex);
        sent.append(f);
        return true;
    }
};

// Issue #15 item 6: the count on the main window's Start button, "Start (N)"; -1 when it says something else.
int startsShown(const QPushButton *button)
{
    const auto match = QRegularExpression(QStringLiteral("^Start \\((\\d+)\\)$")).match(button->text());
    return match.hasMatch() ? match.captured(1).toInt() : -1;
}
// Issue #15 item 5: the button's colour as drawn, sampled above its text: green, red or grey.
QString shadeOf(QPushButton *button)
{
    const QImage image = button->grab().toImage();
    const QColor c = image.pixelColor(image.width() / 2, qRound(4 * image.devicePixelRatio()));
    if (qAbs(c.red() - c.green()) < 24 && qAbs(c.green() - c.blue()) < 24) return QStringLiteral("grey");
    return c.green() > c.red() ? QStringLiteral("green") : QStringLiteral("red");
}

QByteArray fromHex(const char *hex) { return QByteArray::fromHex(hex); }
const uint8_t *bytes(const QByteArray &data) { return reinterpret_cast<const uint8_t *>(data.constData()); }

QByteArray publicKeyFor(QByteArray seed)
{
    uint8_t secret[64], pub[32];
    crypto_ed25519_key_pair(secret, pub, reinterpret_cast<uint8_t *>(seed.data()));
    crypto_wipe(secret, sizeof secret);
    return QByteArray(reinterpret_cast<const char *>(pub), 32);
}

QByteArray signWith(QByteArray seed, const QByteArray &message)
{
    uint8_t secret[64], pub[32], signature[64];
    crypto_ed25519_key_pair(secret, pub, reinterpret_cast<uint8_t *>(seed.data()));
    crypto_ed25519_sign(signature, secret, bytes(message), size_t(message.size()));
    crypto_wipe(secret, sizeof secret);
    return QByteArray(reinterpret_cast<const char *>(signature), 64);
}

const QByteArray TestSeed(32, '\x42');
const QByteArray OtherSeed(32, '\x17');
const QString TestKeyId = QStringLiteral("test-key");

QJsonObject packageObject(const QString &version, const QString &script, const QByteArray &seed = TestSeed,
                          const QString &keyId = TestKeyId)
{
    const QString sha = QString::fromLatin1(QCryptographicHash::hash(script.toUtf8(), QCryptographicHash::Sha256).toHex());
    return {{"format", QLatin1String(AfmLogic::Format)}, {"version", version}, {"key", keyId}, {"sha256", sha},
            {"signature", QString::fromLatin1(signWith(seed, AfmLogic::signedMessage(keyId, version, sha)).toBase64())},
            {"script", script}};
}

QByteArray packageBytes(const QJsonObject &object) { return QJsonDocument(object).toJson(QJsonDocument::Compact); }
QByteArray package(const QString &version, const QString &script) { return packageBytes(packageObject(version, script)); }

CommFrame frame(int n, bool received = true)
{
    CommFrame f;
    f.setFrameId(0x123);
    f.setBus(0);
    f.setReceived(received);
    f.setPayload(QByteArray(1, char(n & 0xFF)) + QByteArray("\x11\x22", 2));
    f.setTimeStamp(CommFrame::TimeStamp(0, qint64(n) * 1000));
    return f;
}

QVector<CommFrame> frames(int count, int first = 0)
{
    QVector<CommFrame> list;
    for (int n = first; n < first + count; ++n) list.append(frame(n));
    return list;
}

const QString EchoScript = QStringLiteral("function onFrame(f) { sim.output(0x100 + (f.data[0] & 0xF), [f.data[0]]); }\n");
// Counts and sums data[0] of every frame the logic got, reported at Stop.
const QString SumScript = QStringLiteral("var n = 0, s = 0; function onFrame(f) { n++; s += f.data[0]; }\n"
                                         "function onStop() { sim.note('n=' + n + ' sum=' + s); }\n");

// This process's private memory and CPU time (user + kernel, ms) on Windows; -1 elsewhere.
qint64 privateBytes()
{
#ifdef Q_OS_WIN
    PROCESS_MEMORY_COUNTERS_EX counters{};
    if (GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS *>(&counters), sizeof counters))
        return qint64(counters.PrivateUsage);
#endif
    return -1;
}
qint64 cpuMs()
{
#ifdef Q_OS_WIN
    FILETIME created, exited, kernel, user;
    if (GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user)) {
        auto ticks = [](const FILETIME &t) { return (qint64(t.dwHighDateTime) << 32) | t.dwLowDateTime; };
        return (ticks(kernel) + ticks(user)) / 10000; // 100 ns units
    }
#endif
    return -1;
}
}

// Qt Test 6.8.3 hands every message, from any thread, to its loggers, and its JUnit logger
// keeps them in a list without a lock (fixed upstream in qtbase b4d6892ba5 "QTestLib: fix
// crashes when using qDebug()s from threads with -junitxml", which is not in 6.8.3). The main
// window's frame sender thread prints a debug line per batch of frames, so a run with
// -o ...,junitxml could corrupt the heap and crash now and then. Messages from other threads
// are written to stderr here and never reach Qt Test's loggers; the application itself
// installs no message handler and is not affected. BLUEV8_TEST_RAW_QT_LOG=1 leaves Qt Test's
// logging as it is (the opt-in CI repeat uses it to show the difference).
QtMessageHandler qtTestMessageHandler = nullptr;
QThread *testThread = nullptr;
void guardedMessageHandler(QtMsgType type, const QMessageLogContext &context, const QString &message)
{
    if (QThread::currentThread() == testThread) {
        qtTestMessageHandler(type, context, message);
        return;
    }
    static QMutex mutex;
    const QByteArray line = qFormatLogMessage(type, context, message).toLocal8Bit();
    QMutexLocker lock(&mutex);
    fprintf(stderr, "[other thread] %s\n", line.constData());
    fflush(stderr);
}

#ifdef BLUEV8_PCAN_ISOLATION_TESTS
// PcanDiagnostics opens its sampling to a test class of this name (BLUEV8_PCAN_TEST_HOOKS).
class PcanTest
{
public:
    static void retainSample(PcanDiagnostics &diagnostics, qint64 nowMs) { diagnostics.retain(diagnostics.sample(nowMs)); }
};
#endif

class TestP1Afm : public QObject
{
    Q_OBJECT
    QUrl driverDownload;
    Q_INVOKABLE void recordDriverDownload(const QUrl &url) { driverDownload = url; }
    QTemporaryDir temp;
    MainWindow *window = nullptr;
    bool sendFramesCheckedAtStart = false; // the "Send frames" default, before initTestCase unchecks it
    int dirNumber = 0;
    int fetches = 0;
    QByteArray nextPackage;
    QString nextError;
    bool holdFetch = false; // downloads stay open until the test answers heldFetches
    QList<std::function<void(const QByteArray &, const QString &)>> heldFetches;

    AfmSimPanel::Config config(QVector<CommFrame> offline = {}, QString directory = {})
    {
        AfmSimPanel::Config c;
        c.dataDirectory = directory.isEmpty() ? temp.filePath(QStringLiteral("panel%1").arg(++dirNumber)) : directory;
        c.keys = {{TestKeyId, publicKeyFor(TestSeed)}};
        c.fetch = [this](std::function<void(const QByteArray &, const QString &)> done) {
            ++fetches;
            if (holdFetch) { heldFetches.append(done); return; } // answered later by the test
            done(nextPackage, nextError);
        };
        c.offlineFrames = [offline] { return offline; };
        c.run.callLimitMs = 150;
        return c;
    }
    // A panel with the script installed through the Update button. Its Start replays the
    // offline frames (issue #4 7537201658); a live run is started with startLive.
    std::unique_ptr<AfmSimPanel> panelWith(const QString &script, QVector<CommFrame> offline = {},
                                           const std::function<void(AfmSimPanel::Config &)> &tweak = {})
    {
        AfmSimPanel::Config c = config(std::move(offline));
        if (tweak) tweak(c);
        auto panel = std::make_unique<AfmSimPanel>(c);
        nextPackage = package(QStringLiteral("1.0.0"), script);
        nextError.clear();
        panel->updateButton->click();
        if (!panel->versionLabel->text().contains(QStringLiteral("v1.0.0")))
            qWarning() << "install failed:" << panel->statusLabel->text();
        return panel;
    }
    static QList<QJsonObject> records(const AfmSimPanel &panel)
    {
        QList<QJsonObject> list;
        QFile file(panel.recordPath());
        if (!file.open(QIODevice::ReadOnly)) return list;
        while (!file.atEnd()) list.append(QJsonDocument::fromJson(file.readLine()).object());
        return list;
    }
    // const: chained ["a"]["b"] reads go through QJsonValue, not QJsonValueRef.
    static const QJsonObject lastStop(const AfmSimPanel &panel)
    {
        const auto list = records(panel);
        for (auto it = list.crbegin(); it != list.crend(); ++it)
            if (it->value("event").toString() == QLatin1String("stop")) return *it;
        return {};
    }
    static quint64 processed(const AfmSimPanel &panel) { return panel.mShared ? panel.mShared->inputFrames.load() : 0; }
    // The main window's Start with "Run the logic with Trace Capture" (issue #4 7521941631): with
    // a send session, the only live input of a run (7537201658). The logic's input is what the
    // capture on pcan receives (pcan.offer) and the frames of the other connections.
    static bool startLive(AfmSimPanel &panel, CANConnection &pcan)
    {
        QString refused;
        const auto sink = panel.startWithCapture(&refused);
        if (!sink) {
            qWarning() << "not started:" << refused << panel.statusLabel->text();
            return false;
        }
        const bool started = pcan.startCaptureWithLiveInput(QStringLiteral("test"), sink);
        panel.captureStartRequested(started ? pcan.captureControlState().startRequest : 0);
        return started;
    }
    // A PCAN capture backend (the only kind a capture runs on), in the manager until the guard ends.
    static auto addPcan(FakeConnection &pcan)
    {
        pcan.capture.supported = true;
        CANConManager::getInstance()->add(&pcan);
        return qScopeGuard([&pcan] { CANConManager::getInstance()->remove(&pcan); });
    }

    // The production engine without the panel: replays frames as fast as it can (frame-time
    // clock, no real-time waits) and returns every output and the run summary.
    struct Replay { QVector<AfmSimOutput> outputs; AfmSimSummary summary; bool finished = false; };
    Replay replay(const QString &script, const QVector<CommFrame> &input)
    {
        Replay result;
        auto shared = std::make_shared<AfmSimShared>(100000);
        QThread thread;
        auto *worker = new AfmSimWorker(shared);
        worker->moveToThread(&thread);
        connect(&thread, &QThread::finished, worker, &QObject::deleteLater);
        bool faulted = false;
        QObject context; // queued deliveries end with this function
        connect(worker, &AfmSimWorker::outputsReady, &context, [&] { result.outputs += shared->takeOutputs(); });
        connect(worker, &AfmSimWorker::faulted, &context, [&] { faulted = true; });
        connect(worker, &AfmSimWorker::finished, &context, [&](const AfmSimSummary &s) { result.summary = s; result.finished = true; });
        thread.start();
        // The send groups the script declares, as the app passes them (savvycan-cap#4: a logic with
        // sendGroups faulted here, given none). On as in a new install: none turned off, Engage up, so
        // the groups in engageGroups are off. A list the app would refuse leaves both empty, and the
        // logic's own list then faults the run.
        QStringList groups, engage;
        QString groupsError;
        if (!AfmLogic::declaredGroups(script, &groups, &groupsError, &engage)) groups.clear(), engage.clear();
        QStringList active;
        for (const QString &group : groups)
            if (!engage.contains(group)) active.append(group);
        shared->setActiveGroups(active, false);
        // Replay, outputs queued (as for sending) so every one of them can be compared.
        QMetaObject::invokeMethod(worker, [worker, script, input, groups, engage] {
            worker->begin(script, input, false, true, false, groups, engage);
        });
        quint64 received = 0;
        for (const CommFrame &f : input) received += f.isReceived();
        (void)QTest::qWaitFor([&] { return faulted || shared->inputFrames.load() + shared->filtered.load() == received; }, 20000);
        QMetaObject::invokeMethod(worker, [worker] { worker->finish(); });
        if (!QTest::qWaitFor([&] { return result.finished; }, 10000)) {
            shared->stopping = true;
            shared->interrupt(); // a logic stuck in one call: end it rather than hang the test
        }
        thread.quit();
        thread.wait(5000);
        result.outputs += shared->takeOutputs();
        return result;
    }
    static quint32 number(const QJsonValue &value)
    {
        return value.isString() ? value.toString().toUInt(nullptr, 0) : quint32(value.toInteger());
    }
    static QByteArray byteArray(const QJsonValue &value)
    {
        QByteArray data;
        for (const QJsonValue &b : value.toArray()) data.append(char(b.toInt()));
        return data;
    }
    static QString examplesFolder()
    {
        return qEnvironmentVariable("BLUEV8_AFM_EXAMPLES", QStringLiteral(BLUEV8_AFM_EXAMPLES_DIR));
    }
    // A *.test.json replay vector's input rows [ms, "0x100", [bytes]] as received frames.
    static QVector<CommFrame> vectorInput(const QJsonObject &vector)
    {
        QVector<CommFrame> input;
        for (const QJsonValue &row : vector["input"].toArray()) {
            const QJsonArray item = row.toArray();
            CommFrame f;
            f.setFrameId(number(item[1]));
            f.setPayload(byteArray(item[2]));
            f.setReceived(true);
            f.setTimeStamp(CommFrame::TimeStamp::fromMicroSeconds(qint64(item[0].toDouble() * 1000)));
            input.append(f);
        }
        return input;
    }
    // The vector's logic file as UTF-8 text with LF line ends (a Windows checkout may add CR).
    static QString vectorScript(const QString &vectorPath, const QJsonObject &vector)
    {
        QFile file(QFileInfo(vectorPath).dir().filePath(vector["script"].toString()));
        if (!file.open(QIODevice::ReadOnly)) return {};
        return QString::fromUtf8(file.readAll()).replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
    }

private slots:
    void initTestCase()
    {
        // Qt Test installed its own handler when the run began: it stays the one for this thread.
        if (!qEnvironmentVariableIsSet("BLUEV8_TEST_RAW_QT_LOG")) {
            testThread = QThread::currentThread();
            qtTestMessageHandler = qInstallMessageHandler(guardedMessageHandler);
        }
        QVERIFY(temp.isValid());
        QStandardPaths::setTestModeEnabled(true);
        QCoreApplication::setOrganizationName("BlueV8-AFM-Isolated");
        QCoreApplication::setApplicationName("AFM-Regression");
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, temp.path());
        QSettings s;
        s.setValue("Main/MaximumFrames", 20000);
        s.setValue("LogNotes/AskOnCapture", false);
        s.setValue("LogNotes/AskOnSave", false);
        s.setValue("AFM/UpdateOnStart", false); // no network at MainWindow start; liveChannelUpdate turns it on
        // Issue #22: these tests add their own connections, so no default PCAN connection in the list.
        s.setValue("Main/FieldDefaultsVersion", 1); s.setValue("Main/SaveRestoreConnections", false);
        QVERIFY(CANConManager::getInstance()->getConnections().isEmpty());
        window = new MainWindow;
        // Keep the capture preflight independent of the Windows runner's hardware.
        window->readinessPanel->systemChecksForTest = [](const QString&) { return QList<Readiness::Item>{}; };
        window->readinessPanel->messageForTest = [](const QString&, const QString&, bool) { return int(QMessageBox::Yes); };
        AfmSimPanel::answerForTest = [](const QString &) { return true; }; // the AFM logic question at Start Capture
#if defined(BLUEV8_PCAN_TEST_HOOKS) || defined(BLUEV8_PCAN_ISOLATION_TESTS)
        PcanRuntime::setCheckForTest([](bool) { return QList<Readiness::Item>{}; });
#endif
        for (auto *socket : window->connectionWindow->findChildren<QUdpSocket *>()) socket->close();
        // Issue #4 7534909702: "Send frames" is checked by default; Start then needs a PCAN that can
        // transmit, which the FakeConnection captures cannot. The other tests are the capture-only
        // path; mainWindowStartCaptureSendSession checks it again and tests the default.
        auto *sendFrames = window->findChild<QCheckBox *>(QStringLiteral("sendFrames"));
        QVERIFY(sendFrames);
        sendFramesCheckedAtStart = sendFrames->isChecked();
        sendFrames->setChecked(false);
        window->show();
    }

    // Issue #4 7533130257: one entry for BlueV8's own settings, File > BlueV8 Settings...; BlueV8's
    // older R2 Upload Settings entry is gone, SavvyCAN's Preferences and GitHub Account stay; the
    // capture folder is changed on its Capture page (7538044052 removed the readiness folder row).
    // Issue #4 7534491302: the status panels above the frame list get only the height they need; the
    // rest goes to the frame list and the capture controls (Start Capture, AFM, the send mode). In
    // installer-bf32af4, maximized, they shared it, and the send mode was only reached by scrolling.
    void mainWindowCaptureControlsGetTheHeight() {
        auto *outer = window->ui->verticalLayout_2;
        QCOMPARE(outer->stretch(outer->indexOf(window->ui->splitterMain)), 1);
        const QSize before = window->size();
        const auto restore = qScopeGuard([&] { window->resize(before); });
        window->resize(1600, 1000);
        QTest::qWait(100);
        outer->activate();
        int others = 0;
        for (int i = 0; i < outer->count(); ++i) {
            QWidget *w = outer->itemAt(i)->widget();
            if (!w || w == window->ui->splitterMain || w->isHidden()) continue;
            const int need = qMax(w->sizeHint().height(), w->hasHeightForWidth() ? w->heightForWidth(w->width()) : 0);
            QVERIFY2(w->height() <= need + 2, qPrintable(QStringLiteral("%1: %2 px, needs %3")
                                                             .arg(QLatin1String(w->metaObject()->className())).arg(w->height()).arg(need)));
            others += w->height();
        }
        QVERIFY2(window->ui->splitterMain->height() > others,
                 qPrintable(QStringLiteral("frame list and capture controls %1 px, panels above %2 px")
                                .arg(window->ui->splitterMain->height()).arg(others)));
    }

    // Issue #15 items 3, 4: SavvyCAN's simple send table below the frame table is not shown, even with
    // its setting on (the Preferences box is hidden); no row edited, no record, nothing to send. Send
    // Frames > Frame Sender stays. The frame table takes its height: maximized (1920 x 1040) about twice
    // what it had beside the table at SavvyCAN's first-run split (75 % frame column, 25 % send table).
    void mainWindowFrameTableHeight() {
        QSettings().setValue("Main/ShowSendPanel", true);
        const auto unset = qScopeGuard([] { QSettings().remove("Main/ShowSendPanel"); });
        window->readUpdateableSettings();
        QVERIFY(window->ui->tableSimpleSender->isHidden());
        FrameSendData record;
        QVERIFY(!window->frameSender->getSendRecord(0, record));
        QVERIFY(window->ui->action_Custom->isVisible() && window->ui->action_Custom->isEnabled());
        {
            MainSettingsDialog preferences(window);
            auto *box = preferences.findChild<QCheckBox *>(QStringLiteral("cbShowSendPanel"));
            QVERIFY(box && box->isHidden());
        }
        const QSize before = window->size();
        const auto restore = qScopeGuard([&] { window->resize(before); });
        window->resize(1920, 1040);
        QTest::qWait(100);
        auto *splitter = window->ui->splitterLeft;
        auto *column = window->findChild<QWidget *>(QStringLiteral("leftFramesColumn"));
        QCOMPARE(column->height(), splitter->height()); // the whole left side
        const int frames = window->ui->canFramesView->height();
        // Installer-07e62cd on Windows (maximized, 1920 wide): the frame table was 257 px, with the send table
        // left at 100 px below it. Now it gets all the height the PCAN counts, the Capture Result button
        // (issue #22 7783328597: its list is a window of its own) and Send Logic leave.
        QWidget *capture = window->findChild<QWidget *>(QStringLiteral("captureResultRow"));
        QVERIFY(capture && capture->height() <= capture->sizeHint().height() + 2);
        QVERIFY2(frames >= 500, qPrintable(QStringLiteral("%1 px, Capture Result %2 px").arg(frames).arg(capture->height())));
        auto *received = window->findChild<QLabel *>(QStringLiteral("logicJsReceived"));
        auto *details = window->findChild<QToolButton *>(QStringLiteral("inputFilterDetailsToggle"));
        const auto middle = [&](QWidget *w) { return w->mapTo(window, w->rect().center()).y(); };
        QVERIFY(qAbs(middle(received) - middle(details)) <= 2); // the counters and Input Filter Details on one row
        qInfo("frame table %d px, Capture Result %d px", frames, capture->height());
    }

    // Issue #4 7538044052: System Load at the top; the right panel in the maintainer's order, top to
    // bottom; the frame table's own statistics hidden; no separate capture folder row. 7552123787:
    // Vehicle State (dropdowns, then the box) at the top; Capture Status on the left above Send Logic
    // (issue #15: titled Capture Result).
    void mainWindowLayoutOrder() {
        auto *outer = window->ui->verticalLayout_2;
        QCOMPARE(outer->count(), 2); // System Load, then the frame list beside the right panel
        QCOMPARE(outer->itemAt(0)->widget(), static_cast<QWidget *>(window->systemLoadBar));
        QCOMPARE(outer->itemAt(1)->widget(), static_cast<QWidget *>(window->ui->splitterMain));
        // Review M1 (savvycan-cap#7): System Load is one line of fixed height, so a longer text (stale
        // sample, OVERRUN, Backlog, the R2 note) does not move what is below it (Start too); the text is
        // cut with "…" and the whole of it is in the tool tip.
        auto *loadText = window->systemLoadBar->findChild<QLabel *>(QStringLiteral("systemLoadText"));
        QVERIFY(loadText); QVERIFY(!loadText->wordWrap());
        QCOMPARE(window->systemLoadBar->sizePolicy().verticalPolicy(), QSizePolicy::Fixed);
        QTRY_VERIFY(!window->systemLoadBar->text().isEmpty() && loadText->toolTip().contains(window->systemLoadBar->text()));
        QCoreApplication::sendPostedEvents(nullptr, QEvent::LayoutRequest);
        const int barHeight = window->systemLoadBar->height();
        const QPoint below = window->ui->splitterMain->mapTo(window, QPoint());
        loadText->setText(window->systemLoadBar->text() + QStringLiteral(" (sample stale 12 s) · <b>Receive OVERRUN</b> 1 / "
                                                                         "<b>QOVERRUN</b> 2 · <b>Backlog</b> 10/4096").repeated(12));
        QTest::qWait(200); // every layout level settles (each posts its own LayoutRequest)
        QCOMPARE(window->systemLoadBar->height(), barHeight);
        QCOMPARE(window->ui->splitterMain->mapTo(window, QPoint()), below);
        QVERIFY(!loadText->grab().isNull()); // drawn cut, with "…"
        auto *right = window->ui->verticalLayout;
        const QList<QWidget *> order = {
            window->ui->lblVehicleState, window->findChild<VehicleStatePicker *>(QStringLiteral("vehicleStatePicker")),
            window->ui->leVehicleState,
            window->findChild<QWidget *>(QStringLiteral("captureDisablerRow")),
            window->findChild<QLineEdit *>(QStringLiteral("leCaptureVideoName")),
            window->afmPanel, window->sendSessionWindow, window->ui->btnTraceCapture,
            window->ui->btnCaptureToggle};
        int last = -1;
        for (QWidget *w : order) {
            QVERIFY(w);
            const int at = right->indexOf(w);
            QVERIFY2(at > last, qPrintable(QStringLiteral("%1 at %2, after %3").arg(w->objectName()).arg(at).arg(last)));
            last = at;
        }
        QCOMPARE(window->ui->lblVehicleState->text(), QStringLiteral("Vehicle State"));
        // savvycan-cap#2: the trial number became the AFM disabler dropdown, None at first.
        QVERIFY(!window->findChild<QLineEdit *>(QStringLiteral("leCaptureTrialId")));
        auto *disabler = window->findChild<QComboBox *>(QStringLiteral("cbCaptureDisabler"));
        QVERIFY(disabler);
        QStringList choices;
        for (int i = 0; i < disabler->count(); ++i) choices << disabler->itemText(i);
        QCOMPARE(choices, QStringList({"Boost", "MaxCylinder", "Carbyte", "BlueV8", "None"}));
        QCOMPARE(disabler->currentText(), QStringLiteral("None"));
        // savvycan-cap#4 7814518588: the choice is kept; the dropdown of the next start opens with it
        // (its own None the first time, or when the saved one is not in its list).
        {
            const auto restore = qScopeGuard([disabler] { disabler->setCurrentText(QStringLiteral("None")); });
            disabler->setCurrentText(QStringLiteral("Carbyte"));
            QComboBox next; next.addItems(choices); next.setCurrentText(QStringLiteral("None"));
            VehicleState::keepDisabler(&next);
            QCOMPARE(next.currentText(), QStringLiteral("Carbyte"));
            next.setCurrentText(QStringLiteral("BlueV8")); // every change is saved
            QComboBox after; after.addItems(choices); after.setCurrentText(QStringLiteral("None"));
            VehicleState::keepDisabler(&after);
            QCOMPARE(after.currentText(), QStringLiteral("BlueV8"));
            QSettings().setValue(QStringLiteral("Capture/AfmDisabler"), QStringLiteral("Gone"));
            QComboBox unknown; unknown.addItems(choices); unknown.setCurrentText(QStringLiteral("None"));
            VehicleState::keepDisabler(&unknown);
            QCOMPARE(unknown.currentText(), QStringLiteral("None"));
            QSettings().remove(QStringLiteral("Capture/AfmDisabler")); // the first start
            QComboBox first; first.addItems(choices); first.setCurrentText(QStringLiteral("None"));
            VehicleState::keepDisabler(&first);
            QCOMPARE(first.currentText(), QStringLiteral("None"));
        }
        // savvycan-cap#4 17:13: Listen-Only (was ACK beside Start, savvycan-cap#3) right after Send frames in its
        // row, checked at first; greyed while Send frames is checked (a send session acknowledges) or the
        // Vehicle State box is locked by a capture. tst_logging captureControlsStartStopAndScenario: what it does.
        QVERIFY(!window->findChild<QCheckBox *>(QStringLiteral("cbCaptureAck")));
        auto *listenOnly = window->findChild<QCheckBox *>(QStringLiteral("cbCaptureListenOnly"));
        auto *sendFrames = window->sendSessionWindow->findChild<QCheckBox *>(QStringLiteral("sendFrames"));
        QVERIFY(listenOnly && sendFrames);
        QCOMPARE(listenOnly->text(), QStringLiteral("Listen-Only"));
        QVERIFY(listenOnly->isChecked());
        QBoxLayout *sendRow = nullptr;
        for (auto *l : window->sendSessionWindow->findChildren<QBoxLayout *>())
            if (l->indexOf(sendFrames) >= 0) sendRow = l;
        QVERIFY(sendRow && sendRow->direction() == QBoxLayout::LeftToRight);
        QCOMPARE(sendRow->indexOf(listenOnly), sendRow->indexOf(sendFrames) + 1);
        QVERIFY(window->ui->leVehicleState->isEnabled());
        const bool sending = sendFrames->isChecked();
        const auto resend = qScopeGuard([&] { sendFrames->setChecked(sending); window->ui->leVehicleState->setEnabled(true); });
        sendFrames->setChecked(true);
        QVERIFY(!listenOnly->isEnabled());
        sendFrames->setChecked(false);
        QVERIFY(listenOnly->isEnabled());
        window->ui->leVehicleState->setEnabled(false);
        QVERIFY(!listenOnly->isEnabled());
        window->ui->leVehicleState->setEnabled(true);
        QVERIFY(listenOnly->isEnabled());
        for (int i = 0; i < right->indexOf(window->ui->lblVehicleState); ++i) {
            QWidget *w = right->itemAt(i)->widget();
            QVERIFY2(!w || w->isHidden(), qPrintable(w->objectName() + QStringLiteral(" shown above Vehicle State")));
        }
        QCOMPARE(right->indexOf(window->sessionsPanel), -1);
        for (QWidget *w : {window->ui->label, window->ui->lbNumFrames, window->ui->label_6, window->ui->lbFPS})
            QVERIFY2(w->isHidden(), qPrintable(w->objectName()));
        QVERIFY(!window->findChild<QWidget *>(QStringLiteral("lblCaptureFolder")));
        // Left: the PCAN read counts above the frame table, the Send Logic counters below it,
        // refreshed on the GUI tick (the labels start empty).
        auto *column = window->findChild<QWidget *>(QStringLiteral("leftFramesColumn"));
        QVERIFY(column && column->layout());
        QCOMPARE(window->ui->splitterLeft->indexOf(column), 0);
        QCOMPARE(column->layout()->indexOf(window->leftStats->pcanBox()), 0);
        QCOMPARE(column->layout()->indexOf(window->ui->canFramesView), 1);
        auto *colours = window->findChild<QWidget *>(QStringLiteral("lblFrameColours")); // #22 7786588058
        QVERIFY(colours); QCOMPARE(column->layout()->indexOf(colours), 2);
        // Issue #23 7802501983: the boxes for the sent rows and the IDs new since sending, under the colours.
        auto *showSent = window->findChild<QWidget *>(QStringLiteral("cbShowSentFrames"));
        QVERIFY(showSent && showSent->parentWidget() == column);
        // #23 7803651042: in two rows (Show sent frames and Sent Frames Window, then Only new since sending).
        QLayout *filters = column->layout()->itemAt(3)->layout();
        QVERIFY(filters && filters->itemAt(0)->layout());
        QCOMPARE(filters->itemAt(0)->layout()->indexOf(showSent), 0);
        QCOMPARE(filters->itemAt(0)->layout()->indexOf(window->findChild<QWidget *>(QStringLiteral("btnSentFramesWindow"))), 1); // #23 7803210799
        QCOMPARE(filters->indexOf(window->findChild<QWidget *>(QStringLiteral("cbOnlyNewSinceSending"))), 1);
        // Issue #22 7783328597: the button of the Capture Result window and the latest check, above Send Logic.
        auto *result = window->findChild<QWidget *>(QStringLiteral("captureResultRow"));
        QVERIFY(result); QCOMPARE(column->layout()->indexOf(result), 4);
        // savvycan-cap#7: the capture status, its folder and readiness under it, not above Start (they
        // pushed Start down when a session started); the status is one line.
        auto *captureStatus = window->findChild<QWidget *>(QStringLiteral("captureStatusPanel"));
        QVERIFY(captureStatus); QCOMPARE(column->layout()->indexOf(captureStatus), 5);
        for (QWidget *w : std::initializer_list<QWidget *>{window->ui->lblTraceCaptureStatus, window->ui->lblTraceCaptureDirectory,
                                                           window->readinessPanel}) {
            QVERIFY2(captureStatus->isAncestorOf(w), qPrintable(w->objectName()));
            QCOMPARE(right->indexOf(w), -1);
        }
        QVERIFY(!window->ui->lblTraceCaptureStatus->wordWrap());
        QCOMPARE(window->ui->lblTraceCaptureStatus->maximumHeight(), window->ui->lblTraceCaptureStatus->fontMetrics().lineSpacing());
        QVERIFY(window->sessionsPanel->isWindow()); QVERIFY(!window->sessionsPanel->isVisible());
        result->findChild<QPushButton *>(QStringLiteral("btnCaptureResult"))->click();
        QVERIFY(window->sessionsPanel->isVisible());
        // Issue #23 7803651042: the Capture Result window's Upload to R2 menu holds File > Upload to R2's two.
        const QList<QAction *> uploads = window->sessionsPanel->uploadMenu()->actions();
        QCOMPARE(uploads.size(), 2);
        QCOMPARE(uploads.at(0)->objectName(), QStringLiteral("actionUploadFolderToR2"));
        QCOMPARE(uploads.at(1)->objectName(), QStringLiteral("actionUploadZipToR2"));
        // Issue #23 7803651042 ("软件宽度照这个来", V242.249 at 977 x 763): what was added since does not
        // make the window wider: the left column is no wider than the counts under it, the right panel
        // no wider than the Vehicle State dropdowns (their widest before). The test's fonts are not a
        // PC's, so the window's own width here (over 1400) is not the one on a PC.
        const int columnWidth = column->minimumSizeHint().width(), countsWidth = window->leftStats->minimumSizeHint().width();
        QVERIFY2(columnWidth <= countsWidth, qPrintable(QStringLiteral("%1 > %2").arg(columnWidth).arg(countsWidth)));
        auto *rightPanel = window->findChild<QWidget *>(QStringLiteral("rightPanelWidget"));
        auto *picker = window->findChild<QWidget *>(QStringLiteral("vehicleStatePicker"));
        QVERIFY(rightPanel && picker);
        const int rightWidth = rightPanel->minimumSizeHint().width(), pickerWidth = picker->minimumSizeHint().width();
        QVERIFY2(rightWidth <= pickerWidth, qPrintable(QStringLiteral("%1 > %2").arg(rightWidth).arg(pickerWidth)));
        window->sessionsPanel->close();
        QCOMPARE(column->layout()->indexOf(window->leftStats), 6); // savvycan-cap#7: under the capture status
        QCOMPARE(window->sessionsPanel->windowTitle(), QStringLiteral("Capture Result"));
        QTRY_VERIFY(!window->findChild<QLabel *>(QStringLiteral("pcanFramesRead"))->text().isEmpty());
        QTRY_COMPARE(window->findChild<QLabel *>(QStringLiteral("logicJsReceived"))->text(),
                     QString::number(window->afmPanel->logicStats().jsReceived));
    }

    // Issue #4 7552123787: Vehicle State, four multi-select dropdowns; a click checks or unchecks an
    // option (the menu stays open) and the checked options go into the editable box, whose final
    // text is the capture's scenario (tst_logging captureControlsStartStopAndScenario: folder name
    // and session.json).
    void vehicleStateDropdowns() {
        auto *picker = window->findChild<VehicleStatePicker *>(QStringLiteral("vehicleStatePicker"));
        QVERIFY(picker);
        auto *box = window->ui->leVehicleState;
        const QString before = box->text();
        QCOMPARE(before, QStringLiteral("KeyRun"));
        QVERIFY(picker->action("KeyRun") && picker->action("KeyRun")->isChecked());
        const auto restore = qScopeGuard([&] { box->setText(before); });
        QCOMPARE(box->maxLength(), 32767); // issue #16: no limit of its own (QLineEdit's maximum)
        const QStringList titles{"Door", "Key", "Bus", "Engine / Power"};
        const QList<QStringList> options{
            {"DoorLocked", "DoorUnlock"}, {"KeyLock", "KeyAcc", "KeyRun", "KeyStart"}, {"WakeUp", "BusSleep", "ReadySleep"},
            {"PowerOff", "EngineOff", "ColdCrank", "HotCrank", "Idle", "Running", "AutoStop"}};
        QCOMPARE(picker->buttons().size(), 4);
        for (int g = 0; g < 4; ++g) {
            QToolButton *button = picker->buttons()[g];
            QCOMPARE(button->text(), titles[g]);
            QCOMPARE(button->popupMode(), QToolButton::InstantPopup);
            QStringList shown;
            for (QAction *a : button->menu()->actions()) { QVERIFY(a->isCheckable()); shown << a->text(); }
            QCOMPARE(shown, options[g]);
        }
        // A click in the open menu checks the option, writes it into the box and leaves the menu open.
        box->clear();
        QMenu *key = picker->buttons()[1]->menu();
        key->popup(picker->mapToGlobal(QPoint(0, picker->height())));
        QVERIFY(QTest::qWaitForWindowExposed(key));
        QAction *run = picker->action("KeyRun");
        QTest::mouseClick(key, Qt::LeftButton, {}, key->actionGeometry(run).center());
        QVERIFY(run->isChecked()); QCOMPARE(box->text(), QStringLiteral("KeyRun"));
        QVERIFY(key->isVisible());
        QTest::mouseClick(key, Qt::LeftButton, {}, key->actionGeometry(picker->action("KeyAcc")).center());
        QCOMPARE(box->text(), QStringLiteral("KeyAcc KeyRun"));
        QTest::mouseClick(key, Qt::LeftButton, {}, key->actionGeometry(run).center()); // and unchecks it
        QVERIFY(!run->isChecked()); QCOMPARE(box->text(), QStringLiteral("KeyAcc"));
        QVERIFY(key->isVisible());
        key->close();
        // Group and option order, whatever the click order.
        picker->action("Running")->trigger();
        picker->action("WakeUp")->trigger();
        picker->action("DoorLocked")->trigger();
        QCOMPARE(box->text(), QStringLiteral("DoorLocked KeyAcc WakeUp Running"));
        // The box can be typed in: its words check their options; other words stay, after the options.
        box->setText(QStringLiteral("test 3 idle DoorLocked"));
        QVERIFY(picker->action("Idle")->isChecked()); QVERIFY(picker->action("DoorLocked")->isChecked());
        QVERIFY(!picker->action("KeyAcc")->isChecked());
        picker->action("KeyStart")->trigger();
        QCOMPARE(box->text(), QStringLiteral("DoorLocked KeyStart Idle test 3"));
        picker->action("DoorLocked")->trigger();
        QCOMPARE(box->text(), QStringLiteral("KeyStart Idle test 3"));
        QCOMPARE(VehicleState::toggled(QStringLiteral("  a   b "), QStringLiteral("HotCrank"), false), QStringLiteral("a b"));
        // Issue #16: no 80-character limit. Every option can be checked together, all go into the box.
        box->clear();
        QStringList all;
        for (const auto &group : VehicleState::groups())
            for (const auto &option : group.options) { picker->action(option)->trigger(); all << option; }
        QCOMPARE(all.size(), 16);
        QCOMPARE(box->text(), all.join(' '));
        QVERIFY(box->text().size() > 80);
        for (const auto &option : all) QVERIFY(picker->action(option)->isChecked());
        // Long text typed in stays whole, Chinese included, and options still go in beside it.
        box->clear();
        box->setFocus();
        const QString typed = QString(150, QLatin1Char('y'));
        QTest::keyClicks(box, typed);
        QCOMPARE(box->text(), typed);
        const QString chinese = QStringLiteral("车门解锁") + QString(100, QChar(0x95E8));
        box->setText(chinese + QStringLiteral(" ") + typed);
        picker->action("ColdCrank")->trigger();
        QCOMPARE(box->text(), QStringLiteral("ColdCrank ") + chinese + QStringLiteral(" ") + typed);
        QVERIFY(picker->action("ColdCrank")->isChecked());
        // Issue #22 7783328597: what the box says is kept; the box of the next start opens with it.
        {
            QLineEdit next; next.setText(QStringLiteral("KeyRun"));
            VehicleState::keep(&next);
            QCOMPARE(next.text(), box->text());
            box->clear(); // an empty box is kept as well
            QLineEdit empty; empty.setText(QStringLiteral("KeyRun"));
            VehicleState::keep(&empty);
            QVERIFY(empty.text().isEmpty());
            QSettings().remove(QStringLiteral("Capture/VehicleState")); // the first start: the box's own text
            QLineEdit first; first.setText(QStringLiteral("KeyRun"));
            VehicleState::keep(&first);
            QCOMPARE(first.text(), QStringLiteral("KeyRun"));
        }
        // The dropdowns are locked with the box (while a capture starts, runs or stops).
        const bool enabled = box->isEnabled();
        box->setEnabled(false);
        for (auto *button : picker->buttons()) QVERIFY(!button->isEnabled());
        box->setEnabled(enabled);
        for (auto *button : picker->buttons()) QCOMPARE(button->isEnabled(), enabled);
    }

    void fileMenuPcanDriverDownload() {
        auto *action = window->findChild<QAction *>("actionDownloadPcanDriver");
        QVERIFY(action && window->ui->menuFile->actions().contains(action));
        QDesktopServices::setUrlHandler("https", this, "recordDriverDownload");
        const auto restore = qScopeGuard([] { QDesktopServices::unsetUrlHandler("https"); });
        action->trigger();
        QCOMPARE(driverDownload, QUrl(QString::fromLatin1(PcanRuntime::driverSetupUrl())));
    }

    void bluev8SettingsEntries() {
        QStringList file;
        for (QAction *action : window->findChild<QMenu *>("menuFile")->actions()) file << action->text();
        QVERIFY2(file.contains(QString::fromUtf8("BlueV8 Settings…")), qPrintable(file.join(", ")));
        QVERIFY2(!file.join(' ').contains("R2 Upload Settings"), qPrintable(file.join(", ")));
        QVERIFY(file.contains("Preferences") && file.contains("GitHub Account..."));
        // Issue #4 7552123787: "Upload to R2" (was "Upload a capture ZIP to R2"): a folder or a ZIP.
        QVERIFY2(file.contains("Upload to R2") && !file.join(' ').contains("capture ZIP"), qPrintable(file.join(", ")));
        QStringList upload;
        for (QAction *action : window->findChild<QAction *>("actionUploadToR2")->menu()->actions()) upload << action->text();
        QCOMPARE(upload, QStringList({QString::fromUtf8("Folder…"), QString::fromUtf8("ZIP…")}));
        QVERIFY(!window->findChild<BlueV8SettingsDialog *>());
        window->findChild<QAction *>("actionBlueV8Settings")->trigger();
        auto *shown = window->findChild<BlueV8SettingsDialog *>();
        QVERIFY(shown && shown->isVisible());
        auto *pages = shown->findChild<QTabWidget *>("settingsPages");
        QCOMPARE(pages->currentIndex(), 0);
        BlueV8SettingsDialog::showShared(window, BlueV8SettingsDialog::Page::Capture);
        QCOMPARE(window->findChildren<BlueV8SettingsDialog *>().size(), 1); // the same window
        QCOMPARE(pages->currentIndex(), 1);
        QVERIFY(shown->findChild<QPushButton *>("changeCaptureFolder")->isEnabled());
        shown->close();
        QTRY_VERIFY(!window->findChild<BlueV8SettingsDialog *>());
    }
    void cleanupTestCase()
    {
        delete window; // ends the frame sender thread
        if (qtTestMessageHandler) qInstallMessageHandler(qtTestMessageHandler);
    }

    // Issue #4 7523653633: bluev8-afm-2 (maintainer's Mac) is trusted; bluev8-afm-1 stays
    // trusted only for the move, so packages already on the channel keep installing.
    void builtInKeysDuringRotation()
    {
        QHash<QString, QByteArray> keys;
        for (const AfmTrustedKey &key : AfmLogic::builtInKeys()) keys.insert(key.id, key.publicKey.toHex());
        QCOMPARE(keys.size(), 2);
        QCOMPARE(keys.value("bluev8-afm-2"), QByteArray("653c7186b3c2abbdb1eee71f65c35289ac9288fe5947a6749fce5489b376b85c"));
        QCOMPARE(keys.value("bluev8-afm-1"), QByteArray("4484475e2aae8235a1c4252f77dfb166ba20442e37414d93fb1a9cb224d2a6f3"));
    }
    void configuredSigningKeyReplacesBuiltIns()
    {
        QSettings settings;
        const QString setting = QStringLiteral("AFM/TrustedSigningKey");
        QVERIFY(!settings.contains(setting));
        const auto restoreDefaults = qScopeGuard([&settings, &setting] { settings.remove(setting); });
        const auto builtIn = AfmLogic::builtInKeys();
        QCOMPARE(AfmSimPanel::configuredSigningKeys().size(), builtIn.size());

        const QByteArray publicKey = publicKeyFor(TestSeed);
        QVariantMap manual{{QStringLiteral("keyId"), TestKeyId},
                           {QStringLiteral("publicKey"), QString::fromLatin1(publicKey.toHex().toUpper())}};
        settings.setValue(setting, manual);
        const auto trusted = AfmSimPanel::configuredSigningKeys();
        QCOMPARE(trusted.size(), 1);
        QCOMPARE(trusted.first().id, TestKeyId);
        QCOMPARE(trusted.first().publicKey, publicKey);
        QVERIFY(AfmLogic::verify(package("1.0.0", EchoScript), trusted, nullptr, nullptr));
        QVERIFY(!AfmLogic::verify(packageBytes(packageObject("1.0.0", EchoScript, OtherSeed)),
                                  trusted, nullptr, nullptr));

        manual[QStringLiteral("publicKey")] = QStringLiteral("G") + QString::fromLatin1(publicKey.toHex().mid(1));
        settings.setValue(setting, manual);
        QVERIFY(AfmSimPanel::configuredSigningKeys().isEmpty());
        settings.remove(setting);
        QCOMPARE(AfmSimPanel::configuredSigningKeys().size(), builtIn.size());
    }

    // Issue #4 7523539011: SavvyCAN's own tools stay, though BlueV8's daily view does not use
    // them; only BlueV8's send-session OBD-II button was removed (7522385094).
    void upstreamToolsKept()
    {
        QStringList texts;
        for (auto *action : window->findChildren<QAction *>()) texts << action->text().remove('&');
        for (const char *tool : {"OBD-II Poller", "UDS Scanner", "ISO-TP Decoder", "Custom", "Playback", "Fuzzing"})
            QVERIFY2(texts.contains(QLatin1String(tool)), tool);
    }
    void ed25519Rfc8032Vectors()
    {
        // RFC 8032 section 7.1 TEST 1 and TEST 2; tools/afm_logic_sign.py selftest uses the same.
        struct Vector { const char *seed, *pub, *msg, *sig; };
        const Vector vectors[] = {
            {"9d61b19deffd5a60ba844af492ec2cc44449c5697b326919703bac031cae7f60",
             "d75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511a", "",
             "e5564300c360ac729086e2cc806e828a84877f1eb8e5d974d873e065224901555fb8821590a33bacc61e39701cf9b46bd25bf5f0595bbe24655141438e7a100b"},
            {"4ccd089b28ff96da9db6c346ec114e0f5b8a319f35aba624da8cf6ed4fb8a6fb",
             "3d4017c3e843895a92b70aa74d1b7ebc9c982ccf2ec4968cc0cd55f12af4660c", "72",
             "92a009a9f0d4cab8720e820b5f642540a2b27b5416503f8fb3762223ebdb69da085ac1e43e15996e458f3613d0f11d8c387b2eaeb4302aeeb00d291612bb0c00"}};
        for (const Vector &v : vectors) {
            const QByteArray pub = fromHex(v.pub), msg = fromHex(v.msg), sig = fromHex(v.sig);
            QCOMPARE(publicKeyFor(fromHex(v.seed)), pub);
            QCOMPARE(signWith(fromHex(v.seed), msg), sig);
            QCOMPARE(crypto_ed25519_check(bytes(sig), bytes(pub), bytes(msg), size_t(msg.size())), 0);
            const QByteArray changed = msg + 'x';
            QVERIFY(crypto_ed25519_check(bytes(sig), bytes(pub), bytes(changed), size_t(changed.size())) != 0);
        }
    }

    void pythonSignedPackageVerifies()
    {
        // Made by: tools/afm_logic_sign.py make_package(<RFC 8032 TEST 1 seed>, "rfc8032-test1", "1.2.3", script).
        // The seed is the published RFC test vector, not a secret.
        const QByteArray fixture = R"({"format":"bluev8-afm-logic/1","version":"1.2.3","key":"rfc8032-test1","sha256":"b81b549bb71eb667393c21935a082dc40ae57d2468851d86414ccbb46ef61ae7","signature":"EEIWLj/Ctn11RScOhBjSg3NYaRI/OOueCk1sbNADj2m1C1XT7mLn+xi7RJxOgPytMmNkTYCB1KqrZ7rl3tR5Aw==","script":"var n = 0;\nfunction onFrame(frame) { n++; }\n"})";
        const QList<AfmTrustedKey> keys{{QStringLiteral("rfc8032-test1"),
                                         fromHex("d75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511a")}};
        AfmLogicPackage parsed;
        QString error;
        QVERIFY2(AfmLogic::verify(fixture, keys, &parsed, &error), qPrintable(error));
        QCOMPARE(parsed.version, QStringLiteral("1.2.3"));
        QCOMPARE(parsed.script, QStringLiteral("var n = 0;\nfunction onFrame(frame) { n++; }\n"));
        QByteArray changed = fixture;
        changed.replace("n++", "n--");
        QVERIFY(!AfmLogic::verify(changed, keys, nullptr, &error));
        QVERIFY(error.contains("SHA-256"));
    }

    void packageRejections_data()
    {
        QTest::addColumn<int>("kind");
        QTest::addColumn<QString>("expected");
        QTest::newRow("script-changed") << 0 << "integrity check failed";
        QTest::newRow("script-and-hash-changed") << 1 << "authenticity check failed";
        QTest::newRow("signature-other-key") << 2 << "authenticity check failed";
        QTest::newRow("version-changed") << 3 << "authenticity check failed";
        QTest::newRow("untrusted-key") << 4 << "untrusted key";
        QTest::newRow("no-trusted-keys") << 5 << "no trusted signing key";
        QTest::newRow("bad-version") << 6 << "invalid version";
        QTest::newRow("wrong-format") << 7 << "unknown package format";
        QTest::newRow("not-json") << 8 << "JSON object expected";
        QTest::newRow("signature-not-base64") << 9 << "signature missing or malformed";
        // Issue #4 7537201658: 32 MiB by default; the message names both sizes.
        QTest::newRow("too-large") << 10 << "package too large (32769 KiB; the limit is 32768 KiB";
        QTest::newRow("empty") << 11 << "empty package";
        QTest::newRow("script-too-large") << 12 << "script too large (3 KiB; the limit is 1 KiB";
    }
    void packageRejections()
    {
        QFETCH(int, kind);
        QFETCH(QString, expected);
        const auto restore = qScopeGuard([] { QSettings().remove(QStringLiteral("AFM/MaxScriptKiB")); });
        QList<AfmTrustedKey> keys{{TestKeyId, publicKeyFor(TestSeed)}};
        QJsonObject object = packageObject(QStringLiteral("1.0.0"), EchoScript);
        QByteArray data;
        switch (kind) {
        case 0: object["script"] = EchoScript + "\n// changed"; break;
        case 1: {
            const QString script = EchoScript + "\n// changed";
            object["script"] = script;
            object["sha256"] = QString::fromLatin1(QCryptographicHash::hash(script.toUtf8(), QCryptographicHash::Sha256).toHex());
            break;
        }
        case 2: object = packageObject(QStringLiteral("1.0.0"), EchoScript, OtherSeed); break;
        case 3: object["version"] = QStringLiteral("9.0.0"); break;
        case 4: object = packageObject(QStringLiteral("1.0.0"), EchoScript, OtherSeed, QStringLiteral("other")); break;
        case 5: keys.clear(); break;
        case 6: object = packageObject(QStringLiteral("1.0.0-beta"), EchoScript); break;
        case 7: object["format"] = QStringLiteral("bluev8-afm-logic/2"); break;
        case 8: data = "not json"; break;
        case 9: object["signature"] = QStringLiteral("***"); break;
        case 10: data = QByteArray(int(AfmLogic::DefaultMaxPackageBytes) + 1, ' '); break;
        case 11: data = QByteArray(); break;
        case 12: // the "Largest script" setting (AFM/MaxScriptKiB), here 1 KiB
            QSettings().setValue(QStringLiteral("AFM/MaxScriptKiB"), 1);
            object = packageObject(QStringLiteral("1.0.0"), EchoScript + QStringLiteral("//") + QString(2048, QLatin1Char('x')));
            break;
        }
        if (kind < 8 || kind == 9 || kind == 12) data = packageBytes(object);
        QString error;
        AfmLogicPackage parsed;
        QVERIFY(!AfmLogic::verify(data, keys, &parsed, &error));
        QVERIFY2(error.contains(expected), qPrintable(error));
        QVERIFY(!parsed.isValid());
        QVERIFY(AfmLogic::verify(package(QStringLiteral("1.0.0"), EchoScript),
                                 {{TestKeyId, publicKeyFor(TestSeed)}}, nullptr, &error));
    }

    void updateInstallsRejectsAndKeepsPrevious()
    {
        const QString directory = temp.filePath(QStringLiteral("update"));
        {
            AfmSimPanel::Config noKeys = config({}, directory);
            noKeys.keys.clear();
            AfmSimPanel panel(noKeys);
            fetches = 0;
            panel.updateButton->click();
            QCOMPARE(fetches, 0); // fail closed without touching the network
            QVERIFY(panel.statusLabel->text().contains("no trusted signing key"));
            QVERIFY(!panel.startButton->isEnabled());
            panel.startSending();
            QVERIFY(!panel.isBusy());
            QVERIFY(panel.statusLabel->text().contains("no verified AFM logic"));
        }
        AfmSimPanel panel(config({}, directory));
        QCOMPARE(panel.versionLabel->text(), QStringLiteral("Logic: none installed"));
        auto update = [&](const QByteArray &data, const QString &error = {}) {
            nextPackage = data;
            nextError = error;
            panel.updateButton->click();
            return panel.statusLabel->text();
        };
        QVERIFY(update(package("1.0.0", EchoScript)).contains("Installed AFM logic v1.0.0"));
        QVERIFY(panel.versionLabel->text().contains("v1.0.0"));
        QVERIFY(panel.startButton->isEnabled());

        QVERIFY(update(package("1.0.0", EchoScript)).contains("Already up to date"));
        QJsonObject tampered = packageObject("2.0.0", EchoScript);
        tampered["script"] = EchoScript + "// changed";
        struct Case { QByteArray data; QString error, expected; };
        const QList<Case> rejected{
            {packageBytes(tampered), {}, "integrity check failed"},
            {packageBytes(packageObject("2.0.0", EchoScript, OtherSeed)), {}, "authenticity check failed"},
            {packageBytes(packageObject("2.0.0", EchoScript, OtherSeed, "other")), {}, "untrusted key"},
            {package("0.9.0", EchoScript), {}, "older than the installed version"},
            {package("1.0.0", EchoScript + "// other"), {}, "different content"},
            {{}, "network unreachable", "Update failed: network unreachable"},
            // Issue #4 7537201658: over the size limit: refused and recorded with both sizes.
            {QByteArray(int(AfmLogic::DefaultMaxPackageBytes) + 1, ' '), {},
             "Update rejected: package too large (32769 KiB; the limit is 32768 KiB"}};
        for (const Case &c : rejected) {
            const QString status = update(c.data, c.error);
            QVERIFY2(status.contains(c.expected), qPrintable(status));
            QVERIFY2(status.contains("keeping v1.0.0"), qPrintable(status));
            QVERIFY(panel.versionLabel->text().contains("v1.0.0")); // the previous version stays
        }
        QVERIFY(update(package("1.0.1", EchoScript + "// newer")).contains("Installed AFM logic v1.0.1"));
        int installs = 0, rejections = 0, tooLarge = 0;
        for (const QJsonObject &record : records(panel)) {
            QCOMPARE(record["event"].toString(), QStringLiteral("update"));
            installs += record["result"].toString() == "installed";
            rejections += record["result"].toString() == "rejected";
            tooLarge += record["result"].toString() == "rejected"
                        && record["message"].toString().contains("package too large (32769 KiB; the limit is 32768 KiB");
        }
        QCOMPARE(installs, 2);
        QCOMPARE(rejections, 7);
        QCOMPARE(tooLarge, 1);

        // Issue #4 7523944624: the logic is kept in memory only. A panel without that memory
        // (a new program start) has none, and nothing was written for it in the data folder.
        AfmSimPanel restarted(config({}, directory));
        QCOMPARE(restarted.versionLabel->text(), QStringLiteral("Logic: none installed"));
        QVERIFY(!restarted.startButton->isEnabled());
        QVERIFY(!QDir(directory + "/logic").exists());
    }

    // The real one-click update through the private channel (issue #4 7523944624, 7524826583):
    // at program start the program downloads the published package with a read-only
    // credential, verifies its signature with a key built into this program and keeps it in
    // memory only. What the logic does is the
    // private logic's own business: it is checked before it is published, not here. This
    // public test never runs it and never prints it, and the package need not be one of the
    // public afm/examples (replayVectors tests the engine with those). Needs the network:
    // runs only with BLUEV8_AFM_LIVE_CHANNEL=1 (the Windows CI).
    void liveChannelUpdate()
    {
        if (qgetenv("BLUEV8_AFM_LIVE_CHANNEL") != "1")
            QSKIP("needs the network: set BLUEV8_AFM_LIVE_CHANNEL=1");
        const QList<AfmTrustedKey> keys = AfmLogic::builtInKeys();
        QVERIFY(!keys.isEmpty());
        QStringList keyIds;
        for (const AfmTrustedKey &key : keys) {
            QCOMPARE(key.publicKey.size(), 32);
            keyIds << key.id;
        }
        // The channel is private: CI gives a read-only token for it (repository secret
        // AFM_CHANNEL_TOKEN), set as the user's own GitHub token, as a user would.
        const QString token = qEnvironmentVariable("AFM_CHANNEL_TOKEN").trimmed();
        if (token.isEmpty())
            QFAIL("the private AFM channel needs a read-only token: repository secret AFM_CHANNEL_TOKEN (Windows CI)");
        GitHubSettings::setToken(token, false);
        const auto clearToken = qScopeGuard([] { GitHubSettings::clearToken(); });
        QSettings().setValue("AFM/UpdateOnStart", true);
        const auto noStartFetch = qScopeGuard([] { QSettings().setValue("AFM/UpdateOnStart", false); });
        AfmSimPanel::Config live = AfmSimPanel::defaultConfig([] { return QVector<CommFrame>(); });
        QVERIFY(live.updateOnStart);
        live.dataDirectory = temp.filePath(QStringLiteral("live-channel"));
        live.store = std::make_shared<AfmLogicStore>(live.keys); // a program start: its own memory
        auto installed = [](AfmSimPanel &panel) {
            return panel.statusLabel->text().contains("Installed AFM logic v") || panel.statusLabel->text().contains("Update");
        };
        AfmLogicPackage published;
        {
            auto panel = std::make_unique<AfmSimPanel>(live); // downloads and verifies without a click
            QTRY_VERIFY_WITH_TIMEOUT(installed(*panel), 60000);
            const QString status = panel->statusLabel->text();
            QVERIFY2(status.contains(QStringLiteral("Installed AFM logic v")), qPrintable(status));
            published = live.store->current();
            QVERIFY(panel->versionLabel->text().contains("v" + published.version));
        }
        // Format and integrity of what was installed (its content is not shown).
        QVERIFY(published.isValid());
        QVERIFY2(keyIds.contains(published.keyId), qPrintable("signed with " + published.keyId));
        QVERIFY(!published.script.isEmpty());
        QCOMPARE(published.sha256,
                 QString::fromLatin1(QCryptographicHash::hash(published.script.toUtf8(), QCryptographicHash::Sha256).toHex()));
        QVERIFY(!QDir(live.dataDirectory).exists("logic")); // never written to disk
        // One download only (issue #4 7525872004): main may get a newer signed package between
        // two downloads. That a new program start has no logic in memory and downloads again is
        // the local tests' part (updateInstallsRejectsAndKeepsPrevious, logicInMemoryOnly).
    }

    // Every afm/examples/*.test.json (or BLUEV8_AFM_EXAMPLES=<folder>): logic, synthetic input
    // and expected result, read at run time, so a logic change needs no rebuild.
    void replayVectors_data()
    {
        QTest::addColumn<QString>("vectorPath");
        const QString folder = examplesFolder();
        const QStringList files = QDir(folder).entryList({QStringLiteral("*.test.json")}, QDir::Files, QDir::Name);
        if (files.isEmpty()) QTest::newRow("no-vectors") << QString();
        for (const QString &file : files) QTest::newRow(qPrintable(file)) << QDir(folder).filePath(file);
    }
    void replayVectors()
    {
        QFETCH(QString, vectorPath);
        QVERIFY2(!vectorPath.isEmpty(), "no *.test.json replay vectors found");
        QFile vectorFile(vectorPath);
        QVERIFY(vectorFile.open(QIODevice::ReadOnly));
        const QJsonObject vector = QJsonDocument::fromJson(vectorFile.readAll()).object();
        const QString script = vectorScript(vectorPath, vector);
        QVERIFY2(!script.isEmpty(), qPrintable("cannot read " + vector["script"].toString()));
        QVERIFY2(AfmLogic::validVersion(vector["version"].toString()), "version: 1-4 dot-separated numbers");
        const QVector<CommFrame> input = vectorInput(vector);
        const Replay result = replay(script, input);
        QVERIFY(result.finished);
        const QJsonObject expect = vector["expect"].toObject();
        const QString fault = expect["fault"].toString();
        if (fault.isEmpty()) QCOMPARE(result.summary.fault, QString());
        else QVERIFY2(result.summary.fault.contains(fault), qPrintable(result.summary.fault));
        if (!fault.isEmpty()) return;
        // A vector whose logic declares onFrameFilter gives the expected filtered count.
        const quint64 filtered = quint64(expect["filtered"].toInteger());
        QCOMPARE(result.summary.filtered, filtered);
        QCOMPARE(result.summary.inputFrames, quint64(input.size()) - filtered);
        QCOMPARE(result.summary.unprocessed, quint64(0));
        const QJsonArray outputs = expect["outputs"].toArray();
        QCOMPARE(result.outputs.size(), outputs.size());
        for (int i = 0; i < outputs.size(); ++i) {
            QCOMPARE(result.outputs[i].id, number(outputs[i].toArray()[0]));
            QCOMPARE(result.outputs[i].data, byteArray(outputs[i].toArray()[1]));
        }
        QStringList insufficient, notes;
        for (const QJsonValue &v : expect["insufficient"].toArray()) insufficient << v.toString();
        for (const QJsonValue &v : expect["notes"].toArray()) notes << v.toString();
        QCOMPARE(result.summary.insufficient, insufficient);
        QCOMPARE(result.summary.notes, notes);
        if (expect.contains("ticks")) QCOMPARE(result.summary.ticks, quint64(expect["ticks"].toInteger()));
    }

    void offlineReplayRecordsAndCounts()
    {
        const QString script = QStringLiteral(R"(
var frames = 0, ticks = 0, sum = 0;
function onStart() { sim.note("start"); }
function onFrame(f) {
    if (f.id !== 0x123 || f.ext !== false || f.bus !== 0 || f.data.length !== 3 || f.t !== frames * 1000)
        throw new Error("unexpected frame " + JSON.stringify(f));
    frames++; sum += f.data[0];
    if (frames % 10 === 0) sim.output(0x7E8, [frames & 0xFF, 1, 2]);
}
function onTick(ms) { ticks++; }
function onStop() { sim.note("frames=" + frames + " ticks=" + ticks + " sum=" + sum); }
)");
        QVector<CommFrame> offline = frames(100);
        offline.insert(50, frame(999, false)); // a logged Tx frame is not input
        auto panel = panelWith(script, offline);
        QVERIFY(panel->modeLabel->text().startsWith("REPLAY"));
        panel->startButton->click();
        QVERIFY(panel->isBusy());
        QVERIFY(!panel->startButton->isEnabled());
        QTRY_COMPARE(processed(*panel), quint64(100));
        panel->stopButton->click();
        QTRY_VERIFY(!panel->isBusy());
        const QList<QJsonObject> list = records(*panel);
        QCOMPARE(list.size(), 3); // update, start, stop: nothing per frame
        QCOMPARE(list[1]["event"].toString(), QStringLiteral("start"));
        QCOMPARE(list[1]["logicVersion"].toString(), QStringLiteral("1.0.0"));
        QCOMPARE(list[1]["loadedFrames"].toInt(), 101);
        QCOMPARE(list[1]["input"].toString(), QStringLiteral("replay"));
        const QJsonObject stop = list[2];
        QCOMPARE(stop["event"].toString(), QStringLiteral("stop"));
        QCOMPARE(stop["mode"].toString(), QStringLiteral("bench-offline"));
        QCOMPARE(stop["reason"].toString(), QStringLiteral("stopped by the user"));
        QCOMPARE(stop["logicSha256"].toString(), list[1]["logicSha256"].toString());
        QCOMPARE(stop["input"]["source"].toString(), QStringLiteral("replay"));
        QCOMPARE(stop["input"]["liveFrames"].toInt(), 0);
        QCOMPARE(stop["input"]["processed"].toInt(), 100);
        QCOMPARE(stop["input"]["dropped"].toInt(), 0);
        QCOMPARE(stop["input"]["unprocessed"].toInt(), 0);
        QVERIFY(stop["input"]["verdict"].toString().startsWith("LOADED FRAMES PROCESSED"));
        QCOMPARE(stop["output"]["produced"].toInt(), 10);
        QCOMPARE(stop["output"]["sent"].toInt(), 0);
        QCOMPARE(stop["output"]["notSent"].toInt(), 10);
        QCOMPARE(stop["ticks"].toInt(), 99); // every 1 ms (the default, issue #4 7536403933)
        QCOMPARE(stop["notes"].toArray(), QJsonArray({"start", "frames=100 ticks=99 sum=4950"}));
        QCOMPARE(stop["fault"].toString(), QString());
        QVERIFY(panel->statusLabel->text().startsWith("Stopped (stopped by the user)"));
        QVERIFY(panel->startButton->isEnabled());
        QVERIFY(!panel->stopButton->isEnabled());
    }

    // Issue #4 7536403933: the onTick period is the "onTick period" setting (AFM/TickUs): 1 ms by
    // default (it was a fixed 10 ms), at least 1 ms (7537201658). The same 100 frames (0..99 ms) give
    // 9 ticks at 10 ms, 49 at 2 ms and 99 at 1 ms, each tick with its own time; the start and stop
    // records say which period the run used.
    void onTickPeriodIsASetting()
    {
        QCOMPARE(AfmRunSettings().tickUs, 1000);
        AfmRunSettings low; low.tickUs = 999;
        QCOMPARE(low.clamped().tickUs, 1000);
        QCOMPARE(AfmSimShared(16, 16, 1, 1, 100).tickUs(), qint64(1000)); // the engine never ticks faster
        QCOMPARE(AfmSimShared(16).tickUs(), qint64(1000));
        const QString script = QStringLiteral(
            "var ticks = 0, first = -1, last = -1;\n"
            "function onFrame(f) {}\n"
            "function onTick(ms) { if (first < 0) first = ms; last = ms; ticks++; }\n"
            "function onStop() { sim.note('ticks=' + ticks + ' first=' + first + ' last=' + last); }\n");
        const struct { int tickUs; int ticks; const char *note; } cases[] = {
            {10000, 9, "ticks=9 first=10 last=90"}, {2000, 49, "ticks=49 first=2 last=98"},
            {1000, 99, "ticks=99 first=1 last=99"}};
        for (const auto &k : cases) {
            auto panel = panelWith(script, frames(100), [&](AfmSimPanel::Config &c) { c.run.tickUs = k.tickUs; });
            panel->startButton->click();
            QTRY_COMPARE(processed(*panel), quint64(100));
            panel->stopButton->click();
            QTRY_VERIFY(!panel->isBusy());
            const QJsonObject stop = lastStop(*panel);
            QCOMPARE(stop["ticks"].toInt(), k.ticks);
            QCOMPARE(stop["notes"].toArray(), QJsonArray({QString::fromLatin1(k.note)}));
            QCOMPARE(stop["tickGaps"].toInt(), 0);
            QJsonObject start;
            for (const QJsonObject &r : records(*panel))
                if (r.value("event").toString() == QLatin1String("start")) start = r;
            QCOMPARE(start["settings"].toObject()["tickUs"].toInt(), k.tickUs);
            QCOMPARE(stop["tickUs"].toInt(), k.tickUs);
        }
    }

    // Issue #4 7537201658: the logic sets its own onTick period with sim.setTickMs(ms), at least 1 ms
    // (below counts as 1 ms; it returns the period in use). Set in onTick, the next tick is that tick
    // plus the new period; set elsewhere, the tick already due moves with it. Frames 0..99 ms, the
    // setting 1 ms: ticks 1..10 ms, then (10 ms period) 20..50 ms, then (5 ms, set by the frame at
    // 50 ms) 55..95 ms: 10 + 4 + 9 = 23. Not a positive number: a logic fault.
    void logicSetsTickPeriod()
    {
        const QString script = QStringLiteral(
            "var ticks = 0, last = -1, set;\n"
            "function onStart() { set = sim.setTickMs(0.25); }\n"
            "function onFrame(f) { if (f.data[0] === 50) sim.setTickMs(5); }\n"
            "function onTick(ms) { if (ms === 10) sim.setTickMs(10); last = ms; ticks++; }\n"
            "function onStop() { sim.note('ticks=' + ticks + ' last=' + last + ' set=' + set); }\n");
        auto panel = panelWith(script, frames(100));
        panel->startButton->click();
        QTRY_COMPARE(processed(*panel), quint64(100));
        panel->stopButton->click();
        QTRY_VERIFY(!panel->isBusy());
        QJsonObject stop = lastStop(*panel);
        QCOMPARE(stop["notes"].toArray(), QJsonArray({"ticks=23 last=95 set=1"}));
        QCOMPARE(stop["ticks"].toInt(), 23);
        QCOMPARE(stop["tickUs"].toInt(), 5000);
        QVERIFY(stop["fault"].toString().isEmpty());

        for (const char *bad : {"0", "-1", "'5'", "NaN", "Infinity", "2147483648"}) {
            auto faulty = panelWith(QStringLiteral("function onStart() { sim.setTickMs(%1); }\nfunction onFrame(f) {}\n")
                                        .arg(QLatin1String(bad)), frames(3));
            faulty->startButton->click();
            QTRY_VERIFY(!faulty->isBusy());
            stop = lastStop(*faulty);
            QVERIFY2(stop["fault"].toString().contains("sim.setTickMs: ms must be a number above 0"),
                     qPrintable(stop["fault"].toString()));
        }
    }

    // Issue #23 7803210799: the script declares its send groups once, as a JSON list of names; they
    // are read from its text. Anything else written as the declaration refuses the package.
    void logicGroupsDeclaration()
    {
        struct Case { const char *script; QStringList groups; const char *error; };
        const QList<Case> cases{
            {"function onFrame(f) {}", {}, nullptr},
            {"var sendGroups = [\"Idle\", \"Cylinders\"];\nfunction onFrame(f) {}", {"Idle", "Cylinders"}, nullptr},
            {"const sendGroups=[ \"a]b\", \"c\\\"d\" ];", {"a]b", "c\"d"}, nullptr},
            {"let sendGroups = [];", {}, nullptr},
            {"var mysendGroups = [\"x\"]; o.sendGroups = [\"y\"];", {}, nullptr},
            {"var sendGroups = ['a'];", {}, "must be a list of names in double quotes"},
            {"var sendGroups = [\"a\", \"a\"];", {}, "\"a\" is listed twice"},
            {"var sendGroups = [\"a\", \" \"];", {}, "each group must be a name, not empty"},
            {"var sendGroups = [1];", {}, "each group must be a name, not empty"},
            {"var sendGroups = [\"a\"];\nvar sendGroups = [\"b\"];", {}, "declared more than once"},
            {"var sendGroups = [\"a\"", {}, "not closed"},
        };
        for (const Case &c : cases) {
            QStringList groups{QStringLiteral("stale")};
            QString error;
            const bool ok = AfmLogic::declaredGroups(QString::fromUtf8(c.script), &groups, &error);
            QVERIFY2(ok == !c.error, c.script);
            if (c.error) {
                QVERIFY2(error.startsWith(QLatin1String("sendGroups: ")) && error.contains(QLatin1String(c.error)), qPrintable(error));
            } else {
                QCOMPARE(groups, c.groups);
            }
        }
        // A package whose declaration is wrong is not installed, and says why.
        auto panel = panelWith(QStringLiteral("var sendGroups = ['a'];\nfunction onFrame(f) {}"));
        QVERIFY(!panel->versionLabel->text().contains(QStringLiteral("v1.0.0")));
        QVERIFY2(panel->statusLabel->text().contains(QStringLiteral("sendGroups: must be a list")), qPrintable(panel->statusLabel->text()));

        // Issue #23 7804476605: engageGroups is read the same way, and each one must be a send group.
        struct EngageCase { const char *script; QStringList engage; const char *error; };
        const QList<EngageCase> engageCases{
            {"var sendGroups = [\"Idle\", \"Cyl\"];", {}, nullptr},
            {"var sendGroups = [\"Idle\", \"Cyl\"];\nvar engageGroups = [\"Cyl\"];", {"Cyl"}, nullptr},
            {"var sendGroups = [\"Idle\"];\nvar engageGroups = [\"Cyl\"];", {}, "engageGroups: \"Cyl\" is not in sendGroups"},
            {"var engageGroups = [\"Cyl\"];", {}, "engageGroups: \"Cyl\" is not in sendGroups"},
            {"var sendGroups = [\"Cyl\"];\nvar engageGroups = ['Cyl'];", {}, "engageGroups: must be a list of names in double quotes"},
            {"var sendGroups = [\"Cyl\"];\nvar engageGroups = [\"Cyl\", \"Cyl\"];", {}, "engageGroups: \"Cyl\" is listed twice"},
            {"var sendGroups = [\"Cyl\"];\nvar engageGroups = [\"Cyl\"];\nlet engageGroups = [];", {}, "engageGroups: declared more than once"},
        };
        for (const EngageCase &c : engageCases) {
            QStringList groups, engage{QStringLiteral("stale")};
            QString error;
            const bool ok = AfmLogic::declaredGroups(QString::fromUtf8(c.script), &groups, &error, &engage);
            QVERIFY2(ok == !c.error, c.script);
            if (c.error) QVERIFY2(error.startsWith(QLatin1String(c.error)), qPrintable(error));
            else QCOMPARE(engage, c.engage);
        }
        auto wrongEngage = panelWith(QStringLiteral("var sendGroups = [\"A\"];\nvar engageGroups = [\"B\"];\nfunction onFrame(f) {}"));
        QVERIFY(!wrongEngage->versionLabel->text().contains(QStringLiteral("v1.0.0")));
        QVERIFY2(wrongEngage->statusLabel->text().contains(QStringLiteral("engageGroups: \"B\" is not in sendGroups")),
                 qPrintable(wrongEngage->statusLabel->text()));
    }

    // Issue #23 7804476605 (manual switch): Engage under Groups. The groups in engageGroups are on
    // only while it is pressed (and turned on in the menu); it is up at every start and pressable only
    // while a logic with engageGroups runs. sim.engaged() says whether it is pressed; the start and
    // stop records keep the groups on, Engage, and each change.
    void logicEngage()
    {
        QSettings().remove(QStringLiteral("AFM/GroupsOff"));
        auto cleanup = qScopeGuard([] { QSettings().remove(QStringLiteral("AFM/GroupsOff")); });
        auto plain = panelWith(QStringLiteral("var sendGroups = [\"Idle\"];\nfunction onFrame(f) {}"), frames(5));
        QVERIFY(!plain->engageButton->isEnabled());
        plain->startButton->click();
        QVERIFY(plain->isBusy());
        QVERIFY(!plain->engageButton->isEnabled()); // no engageGroups: nothing waits for it
        plain->stopButton->click();
        QTRY_VERIFY(!plain->isBusy());

        const QString script = QStringLiteral(
            "var sendGroups = [\"Idle\", \"Cyl\"];\n"
            "var engageGroups = [\"Cyl\"];\n"
            "var seen = [];\n"
            "function state() { return (sim.groupActive(\"Idle\") ? \"I\" : \"-\") + (sim.groupActive(\"Cyl\") ? \"C\" : \"-\")"
            " + (sim.engaged() ? \"E\" : \"-\"); }\n"
            "function onFrame(f) { var s = state(); if (seen[seen.length - 1] !== s) seen.push(s); }\n"
            "function onStop() { sim.note(seen.join(\",\") + \" stop \" + state()); }\n");
        auto panel = panelWith(script, frames(20));
        QVERIFY(!panel->engageButton->isEnabled()); // idle
        QVERIFY2(panel->engageButton->toolTip().contains(QStringLiteral("Waiting for Engage: Cyl")), qPrintable(panel->engageButton->toolTip()));
        const auto action = [&](const QString &group) -> QAction * {
            for (QAction *a : panel->groupsButton->menu()->actions())
                if (a->data().toString() == group) return a;
            return nullptr;
        };
        QVERIFY(action("Cyl") && action("Cyl")->isChecked());
        QCOMPARE(action("Cyl")->text(), QStringLiteral("Cyl  (waits for Engage)"));
        QCOMPARE(action("Idle")->text(), QStringLiteral("Idle"));

        panel->startButton->click();
        QTRY_COMPARE(processed(*panel), quint64(20));
        QVERIFY(panel->engageButton->isEnabled());
        QVERIFY(!panel->engageButton->isChecked());
        panel->engageButton->click(); // pressed: Cyl on
        QVERIFY(panel->engageButton->isChecked());
        QCOMPARE(panel->engageButton->text(), QStringLiteral("Engaged"));
        panel->engageButton->click(); // up: Cyl off
        QCOMPARE(panel->engageButton->text(), QStringLiteral("Engage"));
        panel->engageButton->click(); // pressed again
        action("Cyl")->trigger();     // turned off in the menu: off although Engage is pressed
        panel->stopButton->click();
        QTRY_VERIFY(!panel->isBusy());
        QVERIFY(!panel->engageButton->isEnabled());
        QVERIFY(!panel->engageButton->isChecked());
        QCOMPARE(panel->engageButton->text(), QStringLiteral("Engage"));
        const QJsonObject stop = lastStop(*panel);
        QVERIFY2(stop["fault"].toString().isEmpty(), qPrintable(stop["fault"].toString()));
        QCOMPARE(stop["notes"].toArray(), QJsonArray({"I-- stop I-E"}));
        QCOMPARE(stop["groups"].toObject()["on"].toArray(), QJsonArray({"Idle"}));
        QCOMPARE(stop["groups"].toObject()["engaged"], QJsonValue(true));
        const QJsonArray changes = stop["groups"].toObject()["changes"].toArray();
        QCOMPARE(changes.size(), 4);
        const QList<QPair<QJsonArray, bool>> expected{{QJsonArray({"Idle", "Cyl"}), true}, {QJsonArray({"Idle"}), false},
                                                      {QJsonArray({"Idle", "Cyl"}), true}, {QJsonArray({"Idle"}), true}};
        for (int i = 0; i < 4; ++i) {
            QCOMPARE(changes[i].toObject()["on"].toArray(), expected[i].first);
            QCOMPARE(changes[i].toObject()["engaged"], QJsonValue(expected[i].second));
        }
        QJsonObject start;
        for (const QJsonObject &r : records(*panel))
            if (r["event"].toString() == QLatin1String("start")) start = r;
        QCOMPARE(start["groups"].toObject()["on"].toArray(), QJsonArray({"Idle"}));
        QCOMPARE(start["groups"].toObject()["engage"].toArray(), QJsonArray({"Cyl"}));
        QCOMPARE(start["groups"].toObject()["engaged"], QJsonValue(false));

        // The next run starts with Engage up again.
        action("Cyl")->trigger(); // back on in the menu
        panel->startButton->click();
        QTRY_COMPARE(processed(*panel), quint64(20));
        QVERIFY(!panel->engageButton->isChecked());
        panel->stopButton->click();
        QTRY_VERIFY(!panel->isBusy());
        QCOMPARE(lastStop(*panel)["notes"].toArray(), QJsonArray({"I-- stop I--"}));
    }

    // Issue #23 7803210799: Groups beside Update AFM Logic lists the logic's groups, all on at first.
    // A click turns one on or off at once, also while the logic runs (it sees the change from its
    // next call), and is remembered. The start and stop records name the groups on and the changes.
    void logicGroupsMenu()
    {
        QSettings().remove(QStringLiteral("AFM/GroupsOff"));
        auto cleanup = qScopeGuard([] { QSettings().remove(QStringLiteral("AFM/GroupsOff")); });
        auto none = panelWith(QStringLiteral("function onFrame(f) {}"));
        QVERIFY(!none->groupsButton->isEnabled());
        QCOMPARE(none->groupsButton->text(), QStringLiteral("No groups in this logic"));

        const QString script = QStringLiteral(
            "var sendGroups = [\"Idle\", \"Cyl & Fuel\"];\n"
            "var seen = [];\n"
            "function state() { return (sim.groupActive(\"Idle\") ? \"I\" : \"-\") + (sim.groupActive(\"Cyl & Fuel\") ? \"C\" : \"-\"); }\n"
            "function onFrame(f) { var s = state(); if (seen[seen.length - 1] !== s) seen.push(s); }\n"
            "function onStop() { sim.note(seen.join(\",\") + \" stop \" + state()); }\n");
        auto panel = panelWith(script, frames(20));
        QVERIFY(panel->groupsButton->isEnabled());
        QCOMPARE(panel->groupsButton->text(), QStringLiteral("Groups (2 of 2 on)"));
        const auto action = [&](const QString &group) -> QAction * {
            for (QAction *a : panel->groupsButton->menu()->actions())
                if (a->data().toString() == group) return a;
            return nullptr;
        };
        QVERIFY(action("Idle") && action("Idle")->isChecked());
        QVERIFY(action("Cyl & Fuel") && action("Cyl & Fuel")->isChecked());
        QCOMPARE(action("Cyl & Fuel")->text(), QStringLiteral("Cyl && Fuel")); // shown as written, no shortcut

        action("Cyl & Fuel")->trigger(); // off before Start
        QCOMPARE(panel->groupsButton->text(), QStringLiteral("Groups (1 of 2 on)"));
        QCOMPARE(QSettings().value(QStringLiteral("AFM/GroupsOff")).toStringList(), QStringList{"Cyl & Fuel"});
        panel->startButton->click();
        QTRY_COMPARE(processed(*panel), quint64(20));
        action("Idle")->trigger(); // while it runs: Idle off, then Cyl & Fuel on
        action("Cyl & Fuel")->trigger();
        QCOMPARE(panel->groupsButton->text(), QStringLiteral("Groups (1 of 2 on)"));
        panel->stopButton->click();
        QTRY_VERIFY(!panel->isBusy());
        const QJsonObject stop = lastStop(*panel);
        QVERIFY2(stop["fault"].toString().isEmpty(), qPrintable(stop["fault"].toString()));
        QCOMPARE(stop["notes"].toArray(), QJsonArray({"I- stop -C"}));
        QCOMPARE(stop["groups"].toObject()["on"].toArray(), QJsonArray({"Cyl & Fuel"}));
        const QJsonArray changes = stop["groups"].toObject()["changes"].toArray();
        QCOMPARE(changes.size(), 2);
        QCOMPARE(changes[0].toObject()["on"].toArray(), QJsonArray());
        QCOMPARE(changes[1].toObject()["on"].toArray(), QJsonArray({"Cyl & Fuel"}));
        QJsonObject start;
        for (const QJsonObject &r : records(*panel))
            if (r["event"].toString() == QLatin1String("start")) start = r;
        QCOMPARE(start["groups"].toObject()["declared"].toArray(), QJsonArray({"Idle", "Cyl & Fuel"}));
        QCOMPARE(start["groups"].toObject()["on"].toArray(), QJsonArray({"Idle"}));

        // Remembered: a new panel (the next program start) has Idle off.
        auto again = panelWith(script);
        QCOMPARE(again->groupsButton->text(), QStringLiteral("Groups (1 of 2 on)"));
    }

    // Issue #23: mistakes in the logic's use of groups stop the run with a fault that says so: a
    // name not in sendGroups (a typo would otherwise never send), and a sendGroups that is not the
    // list read from the script's text (here only in a comment, so the menu would list a group the
    // logic does not have).
    void logicGroupsMistakes()
    {
        const QList<QPair<QString, QString>> cases{
            {QStringLiteral("var sendGroups = [\"A\"];\nfunction onFrame(f) { sim.groupActive(\"B\"); }"),
             QStringLiteral("onFrame: RangeError: sim.groupActive: \"B\" is not a group in sendGroups")},
            {QStringLiteral("// var sendGroups = [\"A\"];\nfunction onFrame(f) {}"),
             QStringLiteral("loading the logic: sendGroups: the logic's list is not the one written in the script")},
            {QStringLiteral("var sendGroups = [\"A\"];\nsendGroups.push(\"B\");\nfunction onFrame(f) {}"),
             QStringLiteral("loading the logic: sendGroups: the logic's list is not the one written in the script")},
            // Issue #23 7804476605: the same for engageGroups (only in a comment: Engage would wait for nothing).
            {QStringLiteral("var sendGroups = [\"A\"];\n// var engageGroups = [\"A\"];\nfunction onFrame(f) {}"),
             QStringLiteral("loading the logic: engageGroups: the logic's list is not the one written in the script")},
        };
        for (const auto &c : cases) {
            auto panel = panelWith(c.first, frames(3));
            panel->startButton->click();
            QTRY_VERIFY(!panel->isBusy());
            const QString fault = lastStop(*panel)["fault"].toString();
            QVERIFY2(fault.startsWith(c.second), qPrintable(fault));
        }
    }

    void repeatedStartStop()
    {
        auto panel = panelWith(QStringLiteral("var n = 0; function onFrame(f) { n++; } function onStop() { sim.note('n=' + n); }"),
                               frames(50));
        for (int cycle = 0; cycle < 3; ++cycle) {
            panel->startButton->click();
            QVERIFY(panel->isBusy());
            panel->startButton->click(); // a second Start while running is ignored
            QTRY_COMPARE(processed(*panel), quint64(50));
            panel->stopButton->click();
            panel->stopButton->click();
            QTRY_VERIFY(!panel->isBusy());
            QVERIFY(!panel->mThread);
            QCOMPARE(lastStop(*panel)["notes"].toArray(), QJsonArray({"n=50"})); // a fresh engine every run
        }
        QCOMPARE(records(*panel).size(), 7);
    }

    void logicFaultsStopTheRun_data()
    {
        QTest::addColumn<QString>("script");
        QTest::addColumn<QString>("expected");
        QTest::newRow("error") << "function onFrame(f) { if (f.data[0] === 3) throw new TypeError('bad frame'); }"
                               << "onFrame: TypeError: bad frame";
        QTest::newRow("non-error") << "function onFrame(f) { throw 42; }" << "uncaught exception: 42";
        QTest::newRow("no-onFrame") << "var x = 1;" << "does not define function onFrame";
        QTest::newRow("syntax") << "function onFrame(f) {" << "loading the logic";
        QTest::newRow("top-level-throw") << "throw new Error('boom'); function onFrame(f) {}" << "loading the logic";
        QTest::newRow("bad-id") << "function onFrame(f) { sim.output(0x20000000, [1]); }" << "id must be an integer";
        QTest::newRow("nine-bytes") << "function onFrame(f) { sim.output(1, [1,2,3,4,5,6,7,8,9]); }" << "array of 0..8 bytes";
        QTest::newRow("bad-byte") << "function onFrame(f) { sim.output(1, [256]); }" << "each byte";
        QTest::newRow("sim-frozen") << "function onFrame(f) { 'use strict'; sim.output = null; }" << "TypeError";
        QTest::newRow("onStart") << "function onStart() { throw new Error('no start'); } function onFrame(f) {}" << "onStart: Error: no start";
        QTest::newRow("onTick") << "function onTick() { throw new Error('tick'); } function onFrame(f) {}" << "onTick: Error: tick";
    }
    void logicFaultsStopTheRun()
    {
        QFETCH(QString, script);
        QFETCH(QString, expected);
        auto panel = panelWith(script, frames(30));
        panel->startButton->click();
        QTRY_VERIFY(!panel->isBusy()); // the fault ends the run without Stop
        const QString status = panel->statusLabel->text();
        QVERIFY2(status.contains("FAULT: ") && status.contains(expected), qPrintable(status));
        const QJsonObject stop = lastStop(*panel);
        QCOMPARE(stop["reason"].toString(), QStringLiteral("logic fault"));
        QVERIFY(stop["fault"].toString().contains(expected));
        // Every loaded frame is accounted for, whichever handler faulted: given to onFrame or
        // unprocessed (a frame whose earlier tick faulted was counted in neither before).
        QCOMPARE(stop["input"]["processed"].toInteger() + stop["input"]["filtered"].toInteger()
                 + stop["input"]["unprocessed"].toInteger(), qint64(30));
        QVERIFY(panel->startButton->isEnabled()); // the installed logic may be started again
    }

    void longCallsAreInterrupted_data()
    {
        QTest::addColumn<QString>("script");
        QTest::addColumn<QString>("expected");
        QTest::newRow("onFrame") << "function onFrame(f) { while (true) {} }" << "onFrame";
        QTest::newRow("top-level") << "for (;;) {} function onFrame(f) {}" << "loading the logic";
        QTest::newRow("caught") << "function onFrame(f) { for (;;) { try { while (true) {} } catch (e) {} } }" << "onFrame";
        QTest::newRow("onStop") << "function onFrame(f) {} function onStop() { while (true) {} }" << "onStop";
    }
    void longCallsAreInterrupted()
    {
        QFETCH(QString, script);
        QFETCH(QString, expected);
        auto panel = panelWith(script, frames(3));
        QElapsedTimer elapsed;
        elapsed.start();
        panel->startButton->click();
        if (expected == "onStop") {
            QTRY_COMPARE(processed(*panel), quint64(3));
            panel->stopButton->click();
        }
        QTRY_VERIFY_WITH_TIMEOUT(!panel->isBusy(), 5000);
        QVERIFY(elapsed.elapsed() < 4000);
        const QString status = panel->statusLabel->text();
        QVERIFY2(status.contains("interrupted") && status.contains(expected), qPrintable(status));
    }

    // Issue #4 7535146172: call limit 0 = a call is never cut short. A call longer than the thread end
    // wait is not a fault; Stop still ends a call that never returns, after the thread end wait.
    void noCallLimitIsNotAFault()
    {
        const auto noLimit = [](AfmSimPanel::Config &c) { c.run.callLimitMs = 0; c.run.threadEndMs = 100; };
        {
            auto panel = panelWith(QStringLiteral("function onFrame(f) { var t = Date.now(); while (Date.now() - t < 400) {} }"),
                                   frames(2), noLimit);
            panel->startButton->click();
            QTRY_COMPARE_WITH_TIMEOUT(processed(*panel), quint64(2), 5000);
            // Both calls (400 ms each, longer than the 100 ms thread end wait) ran while Running
            // without a fault; Stop after the last one has returned (a call still running at Stop
            // gets the thread end wait, then the run ends as "did not end after Stop").
            QTest::qWait(600);
            if (panel->isBusy()) panel->stopButton->click();
            QTRY_VERIFY_WITH_TIMEOUT(!panel->isBusy(), 5000);
            QCOMPARE(lastStop(*panel)["fault"].toString(), QString());
        }
        {
            auto panel = panelWith(QStringLiteral("function onFrame(f) { for (;;) {} }"), frames(1), noLimit);
            panel->startButton->click();
            QTest::qWait(400);
            QVERIFY(panel->isBusy()); // not cut short
            QElapsedTimer elapsed;
            elapsed.start();
            panel->stopButton->click();
            QTRY_VERIFY_WITH_TIMEOUT(!panel->isBusy(), 5000);
            QVERIFY(elapsed.elapsed() < 4000);
        }
    }

    // Issue #4 7535146172: no per-call output cap (it was 64): 70 outputs in one call all count.
    void outputsPerCallUnlimited()
    {
        auto panel = panelWith(QStringLiteral("function onFrame(f) { for (var i = 0; i < 70; i++) sim.output(i, []); }"), frames(2));
        panel->startButton->click();
        QTRY_COMPARE(processed(*panel), quint64(2));
        panel->stopButton->click();
        QTRY_VERIFY(!panel->isBusy());
        const QJsonObject stop = lastStop(*panel);
        QCOMPARE(stop["output"]["produced"].toInt(), 140);
        QCOMPARE(stop["output"]["overflow"].toInt(), 0);
        QCOMPARE(stop["output"]["notSent"].toInt(), 140);
        QCOMPARE(stop["fault"].toString(), QString());
    }

    void insufficientInputIsReported()
    {
        {
            auto panel = panelWith(QStringLiteral("function onFrame(f) {}"));
            panel->startButton->click();
            QTest::qWait(150);
            panel->stopButton->click();
            QTRY_VERIFY(!panel->isBusy());
            QVERIFY(panel->statusLabel->text().contains("INSUFFICIENT: no input frames"));
            QCOMPARE(lastStop(*panel)["input"]["verdict"].toString(), QStringLiteral("INSUFFICIENT: no input frames"));
        }
        auto panel = panelWith(QStringLiteral("function onFrame(f) { sim.flagInsufficient('no RPM signal'); }"), frames(5));
        panel->startButton->click();
        QTRY_COMPARE(processed(*panel), quint64(5));
        panel->stopButton->click();
        QTRY_VERIFY(!panel->isBusy());
        QVERIFY(panel->statusLabel->text().contains("INSUFFICIENT INPUT (logic): no RPM signal"));
        QCOMPARE(lastStop(*panel)["insufficient"].toArray(), QJsonArray({"no RPM signal"}));
    }

    // A run with Trace Capture never sends (issue #4 7537201658: the panel's own live mode is gone;
    // this is the live run left besides a send session's).
    void shadowModeNeverSends()
    {
        auto *manager = CANConManager::getInstance();
        FakeConnection pcan(QStringLiteral("capture"), CANCon::NONE);
        FakeConnection vehicle(QStringLiteral("gvret"), CANCon::GVRET_SERIAL);
        const auto removePcan = addPcan(pcan);
        manager->add(&vehicle);
        auto cleanup = qScopeGuard([&] { manager->remove(&vehicle); });
        auto panel = panelWith(EchoScript, frames(5));
        QVERIFY(startLive(*panel, pcan));
        QVERIFY(panel->isBusy());
        QVERIFY(panel->modeLabel->text().startsWith("WITH TRACE CAPTURE"));
        QVector<CommFrame> live = frames(3, 10);
        emit manager->framesReceived(&vehicle, live); // another connection's frames are input too
        pcan.offer(frames(2, 20));
        QTRY_COMPARE(processed(*panel), quint64(5));
        // Outputs are counted on the simulation thread, never queued for the GUI.
        QTest::qWait(100);
        QVERIFY(panel->mShared->takeOutputs().isEmpty());
        panel->stopButton->click();
        QTRY_VERIFY(!panel->isBusy());
        QCOMPARE(vehicle.sends.load() + pcan.sends.load(), 0);
        QVERIFY(pcan.capture.active); // the capture is the main window's: the run's Stop leaves it on
        QCOMPARE(pcan.captureStops, 0);
        const QJsonObject stop = lastStop(*panel);
        QCOMPARE(stop["mode"].toString(), QStringLiteral("shadow"));
        QCOMPARE(stop["output"]["produced"].toInt(), 5);
        QCOMPARE(stop["output"]["sent"].toInt(), 0);
        QCOMPARE(stop["output"]["notSent"].toInt(), 5);
        QCOMPARE(stop["output"]["queueDropped"].toInt(), 0);
        QCOMPARE(stop["input"]["loadedFrames"].toInt(), 0); // the loaded list is not live input
        QCOMPARE(stop["input"]["liveFrames"].toInt(), 5);
        QVERIFY(stop["input"]["verdict"].toString().startsWith("UNKNOWN"));
        QCOMPARE(records(*panel).last()["event"].toString(), QStringLiteral("stop")); // no release record: not the run's
    }

    void connectionChangesStopTheRun_data()
    {
        QTest::addColumn<bool>("addVehicle");
        QTest::newRow("vehicle-added") << true;
        QTest::newRow("bench-disconnected") << false;
    }
    void connectionChangesStopTheRun()
    {
        QFETCH(bool, addVehicle);
        auto *manager = CANConManager::getInstance();
        FakeConnection bench(QStringLiteral("gvret"), CANCon::GVRET_SERIAL);
        FakeConnection vehicle(QStringLiteral("gvret2"), CANCon::GVRET_SERIAL);
        manager->add(&bench);
        auto cleanup = qScopeGuard([&] { manager->remove(&vehicle); manager->remove(&bench); });
        auto panel = panelWith(EchoScript, frames(2)); // a replay: its outputs are counted, never sent
        panel->startButton->click();
        QTRY_COMPARE(processed(*panel), quint64(2));
        QVERIFY(panel->isBusy());
        if (addVehicle) manager->add(&vehicle);
        else bench.setConnected(false);
        QTRY_VERIFY(!panel->isBusy());
        QCOMPARE(bench.sends.load() + vehicle.sends.load(), 0);
        QVERIFY(lastStop(*panel)["reason"].toString().contains(addVehicle ? "connections changed" : "not connected"));
    }

    void startRefusedUntilCaptureEnded_data()
    {
        QTest::addColumn<int>("kind");
        QTest::addColumn<QString>("expected");
        QTest::newRow("clean") << 0 << QString();
        QTest::newRow("active") << 1 << "capture is running";
        QTest::newRow("start-in-flight") << 2 << "capture is running";
        QTest::newRow("stop-in-flight") << 3 << "capture is running";
        QTest::newRow("stop-pending") << 4 << "capture is running";
        QTest::newRow("release-unknown") << 5 << "release is not confirmed";
        QTest::newRow("not-released") << 6 << "release is not confirmed";
        QTest::newRow("retirement-in-flight") << 7 << "release is not confirmed";
        QTest::newRow("trace-on") << 8 << "Trace OFF is not confirmed";
        QTest::newRow("trace-unknown") << 9 << "Trace OFF is not confirmed";
        QTest::newRow("trace-confirmed-off") << 10 << QString();
        QTest::newRow("other-disconnected") << 11 << "is not connected";
        QTest::newRow("two-pcan") << 12 << "more than one PCAN capture connection";
    }
    void startRefusedUntilCaptureEnded()
    {
        QFETCH(int, kind);
        QFETCH(QString, expected);
        auto *manager = CANConManager::getInstance();
        FakeConnection capture(QStringLiteral("capture"), CANCon::NONE);
        FakeConnection other(QStringLiteral("gvret"), CANCon::GVRET_SERIAL);
        capture.capture.supported = true;
        auto &s = capture.capture;
        switch (kind) {
        case 1: s.active = true; break;
        case 2: s.startInFlight = true; break;
        case 3: s.stopInFlight = true; break;
        case 4: s.stopPending = true; break;
        case 5: s.releaseUnknown = true; break;
        case 6: s.deviceReleased = false; break;
        case 7: s.retirementInFlight = true; break;
        case 8: s.traceClosure = CANConnection::TraceClosure::Active; break;
        case 9: s.traceClosure = CANConnection::TraceClosure::Unknown; break;
        case 10: s.traceClosure = CANConnection::TraceClosure::ConfirmedOff; break;
        case 11: other.setConnected(false); break;
        case 12: other.capture.supported = true; break;
        }
        capture.setConnected(false); // a passive capture backend is judged by its capture state only
        manager->add(&capture);
        manager->add(&other);
        auto cleanup = qScopeGuard([&] { manager->remove(&other); manager->remove(&capture); });
        // Issue #4 7537201658: the development Start replays; it opens no session of its own.
        auto panel = panelWith(EchoScript, frames(2));
        panel->startButton->click();
        if (expected.isEmpty()) {
            QVERIFY(panel->isBusy());
            QCOMPARE(capture.captureStarts + capture.jsCaptureStarts, 0);
            QCOMPARE(records(*panel).last()["pcanLiveInput"].toString(), QStringLiteral("n/a"));
            panel->stopButton->click();
            QTRY_VERIFY(!panel->isBusy());
            QCOMPARE(capture.captureStops, 0);
            const QJsonObject stop = lastStop(*panel);
            QCOMPARE(stop["mode"].toString(), QStringLiteral("bench-offline"));
            QVERIFY(!stop.contains("pcan"));
        } else {
            QVERIFY(!panel->isBusy());
            const QString status = panel->statusLabel->text();
            QVERIFY2(status.startsWith("Not started: ") && status.contains(expected), qPrintable(status));
            QCOMPARE(records(*panel).size(), 1); // only the update: a refused start writes nothing
            QCOMPARE(capture.captureStops, 0);
            QVERIFY(!capture.capture.active || kind == 1);
        }
        QCOMPARE(capture.sends.load() + other.sends.load(), 0);
    }

    // 【Claude Code（Opus 5.5）】Issue #4 plan 2: the run stops when its live input (the capture,
    // 7537201658) fails to start, ends on a device fault, or is taken over; the record says why.
    void liveInputEndStopsTheRun_data()
    {
        QTest::addColumn<int>("kind");
        QTest::addColumn<QString>("reason");
        QTest::addColumn<QString>("verdict");
        QTest::newRow("start-failed") << 0 << "did not start" << "UNKNOWN: PCAN live input did not start";
        QTest::newRow("device-fault") << 1 << "capture ended" << "UNKNOWN: PCAN reported errors";
        QTest::newRow("taken-over") << 2 << "another session took over" << "UNKNOWN: PCAN live-input counters unavailable";
        // The display losing frames is not the simulation losing them: its input bypasses the display.
        QTest::newRow("display-dropped") << 3 << "" << "UNKNOWN: PCAN live input; no loss counted";
    }
    void liveInputEndStopsTheRun()
    {
        QFETCH(int, kind);
        QFETCH(QString, reason);
        QFETCH(QString, verdict);
        auto *manager = CANConManager::getInstance();
        Q_UNUSED(manager);
        FakeConnection pcan(QStringLiteral("capture"), CANCon::NONE);
        const auto removePcan = addPcan(pcan);
        auto panel = panelWith(EchoScript, frames(2));
        QVERIFY(startLive(*panel, pcan));
        QVERIFY(panel->isBusy());
        pcan.offer(frames(2, 40));
        QTRY_COMPARE(processed(*panel), quint64(2)); // all input in: the verdict is about PCAN only
        auto &s = pcan.capture;
        switch (kind) {
        case 0: s.active = false; s.startSucceeded = false; break;
        case 1: s.active = false; s.failed = true; break;
        case 2: s.startCompleted = ++s.startRequest; s.jsInput = false; break; // another capture took the device
        case 3: s.displayDropped = 5; break;
        }
        if (kind == 3) panel->stopButton->click();
        QTRY_VERIFY(!panel->isBusy());
        const QJsonObject stop = lastStop(*panel);
        if (!reason.isEmpty()) QVERIFY2(stop["reason"].toString().contains(reason), qPrintable(stop["reason"].toString()));
        if (kind == 3) QCOMPARE(stop["pcan"]["displayDropped"].toInt(), 5);
        QCOMPARE(stop["input"]["loadedFrames"].toInt(), 0);
        QVERIFY2(stop["input"]["verdict"].toString().startsWith(verdict), qPrintable(stop["input"]["verdict"].toString()));
        // The capture is the main window's: the run never stops it.
        QCOMPARE(pcan.captureStops, 0);
        QCOMPARE(pcan.sends.load(), 0);
    }

    // 【Claude Code（Opus 5.5）】Issue #4 audit P0-2: a run has one input. Live takes only the
    // frames received during that run (never the loaded list, never an earlier run's); replay
    // takes only the loaded list as it is at Start (never live frames). Both hold over Stop
    // and a new Start.
    void liveAndReplayNeverMix()
    {
        auto *manager = CANConManager::getInstance();
        FakeConnection pcan(QStringLiteral("capture"), CANCon::NONE);
        const auto removePcan = addPcan(pcan);
        FakeConnection vehicle(QStringLiteral("gvret"), CANCon::GVRET_SERIAL);
        manager->add(&vehicle);
        auto cleanup = qScopeGuard([&] { manager->remove(&vehicle); });
        auto panel = panelWith(SumScript, frames(20));
        for (int cycle = 0; cycle < 2; ++cycle) {
            QVERIFY(startLive(*panel, pcan)); // live: with a capture (issue #4 7537201658)
            QVERIFY(panel->isBusy());
            QTest::qWait(100);
            QCOMPARE(processed(*panel), quint64(0)); // the 20 loaded frames are not live input
            QVector<CommFrame> live = frames(8, 100 + cycle * 10);
            emit manager->framesReceived(&vehicle, live);
            QTRY_COMPARE(processed(*panel), quint64(8));
            panel->stopButton->click();
            QTRY_VERIFY(!panel->isBusy());
            const QJsonObject stop = lastStop(*panel);
            QCOMPARE(stop["input"]["source"].toString(), QStringLiteral("live"));
            QCOMPARE(stop["input"]["loadedFrames"].toInt(), 0);
            QCOMPARE(stop["input"]["liveFrames"].toInt(), 8);
            QCOMPARE(stop["notes"].toArray(), QJsonArray({cycle ? "n=8 sum=908" : "n=8 sum=828"}));
            emit manager->framesReceived(&vehicle, live); // between runs: nobody's input
            QVERIFY(pcan.requestCaptureStop()); // the main window's Stop Capture
        }
        for (int cycle = 0; cycle < 2; ++cycle) {
            panel->startButton->click();
            QVERIFY(panel->isBusy());
            QVector<CommFrame> live = frames(8, 200);
            emit manager->framesReceived(&vehicle, live); // live frames are not replay input
            QTRY_COMPARE(processed(*panel), quint64(20));
            QTest::qWait(100);
            QCOMPARE(processed(*panel), quint64(20));
            panel->stopButton->click();
            QTRY_VERIFY(!panel->isBusy());
            const QJsonObject stop = lastStop(*panel);
            QCOMPARE(stop["input"]["source"].toString(), QStringLiteral("replay"));
            QCOMPARE(stop["input"]["loadedFrames"].toInt(), 20);
            QCOMPARE(stop["input"]["liveFrames"].toInt(), 0);
            QCOMPARE(stop["notes"].toArray(), QJsonArray({"n=20 sum=190"}));
        }
        QCOMPARE(vehicle.sends.load(), 0);
    }

    // 【Claude Code（Opus 5.5）】Issue #4 audit P0-3: only valid Classic CAN data frames reach
    // onFrame. A remote request with the same ID, error/status frames and CAN FD frames are
    // counted apart; a data frame too short for the logic is the logic's insufficient input.
    // The same holds for replay and for the PCAN live-input sink.
    void frameTypesAreSeparated()
    {
        const QString script = QStringLiteral(
            "var seen = [];\n"
            "function onFrame(f) {\n"
            "    seen.push(f.id.toString(16) + '/' + f.data.length);\n"
            "    if (f.data.length < 2) { sim.flagInsufficient('0x' + f.id.toString(16) + ' too short'); return; }\n"
            "    sim.output(0x7E0, [f.data[0], f.data[1]]);\n"
            "}\n"
            "function onStop() { sim.note(seen.join(' ')); }\n");
        QVector<CommFrame> typed{frame(1)}; // data, ID 0x123, 3 bytes
        CommFrame remote = frame(2);
        remote.setPayload({});
        remote.setFrameType(CommFrame::RemoteRequestFrame); // same ID, no data
        CommFrame error = frame(3);
        error.setPayload(QByteArray(8, '\0'));
        error.setFrameType(CommFrame::ErrorFrame);
        error.setError(CommFrame::UnknownError);
        CommFrame fd = frame(4);
        fd.setPayload(QByteArray(12, '\x04')); // CAN FD: not Classic CAN
        CommFrame tooShort = frame(5);
        tooShort.setPayload(QByteArray(1, '\x05'));
        typed << remote << error << fd << tooShort << frame(6, false); // and an own Tx frame
        auto check = [&](const QJsonObject &stop, const QString &status) {
            QCOMPARE(stop["input"]["processed"].toInt(), 2);
            QCOMPARE(stop["input"]["remoteFrames"].toInt(), 1);
            QCOMPARE(stop["input"]["errorFrames"].toInt(), 1);
            QCOMPARE(stop["input"]["invalidFrames"].toInt(), 1);
            QCOMPARE(stop["notes"].toArray(), QJsonArray({"123/3 123/1"}));
            QCOMPARE(stop["insufficient"].toArray(), QJsonArray({"0x123 too short"}));
            QCOMPARE(stop["output"]["produced"].toInt(), 1);
            QVERIFY2(status.contains("Not given to the logic: 1 error/status, 1 remote request, 1 invalid frames"), qPrintable(status));
        };
        {
            auto panel = panelWith(script, typed);
            panel->startButton->click();
            QTRY_COMPARE(processed(*panel), quint64(2));
            panel->stopButton->click();
            QTRY_VERIFY(!panel->isBusy());
            check(lastStop(*panel), panel->statusLabel->text());
            QVERIFY(lastStop(*panel)["input"]["verdict"].toString().startsWith("LOADED FRAMES PROCESSED"));
        }
        FakeConnection pcan(QStringLiteral("capture"), CANCon::NONE);
        const auto removePcan = addPcan(pcan);
        auto panel = panelWith(script, {});
        QVERIFY(startLive(*panel, pcan));
        QVERIFY(panel->isBusy());
        pcan.offer(typed);
        QTRY_COMPARE(processed(*panel), quint64(2));
        panel->stopButton->click();
        QTRY_VERIFY(!panel->isBusy());
        check(lastStop(*panel), panel->statusLabel->text());
        QCOMPARE(lastStop(*panel)["input"]["liveFrames"].toInt(), 5); // the Tx frame is not input
        QVERIFY(lastStop(*panel)["input"]["verdict"].toString().startsWith("UNKNOWN: CAN error/status frames"));
    }

    // 【Claude Code（Opus 5.5）】Issue #4 7516969432 item 2: the logic's onFrameFilter is parsed
    // and checked when it loads, from the JavaScript value as the worker reads it. Boundaries of
    // each field (CAN ID exact/list/range/mask/hex wildcard, 11/29-bit type, DLC) and every
    // refused form.
    void onFrameFilterRulesAndBoundaries()
    {
        QJSEngine engine;
        auto parse = [&](const QString &js, AfmFrameFilter *filter, QString *error) {
            const QJSValue v = engine.evaluate(QLatin1Char('(') + js + QLatin1Char(')'));
            return AfmFrameFilter::parse(v.isUndefined() ? QVariant() : v.toVariant(QJSValue::ConvertJSObjects), filter, error);
        };
        AfmFrameFilter f;
        QString error;
        QVERIFY(parse(QStringLiteral("undefined"), &f, &error)); // not declared: every frame
        QVERIFY(f.isAll());
        QVERIFY(f.passes(0x1FFFFFFF, true, 0));
        QCOMPARE(f.describe(), QStringLiteral("ALL"));
        QVERIFY(parse(QStringLiteral("{mode: 'ALL', rules: []}"), &f, &error));
        QVERIFY(f.isAll());
        QVERIFY2(parse(QStringLiteral("{mode: 'INCLUDE', rules: [{id: '0x100-0x1FF', type: 11, dlc: 8},"
                                      " {id: ['0x7E8', 0x7E9, '0x18DAF1xx', {value: '0x18DB0000', mask: '0x1FFF0000'}, {from: 0x200, to: '0x20F'}]},"
                                      " {dlc: '0-1'}, {id: '0x1FFFFFFF', type: '29'}]}"), &f, &error), qPrintable(error));
        QVERIFY(f.mode() == AfmFrameFilter::Mode::Include);
        QCOMPARE(f.ruleCount(), 4);
        QCOMPARE(f.describe(), QStringLiteral("INCLUDE [id 0x100-0x1ff & type 11 & dlc 8] | [id 0x7e8, 0x7e9, 0x18daf100/0x1fffff00,"
                                              " 0x18db0000/0x1fff0000, 0x200-0x20f] | [dlc 0-1] | [id 0x1fffffff & type 29]"));
        struct Case { quint32 id; bool extended; int length; bool passes; };
        const Case include[] = {
            {0x100, false, 8, true}, {0x1FF, false, 8, true}, {0x0FF, false, 8, false}, {0x200, false, 8, true},
            {0x100, true, 8, false},  // rule 1 is 11-bit only
            {0x100, false, 7, false}, // and 8 bytes only
            {0x7E8, false, 3, true}, {0x7E9, true, 3, true}, {0x7EA, false, 3, false},
            {0x18DAF1AB, true, 8, true}, {0x18DAF100, true, 8, true}, {0x18DAF2AB, true, 8, false}, {0x08DAF1AB, true, 8, false},
            {0x18DB1234, true, 8, true}, {0x18DC0000, true, 8, false},
            {0x20F, false, 5, true}, {0x210, false, 5, false},
            {0x555, false, 0, true}, {0x555, false, 1, true}, {0x555, false, 2, false},
            {0x1FFFFFFF, true, 8, true}, {0x1FFFFFFF, false, 8, false}, {0x1FFFFFFE, true, 8, false},
        };
        for (const Case &c : include)
            QVERIFY2(f.passes(c.id, c.extended, c.length) == c.passes,
                     qPrintable(QStringLiteral("INCLUDE 0x%1 ext=%2 dlc=%3").arg(c.id, 0, 16).arg(c.extended).arg(c.length)));
        QVERIFY2(parse(QStringLiteral("{mode: 'EXCLUDE', rules: [{id: '0x7Ex'}, {id: '0x123', dlc: [2, '4-5']}]}"), &f, &error), qPrintable(error));
        QCOMPARE(f.describe(), QStringLiteral("EXCLUDE [id 0x7e0/0x1ffffff0] | [id 0x123 & dlc 2, 4-5]"));
        const Case exclude[] = {
            {0x7DF, false, 8, true}, {0x7E0, false, 8, false}, {0x7EF, false, 8, false}, {0x7F0, false, 8, true},
            {0x17E0, true, 8, true}, // digits not written are zero: 0x7Ex is 0x7E0..0x7EF only
            {0x123, false, 2, false}, {0x123, false, 3, true}, {0x123, false, 4, false}, {0x123, false, 5, false}, {0x123, false, 6, true},
        };
        for (const Case &c : exclude)
            QVERIFY2(f.passes(c.id, c.extended, c.length) == c.passes,
                     qPrintable(QStringLiteral("EXCLUDE 0x%1 ext=%2 dlc=%3").arg(c.id, 0, 16).arg(c.extended).arg(c.length)));
        QVERIFY(parse(QStringLiteral("{mode: 'INCLUDE', rules: [{id: '0x1xxxxxxx'}]}"), &f, &error));
        QVERIFY(f.passes(0x1FFFFFFF, true, 8));
        QVERIFY(!f.passes(0x0FFFFFFF, true, 8));

        const QList<QPair<QString, QString>> refused{
            {"null", "must be an object"}, {"'INCLUDE'", "must be an object"}, {"{}", "mode is missing"},
            {"{mode: 'include', rules: [{id: 1}]}", "mode must be"}, {"{mode: 'INCLUDE'}", "needs at least one rule"},
            {"{mode: 'EXCLUDE', rules: []}", "needs at least one rule"}, {"{mode: 'ALL', rules: [{id: 1}]}", "takes no rules"},
            {"{mode: 'INCLUDE', rules: [{id: 1}], bus: 0}", "unknown key \"bus\""},
            {"{mode: 'INCLUDE', rules: {id: 1}}", "rules must be a list"},
            {"{mode: 'INCLUDE', rules: [{}]}", "rule 1 is empty"}, {"{mode: 'INCLUDE', rules: [{id: 1}, 5]}", "rule 2 must be an object"},
            {"{mode: 'INCLUDE', rules: [{bus: 1}]}", "unknown key \"bus\""}, {"{mode: 'INCLUDE', rules: [{data: [1]}]}", "unknown key \"data\""},
            {"{mode: 'INCLUDE', rules: [{id: '100'}]}", "0x-prefixed hex"}, {"{mode: 'INCLUDE', rules: [{id: '0x12g'}]}", "0x-prefixed hex"},
            {"{mode: 'INCLUDE', rules: [{id: 0x20000000}]}", "from 0 to 536870911"}, {"{mode: 'INCLUDE', rules: [{id: '0x20000000'}]}", "0x1fffffff"},
            {"{mode: 'INCLUDE', rules: [{id: -1}]}", "whole number"}, {"{mode: 'INCLUDE', rules: [{id: 1.5}]}", "whole number"},
            {"{mode: 'INCLUDE', rules: [{id: true}]}", "must be a number"}, {"{mode: 'INCLUDE', rules: [{id: []}]}", "id list is empty"},
            {"{mode: 'INCLUDE', rules: [{id: '0x1FF-0x100'}]}", "reversed"}, {"{mode: 'INCLUDE', rules: [{id: {from: 2, to: 1}}]}", "reversed"},
            {"{mode: 'INCLUDE', rules: [{id: {from: 1}}]}", "needs keys from and to"},
            {"{mode: 'INCLUDE', rules: [{id: {value: 0x101, mask: 0x100}}]}", "bits outside mask"},
            {"{mode: 'INCLUDE', rules: [{id: '0x2xxxxxxx'}]}", "over 29 bits"}, {"{mode: 'INCLUDE', rules: [{id: '0x1xxxxxxxx'}]}", "up to 8 hex digits"},
            {"{mode: 'INCLUDE', rules: [{id: '7Ex'}]}", "must be 0x"}, {"{mode: 'INCLUDE', rules: [{id: '0x7Gx'}]}", "not hex"},
            {"{mode: 'INCLUDE', rules: [{id: '0x800', type: 11}]}", "can never be an 11-bit ID"},
            {"{mode: 'INCLUDE', rules: [{id: '0x800-0x900', type: 11}]}", "can never be an 11-bit ID"},
            {"{mode: 'INCLUDE', rules: [{type: 12}]}", "type must be 11 or 29"}, {"{mode: 'INCLUDE', rules: [{type: 'ext'}]}", "type must be 11 or 29"},
            {"{mode: 'INCLUDE', rules: [{dlc: 9}]}", "from 0 to 8"}, {"{mode: 'INCLUDE', rules: [{dlc: '5-2'}]}", "reversed"},
            {"{mode: 'INCLUDE', rules: [{dlc: []}]}", "dlc list is empty"}, {"{mode: 'INCLUDE', rules: [{dlc: '0x8'}]}", "number from 0 to 8"},
        };
        for (const auto &c : refused) {
            AfmFrameFilter kept;
            QVERIFY2(!parse(c.first, &kept, &error), qPrintable(c.first));
            QVERIFY2(error.startsWith("onFrameFilter: ") && error.contains(c.second), qPrintable(c.first + " -> " + error));
        }
        // Issue #4 7535146172: no cap on rules or items (it was 256 rules / 4096 items).
        QStringList many;
        for (int i = 0; i <= 300; ++i) many << QStringLiteral("{id: %1}").arg(i);
        QVERIFY2(parse(QStringLiteral("{mode: 'INCLUDE', rules: [%1]}").arg(many.join(',')), &f, &error), qPrintable(error));
        QVERIFY2(parse(QStringLiteral("{mode: 'INCLUDE', rules: [{id: Array.from({length: 5000}, (_, i) => i)}]}"), &f, &error),
                 qPrintable(error));
    }

    // 【Claude Code（Opus 5.5）】Issue #4 7516969432 item 2: offline replay with an onFrameFilter.
    // Only matching frames reach onFrame; filtered frames still move the frame clock, so onTick
    // runs exactly as without a filter (every frame from 81 ms on is filtered: the ticks from 82 ms
    // on are due only through them, and still run); processed + filtered = loaded frames, nothing counted as dropped or
    // unprocessed; the stop record names the filter. A filter that removes everything is
    // INSUFFICIENT; an invalid filter refuses the logic at load.
    void onFrameFilterReplayKeepsTicksAndCounts()
    {
        const QString body = QStringLiteral(
            "var seen = 0, wanted = 0, ticks = 0;\n"
            "function onFrame(f) { seen++; if (f.id === 0x123 && f.data.length === 3) wanted++; }\n"
            "function onTick(ms) { ticks++; }\n"
            "function onStop() { sim.note('seen=' + seen + ' wanted=' + wanted + ' ticks=' + ticks); }\n");
        QVector<CommFrame> input = frames(100); // 0x123, 3 bytes, at n ms
        for (int n = 0; n < input.size(); n += 4) input[n].setFrameId(0x456); // 25 frames
        for (int n = 81; n < input.size(); ++n) input[n].setFrameId(0x456);  // 15 more
        input[50].setPayload(QByteArray(8, '\x50')); // 0x123 but 8 bytes: filtered by dlc
        auto run = [&](const QString &filter, quint64 processedFrames, quint64 filteredFrames) {
            auto panel = panelWith(filter + body, input);
            panel->startButton->click();
            [&] { QTRY_COMPARE(processed(*panel) + panel->mShared->filtered.load(), quint64(100)); }();
            panel->stopButton->click();
            [&] { QTRY_VERIFY(!panel->isBusy()); }();
            const QJsonObject stop = lastStop(*panel);
            [&] {
                QCOMPARE(stop["input"]["loadedFrames"].toInt(), 100);
                QCOMPARE(quint64(stop["input"]["processed"].toInteger()), processedFrames);
                QCOMPARE(quint64(stop["input"]["filtered"].toInteger()), filteredFrames);
                QCOMPARE(stop["input"]["dropped"].toInt(), 0);
                QCOMPARE(stop["input"]["unprocessed"].toInt(), 0);
                QCOMPARE(stop["ticks"].toInt(), 99); // every 1 ms (the default)
                QCOMPARE(stop["fault"].toString(), QString());
            }();
            return std::make_pair(stop, panel->statusLabel->text());
        };
        const auto [all, allStatus] = run(QString(), 100, 0);
        QCOMPARE(all["input"]["onFrameFilter"].toString(), QStringLiteral("ALL"));
        QCOMPARE(all["notes"].toArray(), QJsonArray({"seen=100 wanted=59 ticks=99"}));
        QVERIFY2(!allStatus.contains("filtered"), qPrintable(allStatus));
        const auto [some, someStatus] = run(QStringLiteral("var onFrameFilter = {mode: 'INCLUDE', rules: [{id: '0x123', type: 11, dlc: 3}]};\n"), 59, 41);
        QCOMPARE(some["input"]["onFrameFilter"].toString(), QStringLiteral("INCLUDE [id 0x123 & type 11 & dlc 3]"));
        QCOMPARE(some["notes"].toArray(), QJsonArray({"seen=59 wanted=59 ticks=99"}));
        QVERIFY(some["input"]["verdict"].toString().startsWith("LOADED FRAMES PROCESSED"));
        QVERIFY2(someStatus.contains("41 frames filtered"), qPrintable(someStatus));
        const auto [none, noneStatus] = run(QStringLiteral("var onFrameFilter = {mode: 'EXCLUDE', rules: [{dlc: '0-8'}]};\n"), 0, 100);
        QCOMPARE(none["notes"].toArray(), QJsonArray({"seen=0 wanted=0 ticks=99"}));
        QVERIFY2(none["input"]["verdict"].toString().startsWith("INSUFFICIENT: no input frames passed the logic's onFrameFilter"),
                 qPrintable(none["input"]["verdict"].toString()));

        auto panel = panelWith(QStringLiteral("var onFrameFilter = {mode: 'INCLUDE', rules: [{id: '0x800', type: 11}]};\n") + body, input);
        panel->startButton->click();
        QTRY_VERIFY(!panel->isBusy()); // refused at load: the run ends as a logic fault
        const QJsonObject stop = lastStop(*panel);
        QCOMPARE(stop["reason"].toString(), QStringLiteral("logic fault"));
        QVERIFY2(stop["fault"].toString().contains("loading the logic: onFrameFilter: rule 1 id \"0x800\" can never be an 11-bit ID"),
                 qPrintable(stop["fault"].toString()));
        QCOMPARE(stop["input"]["processed"].toInt(), 0);
        QCOMPARE(stop["input"]["filtered"].toInt(), 0);
        QCOMPARE(stop["input"]["onFrameFilter"].toString(), QString());
        QCOMPARE(stop["ticks"].toInt(), 0);
        QVERIFY(panel->startButton->isEnabled());

        // A function is not a filter declaration (converted, it would read as "not declared").
        auto callback = panelWith(QStringLiteral("function onFrameFilter(f) { return true; }\n") + body, input);
        callback->startButton->click();
        QTRY_VERIFY(!callback->isBusy());
        const QJsonObject refusedStop = lastStop(*callback);
        QCOMPARE(refusedStop["reason"].toString(), QStringLiteral("logic fault"));
        QVERIFY2(refusedStop["fault"].toString().contains("loading the logic: onFrameFilter: must be an object {mode, rules}, not a function"),
                 qPrintable(refusedStop["fault"].toString()));
    }

    // Issue #4 7538044052, 7552123787 items 4 and 5: the left side's PCAN numbers. Frames read is the
    // connection's count; its f/s (was "Frames per second") is the change of the count since the
    // previous refresh over the measured time. The numbers change at most once a second (the GUI
    // tick calls more often), when the connection comes or goes, and a new session that starts its
    // count again at 0 never gives a negative rate.
    void leftStatsPcanFramesPerSecond()
    {
        LeftStatsPanel panel;
        auto *total = panel.findChild<QLabel *>(QStringLiteral("pcanFramesRead"));
        auto *rate = panel.findChild<QLabel *>(QStringLiteral("pcanFramesPerSecond"));
        QVERIFY(total && rate);
        QStringList texts;
        for (auto *label : panel.findChildren<QLabel *>()) texts << label->text();
        QVERIFY2(texts.contains(QStringLiteral("f/s")), qPrintable(texts.join(QLatin1Char('|'))));
        QVERIFY2(!texts.join(QLatin1Char('|')).contains(QStringLiteral("Frames per second")), qPrintable(texts.join(QLatin1Char('|'))));
        QCOMPARE(total->text(), QStringLiteral("-")); // no PCAN capture connection
        QCOMPARE(rate->text(), QStringLiteral("-"));
        CANConnection::CaptureControlState state;
        state.supported = true;
        auto at = [&](qint64 ms, quint64 received) {
            state.received = received;
            panel.updatePcan(&state, ms);
        };
        at(10000, 0); // the first values are shown at once
        QCOMPARE(total->text(), QStringLiteral("0"));
        QCOMPARE(rate->text(), QStringLiteral("0"));
        at(10250, 250);
        at(10500, 500);
        at(10750, 750);
        QCOMPARE(total->text(), QStringLiteral("0")); // not yet a second
        QCOMPARE(rate->text(), QStringLiteral("0"));
        at(11000, 1000); // 1000 frames in 1000 ms
        QCOMPARE(total->text(), QStringLiteral("1000"));
        QCOMPARE(rate->text(), QStringLiteral("1000"));
        at(12250, 2500); // the tick came late: 1500 frames in 1250 ms
        QCOMPARE(total->text(), QStringLiteral("2500"));
        QCOMPARE(rate->text(), QStringLiteral("1200"));
        at(13250, 2500); // idle for a second
        QCOMPARE(rate->text(), QStringLiteral("0"));
        at(13500, 100); // a new session: its 100 frames came after the previous refresh...
        QCOMPARE(total->text(), QStringLiteral("2500")); // ...shown at the next one
        at(14250, 400);
        QCOMPARE(total->text(), QStringLiteral("400"));
        QCOMPARE(rate->text(), QStringLiteral("400")); // 400 frames in 1000 ms
        state.supported = false; // not a capture connection: as none, at once
        panel.updatePcan(&state, 14500);
        QCOMPARE(total->text(), QStringLiteral("-"));
        QCOMPARE(rate->text(), QStringLiteral("-"));
        panel.updatePcan(nullptr);
        QCOMPARE(rate->text(), QStringLiteral("-"));
        state.supported = true; // back: shown at once, the rate starts again from this sample
        at(14750, 500);
        QCOMPARE(total->text(), QStringLiteral("500"));
        QCOMPARE(rate->text(), QStringLiteral("0"));
    }

    // Issue #15 item 7: UI Statistics Refresh sets how often the numbers change (f/s over the time
    // between two refreshes); the first values and a connection that goes are shown at once as before.
    void leftStatsRefreshIsASetting()
    {
        LeftStatsPanel panel;
        QCOMPARE(panel.refreshMs(), LeftStatsPanel::RefreshMs);
        panel.setRefreshMs(2000);
        QCOMPARE(panel.refreshMs(), qint64(2000));
        auto *total = panel.findChild<QLabel *>(QStringLiteral("pcanFramesRead"));
        auto *rate = panel.findChild<QLabel *>(QStringLiteral("pcanFramesPerSecond"));
        QVERIFY(total && rate);
        CANConnection::CaptureControlState state;
        state.supported = true;
        auto at = [&](qint64 ms, quint64 received) {
            state.received = received;
            panel.updatePcan(&state, ms);
        };
        at(10000, 0); // the first values at once
        QCOMPARE(total->text(), QStringLiteral("0"));
        at(11000, 1000); // a second: not yet
        at(11750, 1750);
        QCOMPARE(total->text(), QStringLiteral("0"));
        at(12000, 2000); // 2000 frames in 2000 ms
        QCOMPARE(total->text(), QStringLiteral("2000"));
        QCOMPARE(rate->text(), QStringLiteral("1000"));
        panel.setRefreshMs(250);
        at(12250, 2500); // 500 frames in 250 ms
        QCOMPARE(total->text(), QStringLiteral("2500"));
        QCOMPARE(rate->text(), QStringLiteral("2000"));
        panel.setRefreshMs(0); // never 0: no f/s over 0 ms
        QCOMPARE(panel.refreshMs(), qint64(1));
        at(12250, 2600);
        QCOMPARE(total->text(), QStringLiteral("2500"));
        panel.updatePcan(nullptr); // a connection that goes: at once
        QCOMPARE(total->text(), QStringLiteral("-"));
    }

    // Issue #15 (7559491139): the Send Logic counters follow UI Statistics Refresh as the PCAN
    // statistics: they change at most once every refreshMs(), to the latest values given, so no
    // count is lost; the first values and a run that starts or ends at once; the input filter rules
    // at once. The PCAN Clear is still at once between two refreshes.
    void leftStatsLogicFollowsRefresh()
    {
        LeftStatsPanel panel;
        panel.setRefreshMs(2000);
        auto *received = panel.findChild<QLabel *>(QStringLiteral("logicJsReceived"));
        auto *filtered = panel.findChild<QLabel *>(QStringLiteral("logicFiltered"));
        auto *dropped = panel.findChild<QLabel *>(QStringLiteral("logicDropped"));
        auto *details = panel.findChild<QPlainTextEdit *>(QStringLiteral("inputFilterDetails"));
        QVERIFY(received && filtered && dropped && details);
        const auto shown = [&] { return QStringList{received->text(), filtered->text(), dropped->text()}; };
        const auto counts = [](const char *r, const char *f, const char *d) {
            return QStringList{QLatin1String(r), QLatin1String(f), QLatin1String(d)};
        };
        QCOMPARE(shown(), counts("0", "0", "0"));

        AfmSimPanel::LogicStats stats;
        panel.updateLogic(stats, 10000); // the first values at once (no run yet)
        QCOMPARE(shown(), counts("0", "0", "0"));
        stats.hasRun = stats.running = true; // a run starts: at once
        stats.jsReceived = 10;
        stats.filtered = 5;
        panel.updateLogic(stats, 10250);
        QCOMPARE(shown(), counts("10", "5", "0"));
        stats.jsReceived = 300;
        stats.filtered = 50;
        stats.dropped = 2;
        stats.inputFilter = QStringLiteral("INCLUDE [id 0x123]");
        panel.updateLogic(stats, 11000); // within 2000 ms: the counters wait, the rules do not
        QCOMPARE(shown(), counts("10", "5", "0"));
        QVERIFY(dropped->styleSheet().isEmpty());
        QCOMPARE(details->toPlainText(), QStringLiteral("Current run:\nINCLUDE [id 0x123]"));
        stats.jsReceived = 400;
        panel.updateLogic(stats, 12249);
        QCOMPARE(shown(), counts("10", "5", "0"));
        stats.jsReceived = 450;
        stats.filtered = 60;
        panel.updateLogic(stats, 12250); // 2000 ms after the previous refresh: the latest values
        QCOMPARE(shown(), counts("450", "60", "2"));
        QVERIFY(!dropped->styleSheet().isEmpty()); // above 0: red, with the count
        stats.jsReceived = 460;
        panel.updateLogic(stats, 13000);
        QCOMPARE(shown(), counts("450", "60", "2"));
        panel.setRefreshMs(250); // a new setting: from the next refresh on
        panel.updateLogic(stats, 13000);
        QCOMPARE(shown(), counts("460", "60", "2"));
        panel.setRefreshMs(2000);
        stats.jsReceived = 520;
        stats.running = false; // the run ends: its last counts at once
        panel.updateLogic(stats, 13100);
        QCOMPARE(shown(), counts("520", "60", "2"));
        QCOMPARE(details->toPlainText(), QStringLiteral("Last run:\nINCLUDE [id 0x123]"));
        panel.updateLogic(stats, 13200); // nothing new
        QCOMPARE(shown(), counts("520", "60", "2"));
        stats.running = true; // a new run: from 0 at once
        stats.jsReceived = stats.filtered = stats.dropped = 0;
        panel.updateLogic(stats, 13300);
        QCOMPARE(shown(), counts("0", "0", "0"));
        QVERIFY(dropped->styleSheet().isEmpty());

        // The PCAN statistics on the same interval; Clear at once between two refreshes.
        auto *total = panel.findChild<QLabel *>(QStringLiteral("pcanFramesRead"));
        auto *clear = panel.findChild<QPushButton *>(QStringLiteral("pcanStatsClear"));
        QVERIFY(total && clear);
        CANConnection::CaptureControlState state;
        state.supported = true;
        state.received = 100;
        panel.updatePcan(&state, 20000);
        QCOMPARE(total->text(), QStringLiteral("100"));
        state.received = 150;
        panel.updatePcan(&state, 21000);
        QCOMPARE(total->text(), QStringLiteral("100"));
        clear->click();
        QCOMPARE(total->text(), QStringLiteral("0"));
        state.received = 170;
        panel.updatePcan(&state, 22000);
        QCOMPARE(total->text(), QStringLiteral("20"));
    }

    // Issue #4 7552123787 items 5 and 7: every statistic shows its count and f/s; one the driver cannot
    // report (-1) is N/A, never 0; a value of 0 is 0. Clear starts the counts shown from 0 and changes
    // nothing it was given; a new session after Clear shows all of its own counts.
    void leftStatsNotAvailableAndClear()
    {
        LeftStatsPanel panel;
        const QStringList names{QStringLiteral("pcanDiagnosticRequestRx"), QStringLiteral("pcanDiagnosticResponseRx"), // issue #18
                                QStringLiteral("pcanDiagnosticTx"), QStringLiteral("pcanRemote"),
                                QStringLiteral("pcanError"), QStringLiteral("pcanOverload"), QStringLiteral("pcanEcho"),
                                QStringLiteral("pcanInvalid"), QStringLiteral("pcanStatus"), QStringLiteral("pcanOverrun"),
                                QStringLiteral("pcanQueueOverrun"), QStringLiteral("pcanReadError"), QStringLiteral("pcanWriteError"),
                                // Issue #17
                                QStringLiteral("pcanTxAccepted"), QStringLiteral("pcanTxConfirmed"),
                                QStringLiteral("pcanDiagnosticResponse"), QStringLiteral("pcanDiagnosticTimeout")};
        for (const QString &name : names) {
            QVERIFY2(panel.findChild<QLabel *>(name) && panel.findChild<QLabel *>(name + QStringLiteral("Rate")), qPrintable(name));
            QCOMPARE(panel.findChild<QLabel *>(name)->text(), QStringLiteral("-"));
        }
        const auto text = [&](const QString &name) { return panel.findChild<QLabel *>(name)->text(); };
        auto *clear = panel.findChild<QPushButton *>(QStringLiteral("pcanStatsClear"));
        QVERIFY(clear);
        QCOMPARE(clear->text(), QStringLiteral("Clear"));
        // Issue #17: the send confirmation rows are a third column (rows 1-2), so the box is no taller.
        auto *grid = qobject_cast<QGridLayout *>(panel.pcanBox()->layout());
        QVERIFY(grid);
        QCOMPARE(grid->rowCount(), 8); // the headings and 7 rows, as before
        const auto position = [&](const QString &name) {
            int row = -1, column = -1, rows = 0, columns = 0;
            grid->getItemPosition(grid->indexOf(panel.pcanBox()->findChild<QLabel *>(name)), &row, &column, &rows, &columns);
            return QPair<int, int>(row, column);
        };
        QCOMPARE(position(QStringLiteral("pcanTxAccepted")), qMakePair(1, 9));
        QCOMPARE(position(QStringLiteral("pcanTxConfirmed")), qMakePair(2, 9));
        // Issue #18: the diagnostic frames read below Frames read, requests then answers ...
        QCOMPARE(position(QStringLiteral("pcanDiagnosticRequestRx")), qMakePair(2, 1));
        QCOMPARE(position(QStringLiteral("pcanDiagnosticResponseRx")), qMakePair(3, 1));
        QCOMPARE(grid->itemAtPosition(2, 0)->widget()->property("text").toString(), QStringLiteral("Diagnostic:"));
        QCOMPARE(grid->itemAtPosition(3, 0)->widget()->property("text").toString(), QStringLiteral("Diagnostic Response:"));
        // ... and the diagnostic frames sent and the Send Logic requests' outcomes in one row under Send Logic.
        const QStringList sent{QStringLiteral("pcanDiagnosticTx"), QStringLiteral("pcanDiagnosticResponse"),
                               QStringLiteral("pcanDiagnosticTimeout")};
        QGroupBox *logic = nullptr;
        for (auto *box : panel.findChildren<QGroupBox *>())
            if (box->title() == QStringLiteral("Send Logic")) logic = box;
        QVERIFY(logic);
        int previousX = -1;
        panel.resize(1400, 400);
        panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));
        for (const QString &name : sent) {
            QVERIFY2(!panel.pcanBox()->findChild<QLabel *>(name), qPrintable(name));
            auto *count = logic->findChild<QLabel *>(name);
            QVERIFY2(count && logic->findChild<QLabel *>(name + QStringLiteral("Rate")), qPrintable(name));
            QCOMPARE(count->y(), logic->findChild<QLabel *>(sent.first())->y());
            QVERIFY(count->x() > previousX);
            previousX = count->x();
        }
        QVERIFY(logic->findChild<QLabel *>(sent.first())->y() > logic->findChild<QLabel *>(QStringLiteral("logicJsReceived"))->y());

        CANConnection::CaptureControlState state; // a backend without these counters: all -1
        state.supported = true;
        panel.updatePcan(&state, 1000);
        for (const QString &name : names) {
            QCOMPARE(text(name), QStringLiteral("N/A"));
            QCOMPARE(text(name + QStringLiteral("Rate")), QStringLiteral("N/A"));
        }
        QCOMPARE(text(QStringLiteral("pcanFramesRead")), QStringLiteral("0"));

        auto &s = state.stats; // as PCAN gives them: everything but overload
        s.session = 7;
        s.diagnosticRequestRx = 10; s.diagnosticResponseRx = 7; s.diagnosticTx = 4; s.remote = 0; s.error = 2; s.echo = 0; s.invalid = 0;
        s.status = 1; s.overrun = 0; s.queueOverrun = 0; s.readError = 1; s.writeError = 0;
        s.txAccepted = 6; s.txConfirmed = 5; s.diagnosticResponse = 1; s.diagnosticTimeout = 0; // issue #17
        state.received = 100;
        panel.updatePcan(&state, 2000);
        QCOMPARE(text(QStringLiteral("pcanOverload")), QStringLiteral("N/A"));
        QCOMPARE(text(QStringLiteral("pcanOverloadRate")), QStringLiteral("N/A"));
        QCOMPARE(text(QStringLiteral("pcanRemote")), QStringLiteral("0")); // a real 0
        QCOMPARE(text(QStringLiteral("pcanDiagnosticRequestRx")), QStringLiteral("10"));
        QCOMPARE(text(QStringLiteral("pcanDiagnosticRequestRxRate")), QStringLiteral("10")); // from 0 (N/A) to 10 in 1000 ms
        QCOMPARE(text(QStringLiteral("pcanDiagnosticResponseRx")), QStringLiteral("7"));
        QCOMPARE(text(QStringLiteral("pcanDiagnosticTx")), QStringLiteral("4"));
        QCOMPARE(text(QStringLiteral("pcanFramesRead")), QStringLiteral("100"));
        QCOMPARE(text(QStringLiteral("pcanFramesPerSecond")), QStringLiteral("100"));
        QCOMPARE(text(QStringLiteral("pcanTxAccepted")), QStringLiteral("6"));
        QCOMPARE(text(QStringLiteral("pcanTxConfirmedRate")), QStringLiteral("5"));
        QCOMPARE(text(QStringLiteral("pcanDiagnosticResponse")), QStringLiteral("1"));
        QCOMPARE(text(QStringLiteral("pcanDiagnosticTimeout")), QStringLiteral("0"));

        const auto before = state;
        clear->click();
        for (const QString &name : names)
            if (name != QStringLiteral("pcanOverload")) QCOMPARE(text(name), QStringLiteral("0"));
        QCOMPARE(text(QStringLiteral("pcanOverload")), QStringLiteral("N/A"));
        QCOMPARE(text(QStringLiteral("pcanFramesRead")), QStringLiteral("0"));
        QCOMPARE(text(QStringLiteral("pcanFramesPerSecond")), QStringLiteral("100")); // the speed, not a count
        QCOMPARE(state.received, before.received); // only what is shown
        QCOMPARE(state.stats.diagnosticRequestRx, before.stats.diagnosticRequestRx);

        s.diagnosticRequestRx = 25; s.diagnosticTimeout = 2; s.error = 3; state.received = 400;
        panel.updatePcan(&state, 2500);
        QCOMPARE(text(QStringLiteral("pcanDiagnosticRequestRx")), QStringLiteral("0")); // the next refresh is due at 3000
        panel.updatePcan(&state, 3000);
        QCOMPARE(text(QStringLiteral("pcanDiagnosticRequestRx")), QStringLiteral("15")); // since Clear
        QCOMPARE(text(QStringLiteral("pcanDiagnosticRequestRxRate")), QStringLiteral("15"));
        QCOMPARE(text(QStringLiteral("pcanDiagnosticTimeout")), QStringLiteral("2")); // under Send Logic, Clear as before
        QCOMPARE(text(QStringLiteral("pcanError")), QStringLiteral("1"));
        QCOMPARE(text(QStringLiteral("pcanFramesRead")), QStringLiteral("300"));
        QCOMPARE(text(QStringLiteral("pcanFramesPerSecond")), QStringLiteral("300"));

        // A new session (new counters, here already above the Clear values): all of its counts.
        s.session = 8; s.diagnosticRequestRx = 30; s.error = 0; state.received = 500;
        panel.updatePcan(&state, 4000);
        QCOMPARE(text(QStringLiteral("pcanDiagnosticRequestRx")), QStringLiteral("30"));
        QCOMPARE(text(QStringLiteral("pcanDiagnosticRequestRxRate")), QStringLiteral("30"));
        QCOMPARE(text(QStringLiteral("pcanError")), QStringLiteral("0"));
        QCOMPARE(text(QStringLiteral("pcanFramesRead")), QStringLiteral("500"));

        panel.updatePcan(nullptr, 4100); // no connection: "-", Clear changes nothing
        clear->click();
        QCOMPARE(text(QStringLiteral("pcanDiagnosticRequestRx")), QStringLiteral("-"));
        QCOMPARE(text(QStringLiteral("pcanDiagnosticTx")), QStringLiteral("-"));
    }

    // Issue #22 7786569171, 7786588058: the main window's table has one row for each ID received live and
    // does not scroll; the frames sent are in it, in blue, and nowhere else; the colours are explained
    // under it. Double click, centring on a frame and markers work on the row of the frame's ID. A loaded
    // list is shown whole.
    void mainWindowLiveTableOneRowPerId()
    {
        auto *view = window->ui->canFramesView;
        auto *live = qobject_cast<CommFrameLiveView *>(view->model());
        QVERIFY(live);
        const bool autoScroll = window->ui->cbAutoScroll->isChecked();
        auto clear = qScopeGuard([&] {
            window->model->clearFrames();
            window->refreshFrameTable();
            window->ui->cbAutoScroll->setChecked(autoScroll);
        });
        window->model->clearFrames();
        window->ui->cbAutoScroll->setChecked(true);
        QVector<CommFrame> frames;
        for (int i = 0; i < 240; ++i) { // two frames of each of 120 IDs
            CommFrame f;
            f.setFrameId(0x100 + i % 120);
            f.setBus(0);
            f.setPayload(QByteArray::fromHex("0102"));
            f.setTimeStamp(CommFrame::TimeStamp(0, 1000 * (i + 1)));
            frames.append(f);
        }
        window->model->addFrames(nullptr, frames);
        window->refreshFrameTable(); // issue #15 item 7: the table's own refresh
        QCOMPARE(window->model->getListReference()->size(), 240);
        QCOMPARE(view->model()->rowCount(), 120);
        QCOMPARE(view->verticalScrollBar()->value(), 0); // Auto Scroll is for a list of frames
        const auto id = [&](int row) { return view->model()->index(row, int(Column::FrameId)).data().toString().right(3); };
        QCOMPARE(id(0), QStringLiteral("100"));
        QCOMPARE(id(119), QStringLiteral("177"));

        // A frame sent (the driver's echo): a row at once at the next refresh, and in no list.
        CommFrame sent;
        sent.setFrameId(0x7E0);
        sent.setBus(0);
        sent.setPayload(QByteArray::fromHex("0210030000000000"));
        sent.setReceived(false);
        QTest::qWait(5); // sent after the frames above came (issue #23: the IDs new since sending are counted from it)
        emit CANConManager::getInstance()->framesSent({sent});
        window->refreshFrameTable();
        QCOMPARE(view->model()->rowCount(), 121);
        QCOMPARE(id(120), QStringLiteral("7E0")); // at the bottom: the first on top (issue #23 7803391034)
        QCOMPARE(view->model()->index(120, int(Column::FrameId)).data(Qt::ForegroundRole).value<QColor>(), CommFrameModel::sentColor());
        QCOMPARE(window->model->getListReference()->size(), 240);
        QCOMPARE(window->ui->lbNumFrames->text(), QStringLiteral("240"));
        auto *legend = window->findChild<QLabel *>(QStringLiteral("lblFrameColours"));
        QVERIFY(legend);
        for (const QColor &colour : {CommFrameModel::sentColor(), CommFrameModel::answerColor(), CommFrameModel::requestColor(),
                                     CommFrameLiveView::newFrameColor(), CommFrameLiveView::newSinceSendingColor()})
            QVERIFY(legend->text().contains(colour.name()));
        // Issue #23 7802501983: the boxes under the table hide the sent rows and show only the IDs that
        // appeared after sending started (its time in the box's text).
        auto *showSent = window->findChild<QCheckBox *>(QStringLiteral("cbShowSentFrames"));
        auto *onlyNew = window->findChild<QCheckBox *>(QStringLiteral("cbOnlyNewSinceSending"));
        QVERIFY(showSent && onlyNew);
        QVERIFY(showSent->isChecked() && !onlyNew->isChecked());
        auto boxes = qScopeGuard([&] { showSent->setChecked(true); onlyNew->setChecked(false); });
        QTRY_VERIFY(onlyNew->text().contains(QDateTime::fromMSecsSinceEpoch(live->sendingStartedMs()).toString(QStringLiteral("HH:mm:ss"))));
        showSent->setChecked(false);
        QCOMPARE(view->model()->rowCount(), 120);
        showSent->setChecked(true);
        onlyNew->setChecked(true); // the 120 IDs were there before 7E0 was sent
        QCOMPARE(view->model()->rowCount(), 1);
        QCOMPARE(id(0), QStringLiteral("7E0"));
        onlyNew->setChecked(false);
        QCOMPARE(view->model()->rowCount(), 121);
        QCOMPARE(id(120), QStringLiteral("7E0"));
        // Issue #23 7803210799: the button beside the boxes opens a second window with only the frames
        // this program sends; a second click shows the same window.
        auto *sentButton = window->findChild<QPushButton *>(QStringLiteral("btnSentFramesWindow"));
        QVERIFY(sentButton && sentButton->parentWidget() == showSent->parentWidget());
        sentButton->click();
        auto *sentWindow = window->findChild<QWidget *>(QStringLiteral("sentFramesWindow"));
        QVERIFY(sentWindow && sentWindow->isWindow() && sentWindow->isVisible());
        auto *sentView = sentWindow->findChild<QTableView *>(QStringLiteral("sentFramesView"));
        auto *sentLive = sentView ? qobject_cast<CommFrameLiveView *>(sentView->model()) : nullptr;
        QVERIFY(sentLive && sentLive->isLive());
        emit CANConManager::getInstance()->framesSent({sent});
        sentLive->refreshLive();
        QCOMPARE(sentView->model()->rowCount(), 1);
        QVERIFY(sentView->model()->index(0, int(Column::FrameId)).data().toString().endsWith(QStringLiteral("7E0")));
        sentButton->click();
        QCOMPARE(window->findChildren<QWidget *>(QStringLiteral("sentFramesWindow")).size(), 1);
        sentWindow->close();
        QTRY_VERIFY(!window->findChild<QWidget *>(QStringLiteral("sentFramesWindow")));
        window->refreshFrameTable();
        QCOMPARE(view->model()->rowCount(), 121);

        QSignalSpy centre(window, &MainWindow::sendCenterTimeID);
        window->gridDoubleClicked(view->model()->index(0, 0));
        QCOMPARE(centre.size(), 1);
        QCOMPARE(centre.at(0).at(0).value<uint32_t>(), uint32_t(0x100));
        QCOMPARE(centre.at(0).at(1).toDouble(), 0.121); // its newest frame
        const CommFrame &f = window->model->getListReference()->at(80);
        window->gotCenterTimeID(f.frameId(), (double(f.timeStamp().microSeconds()) + 0.5) / 1000000.0);
        QCOMPARE(view->selectionModel()->selectedIndexes().value(0).row(), 80);
        // Issue #21 audit: a marker takes the time of the clicked row, and a marker's time selects its row.
        view->setCurrentIndex(view->model()->index(10, 0));
        qint64 timeUs = 0;
        QVERIFY(window->markerTime(timeUs));
        QCOMPARE(timeUs, qint64(131000));
        view->setCurrentIndex(view->model()->index(120, 0)); // a frame sent has no time of the list: the newest frame's
        QVERIFY(window->markerTime(timeUs));
        QCOMPARE(timeUs, qint64(240000));
        view->clearSelection();
        window->goToLogTime(91000);
        QCOMPARE(view->selectionModel()->selectedIndexes().value(0).row(), 90);

        window->model->clearFrames(); // as loading a file
        window->model->insertFrames(frames);
        window->refreshFrameTable();
        QCOMPARE(view->model()->rowCount(), 240);
        window->model->setFilterState(0x100, false); // the row's own frame with a filter on, too
        window->gridDoubleClicked(view->model()->index(0, 0));
        QCOMPARE(centre.last().at(0).value<uint32_t>(), uint32_t(0x101));
        window->model->setFilterState(0x100, true);
    }

    // Issue #15 item 7: BlueV8 Settings' display values apply to the main window on Save, and only
    // to the display: the GUI tick (the other windows, filters, logging, health) stays at 250 ms and
    // announces new frames before the table is refreshed. Maximum Frames is the model's at the next
    // start; a SavvyCAN Preferences window made already shows the saved value and does not write
    // its older one back when closed.
    void displaySettingsApplyOnSave()
    {
        const QVariant maximumBefore = QSettings().value("Main/MaximumFrames");
        auto restore = qScopeGuard([&] {
            QSettings q;
            q.remove("Display");
            q.setValue("Main/MaximumFrames", maximumBefore);
            if (window->settingsDialog)
                if (auto *spin = window->settingsDialog->findChild<QSpinBox *>(QStringLiteral("spinMaximumFrames"))) {
                    const QSignalBlocker quiet(spin);
                    spin->setValue(maximumBefore.toInt());
                }
            window->applyDisplaySettings();
            window->model->clearFrames();
            window->refreshFrameTable();
        });
        auto *view = window->ui->canFramesView;
        QCOMPARE(window->updateTimer.interval(), 250); // the defaults: as before
        QCOMPARE(window->frameRefreshTimer.interval(), 250);
        QVERIFY(window->frameRefreshTimer.isActive());
        QCOMPARE(window->leftStats->refreshMs(), LeftStatsPanel::RefreshMs);
        QCOMPARE(qint64(DisplaySettings().statisticsRefreshMs), LeftStatsPanel::RefreshMs);

        window->showSettingsDialog(); // SavvyCAN's Preferences, made before the Save below
        QVERIFY(window->settingsDialog);
        auto *spin = window->settingsDialog->findChild<QSpinBox *>(QStringLiteral("spinMaximumFrames"));
        QVERIFY(spin);
        const int maximum = spin->value() == 300000 ? 400000 : 300000;
        BlueV8SettingsDialog dialog(BlueV8SettingsDialog::Page::Capture);
        auto edit = [&dialog](const char *name) { return dialog.findChild<QLineEdit *>(QLatin1String(name)); };
        edit("maximumFrames")->setText(QString::number(maximum));
        edit("statisticsRefreshMs")->setText("2000");
        edit("frameRefreshMs")->setText("1000");
        QVERIFY2(dialog.saveAll(), qPrintable(dialog.statusText()));
        QCOMPARE(window->leftStats->refreshMs(), qint64(2000));
        QCOMPARE(window->frameRefreshTimer.interval(), 1000);
        QVERIFY(window->frameRefreshTimer.isActive());
        QCOMPARE(window->updateTimer.interval(), 250); // not the GUI tick
        QCOMPARE(spin->value(), maximum);
        window->settingsDialog->close(); // writes every Preferences value
        QCOMPARE(QSettings().value("Main/MaximumFrames").toInt(), maximum);
        QCOMPARE(DisplaySettings::load().maximumFrames, maximum);

        window->model->clearFrames();
        window->refreshFrameTable();
        QSignalSpy updated(window, &MainWindow::framesUpdated);
        QVector<CommFrame> frames;
        for (int i = 0; i < 30; ++i) {
            CommFrame f;
            f.setFrameId(0x200 + i);
            f.setBus(0);
            f.setPayload(QByteArray::fromHex("0102"));
            f.setTimeStamp(CommFrame::TimeStamp(0, 1000 * (i + 1)));
            frames.append(f);
        }
        // New IDs refresh the filter list on the GUI tick, and with it the table (as before); so the
        // IDs are seen first.
        window->model->addFrames(nullptr, frames);
        window->tickGUIUpdate();
        window->refreshFrameTable();
        QCOMPARE(view->model()->rowCount(), 30);
        QCOMPARE(updated.size(), 1);
        QCOMPARE(updated.at(0).at(0).toInt(), 30);
        for (CommFrame &f : frames) f.setPayload(QByteArray::fromHex("AA02"));
        const auto shownData = [&] { return view->model()->index(0, int(Column::Data)).data().toString(); };
        const QString before = shownData();
        QSignalSpy drawn(view->model(), &QAbstractItemModel::dataChanged);
        window->model->addFrames(nullptr, frames);
        window->tickGUIUpdate(); // the other windows hear of the 30 new frames now
        QCOMPARE(updated.size(), 2);
        QCOMPARE(updated.at(1).at(0).toInt(), 30);
        QCOMPARE(drawn.size(), 0); // the table: on its own refresh
        QCOMPARE(window->ui->lbNumFrames->text(), QStringLiteral("30"));
        window->refreshFrameTable();
        QCOMPARE(view->model()->rowCount(), 30);
        QCOMPARE(drawn.size(), 1);
        QVERIFY(shownData() != before);
        QCOMPARE(window->ui->lbNumFrames->text(), QStringLiteral("60"));
        QCOMPARE(window->model->getListReference()->size(), 60);
        window->tickGUIUpdate(); // nothing new
        QCOMPARE(updated.size(), 2);
    }

    // Issue #4 7538044052: Send Logic on the left side: Dropped is red only above 0; Input Filter
    // Details is collapsed by default and shows the rules read-only.
    void leftStatsDroppedAndFilterDetails()
    {
        LeftStatsPanel panel;
        panel.show();
        auto *received = panel.findChild<QLabel *>(QStringLiteral("logicJsReceived"));
        auto *filtered = panel.findChild<QLabel *>(QStringLiteral("logicFiltered"));
        auto *dropped = panel.findChild<QLabel *>(QStringLiteral("logicDropped"));
        auto *toggle = panel.findChild<QToolButton *>(QStringLiteral("inputFilterDetailsToggle"));
        auto *details = panel.findChild<QPlainTextEdit *>(QStringLiteral("inputFilterDetails"));
        QVERIFY(received && filtered && dropped && toggle && details);
        QCOMPARE(toggle->text(), QStringLiteral("Input Filter Details"));
        QVERIFY(!toggle->isChecked());
        QVERIFY(details->isHidden()); // collapsed by default
        QCOMPARE(details->toPlainText(), QStringLiteral("No run yet."));
        QCOMPARE(dropped->text(), QStringLiteral("0"));
        QVERIFY(dropped->styleSheet().isEmpty());

        AfmSimPanel::LogicStats stats;
        qint64 now = 0; // issue #15: each update a UI Statistics Refresh later, so each is shown
        const auto update = [&] { panel.updateLogic(stats, now += panel.refreshMs()); };
        stats.hasRun = stats.running = true;
        stats.jsReceived = 59;
        stats.filtered = 41;
        stats.inputFilter = QStringLiteral("INCLUDE [id 0x123 & type 11 & dlc 3]");
        update();
        QCOMPARE(received->text(), QStringLiteral("59"));
        QCOMPARE(filtered->text(), QStringLiteral("41"));
        QCOMPARE(dropped->text(), QStringLiteral("0"));
        QVERIFY(dropped->styleSheet().isEmpty()); // 0 is not red
        QVERIFY(details->isHidden()); // new numbers do not open it
        QCOMPARE(details->toPlainText(), QStringLiteral("Current run:\nINCLUDE [id 0x123 & type 11 & dlc 3]"));
        stats.dropped = 1;
        update();
        QCOMPARE(dropped->text(), QStringLiteral("1"));
        dropped->ensurePolished();
        QCOMPARE(dropped->palette().color(dropped->foregroundRole()), QColor(QStringLiteral("#c62828")));
        stats.dropped = 0; // a new run starts at 0 again
        update();
        QVERIFY(dropped->styleSheet().isEmpty());

        toggle->click();
        QVERIFY(details->isVisible());
        QVERIFY(details->isReadOnly());
        details->setFocus();
        QTest::keyClicks(details, QStringLiteral("edit"));
        QTest::keyClick(details, Qt::Key_Backspace);
        QTest::keyClick(details, Qt::Key_V, Qt::ControlModifier);
        QCOMPARE(details->toPlainText(), QStringLiteral("Current run:\nINCLUDE [id 0x123 & type 11 & dlc 3]"));
        stats.running = false;
        update();
        QCOMPARE(details->toPlainText(), QStringLiteral("Last run:\nINCLUDE [id 0x123 & type 11 & dlc 3]"));
        stats.inputFilter.clear(); // a run that did not load the logic
        update();
        QCOMPARE(details->toPlainText(), QStringLiteral("The last run did not load the logic."));
        toggle->click();
        QVERIFY(details->isHidden());
    }

    // Issue #4 7538044052: AfmSimPanel::logicStats() reads the run's own counters: none before a
    // run, live during it, the last run's after Stop (a replay with an onFrameFilter).
    void leftStatsLogicStatsFromRun()
    {
        QVector<CommFrame> input = frames(100); // 0x123, 3 bytes
        for (int n = 0; n < input.size(); n += 4) input[n].setFrameId(0x456); // 25 frames
        for (int n = 81; n < input.size(); ++n) input[n].setFrameId(0x456);  // 15 more
        input[50].setPayload(QByteArray(8, '\x50')); // 0x123 but 8 bytes: filtered by dlc
        auto panel = panelWith(QStringLiteral("var onFrameFilter = {mode: 'INCLUDE', rules: [{id: '0x123', type: 11, dlc: 3}]};\n"
                                              "function onFrame(f) {}\n"), input);
        LeftStatsPanel left;
        auto *details = left.findChild<QPlainTextEdit *>(QStringLiteral("inputFilterDetails"));
        QVERIFY(details);
        AfmSimPanel::LogicStats stats = panel->logicStats();
        QVERIFY(!stats.hasRun && !stats.running);
        QCOMPARE(stats.jsReceived + stats.filtered + stats.dropped, quint64(0));
        QVERIFY(stats.inputFilter.isEmpty());

        panel->startButton->click();
        QTRY_COMPARE(panel->logicStats().jsReceived + panel->logicStats().filtered, quint64(100));
        stats = panel->logicStats();
        QVERIFY(stats.hasRun && stats.running);
        QCOMPARE(stats.jsReceived, quint64(59));
        QCOMPARE(stats.filtered, quint64(41));
        QCOMPARE(stats.dropped, quint64(0));
        QCOMPARE(stats.inputFilter, QStringLiteral("INCLUDE [id 0x123 & type 11 & dlc 3]"));
        left.updateLogic(stats);
        QCOMPARE(left.findChild<QLabel *>(QStringLiteral("logicJsReceived"))->text(), QStringLiteral("59"));
        QCOMPARE(left.findChild<QLabel *>(QStringLiteral("logicFiltered"))->text(), QStringLiteral("41"));
        QCOMPARE(details->toPlainText(), QStringLiteral("Current run:\nINCLUDE [id 0x123 & type 11 & dlc 3]"));

        panel->stopButton->click();
        QTRY_VERIFY(!panel->isBusy());
        stats = panel->logicStats();
        QVERIFY(stats.hasRun && !stats.running);
        QCOMPARE(stats.jsReceived, quint64(59));
        QCOMPARE(stats.filtered, quint64(41));
        QCOMPARE(stats.dropped, quint64(0));
        // The same numbers as the run's stop record.
        const QJsonObject stop = lastStop(*panel);
        QCOMPARE(quint64(stop["input"]["processed"].toInteger()), stats.jsReceived);
        QCOMPARE(quint64(stop["input"]["filtered"].toInteger()), stats.filtered);
        QCOMPARE(quint64(stop["input"]["dropped"].toInteger()), stats.dropped);
        QCOMPARE(stop["input"]["onFrameFilter"].toString(), stats.inputFilter);
        left.updateLogic(stats);
        QCOMPARE(details->toPlainText(), QStringLiteral("Last run:\nINCLUDE [id 0x123 & type 11 & dlc 3]"));
    }

    // 【Claude Code（Opus 5.5）】Issue #4 7516969432 item 2: passive live input (a run with Trace
    // Capture, 7537201658) with an onFrameFilter: every live frame is received and counted
    // (liveFrames); only the matching ones reach onFrame; outputs follow only those; nothing is sent.
    void onFrameFilterShadowLiveInput()
    {
        auto *manager = CANConManager::getInstance();
        FakeConnection pcan(QStringLiteral("capture"), CANCon::NONE);
        const auto removePcan = addPcan(pcan);
        FakeConnection vehicle(QStringLiteral("gvret"), CANCon::GVRET_SERIAL);
        manager->add(&vehicle);
        auto cleanup = qScopeGuard([&] { manager->remove(&vehicle); });
        auto panel = panelWith(QStringLiteral("var onFrameFilter = {mode: 'EXCLUDE', rules: [{id: ['0x123', '0x7Ex']}]};\n") + EchoScript,
                               {});
        QVERIFY(startLive(*panel, pcan));
        QVERIFY(panel->modeLabel->text().startsWith("WITH TRACE CAPTURE"));
        QVERIFY(panel->isBusy());
        QVector<CommFrame> live = frames(10); // 0x123: filtered
        for (int n = 0; n < 4; ++n) {
            CommFrame f = frame(n);
            f.setFrameId(0x7E0 + quint32(n) * 8); // 0x7E0, 0x7E8 filtered; 0x7F0, 0x7F8 pass
            live << f;
        }
        CommFrame extended = frame(9);
        extended.setFrameId(0x18DAF1E8);
        extended.setExtendedFrameFormat(true);
        live << extended; // passes
        emit manager->framesReceived(&vehicle, live);
        QTRY_COMPARE(processed(*panel) + panel->mShared->filtered.load(), quint64(15));
        panel->stopButton->click();
        QTRY_VERIFY(!panel->isBusy());
        QCOMPARE(vehicle.sends.load() + pcan.sends.load(), 0);
        const QJsonObject stop = lastStop(*panel);
        QCOMPARE(stop["mode"].toString(), QStringLiteral("shadow"));
        QCOMPARE(stop["input"]["liveFrames"].toInt(), 15);
        QCOMPARE(stop["input"]["processed"].toInt(), 3);
        QCOMPARE(stop["input"]["filtered"].toInt(), 12);
        QCOMPARE(stop["input"]["dropped"].toInt(), 0);
        QCOMPARE(stop["input"]["onFrameFilter"].toString(), QStringLiteral("EXCLUDE [id 0x123, 0x7e0/0x1ffffff0]"));
        QCOMPARE(stop["output"]["produced"].toInt(), 3);
        QCOMPARE(stop["output"]["sent"].toInt(), 0);
        QVERIFY(stop["input"]["verdict"].toString().startsWith("UNKNOWN"));
    }

    // 【Claude Code（Opus 5.5）】Issue #4 audit P0-4: the output queue (what a run on a send session
    // sends) is bounded: it keeps what fits and counts the rest; nothing is lost silently
    // (produced = sent + sendFailed + notSent + queueDropped). Issue #4 7537201658: the Virtual bus
    // mode this was tested through is gone; the queue is the one the send session's run uses.
    void outputQueueIsBoundedAndCounted()
    {
        AfmSimShared shared(1000, 16);
        for (int i = 0; i < 20; ++i) {
            AfmSimOutput output;
            output.id = quint32(0x100 + i);
            output.data = QByteArray(1, char(i));
            QCOMPARE(shared.pushOutput(output), i < 16);
        }
        const QVector<AfmSimOutput> taken = shared.takeOutputs();
        QCOMPARE(taken.size(), 16);
        for (int i = 0; i < 16; ++i) { // exactly what the logic asked for, once each, in order
            QCOMPARE(taken[i].id, quint32(0x100 + i));
            QCOMPARE(taken[i].data, QByteArray(1, char(i)));
        }
        QCOMPARE(shared.snapshot().outputDropped, quint64(4));
        QVERIFY(shared.pushOutput(AfmSimOutput{0x200, false, QByteArray(1, '\x01')})); // room again after the take
        QCOMPARE(shared.takeOutputs().size(), 1);
        QCOMPARE(shared.snapshot().outputDropped, quint64(4));
    }

    // 【Claude Code（Opus 5.5）】Issue #4 audit P0-5: live input runs on the monotonic run
    // clock (the published example logic, from afm/examples). onTick runs with no frame
    // arriving, so silence is seen when it happens and the stale value is not acted on;
    // frames that wait in a backlog keep their arrival times, so a busy simulation thread is
    // not mistaken for silence; after Stop nothing ticks.
    void liveClockSeesSilence()
    {
        QFile file(QDir(examplesFolder()).filePath(QStringLiteral("threshold-example.js")));
        QVERIFY(file.open(QIODevice::ReadOnly));
        const QString script = QString::fromUtf8(file.readAll()).replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
        // Issue #4 7537201658: on a capture (the Virtual bus mode this used is gone): a run with Trace
        // Capture sends nothing, so the logic's outputs are counted (produced) instead.
        FakeConnection pcan(QStringLiteral("capture"), CANCon::NONE);
        const auto removePcan = addPcan(pcan);
        auto panel = panelWith(script, {});
        auto produced = [&] { return panel->mShared->outputs.load(); };
        auto feed = [&](qint64 ms) { // value 3500 (above the threshold) every 20 ms
            QElapsedTimer t;
            t.start();
            while (t.elapsed() < ms) {
                CommFrame f;
                f.setFrameId(0x100);
                f.setReceived(true);
                f.setPayload(QByteArray("\x0D\xAC", 2));
                pcan.offer({f});
                QTest::qWait(20);
            }
        };
        QVERIFY(startLive(*panel, pcan));
        QVERIFY(panel->isBusy());
        feed(300);
        QTRY_COMPARE(produced(), quint64(1)); // ACTIVE after the 100 ms hold ([1, 0x0D, 0xAC])
        QElapsedTimer silence;
        silence.start();
        QTRY_COMPARE_WITH_TIMEOUT(produced(), quint64(2), 3000); // no frame at all: the clock finds it
        QVERIFY2(silence.elapsed() >= 400, qPrintable(QString::number(silence.elapsed()))); // IDLE: input stale
        QTest::qWait(300);
        QCOMPARE(produced(), quint64(2)); // still silent: nothing decided on the old value
        feed(200);
        QTRY_COMPARE(produced(), quint64(3)); // input resumed: the hold restarted, ACTIVE again
        // Backlog: the simulation thread is busy 700 ms (over the 500 ms timeout) while frames
        // keep arriving every 20 ms. They are worked off in arrival order: no false silence.
        QMetaObject::invokeMethod(panel->mWorker, [] { QThread::msleep(700); }, Qt::QueuedConnection);
        feed(700);
        QTest::qWait(150);
        QCOMPARE(produced(), quint64(3));
        panel->stopButton->click();
        QTRY_VERIFY(!panel->isBusy());
        const quint64 ticks = panel->mShared->ticks.load();
        QTest::qWait(100);
        QCOMPARE(panel->mShared->ticks.load(), ticks); // nothing ticks after Stop
        const QJsonObject stop = lastStop(*panel);
        QCOMPARE(stop["insufficient"].toArray(), QJsonArray({"input 0x100 missing for more than 500 ms"}));
        QCOMPARE(stop["output"]["produced"].toInt(), 3);
        QCOMPARE(stop["output"]["sent"].toInt(), 0);
        QCOMPARE(pcan.sends.load(), 0);
        QVERIFY2(stop["input"]["maxLatencyMs"].toDouble() >= 500, qPrintable(QString::number(stop["input"]["maxLatencyMs"].toDouble())));
        QCOMPARE(stop["tickGaps"].toInt(), 0);
        QVERIFY(stop["ticks"].toInt() >= 1000); // about 1.8 s of 1 ms ticks (the due ones catch up)
        QCOMPARE(stop["notes"].toArray(), QJsonArray({"final state ACTIVE, last value 3500"}));
    }

    // 【Claude Code（Opus 5.5）】Issue #4 quality pass: a live backlog larger than one batch is
    // worked off on its own timeline. Before the fix the run clock ticked to the present after
    // every batch, ahead of the frames still waiting, so the logic got frames older than a tick
    // it had already run (for timeout logic, a silence that did not happen).
    void backlogKeepsTheLogicClock()
    {
        auto *manager = CANConManager::getInstance();
        FakeConnection pcan(QStringLiteral("capture"), CANCon::NONE);
        const auto removePcan = addPcan(pcan);
        FakeConnection bench(QStringLiteral("gvret"), CANCon::GVRET_SERIAL); // another connection's frames
        manager->add(&bench);
        auto cleanup = qScopeGuard([&] { manager->remove(&bench); });
        const QString script = QStringLiteral(
            "var lastTick = -1, n = 0, back = 0;\n"
            "function onTick(ms) { lastTick = ms; }\n"
            "function onFrame(f) { n++; if (f.t / 1000 < lastTick) back++; }\n"
            "function onStop() { sim.note('frames ' + n + ', older than a tick ' + back); }\n");
        auto panel = panelWith(script, {});
        QVERIFY(startLive(*panel, pcan));
        QVERIFY(panel->isBusy());
        QTest::qWait(50); // the run clock is ticking
        // The simulation thread is busy 600 ms while 40 frames arrive every 20 ms: over 1000
        // frames, more than one batch (ChunkFrames), are waiting when it is free again.
        QMetaObject::invokeMethod(panel->mWorker, [] { QThread::msleep(600); }, Qt::QueuedConnection);
        quint64 sent = 0;
        QElapsedTimer feeding;
        feeding.start();
        while (feeding.elapsed() < 600) {
            QVector<CommFrame> batch;
            for (int i = 0; i < 40; ++i) {
                CommFrame f;
                f.setFrameId(0x100);
                f.setReceived(true);
                f.setPayload(QByteArray(1, char(i)));
                batch.append(f);
            }
            emit manager->framesReceived(&bench, batch);
            sent += 40;
            QTest::qWait(20);
        }
        QTRY_COMPARE_WITH_TIMEOUT(processed(*panel), sent, 10000);
        panel->stopButton->click();
        QTRY_VERIFY(!panel->isBusy());
        const QJsonObject stop = lastStop(*panel);
        QVERIFY2(stop["input"]["maxBacklog"].toInteger() > AfmSimWorker::ChunkFrames,
                 qPrintable(QString::number(stop["input"]["maxBacklog"].toInteger())));
        QCOMPARE(stop["input"]["liveFrames"].toInteger(), qint64(sent));
        QCOMPARE(stop["notes"].toArray(), QJsonArray({QStringLiteral("frames %1, older than a tick 0").arg(sent)}));
        // The delay is measured instead: every delivered frame is in a latency bucket, and the
        // ones that waited out the busy thread are over 100 ms (buckets from index 7 on).
        const QJsonArray counts = stop["input"]["latencyMs"]["counts"].toArray();
        QCOMPARE(counts.size(), int(AfmSimShared::LatencyBoundsMs.size()) + 1);
        qint64 total = 0, over100 = 0;
        for (int i = 0; i < counts.size(); ++i) {
            total += counts[i].toInteger();
            if (i >= 7) over100 += counts[i].toInteger();
        }
        QCOMPARE(total, qint64(sent));
        QVERIFY(over100 > 0);
    }

    // 【Claude Code（Opus 5.5）】Issue #4 quality pass: the start record cannot be written. The run
    // does not start, and with Trace Capture (7537201658: the only live input besides a send
    // session) no sink is handed out, so the capture does not start either. The next Start runs
    // normally and nothing is recorded of the run that did not start.
    void startRecordFailureReleasesTheSession()
    {
        FakeConnection pcan(QStringLiteral("capture"), CANCon::NONE);
        const auto removePcan = addPcan(pcan);
        auto panel = panelWith(EchoScript, {});
        const QString path = panel->recordPath();
        QVERIFY(QFile::remove(path));
        QVERIFY(QDir().mkpath(path)); // a folder in its place: the record cannot be opened
        QString refused;
        QVERIFY(!panel->startWithCapture(&refused));
        QVERIFY2(refused.contains("did not start"), qPrintable(refused));
        QVERIFY2(panel->statusLabel->text().contains("record cannot be written"), qPrintable(panel->statusLabel->text()));
        QVERIFY(!panel->isBusy() && !panel->runsWithCapture());
        QCOMPARE(pcan.jsCaptureStarts, 0);
        QVERIFY(QDir().rmdir(path));
        QVERIFY(startLive(*panel, pcan)); // the next run starts normally
        QVERIFY(panel->isBusy());
        pcan.offer(frames(3));
        QTRY_COMPARE(processed(*panel), quint64(3));
        panel->stopButton->click();
        QTRY_VERIFY(!panel->isBusy());
        QStringList events;
        for (const QJsonObject &record : records(*panel)) events << record["event"].toString();
        QCOMPARE(events, QStringList({"start", "stop"})); // no record of a run that did not start
        QCOMPARE(lastStop(*panel)["input"]["liveFrames"].toInteger(), qint64(3));
    }

    // 【Claude Code（Opus 5.5）】Issue #4 audit P1-6: a simulation thread that does not end in
    // time is kept and watched, never dropped as Idle; the run ends once it has ended.
    void stuckThreadIsNotIdle()
    {
        auto panel = panelWith(EchoScript, frames(3), [](AfmSimPanel::Config &c) { c.run.threadEndMs = 50; });
        panel->startButton->click();
        QTRY_COMPARE(processed(*panel), quint64(3));
        auto hold = std::make_shared<QSemaphore>(); // shared: the simulation thread may outlive a failed check
        auto unblock = qScopeGuard([hold] { hold->release(); });
        // Qt has emitted QThread::finished, but its finish path still owns the thread.
        // The GUI must stay responsive until the direct callback returns.
        connect(panel->mThread, &QThread::finished, panel->mThread,
                [hold] { (void)hold->tryAcquire(1, 6000); }, Qt::DirectConnection);
        panel->stopButton->click();
        QTRY_VERIFY2(panel->statusLabel->text().contains("has not ended yet"), qPrintable(panel->statusLabel->text()));
        QVERIFY(panel->isBusy());
        QVERIFY(panel->mThread);
        QVERIFY(!panel->startButton->isEnabled());
        QCOMPARE(lastStop(*panel)["reason"].toString(), QStringLiteral("stopped by the user"));
        QTest::qWait(200);
        QVERIFY(panel->isBusy());
        hold->release();
        QTRY_VERIFY(!panel->isBusy());
        QVERIFY(!panel->mThread);
        QVERIFY(panel->statusLabel->text().startsWith("Stopped (stopped by the user)"));
        panel->startButton->click(); // the next run starts normally
        QVERIFY(panel->isBusy());
        QTRY_COMPARE(processed(*panel), quint64(3));
        panel->stopButton->click();
        QTRY_VERIFY(!panel->isBusy());
    }

    // Issue #4 robustness audit: a simulation thread that is blocked where no interrupt reaches
    // it never reports the logic's end. The run is still closed: recorded, shown, never Idle
    // while the thread lives, and the thread's late report changes nothing.
    void blockedThreadStillEndsTheRun()
    {
        // given up on after 2 x 150 ms + 50 ms
        auto panel = panelWith(EchoScript, frames(5), [](AfmSimPanel::Config &c) { c.run.threadEndMs = 50; });
        panel->startButton->click();
        QTRY_COMPARE(processed(*panel), quint64(5));
        auto hold = std::make_shared<QSemaphore>(); // shared: the simulation thread may outlive a failed check
        auto entered = std::make_shared<QSemaphore>();
        auto unblock = qScopeGuard([hold] { hold->release(); });
        // Queued ahead of finish(): the thread is blocked before the logic can be ended.
        QVERIFY(QMetaObject::invokeMethod(panel->mWorker, [hold, entered] { entered->release(); hold->acquire(); },
                                          Qt::QueuedConnection));
        QVERIFY(entered->tryAcquire(1, 5000));
        const qsizetype before = records(*panel).size();
        panel->stopButton->click();
        QVERIFY2(panel->statusLabel->text().startsWith("Stopping"), qPrintable(panel->statusLabel->text()));
        QCOMPARE(records(*panel).size(), before); // nothing recorded yet: the logic has not answered
        QTRY_VERIFY2(panel->statusLabel->text().contains("has not ended yet"), qPrintable(panel->statusLabel->text()));
        QCOMPARE(records(*panel).size(), before + 1);
        const QJsonObject stop = lastStop(*panel);
        QCOMPARE(stop["reason"].toString(), QStringLiteral("stopped by the user"));
        QCOMPARE(stop["fault"].toString(), QStringLiteral("the logic did not end after Stop"));
        QCOMPARE(stop["input"]["processed"].toInt(), 5);
        QCOMPARE(stop["input"]["unprocessed"].toInt(), 0);
        QVERIFY(panel->statusLabel->text().contains("FAULT: the logic did not end after Stop"));
        QVERIFY(panel->isBusy());
        QVERIFY(panel->mThread);
        QVERIFY(!panel->startButton->isEnabled());
        hold->release();
        QTRY_VERIFY(!panel->isBusy());
        QVERIFY(!panel->mThread);
        QCOMPARE(records(*panel).size(), before + 1); // nothing more is written for that run
        panel->mConfig.run.threadEndMs = 5000; // the usual allowance for the run that follows
        panel->startButton->click(); // the next run starts normally
        QVERIFY(panel->isBusy());
        QTRY_COMPARE(processed(*panel), quint64(5));
        panel->stopButton->click();
        QTRY_VERIFY(!panel->isBusy());
        QVERIFY(lastStop(*panel)["fault"].toString().isEmpty());
        QCOMPARE(lastStop(*panel)["input"]["processed"].toInt(), 5);
    }

    // The watchdog's interrupt ends JavaScript; it does not reach inside one long built-in
    // operation. A call that does not return is not left "Running": the run stops by itself as
    // a fault, with what was not delivered counted as not processed.
    void hungCallStopsTheRun()
    {
        // given up on after 2 x 150 ms + 50 ms
        auto panel = panelWith(EchoScript, frames(5), [](AfmSimPanel::Config &c) { c.run.threadEndMs = 50; });
        panel->startButton->click();
        QTRY_COMPARE(processed(*panel), quint64(5));
        auto hold = std::make_shared<QSemaphore>(); // shared: the simulation thread may outlive a failed check
        auto unblock = qScopeGuard([hold] { hold->release(); });
        AfmSimWorker *worker = panel->mWorker;
        // The production call path with a body that does not return until it is released.
        QVERIFY(QMetaObject::invokeMethod(worker, [worker, hold] {
            worker->guarded(QStringLiteral("onFrame"), [hold] { hold->acquire(); return QJSValue(); });
        }, Qt::QueuedConnection));
        QTRY_VERIFY2(panel->statusLabel->text().contains("has not ended yet"), qPrintable(panel->statusLabel->text()));
        const QJsonObject stop = lastStop(*panel);
        QCOMPARE(stop["reason"].toString(), QStringLiteral("logic fault"));
        QCOMPARE(stop["fault"].toString(), QStringLiteral("a logic call did not return after it was interrupted"));
        QCOMPARE(stop["input"]["processed"].toInt(), 5);
        QVERIFY(panel->statusLabel->text().startsWith("Stopped (logic fault)"));
        QVERIFY(panel->isBusy());
        QVERIFY(!panel->startButton->isEnabled());
        const qsizetype written = records(*panel).size();
        hold->release();
        // The call returns as a fault that is reported late. The worst order for it: the thread
        // has ended, the panel sees that first and the next run starts before the report arrives.
        QVERIFY(panel->mThread->wait(5000));
        panel->watch();
        QVERIFY(!panel->isBusy());
        QVERIFY(!panel->mThread);
        QCOMPARE(records(*panel).size(), written);
        panel->mConfig.run.threadEndMs = 5000; // the usual allowance for the run that follows
        panel->startButton->click();
        QVERIFY(panel->isBusy());
        QCoreApplication::sendPostedEvents(panel.get(), QEvent::MetaCall); // the late report: not this run's
        QTRY_COMPARE(processed(*panel), quint64(5));
        panel->stopButton->click();
        QTRY_VERIFY(!panel->isBusy());
        QCOMPARE(lastStop(*panel)["reason"].toString(), QStringLiteral("stopped by the user"));
        QVERIFY(lastStop(*panel)["fault"].toString().isEmpty());
        QCOMPARE(lastStop(*panel)["input"]["processed"].toInt(), 5);
    }

    // Issue #4 7523944624: an update during a run is verified and kept; the run goes on with
    // the logic it started with, the next Start uses the new one.
    void updateDuringRunAppliesNextStart()
    {
        auto panel = panelWith(EchoScript, frames(1));
        panel->startButton->click();
        QVERIFY(panel->isBusy());
        QVERIFY(panel->updateButton->isEnabled());
        nextPackage = package("2.0.0", EchoScript + "// newer");
        nextError.clear();
        panel->updateLogic();
        // The run's own status line comes back at once; the update's result stays under it.
        QVERIFY2(panel->statusLabel->text().contains("RUNNING") && panel->statusLabel->text().contains("next Start"),
                 qPrintable(panel->statusLabel->text()));
        panel->refresh();
        QVERIFY2(panel->statusLabel->text().contains("next Start"), qPrintable(panel->statusLabel->text()));
        panel->stopButton->click();
        QTRY_VERIFY(!panel->isBusy());
        QCOMPARE(lastStop(*panel)["logicVersion"].toString(), QStringLiteral("1.0.0"));
        QVERIFY(panel->versionLabel->text().contains("v2.0.0"));
    }

    // Issue #4 7524658816: Start Capture without a verified logic in this process asks whether
    // to capture only (downloading, failed or never downloaded); No starts nothing, Yes is a
    // capture without the logic. Unticking "with Trace Capture" beforehand is the answer already.
    void captureAsksWithoutVerifiedLogic()
    {
        AfmSimPanel::Config c = config();
        c.store = std::make_shared<AfmLogicStore>(c.keys);
        AfmSimPanel panel(c);
        QStringList asked;
        bool answer = false;
        const auto previous = AfmSimPanel::answerForTest;
        AfmSimPanel::answerForTest = [&](const QString &question) { asked << question; return answer; };
        const auto restore = qScopeGuard([&] { AfmSimPanel::answerForTest = previous; holdFetch = false; heldFetches.clear(); });
        QString refused;
        bool cancelled = false;
        QVERIFY(!panel.startWithCapture(&refused, &cancelled));
        QVERIFY(cancelled);
        QVERIFY(refused.isEmpty());
        QCOMPARE(asked.size(), 1);
        QVERIFY2(asked.last().contains("No verified AFM logic") && asked.last().contains("no logic downloaded"), qPrintable(asked.last()));

        holdFetch = true;
        panel.updateLogic(); // the download is still running
        QCOMPARE(heldFetches.size(), 1);
        QVERIFY(!panel.startWithCapture(&refused, &cancelled));
        QVERIFY(cancelled);
        QVERIFY2(asked.last().contains("still running"), qPrintable(asked.last()));
        answer = true;
        QVERIFY(!panel.startWithCapture(&refused, &cancelled)); // capture only
        QVERIFY(!cancelled);
        QVERIFY(refused.isEmpty());
        QVERIFY(!panel.isBusy());

        heldFetches.takeFirst()(QByteArray(), QStringLiteral("network down"));
        QVERIFY2(panel.statusLabel->text().contains("Update failed"), qPrintable(panel.statusLabel->text()));
        answer = false;
        QVERIFY(!panel.startWithCapture(&refused, &cancelled));
        QVERIFY(cancelled);
        QVERIFY2(asked.last().contains("the last download failed"), qPrintable(asked.last()));

        panel.withCaptureBox->setChecked(false);
        const int before = asked.size();
        QVERIFY(!panel.startWithCapture(&refused, &cancelled));
        QVERIFY(!cancelled);
        QCOMPARE(asked.size(), before);
    }

    // Issue #4 7524658816: Update during a download starts a new one; the older answer, when
    // it comes late, is dropped and never replaces the newer result. A retry after that works.
    void updateAgainDropsStaleAnswer()
    {
        auto panel = panelWith(EchoScript, frames(1)); // v1.0.0
        holdFetch = true;
        const auto release = qScopeGuard([this] { holdFetch = false; heldFetches.clear(); });
        panel->updateButton->click();
        QVERIFY(panel->updateButton->isEnabled()); // can download again while one is running
        panel->updateButton->click();
        QVERIFY2(panel->statusLabel->text().contains("again"), qPrintable(panel->statusLabel->text()));
        QCOMPARE(heldFetches.size(), 2);
        heldFetches[1](package("2.0.0", EchoScript + "// newer"), QString());
        QVERIFY(panel->versionLabel->text().contains("v2.0.0"));
        heldFetches[0](package("3.0.0", EchoScript + "// stale"), QString()); // the first request, late
        QVERIFY(panel->versionLabel->text().contains("v2.0.0"));
        heldFetches[0](QByteArray(), QStringLiteral("late failure"));
        QVERIFY(!panel->statusLabel->text().contains("late failure"));
        panel->updateButton->click();
        QCOMPARE(heldFetches.size(), 3);
        heldFetches[2](package("3.0.0", EchoScript + "// retry"), QString());
        QVERIFY(panel->versionLabel->text().contains("v3.0.0"));
        panel->startButton->click(); // an answered update leaves Start free
        QVERIFY(panel->isBusy());
        panel->stopButton->click();
        QTRY_VERIFY(!panel->isBusy());
        QCOMPARE(lastStop(*panel)["logicVersion"].toString(), QStringLiteral("3.0.0"));
    }

    // Issue #4 7524658816: a logic download that gets no answer ends with an error after the
    // client's timeout instead of hanging (a local server that accepts and never replies).
    void logicDownloadTimesOut()
    {
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        QList<QTcpSocket *> held;
        connect(&server, &QTcpServer::newConnection, &server, [&] {
            while (server.hasPendingConnections()) held << server.nextPendingConnection();
        });
        GitHubClient client;
        client.setApiUrl(QStringLiteral("http://127.0.0.1:%1").arg(server.serverPort()));
        client.setTimeout(300);
        QString error;
        bool done = false;
        QElapsedTimer timer;
        timer.start();
        client.download(QStringLiteral("o"), QStringLiteral("r"), QStringLiteral("main"), QStringLiteral("afm-logic/afm-logic.json"),
                        [&](const QByteArray &, const QString &e) { error = e; done = true; });
        QTRY_VERIFY_WITH_TIMEOUT(done, 15000);
        QVERIFY(!error.isEmpty());
        QVERIFY(!held.isEmpty()); // it did reach the server: the timeout ended it
        QVERIFY2(timer.elapsed() < 15000, qPrintable(QString::number(timer.elapsed())));
        QCOMPARE(AfmRunSettings().downloadIdleS, 30); // the default; adjustable (afmDownloadSettingsAtNextDownload)
    }

    // Issue #4 7525872004: a download whose answer keeps trickling in never goes quiet long
    // enough for the transfer timeout; the total deadline still ends it with an error (a local
    // server that answers 200 and then sends one byte every 50 ms).
    void logicDownloadDeadlineWhileAnswering()
    {
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        QList<QTcpSocket *> answering;
        connect(&server, &QTcpServer::newConnection, &server, [&] {
            while (server.hasPendingConnections()) {
                QTcpSocket *socket = server.nextPendingConnection();
                socket->setSocketOption(QAbstractSocket::LowDelayOption, 1);
                connect(socket, &QTcpSocket::readyRead, socket, [&answering, socket] {
                    socket->readAll();
                    if (answering.contains(socket)) return;
                    answering << socket;
                    socket->write("HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: 100000\r\n\r\n");
                });
            }
        });
        qint64 trickled = 0;
        QTimer trickle;
        connect(&trickle, &QTimer::timeout, &server, [&] {
            for (QTcpSocket *socket : answering)
                if (socket->state() == QAbstractSocket::ConnectedState) trickled += socket->write("x");
        });
        trickle.start(50);
        GitHubClient client;
        client.setApiUrl(QStringLiteral("http://127.0.0.1:%1").arg(server.serverPort()));
        client.setTimeout(400);   // never reached: a byte arrives every 50 ms
        client.setDeadline(1000);
        QString error;
        bool done = false;
        QElapsedTimer timer;
        timer.start();
        client.download(QStringLiteral("o"), QStringLiteral("r"), QStringLiteral("main"), QStringLiteral("afm-logic/afm-logic.json"),
                        [&](const QByteArray &, const QString &e) { error = e; done = true; });
        QTRY_VERIFY_WITH_TIMEOUT(done, 15000);
        const qint64 elapsed = timer.elapsed();
        QVERIFY(!answering.isEmpty());
        QVERIFY2(trickled > 5, qPrintable(QString::number(trickled))); // the answer was still coming
        QVERIFY2(error.contains(QStringLiteral("within 1 s")), qPrintable(error));
        QVERIFY2(elapsed >= 900, qPrintable(QString::number(elapsed))); // not the 400 ms idle timeout
        QVERIFY2(elapsed < 15000, qPrintable(QString::number(elapsed)));
        QCOMPARE(AfmRunSettings().downloadDeadlineS, 60); // the default; adjustable (afmDownloadSettingsAtNextDownload)
    }

    // Issue #4 7526447639: the AFM run settings (File > BlueV8 Settings). The defaults are the values fixed before; values out of range are
    // clamped on save and load (no upper end above the old value); a panel with loadRun reads them
    // at each Start: the run uses them, its start record names them, and a change applies from the
    // next Start.
    void afmRunSettingsAtNextStart()
    {
        const auto clearSaved = [] {
            QSettings q;
            for (const char *key : {"AFM/CallLimitMs", "AFM/ThreadEndMs", "AFM/InputQueue", "AFM/OutputQueue",
                                    "AFM/DownloadIdleTimeoutS", "AFM/DownloadDeadlineS"})
                q.remove(QLatin1String(key));
        };
        clearSaved();
        const auto restore = qScopeGuard(clearSaved);
        const AfmRunSettings d;
        QCOMPARE(d.callLimitMs, 250); QCOMPARE(d.threadEndMs, 5000); QCOMPARE(d.inputQueue, 100000);
        QCOMPARE(d.outputQueue, 4096); QCOMPARE(d.downloadIdleS, 30); QCOMPARE(d.downloadDeadlineS, 60);
        // Issue #4 7535146172 part 2: former fixed values, defaults unchanged.
        QCOMPARE(d.maxNotes, AfmSimShared::DefaultMaxNotes); QCOMPARE(d.maxInsufficient, AfmSimShared::DefaultMaxInsufficient);
        QCOMPARE(qint64(d.maxPackageKiB) * 1024, AfmLogic::DefaultMaxPackageBytes);
        QCOMPARE(qint64(d.maxScriptKiB) * 1024, AfmLogic::DefaultMaxScriptBytes);
        QCOMPARE(AfmSimPanel::Config().run.callLimitMs, 250); // a Config of its own: the defaults, as given
        QVERIFY(!AfmSimPanel::Config().loadRun);
        AfmRunSettings low; low.callLimitMs = -1; low.threadEndMs = 0; low.inputQueue = 10; low.outputQueue = 0;
        low.downloadIdleS = 0; low.downloadDeadlineS = -5;
        const auto l = low.clamped();
        QCOMPARE(l.callLimitMs, 0); QCOMPARE(l.threadEndMs, 100); QCOMPARE(l.inputQueue, 1000);
        QCOMPARE(l.outputQueue, 16); QCOMPARE(l.downloadIdleS, 1); QCOMPARE(l.downloadDeadlineS, 1);
        AfmRunSettings high; high.callLimitMs = 1000; high.threadEndMs = 99999; high.inputQueue = 1 << 30;
        high.outputQueue = 1000000; high.downloadIdleS = 600; high.downloadDeadlineS = 3600;
        high.maxNotes = 20000; high.maxInsufficient = 10000;
        const auto h = high.clamped();
        // Issue #4 7535146172: no upper limits, but the ones the maintainer approved (7537201658):
        // queues at most 1,000,000 frames, notes and insufficient reasons at most 10,000.
        QCOMPARE(h.callLimitMs, 1000); QCOMPARE(h.threadEndMs, 99999); QCOMPARE(h.inputQueue, 1000000);
        QCOMPARE(h.outputQueue, 1000000); QCOMPARE(h.downloadIdleS, 600); QCOMPARE(h.downloadDeadlineS, 3600);
        QCOMPARE(h.maxNotes, 10000); QCOMPARE(h.maxInsufficient, 10000);
        const auto none = AfmRunSettings::load(); // nothing saved: the defaults
        QCOMPARE(none.callLimitMs, 250); QCOMPARE(none.outputQueue, 4096); QCOMPARE(none.downloadDeadlineS, 60);
        AfmRunSettings custom; custom.callLimitMs = 100; custom.threadEndMs = 2000; custom.inputQueue = 5000;
        custom.outputQueue = 16; custom.downloadIdleS = 10; custom.downloadDeadlineS = 20;
        custom.save();
        const auto loaded = AfmRunSettings::load();
        QCOMPARE(loaded.callLimitMs, 100); QCOMPARE(loaded.threadEndMs, 2000); QCOMPARE(loaded.inputQueue, 5000);
        QCOMPARE(loaded.outputQueue, 16); QCOMPARE(loaded.downloadIdleS, 10); QCOMPARE(loaded.downloadDeadlineS, 20);
        QSettings().setValue("AFM/CallLimitMs", -7); // hand-edited settings are clamped on load
        QSettings().setValue("AFM/InputQueue", 0);
        QCOMPARE(AfmRunSettings::load().callLimitMs, 0);
        QCOMPARE(AfmRunSettings::load().inputQueue, 1000);
        custom.save();

        // The run uses them (its start record names them). Issue #4 7537201658: a replay, the
        // development Start that is left; the output queue itself: outputQueueIsBoundedAndCounted.
        auto panel = panelWith(EchoScript, frames(100), [](AfmSimPanel::Config &c) { c.loadRun = &AfmRunSettings::load; });
        QCOMPARE(panel->mConfig.run.callLimitMs, 150); // the test Config's own until a Start
        const auto startSettings = [&] {
            QJsonObject start;
            for (const QJsonObject &r : records(*panel))
                if (r.value("event").toString() == QLatin1String("start")) start = r;
            return start.value("settings").toObject();
        };
        panel->startButton->click();
        QVERIFY2(panel->isBusy(), qPrintable(panel->statusLabel->text()));
        QCOMPARE(panel->mConfig.run.callLimitMs, 100);
        QCOMPARE(panel->mConfig.run.threadEndMs, 2000);
        QCOMPARE(panel->mConfig.run.inputQueue, 5000);
        QCOMPARE(panel->mConfig.run.outputQueue, 16);
        QCOMPARE(startSettings().value("callLimitMs").toInt(), 100);
        QCOMPARE(startSettings().value("threadEndMs").toInt(), 2000);
        QCOMPARE(startSettings().value("inputQueue").toInt(), 5000);
        QCOMPARE(startSettings().value("outputQueue").toInt(), 16);
        QVERIFY(!startSettings().contains("isotpResponseWindowMs")); // only a run on a send session uses it
        QTRY_COMPARE(processed(*panel), quint64(100));
        panel->stopButton->click();
        QTRY_VERIFY(!panel->isBusy());
        QCOMPARE(lastStop(*panel)["output"]["produced"].toInt(), 100);

        // A change applies from the next Start.
        AfmRunSettings next = AfmRunSettings::load();
        next.callLimitMs = 200;
        next.outputQueue = 32;
        next.save();
        panel->startButton->click();
        QVERIFY2(panel->isBusy(), qPrintable(panel->statusLabel->text()));
        QCOMPARE(startSettings().value("callLimitMs").toInt(), 200);
        QCOMPARE(startSettings().value("outputQueue").toInt(), 32);
        QCOMPARE(panel->mConfig.run.outputQueue, 32);
        panel->stopButton->click();
        QTRY_VERIFY(!panel->isBusy());
    }

    // Issue #4 7526447639: the program's own download (defaultConfig) reads the saved download
    // limits at each download: a channel that answers and then only trickles is ended by a saved
    // 1 s deadline, and at the next download a channel that stays silent by a saved 1 s idle
    // timeout (the defaults are 60 s and 30 s).
    void afmDownloadSettingsAtNextDownload()
    {
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        bool trickleMode = true;
        QList<QTcpSocket *> answering;
        connect(&server, &QTcpServer::newConnection, &server, [&] {
            while (server.hasPendingConnections()) {
                QTcpSocket *socket = server.nextPendingConnection();
                socket->setSocketOption(QAbstractSocket::LowDelayOption, 1);
                connect(socket, &QTcpSocket::readyRead, socket, [&answering, &trickleMode, socket] {
                    socket->readAll();
                    if (!trickleMode || answering.contains(socket)) return; // silent: never answers
                    answering << socket;
                    socket->write("HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: 100000\r\n\r\n");
                });
            }
        });
        QTimer trickle;
        connect(&trickle, &QTimer::timeout, &server, [&] {
            for (QTcpSocket *socket : answering)
                if (socket->state() == QAbstractSocket::ConnectedState) socket->write("x");
        });
        trickle.start(50);
        QSettings().setValue("GitHub/ApiUrl", QStringLiteral("http://127.0.0.1:%1").arg(server.serverPort()));
        const auto restore = qScopeGuard([] {
            QSettings q;
            q.remove("GitHub/ApiUrl");
            q.remove("AFM/DownloadIdleTimeoutS");
            q.remove("AFM/DownloadDeadlineS");
        });
        const AfmSimPanel::Config config = AfmSimPanel::defaultConfig({});
        QVERIFY(bool(config.loadRun));
        AfmRunSettings limits;
        limits.downloadDeadlineS = 1; // the idle timeout stays 30 s
        limits.save();
        QString error;
        bool done = false;
        QElapsedTimer timer;
        timer.start();
        config.fetch([&](const QByteArray &, const QString &e) { error = e; done = true; });
        QTRY_VERIFY_WITH_TIMEOUT(done, 20000);
        qint64 elapsed = timer.elapsed();
        QVERIFY(!answering.isEmpty());
        QVERIFY2(error.contains(QStringLiteral("within 1 s")), qPrintable(error));
        QVERIFY2(elapsed >= 900 && elapsed < 15000, qPrintable(QString::number(elapsed)));

        trickleMode = false;
        limits.downloadDeadlineS = 60;
        limits.downloadIdleS = 1;
        limits.save();
        error.clear();
        done = false;
        timer.restart();
        config.fetch([&](const QByteArray &, const QString &e) { error = e; done = true; });
        QTRY_VERIFY_WITH_TIMEOUT(done, 20000);
        elapsed = timer.elapsed();
        QVERIFY(!error.isEmpty());
        QVERIFY2(elapsed >= 800 && elapsed < 15000, qPrintable(QString::number(elapsed)));
    }

    // Issue #4 7523944624: the logic is never on disk; an old build's plaintext copy is
    // removed (only when it is a logic package), anything else of the user's stays; a second
    // panel on the same store (same process) reuses the verified logic without a download.
    void logicInMemoryOnly()
    {
        const QString directory = temp.filePath(QStringLiteral("memory-only"));
        QVERIFY(QDir().mkpath(directory + "/logic"));
        QFile legacy(directory + "/logic/afm-logic.json");
        QVERIFY(legacy.open(QIODevice::WriteOnly));
        legacy.write(package("1.0.0", EchoScript));
        legacy.close();
        QFile mine(directory + "/notes.txt");
        QVERIFY(mine.open(QIODevice::WriteOnly));
        mine.write("user file");
        mine.close();
        AfmSimPanel::Config c = config({}, directory);
        c.store = std::make_shared<AfmLogicStore>(c.keys);
        {
            AfmSimPanel panel(c);
            QVERIFY(!QFile::exists(legacy.fileName()));
            QVERIFY(!QDir(directory + "/logic").exists());
            QVERIFY(QFile::exists(mine.fileName()));
            QVERIFY(panel.statusLabel->text().contains("removed"));
            QCOMPARE(panel.versionLabel->text(), QStringLiteral("Logic: none installed")); // not read
            nextPackage = package("1.0.0", EchoScript);
            nextError.clear();
            panel.updateButton->click();
            QVERIFY(panel.versionLabel->text().contains("v1.0.0"));
        }
        QStringList written;
        QDirIterator it(directory, QDir::Files, QDirIterator::Subdirectories);
        while (it.hasNext()) written << QFileInfo(it.next()).fileName();
        written.sort();
        QCOMPARE(written, QStringList({"notes.txt", "sessions.jsonl"})); // records only, no logic
        QFile records(directory + "/sessions.jsonl");
        QVERIFY(records.open(QIODevice::ReadOnly));
        QVERIFY(!records.readAll().contains("onFrame")); // no script text in the records
        const int before = fetches;
        c.updateOnStart = true;
        c.store->startupFetchDone = true; // this process's program-start download already happened
        AfmSimPanel again(c);
        QVERIFY(again.versionLabel->text().contains("v1.0.0"));
        QCOMPARE(fetches, before);
        c.store->startupFetchDone = false;
        AfmSimPanel fresh(c); // the first panel of a program start downloads once
        QTRY_COMPARE(fetches, before + 1);
        QCOMPARE(fetches, before + 1);
    }

    // Issue #21: the default token is locked: the password is asked before the download, the download
    // follows Unlock, and Cancel ends the update without a download (Update asks again).
    void updateAsksForThePassword()
    {
        AfmSimPanel::Config c = config({}, temp.filePath(QStringLiteral("password")));
        bool needed = true;
        c.needsPassword = [&needed] { return needed; };
        nextPackage = package("1.0.0", EchoScript);
        nextError.clear();
        AfmSimPanel panel(c);
        const int before = fetches;
        panel.updateButton->click();
        QPointer<BuiltInUnlockDialog> dialog = qobject_cast<BuiltInUnlockDialog *>(QApplication::activeModalWidget());
        QVERIFY(dialog);
        QVERIFY(panel.statusLabel->text().contains("password"));
        QCOMPARE(fetches, before);
        dialog->reject();
        QCOMPARE(fetches, before);
        QVERIFY2(panel.statusLabel->text().contains("password was not entered"), qPrintable(panel.statusLabel->text()));
        QVERIFY(panel.versionLabel->text().contains("none installed"));
        panel.updateButton->click();
        dialog = qobject_cast<BuiltInUnlockDialog *>(QApplication::activeModalWidget());
        QVERIFY(dialog);
        dialog->accept(); // as after the right password
        QCOMPARE(fetches, before + 1);
        QVERIFY(panel.versionLabel->text().contains("v1.0.0"));
        needed = false; // unlocked: not asked again
        panel.updateButton->click();
        QVERIFY(!QApplication::activeModalWidget());
        QCOMPARE(fetches, before + 2);
    }

    void mainWindowCaptureExclusion()
    {
        auto *original = window->afmPanel;
        QVERIFY(original);
        QCOMPARE(original->title(), QStringLiteral("Send Logic")); // renamed (maintainer 7535439840)
        QVERIFY(window->ui->rightPanelWidget->isAncestorOf(original));
        QVERIFY(original->versionLabel->text().contains("none installed")); // no trusted key is built in
        auto *manager = CANConManager::getInstance();
        FakeConnection capture(QStringLiteral("capture"), CANCon::NONE);
        capture.capture.supported = true;
        manager->add(&capture);
        auto cleanup = qScopeGuard([&] { manager->remove(&capture); });
        auto panel = panelWith(EchoScript, frames(3));
        panel->withCaptureBox->setChecked(false); // capture only: this test is the exclusion path
        window->afmPanel = panel.get();
        auto restore = qScopeGuard([&] { window->afmPanel = original; });
        QVERIFY(QMetaObject::invokeMethod(window->frameSender, [] {}, Qt::BlockingQueuedConnection));
        window->model->clearFrames();
        window->ui->leVehicleState->setText(QStringLiteral("Running"));
        const QString scenario = window->ui->leVehicleState->text();
        QTRY_VERIFY(window->ui->btnTraceCapture->isEnabled());

        // Issue #4 7537201658: the development Start is a replay (the panel's own live session is
        // gone); a replay and a capture still exclude each other.
        emit window->ui->btnTraceCapture->clicked();
        QVERIFY(window->readinessPanel->checking());
        panel->startButton->click();
        QTRY_VERIFY(!window->readinessPanel->checking());
        QCOMPARE(capture.captureStarts, 0); // the preflight callback rechecks AFM ownership
        QVERIFY(panel->isBusy());
        QTRY_VERIFY(!window->ui->btnTraceCapture->isEnabled());
        QVERIFY(window->ui->lblTraceCaptureStatus->text().contains(QStringLiteral("Send Logic running")));
        QCOMPARE(window->ui->leVehicleState->text(), scenario);
        emit window->ui->btnTraceCapture->clicked(); // the click handler refuses on its own as well
        QCOMPARE(capture.captureStarts, 0);
        QVERIFY(!capture.capture.active);
        QTRY_COMPARE(processed(*panel), quint64(3)); // the replayed frames
        QVector<CommFrame> live = frames(4, 20);
        emit manager->framesReceived(&capture, live); // not simulation input
        QTest::qWait(100);
        QCOMPARE(processed(*panel), quint64(3));
        QCOMPARE(window->model->rowCount(), 0); // the frame list is not refreshed during a run
        QVERIFY(window->model->getListReference()->isEmpty());
        panel->stopButton->click();
        QTRY_VERIFY(!panel->isBusy());
        QCOMPARE(capture.captureStops, 0);
        emit manager->framesReceived(&capture, live);
        QTRY_VERIFY(window->model->rowCount() > 0);

        QTRY_VERIFY(window->ui->btnTraceCapture->isEnabled());
        QTest::mouseClick(window->ui->btnTraceCapture, Qt::LeftButton);
        QTRY_COMPARE(capture.captureStarts, 1);
        panel->startButton->click();
        QVERIFY(!panel->isBusy());
        QVERIFY(panel->statusLabel->text().contains("capture is running"));
        QTest::mouseClick(window->ui->btnTraceCapture, Qt::LeftButton); // stop
        QVERIFY(!capture.capture.active);
        panel->startButton->click();
        QVERIFY(panel->isBusy());
        panel->stopButton->click();
        QTRY_VERIFY(!panel->isBusy());
        QCOMPARE(capture.sends.load(), 0);
        QVERIFY(QMetaObject::invokeMethod(window->frameSender, [] {}, Qt::BlockingQueuedConnection));
        window->model->clearFrames();
    }

    // 【Claude Code（Opus 5.5）】Issue #4 7521941631: the default work view. With a logic
    // installed and "Run the logic with Trace Capture" checked, Trace Capture starts one capture
    // session (Trace ON) that also feeds the passive JS; the capture button stays the Stop, the
    // JS ending leaves the capture running, the capture Stop ends the JS, and a refused capture
    // leaves no JS running. Unchecked, the capture runs alone (mainWindowCaptureExclusion).
    void mainWindowCaptureWithJs()
    {
        auto *original = window->afmPanel;
        auto *manager = CANConManager::getInstance();
        FakeConnection capture(QStringLiteral("capture"), CANCon::NONE);
        capture.capture.supported = true;
        manager->add(&capture);
        auto cleanup = qScopeGuard([&] { manager->remove(&capture); });
        auto panel = panelWith(EchoScript, frames(3));
        window->afmPanel = panel.get();
        auto restore = qScopeGuard([&] { window->afmPanel = original; });
        QVERIFY(panel->withCaptureBox->isChecked());
        QVERIFY(QMetaObject::invokeMethod(window->frameSender, [] {}, Qt::BlockingQueuedConnection));
        window->model->clearFrames();
        window->ui->leVehicleState->setText(QStringLiteral("Running"));
        QTRY_VERIFY(window->ui->btnTraceCapture->isEnabled());

        QTest::mouseClick(window->ui->btnTraceCapture, Qt::LeftButton);
        QTRY_COMPARE(capture.jsCaptureStarts, 1);
        QCOMPARE(capture.captureStarts, 1); // a normal capture: Trace ON
        QVERIFY(capture.capture.jsInput);
        QVERIFY(panel->isBusy());
        QVERIFY(panel->runsWithCapture());
        QTRY_VERIFY(window->ui->btnTraceCapture->isEnabled()); // it is the Stop
        QTRY_VERIFY(window->ui->lblTraceCaptureStatus->text().contains(QStringLiteral("logic running on this capture")));
        QVector<CommFrame> shown = frames(4, 20);
        capture.offer(shown);
        QTRY_COMPARE(processed(*panel), quint64(4));
        emit manager->framesReceived(&capture, shown); // the capture's display copy
        QTRY_VERIFY(window->model->rowCount() > 0);    // the frame list refreshes with JS on a capture

        panel->stopButton->click(); // the JS ends; the capture is not the panel's to stop
        QTRY_VERIFY(!panel->isBusy());
        QCOMPARE(capture.captureStops, 0);
        QVERIFY(capture.capture.active);
        QTest::mouseClick(window->ui->btnTraceCapture, Qt::LeftButton); // capture Stop
        QCOMPARE(capture.captureStops, 1);
        QVERIFY(!capture.capture.active);

        // The capture Stop ends the JS run that came with it.
        QTRY_VERIFY(window->ui->btnTraceCapture->isEnabled());
        QTest::mouseClick(window->ui->btnTraceCapture, Qt::LeftButton);
        QTRY_COMPARE(capture.jsCaptureStarts, 2);
        QVERIFY(panel->isBusy());
        QTest::mouseClick(window->ui->btnTraceCapture, Qt::LeftButton);
        QCOMPARE(capture.captureStops, 2);
        QTRY_VERIFY(!panel->isBusy());

        // A refused capture leaves no JS run behind.
        capture.refuseJsCapture = true;
        QTRY_VERIFY(window->ui->btnTraceCapture->isEnabled());
        QTest::mouseClick(window->ui->btnTraceCapture, Qt::LeftButton);
        QTRY_COMPARE(capture.jsCaptureStarts, 3);
        QTRY_VERIFY(!panel->isBusy());
        QCOMPARE(capture.captureStarts, 2);
        QVERIFY(!capture.capture.active);
    }

    // Issue #15 items 5, 6: Start is large and green and shows the successful Starts since the
    // program started ("Start (N)", from 0, +1 for each Start whose session started); Stop and Retry
    // Stop are red; a disabled button is grey whatever it says. A refused Start, or a click with no
    // Vehicle State, is not counted. (Real PCAN Starts, failures included: tst_logging; a send
    // session: mainWindowStartCaptureSendSession.)
    void mainWindowStartButton()
    {
        auto *button = window->ui->btnTraceCapture;
        auto *original = window->afmPanel;
        auto *manager = CANConManager::getInstance();
        FakeConnection capture(QStringLiteral("capture"), CANCon::NONE);
        capture.capture.supported = true;
        manager->add(&capture);
        auto cleanup = qScopeGuard([&] { manager->remove(&capture); });
        auto panel = panelWith(EchoScript, frames(3)); // the logic runs on the capture (as by default)
        window->afmPanel = panel.get();
        auto restore = qScopeGuard([&] { window->afmPanel = original; });
        window->ui->leVehicleState->setText(QStringLiteral("Running"));
        QTRY_VERIFY(button->isEnabled());
        QTRY_VERIFY(startsShown(button) >= 0);
        const int starts = startsShown(button);
        QCOMPARE(shadeOf(button), QStringLiteral("green"));
        QVERIFY(button->font().bold());
        QPushButton plain(QStringLiteral("Start (0)"));
        qInfo("Start button %dx%d px, %s; a plain button %dx%d px", button->width(), button->height(),
              qPrintable(button->font().toString()), plain.sizeHint().width(), plain.sizeHint().height());
        { // wide enough for each of its texts in the larger font (the right panel scrolls only vertically)
            auto *scroll = window->findChild<QScrollArea *>(QStringLiteral("rightPanelScroll"));
            QPushButton probe;
            probe.setStyleSheet(button->styleSheet());
            for (const char *text : {"Send Logic Live Input", "Starting…", "Stopping…", "Retry Stop", "Stop (999)", "Start (999)"}) {
                probe.setText(QString::fromUtf8(text));
                QVERIFY2(probe.sizeHint().width() <= button->minimumWidth(), text);
            }
            QVERIFY(scroll->minimumWidth() >= button->minimumWidth());
        }
        QVERIFY2(button->height() >= 40 && button->height() >= plain.sizeHint().height() * 3 / 2,
                 qPrintable(QStringLiteral("%1 px, a plain button %2 px").arg(button->height()).arg(plain.sizeHint().height())));
        QVERIFY2(button->font().pointSizeF() >= plain.font().pointSizeF() * 1.4, qPrintable(button->font().toString()));

        window->ui->leVehicleState->clear(); // no Vehicle State: nothing starts, nothing counted
        QTest::mouseClick(button, Qt::LeftButton);
        QCOMPARE(capture.jsCaptureStarts, 0);
        QCOMPARE(startsShown(button), starts);
        window->ui->leVehicleState->setText(QStringLiteral("Running"));

        for (int i = 1; i <= 2; ++i) {
            QTest::mouseClick(button, Qt::LeftButton);
            QTRY_COMPARE(capture.jsCaptureStarts, i);
            QTRY_COMPARE(button->text(), QStringLiteral("Stop (%1)").arg(starts + i)); // issue #22 7783328597: the same number
            QVERIFY(button->isEnabled());
            QCOMPARE(shadeOf(button), QStringLiteral("red"));
            QTest::mouseClick(button, Qt::LeftButton); // Stop
            QCOMPARE(capture.captureStops, i);
            QTRY_COMPARE(startsShown(button), starts + i);
            QTRY_VERIFY(!panel->isBusy());
            QTRY_VERIFY(button->isEnabled());
            QCOMPARE(shadeOf(button), QStringLiteral("green"));
        }

        capture.refuseJsCapture = true; // refused: not counted
        QTest::mouseClick(button, Qt::LeftButton);
        QTRY_COMPARE(capture.jsCaptureStarts, 3);
        QTRY_VERIFY(!panel->isBusy());
        QVERIFY(!capture.capture.active);
        QTRY_VERIFY(button->isEnabled());
        QCOMPARE(startsShown(button), starts + 2);
        capture.refuseJsCapture = false;

        capture.capture.stopPending = true; // a Stop to retry: red as well
        QTRY_COMPARE(button->text(), QStringLiteral("Retry Stop"));
        QVERIFY(button->isEnabled());
        QCOMPARE(shadeOf(button), QStringLiteral("red"));
        capture.capture.stopPending = false;
        capture.capture.startInFlight = true; // disabled: grey
        QTRY_COMPARE(button->text(), QStringLiteral("Starting…"));
        QVERIFY(!button->isEnabled());
        QCOMPARE(shadeOf(button), QStringLiteral("grey"));
        capture.capture.startInFlight = false;
        FakeConnection second(QStringLiteral("second"), CANCon::NONE); // two PCAN: Start disabled, count kept
        second.capture.supported = true;
        manager->add(&second);
        auto removeSecond = qScopeGuard([&] { manager->remove(&second); });
        QTRY_COMPARE(startsShown(button), starts + 2);
        QVERIFY(!button->isEnabled());
        QCOMPARE(shadeOf(button), QStringLiteral("grey"));
        removeSecond.dismiss();
        manager->remove(&second);
        QTRY_VERIFY(button->isEnabled());
        QCOMPARE(shadeOf(button), QStringLiteral("green"));
    }

    // 【Claude Code（Opus 5.5）】Issue #4 7522801141: the daily view is the logic status, Update
    // Logic and the main window's capture; the run controls are hidden (AFM/DeveloperControls
    // shows them, protections unchanged). An update during a capture applies to the next
    // capture, and the running capture's records keep naming the logic that ran.
    void dailyViewAndUpdateDuringCapture()
    {
        auto *original = window->afmPanel;
        auto *manager = CANConManager::getInstance();
        FakeConnection capture(QStringLiteral("capture"), CANCon::NONE);
        capture.capture.supported = true;
        manager->add(&capture);
        auto cleanup = qScopeGuard([&] { manager->remove(&capture); });
        auto panel = panelWith(EchoScript, frames(3));
        for (QWidget *hidden : std::initializer_list<QWidget *>{panel->modeLabel, panel->withCaptureBox,
                                                                panel->startButton, panel->stopButton})
            QVERIFY2(hidden->isHidden(), qPrintable(hidden->metaObject()->className()));
        for (QWidget *shown : std::initializer_list<QWidget *>{panel->versionLabel, panel->updateButton, panel->statusLabel})
            QVERIFY(!shown->isHidden());
        window->afmPanel = panel.get();
        auto restore = qScopeGuard([&] { window->afmPanel = original; });
        window->ui->leVehicleState->setText(QStringLiteral("Running"));
        QTRY_VERIFY(window->ui->btnTraceCapture->isEnabled());
        QTest::mouseClick(window->ui->btnTraceCapture, Qt::LeftButton);
        QTRY_COMPARE(capture.jsCaptureStarts, 1);
        QVERIFY(panel->runsWithCapture());

        QTRY_VERIFY(panel->updateButton->isEnabled()); // allowed during a capture
        nextPackage = package(QStringLiteral("1.1.0"), EchoScript);
        nextError.clear();
        panel->updateButton->click();
        QTRY_VERIFY(panel->versionLabel->text().contains(QStringLiteral("v1.1.0")));
        QVERIFY(panel->runsWithCapture()); // the capture's run goes on with the logic it loaded
        QTest::mouseClick(window->ui->btnTraceCapture, Qt::LeftButton); // capture Stop
        QTRY_VERIFY(!panel->isBusy());
        QCOMPARE(lastStop(*panel)["logicVersion"].toString(), QStringLiteral("1.0.0"));

        QTRY_VERIFY(window->ui->btnTraceCapture->isEnabled());
        QTest::mouseClick(window->ui->btnTraceCapture, Qt::LeftButton); // the next capture runs 1.1.0
        QTRY_COMPARE(capture.jsCaptureStarts, 2);
        QJsonObject start;
        for (const QJsonObject &r : records(*panel))
            if (r["event"].toString() == QStringLiteral("start")) start = r;
        QCOMPARE(start["logicVersion"].toString(), QStringLiteral("1.1.0"));
        QTest::mouseClick(window->ui->btnTraceCapture, Qt::LeftButton);
        QTRY_VERIFY(!panel->isBusy());
        QCOMPARE(lastStop(*panel)["logicVersion"].toString(), QStringLiteral("1.1.0"));

        // Without a verified logic the capture runs alone and says so.
        auto none = std::make_unique<AfmSimPanel>(config({}));
        window->afmPanel = none.get();
        QTRY_VERIFY(window->ui->btnTraceCapture->isEnabled());
        QTest::mouseClick(window->ui->btnTraceCapture, Qt::LeftButton);
        QTRY_COMPARE(capture.captureStarts, 3);
        QCOMPARE(capture.jsCaptureStarts, 2);
        QTRY_VERIFY(window->ui->lblTraceCaptureStatus->text().contains(QStringLiteral("capture only, no logic running")));
        QTest::mouseClick(window->ui->btnTraceCapture, Qt::LeftButton);
        window->afmPanel = panel.get();

        // The development and bench entry shows the run controls again.
        auto dev = panelWith(EchoScript, {}, [](AfmSimPanel::Config &c) { c.developerControls = true; });
        for (QWidget *w : std::initializer_list<QWidget *>{dev->modeLabel, dev->withCaptureBox,
                                                           dev->startButton, dev->stopButton})
            QVERIFY(!w->isHidden());
        QVERIFY(dev->modeLabel->text().startsWith(QStringLiteral("REPLAY"))); // 7537201658: Start replays
    }

    // Issue #4 7525872004: the AFM logic question at Start Capture is modal, and the connection
    // window's Remove can finish while it is open. Then nothing starts, neither the device that
    // was chosen nor the one shown now; a JS run prepared for it ends as not
    // started, and the capture status says why. Start again works.
    void captureDeviceChangedDuringQuestion()
    {
        auto *original = window->afmPanel;
        auto *manager = CANConManager::getInstance();
        FakeConnection capture(QStringLiteral("capture"), CANCon::NONE);
        FakeConnection other(QStringLiteral("capture-b"), CANCon::NONE);
        capture.capture.supported = true;
        other.capture.supported = true;
        manager->add(&capture);
        std::function<void()> duringQuestion;
        QStringList asked;
        std::unique_ptr<AfmSimPanel> none, panel; // outlive the guard that puts the original back
        const auto previous = AfmSimPanel::answerForTest;
        AfmSimPanel::answerForTest = [&](const QString &question) {
            asked << question;
            if (duringQuestion) duringQuestion();
            return true;
        };
        const auto restore = qScopeGuard([&] {
            AfmSimPanel::answerForTest = previous;
            holdFetch = false;
            heldFetches.clear();
            window->afmPanel = original;
            manager->remove(&capture);
            manager->remove(&other);
        });
        const auto status = [&] { return window->ui->lblTraceCaptureStatus->text(); };
        const auto starts = [&] { return capture.captureStarts + capture.jsCaptureStarts + other.captureStarts + other.jsCaptureStarts; };
        window->ui->leVehicleState->setText(QStringLiteral("Running"));

        // No verified logic: the question is whether to capture only. While it is open the
        // connection is removed and another one added.
        none = std::make_unique<AfmSimPanel>(config({}));
        window->afmPanel = none.get();
        duringQuestion = [&] { manager->remove(&capture); manager->add(&other); };
        QTRY_VERIFY(window->ui->btnTraceCapture->isEnabled());
        QTest::mouseClick(window->ui->btnTraceCapture, Qt::LeftButton);
        QTRY_COMPARE(asked.size(), 1);
        QVERIFY2(asked.last().contains("No verified AFM logic"), qPrintable(asked.last()));
        QTRY_VERIFY2(status().contains(QStringLiteral("Not started: the capture connection changed")), qPrintable(status()));
        QCOMPARE(starts(), 0);
        QVERIFY(!none->isBusy());
        duringQuestion = nullptr;
        QTRY_VERIFY(window->ui->btnTraceCapture->isEnabled());
        QTest::mouseClick(window->ui->btnTraceCapture, Qt::LeftButton); // Start again: the device shown now
        QTRY_COMPARE(other.captureStarts, 1);
        QCOMPARE(starts(), 1);
        QTest::mouseClick(window->ui->btnTraceCapture, Qt::LeftButton); // Stop
        QVERIFY(!other.capture.active);
        manager->remove(&other);
        manager->add(&capture);

        // A verified logic with a newer one still downloading: the question names the current
        // version. While it is open the connection is replaced again: the JS run prepared for the
        // chosen one ends as not started.
        panel = panelWith(EchoScript, frames(3)); // v1.0.0
        window->afmPanel = panel.get();
        holdFetch = true;
        panel->updateLogic();
        QCOMPARE(heldFetches.size(), 1);
        duringQuestion = [&] { manager->remove(&capture); manager->add(&other); };
        QTRY_VERIFY(window->ui->btnTraceCapture->isEnabled());
        QTest::mouseClick(window->ui->btnTraceCapture, Qt::LeftButton);
        QTRY_COMPARE(asked.size(), 3);
        QVERIFY2(asked.last().contains("not finished") && asked.last().contains("v1.0.0"), qPrintable(asked.last()));
        QTRY_VERIFY(!panel->isBusy());
        QTRY_VERIFY2(status().contains(QStringLiteral("Not started: the capture connection changed")), qPrintable(status()));
        QCOMPARE(starts(), 1); // only the Start above
        QVERIFY2(lastStop(*panel)["fault"].toString().contains("did not start"), qPrintable(lastStop(*panel)["fault"].toString()));
        QCOMPARE(lastStop(*panel)["logicVersion"].toString(), QStringLiteral("1.0.0"));

        // Start again runs the logic on the connection shown now.
        duringQuestion = nullptr;
        QTRY_VERIFY(window->ui->btnTraceCapture->isEnabled());
        QTest::mouseClick(window->ui->btnTraceCapture, Qt::LeftButton);
        QTRY_COMPARE(other.jsCaptureStarts, 1);
        QCOMPARE(capture.captureStarts + capture.jsCaptureStarts, 0);
        QVERIFY(panel->runsWithCapture());
        QTest::mouseClick(window->ui->btnTraceCapture, Qt::LeftButton); // Stop
        QTRY_VERIFY(!panel->isBusy());
        QVERIFY(!other.capture.active);
    }

#ifdef BLUEV8_PCAN_ISOLATION_TESTS
    // Maintainer 2026-12-08: diagnostics by the logic. With a send session running, Start runs the
    // logic on that session: its received frames in, its outputs to the session, which sends any
    // valid Classic CAN frame (issue #4 7535146172: no read-only list any more, the write goes out
    // too). The run's Stop leaves the session open; the session's Stop ends the run.
    void sendSessionDiagnostics()
    {
        class WriteApi : public FakeApi
        {
        public:
            bool supportsWrite() const override { return true; }
            TPCANStatus write(TPCANHandle channel, TPCANMsg* message) override
            {
                (void)channel;
                checkThread();
                sent.append(*message);
                ++writes;
                return PCAN_ERROR_OK;
            }
            QList<TPCANMsg> sent;
            std::atomic<int> writes{0};
        };
        const auto api = std::make_shared<WriteApi>();
        PCANBasicConnection capture("PCAN_USBBUS1", 500000, temp.filePath("send-session-afm"), api);
        auto *manager = CANConManager::getInstance();
        manager->add(&capture);
        const auto cleanup = qScopeGuard([&] {
            (void)QTest::qWaitFor([&] {
                const auto s = capture.captureControlState();
                return !s.startInFlight && !s.stopInFlight;
            }, 7000);
            if (capture.captureControlState().active) (void)capture.requestCaptureStop();
            (void)QTest::qWaitFor([&] {
                const auto s = capture.captureControlState();
                return !s.active && !s.startInFlight && !s.stopInFlight;
            }, 7000);
            manager->remove(&capture);
            capture.prepareForDestruction();
        });
        // Per received frame: UDS ReadDataByIdentifier F190 and WriteDataByIdentifier F190.
        // savvycan-cap#2: its groups (all on at first) are named to the send session.
        QSettings().remove(QStringLiteral("AFM/GroupsOff"));
        auto groupsCleanup = qScopeGuard([] { QSettings().remove(QStringLiteral("AFM/GroupsOff")); });
        const QString script = QStringLiteral(
            "var sendGroups = [\"Diag\", \"Other\"];\n"
            "function onFrame(f) { sim.output(0x7E0,[0x03,0x22,0xF1,0x90]); sim.output(0x7E0,[0x04,0x2E,0xF1,0x90,f.data[0]]); }");
        auto panel = panelWith(script, {});
        QVERIFY(panel->startButton->isHidden()); // daily view, no send session: no run controls

        auto sink = std::make_shared<PcanSendSink>(PcanSendSink::Mode::IsolatedBench, PcanSendSink::Settings());
        QVERIFY(capture.startSendSession(sink));
        QTRY_VERIFY_WITH_TIMEOUT(capture.captureControlState().active, 4000);
        QTRY_VERIFY(panel->modeLabel->text().startsWith(QStringLiteral("SEND SESSION (send)")));
        // Issue #4 7533294804: no Start Sending in the daily view; Start Capture starts the run with
        // the session (mainWindowStartCaptureSendSession). Its slots are what the main window uses.
        QVERIFY(panel->startButton->isHidden() && panel->stopButton->isHidden());
        QVERIFY(!panel->modeLabel->isHidden());

        for (int run = 0; run < 2; ++run) {
            const int before = api->writes.load();
            panel->startButton->click();
            QVERIFY2(panel->isBusy(), qPrintable(panel->statusLabel->text()));
            QVERIFY(QMetaObject::invokeMethod(&capture, [&] { api->data(1); }, Qt::BlockingQueuedConnection));
            QTRY_COMPARE(processed(*panel), quint64(1));
            QTRY_COMPARE(api->writes.load(), before + 2); // the read and the write both go out
            QTest::qWait(200);
            QCOMPARE(api->writes.load(), before + 2);
            QCOMPARE(api->sent.at(api->sent.size() - 2).DATA[1], BYTE(0x22));
            QCOMPARE(api->sent.last().ID, DWORD(0x7E0));
            QCOMPARE(api->sent.last().LEN, BYTE(5));
            QCOMPARE(api->sent.last().DATA[1], BYTE(0x2E));
            if (run == 0) {
                for (QAction *a : panel->groupsButton->menu()->actions())
                    if (a->data().toString() == QLatin1String("Other")) a->trigger(); // off while it runs
                panel->stopButton->click(); // the run ends; the session stays open
                QTRY_VERIFY_WITH_TIMEOUT(!panel->isBusy(), 7000);
                QVERIFY(capture.captureControlState().active);
                QVERIFY(!sink->isClosed());
            } else {
                sink->close(QStringLiteral("stopped by the operator")); // as the Send Session window's Stop
                QVERIFY(capture.requestCaptureStop());
                QTRY_VERIFY_WITH_TIMEOUT(!panel->isBusy(), 7000);
            }
            const QJsonObject stop = lastStop(*panel);
            QCOMPARE(stop["mode"].toString(), QStringLiteral("send-session"));
            QCOMPARE(stop["input"]["processed"].toInt(), 1);
            QCOMPARE(stop["output"]["produced"].toInt(), 2);
            QCOMPARE(stop["output"]["sent"].toInt(), 2);
            QCOMPARE(stop["output"]["sendFailed"].toInt(), 0);
            QCOMPARE(stop["output"]["sendSessionMode"].toString(), QStringLiteral("send"));
            if (run == 1) QVERIFY2(stop["reason"].toString().contains(QStringLiteral("send session ended")),
                                   qPrintable(stop["reason"].toString()));
        }
        QTRY_VERIFY_WITH_TIMEOUT(!capture.captureControlState().active, 7000);
        QTRY_VERIFY(!panel->modeLabel->text().startsWith(QStringLiteral("SEND SESSION"))); // the session ended
        // savvycan-cap#2: run 1 started with both, turned Other off; run 2 started with Diag only.
        const auto groups = sink->logicGroups();
        QCOMPARE(groups.size(), 3);
        QCOMPARE(groups[0].on, QStringList({"Diag", "Other"}));
        QCOMPARE(groups[1].on, QStringList({"Diag"}));
        QCOMPARE(groups[2].on, QStringList({"Diag"}));
        QVERIFY(groups[0].utc.isValid() && groups[0].utc <= groups[2].utc);
    }

    // Issue #4 7534909702: one Start / Stop in the main window and "Send frames" (Fake PCAN API, not
    // a device). Checked (the default, no modes or confirmations): Start starts the send session
    // (Trace ON, the capture's scenario) and then the logic on it, whose output is written; Stop ends
    // the logic and the session, nothing is written after it. Unchecked: Start only captures
    // (listen-only), the logic passive on it, nothing written.
    void mainWindowStartCaptureSendSession()
    {
        class WriteApi : public FakeApi
        {
        public:
            bool supportsWrite() const override { return true; }
            TPCANStatus write(TPCANHandle channel, TPCANMsg* message) override
            {
                (void)channel;
                checkThread();
                sent.append(*message);
                ++writes;
                return PCAN_ERROR_OK;
            }
            QList<TPCANMsg> sent;
            std::atomic<int> writes{0};
        };
        const auto api = std::make_shared<WriteApi>();
        PCANBasicConnection capture("PCAN_USBBUS1", 500000, temp.filePath("start-capture-send"), api);
        auto *manager = CANConManager::getInstance();
        manager->add(&capture);
        SendSessionWindow *send = window->sendSessionWindow;
        QVERIFY(send);
        auto *original = window->afmPanel;
        auto panel = panelWith(QStringLiteral("function onFrame(f) { sim.output(0x123,[f.data[0]]); }"), {});
        window->afmPanel = panel.get();
        // Declared after the panel, so it runs before the panel is destroyed: the session and the logic
        // are stopped and idle (the records closed) before the window's own panel is put back and the
        // capture removed; the next test then finds Start ready.
        const auto cleanup = qScopeGuard([&] {
            if (send->running()) send->stop();
            if (panel->isBusy()) panel->stopSending();
            (void)QTest::qWaitFor([&] {
                const auto s = capture.captureControlState();
                return !s.startInFlight && !s.stopInFlight;
            }, 20000);
            if (capture.captureControlState().active) (void)capture.requestCaptureStop();
            (void)QTest::qWaitFor([&] {
                const auto s = capture.captureControlState();
                return !s.active && !s.startInFlight && !s.stopInFlight && !panel->isBusy() && !send->exitWaits();
            }, 20000);
            window->afmPanel = original;
            send->findChild<QCheckBox *>("sendFrames")->setChecked(false); // back to the capture-only path
            manager->remove(&capture);
            capture.prepareForDestruction();
        });
        auto *button = window->ui->btnTraceCapture;
        const auto receive = [&](int count) {
            return QMetaObject::invokeMethod(&capture, [&api, count] { api->data(count); }, Qt::BlockingQueuedConnection);
        };
        const auto idle = [&] {
            const auto s = capture.captureControlState();
            return !s.active && !s.startInFlight && !s.stopInFlight;
        };
        window->ui->leVehicleState->setText(QStringLiteral("Running"));
        const QString scenario = window->ui->leVehicleState->text().simplified();
        QVERIFY(!scenario.isEmpty());

        // The send session panel is in the capture controls: "Send frames", checked by default, and no
        // modes, confirmations, own Start/Stop or Send Frames entry.
        QVERIFY(!send->isWindow());
        QVERIFY(window->ui->rightPanelWidget->isAncestorOf(send));
        auto *sendFrames = send->findChild<QCheckBox *>("sendFrames");
        QVERIFY(sendFramesCheckedAtStart); // the default (initTestCase unchecks it for the capture-only tests)
        QVERIFY(sendFrames);
        sendFrames->setChecked(true);
        QVERIFY(sendFrames->isChecked() && sendFrames->isVisibleTo(window));
        for (const char *name : {"modePassive", "modeBench", "modeVehicle", "confirmBench", "confirmAuthorized",
                                 "confirmStationary", "confirmRisk", "startButton", "stopButton"})
            QVERIFY2(!send->findChild<QWidget *>(QLatin1String(name)), name);
        QVERIFY(!window->findChild<QAction *>("actionPcanSendSession"));
        // The controls refresh on the window's timer: a "Stop" left from the previous test's
        // session is enabled too, so wait for the text itself (CI 48197324547). Issue #15 item 6:
        // "Start (N)", N the successful Starts so far; each of the two below adds one.
        QTRY_VERIFY(startsShown(button) >= 0);
        const int starts = startsShown(button);
        QTRY_VERIFY(button->isEnabled());
        // savvycan-cap#7: Start stays where it is while the session starts, runs and ends (the capture
        // status is one line on the left, the session's counts in its tool tip; the Send Logic panel's
        // mode and status lines keep one line's height; System Load above is one line, review M1).
        // Measured once the layout has settled: two ticks of the window's update timer (it refreshes the
        // controls and the panels), then the layout requests they posted. In the right panel (where Start
        // is) and in the window.
        QSignalSpy ticks(&window->updateTimer, &QTimer::timeout);
        const auto settle = [&] {
            const qsizetype from = ticks.count();
            const bool ticked = QTest::qWaitFor([&] { return ticks.count() >= from + 2; }, 5000);
            QCoreApplication::sendPostedEvents(nullptr, QEvent::LayoutRequest);
            return ticked;
        };
        const auto startIn = [&](QWidget *frame) { return button->mapTo(frame, QPoint()); };
        QVERIFY(settle());
        const QPoint startInPanel = startIn(window->ui->rightPanelWidget), startAt = startIn(window);

        // 1. Send frames (the default): one Start starts the send session and the logic on it.
        QTest::mouseClick(button, Qt::LeftButton);
        QTRY_VERIFY_WITH_TIMEOUT(panel->isBusy(), 7000);
        QVERIFY(send->running());
        QVERIFY(!sendFrames->isEnabled()); // fixed while the session runs
        QVERIFY(capture.sendSession() && capture.sendSession() == send->session());
        QCOMPARE(send->session()->mode(), PcanSendSink::Mode::IsolatedBench);
        auto state = capture.captureControlState();
        QVERIFY(state.active && state.liveInput);
        QCOMPARE(state.scenario, scenario); // the capture's scenario names its TRC files
        QTRY_COMPARE(capture.captureControlState().traceClosure, CANConnection::TraceClosure::Active);
        QVERIFY(panel->modeLabel->text().startsWith(QStringLiteral("SEND SESSION (send)")));
        QTRY_VERIFY(button->isEnabled());
        QTRY_COMPARE(button->text(), QStringLiteral("Stop (%1)").arg(starts + 1));
        QVERIFY(receive(1));
        QTRY_COMPARE(processed(*panel), quint64(1));
        QTRY_COMPARE(api->writes.load(), 1);
        QCOMPARE(api->sent.last().ID, DWORD(0x123));
        QTRY_VERIFY(window->ui->lblTraceCaptureStatus->toolTip().contains(QStringLiteral("Accepted 1")));
        QTRY_VERIFY(!original->modeLabel->isHidden()); // the window's own panel shows the session's mode
        QTRY_VERIFY(panel->statusLabel->toolTip().contains(QStringLiteral("RUNNING")));
        QCOMPARE(panel->statusLabel->maximumHeight(), panel->statusLabel->fontMetrics().lineSpacing());
        QVERIFY(settle());
        QCOMPARE(startIn(window->ui->rightPanelWidget), startInPanel);
        QCOMPARE(startIn(window), startAt);

        // 2. One Stop ends the logic and the session; nothing is written after it.
        QTest::mouseClick(button, Qt::LeftButton);
        QTRY_VERIFY_WITH_TIMEOUT(!panel->isBusy(), 7000);
        QTRY_VERIFY_WITH_TIMEOUT(!send->running(), 7000);
        QTRY_VERIFY_WITH_TIMEOUT(idle(), 7000);
        QVERIFY(send->session()->isClosed());
        const QJsonObject stop = lastStop(*panel);
        QCOMPARE(stop["mode"].toString(), QStringLiteral("send-session"));
        QCOMPARE(stop["output"]["sent"].toInt(), 1);
        int written = api->writes.load();
        QVERIFY(receive(2));
        QTest::qWait(300);
        QCOMPARE(api->writes.load(), written);
        QTRY_VERIFY(sendFrames->isEnabled());
        QTRY_COMPARE(startsShown(button), starts + 1); // the send session started
        QTRY_VERIFY(window->ui->lblTraceCaptureStatus->toolTip().contains(QStringLiteral("Session ended (send)")));
        QVERIFY(settle());
        QCOMPARE(startIn(window->ui->rightPanelWidget), startInPanel);
        QCOMPARE(startIn(window), startAt);

        // 3. Unchecked: Start only captures (Trace ON, listen-only), the logic passive on it.
        sendFrames->setChecked(false);
        QTRY_VERIFY(button->isEnabled());
        QTest::mouseClick(button, Qt::LeftButton);
        QTRY_VERIFY_WITH_TIMEOUT(capture.captureControlState().active && !capture.captureControlState().startInFlight, 7000);
        QVERIFY(capture.captureControlState().jsInput);
        QVERIFY(!capture.captureControlState().liveInput);
        QVERIFY(!send->running());
        QVERIFY(panel->runsWithCapture());
        written = api->writes.load();
        QVERIFY(receive(2));
        QTRY_COMPARE(processed(*panel), quint64(2));
        QTest::qWait(200);
        QCOMPARE(api->writes.load(), written);
        QTRY_VERIFY(button->isEnabled());
        QTest::mouseClick(button, Qt::LeftButton); // Stop
        QTRY_VERIFY_WITH_TIMEOUT(idle(), 7000);
        QTRY_VERIFY_WITH_TIMEOUT(!panel->isBusy(), 7000);
        QCOMPARE(api->writes.load(), written);
        QTRY_COMPARE(startsShown(button), starts + 2);
    }

    // Issue #18 7586310248: X during a send session (logic running) does not end the program at once:
    // the logic and the session end as Stop ends them, the records are closed ("after Stop", not
    // "window closed") and the folder gets its name after Stop; only then do the window and the PCAN
    // connection close. Before, the folder kept its name at Start.
    void closeDuringSendSessionStopsFirst()
    {
        class WriteApi : public FakeApi
        {
        public:
            bool supportsWrite() const override { return true; }
            TPCANStatus write(TPCANHandle, TPCANMsg *) override { ++writes; return PCAN_ERROR_OK; }
            std::atomic<int> writes{0};
        };
        QEventLoopLocker keepQtTestAlive;
        const auto api = std::make_shared<WriteApi>();
        const QString root = temp.filePath("close-send");
        PCANBasicConnection capture("PCAN_USBBUS1", 500000, root, api);
        auto *manager = CANConManager::getInstance();
        manager->add(&capture);
        SendSessionWindow *send = window->sendSessionWindow;
        auto *sendFrames = send->findChild<QCheckBox *>("sendFrames");
        QVERIFY(sendFrames);
        auto *original = window->afmPanel;
        auto panel = panelWith(QStringLiteral("function onFrame(f) { sim.output(0x123,[f.data[0]]); }"), {});
        window->afmPanel = panel.get();
        const auto cleanup = qScopeGuard([&] {
            if (send->running()) send->stop();
            (void)QTest::qWaitFor([&] {
                const auto s = capture.captureControlState();
                return !s.active && !s.startInFlight && !s.stopInFlight;
            }, 7000);
            sendFrames->setChecked(false); // back to the capture-only path
            manager->remove(&capture);
            capture.prepareForDestruction();
            window->afmPanel = original;
            window->mClosePrepared = window->mClosePending = window->mCloseStopping = window->mCloseAfterAfm = false;
            window->show();
        });
        window->ui->leVehicleState->setText(QStringLiteral("Running"));
        sendFrames->setChecked(true);
        auto *button = window->ui->btnTraceCapture;
        // The previous test's session may still be closing its records: wait until the button offers
        // Start (not a Stop left over) and a send session can start now.
        QTRY_VERIFY_WITH_TIMEOUT(startsShown(button) >= 0 && button->isEnabled() && send->readyToStart(), 30000);
        QTest::mouseClick(button, Qt::LeftButton);
        QTRY_VERIFY_WITH_TIMEOUT(panel->isBusy() && send->running(), 7000);
        QTRY_COMPARE(capture.captureControlState().traceClosure, CANConnection::TraceClosure::Active);
        const QString atStart = capture.captureControlState().directory;
        QVERIFY(QFileInfo(atStart).isDir());
        QVERIFY(QMetaObject::invokeMethod(&capture, [&api] { api->data(1); }, Qt::BlockingQueuedConnection));
        QTRY_COMPARE(api->writes.load(), 1);

        QCloseEvent event;
        window->closeEvent(&event);
        QVERIFY(!event.isAccepted());
        QVERIFY(window->isVisible());
        // The logic ends first (as before 7586310248); the main window hears its panel go idle through
        // busyChanged, connected to its own panel: here the test's panel stands in for it.
        QVERIFY(window->mCloseAfterAfm);
        QTRY_VERIFY_WITH_TIMEOUT(!panel->isBusy(), 7000);
        QVERIFY(send->running()); // the session goes on until the close stops it
        emit original->busyChanged(false);
        const auto closing = [&] {
            const auto s = capture.captureControlState();
            return QStringLiteral("stopping %1 afterAfm %2 pending %3 prepared %4 afmBusy %5 sending %6 exitWaits %7 "
                                  "active %8 stopInFlight %9 retired %10")
                .arg(window->mCloseStopping).arg(window->mCloseAfterAfm).arg(window->mClosePending).arg(window->mClosePrepared)
                .arg(panel->isBusy()).arg(send->running()).arg(send->exitWaits()).arg(s.active).arg(s.stopInFlight)
                .arg(s.retirementReady);
        };
        // closed once the session's files are final
        QTRY_VERIFY2_WITH_TIMEOUT(!window->isVisible(), qPrintable(closing()), 20000);
        QVERIFY(!panel->isBusy());
        QVERIFY(!send->running());
        QVERIFY(capture.captureControlState().retirementReady);
        const QStringList folders = QDir(root).entryList(QDir::Dirs | QDir::NoDotAndDotDot);
        QCOMPARE(folders.size(), 1);
        QVERIFY2(QRegularExpression(QStringLiteral("_Running_.*send_S[0-9]+_[0-9]+s$")).match(folders.first()).hasMatch(),
                 qPrintable(folders.first()));
        QVERIFY(!QFileInfo::exists(atStart));
        QByteArray records;
        for (const QFileInfo &f : QDir(QDir(root).filePath(folders.first())).entryInfoList({QStringLiteral("*.jsonl")}, QDir::Files)) {
            QFile file(f.filePath());
            if (file.open(QIODevice::ReadOnly)) records += file.readAll();
        }
        QVERIFY2(records.contains("session ended after Stop"), records.right(400).constData());
        QVERIFY(!records.contains("window closed"));
    }

    // Issue #4 7528165437: isotp/uds in the logic, on the C++ ISO-TP and UDS handlers and the
    // send session (Fake PCAN). Single-frame request, multi-frame VIN answer (flow control sent by
    // the handler), a write request sent and answered (no read-only list since 7535146172), a
    // request without an answer (timeout), an exception in a callback (FAULT), and Stop with a
    // request open.
    void sendSessionDiagnosticProtocols()
    {
        class WriteApi : public FakeApi
        {
        public:
            bool supportsWrite() const override { return true; }
            TPCANStatus write(TPCANHandle channel, TPCANMsg* message) override
            {
                (void)channel;
                checkThread();
                sent.append(*message);
                ++writes;
                return PCAN_ERROR_OK;
            }
            QList<TPCANMsg> sent;
            std::atomic<int> writes{0};
        };
        const auto api = std::make_shared<WriteApi>();
        PCANBasicConnection capture("PCAN_USBBUS1", 500000, temp.filePath("send-session-diag"), api);
        auto *manager = CANConManager::getInstance();
        manager->add(&capture);
        const auto cleanup = qScopeGuard([&] {
            (void)QTest::qWaitFor([&] {
                const auto s = capture.captureControlState();
                return !s.startInFlight && !s.stopInFlight;
            }, 7000);
            if (capture.captureControlState().active) (void)capture.requestCaptureStop();
            (void)QTest::qWaitFor([&] {
                const auto s = capture.captureControlState();
                return !s.active && !s.startInFlight && !s.stopInFlight;
            }, 7000);
            manager->remove(&capture);
            capture.prepareForDestruction();
        });
        const QString script = QStringLiteral(R"JS(
            var n = 0;
            function onStart() { isotp.setFilter(0x7E8, 0x7FF, 0); uds.setFilter(0x7E8, 0x7FF, 0); }
            function onFrame(f) {
                if (f.id !== 0x321) return; // the test's trigger frames; the 0x7E8 answers reach onFrame too
                n++;
                var r;
                if (n === 1) r = uds.sendUDS(0, 0x7E0, 0x22, 2, 0xF190, 0);
                else if (n === 2) r = isotp.sendISOTP(0, 0x7E0, 4, [0x2E, 0xF1, 0x90, 0x01]);
                else if (n === 3) r = isotp.sendISOTP(0, 0x7E0, 3, [0x22, 0xF1, 0x91]);
                else if (n === 4) r = uds.sendUDS(0, 0x7E0, 0x3E, 1, 0x00, 0);
                sim.note("request " + r);
            }
            function onDiagResult(r) { sim.note(r.event + " " + r.request + " " + r.protocol + (r.state ? " " + r.state : "")); }
            function gotISOTPMessage(bus, id, length, data, info) {
                sim.note("isotp " + id.toString(16) + " " + length + " " + info.attribution + " " + info.request);
            }
            function gotUDSMessage(bus, id, service, subFunc, length, data, info) {
                if (service === 0x7E) throw new Error("boom");
                sim.note("uds " + service.toString(16) + " " + subFunc.toString(16) + " " + length + " " + info.attribution
                         + " " + info.request + " " + String.fromCharCode.apply(null, data.slice(3)));
            }
        )JS");
        auto panel = panelWith(script, {});
        auto sink = std::make_shared<PcanSendSink>(PcanSendSink::Mode::IsolatedBench, PcanSendSink::Settings());
        QVERIFY(capture.startSendSession(sink));
        QTRY_VERIFY_WITH_TIMEOUT(capture.captureControlState().active, 4000);
        QTRY_VERIFY(panel->modeLabel->text().startsWith(QStringLiteral("SEND SESSION")));

        const auto answer = [&](const std::vector<int> &bytes) {
            return QMetaObject::invokeMethod(&capture, [&api, bytes] {
                FakeApi::Record r;
                r.msg.ID = 0x7E8;
                r.msg.LEN = 8;
                r.msg.MSGTYPE = PCAN_MESSAGE_STANDARD;
                for (int i = 0; i < 8; ++i) r.msg.DATA[i] = BYTE(i < int(bytes.size()) ? bytes[size_t(i)] : 0xAA);
                r.stamp = {1234, 1, 567};
                api->records.push_back(r);
            }, Qt::BlockingQueuedConnection);
        };
        const auto frame = [&] { return QMetaObject::invokeMethod(&capture, [&] { api->data(1); }, Qt::BlockingQueuedConnection); };
        const auto notes = [&] { return panel->mShared ? panel->mShared->snapshot().notes : QStringList(); };
        // Issue #4 7526447639: the ISO-TP response window saved in the Send Session window is the one
        // this run uses (1000 ms here, the default is 5000 ms), and the start record names it.
        QSettings().remove(QStringLiteral("Diagnostics"));
        const auto restoreDiagnostics = qScopeGuard([] { QSettings().remove(QStringLiteral("Diagnostics")); });
        DiagnosticSettings diagnostics;
        diagnostics.isotpResponseWindowMs = 1000;
        diagnostics.save();

        panel->startButton->click();
        QVERIFY2(panel->isBusy(), qPrintable(panel->statusLabel->text()));
        QJsonObject startRecord;
        for (const QJsonObject &r : records(*panel))
            if (r.value("event").toString() == QLatin1String("start")) startRecord = r;
        QCOMPARE(startRecord.value("settings").toObject().value("isotpResponseWindowMs").toInt(), 1000);
        // 1: UDS 22 F190 as one single frame; the VIN comes back in three frames.
        int before = api->writes.load();
        QVERIFY(frame());
        QTRY_COMPARE(api->writes.load(), before + 1);
        QCOMPARE(api->sent.last().ID, DWORD(0x7E0));
        QCOMPARE(QByteArray(reinterpret_cast<const char *>(api->sent.last().DATA), 8),
                 QByteArray::fromHex("0322F190AAAAAAAA"));
        QVERIFY(answer({0x10, 0x14, 0x62, 0xF1, 0x90, '1', 'G', '1'}));
        QTRY_COMPARE(api->writes.load(), before + 2); // the handler's flow control
        QCOMPARE(api->sent.last().ID, DWORD(0x7E0));
        QCOMPARE(api->sent.last().DATA[0], BYTE(0x30));
        QVERIFY(answer({0x21, 'Y', 'Y', '2', '2', 'G', '9', '6'}));
        QVERIFY(answer({0x22, '5', '1', '0', '4', '3', '7', '8'}));
        QTRY_VERIFY2(notes().contains(QStringLiteral("uds 62 f1 20 matched 1 1G1YY22G965104378")), qPrintable(notes().join('|')));
        QVERIFY(notes().contains(QStringLiteral("isotp 7e8 20 matched 1")));
        QVERIFY(notes().contains(QStringLiteral("request 1")));
        QVERIFY(notes().contains(QStringLiteral("send 1 uds queued")));
        // 2: a write request: sent (no read-only list since 7535146172) and answered.
        before = api->writes.load();
        QVERIFY(frame());
        QTRY_COMPARE(api->writes.load(), before + 1);
        QCOMPARE(api->sent.last().DATA[1], BYTE(0x2E));
        QVERIFY(answer({0x03, 0x6E, 0xF1, 0x90}));
        QTRY_VERIFY2(notes().contains(QStringLiteral("isotp 7e8 3 matched 2")), qPrintable(notes().join('|')));
        // 3: a read nobody answers: timeout when the handler's response window (1000 ms, above) ends.
        QVERIFY(frame());
        QTRY_COMPARE(api->writes.load(), before + 2);
        QElapsedTimer unanswered;
        unanswered.start();
        QCOMPARE(api->sent.last().DATA[1], BYTE(0x22));
        QTRY_VERIFY_WITH_TIMEOUT(notes().contains(QStringLiteral("timeout 3 isotp")), 8000);
        QVERIFY2(unanswered.elapsed() >= 500 && unanswered.elapsed() < 4000, // not the default 5000 ms
                 qPrintable(QString::number(unanswered.elapsed())));
        // 4: tester present; the answer's callback throws: FAULT, the run ends.
        QVERIFY(frame());
        QTRY_COMPARE(api->writes.load(), before + 3);
        QVERIFY(answer({0x02, 0x7E, 0x00}));
        QTRY_VERIFY_WITH_TIMEOUT(!panel->isBusy(), 7000);
        const QJsonObject stop = lastStop(*panel);
        QVERIFY2(stop["fault"].toString().contains(QStringLiteral("gotUDSMessage")), qPrintable(stop["fault"].toString()));
        QVERIFY(stop["fault"].toString().contains(QStringLiteral("boom")));
        QVERIFY(stop["notes"].toArray().contains(QStringLiteral("isotp 7e8 2 matched 4")));
        QCOMPARE(stop["diag"]["requests"].toInt(), 4);
        QCOMPARE(stop["diag"]["refused"].toInt(), 0);
        QCOMPARE(stop["diag"]["answered"].toInt(), 3);
        QCOMPARE(stop["diag"]["timeouts"].toInt(), 1);
        QVERIFY(!sink->isClosed()); // the run's end leaves the session open

        // Stop with a request waiting: its answer reaches no callback.
        panel->startButton->click();
        QVERIFY2(panel->isBusy(), qPrintable(panel->statusLabel->text()));
        before = api->writes.load();
        QVERIFY(frame());
        QTRY_COMPARE(api->writes.load(), before + 1);
        panel->stopButton->click();
        QTRY_VERIFY_WITH_TIMEOUT(!panel->isBusy(), 7000);
        QVERIFY(answer({0x10, 0x14, 0x62, 0xF1, 0x90, '1', 'G', '1'}));
        QTest::qWait(300);
        QCOMPARE(api->writes.load(), before + 1); // no flow control: nothing listens any more
        const QJsonObject stopped = lastStop(*panel);
        QCOMPARE(stopped["diag"]["requests"].toInt(), 1);
        QCOMPARE(stopped["diag"]["answered"].toInt(), 0);
        QVERIFY(stopped["fault"].toString().isEmpty());
        sink->close(QStringLiteral("stopped by the operator"));
        QVERIFY(capture.requestCaptureStop());
    }

    // Issue #17: a Send Logic diagnostic request confirmed sent on the bus (the driver's echo) and
    // not answered within the response window is a diagnostic timeout and is sent again at once, up
    // to Diagnostic attempts in all (3 here, the default); the logic gets its timeout after the last.
    // An answer to a later attempt is a diagnostic response. A request with no echo is not resent.
    // The counts are the PCAN statistics; diagnostics.jsonl has the send and answer times.
    void sendSessionDiagnosticRetry()
    {
        class EchoApi : public FakeApi
        {
        public:
            bool supportsWrite() const override { return true; }
            TPCANStatus write(TPCANHandle channel, TPCANMsg* message) override
            {
                (void)channel;
                checkThread();
                sent.append(*message);
                const int n = ++writes;
                if (echo) { // the driver's copy of a frame it put on the bus
                    FakeApi::Record r;
                    r.msg = *message;
                    r.msg.MSGTYPE |= PCAN_MESSAGE_ECHO;
                    r.stamp = {DWORD(1000 + n), 1, 0};
                    records.push_back(r);
#ifdef Q_OS_WIN
                    if (receiveEvent) SetEvent(receiveEvent);
#endif
                }
                return PCAN_ERROR_OK;
            }
            QList<TPCANMsg> sent;
            std::atomic<int> writes{0};
            std::atomic<bool> echo{true};
        };
        const auto api = std::make_shared<EchoApi>();
        PCANBasicConnection capture("PCAN_USBBUS1", 500000, temp.filePath("send-session-retry"), api);
        auto *manager = CANConManager::getInstance();
        manager->add(&capture);
        QMutex notesMutex;
        QList<QJsonObject> entries;
        const auto cleanup = qScopeGuard([&] {
            DiagnosticNotes::setSink({});
            (void)QTest::qWaitFor([&] {
                const auto s = capture.captureControlState();
                return !s.startInFlight && !s.stopInFlight;
            }, 7000);
            if (capture.captureControlState().active) (void)capture.requestCaptureStop();
            (void)QTest::qWaitFor([&] {
                const auto s = capture.captureControlState();
                return !s.active && !s.startInFlight && !s.stopInFlight;
            }, 7000);
            manager->remove(&capture);
            capture.prepareForDestruction();
        });
        DiagnosticNotes::setSink([&](QJsonObject o) { QMutexLocker lock(&notesMutex); entries.append(o); });
        const auto logged = [&](const QString &event) {
            QMutexLocker lock(&notesMutex);
            QList<QJsonObject> found;
            for (const QJsonObject &o : entries)
                if (o["source"].toString() == QLatin1String("send_logic") && o["event"].toString() == event) found.append(o);
            return found;
        };
        const QString script = QStringLiteral(R"JS(
            var n = 0;
            function onStart() { isotp.setFilter(0x7E8, 0x7FF, 0); }
            function onFrame(f) {
                if (f.id !== 0x321) return;
                n++;
                sim.note("request " + isotp.sendISOTP(0, 0x7E0, 3, [0x22, 0xF1, 0x90 + n]));
            }
            function onDiagResult(r) { sim.note(r.event + " " + r.request + " " + r.state + " " + r.detail); }
            function gotISOTPMessage(bus, id, length, data, info) { sim.note("isotp " + info.attribution + " " + info.request); }
        )JS");
        QSettings().remove(QStringLiteral("Diagnostics"));
        const auto restoreDiagnostics = qScopeGuard([] { QSettings().remove(QStringLiteral("Diagnostics")); });
        DiagnosticSettings diagnostics;
        diagnostics.isotpResponseWindowMs = 600;
        diagnostics.save(); // Diagnostic attempts: the default, 3
        QCOMPARE(DiagnosticSettings::load().requestAttempts, 3);
        auto panel = panelWith(script, {});
        auto sink = std::make_shared<PcanSendSink>(PcanSendSink::Mode::IsolatedBench, PcanSendSink::Settings());
        QVERIFY(capture.startSendSession(sink));
        QTRY_VERIFY_WITH_TIMEOUT(capture.captureControlState().active, 4000);
        QTRY_VERIFY(panel->modeLabel->text().startsWith(QStringLiteral("SEND SESSION")));
        const auto answer = [&](const std::vector<int> &bytes) {
            return QMetaObject::invokeMethod(&capture, [&api, bytes] {
                FakeApi::Record r;
                r.msg.ID = 0x7E8;
                r.msg.LEN = 8;
                r.msg.MSGTYPE = PCAN_MESSAGE_STANDARD;
                for (int i = 0; i < 8; ++i) r.msg.DATA[i] = BYTE(i < int(bytes.size()) ? bytes[size_t(i)] : 0xAA);
                r.stamp = {1234, 1, 567};
                api->records.push_back(r);
#ifdef Q_OS_WIN
                if (api->receiveEvent) SetEvent(api->receiveEvent);
#endif
            }, Qt::BlockingQueuedConnection);
        };
        const auto frame = [&] { return QMetaObject::invokeMethod(&capture, [&] { api->data(1); }, Qt::BlockingQueuedConnection); };
        const auto notes = [&] { return panel->mShared ? panel->mShared->snapshot().notes : QStringList(); };
        const auto has = [&](const QString &start, const QString &part = QString()) {
            for (const QString &n : notes()) if (n.startsWith(start) && n.contains(part)) return true;
            return false;
        };
        const auto stats = [&] { return capture.captureControlState().stats; };

        panel->startButton->click();
        QVERIFY2(panel->isBusy(), qPrintable(panel->statusLabel->text()));
        QJsonObject startRecord;
        for (const QJsonObject &r : records(*panel))
            if (r.value("event").toString() == QLatin1String("start")) startRecord = r;
        QCOMPARE(startRecord.value("settings").toObject().value("diagnosticAttempts").toInt(), 3);

        // 1: never answered: sent 3 times in all (each confirmed), then the logic's timeout.
        QVERIFY(frame());
        QTRY_COMPARE_WITH_TIMEOUT(api->writes.load(), 3, 8000);
        QTRY_VERIFY2_WITH_TIMEOUT(has(QStringLiteral("timeout 1 "), QStringLiteral("attempt 3 of 3, confirmed sent")), qPrintable(notes().join('|')), 4000);
        QCOMPARE(api->writes.load(), 3);
        for (int i = 1; i < 3; ++i)
            QCOMPARE(QByteArray(reinterpret_cast<const char *>(api->sent[i].DATA), 8), QByteArray(reinterpret_cast<const char *>(api->sent[0].DATA), 8));
        QCOMPARE(api->sent[0].DATA[3], BYTE(0x91));
        QVERIFY2(has(QStringLiteral("send 1 "), QStringLiteral("attempt 2 of 3 (sent again: no answer to the previous one)")), qPrintable(notes().join('|')));
        QVERIFY(has(QStringLiteral("send 1 "), QStringLiteral("attempt 3 of 3")));
        QCOMPARE(stats().diagnosticTimeout, qint64(3));
        QCOMPARE(stats().diagnosticResponse, qint64(0));
        QCOMPARE(stats().txConfirmed, qint64(3));
        auto timeouts = logged(QStringLiteral("timeout"));
        QCOMPARE(timeouts.size(), 3);
        for (int i = 0; i < 3; ++i) {
            QCOMPARE(timeouts[i]["request"].toInt(), 1);
            QCOMPARE(timeouts[i]["attempt"].toInt(), i + 1);
            QCOMPARE(timeouts[i]["attempts"].toInt(), 3);
            QCOMPARE(timeouts[i]["window_ms"].toInt(), 600);
            QCOMPARE(timeouts[i]["sent_again"].toBool(), i < 2);
            QCOMPARE(timeouts[i]["sent_pcan_us"].toInteger(), (1000 + i + 1) * 1000 + 4294967296000LL);
        }
        QCOMPARE(logged(QStringLiteral("sent")).size(), 3);

        // 2: the first attempt not answered, the second one is: a response, no timeout for the logic.
        QVERIFY(frame());
        QTRY_COMPARE_WITH_TIMEOUT(api->writes.load(), 5, 4000); // the first attempt and, after its window, the second
        QVERIFY(answer({0x04, 0x62, 0xF1, 0x92, 0x01}));
        QTRY_VERIFY2_WITH_TIMEOUT(has(QStringLiteral("isotp matched 2")), qPrintable(notes().join('|')), 3000);
        QTRY_COMPARE(stats().diagnosticResponse, qint64(1));
        QCOMPARE(stats().diagnosticTimeout, qint64(4));
        const auto responses = logged(QStringLiteral("response"));
        QCOMPARE(responses.size(), 1);
        QCOMPARE(responses[0]["request"].toInt(), 2);
        QCOMPARE(responses[0]["attempt"].toInt(), 2);
        QVERIFY(responses[0]["confirmed"].toBool());
        QCOMPARE(responses[0]["sent_pcan_us"].toInteger(), 1005 * 1000 + 4294967296000LL);
        QCOMPARE(responses[0]["reply_pcan_us"].toInteger(), 1234 * 1000 + 567 + 4294967296000LL);
        QCOMPARE(responses[0]["response_ms"].toDouble(), 229.567);
        QTest::qWait(800); // longer than the window: no further attempt, no timeout
        QCOMPARE(api->writes.load(), 5);
        QVERIFY(!has(QStringLiteral("timeout 2 ")));

        // 3: no echo (not known to be on the bus): the logic's timeout, not sent again, not counted.
        api->echo = false;
        QVERIFY(frame());
        QTRY_COMPARE_WITH_TIMEOUT(api->writes.load(), 6, 4000);
        QTRY_VERIFY2_WITH_TIMEOUT(has(QStringLiteral("timeout 3 "), QStringLiteral("no echo")), qPrintable(notes().join('|')), 4000);
        QTest::qWait(200);
        QCOMPARE(api->writes.load(), 6);
        QCOMPARE(stats().diagnosticTimeout, qint64(4));
        QCOMPARE(stats().txAccepted, qint64(6));
        QCOMPARE(stats().txConfirmed, qint64(5));

        panel->stopButton->click();
        QTRY_VERIFY_WITH_TIMEOUT(!panel->isBusy(), 7000);
        const QJsonObject stop = lastStop(*panel);
        QCOMPARE(stop["diag"]["requests"].toInt(), 3);
        QCOMPARE(stop["diag"]["answered"].toInt(), 1);
        QCOMPARE(stop["diag"]["timeouts"].toInt(), 2);
        QCOMPARE(stop["diag"]["resent"].toInt(), 3);
        sink->close(QStringLiteral("stopped by the operator"));
        QVERIFY(capture.requestCaptureStop());
    }

    // Issue #19 item 2: a multi-frame request whose first frame echoed but whose last frame did not
    // (no echo, or its driver call UNKNOWN) is not known to be on the bus whole: no answer in the
    // window is the logic's timeout, it is not sent again. With the echo of its last frame too, it is
    // sent again as a single-frame request is (issue #17).
    void sendSessionMultiFrameRetryNeedsLastEcho()
    {
        class EchoApi : public FakeApi
        {
        public:
            bool supportsWrite() const override { return true; }
            TPCANStatus write(TPCANHandle channel, TPCANMsg* message) override
            {
                (void)channel;
                checkThread();
                const int n = ++writes;
                const bool first = (message->DATA[0] >> 4) == 1;
                if (first || echoLast) {
                    FakeApi::Record r;
                    r.msg = *message;
                    r.msg.MSGTYPE |= PCAN_MESSAGE_ECHO;
                    r.stamp = {DWORD(1000 + n), 1, 0};
                    records.push_back(r);
                }
                if (first) { // the ECU's flow control: clear to send
                    FakeApi::Record fc;
                    fc.msg.ID = 0x7E8; fc.msg.LEN = 8; fc.msg.MSGTYPE = PCAN_MESSAGE_STANDARD;
                    const BYTE bytes[8] = {0x30, 0, 0, 0xAA, 0xAA, 0xAA, 0xAA, 0xAA};
                    for (int i = 0; i < 8; ++i) fc.msg.DATA[i] = bytes[i];
                    fc.stamp = {DWORD(1000 + n), 2, 0};
                    records.push_back(fc);
                }
#ifdef Q_OS_WIN
                if (receiveEvent) SetEvent(receiveEvent);
#endif
                return PCAN_ERROR_OK;
            }
            std::atomic<int> writes{0};
            std::atomic<bool> echoLast{false};
        };
        const auto api = std::make_shared<EchoApi>();
        PCANBasicConnection capture("PCAN_USBBUS1", 500000, temp.filePath("send-session-multiframe-retry"), api);
        auto *manager = CANConManager::getInstance();
        manager->add(&capture);
        const auto cleanup = qScopeGuard([&] {
            DiagnosticNotes::setSink({});
            (void)QTest::qWaitFor([&] {
                const auto s = capture.captureControlState();
                return !s.startInFlight && !s.stopInFlight;
            }, 7000);
            if (capture.captureControlState().active) (void)capture.requestCaptureStop();
            (void)QTest::qWaitFor([&] {
                const auto s = capture.captureControlState();
                return !s.active && !s.startInFlight && !s.stopInFlight;
            }, 7000);
            manager->remove(&capture);
            capture.prepareForDestruction();
        });
        DiagnosticNotes::setSink([](QJsonObject) {});
        const QString script = QStringLiteral(R"JS(
            var n = 0;
            function onStart() { isotp.setFilter(0x7E8, 0x7FF, 0); }
            function onFrame(f) {
                if (f.id !== 0x321) return;
                n++;
                sim.note("request " + isotp.sendISOTP(0, 0x7E0, 10, [0x2E, 0xF1, 0x90, n, 2, 3, 4, 5, 6, 7]));
            }
            function onDiagResult(r) { sim.note(r.event + " " + r.request + " " + r.state + " " + r.detail); }
        )JS");
        QSettings().remove(QStringLiteral("Diagnostics"));
        const auto restoreDiagnostics = qScopeGuard([] { QSettings().remove(QStringLiteral("Diagnostics")); });
        DiagnosticSettings diagnostics;
        diagnostics.isotpResponseWindowMs = 400;
        diagnostics.save(); // Diagnostic attempts: the default, 3
        auto panel = panelWith(script, {});
        auto sink = std::make_shared<PcanSendSink>(PcanSendSink::Mode::IsolatedBench, PcanSendSink::Settings());
        QVERIFY(capture.startSendSession(sink));
        QTRY_VERIFY_WITH_TIMEOUT(capture.captureControlState().active, 4000);
        QTRY_VERIFY(panel->modeLabel->text().startsWith(QStringLiteral("SEND SESSION")));
        const auto frame = [&] { return QMetaObject::invokeMethod(&capture, [&] { api->data(1); }, Qt::BlockingQueuedConnection); };
        const auto notes = [&] { return panel->mShared ? panel->mShared->snapshot().notes : QStringList(); };
        const auto has = [&](const QString &start, const QString &part = QString()) {
            for (const QString &n : notes()) if (n.startsWith(start) && n.contains(part)) return true;
            return false;
        };
        panel->startButton->click();
        QVERIFY2(panel->isBusy(), qPrintable(panel->statusLabel->text()));

        // 1: the first frame echoes, the last one does not: one transfer (2 frames), then the timeout.
        QVERIFY(frame());
        QTRY_COMPARE_WITH_TIMEOUT(api->writes.load(), 2, 4000);
        QTRY_VERIFY2_WITH_TIMEOUT(has(QStringLiteral("timeout 1 "), QStringLiteral("no echo of the last frame")),
                                  qPrintable(notes().join('|')), 4000);
        QTest::qWait(600);
        QCOMPARE(api->writes.load(), 2);
        QCOMPARE(capture.captureControlState().stats.diagnosticTimeout, qint64(0));

        // 2: both echo: sent 3 times in all (2 frames each), then the logic's timeout.
        api->echoLast = true;
        QVERIFY(frame());
        QTRY_COMPARE_WITH_TIMEOUT(api->writes.load(), 8, 8000);
        QTRY_VERIFY2_WITH_TIMEOUT(has(QStringLiteral("timeout 2 "), QStringLiteral("attempt 3 of 3, confirmed sent")),
                                  qPrintable(notes().join('|')), 4000);
        QCOMPARE(api->writes.load(), 8);
        QCOMPARE(capture.captureControlState().stats.diagnosticTimeout, qint64(3));

        panel->stopButton->click();
        QTRY_VERIFY_WITH_TIMEOUT(!panel->isBusy(), 7000);
        sink->close(QStringLiteral("stopped by the operator"));
        QVERIFY(capture.requestCaptureStop());
    }

    // Without a PCAN send session (here a replay) every isotp/uds send is refused.
    void diagnosticProtocolsNeedSendSession()
    {
        const QString script = QStringLiteral(R"JS(
            var sent = false;
            function onFrame(f) {
                if (sent) return;
                sent = true;
                sim.note("request " + isotp.sendISOTP(0, 0x7E0, 3, [0x22, 0xF1, 0x90]));
                sim.note("filter " + uds.setFilter(0x7E8, 0x7FF, 0));
            }
            function onDiagResult(r) { sim.note(r.event + " " + r.request + " " + r.state + ": " + r.detail); }
        )JS");
        QVector<CommFrame> input;
        for (int i = 0; i < 3; ++i) input.append(frame(i));
        const Replay result = replay(script, input);
        QVERIFY(result.finished);
        QVERIFY2(result.summary.fault.isEmpty(), qPrintable(result.summary.fault));
        QVERIFY(result.summary.notes.contains(QStringLiteral("request 1")));
        QVERIFY(result.summary.notes.contains(QStringLiteral("filter true")));
        bool refused = false;
        for (const QString &note : result.summary.notes)
            refused |= note.startsWith(QStringLiteral("send 1 refused: no PCAN send session"));
        QVERIFY2(refused, qPrintable(result.summary.notes.join('|')));
    }

    // Arguments are checked as sim.output's are: a wrong one throws (the run faults).
    void diagnosticProtocolArguments()
    {
        const QVector<CommFrame> input{frame(0)};
        const char *const bad[] = {"isotp.sendISOTP(0, 0x7E0, 0, [])", "isotp.sendISOTP(0, 0x7E0, 3, [0x22, 0xF1])",
                                   "uds.sendUDS(0, 0x7E0, 0x100, 1, 0, 0)", "uds.sendUDS(0, 0x7E0, 0x22, 5, 0, 0)",
                                   "isotp.setFilter(0x7E8, 0x7FF, -1)", "isotp.setRxCallback(1)"};
        for (const char *call : bad) {
            const Replay result = replay(QStringLiteral("function onFrame(f) { %1; }").arg(QLatin1String(call)), input);
            QVERIFY2(result.summary.fault.contains(QStringLiteral("onFrame")), call);
        }
        // isotp/uds cannot be replaced by the logic.
        const Replay frozen = replay(QStringLiteral("function onFrame(f) { isotp.sendISOTP = null; uds = 1; "
                                                    "sim.note(typeof isotp.sendISOTP + ' ' + typeof uds); }"), input);
        QVERIFY(frozen.summary.notes.contains(QStringLiteral("function object")) || !frozen.summary.fault.isEmpty());
    }

    void pcanCaptureAndSimulationExclusive()
    {
        // Production PCAN reader and capture controls with the injected SDK API (Fake PCAN,
        // not a device). Issue #4 7537201658: the development Start is a replay (the Trace-off
        // live session it opened is gone); it opens nothing on the PCAN connection, and a run and
        // the capture still exclude each other.
        auto api = std::make_shared<FakeApi>();
        PCANBasicConnection capture("PCAN_USBBUS1", 500000, temp.filePath("pcan"), api);
        auto *manager = CANConManager::getInstance();
        manager->add(&capture);
        auto cleanup = qScopeGuard([&] {
            QVERIFY(QTest::qWaitFor([&] { const auto s = capture.captureControlState(); return !s.startInFlight && !s.stopInFlight; }, 4000));
            manager->remove(&capture);
            capture.prepareForDestruction();
        });
        auto worker = [&](const std::function<void()> &f) { return QMetaObject::invokeMethod(&capture, f, Qt::BlockingQueuedConnection); };
        auto *original = window->afmPanel;
        auto panel = panelWith(EchoScript, frames(20));
        panel->withCaptureBox->setChecked(false); // capture only: this test is the exclusion path
        window->afmPanel = panel.get();
        auto restore = qScopeGuard([&] { window->afmPanel = original; });
        QVERIFY(QMetaObject::invokeMethod(window->frameSender, [] {}, Qt::BlockingQueuedConnection));
        window->model->clearFrames();
        window->ui->leVehicleState->setText(QStringLiteral("Running"));
        QTRY_VERIFY(window->ui->btnTraceCapture->isEnabled());

        panel->startButton->click();
        QVERIFY2(panel->isBusy(), qPrintable(panel->statusLabel->text()));
        QVERIFY(panel->modeLabel->text().startsWith("REPLAY"));
        QTRY_COMPARE(processed(*panel), quint64(20)); // the loaded frames
        QTRY_VERIFY(!window->ui->btnTraceCapture->isEnabled());
        emit window->ui->btnTraceCapture->clicked(); // refused: the logic is running
        QTest::qWait(100);
        QVERIFY(!capture.captureControlState().active);
        QCOMPARE(api->initializes.load(), 0); // the device is not opened by a replay
        panel->stopButton->click();
        QTRY_VERIFY(!panel->isBusy());
        QCOMPARE(lastStop(*panel)["output"]["sent"].toInt(), 0);
        QCOMPARE(api->initializes.load(), 0);

        QTRY_VERIFY(window->ui->btnTraceCapture->isEnabled());
        QTest::mouseClick(window->ui->btnTraceCapture, Qt::LeftButton);
        QTRY_VERIFY_WITH_TIMEOUT(capture.captureControlState().active && !capture.captureControlState().startInFlight, 4000);
        QVERIFY(!capture.captureControlState().liveInput);
        QCOMPARE(api->initializes.load(), 1);
        QVERIFY(worker([&] { api->data(8); }));
        QTRY_VERIFY(window->model->rowCount() >= 8); // the frame list refreshes
        panel->startButton->click();
        QVERIFY(!panel->isBusy());
        QVERIFY(panel->statusLabel->text().contains("capture is running"));
        QTRY_VERIFY(window->ui->btnTraceCapture->isEnabled());
        QTest::mouseClick(window->ui->btnTraceCapture, Qt::LeftButton);
        QTRY_VERIFY(!capture.captureControlState().stopInFlight);
        QTRY_VERIFY(capture.captureControlState().traceClosure == CANConnection::TraceClosure::ConfirmedOff);
        QCOMPARE(api->uninitializes.load(), 1);
        panel->startButton->click();
        QVERIFY2(panel->isBusy(), qPrintable(panel->statusLabel->text()));
        panel->stopButton->click();
        QTRY_VERIFY(!panel->isBusy());
        QCOMPARE(api->initializes.load(), 1);
        QVERIFY(!api->wrongThread.load());
        QVERIFY(QMetaObject::invokeMethod(window->frameSender, [] {}, Qt::BlockingQueuedConnection));
        window->model->clearFrames();
    }

    // 【Claude Code（Opus 5.5）】Issue #4 7516969432 item 2: a run with Trace Capture (7537201658)
    // on the production PCAN reader (Fake PCAN API, not a device) and an onFrameFilter. The filter acts only inside the
    // simulation: CAN_Read, the reader's counts and the session's diagnostic files
    // (session.json, events.txt, health.jsonl) see every frame; onFrame sees the matching ones.
    void onFrameFilterPcanSessionRecordsEveryFrame()
    {
        auto api = std::make_shared<FakeApi>();
        PCANBasicConnection capture("PCAN_USBBUS1", 500000, temp.filePath("pcan-filter"), api);
        auto *manager = CANConManager::getInstance();
        manager->add(&capture);
        auto cleanup = qScopeGuard([&] {
            QVERIFY(QTest::qWaitFor([&] { const auto s = capture.captureControlState(); return !s.startInFlight && !s.stopInFlight; }, 4000));
            manager->remove(&capture);
            capture.prepareForDestruction();
        });
        auto worker = [&](const std::function<void()> &f) { return QMetaObject::invokeMethod(&capture, f, Qt::BlockingQueuedConnection); };
        auto *original = window->afmPanel;
        auto panel = panelWith(QStringLiteral("var onFrameFilter = {mode: 'INCLUDE', rules: [{id: '0x7E8', type: 11, dlc: 8}]};\n")
                                   + EchoScript, {});
        window->afmPanel = panel.get();
        auto restore = qScopeGuard([&] { window->afmPanel = original; });
        QVERIFY(startLive(*panel, capture));
        QVERIFY(panel->isBusy());
        QTRY_VERIFY_WITH_TIMEOUT(!capture.captureControlState().startInFlight, 4000);
        QVERIFY2(capture.captureControlState().active, qPrintable(capture.captureControlState().health));
        // Kept out of the QVERIFY argument below: a preprocessor directive inside a macro
        // argument is undefined behaviour (MSVC C2121, CI 48088863667).
        auto wakeReader = [&] {
#ifdef Q_OS_WIN
            if (api->receiveEvent) SetEvent(api->receiveEvent);
#endif
        };
        QVERIFY(worker([&] {
            api->data(6); // 0x321, 2 bytes: filtered
            for (int i = 0; i < 4; ++i) {
                FakeApi::Record r;
                r.msg.ID = 0x7E8;
                r.msg.MSGTYPE = PCAN_MESSAGE_STANDARD;
                r.msg.LEN = 8;
                r.msg.DATA[0] = BYTE(i);
                r.stamp = {1234, 2, 0};
                api->records.push_back(r);
            }
            wakeReader();
        }));
        QTRY_COMPARE(processed(*panel) + panel->mShared->filtered.load(), quint64(10));
        panel->stopButton->click(); // the run ends; the capture goes on until its own Stop
        QTRY_VERIFY(!panel->isBusy());
        QVERIFY(capture.captureControlState().active);
        QVERIFY(capture.requestCaptureStop());
        QTRY_VERIFY_WITH_TIMEOUT(!capture.captureControlState().active && !capture.captureControlState().stopInFlight, 4000);
        const auto state = capture.captureControlState();
        QVERIFY(state.deviceReleased);
        QVERIFY(!state.failed);
        const QJsonObject stop = lastStop(*panel);
        QCOMPARE(stop["input"]["liveFrames"].toInt(), 10);
        QCOMPARE(stop["input"]["processed"].toInt(), 4);
        QCOMPARE(stop["input"]["filtered"].toInt(), 6);
        QCOMPARE(stop["input"]["dropped"].toInt(), 0);
        QCOMPARE(stop["output"]["produced"].toInt(), 4);
        QCOMPARE(stop["output"]["sent"].toInt(), 0);
        QVERIFY(stop["input"]["verdict"].toString().startsWith("UNKNOWN: PCAN live input"));
        const QDir session(state.directory);
        for (const QString &name : {QStringLiteral("session.json"), QStringLiteral("events.txt"), QStringLiteral("health.jsonl")})
            QVERIFY2(session.exists(name), qPrintable(session.filePath(name)));
        QFile sessionJson(session.filePath(QStringLiteral("session.json"))); // final_state lives here, not in health.jsonl
        QVERIFY(sessionJson.open(QIODevice::ReadOnly));
        const QJsonObject finalState = QJsonDocument::fromJson(sessionJson.readAll()).object()["final_state"].toObject();
        QVERIFY2(!finalState.isEmpty(), "session.json has no final_state");
        QCOMPARE(finalState["received"].toInt(), 10);    // the reader saw every frame
        QCOMPARE(finalState["data_frames"].toInt(), 10);
    }

    // Issue #4 7524744899: a newer logic still downloading at Start Capture: the question names
    // the current verified version; No starts nothing; Yes runs exactly that version, even when
    // the download finishes while the question is open. The new one is for the next Start.
    void captureDuringUpdateKeepsCurrentLogic()
    {
        auto api = std::make_shared<FakeApi>();
        PCANBasicConnection capture("PCAN_USBBUS1", 500000, temp.filePath("pcan-capture-update"), api);
        auto *manager = CANConManager::getInstance();
        manager->add(&capture);
        auto cleanup = qScopeGuard([&] {
            manager->remove(&capture);
            capture.prepareForDestruction();
        });
        auto panel = panelWith(EchoScript, {}); // v1.0.0
        QStringList asked;
        bool finishWhileAsking = false;
        const auto previous = AfmSimPanel::answerForTest;
        AfmSimPanel::answerForTest = [&](const QString &question) {
            asked << question;
            if (!finishWhileAsking) return false;
            heldFetches.takeFirst()(package("2.0.0", EchoScript + "// newer"), QString());
            return true;
        };
        holdFetch = true;
        const auto restore = qScopeGuard([&] { AfmSimPanel::answerForTest = previous; holdFetch = false; heldFetches.clear(); });
        panel->updateLogic();
        QCOMPARE(heldFetches.size(), 1);
        QString refused;
        bool cancelled = false;
        QVERIFY(!panel->startWithCapture(&refused, &cancelled));
        QVERIFY(cancelled);
        QVERIFY(!panel->isBusy());
        QCOMPARE(asked.size(), 1);
        QVERIFY2(asked.last().contains("not finished") && asked.last().contains("v1.0.0"), qPrintable(asked.last()));

        finishWhileAsking = true;
        const auto sink = panel->startWithCapture(&refused, &cancelled);
        QVERIFY2(sink, qPrintable(refused));
        QVERIFY(!cancelled);
        QVERIFY(panel->runsWithCapture());
        QVERIFY(panel->versionLabel->text().contains("v2.0.0")); // installed, for the next Start
        panel->captureStartRequested(0); // no capture in this test: the JS run ends
        QTRY_VERIFY(!panel->isBusy());
        QCOMPARE(lastStop(*panel)["logicVersion"].toString(), QStringLiteral("1.0.0"));
    }

    // 【Claude Code（Opus 5.5）】Issue #4 7521941631: capture and JS in one session through the
    // production PCAN reader (Fake PCAN API, not a device): the panel hands its sink to a Trace
    // capture, as the main window does. The JS filter and the JS ending touch only the JS: the
    // capture keeps reading and recording (Trace ON, TRC file, every frame in final_state).
    void captureWithJsPcanSession()
    {
        auto api = std::make_shared<FakeApi>();
        PCANBasicConnection capture("PCAN_USBBUS1", 500000, temp.filePath("pcan-capture-js"), api);
        auto *manager = CANConManager::getInstance();
        manager->add(&capture);
        auto cleanup = qScopeGuard([&] {
            QVERIFY(QTest::qWaitFor([&] { const auto s = capture.captureControlState(); return !s.startInFlight && !s.stopInFlight; }, 4000));
            manager->remove(&capture);
            capture.prepareForDestruction();
        });
        auto worker = [&](const std::function<void()> &f) { return QMetaObject::invokeMethod(&capture, f, Qt::BlockingQueuedConnection); };
        auto wakeReader = [&] {
#ifdef Q_OS_WIN
            if (api->receiveEvent) SetEvent(api->receiveEvent);
#endif
        };
        auto *original = window->afmPanel;
        auto panel = panelWith(QStringLiteral("var onFrameFilter = {mode: 'INCLUDE', rules: [{id: '0x7E8', type: 11, dlc: 8}]};\n")
                                   + EchoScript, {});
        window->afmPanel = panel.get();
        auto restore = qScopeGuard([&] { window->afmPanel = original; });
        QVERIFY(panel->withCaptureBox->isChecked()); // default: capture + JS when a logic is installed
        QString refused;
        const auto sink = panel->startWithCapture(&refused);
        QVERIFY2(sink, qPrintable(refused));
        QVERIFY(panel->runsWithCapture());
        QVERIFY(capture.startCaptureWithLiveInput(QStringLiteral("baseline-A"), sink));
        panel->captureStartRequested(capture.captureControlState().startRequest);
        QTRY_VERIFY_WITH_TIMEOUT(!capture.captureControlState().startInFlight, 4000);
        auto state = capture.captureControlState();
        QVERIFY2(state.active, qPrintable(state.health));
        QVERIFY(state.jsInput); QVERIFY(!state.liveInput);
        QCOMPARE(state.traceClosure, CANConnection::TraceClosure::Active);
        QVERIFY(worker([&] {
            api->data(6); // 0x321: filtered by the JS, recorded by the capture
            for (int i = 0; i < 4; ++i) {
                FakeApi::Record r;
                r.msg.ID = 0x7E8;
                r.msg.MSGTYPE = PCAN_MESSAGE_STANDARD;
                r.msg.LEN = 8;
                r.msg.DATA[0] = BYTE(i);
                r.stamp = {1234, 2, 0};
                api->records.push_back(r);
            }
            wakeReader();
        }));
        QTRY_COMPARE(processed(*panel) + panel->mShared->filtered.load(), quint64(10));
        QCOMPARE(processed(*panel), quint64(4));

        // The JS ends (as on a logic fault): the capture goes on and still records every frame.
        panel->stopButton->click();
        QTRY_VERIFY(!panel->isBusy());
        state = capture.captureControlState();
        QVERIFY(state.active); QVERIFY(!state.stopInFlight);
        QCOMPARE(state.traceClosure, CANConnection::TraceClosure::Active);
        QVERIFY(worker([&] { api->data(2); wakeReader(); }));
        QTRY_VERIFY_WITH_TIMEOUT(capture.captureControlState().health.contains(QStringLiteral("Received 12;")), 4000);
        QCOMPARE(processed(*panel) + panel->mShared->filtered.load(), quint64(10)); // nothing after the JS ended

        QVERIFY(capture.requestCaptureStop());
        QTRY_VERIFY_WITH_TIMEOUT(!capture.captureControlState().active && !capture.captureControlState().stopInFlight, 4000);
        state = capture.captureControlState();
        QVERIFY(state.deviceReleased); QVERIFY(!state.failed);
        QCOMPARE(state.traceClosure, CANConnection::TraceClosure::ConfirmedOff);
        const QDir session(state.directory);
        QVERIFY(!session.entryList({QStringLiteral("*.trc")}, QDir::Files).isEmpty());
        QFile sessionJson(session.filePath(QStringLiteral("session.json")));
        QVERIFY(sessionJson.open(QIODevice::ReadOnly));
        const QJsonObject meta = QJsonDocument::fromJson(sessionJson.readAll()).object();
        QCOMPARE(meta["capture_scenario"].toString(), QStringLiteral("baseline-A"));
        QCOMPARE(meta["vehicle_state"].toString(), QStringLiteral("baseline-A"));
        QVERIFY(meta["js_input"].toString().contains(QStringLiteral("never the TRC")));
        QCOMPARE(meta["final_state"].toObject()["received"].toInt(), 12); // every frame, filtered or not
        QCOMPARE(api->values[PCAN_LISTEN_ONLY], DWORD(PCAN_PARAMETER_ON)); // passive: nothing can be sent
    }

    // 【Claude Code（Opus 5.5）】Issue #4 audit item 7: sustained live input through the
    // production PCAN reader (Fake PCAN API, not a device or the native SDK): 8000 frames/s
    // for 5 s while the display is paused for 2 s and the GUI thread is blocked three times
    // for 300 ms, every frame producing an output (a run with Trace Capture, issue #4 7537201658:
    // counted, not sent); then Stop under the same load. Required: no simulation input lost, all
    // frames of the load processed, the run's Stop (logic ended, thread ended) in under 2 s, then
    // the capture's own Stop releases the device. Latency,
    // backlog, CPU and memory are measured and printed as an AFM-LOAD line, not judged.
    //
    // BLUEV8_AFM_SOAK_SECONDS (at least 60; the opt-in SoakAfm stage of tools/ci, never a normal
    // run): the same load and checks for that many seconds, the 5 s disturbance pattern at the
    // start of every minute, an AFM-SOAK sample line every 10 s (counts, waiting input, latency
    // buckets of those 10 s, CPU, private memory, and the display's frame-list rows; a run with
    // Trace Capture refreshes the list as the capture does).
    void sustainedLiveLoad()
    {
        static constexpr int Rate = 8000;
        const int soakSeconds = qMax(0, qEnvironmentVariableIntValue("BLUEV8_AFM_SOAK_SECONDS"));
        QVERIFY2(!soakSeconds || soakSeconds >= 60, "BLUEV8_AFM_SOAK_SECONDS must be at least 60");
        const qint64 LoadMs = soakSeconds ? qint64(soakSeconds) * 1000 : 5000;
        const qint64 CycleMs = soakSeconds ? 60000 : 5000, SampleMs = 10000;
        auto api = std::make_shared<FakeApi>();
        PCANBasicConnection capture("PCAN_USBBUS1", 500000, temp.filePath("pcan-load"), api);
        auto *manager = CANConManager::getInstance();
        manager->add(&capture);
        auto worker = [&](const std::function<void()> &f) { return QMetaObject::invokeMethod(&capture, f, Qt::BlockingQueuedConnection); };
        // The injector runs on the reader's thread (the Fake API is not thread-safe): it keeps
        // the frames at Rate per second of real time and signals the receive event.
        QTimer *injector = nullptr;
        std::atomic<quint64> injected{0};
        // The injector counts from the load's own clock (wall) and tops up once more at Stop,
        // so the frames injected always cover the whole load window: a last timer tick a few
        // ms before Stop must not leave the count short (CI 48027718709).
        QElapsedTimer wall, injectClock;
        quint64 injectBase = 0;
        // Kept out of the QVERIFY argument below: a preprocessor directive inside a macro
        // argument is undefined behaviour (MSVC C2121).
        auto wakeReader = [&] {
#ifdef Q_OS_WIN
            if (api->receiveEvent) SetEvent(api->receiveEvent);
#endif
        };
        auto topUp = [&] { // on the reader's thread
            const quint64 due = injectBase + quint64(injectClock.elapsed()) * Rate / 1000;
            if (due <= injected) return;
            api->data(int(due - injected));
            injected = due;
            wakeReader();
        };
        auto startInjecting = [&](bool fromLoadStart) {
            QVERIFY(worker([&] {
                injectBase = injected;
                if (fromLoadStart) injectClock = wall; else injectClock.start();
                injector = new QTimer;
                injector->setTimerType(Qt::PreciseTimer);
                QObject::connect(injector, &QTimer::timeout, injector, topUp);
                injector->start(2);
            }));
        };
        auto stopInjecting = [&](bool finalTopUp) { QVERIFY(worker([&] { if (finalTopUp) topUp(); delete injector; injector = nullptr; })); };
        auto cleanup = qScopeGuard([&] {
            if (injector) stopInjecting(false);
            QVERIFY(QTest::qWaitFor([&] { const auto s = capture.captureControlState(); return !s.startInFlight && !s.stopInFlight; }, 4000));
            manager->remove(&capture);
            capture.prepareForDestruction();
        });
        const QString script = QStringLiteral(
            "var n = 0, ticks = 0;\n"
            "function onFrame(f) { n++; sim.output(0x7E0, [f.data[0], f.data[1]]); }\n"
            "function onTick(ms) { ticks++; }\n"
            "function onStop() { sim.note('frames ' + n + ', ticks ' + ticks); }\n");
        auto *original = window->afmPanel;
        auto panel = panelWith(script, {});
        window->afmPanel = panel.get();
        auto restore = qScopeGuard([&] { window->afmPanel = original; });
        const qint64 memoryBefore = privateBytes(), cpuBefore = cpuMs();

        QVERIFY(startLive(*panel, capture));
        QVERIFY(panel->isBusy());
        QTRY_VERIFY_WITH_TIMEOUT(capture.captureControlState().active, 4000);
        wall.start();
        startInjecting(true);
        qint64 nextSample = SampleMs;
        QVector<quint64> latencyBefore(int(AfmSimShared::LatencyBoundsMs.size()) + 1, 0);
        auto sample = [&] {
            const AfmSimSummary now = panel->mShared->snapshot();
            QStringList latency;
            for (int i = 0; i < now.latency.size() && i < latencyBefore.size(); ++i) {
                latency << QString::number(now.latency[i] - latencyBefore[i]);
                latencyBefore[i] = now.latency[i];
            }
            const double memoryMB = double(privateBytes()) / 1048576.0;
            const int rows = window->model->rowCount();
            qInfo().noquote() << "AFM-SOAK" << QStringLiteral(
                "t=%1s injected=%2 live=%3 processed=%4 waiting=%5 dropped=%6 maxBacklog=%7 maxLatencyMs=%8 latency10s=[%9] "
                "ticks=%10 tickGaps=%11 outputs=%12 displayDropped=%13 cpuMs=%14 privateMB=%15 displayRows=%16")
                .arg(wall.elapsed() / 1000).arg(injected.load()).arg(now.liveFrames).arg(now.inputFrames).arg(now.unprocessed)
                .arg(now.inputDropped).arg(now.maxBacklog).arg(double(now.maxLatencyUs) / 1000.0).arg(latency.join(','))
                .arg(now.ticks).arg(now.tickGaps).arg(now.outputs).arg(capture.captureControlState().displayDropped)
                .arg(cpuMs() - cpuBefore).arg(memoryMB, 0, 'f', 1).arg(rows);
        };
        auto until = [&](qint64 ms) {
            while (wall.elapsed() < ms) {
                QTest::qWait(10);
                if (soakSeconds && wall.elapsed() >= nextSample) { sample(); nextSample += SampleMs; }
            }
        };
        for (qint64 cycle = 0; cycle < LoadMs; cycle += CycleMs) {
            until(cycle + 1000); QThread::msleep(300); // GUI busy
            until(cycle + 1500); capture.suspend(true); // display paused
            until(cycle + 2000); QThread::msleep(300);
            until(cycle + 3500); capture.suspend(false);
            until(cycle + 4000); QThread::msleep(300);
            until(qMin(cycle + CycleMs, LoadMs));
        }
        stopInjecting(true);
        const quint64 loadFrames = injected;
        QVERIFY(loadFrames >= quint64(Rate) * LoadMs / 1000);
        QElapsedTimer catchUp;
        catchUp.start();
        // inputFrames counts a frame before its onFrame runs: wait for that last call's output
        // too, or the last frame's output can still be on its way (CI 48125002796: 40039/40040).
        QTRY_VERIFY_WITH_TIMEOUT(processed(*panel) >= loadFrames && panel->mShared->snapshot().outputs >= loadFrames, 30000);
        const qint64 catchUpMs = catchUp.elapsed();
        const AfmSimSummary atLoadEnd = panel->mShared->snapshot();
        QCOMPARE(atLoadEnd.inputFrames, loadFrames); // every frame of the load, once
        QCOMPARE(atLoadEnd.liveFrames, loadFrames);
        QCOMPARE(atLoadEnd.inputDropped, quint64(0));
        QCOMPARE(atLoadEnd.outputs, loadFrames);
        QVERIFY2(!capture.captureControlState().failed, qPrintable(capture.captureControlState().health));

        startInjecting(false); // Stop while frames keep coming
        QTest::qWait(1000);
        QElapsedTimer stopClock;
        stopClock.start();
        panel->stopButton->click();
        QTRY_VERIFY_WITH_TIMEOUT(!panel->isBusy(), 10000);
        const qint64 stopMs = stopClock.elapsed();
        const qint64 wallMs = wall.elapsed(), cpuUsed = cpuMs() - cpuBefore, memoryAfter = privateBytes();
        stopInjecting(false);
        const QJsonObject stop = lastStop(*panel);
        const QJsonObject in = stop["input"].toObject(), out = stop["output"].toObject();
        QStringList measured;
        QStringList latencyBounds, latencyCounts;
        for (const int bound : AfmSimShared::LatencyBoundsMs) latencyBounds << QString::number(bound);
        qint64 latencyTotal = 0;
        for (const QJsonValue &count : in["latencyMs"]["counts"].toArray()) {
            latencyCounts << QString::number(count.toInteger());
            latencyTotal += count.toInteger();
        }
        measured << QStringLiteral("rate=%1/s load=%2ms frames=%3 catchUpMs=%4").arg(Rate).arg(LoadMs).arg(loadFrames).arg(catchUpMs)
                 << QStringLiteral("run: live=%1 processed=%2 dropped=%3 unprocessedAtStop=%4 maxBacklog=%5 maxLatencyMs=%6")
                        .arg(in["liveFrames"].toInteger()).arg(in["processed"].toInteger()).arg(in["dropped"].toInteger())
                        .arg(in["unprocessed"].toInteger()).arg(in["maxBacklog"].toInteger()).arg(in["maxLatencyMs"].toDouble())
                 << QStringLiteral("outputs=%1 ticks=%2 tickGaps=%3 displayDropped=%4 stopMs=%5")
                        .arg(out["produced"].toInteger()).arg(stop["ticks"].toInteger()).arg(stop["tickGaps"].toInteger())
                        .arg(stop["pcan"]["displayDropped"].toInteger()).arg(stopMs)
                 << QStringLiteral("latency frames per ms bucket <=[%1],over: [%2]").arg(latencyBounds.join(','), latencyCounts.join(','))
                 << QStringLiteral("cpuMs=%1 wallMs=%2 privateMemoryDeltaMB=%3").arg(cpuUsed).arg(wallMs)
                        .arg(memoryBefore < 0 ? QStringLiteral("n/a") : QString::number(double(memoryAfter - memoryBefore) / 1048576.0, 'f', 1));
        qInfo().noquote() << "AFM-LOAD" << measured.join(QStringLiteral("; "));
        QVERIFY2(stopMs < 2000, qPrintable(measured.join(QStringLiteral("; "))));
        QCOMPARE(in["dropped"].toInteger(), qint64(0));
        QCOMPARE(in["liveFrames"].toInteger(), in["processed"].toInteger() + in["unprocessed"].toInteger());
        QVERIFY(in["processed"].toInteger() >= qint64(loadFrames));
        QCOMPARE(out["produced"].toInteger(), in["processed"].toInteger());
        QCOMPARE(latencyTotal, in["processed"].toInteger()); // every delivered frame's delay is in a bucket
        QCOMPARE(out["notSent"].toInteger(), out["produced"].toInteger());
        QCOMPARE(out["sent"].toInteger(), qint64(0));
        QCOMPARE(stop["tickGaps"].toInt(), 0);
        QVERIFY(stop["pcan"]["displayDropped"].toInteger() > 0); // the paused display lost frames; the simulation did not
        QCOMPARE(stop["notes"].toArray().size(), 1);
        QCOMPARE(records(*panel).last()["event"].toString(), QStringLiteral("stop"));
        QVERIFY(capture.captureControlState().active); // the run's Stop leaves the capture running
        QVERIFY(capture.requestCaptureStop());
        QTRY_VERIFY_WITH_TIMEOUT(!capture.captureControlState().active && !capture.captureControlState().stopInFlight, 4000);
        const auto state = capture.captureControlState();
        QVERIFY(!state.active && state.deviceReleased && !state.releaseUnknown);
        QVERIFY(!api->wrongThread.load());
        QVERIFY(QMetaObject::invokeMethod(window->frameSender, [] {}, Qt::BlockingQueuedConnection));
        window->model->clearFrames();
    }

    // A PCAN session keeps its one-second health snapshots in memory, the newest 3600 (one
    // hour). That is what makes the private memory of a long live run rise. Measured here with
    // the session's own sampling code: what one snapshot costs, and that the memory stops rising
    // once the hour is full. (After sustainedLiveLoad: the memory freed here would hide its rise.)
    void healthHistoryStopsGrowing()
    {
        QTemporaryDir sessionDir;
        QVERIFY(sessionDir.isValid());
        auto state = std::make_shared<PcanHealth::State>();
        const QJsonObject metadata{{"session_id", QStringLiteral("20261207T000000000-00000000-0000-0000-0000-000000000000")}};
        PcanDiagnostics diagnostics(sessionDir.path(), metadata, state, [] { return 0; }, 1); // its thread is not started
        const int hour = 3600;
        qint64 clockMs = 100000;
        auto retain = [&](int samples) {
            for (int i = 0; i < samples; ++i, clockMs += 1000) PcanTest::retainSample(diagnostics, clockMs);
        };
        const qint64 before = privateBytes();
        retain(hour);
        const qint64 full = privateBytes();
        QCOMPARE(int(diagnostics.history().size()), hour);
        retain(3 * hour);
        const qint64 later = privateBytes();
        QCOMPARE(int(diagnostics.history().size()), hour);
        if (before < 0) QSKIP("private memory is only measured on Windows");
        qInfo().noquote() << QStringLiteral("AFM-LOAD health history: kept=%1 bytesEach=%2 firstHourMB=%3 nextThreeHoursMB=%4")
                                 .arg(hour).arg((full - before) / hour)
                                 .arg(double(full - before) / 1048576.0, 0, 'f', 1)
                                 .arg(double(later - full) / 1048576.0, 0, 'f', 1);
        // Without the bound, three more hours would add three times the first hour.
        QVERIFY2(later - full < qint64(8) * 1048576, "the health history kept growing past its bound");
    }
#endif
};

int main(int argc, char **argv)
{
    QApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
    QApplication app(argc, argv);
    TestP1Afm tests;
    return QTest::qExec(&tests, argc, argv);
}

#include "tst_afm.moc"
