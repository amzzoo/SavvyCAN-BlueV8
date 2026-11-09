#include <QtTest>
#include <QSettings>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QComboBox>
#include <QCheckBox>
#include "framesenderobject.h"
#include "frameplaybackobject.h"
#include "frameplaybackwindow.h"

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
        QVERIFY(settings.isValid());
        QCoreApplication::setOrganizationName("BlueV8-P1-Isolated");
        QCoreApplication::setApplicationName("UI-Regression");
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings.path());
        QVERIFY(CANConManager::getInstance()->getConnections().isEmpty());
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
