#ifndef MAINWINDOW_H
#define MAINWINDOW_H

#include "config.h"
#include <QMainWindow>
#include <QSerialPort>
#include <QSerialPortInfo>
#include "canframemodel.h"
#include "can_structs.h"
#include "framefileio.h"
#include "dbc/dbchandler.h"
#include "github/githubcache.h"
#include "bus_protocols/isotp_handler.h"
#include "framesenderobject.h"
#include "re/graphingwindow.h"
#include "re/frameinfowindow.h"
#include "frameplaybackwindow.h"
#include "bisectwindow.h"
#include "re/flowviewwindow.h"
#include "framesenderwindow.h"
#include "re/filecomparatorwindow.h"
#include "dbc/dbcmaineditor.h"
#include "mainsettingsdialog.h"
#include "re/discretestatewindow.h"
#include "scriptingwindow.h"
#include "re/rangestatewindow.h"
#include "dbc/dbcloadsavewindow.h"
#include "re/fuzzingwindow.h"
#include "re/udsscanwindow.h"
#include "re/obd2window.h"
#include "re/sniffer/snifferwindow.h"
#include "re/isotp_interpreterwindow.h"
#include "motorcontrollerconfigwindow.h"
#include "signalviewerwindow.h"
#include "re/temporalgraphwindow.h"
#include "re/dbccomparatorwindow.h"
#include "re/udsfirmwareuploaderwindow.h"
#include "canbridgewindow.h"
#include "re/searchwindow.h"
#include "croplogdialog.h"
#include "lognotes.h"
#include "markerpresets.h"
#include <QShortcut>
#include <QPointer>
#include <functional>

class CANConnection;
class AppUpdater;
class LogNotesPanel;
class ConnectionWindow;
class ISOTP_InterpreterWindow;
class ScriptingWindow;

enum SIMP_COL
{
    SC_COL_EN = 0,
    SC_COL_BUS = 1,
    SC_COL_ID = 2,
    SC_COL_EXT = 3,
    SC_COL_REM = 4,
    SC_COL_DATA = 5,
    SC_COL_INTERVAL = 6,
    SC_COL_COUNT = 7,
};

namespace Ui {
class MainWindow;
}

class MainWindow : public QMainWindow
{
    Q_OBJECT

public:
    explicit MainWindow(QWidget *parent = 0);
    static QString loadedFileName;
    static MainWindow *getReference();
    CommFrameModel * getCommFrameModel();
    ~MainWindow();

    void handleDroppedFile(const QString &filename);

