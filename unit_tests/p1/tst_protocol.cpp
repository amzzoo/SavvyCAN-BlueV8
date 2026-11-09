#include <QtTest>
#include <climits>
#include "bus_protocols/isotp_handler.h"
#include "dbc/dbc_classes.h"

class TestP1Protocol : public QObject
{
    Q_OBJECT

    static CommFrame frame(const QByteArray &payload)
    {
        CommFrame result;
        result.setFrameId(0x123);
        result.setBus(0);
        result.setPayload(payload);
        return result;
    }

private slots:
    void shortHeaders_data()
    {
        QTest::addColumn<bool>("extended");
        QTest::addColumn<QByteArray>("payload");
        const QList<QByteArray> normal = {"", "10", "30", "3000", "100d0102030405"};
        const QList<QByteArray> ext = {"", "aa", "aa10", "aa30", "aa3000", "aa100d01020304"};
        int row = 0;
        for (const auto &hex : normal)
            QTest::newRow(qPrintable(QString("normal-%1").arg(row++))) << false << QByteArray::fromHex(hex);
        for (const auto &hex : ext)
            QTest::newRow(qPrintable(QString("extended-%1").arg(row++))) << true << QByteArray::fromHex(hex);
    }

    void shortHeaders()
    {
        QFETCH(bool, extended);
        QFETCH(QByteArray, payload);
        QVector<CommFrame> frames;
        QList<ISOTP_MESSAGE> received;
        ISOTP_HANDLER handler(frames, [](const CommFrame &) {}, [] { return 1; }, {});
        handler.setProcessAll(true);
        handler.setExtendedAddressing(extended);
        connect(&handler, &ISOTP_HANDLER::newISOMessage, this,
                [&](const ISOTP_MESSAGE &msg) { received.append(msg); });
        handler.rapidFrames({frame(payload)});
        QVERIFY(received.isEmpty());
    }

    void singleFrameBounds_data()
    {
        QTest::addColumn<bool>("extended");
        QTest::newRow("normal") << false;
        QTest::newRow("extended") << true;
    }

    void singleFrameBounds()
    {
        QFETCH(bool, extended);
        const QByteArray address = extended ? QByteArray::fromHex("aa") : QByteArray();
        QVector<CommFrame> frames;
        QList<ISOTP_MESSAGE> received;
        ISOTP_HANDLER handler(frames, [](const CommFrame &) {}, [] { return 1; }, {});
        handler.setProcessAll(true);
        handler.setExtendedAddressing(extended);
        connect(&handler, &ISOTP_HANDLER::newISOMessage, this,
                [&](const ISOTP_MESSAGE &msg) { received.append(msg); });
        handler.rapidFrames({frame(address + QByteArray::fromHex("03dead"))});
        QVERIFY(received.isEmpty());
        handler.rapidFrames({frame(address + QByteArray::fromHex("02dead"))});
        QCOMPARE(received.size(), 1);
        QCOMPARE(received.first().payload(), QByteArray::fromHex("dead"));
    }

    void consecutiveFrameBounds_data()
    {
        QTest::addColumn<bool>("extended");
        QTest::addColumn<QByteArray>("first");
        QTest::addColumn<QByteArray>("last");
        QTest::addColumn<QByteArray>("expected");
        QTest::newRow("normal-full-cf") << false << QByteArray::fromHex("100d010203040506")
            << QByteArray::fromHex("210708090a0b0c0d") << QByteArray::fromHex("0102030405060708090a0b0c0d");
        QTest::newRow("normal-unpadded-final") << false << QByteArray::fromHex("1008010203040506")
            << QByteArray::fromHex("210708") << QByteArray::fromHex("0102030405060708");
        QTest::newRow("extended-unpadded-final") << true << QByteArray::fromHex("aa10080102030405")
            << QByteArray::fromHex("aa21060708") << QByteArray::fromHex("0102030405060708");
    }

