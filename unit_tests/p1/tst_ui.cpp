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
#include "framesenderwindow.h"
#include "canframemodel.h"
#include <QApplication>
#include <QBitArray>
#include <QPainter>
#include <QPalette>
#include <QRegularExpression>
#include "../qtest_serialized_messages.h"
#include "bluev8settingsdialog.h"
#include "buildinfo.h"
#include "config.h"
#include "r2dialogs.h"
#include "afm/afmrunsettings.h"
#include "afm/afmsimworker.h"
#include "bus_protocols/diagnosticsettings.h"
#include "connections/capturesettings.h"
#include "connections/pcansendsink.h"
#include "displaysettings.h"
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QTabWidget>
#include <QToolButton>
#include <QMenu>
#include <QAction>
#include <limits>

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
    // Issue #4 7552123787 item 6: error, remote-request and invalid frames grey; CAN frames with a
    // diagnostic ID (11-bit 0x7DF, 0x7E0-0x7EF; 29-bit 0x18DAxxxx, 0x18DBxxxx) by who sent them (issue
    // #22 7786569171): this program blue, an ECU's answer orange, another device's request red; the
    // rest in the default text colour.
    void frameColoursByKind() {
        CommFrameModel model; model.setInterpretMode(false);
        const auto colour = [&](const CommFrame &f) {
            model.clearFrames();
            model.addFrame(f, false);
            return model.data(model.index(0, int(Column::FrameId)), Qt::ForegroundRole).value<QColor>();
        };
        const QColor normal = QApplication::palette().color(QPalette::WindowText);
        const QColor red = CommFrameModel::requestColor(), grey = CommFrameModel::unusualColor(),
                     orange = CommFrameModel::answerColor(), blue = CommFrameModel::sentColor();
        const QList<QColor> all{normal, red, grey, orange, blue};
        for (int i = 0; i < all.size(); ++i) QCOMPARE(all.indexOf(all.at(i)), i);
        QCOMPARE(colour(frame(0x123)), normal);
        for (quint32 id : {0x7DFu, 0x7E0u, 0x7E7u}) QCOMPARE(colour(frame(id)), red);
        for (quint32 id : {0x7E8u, 0x7EFu}) QCOMPARE(colour(frame(id)), orange);
        for (quint32 id : {0x7DFu, 0x7E0u, 0x7E8u}) {
            auto sent = frame(id); sent.setReceived(false);
            QCOMPARE(colour(sent), blue);
        }
        for (quint32 id : {0x7DEu, 0x7F0u, 0x101u}) QCOMPARE(colour(frame(id)), normal);
        auto extended = frame(0x18DAF110); extended.setExtendedFrameFormat(true);
        QCOMPARE(colour(extended), orange);
        extended.setFrameId(0x18DA10F1); QCOMPARE(colour(extended), red);
        extended.setFrameId(0x18DB33F1); QCOMPARE(colour(extended), red);
        extended.setFrameId(0x18DC33F1); QCOMPARE(colour(extended), normal);
        extended.setFrameId(0x7E8); QCOMPARE(colour(extended), normal); // 29-bit 0x000007E8: not 11-bit addressing
        auto fd = frame(0x7E8); fd.setFrameType(CommFrame::CANFDDataFrame);
        QCOMPARE(colour(fd), orange);
        auto remote = frame(0x7E0); remote.setFrameType(CommFrame::RemoteRequestFrame);
        QCOMPARE(colour(remote), grey); // not a diagnostic message, whatever its ID
        auto error = frame(0); error.setFrameType(CommFrame::ErrorFrame); error.setError(CommFrame::UnknownError);
        QCOMPARE(colour(error), grey);
        auto invalid = frame(0x123); invalid.setFrameType(CommFrame::InvalidFrame);
        QCOMPARE(CommFrameModel::frameKind(invalid), CommFrameModel::FrameKind::Unusual);
        QCOMPARE(colour(invalid), grey);
    }
    static QStringList shownIds(const QAbstractItemModel &m) {
        QStringList ids;
        for (int row = 0; row < m.rowCount(); ++row) ids << m.index(row, int(Column::FrameId)).data().toString().right(3);
        return ids;
    }
    // Issue #22 7786569171, 7786588058: while the model holds frames received live (addFrames), the main
    // window's table (CommFrameLiveView) has one row for each ID, changed in place; a new ID comes in at
    // the top of its block (the diagnostic IDs are the upper one) and keeps its place. The model and its
    // lists keep every frame. A loaded list (insertFrames) and overwrite mode show the model's rows.
    void liveViewOneRowPerId() {
        CommFrameModel model; model.setInterpretMode(false);
        Utility::decimalMode = false; // a test before this one may have left it on
        CommFrameLiveView view; view.setSourceModel(&model);
        qint64 now = 1000000; view.nowMs = [&now] { return now; };
        QSignalSpy reset(&view, &QAbstractItemModel::modelReset), inserted(&view, &QAbstractItemModel::rowsInserted),
            removed(&view, &QAbstractItemModel::rowsRemoved);
        const auto add = [&](QList<quint32> ids) {
            QVector<CommFrame> batch;
            for (quint32 id : ids) batch.append(frame(id));
            model.addFrames(nullptr, batch);
            model.sendBulkRefresh();
        };
        add({0x300, 0x7E8, 0x100, 0x300, 0x7E0}); // those that came together: the lowest ID first
        QVERIFY(view.isLive());
        QCOMPARE(reset.size(), 1);
        QCOMPARE(model.rowCount(), 5);
        QCOMPARE(shownIds(view), QStringList({"7E0", "7E8", "100", "300"}));
        QCOMPARE(view.headerData(0, Qt::Vertical).toString(), QStringLiteral("1"));
        QCOMPARE(view.headerData(int(Column::FrameId), Qt::Horizontal).toString(), QStringLiteral("ID"));
        QVERIFY(view.headerData(int(Column::TimeStamp), Qt::Horizontal).toString() !=
                model.headerData(int(Column::TimeStamp), Qt::Horizontal, Qt::DisplayRole).toString());
        QVERIFY(!view.index(4, 0).isValid());
        QVERIFY(view.flags(view.index(0, 0)).testFlags(Qt::ItemIsSelectable | Qt::ItemIsEnabled));

        // Known IDs, also in another order: no row moves, comes or goes, and a selection stays.
        const QPersistentModelIndex kept(view.index(3, 0));
        QSignalSpy changed(&view, &QAbstractItemModel::dataChanged);
        for (int i = 0; i < 20; ++i) add({0x300, 0x100, 0x7E8, 0x7E0});
        QCOMPARE(inserted.size(), 0); QCOMPARE(removed.size(), 0); QCOMPARE(reset.size(), 1);
        QCOMPARE(changed.size(), 20);
        QCOMPARE(shownIds(view), QStringList({"7E0", "7E8", "100", "300"}));
        add({0x7DF, 0x200, 0x100}); // new IDs: at the top of their blocks
        QCOMPARE(shownIds(view), QStringList({"7DF", "7E0", "7E8", "200", "100", "300"}));
        QCOMPARE(inserted.size(), 2); QCOMPARE(reset.size(), 1);
        QCOMPARE(kept.row(), 5);
        // Another bus, format or direction is another row; another payload length is not.
        auto longer = frame(0x200); longer.setPayload(QByteArray::fromHex("010203"));
        auto extended = frame(0x200); extended.setExtendedFrameFormat(true);
        auto bus1 = frame(0x200); bus1.setBus(1);
        model.addFrames(nullptr, {longer, extended, bus1});
        model.sendBulkRefresh();
        QCOMPARE(view.rowCount(), 8);

        // A row of the model has the row of its ID; a live row has its frame, not a row of the model.
        QCOMPARE(view.mapFromSource(model.index(0, 2)).row(), 7);
        QCOMPARE(view.mapFromSource(model.index(0, 2)).column(), 2);
        QVERIFY(!view.mapToSource(view.index(0, 0)).isValid());
        QCOMPARE(view.frameAt(view.index(7, 0))->frameId(), quint32(0x300));
        QVERIFY(!view.frameAt(QModelIndex()));

        // A filter takes the ID's row out and brings it back in its place; new frames meanwhile count.
        model.setFilterState(0x100, false);
        QCOMPARE(shownIds(view).filter("100").size(), 0);
        QCOMPARE(view.rowCount(), 7);
        add({0x100});
        QCOMPARE(view.rowCount(), 7);
        model.setFilterState(0x100, true);
        QCOMPARE(view.rowCount(), 8);
        QCOMPARE(shownIds(view).indexOf("100"), 6);
        QCOMPARE(reset.size(), 1);

        const int all = model.getListReference()->size();
        model.setOverwriteMode(true); // the model's own one row per ID
        QVERIFY(!view.isLive());
        QCOMPARE(view.rowCount(), model.rowCount());
        model.setOverwriteMode(false);
        model.sendRefresh();
        QVERIFY(view.isLive());
        QCOMPARE(view.rowCount(), 8);
        QCOMPARE(model.getListReference()->size(), all);

        model.clearFrames(); // Clear: the IDs appear anew
        QCOMPARE(view.rowCount(), 0);
        QVERIFY(!view.isLive());
        add({0x300});
        QCOMPARE(shownIds(view), QStringList({"300"}));
        model.clearFrames(); // a loaded file: every row
        QVector<CommFrame> file;
        for (int i = 0; i < 120; ++i) file.append(frame(0x100 + i % 3));
        model.insertFrames(file);
        model.sendBulkRefresh();
        QCOMPARE(view.rowCount(), 120);
        QCOMPARE(view.mapToSource(view.index(70, 1)), model.index(70, 1));
        QCOMPARE(view.frameAt(view.index(70, 0))->frameId(), quint32(0x100 + 70 % 3));
        QCOMPARE(view.headerData(int(Column::TimeStamp), Qt::Horizontal).toString(),
                 model.headerData(int(Column::TimeStamp), Qt::Horizontal, Qt::DisplayRole).toString());
        view.addSent(frame(0x7E0)); // not into a loaded file
        QCOMPARE(view.rowCount(), 120);
    }

    // Issue #22 7786588058: a row says when its ID first and last appeared (the PC's clock); it is yellow
    // when it just appeared, faded when the ID has stopped, and one that comes back appears anew in its
    // place. A byte that changed after it had stayed the same is marked.
    void liveViewTimesAndColours() {
        CommFrameModel model; model.setInterpretMode(false);
        Utility::decimalMode = false; // a test before this one may have left it on
        CommFrameLiveView view; view.setSourceModel(&model);
        qint64 now = QDateTime(QDate(2026, 12, 17), QTime(13, 5, 12)).toMSecsSinceEpoch();
        view.nowMs = [&now] { return now; };
        const auto add = [&](quint32 id, const char *hex = "0102") {
            auto f = frame(id); f.setPayload(QByteArray::fromHex(hex));
            model.addFrames(nullptr, {f});
            model.sendBulkRefresh();
        };
        const auto cell = [&](int row, Column column, int role = Qt::DisplayRole) { return view.index(row, int(column)).data(role); };
        const auto time = [&](int row) { return cell(row, Column::TimeStamp).toString(); };
        const auto yellow = [&](int row) {
            return cell(row, Column::FrameId, Qt::BackgroundRole).value<QColor>() == CommFrameLiveView::appearedColor();
        };
        const auto text = [&](int row) { return cell(row, Column::FrameId, Qt::ForegroundRole).value<QColor>(); };
        const QColor normal = QApplication::palette().color(QPalette::WindowText);
        add(0x100); add(0x7E8);
        QCOMPARE(shownIds(view), QStringList({"7E8", "100"}));
        QCOMPARE(time(1), QStringLiteral("13:05:12 – 13:05:12"));
        QVERIFY(yellow(0) && yellow(1));
        QCOMPARE(text(0), CommFrameModel::answerColor());
        QCOMPARE(text(1), QColor(Qt::black)); // readable on yellow in a dark theme too
        for (int s = 0; s < 36; ++s) { now += 1000; add(0x100); } // 7E8 was there once
        QCOMPARE(time(1), QStringLiteral("13:05:12 – 13:05:48"));
        QCOMPARE(time(0), QStringLiteral("13:05:12 – 13:05:12"));
        QVERIFY(!yellow(0) && !yellow(1));
        QCOMPARE(text(1), normal);
        QVERIFY(text(0) != CommFrameModel::answerColor()); // stopped: faded

        now += 5000; // up to this it has not stopped
        QCOMPARE(text(1), normal);
        now += 1;
        view.refreshLive(); // without new frames
        QVERIFY(text(1) != normal);
        now += 10000;
        add(0x100); // back: anew, where it was
        QCOMPARE(shownIds(view), QStringList({"7E8", "100"}));
        QCOMPARE(time(1), QStringLiteral("13:06:03 – 13:06:03"));
        QVERIFY(yellow(1));
        // One sent every 10 s has not stopped between two frames.
        for (int i = 0; i < 3; ++i) { now += 10000; add(0x100); }
        QCOMPARE(time(1), QStringLiteral("13:06:03 – 13:06:33"));
        now += 9000;
        QCOMPARE(text(1), normal);

        const auto marked = [&](int row) { return cell(row, Column::Data, CommFrameLiveView::ChangedBytesRole).toBitArray(); };
        const auto hold = [&](const char *hex, int ms) { for (; ms > 0; ms -= 500) { now += 500; add(0x200, hex); } };
        add(0x200, "01020304");
        const int row = int(shownIds(view).indexOf("200"));
        QCOMPARE(marked(row).count(true), 0); // the first frame changed nothing
        hold("01020304", 3000);
        QCOMPARE(marked(row).count(true), 0);
        now += 100; add(0x200, "01FF0304");
        QCOMPARE(marked(row).count(true), 1); QVERIFY(marked(row).testBit(1));
        now += 500; add(0x200, "01FF0305");
        QCOMPARE(marked(row).count(true), 2); QVERIFY(marked(row).testBit(3));
        hold("01FF0305", 1500);
        QCOMPARE(marked(row).count(true), 1); // the first one is two seconds old
        hold("01FF0305", 500);
        QCOMPARE(marked(row).count(true), 0);
        QVERIFY(!cell(row, Column::FrameId, CommFrameLiveView::ChangedBytesRole).isValid());
        // One that changes all the time (a counter; issue #22 7786779476) is not marked, only when it
        // changes after it had stopped.
        for (int i = 0; i < 100; ++i) {
            now += 100;
            add(0x200, i % 2 ? "0AFF0305" : "0BFF0305");
            QCOMPARE(marked(row).count(true), i < 20 ? 1 : 0); // it had been still for seconds at the first
        }
        hold("0AFF0305", 3000);
        // The mark is on its byte: with the last of four changed, left of it nothing is painted.
        now += 100; add(0x200, "0AFF0306");
        QCOMPARE(marked(row).count(true), 1); QVERIFY(marked(row).testBit(3));
        const auto paint = [&](bool mark) {
            QImage image(300, 24, QImage::Format_RGB32); image.fill(Qt::white);
            QPainter painter(&image);
            QStyleOptionViewItem option; option.rect = image.rect(); option.font = QApplication::font();
            option.fontMetrics = QFontMetrics(option.font); option.state = QStyle::State_Enabled;
            if (mark) ChangedBytesDelegate().paint(&painter, option, view.index(row, int(Column::Data)));
            else QStyledItemDelegate().paint(&painter, option, view.index(row, int(Column::Data)));
            return image;
        };
        const QImage with = paint(true), without = paint(false);
        int first = -1, last = -1;
        for (int x = 0; x < with.width(); ++x)
            for (int y = 0; y < with.height(); ++y)
                if (with.pixel(x, y) != without.pixel(x, y)) { if (first < 0) first = x; last = x; }
        const QFontMetrics metrics(QApplication::font());
        QVERIFY2(first >= metrics.horizontalAdvance("0A FF 03"), qPrintable(QString::number(first)));
        QVERIFY2(last <= metrics.horizontalAdvance("0A FF 03 06") + 8, qPrintable(QString::number(last)));

        model.setChangingOnly(true); // a repeated payload is as if it had not come
        const QString before = time(row);
        now += 2000; add(0x200, "0AFF0306");
        QCOMPARE(time(row), before);
        add(0x200, "0AFF0307");
        QVERIFY(time(row) != before);
    }

    // Issue #22 7786569171: the frames this program sent are rows of the live table too, in blue; they are
    // in no list. The model counts new frames for the GUI tick (takeNewFrameCount) apart from the table's
    // refresh (sendBulkRefresh), which has its own interval (issue #15 item 7).
    void liveViewShowsSentFrames() {
        CommFrameModel model; model.setInterpretMode(false);
        Utility::decimalMode = false; // a test before this one may have left it on
        CommFrameLiveView view; view.setSourceModel(&model);
        auto request = frame(0x7E0); request.setReceived(false);
        auto own = frame(0x123); own.setReceived(false);
        view.addSent(request); // before any frame was received
        QVERIFY(view.isLive());
        QCOMPARE(shownIds(view), QStringList({"7E0"}));
        model.addFrames(nullptr, {frame(0x7E0), frame(0x7E8), frame(0x123)});
        QCOMPARE(model.takeNewFrameCount(), 3); // the GUI tick, before the table is refreshed
        QCOMPARE(model.takeNewFrameCount(), 0);
        QCOMPARE(view.rowCount(), 1);
        QCOMPARE(model.sendBulkRefresh(), 3); // the table keeps its own count
        QCOMPARE(model.sendBulkRefresh(), 0);
        view.addSent(own);
        view.refreshLive();
        QCOMPARE(shownIds(view), QStringList({"7E0", "7E8", "7E0", "123", "123"}));
        const auto colour = [&](int row) { return view.index(row, int(Column::FrameId)).data(Qt::ForegroundRole).value<QColor>(); };
        QCOMPARE(colour(0), CommFrameModel::requestColor()); // another device's 7E0
        QCOMPARE(colour(1), CommFrameModel::answerColor());
        QCOMPARE(colour(2), CommFrameModel::sentColor());
        QCOMPARE(colour(3), CommFrameModel::sentColor());
        QCOMPARE(view.index(2, int(Column::Direction)).data().toString(), QStringLiteral("Tx"));
        QCOMPARE(view.index(0, int(Column::Direction)).data().toString(), QStringLiteral("Rx"));
        QCOMPARE(model.getListReference()->size(), 3);
        QCOMPARE(model.getFilteredListReference()->size(), 3);
        QCOMPARE(model.takeNewFrameCount(), 0);
        model.clearFrames();
        QCOMPARE(view.rowCount(), 0);
    }

    // Issue #23 7802501983: the rows of the frames this program sent can be hidden. Sending starts when this
    // program sends an ID it was not sending (new, or after it had stopped); a received ID that appears
    // after the latest start, or comes back after stopping, is new since sending: pale yellow once its
    // yellow is gone, and "only new" shows those of the received rows only. A frame sent all the time does
    // not move the start; clearing the list forgets it.
    void liveViewHidesSentAndShowsOnlyNew() {
        CommFrameModel model; model.setInterpretMode(false);
        Utility::decimalMode = false; // a test before this one may have left it on
        CommFrameLiveView view; view.setSourceModel(&model);
        qint64 now = 1000000; view.nowMs = [&now] { return now; };
        const auto receive = [&](QList<quint32> ids) {
            QVector<CommFrame> batch;
            for (quint32 id : ids) batch.append(frame(id));
            model.addFrames(nullptr, batch);
            model.sendBulkRefresh();
        };
        const auto send = [&](quint32 id) { auto f = frame(id); f.setReceived(false); view.addSent(f); view.refreshLive(); };
        const auto background = [&](int row) { return view.index(row, int(Column::FrameId)).data(Qt::BackgroundRole); };
        receive({0x100, 0x200});
        QCOMPARE(view.sendingStartedMs(), qint64(0));
        view.setOnlyNewSinceSending(true); // nothing sent yet: no received row is new
        QCOMPARE(view.rowCount(), 0);
        view.setOnlyNewSinceSending(false);
        QCOMPARE(shownIds(view), QStringList({"100", "200"}));

        now += 1000;
        send(0x123);
        QCOMPARE(view.sendingStartedMs(), now);
        const qint64 started = now;
        now += 100;
        receive({0x300, 0x100});
        QCOMPARE(shownIds(view), QStringList({"300", "123", "100", "200"}));
        for (qint64 step : {3000, 2500}) { // the yellow is gone (5.5 s); the new one stays marked
            now += step;
            receive({0x100, 0x200, 0x300});
            send(0x123); // sent all the time: the start stays
        }
        QCOMPARE(view.sendingStartedMs(), started);
        QCOMPARE(background(0).value<QColor>(), CommFrameLiveView::newSinceSendingColor());
        QVERIFY(background(2).value<QColor>() != CommFrameLiveView::newSinceSendingColor());

        view.setShowSent(false);
        QCOMPARE(shownIds(view), QStringList({"300", "100", "200"}));
        view.setOnlyNewSinceSending(true);
        QCOMPARE(shownIds(view), QStringList({"300"}));
        view.setShowSent(true);
        QCOMPARE(shownIds(view), QStringList({"300", "123"}));

        // Another ID sent: sending starts again, and what came before it is no longer new.
        now += 100;
        send(0x456);
        QCOMPARE(view.sendingStartedMs(), now);
        QCOMPARE(shownIds(view), QStringList({"456", "123"}));
        now += 100;
        receive({0x500, 0x300});
        QCOMPARE(shownIds(view), QStringList({"500", "456", "123"}));
        // An ID sent again after it had stopped starts sending too; a received one coming back is new.
        now += CommFrameLiveView::MaxSilentMs + 1000;
        send(0x123);
        QCOMPARE(view.sendingStartedMs(), now);
        QCOMPARE(shownIds(view), QStringList({"456", "123"}));
        now += 100;
        receive({0x300});
        QCOMPARE(shownIds(view), QStringList({"456", "300", "123"})); // its row keeps its place

        model.clearFrames();
        QCOMPARE(view.sendingStartedMs(), qint64(0));
        receive({0x100});
        QCOMPARE(view.rowCount(), 0); // still only new: nothing was sent since the list was cleared
        view.setOnlyNewSinceSending(false);
        QCOMPARE(shownIds(view), QStringList({"100"}));
    }

    // Issue #15 (7559491139): a Maximum Frames this PC cannot reserve room for does not stop the frame
    // list (BlueV8 starting): room for the default instead, else none, and the list keeps at most that
    // many and works as before; a warning says so. Clear and a refresh reserve that room again, never
    // Maximum Frames. reserveForTest stands for the PC's memory, so nothing large is reserved here.
    void frameListStartsWhenMaximumCannotBeReserved() {
        // The reservation itself, for real: a count whose size overflows leaves an empty list without
        // room (Qt 6.8 does not throw), still usable.
        QVector<CommFrame> list;
        QVERIFY(!CommFrameModel::reserveFrames(list, std::numeric_limits<qsizetype>::max() / 4));
        QCOMPARE(list.capacity(), qsizetype(0));
        list.append(frame(0x100));
        QCOMPARE(list.size(), qsizetype(1));
        list.clear();
        QVERIFY(CommFrameModel::reserveFrames(list, 1000));
        QVERIFY(list.capacity() >= 1000);
        QVERIFY(CommFrameModel::reserveFrames(list, 0));

        const qsizetype defaultMax = DisplaySettings::defaultMaximumFrames();
        const QVariant before = QSettings().value("Main/MaximumFrames");
        QList<qsizetype> asked;
        auto restore = qScopeGuard([&] {
            CommFrameModel::reserveForTest = nullptr;
            QSettings q;
            if (before.isValid()) q.setValue("Main/MaximumFrames", before);
            else q.remove("Main/MaximumFrames");
        });
        const auto warning = [](qsizetype setting, const QString &kept) {
            return QStringLiteral("WARNING: Maximum Frames (Main/MaximumFrames; BlueV8 Settings, Capture page) is %1, but "
                                  "this PC could not reserve room for that many frames. The frame list keeps at most %2.")
                .arg(setting).arg(kept);
        };
        QVector<CommFrame> batch;
        for (int i = 0; i < 250; ++i) batch.append(frame(0x100 + i));
        const auto works = [&](CommFrameModel &model) {
            model.setInterpretMode(false);
            model.addFrames(nullptr, batch.mid(0, 30));
            model.sendBulkRefresh();
            QCOMPARE(model.rowCount(), 30);
            QCOMPARE(model.getListReference()->last().frameId(), batch[29].frameId());
            model.sendRefresh(); // reserves the filtered list again
            QCOMPARE(model.rowCount(), 30);
            model.clearFrames(); // reserves both again
            QCOMPARE(model.rowCount(), 0);
            QCOMPARE(model.getListReference()->size(), qsizetype(0));
        };

        QSettings().setValue("Main/MaximumFrames", 1000000000);
        // Room for the default only: the default, reserved.
        CommFrameModel::reserveForTest = [&](qsizetype n) { asked.append(n); return n <= defaultMax; };
        {
            QTest::ignoreMessage(QtWarningMsg, qPrintable(warning(1000000000, QStringLiteral("%1 frames (the default), with room reserved").arg(defaultMax))));
            CommFrameModel model;
            QCOMPARE(asked, (QList<qsizetype>{1000000000, defaultMax, defaultMax}));
            QCOMPARE(model.maximumFrames(), defaultMax);
            asked.clear();
            works(model);
            QCOMPARE(asked, (QList<qsizetype>{defaultMax, defaultMax, defaultMax})); // refresh, clear: the default
        }
        // No room even for the default: none reserved, at most the default.
        asked.clear();
        CommFrameModel::reserveForTest = [&](qsizetype n) { asked.append(n); return false; };
        {
            QTest::ignoreMessage(QtWarningMsg, qPrintable(warning(1000000000, QStringLiteral("%1 frames (the default), without room reserved").arg(defaultMax))));
            CommFrameModel model;
            QCOMPARE(asked, (QList<qsizetype>{1000000000, defaultMax}));
            QCOMPARE(model.maximumFrames(), defaultMax);
            asked.clear();
            works(model);
            QVERIFY(asked.isEmpty()); // not tried again
        }
        // A Maximum Frames below the default that cannot be reserved: kept, no room reserved, and the
        // oldest frames still go first.
        asked.clear();
        QSettings().setValue("Main/MaximumFrames", 200);
        {
            QTest::ignoreMessage(QtWarningMsg, qPrintable(warning(200, QStringLiteral("200 frames, without room reserved"))));
            CommFrameModel model;
            QCOMPARE(asked, (QList<qsizetype>{200}));
            QCOMPARE(model.maximumFrames(), qsizetype(200));
            works(model);
            model.addFrames(nullptr, batch);
            const QVector<CommFrame> &kept = *model.getListReference();
            QVERIFY(kept.size() <= 200 && kept.size() > 100);
            QCOMPARE(kept.last().frameId(), batch.last().frameId());
        }
        // When it can: Maximum Frames reserved as before, no warning.
        QTest::failOnWarning(QRegularExpression(QStringLiteral("Maximum Frames|reserve room")));
        asked.clear();
        CommFrameModel::reserveForTest = [&](qsizetype n) { asked.append(n); return true; };
        QSettings().setValue("Main/MaximumFrames", 300000);
        {
            CommFrameModel model;
            QCOMPARE(asked, (QList<qsizetype>{300000, 300000}));
            QCOMPARE(model.maximumFrames(), qsizetype(300000));
        }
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
    // Issue #23 7802501983: Frame Sender groups. Rows named in the Group column start and stop together:
    // tick groups in the Groups menu (a click leaves it open for the next one), then Start Groups / Stop
    // Groups; ticking or unticking while sending starts or stops that group; rows without a group or of an
    // unticked group are left as they are. The group is saved in the .fsd file ('#' is the field separator,
    // so it is taken out of a name) and older files still load. A row without a trigger sends once each time
    // it is started (it used to send once more on every start).
    void frameSenderGroups() {
        QVector<CommFrame> frames;
        FrameSenderWindow window(&frames);
        auto *table = window.findChild<QTableWidget *>("tableSender");
        auto *groups = window.findChild<QToolButton *>("btnGroups");
        auto *start = window.findChild<QPushButton *>("btnStartGroups");
        auto *label = window.findChild<QLabel *>("lblGroups");
        QVERIFY(table && groups && groups->menu() && start && label);
        QCOMPARE(table->horizontalHeaderItem(SENDTAB_COL_GROUP)->text(), QString("Group"));
        const auto set = [&](int row, int col, const QString &text) { table->item(row, col)->setText(text); };
        const auto enabled = [&](int row) { return table->item(row, SENDTAB_COL_EN)->checkState() == Qt::Checked; };
        const auto count = [&](int row) { return table->item(row, SENDTAB_COL_COUNT)->text().toInt(); };
        const QList<QStringList> rows{{"Once", "0x100", ""}, {"Periodic", "0x200", "5ms"},
                                      {"Other", "0x300", "5ms"}, {"", "0x400", "5ms"}, {"Periodic", "0x201", "5ms"}};
        for (int r = 0; r < rows.size(); ++r) {
            set(r, SENDTAB_COL_ID, rows[r][1]);
            set(r, SENDTAB_COL_TRIGGER, rows[r][2]);
            set(r, SENDTAB_COL_GROUP, rows[r][0]);
        }
        QCOMPARE(table->rowCount(), rows.size() + 1); // and the blank row for a new frame
        QCOMPARE(label->text(), QString("No group ticked"));

        start->click(); // nothing ticked: nothing starts and the button stays at Start
        QVERIFY(!start->isChecked());
        QCOMPARE(start->text(), QString("Start Groups"));
        for (int r = 0; r < rows.size(); ++r) QVERIFY(!enabled(r));

        QMenu *menu = groups->menu();
        emit menu->aboutToShow();
        QStringList names;
        for (QAction *action : menu->actions()) names << action->data().toString();
        QCOMPARE(names, QStringList({"Once", "Periodic", "Other"}));
        menu->popup(QPoint(0, 0));
        QVERIFY(QTest::qWaitForWindowExposed(menu));
        for (int i : {0, 1}) {
            QAction *action = menu->actions().at(i);
            menu->setActiveAction(action);
            QTest::mouseRelease(menu, Qt::LeftButton, {}, menu->actionGeometry(action).center());
            QVERIFY(action->isChecked());
            QVERIFY(menu->isVisible());
        }
        menu->hide();
        QCOMPARE(label->text(), QString("Ticked: Once, Periodic"));

        table->item(3, SENDTAB_COL_EN)->setCheckState(Qt::Checked); // a row without a group, on by hand
        start->click();
        QVERIFY(start->isChecked());
        QCOMPARE(start->text(), QString("Stop Groups"));
        QCOMPARE(label->text(), QString("Sending: Once, Periodic"));
        QVERIFY(enabled(0) && enabled(1) && enabled(4));
        QVERIFY(!enabled(2) && enabled(3));
        QTRY_COMPARE(count(0), 1);
        QTRY_VERIFY(count(1) > 3 && count(4) > 3);
        QTest::qWait(100);
        QCOMPARE(count(0), 1);
        QCOMPARE(count(2), 0);

        emit menu->aboutToShow();
        menu->actions().at(1)->trigger(); // untick Periodic while sending: it stops now
        QVERIFY(!enabled(1) && !enabled(4) && enabled(0));
        QCOMPARE(label->text(), QString("Sending: Once"));
        menu->actions().at(1)->trigger(); // and ticked again it starts now
        QVERIFY(enabled(1) && enabled(4));

        start->click();
        QVERIFY(!start->isChecked());
        QCOMPARE(start->text(), QString("Start Groups"));
        QVERIFY(!enabled(0) && !enabled(1) && !enabled(4));
        QVERIFY(enabled(3)); // not in a group: left on
        table->item(3, SENDTAB_COL_EN)->setCheckState(Qt::Unchecked);

        start->click(); // started again, the row without a trigger sends once, not twice
        QTRY_COMPARE(count(0), 1);
        QTest::qWait(100);
        QCOMPARE(count(0), 1);
        start->click();
        for (int r = 0; r < rows.size(); ++r) QVERIFY(!enabled(r));

        set(2, SENDTAB_COL_GROUP, "Ot#her");
        QCOMPARE(table->item(2, SENDTAB_COL_GROUP)->text(), QString("Other"));
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString saved = dir.filePath("groups.fsd");
        window.saveSenderFile(saved);
        QFile file(saved);
        QVERIFY(file.open(QIODevice::ReadOnly | QIODevice::Text));
        const QList<QByteArray> lines = file.readAll().split('\n');
        file.close();
        QCOMPARE(lines.size(), rows.size() + 1); // ends with a newline
        QVERIFY2(lines[0].endsWith("#F#F#Once#"), lines[0].constData()); // FD, BRS, then the group
        QVERIFY2(lines[3].endsWith("#F#F##"), lines[3].constData());

        table->item(0, SENDTAB_COL_GROUP)->setText("Renamed");
        window.loadSenderFile(saved);
        QCOMPARE(table->rowCount(), rows.size() + 1);
        for (int r = 0; r < rows.size(); ++r) {
            QCOMPARE(table->item(r, SENDTAB_COL_GROUP)->text(), rows[r][0]);
            QCOMPARE(table->item(r, SENDTAB_COL_ID)->text(), rows[r][1]);
        }
        QCOMPARE(label->text(), QString("Ticked: Once, Periodic")); // still ticked by name

        const QString old = dir.filePath("old.fsd"); // saved before CAN FD and groups
        QFile oldFile(old);
        QVERIFY(oldFile.open(QIODevice::WriteOnly | QIODevice::Text));
        oldFile.write("F#0#0x123##2#F#F#01 02#1000ms##\n");
        oldFile.close();
        window.loadSenderFile(old);
        QCOMPARE(table->rowCount(), 2);
        QCOMPARE(table->item(0, SENDTAB_COL_ID)->text(), QString("0x123"));
        QCOMPARE(table->item(0, SENDTAB_COL_GROUP)->text(), QString());
        QCOMPARE(label->text(), QString("No group ticked"));
    }
    // Issue #4 7533130257: File > BlueV8 Settings. An empty field keeps what is saved (no value
    // saved: the default stays in use, nothing is written); a typed value is checked first and a
    // refused one saves nothing (never cut to fit, an empty field never read as 0); 0 is a value
    // where the range allows it; values saved by older builds are shown and kept; Restore defaults
    // puts the defaults in the fields for Save; the R2 key is replaced only by a complete pair.
    // Issue #22 7780720498: the title names the build; CI checks the installed program's title too.
    void titleShowsBuildNumber() {
        const QString sha = "4f60e7d7947ca59964a3c780bd3af145181f6f1e";
        const QString version = QString("V%1.").arg(VERSION);
        QCOMPARE(BlueV8Build::label("244", sha), version + "244 (4f60e7d)");
        QCOMPARE(BlueV8Build::label("", sha), version + "local (4f60e7d)");
        QCOMPARE(BlueV8Build::label("", ""), version + "local");
        const QString number = qEnvironmentVariable("GITHUB_RUN_NUMBER");
        QVERIFY2(BlueV8Build::label().startsWith(version + (number.isEmpty() ? QString("local") : number + " (")),
                 qPrintable(BlueV8Build::label()));
        QVERIFY2(BlueV8Build::windowTitle().startsWith("BlueV8 SavvyCAN " + BlueV8Build::label() + " [Built "),
                 qPrintable(BlueV8Build::windowTitle()));
    }
    void bluev8SettingsWindow() {
        const auto clearSaved = [] {
            QSettings q;
            q.remove("ActiveSend"); q.remove("Diagnostics"); q.remove("R2"); q.remove("Display");
            q.remove("Main/MaximumFrames");
            for (const char* key : {"AFM/CallLimitMs", "AFM/ThreadEndMs", "AFM/InputQueue", "AFM/OutputQueue",
                                    "AFM/DownloadIdleTimeoutS", "AFM/DownloadDeadlineS", "AFM/MaxNotes",
                                    "AFM/MaxInsufficient", "AFM/MaxPackageKiB", "AFM/MaxScriptKiB", "AFM/TickUs",
                                    "Capture/DisplayQueue", "Capture/ReadsPerBatch", "Capture/AcceptanceIssuesPerVolume",
                                    "Capture/TraceSegmentMb"})
                q.remove(QLatin1String(key));
        };
        clearSaved();
        auto restore = qScopeGuard(clearSaved);
        using S = PcanSendSink::Settings; using A = AfmRunSettings; using G = DiagnosticSettings;
        using C = CaptureSettings; using V = DisplaySettings;
        const S s; const A a; const G g; const C c; const V v;
        constexpr int NoMax = std::numeric_limits<int>::max();
        // tab 2 = Send and diagnostics, 1 = Capture
        const struct { const char* name; const char* key; int def, min, max, tab = 2; } fields[] = {
            {"retries", "ActiveSend/Retries", s.retries, S::MinRetries, S::MaxRetries},
            {"backoffMs", "ActiveSend/BackoffMs", s.backoffMs, S::MinBackoffMs, S::MaxBackoffMs},
            {"writeTimeoutMs", "ActiveSend/WriteTimeoutMs", s.writeTimeoutMs, S::MinWriteTimeoutMs, S::MaxWriteTimeoutMs},
            {"queueCapacity", "ActiveSend/QueueCapacity", s.queueCapacity, S::MinQueue, S::MaxQueue},
            {"maxFramesPerSecond", "ActiveSend/MaxFramesPerSecond", s.maxFramesPerSecond, S::MinRate, S::MaxRate},
            // Issue #4 7535146172 part 2: former fixed values, defaults unchanged.
            {"sendRecordQueue", "ActiveSend/RecordQueue", s.recordQueue, S::MinRecordQueue, S::MaxRecordQueue}, // 7536403933
            {"deliveryBuffer", "ActiveSend/DeliveryBuffer", s.deliveryBuffer, S::MinDeliveryBuffer, S::MaxDeliveryBuffer},
            {"ackErrorStop", "ActiveSend/AckErrorStop", s.ackErrorStop, S::MinAckErrorStop, S::MaxAckErrorStop}, // issue #17
            {"afmMaxNotes", "AFM/MaxNotes", a.maxNotes, A::MinNotes, A::MaxNotes},
            {"afmMaxInsufficient", "AFM/MaxInsufficient", a.maxInsufficient, A::MinInsufficient, A::MaxInsufficient},
            {"afmMaxPackageKiB", "AFM/MaxPackageKiB", a.maxPackageKiB, A::MinPackageKiB, A::MaxPackageKiB},
            {"afmMaxScriptKiB", "AFM/MaxScriptKiB", a.maxScriptKiB, A::MinScriptKiB, A::MaxScriptKiB},
            {"afmTickUs", "AFM/TickUs", a.tickUs, A::MinTickUs, A::MaxTickUs}, // 7536403933
            {"isotpFlowControlMs", "Diagnostics/IsoTpFlowControlMs", g.isotpFlowControlMs, G::MinMs, G::MaxMs},
            {"recordQueue", "Diagnostics/RecordQueue", g.recordQueue, G::MinRecordQueue, NoMax},
            {"recordCloseWaitMs", "Diagnostics/RecordCloseWaitMs", g.recordCloseWaitMs, G::MinCloseWaitMs, G::MaxCloseWaitMs},
            {"displayQueue", "Capture/DisplayQueue", c.displayQueue, C::MinDisplayQueue, C::MaxDisplayQueue, 1},
            {"readsPerBatch", "Capture/ReadsPerBatch", c.readsPerBatch, C::MinReadsPerBatch, C::MaxReadsPerBatch, 1},
            {"acceptanceIssues", "Capture/AcceptanceIssuesPerVolume", c.acceptanceIssues, C::MinAcceptanceIssues,
             C::MaxAcceptanceIssues, 1},
            {"traceSegmentMb", "Capture/TraceSegmentMb", c.traceSegmentMb, C::MinTraceSegmentMb, C::MaxTraceSegmentMb, 1}, // 7537201658
            // Issue #15 item 7: the main window's display.
            {"maximumFrames", "Main/MaximumFrames", v.maximumFrames, V::MinMaximumFrames, V::MaxMaximumFrames, 1},
            {"statisticsRefreshMs", "Display/StatisticsRefreshMs", v.statisticsRefreshMs, V::MinStatisticsRefreshMs,
             V::MaxStatisticsRefreshMs, 1},
            {"frameRefreshMs", "Display/FrameRefreshMs", v.frameRefreshMs, V::MinFrameRefreshMs, V::MaxFrameRefreshMs, 1},
            {"afmCallLimitMs", "AFM/CallLimitMs", a.callLimitMs, A::MinCallLimitMs, A::MaxCallLimitMs},
            {"afmThreadEndMs", "AFM/ThreadEndMs", a.threadEndMs, A::MinThreadEndMs, A::MaxThreadEndMs},
            {"afmInputQueue", "AFM/InputQueue", a.inputQueue, A::MinInputQueue, A::MaxInputQueue},
            {"afmOutputQueue", "AFM/OutputQueue", a.outputQueue, A::MinOutputQueue, A::MaxOutputQueue},
            {"afmDownloadIdleS", "AFM/DownloadIdleTimeoutS", a.downloadIdleS, A::MinDownloadIdleS, A::MaxDownloadIdleS},
            {"afmDownloadDeadlineS", "AFM/DownloadDeadlineS", a.downloadDeadlineS, A::MinDownloadDeadlineS, A::MaxDownloadDeadlineS},
            {"isotpResponseWindowMs", "Diagnostics/IsoTpResponseWindowMs", g.isotpResponseWindowMs, G::MinMs, G::MaxMs},
            {"diagAttempts", "Diagnostics/RequestAttempts", g.requestAttempts, G::MinAttempts, G::MaxAttempts}, // issue #17
            {"obdReplyTimeoutMs", "Diagnostics/Obd2ReplyTimeoutMs", g.obdReplyTimeoutMs, G::MinMs, G::MaxMs},
            {"obdPendingTimeoutMs", "Diagnostics/Obd2PendingTimeoutMs", g.obdPendingTimeoutMs, G::MinMs, G::MaxMs},
            {"obdSendTimeoutMs", "Diagnostics/Obd2DriverResultMs", g.obdSendTimeoutMs, G::MinMs, G::MaxMs},
            {"udsSendTimeoutMs", "Diagnostics/UdsScanDriverResultMs", g.udsSendTimeoutMs, G::MinMs, G::MaxMs}};
        // The defaults are the ones before (issue #4 7526447639), except the send rate: 0 = unlimited.
        // Issue #4 7535146172: no upper limits, only lower bounds; no vehicle rate or burst any more.
        QCOMPARE(s.retries, 3); QCOMPARE(s.writeTimeoutMs, 500); QCOMPARE(s.maxFramesPerSecond, 0);
        QCOMPARE(s.deliveryBuffer, 8192); QVERIFY(s.stopOnUnknown);
        QCOMPARE(a.maxNotes, 50); QCOMPARE(a.maxInsufficient, 20);
        QCOMPARE(g.isotpFlowControlMs, 1000);
        QCOMPARE(c.displayQueue, 4000); QCOMPARE(c.readsPerBatch, 4096);
        // Issue #4 7536403933: 100 issues per volume, both record queues 10000 (send-session.jsonl's
        // replaces "Send records kept"), onTick every 1 ms; the send rate at most 10000 and the close
        // wait at most 30000 ms.
        QCOMPARE(c.acceptanceIssues, 100);
        QCOMPARE(s.recordQueue, 10000); QCOMPARE(g.recordQueue, 10000);
        QCOMPARE(a.tickUs, 1000); QCOMPARE(A::MinTickUs, AfmSimShared::MinTickUs);
        QCOMPARE(a.tickUs, AfmSimShared::DefaultTickUs);
        QCOMPARE(S::MaxRate, 10000); QCOMPARE(G::MaxCloseWaitMs, 30000);
        QCOMPARE(A::MaxCallLimitMs, NoMax);
        QCOMPARE(A::MinCallLimitMs, 0); QCOMPARE(G::MaxMs, NoMax);
        // Issue #4 7537201658: package and script 32 MiB by default; the close wait 5000 ms by default;
        // onTick at least 1 ms; the frame queues at most 1,000,000, notes and insufficient reasons at
        // most 10,000, a read batch at most 65,536; the TRC file size 1-100 MB, 100 by default; the
        // ZIP free-space check has no switch (always on).
        QCOMPARE(a.maxPackageKiB, 32768); QCOMPARE(a.maxScriptKiB, 32768); QCOMPARE(g.recordCloseWaitMs, 5000);
        QCOMPARE(A::MinTickUs, 1000);
        for (int max : {int(S::MaxQueue), int(S::MaxDeliveryBuffer), int(A::MaxInputQueue), int(A::MaxOutputQueue),
                        int(C::MaxDisplayQueue)})
            QCOMPARE(max, 1000000);
        QCOMPARE(A::MaxNotes, 10000); QCOMPARE(A::MaxInsufficient, 10000); QCOMPARE(C::MaxReadsPerBatch, 65536);
        QCOMPARE(c.traceSegmentMb, 100); QCOMPARE(C::MinTraceSegmentMb, 1); QCOMPARE(C::MaxTraceSegmentMb, 100);
        // Issue #15 item 7: the defaults are the values before: SavvyCAN's Maximum Frames (and its
        // Preferences range), statistics every second, the table every 250 ms.
        QCOMPARE(v.maximumFrames, QSysInfo::WordSize > 32 ? 10000000 : 2000000);
        QCOMPARE(V::MinMaximumFrames, 100000); QCOMPARE(V::MaxMaximumFrames, 1000000000);
        QCOMPARE(v.statisticsRefreshMs, 1000); QCOMPARE(v.frameRefreshMs, 250);
        QCOMPARE(V::MinStatisticsRefreshMs, 250); QCOMPARE(V::MaxStatisticsRefreshMs, 60000);
        QCOMPARE(V::MinFrameRefreshMs, 50); QCOMPARE(V::MaxFrameRefreshMs, 60000);
        // Issue #17: the ACK error stop threshold 100 (1-10000), diagnostic attempts 3 (1-10).
        QCOMPARE(s.ackErrorStop, 100); QCOMPARE(S::MinAckErrorStop, 1); QCOMPARE(S::MaxAckErrorStop, 10000);
        QCOMPARE(g.requestAttempts, 3); QCOMPARE(G::MinAttempts, 1); QCOMPARE(G::MaxAttempts, 10);

        QSettings().setValue("ActiveSend/MaxFramesPerSecond", 30); // saved by an older build
        BlueV8SettingsDialog dialog(BlueV8SettingsDialog::Page::Send);
        QCOMPARE(dialog.findChild<QTabWidget*>("settingsPages")->currentIndex(), 2);
        auto edit = [&dialog](const char* name) { return dialog.findChild<QLineEdit*>(QLatin1String(name)); };
        QVERIFY(!edit("vehicleFramesPerSecond") && !edit("vehicleBurst")); // removed (7535146172)
        for (const auto& f : fields) {
            QLineEdit* e = edit(f.name);
            QVERIFY2(e, f.name);
            QVERIFY2(e->text().isEmpty(), f.name);
            // Open-ended but the ones the maintainer bounded (issue #4 7536403933, 7537201658) and
            // the display values of issue #15 item 7.
            const bool bounded = f.max != NoMax && f.max != NoMax / 1000;
            static const QStringList boundedNames{"maxFramesPerSecond", "recordCloseWaitMs", "queueCapacity",
                                                  "deliveryBuffer", "afmMaxNotes", "afmMaxInsufficient", "afmInputQueue",
                                                  "afmOutputQueue", "displayQueue", "readsPerBatch", "traceSegmentMb",
                                                  "maximumFrames", "statisticsRefreshMs", "frameRefreshMs",
                                                  "ackErrorStop", "diagAttempts"};
            QCOMPARE(bounded, boundedNames.contains(QLatin1String(f.name)));
            const QString range = bounded ? QStringLiteral("default %1, %2-%3)").arg(f.def).arg(f.min).arg(f.max)
                                          : QStringLiteral("default %1, at least %2)").arg(f.def).arg(f.min);
            QVERIFY2(e->placeholderText().endsWith(range), qPrintable(e->placeholderText()));
            QVERIFY2(bounded != e->toolTip().contains(QStringLiteral("no upper limit")), f.name);
            if (QLatin1String(f.name) != QLatin1String("maxFramesPerSecond")) {
                QVERIFY2(e->toolTip().contains(QStringLiteral("Default %1").arg(f.def)), f.name);
                QVERIFY2(e->placeholderText().startsWith(QString::number(f.def)), qPrintable(e->placeholderText()));
            }
        }
        QVERIFY(edit("maxFramesPerSecond")->toolTip().contains("0 = unlimited"));
        QVERIFY(edit("maxFramesPerSecond")->placeholderText().startsWith("30 frames/s"));
        // Issue #4 7534491302: each field is wide enough for its whole text (value in use, default,
        // range); in installer-bf32af4 the first two columns cut it off.
        dialog.show();
        QVERIFY(QTest::qWaitForWindowExposed(&dialog));
        auto* pages = dialog.findChild<QTabWidget*>("settingsPages");
        for (int tab : {1, 2}) {
            pages->setCurrentIndex(tab); // a page is laid out when it is shown
            for (const auto& f : fields) {
                if (f.tab != tab) continue;
                QLineEdit* e = edit(f.name);
                QTRY_VERIFY2(e->width() >= e->fontMetrics().horizontalAdvance(e->placeholderText()) + 8,
                             qPrintable(QStringLiteral("%1: %2 px for \"%3\"").arg(QLatin1String(f.name)).arg(e->width()).arg(e->placeholderText())));
            }
        }
        pages->setCurrentIndex(2);

        // Issue #4 7535146172 part 2: the on/off setting shows the value in use; Save writes it only
        // when it was changed; Restore defaults checks it again. The ZIP free-space switch is gone
        // (7537201658), and so is the Send Logic bench CAN_Write timeout.
        auto box = [&dialog](const char* name) { return dialog.findChild<QCheckBox*>(QLatin1String(name)); };
        QVERIFY(box("stopOnUnknown") && box("stopOnUnknown")->isChecked());
        QVERIFY(!box("zipCheckFreeSpace") && !edit("afmBenchWriteTimeoutMs"));
        QVERIFY(box("stopOnUnknown")->toolTip().contains("never resent"));

        // Nothing typed: Save writes no parameter; the defaults (and the older 30) stay in use.
        QVERIFY(dialog.saveAll());
        for (const auto& f : fields)
            if (QLatin1String(f.name) != QLatin1String("maxFramesPerSecond")) QVERIFY2(!QSettings().contains(f.key), f.key);
        QCOMPARE(S::load().maxFramesPerSecond, 30);
        QVERIFY(!QSettings().contains("R2/Endpoint") && !QSettings().contains("R2/Bucket")); // built-in R2 values stay in use
        QVERIFY(!QSettings().contains("ActiveSend/StopOnUnknown"));
        box("stopOnUnknown")->setChecked(false);
        QVERIFY2(dialog.saveAll(), qPrintable(dialog.statusText()));
        QVERIFY(!S::load().stopOnUnknown);
        QVERIFY2(dialog.statusText().contains("Stop sending after UNKNOWN"), qPrintable(dialog.statusText()));
        // Issue #4 7552123787: while a typed value is not allowed, red text beside its field gives the
        // range; empty or allowed, nothing is shown.
        auto problem = [&dialog](const char* name) {
            return dialog.findChild<QLabel*>(QLatin1String(name) + QStringLiteral("Problem"));
        };
        for (const auto& f : fields) QVERIFY2(problem(f.name) && problem(f.name)->isHidden(), f.name);
        QVERIFY(problem("displayQueue")->styleSheet().contains("#b00020"));
        QCOMPARE(problem("displayQueue")->parentWidget(), edit("displayQueue")->parentWidget()); // in the field's row
        edit("displayQueue")->setText("15");
        QVERIFY(!problem("displayQueue")->isHidden());
        QCOMPARE(problem("displayQueue")->text(), QStringLiteral("Allowed: 16 to 1000000"));
        edit("displayQueue")->setText("1.5");
        QCOMPARE(problem("displayQueue")->text(), QStringLiteral("Allowed: whole number, 16 to 1000000"));
        edit("displayQueue")->setText("16");
        QVERIFY(problem("displayQueue")->isHidden());
        edit("displayQueue")->clear();
        QVERIFY(problem("displayQueue")->isHidden());
        edit("afmTickUs")->setText("999");
        QCOMPARE(problem("afmTickUs")->text(), QStringLiteral("Allowed: at least 1000"));
        edit("afmTickUs")->clear();
        // On Save a value that is not allowed keeps the value in use (its text and the range stay for
        // the operator to correct, its tab is shown) and does not stop the others from being saved.
        edit("displayQueue")->setText("15");
        edit("readsPerBatch")->setText("500");
        QVERIFY(!dialog.saveAll());
        QCOMPARE(pages->currentIndex(), 1);
        QVERIFY2(dialog.statusText().contains("Saved: Reads per batch.")
                     && dialog.statusText().contains("Not saved, the value in use is kept: Display queue \"15\" (allowed: 16 to 1000000)"),
                 qPrintable(dialog.statusText()));
        QVERIFY(!QSettings().contains("Capture/DisplayQueue"));
        QCOMPARE(C::load().readsPerBatch, 500);
        QCOMPARE(edit("displayQueue")->text(), QStringLiteral("15"));
        QVERIFY(!problem("displayQueue")->isHidden());
        QVERIFY(edit("readsPerBatch")->text().isEmpty());
        QVERIFY(edit("readsPerBatch")->placeholderText().startsWith("500 "));
        edit("displayQueue")->setText("100000");
        QVERIFY(dialog.saveAll());
        QCOMPARE(C::load().displayQueue, 100000);
        QVERIFY(problem("displayQueue")->isHidden());
        pages->setCurrentIndex(2);

        // 0 is a value (Retries at least 0); only the typed keys change; large values are kept as
        // typed (no upper limit, 7535146172).
        edit("retries")->setText("0");
        edit("afmOutputQueue")->setText(" 16 ");
        edit("writeTimeoutMs")->setText("600000");
        edit("afmCallLimitMs")->setText("0");
        edit("udsSendTimeoutMs")->setText("120000");
        QVERIFY2(dialog.saveAll(), qPrintable(dialog.statusText()));
        QCOMPARE(S::load().retries, 0);
        QCOMPARE(A::load().outputQueue, 16);
        QCOMPARE(S::load().writeTimeoutMs, 600000);
        QCOMPARE(A::load().callLimitMs, 0);
        QCOMPARE(G::load().udsSendTimeoutMs, 120000);
        QVERIFY(!QSettings().contains("ActiveSend/BackoffMs"));
        QCOMPARE(S::load().maxFramesPerSecond, 30);
        QVERIFY(edit("retries")->text().isEmpty());
        QVERIFY(edit("retries")->placeholderText().startsWith("0 "));

        // Empty keeps: the 0 is not lost by a later Save.
        QVERIFY(dialog.saveAll());
        QCOMPARE(S::load().retries, 0);

        // Issue #4 7536403933: a send rate above 10000 or a close wait above 30000 ms is refused
        // (never cut to fit); the maximum itself is a value. Issue #4 7552123787: the other field
        // typed with a refused one is saved.
        edit("maxFramesPerSecond")->setText("10001");
        QVERIFY(!dialog.saveAll());
        QVERIFY2(dialog.statusText().contains("Send rate limit") && dialog.statusText().contains("(allowed: 0 to 10000)"),
                 qPrintable(dialog.statusText()));
        QCOMPARE(S::load().maxFramesPerSecond, 30);
        edit("maxFramesPerSecond")->setText("10000");
        edit("recordCloseWaitMs")->setText("30001");
        QVERIFY(!dialog.saveAll());
        QVERIFY2(dialog.statusText().contains("Record close wait") && dialog.statusText().contains("(allowed: 0 to 30000)"),
                 qPrintable(dialog.statusText()));
        QCOMPARE(S::load().maxFramesPerSecond, 10000); // saved: the refused field does not stop it
        QVERIFY(!QSettings().contains("Diagnostics/RecordCloseWaitMs"));
        edit("recordCloseWaitMs")->setText("30000");
        edit("afmTickUs")->setText("999");
        QVERIFY(!dialog.saveAll());
        QVERIFY2(dialog.statusText().contains("onTick period") && dialog.statusText().contains("(allowed: at least 1000)"),
                 qPrintable(dialog.statusText()));
        QCOMPARE(G::load().recordCloseWaitMs, 30000);
        QVERIFY(!QSettings().contains("AFM/TickUs"));
        edit("afmTickUs")->setText("2500");
        QVERIFY2(dialog.saveAll(), qPrintable(dialog.statusText()));
        QCOMPARE(S::load().maxFramesPerSecond, 10000); QCOMPARE(G::load().recordCloseWaitMs, 30000);
        QCOMPARE(A::load().tickUs, 2500);

        // Issue #4 7537201658: one over each new maximum is refused (its value kept); the maximum is a value.
        const struct { const char* name; const char* label; int max; int tab; } caps[] = {
            {"queueCapacity", "Queue", 1000000, 2}, {"deliveryBuffer", "Diagnostic delivery buffer", 1000000, 2},
            {"afmInputQueue", "Input queue", 1000000, 2}, {"afmOutputQueue", "Output queue", 1000000, 2},
            {"afmMaxNotes", "Notes kept", 10000, 2}, {"afmMaxInsufficient", "Insufficient reasons kept", 10000, 2},
            {"displayQueue", "Display queue", 1000000, 1}, {"readsPerBatch", "Reads per batch", 65536, 1},
            {"traceSegmentMb", "TRC file size", 100, 1},
            // Issue #15 item 7
            {"maximumFrames", "Maximum Frames", 1000000000, 1}, {"statisticsRefreshMs", "UI Statistics Refresh", 60000, 1},
            {"frameRefreshMs", "UI Frame Refresh", 60000, 1},
            // Issue #17
            {"ackErrorStop", "ACK error stop threshold", 10000, 2}, {"diagAttempts", "Diagnostic attempts", 10, 2}};
        for (const auto& cap : caps) {
            edit(cap.name)->setText(QString::number(qint64(cap.max) + 1));
            QVERIFY2(!dialog.saveAll(), cap.name);
            QCOMPARE(pages->currentIndex(), cap.tab);
            QVERIFY2(dialog.statusText().contains(QLatin1String(cap.label))
                         && dialog.statusText().contains(QStringLiteral(" to %1").arg(cap.max)),
                     qPrintable(dialog.statusText()));
            edit(cap.name)->setText(QString::number(cap.max));
            QVERIFY2(dialog.saveAll(), qPrintable(dialog.statusText()));
        }
        QCOMPARE(A::load().maxNotes, 10000); QCOMPARE(C::load().readsPerBatch, 65536);
        QCOMPARE(C::load().traceSegmentMb, 100);
        edit("traceSegmentMb")->setText("0");
        QVERIFY(!dialog.saveAll());
        edit("traceSegmentMb")->setText("1");
        QVERIFY(dialog.saveAll());
        QCOMPARE(C::load().traceSegmentMb, 1);
        // Issue #15 item 7: one under each display minimum is refused (the value in use kept); the
        // minimum is a value.
        QCOMPARE(V::load().maximumFrames, 1000000000); QCOMPARE(V::load().statisticsRefreshMs, 60000);
        QCOMPARE(V::load().frameRefreshMs, 60000);
        const struct { const char* name; const char* label; int min; } floors[] = {
            {"maximumFrames", "Maximum Frames", 100000},
            {"statisticsRefreshMs", "UI Statistics Refresh", 250}, {"frameRefreshMs", "UI Frame Refresh", 50}};
        for (const auto& floor : floors) {
            edit(floor.name)->setText(QString::number(floor.min - 1));
            QVERIFY2(!dialog.saveAll(), floor.name);
            QCOMPARE(pages->currentIndex(), 1);
            QVERIFY2(dialog.statusText().contains(QLatin1String(floor.label)), qPrintable(dialog.statusText()));
            QVERIFY(!problem(floor.name)->isHidden());
            edit(floor.name)->setText(QString::number(floor.min));
            QVERIFY2(dialog.saveAll(), qPrintable(dialog.statusText()));
        }
        QCOMPARE(V::load().maximumFrames, 100000);
        QCOMPARE(V::load().statisticsRefreshMs, 250); QCOMPARE(V::load().frameRefreshMs, 50);
        // Save tells the main window (its display values apply from Save).
        int applied = 0;
        BlueV8SettingsDialog::displaySaved = [&applied] { ++applied; };
        auto unhook = qScopeGuard([] { BlueV8SettingsDialog::displaySaved = nullptr; });
        edit("frameRefreshMs")->setText("40");
        QVERIFY(!dialog.saveAll()); // refused, the others' Save still tells it
        QCOMPARE(applied, 1);
        edit("frameRefreshMs")->setText("500");
        QVERIFY(dialog.saveAll());
        QCOMPARE(applied, 2);
        QCOMPARE(V::load().frameRefreshMs, 500);
        pages->setCurrentIndex(2);

        // Issue #4 7552123787: a refused value keeps its value in use; the field typed with it is saved.
        int retries = 1;
        for (const char* bad : {"0", "-1", "abc", "1.5", "5000000000"}) {
            edit("retries")->setText(QString::number(++retries));
            edit("backoffMs")->setText(QLatin1String(bad));
            QVERIFY2(!dialog.saveAll(), bad);
            QVERIFY2(dialog.statusText().contains("Saved: Retries") && dialog.statusText().contains("Not saved")
                         && dialog.statusText().contains("Retry wait") && dialog.statusText().contains("at least 1"),
                     qPrintable(dialog.statusText()));
            QCOMPARE(S::load().retries, retries);
            QVERIFY(!QSettings().contains("ActiveSend/BackoffMs"));
            QCOMPARE(edit("backoffMs")->text(), QLatin1String(bad)); // left for the operator to correct
            QVERIFY(!problem("backoffMs")->isHidden());
            QVERIFY(edit("retries")->text().isEmpty());
        }
        edit("backoffMs")->clear();
        QVERIFY(problem("backoffMs")->isHidden());

        // Restore defaults fills the fields; Save uses them.
        dialog.findChild<QPushButton*>("restoreDefaults")->click();
        for (const auto& f : fields) QCOMPARE(edit(f.name)->text(), QString::number(f.def));
        QVERIFY(box("stopOnUnknown")->isChecked());
        QCOMPARE(S::load().retries, retries); // not before Save
        QVERIFY(!S::load().stopOnUnknown);
        QVERIFY(dialog.saveAll());
        QCOMPARE(S::load().retries, s.retries);
        QCOMPARE(S::load().maxFramesPerSecond, s.maxFramesPerSecond);
        QCOMPARE(S::load().writeTimeoutMs, s.writeTimeoutMs);
        QCOMPARE(A::load().outputQueue, a.outputQueue);
        QCOMPARE(G::load().obdReplyTimeoutMs, g.obdReplyTimeoutMs);
        QVERIFY(S::load().stopOnUnknown);
        QCOMPARE(C::load().displayQueue, c.displayQueue);
        QCOMPARE(C::load().traceSegmentMb, c.traceSegmentMb);

        // R2, in the same window: the key only as a complete pair (issue #4 7552123787: a refused R2
        // field does not stop the others from being saved); the R2 fields show the value in use and
        // only typed ones are written; the parts' own Save and Close are hidden.
        R2SettingsDialog* r2 = dialog.r2Settings();
        QVERIFY(r2 && r2->isAncestorOf(r2->findChild<QLineEdit*>("r2KeyId")) && dialog.isAncestorOf(r2));
        QVERIFY(r2->findChild<QPushButton*>("r2Save")->isHidden());
        QVERIFY(r2->findChild<QPushButton*>("r2SettingsClose")->isHidden());
        QVERIFY(!r2->isWindow());
        QCOMPARE(r2->findChild<QLineEdit*>("r2Secret")->echoMode(), QLineEdit::Password);
        const R2::Settings savedR2 = R2::Settings::load();
        edit("retries")->setText("4");
        r2->findChild<QLineEdit*>("r2KeyId")->setText("only-the-id");
        QVERIFY(!r2->findChild<QLabel*>("r2SecretProblem")->isHidden()); // beside the missing half
        QVERIFY(!dialog.saveAll());
        QVERIFY2(dialog.statusText().contains("both") && dialog.statusText().contains("Saved: Retries"),
                 qPrintable(dialog.statusText()));
        QCOMPARE(S::load().retries, 4);
        QCOMPARE(dialog.findChild<QTabWidget*>("settingsPages")->currentIndex(), 0);
        r2->findChild<QLineEdit*>("r2KeyId")->clear();
        QVERIFY(r2->findChild<QLabel*>("r2SecretProblem")->isHidden());
        // A refused bucket keeps the bucket in use, with what is allowed beside it; the number is saved.
        r2->findChild<QLineEdit*>("r2Bucket")->setText("Not_A_Bucket");
        QVERIFY(r2->findChild<QLabel*>("r2BucketProblem")->text().contains("3 to 63 characters"));
        edit("retries")->setText("5");
        QVERIFY(!dialog.saveAll());
        QVERIFY2(dialog.statusText().contains("R2: Not saved: bucket name is not valid"), qPrintable(dialog.statusText()));
        QCOMPARE(S::load().retries, 5);
        QCOMPARE(R2::Settings::load().bucket, savedR2.bucket);
        QCOMPARE(r2->findChild<QLineEdit*>("r2Bucket")->text(), QStringLiteral("Not_A_Bucket"));
        r2->findChild<QLineEdit*>("r2Bucket")->clear();
        edit("retries")->setText("4");
        QCOMPARE(r2->findChild<QLineEdit*>("r2Bucket")->placeholderText(), savedR2.bucket);
        QVERIFY2(dialog.saveAll(), qPrintable(dialog.statusText()));
        QCOMPARE(R2::Settings::load().bucket, savedR2.bucket);
        QVERIFY(!QSettings().contains("R2/Bucket"));
        QCOMPARE(S::load().retries, 4);
        r2->findChild<QLineEdit*>("r2Bucket")->setText(" bluev8-settings-test ");
        QVERIFY2(dialog.saveAll(), qPrintable(dialog.statusText()));
        QCOMPARE(R2::Settings::load().bucket, QStringLiteral("bluev8-settings-test"));
        QCOMPARE(R2::Settings::load().endpoint, savedR2.endpoint);
        QVERIFY(!QSettings().contains("R2/Endpoint"));
        QVERIFY(r2->findChild<QLineEdit*>("r2Bucket")->text().isEmpty());
        QCOMPARE(r2->findChild<QLineEdit*>("r2Bucket")->placeholderText(), QStringLiteral("bluev8-settings-test"));
    }
};

QTEST_MAIN(TestP1UI)
#include "tst_ui.moc"