    // savvycan-cap#7: what main() starts once the program has ended through the close flow (File >
    // Restart: this program again; a verified update: the installer, whose SHA-256 main() checks once
    // more just before it starts it). Empty: nothing.
    struct StartAfterExit { QString program; QStringList arguments; QByteArray sha256; };
    const StartAfterExit &startAfterExit() const { return mStartAfterExit; }
    // savvycan-cap#7 (maintainer 22:48): asks GitHub for a newer installer; main() calls it at start.
    void checkForUpdate();

private slots:
    void handleLoadFile();
    void handleLoadFromGitHub();
    void handleSaveToGitHub();
    void showGitHubAccount();
    void handleSaveFile();
    void handleSaveFilteredFile();
    void editLogNotes();
    void addLogMarker();
    void addPresetMarker(int index);
    void addNextPresetMarker();
    void undoLastMarker();
    void showMarkerPresets();
    void goToLogTime(qint64 timeUs);
    void askCaptureNotes();
    void handleSaveFilters();
    void handleLoadFilters();
    void handleContinousLogging();
    void handleContinousLoggingFiltered();
    void showGraphingWindow();
    void showFrameDataAnalysis();
    void clearFrames();
    void expandAllRows();
    void collapseAllRows();
    void showPlaybackWindow();
    void showFlowViewWindow();
    void showFrameSenderWindow();
    void showSingleMultiWindow();
    void showRangeWindow();
    void showFuzzyScopeWindow();
    void showComparisonWindow();
    void showSettingsDialog();
    void showUDSFirmwareUploaderWindow();
    void showConnectionSettingsWindow();
    void showScriptingWindow();
    void showDBCFileWindow();
    void showFuzzingWindow();
    void showMCConfigWindow();
    void showUDSScanWindow();
    void showObd2Window();
    void showISOInterpreterWindow();
    void showSnifferWindow();
    void showBisectWindow();
    void showSignalViewer();
    void showTemporalGraphWindow();
    void showDBCComparisonWindow();
    void showCANBridgeWindow();
    void showSearchWindow();
    void jumpToSearchFrame(int frameIndex);
    void exitApp();
    void restartApp();
    void handleSaveDecoded();
    void handleSaveDecodedCsv();
    void connectionStatusUpdated(int conns);
    void gridClicked(QModelIndex);
    void gridDoubleClicked(QModelIndex);
    void gridContextMenuRequest(QPoint pos);
    void copyFromTable();
    void setupAddToNewGraph();
    void setupSendToLatestGraphWindow();
    void interpretAutoScroll(bool);
    void interpretToggled(bool);
    void overwriteToggled(bool);
    void changingOnlyToggled(bool);
    void presistentFiltersToggled(bool state);
    void logReceivedFrame(CANConnection*, QVector<CommFrame>);
    void tickGUIUpdate();
    void refreshFrameTable(); // issue #15 item 7: the frame table, on frameRefreshTimer
    void toggleCapture();
    void checkPendingCaptureClose();
    void normalizeTiming();
    void handleCropLog();
    void updateFilterList();
    void filterListItemChanged(QListWidgetItem *item);
    void busFilterListItemChanged(QListWidgetItem *item);
    void dirFilterListItemChanged(QListWidgetItem *item);
    void lengthFilterListItemChanged(QListWidgetItem *item);
    void filterSetAll();
    void filterClearAll();
    void headerClicked (int logicalIndex);
    void DBCSettingsUpdated();
    void onSenderCellChanged(int, int);
    void onSearchFilterChanged(const QString &text);

public slots:
    void gotFrames(int);
    void updateSettings();
    void readUpdateableSettings();
    void gotCenterTimeID(uint32_t ID, double timestamp);
    void updateConnectionSettings(QString connectionType, QString port, int speed0, int speed1);

signals:
    void sendCommFrame(const CommFrame *, int);
    void suspendCapturing(bool);

    //-1 = frames cleared, -2 = a new file has been loaded (so all frames are different), otherwise # of new frames
    void framesUpdated(int numFrames); //something has updated the frame list (send at gui update frequency)
    void frameUpdateRapid(int numFrames);
    void settingsUpdated();
    void sendCenterTimeID(uint32_t ID, double timestamp);

private:
    Ui::MainWindow *ui;
    QAction *copyAct;
    static MainWindow *selfRef;

    //canbus related data
    CommFrameModel *model;
    DBCHandler *dbcHandler;
    QByteArray inputBuffer;
    QTimer updateTimer;
    QTimer frameRefreshTimer; // issue #15 item 7: UI Frame Refresh (BlueV8 Settings)
    void applyDisplaySettings(); // issue #15 item 7: at start and after each BlueV8 Settings Save
    QElapsedTimer *elapsedTime;
    FrameSenderObject *frameSender;
    int framesPerSec;
    int rxFrames;
    bool inhibitFilterUpdate;
    bool useHex;
    bool useColorsByCanId;
    bool useHexAndDec;
    bool allowCapture;
    class ReadinessPanel *readinessPanel = nullptr; // issue #2: System Readiness and capture folder
    class CaptureSessionsPanel *sessionsPanel = nullptr; // issue #4 7538044052: the Capture Result window (check after Stop, Upload, Delete)
    class SystemLoadBar *systemLoadBar = nullptr; // issue #2: System Load (CPU, memory, capture disk)
    bool ignoreDBCColors;
    bool CSVAbsTime;
    bool bDirty; //have frames been added or subtracted since the last save/load?
    bool useFiltered; //should sub-windows use the unfiltered or filtered frames list?
    bool inhibitSenderChanged;