    void consecutiveFrameBounds()
    {
        QFETCH(bool, extended);
        QFETCH(QByteArray, first);
        QFETCH(QByteArray, last);
        QFETCH(QByteArray, expected);
        QVector<CommFrame> frames;
        QList<ISOTP_MESSAGE> received;
        ISOTP_HANDLER handler(frames, [](const CommFrame &) {}, [] { return 1; }, {});
        handler.setProcessAll(true);
        handler.setExtendedAddressing(extended);
        connect(&handler, &ISOTP_HANDLER::newISOMessage, this,
                [&](const ISOTP_MESSAGE &msg) { received.append(msg); });
        handler.rapidFrames({frame(first)});
        handler.rapidFrames({frame(QByteArray::fromHex(extended ? "aa21ff" : "21ff"))});
        QVERIFY(received.isEmpty());
        handler.rapidFrames({frame(last)});
        QCOMPARE(received.size(), 1);
        QCOMPARE(received.first().payload(), expected);
    }

    void flowControlBounds_data()
    {
        QTest::addColumn<bool>("extended");
        QTest::newRow("normal") << false;
        QTest::newRow("extended") << true;
    }

    void flowControlBounds()
    {
        QFETCH(bool, extended);
        const QByteArray address = extended ? QByteArray::fromHex("aa") : QByteArray();
        QVector<CommFrame> frames;
        QList<CommFrame> sent;
        ISOTP_HANDLER handler(frames, [&](const CommFrame &f) { sent.append(f); }, [] { return 1; }, {});
        handler.setProcessAll(true);
        handler.setExtendedAddressing(extended);
        handler.sendISOTPFrame(0, 0x123, QByteArray::fromHex("00010203040506070809"));
        QCOMPARE(sent.size(), 1);
        handler.rapidFrames({frame(address + QByteArray::fromHex("3000"))});
        handler.frameTimerTick();
        QCOMPARE(sent.size(), 1);
        handler.rapidFrames({frame(address + QByteArray::fromHex("300000"))});
        handler.frameTimerTick();
        QCOMPARE(sent.size(), 2);
    }

    void dbcStringBounds_data()
    {
        QTest::addColumn<int>("startBit");
        QTest::addColumn<int>("signalSize");
        QTest::addColumn<QByteArray>("payload");
        QTest::addColumn<bool>("valid");
        QTest::addColumn<QString>("expected");
        QTest::newRow("short") << 0 << 64 << QByteArray("abcd") << false << QString();
        QTest::newRow("exact") << 0 << 64 << QByteArray("abcdefgh") << true << QString("abcdefgh");
        QTest::newRow("offset-exact") << 16 << 16 << QByteArray("abcd") << true << QString("cd");
        QTest::newRow("offset-short") << 24 << 16 << QByteArray("abcd") << false << QString();
        QTest::newRow("negative-start") << -1 << 8 << QByteArray("abcd") << false << QString();
        QTest::newRow("negative-size") << 0 << -8 << QByteArray("abcd") << false << QString();
        QTest::newRow("large-start") << INT_MAX << 8 << QByteArray("abcd") << false << QString();
        QTest::newRow("large-size") << 0 << INT_MAX << QByteArray("abcd") << false << QString();
    }

    void dbcStringBounds()
    {
        QFETCH(int, startBit);
        QFETCH(int, signalSize);
        QFETCH(QByteArray, payload);
        QFETCH(bool, valid);
        QFETCH(QString, expected);
        DBC_SIGNAL signal;
        signal.valType = STRING;
        signal.startBit = startBit;
        signal.signalSize = signalSize;
        QString value("unchanged");
        QCOMPARE(signal.processAsText(frame(payload), value), valid);
        QCOMPARE(value, valid ? expected : QString("unchanged"));
    }
};

QTEST_MAIN(TestP1Protocol)
#include "tst_protocol.moc"
