#pragma once
// Issue #4 7511654223: the operator's control for an active PCAN send session. It chooses the
// mode (passive capture stays the default; isolated bench; authorized read-only vehicle
// diagnostics), shows the risks and conditions, holds the advanced send settings, starts and
// stops the session, watches CAN_Write for UNKNOWN, and shows/saves the write results. The
// frames themselves come from the existing Frame Sender, OBD-II and UDS windows.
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
class QSpinBox;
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

    // Widgets are reachable by objectName for tests: modePassive, modeBench, modeVehicle,
    // confirmBench, confirmAuthorized, confirmStationary, confirmRisk, startButton, stopButton,
    // retries, backoffMs, writeTimeoutMs, queueCapacity, maxFramesPerSecond,
    // vehicleFramesPerSecond, vehicleBurst, statusLabel; issue #4 7526447639: afmCallLimitMs,
    // afmThreadEndMs, afmInputQueue, afmOutputQueue, afmDownloadIdleS, afmDownloadDeadlineS,
    // isotpResponseWindowMs, obdReplyTimeoutMs, obdPendingTimeoutMs, obdSendTimeoutMs,
    // udsSendTimeoutMs, restoreDefaults.

signals:
    void openFrameSender();
    void openUdsScanner();
    // The session has ended and its records in this folder are final: send-session.json and,
    // when the folder was known in time, diagnostics.jsonl with its final line.
    void sessionRecorded(const QString& folder);

public slots:
    void start();
    void stop();

private:
    void tick();
    void refresh();
    void loadSettings();
    void restoreDefaults();
    void saveRunSettings(); // AFM and diagnostics: saved as they change, used at their next Start
    void saveReport();
    void endRecord(const QString& reason);

    QRadioButton *mPassive = nullptr, *mBench = nullptr, *mVehicle = nullptr;
    QCheckBox *mConfirmBench = nullptr, *mConfirmAuthorized = nullptr, *mConfirmStationary = nullptr, *mConfirmRisk = nullptr;
    QSpinBox *mRetries = nullptr, *mBackoff = nullptr, *mTimeout = nullptr, *mQueue = nullptr, *mRate = nullptr;
    QSpinBox *mVehicleRate = nullptr, *mVehicleBurst = nullptr;
    QSpinBox *mAfmCallLimit = nullptr, *mAfmThreadEnd = nullptr, *mAfmInputQueue = nullptr, *mAfmOutputQueue = nullptr;
    QSpinBox *mAfmDownloadIdle = nullptr, *mAfmDownloadDeadline = nullptr;
    QSpinBox *mIsoTpWindow = nullptr, *mObdReply = nullptr, *mObdPending = nullptr, *mObdSend = nullptr, *mUdsSend = nullptr;
    QPushButton *mStart = nullptr, *mStop = nullptr, *mFrameSender = nullptr, *mUds = nullptr;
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
