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

    void sequenceErrors_data() {
        QTest::addColumn<QByteArray>("sequences");
        QTest::newRow("first-zero") << QByteArray::fromHex("000102");
        QTest::newRow("first-two") << QByteArray::fromHex("020102");
        QTest::newRow("duplicate") << QByteArray::fromHex("010102");
        QTest::newRow("skip") << QByteArray::fromHex("010302");
    }
    void sequenceErrors() {
        QFETCH(QByteArray, sequences);
        QVector<CommFrame> frames;
        QList<ISOTP_MESSAGE> received;
        ISOTP_HANDLER handler(frames, [](const CommFrame &) {}, [] { return 1; }, {});
        handler.setProcessAll(true);
        connect(&handler, &ISOTP_HANDLER::newISOMessage, this,
                [&](ISOTP_MESSAGE msg) { received.append(msg); });
        const CommFrame first = frame(QByteArray::fromHex("1014010203040506"));
        handler.rapidFrames({first});
        for (char seq : sequences)
            handler.rapidFrames({frame(QByteArray(1, char(0x20 | seq)) + QByteArray(7, 'x'))});
        QVERIFY(received.isEmpty());
        // An error must not poison a subsequent fresh, correctly ordered stream.
        handler.rapidFrames({first, frame(QByteArray::fromHex("210708090a0b0c0d")),
                            frame(QByteArray::fromHex("220e0f1011121314"))});
        QCOMPARE(received.size(), 1);
        QCOMPARE(received.first().payload(), QByteArray::fromHex("0102030405060708090a0b0c0d0e0f1011121314"));
    }
    void sequenceWrap() {
        QVector<CommFrame> frames;
        QList<ISOTP_MESSAGE> received;
        ISOTP_HANDLER handler(frames, [](const CommFrame &) {}, [] { return 1; }, {});
        handler.setProcessAll(true);
        connect(&handler, &ISOTP_HANDLER::newISOMessage, this,
                [&](ISOTP_MESSAGE msg) { received.append(msg); });
        QByteArray expected;
        for (int i = 0; i < 125; ++i) expected.append(char(i));
        handler.rapidFrames({frame(QByteArray::fromHex("107d") + expected.left(6))});
        for (int n = 1; n <= 17; ++n)
            handler.rapidFrames({frame(QByteArray(1, char(0x20 | (n & 15))) + expected.mid(6 + (n-1)*7, 7))});
        QCOMPARE(received.size(), 1);
        QCOMPARE(received.first().payload(), expected);
        QCOMPARE(received.first().lastSequence, 1);
    }
    void streamIdentity_data() {
        QTest::addColumn<int>("kind");
        QTest::newRow("bus") << 0;
        QTest::newRow("standard-extended") << 1;
        QTest::newRow("rx-tx") << 2;
        QTest::newRow("extended-address") << 3;
        QTest::newRow("can-id") << 4;
    }
    void streamIdentity() {
        QFETCH(int, kind);
        QVector<CommFrame> frames;
        QList<ISOTP_MESSAGE> received;
        ISOTP_HANDLER handler(frames, [](const CommFrame &) {}, [] { return 2; }, {});
        handler.setProcessAll(true);
        handler.setExtendedAddressing(kind == 3);
        connect(&handler, &ISOTP_HANDLER::newISOMessage, this,
                [&](ISOTP_MESSAGE msg) { received.append(msg); });
        auto packet = [&](bool second, QByteArray bytes) {
            if (kind == 3) bytes.prepend(second ? char(0xbb) : char(0xaa));
            auto f = frame(bytes);
            f.setFrameId(kind == 4 && second ? 0x124 : 0x123);
            f.setBus(kind == 0 && second ? 1 : 0);
            f.setExtendedFrameFormat(kind == 1 && second);
            f.setReceived(!(kind == 2 && second));
            return f;
        };
        const int prefix = kind == 3 ? 5 : 6, chunk = kind == 3 ? 6 : 7;
        const QByteArray a(12, 'a'), b(12, 'b');
        handler.rapidFrames({packet(false, QByteArray::fromHex("100c") + a.left(prefix)),
                            packet(true, QByteArray::fromHex("100c") + b.left(prefix))});
        // Finish B first, then A; neither FF may overwrite the other stream.
        for (bool second : {true, false}) {
            const QByteArray data = second ? b : a;
            int seq = 1;
            for (int offset = prefix; offset < data.size(); offset += chunk, ++seq)
                handler.rapidFrames({packet(second, QByteArray(1, char(0x20 | seq)) + data.mid(offset, chunk))});
        }
        QCOMPARE(received.size(), 2);
        QCOMPARE(received[0].payload(), b);
        QCOMPARE(received[1].payload(), a);
        QCOMPARE(received[0].getBus(), kind == 0 ? 1 : 0);
    }
    void foreignFrameDoesNotFlushStream() {
        QVector<CommFrame> frames;
        QList<ISOTP_MESSAGE> received;
        ISOTP_HANDLER handler(frames, [](const CommFrame &) {}, [] { return 2; }, {});
        handler.setProcessAll(true);
        connect(&handler, &ISOTP_HANDLER::newISOMessage, this,
                [&](ISOTP_MESSAGE msg) { received.append(msg); });
        handler.rapidFrames({frame(QByteArray::fromHex("1008010203040506"))});
        auto foreign = frame(QByteArray::fromHex("210708")); foreign.setBus(1);
        handler.rapidFrames({foreign}); QVERIFY(received.isEmpty());
        foreign.setPayload(QByteArray::fromHex("01ff"));
        handler.rapidFrames({foreign}); QCOMPARE(received.size(), 1);
        handler.rapidFrames({frame(QByteArray::fromHex("210708"))});
        QCOMPARE(received.size(), 2);
        QCOMPARE(received[1].payload(), QByteArray::fromHex("0102030405060708"));
        // Invalid FF lengths must not manufacture a "complete" message.
        handler.rapidFrames({frame(QByteArray::fromHex("1000010203040506")),
                            frame(QByteArray::fromHex("210708090a0b0c0d"))});
        QCOMPARE(received.size(), 2);
    }
    void floatingPoint_data() {
        QTest::addColumn<bool>("single"); QTest::addColumn<bool>("intel");
        QTest::addColumn<int>("start"); QTest::addColumn<QByteArray>("payload");
        QTest::addColumn<bool>("valid"); QTest::addColumn<double>("expected");
        QTest::newRow("float-le") << true << true << 0 << QByteArray::fromHex("0000c03f") << true << 1.5;
        QTest::newRow("float-be") << true << false << 7 << QByteArray::fromHex("3fc00000") << true << 1.5;
        QTest::newRow("float-negative") << true << true << 0 << QByteArray::fromHex("000020c0") << true << -2.5;
        QTest::newRow("float-offset-le") << true << true << 8 << QByteArray::fromHex("ff0000c03f") << true << 1.5;
        QTest::newRow("float-offset-be") << true << false << 15 << QByteArray::fromHex("ff3fc00000") << true << 1.5;
        QTest::newRow("double-le") << false << true << 0 << QByteArray::fromHex("000000000000f83f") << true << 1.5;
        QTest::newRow("double-be") << false << false << 7 << QByteArray::fromHex("3ff8000000000000") << true << 1.5;
        QTest::newRow("double-offset-be") << false << false << 15 << QByteArray::fromHex("ff3ff8000000000000") << true << 1.5;
        QTest::newRow("short-float") << true << false << 7 << QByteArray::fromHex("3fc000") << false << 0.0;
        QTest::newRow("short-double-offset") << false << false << 15 << QByteArray(8, 0) << false << 0.0;
        QTest::newRow("negative-start") << true << true << -1 << QByteArray(8, 0) << false << 0.0;
        QTest::newRow("overflow-start") << true << true << INT_MAX << QByteArray(8, 0) << false << 0.0;
    }
    void floatingPoint() {
        QFETCH(bool, single); QFETCH(bool, intel); QFETCH(int, start);
        QFETCH(QByteArray, payload); QFETCH(bool, valid); QFETCH(double, expected);
        DBC_SIGNAL signal;
        signal.valType = single ? SP_FLOAT : DP_FLOAT;
        signal.startBit = start; signal.signalSize = single ? 32 : 64;
        signal.intelByteOrder = intel; signal.factor = 2.0; signal.bias = 0.5;
        double value = 123.0; QString text("unchanged");
        QCOMPARE(signal.processAsDouble(frame(payload), value), valid);
        QCOMPARE(signal.processAsText(frame(payload), text, false, false), valid);
        if (valid) {
            QCOMPARE(value, expected * 2.0 + 0.5);
            QCOMPARE(text.toDouble(), value);
        } else {
            QCOMPARE(value, 123.0); QCOMPARE(text, QString("unchanged"));
        }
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
