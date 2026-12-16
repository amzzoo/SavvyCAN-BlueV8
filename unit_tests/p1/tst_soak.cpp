// Codex-assisted, opt-in macOS software soak. No native CAN device operation.
#include <QtTest>
#include <QTemporaryDir>
#include <QSettings>
#include <QScopeGuard>
#include <QStorageInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QFileInfo>
#include <QtEndian>
#include <mach/mach.h>
#include <sys/resource.h>
#include <atomic>
#include <cstring>
#include <thread>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <time.h>
#include "mainwindow.h"
#include "ui_mainwindow.h"
#include "framefileio.h"
#include "connections/canconmanager.h"
#include "connections/connectionwindow.h"
#include "fake_pcan_api.h"
#include "../qtest_serialized_messages.h"

// Opt-in, GUI-thread-only observations. Keep a bounded buffer so logging does
// not add synchronous file I/O to the event being measured.
struct SoakProbe {
    inline static bool active = false;
    inline static QJsonArray rows;
    inline static int omitted = 0;
    static qint64 nowUs() {
        return std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count();
    }
    static qint64 threadCpuUs() {
        timespec t{};
        return clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t) == 0 ? t.tv_sec*1000000LL+t.tv_nsec/1000 : -1;
    }
    static task_events_info_data_t memoryEvents() {
        task_events_info_data_t info{}; mach_msg_type_number_t size = TASK_EVENTS_INFO_COUNT;
        task_info(mach_task_self(),TASK_EVENTS_INFO,reinterpret_cast<task_info_t>(&info),&size);
        return info;
    }
    static void finish(const QString &kind, qint64 start, qint64 cpu, int event = -1, int frames = 0,
                       const task_events_info_data_t *before = nullptr) {
        const auto end = nowUs(), cpuEnd = threadCpuUs();
        if (end-start < 1000) return;
        if (rows.size() >= 4096) { ++omitted; return; }
        QJsonObject row{{"kind",kind},{"start_mono_us",start},{"wall_us",end-start},
            {"thread_cpu_us",cpu >= 0 && cpuEnd >= 0 ? cpuEnd-cpu : -1},{"event_type",event},{"frames",frames}};
        if (before) {
            const auto after = memoryEvents();
            row.insert("process_vm_faults",qint64(after.faults)-before->faults);
            row.insert("process_pageins",qint64(after.pageins)-before->pageins);
            row.insert("process_context_switches",qint64(after.csw)-before->csw);
        }
        rows.append(row);
    }
};
class SoakApplication : public QApplication {
public:
    using QApplication::QApplication;
    bool notify(QObject *receiver, QEvent *event) override {
        if (QThread::currentThread() != thread() || !SoakProbe::active) return QApplication::notify(receiver,event);
        const auto start = SoakProbe::nowUs(), cpu = SoakProbe::threadCpuUs();
        const auto memory = SoakProbe::memoryEvents();
        QString name = QString::fromLatin1(receiver->metaObject()->className()) + ':' + receiver->objectName();
        if (auto *parent = receiver->parent())
            name += " parent=" + QString::fromLatin1(parent->metaObject()->className()) + ':' + parent->objectName();
        const int type = event->type();
        const bool result = QApplication::notify(receiver,event);
        SoakProbe::finish(name,start,cpu,type,0,&memory);
        return result;
    }
};

