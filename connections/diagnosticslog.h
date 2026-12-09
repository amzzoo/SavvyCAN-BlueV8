#pragma once
// Issue #4 7516969432: diagnostics.jsonl, the send session's own record of its diagnostic
// requests and answers (raw request, raw answer, parsed result, time, ticket, refused / failed /
// UNKNOWN / timeout), written apart from the display. One JSON object per line: a header, the
// entries in seq order (a gap in seq is an entry dropped because the queue was full; an
// "overflow" line says how many), and a "final" line once the session has ended.
// Bounded: at most MaxQueued entries wait in memory; writing runs on its own thread, so adding
// never waits for the disk. A write failure is latched, reported and ends writing; the final
// line and summary() say so. send-session.json keeps the send counters; this file does not repeat them.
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

class DiagnosticsLog
{
public:
    // Issue #4 7535146172 part 2: the queue and the close wait are settings (BlueV8 Settings,
    // Diagnostics/RecordQueue and RecordCloseWaitMs); these are their defaults.
    static constexpr int DefaultQueueCapacity = 4096;
    // Issue #4 7522133770 item 3: how long the destructor waits for the writer.
    static constexpr int DefaultCloseWaitMs = 2000;
    static QString fileName() { return QStringLiteral("diagnostics.jsonl"); }

    explicit DiagnosticsLog(int queueCapacity = DefaultQueueCapacity, int closeWaitMs = DefaultCloseWaitMs);
    // Finishes ("record closed") and waits up to the close wait for the writer. A writer stuck in
    // the disk is neither killed nor waited for: it keeps the record's state, ends the file when
    // the disk returns and then frees it. Until then the file has no final line (UNKNOWN to the
    // session check), and summary() taken before said finalized false: never complete.
    ~DiagnosticsLog();
    DiagnosticsLog(const DiagnosticsLog&) = delete;
    DiagnosticsLog& operator=(const DiagnosticsLog&) = delete;

    // Any thread, never waits for the disk. Entries added before open() wait in the same queue.
    void add(QJsonObject entry);
    // GUI thread, once: creates <folder>/diagnostics.jsonl (never overwrites), writes the header
    // and starts the writer. False with the reason when the file cannot be created.
    bool open(const QString& folder, const QString& mode, QString* error = nullptr);
    // Any thread: no more entries; the writer writes what is queued, then the final line, and
    // closes the file. Without open() nothing is written.
    void finish(const QString& reason);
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
    // For send-session.json: file name, counters, whether the record is complete.
    QJsonObject summary() const;

    // Test seam: called by the writer before each line after the header (a disk that hangs).
    void setWriteHookForTest(std::function<void()> hook);

    struct State; // the writer's: shared with it, so it can outlive this object
private:
    const int mQueueCapacity, mCloseWaitMs;
    std::shared_ptr<State> mS;
    std::thread mThread;

public:
    // Test seams. failAfterLinesForTest: the writer fails every write after this many lines (-1:
    // never). holdWriterForTest: the writer waits while set (to fill the queue).
    std::atomic<int>& failAfterLinesForTest;
    std::atomic<bool>& holdWriterForTest;
};
