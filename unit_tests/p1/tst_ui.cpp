#include <QtTest>
#include <QSettings>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QComboBox>
#include <QCheckBox>
#include <QScopeGuard>
#include <QSemaphore>
#include <algorithm>
#include <memory>
#include "framesenderobject.h"
#include "frameplaybackobject.h"
#include "frameplaybackwindow.h"
#include "canframemodel.h"
#include "../qtest_serialized_messages.h"

class TestP1UI : public QObject
{
    Q_OBJECT
private:
    QTemporaryDir settings;
    static CommFrame frame(quint32 id) {
        CommFrame f;
        f.setFrameId(id);
        f.setBus(0);
        f.setPayload(QByteArray::fromHex("0102"));
        f.setTimeStamp(CommFrame::TimeStamp(0, 1000));
        return f;
    }
    static FrameSendData record() {
        FrameSendData r;
        r.enabled = false;
        r.count = 0;
        r.setFrameId(0x123);
        r.setBus(0);
        r.setPayload(QByteArray::fromHex("0102"));
        Trigger trigger{};
        trigger.bus = -1;
        trigger.ID = -1;
        trigger.milliseconds = 1;
        trigger.maxCount = -1;
        trigger.readyCount = true;
        trigger.triggerMask = TRG_MS;
        r.triggers.append(trigger);
        return r;
    }
private slots:
    void initTestCase() {
        BlueV8Test::serializeQtTestMessages();
        QVERIFY(settings.isValid());
        QCoreApplication::setOrganizationName("BlueV8-P1-Isolated");
        QCoreApplication::setApplicationName("UI-Regression");
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings.path());
        QVERIFY(CANConManager::getInstance()->getConnections().isEmpty());
    }

    void frameCellFormatting_data() {
        QTest::addColumn<QByteArray>("payload");
        QTest::addColumn<int>("bytesPerLine");
        QTest::addColumn<int>("kind"); // data, RTR, error
        QTest::addColumn<bool>("hex");
        QTest::addColumn<QString>("ascii");
        QTest::addColumn<QString>("text");
        const auto bytes = QByteArray::fromHex("00417e7f80ff2009");
        QTest::newRow("hex-8") << bytes << 8 << 0 << true << QString(".A~... .") << QString("00 41 7E 7F 80 FF 20 09 ");
        QTest::newRow("hex-wrap") << bytes << 4 << 0 << true << QString(".A~.\n.. .") << QString("00 41 7E 7F\n80 FF 20 09 ");
        QTest::newRow("decimal-wrap") << bytes << 4 << 0 << false << QString(".A~.\n.. .") << QString("0 65 126 127\n128 255 32 9 ");
        QTest::newRow("empty") << QByteArray() << 8 << 0 << true << QString() << QString();
        QTest::newRow("rtr") << bytes << 8 << 1 << true << QString() << QString();
        QTest::newRow("error") << bytes << 8 << 2 << true << QString("ERROR") << QString("00 41 7E 7F 80 FF 20 09 \nUnknown error type");
        QTest::newRow("fd-64") << bytes.repeated(8) << 8 << 0 << true
            << QString(".A~... .\n").repeated(7) + ".A~... ."
            << QString("00 41 7E 7F 80 FF 20 09\n").repeated(7) + "00 41 7E 7F 80 FF 20 09 ";
    }
    void frameCellFormatting() {
        QFETCH(QByteArray,payload); QFETCH(int,bytesPerLine); QFETCH(int,kind);
        QFETCH(bool,hex); QFETCH(QString,ascii); QFETCH(QString,text);
        CommFrameModel model;
        model.setBytesPerLine(bytesPerLine); model.setHexMode(hex); model.setInterpretMode(false);
        auto f = frame(0x321); f.setPayload(payload);
        if (kind == 1) f.setFrameType(CommFrame::RemoteRequestFrame);
        if (kind == 2) { f.setFrameType(CommFrame::ErrorFrame); f.setError(CommFrame::UnknownError); }
        model.addFrame(f,false);
        QCOMPARE(model.data(model.index(0,int(Column::ASCII)),Qt::DisplayRole).toString(),ascii);
        QCOMPARE(model.data(model.index(0,int(Column::Data)),Qt::DisplayRole).toString(),text);
    }
    void frameFormattingCost() {
        CommFrameModel model; model.setHexMode(true); model.setInterpretMode(false);
        auto f = frame(0x321); f.setPayload(QByteArray::fromHex("00417e7f80ff2009")); model.addFrame(f,false);
        const auto hex = model.index(0,int(Column::Data)), ascii = model.index(0,int(Column::ASCII));
        constexpr int iterations = 20000;
        qint64 characters = 0; QElapsedTimer timer; timer.start();
        for (int i=0;i<iterations;++i) {
            characters += model.data(hex,Qt::DisplayRole).toString().size();
            characters += model.data(ascii,Qt::DisplayRole).toString().size();
        }
        QCOMPARE(characters,qint64(iterations*32));
        qInfo() << "FRAME_FORMAT_COST" << "iterations" << iterations << "elapsed_ns" << timer.nsecsElapsed();
    }

    void senderSnapshotIsolation() {
        QVector<CommFrame> frames;
        FrameSenderObject sender(&frames);
        sender.initialize();
        sender.addSendRecord(record());
        FrameSendData snapshot;
        QVERIFY(sender.getSendRecord(0, snapshot));
        snapshot.triggers.clear();
        snapshot.setPayload(QByteArray::fromHex("ffff"));
        snapshot.enabled = true;
        FrameSendData unchanged;
        QVERIFY(sender.getSendRecord(0, unchanged));
        QCOMPARE(unchanged.triggers.size(), 1);
        QCOMPARE(unchanged.payload(), QByteArray::fromHex("0102"));
        QVERIFY(!unchanged.enabled);
        QVERIFY(!sender.getSendRecord(-1, unchanged));
        QVERIFY(!sender.getSendRecord(1, unchanged));
    }

    void senderEditsRunBetweenTimerCallbacks() {
        QVector<CommFrame> frames;
        FrameSenderObject sender(&frames);
        sender.initialize();
        auto r = record();
        sender.addSendRecord(r);
        r.enabled = true;
        sender.setSendRecordField(0, r, FrameSenderObject::RecordField::Enabled);
        sender.startSending();
        FrameSendData snapshot;
        QTRY_VERIFY(sender.getSendRecord(0, snapshot) && snapshot.count > 0);
        int priorCount = snapshot.count;
        for (int i = 0; i < 32; ++i) {
            // Deliberately use a stale snapshot. Edits must not rewind timer-owned counters.
            r.setPayload(QByteArray(2, char(i)));
            sender.setSendRecordField(0, r, FrameSenderObject::RecordField::Payload);
            r.triggers[0].milliseconds = 1 + i % 3;
            sender.setSendRecordField(0, r, FrameSenderObject::RecordField::Triggers);
            QVERIFY(sender.getSendRecord(0, snapshot));
            QCOMPARE(snapshot.payload(), QByteArray(2, char(i)));
            QCOMPARE(snapshot.triggers.size(), 1);
            QVERIFY(snapshot.count >= priorCount);
            priorCount = snapshot.count;
        }
        sender.stopSending();
        QVERIFY(sender.getSendRecord(0, snapshot));
        priorCount = snapshot.count;
        QTest::qWait(5);
        QVERIFY(sender.getSendRecord(0, snapshot));
        QCOMPARE(snapshot.count, priorCount);
    }

    void senderShutdownJoinsWorker() {
        QVector<CommFrame> frames;
        QPointer<FrameSenderObject> sender = new FrameSenderObject(&frames);
        sender->initialize();
        QSignalSpy finished(sender->thread(), &QThread::finished);
        sender->startSending();
        delete sender.data();
        QVERIFY(sender.isNull());
        QCOMPARE(finished.count(), 1);
    }

    // Issue #4 audit. The frame list belongs to the GUI thread, which trims it at the frame limit and
    // clears it while frames arrive: the sender thread gets copies of what was announced, never the list.
    void senderGetsCopiesNotTheLiveList() {
        QVector<CommFrame> frames;
        FrameSenderObject sender(&frames);
        sender.initialize();
        auto cachedIds = [&sender] {
            QList<int> ids;
            QMetaObject::invokeMethod(&sender, [&] { ids = sender.frameCache.keys(); }, Qt::BlockingQueuedConnection);
            std::sort(ids.begin(), ids.end());
            return ids;
        };
        frames.append(frame(0x100));
        frames.append(frame(0x200));
        sender.modelFramesChanged(2);
        frames.clear(); // what Clear Frames or the frame limit does right after a batch was announced
        frames.append(frame(0x300));
        QCOMPARE(cachedIds(), QList<int>({0x100, 0x200}));
        sender.modelFramesChanged(5); // more than the list holds: ignored
        sender.modelFramesChanged(-1); // all frames deleted: the cache keeps what it saw
        QCOMPARE(cachedIds(), QList<int>({0x100, 0x200}));
        sender.modelFramesChanged(-2); // a totally new set: rebuilt from the list as it is now
        frames.clear();
        QCOMPARE(cachedIds(), QList<int>({0x300}));
        QCOMPARE(sender.queuedFrames.loadRelaxed(), 0);

        // a sender thread that is stuck gets a bounded backlog and catches up afterwards
        sender.maxQueuedFrames = 3;
        auto entered = std::make_shared<QSemaphore>(); // shared: the sender thread may outlive a failed check
        auto hold = std::make_shared<QSemaphore>();
        auto unblock = qScopeGuard([hold] { hold->release(); });
        QVERIFY(QMetaObject::invokeMethod(&sender, [entered, hold] { entered->release(); hold->acquire(); },
                                          Qt::QueuedConnection));
        QVERIFY(entered->tryAcquire(1, 5000));
        frames.append(frame(0x400));
        frames.append(frame(0x500));
        sender.modelFramesChanged(2);
        frames.append(frame(0x600));
        frames.append(frame(0x700));
        QTest::ignoreMessage(QtWarningMsg, "Frame sender is not keeping up; new frames are not handed to it until it does");
        sender.modelFramesChanged(2); // 2 waiting + 2 new > 3: not handed over
        sender.modelFramesChanged(2); // reported once
        QCOMPARE(sender.queuedFrames.loadRelaxed(), 2);
        hold->release();
        QCOMPARE(cachedIds(), QList<int>({0x300, 0x400, 0x500}));
        QCOMPARE(sender.queuedFrames.loadRelaxed(), 0);
        sender.modelFramesChanged(2); // room again
        QCOMPARE(cachedIds(), QList<int>({0x300, 0x400, 0x500, 0x600, 0x700}));
    }

    void playbackRetainsSequenceAcrossListGrowthAndRemoval() {
        FramePlaybackObject worker;
        worker.initialize();
        QList<QSharedPointer<SequenceItem>> sequences;
        auto first = QSharedPointer<SequenceItem>::create();
        first->data.append(frame(0x321));
        first->idFilters.insert(0x321, true);
        first->maxLoops = 100;
        first->currentLoopCount = 0;
        sequences.append(first);
        worker.setSequenceObject(first);
        QWeakPointer<SequenceItem> lifetime(first);
        SequenceItem *address = first.data();
        first.clear();
        for (int i = 0; i < 64; ++i) sequences.append(QSharedPointer<SequenceItem>::create());
        QCOMPARE(sequences.first().data(), address);
        sequences.removeFirst();
        QVERIFY(!lifetime.isNull()); // the worker owns the selected item even after GUI removal
        worker.stepPlaybackForward();
        worker.stopPlayback();
        worker.setSequenceObject({});
        QVERIFY(lifetime.isNull());
    }

    void playbackWindowAppendSelectRemoveAndDestroy() {
        QVector<CommFrame> frames{frame(0x101)};
        FramePlaybackWindow window(&frames);
        auto *table = window.findChild<QTableWidget *>("tblSequence");
        QVERIFY(table);
        for (int i = 0; i < 32; ++i)
            QVERIFY(QMetaObject::invokeMethod(&window, "btnLoadLive", Qt::DirectConnection));
        QCOMPARE(table->rowCount(), 32);
        QVERIFY(QMetaObject::invokeMethod(&window, "seqTableCellClicked", Qt::DirectConnection,
                                         Q_ARG(int, 31), Q_ARG(int, 0)));
        QVERIFY(QMetaObject::invokeMethod(&window, "btnDeleteCurrSeq", Qt::DirectConnection));
        QCOMPARE(table->rowCount(), 31);
        for (int i = 0; i < 31; ++i)
            QVERIFY(QMetaObject::invokeMethod(&window, "btnDeleteCurrSeq", Qt::DirectConnection));
        QCOMPARE(table->rowCount(), 0);
        // A queued completion from a removed sequence must not access an empty list.
        QVERIFY(QMetaObject::invokeMethod(&window, "EndOfFrameCache", Qt::DirectConnection));
        window.close();
    }

    void playbackWindowEditsAndDestructionWhileTimerActive() {
        QSettings().setValue("Playback/DefSpeed", 1);
        QVector<CommFrame> frames(2048, frame(0x777));
        QScopedPointer<FramePlaybackWindow> owner(new FramePlaybackWindow(&frames));
        auto *window = owner.data();
        auto *table = window->findChild<QTableWidget *>("tblSequence");
        QVERIFY(table);
        QVERIFY(CANConManager::getInstance()->getConnections().isEmpty());
        auto *bus = window->findChild<QComboBox *>("comboCANBus");
        auto *originalTiming = window->findChild<QCheckBox *>("cbOriginalTiming");
        QVERIFY(bus); QVERIFY(originalTiming);
        // "All" iterates over zero hardware buses. "From File" preserves bus 0
        // and reaches the manager's software-only path without any device.
        bus->setCurrentIndex(bus->count() - 1);
        originalTiming->setChecked(false);
        QVERIFY(QMetaObject::invokeMethod(window, "useOrigTimingClicked", Qt::DirectConnection));
        bool observed = false;
        const auto connection = connect(CANConManager::getInstance(), &CANConManager::framesReceived,
            window, [&observed](CANConnection*, const QVector<CommFrame>& batch) {
                for (const auto& f : batch) if (f.frameId() == 0x777) observed = true;
            });
        QVERIFY(QMetaObject::invokeMethod(window, "btnLoadLive", Qt::DirectConnection));
        table->item(0, 1)->setText("10000");
        QVERIFY(QMetaObject::invokeMethod(window, "btnPlayClick", Qt::DirectConnection));
        QTRY_VERIFY(observed); // actual timer-driven data reached the software bus
        QVERIFY(QMetaObject::invokeMethod(window, "btnLoadLive", Qt::DirectConnection));
        QCOMPARE(table->rowCount(), 2);
        observed = false;
        QVERIFY(QMetaObject::invokeMethod(window, "btnPlayClick", Qt::DirectConnection));
        QTRY_VERIFY(observed);
        QVERIFY(QMetaObject::invokeMethod(window, "btnDeleteCurrSeq", Qt::DirectConnection));
        QCOMPARE(table->rowCount(), 1);
        observed = false;
        QVERIFY(QMetaObject::invokeMethod(window, "btnPlayClick", Qt::DirectConnection));
        QTRY_VERIFY(observed);
        owner.reset(); // finalization must join the live timer before owned data dies
        disconnect(connection);
    }
};

QTEST_MAIN(TestP1UI)
#include "tst_ui.moc"
