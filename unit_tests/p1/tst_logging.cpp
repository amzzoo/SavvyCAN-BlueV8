#include <QComboBox>
#include <QtTest>
#include <QBuffer>
#include <QCloseEvent>
#include <QEventLoop>
#include <QLabel>
#include <QTableView>
#include <QBoxLayout>
#include <QPushButton>
#include <QRegularExpression>
#include <QPointer>
#include <QMessageBox>
#include <QJsonDocument>
#include <QJsonObject>
#include <QScopeGuard>
#include <QSemaphore>
#include <QTemporaryDir>
#include <atomic>
#include <thread>
#ifdef Q_OS_WIN
#include <io.h>
#else
#include <unistd.h>
#endif
#include <QCheckBox>
#include "mainwindow.h"
#include "captureerrorslot.h"
#include "framefileio.h"
#include "dbc/dbcsignaleditor.h"
#include "logging_faults.h"
#ifdef BLUEV8_PCAN_ISOLATION_TESTS
#include "fake_pcan_api.h"
#endif
#include "ui_mainwindow.h"
#include "connections/canconmanager.h"
#include "connections/connectionwindow.h"
#include "readinesspanel.h"
#include "afm/afmsimpanel.h"
#include "systemload.h"
#include "lognotesdialog.h"
#include "capturesessionspanel.h"
#include "vehiclestate.h"
#include <QAction>
#include <QToolButton>
#include "r2dialogs.h"
#include <QUrl>
#include <QCryptographicHash>
#include <QProgressDialog>
#include "appupdate.h"
#include "local_http.h"
#include <QtTest/qtestspontaneevent.h>
#if defined(BLUEV8_PCAN_TEST_HOOKS) || defined(BLUEV8_PCAN_ISOLATION_TESTS)
#include "connections/pcanruntime.h"
#include "../qtest_serialized_messages.h"
#endif

// Issue #15 item 6: the count on the main window's Start button, "Start (N)"; -1 when it says something else.
#ifdef BLUEV8_PCAN_ISOLATION_TESTS
static int startsShown(const QPushButton* button)
{
    const auto match = QRegularExpression(QStringLiteral("^Start \\((\\d+)\\)$")).match(button->text());
    return match.hasMatch() ? match.captured(1).toInt() : -1;
}
#endif

// Only the input source is synthetic; the queue, manager, model, GUI timers,
// file serialization and QFile are the production implementations.
class LoggingInput : public CANConnection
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