    friend class TestP1Logging;
    friend class TestP1Afm;
    class AfmSimPanel *afmPanel = nullptr;
    class LeftStatsPanel *leftStats = nullptr; // issue #4 7538044052: PCAN reads, Send Logic counters
    class SendSessionWindow *sendSessionWindow = nullptr; // issue #4 7511654223
    void continuousLogFailed();
    bool stopContinuousLog();
    void startContinuousLog(bool filtered);
    bool continuousLogging;
    bool continuousLoggingUseFilter;
    int continuousLogFlushCounter;
    qint64 continuousFrameCount; //what the continuous log has, for its notes
    qint64 continuousFirstUs;
    qint64 continuousLastUs;
    int connectedBusCount; //to notice the first bus connecting

    //Log notes (see lognotes.h): those of the loaded or last saved log, or typed for a capture not saved yet
    LogNotes logNotes;
    QString logNotesFile;   //the log file they're saved back to by File > Log Notes...; empty if none (or GitHub's)
    QString logNotesSource; //the log they're from, as shown; empty if they aren't from a log file
    LogNotesPanel *logNotesPanel;
    //marker presets (markerpresets.h): their keys, and the markers added since the log was loaded, for Undo
    MarkerPresets markerPresets;
    QList<QShortcut *> presetShortcuts;
    QAction *actNextPreset;
    QAction *actUndoMarker;
    struct AddedMarker
    {
        LogMarker marker;
        bool byNextKey;
    };
    QVector<AddedMarker> addedMarkers;

    //References to other windows we can display

    //Graph window is allowed to instantiate more than once. All the rest are not (yet).
    GraphingWindow *lastGraphingWindow;
    QList<GraphingWindow *> graphWindows;

    FrameInfoWindow *frameInfoWindow;
    FramePlaybackWindow *playbackWindow;
    FlowViewWindow *flowViewWindow;
    FrameSenderWindow *frameSenderWindow;
    DBCMainEditor *dbcMainEditor;
    FileComparatorWindow *comparatorWindow;
    MainSettingsDialog *settingsDialog;
    DiscreteStateWindow *discreteStateWindow;
    UDSFirmwareUploaderWindow *udsFirmwareUploaderWindow;
    ConnectionWindow *connectionWindow;
    ScriptingWindow *scriptingWindow;
    RangeStateWindow *rangeWindow;
    DBCLoadSaveWindow *dbcFileWindow;
    FuzzingWindow *fuzzingWindow;
    UDSScanWindow *udsScanWindow;
    Obd2Window *obd2Window;
    ISOTP_InterpreterWindow *isoWindow;
    SnifferWindow* snifferWindow;
    MotorControllerConfigWindow *motorctrlConfigWindow;
    BisectWindow* bisectWindow;
    SignalViewerWindow *signalViewerWindow;
    TemporalGraphWindow *temporalGraphWindow;
    DBCComparatorWindow *dbcComparatorWindow;
    CANBridgeWindow *canBridgeWindow;
    SearchWindow *searchWindow;

