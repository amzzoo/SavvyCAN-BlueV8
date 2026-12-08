#pragma once
// Issue #4 7511654223: the operator's control for an active PCAN send session. It chooses the
// mode (passive capture stays the default; isolated bench; authorized read-only vehicle
// diagnostics), shows the risks and conditions, starts and stops the session, watches CAN_Write
// for UNKNOWN, and shows/saves the write results. The frames come from the signed JS logic (and
// SavvyCAN's own sending windows, from their menus). Issue #4 7533130257: the send settings are in
// File > BlueV8 Settings (openSettings); a session uses the saved ones from its Start.
// Issue #4 7516969432: the session also keeps diagnostics.jsonl, its own record of the diagnostic
// requests and answers (connections/diagnosticslog.h), fed by the handlers and not by any
// window. It is closed once the session has ended; then sessionRecorded says the folder can be
// checked and packed like a Trace session.
#include <QDialog>
#include <QPointer>
#include <memory>

class CANConnection;
class DiagnosticsLog;
class PcanSendSink;
class QCheckBox;
class QLabel;
class QPushButton;
class QRadioButton;
class QTimer;

class SendSessionWindow : public QDialog
{
    Q_OBJECT
public:
    explicit SendSessionWindow(QWidget* parent = nullptr);
    ~SendSessionWindow() override;

    // The one write-capable PCAN connection, or null with the reason.
    static CANConnection* sendConnection(QString* why = nullptr);
    std::shared_ptr<PcanSendSink> session() const { return mSink; }
    // The running or last session's diagnostics record (null before the first session).
    std::shared_ptr<DiagnosticsLog> diagnostics() const { return mLog; }
    bool running() const;
    // Issue #4 7533294804: the main window's Start Capture starts the session of the mode chosen
    // here (with the capture's scenario) and its Stop Capture ends it; this window is shown in the
    // capture controls without its own Start/Stop. Passive (the default): Start Capture captures.
    bool sendingChosen() const;
    // Starts a session as Start does: only in a sending mode with every condition confirmed, and
    // only after the last session's records are closed. False: not started, message() says why.
    bool startSession(const QString& scenario);
    // Whether startSession would start now; the reason when not.
    bool readyToStart(QString* why = nullptr) const;
    void reject() override;
    QString message() const { return mMessage; }

    // Widgets are reachable by objectName for tests: modePassive, modeBench, modeVehicle,
    // confirmBench, confirmAuthorized, confirmStationary, confirmRisk, startButton, stopButton,
    // openSettings, statusLabel.

signals:
    void openSettings(); // File > BlueV8 Settings, Send and diagnostics
    // The session has ended and its records in this folder are final: send-session.json and,
    // when the folder was known in time, diagnostics.jsonl with its final line.
    void sessionRecorded(const QString& folder);

public slots:
    void start();
    void stop();

private:
    void tick();
    void refresh();
    void saveReport();
    void endRecord(const QString& reason);

    QRadioButton *mPassive = nullptr, *mBench = nullptr, *mVehicle = nullptr;
    QCheckBox *mConfirmBench = nullptr, *mConfirmAuthorized = nullptr, *mConfirmStationary = nullptr, *mConfirmRisk = nullptr;
    QPushButton *mStart = nullptr, *mStop = nullptr;
    QLabel *mConnection = nullptr, *mStatus = nullptr, *mRisk = nullptr;
    QTimer* mTimer = nullptr;
    QPointer<CANConnection> mConnectionUsed;
    std::shared_ptr<PcanSendSink> mSink;
    std::shared_ptr<DiagnosticsLog> mLog;
    QString mSessionDirectory, mMessage;
    bool mSessionEnded = false, mStopRequested = false;
    bool mRecordFinal = true; // false from Start until the ended session's records are final
    int mTicks = 0;
};
