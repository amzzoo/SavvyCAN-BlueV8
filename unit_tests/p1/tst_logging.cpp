#include <QtTest>
#include <QBuffer>
#include <QCloseEvent>
#include <QLabel>
#include <QMessageBox>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <atomic>
#include <thread>
#ifdef Q_OS_WIN
#include <io.h>
#else
#include <unistd.h>
#endif
#include "mainwindow.h"
#include "framefileio.h"
#include "ui_mainwindow.h"
#include "connections/canconmanager.h"
#include "connections/connectionwindow.h"

// Only the input source is synthetic; the queue, manager, model, GUI timers,
// file serialization and QFile are the production implementations.
class LoggingInput final : public CANConnection
{
public:
    LoggingInput() : CANConnection("test", "test", CANCon::NONE, 0, 500000,
                                  false, 0, 1, 65536, false) { setStatus(CANCon::CONNECTED); }
protected:
    void piStarted() override {}
    void piStop() override {}
    void piSuspend(bool) override {}
    void piSetBusSettings(int i, CANBus b) override { setBusConfig(i, b); }
    bool piGetBusSettings(int i, CANBus &b) override { return getBusConfig(i, b); }
    bool piSendFrame(const CommFrame&) override { return false; }
};

class ShortLogSink final : public QIODevice
{
public:
    int calls = 0;
    qint64 result = 0;
    ShortLogSink() { open(QIODevice::WriteOnly | QIODevice::Unbuffered); }
    qint64 readData(char*, qint64) override { return -1; }
    qint64 writeData(const char*, qint64) override { ++calls; setErrorString("injected write failure"); return result; }
};

