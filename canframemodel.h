#ifndef COMMFRAMEMODEL_H
#define COMMFRAMEMODEL_H

#include <QAbstractProxyModel>
#include <QAbstractTableModel>
#include <QColor>
#include <QHash>
#include <QStyledItemDelegate>
#include <QTimer>
#include <QList>
#include <QVector>
#include <QDebug>
#include <QMutex>
#include <algorithm>
#include <functional>
#include "can_structs.h"
#include "dbc/dbchandler.h"
#include "connections/canconnection.h"
#include "utility.h"

enum class Column {
    TimeStamp = 0, ///< The timestamp when the frame was transmitted or received
    FrameId   = 1, ///< The frames CAN identifier (Standard: 11 or Extended: 29 bit)
    Type      = 2, ///< Type of packet (CAN, RemoteReq, Err, CANFD, LIN, FlexRay) + X if extended (CAN/FD)
    FrameCount= 3, ///< Number of frames of this ID that have come in (only when in overwrite mode)
    Direction = 4, ///< Whether the frame was transmitted or received
    Bus       = 5, ///< The bus where the frame was transmitted or received
    Length    = 6, ///< The frames payload data length
    ASCII     = 7, ///< The payload interpreted as ASCII characters
    Data      = 8, ///< The frames payload data
    DataDec   = 9,
    NUM_COLUMN
};

class CommFrameModel: public QAbstractTableModel
{
    Q_OBJECT

public:
    CommFrameModel(QObject *parent = 0);
    virtual ~CommFrameModel();

    int rowCount(const QModelIndex &parent = QModelIndex()) const;
    QVariant data(const QModelIndex &index, int role) const;
    // The same for a frame that need not be in the list: what its cell shows in this row of the table.
    QVariant frameData(const CommFrame &frame, int row, Column column, int role) const;
    QVariant headerData(int section, Qt::Orientation orientation,
                        int role = Qt::DisplayRole) const;
    int columnCount(const QModelIndex &) const;
    int totalFrameCount();

    void sendRefresh();
    void sendRefresh(int);
    int  sendBulkRefresh();
    // Issue #15 item 7: frames added since the previous call, for the main window's GUI tick
    // (framesUpdated); sendBulkRefresh refreshes the table on its own interval (UI Frame Refresh).
    int  takeNewFrameCount();
    void clearFrames();
    void setInterpretMode(bool);
    bool getInterpretMode();
    void setOverwriteMode(bool);
    void setHexMode(bool);
    void setUseColorsByCanId(bool);
    void setHexAndDecMode(bool);
    void setClearMode(bool mode);
    void setTimeStyle(TimeStyle newStyle);
    void setIgnoreDBCColors(bool mode);
    void setFilterState(unsigned int ID, bool state);
    void setFilterStatesBatch(const QList<QPair<int,bool>> &updates);
    void setBusFilterState(unsigned int BusID, bool state);
    void setDirFilterState(int dir, bool state);
    void setLengthFilterState(int length, bool state);
    void setAllFilters(bool state);
    void setChangingOnly(bool state);
    bool getChangingOnly() const;
    void setTimeFormat(QString);
    void setBytesPerLine(int bpl);
    void loadFilterFile(QString filename);
    void saveFilterFile(QString filename);
    void setSearchFilter(const QString &text);
    void normalizeTiming();
    void recalcOverwrite();
    bool needsFilterRefresh();
    void insertFrames(const QVector<CommFrame> &newFrames);
    void sortByColumn(int column);
    int getIndexFromTimeID(unsigned int ID, double timestamp);
    const QVector<CommFrame> *getListReference() const; //thou shalt not modify these frames externally!
    const QVector<CommFrame> *getFilteredListReference() const; //Thus saith the Lord, NO.
    const QMap<int, bool> *getFiltersReference() const; //this neither
    const QMap<int, bool> *getBusFiltersReference() const; //this neither
    const QMap<int, bool> *getDirFiltersReference() const;
    const QMap<int, bool> *getLengthFiltersReference() const;
    // unseen: what an ID or bus no listed frame had (so it has no filter yet) is taken for.
    bool passesFrameFilters(const CommFrame &frame, bool unseen = false) const;

