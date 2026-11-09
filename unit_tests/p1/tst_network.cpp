#include <QtTest>
#include <QtEndian>
#include <QTemporaryDir>
#include "connections/canserver.h"
#include "connections/mqtt_bus.h"

// No start(): no broker, device heartbeat or external CAN traffic. Receive
// methods are exercised on the owning test thread using the actual backend.
class LocalCANserver : public CANserver {
public:
    LocalCANserver() : CANserver("127.0.0.1") {
        if (!finishWorkerForDestruction()) qFatal("Cannot retire idle test worker");
    }
    QUdpSocket* socket() { return _udpClient; }
};
class LocalMqtt : public MQTT_BUS {
public:
    LocalMqtt() : MQTT_BUS("can") {
        if (!finishWorkerForDestruction()) qFatal("Cannot retire idle test worker");
        useSystemTime = false;
    }
    void receive(const QByteArray& payload, QString topic = "can/291") {
        QMQTT::Message msg(0, topic, payload);
        if (!QMetaObject::invokeMethod(this, "clientMessageReceived", Qt::DirectConnection,
                                       Q_ARG(QMQTT::Message, msg)))
            qFatal("MQTT receive slot not found");
    }
};

class P1Network : public QObject {
    Q_OBJECT
private slots:
    void udpBatch() {
        LocalCANserver receiver;
        QUdpSocket* socket = receiver.socket();
        // Queue the complete batch before explicitly calling the receive slot.
        QObject::disconnect(socket, nullptr, &receiver, nullptr);
        QVERIFY(socket->bind(QHostAddress(QHostAddress::LocalHost), quint16(0)));
        QUdpSocket sender;
        auto packet = [](quint32 id, char value) {
            QByteArray bytes(16, 0);
            qToLittleEndian<quint32>(id << 21, bytes.data());
            qToLittleEndian<quint32>(1, bytes.data() + 4);
            bytes[8] = value;
            return bytes;
        };
        QCOMPARE(sender.writeDatagram(packet(0x123, 'a'), QHostAddress::LocalHost, socket->localPort()), qint64(16));
        QCOMPARE(sender.writeDatagram(packet(0x456, 'b'), QHostAddress::LocalHost, socket->localPort()), qint64(16));
        QVERIFY(socket->hasPendingDatagrams() || socket->waitForReadyRead(1000));
        QVERIFY(QMetaObject::invokeMethod(&receiver, "readNetworkData", Qt::DirectConnection));
        auto& q = receiver.getQueue();
        QVERIFY(q.peek()); QCOMPARE(q.peek()->frameId(), quint32(0x123));
        QCOMPARE(q.peek()->payload(), QByteArray("a")); q.dequeue();
        QVERIFY(q.peek()); QCOMPARE(q.peek()->frameId(), quint32(0x456));
        QCOMPARE(q.peek()->payload(), QByteArray("b")); q.dequeue();
        QVERIFY(!q.peek());
    }
    void mqttShortMessages() {
        LocalMqtt receiver;
        for (int n = 0; n < 9; ++n) {
            receiver.receive(QByteArray(n, 0));
            QVERIFY2(!receiver.getQueue().peek(), qPrintable(QString::number(n)));
        }
        // A malformed topic must not index past the available segments.
        receiver.receive(QByteArray(9, 0), "can");
        QVERIFY(!receiver.getQueue().peek());
    }
    void mqttValidBoundaries() {
        LocalMqtt receiver;
        for (int size : {0, 8, 64}) {
            QByteArray data(9 + size, 0);
            qToLittleEndian<quint64>(1234567, data.data());
            if (size == 64) data[8] = 4;
            for (int i = 0; i < size; ++i) data[9 + i] = char(i);
            receiver.receive(data);
            auto& q = receiver.getQueue();
            QVERIFY(q.peek()); QCOMPARE(q.peek()->frameId(), quint32(291));
            QCOMPARE(q.peek()->payload(), data.mid(9));
            QCOMPARE(q.peek()->timeStamp().microSeconds(), qint64(1234567));
            q.dequeue(); QVERIFY(!q.peek());
        }
        receiver.receive(QByteArray(18, 0)); // classic data exceeds 8 bytes
        QVERIFY(!receiver.getQueue().peek());
        QByteArray oversized(74, 0); oversized[8] = 4;
        receiver.receive(oversized);
        QVERIFY(!receiver.getQueue().peek());
    }
};
QTEST_MAIN(P1Network)
#include "tst_network.moc"