// Force completion after the state snapshot is taken and before it is returned.
// No timer, random delay or production test hook determines the interleaving.
class CloseRaceInput final : public LoggingInput
{
    const int kind; // 0 Start, 1 Stop, 2 Retirement
    mutable QSemaphore snapshotRead, emitted;
    std::atomic<bool> completed{false}, retired{false}, canceled{false};
    std::thread worker;
public:
    mutable std::atomic<bool> armed{false};
    mutable bool emissionObserved = false;
    int shutdownRequests = 0;
    explicit CloseRaceInput(int phase) : kind(phase), worker([this] {
        snapshotRead.acquire();
        if (canceled.load()) return;
        completed = true;
        if (kind == 2) retired = true;
        if (kind == 0) emit captureStartFinished(1);
        else emit captureControlFinished(1);
        emitted.release();
    }) {}
    ~CloseRaceInput() override {
        canceled = true; snapshotRead.release(); worker.join();
    }
    CaptureControlState captureControlState() const override {
        CaptureControlState info;
        info.supported = true; info.retirementReady = retired.load();
        const bool inFlight = !completed.load();
        info.startInFlight = inFlight && kind == 0;
        info.stopInFlight = inFlight && kind != 0;
        info.retirementInFlight = info.stopInFlight && kind == 2;
        if (armed.exchange(false)) {
            snapshotRead.release();
            emissionObserved = emitted.tryAcquire(1,1500);
        }
        return info; // deliberately return the snapshot taken before completion
    }
    bool requestCaptureShutdown() override {
        ++shutdownRequests; retired = true;
        emit captureControlFinished(2); // exercise immediate completion too
        return true;
    }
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
    void chooseLog(bool filtered, bool accept, const QString &filename = {}) {
        QTimer::singleShot(0, window, [=] {
            auto *dialog = qobject_cast<QFileDialog*>(QApplication::activeModalWidget());
            if (!dialog) qFatal("Expected the production file dialog");
            if (!accept) { dialog->reject(); return; }
            dialog->setDirectory(temp.path());
            dialog->selectFile(filename);
            if (!QMetaObject::invokeMethod(dialog, "accept", Qt::DirectConnection))
                qFatal("Could not accept the production file dialog");
        });
        if (filtered) window->handleContinousLoggingFiltered();
        else window->handleContinousLogging();
    }
    QByteArray readFile(const QString &filename) {
        QFile file(filename);
        if (!file.open(QIODevice::ReadOnly)) return {};
        return file.readAll();
    }
    void assertFailedGui() {
        QVERIFY(!window->continuousLogging);
        QVERIFY(!FrameFileIO::continuousFile.isOpen());
        QVERIFY(!FrameFileIO::continuousLogError().isEmpty());
        QVERIFY(window->ui->lblContMsg->text().contains("FAILED"));
        QVERIFY(window->ui->lblContMsg->text().contains("incomplete"));
        QVERIFY(window->ui->actionSave_Continuous_Logfile->text().startsWith("Start"));
        QVERIFY(window->ui->actionSave_Continuous_Filtered_Logfile->text().startsWith("Start"));
    }
    // A buffered QFile can accept bytes before the OS rejects the flush.
    // Keep a valid read-only descriptor: invalid CRT descriptors can fail-fast on Windows.
    bool breakBufferedFile() {
        if (!FrameFileIO::closeContinuousNative()) return false;
        QFile backing(FrameFileIO::continuousFileName());
        if (!backing.open(QIODevice::ReadOnly)) return false;
#ifdef Q_OS_WIN
        const int fd = _dup(backing.handle());
#else
        const int fd = ::dup(backing.handle());
#endif
        if (fd < 0) return false;
        FrameFileIO::continuousError.clear();
        if (!FrameFileIO::continuousFile.open(fd, QIODevice::WriteOnly, QFileDevice::AutoCloseHandle)) {
#ifdef Q_OS_WIN
            _close(fd);
#else
            ::close(fd);
#endif
            return false;
        }
        return FrameFileIO::continuousFile.write("buffered tail") == 13;
    }
private slots:
    void initTestCase() {
        BlueV8Test::serializeQtTestMessages();
        QVERIFY(temp.isValid());
        QCoreApplication::setOrganizationName("BlueV8-Logging-Isolated");
        QCoreApplication::setApplicationName("Logging-Regression");
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, temp.path());
        QSettings s; s.setValue("Main/MaximumFrames", 20000);
        s.setValue("LogNotes/AskOnCapture", false); s.setValue("LogNotes/AskOnSave", false);
        // Issue #22: these tests add their own connections, so no default PCAN connection in the list.
        s.setValue("Main/FieldDefaultsVersion", 1); s.setValue("Main/SaveRestoreConnections", false);
        QVERIFY(CANConManager::getInstance()->getConnections().isEmpty());
        AfmSimPanel::answerForTest = [](const QString &) { return true; }; // the AFM logic question at Start Capture
#if defined(BLUEV8_PCAN_TEST_HOOKS) || defined(BLUEV8_PCAN_ISOLATION_TESTS)
        // Before the window: its first readiness check already runs on a background thread.
        PcanRuntime::setCheckForTest([](bool) { return QList<Readiness::Item>{}; });
#endif
        window = new MainWindow;
        // Issue #4 7534909702: "Send frames" is checked by default and then Start needs a PCAN that
        // can transmit (the FakeApi one cannot). These tests are the capture-only path (unchecked);
        // Start with sending is covered by tst_afm mainWindowStartCaptureSendSession.
        if (auto *send = window->findChild<QCheckBox*>(QStringLiteral("sendFrames"))) send->setChecked(false);
        // Issue #2: the pre-Start check itself is covered by the D2 suite. Here it must not
        // depend on the runner's disk, battery or PCAN runtime, and must never open a dialog.
        window->readinessPanel->systemChecksForTest = [](const QString&) { return QList<Readiness::Item>{}; };
        window->readinessPanel->messageForTest = [](const QString&, const QString&, bool) { return int(QMessageBox::Yes); };
        for (auto *socket : window->connectionWindow->findChildren<QUdpSocket*>()) socket->close();
        window->show();
    }
    void init() {
        P1LoggingFaults::reset();
        // Accepted-close tests deliberately keep QApplication alive and re-show
        // this shared window; a new test begins a new close transaction.
        window->mClosePrepared = false;
        window->mClosePending = false;
        window->mClosePreflightInProgress = false;
        window->mCloseConfirmedDBC.clear();
        window->mFailedCSVs.clear();
        window->mCSVFailureRevision = 0;
    }
    void cleanup() {
        if (FrameFileIO::continuousFile.isOpen()) FrameFileIO::closeContinuousNative();
        window->continuousLogging = false;
        // The sender caches frames through queued framesUpdated callbacks and
        // borrows the model's vector. Drain those reads before this fixture
        // destroys its contents for the next data row.
        QVERIFY(QMetaObject::invokeMethod(window->frameSender, [] {}, Qt::BlockingQueuedConnection));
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
    void signalBitfieldDirtyRevision_data() {
        QTest::addColumn<int>("type"); QTest::addColumn<int>("clicked");
        QTest::addColumn<int>("expected"); QTest::addColumn<bool>("dirty");
        QTest::newRow("integer-clean") << int(UNSIGNED_INT) << 12 << 12 << false;
        QTest::newRow("integer-dirty") << int(UNSIGNED_INT) << 12 << 12 << true;
        QTest::newRow("single-clamped") << int(SP_FLOAT) << 63 << 39 << false;
        QTest::newRow("double-clamped") << int(DP_FLOAT) << 63 << 7 << true;
    }
    void signalBitfieldDirtyRevision() {
        QFETCH(int,type); QFETCH(int,clicked); QFETCH(int,expected); QFETCH(bool,dirty);
        const int index=window->dbcHandler->getFileCount(); window->dbcHandler->createBlankFile();
        auto cleanup=qScopeGuard([&] { window->dbcHandler->removeDBCFile(index); });
        auto* file=window->dbcHandler->getFileByIdx(index);
        DBC_MESSAGE message; message.len=8;
        auto deleteSignals=qScopeGuard([&] { delete message.sigHandler; });
        DBC_NODE node; node.name="Receiver";
        DBC_SIGNAL signal; signal.name="Bitfield"; signal.startBit=0; signal.receiver=&node;
        signal.parentMessage=&message; signal.valType=DBC_SIG_VAL_TYPE(type);
        signal.signalSize=type==SP_FLOAT ? 32 : type==DP_FLOAT ? 64 : 1;
        QVERIFY(message.sigHandler->addSignal(&signal));
        DBCSignalEditor editor; editor.setFileIdx(index); editor.setMessageRef(&message);
        editor.setSignalRef(&signal); editor.refreshView();
        file->clearDirtyFlag(); if (dirty) file->setDirtyFlag();
        const auto before=file->getDirtyRevision();
        QVERIFY(QMetaObject::invokeMethod(&editor,"bitfieldLeftClicked",Q_ARG(int,clicked)));
        QCOMPARE(signal.startBit,expected); QVERIFY(file->getDirtyFlag());
        QCOMPARE(file->getDirtyRevision(),before+1);
        QVERIFY(QMetaObject::invokeMethod(&editor,"bitfieldLeftClicked",Q_ARG(int,clicked)));
        QCOMPARE(signal.startBit,expected); QCOMPARE(file->getDirtyRevision(),before+1);
        // An unchanged (including clamped) click must not add another undo entry.
        QTest::keyRelease(&editor,Qt::Key_Z,Qt::ControlModifier);
        QCOMPARE(signal.startBit,0);
        file->setDirtyFlag(); const auto revision=file->getDirtyRevision();
        QTest::keyRelease(&editor,Qt::Key_Z,Qt::ControlModifier);
        QVERIFY(file->getDirtyFlag()); QCOMPARE(file->getDirtyRevision(),revision);
    }
    void signalEmptyUndoPreservesDirty() {
        const int index=window->dbcHandler->getFileCount(); window->dbcHandler->createBlankFile();
        auto cleanup=qScopeGuard([&] { window->dbcHandler->removeDBCFile(index); });
        auto* file=window->dbcHandler->getFileByIdx(index);
        DBCSignalEditor editor; editor.setFileIdx(index);
        file->setDirtyFlag(); file->setDirtyFlag();
        const auto revision=file->getDirtyRevision();
        QTest::keyRelease(&editor,Qt::Key_Z,Qt::ControlModifier);
        QVERIFY(file->getDirtyFlag()); QCOMPARE(file->getDirtyRevision(),revision);
    }
    void captureCloseCompletionRace_data() {
        QTest::addColumn<int>("kind");
        QTest::newRow("Start") << 0; QTest::newRow("Stop") << 1; QTest::newRow("Retirement") << 2;
    }
    void captureCloseCompletionRace() {
        QFETCH(int,kind); QEventLoopLocker keepQtTestAlive;
        CloseRaceInput capture(kind);
        auto* manager=CANConManager::getInstance(); manager->add(&capture);
        // Completion must drive progress without the periodic fallback check.
        window->updateTimer.stop();
        auto cleanup=qScopeGuard([&] {
            window->mClosePending=false; manager->remove(&capture);
            window->updateTimer.start(); window->show();
        });
        window->mClosePrepared=true; window->mClosePending=true; capture.armed=true;
        window->checkPendingCaptureClose();
        QVERIFY(capture.emissionObserved); QVERIFY(window->mClosePending);
        QTRY_VERIFY_WITH_TIMEOUT(!window->isVisible(),1500);
        QVERIFY(!window->mClosePending); QCOMPARE(capture.shutdownRequests,kind==2 ? 0 : 1);
    }
    void multipleCSVFailuresAcknowledgement_data() {
        QTest::addColumn<QString>("newFailure");
        QTest::newRow("no-new-failure") << QString();
        QTest::newRow("new-C-during-confirmation") << QString("C.csv");
        QTest::newRow("same-file-during-confirmation") << QString("A.csv");
    }
    void multipleCSVFailuresAcknowledgement() {
        QFETCH(QString,newFailure); QEventLoopLocker keepQtTestAlive;
        const auto failCSV=[&](const QString& name) {
            QVERIFY(FrameFileIO::beginContinuousNative(temp.filePath(name)));
            window->startContinuousLog(false);
            if (name == "B.csv") {
                P1LoggingFaults::failWrite(P1LoggingFaults::writeCalls()+1,-1);
                window->logReceivedFrame(nullptr,{frame(1)});
                QVERIFY(!window->continuousLogging);
            } else {
                P1LoggingFaults::failFlush(P1LoggingFaults::flushCalls()+1);
                QVERIFY(!window->stopContinuousLog());
            }
        };
        failCSV("A.csv"); failCSV("B.csv");
        QCOMPARE(window->mFailedCSVs.size(),2);
        const auto original=window->mFailedCSVs;
        QVERIFY(original[0].error != original[1].error);
        const auto answer=[&](QMessageBox::StandardButton reply, bool addFailure) {
            QTimer::singleShot(0,window,[&,reply,addFailure] {
                auto* box=qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
                QVERIFY(box); QCOMPARE(box->defaultButton(),box->button(QMessageBox::No));
                for (const auto& failure : original) {
                    QVERIFY(box->text().contains(failure.filename));
                    QVERIFY(box->text().contains(failure.error));
                }
                if (addFailure) failCSV(newFailure);
                QTest::mouseClick(box->button(reply),Qt::LeftButton);
            });
        };
        answer(QMessageBox::No,false);
        QCloseEvent canceled; window->closeEvent(&canceled); QVERIFY(!canceled.isAccepted());
        QCOMPARE(window->mFailedCSVs.size(),2);
        for (int i=0;i<2;++i) {
            QCOMPARE(window->mFailedCSVs[i].id,original[i].id);
            QCOMPARE(window->mFailedCSVs[i].filename,original[i].filename);
            QCOMPARE(window->mFailedCSVs[i].error,original[i].error);
        }
        answer(QMessageBox::Yes,!newFailure.isEmpty());
        QCloseEvent accepted; window->closeEvent(&accepted);
        if (newFailure.isEmpty()) {
            QVERIFY(accepted.isAccepted()); QVERIFY(window->mFailedCSVs.isEmpty());
        } else {
            QVERIFY(!accepted.isAccepted()); QCOMPARE(window->mFailedCSVs.size(),1);
            const auto pending=window->mFailedCSVs.first();
            QCOMPARE(pending.filename,temp.filePath(newFailure)); QVERIFY(pending.id>original.last().id);
            // Only the new record may appear on subsequent confirmations.
            const auto answerNew=[&](QMessageBox::StandardButton reply) {
                QTimer::singleShot(0,window,[&,reply] {
                    auto* box=qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
                    QVERIFY(box); QVERIFY(box->text().contains(pending.filename));
                    QVERIFY(box->text().contains(pending.error));
                    QVERIFY(!box->text().contains(temp.filePath("B.csv")));
                    QTest::mouseClick(box->button(reply),Qt::LeftButton);
                });
            };
            answerNew(QMessageBox::No);
            QCloseEvent no; window->closeEvent(&no); QVERIFY(!no.isAccepted());
            QCOMPARE(window->mFailedCSVs.size(),1); QCOMPARE(window->mFailedCSVs.first().id,pending.id);
            answerNew(QMessageBox::Yes);
            QCloseEvent yes; window->closeEvent(&yes); QVERIFY(yes.isAccepted());
            QVERIFY(window->mFailedCSVs.isEmpty());
        }
        window->show();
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
    void headerFailures_data() {
        QTest::addColumn<bool>("flush"); QTest::addColumn<qint64>("written");
        QTest::newRow("header-negative") << false << qint64(-1);
        QTest::newRow("header-short") << false << qint64(3);
        QTest::newRow("header-flush") << true << qint64(0);
    }
    void headerFailures() {
        QFETCH(bool, flush); QFETCH(qint64, written);
        const QString filename = path();
        if (flush) P1LoggingFaults::failFlush(1);
        else P1LoggingFaults::failWrite(1, written);
        chooseLog(false, true, filename);
        assertFailedGui();
        QCOMPARE(window->continuousFrameCount, qint64(0));
        QCOMPARE(P1LoggingFaults::writeCalls(), 1);
        const QByteArray partial = readFile(filename);
        QVERIFY(QFile::exists(filename));
        if (!flush) QCOMPARE(partial, QByteArray("Time Stamp").left(qMax(qint64(0), written)));
        else QVERIFY(partial.startsWith("Time Stamp,ID,") && partial.endsWith('\n'));
        const QString first = FrameFileIO::continuousLogError();
        window->logReceivedFrame(nullptr, {frame(99)});
        QCOMPARE(P1LoggingFaults::writeCalls(), 1);
        QCOMPARE(readFile(filename), partial);
        QCOMPARE(FrameFileIO::continuousLogError(), first);
    }
    void nthRowFailure_data() {
        QTest::addColumn<int>("nth"); QTest::addColumn<qint64>("written"); QTest::addColumn<bool>("filtered");
        QTest::newRow("first-row-negative") << 1 << qint64(-1) << false;
        QTest::newRow("third-row-negative") << 3 << qint64(-1) << false;
        QTest::newRow("third-row-short") << 3 << qint64(7) << false;
        QTest::newRow("filtered-third-row-short") << 3 << qint64(7) << true;
    }
    void nthRowFailure() {
        QFETCH(int, nth); QFETCH(qint64, written); QFETCH(bool, filtered);
        const QVector<CommFrame> baseline{frame(10), frame(11)};
        const QVector<CommFrame> batch{frame(20), frame(21), frame(22), frame(23)};
        auto all = baseline; all += batch;
        window->model->addFrames(nullptr, all); window->model->setAllFilters(true);
        const QString goldenPath = path();
        QVERIFY(FrameFileIO::saveNativeCSVFile(goldenPath, &all));
        const QList<QByteArray> lines = readFile(goldenPath).split('\n');
        QVERIFY(start(filtered));
        const QString filename = FrameFileIO::continuousFileName();
        window->logReceivedFrame(nullptr, baseline);
        QVERIFY(FrameFileIO::flushContinuousNative());
        const qint64 priorCount = window->continuousFrameCount;
        const int priorWrites = P1LoggingFaults::writeCalls();
        P1LoggingFaults::failWrite(priorWrites + nth, written);
        window->logReceivedFrame(nullptr, batch);
        assertFailedGui();
        QCOMPARE(window->continuousFrameCount, priorCount); // no whole-batch success
        QCOMPARE(P1LoggingFaults::writeCalls(), priorWrites + nth);
        QByteArray expected;
        for (int i = 0; i < 1 + baseline.size() + nth - 1; ++i) expected += lines[i] + '\n';
        if (written > 0) expected += (lines[baseline.size() + nth] + '\n').left(written);
        QCOMPARE(readFile(filename), expected);
        const QString first = FrameFileIO::continuousLogError();
        window->logReceivedFrame(nullptr, batch);
        QVERIFY(!FrameFileIO::writeContinuousNative(&batch, 0));
        QCOMPARE(P1LoggingFaults::writeCalls(), priorWrites + nth);
        QCOMPARE(readFile(filename), expected); QCOMPARE(FrameFileIO::continuousLogError(), first);
        const int warnings = window->findChildren<QMessageBox*>().size();
        QVERIFY(!window->stopContinuousLog());
        QCOMPARE(window->findChildren<QMessageBox*>().size(), warnings);
        P1LoggingFaults::reset();
        const QString restarted = path(); chooseLog(false, true, restarted);
        QVERIFY(window->continuousLogging); QVERIFY(FrameFileIO::continuousLogError().isEmpty());
        QCOMPARE(window->continuousFrameCount, qint64(0));
        window->logReceivedFrame(nullptr, {frame(88)});
        QCOMPARE(window->continuousFrameCount, qint64(1));
        QVERIFY(window->stopContinuousLog());
        QCOMPARE(readFile(filename), expected); // restart never rewrites the failed file
        QVector<CommFrame> parsed; QVERIFY(FrameFileIO::loadNativeCSVFile(restarted, &parsed));
        QCOMPARE(parsed.size(), 1); QCOMPARE(parsed.first().payload(), frame(88).payload());
    }
    void emptyAndSingleBatch() {
        QVERIFY(start());
        const int priorWrites = P1LoggingFaults::writeCalls();
        window->logReceivedFrame(nullptr, {});
        QCOMPARE(P1LoggingFaults::writeCalls(), priorWrites);
        QCOMPARE(window->continuousFrameCount, qint64(0)); QVERIFY(window->continuousLogging);
        window->logReceivedFrame(nullptr, {frame(3)});
        QCOMPARE(window->continuousFrameCount, qint64(1));
        QVERIFY(window->stopContinuousLog());
        QVector<CommFrame> parsed;
        QVERIFY(FrameFileIO::loadNativeCSVFile(FrameFileIO::continuousFileName(), &parsed));
        QCOMPARE(parsed.size(), 1); QCOMPARE(parsed.first().payload(), frame(3).payload());
    }
    void displayCapacityBoundaries_data() {
        QTest::addColumn<int>("count");
        QTest::newRow("below") << 19999; QTest::newRow("at") << 20000;
        QTest::newRow("above") << 20001; QTest::newRow("double-above") << 40001;
    }
    void displayCapacityBoundaries() {
        QFETCH(int, count); QVector<CommFrame> batch;
        for (int n = 0; n < count; ++n) batch.append(frame(n));
        window->model->addFrames(nullptr, batch);
        const auto *retained = window->model->getListReference();
        QVERIFY(!retained->isEmpty()); QVERIFY(retained->size() <= 20000);
        if (count <= 20000) QCOMPARE(retained->size(), count);
        const int first = count - retained->size();
        for (int i = 0; i < retained->size(); ++i)
            QCOMPARE(retained->at(i).payload(), frame(first + i).payload());
    }
    void repeatedStopIsIdempotent() {
        QVERIFY(start()); window->logReceivedFrame(nullptr, {frame(1)});
        QVERIFY(window->stopContinuousLog());
        const QString filename = FrameFileIO::continuousFileName(); const QByteArray bytes = readFile(filename);
        const int flushes = P1LoggingFaults::flushCalls();
        QVERIFY(window->stopContinuousLog());
        QVERIFY(FrameFileIO::continuousLogError().isEmpty());
        QCOMPARE(P1LoggingFaults::flushCalls(), flushes);
        QCOMPARE(window->findChildren<QMessageBox*>().size(), 0);
        QCOMPARE(readFile(filename), bytes);
    }
    // Issue #2 (Codex 7489571132): the real menu Stop asks for notes only when capture notes are
    // chosen (default off); the save-log setting no longer opens it.
    void stopNotesDialogFollowsCaptureSetting() {
        QSettings s;
        auto restore = qScopeGuard([] { QSettings r; r.setValue("LogNotes/AskOnCapture", false); r.setValue("LogNotes/AskOnSave", false); });
        int shown = 0;
        QTimer closer; closer.setInterval(10);
        connect(&closer, &QTimer::timeout, window, [&] {
            if (auto* d = qobject_cast<LogNotesDialog*>(QApplication::activeModalWidget())) { ++shown; d->reject(); }
        });
        closer.start();
        s.remove("LogNotes/AskOnCapture"); s.setValue("LogNotes/AskOnSave", true); // defaults; save-log asking on
        QVERIFY(!LogNotesDialog::askOnCapture());
        chooseLog(false, true, path());
        QVERIFY(window->continuousLogging);
        window->logReceivedFrame(nullptr, {frame(0)});
        window->handleContinousLogging(); // actual menu Stop
        QVERIFY(!window->continuousLogging); QCOMPARE(shown, 0);
        chooseLog(false, true, path()); // Start with capture notes still off: no Start dialog either
        QVERIFY(window->continuousLogging); QCOMPARE(shown, 0);
        s.setValue("LogNotes/AskOnCapture", true); // chosen in Preferences during the capture
        window->logReceivedFrame(nullptr, {frame(1)});
        window->handleContinousLogging();
        QVERIFY(!window->continuousLogging); QCOMPARE(shown, 1); // the Stop dialog, closed = no notes
    }
    void menuStartStopAndModeSwitch() {
        QStringList files;
        for (int cycle = 0; cycle < 3; ++cycle) {
            const QString filename = path(); files.append(filename);
            chooseLog(false, true, filename);
            QVERIFY(window->continuousLogging); QCOMPARE(window->continuousFrameCount, qint64(0));
            window->logReceivedFrame(nullptr, {frame(cycle)});
            window->handleContinousLogging(); // actual menu Stop, no dialog when notes disabled
            QVERIFY(!window->continuousLogging); QCOMPARE(window->continuousFrameCount, qint64(1));
        }
        for (int i = 0; i < files.size(); ++i) {
            QVector<CommFrame> parsed; QVERIFY(FrameFileIO::loadNativeCSVFile(files[i], &parsed));
            QCOMPARE(parsed.size(), 1); QCOMPARE(parsed[0].payload(), frame(i).payload());
        }
        const QVector<CommFrame> pair{frame(4), frame(5)};
        window->model->addFrames(nullptr, pair); window->model->setAllFilters(true);
        const QString ordinary = path(), filtered = path(), last = path();
        chooseLog(false, true, ordinary); window->logReceivedFrame(nullptr, {pair.first()});
        chooseLog(true, true, filtered);
        QVERIFY(window->continuousLogging && window->continuousLoggingUseFilter);
        window->logReceivedFrame(nullptr, {pair.last()});
        chooseLog(false, true, last);
        QVERIFY(window->continuousLogging && !window->continuousLoggingUseFilter);
        QCOMPARE(window->continuousFrameCount, qint64(0));
        window->handleContinousLogging();
        for (const auto &filename : {ordinary, filtered}) {
            QVector<CommFrame> parsed; QVERIFY(FrameFileIO::loadNativeCSVFile(filename, &parsed));
            QCOMPARE(parsed.size(), 1);
        }
    }
    void cancelLogCreation_data() {
        QTest::addColumn<bool>("switching"); QTest::addColumn<bool>("failed");
        QTest::newRow("idle") << false << false;
        QTest::newRow("switch-mode") << true << false;
        QTest::newRow("after-failure") << false << true;
    }
    void cancelLogCreation() {
        QFETCH(bool, switching); QFETCH(bool, failed);
        QString previous; QByteArray before;
        if (switching || failed) {
            QVERIFY(start()); previous = FrameFileIO::continuousFileName();
            if (failed) {
                P1LoggingFaults::failWrite(P1LoggingFaults::writeCalls() + 1, -1);
                window->logReceivedFrame(nullptr, {frame(7)});
            } else window->logReceivedFrame(nullptr, {frame(7)});
        }
        const int warnings = window->findChildren<QMessageBox*>().size();
        const QString label = window->ui->lblContMsg->text();
        chooseLog(switching, false);
        QVERIFY(!window->continuousLogging); QVERIFY(!FrameFileIO::continuousFile.isOpen());
        QVERIFY(FrameFileIO::continuousLogError().isEmpty()); // cancellation is not an I/O error
        QCOMPARE(window->findChildren<QMessageBox*>().size(), warnings);
        if (failed) QCOMPARE(window->ui->lblContMsg->text(), label);
        if (switching) {
            QVector<CommFrame> parsed; QVERIFY(FrameFileIO::loadNativeCSVFile(previous, &parsed));
            QCOMPARE(parsed.size(), 1); QCOMPARE(parsed[0].payload(), frame(7).payload());
        }
    }
    // savvycan-cap#7 (maintainer 22:49): File > Restart (just above Exit) closes as X does. Only the
    // close that ends the program hands main() this program and its arguments; a cancelled close
    // starts nothing, and neither does a later Exit.
    void restartUsesTheCloseFlow() {
        QEventLoopLocker keepQtTestAlive;
        window->show();
        auto* restart = window->findChild<QAction*>(QStringLiteral("actionRestart"));
        QVERIFY(restart);
        const auto actions = window->ui->menuFile->actions();
        QCOMPARE(actions.indexOf(restart) + 1, actions.indexOf(window->ui->actionExit_Application));
        // savvycan-cap#4 7836375586: a Restart button right of the Send settings button.
        auto* button = window->findChild<QPushButton*>(QStringLiteral("btnRestart"));
        auto* settings = window->findChild<QPushButton*>(QStringLiteral("openSettings"));
        QVERIFY(button && settings);
        QCOMPARE(button->text(), QStringLiteral("Restart"));
        QBoxLayout* row = nullptr;
        for (QWidget* w = settings->parentWidget(); w && !row; w = w->parentWidget())
            for (auto* box : w->findChildren<QBoxLayout*>())
                if (box->indexOf(settings) >= 0) { row = box; break; }
        QVERIFY(row);
        QCOMPARE(row->indexOf(button), row->indexOf(settings) + 1);
        const int index = window->dbcHandler->getFileCount(); window->dbcHandler->createBlankFile();
        auto* file = window->dbcHandler->getFileByIdx(index); QVERIFY(file);
        file->setDirtyFlag();
        auto reply = QMessageBox::No; int questions = 0;
        QTimer answers;
        connect(&answers, &QTimer::timeout, this, [&] {
            if (auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) {
                ++questions; QTest::mouseClick(box->button(reply), Qt::LeftButton);
            }
        });
        auto cleanup = qScopeGuard([&] {
            answers.stop();
            window->dbcHandler->removeDBCFile(index);
            window->mStartAfterExit = {}; window->mStartAfterClose = {};
            window->show();
        });
        answers.start(10);
        const auto newClose = [&] { window->mClosePrepared = false; window->mCloseConfirmedDBC.clear(); window->show(); };
        restart->trigger(); // "Unsaved DBC ... Really close without saving?" No
        QCOMPARE(questions, 1);
        QVERIFY(window->isVisible());
        QVERIFY(window->mStartAfterClose.program.isEmpty()); QVERIFY(window->startAfterExit().program.isEmpty());
        reply = QMessageBox::Yes;
        window->ui->actionExit_Application->trigger();
        QTRY_VERIFY_WITH_TIMEOUT(!window->isVisible(), 2000);
        QCOMPARE(questions, 2);
        QVERIFY(window->startAfterExit().program.isEmpty());
        newClose();
        restart->trigger();
        QTRY_VERIFY_WITH_TIMEOUT(!window->isVisible(), 2000);
        QCOMPARE(questions, 3);
        QCOMPARE(window->startAfterExit().program, QCoreApplication::applicationFilePath());
        QCOMPARE(window->startAfterExit().arguments, QCoreApplication::arguments().mid(1));
    }
    // savvycan-cap#7 (maintainer 22:48): the question at start. Later: nothing. Download: an installer
    // that does not match GitHub's SHA-256 is not installed (the reason is shown, nothing is started);
    // a matching one closes the program as X does and main() then starts it (and checks it once more).
    // Review: the installer goes into a folder of the test's own, not %TEMP%\BlueV8-update.
    void updateQuestionDownloadsThenCloses() {
        QEventLoopLocker keepQtTestAlive;
        window->show();
        LocalHttp http;
        const QByteArray installer = QByteArray("MZ BlueV8 test installer ").repeated(4000);
        const QString sha = QString::fromLatin1(QCryptographicHash::hash(installer, QCryptographicHash::Sha256).toHex());
        http.answers["/good.exe"] = {200, installer};
        http.answers["/changed.exe"] = {200, installer.left(installer.size() - 1) + 'x'};
        QTemporaryDir folder; QVERIFY(folder.isValid());
        const QString path = folder.filePath("BlueV8-update/BlueV8-Setup-x64.exe");
        QString choice; QStringList texts, defaults;
        QTimer answers;
        connect(&answers, &QTimer::timeout, this, [&] {
            auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
            if (!box) return;
            texts.append(box->text());
            defaults.append(box->defaultButton() ? box->defaultButton()->text() : QString());
            QAbstractButton* press = box->button(QMessageBox::Ok); // the warning
            for (auto* button : box->buttons()) if (button->text() == choice) press = button;
            if (press) press->click();
        });
        QList<AppUpdater*> updaters;
        auto cleanup = qScopeGuard([&] {
            answers.stop();
            qDeleteAll(updaters);
            window->mStartAfterExit = {}; window->mStartAfterClose = {}; window->mClosePrepared = false;
            window->show();
        });
        answers.start(10);
        const auto offer = [&](const QString& file) { // as MainWindow::checkForUpdate, from this server
            http.answers["/latest"] = {200, releaseJson("installer-V242.278", http.url(file), "sha256:" + sha)};
            auto* updater = new AppUpdater(AppUpdate::parseVersion("V242.277"), window);
            updaters.append(updater);
            connect(updater, &AppUpdater::newerVersion, window, [this, updater, path] { window->offerUpdate(updater, path); });
            updater->check(QUrl(http.url("/latest")));
        };
        const QString question = "A new version V242.278 is available. Download the update?";
        choice = "Later";
        offer("/good.exe");
        QTRY_COMPARE_WITH_TIMEOUT(texts, QStringList{question}, 5000);
        QCOMPARE(defaults, QStringList{"Later"}); // review M2: Enter does not download
        QTest::qWait(200);
        QCOMPARE(http.requests, 1); // nothing downloaded
        QVERIFY(!window->findChild<QProgressDialog*>(QStringLiteral("updateProgress")));
        QVERIFY(window->isVisible()); QVERIFY(window->mStartAfterClose.program.isEmpty());

        texts.clear(); choice = "Download";
        offer("/changed.exe");
        QTRY_COMPARE_WITH_TIMEOUT(texts.size(), 2, 5000);
        QCOMPARE(texts[0], question);
        QVERIFY2(texts[1].startsWith("BlueV8 V242.278 was not installed.") && texts[1].contains("SHA-256") && texts[1].contains(sha),
                 qPrintable(texts[1]));
        QVERIFY(!QFile::exists(path));
        QVERIFY(!window->findChild<QProgressDialog*>(QStringLiteral("updateProgress")));
        QVERIFY(window->isVisible()); QVERIFY(window->mStartAfterClose.program.isEmpty());
        QVERIFY(window->startAfterExit().program.isEmpty());

        texts.clear();
        offer("/good.exe");
        QTRY_VERIFY_WITH_TIMEOUT(!window->isVisible(), 5000);
        QCOMPARE(texts, QStringList{question});
        QCOMPARE(window->startAfterExit().program, path);
        QVERIFY(window->startAfterExit().arguments.isEmpty());
        QCOMPARE(window->startAfterExit().sha256, sha.toLatin1()); // main() checks it again before starting it
        QFile got(path); QVERIFY(got.open(QIODevice::ReadOnly)); QCOMPARE(got.readAll(), installer);
    }
private:
    // savvycan-cap#7 update tests: offers the update from `http` (whose /latest names `file`), as
    // MainWindow::checkForUpdate does, downloading into `path`; Download is chosen. The updater is
    // deleted by the caller.
    AppUpdater* offerFrom(LocalHttp& http, const QString& file, const QByteArray& sha, const QString& path) {
        http.answers["/latest"] = {200, releaseJson("installer-V242.278", http.url(file), "sha256:" + QString::fromLatin1(sha))};
        auto* updater = new AppUpdater(AppUpdate::parseVersion("V242.277"), window);
        connect(updater, &AppUpdater::newerVersion, window, [this, updater, path] { window->offerUpdate(updater, path); });
        updater->check(QUrl(http.url("/latest")));
        return updater;
    }
    QProgressDialog* updateWindow() const { return window->findChild<QProgressDialog*>(QStringLiteral("updateProgress")); }
    bool updateWaits() const { // downloaded and verified, waiting for the work to end
        auto* progress = updateWindow();
        return progress && progress->isVisible() && progress->labelText().contains("it installs once the current work has ended");
    }
    bool updateTicks(int count) { // the window's update timer, which checks whether the install can go on
        QSignalSpy ticks(&window->updateTimer, &QTimer::timeout);
        return QTest::qWaitFor([&] { return ticks.count() >= count; }, 10000);
    }
private slots:
    // Review H1: a verified installer does not close the program while work is under way (here a dialog
    // is open; an R2 upload in updateCancelLeavesNothing; a capture in the isolation build): it waits,
    // its window says so in one line, and the program closes and installs once the work has ended.
    void updateWaitsWhileBusy() {
        QEventLoopLocker keepQtTestAlive;
        window->show();
        LocalHttp http;
        const QByteArray installer = QByteArray("MZ BlueV8 test installer ").repeated(4000);
        const QByteArray sha = QCryptographicHash::hash(installer, QCryptographicHash::Sha256).toHex();
        http.answers["/good.exe"] = {200, installer};
        QTemporaryDir folder; QVERIFY(folder.isValid());
        const QString path = folder.filePath("BlueV8-Setup-x64.exe");
        QStringList texts;
        QTimer answers;
        connect(&answers, &QTimer::timeout, this, [&] {
            auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
            if (!box) return;
            texts.append(box->text());
            for (auto* button : box->buttons()) if (button->text() == "Download") { button->click(); return; }
            if (auto* ok = box->button(QMessageBox::Ok)) ok->click();
        });
        QDialog busy(window); busy.setModal(true); // stands for any dialog left open
        std::unique_ptr<AppUpdater> updater;
        auto cleanup = qScopeGuard([&] {
            answers.stop(); busy.close();
            delete updateWindow();
            updater.reset();
            window->mStartAfterExit = {}; window->mStartAfterClose = {}; window->mClosePrepared = false;
            window->show();
        });
        busy.show();
        QCOMPARE(QApplication::activeModalWidget(), static_cast<QWidget*>(&busy));
        answers.start(10);
        updater.reset(offerFrom(http, "/good.exe", sha, path));
        QTRY_VERIFY_WITH_TIMEOUT(updateWaits(), 10000);
        QVERIFY(updateTicks(3));
        QVERIFY(updateWaits());
        QVERIFY(window->isVisible()); // not closed while the dialog is open
        QVERIFY(window->mStartAfterClose.program.isEmpty()); QVERIFY(window->startAfterExit().program.isEmpty());
        QVERIFY(busy.isVisible());
        QVERIFY(QFile::exists(path));
        QCOMPARE(texts, QStringList{"A new version V242.278 is available. Download the update?"});
        busy.close(); // the work has ended
        QTRY_VERIFY_WITH_TIMEOUT(!window->isVisible(), 10000);
        QVERIFY(!updateWindow());
        QCOMPARE(window->startAfterExit().program, path);
        QCOMPARE(window->startAfterExit().sha256, sha);
        QCOMPARE(texts.size(), 1); // nothing else was asked or reported
    }
    // Review M2: closing the update's window (X or Esc), while it downloads or while the verified
    // installer waits for the work to end (here an R2 upload), cancels it: nothing closes or is
    // installed, no file is left, nothing is reported, and the window does not come back.
    void updateCancelLeavesNothing() {
        QEventLoopLocker keepQtTestAlive;
        window->show();
        LocalHttp http;
        const QByteArray installer = QByteArray("MZ BlueV8 test installer ").repeated(40000); // ~1 MB
        const QByteArray sha = QCryptographicHash::hash(installer, QCryptographicHash::Sha256).toHex();
        http.answers["/good.exe"] = {200, installer};
        http.answers["/stalls.exe"] = {200, installer, 64 * 1024}; // still downloading
        QTemporaryDir folder; QVERIFY(folder.isValid());
        const QString path = folder.filePath("BlueV8-update/BlueV8-Setup-x64.exe");
        const auto left = [&] { return QDir(QFileInfo(path).absolutePath()).entryList(QDir::Files | QDir::Hidden); };
        QStringList texts;
        QTimer answers;
        connect(&answers, &QTimer::timeout, this, [&] {
            auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
            if (!box) return;
            texts.append(box->text());
            for (auto* button : box->buttons()) if (button->text() == "Download") { button->click(); return; }
            if (auto* ok = box->button(QMessageBox::Ok)) ok->click();
        });
        std::unique_ptr<AppUpdater> updater;
        bool uploading = false;
        auto cleanup = qScopeGuard([&] {
            answers.stop();
            if (uploading) BlueV8Load::networkEnded();
            delete updateWindow();
            updater.reset();
            window->mStartAfterExit = {}; window->mStartAfterClose = {}; window->mClosePrepared = false;
            window->show();
        });
        answers.start(10);
        for (const bool waiting : {false, true}) {
            for (const bool escape : {false, true}) {
                const QString name = QStringLiteral("%1, %2").arg(waiting ? "waiting" : "downloading", escape ? "Esc" : "X");
                texts.clear();
                if (waiting) { BlueV8Load::networkStarted(true); uploading = true; } // an R2 upload runs
                const int requests = http.requests;
                updater.reset(offerFrom(http, waiting ? "/good.exe" : "/stalls.exe", sha, path));
                QSignalSpy done(updater.get(), &AppUpdater::downloaded), failed(updater.get(), &AppUpdater::downloadFailed);
                if (waiting) {
                    QTRY_VERIFY2_WITH_TIMEOUT(updateWaits(), qPrintable(name), 10000);
                    QVERIFY(updateTicks(2));
                    QVERIFY2(updateWaits() && window->isVisible(), qPrintable(name)); // held while the upload runs
                    QCOMPARE(left(), QStringList{"BlueV8-Setup-x64.exe"});
                } else {
                    // The installer's request answered with the first part only (downloadProgress is not waited
                    // for: Qt sends it at most every 100 ms, so a download that stalls at once may never send it).
                    QTRY_VERIFY2_WITH_TIMEOUT(http.requests >= requests + 2 && !left().isEmpty(), qPrintable(name), 10000);
                    QTest::qWait(200); // its first bytes arrive
                    QVERIFY2(updateWindow() && updateWindow()->isVisible(), qPrintable(name));
                    QVERIFY2(!left().isEmpty(), qPrintable(name)); // the unfinished file
                    QCOMPARE(done.count() + failed.count(), 0); // still downloading
                }
                if (escape) QTest::keyClick(updateWindow(), Qt::Key_Escape);
                else updateWindow()->close();
                QTRY_VERIFY2(!updateWindow(), qPrintable(name));
                if (waiting) { BlueV8Load::networkEnded(); uploading = false; } // the upload ends
                QVERIFY(updateTicks(3));
                QVERIFY2(!updateWindow(), qPrintable(name)); // not shown again
                QVERIFY2(left().isEmpty(), qPrintable(name + ": " + left().join(", ")));
                QVERIFY2(window->isVisible(), qPrintable(name));
                QVERIFY(window->mStartAfterClose.program.isEmpty()); QVERIFY(window->startAfterExit().program.isEmpty());
                QCOMPARE(failed.count(), 0);
                QCOMPARE(done.count(), waiting ? 1 : 0);
                QCOMPARE(texts, QStringList{"A new version V242.278 is available. Download the update?"}); // no warning
            }
        }
    }
#ifdef BLUEV8_PCAN_ISOLATION_TESTS
    // savvycan-cap#7: Restart while capturing first stops the capture and closes its files as X does
    // (issue #18), and only then hands main() the program to start.
    void restartStopsTheCaptureFirst() {
        QEventLoopLocker keepQtTestAlive;
        window->show();
        auto api = std::make_shared<FakeApi>();
        PCANBasicConnection capture("PCAN_USBBUS1", 500000, temp.filePath("restart-capture"), api);
        auto* manager = CANConManager::getInstance(); manager->add(&capture);
        auto cleanup = qScopeGuard([&] {
            QVERIFY(QTest::qWaitFor([&] { const auto s = capture.captureControlState(); return !s.startInFlight && !s.stopInFlight; }, 30000));
            manager->remove(&capture); capture.prepareForDestruction();
            window->mStartAfterExit = {}; window->mStartAfterClose = {};
            window->show();
        });
        QVERIFY(capture.startCapture("restart"));
        QTRY_VERIFY_WITH_TIMEOUT(!capture.captureControlState().startInFlight, 30000);
        QVERIFY(capture.captureControlState().active);
        window->findChild<QAction*>(QStringLiteral("actionRestart"))->trigger();
        QVERIFY(window->isVisible()); // waits for the capture's files first
        QVERIFY(window->startAfterExit().program.isEmpty());
        QTRY_VERIFY_WITH_TIMEOUT(!window->isVisible(), 30000);
        QVERIFY(!capture.captureControlState().active);
        QVERIFY(capture.captureControlState().retirementReady);
        QCOMPARE(capture.captureControlState().traceClosure, CANConnection::TraceClosure::ConfirmedOff);
        QCOMPARE(api->uninitializes.load(), 1);
        QCOMPARE(window->startAfterExit().program, QCoreApplication::applicationFilePath());
    }
    // Review L4: X while the close of a Restart still waits (here for the capture's files) is the
    // operator's choice to exit, as File > Exit is: nothing is started. Restart chosen after X is the
    // last choice: the program starts again.
    void restartThenXExits() {
        QEventLoopLocker keepQtTestAlive;
        auto* restart = window->findChild<QAction*>(QStringLiteral("actionRestart"));
        QVERIFY(restart);
        const auto x = [&] { // the window's X: a close event from the window system
            QCloseEvent event;
            QSpontaneKeyEvent::setSpontaneous(&event);
            QVERIFY(event.spontaneous());
            qApp->notify(window, &event); // QCoreApplication::sendEvent would clear "spontaneous"
            QVERIFY(!event.isAccepted()); // the close waits for the capture
        };
        for (const bool restartLast : {false, true}) {
            window->show();
            auto api = std::make_shared<FakeApi>();
            PCANBasicConnection capture("PCAN_USBBUS1", 500000, temp.filePath(restartLast ? "x-restart" : "restart-x"), api);
            auto* manager = CANConManager::getInstance(); manager->add(&capture);
            auto cleanup = qScopeGuard([&] {
                QVERIFY(QTest::qWaitFor([&] { const auto s = capture.captureControlState(); return !s.startInFlight && !s.stopInFlight; }, 30000));
                manager->remove(&capture); capture.prepareForDestruction();
                window->mStartAfterExit = {}; window->mStartAfterClose = {};
                window->show();
            });
            QVERIFY(capture.startCapture("restart"));
            QTRY_VERIFY_WITH_TIMEOUT(!capture.captureControlState().startInFlight, 30000);
            QVERIFY(capture.captureControlState().active);
            if (restartLast) {
                x();
                // savvycan-cap#4 7836375586: the button beside Send settings is the same Restart.
                window->findChild<QPushButton*>(QStringLiteral("btnRestart"))->click();
            } else {
                restart->trigger();
                QVERIFY(window->isVisible());
                QVERIFY(!window->mStartAfterClose.program.isEmpty());
                x();
            }
            QVERIFY(window->isVisible());
            QTRY_VERIFY_WITH_TIMEOUT(!window->isVisible(), 30000);
            QVERIFY(!capture.captureControlState().active);
            QCOMPARE(window->startAfterExit().program, restartLast ? QCoreApplication::applicationFilePath() : QString());
        }
    }
    // Review H1: a capture running when the verified installer is ready is not stopped by the update:
    // the install waits until the operator has stopped it, then the program closes and installs.
    void updateWaitsForTheCapture() {
        QEventLoopLocker keepQtTestAlive;
        window->show();
        auto api = std::make_shared<FakeApi>();
        PCANBasicConnection capture("PCAN_USBBUS1", 500000, temp.filePath("update-capture"), api);
        auto* manager = CANConManager::getInstance(); manager->add(&capture);
        LocalHttp http;
        const QByteArray installer = QByteArray("MZ BlueV8 test installer ").repeated(4000);
        const QByteArray sha = QCryptographicHash::hash(installer, QCryptographicHash::Sha256).toHex();
        http.answers["/good.exe"] = {200, installer};
        QTemporaryDir folder; QVERIFY(folder.isValid());
        const QString path = folder.filePath("BlueV8-Setup-x64.exe");
        QTimer answers;
        connect(&answers, &QTimer::timeout, this, [&] {
            if (auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget()))
                for (auto* button : box->buttons()) if (button->text() == "Download") button->click();
        });
        std::unique_ptr<AppUpdater> updater;
        auto cleanup = qScopeGuard([&] {
            answers.stop();
            QVERIFY(QTest::qWaitFor([&] { const auto s = capture.captureControlState(); return !s.startInFlight && !s.stopInFlight; }, 30000));
            manager->remove(&capture); capture.prepareForDestruction();
            delete updateWindow();
            updater.reset();
            window->mStartAfterExit = {}; window->mStartAfterClose = {}; window->mClosePrepared = false;
            window->show();
        });
        QVERIFY(capture.startCapture("update"));
        QTRY_VERIFY_WITH_TIMEOUT(!capture.captureControlState().startInFlight, 30000);
        QVERIFY(capture.captureControlState().active);
        answers.start(10);
        updater.reset(offerFrom(http, "/good.exe", sha, path));
        QTRY_VERIFY_WITH_TIMEOUT(updateWaits(), 10000);
        QVERIFY(updateTicks(3));
        QVERIFY(window->isVisible());
        QVERIFY(capture.captureControlState().active); // the update did not stop it
        QVERIFY(window->mStartAfterClose.program.isEmpty());
        (void)capture.requestCaptureStop(); // the operator's Stop
        QTRY_VERIFY_WITH_TIMEOUT(!window->isVisible(), 30000);
        QVERIFY(!capture.captureControlState().active);
        QCOMPARE(capture.captureControlState().traceClosure, CANConnection::TraceClosure::ConfirmedOff);
        QCOMPARE(window->startAfterExit().program, path);
        QCOMPARE(window->startAfterExit().sha256, sha);
    }
    void captureRefusedStartShowsPreviousSessionAsPrevious() {
        // Issue #2: when a new Start is refused before it makes a session, the folder link
        // still points at the last session and must say so; nothing is deleted.
        auto api = std::make_shared<FakeApi>();
        PCANBasicConnection capture("PCAN_USBBUS1", 500000, temp.filePath("refused-start"), api);
        auto *manager = CANConManager::getInstance(); manager->add(&capture);
        auto cleanup = qScopeGuard([&] {
            window->readinessPanel->systemChecksForTest = [](const QString&) { return QList<Readiness::Item>{}; };
            QVERIFY(QTest::qWaitFor([&] { const auto s=capture.captureControlState(); return !s.startInFlight && !s.stopInFlight; },4000));
            manager->remove(&capture); capture.prepareForDestruction();
        });
        auto link = [](const QString& folder) { return QUrl::fromLocalFile(folder).toString(QUrl::FullyEncoded).toHtmlEscaped(); };
        auto* folder = window->ui->lblTraceCaptureDirectory;
        const QString previous = QStringLiteral("Previous session");
        QTRY_VERIFY(window->ui->btnTraceCapture->isEnabled());
        QTRY_VERIFY(startsShown(window->ui->btnTraceCapture) >= 0);
        const int starts = startsShown(window->ui->btnTraceCapture); // issue #15 item 6: successful Starts
        window->ui->leVehicleState->setText(QStringLiteral("Running"));
        QTest::mouseClick(window->ui->btnTraceCapture, Qt::LeftButton);
        QTRY_VERIFY_WITH_TIMEOUT(capture.captureControlState().active, 4000);
        QString first = capture.sessionDirectory();
        QTRY_VERIFY(window->ui->btnTraceCapture->isEnabled());
        QTest::mouseClick(window->ui->btnTraceCapture, Qt::LeftButton);
        QTRY_VERIFY_WITH_TIMEOUT(!capture.captureControlState().active && !capture.captureControlState().stopInFlight, 4000);
        QTRY_VERIFY(window->ui->btnTraceCapture->isEnabled());
        QVERIFY(capture.sessionDirectory() != first); first = capture.sessionDirectory(); // issue #4 7540360218: renamed after Stop
        QTRY_VERIFY(folder->text().contains(link(first)));
        QVERIFY(!folder->text().contains(previous));

        window->readinessPanel->systemChecksForTest = [](const QString&) {
            return QList<Readiness::Item>{{QStringLiteral("capture_folder"), QStringLiteral("Capture folder"),
                Readiness::Level::ActionRequired, QStringLiteral("test fixture: not writable"), QStringLiteral("Choose another folder")}};
        };
        QTest::mouseClick(window->ui->btnTraceCapture, Qt::LeftButton);
        QTRY_VERIFY(window->ui->btnTraceCapture->isEnabled());
        QTRY_VERIFY(folder->text().contains(previous));
        QVERIFY(folder->text().contains(link(first)));
        QCOMPARE(api->initializes.load(), 1); QCOMPARE(capture.sessionDirectory(), first);
        QVERIFY(QFile::exists(first + "/session.json"));
        QCOMPARE(startsShown(window->ui->btnTraceCapture), starts + 1); // refused by the check: not counted

        window->readinessPanel->systemChecksForTest = [](const QString&) { return QList<Readiness::Item>{}; };
        QTest::mouseClick(window->ui->btnTraceCapture, Qt::LeftButton);
        QTRY_VERIFY_WITH_TIMEOUT(capture.captureControlState().active, 4000);
        const QString second = capture.sessionDirectory(); QVERIFY(second != first);
        QTRY_VERIFY(folder->text().contains(link(second)));
        QVERIFY(!folder->text().contains(previous));
        QTRY_VERIFY(window->ui->btnTraceCapture->isEnabled());
        QTest::mouseClick(window->ui->btnTraceCapture, Qt::LeftButton);
        QTRY_VERIFY_WITH_TIMEOUT(!capture.captureControlState().active && !capture.captureControlState().stopInFlight, 4000);
        QVERIFY(!folder->text().contains(previous)); QVERIFY(QFile::exists(first + "/session.json"));
        QTRY_COMPARE(startsShown(window->ui->btnTraceCapture), starts + 2);
    }
    void captureControlsStartStopAndScenario() {
        auto api = std::make_shared<FakeApi>();
        PCANBasicConnection capture("PCAN_USBBUS1", 500000, temp.filePath("controls"), api);
        auto *manager = CANConManager::getInstance(); manager->add(&capture);
        auto cleanup = qScopeGuard([&] {
            QVERIFY(QTest::qWaitFor([&] { const auto s=capture.captureControlState(); return !s.startInFlight && !s.stopInFlight; },4000));
            manager->remove(&capture); capture.prepareForDestruction();
        });
        auto worker = [&](const std::function<void()>& f) { return QMetaObject::invokeMethod(&capture, f, Qt::BlockingQueuedConnection); };
        QTRY_VERIFY(window->ui->btnTraceCapture->isEnabled());
        QCOMPARE(api->initializes.load(), 0);
        // Issue #4 7552123787: Vehicle State (was the capture scenario); an empty box starts nothing.
        window->ui->leVehicleState->setText("  ");
        QTest::mouseClick(window->ui->btnTraceCapture, Qt::LeftButton);
        QCOMPARE(api->initializes.load(), 0);
        QVERIFY(window->ui->lblTraceCaptureStatus->text().contains("Vehicle State"));
        // Options checked in the dropdowns go into the box, in group and option order.
        auto* picker = window->findChild<VehicleStatePicker*>(QStringLiteral("vehicleStatePicker"));
        QVERIFY(picker);
        window->ui->leVehicleState->clear();
        picker->action(QStringLiteral("KeyRun"))->trigger();
        picker->action(QStringLiteral("DoorLocked"))->trigger();
        QCOMPARE(window->ui->leVehicleState->text(), QStringLiteral("DoorLocked KeyRun"));
        // savvycan-cap#4 7814518588: greyed from the Start click on, the check before Start included
        // (held here past two 250 ms refreshes, which enabled them again before).
        {
            auto hold = std::make_shared<QSemaphore>();
            const auto quick = window->readinessPanel->systemChecksForTest;
            window->readinessPanel->systemChecksForTest = [hold](const QString&) { hold->acquire(); return QList<Readiness::Item>{}; };
            const auto release = qScopeGuard([&] { window->readinessPanel->systemChecksForTest = quick; hold->release(); });
            QTest::mouseClick(window->ui->btnTraceCapture, Qt::LeftButton);
            QTest::qWait(700);
            QCOMPARE(capture.captureControlState().active, false); // still checking
            QVERIFY(!window->ui->btnTraceCapture->isEnabled());
            QVERIFY(!window->ui->leVehicleState->isEnabled());
            QVERIFY(!window->findChild<QComboBox*>(QStringLiteral("cbCaptureDisabler"))->isEnabled());
            QVERIFY(!window->findChild<QCheckBox*>(QStringLiteral("cbCaptureListenOnly"))->isEnabled());
            for (auto* button : picker->buttons()) QVERIFY(!button->isEnabled());
        }
        QTRY_VERIFY_WITH_TIMEOUT(capture.captureControlState().active, 4000);
        QTRY_VERIFY_WITH_TIMEOUT(!capture.captureControlState().startInFlight,4000);
        QTRY_VERIFY(window->ui->btnTraceCapture->isEnabled());
        QVERIFY(capture.captureControlState().active);
        QVERIFY(!window->ui->leVehicleState->isEnabled());
        QVERIFY(!window->findChild<QComboBox*>(QStringLiteral("cbCaptureDisabler"))->isEnabled()); // savvycan-cap#2: with the box
        QVERIFY(!window->findChild<QCheckBox*>(QStringLiteral("cbCaptureListenOnly"))->isEnabled()); // savvycan-cap#4 17:13: too
        for (auto* button : picker->buttons()) QVERIFY(!button->isEnabled()); // locked with the box
        const QString first = capture.sessionDirectory();
        QVERIFY(!capture.startCapture(QStringLiteral("不能切换")));
        QCOMPARE(capture.sessionDirectory(), first); QCOMPARE(api->initializes.load(), 1);
        QVERIFY(worker([&] { api->data(8); }));
        QTRY_VERIFY(window->model->rowCount() >= 8);
        // Filesystem fixture only: Fake PCAN does not generate native Trace.
        const QString originalTrace = first + "/PCAN_USBBUS1_1.trc";
        { QFile f(originalTrace); QVERIFY(f.open(QIODevice::WriteOnly)); QCOMPARE(f.write("software naming fixture"), qint64(23)); }
        if (!qEnvironmentVariable("BLUEV8_CAPTURE_SCREENSHOT").isEmpty()) {
            window->resize(1200, 850);
            QVERIFY(window->grab().save(qEnvironmentVariable("BLUEV8_CAPTURE_SCREENSHOT")));
        }
        QTest::mouseClick(window->ui->btnTraceCapture, Qt::LeftButton);
        QTRY_VERIFY(!capture.captureControlState().stopInFlight);
        QTRY_VERIFY(window->ui->leVehicleState->isEnabled());
        QVERIFY(!capture.captureControlState().active); QCOMPARE(api->uninitializes.load(), 1);
        QVERIFY(window->ui->leVehicleState->isEnabled());
        for (auto* button : picker->buttons()) QVERIFY(button->isEnabled());
        QVERIFY(window->model->rowCount() >= 8);
        const QString firstFinal = capture.sessionDirectory(); // issue #4 7540360218: renamed after Stop
        // savvycan-cap#2: the AFM disabler dropdown (None at first) is in the name and session.json.
        QVERIFY2(QFileInfo(firstFinal).fileName().contains(QStringLiteral("_DoorLocked_KeyRun_disabler-None_listen_S")), qPrintable(firstFinal));
        auto metadata = QJsonDocument::fromJson(readFile(firstFinal + "/session.json")).object();
        QCOMPARE(metadata["afm_disabler"].toString(), QStringLiteral("None"));
        QCOMPARE(metadata["pcan_acknowledges"].toBool(true), false); // Listen-Only checked at first
        QCOMPARE(metadata["capture_scenario"].toString(), QStringLiteral("DoorLocked KeyRun"));
        QCOMPARE(metadata["vehicle_state"].toString(), QStringLiteral("DoorLocked KeyRun"));
        QVERIFY(metadata["trace_filename_prefix"].toString().contains(QStringLiteral("_DoorLocked KeyRun_")));
        QCOMPARE(metadata["trace_final"].toObject()["state"].toString(), QString("confirmed_off"));
        const QString namedTrace = firstFinal + '/' + metadata["trace_filename_prefix"].toString() + "PCAN_USBBUS1_1.trc";
        QVERIFY(!QFile::exists(firstFinal + "/PCAN_USBBUS1_1.trc")); QCOMPARE(readFile(namedTrace), QByteArray("software naming fixture"));
        // The box's final text wins: typed over the checked options.
        QCOMPARE(window->ui->leVehicleState->text(), QStringLiteral("DoorLocked KeyRun"));
        const QString custom = QStringLiteral("冷车/启动:自定义");
        window->ui->leVehicleState->setText(custom);
        QVERIFY(!picker->action(QStringLiteral("DoorLocked"))->isChecked());
        auto* disabler = window->findChild<QComboBox*>(QStringLiteral("cbCaptureDisabler"));
        QVERIFY(disabler && disabler->isEnabled());
        disabler->setCurrentText(QStringLiteral("MaxCylinder"));
        // savvycan-cap#4 17:13: Listen-Only (beside Send frames, which these tests leave unchecked) unchecked:
        // this capture acknowledges, "ack" in its name and pcan_acknowledges in session.json.
        auto* listenOnly = window->findChild<QCheckBox*>(QStringLiteral("cbCaptureListenOnly"));
        QVERIFY(listenOnly && listenOnly->isChecked() && listenOnly->isEnabled());
        listenOnly->setChecked(false);
        const auto relisten = qScopeGuard([listenOnly] { listenOnly->setChecked(true); });
        QTest::mouseClick(window->ui->btnTraceCapture, Qt::LeftButton);
        QTRY_VERIFY_WITH_TIMEOUT(!capture.captureControlState().startInFlight,4000);
        QTRY_VERIFY(window->ui->btnTraceCapture->isEnabled());
        QVERIFY(capture.captureControlState().active);
        const QString second = capture.sessionDirectory(); QVERIFY(second != first);
        QCOMPARE(capture.captureControlState().scenario, custom);
        { QFile f(second + "/PCAN_USBBUS1_2.trc"); QVERIFY(f.open(QIODevice::WriteOnly)); QCOMPARE(f.write("custom fixture"), qint64(14)); }
        QTRY_VERIFY(window->ui->lblTraceCaptureStatus->text().contains("Trace Ready"));
        QVERIFY(window->ui->btnCaptureToggle->isHidden());
        QVERIFY(!window->ui->btnCaptureToggle->isEnabled());
        const bool displaying=window->allowCapture;
        window->toggleCapture(); // hidden or programmatic activation cannot pause PCAN
        QCOMPARE(window->allowCapture,displaying);
        window->connectionWindow->setSuspendAll(true); // the legacy control only affects other backends
        QVERIFY(worker([&] { api->data(8); }));
        QTRY_VERIFY(window->model->rowCount()>=16);
        QCOMPARE(capture.displayDroppedFrames(),quint64(0));
        QVERIFY(capture.captureControlState().active); QCOMPARE(api->uninitializes.load(), 1);
        QTest::mouseClick(window->ui->btnTraceCapture, Qt::LeftButton);
        QTRY_VERIFY(!capture.captureControlState().stopInFlight);
        const QString secondFinal = capture.sessionDirectory(); // the scenario's / and : are not path characters
        QVERIFY2(QFileInfo(secondFinal).fileName().contains(QStringLiteral("_冷车_启动_自定义_disabler-MaxCylinder_ack_S")), qPrintable(secondFinal));
        metadata = QJsonDocument::fromJson(readFile(secondFinal + "/session.json")).object();
        QCOMPARE(metadata["afm_disabler"].toString(), QStringLiteral("MaxCylinder"));
        QCOMPARE(metadata["pcan_acknowledges"].toBool(), true);
        QCOMPARE(metadata["capture_scenario"].toString(), custom);
        QCOMPARE(metadata["vehicle_state"].toString(), custom);
        QVERIFY(metadata["trace_filename_prefix"].toString().contains(QStringLiteral("冷车_启动_自定义")));
        QCOMPARE(readFile(secondFinal + '/' + metadata["trace_filename_prefix"].toString() + "PCAN_USBBUS1_2.trc"), QByteArray("custom fixture"));
        QCOMPARE(metadata["trace_final"].toObject()["state"].toString(), QString("confirmed_off"));
        const auto interval=metadata["final_state"].toObject();
        QVERIFY(interval["trace_ready_mono_ms"].toInteger()>=0);
        QVERIFY(interval["capture_stop_requested_mono_ms"].toInteger()>=interval["trace_ready_mono_ms"].toInteger());
        QTRY_VERIFY(window->ui->lblTraceCaptureStatus->text().contains(QStringLiteral("Stopped; not recording")));
        QVERIFY(!window->continuousLogging); QVERIFY(!FrameFileIO::continuousFile.isOpen());
        QVERIFY(!api->wrongThread.load());
        window->ui->leVehicleState->setText(QStringLiteral("Running"));
    }
    void captureErrorSlotNeverBlocksEmitter() {
        // The Reader/Diagnostics thread records backend errors into the slot the GUI reads.
        // A GUI holding the slot lock must not stall it; only the advisory text may lag.
        CaptureErrorSlot slot;
        QVERIFY(slot.record("first"));
        std::atomic<bool> done{false}, updated{true};
        slot.mutex.lock(); // the GUI side holding the lock
        QScopedPointer<QThread> emitter(QThread::create([&] { updated = slot.record("second"); done = true; }));
        emitter->start();
        const bool finished = QTest::qWaitFor([&] { return done.load(); }, 2000);
        slot.mutex.unlock(); // before wait(): a regression must fail, not hang
        QVERIFY(emitter->wait(2000));
        QVERIFY(finished);
        QVERIFY(!updated.load());
        auto s = slot.snapshot();
        QCOMPARE(s.count, quint64(2)); // counted although the text was skipped
        QCOMPARE(s.textIndex, quint64(1)); QCOMPARE(s.text, QString("first"));
        QVERIFY(slot.record("third"));
        s = slot.snapshot();
        QCOMPARE(s.count, quint64(3)); QCOMPARE(s.textIndex, quint64(3)); QCOMPARE(s.text, QString("third"));
    }
    void captureNonFatalFailureHeadline() {
        // A latched non-fatal failure keeps recording; the first status line must say so, and must
        // switch back to an abnormal, not-recording headline once the session has stopped.
        auto api = std::make_shared<FakeApi>();
        PCANBasicConnection capture("PCAN_USBBUS1", 500000, temp.filePath("nonfatal"), api);
        auto *manager = CANConManager::getInstance(); manager->add(&capture);
        auto cleanup = qScopeGuard([&] {
            QVERIFY(QTest::qWaitFor([&] { const auto s=capture.captureControlState(); return !s.startInFlight && !s.stopInFlight; },4000));
            manager->remove(&capture); capture.prepareForDestruction();
        });
        auto worker = [&](const std::function<void()>& f) { return QMetaObject::invokeMethod(&capture, f, Qt::BlockingQueuedConnection); };
        auto headline = [&] { return window->ui->lblTraceCaptureStatus->text().section(QLatin1Char('\n'), 0, 0); };
        QTRY_VERIFY(window->ui->btnTraceCapture->isEnabled());
        window->ui->leVehicleState->setText(QStringLiteral("Running"));
        QTest::mouseClick(window->ui->btnTraceCapture, Qt::LeftButton);
        // Start first runs the asynchronous pre-Start check (issue #2), so startInFlight is
        // still false right after the click: wait for the capture itself.
        QTRY_VERIFY_WITH_TIMEOUT(capture.captureControlState().active && !capture.captureControlState().startInFlight,4000);
        QVERIFY(worker([&] { api->data(2); }));
        QTRY_VERIFY(headline().startsWith("Trace Ready"));
        QVERIFY(worker([&] { FakeApi::Record r; r.result = PCAN_ERROR_QOVERRUN; api->records.push_back(r); api->data(1); }));
        QTRY_VERIFY(capture.hasCaptureFailure());
        QVERIFY(capture.captureControlState().active);
        QVERIFY(!capture.captureControlState().traceReady);
        QTRY_VERIFY(headline().startsWith(QStringLiteral("Capture continues; an error occurred")));
        QVERIFY(headline().contains(QStringLiteral("integrity not confirmed")));
        QVERIFY(headline().contains(QStringLiteral("still ON")));
        QVERIFY(!headline().contains(QStringLiteral("storage suspect")));
        QTRY_VERIFY(window->ui->lblTraceCaptureStatus->text().contains(QStringLiteral("Backend errors (")));
        QVERIFY(window->ui->lblTraceCaptureStatus->text().contains("CAN_Read status (PCAN 0x"));
        QTest::mouseClick(window->ui->btnTraceCapture, Qt::LeftButton);
        QTRY_VERIFY(!capture.captureControlState().stopInFlight);
        QVERIFY(!capture.captureControlState().active); QVERIFY(capture.hasCaptureFailure());
        QTRY_VERIFY(headline().startsWith(QStringLiteral("Capture error; not recording")));
        QVERIFY(!api->wrongThread.load());
        window->ui->leVehicleState->setText(QStringLiteral("Running"));
    }
    void captureCloseCancellation_data() {
        QTest::addColumn<bool>("dbc");
        QTest::newRow("DBC-No") << true;
        QTest::newRow("CSV-flush") << false;
    }
    void captureCloseCancellation() {
        QFETCH(bool, dbc);
        auto api = std::make_shared<FakeApi>();
        PCANBasicConnection capture("PCAN_USBBUS1",500000,temp.filePath("close-cancel"),api);
        auto* manager = CANConManager::getInstance(); manager->add(&capture);
        const int dbcIndex = dbc ? window->dbcHandler->getFileCount() : -1;
        if (dbc) window->dbcHandler->createBlankFile(); // returns the new count, not its zero-based index
        auto cleanup = qScopeGuard([&] {
            if (dbcIndex >= 0) window->dbcHandler->removeDBCFile(dbcIndex);
            manager->remove(&capture); capture.prepareForDestruction();
        });
        QVERIFY(capture.startCapture("close-cancel"));
        QTRY_VERIFY_WITH_TIMEOUT(!capture.captureControlState().startInFlight,4000);
        QVERIFY(capture.captureControlState().active);
        bool questionSeen = false;
        if (dbc) {
            auto* file=window->dbcHandler->getFileByIdx(dbcIndex); QVERIFY(file);
            file->setDirtyFlag();
            QTimer::singleShot(0, window, [&] {
                auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
                if (!box) return;
                questionSeen = true;
                QCloseEvent repeated; window->closeEvent(&repeated);
                QVERIFY(!repeated.isAccepted());
                QTest::mouseClick(box->button(QMessageBox::No),Qt::LeftButton);
            });
        } else {
            QVERIFY(start());
            P1LoggingFaults::failFlush(P1LoggingFaults::flushCalls()+1);
        }
        QCloseEvent event; window->closeEvent(&event);
        QVERIFY(!event.isAccepted()); QVERIFY(window->isVisible());
        QCOMPARE(questionSeen, dbc);
        QVERIFY(capture.captureControlState().active);
        QVERIFY(!capture.captureControlState().stopInFlight);
        QVERIFY(!capture.captureControlState().retirementReady);
        QCOMPARE(api->uninitializes.load(),0);
        QCOMPARE(capture.captureControlState().stopRequest,quint64(0));
        const QString error = FrameFileIO::continuousLogError();
        if (!dbc) { QVERIFY(!error.isEmpty()); QVERIFY(window->ui->lblContMsg->text().contains("FAILED")); }
        QMetaObject::invokeMethod(&capture,[&] { api->data(3); },Qt::BlockingQueuedConnection);
        QTRY_VERIFY_WITH_TIMEOUT(window->model->rowCount()>=3,1500);
        if (!dbc) QCOMPARE(FrameFileIO::continuousLogError(),error);
    }
    void captureCloseRevalidatesDBC_data() {
        QTest::addColumn<bool>("alreadyDirty");
        QTest::newRow("new-edit") << false;
        QTest::newRow("approved-then-edited") << true;
    }
    void captureCloseRevalidatesDBC() {
        QFETCH(bool, alreadyDirty);
        QEventLoopLocker keepQtTestAlive;
        auto api=std::make_shared<FakeApi>();
        QSemaphore entered, resume;
        PCANBasicConnection capture("PCAN_USBBUS1",500000,temp.filePath("close-edit"),api);
        auto* manager=CANConManager::getInstance(); manager->add(&capture);
        const int index=window->dbcHandler->getFileCount(); window->dbcHandler->createBlankFile();
        auto* file=window->dbcHandler->getFileByIdx(index); QVERIFY(file);
        auto cleanup=qScopeGuard([&] {
            window->mClosePending=false;
            window->dbcHandler->removeDBCFile(index);
            resume.release();
            QVERIFY(QTest::qWaitFor([&] { return !capture.captureControlState().stopInFlight; },4000));
            manager->remove(&capture); capture.prepareForDestruction(); window->show();
        });
        QVERIFY(capture.startCapture("close-edit"));
        QTRY_VERIFY_WITH_TIMEOUT(!capture.captureControlState().startInFlight,4000);
        QVERIFY(capture.captureControlState().active);
        if (alreadyDirty) file->setDirtyFlag();
        int questions=0; auto reply=QMessageBox::Yes;
        QTimer answers;
        connect(&answers,&QTimer::timeout,this,[&] {
            if (auto* box=qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) {
                ++questions;
                if (auto* button=box->button(reply)) QTest::mouseClick(button,Qt::LeftButton);
                else box->close();
            }
        });
        answers.start(10);
        QMetaObject::invokeMethod(&capture,[&] { api->uninitializeHook=[&] { entered.release(); resume.acquire(); }; },Qt::BlockingQueuedConnection);
        QCloseEvent initial; window->closeEvent(&initial); QVERIFY(!initial.isAccepted());
        QVERIFY(entered.tryAcquire(1,1500)); QCOMPARE(questions,alreadyDirty ? 1 : 0);
        file->setDirtyFlag(); // also increments while the file was already dirty
        QVERIFY(start()); const auto csv=FrameFileIO::continuousFileName();
        const int flushes=P1LoggingFaults::flushCalls();
        reply=QMessageBox::No; resume.release();
        // Issue #18 7586310248: the first close stopped the capture as Stop does (the release above);
        // once it ended, the close is tried again and the edited DBC is asked about again.
        QTRY_VERIFY_WITH_TIMEOUT(!capture.captureControlState().active && !capture.captureControlState().stopInFlight,4000);
        QTRY_COMPARE(questions,alreadyDirty ? 2 : 1);
        QVERIFY(!window->mCloseStopping); QVERIFY(!capture.captureControlState().retirementReady);
        QVERIFY(window->isVisible()); QVERIFY(!window->mClosePrepared); QVERIFY(!window->mClosePending);
        QVERIFY(file->getDirtyFlag()); QVERIFY(manager->getConnections().contains(&capture));
        QVERIFY(window->continuousLogging); QVERIFY(FrameFileIO::continuousFile.isOpen());
        QCOMPARE(FrameFileIO::continuousFileName(),csv); QCOMPARE(P1LoggingFaults::flushCalls(),flushes);
        reply=QMessageBox::Yes;
        window->close(); // the stopped connection is shut down, then the window closes
        QTRY_VERIFY_WITH_TIMEOUT(!window->isVisible(),4000);
        QVERIFY(capture.captureControlState().retirementReady);
        QCOMPARE(questions,alreadyDirty ? 3 : 2);
        QVERIFY(!FrameFileIO::continuousFile.isOpen()); QCOMPARE(P1LoggingFaults::flushCalls(),flushes+1);
        answers.stop();
    }
    void captureCloseReopenedCSV() {
        QEventLoopLocker keepQtTestAlive;
        auto api=std::make_shared<FakeApi>(); QSemaphore entered, resume;
        PCANBasicConnection capture("PCAN_USBBUS1",500000,temp.filePath("close-new-csv"),api);
        auto* manager=CANConManager::getInstance(); manager->add(&capture);
        auto cleanup=qScopeGuard([&] {
            window->mClosePending=false; resume.release();
            QVERIFY(QTest::qWaitFor([&] { return !capture.captureControlState().stopInFlight; },4000));
            manager->remove(&capture); capture.prepareForDestruction(); window->show();
        });
        QVERIFY(capture.startCapture("close-new-csv"));
        QTRY_VERIFY_WITH_TIMEOUT(!capture.captureControlState().startInFlight,4000);
        QVERIFY(capture.captureControlState().active); QVERIFY(start());
        QMetaObject::invokeMethod(&capture,[&] { api->uninitializeHook=[&] { entered.release(); resume.acquire(); }; },Qt::BlockingQueuedConnection);
        QCloseEvent initial; window->closeEvent(&initial); QVERIFY(!initial.isAccepted());
        QVERIFY(entered.tryAcquire(1,1500)); QVERIFY(!FrameFileIO::continuousFile.isOpen());
        QVERIFY(start()); const QString csv=FrameFileIO::continuousFileName();
        const int flushes=P1LoggingFaults::flushCalls(); P1LoggingFaults::failFlush(flushes+1);
        resume.release();
        // Issue #18 7586310248: the close stopped the capture as Stop does; once it ended the close is
        // tried again, the reopened CSV fails to flush and the window stays (the connection is not retired).
        QTRY_VERIFY_WITH_TIMEOUT(!capture.captureControlState().active && !capture.captureControlState().stopInFlight,4000);
        QTRY_VERIFY(!window->continuousLogging);
        QVERIFY(!window->mCloseStopping); QVERIFY(!capture.captureControlState().retirementReady);
        QVERIFY(window->isVisible()); QVERIFY(!window->mClosePrepared);
        QVERIFY(!FrameFileIO::continuousFile.isOpen());
        QCOMPARE(P1LoggingFaults::flushCalls(),flushes+1);
        QCOMPARE(window->mFailedCSVs.size(),1); QCOMPARE(window->mFailedCSVs.first().filename,csv); QVERIFY(!FrameFileIO::continuousLogError().isEmpty());
    }
    void captureCloseCSVFailureAcknowledgement() {
        QEventLoopLocker keepQtTestAlive;
        auto api=std::make_shared<FakeApi>();
        PCANBasicConnection capture("PCAN_USBBUS1",500000,temp.filePath("close-csv-risk"),api);
        auto* manager=CANConManager::getInstance(); manager->add(&capture);
        auto cleanup=qScopeGuard([&] {
            window->mClosePending=false;
            QVERIFY(QTest::qWaitFor([&] { return !capture.captureControlState().stopInFlight; },4000));
            manager->remove(&capture); capture.prepareForDestruction(); window->show();
        });
        QVERIFY(capture.startCapture("close-csv-risk"));
        QTRY_VERIFY_WITH_TIMEOUT(!capture.captureControlState().startInFlight,4000);
        QVERIFY(capture.captureControlState().active); QVERIFY(start());
        const QString failedCSV=FrameFileIO::continuousFileName();
        P1LoggingFaults::failFlush(P1LoggingFaults::flushCalls()+1);
        QCloseEvent first; window->closeEvent(&first); QVERIFY(!first.isAccepted());
        const QString failure=FrameFileIO::continuousLogError(); QVERIFY(!failure.isEmpty());
        const int failedFlushes=P1LoggingFaults::flushCalls();
        QVERIFY(!FrameFileIO::continuousFile.isOpen()); QCOMPARE(api->uninitializes.load(),0);
        int questions=0; bool originalFailureShown=true; auto reply=QMessageBox::No;
        QTimer answers;
        connect(&answers,&QTimer::timeout,this,[&] {
            if (auto* box=qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) {
                ++questions;
                originalFailureShown &= box->text().contains(failedCSV) && box->text().contains(failure);
                if (auto* button=box->button(reply)) QTest::mouseClick(button,Qt::LeftButton);
                else box->close();
            }
        });
        answers.start(10);
        QCloseEvent second; window->closeEvent(&second); QVERIFY(!second.isAccepted());
        QCOMPARE(questions,1); QVERIFY(originalFailureShown);
        QCOMPARE(P1LoggingFaults::flushCalls(),failedFlushes); QCOMPARE(FrameFileIO::continuousLogError(),failure);
        QVERIFY(capture.captureControlState().active); QCOMPARE(api->uninitializes.load(),0);
        // Software filename fixture: Fake PCAN does not generate native TRC.
        { QFile f(capture.sessionDirectory()+"/PCAN_USBBUS1_1.trc"); QVERIFY(f.open(QIODevice::WriteOnly)); QVERIFY(f.write("fixture")>0); }
        QMetaObject::invokeMethod(&capture,[&] { api->data(2); },Qt::BlockingQueuedConnection);
        QTRY_VERIFY(window->model->rowCount()>=2);
        QVERIFY(start()); QVERIFY(FrameFileIO::continuousLogError().isEmpty());
        const int reopenedFlushes=P1LoggingFaults::flushCalls();
        QCloseEvent third; window->closeEvent(&third); QVERIFY(!third.isAccepted());
        QCOMPARE(questions,2); QVERIFY(originalFailureShown);
        QVERIFY(window->continuousLogging); QVERIFY(FrameFileIO::continuousFile.isOpen());
        QCOMPARE(P1LoggingFaults::flushCalls(),reopenedFlushes); QCOMPARE(api->uninitializes.load(),0);
        reply=QMessageBox::Yes;
        QCloseEvent fourth; window->closeEvent(&fourth); QVERIFY(!fourth.isAccepted());
        QTRY_VERIFY_WITH_TIMEOUT(capture.captureControlState().retirementReady,4000);
        QTRY_VERIFY(!window->isVisible());
        QCOMPARE(questions,3); QVERIFY(originalFailureShown);
        QVERIFY(!FrameFileIO::continuousFile.isOpen()); QCOMPARE(P1LoggingFaults::flushCalls(),reopenedFlushes+1);
        QCOMPARE(api->uninitializes.load(),1); QVERIFY(window->mFailedCSVs.isEmpty());
        answers.stop();
    }
    void captureClosePreflightRunsOnce() {
        QEventLoopLocker keepQtTestAlive;
        auto api = std::make_shared<FakeApi>();
        PCANBasicConnection capture("PCAN_USBBUS1",500000,temp.filePath("close-once"),api);
        auto* manager = CANConManager::getInstance(); manager->add(&capture);
        QSemaphore entered, resume;
        std::atomic<bool> first{true};
        const int dbcIndex = window->dbcHandler->getFileCount();
        window->dbcHandler->createBlankFile();
        auto cleanup = qScopeGuard([&] {
            resume.release();
            QVERIFY(QTest::qWaitFor([&] { return !capture.captureControlState().stopInFlight; },4000));
            window->dbcHandler->removeDBCFile(dbcIndex);
            manager->remove(&capture); capture.prepareForDestruction();
            window->show();
        });
        QVERIFY(capture.startCapture("close-once"));
        QTRY_VERIFY_WITH_TIMEOUT(!capture.captureControlState().startInFlight,4000);
        QVERIFY(capture.captureControlState().active);
        QVERIFY(start());
        const int flushes = P1LoggingFaults::flushCalls();
        auto* file=window->dbcHandler->getFileByIdx(dbcIndex); QVERIFY(file);
        file->setDirtyFlag();
        int questions = 0;
        QTimer dismiss;
        connect(&dismiss,&QTimer::timeout,this,[&] {
            if (auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) {
                ++questions;
                QCloseEvent repeated; window->closeEvent(&repeated);
                QVERIFY(!repeated.isAccepted());
                QTest::mouseClick(box->button(QMessageBox::Yes),Qt::LeftButton);
            }
        });
        dismiss.start(10);
        QMetaObject::invokeMethod(&capture,[&] {
            api->uninitializeHook = [&] { if (first.exchange(false)) { entered.release(); resume.acquire(); } };
        },Qt::BlockingQueuedConnection);
        QCloseEvent event; window->closeEvent(&event); QVERIFY(!event.isAccepted());
        QVERIFY(entered.tryAcquire(1,1500));
        QCOMPARE(questions,1); QCOMPARE(P1LoggingFaults::flushCalls(),flushes+1);
        QVERIFY(!FrameFileIO::continuousFile.isOpen());
        QCloseEvent repeated; window->closeEvent(&repeated); QVERIFY(!repeated.isAccepted());
        QCOMPARE(capture.captureControlState().stopRequest,quint64(1));
        resume.release();
        QTRY_VERIFY_WITH_TIMEOUT(capture.captureControlState().retirementReady,4000);
        QTRY_VERIFY_WITH_TIMEOUT(!window->isVisible(),1500);
        QCOMPARE(questions,1); QCOMPARE(P1LoggingFaults::flushCalls(),flushes+1);
        dismiss.stop();
    }
    void captureSettingsRemainResponsive_data() {
        QTest::addColumn<bool>("starting");
        QTest::newRow("blocked-Read") << false;
        QTest::newRow("blocked-restart") << true;
    }
    void captureSettingsRemainResponsive() {
        QFETCH(bool, starting);
        auto api = std::make_shared<FakeApi>();
        PCANBasicConnection capture("PCAN_USBBUS1",500000,temp.filePath("settings-responsive"),api);
        auto* manager = CANConManager::getInstance(); manager->add(&capture);
        QSemaphore entered, resume, releaseWatchdog;
        std::atomic<bool> first{true};
        auto block = [&] { if (first.exchange(false)) { entered.release(); resume.acquire(); } };
        auto cleanup = qScopeGuard([&] {
            resume.release();
            QVERIFY(QTest::qWaitFor([&] { const auto s=capture.captureControlState(); return !s.startInFlight && !s.stopInFlight; },4000));
            manager->remove(&capture); capture.prepareForDestruction();
            window->connectionWindow->hide();
        });
        QVERIFY(capture.startCapture("settings-first"));
        QTRY_VERIFY_WITH_TIMEOUT(!capture.captureControlState().startInFlight,4000);
        QVERIFY(capture.captureControlState().active);
        window->connectionWindow->show();
        auto* table = window->connectionWindow->findChild<QTableView*>("tableConnections");
        QVERIFY(table); table->selectRow(0);
        if (starting) {
            QVERIFY(capture.requestCaptureStop());
            QTRY_VERIFY_WITH_TIMEOUT(!capture.captureControlState().stopInFlight,4000);
            QMetaObject::invokeMethod(&capture,[&] { api->initializedHook=block; },Qt::BlockingQueuedConnection);
            QVERIFY(capture.startCapture("settings-restart"));
        } else QMetaObject::invokeMethod(&capture,[&] { api->readHook=block; },Qt::BlockingQueuedConnection);
        QVERIFY(entered.tryAcquire(1,2000));
        if (starting) {
            QTRY_VERIFY_WITH_TIMEOUT(window->ui->lblTraceCaptureStatus->text().contains(QStringLiteral("Starting; not recording yet")),1000);
            QVERIFY(!capture.captureControlState().traceReady);
        }
        // A separate watchdog releases a regression's blocking GUI dispatch;
        // the test still fails its latency assertion instead of hanging cleanup.
        std::thread watchdog([&] { releaseWatchdog.tryAcquire(1,1500); resume.release(); });
        auto join = qScopeGuard([&] { releaseWatchdog.release(); watchdog.join(); });
        auto* save = window->connectionWindow->findChild<QPushButton*>("btnSaveBus");
        QVERIFY(save); QVERIFY(save->isEnabled());
        QElapsedTimer latency; latency.start(); QTest::mouseClick(save,Qt::LeftButton);
        QVERIFY(latency.elapsed()<250);
        if (!starting) { latency.restart(); window->connectionWindow->setSuspendAll(false); QVERIFY(latency.elapsed()<250); }
        int ticks=0; QTimer timer; connect(&timer,&QTimer::timeout,this,[&] { ++ticks; }); timer.start(20);
        QTRY_VERIFY_WITH_TIMEOUT(ticks>=3,500);
        releaseWatchdog.release();
        QTRY_VERIFY_WITH_TIMEOUT(!capture.captureControlState().startInFlight,4000);
        QVERIFY(capture.captureControlState().active);
        QVERIFY(!api->wrongThread.load());
    }
    // Codex 7489394445: a second PCAN configured (not started) while a session runs must not hide
    // that session from the busy state: acceptance/ZIP and R2 stay blocked until it has ended.
    void captureBusyCountsEveryConnection() {
        auto api = std::make_shared<FakeApi>(), idleApi = std::make_shared<FakeApi>();
        auto* capture = new PCANBasicConnection("PCAN_USBBUS1",500000,temp.filePath("busy-every"),api);
        auto* idle = new PCANBasicConnection("PCAN_USBBUS2",500000,temp.filePath("busy-every-idle"),idleApi);
        QPointer<PCANBasicConnection> first(capture), second(idle);
        auto* manager = CANConManager::getInstance(); manager->add(capture);
        auto cleanup = qScopeGuard([&] {
            for (auto* c : {first.data(), second.data()}) {
                if (!c) continue;
                manager->remove(c); c->stopCapture();
                QVERIFY(QTest::qWaitFor([&] { return !c->captureControlState().stopInFlight; },4000));
                if (c->prepareForDestruction()) delete c;
            }
        });
        QVERIFY(capture->startCapture("busy-every"));
        QTRY_VERIFY_WITH_TIMEOUT(!capture->captureControlState().startInFlight,4000);
        QVERIFY(capture->captureControlState().active);
        QTRY_VERIFY(R2UploadDialog::captureBusy()); QVERIFY(window->sessionsPanel->captureBusy());
        manager->add(idle); // configured, never started
        QVERIFY(!idle->captureControlState().active);
        QTest::qWait(700); // several 250 ms ticks with two capture connections
        QVERIFY(R2UploadDialog::captureBusy()); QVERIFY(window->sessionsPanel->captureBusy());
        capture->stopCapture();
        QTRY_VERIFY_WITH_TIMEOUT(!capture->captureControlState().stopInFlight && !capture->captureControlState().active &&
                                 !capture->captureControlState().stopPending,4000);
        QTRY_VERIFY_WITH_TIMEOUT(!R2UploadDialog::captureBusy() && !window->sessionsPanel->captureBusy(),2000);
    }
    // Issue #2 audit 7510993006: capture on root A, Stop, then the root is set to B. System Load must
    // watch B (the root configured now) once idle, not the pre-Start check's A until the next check.
    void systemLoadFollowsRootChangedAfterStop() {
        const QString rootA = QDir::cleanPath(temp.filePath("load-root-a")), rootB = QDir::cleanPath(temp.filePath("load-root-b"));
        QVERIFY(QDir().mkpath(rootA)); QVERIFY(QDir().mkpath(rootB));
        const QVariant savedRoot = QSettings().value("Capture/Directory");
        auto restoreRoot = qScopeGuard([&] {
            if (savedRoot.isValid()) QSettings().setValue("Capture/Directory", savedRoot); else QSettings().remove("Capture/Directory");
        });
        QSettings().setValue("Capture/Directory", rootA);
        auto api = std::make_shared<FakeApi>();
        PCANBasicConnection capture("PCAN_USBBUS1", 500000, QString(), api); // no fixed root: the checked root applies
        auto *manager = CANConManager::getInstance(); manager->add(&capture);
        auto cleanup = qScopeGuard([&] {
            QVERIFY(QTest::qWaitFor([&] { const auto s=capture.captureControlState(); return !s.startInFlight && !s.stopInFlight; },4000));
            manager->remove(&capture); capture.prepareForDestruction();
        });
        QTRY_VERIFY(window->ui->btnTraceCapture->isEnabled());
        window->ui->leVehicleState->setText(QStringLiteral("Running"));
        QTest::mouseClick(window->ui->btnTraceCapture, Qt::LeftButton); // pre-Start check, then Start
        QTRY_VERIFY_WITH_TIMEOUT(capture.captureControlState().active && !capture.captureControlState().startInFlight,4000);
        QCOMPARE(window->readinessPanel->sessionRoot(), rootA);
        const QString session = capture.captureControlState().directory;
        QVERIFY(QDir::cleanPath(session).startsWith(rootA + '/'));
        QTRY_COMPARE(window->systemLoadBar->captureFolder(), session); // capturing: the session's own folder
        QTRY_VERIFY(window->ui->btnTraceCapture->isEnabled());
        QTest::mouseClick(window->ui->btnTraceCapture, Qt::LeftButton); // Stop
        QTRY_VERIFY_WITH_TIMEOUT(!capture.captureControlState().stopInFlight && !capture.captureControlState().active
                                 && !capture.captureControlState().stopPending,4000);
        QTRY_COMPARE_WITH_TIMEOUT(window->systemLoadBar->captureFolder(), rootA, 3000); // idle, root still A
        QSettings().setValue("Capture/Directory", rootB);           // changed after Stop, no new check
        QCOMPARE(window->readinessPanel->sessionRoot(), rootA);     // the check's root is kept
        QTRY_COMPARE_WITH_TIMEOUT(window->systemLoadBar->captureFolder(), rootB, 5000); // settings are re-read every 2 s
        QTest::qWait(600);
        QCOMPARE(window->systemLoadBar->captureFolder(), rootB);    // and stays there
    }
    void captureRemovalRestoresDisplayToggle() {
        auto api = std::make_shared<FakeApi>();
        auto* capture = new PCANBasicConnection("PCAN_USBBUS1",500000,temp.filePath("remove-toggle"),api);
        QPointer<PCANBasicConnection> old(capture);
        LoggingInput other;
        auto* manager = CANConManager::getInstance(); manager->add(&other); manager->add(capture);
        QSemaphore entered, resume;
        auto cleanup = qScopeGuard([&] {
            resume.release();
            QVERIFY(QTest::qWaitFor([&] { return !old || !old->captureControlState().stopInFlight; },4000));
            if (old) { manager->remove(old); if (old->prepareForDestruction()) delete old.data(); }
            manager->remove(&other); window->connectionWindow->hide();
        });
        QVERIFY(capture->startCapture("remove-toggle"));
        QTRY_VERIFY_WITH_TIMEOUT(!capture->captureControlState().startInFlight,4000);
        QVERIFY(capture->captureControlState().active);
        window->connectionWindow->show();
        auto* table=window->connectionWindow->findChild<QTableView*>("tableConnections");
        QVERIFY(table); table->selectRow(1);
        QMetaObject::invokeMethod(capture,[&] { api->uninitializeHook=[&] { entered.release(); resume.acquire(); }; },Qt::BlockingQueuedConnection);
        QVERIFY(QMetaObject::invokeMethod(window->connectionWindow,"handleRemoveConn",Qt::DirectConnection));
        QVERIFY(entered.tryAcquire(1,1500));
        QTRY_VERIFY(window->ui->btnCaptureToggle->isEnabled()); // wait for the existing 250ms UI refresh
        QVERIFY(window->ui->btnCaptureToggle->toolTip().contains(QStringLiteral("other connections")));
        resume.release(); QTRY_VERIFY_WITH_TIMEOUT(old.isNull(),4000);
        QTRY_VERIFY(window->ui->btnCaptureToggle->isEnabled());
        QVERIFY(manager->getConnections().contains(&other));
        const bool before=window->allowCapture;
        QTest::mouseClick(window->ui->btnCaptureToggle,Qt::LeftButton);
        QCOMPARE(window->allowCapture,!before);
        QTest::mouseClick(window->ui->btnCaptureToggle,Qt::LeftButton);
    }
    void captureAsyncStopBlockedSdk_data() {
        QTest::addColumn<bool>("read"); QTest::newRow("Read")<<true; QTest::newRow("Uninitialize")<<false;
    }
    void captureAsyncStopBlockedSdk() {
        QFETCH(bool,read); auto api=std::make_shared<FakeApi>();
        PCANBasicConnection capture("PCAN_USBBUS1",500000,temp.filePath("async-stop"),api);
        auto* manager=CANConManager::getInstance(); manager->add(&capture);
        QSemaphore entered,resume;
        std::atomic<bool> first{true};
        auto block=[&] { if(first.exchange(false)) { entered.release(); resume.acquire(); } };
        auto cleanup=qScopeGuard([&] { resume.release();
            QVERIFY(QTest::qWaitFor([&] { const auto s=capture.captureControlState(); return !s.startInFlight && !s.stopInFlight; },4000));
            manager->remove(&capture); capture.prepareForDestruction(); });
        QTRY_VERIFY(window->ui->btnTraceCapture->isEnabled());
        QTest::mouseClick(window->ui->btnTraceCapture,Qt::LeftButton);
        QTRY_VERIFY_WITH_TIMEOUT(!capture.captureControlState().startInFlight,4000);
        QTRY_VERIFY(window->ui->btnTraceCapture->isEnabled());
        QVERIFY(capture.captureControlState().active);
        if(read) {
            QMetaObject::invokeMethod(&capture,[&] { api->readHook=block; },Qt::BlockingQueuedConnection);
            QVERIFY(entered.tryAcquire(1,1500));
        } else QMetaObject::invokeMethod(&capture,[&] { api->uninitializeHook=block; },Qt::BlockingQueuedConnection);
        QElapsedTimer latency; latency.start();
        QTest::mouseClick(window->ui->btnTraceCapture,Qt::LeftButton); QVERIFY(latency.elapsed()<250);
        if(!read) QVERIFY(entered.tryAcquire(1,1000));
        const auto request=capture.captureControlState().stopRequest;
        QVERIFY(capture.captureControlState().stopInFlight); QVERIFY(!capture.requestCaptureStop());
        QVERIFY(!capture.startCapture("blocked")); QVERIFY(!capture.prepareForDestruction());
        QVERIFY(!window->ui->btnTraceCapture->isEnabled());
        // Close now continues asynchronously; the dedicated exit test covers it.
        // Keep this fixture open to verify Stop followed by another Start.
        int heartbeat=0; QTimer timer; connect(&timer,&QTimer::timeout,this,[&] { ++heartbeat; }); timer.start(20);
        QTRY_VERIFY_WITH_TIMEOUT(heartbeat>=5,500);
        QTRY_VERIFY_WITH_TIMEOUT(window->ui->lblTraceCaptureStatus->text().contains(read ? "CAN_Read" : "CAN_Uninitialize"),1000);
        QTRY_VERIFY_WITH_TIMEOUT(window->ui->lblTraceCaptureStatus->text().contains(QStringLiteral("possible timeout")),3000);
        QVERIFY(capture.captureControlState().stopInFlight); QVERIFY(!capture.captureControlState().deviceReleased);
        QCOMPARE(capture.captureControlState().stopRequest,request);
        resume.release(); QTRY_VERIFY_WITH_TIMEOUT(!capture.captureControlState().stopInFlight,3000);
        QCOMPARE(capture.captureControlState().stopCompleted,request);
        QVERIFY(capture.captureControlState().deviceReleased); QVERIFY(capture.captureControlState().diagnosticsComplete);
        QVERIFY(!capture.captureControlState().stopPending); QCOMPARE(api->uninitializes.load(),1);
        QTRY_VERIFY(window->ui->leVehicleState->isEnabled());
        // The next session cannot inherit a stale stop completion.
        QTest::mouseClick(window->ui->btnTraceCapture,Qt::LeftButton);
        QTRY_VERIFY_WITH_TIMEOUT(!capture.captureControlState().startInFlight,4000);
        QTRY_VERIFY(window->ui->btnTraceCapture->isEnabled());
        QVERIFY(capture.captureControlState().active);
        QVERIFY(!api->wrongThread.load());
        QVERIFY(capture.requestCaptureStop()); QTRY_VERIFY_WITH_TIMEOUT(!capture.captureControlState().stopInFlight,3000);
    }
    void captureExitUsesAsyncRetirement_data() {
        QTest::addColumn<bool>("read"); QTest::newRow("Read")<<true; QTest::newRow("Uninitialize")<<false;
    }
    void captureExitUsesAsyncRetirement() {
        QFETCH(bool,read);
        QEventLoopLocker keepQtTestAlive; // release before main() destroys QApplication
        Q_UNUSED(keepQtTestAlive);
        window->show();
        auto api=std::make_shared<FakeApi>();
        PCANBasicConnection capture("PCAN_USBBUS1",500000,temp.filePath("exit-retirement"),api);
        auto* manager=CANConManager::getInstance(); manager->add(&capture);
        QSemaphore entered,resume;
        std::atomic<bool> first{true};
        auto block=[&] { if(first.exchange(false)) { entered.release(); resume.acquire(); } };
        auto cleanup=qScopeGuard([&] {
            resume.release();
            QVERIFY(QTest::qWaitFor([&] { const auto s=capture.captureControlState(); return !s.startInFlight && !s.stopInFlight; },4000));
            manager->remove(&capture); capture.prepareForDestruction();
        });
        QVERIFY(capture.startCapture("exit"));
        QTRY_VERIFY_WITH_TIMEOUT(!capture.captureControlState().startInFlight,4000);
        QVERIFY(capture.captureControlState().active);
        QMetaObject::invokeMethod(&capture,[&] {
            if (read) api->readHook=block;
            else api->uninitializeHook=block;
        },Qt::BlockingQueuedConnection);
        if (read) QVERIFY(entered.tryAcquire(1,1500));
        QCloseEvent event; QElapsedTimer latency; latency.start(); window->closeEvent(&event);
        QVERIFY(latency.elapsed()<250); QVERIFY(!event.isAccepted());
        if (!read) QVERIFY(entered.tryAcquire(1,1500));
        QVERIFY(capture.captureControlState().stopInFlight);
        int ticks=0; QTimer timer; connect(&timer,&QTimer::timeout,this,[&] { ++ticks; }); timer.start(20);
        QTRY_VERIFY_WITH_TIMEOUT(ticks>=5,500);
        QTRY_VERIFY_WITH_TIMEOUT(window->ui->lblTraceCaptureStatus->text().contains(read ? "CAN_Read" : "CAN_Uninitialize"),1000);
        resume.release(); QTRY_VERIFY_WITH_TIMEOUT(capture.captureControlState().retirementReady,3000);
        QVERIFY(!capture.captureControlState().stopInFlight);
        QVERIFY(capture.captureControlState().deviceReleased);
        QCOMPARE(capture.captureControlState().traceClosure,CANConnection::TraceClosure::ConfirmedOff);
        QCOMPARE(api->uninitializes.load(),1); QVERIFY(!api->wrongThread.load());
        QVERIFY(!capture.startCapture("retired"));
        QTRY_VERIFY_WITH_TIMEOUT(!window->isVisible(),1000);
        window->show();
        QCoreApplication::processEvents();
    }
    void captureStopDuringContinuousInput() {
        auto api=std::make_shared<FakeApi>();
        PCANBasicConnection capture("PCAN_USBBUS1",500000,temp.filePath("live-stop"),api);
        auto* manager=CANConManager::getInstance(); manager->add(&capture);
        qint64 started=-1, generated=0;
        auto cleanup=qScopeGuard([&] {
            QVERIFY(QTest::qWaitFor([&] { return !capture.captureControlState().stopInFlight; },4000));
            manager->remove(&capture); capture.stopCapture(); capture.prepareForDestruction();
        });
        QVERIFY(capture.startCapture("live-stop"));
        QTRY_VERIFY_WITH_TIMEOUT(!capture.captureControlState().startInFlight,4000);
        QTRY_VERIFY(window->ui->btnTraceCapture->isEnabled());
        QVERIFY(QMetaObject::invokeMethod(&capture,[&] {
            started=PcanHealth::nowMs();
            api->readHook=[&] {
                // Finite paced source: 10k/s for at most two seconds, independent
                // of GUI dispatch. It cannot hang the test with unbounded input.
                const auto due=qMin(qint64(20000),qMax(qint64(0),PcanHealth::nowMs()-started)*10);
                if (api->records.empty() && generated<due) { api->data(1); ++generated; }
            };
        },Qt::BlockingQueuedConnection));
        qint64 clicked=-1;
        QTimer::singleShot(1000,window,[&] { clicked=PcanHealth::nowMs(); window->ui->btnTraceCapture->click(); });
        QTRY_VERIFY_WITH_TIMEOUT(capture.captureControlState().stopCompleted>0,4000);
        QTRY_VERIFY_WITH_TIMEOUT(!capture.captureControlState().stopInFlight,4000);
        const auto metadata=QJsonDocument::fromJson(readFile(capture.sessionDirectory()+"/session.json")).object();
        const auto accepted=metadata["final_state"].toObject()["capture_stop_requested_mono_ms"].toInteger(-1);
        const auto received=metadata["final_state"].toObject()["received"].toInteger();
        qInfo()<<"paced_fake_fps"<<10000<<"timer_delay_ms"<<clicked-started-1000
               <<"stop_accepted_delay_ms"<<accepted-started-1000<<"received"<<received;
        QVERIFY(clicked>=started+1000); QVERIFY(accepted>=clicked);
        QVERIFY(accepted-started-1000<500); QVERIFY(received>=1000);
        QVERIFY(capture.captureControlState().deviceReleased); QVERIFY(!capture.resourceReleaseUnknown());
        QVERIFY(!api->wrongThread.load());
    }
    void captureExitWithIncompleteTraceFiles_data() {
        QTest::addColumn<QString>("fault");
        for (auto name : {"missing", "empty", "collision"}) QTest::newRow(name)<<QString(name);
    }
    void captureExitWithIncompleteTraceFiles() {
        QFETCH(QString,fault); QEventLoopLocker keepQtTestAlive;
        auto api=std::make_shared<FakeApi>(); api->traceOutputEnabled=false; api->data(1);
        PCANBasicConnection capture("PCAN_USBBUS1",500000,temp.filePath("exit-files"),api);
        auto* manager=CANConManager::getInstance(); manager->add(&capture); window->show();
        QString original,target;
        auto cleanup=qScopeGuard([&] {
            if (capture.captureControlState().stopInFlight)
                QVERIFY(QTest::qWaitFor([&] { return !capture.captureControlState().stopInFlight; },4000));
            if (!capture.captureControlState().retirementReady) {
                capture.requestCaptureShutdownWithFileFailure();
                QVERIFY(QTest::qWaitFor([&] { return capture.captureControlState().retirementReady; },4000));
            }
            manager->remove(&capture); capture.prepareForDestruction(); window->show();
        });
        QVERIFY(capture.startCapture("exit-files"));
        QTRY_VERIFY_WITH_TIMEOUT(!capture.captureControlState().startInFlight,4000);
        const auto dir=capture.sessionDirectory(); original=dir+"/PCAN_USBBUS1.trc";
        const auto meta=QJsonDocument::fromJson(readFile(dir+"/session.json")).object();
        target=dir+'/'+meta["trace_filename_prefix"].toString()+"PCAN_USBBUS1.trc";
        if (fault!="missing") {
            QFile f(original); QVERIFY(f.open(QIODevice::WriteOnly));
            if (fault=="collision") QCOMPARE(f.write("original"),qint64(8));
        }
        if (fault=="collision") { QFile f(target); QVERIFY(f.open(QIODevice::WriteOnly)); QCOMPARE(f.write("existing"),qint64(8)); }
        bool yes=false,questionSeen=false,defaultNo=false,unexpected=false;
        QTimer responder;
        connect(&responder,&QTimer::timeout,this,[&] {
            if (auto* box=qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) {
                // macOS offscreen may expose an empty QMessageBox window title.
                if (box->text().contains("Exit with incomplete Trace files?")) {
                    questionSeen=true; defaultNo=box->defaultButton()==box->button(QMessageBox::No);
                    box->button(yes ? QMessageBox::Yes : QMessageBox::No)->click();
                } else { unexpected=true; box->accept(); }
            }
        });
        responder.start(10);
        QCloseEvent no; window->closeEvent(&no); QVERIFY(!no.isAccepted());
        QTRY_VERIFY_WITH_TIMEOUT(questionSeen,4000); QVERIFY(defaultNo); QVERIFY(!unexpected);
        QVERIFY(window->isVisible()); QVERIFY(!capture.captureControlState().retirementReady);
        QVERIFY(capture.captureControlState().deviceReleased); QVERIFY(capture.captureControlState().namingPending);
        QVERIFY(!capture.startCapture("forbidden"));
        const auto uninitialized=api->uninitializes.load();
        questionSeen=false; yes=true;
        QCloseEvent accepted; window->closeEvent(&accepted); QVERIFY(!accepted.isAccepted());
        QTRY_VERIFY_WITH_TIMEOUT(questionSeen,4000);
        QTRY_VERIFY_WITH_TIMEOUT(capture.captureControlState().retirementReady,4000);
        QTRY_VERIFY_WITH_TIMEOUT(!window->isVisible(),2000);
        responder.stop(); QVERIFY(!unexpected); QCOMPARE(api->uninitializes.load(),uninitialized);
        QVERIFY(capture.captureControlState().namingPending); QVERIFY(!capture.captureControlState().namingComplete);
        QVERIFY(capture.hasCaptureFailure()); QVERIFY(!capture.startCapture("retired"));
        if (fault=="missing") QVERIFY(!QFile::exists(original));
        if (fault=="empty") { QVERIFY(QFile::exists(original)); QCOMPARE(QFileInfo(original).size(),qint64(0)); }
        if (fault=="collision") { QCOMPARE(readFile(original),QByteArray("original")); QCOMPARE(readFile(target),QByteArray("existing")); }
        const auto final=QJsonDocument::fromJson(readFile(dir+"/session.json")).object();
        QVERIFY(final["final_state"].toObject()["trace_files_abandoned_for_shutdown"].toBool());
        QVERIFY(final["final_state"].toObject()["capture_failure"].toBool());
        QCOMPARE(final["capture_completeness"].toString(),QString("UNKNOWN"));
    }
    void captureExitFailureRetainsOwner() {
        QEventLoopLocker keepQtTestAlive; // release before main() destroys QApplication
        Q_UNUSED(keepQtTestAlive);
        window->show();
        auto api=std::make_shared<FakeApi>();
        PCANBasicConnection capture("PCAN_USBBUS1",500000,temp.filePath("exit-failure"),api);
        auto* manager=CANConManager::getInstance(); manager->add(&capture);
        auto cleanup=qScopeGuard([&] {
            if (capture.captureControlState().startInFlight)
                QVERIFY(QTest::qWaitFor([&] { return !capture.captureControlState().startInFlight; },4000));
            if (capture.captureControlState().stopInFlight)
                QVERIFY(QTest::qWaitFor([&] { return !capture.captureControlState().stopInFlight; },4000));
            if (!capture.captureControlState().retirementReady) {
                QMetaObject::invokeMethod(&capture,[&] { api->uninitResult=PCAN_ERROR_OK; },Qt::BlockingQueuedConnection);
                QVERIFY(capture.requestCaptureShutdown());
                QVERIFY(QTest::qWaitFor([&] { return capture.captureControlState().retirementReady; },4000));
            }
            manager->remove(&capture); capture.prepareForDestruction();
        });
        QVERIFY(capture.startCapture("exit-failure"));
        QTRY_VERIFY_WITH_TIMEOUT(!capture.captureControlState().startInFlight,3000);
        QVERIFY(capture.captureControlState().active);
        QMetaObject::invokeMethod(&capture,[&] { api->uninitResult=PCAN_ERROR_ILLHW; },Qt::BlockingQueuedConnection);
        bool warningSeen=false;
        QTimer dismiss;
        connect(&dismiss,&QTimer::timeout,this,[&] {
            if (auto* box=qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) {
                warningSeen=true; box->accept();
            }
        });
        dismiss.start(10);
        QCloseEvent event; window->closeEvent(&event);
        QVERIFY(!event.isAccepted());
        QTRY_VERIFY_WITH_TIMEOUT(warningSeen,4000);
        dismiss.stop();
        QVERIFY(capture.resourceReleaseUnknown());
        QVERIFY(!capture.captureControlState().retirementReady);
        QVERIFY(manager->getConnections().contains(&capture));
        QMetaObject::invokeMethod(&capture,[&] { api->uninitResult=PCAN_ERROR_OK; },Qt::BlockingQueuedConnection);
        QVERIFY(capture.requestCaptureShutdown());
        QTRY_VERIFY_WITH_TIMEOUT(capture.captureControlState().retirementReady,4000);
        QVERIFY(window->isVisible());
    }
    void captureControlFailures_data() {
        QTest::addColumn<QString>("fault");
        QTest::newRow("initialize") << QString("initialize");
        QTest::newRow("trace-enable") << QString("trace-enable");
        QTest::newRow("release") << QString("release");
        QTest::newRow("filename-conflict") << QString("filename-conflict");
    }
    void captureControlFailures() {
        QFETCH(QString, fault);
        auto api = std::make_shared<FakeApi>();
        if (fault == "initialize") api->initResult = PCAN_ERROR_ILLHW;
        if (fault == "trace-enable") api->failSet = PCAN_TRACE_STATUS;
        PCANBasicConnection capture("PCAN_USBBUS1", 500000, temp.filePath("controls-faults"), api);
        auto* manager = CANConManager::getInstance(); manager->add(&capture);
        auto cleanup = qScopeGuard([&] {
            QMetaObject::invokeMethod(&capture, [&] { api->uninitResult = PCAN_ERROR_OK; }, Qt::BlockingQueuedConnection);
            manager->remove(&capture); capture.prepareForDestruction();
        });
        auto worker = [&](const std::function<void()>& f) { return QMetaObject::invokeMethod(&capture, f, Qt::BlockingQueuedConnection); };
        QTRY_VERIFY(window->ui->btnTraceCapture->isEnabled());
        QTRY_VERIFY(startsShown(window->ui->btnTraceCapture) >= 0);
        const int starts = startsShown(window->ui->btnTraceCapture);
        QTest::mouseClick(window->ui->btnTraceCapture, Qt::LeftButton);
        QTRY_VERIFY_WITH_TIMEOUT(!capture.captureControlState().startInFlight,4000);
        QTRY_VERIFY(window->ui->btnTraceCapture->isEnabled());
        if (fault == "release" || fault == "filename-conflict") {
            QVERIFY(capture.captureControlState().active);
            QString originalTrace, conflictingTrace;
            if (fault == "release") {
                QVERIFY(worker([&] { api->uninitResult = PCAN_ERROR_ILLHW; }));
            } else {
                const QString dir = capture.sessionDirectory();
                const auto meta = QJsonDocument::fromJson(readFile(dir + "/session.json")).object();
                originalTrace = dir + "/PCAN_USBBUS1_1.trc";
                conflictingTrace = dir + '/' + meta["trace_filename_prefix"].toString() + "PCAN_USBBUS1_1.trc";
                { QFile f(originalTrace); QVERIFY(f.open(QIODevice::WriteOnly)); QCOMPARE(f.write("original"), qint64(8)); }
                { QFile f(conflictingTrace); QVERIFY(f.open(QIODevice::WriteOnly)); QCOMPARE(f.write("existing"), qint64(8)); }
            }
            QTest::mouseClick(window->ui->btnTraceCapture, Qt::LeftButton);
            QTRY_VERIFY(!capture.captureControlState().stopInFlight);
            QTRY_VERIFY(window->ui->btnTraceCapture->text().contains(QStringLiteral("Retry")));
            if (fault == "release") QVERIFY(capture.resourceReleaseUnknown());
            else { QCOMPARE(readFile(originalTrace), QByteArray("original")); QCOMPARE(readFile(conflictingTrace), QByteArray("existing")); }
            QVERIFY(capture.captureControlState().stopPending);
            QVERIFY(!capture.prepareForDestruction()); // failed cleanup cannot retire/replace the owner
            QVERIFY(!window->ui->leVehicleState->isEnabled());
            QVERIFY(window->ui->btnTraceCapture->text().contains(QStringLiteral("Retry")));
            // Long Stop/health text must not squeeze the capture button to 0 px (it could not be clicked).
            QVERIFY(window->ui->btnTraceCapture->height() > 0 && window->ui->btnTraceCapture->width() > 0);
            QSignalSpy clicks(window->ui->btnTraceCapture, &QAbstractButton::clicked);
            const auto rectText = [](const QRect& r) { return QString("%1,%2 %3x%4").arg(r.x()).arg(r.y()).arg(r.width()).arg(r.height()); };
            const auto widgetName = [](QWidget* w) { return w ? QString("%1/%2").arg(w->metaObject()->className(), w->objectName()) : QString("none"); };
            const auto beforeFirstRetry = capture.captureControlState();
            const QString firstRetry = QString("first retry: enabled=%1 down=%2 stop before=%3/%4 modal=%5 popup=%6")
                .arg(window->ui->btnTraceCapture->isEnabled()).arg(window->ui->btnTraceCapture->isDown())
                .arg(beforeFirstRetry.stopRequest).arg(beforeFirstRetry.stopCompleted)
                .arg(widgetName(QApplication::activeModalWidget()), widgetName(QApplication::activePopupWidget()))
                + QString(" geom: button=%1 visible=%2 region=%3 window=%4 minHint=%5 status=%6 at-center=%7")
                .arg(rectText(window->ui->btnTraceCapture->geometry())).arg(window->ui->btnTraceCapture->isVisible())
                .arg(rectText(window->ui->btnTraceCapture->visibleRegion().boundingRect())).arg(rectText(window->geometry()))
                .arg(QString("%1x%2").arg(window->minimumSizeHint().width()).arg(window->minimumSizeHint().height()))
                .arg(rectText(window->ui->lblTraceCaptureStatus->geometry()))
                .arg(widgetName(window->childAt(window->ui->btnTraceCapture->mapTo(window, window->ui->btnTraceCapture->rect().center()))));
            QTest::mouseClick(window->ui->btnTraceCapture, Qt::LeftButton);
            const QString firstRetryClicks = QString(" clicked=%1 stop after=%2").arg(clicks.count()).arg(capture.captureControlState().stopRequest);
            QTRY_VERIFY(!capture.captureControlState().stopInFlight);
            QTRY_VERIFY(window->ui->btnTraceCapture->isEnabled());
            QCOMPARE(api->initializes.load(), 1); // retry Stop must never start a session
            if (fault == "release") { QVERIFY(worker([&] { api->uninitResult = PCAN_ERROR_OK; })); }
            else {
                QVERIFY(QFile::remove(conflictingTrace)); // remove only our conflicting test fixture
                QVERIFY(!QFileInfo::exists(conflictingTrace));
            }
            const auto pre = capture.captureControlState();
            const QString beforeRetry = firstRetry + firstRetryClicks + QString("; before retry: down=%7 modal=%8 popup=%9 button enabled=%1 text=%2 stop=%3/%4 inFlight=%5 health=%6")
                .arg(window->ui->btnTraceCapture->isEnabled()).arg(window->ui->btnTraceCapture->text())
                .arg(pre.stopRequest).arg(pre.stopCompleted).arg(pre.stopInFlight).arg(pre.health).arg(window->ui->btnTraceCapture->isDown())
                .arg(widgetName(QApplication::activeModalWidget()), widgetName(QApplication::activePopupWidget()));
            QTest::mouseClick(window->ui->btnTraceCapture, Qt::LeftButton);
            const auto post = capture.captureControlState();
            const QString afterRetry = QString("after retry click: clicked=%5 stop=%1/%2 inFlight=%3 status=%4")
                .arg(post.stopRequest).arg(post.stopCompleted).arg(post.stopInFlight).arg(window->ui->lblTraceCaptureStatus->text().left(200)).arg(clicks.count());
            QTRY_VERIFY(!capture.captureControlState().stopInFlight);
            const auto controlState = [&] { // printed only when the wait below fails
                const auto st = capture.captureControlState();
                return QString("stop=%11/%12 active=%1 stopPending=%2 releaseUnknown=%3 start=%4 retirementReady=%5 naming=%6/%7 diagnostics=%8 op=%9 health=%10")
                    .arg(st.active).arg(st.stopPending).arg(st.releaseUnknown).arg(st.startInFlight).arg(st.retirementReady)
                    .arg(st.namingPending).arg(st.namingComplete).arg(st.diagnosticsComplete).arg(st.operation, st.health).arg(st.stopRequest).arg(st.stopCompleted)
                    .append(" files=").append(QDir(capture.sessionDirectory()).entryList(QDir::Files).join(','))
                    .append("; ").append(beforeRetry).append("; ").append(afterRetry)
                    .append("; events.txt=").append(QString::fromUtf8(readFile(capture.sessionDirectory() + "/events.txt")).right(3000)).toUtf8();
            };
            QTRY_VERIFY2(window->ui->leVehicleState->isEnabled(), controlState().constData());
            QVERIFY(!capture.resourceReleaseUnknown()); QVERIFY(!capture.captureControlState().stopPending);
            QTRY_COMPARE(startsShown(window->ui->btnTraceCapture), starts + 1); // issue #15 item 6: it started (its Stop failed)
            if (fault == "filename-conflict") { // issue #4 7540360218: the folder is renamed once its files are final
                const QDir now(capture.sessionDirectory()); QVERIFY(now.path() != QFileInfo(originalTrace).path());
                QVERIFY(!now.exists(QFileInfo(originalTrace).fileName())); QCOMPARE(readFile(now.filePath(QFileInfo(conflictingTrace).fileName())), QByteArray("original"));
            }
        } else {
            QVERIFY(!capture.captureControlState().active); QVERIFY(capture.hasCaptureFailure());
            QTRY_VERIFY(window->ui->lblTraceCaptureStatus->text().contains(QStringLiteral("capture error"), Qt::CaseInsensitive));
            // Issue #15 item 6: a failed Start is not counted (after a Trace failure the button is Retry Stop).
            if (fault == "initialize") QCOMPARE(startsShown(window->ui->btnTraceCapture), starts);
            QVERIFY(worker([&] { api->initResult = PCAN_ERROR_OK; api->failSet = -1; }));
        }
        if (fault=="trace-enable") {
            QTest::mouseClick(window->ui->btnTraceCapture, Qt::LeftButton);
            QTRY_VERIFY(!capture.captureControlState().stopInFlight);
            QVERIFY(!capture.captureControlState().active);
            QVERIFY(capture.captureControlState().deviceReleased);
            QCOMPARE(capture.captureControlState().traceClosure,CANConnection::TraceClosure::Unknown);
            QVERIFY(capture.captureControlState().stopPending);
            QVERIFY(!capture.startCapture("unsafe restart"));
            QCOMPARE(api->initializes.load(),1);
            QTRY_VERIFY(window->ui->lblTraceCaptureStatus->text().contains("UNKNOWN"));
            return;
        }
        QTest::mouseClick(window->ui->btnTraceCapture, Qt::LeftButton);
        QTRY_VERIFY_WITH_TIMEOUT(!capture.captureControlState().startInFlight,4000);
        QTRY_VERIFY(window->ui->btnTraceCapture->isEnabled());
        QVERIFY(capture.captureControlState().active);
        QTest::mouseClick(window->ui->btnTraceCapture, Qt::LeftButton);
        QTRY_VERIFY(!capture.captureControlState().stopInFlight);
        QVERIFY(!capture.captureControlState().active); QVERIFY(!api->wrongThread.load());
    }
    void csvFailureKeepsPcanCapture_data() {
        QTest::addColumn<QString>("fault");
        QTest::newRow("row") << QString("row");
        QTest::newRow("filtered-row") << QString("filtered-row");
        QTest::newRow("flush") << QString("flush");
        QTest::newRow("header") << QString("header");
    }
    void csvFailureKeepsPcanCapture() {
        QFETCH(QString, fault);
        auto api = std::make_shared<FakeApi>();
        PCANBasicConnection capture("PCAN_USBBUS1", 500000, temp.filePath("captures"), api, 64);
        auto *manager = CANConManager::getInstance(); manager->add(&capture);
        qint64 received = 0;
        const auto observation = connect(manager, &CANConManager::framesReceived, window,
            [&](CANConnection *source, const QVector<CommFrame> &batch) {
                if (source == &capture) received += batch.size();
            });
        auto cleanup = qScopeGuard([&] {
            disconnect(observation); manager->remove(&capture); capture.prepareForDestruction();
        });
        auto onWorker = [&](const std::function<void()> &f) {
            return QMetaObject::invokeMethod(&capture, f, Qt::BlockingQueuedConnection);
        };
        QSignalSpy errors(&capture, &CANConnection::error);
        capture.start(); QCOMPARE(capture.getStatus(), CANCon::CONNECTED);
        const QString session = capture.sessionDirectory(); QVERIFY(!session.isEmpty());
        int traceSetsBefore = 0;
        QVERIFY(onWorker([&] { traceSetsBefore = api->sets.count(PCAN_TRACE_STATUS); api->data(4); }));
        QTRY_COMPARE_WITH_TIMEOUT(received, qint64(4), 3000);
        if (fault == "header") {
            P1LoggingFaults::failWrite(P1LoggingFaults::writeCalls() + 1, -1);
            chooseLog(false, true, path());
        } else {
            QVERIFY(start(fault == "filtered-row"));
            if (fault == "flush") P1LoggingFaults::failFlush(P1LoggingFaults::flushCalls() + 1);
            else P1LoggingFaults::failWrite(P1LoggingFaults::writeCalls() + 2, 7);
            QVERIFY(onWorker([&] { api->data(4); }));
            QTRY_COMPARE_WITH_TIMEOUT(received, qint64(8), 3000);
            if (fault == "flush") { window->continuousLogFlushCounter = 8; window->tickGUIUpdate(); }
        }
        assertFailedGui();
        const auto before = received;
        QVERIFY(onWorker([&] { api->data(8); }));
        QTRY_COMPARE_WITH_TIMEOUT(received, before + 8, 3000); // actual post-fault frames reached MainWindow
        QCOMPARE(capture.getStatus(), CANCon::CONNECTED);
        QVERIFY(!capture.hasCaptureFailure()); QVERIFY(!capture.resourceReleaseUnknown());
        QCOMPARE(capture.sessionDirectory(), session);
        QCOMPARE(api->initializes.load(), 1); QCOMPARE(api->uninitializes.load(), 0);
        bool traceOn = false; int traceSetsAfter = 0;
        QVERIFY(onWorker([&] {
            traceOn = api->values[PCAN_TRACE_STATUS] == PCAN_PARAMETER_ON;
            traceSetsAfter = api->sets.count(PCAN_TRACE_STATUS);
        }));
        QVERIFY(traceOn); QCOMPARE(traceSetsAfter, traceSetsBefore); QCOMPARE(errors.count(), 0);
        const QByteArray events = readFile(session + "/events.txt");
        QVERIFY(events.contains("session begin")); QVERIFY(events.contains("completeness UNKNOWN"));
        // Runtime Trace observation comes from state; events.txt is startup-only.
        QVERIFY(!events.contains("Trace active"));
        QVERIFY(capture.captureControlState().health.contains("Trace ON"));
        QVERIFY(!events.contains("FAILED")); QVERIFY(!events.contains("session stopped"));
        // Restart only the CSV file: no PCAN release/reinitialize is allowed.
        P1LoggingFaults::reset(); QVERIFY(start());
        QVERIFY(onWorker([&] { api->data(4); }));
        QTRY_COMPARE_WITH_TIMEOUT(window->continuousFrameCount, qint64(4), 3000);
        QVERIFY(window->stopContinuousLog());
        QVector<CommFrame> parsed;
        QVERIFY(FrameFileIO::loadNativeCSVFile(FrameFileIO::continuousFileName(), &parsed));
        QCOMPARE(parsed.size(), 4); QCOMPARE(api->initializes.load(), 1); QCOMPARE(api->uninitializes.load(), 0);
        capture.stop(); QCOMPARE(capture.getStatus(), CANCon::NOT_CONNECTED);
        QCOMPARE(api->uninitializes.load(), 1);
        QVERIFY(onWorker([&] { traceOn = api->values[PCAN_TRACE_STATUS] == PCAN_PARAMETER_ON; }));
        QVERIFY(!traceOn); QVERIFY(!api->wrongThread.load());
        QVERIFY(capture.prepareForDestruction());
        QVERIFY(capture.sessionDirectory() != session); // issue #4 7540360218: renamed once its files are final
        const auto stopped = QJsonDocument::fromJson(readFile(capture.sessionDirectory() + "/session.json")).object();
        QVERIFY(stopped["closed_normally"].toBool());
        QCOMPARE(stopped["trace_final"].toObject()["state"].toString(),QString("confirmed_off"));
        QCOMPARE(stopped["capture_completeness"].toString(),QString("UNKNOWN"));
        QVERIFY(!stopped["final_state"].toObject()["capture_failure"].toBool());
        QVERIFY(stopped["event_preservation"].toString().contains("latest sampled"));
    }
#endif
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
int main(int argc, char **argv) {
    QApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
    QApplication app(argc, argv);
    TestP1Logging tests;
    return QTest::qExec(&tests, argc, argv);
}
#include "tst_logging.moc"