    // Issue #4 7552123787 item 6: the text colour of a frame in the table. Error, remote-request
    // and invalid frames (PCAN status frames are shown as error frames) grey; the rest as before (DBC
    // or default colour), but for CAN frames with a diagnostic ID (bus_protocols/diagnosticids.h).
    // Issue #22 7786569171: those by who sent them, where all were red: sent by this program blue, an
    // ECU's answer orange, and red only for a request received, which another device on the bus sent.
    enum class FrameKind { Normal, DiagnosticSent, DiagnosticAnswer, DiagnosticRequest, Unusual };
    static FrameKind frameKind(const CommFrame &frame);
    static bool isDiagnostic(FrameKind kind) { return kind != FrameKind::Normal && kind != FrameKind::Unusual; }
    static QColor unusualColor() { return QColor(0x80, 0x80, 0x80); }
    static QColor sentColor() { return QColor(0x15, 0x65, 0xc0); }
    static QColor answerColor() { return QColor(0xd3, 0x54, 0x00); }
    static QColor requestColor() { return QColor(0xc0, 0x00, 0x20); }
    // Whether the list holds frames received from connections (addFrames) since the last clearFrames
    // or insertFrames (a loaded file); the main window's table then shows them by ID (CommFrameLiveView)
    // unless overwrite mode is on.
    bool holdsLiveFrames() const { return liveFrames; }
    bool overwrites() const { return overwriteDups; }

    // Issue #15 (7559491139): the most frames the list keeps (the oldest go first): Main/MaximumFrames,
    // or a smaller count when this PC could not reserve room for that many at start (see the constructor).
    qsizetype maximumFrames() const { return qsizetype(preallocSize); }
    // Issue #15: reserves room for n frames in an empty list. Returns false, the list left empty without
    // room, when this PC cannot: QList::reserve throws std::bad_alloc in some builds and in Qt 6.8 leaves
    // the list without capacity (and would crash copying frames already in the list, hence empty lists only).
    static bool reserveFrames(QVector<CommFrame> &list, qsizetype n);
    // Test seam (issue #15): when set, reserveFrames asks it whether room for n frames could be reserved
    // instead of reserving any.
    static inline std::function<bool(qsizetype n)> reserveForTest;

public slots:
    void addFrame(const CommFrame&, bool);
    void addFrames(const CANConnection*, const QVector<CommFrame>&);

signals:
    void updatedFiltersList();
    void framesAdded(int count); // addFrames: the newest count frames of getListReference()

private:
    void qSortCommFrameAsc(QVector<CommFrame>* frames, Column column, int lowerBound, int upperBound);
    void qSortCommFrameDesc(QVector<CommFrame>* frames, Column column, int lowerBound, int upperBound);
    uint64_t getCommFrameVal(QVector<CommFrame> *frames, int row, Column col);
    quint64 changingKey(const CommFrame &frame) const;
    bool any_filters_are_configured(void);
    bool any_busfilters_are_configured(void);
    bool any_dirfilters_are_configured(void);
    bool any_lengthfilters_are_configured(void);
    void reserveAgain(QVector<CommFrame> &list); // after clear(): reserveFrames(list, reserveSize), a warning if it cannot

    QVector<CommFrame> frames;
    QVector<CommFrame> filteredFrames;
    QMap<int, bool> filters;
    QMap<int, bool> busFilters;
    QMap<int, bool> dirFilters;
    QMap<int, bool> lengthFilters;
    DBCHandler *dbcHandler;
    QMutex mutex;
    bool interpretFrames; //should we use the dbcHandler?
    bool overwriteDups; //should we display all frames or only the newest for each ID?
    bool filtersPersistDuringClear;
    QString timeFormat;
    TimeStyle timeStyle;
    bool useHexMode;
    bool useColorsByCanId;
    bool useHexAndDecMode;
    bool changingOnly;
    QHash<quint64, QByteArray> lastSeenData;
    bool needFilterRefresh;
    bool ignoreDBCColors;
    int64_t timeOffset;
    int lastUpdateNumFrames;
    int newFrameCount = 0; // see takeNewFrameCount
    uint32_t preallocSize; // the most frames the list keeps (maximumFrames())
    qsizetype reserveSize = 0; // issue #15: the room reserved at start: preallocSize, or 0 when none could be
    bool sortDirAsc;
    int bytesPerLine;
    QString m_searchFilter;
    bool liveFrames = false; // see holdsLiveFrames()
};