    //various private storage
    QLabel lbStatusConnected;
    QLabel lbStatusFilename;
    QLabel lbStatusDatabase;
    QLabel lbHelp;
    int normalRowHeight;
    bool isConnected;
    QPoint contextMenuPosition;
    bool rowExpansionActive = false;
    bool mClosePending = false;
    bool mCloseAfterAfm = false;
    bool mClosePreflightInProgress = false, mClosePrepared = false;
    struct ConfirmedDBC { QPointer<DBCFile> file; quint64 revision; };
    QList<ConfirmedDBC> mCloseConfirmedDBC;
    struct FailedCSV { quint64 id; QString filename, error; };
    QList<FailedCSV> mFailedCSVs;
    quint64 mCSVFailureRevision = 0;
    QList<CANConnection*> mCloseRetirementRequests;
    QList<QPointer<CANConnection>> mCloseAcknowledgedTraceFiles;
    bool mCloseTracePromptInProgress = false;
    // Issue #18 7586310248: X (and Exit) and a Windows shutdown or sign-out first end the live session
    // as Stop does and wait until its files are final (sessionToFinish), then close as before.
    bool mCloseStopping = false;      // X: waiting for the session's files
    // savvycan-cap#7: Restart or the update closes as X does, then main() starts the program. The
    // request lasts while that close runs: a cancelled close, Exit or X (the last choice counts)
    // clears it; only the close that ends the program hands it to main() (mStartAfterExit).
    StartAfterExit mStartAfterClose, mStartAfterExit;
    void closeThenStart(const QString &program, const QStringList &arguments, const QByteArray &sha256 = {});
    // `downloadPath`: AppUpdate::downloadPath(); a test passes a folder of its own.
    void offerUpdate(AppUpdater *updater, const QString &downloadPath);
    // Review H1: something the close would stop or cancel is under way (see updateMustWait in the .cpp).
    bool updateMustWait() const;
    std::function<bool()> mCaptureStarting; // the Start/Stop button's work (pre-Start check, Start, Stop) or an AFM run starting
    bool mEndingSession = false;      // Windows shutdown or sign-out: waiting in WM_QUERYENDSESSION
    bool mExitLogicStopped = false;   // the Send Logic was asked to stop
    QList<QPointer<CANConnection>> mExitStopped; // asked to Stop: still active afterwards = Stop failed
    bool sessionToFinish() const;
    void stopForExit();
    void continueCloseAfterStop();

    //private methods
    QString getSignalNameFromPosition(QPoint pos);
    uint32_t getMessageIDFromPosition(QPoint pos);
    void copySelection();
    void handleSaveDecodedMethod(bool csv);
    void saveDecodedTextFile(QString);
    void saveDecodedTextFileAsColumns(QString);
    void addFrameToDisplay(CommFrame &, bool);
    void updateFileStatus();
    bool loadLogFile(const QString &filename, int fileType, const QString &displayName, bool reportFailure,
                     bool notesWritable = true);
    GitHubOrigin gitHubLogOrigin; //where the log shown came from or went to on GitHub, if it did
    void saveLog(const QVector<CommFrame> *frames, bool filtered);
    LogNotes notesForSaving(const QVector<CommFrame> *frames, bool filtered) const;
    void loadNotesOfLog(const QString &filename, const QString &displayName, bool writable);
    void updateLogNotesPanel();
    bool anyBusConnected() const;
    void finishContinuousLogNotes();
    bool markerTime(qint64 &timeUs) const;
    void addMarkerAt(qint64 timeUs, const QString &text, bool byNextKey);
    void saveMarkersBack();
    void applyMarkerPresets();
    void reloadMarkerPresets();
    void closeEvent(QCloseEvent *event);
    bool nativeEvent(const QByteArray &eventType, void *message, qintptr *result) override;
    void killEmAll();
    void killWindow(QDialog *win);
    bool attachObd2Dbc(const QString &path, int bus, const QList<quint32> &ecus, QString *error);
    bool graphObd2Signals(int bus, const QList<Obd2Window::GraphSignal> &sigs, QString *error);
    void readSettings();
    void writeSettings();
    bool eventFilter(QObject *obj, QEvent *event);
    void manageRowExpansion();
    void disableAutoRowExpansion();
    void createSenderRow();
    void processSenderCellChange(int line, int col);
};

#endif // MAINWINDOW_H
