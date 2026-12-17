#include "pcandiagnostics.h"
#include "capturenaming.h"
#include "../systemloadstate.h"
#include "../systemreadiness.h"
#include "../sessionacceptance.h"
#include <QCoreApplication>
#include <QDateTime>
#include <QTimeZone>
#include <QDir>
#include <QDirIterator>
#include <QDeadlineTimer>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMutexLocker>
#include <QSaveFile>
#include <QScopeGuard>
#include <QStorageInfo>
#include <QRegularExpression>
#include <QUuid>
#include <algorithm>
#include <chrono>
#include <limits>
#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX // keeps std::numeric_limits<qint64>::max() below usable
#endif
#include <qt_windows.h>
#endif

namespace {
std::atomic<qint64> guiCompleted{-1};
}
qint64 PcanHealth::nowMs()
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}
void PcanHealth::guiTickCompleted() { guiCompleted.store(nowMs(), std::memory_order_relaxed); }

namespace {
// One consistent (PCAN timestamp, host steady ms) pair of the last frame; null when none or unstable.
QJsonValue clockPair(const PcanHealth::State& s)
{
    for (int attempt = 0; attempt < 4; ++attempt) {
        const auto before = s.clockSequence.load();
        if (before & 1) continue;
        const qint64 pcan = s.clockPcanUs.load(), host = s.clockHostMs.load();
        if (before != s.clockSequence.load()) continue;
        if (host < 0) return QJsonValue();
        return QJsonObject{{"pcan_us", pcan}, {"host_mono_ms", host}};
    }
    return QJsonValue(); // the Reader kept writing; the next sample tries again
}
QJsonValue firstClockPair(const PcanHealth::State& s)
{
    const qint64 host = s.firstClockHostMs.load();
    if (host < 0) return QJsonValue();
    return QJsonObject{{"pcan_us", s.firstClockPcanUs.load()}, {"host_mono_ms", host}};
}
}

QJsonObject PcanHealth::softwareInfo()
{
#ifdef BLUEV8_BUILD_SHA
    const QString sha = QStringLiteral(BLUEV8_BUILD_SHA);
#else
    const QString sha;
#endif
    const QString version = QCoreApplication::applicationVersion();
    return QJsonObject{{"build_sha", sha.isEmpty() ? QStringLiteral("UNKNOWN") : sha},
                       {"app_version", version.isEmpty() ? QStringLiteral("UNKNOWN") : version},
                       {"qt_runtime", QString::fromLatin1(qVersion())}, {"qt_build", QStringLiteral(QT_VERSION_STR)},
                       {"executable", QFileInfo(QCoreApplication::applicationFilePath()).fileName()}};
}

QJsonObject PcanHealth::hostTime(const QDateTime& utc)
{
    const QTimeZone zone = QTimeZone::systemTimeZone();
    const QDateTime local = utc.toTimeZone(zone);
    return QJsonObject{{"utc", utc.toUTC().toString(Qt::ISODateWithMs)},
                       {"local", local.toString(Qt::ISODateWithMs)}, // includes the UTC offset
                       {"utc_offset_s", zone.offsetFromUtc(utc)},
                       {"time_zone_id", QString::fromUtf8(zone.id())},
                       {"time_zone_abbreviation", zone.abbreviation(utc)},
                       {"daylight_saving", zone.isDaylightTime(utc)}};
}

QJsonObject PcanHealth::clockDomains()
{
    return QJsonObject{
        {"started_utc/ended_utc/utc", "Windows system clock (UTC); may be adjusted by the user or time sync"},
        {"*_mono_ms/mono_ms/host_mono_ms", "this process's steady clock in ms; never adjusted; its zero is unrelated to any other clock"},
        {"pcan_us", "PCAN-Basic receive timestamp of a frame: microseconds since Windows started, from the PCAN driver"},
        {"TRC STARTTIME", "written by the PCAN driver into each TRC volume; record offsets are ms from that volume's own STARTTIME "
                          "(to be confirmed with real segmented files before converting across volumes)"},
        {"pairs", "health.jsonl clock_last_frame and session.json clock_first_frame/clock_last_frame pair a frame's pcan_us with "
                  "host_mono_ms read right after CAN_Read returned; the gap between the two is unknown (driver queueing, "
                  "scheduling) and is not corrected"}};
}
const char* PcanHealth::finalDrainName(int exit)
{
    switch (exit) {
    case 1: return "queue_empty_observed";
    case 2: return "read_call_limit_reached";
    case 3: return "ended_by_error_or_release";
    default: return "not_run";
    }
}

