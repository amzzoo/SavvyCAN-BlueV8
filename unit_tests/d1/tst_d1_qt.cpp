// Real Qt target: production classes/QAtomicInt, QObject ownership and worker calls.
// Written for execution where Qt is available; see reports for actual execution status.
// No PCAN API, device, Windows integration or full ConnectionWindow is exercised.
#include <QtTest>
#include <QPointer>
#include <QSettings>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QThread>
#include <array>
#include <atomic>
#include <chrono>
#include <limits>
#include <thread>
#include <vector>
#include "connections/canconmanager.h"
#include "connections/canconnectionmodel.h"

static CommFrame frame(int id)
{
    CommFrame value;
    value.setFrameId(static_cast<quint32>(id));
    value.setPayload(QByteArray::number(id));
    value.setBus(0);
    value.setTimeStamp(CommFrame::TimeStamp::fromMicroSeconds(123456789));
    return value;
}

template<class T> static void commitFull(LFQueue<T>& queue)
{
#ifdef QT_DEBUG
    QTest::ignoreMessage(QtCriticalMsg, "BUG: queueing in full queue");
#endif
    queue.queue();
}

template<class T> static void popEmpty(LFQueue<T>& queue)
{
#ifdef QT_DEBUG
    QTest::ignoreMessage(QtCriticalMsg, "BUG: dequeueing an empty queue");
#endif
    queue.dequeue();
}

class TestConnection final : public CANConnection
{
public:
    TestConnection(std::atomic<int>& destructionCount, bool worker = false)
        : CANConnection("D1-test", "no-hardware", CANCon::NONE,
                        0, 500000, false, 2000000, 1, 4, worker),
          destructions(destructionCount) {}
    ~TestConnection() override { ++destructions; }
    std::atomic<int> sends{0}, starts{0}, stops{0};
    std::atomic<bool> sendResult{true};

protected:
    void piStarted() override { ++starts; setStatus(CANCon::CONNECTED); }
    void piStop() override { ++stops; setStatus(CANCon::NOT_CONNECTED); }
    void piSuspend(bool suspended) override { setCapSuspended(suspended); }
    void piSetBusSettings(int bus, CANBus settings) override { setBusConfig(bus, settings); }
    bool piGetBusSettings(int bus, CANBus& settings) override { return getBusConfig(bus, settings); }
    bool piSendFrame(const CommFrame&) override { ++sends; return sendResult.load(); }
private:
    std::atomic<int>& destructions;
};

// Keeps every live object alive until explicit cleanup, including early QVERIFY returns.
// Stop and move back while the worker is running; base destructor can then quit/join it.
// This is fixture cleanup, not a change to production thread lifecycle.
class Connections
{
public:
    CANConManager* manager = CANConManager::getInstance();
    TestConnection* create(std::atomic<int>& destroyed, bool worker = false)
    {
        auto* connection = new TestConnection(destroyed, worker);
        objects.push_back(connection);
        return connection;
    }
    ~Connections()
    {
        for (const auto& pointer : objects) {
            if (!pointer) continue;
            auto* connection = pointer.data();
            manager->remove(connection);
            connection->stop();
            auto* caller = QThread::currentThread();
            if (connection->thread() != caller) {
                bool moved = false;
                const bool invoked = QMetaObject::invokeMethod(connection, [&] {
                    moved = connection->moveToThread(caller);
                }, Qt::BlockingQueuedConnection);
                if (!invoked || !moved) qFatal("D1 fixture could not return object to test thread");
            }
            delete connection;
        }
    }
private:
    std::vector<QPointer<TestConnection>> objects;
};