// BlueV8 issue #4 7552123787 item 6; issue #22 7786569171, 7786588058; Claude Code. The main window's
// frame table. While its CommFrameModel holds live frames (holdsLiveFrames, not overwrite mode) it has
// one row for each ID (by format, type, bus and direction) with its newest frame, changed in place:
// nothing scrolls. Where the newest 50 frames were shown, each refresh replaced all of them.
// - Rows in the order their IDs first appeared, the first on top (issue #23 7803391034); a new ID comes
//   in at the bottom, and every row keeps its place. Colours tell the diagnostic frames apart.
// - Time: when the ID first and last appeared, by the PC's clock. One that had stopped and comes back
//   appears anew, in its place. Stopped: faded.
// - Light blue (savvycan-cap#7 7836529139): an ID that appears (or comes back) blinks its row twice;
//   each later frame blinks only its Time cell. It was the whole row for a second after every frame,
//   and before that yellow for 5 s after the ID appeared.
// - Frames this program sends are rows too (addSent: the driver's echo, so on the bus), for this table
//   only: they are in no list, file or log, as before.
// Otherwise (a loaded file, overwrite mode) it shows every row of the model. The model and the lists it
// hands out (saving, graphs, flow view, search, sender, scripts, diagnostics, replay) keep every frame.
class CommFrameLiveView : public QAbstractProxyModel
{
    Q_OBJECT

public:
    explicit CommFrameLiveView(QObject *parent = nullptr);
    void setSourceModel(QAbstractItemModel *source) override; // a CommFrameModel
    QModelIndex index(int row, int column, const QModelIndex &parent = QModelIndex()) const override;
    QModelIndex parent(const QModelIndex &) const override { return QModelIndex(); }
    int rowCount(const QModelIndex &parent = QModelIndex()) const override;
    int columnCount(const QModelIndex &parent = QModelIndex()) const override;
    // Live, a row is no row of the model (frameAt has its frame), but a model's row has the row of its ID.
    QModelIndex mapToSource(const QModelIndex &proxyIndex) const override;
    QModelIndex mapFromSource(const QModelIndex &sourceIndex) const override;
    QVariant data(const QModelIndex &index, int role = Qt::DisplayRole) const override;
    Qt::ItemFlags flags(const QModelIndex &index) const override;
    QVariant headerData(int section, Qt::Orientation orientation, int role = Qt::DisplayRole) const override;

    bool isLive() const { return mLive; }
    const CommFrame *frameAt(const QModelIndex &index) const; // null when there is none
    void addSent(const CommFrame &frame); // a frame this program sent, confirmed on the bus
    // Every UI Frame Refresh: the rows as they are now (new frames, and what only time changes).
    void refreshLive();