const char* PcanHealth::operationName(Operation op)
{
    switch (op) {
    case Operation::Read: return "CAN_Read";
    case Operation::Write: return "CAN_Write";
    case Operation::TraceCheck: return "Get Trace status";
    case Operation::StatusCheck: return "CAN_GetStatus";
    case Operation::TraceOff: return "Trace OFF";
    case Operation::EventUnregister: return "Unregister ReceiveEvent";
    case Operation::Uninitialize: return "CAN_Uninitialize";
    case Operation::Naming: return "Trace file naming";
    case Operation::JournalClose: return "Startup journal closing";
    case Operation::Diagnostics: return "Diagnostics closing";
    default: return "Idle";
    }
}
namespace {
QJsonObject runtimeEvidence(const PcanHealth::State& s)
{
    const auto sequence = s.operationSequence.load();
    const auto op = s.operation.load(); const auto started = s.operationStarted.load();
    const bool stable = !(sequence & 1) && sequence == s.operationSequence.load();
    // Publication gate: piStop stores the read count before the exit, so the count is
    // read only after a published exit; before that it is -1, never a newer stray value.
    const int drainExit = s.finalDrainExit.load();
    QJsonObject result{{"operation", stable ? PcanHealth::operationName(op) : "UNKNOWN"},
        {"operation_started_ms", started}, {"operation_fields_stable", stable},
        {"read_overrun_occurrences", qint64(s.overruns.load())},
        {"read_qoverrun_occurrences", qint64(s.queueOverruns.load())},
        {"raw_health_text_not_saved", qint64(s.rawHealthNotSaved.load())},
        {"event_observations", qint64(s.sampledEvents.load())},
        {"display_was_suspended", s.displayWasSuspended.load()},
        {"trace_ready_mono_ms", s.traceReadyAt.load()},
        {"capture_stop_requested_mono_ms", s.captureStopRequestedAt.load()},
        {"last_error_hex", QString("%1").arg(s.lastError.load(),8,16,QChar('0'))},
        {"final_drain_exit", PcanHealth::finalDrainName(drainExit)},
        {"final_drain_reads", drainExit ? s.finalDrainReads.load() : -1},
        {"event_preservation", "latest sampled text only; intermediate observations not saved"}};
    QMutexLocker lock(&s.textMutex);
    result.insert("latest_event", s.latestEvent); result.insert("last_failure", s.lastFailure);
    result.insert("storage_last_alert", s.storageLastAlert);
    return result;
}
}

PcanDiagnostics::PcanDiagnostics(QString directory, QJsonObject metadata,
    std::shared_ptr<PcanHealth::State> state, std::function<int()> depth, int capacity, SinkFactory sink)
    : mDirectory(std::move(directory)), mMetadata(std::move(metadata)), mState(std::move(state)),
      mDepth(std::move(depth)), mCapacity(capacity), mSinkFactory(std::move(sink)) {}