class PacedApi final : public FakeApi {
    QElapsedTimer clock;
    quint64 goal = 0;
    int rate = 0;
    bool sealed = false;
    qint64 lastReadNs = 0;
public:
    bool diagnose = false;
    QJsonArray batches; // worker writes; GUI reads only after Stop/release
    std::atomic<quint64> generated{0}, backlogPeak{0};
    void begin(quint64 count, int fps) {
        goal = count; rate = fps; generated = 0; backlogPeak = 0; sealed = false; clock.start();
    }
    void seal() { sealed = true; }
    TPCANStatus read(TPCANHandle, TPCANMsg *msg, TPCANTimestamp *stamp) override {
        checkThread(); ++reads;
        if (!clock.isValid()) return PCAN_ERROR_QRCVEMPTY;
        const auto now = clock.nsecsElapsed();
        const auto due = sealed ? goal : qMin(goal, quint64(now) * quint64(rate) / 1000000000ULL);
        if (diagnose && now-lastReadNs >= 50000000 && batches.size() < 1024)
            batches.append(QJsonObject{{"mono_us",SoakProbe::nowUs()},{"read_gap_us",(now-lastReadNs)/1000},
                {"sequence",qint64(generated.load())},{"due",qint64(due)},
                {"backlog",qint64(due-generated.load())}});
        lastReadNs = now;
        const quint64 n = generated.load();
        if (due <= n) return PCAN_ERROR_QRCVEMPTY;
        backlogPeak.store(qMax(backlogPeak.load(), due - n));
        *msg = {}; msg->ID = 0x321; msg->LEN = 8; msg->MSGTYPE = PCAN_MESSAGE_STANDARD;
        qToLittleEndian<quint64>(n, msg->DATA);
        const quint64 us = n * 1000000ULL / quint64(rate);
        stamp->millis = DWORD(us / 1000); stamp->micros = WORD(us % 1000); stamp->millis_overflow = 0;
        generated = n + 1;
        return PCAN_ERROR_OK;
    }
};

// A hung Stop/restart must terminate this software-only test process, not wait
// indefinitely. Raw CSV/metrics remain outside QTemporaryDir for inspection.
class PhaseDeadline {
    std::atomic<bool> done{false};
    std::thread watcher;
public:
    explicit PhaseDeadline(const char *phase) : watcher([this, phase] {
        for (int i=0; i<100; ++i) {
            if (done.load()) return;
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }
        if (!done.load()) { std::fprintf(stderr, "SOAK_PHASE_TIMEOUT %s\n", phase); std::fflush(stderr); std::_Exit(124); }
    }) {}
    ~PhaseDeadline() { done = true; watcher.join(); }
};

