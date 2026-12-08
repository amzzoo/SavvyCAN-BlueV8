#pragma once
// Issue #4 7511654223: the operator's control for an active PCAN send session. It chooses the
// mode (passive capture stays the default; isolated bench; authorized read-only vehicle
// diagnostics), shows the risks and conditions, holds the advanced send settings, starts and
// stops the session, watches CAN_Write for UNKNOWN, and shows/saves the write results. The
// frames themselves come from the existing Frame Sender, OBD-II and UDS windows.
#include <QDialog>
#include <QPointer>
#include <memory>

class CANConnection;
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
    bool running() const;

    // Widgets are reachable by objectName for tests: modePassive, modeBench, modeVehicle,
    // confirmBench, confirmAuthorized, confirmStationary, confirmRisk, startButton, stopButton,
    // retries, backoffMs, writeTimeoutMs, queueCapacity, maxFramesPerSecond, statusLabel.

signals:
    void openFrameSender();
    void openObd2();
    void openUdsScanner();

public slots:
    void start();
    void stop();

private:
    void tick();
    void refresh();
    void loadSettings();
    void restoreDefaults();
    void saveReport();

    QRadioButton *mPassive = nullptr, *mBench = nullptr, *mVehicle = nullptr;
    QCheckBox *mConfirmBench = nullptr, *mConfirmAuthorized = nullptr, *mConfirmStationary = nullptr, *mConfirmRisk = nullptr;
    QSpinBox *mRetries = nullptr, *mBackoff = nullptr, *mTimeout = nullptr, *mQueue = nullptr, *mRate = nullptr;
    QPushButton *mStart = nullptr, *mStop = nullptr, *mFrameSender = nullptr, *mObd2 = nullptr, *mUds = nullptr;
    QLabel *mConnection = nullptr, *mStatus = nullptr, *mRisk = nullptr;
    QTimer* mTimer = nullptr;
    QPointer<CANConnection> mConnectionUsed;
    std::shared_ptr<PcanSendSink> mSink;
    QString mSessionDirectory, mMessage;
    bool mSessionEnded = false, mStopRequested = false;
    int mTicks = 0;
};