class D1QtTest : public QObject
{
    Q_OBJECT
private slots:
    void initTestCase()
    {
        QVERIFY(settingsDirectory.isValid());
        QCoreApplication::setOrganizationName("BlueV8D1Regression");
        QCoreApplication::setApplicationName("IsolatedQtTest");
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settingsDirectory.path());
        QSettings settings;
        settings.setValue("Main/TimeClock", false);
    }

    void queueNormalAndFull()
    {
        LFQueue<CommFrame> queue;
        QVERIFY(queue.setSize(4));
        for (int i = 0; i < 3; ++i) {
            QVERIFY(queue.get());
            *queue.get() = frame(i);
            queue.queue();
        }
        QVERIFY(!queue.get());
        for (int i = 0; i < 5; ++i) commitFull(queue);
        for (int i = 0; i < 3; ++i) {
            QVERIFY(queue.peek());
            QCOMPARE(queue.peek()->frameId(), quint32(i));
            QCOMPARE(queue.peek()->payload(), QByteArray::number(i));
            QCOMPARE(queue.peek()->timeStamp().seconds(), qint64(123));
            QCOMPARE(queue.peek()->timeStamp().microSeconds(), qint64(456789));
            queue.dequeue();
        }
        QVERIFY(!queue.peek());
        popEmpty(queue);
        QVERIFY(!queue.peek());
    }

    void queueBoundaryAndResize()
    {
        LFQueue<int> queue;
        QVERIFY(!queue.get()); QVERIFY(!queue.peek());
        queue.queue(); queue.dequeue();
        QVERIFY(!queue.setSize(-1));
        for (int size : {0, 1}) {
            QVERIFY(queue.setSize(size));
            queue.queue(); queue.dequeue();
            QVERIFY(!queue.get()); QVERIFY(!queue.peek());
        }
        QVERIFY(queue.setSize(2));
        for (int i = 0; i < 1000; ++i) {
            QVERIFY(queue.get()); *queue.get() = i; queue.queue();
            QVERIFY(!queue.get()); commitFull(queue);
            QVERIFY(queue.peek()); QCOMPARE(*queue.peek(), i); queue.dequeue();
        }
        QVERIFY(queue.setSize(8));
        for (int i = 0; i < 5; ++i) { *queue.get() = i; queue.queue(); }
        queue.dequeue(); queue.dequeue();
        QVERIFY(queue.setSize(2)); QVERIFY(!queue.peek());
        *queue.get() = 42; queue.queue();
        QVERIFY(!queue.setSize(-1)); QCOMPARE(*queue.peek(), 42);
        QVERIFY(queue.setSize(0)); QVERIFY(!queue.get()); QVERIFY(!queue.peek());
    }

    void queueSpsc()
    {
        LFQueue<CommFrame> queue; QVERIFY(queue.setSize(127));
        constexpr int count = 1000000;
        std::atomic<bool> timeout{false};
        std::atomic<int> timeoutSide{0}; // 1 producer, 2 consumer; first deadline observer
        int produced = 0, consumed = 0, firstExpected = -1;
        quint32 firstActual = 0;
        QByteArray firstPayload;
        quint64 producerWaits = 0, consumerWaits = 0;
        const auto started = std::chrono::steady_clock::now();
        const auto deadline = started + std::chrono::seconds(30);
        auto expire = [&](int side) {
            int none = 0;
            timeoutSide.compare_exchange_strong(none, side);
            timeout = true;
        };
        std::thread consumer([&] {
            for (int i = 0; i < count; ++i) {
                CommFrame* value;
                while (!(value = queue.peek())) {
                    ++consumerWaits;
                    if (timeout) return;
                    if (std::chrono::steady_clock::now() > deadline) { expire(2); return; }
                    std::this_thread::yield();
                }
                if ((value->frameId() != quint32(i) || value->payload() != QByteArray::number(i)) && firstExpected < 0) {
                    firstExpected = i; firstActual = value->frameId(); firstPayload = value->payload();
                }
                queue.dequeue(); ++consumed;
            }
        });
        for (int i = 0; i < count; ++i) {
            CommFrame* slot;
            while (!(slot = queue.get())) {
                ++producerWaits;
                if (timeout) break;
                if (std::chrono::steady_clock::now() > deadline) { expire(1); break; }
                std::this_thread::yield();
            }
            if (timeout) break;
            *slot = frame(i); queue.queue(); ++produced;
        }
        consumer.join();
        const bool tailNonempty = queue.peek() != nullptr;
        const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now()-started).count();
        const QString detail = QString("SPSC_DIAGNOSTIC count=%1 deadline_ms=30000 produced=%2 consumed=%3 "
            "timeout=%4 timeout_side=%5 order_error=%6 first_expected=%7 first_actual=%8 "
            "first_payload_hex=%9 tail_nonempty=%10 producer_waits=%11 consumer_waits=%12 elapsed_ms=%13")
            .arg(count).arg(produced).arg(consumed).arg(timeout.load()).arg(timeoutSide.load())
            .arg(firstExpected >= 0).arg(firstExpected).arg(firstActual).arg(QString::fromLatin1(firstPayload.toHex()))
            .arg(tailNonempty).arg(producerWaits).arg(consumerWaits).arg(elapsed);
        // Log every independent outcome before any assertion can return from this slot.
        qInfo().noquote() << detail;
        QVERIFY2(!timeout, qPrintable(detail));
        QVERIFY2(firstExpected < 0, qPrintable(detail));
        QVERIFY2(!tailNonempty, qPrintable(detail));
        QCOMPARE(produced, count); QCOMPARE(consumed, count);
    }

    void movePreservesQObject()
    {
        std::array<std::atomic<int>, 3> destroyed{};
        {
            Connections owned;
            CANConnectionModel model;
            std::array<TestConnection*, 3> objects{};
            for (int i = 0; i < 3; ++i) {
                objects[i] = owned.create(destroyed[i], i == 1);
                model.add(objects[i]); objects[i]->start();
            }
            QPointer<TestConnection> worker = objects[1];
            QThread* originalThread = worker->thread();
            QSignalSpy resets(&model, &QAbstractItemModel::modelReset);
            QSignalSpy dying(worker.data(), &QObject::destroyed);
            for (int i = 0; i < 10; ++i) {
                QVERIFY(model.moveConnection(2, 1));
                QCOMPARE(model.getAtIdx(1), static_cast<CANConnection*>(objects[2]));
                QCOMPARE(model.getAtIdx(2), static_cast<CANConnection*>(objects[1]));
                QVERIFY(model.moveConnection(1, 2));
                for (int n = 0; n < 3; ++n) {
                    QCOMPARE(model.getAtIdx(n), static_cast<CANConnection*>(objects[n]));
                    QCOMPARE(destroyed[n].load(), 0);
                    QCOMPARE(objects[n]->starts.load(), 1);
                    QCOMPARE(objects[n]->stops.load(), 0);
                }
            }
            QCOMPARE(resets.count(), 20); QCOMPARE(dying.count(), 0);
            QVERIFY(worker); QCOMPARE(worker->thread(), originalThread);
            QCOMPARE(owned.manager->getBusBase(objects[0]), 0);
            QCOMPARE(owned.manager->getBusBase(objects[1]), 1);
        }
        for (const auto& count : destroyed) QCOMPARE(count.load(), 1);
    }

    void moveBoundaries()
    {
        std::atomic<int> destroyed{0};
        {
            Connections owned; CANConnectionModel model;
            QSignalSpy resets(&model, &QAbstractItemModel::modelReset);
            QVERIFY(!model.moveConnection(0, 0));
            auto* connection = owned.create(destroyed); model.add(connection); resets.clear();
            QVERIFY(!model.moveConnection(-1, 0)); QVERIFY(!model.moveConnection(0, -1));
            QVERIFY(!model.moveConnection(1, 0)); QVERIFY(!model.moveConnection(0, 1));
            QVERIFY(!model.moveConnection(0, std::numeric_limits<int>::max()));
            QVERIFY(!owned.manager->moveConnection(-1, 0));
            QVERIFY(!owned.manager->moveConnection(0, 1));
            QVERIFY(model.moveConnection(0, 0)); QVERIFY(owned.manager->moveConnection(0, 0));
            QCOMPARE(resets.count(), 0); QCOMPARE(destroyed.load(), 0);
        }
        QCOMPARE(destroyed.load(), 1);
    }

    void replaceDeletesExactlyOnce()
    {
        std::array<std::atomic<int>, 3> destroyed{};
        {
            Connections owned; CANConnectionModel model;
            auto* first = owned.create(destroyed[0]);
            auto* second = owned.create(destroyed[1]);
            auto* replacement = owned.create(destroyed[2]);
            QPointer<TestConnection> firstPointer = first;
            QSignalSpy dying(first, &QObject::destroyed);
            model.add(first); model.add(second); model.replace(0, replacement);
            QVERIFY(firstPointer.isNull()); QCOMPARE(dying.count(), 1);
            QCOMPARE(destroyed[0].load(), 1); QCOMPARE(destroyed[1].load(), 0);
            QCOMPARE(destroyed[2].load(), 0);
            QCOMPARE(model.getAtIdx(0), static_cast<CANConnection*>(replacement));
        }
        for (const auto& count : destroyed) QCOMPARE(count.load(), 1);
    }

    void sendFullQueue()
    {
        std::atomic<int> destroyed{0}; Connections owned;
        auto* connection = owned.create(destroyed);
        for (int i = 0; i < 3; ++i) {
            *connection->getQueue().get() = frame(i); connection->getQueue().queue();
        }
        QVERIFY(connection->sendFrame(frame(99))); QCOMPARE(connection->sends.load(), 1);
        for (int i = 0; i < 3; ++i) {
            QVERIFY(connection->getQueue().peek());
            QCOMPARE(connection->getQueue().peek()->frameId(), quint32(i));
            connection->getQueue().dequeue();
        }
        QVERIFY(!connection->getQueue().peek());
    }

    void sendFailureAndNormal()
    {
        std::atomic<int> destroyed{0}; Connections owned;
        auto* connection = owned.create(destroyed);
        QVERIFY(connection->sendFrame(frame(10)));
        QVERIFY(connection->getQueue().peek());
        QCOMPARE(connection->getQueue().peek()->frameId(), quint32(10));
        connection->getQueue().dequeue(); connection->sendResult = false;
        QVERIFY(!connection->sendFrame(frame(11))); QCOMPARE(connection->sends.load(), 2);
        QVERIFY(connection->getQueue().peek());
        QCOMPARE(connection->getQueue().peek()->frameId(), quint32(11));
    }

    void sendFullQueueWorker()
    {
        std::atomic<int> destroyed{0}; Connections owned;
        auto* connection = owned.create(destroyed, true);
        connection->start(); QVERIFY(connection->thread() != QThread::currentThread());
        QVERIFY(QMetaObject::invokeMethod(connection, [connection] {
            for (int i = 0; i < 3; ++i) {
                *connection->getQueue().get() = frame(i); connection->getQueue().queue();
            }
        }, Qt::BlockingQueuedConnection));
        // Exercise the production sendFrame's BlockingQueuedConnection, not a test substitute.
        QVERIFY(connection->sendFrame(frame(99))); QCOMPARE(connection->sends.load(), 1);
        for (int i = 0; i < 3; ++i) {
            QVERIFY(connection->getQueue().peek());
            QCOMPARE(connection->getQueue().peek()->frameId(), quint32(i));
            connection->getQueue().dequeue();
        }
        QVERIFY(!connection->getQueue().peek());
    }

    void cleanupTestCase()
    {
        auto* manager = CANConManager::getInstance();
        QVERIFY(manager->getConnections().isEmpty());
        delete manager;
    }
private:
    QTemporaryDir settingsDirectory;
};

QTEST_GUILESS_MAIN(D1QtTest)
#include "tst_d1_qt.moc"
