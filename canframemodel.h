#ifndef COMMFRAMEMODEL_H
#define COMMFRAMEMODEL_H

#include <QAbstractProxyModel>
#include <QAbstractTableModel>
#include <QColor>
#include <QList>
#include <QVector>
#include <QDebug>
#include <QMutex>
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
    bool passesFrameFilters(const CommFrame &frame);

    // Issue #4 7552123787 item 6: the text colour of a frame in the table. Error, remote-request
    // and invalid frames (PCAN status frames are shown as error frames) grey; CAN frames with a
    // diagnostic ID (bus_protocols/diagnosticids.h) red; the rest as before (DBC or default colour).
    enum class FrameKind { Normal, Diagnostic, Unusual };
    static FrameKind frameKind(const CommFrame &frame);
    static QColor unusualColor() { return QColor(0x80, 0x80, 0x80); }
    static QColor diagnosticColor() { return QColor(0xc6, 0x28, 0x28); }
    // Issue #4 7552123787 item 6: the newest rows the main window's table shows (CommFrameLiveView)
    // while the list holds frames received from connections (addFrames) since the last
    // clearFrames or insertFrames (a loaded file), and overwrite mode is off. Issue #15 item 7:
    // the default; Live Display Frames in BlueV8 Settings (CommFrameLiveView::setLiveRows).
    static constexpr int LiveViewRows = 50;
    bool showsLiveTail() const { return liveFrames && !overwriteDups; }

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
    bool liveFrames = false; // see showsLiveTail()
};

// BlueV8 issue #4 7552123787 item 6; Claude Code. The main window's frame table: while its
// CommFrameModel shows live frames (showsLiveTail), only the newest liveRows() rows of the
// model; otherwise every row, as the plain proxy it replaced. It only maps rows: the model and
// the lists it hands out (saving, graphs, flow view, search, sender, scripts, diagnostics,
// replay) keep every frame. The mapping is taken when the model resets or changes its rows.
class CommFrameLiveView : public QAbstractProxyModel
{
    Q_OBJECT

public:
    explicit CommFrameLiveView(QObject *parent = nullptr) : QAbstractProxyModel(parent) {}
    void setSourceModel(QAbstractItemModel *source) override;
    QModelIndex index(int row, int column, const QModelIndex &parent = QModelIndex()) const override;
    QModelIndex parent(const QModelIndex &) const override { return QModelIndex(); }
    int rowCount(const QModelIndex &parent = QModelIndex()) const override { return parent.isValid() ? 0 : rows; }
    int columnCount(const QModelIndex &parent = QModelIndex()) const override;
    QModelIndex mapToSource(const QModelIndex &proxyIndex) const override;
    QModelIndex mapFromSource(const QModelIndex &sourceIndex) const override;
    QVariant headerData(int section, Qt::Orientation orientation, int role = Qt::DisplayRole) const override;
    int firstSourceRow() const { return first; }
    // Issue #15 item 7: how many of the newest rows are shown live (at least 1).
    void setLiveRows(int count);
    int liveRows() const { return live; }

private:
    void takeMapping();
    int first = 0, rows = 0;
    int live = CommFrameModel::LiveViewRows;
};


#endif // CommFrameMODEL_H