    // savvycan-cap#7 7836529139 ("第一次id出现，就蓝色快速闪2下，如果后续报文 就时间那个field背景蓝色闪一下"): an ID
    // that appears, or comes back after stopping, blinks its row light blue twice: on, off, on, each
    // AppearBlinkMs, then its own colours. A later frame makes only its Time cell light blue for
    // NewFrameMs (an ID whose frames come faster stays blue there). Each blink starts at the refresh
    // that shows what came (UI Frame Refresh), so none is missed however long that is. Between refreshes
    // a timer looks every BlinkTickMs, only while something blinks, and repaints the cells whose blue
    // went on or off.
    static constexpr int AppearBlinkMs = 200, NewFrameMs = 300, BlinkTickMs = 50;
    // No frame for this long: the ID has stopped (faded; its next frame appears anew). One sent rarely
    // is given 3 of its last periods, up to the maximum, or it would go off and on all the time.
    static constexpr int SilentMs = 5000, MaxSilentMs = 30000;
    // A byte is marked for ChangedMs when it changes after it had stayed the same for StillMs. One that
    // changes all the time (a counter, a checksum) is not: on a busy bus every row would be coloured
    // (issue #22 7786779476).
    static constexpr int ChangedMs = 2000, StillMs = 3000;
    static constexpr int ChangedBytesRole = Qt::UserRole + 1; // Data column: QBitArray, the bytes marked
    // Light enough that every text colour (blue, orange, red, black) reads at least as well as on the
    // yellow it replaces.
    static QColor newFrameColor() { return QColor(0xe3, 0xf2, 0xfd); }
    // Issue #23 7802501983: the rows of frames this program sent can be hidden (shown at first). Sending
    // starts when this program sends an ID it was not sending (new, or stopped); a received ID that
    // appeared after the latest start (or came back after stopping) is new since sending: pale yellow
    // where it is not light blue, and "only new" hides the received rows that are not.
    void setShowSent(bool show);
    void setOnlyNewSinceSending(bool only);
    qint64 sendingStartedMs() const { return mSendStartMs; } // 0: nothing sent since the list was cleared
    static QColor newSinceSendingColor() { return QColor(0xff, 0xf9, 0xc4); }
    // Issue #23 7803210799: the second window lists only the rows of the frames this program sends.
    void setOnlySent(bool only);
    // Issue #23 7803210799: whom a received diagnostic answer answers, by its ID (DiagnosticIds::
    // answerIdFits) and time: Ours, it fits a request (or flow control) this program sent within
    // the response window; Shared, it also fits another device's request in that time (the ECU
    // answers once, so whose it is cannot be told); Others, it fits none of ours. Ours and Shared
    // are orange (Shared in italics); Others look like any frame of another device.
    enum class Answer { None, Ours, Shared, Others };
    int answerWindowMs = 0; // the ISO-TP response window (Send and diagnostics settings), read when the list is cleared
    std::function<qint64()> nowMs; // tests: instead of the PC's clock (ms since 1970)

private:
    // savvycan-cap#7 7836529139: what is light blue at a time: the whole row, its Time cell, or nothing.
    enum Blink { NotBlue = 0, RowBlue = 1, TimeBlue = 2 };
    struct Row
    {
        CommFrame frame;
        qint64 firstMs = 0, lastMs = 0, gapMs = 0;
        // Per byte: when it last changed (at first, when the ID appeared), and when it was marked (0: not).
        QList<qint64> changedMs, markedMs;
        Answer answer = Answer::None; // a received diagnostic answer: whom its latest frame answers
        // savvycan-cap#7 7836529139: when the row's blink began and when its Time cell's did (0: never),
        // at a refresh; lastMs at the latest refresh; whether the ID appeared (or came back) since then;
        // and its blue (blinkOf) as the table was last told.
        qint64 blinkMs = 0, timeBlinkMs = 0, shownMs = 0;
        bool appeared = true;
        int painted = NotBlue;
        bool stopped(qint64 at) const { return at - lastMs > std::clamp<qint64>(3 * gapMs, SilentMs, MaxSilentMs); }
    };
    bool newSinceSending(const Row &row) const { return mSendStartMs && row.frame.isReceived() && row.firstMs >= mSendStartMs; }
    static quint64 keyOf(const CommFrame &frame);
    qint64 now() const;
    void take(const CommFrame &frame, qint64 at);
    QList<quint64> shown(); // the keys of the rows the filters let through, in order; puts new IDs in theirs
    void sourceChanged();   // after a reset of the model
    // While the row blinks, that is all it shows. A clock set back ends a blink.
    static int blinkOf(const Row &row, qint64 at);
    static bool blinking(const Row &row, qint64 at); // its blue will still go on or off
    void startBlinks();                              // at a refresh: the blinks of what came since the last
    void blinkTick();                                // the timer: repaints the cells whose blue changed
    const CommFrameModel *frames() const { return qobject_cast<const CommFrameModel *>(sourceModel()); }

    Answer answerOf(quint32 id, qint64 at) const;

    bool mLive = false;
    bool mShowSent = true, mOnlyNew = false, mOnlySent = false;
    qint64 mSendStartMs = 0;
    // Issue #23: when each diagnostic request ID was last sent by this program, and by another device.
    QHash<quint32, qint64> mOurRequests, mTheirRequests;
    QHash<quint64, Row> mIds;     // every ID since the list was cleared, filtered out or not
    QList<quint64> mNew;          // of those, not in an order yet
    QList<quint64> mOrder;        // the order they first appeared in
    QList<quint64> mRows;         // the table's rows
    QTimer *mBlinkTimer;          // savvycan-cap#7 7836529139: runs only while something blinks
};

// Paints the marks of the bytes that changed (ChangedBytesRole) in the Data column.
class ChangedBytesDelegate : public QStyledItemDelegate
{
    Q_OBJECT
public:
    using QStyledItemDelegate::QStyledItemDelegate;
    void paint(QPainter *painter, const QStyleOptionViewItem &option, const QModelIndex &index) const override;
};


#endif // CommFrameMODEL_H