PcanDiagnostics::~PcanDiagnostics() { if (isRunning()) { requestStop(); wait(); } }
bool PcanDiagnostics::quiesceStorage(unsigned long timeoutMs)
{
    QDeadlineTimer deadline{qint64(timeoutMs)};
    QMutexLocker lock(&mStorageMutex);
    mStorageEnabled = false;
    while (mStorageInFlight && !deadline.hasExpired()) mStorageIdle.wait(&mStorageMutex, deadline);
    return !mStorageInFlight;
}
void PcanDiagnostics::requestStop()
{
    // No wait here: the Diagnostics thread completes any real observation and
    // then writes final metadata. Trace naming uses quiesceStorage separately.
    { QMutexLocker lock(&mStorageMutex); mStorageEnabled = false; }
    QMutexLocker lock(&mMutex);
    if (!mStop) {
#ifdef BLUEV8_PCAN_TEST_HOOKS
        if (mStopRequestedHookForTest) mStopRequestedHookForTest();
#endif
        mStopRequestedAt = PcanHealth::nowMs();
        if (mEndedUtc.isEmpty()) {
            mEndedUtc = QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs);
            mEndedMono = mStopRequestedAt; mEndReason = "diagnostics_stopped";
        }
    }
    mStop = true;
    mWake.wakeAll();
}
bool PcanDiagnostics::refreshFinalState()
{
    // Owner serializes calls and has joined the previous run. No Reader or GUI I/O.
    if (isRunning() || mFinalAttemptedRevision.load() == mState->finalRevision.load()) return false;
    mRefreshOnly = true;
    start(QThread::NormalPriority); // as in PCANBasicConnection::piStarted: the owner waits for it
    return true;
}
PcanDiagnostics::Startup PcanDiagnostics::waitUntilReady(unsigned long timeoutMs)
{
    QDeadlineTimer deadline{qint64(timeoutMs)};
    QMutexLocker lock(&mMutex);
    while (mStartup == Startup::Waiting && !deadline.hasExpired()) mReadyWake.wait(&mMutex, deadline);
    return mStartup;
}
void PcanDiagnostics::markEnded(const QString& reason, const QString& utc, qint64 monoMs)
{
    QMutexLocker lock(&mMutex);
    if (!mEndedUtc.isEmpty()) return;
    mEndedUtc = utc.isEmpty() ? QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs) : utc;
    mEndedMono = monoMs < 0 ? PcanHealth::nowMs() : monoMs;
    mEndReason = reason;
    mFirstEndEvidence = {{"trace_final", finalTrace()},
        {"resource_release_unknown", mState->releaseUnknown.load()},
        {"capture_failure", mState->captureFailure.load()},
        {"last_error", qint64(mState->lastError.load())},
        {"last_error_ms", mState->lastErrorAt.load()}};
    QMutexLocker text(&mState->textMutex);
    mFirstEndEvidence.insert("last_failure", mState->lastFailure);
}
void PcanDiagnostics::addMetadata(const QString& key, const QJsonValue& value)
{
    QMutexLocker lock(&mMutex);
    mLateMetadata.insert(key, value);
}
bool PcanDiagnostics::stopped() const
{
    QMutexLocker lock(&mMutex);
    return mStop;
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
    const auto lastReadOK = s.lastReadOK.load();
    const bool busyAfter = s.readInProgress.load();
    const bool stable = !busyBefore && !busyAfter && !(sequenceBefore & 1) && sequenceBefore == s.readSequence.load();
    const auto gui = guiCompleted.load(std::memory_order_relaxed);
    const auto trace = s.traceChecked.load();
    const int depth = mDepth();
    mQueueObservedPeak = qMax(mQueueObservedPeak, depth);
    const auto errorSequence = s.errorSequence.load();
    const auto lastError = s.lastError.load();
    const auto lastErrorAt = s.lastErrorAt.load();
    const bool errorStable = !(errorSequence & 1) && errorSequence == s.errorSequence.load();
    QJsonObject o{{"session_id", mMetadata.value("session_id")}, {"sequence", qint64(++mSequence)}, {"utc", QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs)},
        {"mono_ms", now}, {"interval_ms", interval}, {"missed_periods", qint64(missed)}, {"missed_total", qint64(mMissed)},
        {"reader_active", s.readerActive.load()}, {"reader_progress_ms", s.readerProgress.load()},
        {"read_sequence", qint64(sequenceBefore)}, {"read_fields_stable", stable},
        {"read_in_progress", busyBefore || busyAfter}, {"read_start_ms", started}, {"read_complete_ms", completed},
        {"read_in_progress_ms", (busyBefore && started >= 0) ? qMax<qint64>(0, now-started) : 0},
        {"read_ok", qint64(ok)}, {"read_empty", qint64(empty)}, {"read_errors", qint64(errors)},
        {"last_successful_read_ms", lastReadOK}, {"max_drain_ms", s.maxDrainMs.load()},
        {"last_read_error", qint64(lastReadError)}, {"max_read_ms", maxReadMs},
        {"received", qint64(s.received.load())}, {"display_dropped", qint64(s.dropped.load())},
        {"gui_completed_ms", gui}, {"gui_age_ms", gui < 0 ? -1 : qMax<qint64>(0, now-gui)},
        {"queue_depth_approx", depth}, {"queue_observed_peak_approx", mQueueObservedPeak}, {"queue_capacity", mCapacity},
        {"trace_active_observed", s.traceActive.load()}, {"trace_status", qint64(s.traceStatus.load())},
        {"trace_checked_ms", trace}, {"trace_check_age_ms", trace < 0 ? -1 : qMax<qint64>(0, now-trace)},
        {"last_error", qint64(lastError)}, {"last_error_ms", lastErrorAt}, {"error_fields_stable", errorStable},
        {"data_frames", qint64(s.dataFrames.load())}, {"status_frames", qint64(s.statusFrames.load())},
        {"error_frames", qint64(s.errorFrames.load())}, {"rtr_frames", qint64(s.rtrFrames.load())},
        {"runtime_evidence", runtimeEvidence(s)}, {"trace_final", finalTrace()}, {"capture_failure", s.captureFailure.load()},
        {"resource_release_unknown", s.releaseUnknown.load()},
        {"startup_timed_out", s.startupTimedOut.load()}, {"previous_write_ms", mLastWriteMs}, {"max_write_ms", mMaxWriteMs},
        {"diagnostic_incomplete", s.incomplete.load()}, {"write_errors", qint64(s.writeErrors.load())},
        {"last_write_error", mLastWriteError}, {"clock_last_frame", clockPair(s)},
        // Issue #17: send confirmation and diagnostic outcomes of a send session (0 in a capture).
        {"tx_accepted", qint64(s.txAccepted.load())}, {"tx_confirmed", qint64(s.txConfirmed.load())},
        {"diagnostic_responses", qint64(s.diagResponses.load())}, {"diagnostic_timeouts", qint64(s.diagTimeouts.load())},
        {"tx_ack_errors", qint64(s.txAckErrors.load())},
        // Issue #2 System Load: the sampler's latest snapshot and the upload state; tryLock, never waits.
        {"system_load", BlueV8Load::healthJson(now)}};
    const auto storage = storageObservation();
    for (auto it = storage.begin(); it != storage.end(); ++it) o.insert(it.key(), it.value());
    return o;
}
QJsonObject PcanDiagnostics::storageObservation() const
{
    const auto& s = *mState;
    const int files = s.storageFileState.load();
    QJsonObject o{{"storage_checked_ms", s.storageChecked.load()},
        {"storage_space_state", s.storageSpaceState.load()},
        {"storage_bytes_available", s.storageBytesAvailable.load()},
        {"storage_file_state", files}, {"trace_file_state", files}, // retain the existing health.jsonl name
        {"trace_volume_count", files == 1 || files == 2 ? QJsonValue(qint64(s.traceVolumes.load())) : QJsonValue()},
        {"trace_total_bytes", s.traceBytes.load()},
        {"trace_last_growth_ms", s.traceLastGrowth.load()},
        {"storage_query_in_progress", s.storageInProgress.load()},
        {"storage_alert_latched", s.storageAlertLatched.load()},
        {"storage_alert_first_ms", s.storageAlertFirstMs.load()},
        {"trace_size_query_failures", qint64(s.traceSizeQueryFailures.load())}};
    QMutexLocker lock(&s.textMutex);
    o.insert("storage_last_alert", s.storageLastAlert);
    return o;
}
qint64 PcanDiagnostics::storageNow() const
{
#ifdef BLUEV8_PCAN_TEST_HOOKS
    if (mStorageClockForTest) return mStorageClockForTest();
#endif
    return PcanHealth::nowMs();
}
QString PcanHealth::storageContext(const State& s, qint64 now)
{
    const qint64 checked = s.storageChecked.load();
    if (checked < 0) return QStringLiteral("disk space not measured yet");
    const qint64 age = qMax<qint64>(0, now - checked);
    const qint64 available = s.storageBytesAvailable.load();
    const QString value = s.storageSpaceState.load() == 3 || available < 0 ? QStringLiteral("disk space query failed")
        : QStringLiteral("disk free %1 MiB%2").arg(available / (1024 * 1024))
              .arg(available < Readiness::criticalSpaceBytes ? QStringLiteral(" (below 256 MiB, low)")
                   : available < Readiness::lowSpaceBytes ? QStringLiteral(" (below 1 GiB, may be insufficient)") : QString());
    return QStringLiteral("%1, observed %2 ms ago%3").arg(value).arg(age)
        .arg(age > storageStaleMs ? QStringLiteral(" (STALE)") : QString());
}
QString PcanDiagnostics::storageContext() const { return PcanHealth::storageContext(*mState, storageNow()); }
bool PcanDiagnostics::storageDue(qint64 now) const
{
    return mLastStorageRun < 0 || now - mLastStorageRun >= 10000;
}
namespace {
// Size of one Trace volume from a short-lived read handle; bytes < 0 means unknown.
// Not QFileDevice::size(): on Windows, Qt 6.8.3 returns 0 when the metadata query
// fails and keeps the error inside the file engine, so a failed query would look like
// a real empty volume.
struct VolumeSize { qint64 bytes = -1; QString failure; };
#ifdef Q_OS_WIN
// Win32 file APIs stop at MAX_PATH unless the process is long-path aware (not this
// app) or the path is in extended-length form. Qt's directory scan already uses that
// form, so without it a long session path listed volumes whose size query then
// failed. This is the Win32 probe's limit, separate from any SDK Trace path limit.
QString win32ProbePath(const QString& path)
{
    QString native = QDir::toNativeSeparators(QDir::cleanPath(QFileInfo(path).absoluteFilePath()));
    if (native.size() < MAX_PATH || native.startsWith(QStringLiteral("\\\\?\\"))) return native;
    return native.startsWith(QStringLiteral("\\\\")) ? QStringLiteral("\\\\?\\UNC\\") + native.mid(2) // \\server\share
                                                : QStringLiteral("\\\\?\\") + native;
}
#endif
VolumeSize probeVolumeSize(const QString& path)
{
#ifdef Q_OS_WIN
    // Same access and sharing as QFile::open(ReadOnly); the SDK writer is unaffected.
    const QString probe = win32ProbePath(path);
    const HANDLE handle = CreateFileW(reinterpret_cast<const wchar_t*>(probe.utf16()),
        GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (handle == INVALID_HANDLE_VALUE) return {-1, QStringLiteral("open error %1").arg(GetLastError())};
    BY_HANDLE_FILE_INFORMATION info{};
    const bool queried = GetFileInformationByHandle(handle, &info) != FALSE;
    const DWORD error = queried ? ERROR_SUCCESS : GetLastError();
    CloseHandle(handle);
    if (!queried) return {-1, QStringLiteral("size error %1").arg(error)};
    return {qint64((quint64(info.nFileSizeHigh) << 32) | info.nFileSizeLow), QString()};
#else
    // Non-Windows builds only run the Fake tests.
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) return {-1, QStringLiteral("open error %1").arg(int(file.error()))};
    return {file.size(), QString()};
#endif
}
}
void PcanDiagnostics::monitorStorage(qint64 now)
{
    Q_UNUSED(now);
    if (stopped()) return;
    {
        QMutexLocker lock(&mStorageMutex);
        if (!mStorageEnabled || mStorageInFlight) return;
        mStorageInFlight = true;
    }
    mState->storageInProgress = true;
    auto completed = qScopeGuard([this] {
        mLastStorageRun = storageNow(); // cooldown starts after completion; missed cycles are skipped
        mState->storageInProgress = false;
        QMutexLocker lock(&mStorageMutex);
        mStorageInFlight = false;
        mStorageIdle.wakeAll();
    });
    // No mutex is held during filesystem work. Once admitted, finish and publish
    // the observation even if Stop arrives; cancellation is not a query failure.
    auto& state = *mState;
    int space = 3; // explicit query failure, not low disk
    qint64 available = -1;
    const QStorageInfo volume(mDirectory);
    if (volume.isValid() && volume.isReady()) {
        available = volume.bytesAvailable();
        if (available >= 0) space = available < qint64(256) * 1024 * 1024 ? 2 : 1;
    }
    // This session's own raw and renamed PCAN TRC segments only.
    int files = 3; // query failed
    qint64 total = -1;
    quint64 count = 0;
    bool regressed = false;
    QString sizeFailure;
    const QFileInfo directory(mDirectory);
    if (directory.isDir() && directory.isReadable() &&
        !directory.isSymLink() && !directory.isJunction()) {
        const QDir dir(mDirectory);
        const QString prefix = mMetadata.value("trace_filename_prefix").toString();
        const QRegularExpression expected(QStringLiteral("^(?:PCAN_USBBUS1|%1PCAN_USBBUS1)(?:_[0-9]+)?\\.trc$")
            .arg(QRegularExpression::escape(prefix)), QRegularExpression::CaseInsensitiveOption);
#ifdef BLUEV8_PCAN_TEST_HOOKS
        if (mStorageScanHook) mStorageScanHook();
#endif
        total = 0;
        for (const auto& entry : dir.entryInfoList(QDir::Files | QDir::NoSymLinks, QDir::Name)) {
            if (!expected.match(entry.fileName()).hasMatch()) continue;
            // Directory enumeration metadata may lag for a volume the SDK still holds
            // open, so only a handle query counts. A failed query makes the whole cycle
            // a query failure (count null, total -1, DEC-D2-CLOSE-STORAGE): never a valid
            // 0 and never a directory-size substitute that could fake a regression.
            const QString path = entry.absoluteFilePath();
#ifdef BLUEV8_PCAN_TEST_HOOKS
            const VolumeSize size = mTraceSizeProbeForTest
                ? VolumeSize{mTraceSizeProbeForTest(path), QStringLiteral("test hook")} : probeVolumeSize(path);
#else
            const VolumeSize size = probeVolumeSize(path);
#endif
            if (size.bytes < 0) {
                ++state.traceSizeQueryFailures;
                sizeFailure = entry.fileName() + QStringLiteral(": ") + size.failure;
                files = 3; total = -1; break;
            }
            if (total > std::numeric_limits<qint64>::max() - size.bytes) {
                files = 3; total = -1; break;
            }
            total += size.bytes;
            ++count;
        }
        if (total >= 0) {
            const quint64 received = state.received.load();
            // Bytes or volumes going backwards (deleted, truncated, quarantined) is
            // never normal for an append-only session directory.
            regressed = mPreviousTraceBytes >= 0 && (total < mPreviousTraceBytes || count < mPreviousVolumes);
            if (regressed) {
                mNoGrowthCycles = 0;
            } else if (mPreviousTraceBytes >= 0 && total > mPreviousTraceBytes) {
                state.traceLastGrowth = PcanHealth::nowMs(); // observed growth, not file mtime
                mNoGrowthCycles = 0;
            } else if (mPreviousTraceBytes >= 0 && received > mPreviousReceived &&
                       total == mPreviousTraceBytes) {
                ++mNoGrowthCycles;
            } else {
                mNoGrowthCycles = 0;
            }
            files = regressed || mNoGrowthCycles >= 3 ? 2 : 1;
            mPreviousTraceBytes = total;
            mPreviousReceived = received;
            mPreviousVolumes = count;
        }
    }
    if (files == 3) { // A failed query is NOT a zero-growth observation.
        mNoGrowthCycles = 0; mPreviousTraceBytes = -1; mPreviousVolumes = 0;
    }
    int latch = 0;
    if (space == 2) latch |= PcanHealth::State::StorageLowSpace;
    if (space == 3 || files == 3) latch |= PcanHealth::State::StorageQueryFailed;
    if (files == 2 && !regressed) latch |= PcanHealth::State::StorageNoGrowth;
    if (regressed) latch |= PcanHealth::State::StorageRegression;
    if (latch && !state.storageAlertLatched.fetch_or(latch)) {
        qint64 unset = -1;
        state.storageAlertFirstMs.compare_exchange_strong(unset, storageNow());
    }
    state.storageBytesAvailable = available;
    state.storageSpaceState = space;
    state.traceVolumes = count;
    state.traceBytes = total;
    state.storageFileState = files;
    state.storageChecked = storageNow();

    // Sticky, bounded last warning survives diagnostic sink failure.
    QString warning;
    if (space == 2) warning = QStringLiteral("Trace disk space low (<256 MiB)");
    else if (space == 3) warning = QStringLiteral("Trace disk space query failed");
    if (files == 3) warning += (warning.isEmpty() ? QString() : QStringLiteral("; ")) +
        (sizeFailure.isEmpty() ? QStringLiteral("Trace volume query failed")
                               : QStringLiteral("Trace volume size query failed (%1)").arg(sizeFailure));
    else if (regressed) warning += (warning.isEmpty() ? QString() : QStringLiteral("; ")) +
        QStringLiteral("Trace files SUSPECT: total bytes or volume count decreased");
    else if (files == 2) warning += (warning.isEmpty() ? QString() : QStringLiteral("; ")) +
        QStringLiteral("Trace files SUSPECT: received frames increasing without observed growth");
    if (!warning.isEmpty()) {
        QMutexLocker lock(&state.textMutex);
        state.storageLastAlert = warning;
    }
    // Status remains readable via atomics even when health.jsonl is not writable.
    if ((space != mPreviousSpaceState || files != mPreviousFileState) && !warning.isEmpty())
        emit diagnosticError("PCAN Trace storage advisory (completeness UNKNOWN): " + warning);
    mPreviousSpaceState = space;
    mPreviousFileState = files;
}
void PcanDiagnostics::writeFailure(const QString& reason)
{
    mState->incomplete = true;
    ++mState->writeErrors;
    mLastWriteError = reason;
    { QMutexLocker lock(&mMutex);
      if (mStartup == Startup::Waiting) { mStartup = Startup::Failed; mReadyWake.wakeAll(); } }
    emit diagnosticError("PCAN diagnostic evidence incomplete: " + reason);
}
bool PcanDiagnostics::saveMetadata(bool finished)
{
    // Issue #19 item 7: a final state counts as written only once it is on disk; a failed write is
    // tried again by the next refreshFinalState().
    const auto revision = mState->finalRevision.load();
    auto o = mMetadata;
    o.insert("schema", 2);
    o.insert("recovery_protocol", 1);
    o.insert("lock_file", "active.lock");
    o.insert("recovery_status", "not_needed");
    o.insert("interrupted", false);
    o.insert("diagnostic_incomplete", mState->incomplete.load());
    o.insert("write_errors", qint64(mState->writeErrors.load()));
    o.insert("last_write_error", mLastWriteError);
    o.insert("closed_normally", finished);
    o.insert("samples", qint64(mSequence));
    o.insert("missed_total", qint64(mMissed));
    o.insert("tail_missed_periods", qint64(mTailMissed));
    { QMutexLocker lock(&mMutex);
      o.insert("stop_requested_ms", mStopRequestedAt);
      o.insert("first_end_evidence", mFirstEndEvidence);
      for (auto it = mLateMetadata.constBegin(); it != mLateMetadata.constEnd(); ++it) o.insert(it.key(), it.value());
      if (!mEndedUtc.isEmpty()) {
          o.insert("ended_utc", mEndedUtc); o.insert("ended_mono_ms", mEndedMono); o.insert("end_reason", mEndReason);
          // Issue #16: the capture's end in local time and its duration, Start to the session's first
          // end on the steady clock: the <seconds>s of the folder name (capturenaming.h).
          o.insert("capture_ended_local", CaptureNaming::localIso(QDateTime::fromString(mEndedUtc, Qt::ISODateWithMs)));
          const qint64 started = mMetadata.value("started_mono_ms").toInteger(-1);
          if (started >= 0 && mEndedMono >= started) {
              o.insert("capture_duration_ms", mEndedMono - started);
              o.insert("capture_duration_s", CaptureNaming::durationSeconds(mEndedMono - started));
          }
      }
    }
    o.insert("trace_final", finalTrace());
    o.insert("runtime_evidence", runtimeEvidence(*mState));
    o.insert("queue_observed_peak_approx", mQueueObservedPeak);
    o.insert("recovered_sessions", qint64(mRecovered));
    o.insert("capture_completeness", "UNKNOWN");
    o.insert("startup_timed_out", mState->startupTimedOut.load());
    o.insert("max_write_ms", mMaxWriteMs);
    // Final atomic observations, not another nominal one-second sample.
    QJsonObject finalState{{"capture_failure", mState->captureFailure.load()},
        {"trace_ready_mono_ms", mState->traceReadyAt.load()},
        {"capture_stop_requested_mono_ms", mState->captureStopRequestedAt.load()},
        {"trace_files_abandoned_for_shutdown", mState->traceFilesAbandoned.load()},
        {"resource_release_unknown", mState->releaseUnknown.load()}, {"reader_active", mState->readerActive.load()},
        {"last_error", qint64(mState->lastError.load())}, {"read_ok", qint64(mState->readOK.load())},
        {"read_empty", qint64(mState->readEmpty.load())}, {"read_errors", qint64(mState->readErrors.load())},
        {"received", qint64(mState->received.load())}, {"display_dropped", qint64(mState->dropped.load())},
        {"data_frames", qint64(mState->dataFrames.load())}, {"status_frames", qint64(mState->statusFrames.load())},
        {"error_frames", qint64(mState->errorFrames.load())}, {"rtr_frames", qint64(mState->rtrFrames.load())},
        {"last_successful_read_ms", mState->lastReadOK.load()}, {"max_drain_ms", mState->maxDrainMs.load()},
        {"last_error_ms", mState->lastErrorAt.load()}};
    const auto storage = storageObservation();
    for (auto it = storage.begin(); it != storage.end(); ++it) finalState.insert(it.key(), it.value());
    o.insert("final_state", finalState);
    o.insert("clock_first_frame", firstClockPair(*mState));
    o.insert("clock_last_frame", clockPair(*mState));
    {
        QMutexLocker lock(&mState->textMutex);
        o.insert("pcan_identity", mState->pcanIdentity.isEmpty()
            ? QJsonValue(QStringLiteral("UNKNOWN (not read: the channel was not initialized)")) : QJsonValue(mState->pcanIdentity));
    }
    QSaveFile file(QDir(mDirectory).filePath("session.json"));
    const auto data = QJsonDocument(o).toJson();
#ifdef BLUEV8_PCAN_TEST_HOOKS
    if (finished && mFailFinalSaveForTest && mFailFinalSaveForTest()) {
        writeFailure(QStringLiteral("session.json: final write failed (test)"));
        mFinalSaveFailed = true;
        return false;
    }
#endif
    if (!file.open(QIODevice::WriteOnly) || file.write(data) != data.size() || !file.commit()) {
        writeFailure("session.json: " + file.errorString());
        if (finished) mFinalSaveFailed = true;
        return false;
    }
    if (finished) { mFinalAttemptedRevision = revision; mFinalSaveFailed = false; }
    return true;
}
void PcanDiagnostics::run()
{
    QLockFile active(QDir(mDirectory).filePath("active.lock"));
    active.setStaleLockTime(0); // long-lived session: never infer staleness from elapsed wall time
    const bool locked = active.tryLock(0);
    if (!locked) writeFailure("active.lock unavailable; diagnostic files disabled");
    if (mRefreshOnly) {
        if (locked) saveMetadata(true);
        else mFinalAttemptedRevision = mState->finalRevision.load();
        return; // do not reopen/truncate health.jsonl or run recovery/sampling again
    }
    const bool metadataOK = locked && saveMetadata(false);
    const auto path = QDir(mDirectory).filePath("health.jsonl");
    std::unique_ptr<QIODevice> sink;
    if (locked) sink = mSinkFactory ? mSinkFactory(path) : std::make_unique<QFile>(path);
    bool writable = locked && sink && sink->open(QIODevice::WriteOnly | QIODevice::NewOnly);
    if (!writable) writeFailure("health.jsonl open failed");
    {
        QMutexLocker lock(&mMutex);
        mStartup = metadataOK && writable ? Startup::Ready : Startup::Failed;
        mReadyWake.wakeAll();
    }
    // Construct after Ready notification. One direct child per sampling cycle;
    // no recursive scan and no recovery I/O on Reader/GUI threads.
    QDirIterator recovery(QFileInfo(mDirectory).absolutePath(), QDir::Dirs | QDir::NoDotAndDotDot | QDir::NoSymLinks);
    for (;;) {
        { QMutexLocker lock(&mMutex); if (mStop) break; }
        auto snapshot = sample(PcanHealth::nowMs());
        retain(snapshot); // Memory evidence remains available even while the disk stalls.
        if (!stopped() && mState->traceActive.load() &&
            storageDue(PcanHealth::nowMs()))
            monitorStorage(PcanHealth::nowMs());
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
                if (locked) saveMetadata(false);
            }
        }
        if (!stopped() && recovery.hasNext()) {
            recovery.next();
            if (!stopped()) recoverSession(recovery.fileInfo());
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
    { QMutexLocker lock(&mMutex);
      if (mEndedUtc.isEmpty()) { // standalone diagnostics callers (not a capture end timestamp)
          mEndedUtc = QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs);
          mEndedMono = mStopRequestedAt; mEndReason = "diagnostics_stopped";
      }
    }
    if (locked) saveMetadata(true); // active lock lives through this commit, including slow/failing I/O
}