class TestP1Logging : public QObject {
    Q_OBJECT
    QTemporaryDir settings;
    MainWindow *window = nullptr;
    static qint64 rss() {
        mach_task_basic_info_data_t info{}; mach_msg_type_number_t size = MACH_TASK_BASIC_INFO_COUNT;
        if (task_info(mach_task_self(), MACH_TASK_BASIC_INFO, reinterpret_cast<task_info_t>(&info), &size) != KERN_SUCCESS) return -1;
        return qint64(info.resident_size);
    }
    static qint64 cpuUs() {
        struct rusage u{};
        if (getrusage(RUSAGE_SELF, &u)) return -1;
        return (qint64(u.ru_utime.tv_sec) + u.ru_stime.tv_sec) * 1000000 + u.ru_utime.tv_usec + u.ru_stime.tv_usec;
    }
    static int hex(char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; }
    static bool rowMatches(const QByteArray &line, quint64 expected) {
        static constexpr char prefix[] = ",00000321,false,Rx,0,8,";
        const int comma = line.indexOf(',');
        if (comma < 1 || comma > 12 || !line.endsWith('\n')) return false;
        const int data = comma + int(sizeof(prefix)-1);
        if (line.size() != data+25 || std::memcmp(line.constData()+comma, prefix, sizeof(prefix)-1)) return false;
        quint64 stamp = 0, value = 0;
        for (int i=0; i<comma; ++i) { if (line[i]<'0'||line[i]>'9') return false; stamp=stamp*10+line[i]-'0'; }
        if (stamp != expected*100) return false;
        for (int i=0; i<8; ++i) {
            const int hi=hex(line[data+3*i]), lo=hex(line[data+3*i+1]);
            if (hi<0||lo<0||line[data+3*i+2]!=',') return false;
            value |= quint64(hi*16+lo) << (8*i);
        }
        return value == expected;
    }
private slots:
    void initTestCase() {
        BlueV8Test::serializeQtTestMessages();
        QVERIFY(settings.isValid());
        QCoreApplication::setOrganizationName("BlueV8-Soak-Isolated");
        QCoreApplication::setApplicationName("Soak-20min");
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings.path());
        QSettings s; s.setValue("Main/MaximumFrames", 20000);
        s.setValue("LogNotes/AskOnCapture", false); s.setValue("LogNotes/AskOnSave", false);
        // Issue #22: these tests add their own connections, so no default PCAN connection in the list.
        s.setValue("Main/FieldDefaultsVersion", 1); s.setValue("Main/SaveRestoreConnections", false);
        QVERIFY(CANConManager::getInstance()->getConnections().isEmpty());
        window = new MainWindow;
        for (auto *socket : window->connectionWindow->findChildren<QUdpSocket*>()) socket->close();
        window->show();
    }
    void cleanupTestCase() { delete window; }
    // Separate contract from sustainedPcanCsv: CSV is disabled; display loss is
    // reported and accounted for, not mistaken for loss from native Trace.
    // Fake API state proves control flow only, never actual Trace persistence.
    void sustainedPcanUiWithoutCsv() {
        const int requestedSeconds = qEnvironmentVariableIntValue("BLUEV8_SOAK_SECONDS");
        const int seconds = requestedSeconds == 0 ? 180 : requestedSeconds;
        const bool diagnose = qEnvironmentVariableIntValue("BLUEV8_SOAK_DIAGNOSE") == 1;
        QVERIFY(seconds == 180 || seconds == 600 || (diagnose && seconds == 60));
        constexpr int fps = 10000;
        const quint64 goal = quint64(seconds) * fps;
        const bool pauseCheck = seconds == 600;
        const QString rawRoot = qEnvironmentVariable("BLUEV8_SOAK_ROOT");
        QVERIFY(!rawRoot.isEmpty()); QVERIFY(QDir().mkpath(rawRoot));
        QFile metrics(rawRoot + "/ui-only-metrics.jsonl");
        QVERIFY(metrics.open(QIODevice::WriteOnly | QIODevice::NewOnly));
        QVERIFY(!window->continuousLogging); QVERIFY(!FrameFileIO::continuousFile.isOpen());
        auto api = std::make_shared<PacedApi>();
        api->diagnose = diagnose;
        PCANBasicConnection capture("PCAN_USBBUS1", 500000, rawRoot + "/captures", api);
        auto *manager = CANConManager::getInstance(); manager->add(&capture);
        QMetaObject::Connection modelProbe, guiProbe, tableProbe;
        if (diagnose) {
            disconnect(manager,&CANConManager::framesReceived,window->model,&CommFrameModel::addFrames);
            modelProbe = connect(manager,&CANConManager::framesReceived,window->model,
                [&](const CANConnection *source, const QVector<CommFrame> &frames) {
                    const auto start = SoakProbe::nowUs(), cpu = SoakProbe::threadCpuUs();
                    window->model->addFrames(source,frames);
                    SoakProbe::finish("model.addFrames",start,cpu,-1,frames.size());
                });
            disconnect(&window->updateTimer,&QTimer::timeout,window,&MainWindow::tickGUIUpdate);
            guiProbe = connect(&window->updateTimer,&QTimer::timeout,window,[&] {
                const auto start = SoakProbe::nowUs(), cpu = SoakProbe::threadCpuUs();
                window->tickGUIUpdate(); SoakProbe::finish("mainwindow.tickGUIUpdate",start,cpu);
            });
            window->updateTimer.setObjectName("GUI-update-250ms");
            // Issue #15 item 7: the frame table has its own timer (UI Frame Refresh).
            disconnect(&window->frameRefreshTimer,&QTimer::timeout,window,&MainWindow::refreshFrameTable);
            tableProbe = connect(&window->frameRefreshTimer,&QTimer::timeout,window,[&] {
                const auto start = SoakProbe::nowUs(), cpu = SoakProbe::threadCpuUs();
                window->refreshFrameTable(); SoakProbe::finish("mainwindow.refreshFrameTable",start,cpu);
            });
            window->frameRefreshTimer.setObjectName("frame-table-refresh");
            SoakProbe::active = true;
        }
        quint64 received = 0, expected = 0, missing = 0;
        bool ordered = true;
        const auto observer = connect(manager, &CANConManager::framesReceived, window,
            [&](CANConnection *source, const QVector<CommFrame> &frames) {
                if (source != &capture) return;
                for (const auto &f : frames) {
                    if (f.frameId() != 0x321 || f.payload().size() != 8) { ordered = false; continue; }
                    const auto n = qFromLittleEndian<quint64>(reinterpret_cast<const uchar*>(f.payload().constData()));
                    if (n < expected || n >= goal) ordered = false;
                    else missing += n - expected;
                    expected = n + 1; ++received;
                }
            });
        QTimer heartbeat; heartbeat.setInterval(20);
        QElapsedTimer heartbeatAge; heartbeatAge.start(); qint64 heartbeatPeak = 0;
        const auto beat = connect(&heartbeat, &QTimer::timeout, window,
            [&] { heartbeatPeak = qMax(heartbeatPeak, heartbeatAge.restart()); });
        auto cleanup = qScopeGuard([&] {
            heartbeat.stop(); disconnect(beat); disconnect(observer); manager->remove(&capture);
            capture.stop(); capture.prepareForDestruction();
            if (diagnose) {
                SoakProbe::active = false;
                disconnect(modelProbe);
                connect(manager,&CANConManager::framesReceived,window->model,&CommFrameModel::addFrames);
                disconnect(guiProbe);
                connect(&window->updateTimer,&QTimer::timeout,window,&MainWindow::tickGUIUpdate);
                disconnect(tableProbe);
                connect(&window->frameRefreshTimer,&QTimer::timeout,window,&MainWindow::refreshFrameTable);
                QFile file(rawRoot + "/ui-probe.json");
                QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::NewOnly));
                const auto bytes = QJsonDocument(QJsonObject{{"ui_events",SoakProbe::rows},
                    {"ui_events_omitted",SoakProbe::omitted},{"reader_batches",api->batches}}).toJson();
                QCOMPARE(file.write(bytes),qint64(bytes.size())); QVERIFY(file.flush());
            }
        });
        auto worker = [&](const std::function<void()> &f) { return QMetaObject::invokeMethod(&capture, f, Qt::BlockingQueuedConnection); };
        QSignalSpy errors(&capture, &CANConnection::error);
        capture.start(); QCOMPARE(capture.getStatus(), CANCon::CONNECTED);
        QVERIFY(worker([&] { api->begin(goal, fps); }));
        heartbeat.start(); QElapsedTimer elapsed; elapsed.start();
        qint64 nextSample = 0, queuePeak = 0, lastCpu = cpuUs(), lastWall = 0, baselineRss = -1;
        QList<QPair<double,double>> memoryTrend;
        int excessSamples = 0, traceChecks = 0;
        bool paused = false, resumed = false;
        quint64 pauseFirst = 0, pauseLast = 0;
        quint64 pauseDrops = 0;
        qint64 pauseMs = -1, resumeMs = -1;
        auto traceOn = [&] {
            DWORD trace = 0; TPCANStatus status = PCAN_ERROR_UNKNOWN;
            if (!worker([&] { status = api->get(PCAN_USBBUS1, PCAN_TRACE_STATUS, &trace, sizeof(trace)); })) return false;
            ++traceChecks;
            return status == PCAN_ERROR_OK && trace == PCAN_PARAMETER_ON && api->uninitializes.load() == 0;
        };
        auto writeMetric = [&](bool final) {
            const auto wall = elapsed.elapsed(), memory = rss(), cpu = cpuUs();
            const double cpuPercent = wall > lastWall ? double(cpu - lastCpu) / (wall - lastWall) / 10.0 : 0;
            if (wall >= 180000) {
                if (baselineRss < 0) baselineRss = memory;
                memoryTrend.append({wall / 60000.0, memory / double(1024*1024)});
                excessSamples = memory > baselineRss + 128LL*1024*1024 ? excessSamples + 1 : 0;
            }
            const QJsonObject row{{"elapsed_ms",wall},{"rss_bytes",memory},{"cpu_percent_one_core",cpuPercent},
                {"api_frames",qint64(api->generated.load())},{"ui_frames",qint64(received)},
                {"display_drops",qint64(capture.displayDroppedFrames())},{"sampled_queue_peak",queuePeak},
                {"sampled_queue_depth",qint64(capture.getQueue().approximateDepth())},
                {"simulated_sdk_backlog_peak",qint64(api->backlogPeak.load())},{"heartbeat_peak_ms",heartbeatPeak},
                {"retained_frames",window->model->getListReference()->size()},
                {"display_paused",paused && !resumed},{"csv_enabled",false},{"final",final}};
            const auto bytes = QJsonDocument(row).toJson(QJsonDocument::Compact) + '\n';
            const bool saved = metrics.write(bytes) == bytes.size() && metrics.flush();
            qInfo().noquote() << "UI_ONLY" << QJsonDocument(row).toJson(QJsonDocument::Compact);
            lastCpu = cpu; lastWall = wall;
            return saved && memory > 0 && cpu >= 0 && excessSamples < 3;
        };
        while (elapsed.elapsed() < seconds * 1000) {
            QTest::qWait(10);
            queuePeak = qMax(queuePeak, qint64(capture.getQueue().approximateDepth()));
            QVERIFY(!window->continuousLogging); QVERIFY(!FrameFileIO::continuousFile.isOpen());
            QVERIFY(!capture.hasCaptureFailure()); QVERIFY(ordered);
            QVERIFY(window->model->getListReference()->size() <= 20000);
            QVERIFY(heartbeatPeak < 2000);
            if (pauseCheck && !paused && elapsed.elapsed() >= 300000) {
                QTest::mouseClick(window->ui->btnCaptureToggle, Qt::LeftButton);
                QVERIFY(!window->allowCapture); QVERIFY(traceOn());
                paused = true; pauseMs = elapsed.elapsed(); pauseFirst = api->generated.load();
                pauseDrops = capture.displayDroppedFrames();
                qInfo() << "DISPLAY_PAUSE" << pauseMs << "api_frames" << pauseFirst;
            }
            if (paused && !resumed && elapsed.elapsed() >= 330000) {
                pauseLast = api->generated.load(); resumeMs = elapsed.elapsed();
                QVERIFY(pauseLast > pauseFirst); QVERIFY(traceOn());
                QVERIFY(capture.displayDroppedFrames() > pauseDrops);
                QTest::mouseClick(window->ui->btnCaptureToggle, Qt::LeftButton);
                QVERIFY(window->allowCapture); resumed = true;
                qInfo() << "DISPLAY_RESUME" << resumeMs << "api_frames" << pauseLast;
            }
            if (elapsed.elapsed() >= nextSample) {
                if (!diagnose || nextSample % 60000 == 0) QVERIFY(traceOn());
                QVERIFY2(writeMetric(false), "metrics/RSS bound failed");
                nextSample += diagnose ? 1000 : 60000;
            }
        }
        const qint64 loadMs = elapsed.elapsed();
        // Seal input first. Only Stop after the Reader and GUI have accounted
        // for every scheduled frame; shutdown must not create an unexplained tail.
        QElapsedTimer drainTime; drainTime.start();
        QVERIFY(worker([&] { api->seal(); }));
        QTRY_COMPARE_WITH_TIMEOUT(api->generated.load(), goal, 5000);
        QTRY_COMPARE_WITH_TIMEOUT(received + capture.displayDroppedFrames(), goal, 5000);
        if (expected < goal) missing += goal - expected;
        QCOMPARE(missing, capture.displayDroppedFrames());
        const qint64 drainMs = drainTime.elapsed();
        QCOMPARE(capture.getQueue().approximateDepth(), 0);
        QVERIFY(writeMetric(true));
        double slope = 0;
        if (pauseCheck) {
            QVERIFY(paused && resumed); QVERIFY(pauseLast > pauseFirst);
            double sx=0, sy=0, sxx=0, sxy=0;
            for (const auto &p : memoryTrend) { sx+=p.first; sy+=p.second; sxx+=p.first*p.first; sxy+=p.first*p.second; }
            const double n = memoryTrend.size(); QVERIFY(n >= 8);
            slope = (n*sxy-sx*sy)/(n*sxx-sx*sx);
            QVERIFY2(slope <= 2.0, "post-warmup RSS trend exceeds 2 MiB/min");
        }
        QCOMPARE(errors.count(), 0); QVERIFY(!api->wrongThread.load());
        DWORD trace = 0; TPCANStatus traceStatus = PCAN_ERROR_UNKNOWN;
        QVERIFY(worker([&] { traceStatus = api->get(PCAN_USBBUS1, PCAN_TRACE_STATUS, &trace, sizeof(trace)); }));
        QCOMPARE(traceStatus, TPCANStatus(PCAN_ERROR_OK)); QCOMPARE(trace, DWORD(PCAN_PARAMETER_ON));
        heartbeat.stop(); QElapsedTimer stopTime; stopTime.start();
        { PhaseDeadline deadline("UI-only stop"); capture.stop(); QVERIFY(capture.prepareForDestruction()); }
        const auto stopMs = stopTime.elapsed();
        QVERIFY(stopMs < 5000); QVERIFY(heartbeatPeak < 2000);
        QCOMPARE(api->uninitializes.load(), 1); QVERIFY(!capture.resourceReleaseUnknown());
        QCOMPARE(window->continuousFrameCount, qint64(0)); QVERIFY(!FrameFileIO::continuousFile.isOpen());
        const QJsonObject result{{"duration_seconds",seconds},{"fps",fps},{"api_frames",qint64(api->generated.load())},
            {"ui_frames",qint64(received)},{"display_drops",qint64(capture.displayDroppedFrames())},
            {"sequence_gaps",qint64(missing)},{"ordered",ordered},{"csv_enabled",false},
            {"retained_frames",window->model->getListReference()->size()},{"heartbeat_peak_ms",heartbeatPeak},
            {"load_duration_ms",loadMs},{"drain_ms",drainMs},{"stop_ms",stopMs},
            {"rss_slope_mib_per_minute",slope},{"sampled_queue_peak",queuePeak},
            {"simulated_sdk_backlog_peak",qint64(api->backlogPeak.load())},
            {"pause_ms",pauseMs},{"resume_ms",resumeMs},{"api_frames_during_pause",qint64(pauseLast-pauseFirst)},
            {"fake_trace_on_before_stop",trace == PCAN_PARAMETER_ON},{"fake_trace_on_checks",traceChecks},
            {"native_trace_file_verified",false},{"capture_completeness","UNKNOWN"}};
        QFile output(rawRoot + "/ui-only-result.json"); QVERIFY(output.open(QIODevice::WriteOnly | QIODevice::NewOnly));
        const auto bytes = QJsonDocument(result).toJson(QJsonDocument::Indented);
        QCOMPARE(output.write(bytes), qint64(bytes.size())); QVERIFY(output.flush());
        qInfo().noquote() << "UI_ONLY_RESULT" << QJsonDocument(result).toJson(QJsonDocument::Compact);
    }
    void sustainedPcanCsv() {
        const QString rawRoot = qEnvironmentVariable("BLUEV8_SOAK_ROOT");
        const QString metricsPath = qEnvironmentVariable("BLUEV8_SOAK_METRICS");
        const int seconds = qEnvironmentVariableIntValue("BLUEV8_SOAK_SECONDS");
        QVERIFY(!rawRoot.isEmpty() && !metricsPath.isEmpty());
        QCOMPARE(seconds, 1200); // explicit 20-minute batch, not a short substitute
        constexpr int fps = 10000;
        constexpr qint64 diskBudget = 1536LL * 1024 * 1024;
        constexpr qint64 rssAllowance = 128LL * 1024 * 1024;
        const quint64 goal = quint64(seconds) * fps;
        QVERIFY(QDir().mkpath(rawRoot));
        QVERIFY(QStorageInfo(rawRoot).bytesAvailable() > diskBudget + 512LL * 1024 * 1024);
        const QString csv = rawRoot + "/frames.csv";
        QVERIFY(!QFileInfo::exists(csv)); // never overwrite prior evidence
        QFile metrics(metricsPath); QVERIFY(metrics.open(QIODevice::WriteOnly | QIODevice::NewOnly));
        QVERIFY(FrameFileIO::beginContinuousNative(csv)); window->startContinuousLog(false);
        auto api = std::make_shared<PacedApi>();
        PCANBasicConnection capture("PCAN_USBBUS1", 500000, rawRoot + "/captures", api); // default 4,000 slots
        auto *manager = CANConManager::getInstance(); manager->add(&capture);
        quint64 received = 0; bool ordered = true; qint64 queuePeak = 0, heartbeatPeak = 0;
        const auto observer = connect(manager, &CANConManager::framesReceived, window,
            [&](CANConnection *source, const QVector<CommFrame> &frames) {
                if (source != &capture) return;
                for (const auto &f : frames) {
                    ordered &= f.frameId() == 0x321 && f.payload().size() == 8 &&
                        qFromLittleEndian<quint64>(reinterpret_cast<const uchar*>(f.payload().constData())) == received;
                    ++received;
                }
            });
        QTimer heartbeat; heartbeat.setInterval(20); QElapsedTimer heartbeatAge; heartbeatAge.start();
        const auto beat = connect(&heartbeat, &QTimer::timeout, window, [&] { heartbeatPeak = qMax(heartbeatPeak, heartbeatAge.restart()); });
        auto cleanup = qScopeGuard([&] {
            heartbeat.stop(); disconnect(beat); disconnect(observer); manager->remove(&capture);
            capture.stop(); if (window->continuousLogging) window->stopContinuousLog(); capture.prepareForDestruction();
        });
        auto worker = [&](const std::function<void()> &f) { return QMetaObject::invokeMethod(&capture, f, Qt::BlockingQueuedConnection); };
        QSignalSpy errors(&capture, &CANConnection::error);
        capture.start(); QCOMPARE(capture.getStatus(), CANCon::CONNECTED);
        QVERIFY(worker([&] { api->begin(goal, fps); }));
        heartbeat.start(); QElapsedTimer elapsed; elapsed.start();
        qint64 nextSample = 0, lastCpu = cpuUs(), lastWall = 0, baselineRss = -1;
        QList<QPair<double,double>> memoryTrend;
        int excessSamples = 0; bool csvPreflight = false;
        auto writeMetric = [&](bool final) {
            const auto wall = elapsed.elapsed(), memory = rss(), cpu = cpuUs();
            const double cpuPercent = wall > lastWall ? double(cpu - lastCpu) / (wall - lastWall) / 10.0 : 0;
            const qint64 size = FrameFileIO::continuousFile.isOpen() ? FrameFileIO::continuousFile.size() : QFileInfo(csv).size();
            QJsonObject row{{"elapsed_ms",wall},{"rss_bytes",memory},{"cpu_percent_one_core",cpuPercent},
                {"generated",qint64(api->generated.load())},{"received",qint64(received)},
                {"csv_accepted",window->continuousFrameCount},{"display_drops",qint64(capture.displayDroppedFrames())},
                {"sampled_queue_peak",queuePeak},{"simulated_sdk_backlog_peak",qint64(api->backlogPeak.load())},
                {"heartbeat_peak_ms",heartbeatPeak},{"retained_frames",window->model->getListReference()->size()},
                {"csv_bytes",size},{"ordered",ordered},{"final",final}};
            const auto line = QJsonDocument(row).toJson(QJsonDocument::Compact) + '\n';
            const bool saved = metrics.write(line) == line.size() && metrics.flush();
            if (wall >= 180000) {
                if (baselineRss < 0) baselineRss = memory;
                memoryTrend.append({wall / 60000.0, memory / double(1024*1024)});
                excessSamples = memory > baselineRss + rssAllowance ? excessSamples + 1 : 0;
            }
            qInfo().noquote() << "SOAK" << QJsonDocument(row).toJson(QJsonDocument::Compact);
            lastCpu = cpu; lastWall = wall;
            return saved && memory > 0 && cpu >= 0 && size <= diskBudget && excessSamples < 3;
        };
        while (elapsed.elapsed() < qint64(seconds) * 1000) {
            QTest::qWait(10);
            queuePeak = qMax(queuePeak, qint64(capture.getQueue().approximateDepth()));
            if (!csvPreflight && received > 0) {
                QVERIFY(FrameFileIO::flushContinuousNative());
                QFile probe(csv); QVERIFY(probe.open(QIODevice::ReadOnly));
                QVERIFY(probe.readLine().startsWith("Time Stamp,ID,"));
                QVERIFY2(rowMatches(probe.readLine(), 0), "CSV format/sequence preflight failed");
                csvPreflight = true;
            }
            QVERIFY2(ordered, "sequence mismatch: preserve raw CSV and stop");
            QCOMPARE(capture.displayDroppedFrames(), quint64(0));
            QVERIFY(window->continuousLogging); QVERIFY(!capture.hasCaptureFailure());
            QVERIFY(heartbeatPeak < 2000);
            if (elapsed.elapsed() >= nextSample) { QVERIFY2(writeMetric(false), "metric/disk/RSS bound failed"); nextSample += 60000; }
        }
        const qint64 loadDuration = elapsed.elapsed();
        QVERIFY(csvPreflight);
        QVERIFY(worker([&] { api->seal(); }));
        QTRY_COMPARE_WITH_TIMEOUT(received, goal, 5000);
        QCOMPARE(api->generated.load(), goal); QCOMPARE(quint64(window->continuousFrameCount), goal);
        QVERIFY(writeMetric(true)); QCOMPARE(errors.count(), 0);
        double sx=0, sy=0, sxx=0, sxy=0;
        for (const auto &p : memoryTrend) { sx+=p.first; sy+=p.second; sxx+=p.first*p.first; sxy+=p.first*p.second; }
        const double n = memoryTrend.size(); QVERIFY(n >= 10);
        const double slope = (n*sxy-sx*sy)/(n*sxx-sx*sx);
        qInfo() << "rss_slope_mib_per_minute" << slope;
        QVERIFY2(slope <= 2.0, "post-warmup RSS trend exceeds 2 MiB/min");
        heartbeat.stop();
        QElapsedTimer stopTime; qint64 stopMs = -1;
        { PhaseDeadline deadline("stop"); stopTime.start(); capture.stop(); QVERIFY(window->stopContinuousLog()); stopMs=stopTime.elapsed(); }
         qInfo() << "stop_ms" << stopMs; QVERIFY(stopMs < 5000);
        QCOMPARE(api->uninitializes.load(), 1); QVERIFY(!capture.resourceReleaseUnknown());
        QFile file(csv); QVERIFY(file.open(QIODevice::ReadOnly)); QVERIFY(file.readLine().startsWith("Time Stamp,ID,"));
        quint64 rows = 0;
        while (!file.atEnd()) { QVERIFY2(rowMatches(file.readLine(), rows), "CSV row content/sequence mismatch"); ++rows; }
        QCOMPARE(rows, goal);
        PhaseDeadline restartDeadline("restart and final stop");
        received = 0; ordered = true;
        QVERIFY(FrameFileIO::beginContinuousNative(rawRoot + "/restart.csv")); window->startContinuousLog(false);
        QVERIFY(worker([&] { api->begin(32, 1000); })); capture.start();
        QTRY_COMPARE_WITH_TIMEOUT(window->continuousFrameCount, qint64(32), 5000);
        QVERIFY(ordered); QCOMPARE(received, quint64(32));
        capture.stop(); QVERIFY(window->stopContinuousLog());
        QCOMPARE(api->initializes.load(), 2); QCOMPARE(api->uninitializes.load(), 2); QVERIFY(!api->wrongThread.load());
        QVERIFY(capture.prepareForDestruction());
        QJsonObject result{{"load_duration_ms",loadDuration},{"total_elapsed_ms",elapsed.elapsed()},{"goal",qint64(goal)},{"csv_rows",qint64(rows)},
            {"rss_slope_mib_per_minute",slope},{"stop_ms",stopMs},{"restart_frames",32},{"raw_csv",csv}};
        const auto line=QJsonDocument(result).toJson(QJsonDocument::Compact)+'\n';
        QCOMPARE(metrics.write(line),qint64(line.size())); QVERIFY(metrics.flush());
        qInfo().noquote()<<"SOAK_RESULT"<<QJsonDocument(result).toJson(QJsonDocument::Compact);
    }
};
QTEST_MAIN_WRAPPER(TestP1Logging, QTEST_QAPP_SETUP(SoakApplication) QTEST_DISABLE_KEYPAD_NAVIGATION)
#include "tst_soak.moc"
