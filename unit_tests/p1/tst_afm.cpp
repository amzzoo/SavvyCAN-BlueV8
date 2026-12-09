// BlueV8 issue #4: the AFM simulation module (logic package, Update/Start/Stop, Shadow and
// Bench modes, capture exclusion). Production panel, worker, QJSEngine, manager and
// MainWindow; only the CAN connections (and, in the isolation build, the PCAN SDK) are fakes.
#include "bluev8settingsdialog.h"
#include "sendsessionwindow.h"
#include <QMenu>
#include <QTabWidget>
#include <QtTest>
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
#include <QCheckBox>
#include <QRadioButton>
#include <QLabel>
#include <QPushButton>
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
#include "readinesspanel.h"
#if defined(BLUEV8_PCAN_TEST_HOOKS) || defined(BLUEV8_PCAN_ISOLATION_TESTS)
#include "connections/pcanruntime.h"
#endif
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
    // 【Claude Code（Opus 5.5）】Issue #4: a live-input session, Trace never on. It opens at once
    // unless holdStart (then completeStart() finishes it); its frames go to the sink only.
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
    bool startLiveInput(std::shared_ptr<LiveInputSink> s) override
    {
        ++liveStarts;
        if (refuseLive || !s) return false;
        sink = std::move(s);
        capture.liveInput = true;
        capture.jsInput = false;
        capture.traceClosure = TraceClosure::NotStarted;
        ++capture.startRequest;
        capture.startSucceeded = false;
        if (holdStart) capture.startInFlight = true;
        else completeStart();
        return true;
    }
    void completeStart()
    {
        capture.startInFlight = false;
        capture.active = true;
        capture.startCompleted = capture.startRequest;
        capture.startSucceeded = true;
    }
    // Accepted only between operations, like the backend. stopsLeavingUnknown: that many
    // Stops end the session with its release UNKNOWN.
    bool requestCaptureStop() override
    {
        if (capture.startInFlight || capture.stopInFlight) return false;
        ++captureStops;
        capture.active = false;
        sink.reset(); // a released session hands over nothing
        const bool unknown = stopsLeavingUnknown > 0;
        if (unknown) --stopsLeavingUnknown;
        capture.releaseUnknown = unknown;
        capture.deviceReleased = !unknown;
        if (!capture.liveInput) capture.traceClosure = TraceClosure::ConfirmedOff;
        return true;
    }
    // The live session's frames, as its reader thread would hand them over.
    void offer(const QVector<CommFrame> &frames)
    {
        if (const auto s = sink)
            for (const CommFrame &f : frames) s->offer(f);
    }
    QVector<CommFrame> sentFrames()
    {
        QMutexLocker lock(&sentMutex);
        return sent;
    }
    CaptureControlState capture;
    std::shared_ptr<LiveInputSink> sink;
    std::atomic<int> sends{0};
    int captureStarts = 0, liveStarts = 0, captureStops = 0, stopsLeavingUnknown = 0, jsCaptureStarts = 0;
    bool refuseJsCapture = false;
    bool refuseLive = false, holdStart = false;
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
    QTemporaryDir temp;
    MainWindow *window = nullptr;
    bool sendFramesCheckedAtStart = false; // the "Send frames" default, before initTestCase unchecks it
    int dirNumber = 0;
    int fetches = 0;
    QByteArray nextPackage;
    QString nextError;
    bool holdFetch = false; // downloads stay open until the test answers heldFetches
    QList<std::function<void(const QByteArray &, const QString &)>> heldFetches;

    using Input = AfmSimPanel::Input;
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
    // A panel with the script installed through the Update button and the input chosen.
    std::unique_ptr<AfmSimPanel> panelWith(const QString &script, QVector<CommFrame> offline = {},
                                           Input input = Input::Replay,
                                           const std::function<void(AfmSimPanel::Config &)> &tweak = {})
    {
        AfmSimPanel::Config c = config(std::move(offline));
        if (tweak) tweak(c);
        auto panel = std::make_unique<AfmSimPanel>(c);
        panel->inputBox->setCurrentIndex(int(input));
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
        // Replay, outputs queued (as for sending) so every one of them can be compared.
        QMetaObject::invokeMethod(worker, [worker, script, input] { worker->begin(script, input, false, true); });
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
    // readiness panel's Change... opens the same window on its Capture page.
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

    void bluev8SettingsEntries() {
        QStringList file;
        for (QAction *action : window->findChild<QMenu *>("menuFile")->actions()) file << action->text();
        QVERIFY2(file.contains(QString::fromUtf8("BlueV8 Settings…")), qPrintable(file.join(", ")));
        QVERIFY2(!file.join(' ').contains("R2 Upload Settings"), qPrintable(file.join(", ")));
        QVERIFY(file.contains("Preferences") && file.contains("GitHub Account..."));
        QVERIFY(!window->findChild<BlueV8SettingsDialog *>());
        window->findChild<QAction *>("actionBlueV8Settings")->trigger();
        auto *shown = window->findChild<BlueV8SettingsDialog *>();
        QVERIFY(shown && shown->isVisible());
        auto *pages = shown->findChild<QTabWidget *>("settingsPages");
        QCOMPARE(pages->currentIndex(), 0);
        emit window->readinessPanel->captureFolderSettingsRequested();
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
        QTest::newRow("too-large") << 10 << "too large";
        QTest::newRow("empty") << 11 << "empty package";
    }
    void packageRejections()
    {
        QFETCH(int, kind);
        QFETCH(QString, expected);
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
        }
        if (kind < 8 || kind == 9) data = packageBytes(object);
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
            {{}, "network unreachable", "Update failed: network unreachable"}};
        for (const Case &c : rejected) {
            const QString status = update(c.data, c.error);
            QVERIFY2(status.contains(c.expected), qPrintable(status));
            QVERIFY2(status.contains("keeping v1.0.0"), qPrintable(status));
            QVERIFY(panel.versionLabel->text().contains("v1.0.0")); // the previous version stays
        }
        QVERIFY(update(package("1.0.1", EchoScript + "// newer")).contains("Installed AFM logic v1.0.1"));
        int installs = 0, rejections = 0;
        for (const QJsonObject &record : records(panel)) {
            QCOMPARE(record["event"].toString(), QStringLiteral("update"));
            installs += record["result"].toString() == "installed";
            rejections += record["result"].toString() == "rejected";
        }
        QCOMPARE(installs, 2);
        QCOMPARE(rejections, 6);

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
        QVERIFY(panel->modeLabel->text().contains("BENCH (offline)"));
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
    // default (it was a fixed 10 ms), at least 0.1 ms. The same 100 frames (0..99 ms) give 9 ticks
    // at 10 ms, 99 at 1 ms and 990 at 0.1 ms, each tick with its own time; the start record says
    // which period the run used.
    void onTickPeriodIsASetting()
    {
        QCOMPARE(AfmRunSettings().tickUs, 1000);
        AfmRunSettings low; low.tickUs = 99;
        QCOMPARE(low.clamped().tickUs, 100);
        QCOMPARE(AfmSimShared(16, 16, 1, 1, 50).tickUs(), qint64(100)); // the engine never ticks faster
        QCOMPARE(AfmSimShared(16).tickUs(), qint64(1000));
        const QString script = QStringLiteral(
            "var ticks = 0, first = -1, last = -1;\n"
            "function onFrame(f) {}\n"
            "function onTick(ms) { if (first < 0) first = ms; last = ms; ticks++; }\n"
            "function onStop() { sim.note('ticks=' + ticks + ' first=' + first + ' last=' + last); }\n");
        const struct { int tickUs; int ticks; const char *note; } cases[] = {
            {10000, 9, "ticks=9 first=10 last=90"}, {1000, 99, "ticks=99 first=1 last=99"},
            {100, 990, "ticks=990 first=0.1 last=99"}};
        for (const auto &k : cases) {
            auto panel = panelWith(script, frames(100), Input::Replay, [&](AfmSimPanel::Config &c) { c.run.tickUs = k.tickUs; });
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
                                   frames(2), Input::Replay, noLimit);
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
            auto panel = panelWith(QStringLiteral("function onFrame(f) { for (;;) {} }"), frames(1), Input::Replay, noLimit);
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

    void shadowModeNeverSends()
    {
        auto *manager = CANConManager::getInstance();
        FakeConnection vehicle(QStringLiteral("gvret"), CANCon::GVRET_SERIAL);
        manager->add(&vehicle);
        auto cleanup = qScopeGuard([&] { manager->remove(&vehicle); });
        auto panel = panelWith(EchoScript, frames(5), Input::Live);
        QVERIFY(panel->modeLabel->text().startsWith("SHADOW ONLY"));
        panel->startButton->click();
        QVERIFY(panel->isBusy());
        QVector<CommFrame> live = frames(3, 10);
        emit manager->framesReceived(&vehicle, live);
        QTRY_COMPARE(processed(*panel), quint64(3));
        // Shadow outputs are counted on the simulation thread, never queued for the GUI.
        QTest::qWait(100);
        QVERIFY(panel->mShared->takeOutputs().isEmpty());
        panel->stopButton->click();
        QTRY_VERIFY(!panel->isBusy());
        QCOMPARE(vehicle.sends.load(), 0);
        const QJsonObject stop = lastStop(*panel);
        QCOMPARE(stop["mode"].toString(), QStringLiteral("shadow"));
        QCOMPARE(stop["output"]["produced"].toInt(), 3);
        QCOMPARE(stop["output"]["sent"].toInt(), 0);
        QCOMPARE(stop["output"]["notSent"].toInt(), 3);
        QCOMPARE(stop["output"]["queueDropped"].toInt(), 0);
        QCOMPARE(stop["input"]["loadedFrames"].toInt(), 0); // the loaded list is not live input
        QCOMPARE(stop["input"]["liveFrames"].toInt(), 3);
        QVERIFY(stop["input"]["verdict"].toString().startsWith("UNKNOWN"));
    }

    void benchVirtualSendsAndIgnoresEcho()
    {
        auto *manager = CANConManager::getInstance();
        FakeConnection bench(QStringLiteral("virtualcan"), CANCon::SERIALBUS);
        manager->add(&bench);
        auto cleanup = qScopeGuard([&] { manager->remove(&bench); });
        auto panel = panelWith(EchoScript, frames(5), Input::Live);
        QVERIFY(panel->modeLabel->text().startsWith("BENCH: Qt virtualcan only"));
        panel->startButton->click();
        QTest::qWait(100);
        QCOMPARE(bench.sends.load(), 0); // the loaded frames are not live input
        QVector<CommFrame> live = frames(3, 10);
        emit manager->framesReceived(&bench, live);
        QTRY_COMPARE(bench.sends.load(), 3);
        QTest::qWait(300); // the manager hands back the Tx echoes; they are not input
        QCOMPARE(processed(*panel), quint64(3));
        // Exactly what the logic asked for, once each, in order: nothing of the input is forwarded.
        const QVector<CommFrame> sent = bench.sentFrames();
        QCOMPARE(sent.size(), 3);
        for (int i = 0; i < 3; ++i) {
            QCOMPARE(sent[i].frameId(), quint32(0x100 + ((10 + i) & 0xF)));
            QCOMPARE(sent[i].payload(), QByteArray(1, char(10 + i)));
        }
        panel->stopButton->click();
        QTRY_VERIFY(!panel->isBusy());
        const QJsonObject stop = lastStop(*panel);
        QCOMPARE(stop["mode"].toString(), QStringLiteral("bench-virtualcan"));
        QCOMPARE(stop["output"]["produced"].toInt(), 3);
        QCOMPARE(stop["output"]["sent"].toInt(), 3);
        QCOMPARE(stop["output"]["notSent"].toInt(), 0);
        QCOMPARE(stop["input"]["liveFrames"].toInt(), 3);
    }

    void benchVirtualPluginRoundTrip()
    {
        QString error;
        std::unique_ptr<QCanBusDevice> peer(QCanBus::instance()->createDevice("virtualcan", "can1", &error));
        QVERIFY2(peer, qPrintable(error));
        QVERIFY2(peer->connectDevice(), qPrintable(peer->errorString()));
        QTRY_COMPARE(peer->state(), QCanBusDevice::ConnectedState);

        SerialBusConnection bus("can1", "virtualcan", 500000, 0, false, false, true);
        auto *manager = CANConManager::getInstance();
        manager->add(&bus);
        const auto cleanup = qScopeGuard([&] { manager->remove(&bus); });
        bus.start();
        QTRY_COMPARE(bus.getStatus(), CANCon::CONNECTED);

        auto panel = panelWith(EchoScript, frames(5), Input::Live);
        panel->startButton->click();
        QVERIFY(panel->modeLabel->text().startsWith("BENCH: Qt virtualcan only"));
        QVERIFY(!panel->activeBenchBox->isEnabled());
        const QCanBusFrame input(0x321, QByteArray(1, char(0x02)));
        QVERIFY(peer->writeFrame(input));
        QTRY_COMPARE(peer->framesAvailable(), 1);
        const QCanBusFrame output = peer->readFrame();
        QCOMPARE(output.frameId(), quint32(0x102));
        QCOMPARE(output.payload(), input.payload());

        panel->stopButton->click();
        QTRY_VERIFY(!panel->isBusy());
        QVERIFY(peer->writeFrame(input));
        QTest::qWait(200);
        QCOMPARE(peer->framesAvailable(), 0);
        QCOMPARE(lastStop(*panel)["output"]["sent"].toInt(), 1);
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
        FakeConnection bench(QStringLiteral("virtualcan"), CANCon::SERIALBUS);
        FakeConnection vehicle(QStringLiteral("gvret"), CANCon::GVRET_SERIAL);
        manager->add(&bench);
        auto cleanup = qScopeGuard([&] { manager->remove(&vehicle); manager->remove(&bench); });
        auto panel = panelWith(EchoScript, frames(2)); // replay: outputs still go to the virtual bus
        panel->startButton->click();
        QTRY_COMPARE(bench.sends.load(), 2);
        if (addVehicle) manager->add(&vehicle);
        else bench.setConnected(false);
        QTRY_VERIFY(!panel->isBusy());
        QVector<CommFrame> live = frames(3, 10);
        emit manager->framesReceived(&bench, live);
        QTest::qWait(150);
        QCOMPARE(bench.sends.load(), 2);
        QCOMPARE(vehicle.sends.load(), 0);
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
        QTest::newRow("live-refused") << 13 << "live-input session was refused";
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
        case 13: capture.refuseLive = true; break;
        }
        capture.setConnected(false); // a passive capture backend is judged by its capture state only
        manager->add(&capture);
        manager->add(&other);
        auto cleanup = qScopeGuard([&] { manager->remove(&other); manager->remove(&capture); });
        auto panel = panelWith(EchoScript, {}, Input::Live);
        QVERIFY(panel->modeLabel->text().contains("PCAN live input: Start opens a listen-only session with Trace OFF"));
        panel->startButton->click();
        if (expected.isEmpty()) {
            // Start opened the backend's live-input session; Stop released it.
            QVERIFY(panel->isBusy());
            QCOMPARE(capture.liveStarts, 1);
            QVERIFY(capture.capture.active && capture.capture.liveInput);
            QVERIFY(records(*panel).last()["pcanLiveInput"].toString().contains("Trace OFF"));
            panel->stopButton->click();
            QTRY_VERIFY(!panel->isBusy());
            QCOMPARE(capture.captureStops, 1);
            QVERIFY(!capture.capture.active);
            const QJsonObject stop = lastStop(*panel);
            QCOMPARE(stop["mode"].toString(), QStringLiteral("shadow"));
            QVERIFY(stop["pcan"]["countersAvailable"].toBool());
            QCOMPARE(stop["pcan"]["startRequest"].toInteger(), qint64(capture.capture.startRequest));
            QCOMPARE(records(*panel).last()["event"].toString(), QStringLiteral("pcan-release"));
            QCOMPARE(records(*panel).last()["result"].toString(), QStringLiteral("confirmed"));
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

    // 【Claude Code（Opus 5.5）】Issue #4 plan 2: the run stops when its live-input session
    // fails to start, ends on a device fault, or is taken over; the record says why.
    void liveInputEndStopsTheRun_data()
    {
        QTest::addColumn<int>("kind");
        QTest::addColumn<QString>("reason");
        QTest::addColumn<QString>("verdict");
        QTest::newRow("start-failed") << 0 << "did not start" << "UNKNOWN: PCAN live input did not start";
        QTest::newRow("device-fault") << 1 << "live input ended" << "UNKNOWN: PCAN reported errors";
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
        FakeConnection pcan(QStringLiteral("capture"), CANCon::NONE);
        pcan.capture.supported = true;
        manager->add(&pcan);
        auto cleanup = qScopeGuard([&] { manager->remove(&pcan); });
        auto panel = panelWith(EchoScript, frames(2), Input::Live);
        panel->startButton->click();
        QVERIFY(panel->isBusy());
        pcan.offer(frames(2, 40));
        QTRY_COMPARE(processed(*panel), quint64(2)); // all input in: the verdict is about PCAN only
        auto &s = pcan.capture;
        switch (kind) {
        case 0: s.active = false; s.startSucceeded = false; break;
        case 1: s.active = false; s.failed = true; break;
        case 2: s.startCompleted = ++s.startRequest; s.liveInput = false; break; // a capture took the device
        case 3: s.displayDropped = 5; break;
        }
        if (kind == 3) panel->stopButton->click();
        QTRY_VERIFY(!panel->isBusy());
        const QJsonObject stop = lastStop(*panel);
        if (!reason.isEmpty()) QVERIFY2(stop["reason"].toString().contains(reason), qPrintable(stop["reason"].toString()));
        if (kind == 3) QCOMPARE(stop["pcan"]["displayDropped"].toInt(), 5);
        QCOMPARE(stop["input"]["loadedFrames"].toInt(), 0);
        QVERIFY2(stop["input"]["verdict"].toString().startsWith(verdict), qPrintable(stop["input"]["verdict"].toString()));
        // The run never stops a session that is not its own, and ends its own one.
        QCOMPARE(pcan.captureStops, kind == 3 ? 1 : 0);
        QCOMPARE(pcan.sends.load(), 0);
    }

    // 【Claude Code（Opus 5.5）】Issue #4 audit P0-2: a run has one input. Live takes only the
    // frames received during that run (never the loaded list, never an earlier run's); replay
    // takes only the loaded list as it is at Start (never live frames). Both hold over Stop
    // and a new Start.
    void liveAndReplayNeverMix()
    {
        auto *manager = CANConManager::getInstance();
        {
            auto panel = panelWith(SumScript, frames(20), Input::Live);
            panel->startButton->click();
            QVERIFY(!panel->isBusy());
            QVERIFY2(panel->statusLabel->text().contains("live input needs a connection"), qPrintable(panel->statusLabel->text()));
        }
        FakeConnection vehicle(QStringLiteral("gvret"), CANCon::GVRET_SERIAL);
        manager->add(&vehicle);
        auto cleanup = qScopeGuard([&] { manager->remove(&vehicle); });
        auto panel = panelWith(SumScript, frames(20), Input::Live);
        for (int cycle = 0; cycle < 2; ++cycle) {
            panel->startButton->click();
            QVERIFY(panel->isBusy());
            QVERIFY(!panel->inputBox->isEnabled());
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
        }
        panel->inputBox->setCurrentIndex(int(Input::Replay));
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
        auto *manager = CANConManager::getInstance();
        FakeConnection pcan(QStringLiteral("capture"), CANCon::NONE);
        pcan.capture.supported = true;
        manager->add(&pcan);
        auto cleanup = qScopeGuard([&] { manager->remove(&pcan); });
        auto panel = panelWith(script, {}, Input::Live);
        panel->startButton->click();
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

    // 【Claude Code（Opus 5.5）】Issue #4 7516969432 item 2: passive Shadow live input with an
    // onFrameFilter: every live frame is received and counted (liveFrames); only the
    // matching ones reach onFrame; outputs follow only those; nothing is sent.
    void onFrameFilterShadowLiveInput()
    {
        auto *manager = CANConManager::getInstance();
        FakeConnection vehicle(QStringLiteral("gvret"), CANCon::GVRET_SERIAL);
        manager->add(&vehicle);
        auto cleanup = qScopeGuard([&] { manager->remove(&vehicle); });
        auto panel = panelWith(QStringLiteral("var onFrameFilter = {mode: 'EXCLUDE', rules: [{id: ['0x123', '0x7Ex']}]};\n") + EchoScript,
                               {}, Input::Live);
        QVERIFY(panel->modeLabel->text().startsWith("SHADOW ONLY"));
        panel->startButton->click();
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
        QCOMPARE(vehicle.sends.load(), 0);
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

    // 【Claude Code（Opus 5.5）】Issue #4 audit P0-4: Bench virtualcan sends exactly what the
    // logic asked for, through a bounded queue. With the GUI busy the queue keeps what fits and
    // counts the rest; what is left at Stop is counted as not sent. Nothing is lost silently:
    // produced = sent + sendFailed + notSent + queueDropped.
    void outputQueueIsBoundedAndCounted()
    {
        auto *manager = CANConManager::getInstance();
        FakeConnection bench(QStringLiteral("virtualcan"), CANCon::SERIALBUS);
        manager->add(&bench);
        auto cleanup = qScopeGuard([&] { manager->remove(&bench); });
        auto panel = panelWith(EchoScript, {}, Input::Live, [](AfmSimPanel::Config &c) { c.run.outputQueue = 16; });
        panel->startButton->click();
        QVERIFY(panel->isBusy());
        QTest::qWait(50);
        auto busyUntil = [&](quint64 count) { // the GUI thread does not run its event loop meanwhile
            QElapsedTimer t;
            t.start();
            while (processed(*panel) < count && t.elapsed() < 5000) QThread::msleep(5);
            QThread::msleep(50);
        };
        QVector<CommFrame> live = frames(100);
        emit manager->framesReceived(&bench, live);
        busyUntil(100);
        QCOMPARE(processed(*panel), quint64(100));
        QTRY_COMPARE(bench.sends.load(), 16); // the GUI sends what the queue kept
        QTest::qWait(100);
        QCOMPARE(bench.sends.load(), 16);
        const QVector<CommFrame> sent = bench.sentFrames();
        for (int i = 0; i < 16; ++i) {
            QCOMPARE(sent[i].frameId(), quint32(0x100 + (i & 0xF)));
            QCOMPARE(sent[i].payload(), QByteArray(1, char(i)));
        }
        live = frames(10, 100);
        emit manager->framesReceived(&bench, live);
        busyUntil(110);
        panel->stopButton->click(); // before the GUI took the last 10: they are not sent
        QTRY_VERIFY(!panel->isBusy());
        QCOMPARE(bench.sends.load(), 16);
        const QJsonObject out = lastStop(*panel)["output"].toObject();
        QCOMPARE(out["produced"].toInt(), 110);
        QCOMPARE(out["queueDropped"].toInt(), 84);
        QCOMPARE(out["sent"].toInt(), 16);
        QCOMPARE(out["notSent"].toInt(), 10);
        QCOMPARE(out["sendFailed"].toInt(), 0);
        QCOMPARE(out["overflow"].toInt(), 0);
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
        auto *manager = CANConManager::getInstance();
        FakeConnection bench(QStringLiteral("virtualcan"), CANCon::SERIALBUS);
        manager->add(&bench);
        auto cleanup = qScopeGuard([&] { manager->remove(&bench); });
        auto panel = panelWith(script, {}, Input::Live);
        auto feed = [&](qint64 ms) { // value 3500 (above the threshold) every 20 ms
            QElapsedTimer t;
            t.start();
            while (t.elapsed() < ms) {
                CommFrame f;
                f.setFrameId(0x100);
                f.setReceived(true);
                f.setPayload(QByteArray("\x0D\xAC", 2));
                QVector<CommFrame> one{f};
                emit manager->framesReceived(&bench, one);
                QTest::qWait(20);
            }
        };
        panel->startButton->click();
        QVERIFY(panel->isBusy());
        feed(300);
        QTRY_COMPARE(bench.sends.load(), 1); // ACTIVE after the 100 ms hold
        QCOMPARE(bench.sentFrames()[0].payload(), QByteArray("\x01\x0D\xAC", 3));
        QElapsedTimer silence;
        silence.start();
        QTRY_COMPARE_WITH_TIMEOUT(bench.sends.load(), 2, 3000); // no frame at all: the clock finds it
        QVERIFY2(silence.elapsed() >= 400, qPrintable(QString::number(silence.elapsed())));
        QCOMPARE(bench.sentFrames()[1].payload(), QByteArray("\x00\xFF\xFF", 3)); // IDLE: input stale
        QTest::qWait(300);
        QCOMPARE(bench.sends.load(), 2); // still silent: nothing decided on the old value
        feed(200);
        QTRY_COMPARE(bench.sends.load(), 3); // input resumed: the hold restarted, ACTIVE again
        // Backlog: the simulation thread is busy 700 ms (over the 500 ms timeout) while frames
        // keep arriving every 20 ms. They are worked off in arrival order: no false silence.
        QMetaObject::invokeMethod(panel->mWorker, [] { QThread::msleep(700); }, Qt::QueuedConnection);
        feed(700);
        QTest::qWait(150);
        QCOMPARE(bench.sends.load(), 3);
        panel->stopButton->click();
        QTRY_VERIFY(!panel->isBusy());
        const quint64 ticks = panel->mShared->ticks.load();
        QTest::qWait(100);
        QCOMPARE(panel->mShared->ticks.load(), ticks); // nothing ticks after Stop
        const QJsonObject stop = lastStop(*panel);
        QCOMPARE(stop["insufficient"].toArray(), QJsonArray({"input 0x100 missing for more than 500 ms"}));
        QCOMPARE(stop["output"]["sent"].toInt(), 3);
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
        FakeConnection bench(QStringLiteral("virtualcan"), CANCon::SERIALBUS);
        manager->add(&bench);
        auto cleanup = qScopeGuard([&] { manager->remove(&bench); });
        const QString script = QStringLiteral(
            "var lastTick = -1, n = 0, back = 0;\n"
            "function onTick(ms) { lastTick = ms; }\n"
            "function onFrame(f) { n++; if (f.t / 1000 < lastTick) back++; }\n"
            "function onStop() { sim.note('frames ' + n + ', older than a tick ' + back); }\n");
        auto panel = panelWith(script, {}, Input::Live);
        panel->startButton->click();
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

    // 【Claude Code（Opus 5.5）】Issue #4 quality pass: the start record cannot be written after
    // the PCAN live-input session was accepted. The run does not start; the session is released
    // once the backend accepts Stop (not while its Start is in flight), and Start stays refused
    // until then. Nothing the aborted session hands over reaches a later run.
    void startRecordFailureReleasesTheSession()
    {
        auto *manager = CANConManager::getInstance();
        FakeConnection pcan(QStringLiteral("capture"), CANCon::NONE);
        pcan.capture.supported = true;
        pcan.holdStart = true;
        manager->add(&pcan);
        auto cleanup = qScopeGuard([&] { manager->remove(&pcan); });
        auto panel = panelWith(EchoScript, {}, Input::Live);
        const QString path = panel->recordPath();
        QVERIFY(QFile::remove(path));
        QVERIFY(QDir().mkpath(path)); // a folder in its place: the record cannot be opened
        panel->startButton->click();
        QVERIFY2(panel->statusLabel->text().contains("record cannot be written"), qPrintable(panel->statusLabel->text()));
        QVERIFY(!panel->isBusy());
        QCOMPARE(pcan.liveStarts, 1);
        QVERIFY(pcan.capture.startInFlight);
        pcan.offer(frames(5)); // handed to the aborted run, which takes nothing
        QVERIFY(QDir().rmdir(path));
        panel->startSending();
        QVERIFY2(panel->statusLabel->text().contains("still being released"), qPrintable(panel->statusLabel->text()));
        QCOMPARE(pcan.liveStarts, 1);
        QTest::qWait(200);
        QCOMPARE(pcan.captureStops, 0); // Stop is not accepted while Start is in flight
        pcan.completeStart();
        QTRY_COMPARE(pcan.captureStops, 1); // requested again by watch() once it is accepted
        QVERIFY(!pcan.capture.active && pcan.capture.deviceReleased && !pcan.sink);
        pcan.holdStart = false;
        panel->startButton->click(); // the next run starts normally
        QVERIFY(panel->isBusy());
        QCOMPARE(pcan.liveStarts, 2);
        pcan.offer(frames(3));
        QTRY_COMPARE(processed(*panel), quint64(3));
        panel->stopButton->click();
        QTRY_VERIFY(!panel->isBusy());
        QStringList events;
        for (const QJsonObject &record : records(*panel)) events << record["event"].toString();
        QCOMPARE(events, QStringList({"start", "stop", "pcan-release"})); // no record of a run that did not start
        QCOMPARE(lastStop(*panel)["input"]["liveFrames"].toInteger(), qint64(3));
    }

    // 【Claude Code（Opus 5.5）】Issue #4 audit P1-6: the run ends only when the logic has
    // stopped, the thread has ended and its PCAN session is confirmed released. Until then it
    // stays busy and Start stays refused; an UNKNOWN release is retried (Stop again).
    void stopWaitsForPcanRelease_data()
    {
        QTest::addColumn<int>("kind");
        QTest::newRow("start-in-flight") << 0;
        QTest::newRow("release-unknown") << 1;
    }
    void stopWaitsForPcanRelease()
    {
        QFETCH(int, kind);
        auto *manager = CANConManager::getInstance();
        FakeConnection pcan(QStringLiteral("capture"), CANCon::NONE);
        pcan.capture.supported = true;
        pcan.holdStart = kind == 0;
        pcan.stopsLeavingUnknown = kind == 1 ? 2 : 0;
        manager->add(&pcan);
        auto cleanup = qScopeGuard([&] { manager->remove(&pcan); });
        auto panel = panelWith(EchoScript, {}, Input::Live);
        panel->startButton->click();
        QVERIFY(panel->isBusy());
        if (kind == 0) QVERIFY(pcan.capture.startInFlight);
        else QTRY_VERIFY(pcan.capture.active);
        panel->stopButton->click();
        const QString waiting = kind == 0 ? "waiting for the device release" : "PCAN release UNKNOWN";
        QTRY_VERIFY2(panel->statusLabel->text().contains(waiting), qPrintable(panel->statusLabel->text()));
        QVERIFY(panel->isBusy());
        QVERIFY(!panel->startButton->isEnabled());
        QVERIFY(!panel->stopButton->isEnabled());
        QVERIFY(!panel->mThread); // the logic and its thread have ended: only the release is open
        QCOMPARE(lastStop(*panel)["reason"].toString(), QStringLiteral("stopped by the user"));
        panel->startSending(); // refused while the release is open
        QVERIFY(panel->statusLabel->text().contains(waiting));
        QCOMPARE(pcan.liveStarts, 1);
        if (kind == 0) {
            QTest::qWait(200);
            QCOMPARE(pcan.captureStops, 0); // Stop is not accepted while Start is in flight
            pcan.completeStart();
        }
        QTRY_VERIFY_WITH_TIMEOUT(!panel->isBusy(), 5000);
        QCOMPARE(pcan.captureStops, kind == 0 ? 1 : 3); // retried until confirmed
        QVERIFY(!pcan.capture.active && !pcan.capture.releaseUnknown);
        QVERIFY(panel->statusLabel->text().contains("PCAN live input released: confirmed"));
        const QJsonObject release = records(*panel).last();
        QCOMPARE(release["event"].toString(), QStringLiteral("pcan-release"));
        QCOMPARE(release["result"].toString(), QStringLiteral("confirmed"));
        QCOMPARE(release["startRequest"].toInteger(), qint64(pcan.capture.startRequest));
        panel->startButton->click(); // and the next run starts normally
        QVERIFY(panel->isBusy());
        if (kind == 0) pcan.completeStart();
        panel->stopButton->click();
        QTRY_VERIFY_WITH_TIMEOUT(!panel->isBusy(), 5000);
    }

    // 【Claude Code（Opus 5.5）】Issue #4 audit P1-6: a simulation thread that does not end in
    // time is kept and watched, never dropped as Idle; the run ends once it has ended.
    void stuckThreadIsNotIdle()
    {
        auto panel = panelWith(EchoScript, frames(3), Input::Replay, [](AfmSimPanel::Config &c) { c.run.threadEndMs = 50; });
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
        auto panel = panelWith(EchoScript, frames(5), Input::Replay, [](AfmSimPanel::Config &c) { c.run.threadEndMs = 50; });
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
        auto panel = panelWith(EchoScript, frames(5), Input::Replay, [](AfmSimPanel::Config &c) { c.run.threadEndMs = 50; });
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
        QCOMPARE(d.benchWriteTimeoutMs, AfmSimPanel::Config().pcanWriteTimeoutMs);
        QCOMPARE(AfmSimPanel::Config().run.callLimitMs, 250); // a Config of its own: the defaults, as given
        QVERIFY(!AfmSimPanel::Config().loadRun);
        AfmRunSettings low; low.callLimitMs = -1; low.threadEndMs = 0; low.inputQueue = 10; low.outputQueue = 0;
        low.downloadIdleS = 0; low.downloadDeadlineS = -5;
        const auto l = low.clamped();
        QCOMPARE(l.callLimitMs, 0); QCOMPARE(l.threadEndMs, 100); QCOMPARE(l.inputQueue, 1000);
        QCOMPARE(l.outputQueue, 16); QCOMPARE(l.downloadIdleS, 1); QCOMPARE(l.downloadDeadlineS, 1);
        AfmRunSettings high; high.callLimitMs = 1000; high.threadEndMs = 99999; high.inputQueue = 1 << 30;
        high.outputQueue = 1000000; high.downloadIdleS = 600; high.downloadDeadlineS = 3600;
        const auto h = high.clamped();
        // Issue #4 7535146172: no upper limits.
        QCOMPARE(h.callLimitMs, 1000); QCOMPARE(h.threadEndMs, 99999); QCOMPARE(h.inputQueue, 1 << 30);
        QCOMPARE(h.outputQueue, 1000000); QCOMPARE(h.downloadIdleS, 600); QCOMPARE(h.downloadDeadlineS, 3600);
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

        // The run uses them: an output queue of 16 keeps 16 of 100 outputs (as in
        // outputQueueIsBoundedAndCounted, there set in the Config), the rest is counted as dropped.
        auto *manager = CANConManager::getInstance();
        FakeConnection bench(QStringLiteral("virtualcan"), CANCon::SERIALBUS);
        manager->add(&bench);
        auto cleanup = qScopeGuard([&] { manager->remove(&bench); });
        auto panel = panelWith(EchoScript, {}, Input::Live, [](AfmSimPanel::Config &c) { c.loadRun = &AfmRunSettings::load; });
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
        QTest::qWait(50);
        QVector<CommFrame> live = frames(100);
        emit manager->framesReceived(&bench, live);
        QElapsedTimer t; // the GUI thread does not run its event loop meanwhile
        t.start();
        while (processed(*panel) < 100 && t.elapsed() < 5000) QThread::msleep(5);
        QThread::msleep(50);
        QCOMPARE(processed(*panel), quint64(100));
        QTRY_COMPARE(bench.sends.load(), 16);
        QTest::qWait(100);
        QCOMPARE(bench.sends.load(), 16);
        panel->stopButton->click();
        QTRY_VERIFY(!panel->isBusy());
        const QJsonObject out = lastStop(*panel)["output"].toObject();
        QCOMPARE(out["queueDropped"].toInt(), 84);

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
        auto panel = panelWith(EchoScript, frames(3), Input::Live);
        panel->withCaptureBox->setChecked(false); // capture only: this test is the exclusion path
        window->afmPanel = panel.get();
        auto restore = qScopeGuard([&] { window->afmPanel = original; });
        QVERIFY(QMetaObject::invokeMethod(window->frameSender, [] {}, Qt::BlockingQueuedConnection));
        window->model->clearFrames();
        window->ui->cbCaptureScenario->setCurrentIndex(0);
        const QString scenario = window->ui->cbCaptureScenario->currentText();
        QTRY_VERIFY(window->ui->btnTraceCapture->isEnabled());

        emit window->ui->btnTraceCapture->clicked();
        QVERIFY(window->readinessPanel->checking());
        panel->startButton->click();
        QTRY_VERIFY(!window->readinessPanel->checking());
        QCOMPARE(capture.captureStarts, 0); // the preflight callback rechecks AFM ownership
        QVERIFY(panel->isBusy());
        QCOMPARE(capture.liveStarts, 1); // the run owns the backend's live-input session
        QTRY_VERIFY(!window->ui->btnTraceCapture->isEnabled());
        QTRY_COMPARE(window->ui->btnTraceCapture->text(), QStringLiteral("Send Logic Live Input"));
        QVERIFY(window->ui->lblTraceCaptureStatus->text().contains(QStringLiteral("Send Logic running")));
        QVERIFY(window->ui->lblTraceCaptureStatus->text().contains(QStringLiteral("no TRC recorded")));
        QCOMPARE(window->ui->cbCaptureScenario->currentText(), scenario); // not replaced by the session
        emit window->ui->btnTraceCapture->clicked(); // the click handler refuses on its own as well
        QCOMPARE(capture.captureStarts, 0);
        QCOMPARE(capture.captureStops, 0); // nor does it end the simulation's session
        QVERIFY(capture.capture.active);
        QVector<CommFrame> live = frames(4, 20);
        emit manager->framesReceived(&capture, live); // its display copy: not simulation input
        capture.offer(live);                          // the session's sink: the simulation input
        QTRY_COMPARE(processed(*panel), quint64(4));
        QTest::qWait(100);
        QCOMPARE(processed(*panel), quint64(4));
        QCOMPARE(window->model->rowCount(), 0); // the frame list is not refreshed during a run
        QVERIFY(window->model->getListReference()->isEmpty());
        panel->stopButton->click();
        QTRY_VERIFY(!panel->isBusy());
        QCOMPARE(capture.captureStops, 1);
        QVERIFY(!capture.capture.active);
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
        auto panel = panelWith(EchoScript, frames(3), Input::Live);
        window->afmPanel = panel.get();
        auto restore = qScopeGuard([&] { window->afmPanel = original; });
        QVERIFY(panel->withCaptureBox->isChecked());
        QVERIFY(QMetaObject::invokeMethod(window->frameSender, [] {}, Qt::BlockingQueuedConnection));
        window->model->clearFrames();
        window->ui->cbCaptureScenario->setCurrentIndex(0);
        QTRY_VERIFY(window->ui->btnTraceCapture->isEnabled());

        QTest::mouseClick(window->ui->btnTraceCapture, Qt::LeftButton);
        QTRY_COMPARE(capture.jsCaptureStarts, 1);
        QCOMPARE(capture.captureStarts, 1); // a normal capture: Trace ON
        QCOMPARE(capture.liveStarts, 0);    // no Trace-off live session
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
        auto panel = panelWith(EchoScript, frames(3), Input::Live);
        for (QWidget *hidden : std::initializer_list<QWidget *>{panel->modeLabel, panel->inputBox, panel->activeBenchBox,
                                                                panel->withCaptureBox, panel->startButton, panel->stopButton})
            QVERIFY2(hidden->isHidden(), qPrintable(hidden->metaObject()->className()));
        for (QWidget *shown : std::initializer_list<QWidget *>{panel->versionLabel, panel->updateButton, panel->statusLabel})
            QVERIFY(!shown->isHidden());
        window->afmPanel = panel.get();
        auto restore = qScopeGuard([&] { window->afmPanel = original; });
        window->ui->cbCaptureScenario->setCurrentIndex(0);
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
        auto dev = panelWith(EchoScript, {}, Input::Live, [](AfmSimPanel::Config &c) { c.developerControls = true; });
        for (QWidget *w : std::initializer_list<QWidget *>{dev->modeLabel, dev->inputBox, dev->withCaptureBox,
                                                           dev->startButton, dev->stopButton})
            QVERIFY(!w->isHidden());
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
        window->ui->cbCaptureScenario->setCurrentIndex(0);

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
        panel = panelWith(EchoScript, frames(3), Input::Live); // v1.0.0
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
    void pcanActiveBench_data()
    {
        QTest::addColumn<QString>("scenario");
        for (const auto* name : {"normal", "gui-busy", "write-failure", "stop-during-write", "write-timeout",
                                 "disconnect", "release-unknown"})
            QTest::newRow(name) << QString::fromLatin1(name);
    }

    void pcanActiveBench()
    {
        QFETCH(QString, scenario);
        class ActiveApi : public FakeApi
        {
        public:
            bool supportsWrite() const override { return true; }
            TPCANStatus write(TPCANHandle channel, TPCANMsg* message) override
            {
                checkThread();
                lastChannel = channel;
                sent.append(*message);
                ++writes;
                writeObserved.release();
                if (holdWrite && !releaseWrite.tryAcquire(1, 6000)) return PCAN_ERROR_RESOURCE;
                if (result != PCAN_ERROR_OK) return result;
                Record echo;
                echo.msg = *message;
                echo.msg.MSGTYPE |= PCAN_MESSAGE_ECHO;
                records.push_back(echo);
                return PCAN_ERROR_OK;
            }
            TPCANStatus read(TPCANHandle channel, TPCANMsg* message, TPCANTimestamp* stamp) override
            {
                const auto status = FakeApi::read(channel, message, stamp);
                if (status == PCAN_ERROR_OK && (message->MSGTYPE & PCAN_MESSAGE_ECHO)) ++echoesRead;
                return status;
            }
            TPCANStatus uninitialize(TPCANHandle channel) override
            {
                if (holdRelease) {
                    holdRelease = false;
                    releaseObserved.release();
                    (void)releaseDevice.tryAcquire(1, 6000);
                }
                const auto status = FakeApi::uninitialize(channel);
                if (status == PCAN_ERROR_OK) records.clear(); // the driver frees this session's receive queue
                return status;
            }
            QList<TPCANMsg> sent;
            TPCANHandle lastChannel = PCAN_NONEBUS;
            std::atomic<int> writes{0}, echoesRead{0};
            QSemaphore writeObserved, releaseWrite, releaseObserved, releaseDevice;
            bool holdWrite = false, holdRelease = false;
            TPCANStatus result = PCAN_ERROR_OK;
        };

        const auto api = std::make_shared<ActiveApi>();
        api->holdWrite = scenario == "stop-during-write" || scenario == "write-timeout";
        if (scenario == "write-failure") {
            api->result = PCAN_ERROR_QXMTFULL;
            api->holdRelease = true;
        }
        PCANBasicConnection capture("PCAN_USBBUS1", 500000, temp.filePath("active-pcan"), api);
        auto *manager = CANConManager::getInstance();
        manager->add(&capture);
        const auto cleanup = qScopeGuard([&] {
            api->releaseWrite.release();
            api->releaseDevice.release();
            QMetaObject::invokeMethod(&capture, [&] { api->uninitResult = PCAN_ERROR_OK; },
                                      Qt::BlockingQueuedConnection);
            (void)QTest::qWaitFor([&] {
                const auto s = capture.captureControlState();
                return !s.startInFlight && !s.stopInFlight;
            }, 7000);
            manager->remove(&capture);
            capture.prepareForDestruction();
        });
        const QString script = QStringLiteral(
            "function onFrame(f) { sim.output(0x123,[f.data[1]]); sim.output(0x12345,[],true); }"
            "function onStop() { sim.output(0x234,[0x99]); }");
        auto panel = panelWith(script, frames(20), Input::Live, [&](AfmSimPanel::Config &config) {
            if (scenario == "write-timeout" || scenario == "write-failure")
                config.pcanWriteTimeoutMs = 300;
        });
        auto* original = window->afmPanel;
        window->afmPanel = panel.get();
        const auto restore = qScopeGuard([&] {
            window->afmPanel = original;
            window->mCloseAfterAfm = false;
        });
        QVERIFY(!panel->activeBenchBox->isChecked());
        panel->activeBenchBox->setChecked(true);
        panel->startButton->click();
        QVERIFY(panel->isBusy());
        QVERIFY(!panel->activeBenchBox->isChecked());
        QTRY_VERIFY_WITH_TIMEOUT(capture.captureControlState().startSucceeded, 4000);
        QVERIFY(panel->modeLabel->text().startsWith("ACTIVE PCAN"));
        QCOMPARE(capture.captureControlState().traceClosure, CANConnection::TraceClosure::NotStarted);
        QVERIFY(!capture.startCapture("excluded by active bench"));
        CommFrame unrelated;
        QVERIFY(!capture.sendFrame(unrelated));
        QTRY_VERIFY(!window->ui->btnTraceCapture->isEnabled());

        if (scenario == "gui-busy") capture.suspend(true);
        QVERIFY(QMetaObject::invokeMethod(&capture, [&] { api->data(1); }, Qt::BlockingQueuedConnection));
        if (scenario == "gui-busy") {
            // No GUI events are processed while the device thread receives both writes.
            QVERIFY(api->writeObserved.tryAcquire(2, 3000));
            capture.suspend(false);
        }
        const int expectedWrites = (api->holdWrite || scenario == "write-failure") ? 1 : 2;
        QTRY_COMPARE(api->writes.load(), expectedWrites);
        if (expectedWrites == 2) QTRY_COMPARE(api->echoesRead.load(), 2);
        if (api->holdWrite) {
            if (scenario == "stop-during-write") panel->stopButton->click();
            else QTRY_VERIFY(panel->statusLabel->text().contains("result UNKNOWN"));
            QTRY_VERIFY(panel->mStopAwaitingActiveOutput.has_value());
            QVERIFY(panel->isBusy());
            QVERIFY(!panel->startButton->isEnabled());
            QCOMPARE(api->uninitializes.load(), 0);
            QVERIFY(!capture.startCapture("excluded while driver write is in progress"));
            if (scenario == "write-timeout") {
                const auto log = records(*panel);
                QVERIFY(std::any_of(log.cbegin(), log.cend(), [](const QJsonObject &entry) {
                    return entry["event"] == QStringLiteral("pcan-write-timeout") &&
                           entry["result"] == QStringLiteral("UNKNOWN");
                }));
                QCloseEvent close;
                QApplication::sendEvent(window, &close);
                QVERIFY(!close.isAccepted());
                QVERIFY(panel->isBusy());
            }
            api->releaseWrite.release();
        } else if (scenario == "write-failure") {
            QVERIFY(api->releaseObserved.tryAcquire(1, 3000));
            QTest::qWait(450); // An uninitialize delay must not be reported as an in-flight write.
            QVERIFY(panel->isBusy());
            QVERIFY(!panel->mActiveWriteTimedOut);
            api->releaseDevice.release();
        } else if (scenario == "normal" || scenario == "gui-busy" || scenario == "release-unknown") {
            if (scenario == "release-unknown")
                QVERIFY(QMetaObject::invokeMethod(&capture, [&] { api->uninitResult = PCAN_ERROR_RESOURCE; },
                                                  Qt::BlockingQueuedConnection));
            panel->stopButton->click();
            if (scenario == "release-unknown") {
                QTRY_VERIFY(capture.captureControlState().releaseUnknown);
                QVERIFY(panel->isBusy());
                QVERIFY(!capture.startCapture("excluded until device release is confirmed"));
                QVERIFY(QMetaObject::invokeMethod(&capture, [&] { api->uninitResult = PCAN_ERROR_OK; },
                                                  Qt::BlockingQueuedConnection));
            }
        } else if (scenario == "disconnect") {
            QVERIFY(QMetaObject::invokeMethod(&capture, [&] { api->currentStatus = PCAN_ERROR_ILLHW; },
                                              Qt::BlockingQueuedConnection));
        }
        QTRY_VERIFY_WITH_TIMEOUT(!panel->isBusy(), 7000);
        const auto state = capture.captureControlState();
        QVERIFY(state.deviceReleased && !state.active);
        QVERIFY(QDir(state.directory).entryList({QStringLiteral("*.trc")}, QDir::Files).isEmpty());
        QVERIFY(!api->listenBeforeInit);
        QVERIFY(!api->wrongThread.load());
        QCOMPARE(api->lastChannel, TPCANHandle(PCAN_USBBUS1));
        QCOMPARE(api->writes.load(), expectedWrites);
        QCOMPARE(api->sent.first().ID, DWORD(0x123));
        QCOMPARE(api->sent.first().MSGTYPE, BYTE(PCAN_MESSAGE_STANDARD));
        QCOMPARE(api->sent.first().LEN, BYTE(1));
        QCOMPARE(api->sent.first().DATA[0], BYTE(0x55));
        if (expectedWrites == 2) {
            QCOMPARE(api->sent.last().ID, DWORD(0x12345));
            QCOMPARE(api->sent.last().MSGTYPE, BYTE(PCAN_MESSAGE_EXTENDED));
            QCOMPARE(api->sent.last().LEN, BYTE(0));
        }
        const QJsonObject stop = lastStop(*panel);
        QCOMPARE(stop["mode"].toString(), QStringLiteral("bench-pcan-active"));
        QCOMPARE(stop["input"]["processed"].toInt(), 1); // neither loaded input nor driver echo
        const int failures = scenario == "write-failure" ? 1 : 0;
        QCOMPARE(stop["output"]["sent"].toInt(), expectedWrites - failures);
        QCOMPARE(stop["output"]["sendFailed"].toInt(), failures);
        QCOMPARE(stop["output"]["produced"].toInt(), expectedWrites + stop["output"]["notSent"].toInt());

        // Starting again without re-arming goes back to the listen-only mode.
        QVERIFY(QMetaObject::invokeMethod(&capture, [&] { api->currentStatus = PCAN_ERROR_OK; },
                                          Qt::BlockingQueuedConnection));
        panel->startButton->click();
        QVERIFY(panel->isBusy());
        QTRY_VERIFY_WITH_TIMEOUT(capture.captureControlState().startSucceeded, 4000);
        QVERIFY(panel->modeLabel->text().startsWith("SHADOW ONLY"));
        QVERIFY(QMetaObject::invokeMethod(&capture, [&] { api->data(1); }, Qt::BlockingQueuedConnection));
        QTRY_COMPARE(processed(*panel), quint64(1));
        panel->stopButton->click();
        QTRY_VERIFY_WITH_TIMEOUT(!panel->isBusy(), 7000);
        QVERIFY(api->listenBeforeInit);
        QCOMPARE(api->writes.load(), expectedWrites);
    }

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
        const QString script = QStringLiteral(
            "function onFrame(f) { sim.output(0x7E0,[0x03,0x22,0xF1,0x90]); sim.output(0x7E0,[0x04,0x2E,0xF1,0x90,f.data[0]]); }");
        auto panel = panelWith(script, {}, Input::Live);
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
        const auto cleanup = qScopeGuard([&] {
            if (send->running()) send->stop();
            (void)QTest::qWaitFor([&] {
                const auto s = capture.captureControlState();
                return !s.startInFlight && !s.stopInFlight;
            }, 7000);
            if (capture.captureControlState().active) (void)capture.requestCaptureStop();
            (void)QTest::qWaitFor([&] {
                const auto s = capture.captureControlState();
                return !s.active && !s.startInFlight && !s.stopInFlight;
            }, 7000);
            send->findChild<QCheckBox *>("sendFrames")->setChecked(false); // back to the capture-only path
            manager->remove(&capture);
            capture.prepareForDestruction();
        });
        auto *original = window->afmPanel;
        auto panel = panelWith(QStringLiteral("function onFrame(f) { sim.output(0x123,[f.data[0]]); }"), {}, Input::Live);
        window->afmPanel = panel.get();
        auto restore = qScopeGuard([&] { window->afmPanel = original; });
        auto *button = window->ui->btnTraceCapture;
        const auto receive = [&](int count) {
            return QMetaObject::invokeMethod(&capture, [&api, count] { api->data(count); }, Qt::BlockingQueuedConnection);
        };
        const auto idle = [&] {
            const auto s = capture.captureControlState();
            return !s.active && !s.startInFlight && !s.stopInFlight;
        };
        window->ui->cbCaptureScenario->setCurrentIndex(0);
        const QString scenario = window->ui->cbCaptureScenario->currentText().simplified();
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
        // session is enabled too, so wait for the text itself (CI 48197324547).
        QTRY_COMPARE(button->text(), QStringLiteral("Start"));
        QTRY_VERIFY(button->isEnabled());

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
        QCOMPARE(button->text(), QStringLiteral("Stop"));
        QVERIFY(receive(1));
        QTRY_COMPARE(processed(*panel), quint64(1));
        QTRY_COMPARE(api->writes.load(), 1);
        QCOMPARE(api->sent.last().ID, DWORD(0x123));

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
        auto panel = panelWith(script, {}, Input::Live);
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
        // not a device). 【Claude Code（Opus 5.5）】Issue #4 plan 2: Start opens a Trace-off
        // live-input session whose frames reach the simulation and Stop releases it; capture
        // works after a run and still excludes the next one.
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
        auto traceTouched = [&] {
            bool touched = true;
            worker([&] {
                touched = false;
                for (auto p : api->sets)
                    touched |= p == PCAN_TRACE_LOCATION || p == PCAN_TRACE_SIZE || p == PCAN_TRACE_CONFIGURE || p == PCAN_TRACE_STATUS;
            });
            return touched;
        };
        auto *original = window->afmPanel;
        auto panel = panelWith(EchoScript, frames(20), Input::Live);
        panel->withCaptureBox->setChecked(false); // capture only: this test is the exclusion path
        window->afmPanel = panel.get();
        auto restore = qScopeGuard([&] { window->afmPanel = original; });
        QVERIFY(QMetaObject::invokeMethod(window->frameSender, [] {}, Qt::BlockingQueuedConnection));
        window->model->clearFrames();
        window->ui->cbCaptureScenario->setCurrentIndex(0);
        QTRY_VERIFY(window->ui->btnTraceCapture->isEnabled());

        QVERIFY(!panel->activeBenchBox->isEnabled()); // the legacy SDK seam has no write capability
        panel->startButton->click();
        QVERIFY(panel->isBusy());
        QVERIFY(panel->modeLabel->text().startsWith("SHADOW ONLY"));
        QVERIFY(panel->modeLabel->text().contains("PCAN live input: Start opens"));
        QTRY_VERIFY_WITH_TIMEOUT(!capture.captureControlState().startInFlight, 4000);
        auto state = capture.captureControlState();
        QVERIFY2(state.active && state.startSucceeded, qPrintable(state.health));
        QVERIFY(state.liveInput);
        QCOMPARE(state.traceClosure, CANConnection::TraceClosure::NotStarted);
        QCOMPARE(api->initializes.load(), 1);
        QTRY_VERIFY(!window->ui->btnTraceCapture->isEnabled());
        QTRY_COMPARE(window->ui->btnTraceCapture->text(), QStringLiteral("Send Logic Live Input"));
        emit window->ui->btnTraceCapture->clicked(); // refused: the simulation owns the session
        QVERIFY(capture.captureControlState().active);
        QTest::qWait(100);
        QCOMPARE(processed(*panel), quint64(0)); // the 20 loaded frames are not live input
        QVERIFY(worker([&] { api->data(8); }));
        QTRY_COMPARE(processed(*panel), quint64(8)); // Fake PCAN frames reach the simulation
        capture.suspend(true); // display paused (queued to the reader before the frames below)
        QVERIFY(worker([&] { api->data(6); }));
        QTRY_COMPARE(processed(*panel), quint64(14));
        capture.suspend(false);
        QCOMPARE(window->model->rowCount(), 0);        // and not the frame list during a run
        panel->stopButton->click();
        QTRY_VERIFY(!panel->isBusy());
        QTRY_VERIFY_WITH_TIMEOUT(!capture.captureControlState().active && !capture.captureControlState().stopInFlight, 4000);
        state = capture.captureControlState();
        QVERIFY(state.deviceReleased); QVERIFY(!state.stopPending); QVERIFY(!state.failed);
        QCOMPARE(api->uninitializes.load(), 1);
        QVERIFY(!traceTouched()); // Trace was never written
        QVERIFY(QDir(state.directory).entryList({QStringLiteral("*.trc")}, QDir::Files).isEmpty());
        const QJsonObject stop = lastStop(*panel);
        QCOMPARE(stop["output"]["sent"].toInt(), 0);
        QCOMPARE(stop["input"]["liveFrames"].toInt(), 14);
        QCOMPARE(stop["input"]["processed"].toInt(), 14);
        QCOMPARE(stop["input"]["dropped"].toInt(), 0);
        QVERIFY(stop["pcan"]["displayDropped"].toInt() >= 6); // display only
        QVERIFY(!stop["pcan"]["failed"].toBool());
        QVERIFY(stop["input"]["verdict"].toString().startsWith("UNKNOWN: PCAN live input"));

        QVERIFY(QMetaObject::invokeMethod(window->frameSender, [] {}, Qt::BlockingQueuedConnection));
        window->model->clearFrames();
        QTRY_VERIFY(window->ui->btnTraceCapture->isEnabled());
        QTest::mouseClick(window->ui->btnTraceCapture, Qt::LeftButton);
        QTRY_VERIFY_WITH_TIMEOUT(capture.captureControlState().active && !capture.captureControlState().startInFlight, 4000);
        QVERIFY(!capture.captureControlState().liveInput);
        QCOMPARE(api->initializes.load(), 2);
        QVERIFY(worker([&] { api->data(8); }));
        QTRY_VERIFY(window->model->rowCount() >= 8); // the frame list refreshes again
        panel->startButton->click();
        QVERIFY(!panel->isBusy());
        QVERIFY(panel->statusLabel->text().contains("capture is running"));
        QTRY_VERIFY(window->ui->btnTraceCapture->isEnabled());
        QTest::mouseClick(window->ui->btnTraceCapture, Qt::LeftButton);
        QTRY_VERIFY(!capture.captureControlState().stopInFlight);
        QTRY_VERIFY(capture.captureControlState().traceClosure == CANConnection::TraceClosure::ConfirmedOff);
        QCOMPARE(api->uninitializes.load(), 2);
        panel->startButton->click();
        QVERIFY2(panel->isBusy(), qPrintable(panel->statusLabel->text()));
        QTRY_VERIFY_WITH_TIMEOUT(capture.captureControlState().active, 4000);
        QVERIFY(capture.captureControlState().liveInput);
        panel->stopButton->click();
        QTRY_VERIFY(!panel->isBusy());
        QTRY_VERIFY_WITH_TIMEOUT(!capture.captureControlState().active && !capture.captureControlState().stopInFlight, 4000);
        QCOMPARE(api->uninitializes.load(), 3);
        QVERIFY(!api->wrongThread.load());
        QVERIFY(QMetaObject::invokeMethod(window->frameSender, [] {}, Qt::BlockingQueuedConnection));
        window->model->clearFrames();
    }

    // 【Claude Code（Opus 5.5）】Issue #4 7516969432 item 2: Shadow with the production PCAN
    // reader (Fake PCAN API, not a device) and an onFrameFilter. The filter acts only inside the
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
                                   + EchoScript, {}, Input::Live);
        window->afmPanel = panel.get();
        auto restore = qScopeGuard([&] { window->afmPanel = original; });
        panel->startButton->click();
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
        panel->stopButton->click();
        QTRY_VERIFY(!panel->isBusy());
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
        QVERIFY(session.entryList({QStringLiteral("*.trc")}, QDir::Files).isEmpty());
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
        auto panel = panelWith(EchoScript, {}, Input::Replay); // v1.0.0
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
                                   + EchoScript, {}, Input::Replay); // the capture overrides the input choice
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
        QVERIFY(meta["js_input"].toString().contains(QStringLiteral("never the TRC")));
        QCOMPARE(meta["final_state"].toObject()["received"].toInt(), 12); // every frame, filtered or not
        QCOMPARE(api->values[PCAN_LISTEN_ONLY], DWORD(PCAN_PARAMETER_ON)); // passive: nothing can be sent
    }

    // 【Claude Code（Opus 5.5）】Issue #4 audit item 7: sustained live input through the
    // production PCAN reader (Fake PCAN API, not a device or the native SDK): 8000 frames/s
    // for 5 s while the display is paused for 2 s and the GUI thread is blocked three times
    // for 300 ms, every frame producing an output (Shadow: counted, not sent); then Stop under
    // the same load. Required: no simulation input lost, all frames of the load processed,
    // Stop (logic ended, thread ended, device release confirmed) in under 2 s. Latency,
    // backlog, CPU and memory are measured and printed as an AFM-LOAD line, not judged.
    //
    // BLUEV8_AFM_SOAK_SECONDS (at least 60; the opt-in SoakAfm stage of tools/ci, never a normal
    // run): the same load and checks for that many seconds, the 5 s disturbance pattern at the
    // start of every minute, an AFM-SOAK sample line every 10 s (counts, waiting input, latency
    // buckets of those 10 s, CPU, private memory, and the display's frame-list rows, which stay
    // 0 because the list is not refreshed during a run).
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
        auto panel = panelWith(script, {}, Input::Live);
        window->afmPanel = panel.get();
        auto restore = qScopeGuard([&] { window->afmPanel = original; });
        const qint64 memoryBefore = privateBytes(), cpuBefore = cpuMs();

        panel->startButton->click();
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
        const QJsonObject release = records(*panel).last();
        QCOMPARE(release["event"].toString(), QStringLiteral("pcan-release"));
        QCOMPARE(release["result"].toString(), QStringLiteral("confirmed"));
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