class TestP1Logging : public QObject
{
    Q_OBJECT
    QTemporaryDir temp;
    MainWindow *window = nullptr;
    int pathNumber = 0;
    static CommFrame frame(int n = 0) {
        CommFrame f; f.setFrameId(0x321); f.setBus(0); f.setReceived(true);
        f.setPayload(QByteArray::number(n).rightJustified(8, '0'));
        f.setTimeStamp(CommFrame::TimeStamp(0, qint64(n) * 100)); return f;
    }
    QString path() { return temp.filePath(QString::number(++pathNumber) + ".csv"); }
    bool start(bool filtered = false) {
        if (!FrameFileIO::beginContinuousNative(path())) return false;
        window->startContinuousLog(filtered); return true;
    }
    // A buffered QFile accepting bytes can still fail on its next flush.
    bool breakBufferedFile() {
        if (!FrameFileIO::closeContinuousNative()) return false;
        QFile backing(path());
        if (!backing.open(QIODevice::WriteOnly)) return false;
#ifdef Q_OS_WIN
        const int fd = _dup(backing.handle());
#else
        const int fd = ::dup(backing.handle());
#endif
        if (fd < 0) return false;
        FrameFileIO::continuousError.clear();
        if (!FrameFileIO::continuousFile.open(fd, QIODevice::WriteOnly, QFileDevice::DontCloseHandle)) return false;
        if (FrameFileIO::continuousFile.write("buffered tail") != 13) return false;
#ifdef Q_OS_WIN
        return _close(fd) == 0;
#else
        return ::close(fd) == 0;
#endif
    }
private slots:
    void initTestCase() {
        QVERIFY(temp.isValid());
        QCoreApplication::setOrganizationName("BlueV8-Logging-Isolated");
        QCoreApplication::setApplicationName("Logging-Regression");
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, temp.path());
        QSettings s; s.setValue("Main/MaximumFrames", 20000);
        s.setValue("LogNotes/AskOnCapture", false); s.setValue("LogNotes/AskOnSave", false);
        QVERIFY(CANConManager::getInstance()->getConnections().isEmpty());
        window = new MainWindow;
        for (auto *socket : window->connectionWindow->findChildren<QUdpSocket*>()) socket->close();
        window->show();
    }
    void cleanup() {
        if (FrameFileIO::continuousFile.isOpen()) FrameFileIO::closeContinuousNative();
        window->continuousLogging = false;
        window->model->clearFrames();
        for (auto *box : window->findChildren<QMessageBox*>()) delete box;
    }
    void cleanupTestCase() { delete window; }
    void shortWriteLatchesFirstError_data() {
        QTest::addColumn<qint64>("written");
        QTest::newRow("negative") << qint64(-1);
        QTest::newRow("zero") << qint64(0);
        QTest::newRow("partial") << qint64(3);
    }
    void shortWriteLatchesFirstError() {
        QFETCH(qint64, written);
        QVERIFY(start()); ShortLogSink sink; sink.result = written;
        QVERIFY(!FrameFileIO::writeContinuousBytes(sink, "12345678"));
        const QString first = FrameFileIO::continuousLogError(); QVERIFY(!first.isEmpty());
        QVERIFY(!FrameFileIO::writeContinuousBytes(sink, "next")); QCOMPARE(sink.calls, 1);
        QVERIFY(!FrameFileIO::closeContinuousNative());
        QCOMPARE(FrameFileIO::continuousLogError(), first);
    }
    void openFailureAndRecovery() {
        QVERIFY(!FrameFileIO::beginContinuousNative(temp.filePath("missing/log.csv")));
        QVERIFY(!FrameFileIO::continuousLogError().isEmpty());
        window->continuousLogFailed();
        QVERIFY(window->ui->lblContMsg->text().contains("FAILED"));
        QVERIFY(start()); QVERIFY(FrameFileIO::continuousLogError().isEmpty());
        QCOMPARE(window->ui->lblContMsg->text(), QString("LOGGING"));
        QVERIFY(window->stopContinuousLog());
    }
    void writeFailureStopsGui_data() {
        QTest::addColumn<bool>("filtered");
        QTest::newRow("unfiltered") << false;
        QTest::newRow("filtered") << true;
    }
    void writeFailureStopsGui() {
        QFETCH(bool, filtered); QVERIFY(start(filtered));
        window->model->setAllFilters(true);
        const QVector<CommFrame> batch{frame()};
        window->model->addFrames(nullptr, batch);
        // Closed-file failure reaches the same production GUI failure path.
        FrameFileIO::continuousFile.close();
        window->logReceivedFrame(nullptr, batch);
        QVERIFY(!window->continuousLogging);
        QCOMPARE(window->continuousFrameCount, qint64(0));
        QVERIFY(window->ui->lblContMsg->text().contains("incomplete"));
        QCOMPARE(window->findChildren<QMessageBox*>().size(), 1);
        window->logReceivedFrame(nullptr, batch);
        QCOMPARE(window->findChildren<QMessageBox*>().size(), 1);
        window->tickGUIUpdate();
        QVERIFY(window->ui->lblContMsg->text().contains("FAILED"));
    }
    void flushFailureStopsGui_data() {
        QTest::addColumn<bool>("onStop");
        QTest::newRow("periodic") << false;
        QTest::newRow("stop") << true;
    }
    void flushFailureStopsGui() {
        QFETCH(bool, onStop); QVERIFY(start()); QVERIFY(breakBufferedFile());
        if (onStop) QVERIFY(!window->stopContinuousLog());
        else { window->continuousLogFlushCounter = 8; window->tickGUIUpdate(); }
        QVERIFY(!window->continuousLogging);
        QVERIFY(!FrameFileIO::continuousLogError().isEmpty());
        QVERIFY(window->ui->lblContMsg->text().contains("incomplete"));
        QVERIFY(!FrameFileIO::continuousFile.isOpen());
    }
    void finalFlushFailureRejectsClose() {
        QVERIFY(start()); QVERIFY(breakBufferedFile());
        QCloseEvent event; window->closeEvent(&event);
        QVERIFY(!event.isAccepted()); QVERIFY(window->isVisible());
        QVERIFY(!window->continuousLogging);
        QVERIFY(window->ui->lblContMsg->text().contains("FAILED"));
    }
    void successfulRoundTripAndNewSessionCounts() {
        QVERIFY(start());
        const QVector<CommFrame> batch{frame(1), frame(2)};
        window->logReceivedFrame(nullptr, batch);
        QCOMPARE(window->continuousFrameCount, qint64(2));
        const QString filename = FrameFileIO::continuousFileName();
        QVERIFY(window->stopContinuousLog());
        QVector<CommFrame> imported;
        QVERIFY(FrameFileIO::loadNativeCSVFile(filename, &imported));
        QCOMPARE(imported.size(), 2); QCOMPARE(imported.last().payload(), batch.last().payload());
        QVERIFY(start()); QCOMPARE(window->continuousFrameCount, qint64(0));
        window->logReceivedFrame(nullptr, {frame(9)});
        QCOMPARE(window->continuousFrameCount, qint64(1));
        QVERIFY(window->stopContinuousLog());
    }
    void filteredLoggingRetainsOnlySelectedFrames() {
        QVERIFY(start(true));
        auto accepted = frame(1), rejected = frame(2); rejected.setFrameId(0x456);
        const QVector<CommFrame> batch{accepted, rejected};
        window->model->addFrames(nullptr, batch);
        window->model->setAllFilters(false);
        window->model->setFilterState(0x321, true);
        window->logReceivedFrame(nullptr, batch);
        QVERIFY(window->stopContinuousLog());
        QVector<CommFrame> imported;
        QVERIFY(FrameFileIO::loadNativeCSVFile(FrameFileIO::continuousFileName(), &imported));
        QCOMPARE(imported.size(), 1); QCOMPARE(imported.first().frameId(), quint32(0x321));
        window->model->setAllFilters(true);
    }
    void largeDisplayBatchRespectsConfiguredLimit() {
        window->model->clearFrames();
        QVector<CommFrame> burst;
        for (int n = 0; n < 22000; ++n) burst.append(frame(n));
        window->model->addFrames(nullptr, burst);
        const auto *retained = window->model->getListReference();
        qInfo() << "large_display_batch" << "incoming" << burst.size() << "retained" << retained->size();
        QCOMPARE(retained->size(), 20000);
        QCOMPARE(retained->first().payload(), burst[2000].payload());
        QCOMPARE(retained->last().payload(), burst.last().payload());
        window->model->clearFrames();
    }
    void sustainedInputThroughMainWindow() {
        QVERIFY(start());
        auto *manager = CANConManager::getInstance();
        LoggingInput input; manager->add(&input);
        std::atomic<bool> stop{false}; std::atomic<int> produced{0}, drops{0};
        std::thread producer([&] {
            QElapsedTimer pace; pace.start();
            for (int n = 0; n < 100000 && !stop; ) {
                for (int i = 0; i < 100 && n < 100000; ++i, ++n) {
                    auto *slot = input.getQueue().get();
                    if (slot) { *slot = frame(n); input.getQueue().queue(); ++produced; }
                    else ++drops;
                }
                const qint64 remaining = n / 10 - pace.elapsed(); // 10,000 frames/s
                if (remaining > 0) QThread::msleep(static_cast<unsigned long>(remaining));
            }
        });
        auto cleanup = qScopeGuard([&] { stop = true; producer.join(); manager->remove(&input); });
        qint64 received = 0; int next = 0; bool ordered = true;
        const auto observer = connect(manager, &CANConManager::framesReceived, window,
            [&](CANConnection *source, const QVector<CommFrame>& batch) {
                if (source != &input) return;
                for (const auto &f : batch) { ordered &= f.payload() == frame(next++).payload(); ++received; }
            });
        auto disconnectObserver = qScopeGuard([&] { disconnect(observer); });
        QTimer heartbeat; heartbeat.setInterval(20);
        QElapsedTimer gap; gap.start(); qint64 maxGap = 0; int beats = 0;
        connect(&heartbeat, &QTimer::timeout, window, [&] { maxGap = qMax(maxGap, gap.restart()); ++beats; });
        heartbeat.start();
        QElapsedTimer duration; duration.start();
        bool stalled = false;
        while (duration.elapsed() < 15000 && received < 100000) {
            if (!stalled && duration.elapsed() >= 2000) {
                QThread::msleep(120); // controlled GUI stall; producer continues using the real SPSC queue
                stalled = true;
            }
            QTest::qWait(10);
        }
        heartbeat.stop();
        qInfo() << "sustained_input" << "elapsed_ms" << duration.elapsed() << "produced" << produced.load()
                << "received" << received << "drops" << drops.load() << "heartbeat_max_ms" << maxGap
                << "beats" << beats << "retained_frames" << window->model->getListReference()->size();
        QCOMPARE(produced.load(), 100000); QCOMPARE(received, qint64(100000));
        QCOMPARE(drops.load(), 0); QVERIFY(ordered); QVERIFY(beats > 100); QVERIFY(maxGap < 1000);
        QVERIFY(window->model->getListReference()->size() <= 20000);
        QCOMPARE(window->continuousFrameCount, received);
        QElapsedTimer stopTime; stopTime.start();
        QVERIFY(window->stopContinuousLog());
        qInfo() << "stop_flush_ms" << stopTime.elapsed();
        QFile file(FrameFileIO::continuousFileName()); QVERIFY(file.open(QIODevice::ReadOnly));
        int lines = 0; while (!file.atEnd()) { file.readLine(); ++lines; }
        QCOMPARE(lines, 100001); // header plus every accepted input frame
    }
};
QTEST_MAIN(TestP1Logging)
#include "tst_logging.moc"
