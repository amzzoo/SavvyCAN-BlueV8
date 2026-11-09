// BlueV8 D2-DIAG-01; Codex-assisted. No PCAN API or CAN payload access.
#ifndef PCANDIAGNOSTICS_H
#define PCANDIAGNOSTICS_H
#include <QThread>
#include <QJsonObject>
#include <QIODevice>
#include <QMutex>
#include <QWaitCondition>
#include <atomic>
#include <functional>
#include <memory>
#include <deque>

namespace PcanHealth {
qint64 nowMs(); // process-wide steady clock, shared with the GUI
void guiTickCompleted();
struct State {
    std::atomic<quint64> readSequence{0}, readOK{0}, readEmpty{0}, readErrors{0}, received{0}, dropped{0};
    std::atomic<qint64> readStart{-1}, readComplete{-1}, maxReadMs{0}, readerProgress{-1}, traceChecked{-1};
    std::atomic<quint32> lastReadError{0}, lastError{0}, traceStatus{0};
    std::atomic<bool> readInProgress{false}, readerActive{false}, traceActive{false}, captureFailure{false};
    std::atomic<bool> incomplete{false}, startupTimedOut{false}, releaseUnknown{false};
    std::atomic<quint64> writeErrors{0};
};
}

class PcanDiagnostics final : public QThread
{
public:
    using SinkFactory = std::function<std::unique_ptr<QIODevice>(const QString&)>;
    PcanDiagnostics(QString directory, QJsonObject metadata, std::shared_ptr<PcanHealth::State> state,
                    std::function<int()> depth, int capacity, SinkFactory sink = {});
    ~PcanDiagnostics() override; // owner must stop/join before destroying
    void requestStop();
    bool waitUntilReady(unsigned long timeoutMs);
    QList<QJsonObject> history() const;
    std::shared_ptr<PcanHealth::State> state() const { return mState; }
protected:
    void run() override;
private:
    friend class PcanTest;
    QJsonObject sample(qint64 now);
    void retain(const QJsonObject& snapshot);
    void writeFailure(const QString& reason);
    bool saveMetadata(bool finished);
    QString mDirectory;
    QJsonObject mMetadata;
    const std::shared_ptr<PcanHealth::State> mState;
    const std::function<int()> mDepth;
    const int mCapacity;
    const SinkFactory mSinkFactory;
    mutable QMutex mMutex;
    QWaitCondition mWake, mReadyWake;
    bool mStop = false, mReady = false;
    qint64 mStopRequestedAt = -1;
    quint64 mTailMissed = 0;
    std::deque<QJsonObject> mHistory;
    quint64 mSequence = 0, mMissed = 0;
    qint64 mLastSample = -1, mLastWriteMs = 0, mMaxWriteMs = 0;
    QString mLastWriteError;
};
#endif