namespace {
// marked: a folder already marked interrupted that still has its name at Start (a session's
// diagnostics thread marks such folders and does not rename them; issue #18 7586310248 b).
QJsonObject readRecoveryMetadata(const QString& directory, bool marked = false)
{
    const QFileInfo info(QDir(directory).filePath("session.json"));
    if (!info.isFile() || info.isSymLink() || info.isJunction() || info.size() > 1024*1024) return {};
    QFile file(info.filePath());
    if (!file.open(QIODevice::ReadOnly)) return {};
    QJsonParseError error;
    const auto doc = QJsonDocument::fromJson(file.readAll(), &error);
    if (error.error != QJsonParseError::NoError || !doc.isObject()) return {};
    const auto o = doc.object();
    const auto id = o.value("session_id").toString();
    const auto uuid = QUuid(id.right(36));
    // The folder is its session's: named by session_id (before issue #4 7540360218), or still
    // bearing its name at Start (session_folder_at_start; a crash leaves it unrenamed).
    const QJsonValue folder(QFileInfo(directory).fileName());
    if (uuid.isNull() || uuid.toString(QUuid::WithoutBraces) != id.right(36) ||
        o.value("schema") != QJsonValue(2) || o.value("recovery_protocol") != QJsonValue(1) || o.value("lock_file") != QJsonValue("active.lock") ||
        (o.value("session_id") != folder && o.value("session_folder_at_start") != folder) ||
        !o.value("closed_normally").isBool() || o.value("closed_normally").toBool() ||
        !o.value("interrupted").isBool()) return {};
    if (!marked && (o.value("interrupted").toBool() || o.value("recovery_status") != QJsonValue("not_needed"))) return {};
    if (marked && (!o.value("interrupted").toBool() || o.value("recovery_status") != QJsonValue("recovered_interrupted") ||
                   o.value("session_folder_at_start") != folder)) return {};
    return o;
}

// Issue #18 7586310248 b: the end of an interrupted session: the time of the last record of its
// last TRC volume with one (PC local time), else the last change of its files.
QDateTime interruptedEnd(const QString& directory, const QString& prefix, QString* from)
{
    const QRegularExpression own(QStringLiteral("^(?:%1)?PCAN_USBBUS1(?:_([0-9]+))?\\.trc$").arg(QRegularExpression::escape(prefix)),
                                 QRegularExpression::CaseInsensitiveOption);
    QList<QPair<qint64, QString>> volumes;
    QDateTime changed;
    for (const QFileInfo& f : QDir(directory).entryInfoList(QDir::Files | QDir::Hidden | QDir::System)) {
        if (f.isSymLink() || f.fileName() == QLatin1String("active.lock")) continue;
        if (!changed.isValid() || f.lastModified() > changed) changed = f.lastModified();
        const auto m = own.match(f.fileName());
        if (m.hasMatch()) volumes.append({m.captured(1).isEmpty() ? 0 : m.captured(1).toLongLong(), f.filePath()});
    }
    std::sort(volumes.begin(), volumes.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
    for (const auto& v : std::as_const(volumes)) {
        const QDateTime last = Acceptance::lastRecordTime(v.second);
        if (last.isValid()) { *from = QStringLiteral("last TRC record"); return last; }
    }
    *from = QStringLiteral("last file change (no TRC record)");
    return changed;
}
QJsonObject traceOperation(const PcanHealth::TraceOperation& op)
{
    const bool completed = op.completed.load();
    const bool valid = completed && op.valueValid.load();
    return {{"attempted", op.attempted.load()}, {"completed", completed},
        {"api_status", completed ? QJsonValue(qint64(op.result.load())) : QJsonValue()},
        {"started_mono_ms", op.startedMs.load()}, {"readback_valid", valid}, {"readback", valid ? QJsonValue(qint64(op.value.load())) : QJsonValue()},
        {"mono_ms", completed ? op.monoMs.load() : -1}};
}
}
QJsonObject PcanDiagnostics::finalTrace() const
{
    const auto after = traceOperation(mState->traceAfterClose);
    QString state = "unknown";
    // PCAN_PARAMETER_OFF/ON are 0/1. This module deliberately has no SDK dependency.
    if (after.value("readback_valid").toBool()) {
        if (after.value("readback").toInt() == 0) state = "confirmed_off";
        else if (after.value("readback").toInt() == 1) state = "still_on";
    }
    auto close = traceOperation(mState->traceClose);
    close.insert("requested_value", 0);
    return {{"state", state}, {"before_close", traceOperation(mState->traceBeforeClose)},
        {"close", close}, {"after_close", after}};
}
bool PcanDiagnostics::recoverSession(const QFileInfo& directory)
{
    const QString root = QFileInfo(mDirectory).dir().canonicalPath();
    if (!directory.isDir() || directory.isSymLink() || directory.isJunction() ||
        directory.absoluteFilePath() == QFileInfo(mDirectory).absoluteFilePath() ||
        directory.dir().canonicalPath() != root || stopped()) return false;
    const auto path = directory.absoluteFilePath();
    if (readRecoveryMetadata(path).isEmpty()) return false;
    const QFileInfo lockInfo(QDir(path).filePath("active.lock"));
    if (lockInfo.isSymLink() || lockInfo.isJunction()) return false;
    QLockFile lock(lockInfo.filePath()); lock.setStaleLockTime(0);
    if (!lock.tryLock(0)) return false; // contention and I/O errors both forbid modification
    if (stopped()) return false;
    auto o = readRecoveryMetadata(path); // revalidate after acquiring; another owner may have finalized
    if (o.isEmpty()) return false;
    o.insert("interrupted", true); o.insert("diagnostic_incomplete", true);
    o.insert("recovery_status", "recovered_interrupted");
    o.insert("recovered_at_utc", QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs));
    // Do not fabricate ended_utc or change closed_normally. Preserve all original fields.
    QSaveFile file(QDir(path).filePath("session.json"));
    const auto data = QJsonDocument(o).toJson();
    if (!file.open(QIODevice::WriteOnly) || file.write(data) != data.size() || !file.commit()) {
        emit diagnosticError("PCAN previous Session recovery write failed: " + path + ": " + file.errorString());
        return false;
    }
    ++mRecovered;
    return true;
}

