// Issue #4 7516969432, 7536403933; Claude Code. See jsonllog.h.
#include "jsonllog.h"
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <chrono>

namespace {
QString nowUtc() { return QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs); }
}

// Everything the writer uses. Shared with the writer thread, so a writer stuck in the disk keeps
// it alive after the JsonlLog is gone (issue #4 7522133770 item 3).
struct JsonlLog::State
{
    mutable std::mutex mutex;
    std::condition_variable wake;
    std::deque<QJsonObject> queue;
    quint64 seq = 0, droppedSinceMarker = 0;
    Counters counters;
    bool finishing = false;
    QString reason;
    QJsonObject finalFields;
    QFile file;              // writer thread after open()
    int linesWritten = 0;    // writer thread
    std::atomic<bool> finished{false};
    std::atomic<int> failAfterLinesForTest{-1};
    std::atomic<bool> holdWriterForTest{false};
    std::function<void()> writeHookForTest;

    bool writeLine(const QJsonObject& o); // writer thread
    void run();
};

JsonlLog::JsonlLog(const QString& fileName, int queueCapacity, int closeWaitMs)
    : mFileName(fileName), mQueueCapacity(queueCapacity < 1 ? 1 : queueCapacity), mCloseWaitMs(closeWaitMs < 0 ? 0 : closeWaitMs),
      mS(std::make_shared<State>()),
      failAfterLinesForTest(mS->failAfterLinesForTest),
      holdWriterForTest(mS->holdWriterForTest)
{
}

JsonlLog::~JsonlLog()
{
    finish(QStringLiteral("record closed"));
    mS->holdWriterForTest = false;
    mS->wake.notify_all();
    if (!mThread.joinable()) return;
    if (waitFinished(mCloseWaitMs)) mThread.join(); // done or about to return
    else mThread.detach(); // stuck in the disk: it owns the state (mS is shared) and ends by itself
}

void JsonlLog::setWriteHookForTest(std::function<void()> hook)
{
    std::lock_guard<std::mutex> lock(mS->mutex);
    mS->writeHookForTest = std::move(hook);
}

bool JsonlLog::finished() const { return mS->finished.load(); }

void JsonlLog::add(QJsonObject entry)
{
    {
        std::lock_guard<std::mutex> lock(mS->mutex);
        if (mS->finishing) return;
        ++mS->counters.added;
        entry.insert(QStringLiteral("seq"), qint64(++mS->seq));
        if (mS->queue.size() >= size_t(mQueueCapacity)) { ++mS->counters.dropped; ++mS->droppedSinceMarker; return; }
        mS->queue.push_back(std::move(entry));
    }
    mS->wake.notify_one();
}

bool JsonlLog::open(const QString& folder, QJsonObject header, QString* error)
{
    {
        std::lock_guard<std::mutex> lock(mS->mutex);
        if (mS->counters.opened || mS->finishing) { if (error) *error = QStringLiteral("record already opened or ended"); return false; }
    }
    QFile& file = mS->file;
    file.setFileName(QDir(folder).filePath(fileName()));
    if (!file.open(QIODevice::WriteOnly | QIODevice::NewOnly)) {
        const QString why = QStringLiteral("cannot create %1: %2").arg(fileName(), file.errorString());
        std::lock_guard<std::mutex> lock(mS->mutex);
        mS->counters.error = why; mS->counters.writeFailed = true;
        if (error) *error = why;
        return false;
    }
    header.insert(QStringLiteral("type"), QStringLiteral("header"));
    header.insert(QStringLiteral("opened_utc"), nowUtc());
    header.insert(QStringLiteral("session_folder"), QFileInfo(QDir::cleanPath(folder)).fileName());
    header.insert(QStringLiteral("queue_capacity"), mQueueCapacity);
    if (!mS->writeLine(header)) {
        std::lock_guard<std::mutex> lock(mS->mutex);
        mS->counters.writeFailed = true;
        if (mS->counters.error.isEmpty()) mS->counters.error = QStringLiteral("header not written: ") + file.errorString();
        if (error) *error = mS->counters.error;
        file.close();
        return false;
    }
    { std::lock_guard<std::mutex> lock(mS->mutex); mS->counters.opened = true; }
    mThread = std::thread([state = mS] { state->run(); });
    return true;
}

void JsonlLog::finish(const QString& reason, const QJsonObject& finalFields)
{
    bool opened;
    {
        std::lock_guard<std::mutex> lock(mS->mutex);
        if (mS->finishing) return;
        mS->finishing = true;
        mS->reason = reason;
        mS->finalFields = finalFields;
        opened = mS->counters.opened;
        if (!opened) { mS->counters.finished = true; mS->finished = true; }
    }
    mS->wake.notify_all();
}

