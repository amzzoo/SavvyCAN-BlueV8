#ifndef AFMSIMPANEL_H
#define AFMSIMPANEL_H

#include "afm/afmlogic.h"
#include "afm/afmsimworker.h"

#include <QDateTime>
#include <QGroupBox>
#include <QJsonObject>
#include <QTimer>
#include <functional>
#include <memory>

class CANConnection;
class QLabel;
class QPushButton;
class QThread;

// The AFM simulation module inside the capture tool (issue #4): Update AFM Logic,
// Start Sending, Stop Sending.
//
// Simulation and capture exclude each other. A run starts only when every capture is
// confirmed ended and its device released, and capture cannot start until the run has
// confirmed its end. With any vehicle or hardware connection present the run is SHADOW
// ONLY: outputs are counted and never transmitted. Outputs are sent only in BENCH mode,
// where every connection is a Qt virtualcan bus (to bus 0, the first of them). Nothing is
// written per frame: one start and one stop record per run.
class AfmSimPanel : public QGroupBox
{
    Q_OBJECT
public:
    enum class Mode { BenchOffline, BenchVirtual, Shadow };
    using Fetch = std::function<void(std::function<void(const QByteArray &data, const QString &error)>)>;

    struct Config
    {
        QString dataDirectory;  // logic/ and sessions.jsonl
        QList<AfmTrustedKey> keys;
        Fetch fetch;            // downloads the logic package
        std::function<QVector<CommFrame>()> offlineFrames; // the loaded frame list, replayed at Start
        int inputCapacity = 100000;
        int callLimitMs = 250;  // longer JavaScript calls are interrupted
    };
    // Application data folder, built-in keys and the public update channel.
    static Config defaultConfig(std::function<QVector<CommFrame>()> offlineFrames);
    static Mode modeFor(const QList<CANConnection *> &connections);
    // Why a run may not start now; empty when it may.
    static QString startBlocker(const QList<CANConnection *> &connections);

    explicit AfmSimPanel(Config config, QWidget *parent = nullptr);
    ~AfmSimPanel() override;

    // Running, or stopping and not yet confirmed ended: capture must not start and the
    // frame list is not refreshed.
    bool isBusy() const { return mState != State::Idle; }
    QString recordPath() const;

    void updateLogic();
    void startSending();
    void stopSending();

    QPushButton *updateButton, *startButton, *stopButton;
    QLabel *versionLabel, *modeLabel, *statusLabel;

signals:
    void busyChanged(bool busy);

private:
    friend class TestP1Afm;
    enum class State { Idle, Running, Stopping };

    void framesReceived(CANConnection *connection, QVector<CommFrame> &frames);
    void outputsReady(const QVector<AfmSimOutput> &outputs);
    void faulted(const QString &error);
    void finished(const AfmSimSummary &summary);
    void finishUpdate(const QByteArray &data, const QString &error);
    void requestStop(const QString &reason);
    void watch();
    void refresh();
    void endThread(unsigned long timeoutMs);
    QJsonObject stopRecord(const AfmSimSummary &summary, const QString &reason) const;
    bool appendRecord(QJsonObject record, QString *error) const;

    Config mConfig;
    AfmLogicStore mStore;
    State mState = State::Idle;
    bool mUpdating = false;
    Mode mMode = Mode::BenchOffline;
    QList<CANConnection *> mConnectionSet; // compared only, never dereferenced
    QString mStopReason, mFault;
    QThread *mThread = nullptr;
    AfmSimWorker *mWorker = nullptr;
    std::shared_ptr<AfmSimShared> mShared;
    QTimer mTimer;
    QDateTime mStarted;
    quint64 mOfflineFrames = 0, mLiveFrames = 0, mSent = 0, mSuppressed = 0, mSendFailed = 0;
};

#endif // AFMSIMPANEL_H
