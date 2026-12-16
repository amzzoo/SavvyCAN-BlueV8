// BlueV8 issue #2 (System Load, maintainer-approved 2026-12-07); Claude Code.
// The latest System Load snapshot and the upload state, shared by the sampler, the main
// window and health.jsonl. Header only, so the PCAN diagnostics and the R2 upload window
// need no extra source file. Readers never wait: they use tryLock and skip when it is held.
#ifndef SYSTEMLOADSTATE_H
#define SYSTEMLOADSTATE_H
#include <QJsonObject>
#include <QMutex>
#include <QString>
#include <atomic>
#include <chrono>

namespace BlueV8Load {
// Same steady clock as PcanHealth::nowMs(), so mono_ms values in health.jsonl compare directly.
inline qint64 nowMs()
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}

// Unknown: not measured (no counter, no mapping, first sample, stale). NotApplicable: nothing to
// measure (latency with no I/O in that direction). Neither is ever shown or logged as safe.
enum class State { Unknown, NotApplicable, Value };
struct Metric {
    State state = State::Unknown;
    double value = 0;
    static Metric of(double v) { return {State::Value, v}; }
    static Metric na() { return {State::NotApplicable, 0}; }
    bool known() const { return state == State::Value; }
};

struct Snapshot {
    quint64 sequence = 0;     // 0: nothing sampled yet
    qint64 observedMs = -1;   // nowMs() when the sample was taken
    qint64 sampleMs = 0;      // how long taking it lasted
    quint64 failures = 0;     // samples that failed or were skipped
    int intervalMs = 2000;
    Metric cpu, memory;       // whole machine, percent
    QString disk;             // e.g. "D: (PhysicalDisk 1)"; empty when not mapped
    QString diskWhy;          // why the disk is UNKNOWN
    Metric diskActive;        // percent: 100 - PhysicalDisk % Idle Time
    Metric readLatencyMs, writeLatencyMs, readBytesPerSec, writeBytesPerSec;
    Metric queueLength;       // Current Disk Queue Length; for reference only
    Metric readsPerSec, writesPerSec; // IOPS; health.jsonl only, not on the main window (issue #22 7772990628)
    // Issue #22 7783328597: -1 without a battery or when Windows does not say; main window only.
    int batteryPercent = -1;
    bool pluggedIn = false;
    // The sampler's own cost: CPU time of its thread and the process memory it added.
    qint64 samplerCpuMs = -1;
    quint64 generation = 0;   // the sampler run that took it (Shared::generation)
    quint64 folderEpoch = 0;  // the capture folder it measured the disk for (Shared::folderEpoch)
};

// Thresholds are hints only (maintainer, issue #2): warn, high.
struct Thresholds { double warn, high; };
inline Thresholds cpuThresholds() { return {60, 85}; }
inline Thresholds memoryThresholds() { return {70, 90}; }
inline Thresholds diskActiveThresholds() { return {70, 90}; }
inline Thresholds writeLatencyThresholds() { return {15, 50}; }

enum class Level { Unknown, Ok, Warn, High };
inline Level level(const Metric& m, Thresholds t)
{
    if (!m.known()) return Level::Unknown;
    return m.value >= t.high ? Level::High : m.value >= t.warn ? Level::Warn : Level::Ok;
}
// A snapshot older than this is shown and logged as UNKNOWN, never as the last good values.
inline qint64 staleAfterMs(int intervalMs) { return qint64(intervalMs) * 3 + 1000; }

struct Shared {
    QMutex mutex;
    Snapshot latest;
    std::atomic<bool> enabled{false};
    // Upload state: any R2 network operation (upload, verify, discard) in this process.
    std::atomic<bool> networkActive{false}, networkUpload{false};
    std::atomic<qint64> networkStartedMs{-1}, networkEndedMs{-1};
    std::atomic<quint64> networkStarts{0};
    // Bumped when monitoring stops or starts: a sample from an earlier run is never published.
    std::atomic<quint64> generation{0};
    // Bumped when the capture folder changes: disk values measured for the old folder are UNKNOWN.
    std::atomic<quint64> folderEpoch{0};
    std::atomic<int> liveSamplers{0}; // sampler threads inside run(); at most one
};
inline Shared& shared() { static Shared s; return s; }

