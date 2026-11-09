#include "pcandiagnostics.h"
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QMutexLocker>
#include <QSaveFile>
#include <chrono>

namespace {
std::atomic<qint64> guiCompleted{-1};
}
qint64 PcanHealth::nowMs()
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}
void PcanHealth::guiTickCompleted() { guiCompleted.store(nowMs(), std::memory_order_relaxed); }

PcanDiagnostics::PcanDiagnostics(QString directory, QJsonObject metadata,
    std::shared_ptr<PcanHealth::State> state, std::function<int()> depth, int capacity, SinkFactory sink)
    : mDirectory(std::move(directory)), mMetadata(std::move(metadata)), mState(std::move(state)),
      mDepth(std::move(depth)), mCapacity(capacity), mSinkFactory(std::move(sink)) {}
PcanDiagnostics::~PcanDiagnostics() { requestStop(); wait(); }
void PcanDiagnostics::requestStop()
{
    QMutexLocker lock(&mMutex);
    if (!mStop) mStopRequestedAt = PcanHealth::nowMs();
    mStop = true;
    mWake.wakeAll();
}
bool PcanDiagnostics::waitUntilReady(unsigned long timeoutMs)
{
    QMutexLocker lock(&mMutex);
    if (!mReady) mReadyWake.wait(&mMutex, timeoutMs);
    return mReady;
}
QList<QJsonObject> PcanDiagnostics::history() const
{
    QMutexLocker lock(&mMutex);
    QList<QJsonObject> result;
    for (const auto& entry : mHistory) result.append(entry);
    return result;
}
void PcanDiagnostics::retain(const QJsonObject& snapshot)
{
    QMutexLocker lock(&mMutex);
    if (mHistory.size() == 3600) mHistory.pop_front();
    mHistory.push_back(snapshot);
}
QJsonObject PcanDiagnostics::sample(qint64 now)
{
    const qint64 interval = mLastSample < 0 ? 0 : now - mLastSample;
    const quint64 missed = interval > 0 ? quint64(qMax<qint64>(0, interval / 1000 - 1)) : 0;
    mMissed += missed;
    if (missed) mState->incomplete = true;
    mLastSample = now;
    const auto& s = *mState;
    const auto sequenceBefore = s.readSequence.load();
    const bool busyBefore = s.readInProgress.load();
    const auto started = s.readStart.load();
    const auto completed = s.readComplete.load();
    const auto ok = s.readOK.load(), empty = s.readEmpty.load(), errors = s.readErrors.load();
    const auto lastReadError = s.lastReadError.load();
    const auto maxReadMs = s.maxReadMs.load();
    const bool busyAfter = s.readInProgress.load();
    const bool stable = !busyBefore && !busyAfter && !(sequenceBefore & 1) && sequenceBefore == s.readSequence.load();
    const auto gui = guiCompleted.load(std::memory_order_relaxed);
    const auto trace = s.traceChecked.load();
    QJsonObject o{{"sequence", qint64(++mSequence)}, {"utc", QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs)},
        {"mono_ms", now}, {"interval_ms", interval}, {"missed_periods", qint64(missed)}, {"missed_total", qint64(mMissed)},
        {"reader_active", s.readerActive.load()}, {"reader_progress_ms", s.readerProgress.load()},
        {"read_sequence", qint64(sequenceBefore)}, {"read_fields_stable", stable},
        {"read_in_progress", busyBefore || busyAfter}, {"read_start_ms", started}, {"read_complete_ms", completed},
        {"read_in_progress_ms", (busyBefore && started >= 0) ? qMax<qint64>(0, now-started) : 0},
        {"read_ok", qint64(ok)}, {"read_empty", qint64(empty)}, {"read_errors", qint64(errors)},
        {"last_read_error", qint64(lastReadError)}, {"max_read_ms", maxReadMs},
        {"received", qint64(s.received.load())}, {"display_dropped", qint64(s.dropped.load())},
        {"gui_completed_ms", gui}, {"gui_age_ms", gui < 0 ? -1 : qMax<qint64>(0, now-gui)},
        {"queue_depth_approx", mDepth()}, {"queue_capacity", mCapacity},
        {"trace_active_observed", s.traceActive.load()}, {"trace_status", qint64(s.traceStatus.load())},
        {"trace_checked_ms", trace}, {"trace_check_age_ms", trace < 0 ? -1 : qMax<qint64>(0, now-trace)},
        {"last_error", qint64(s.lastError.load())}, {"capture_failure", s.captureFailure.load()},
        {"resource_release_unknown", s.releaseUnknown.load()},
        {"startup_timed_out", s.startupTimedOut.load()}, {"previous_write_ms", mLastWriteMs}, {"max_write_ms", mMaxWriteMs},
        {"diagnostic_incomplete", s.incomplete.load()}, {"write_errors", qint64(s.writeErrors.load())},
        {"last_write_error", mLastWriteError}};
    return o;
}
void PcanDiagnostics::writeFailure(const QString& reason)
{
    mState->incomplete = true;
    ++mState->writeErrors;
    mLastWriteError = reason;
}
bool PcanDiagnostics::saveMetadata(bool finished)
{
    auto o = mMetadata;
    o.insert("schema", 1);
    o.insert("diagnostic_incomplete", mState->incomplete.load());
    o.insert("write_errors", qint64(mState->writeErrors.load()));
    o.insert("last_write_error", mLastWriteError);
    o.insert("closed_normally", finished);
    o.insert("samples", qint64(mSequence));
    o.insert("missed_total", qint64(mMissed));
    o.insert("tail_missed_periods", qint64(mTailMissed));
    { QMutexLocker lock(&mMutex); o.insert("stop_requested_ms", mStopRequestedAt); }
    o.insert("capture_completeness", "UNKNOWN");
    o.insert("startup_timed_out", mState->startupTimedOut.load());
    o.insert("max_write_ms", mMaxWriteMs);
    // Final atomic observations, not another nominal one-second sample.
    o.insert("final_state", QJsonObject{{"capture_failure", mState->captureFailure.load()},
        {"resource_release_unknown", mState->releaseUnknown.load()}, {"reader_active", mState->readerActive.load()},
        {"last_error", qint64(mState->lastError.load())}, {"read_ok", qint64(mState->readOK.load())},
        {"read_empty", qint64(mState->readEmpty.load())}, {"read_errors", qint64(mState->readErrors.load())},
        {"received", qint64(mState->received.load())}, {"display_dropped", qint64(mState->dropped.load())}});
    QSaveFile file(QDir(mDirectory).filePath("session.json"));
    const auto data = QJsonDocument(o).toJson();
    if (!file.open(QIODevice::WriteOnly) || file.write(data) != data.size() || !file.commit()) {
        writeFailure("session.json: " + file.errorString());
        return false;
    }
    return true;
}
void PcanDiagnostics::run()
{
    saveMetadata(false);
    const auto path = QDir(mDirectory).filePath("health.jsonl");
    std::unique_ptr<QIODevice> sink = mSinkFactory ? mSinkFactory(path) : std::make_unique<QFile>(path);
    bool writable = sink && sink->open(QIODevice::WriteOnly | QIODevice::NewOnly);
    if (!writable) writeFailure("health.jsonl open failed");
    {
        QMutexLocker lock(&mMutex);
        mReady = true;
        mReadyWake.wakeAll();
    }
    for (;;) {
        { QMutexLocker lock(&mMutex); if (mStop) break; }
        auto snapshot = sample(PcanHealth::nowMs());
        retain(snapshot); // Memory evidence remains available even while the disk stalls.
        if (writable) {
            const auto writeStarted = PcanHealth::nowMs();
            const auto data = QJsonDocument(snapshot).toJson(QJsonDocument::Compact) + '\n';
            const bool written = sink->write(data) == data.size();
            auto* file = dynamic_cast<QFile*>(sink.get());
            const bool flushed = written && (!file || file->flush());
            mLastWriteMs = PcanHealth::nowMs() - writeStarted;
            mMaxWriteMs = qMax(mMaxWriteMs, mLastWriteMs);
            if (!flushed) {
                writeFailure("health.jsonl write/flush failed: " + sink->errorString());
                writable = false; // A short write may have left a partial line. Never append behind it.
                snapshot.insert("diagnostic_incomplete", true);
                snapshot.insert("write_errors", qint64(mState->writeErrors.load()));
                snapshot.insert("last_write_error", mLastWriteError);
                { QMutexLocker lock(&mMutex); mHistory.back() = snapshot; }
                saveMetadata(false);
            }
        }
        // Wait to the next nominal second; a slow sink creates a measurable gap, no invented samples.
        const auto delay = qMax<qint64>(1, 1000 - (PcanHealth::nowMs() - mLastSample));
        QMutexLocker lock(&mMutex);
        if (!mStop) mWake.wait(&mMutex, static_cast<unsigned long>(delay));
        if (mStop) break;
    }
    if (sink) sink->close();
    // If Stop arrived during a slow write, there may be no next sample to expose
    // the gap. Count due samples only until the first Stop, not disk close time.
    { QMutexLocker lock(&mMutex);
      if (mLastSample >= 0 && mStopRequestedAt > mLastSample)
          mTailMissed = quint64((mStopRequestedAt - mLastSample) / 1000); }
    mMissed += mTailMissed;
    if (mTailMissed) mState->incomplete = true;
    saveMetadata(true);
}
