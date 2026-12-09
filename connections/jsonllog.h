#pragma once
// A send session's own records, appended as they happen, apart from the display (issue #4):
// - diagnostics.jsonl (7516969432): its diagnostic requests and answers (raw request, raw answer,
//   parsed result, time, ticket, refused / failed / UNKNOWN / timeout); see DiagnosticsRecord;
// - send-session.jsonl (7536403933): its noteworthy frame results and, on the final line, its
//   send counters; see PcanSendSink.
// One JSON object per line: a header, the entries in seq order (a gap in seq is an entry dropped
// because the queue was full; an "overflow" line says how many), and a "final" line once the
// session has ended. Only new lines are written, never the whole file again (7536403933).
// Bounded: at most the queue capacity of entries wait in memory; writing runs on its own thread,
// so adding never waits for the disk (a full queue drops, it never holds the capture back). A
// write failure is latched, reported and ends writing; the final line and summary() say so.
#include <QFile>
#include <QJsonObject>
#include <QString>
#include <atomic>
#include <condition_variable>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>

class JsonlLog
{
public:
    // Issue #4 7535146172 part 2 / 7536403933: the queues and the close wait are settings (BlueV8
    // Settings: Diagnostics/RecordQueue, ActiveSend/RecordQueue, Diagnostics/RecordCloseWaitMs);
    // these are their defaults.
    static constexpr int DefaultQueueCapacity = 10000;
    // Issue #4 7522133770 item 3: how long the destructor waits for the writer (5 s, #4 7537201658).
    static constexpr int DefaultCloseWaitMs = 5000;

    explicit JsonlLog(const QString& fileName, int queueCapacity = DefaultQueueCapacity,
                      int closeWaitMs = DefaultCloseWaitMs);
    QString fileName() const { return mFileName; }
    // Finishes ("record closed") and waits up to the close wait for the writer. A writer stuck in
    // the disk is neither killed nor waited for: it keeps the record's state, ends the file when
    // the disk returns and then frees it. Until then the file has no final line (UNKNOWN to the
    // session check), and summary() taken before said finalized false: never complete.
    ~JsonlLog();
    JsonlLog(const JsonlLog&) = delete;
    JsonlLog& operator=(const JsonlLog&) = delete;

    // Any thread, never waits for the disk. Entries added before open() wait in the same queue.
    void add(QJsonObject entry);
    // GUI thread, once: creates <folder>/<fileName> (never overwrites), writes the header (the
    // given fields with type, opened_utc, session_folder and queue_capacity) and starts the
    // writer. False with the reason when the file cannot be created.
    bool open(const QString& folder, QJsonObject header, QString* error = nullptr);
    // Any thread: no more entries; the writer writes what is queued, then the final line (with
    // finalFields, e.g. the send counters), and closes the file. Without open() nothing is written.
    void finish(const QString& reason, const QJsonObject& finalFields = QJsonObject());
    // True once the final line is written (or could not be), or finish() came without open().
    bool finished() const;
    // Waits up to this long for finished(); for the window closing with a session still open, and tests.
    bool waitFinished(int milliseconds) const;
    int closeWaitMs() const { return mCloseWaitMs; } // the "diagnostics.jsonl close wait" setting

    struct Counters
    {
        quint64 added = 0, written = 0, dropped = 0, lost = 0; // lost: queued but not written (write failure)
        bool opened = false, writeFailed = false, finished = false;
        QString error;
    };
    Counters counters() const;
    // For the final line of send-session.jsonl: file name, counters, whether the record is complete.
    QJsonObject summary() const;

    // Test seam: called by the writer before each line after the header (a disk that hangs).
    void setWriteHookForTest(std::function<void()> hook);

    struct State; // the writer's: shared with it, so it can outlive this object
private:
    const QString mFileName;
    const int mQueueCapacity, mCloseWaitMs;
    std::shared_ptr<State> mS;
    std::thread mThread;

public:
    // Test seams. failAfterLinesForTest: the writer fails every write after this many lines (-1:
    // never). holdWriterForTest: the writer waits while set (to fill the queue).
    std::atomic<int>& failAfterLinesForTest;
    std::atomic<bool>& holdWriterForTest;
};

// diagnostics.jsonl: the send session's diagnostic requests and answers (issue #4 7516969432).
namespace DiagnosticsRecord {
inline QString fileName() { return QStringLiteral("diagnostics.jsonl"); }
QJsonObject header(const QString& mode); // the fields JsonlLog::open adds to
}