// Never blocks on a reader for long: readers hold the lock just to copy.
inline void publish(const Snapshot& s)
{
    QMutexLocker lock(&shared().mutex);
    shared().latest = s;
}
// Sampler only: false (dropped) when monitoring was stopped or restarted since this run began.
inline bool publishIfCurrent(const Snapshot& s)
{
    QMutexLocker lock(&shared().mutex);
    if (s.generation != shared().generation.load()) return false;
    shared().latest = s;
    return true;
}
// Starts a new sampler run: earlier runs' samples are dropped, the last snapshot is cleared.
inline quint64 beginGeneration()
{
    QMutexLocker lock(&shared().mutex);
    shared().latest = Snapshot{};
    return ++shared().generation;
}
inline QString folderChangedReason() { return QStringLiteral("capture folder changed; waiting for a sample of the new disk"); }
// A snapshot taken for an earlier capture folder: its disk values are not the current disk's.
inline void dropOldDisk(Snapshot* s)
{
    if (s->sequence == 0 || s->folderEpoch == shared().folderEpoch.load()) return;
    s->disk.clear();
    s->diskWhy = folderChangedReason();
    s->diskActive = s->readLatencyMs = s->writeLatencyMs = s->readBytesPerSec = s->writeBytesPerSec = s->queueLength = Metric{};
    s->readsPerSec = s->writesPerSec = Metric{};
}
// Never waits. false when the sampler is publishing at this instant (the caller skips).
inline bool tryLatest(Snapshot* out)
{
    if (!shared().mutex.tryLock()) return false;
    *out = shared().latest;
    shared().mutex.unlock();
    return true;
}
// Called by the R2 upload window on the GUI thread.
inline void networkStarted(bool upload)
{
    auto& s = shared();
    s.networkUpload = upload;
    s.networkStartedMs = nowMs();
    s.networkEndedMs = -1;
    ++s.networkStarts;
    s.networkActive = true;
}
inline void networkEnded()
{
    auto& s = shared();
    s.networkActive = false;
    s.networkEndedMs = nowMs();
}

inline QJsonValue json(const Metric& m, int decimals = 1)
{
    if (m.state == State::NotApplicable) return QStringLiteral("N/A");
    if (m.state != State::Value) return QStringLiteral("UNKNOWN");
    double scale = 1;
    for (int i = 0; i < decimals; ++i) scale *= 10;
    return double(qint64(m.value * scale + (m.value < 0 ? -0.5 : 0.5))) / scale;
}
// One health.jsonl field per line: the latest snapshot, its age, and the upload state.
inline QJsonObject healthJson(qint64 now)
{
    auto& s = shared();
    QJsonObject upload{{"active", s.networkActive.load()}, {"upload", s.networkUpload.load()},
        {"started_mono_ms", s.networkStartedMs.load()}, {"ended_mono_ms", s.networkEndedMs.load()},
        {"starts", qint64(s.networkStarts.load())}};
    QJsonObject o{{"upload", upload}};
    if (!s.enabled.load()) { o.insert("state", "off"); return o; }
    Snapshot snap;
    if (!tryLatest(&snap)) { o.insert("state", "skipped_busy"); return o; }
    if (snap.sequence == 0) { o.insert("state", "no_sample_yet"); return o; }
    dropOldDisk(&snap);
    const qint64 age = qMax<qint64>(0, now - snap.observedMs);
    const bool stale = age > staleAfterMs(snap.intervalMs);
    o.insert("state", stale ? "stale" : "on");
    o.insert("observed_mono_ms", snap.observedMs);
    o.insert("age_ms", age);
    o.insert("sample_ms", snap.sampleMs);
    o.insert("sample_failures", qint64(snap.failures));
    if (stale) return o; // never the old values as if current
    o.insert("cpu_pct", json(snap.cpu));
    o.insert("memory_pct", json(snap.memory));
    o.insert("disk", snap.disk.isEmpty() ? QJsonValue(QStringLiteral("UNKNOWN")) : QJsonValue(snap.disk));
    if (!snap.diskWhy.isEmpty()) o.insert("disk_unknown_reason", snap.diskWhy);
    o.insert("disk_active_pct", json(snap.diskActive));
    o.insert("read_latency_ms", json(snap.readLatencyMs, 2));
    o.insert("write_latency_ms", json(snap.writeLatencyMs, 2));
    o.insert("read_bytes_per_s", json(snap.readBytesPerSec, 0));
    o.insert("write_bytes_per_s", json(snap.writeBytesPerSec, 0));
    o.insert("queue_length", json(snap.queueLength, 2));
    o.insert("reads_per_s", json(snap.readsPerSec, 1));
    o.insert("writes_per_s", json(snap.writesPerSec, 1));
    return o;
}
}
#endif