bool JsonlLog::State::writeLine(const QJsonObject& o)
{
    if (linesWritten > 0) {
        std::function<void()> hook;
        { std::lock_guard<std::mutex> lock(mutex); hook = writeHookForTest; }
        if (hook) hook();
    }
    if (failAfterLinesForTest >= 0 && linesWritten >= failAfterLinesForTest) return false;
    const QByteArray line = QJsonDocument(o).toJson(QJsonDocument::Compact) + '\n';
    if (file.write(line) != line.size() || !file.flush()) return false;
    ++linesWritten;
    return true;
}

void JsonlLog::State::run()
{
    std::unique_lock<std::mutex> lock(mutex);
    for (;;) {
        wake.wait(lock, [this] { return !queue.empty() || droppedSinceMarker || finishing; });
        if (holdWriterForTest && !finishing) { lock.unlock(); std::this_thread::sleep_for(std::chrono::milliseconds(5)); lock.lock(); continue; }
        std::deque<QJsonObject> batch;
        batch.swap(queue);
        const quint64 dropped = droppedSinceMarker;
        droppedSinceMarker = 0;
        const bool finishing = this->finishing;
        const bool failed = counters.writeFailed;
        lock.unlock();
        quint64 written = 0, lost = 0;
        bool ok = !failed;
        QString why;
        for (const auto& e : batch) {
            if (ok && writeLine(e)) { ++written; continue; }
            if (ok) { ok = false; why = QStringLiteral("write failed: ") + file.errorString(); }
            ++lost;
        }
        if (ok && dropped && !writeLine(QJsonObject{{"type", "overflow"}, {"utc", nowUtc()}, {"dropped", qint64(dropped)},
                                                     {"detail", "queue full: entries dropped, see the gap in seq"}})) {
            ok = false; why = QStringLiteral("write failed: ") + file.errorString();
        }
        lock.lock();
        counters.written += written;
        counters.lost += lost;
        if (!ok && !failed) { counters.writeFailed = true; if (counters.error.isEmpty()) counters.error = why; }
        if (finishing && queue.empty() && !droppedSinceMarker) break;
    }
    const Counters c = counters;
    const QString reason = this->reason;
    QJsonObject fin = finalFields;
    lock.unlock();
    const bool complete = !c.writeFailed && c.dropped == 0 && c.lost == 0;
    const QJsonObject own{{"type", "final"}, {"utc", nowUtc()}, {"reason", reason},
        {"entries_added", qint64(c.added)}, {"entries_written", qint64(c.written)},
        {"dropped_queue_full", qint64(c.dropped)}, {"lost_write_failed", qint64(c.lost)},
        {"write_failed", c.writeFailed}, {"error", c.error}, {"complete", complete}};
    for (auto it = own.constBegin(); it != own.constEnd(); ++it) fin.insert(it.key(), it.value());
    const bool finalOk = !c.writeFailed && writeLine(fin);
    file.close();
    lock.lock();
    if (!finalOk && !counters.writeFailed) {
        counters.writeFailed = true;
        counters.error = QStringLiteral("final line not written");
    }
    counters.finished = true;
    finished = true;
}

bool JsonlLog::waitFinished(int milliseconds) const
{
    const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(milliseconds);
    while (!mS->finished.load() && std::chrono::steady_clock::now() < until)
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    return mS->finished.load();
}

JsonlLog::Counters JsonlLog::counters() const
{
    std::lock_guard<std::mutex> lock(mS->mutex);
    return mS->counters;
}

QJsonObject JsonlLog::summary() const
{
    const Counters c = counters();
    return QJsonObject{{"file", c.opened ? mFileName : QString()}, {"opened", c.opened}, {"finalized", c.finished && c.opened},
        {"entries_added", qint64(c.added)}, {"entries_written", qint64(c.written)},
        {"dropped_queue_full", qint64(c.dropped)}, {"lost_write_failed", qint64(c.lost)},
        {"write_failed", c.writeFailed}, {"error", c.error},
        {"complete", c.opened && c.finished && !c.writeFailed && c.dropped == 0 && c.lost == 0}};
}

QJsonObject DiagnosticsRecord::header(const QString& mode)
{
    return QJsonObject{{"schema", 1}, {"tool", "BlueV8 diagnostics record (issue #4)"}, {"mode", mode},
        {"privacy", "recognized vehicle identification (OBD-II 49 02 / 49 0D, UDS DID F190 / F18C / F198 anywhere in a read "
                    "answer or write, KWP 5A 90, answers to requests for them) and every answer not matched to a request of "
                    "this session: payload REDACTED, length kept; not a promise that nothing else identifies a vehicle"},
        {"attribution", "answers are recorded as matched (with request_ticket) or uncertain; unrelated answers are only in the raw capture"},
        {"note", "one JSON object per line; entries in seq order; a gap in seq is an entry dropped (queue full); "
                 "the last line is type final once the session ended; send counters are in send-session.jsonl"}};
}