QStringList PcanDiagnostics::recoverInterrupted(const QString& root, QStringList* errors)
{
    QStringList renamed;
    const QDir parent(root);
    const auto problem = [&](const QString& folder, const QString& target, const QString& why) {
        CaptureNaming::appendLog(parent.path(), QStringLiteral("ERROR"), QFileInfo(folder).fileName(), target,
                                 QStringLiteral("interrupted session: ") + why);
        if (errors) *errors << QStringLiteral("Interrupted session %1: %2").arg(QDir::toNativeSeparators(folder), why);
    };
    const QRegularExpression atStart(QStringLiteral("^[0-9]{8}_[0-9]{2}-[0-9]{2}-[0-9]{2}_(send|listen|ack)_S[0-9]+(?:-[0-9]+)?$"));
    for (const QFileInfo& info : parent.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot)) {
        if (info.isSymLink() || info.isJunction()) continue;
        const QString path = info.absoluteFilePath();
        if (CaptureNaming::madeHere(path)) continue; // this run's sessions end through Stop
        const bool marked = readRecoveryMetadata(path).isEmpty();
        if (marked && readRecoveryMetadata(path, true).isEmpty()) continue;
        const QFileInfo lockInfo(QDir(path).filePath("active.lock"));
        if (lockInfo.isSymLink() || lockInfo.isJunction()) continue;
        QJsonObject o;
        QDateTime start;
        qint64 ms = -1;
        {
            QLockFile lock(lockInfo.filePath());
            lock.setStaleLockTime(0);
            if (!lock.tryLock(0)) continue; // a session another BlueV8 runs, or an I/O error: not touched
            o = readRecoveryMetadata(path, marked); // again under the lock
            if (o.isEmpty()) continue;
            QString endFrom;
            const QDateTime end = interruptedEnd(path, o.value("trace_filename_prefix").toString(), &endFrom);
            start = QDateTime::fromString(o.value("capture_started_local").toString(), Qt::ISODateWithMs);
            if (!start.isValid()) start = QDateTime::fromString(o.value("started_utc").toString(), Qt::ISODateWithMs);
            if (start.isValid() && end.isValid()) ms = qMax<qint64>(0, start.msecsTo(end));
            if (!marked) {
                o.insert("interrupted", true);
                o.insert("diagnostic_incomplete", true);
                o.insert("recovery_status", "recovered_interrupted");
                o.insert("recovered_at_utc", QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs));
            }
            // Do not fabricate ended_utc or change closed_normally: the folder name's duration and its source.
            if (ms >= 0) {
                o.insert("recovered_duration_s", CaptureNaming::durationSeconds(ms));
                o.insert("recovered_duration_from", endFrom);
            }
            QSaveFile file(QDir(path).filePath("session.json"));
            const auto data = QJsonDocument(o).toJson();
            if (!file.open(QIODevice::WriteOnly) || file.write(data) != data.size() || !file.commit()) {
                problem(path, QString(), QStringLiteral("session.json not written: ") + file.errorString());
                continue;
            }
            if (ms < 0) continue;
        } // active.lock is removed before the rename: Windows renames no folder with an open file in it
        // As at Stop (PCANBasicConnection::nameSessionFolders), only for a folder under its name at Start.
        const auto kind = atStart.match(info.fileName());
        const int sequence = o.value("capture_sequence").toInt();
        if (o.value("session_folder_at_start") != QJsonValue(info.fileName()) || !kind.hasMatch() || sequence <= 0) continue;
        QStringList logic;
        for (const QJsonValue& v : o.value("js_logic_versions").toArray()) logic << v.toString();
        const int longest = CaptureNaming::longestName(path);
        const auto nameFor = [&](int copy) {
            const QString suffix = CaptureNaming::copyName(QString(), copy);
            return CaptureNaming::finalName(start.toLocalTime(), o.value("capture_scenario").toString(), logic,
                                            kind.captured(1) == QLatin1String("send"), sequence, ms,
                                            CaptureNaming::maxSessionName(parent.path(), longest, int(suffix.size())),
                                            {o.value("afm_disabler").toString(), // savvycan-cap#2
                                             o.value("send_logic_groups").toArray(),
                                             kind.captured(1) == QLatin1String("ack")}) + suffix;
        };
        QString target, why;
        for (int copy = 1; copy <= CaptureNaming::kMaxCopies && target.isEmpty(); ++copy) {
            const QString to = parent.filePath(nameFor(copy));
            if (CaptureNaming::nameTaken(parent, QFileInfo(to).fileName())) continue;
            if (CaptureNaming::renameFolder(path, to, &why)) target = to;
            else if (!QFileInfo::exists(to)) break; // the folder itself cannot be renamed now
        }
        if (target.isEmpty()) {
            problem(path, nameFor(1), QStringLiteral("not renamed; marked interrupted, it keeps its name: ") +
                                          (why.isEmpty() ? QStringLiteral("no free name") : why));
            continue;
        }
        CaptureNaming::appendLog(parent.path(), QStringLiteral("INFO"), info.fileName(), QFileInfo(target).fileName(),
                                 QStringLiteral("interrupted session marked and renamed; duration to the ") +
                                     o.value("recovered_duration_from").toString());
        renamed << target;
    }
    return renamed;
}
