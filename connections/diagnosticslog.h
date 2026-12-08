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
#include <mutex>
#include <thread>

class DiagnosticsLog
{
public:
    static constexpr int MaxQueued = 4096;
    static QString fileName() { return QStringLiteral("diagnostics.jsonl"); }

    DiagnosticsLog() = default;
    ~DiagnosticsLog(); // finishes ("record closed") and waits for the writer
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
    bool finished() const { return mFinished.load(); }
    // Waits up to this long for finished(); for the window closing with a session still open, and tests.
    bool waitFinished(int milliseconds) const;

    struct Counters
    {
        quint64 added = 0, written = 0, dropped = 0, lost = 0; // lost: queued but not written (write failure)
        bool opened = false, writeFailed = false, finished = false;
        QString error;
    };
    Counters counters() const;
    // For send-session.json: file name, counters, whether the record is complete.
    QJsonObject summary() const;

    // Test seam: the writer fails every write after this many lines (-1: never).
    std::atomic<int> failAfterLinesForTest{-1};
    // Test seam: the writer waits while set (to fill the queue).
    std::atomic<bool> holdWriterForTest{false};

private:
    void run();
    bool writeLine(const QJsonObject& o); // writer thread

    mutable std::mutex mMutex;
    std::condition_variable mWake;
    std::deque<QJsonObject> mQueue;
    quint64 mSeq = 0, mDroppedSinceMarker = 0;
    Counters mCounters;
    bool mFinishing = false;
    QString mReason;
    QFile mFile;              // writer thread after open()
    int mLinesWritten = 0;    // writer thread
    std::thread mThread;
    std::atomic<bool> mFinished{false};
};
