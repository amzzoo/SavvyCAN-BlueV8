// Issue #4 7516969432; Claude Code. See diagnosticslog.h.
#include "diagnosticslog.h"
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <chrono>

namespace {
QString nowUtc() { return QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs); }
}

DiagnosticsLog::~DiagnosticsLog()
{
    finish(QStringLiteral("record closed"));
    holdWriterForTest = false;
    mWake.notify_all();
    if (mThread.joinable()) mThread.join();
}

void DiagnosticsLog::add(QJsonObject entry)
{
    {
        std::lock_guard<std::mutex> lock(mMutex);
        if (mFinishing) return;
        ++mCounters.added;
        entry.insert(QStringLiteral("seq"), qint64(++mSeq));
        if (mQueue.size() >= size_t(MaxQueued)) { ++mCounters.dropped; ++mDroppedSinceMarker; return; }
        mQueue.push_back(std::move(entry));
    }
    mWake.notify_one();
}

bool DiagnosticsLog::open(const QString& folder, const QString& mode, QString* error)
{
    {
        std::lock_guard<std::mutex> lock(mMutex);
        if (mCounters.opened || mFinishing) { if (error) *error = QStringLiteral("record already opened or ended"); return false; }
    }
    mFile.setFileName(QDir(folder).filePath(fileName()));
    if (!mFile.open(QIODevice::WriteOnly | QIODevice::NewOnly)) {
        const QString why = QStringLiteral("cannot create %1: %2").arg(fileName(), mFile.errorString());
        std::lock_guard<std::mutex> lock(mMutex);
        mCounters.error = why; mCounters.writeFailed = true;
        if (error) *error = why;
        return false;
    }
    const QJsonObject header{{"type", "header"}, {"schema", 1}, {"tool", "BlueV8 diagnostics record (issue #4)"},
        {"opened_utc", nowUtc()}, {"session_folder", QFileInfo(QDir::cleanPath(folder)).fileName()}, {"mode", mode},
        {"queue_capacity", MaxQueued},
        {"privacy", "vehicle identification (OBD-II VIN reply 49 02, UDS DID F190 VIN and F18C ECU serial number) is not "
                    "recorded: payload REDACTED, length kept"},
        {"note", "one JSON object per line; entries in seq order; a gap in seq is an entry dropped (queue full); "
                 "the last line is type final once the session ended; send counters are in send-session.json"}};
    if (!writeLine(header)) {
        std::lock_guard<std::mutex> lock(mMutex);
        mCounters.writeFailed = true;
        if (mCounters.error.isEmpty()) mCounters.error = QStringLiteral("header not written: ") + mFile.errorString();
        if (error) *error = mCounters.error;
        mFile.close();
        return false;
    }
    { std::lock_guard<std::mutex> lock(mMutex); mCounters.opened = true; }
    mThread = std::thread([this] { run(); });
    return true;
}

void DiagnosticsLog::finish(const QString& reason)
{
    bool opened;
    {
        std::lock_guard<std::mutex> lock(mMutex);
        if (mFinishing) return;
        mFinishing = true;
        mReason = reason;
        opened = mCounters.opened;
        if (!opened) { mCounters.finished = true; mFinished = true; }
    }
    mWake.notify_all();
}

bool DiagnosticsLog::writeLine(const QJsonObject& o)
{
    if (failAfterLinesForTest >= 0 && mLinesWritten >= failAfterLinesForTest) return false;
    const QByteArray line = QJsonDocument(o).toJson(QJsonDocument::Compact) + '\n';
    if (mFile.write(line) != line.size() || !mFile.flush()) return false;
    ++mLinesWritten;
    return true;
}

void DiagnosticsLog::run()
{
    std::unique_lock<std::mutex> lock(mMutex);
    for (;;) {
        mWake.wait(lock, [this] { return !mQueue.empty() || mDroppedSinceMarker || mFinishing; });
        if (holdWriterForTest && !mFinishing) { lock.unlock(); std::this_thread::sleep_for(std::chrono::milliseconds(5)); lock.lock(); continue; }
        std::deque<QJsonObject> batch;
        batch.swap(mQueue);
        const quint64 dropped = mDroppedSinceMarker;
        mDroppedSinceMarker = 0;
        const bool finishing = mFinishing;
        const bool failed = mCounters.writeFailed;
        lock.unlock();
        quint64 written = 0, lost = 0;
        bool ok = !failed;
        QString why;
        for (const auto& e : batch) {
            if (ok && writeLine(e)) { ++written; continue; }
            if (ok) { ok = false; why = QStringLiteral("write failed: ") + mFile.errorString(); }
            ++lost;
        }
        if (ok && dropped && !writeLine(QJsonObject{{"type", "overflow"}, {"utc", nowUtc()}, {"dropped", qint64(dropped)},
                                                     {"detail", "queue full: entries dropped, see the gap in seq"}})) {
            ok = false; why = QStringLiteral("write failed: ") + mFile.errorString();
        }
        lock.lock();
        mCounters.written += written;
        mCounters.lost += lost;
        if (!ok && !failed) { mCounters.writeFailed = true; if (mCounters.error.isEmpty()) mCounters.error = why; }
        if (finishing && mQueue.empty() && !mDroppedSinceMarker) break;
    }
    const Counters c = mCounters;
    const QString reason = mReason;
    lock.unlock();
    const bool complete = !c.writeFailed && c.dropped == 0 && c.lost == 0;
    const QJsonObject fin{{"type", "final"}, {"utc", nowUtc()}, {"reason", reason},
        {"entries_added", qint64(c.added)}, {"entries_written", qint64(c.written)},
        {"dropped_queue_full", qint64(c.dropped)}, {"lost_write_failed", qint64(c.lost)},
        {"write_failed", c.writeFailed}, {"error", c.error}, {"complete", complete}};
    const bool finalOk = !c.writeFailed && writeLine(fin);
    mFile.close();
    lock.lock();
    if (!finalOk && !mCounters.writeFailed) {
        mCounters.writeFailed = true;
        mCounters.error = QStringLiteral("final line not written");
    }
    mCounters.finished = true;
    mFinished = true;
}

bool DiagnosticsLog::waitFinished(int milliseconds) const
{
    const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(milliseconds);
    while (!mFinished.load() && std::chrono::steady_clock::now() < until)
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    return mFinished.load();
}

DiagnosticsLog::Counters DiagnosticsLog::counters() const
{
    std::lock_guard<std::mutex> lock(mMutex);
    return mCounters;
}

QJsonObject DiagnosticsLog::summary() const
{
    const Counters c = counters();
    return QJsonObject{{"file", c.opened ? fileName() : QString()}, {"opened", c.opened}, {"finalized", c.finished && c.opened},
        {"entries_added", qint64(c.added)}, {"entries_written", qint64(c.written)},
        {"dropped_queue_full", qint64(c.dropped)}, {"lost_write_failed", qint64(c.lost)},
        {"write_failed", c.writeFailed}, {"error", c.error},
        {"complete", c.opened && c.finished && !c.writeFailed && c.dropped == 0 && c.lost == 0}};
}
