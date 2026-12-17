#ifndef FRAMESENDERWINDOW_H
#define FRAMESENDERWINDOW_H

#include <QDialog>
#include <QTimer>
#include <QElapsedTimer>
#include <QTime>
#include <QMutex>
#include <QTableWidgetItem>
#include <QMenu>
#include "can_structs.h"
#include "can_trigger_structs.h"
#include "dbc/dbchandler.h"
#include "triggerdialog.h"

namespace Ui {
class FrameSenderWindow;
}

enum ST_COLS
{
    SENDTAB_COL_EN = 0,
    SENDTAB_COL_GROUP = 1,  //group name: rows with the same name start and stop together (issue #23)
    SENDTAB_COL_BUS = 2,
    SENDTAB_COL_ID = 3,
    SENDTAB_COL_MSGNAME = 4,
    SENDTAB_COL_LEN = 5,
    SENDTAB_COL_EXT = 6,
    SENDTAB_COL_REM = 7,
    SENDTAB_COL_FD = 8,     //CAN FD frame (up to 64 bytes)
    SENDTAB_COL_BRS = 9,    //CAN FD bit rate switch
    SENDTAB_COL_DATA = 10,
    SENDTAB_COL_TRIGGER = 11,
    SENDTAB_COL_MODS = 12,
    SENDTAB_COL_COUNT = 13,
};

class FrameSenderWindow : public QDialog
{
    Q_OBJECT

public:
    explicit FrameSenderWindow(const QVector<CommFrame> *frames, QWidget *parent = 0);
    ~FrameSenderWindow();

private slots:
    void onCellChanged(int, int);
    void onCellDoubleTap(int, int);
    void handleTick();
    void enableAll();
    void disableAll();
    void clearGrid();
    void saveGrid();
    void loadGrid();
    void updatedFrames(int);
    void fillGroupMenu();
    void groupToggled(QAction *action);
    void startStopGroups(bool start);

private:
    friend class TestP1UI;
    Ui::FrameSenderWindow *ui;
    QList<FrameSendData> sendingData;
    QHash<int, CommFrame> frameCache; //hash with frame ID as the key and the most recent frame as the value
    const QVector<CommFrame> *modelFrames;
    QTimer *intervalTimer;
    QElapsedTimer elapsedTimer;
    bool inhibitChanged = false;
    QMutex mutex;
    DBCHandler *dbcHandler;
    TriggerDialog *td;
    FrameSendData *sendData;
    QMenu *groupMenu;
    QStringList tickedGroups;   //groups ticked in the Groups menu
    bool groupsSending = false; //Start Groups pressed and not stopped yet

    void createBlankRow();
    void doModifiers(int);
    int fetchOperand(int, ModifierOperand);
    CommFrame* lookupFrame(int, int);
    void processModifierText(int);
    void processTriggerText(int);
    void parseOperandString(QStringList tokens, ModifierOperand&);
    ModifierOperationType parseOperation(QString);
    void saveSenderFile(QString filename);
    void loadSenderFile(QString filename);
    void updateGridRow(int idx);
    void processCellChange(int line, int col);
    void buildFrameCache();
    void processIncomingFrame(CommFrame *frame);
    bool eventFilter(QObject *obj, QEvent *event);
    void setupGrid();
    void finishedTriggerDialog(int result);
    static bool isCheckBoxColumn(int col);
    QTableWidgetItem *makeCheckBoxItem(bool checked);
    bool rowIsFD(int line);
    void setCheckState(int line, int col, bool checked);
    void fitPayloadToFrameType(int line);
    QString rowGroup(int line);
    QStringList groupNames();
    void setGroupEnabled(const QString &group, bool enabled);
    void resetGroupSending();
    void updateGroupLabel();
};

#endif // FRAMESENDERWINDOW_H
