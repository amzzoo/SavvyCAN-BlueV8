#ifndef UDSSCANWINDOW_H
#define UDSSCANWINDOW_H

#include "can_structs.h"
#include "connections/canconnection.h"
#include "bus_protocols/uds_handler.h"

#include <QDialog>
#include <QFile>
#include <QTreeWidget>


enum SCAN_TYPE
{
    ST_TESTER_PRESENT,
    ST_SESS_CTRL,
    ST_COMM_CTRL,
    ST_ECU_RESET,
    ST_CLEAR_DTC,
    ST_READ_DTC,
    ST_SEC_ACCESS,
    ST_READ_ID,
    ST_READ_ADDR,
    ST_READ_SCALING,
    ST_IO_CTRL,
    ST_ROUTINE_CTRL,
    ST_CUSTOM,
};

//stores the parameters for one scan
class ScanEntry
{
public:
    uint32_t startID, endID;
    int32_t idOffset;
    bool bAdaptiveOffset;
    bool bShowNoReplies;
    uint32_t busToScan;
    uint32_t maxWaitTime; //in milliseconds
    SCAN_TYPE scanType;
    uint32_t sessType;
    uint32_t subfunctLen;
    qint64 subfunctLower;
    qint64 subfunctUpper;
    uint32_t subfunctIncrement;
    uint32_t serviceLower;
    uint32_t serviceUpper;
};

namespace Ui {
class UDSScanWindow;
}

class UDSScanWindow : public QDialog
{
    Q_OBJECT

public:
    explicit UDSScanWindow(const QVector<CommFrame> *frames, QWidget *parent = 0);
    ~UDSScanWindow();

private slots:
    void updatedFrames(int numFrames);
    void gotUDSReply(UDS_MESSAGE msg);
    void scanAll();
    void scanSelected();
    void saveResults();
    void timeOut();
    void gotSendResult(const SendTicket &result);
    void adaptiveToggled();
    void changedScanType();
    void numBytesChanged();
    void checkIDRange();
    void checkServiceRange();
    void checkSubFuncRange();
    void deleteSelectedScan();
    void addNewScan();
    void loadScans();
    void saveScans();
    void setNoReplyVal();
    void setMaxDelayVal();
    void setIncrementVal();
    void setReplyOffset();
    void setSessType();
    void setBusToScan();

private:
    Ui::UDSScanWindow *ui;
    const QVector<CommFrame> *modelFrames;
    UDS_HANDLER *udsHandler;
    QTimer *waitTimer;
    QList<UDS_MESSAGE> sendingFrames;
    QTreeWidgetItem *nodeID;
    QTreeWidgetItem *nodeService;
    QTreeWidgetItem *nodeSubFunc;
    QVector<ScanEntry> scanEntries;
    ScanEntry *currEditEntry;
    int currIdx = 0;
    bool currentlyRunning;
    bool inhibitUpdates;

    void displayScanEntry(int idx);
    QString generateListDesc(int idx);
    void setupScan(int idx);
    void startScan();
    void stopScan();
    void sendNextMsg();
    // Issue #4 audit 7514603428: the request was not sent (refused, failed, not sent or UNKNOWN).
    // A refusal goes on with the next request; any other outcome ends the scan (never resent).
    void notSent(const QString &why, bool stopScanning);
    quint64 pendingTicket = 0;  // queued request whose driver result is still to come
    quint64 noteTicket = 0;     // ticket of the request sent last, for the diagnostics record (issue #4)
    QTimer *sendDeadline = nullptr;
    void sendOnBuses(UDS_MESSAGE frame, int buses);
    void setupNodes(uint32_t replyID);
    void dumpNode(QTreeWidgetItem* item, QFile *file, int indent);
    bool eventFilter(QObject *obj, QEvent *event);

    static void setControlState(QWidget & widget, bool valid);
};
#endif // UDSSCANWINDOW_H
