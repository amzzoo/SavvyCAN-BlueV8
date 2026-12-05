#ifndef CAPTUREERRORSLOT_H
#define CAPTUREERRORSLOT_H

#include <QMutex>
#include <QString>
#include <atomic>

// Latest backend error for the capture status line. record() runs on the emitting
// (Reader/Diagnostics) thread and never waits for the GUI: the count is lock-free and
// exact; the text is replaced only when the lock is free at once, so under contention
// it can lag behind the count. textIndex says which error the text belongs to.
// Only this advisory text can be skipped: failure latching, health counters and
// diagnostics evidence are recorded by the connection before the signal is emitted.
struct CaptureErrorSlot {
    struct Snapshot { quint64 count = 0; quint64 textIndex = 0; QString text; };

    std::atomic<quint64> count{0}; // every error recorded
    QMutex mutex;                  // guards text and textIndex; record() only tries it
    QString text;
    quint64 textIndex = 0;         // 1-based number of the error `text` belongs to; 0 = none

    // Emitter side: never blocks. Returns whether the text was updated.
    bool record(const QString& message)
    {
        const quint64 n = count.fetch_add(1, std::memory_order_relaxed) + 1;
        if (!mutex.tryLock()) return false;
        if (n > textIndex) { text = message; textIndex = n; } // two emitters: keep the newer
        mutex.unlock();
        return true;
    }

    // GUI side: copies under the lock; callers format outside it.
    Snapshot snapshot()
    {
        Snapshot s;
        { QMutexLocker lock(&mutex); s.textIndex = textIndex; s.text = text; }
        s.count = count.load(std::memory_order_relaxed); // read after: count >= textIndex
        return s;
    }
};

#endif
