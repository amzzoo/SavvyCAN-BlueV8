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
#include <QApplication>
#include <QBitArray>
#include <QPainter>
#include <QPalette>
#include <QRegularExpression>
#include "../qtest_serialized_messages.h"
#include "appupdate.h"
#include "local_http.h"
#include "bluev8settingsdialog.h"
#include "buildinfo.h"
#include <QCryptographicHash>
#include <QNetworkReply>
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
    // the bottom (issue #23 7803391034: the first on top, no block of its own for the diagnostic IDs) and
    // keeps its place. The model and its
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
        add({0x300, 0x7E8, 0x100, 0x300, 0x7E0}); // those that came together: in the order they came
        QVERIFY(view.isLive());
        QCOMPARE(reset.size(), 1);
        QCOMPARE(model.rowCount(), 5);
        QCOMPARE(shownIds(view), QStringList({"300", "7E8", "100", "7E0"}));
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
        QCOMPARE(shownIds(view), QStringList({"300", "7E8", "100", "7E0"}));
        add({0x7DF, 0x200, 0x100}); // new IDs: at the bottom
        QCOMPARE(shownIds(view), QStringList({"300", "7E8", "100", "7E0", "7DF", "200"}));
        QCOMPARE(inserted.size(), 1); QCOMPARE(reset.size(), 1);
        QCOMPARE(kept.row(), 3);
        // Another bus, format or direction is another row; another payload length is not.
        auto longer = frame(0x200); longer.setPayload(QByteArray::fromHex("010203"));
        auto extended = frame(0x200); extended.setExtendedFrameFormat(true);
        auto bus1 = frame(0x200); bus1.setBus(1);
        model.addFrames(nullptr, {longer, extended, bus1});
        model.sendBulkRefresh();
        QCOMPARE(view.rowCount(), 8);

        // A row of the model has the row of its ID; a live row has its frame, not a row of the model.
        QCOMPARE(view.mapFromSource(model.index(0, 2)).row(), 0);
        QCOMPARE(view.mapFromSource(model.index(0, 2)).column(), 2);
        QVERIFY(!view.mapToSource(view.index(0, 0)).isValid());
        QCOMPARE(view.frameAt(view.index(0, 0))->frameId(), quint32(0x300));
        QVERIFY(!view.frameAt(QModelIndex()));

        // A filter takes the ID's row out and brings it back in its place; new frames meanwhile count.
        model.setFilterState(0x100, false);
        QCOMPARE(shownIds(view).filter("100").size(), 0);
        QCOMPARE(view.rowCount(), 7);
        add({0x100});
        QCOMPARE(view.rowCount(), 7);
        model.setFilterState(0x100, true);
        QCOMPARE(view.rowCount(), 8);
        QCOMPARE(shownIds(view).indexOf("100"), 2);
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

    // Issue #22 7786588058: a row says when its ID first and last appeared (the PC's clock); it is faded
    // when the ID has stopped, and one that comes back appears anew in its place. A byte that changed
    // after it had stayed the same is marked.
    // savvycan-cap#7: a new ID's row is light blue (it blinks, liveViewBlinks); a later frame makes only its
    // Time cell light blue for a moment (7836529139); and the byte marks are under the text, which keeps
    // its colour.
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
        const auto blue = [&](int row, Column column = Column::FrameId) {
            return cell(row, column, Qt::BackgroundRole).value<QColor>() == CommFrameLiveView::newFrameColor();
        };
        const auto text = [&](int row, Column column = Column::FrameId) { return cell(row, column, Qt::ForegroundRole).value<QColor>(); };
        const QColor normal = QApplication::palette().color(QPalette::WindowText);
        add(0x7E8); add(0x100);
        QCOMPARE(shownIds(view), QStringList({"7E8", "100"}));
        QCOMPARE(time(1), QStringLiteral("13:05:12 – 13:05:12"));
        QVERIFY(blue(0) && blue(1));
        QCOMPARE(text(0), QColor(Qt::black)); // issue #23: an answer to no request of ours looks like any frame
        QCOMPARE(text(1), QColor(Qt::black)); // readable on the light blue in a dark theme too
        for (int s = 0; s < 36; ++s) { now += 1000; add(0x100); } // 7E8 was there once
        QCOMPARE(time(1), QStringLiteral("13:05:12 – 13:05:48"));
        QCOMPARE(time(0), QStringLiteral("13:05:12 – 13:05:12"));
        QVERIFY(!blue(0) && !blue(0, Column::TimeStamp));
        QVERIFY(blue(1, Column::TimeStamp)); // a new frame of an ID that has been there for 36 s: its Time
        QCOMPARE(text(1, Column::TimeStamp), QColor(Qt::black));
        QVERIFY(!blue(1)); // not the rest of the row
        QCOMPARE(text(1), normal);
        now += CommFrameLiveView::NewFrameMs - 1;
        QVERIFY(blue(1, Column::TimeStamp));
        now += 1;
        QVERIFY(!blue(1, Column::TimeStamp));
        QCOMPARE(text(1, Column::TimeStamp), normal);
        QVERIFY(text(0) != normal); // stopped: faded

        now += CommFrameLiveView::SilentMs - CommFrameLiveView::NewFrameMs; // up to this (5 s after its frame) it has not stopped
        QCOMPARE(text(1), normal);
        now += 1;
        view.refreshLive(); // without new frames
        QVERIFY(text(1) != normal);
        now += 10000;
        add(0x100); // back: anew, where it was
        QCOMPARE(shownIds(view), QStringList({"7E8", "100"}));
        QCOMPARE(time(1), QStringLiteral("13:06:03 – 13:06:03"));
        QVERIFY(blue(1));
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
        // savvycan-cap#7: under the text: no dot of the marked byte is lighter than without the mark (drawn
        // over the text, the mark tinted it: its darkest dot was a blue).
        const auto darkest = [&](const QImage &image) {
            int least = 3 * 255;
            for (int x = first; x <= last; ++x)
                for (int y = 0; y < image.height(); ++y)
                    least = std::min(least, qRed(image.pixel(x, y)) + qGreen(image.pixel(x, y)) + qBlue(image.pixel(x, y)));
            return least;
        };
        QVERIFY2(darkest(with) <= darkest(without), qPrintable(QStringLiteral("%1 > %2").arg(darkest(with)).arg(darkest(without))));

        model.setChangingOnly(true); // a repeated payload is as if it had not come
        const QString before = time(row);
        now += 2000; add(0x200, "0AFF0306");
        QCOMPARE(time(row), before);
        add(0x200, "0AFF0307");
        QVERIFY(time(row) != before);
    }

    // savvycan-cap#7 7836529139 ("第一次id出现，就蓝色快速闪2下，如果后续报文 就时间那个field背景蓝色闪一下"): an ID that
    // appears, or comes back after stopping, blinks its whole row light blue twice (on, off, on), then has
    // its own colours; each later frame makes only its Time cell light blue for a moment. A blink starts at
    // the refresh that shows it, so a long UI Frame Refresh does not hide its first half. Between refreshes
    // a timer repaints the cells whose blue went on or off, and stops when nothing blinks. Black text only
    // where it is light blue (a dark theme's text is light). Where it is not, a received row that appeared
    // after sending started is pale yellow (issue #23), as before.
    void liveViewBlinks() {
        const QPalette palette = QApplication::palette();
        auto restore = qScopeGuard([&] { QApplication::setPalette(palette); });
        QPalette dark = palette;
        dark.setColor(QPalette::WindowText, Qt::white);
        dark.setColor(QPalette::Base, QColor(0x20, 0x20, 0x20));
        dark.setColor(QPalette::AlternateBase, QColor(0x30, 0x30, 0x30));
        QApplication::setPalette(dark);
        CommFrameModel model; model.setInterpretMode(false);
        Utility::decimalMode = false; // a test before this one may have left it on
        CommFrameLiveView view; view.setSourceModel(&model);
        qint64 now = 1000000; view.nowMs = [&now] { return now; };
        const auto receive = [&](quint32 id) { model.addFrames(nullptr, {frame(id)}); model.sendBulkRefresh(); };
        const auto background = [&](int row, int column) { return view.index(row, column).data(Qt::BackgroundRole).value<QColor>(); };
        const auto text = [&](int row, Column column) { return view.index(row, int(column)).data(Qt::ForegroundRole).value<QColor>(); };
        const auto cells = [&](int row, const QColor &colour) { // how many of the row's cells have this background
            int count = 0;
            for (int column = 0; column < view.columnCount(); ++column) count += background(row, column) == colour;
            return count;
        };
        const int columns = view.columnCount(), time = int(Column::TimeStamp), on = CommFrameLiveView::AppearBlinkMs;
        const QColor light = CommFrameLiveView::newFrameColor(), yellow = CommFrameLiveView::newSinceSendingColor();
        const QColor black(Qt::black), normal(Qt::white);
        auto *timer = view.findChild<QTimer *>(QStringLiteral("blinkTimer"));
        QVERIFY(timer && !timer->isActive());
        QSignalSpy changed(&view, &QAbstractItemModel::dataChanged);
        // What the timer repainted since the blue changed: once, from the first row and column to the last.
        const auto repainted = [&] {
            changed.clear();
            if (!QTest::qWaitFor([&] { return !changed.isEmpty(); }, 5000) || changed.size() != 1) return QList<int>();
            const QModelIndex from = changed.at(0).at(0).toModelIndex(), to = changed.at(0).at(1).toModelIndex();
            return QList<int>({from.row(), from.column(), to.row(), to.column()});
        };
        const QList<int> wholeRow({0, 0, 0, columns - 1}), timeCell({0, time, 0, time});

        // A new ID: its whole row on, off, on, then its own colours.
        const qint64 appeared = now;
        receive(0x100);
        QCOMPARE(cells(0, light), columns);
        QCOMPARE(text(0, Column::FrameId), black);
        QVERIFY(timer->isActive());
        now = appeared + on - 1;
        QCOMPARE(cells(0, light), columns);
        now = appeared + on; // off
        QCOMPARE(cells(0, light), 0);
        QCOMPARE(text(0, Column::FrameId), normal);
        QCOMPARE(repainted(), wholeRow);
        now = appeared + 2 * on - 1;
        QCOMPARE(cells(0, light), 0);
        now = appeared + 2 * on; // on again
        QCOMPARE(cells(0, light), columns);
        QCOMPARE(text(0, Column::FrameId), black);
        QCOMPARE(repainted(), wholeRow);
        now = appeared + 3 * on - 1;
        QCOMPARE(cells(0, light), columns);
        now = appeared + 3 * on; // done
        QCOMPARE(cells(0, light), 0);
        QCOMPARE(text(0, Column::FrameId), normal);
        QCOMPARE(repainted(), wholeRow);
        QTRY_VERIFY(!timer->isActive()); // nothing blinks: nothing more to repaint
        changed.clear();
        QTest::qWait(3 * CommFrameLiveView::BlinkTickMs);
        QCOMPARE(changed.size(), 0);

        // A later frame: only its Time cell, for NewFrameMs.
        now += 1000;
        const qint64 later = now;
        receive(0x100);
        QCOMPARE(background(0, time), light);
        QCOMPARE(cells(0, light), 1);
        QCOMPARE(text(0, Column::TimeStamp), black);
        QCOMPARE(text(0, Column::FrameId), normal);
        QVERIFY(timer->isActive());
        now = later + CommFrameLiveView::NewFrameMs - 1;
        QCOMPARE(background(0, time), light);
        now = later + CommFrameLiveView::NewFrameMs;
        QCOMPARE(cells(0, light), 0);
        QCOMPARE(text(0, Column::TimeStamp), normal);
        QCOMPARE(repainted(), timeCell);
        QTRY_VERIFY(!timer->isActive());
        // Frames that come faster keep it blue: each refresh after a frame starts it again. A refresh
        // without a frame starts nothing.
        for (int i = 0; i < 10; ++i) {
            now += 100;
            receive(0x100);
            QCOMPARE(background(0, time), light);
            QCOMPARE(cells(0, light), 1);
        }
        now += CommFrameLiveView::NewFrameMs;
        view.refreshLive();
        QCOMPARE(cells(0, light), 0);

        // Where a received row that appeared after sending started does not blink, it is pale yellow.
        now += 1000;
        CommFrame sent = frame(0x7E0); sent.setReceived(false);
        view.addSent(sent); view.refreshLive(); // sending starts
        now += 100;
        const qint64 newSince = now;
        receive(0x200);
        QCOMPARE(shownIds(view), QStringList({"100", "7E0", "200"}));
        QCOMPARE(cells(2, light), columns);
        now = newSince + on; // off: pale yellow, not its own colours
        QCOMPARE(cells(2, yellow), columns);
        now = newSince + 2 * on;
        QCOMPARE(cells(2, light), columns);
        now = newSince + 3 * on;
        QCOMPARE(cells(2, yellow), columns);
        QCOMPARE(cells(0, yellow), 0); // it was there before sending started
        now += 1000;
        receive(0x200); // a later frame: its Time light blue, the rest pale yellow
        QCOMPARE(background(2, time), light);
        QCOMPARE(cells(2, yellow), columns - 1);
        now += CommFrameLiveView::NewFrameMs;
        QCOMPARE(cells(2, yellow), columns);

        // An ID that had stopped and comes back appears anew: its row blinks twice again.
        now += CommFrameLiveView::MaxSilentMs + 1000;
        const qint64 back = now;
        receive(0x100);
        QCOMPARE(shownIds(view).first(), QStringLiteral("100")); // in its place
        QCOMPARE(cells(0, light), columns);
        now = back + on;
        QCOMPARE(cells(0, light), 0);
        now = back + 2 * on;
        QCOMPARE(cells(0, light), columns);
        now = back + 3 * on;
        QCOMPARE(cells(0, light), 0);

        // The blink starts at the refresh that shows a new ID, however long after its frame that is.
        now += 1000;
        model.addFrames(nullptr, {frame(0x300)});
        now += 2 * on; // the next UI Frame Refresh
        model.sendBulkRefresh();
        QCOMPARE(shownIds(view).last(), QStringLiteral("300"));
        const int last = view.rowCount() - 1;
        QCOMPARE(cells(last, light), columns); // its first "on" is not missed
        now += on;
        QCOMPARE(cells(last, light), 0);
        now += on;
        QCOMPARE(cells(last, light), columns);
        QVERIFY(timer->isActive());
        // The PC's clock set back ends the blinks, and with them the timer.
        now -= 3600 * 1000;
        QCOMPARE(cells(last, light), 0);
        QTRY_VERIFY(!timer->isActive());
    }

    // Issue #22 7786569171: the frames this program sent are rows of the live table too, in blue; they are
    // in no list. The model counts new frames for the GUI tick (takeNewFrameCount) apart from the table's
    // refresh (sendBulkRefresh), which has its own interval (issue #15 item 7).
    void liveViewShowsSentFrames() {
        CommFrameModel model; model.setInterpretMode(false);
        Utility::decimalMode = false; // a test before this one may have left it on
        CommFrameLiveView view; view.setSourceModel(&model);
        view.answerWindowMs = 5000; // whatever the settings say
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
        QCOMPARE(shownIds(view), QStringList({"7E0", "7E0", "7E8", "123", "123"})); // in the order they came
        const auto colour = [&](int row) { return view.index(row, int(Column::FrameId)).data(Qt::ForegroundRole).value<QColor>(); };
        QCOMPARE(colour(0), CommFrameModel::sentColor());
        QCOMPARE(colour(1), CommFrameModel::requestColor()); // another device's 7E0
        QCOMPARE(colour(2), CommFrameModel::answerColor()); // ours, or its (issue #23: "Rx ?")
        QCOMPARE(colour(4), CommFrameModel::sentColor());
        QCOMPARE(view.index(0, int(Column::Direction)).data().toString(), QStringLiteral("Tx"));
        QCOMPARE(view.index(1, int(Column::Direction)).data().toString(), QStringLiteral("Rx"));
        QCOMPARE(view.index(2, int(Column::Direction)).data().toString(), QStringLiteral("Rx ?"));
        QCOMPARE(view.index(4, int(Column::Direction)).data().toString(), QStringLiteral("Tx"));
        QCOMPARE(model.getListReference()->size(), 3);
        QCOMPARE(model.getFilteredListReference()->size(), 3);
        QCOMPARE(model.takeNewFrameCount(), 0);
        model.clearFrames();
        QCOMPARE(view.rowCount(), 0);
    }

    // Issue #23 7802501983: the rows of the frames this program sent can be hidden. Sending starts when this
    // program sends an ID it was not sending (new, or after it had stopped); a received ID that appears
    // after the latest start, or comes back after stopping, is new since sending: pale yellow where it is
    // not light blue (savvycan-cap#7), and "only new" shows those of the received rows only. A frame sent all the time does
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
        QCOMPARE(shownIds(view), QStringList({"100", "200", "123", "300"}));
        for (qint64 step : {3000, 2500}) {
            now += step;
            receive({0x100, 0x200, 0x300});
            send(0x123); // sent all the time: the start stays
        }
        QCOMPARE(view.sendingStartedMs(), started);
        // A frame just came: its Time cell is light blue, the rest of the new one is marked (savvycan-cap#7
        // 7836529139: before, the whole row was light blue for a second).
        const auto timeBackground = [&](int row) { return view.index(row, int(Column::TimeStamp)).data(Qt::BackgroundRole); };
        QCOMPARE(timeBackground(3).value<QColor>(), CommFrameLiveView::newFrameColor());
        QCOMPARE(background(3).value<QColor>(), CommFrameLiveView::newSinceSendingColor());
        now += CommFrameLiveView::NewFrameMs; // the light blue is gone; the new one stays marked
        QCOMPARE(timeBackground(3).value<QColor>(), CommFrameLiveView::newSinceSendingColor());
        QCOMPARE(background(3).value<QColor>(), CommFrameLiveView::newSinceSendingColor());
        QVERIFY(background(0).value<QColor>() != CommFrameLiveView::newSinceSendingColor());

        view.setShowSent(false);
        QCOMPARE(shownIds(view), QStringList({"100", "200", "300"}));
        view.setOnlyNewSinceSending(true);
        QCOMPARE(shownIds(view), QStringList({"300"}));
        view.setShowSent(true);
        QCOMPARE(shownIds(view), QStringList({"123", "300"}));

        // Another ID sent: sending starts again, and what came before it is no longer new.
        now += 100;
        send(0x456);
        QCOMPARE(view.sendingStartedMs(), now);
        QCOMPARE(shownIds(view), QStringList({"123", "456"}));
        now += 100;
        receive({0x500, 0x300});
        QCOMPARE(shownIds(view), QStringList({"123", "456", "500"}));
        // An ID sent again after it had stopped starts sending too; a received one coming back is new.
        now += CommFrameLiveView::MaxSilentMs + 1000;
        send(0x123);
        QCOMPARE(view.sendingStartedMs(), now);
        QCOMPARE(shownIds(view), QStringList({"123", "456"}));
        now += 100;
        receive({0x300});
        QCOMPARE(shownIds(view), QStringList({"123", "300", "456"})); // its row keeps its place

        model.clearFrames();
        QCOMPARE(view.sendingStartedMs(), qint64(0));
        receive({0x100});
        QCOMPARE(view.rowCount(), 0); // still only new: nothing was sent since the list was cleared
        view.setOnlyNewSinceSending(false);
        QCOMPARE(shownIds(view), QStringList({"100"}));
    }

    // Issue #23 7803210799: whom a diagnostic answer answers. Orange only for an answer that fits a
    // request (or flow control) this program sent within the response window; "Rx ?" when another
    // device asked the same ECU in that time; otherwise it looks like any frame (black where its row is light
    // blue, savvycan-cap#7). A consecutive frame goes on with its answer; "response pending" starts the window again.
    // The second window's view lists only the IDs this program sends.
    void liveViewTellsWhoseAnswer() {
        CommFrameModel model; model.setInterpretMode(false);
        Utility::decimalMode = false; // a test before this one may have left it on
        CommFrameLiveView view; view.setSourceModel(&model);
        view.answerWindowMs = 150;
        qint64 now = 1000000; view.nowMs = [&now] { return now; };
        const auto receive = [&](quint32 id, const char *hex = "0102") {
            CommFrame f = frame(id); f.setExtendedFrameFormat(id > 0x7FF); f.setPayload(QByteArray::fromHex(hex));
            model.addFrames(nullptr, {f}); model.sendBulkRefresh();
        };
        const auto send = [&](quint32 id) {
            CommFrame f = frame(id); f.setExtendedFrameFormat(id > 0x7FF); f.setReceived(false);
            view.addSent(f); view.refreshLive();
        };
        const auto rowOf = [&](quint32 id) {
            for (int r = 0; r < view.rowCount(); ++r)
                if (view.index(r, int(Column::FrameId)).data().toString().endsWith(QString::number(id, 16), Qt::CaseInsensitive)
                    && view.index(r, int(Column::Direction)).data().toString() != QStringLiteral("Tx")) return r;
            return -1;
        };
        const auto cell = [&](quint32 id, Column column, int role) { return view.index(rowOf(id), int(column)).data(role); };
        const auto colour = [&](quint32 id) { return cell(id, Column::FrameId, Qt::ForegroundRole).value<QColor>(); };
        const auto dir = [&](quint32 id) { return cell(id, Column::Direction, Qt::DisplayRole).toString(); };
        const auto tip = [&](quint32 id) { return cell(id, Column::FrameId, Qt::ToolTipRole).toString(); };
        const QColor orange = CommFrameModel::answerColor();
        // What any frame of another device shows: black where its row is light blue (a new ID blinks,
        // savvycan-cap#7 7836529139), else the window's text colour.
        const auto plain = [&](quint32 id) {
            return cell(id, Column::FrameId, Qt::BackgroundRole).value<QColor>() == CommFrameLiveView::newFrameColor()
                ? QColor(Qt::black) : QApplication::palette().color(QPalette::WindowText);
        };
        const QString theirs = QStringLiteral("another device's request"), ours = QStringLiteral("request this program sent");

        receive(0x7E8); // no request at all
        QCOMPARE(colour(0x7E8), plain(0x7E8));
        QCOMPARE(dir(0x7E8), QStringLiteral("Rx"));
        QVERIFY(tip(0x7E8).contains(theirs));

        send(0x7E0); now += 50; receive(0x7E8); // ours
        QCOMPARE(colour(0x7E8), orange);
        QCOMPARE(dir(0x7E8), QStringLiteral("Rx"));
        QVERIFY(tip(0x7E8).contains(ours) && !tip(0x7E8).contains(QStringLiteral("may be")));
        now += 50; receive(0x7E9); // another ECU's answer does not fit 7E0
        QCOMPARE(colour(0x7E9), plain(0x7E9));
        QVERIFY(tip(0x7E9).contains(theirs));
        now += 200; receive(0x7E8); // past the window
        QCOMPARE(colour(0x7E8), plain(0x7E8));
        QVERIFY(tip(0x7E8).contains(theirs));

        send(0x7DF); now += 10; receive(0x7E0); now += 10; receive(0x7E8); // another device asked ECU 7E0 too
        QCOMPARE(colour(0x7E8), orange);
        QCOMPARE(dir(0x7E8), QStringLiteral("Rx ?"));
        QVERIFY(tip(0x7E8).contains(QStringLiteral("may be its answer too")));
        now += 1000; send(0x7DF); now += 10; receive(0x7E8); // theirs is out of the window now
        QCOMPARE(dir(0x7E8), QStringLiteral("Rx"));
        QCOMPARE(colour(0x7E8), orange);

        now += 1000; send(0x7E0); now += 100; receive(0x7E8, "037F2278"); // response pending
        QCOMPARE(colour(0x7E8), orange);
        now += 140; receive(0x7E8, "0462F190"); // 240 ms after the request, 140 after the pending
        QCOMPARE(colour(0x7E8), orange);
        now += 140; receive(0x7E8, "0462F190"); // no pending this time
        QCOMPARE(colour(0x7E8), plain(0x7E8));

        now += 1000; send(0x7E0); now += 10; receive(0x7E8, "1014620102030405"); // a first frame
        QCOMPARE(colour(0x7E8), orange);
        now += 200; receive(0x7E8, "2106070809101112"); // consecutive: still the same answer
        QCOMPARE(colour(0x7E8), orange);
        now += 10; receive(0x7E8, "0262F1"); // a new single frame past the window
        QCOMPARE(colour(0x7E8), plain(0x7E8));

        // 29-bit: our flow control to ECU 10 counts as a request; ECU 11's answer to us does not fit it.
        now += 1000; send(0x18DA10F1); now += 5;
        receive(0x18DAF110, "21"); receive(0x18DAF111, "21");
        QCOMPARE(colour(0x18DAF110), orange);
        QCOMPARE(colour(0x18DAF111), plain(0x18DAF111));

        // The second window: only the IDs this program sends.
        CommFrameLiveView sent; sent.setOnlySent(true); sent.nowMs = view.nowMs; sent.setSourceModel(&model);
        CommFrame again = frame(0x7E0); again.setReceived(false); sent.addSent(again); sent.refreshLive();
        receive(0x7E8); receive(0x123);
        QCOMPARE(shownIds(sent), QStringList({"7E0"}));
        QCOMPARE(sent.index(0, int(Column::Direction)).data().toString(), QStringLiteral("Tx"));

        // Cleared: the requests are forgotten.
        send(0x7E0);
        model.clearFrames();
        receive(0x7E8);
        QCOMPARE(colour(0x7E8), plain(0x7E8));
        QVERIFY(tip(0x7E8).contains(theirs));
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
    // savvycan-cap#7 (maintainer 22:48): the update check compares the latest release's tag with the
    // version in the title.
    void updateVersionCompare() {
        using namespace AppUpdate;
        QCOMPARE(parseVersion("V242.277").base, 242); QCOMPARE(parseVersion("V242.277").number, 277);
        QCOMPARE(parseVersion("installer-V242.277").base, 242); QCOMPARE(parseVersion("installer-V242.277").number, 277);
        for (const char* other : {"V242.local", "installer-9d1d89f", "", "V242", "V242.277 (4f60e7d)", "installer-V242.277x",
                                  "v242.277", "V242.-1", "release-V242.277", "V242.1234567890"})
            QVERIFY2(!parseVersion(other).valid(), other);
        QVERIFY(isNewer(parseVersion("V242.278"), parseVersion("V242.277")));
        QVERIFY(!isNewer(parseVersion("V242.277"), parseVersion("V242.277")));
        QVERIFY(!isNewer(parseVersion("V242.276"), parseVersion("V242.277")));
        QVERIFY(isNewer(parseVersion("V242.1000"), parseVersion("V242.999"))); // numbers, not text
        QVERIFY(isNewer(parseVersion("V243.1"), parseVersion("V242.277")));    // a later SavvyCAN VERSION
        QVERIFY(!isNewer(parseVersion("V241.999"), parseVersion("V242.1")));
        QVERIFY(!isNewer(parseVersion("V242.278"), parseVersion("V242.local"))); // a local build: no number
        QVERIFY(!isNewer(parseVersion("installer-9d1d89f"), parseVersion("V242.1")));
        // This program's version is the one in the title; only a CI build has a number to compare.
        QVERIFY2(BlueV8Build::windowTitle().startsWith("BlueV8 SavvyCAN " + BlueV8Build::version() + ' '),
                 qPrintable(BlueV8Build::windowTitle()));
        QCOMPARE(parseVersion(BlueV8Build::version()).valid(), !qEnvironmentVariable("GITHUB_RUN_NUMBER").isEmpty());
    }
    void updateReleaseReply_data() {
        QTest::addColumn<QByteArray>("json");
        QTest::addColumn<bool>("valid");
        // The fields GitHub returned for GET /repos/amzzoo/SavvyCAN-BlueV8/releases/latest on 2026-12-18.
        const QString tag = "installer-V242.277", url = "https://github.com/amzzoo/SavvyCAN-BlueV8/releases/download/installer-V242.277/BlueV8-Setup-x64.exe";
        const QString digest = "sha256:bb82a21a0ee073a030e089af97ebaf4fe274e34b81f74ef1a949b41958e2ed8c";
        QTest::newRow("github") << releaseJson(tag, url, digest) << true;
        QTest::newRow("upper-case-digest") << releaseJson(tag, url, digest.toUpper().replace("SHA256:", "sha256:")) << true;
        QTest::newRow("tag-is-a-commit") << releaseJson("installer-9d1d89f", url, digest) << false;
        QTest::newRow("no-digest") << releaseJson(tag, url, QString()) << false;
        QTest::newRow("other-hash") << releaseJson(tag, url, "md5:" + QString(32, 'a')) << false;
        QTest::newRow("short-digest") << releaseJson(tag, url, "sha256:bb82a21a") << false;
        QTest::newRow("other-asset") << releaseJson(tag, url, digest, "BlueV8-Setup-arm64.exe") << false;
        QTest::newRow("no-url") << releaseJson(tag, QString(), digest) << false;
        QTest::newRow("not-a-web-url") << releaseJson(tag, "file:///C:/BlueV8-Setup-x64.exe", digest) << false;
        // Review L1: https only; plain http is refused unless it is from this PC (the tests' server).
        QTest::newRow("http") << releaseJson(tag, QString(url).replace("https://", "http://"), digest) << false;
        QTest::newRow("http-lookalike") << releaseJson(tag, "http://localhost.example.com/BlueV8-Setup-x64.exe", digest) << false;
        QTest::newRow("http-other-local-address") << releaseJson(tag, "http://127.0.0.2/BlueV8-Setup-x64.exe", digest) << false;
        QTest::newRow("rate-limited") << QByteArray(R"({"message":"API rate limit exceeded"})") << false;
        QTest::newRow("not-json") << QByteArray("<html>proxy login</html>") << false;
        QTest::newRow("empty") << QByteArray() << false;
    }
    void updateReleaseReply() {
        QFETCH(QByteArray, json);
        QFETCH(bool, valid);
        AppUpdate::Release release;
        QCOMPARE(AppUpdate::parseRelease(json, &release), valid);
        if (!valid) return;
        QCOMPARE(release.version, QString("V242.277"));
        QCOMPARE(release.parsed.number, 277);
        QCOMPARE(release.installerUrl.toString(), QString("https://github.com/amzzoo/SavvyCAN-BlueV8/releases/download/installer-V242.277/BlueV8-Setup-x64.exe"));
        QCOMPARE(release.sha256, QByteArray("bb82a21a0ee073a030e089af97ebaf4fe274e34b81f74ef1a949b41958e2ed8c"));
    }
    // Review L1: plain http only from this PC (127.0.0.1, localhost), as the tests' server serves it.
    void updateReleaseLocalHttp() {
        const QString digest = "sha256:" + QString(64, 'a');
        for (const QString url : {"http://127.0.0.1:8080/BlueV8-Setup-x64.exe", "http://localhost:8080/BlueV8-Setup-x64.exe"}) {
            AppUpdate::Release release;
            QVERIFY2(AppUpdate::parseRelease(releaseJson("installer-V242.277", url, digest), &release), qPrintable(url));
            QCOMPARE(release.installerUrl, QUrl(url));
        }
    }
    void updateInstallerDigest() {
        QTemporaryDir dir;
        const QString path = dir.filePath("BlueV8-Setup-x64.exe");
        QFile file(path); QVERIFY(file.open(QIODevice::WriteOnly)); file.write("installer bytes"); file.close();
        const QByteArray sha = QCryptographicHash::hash("installer bytes", QCryptographicHash::Sha256).toHex();
        QCOMPARE(AppUpdate::checkSha256(path, sha), QString());
        QCOMPARE(AppUpdate::checkSha256(path, sha.toUpper()), QString());
        const QString other = AppUpdate::checkSha256(path, QByteArray(64, '0'));
        QVERIFY2(other.contains(QString::fromLatin1(sha)) && other.contains(QString(64, '0')), qPrintable(other));
        QVERIFY(!AppUpdate::checkSha256(dir.filePath("missing.exe"), sha).isEmpty());
        // Review L2: checked again just before it starts. A match is kept; one changed since is
        // removed and not started, with the reason; when it cannot be removed either, that is said too.
        QCOMPARE(AppUpdate::checkBeforeStart(path, sha), QString());
        QVERIFY(QFile::exists(path));
        QVERIFY(file.open(QIODevice::Append)); file.write("!"); file.close();
        const QString changed = AppUpdate::checkBeforeStart(path, sha);
        QVERIFY2(changed.contains("SHA-256") && !changed.contains("could not be removed"), qPrintable(changed));
        QVERIFY(!QFile::exists(path));
        QVERIFY(!AppUpdate::checkBeforeStart(path, sha).isEmpty()); // gone: not started either
#ifdef Q_OS_WIN
        QVERIFY(file.open(QIODevice::WriteOnly)); file.write("changed bytes"); file.close();
        QVERIFY(QFile::setPermissions(path, QFileDevice::ReadOwner | QFileDevice::ReadUser)); // read-only: Windows refuses to delete it
        const auto writable = qScopeGuard([&] { QFile::setPermissions(path, QFileDevice::ReadOwner | QFileDevice::WriteOwner); });
        const QString stuck = AppUpdate::checkBeforeStart(path, sha);
        QVERIFY2(stuck.contains("SHA-256") && stuck.contains("could not be removed") && stuck.contains("do not start"), qPrintable(stuck));
        QVERIFY(QFile::exists(path));
#endif
    }
    // The check shows something only for a newer installer; any other reply, or none, shows nothing.
    void updateCheckOffersOnlyNewer() {
        LocalHttp http;
        const QByteArray sha = QByteArray(64, 'a');
        const auto reply = [&](const QString& tag) { return releaseJson(tag, http.url("/installer.exe"), "sha256:" + QString::fromLatin1(sha)); };
        QTcpServer closed; QVERIFY(closed.listen(QHostAddress::LocalHost)); const quint16 closedPort = closed.serverPort(); closed.close();
        struct Case { const char* name; int status; QByteArray body; QString url; bool offered; };
        const QList<Case> cases{
            {"newer", 200, reply("installer-V242.278"), http.url("/latest"), true},
            {"same", 200, reply("installer-V242.277"), http.url("/latest"), false},
            {"older", 200, reply("installer-V242.276"), http.url("/latest"), false},
            {"commit-tag", 200, reply("installer-9d1d89f"), http.url("/latest"), false},
            {"not-found", 404, reply("installer-V242.278"), http.url("/latest"), false},
            {"rate-limited", 403, R"({"message":"API rate limit exceeded"})", http.url("/latest"), false},
            {"garbage", 200, "\x01\x02 not json", http.url("/latest"), false},
            {"unreachable", 200, {}, QString("http://127.0.0.1:%1/latest").arg(closedPort), false},
        };
        for (const Case& c : cases) {
            http.answers["/latest"] = {c.status, c.body};
            AppUpdater updater(AppUpdate::parseVersion("V242.277"));
            int offered = 0;
            connect(&updater, &AppUpdater::newerVersion, this, [&] { ++offered; });
            updater.check(QUrl(c.url));
            // the reply has ended; generous: a refused connection can take seconds on Windows (QTRY ends early)
            QTRY_VERIFY2_WITH_TIMEOUT(updater.findChildren<QNetworkReply*>().isEmpty(), c.name, 30000);
            QCoreApplication::processEvents();
            QVERIFY2(offered == (c.offered ? 1 : 0), c.name);
            if (c.offered) {
                QCOMPARE(updater.release().version, QString("V242.278"));
                QCOMPARE(updater.release().installerUrl, QUrl(http.url("/installer.exe")));
                QCOMPARE(updater.release().sha256, sha);
            }
        }
        // A local build has no number to compare: it does not ask.
        http.answers["/latest"] = {200, reply("installer-V242.278")};
        const int before = http.requests;
        AppUpdater local(AppUpdate::parseVersion("V242.local"));
        int offered = 0;
        connect(&local, &AppUpdater::newerVersion, this, [&] { ++offered; });
        local.check(QUrl(http.url("/latest")));
        QVERIFY(local.findChildren<QNetworkReply*>().isEmpty());
        QTest::qWait(100);
        QCOMPARE(http.requests, before); QCOMPARE(offered, 0);
    }
    // Download: only a file with GitHub's SHA-256 is kept and reported; anything else is a failure
    // with its reason and leaves no file.
    void updateDownloadChecksDigest() {
        LocalHttp http;
        const QByteArray installer = QByteArray("MZ BlueV8 test installer ").repeated(8000); // ~200 KB
        const QByteArray sha = QCryptographicHash::hash(installer, QCryptographicHash::Sha256).toHex();
        http.answers["/installer.exe"] = {200, installer};
        http.answers["/changed.exe"] = {200, installer.left(installer.size() - 1) + 'x'};
        QTemporaryDir dir;
        const QString path = dir.filePath("BlueV8-update/BlueV8-Setup-x64.exe");
        struct Case { const char* name; QString file; QString target; QString reason; };
        QFile blocker(dir.filePath("not-a-folder")); QVERIFY(blocker.open(QIODevice::WriteOnly)); blocker.close();
        const QList<Case> cases{
            {"verified", "/installer.exe", path, QString()},
            {"changed", "/changed.exe", path, "SHA-256"},
            {"not-found", "/missing.exe", path, "download failed"},
            {"cannot-write", "/installer.exe", dir.filePath("not-a-folder/BlueV8-Setup-x64.exe"), "Cannot write"},
        };
        for (const Case& c : cases) {
            QFile::remove(path);
            http.answers["/latest"] = {200, releaseJson("installer-V242.278", http.url(c.file), "sha256:" + QString::fromLatin1(sha))};
            AppUpdater updater(AppUpdate::parseVersion("V242.277"));
            bool offered = false;
            connect(&updater, &AppUpdater::newerVersion, this, [&] { offered = true; });
            updater.check(QUrl(http.url("/latest")));
            QTRY_VERIFY2_WITH_TIMEOUT(offered, c.name, 5000);
            QString done, failed; qint64 total = 0;
            connect(&updater, &AppUpdater::downloaded, this, [&](const QString& p) { done = p; });
            connect(&updater, &AppUpdater::downloadFailed, this, [&](const QString& r) { failed = r; });
            connect(&updater, &AppUpdater::downloadProgress, this, [&](qint64, qint64 t) { total = t; });
            updater.download(c.target);
            QTRY_VERIFY2_WITH_TIMEOUT(!done.isEmpty() || !failed.isEmpty(), c.name, 5000);
            if (c.reason.isEmpty()) {
                QVERIFY2(failed.isEmpty(), qPrintable(failed));
                QCOMPARE(done, c.target);
                QCOMPARE(total, qint64(installer.size()));
                QFile got(c.target); QVERIFY(got.open(QIODevice::ReadOnly)); QCOMPARE(got.readAll(), installer);
            } else {
                QVERIFY2(done.isEmpty(), c.name);
                QVERIFY2(failed.contains(c.reason), qPrintable(failed));
                QVERIFY2(!QFile::exists(c.target), c.name);
            }
            // Nothing else is left in the download folder (no partial or temporary file).
            const QStringList left = QDir(QFileInfo(path).absolutePath()).entryList(QDir::Files);
            QVERIFY2(left == (c.reason.isEmpty() ? QStringList{"BlueV8-Setup-x64.exe"} : QStringList{}), qPrintable(left.join(',')));
        }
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
