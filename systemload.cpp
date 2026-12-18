// BlueV8 issue #2 (System Load); Claude Code. See systemload.h.
#include "systemload.h"
#include <QCheckBox>
#include <QDir>
#include <QFile>
#include <QHBoxLayout>
#include <QAbstractTextDocumentLayout>
#include <QLabel>
#include <QPainter>
#include <QSettings>
#include <QTextDocument>
#include <QtMath>
#include <vector>

#ifdef Q_OS_WIN
#include <qt_windows.h>
#include <pdh.h>
#include <pdhmsg.h>
#include <winioctl.h>
#pragma comment(lib, "pdh.lib")
#else
#include <time.h>
#endif

using namespace BlueV8Load;

int BlueV8Load::diskNumberOfInstance(const QString& instance)
{
    const auto head = instance.section(QLatin1Char(' '), 0, 0);
    bool ok = false;
    const int n = head.toInt(&ok);
    return ok && n >= 0 ? n : -1;
}

Metric BlueV8Load::busyPercent(quint64 idle0, quint64 total0, quint64 idle1, quint64 total1)
{
    if (total1 <= total0 || idle1 < idle0) return {};
    const quint64 total = total1 - total0, idle = idle1 - idle0;
    if (idle > total) return {};
    return Metric::of(100.0 * double(total - idle) / double(total));
}

Metric BlueV8Load::latencyMs(double secondsPerOperation, double bytesPerSecond)
{
    if (!(bytesPerSecond > 0)) return Metric::na();
    if (!(secondsPerOperation >= 0)) return {};
    return Metric::of(secondsPerOperation * 1000.0);
}

namespace {
qint64 threadCpuMs()
{
#ifdef Q_OS_WIN
    FILETIME created, exited, kernel, user;
    if (!GetThreadTimes(GetCurrentThread(), &created, &exited, &kernel, &user)) return -1;
    const auto ticks = [](const FILETIME& f) { return (quint64(f.dwHighDateTime) << 32) | f.dwLowDateTime; };
    return qint64((ticks(kernel) + ticks(user)) / 10000);
#else
    timespec ts{};
    if (clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts) != 0) return -1;
    return qint64(ts.tv_sec) * 1000 + ts.tv_nsec / 1000000;
#endif
}

// Whole-machine CPU and memory, and the capture disk's counters. One per sampler thread.
class Probe
{
public:
    ~Probe() { close(); }
    bool sample(const QString& folder, Snapshot* s);
private:
    bool cpu(Snapshot* s);
    bool memory(Snapshot* s);
    void disk(const QString& folder, Snapshot* s);
    void map(const QString& folder);
    void close();
    quint64 mIdle = 0, mTotal = 0;
    bool mHaveCpu = false;
    QString mFolder;
    bool mMapped = false;
    int mDisk = -1;
    QString mDiskLabel, mDiskWhy;
#ifdef Q_OS_WIN
    bool openQuery();
    PDH_HQUERY mQuery = nullptr;
    PDH_HCOUNTER mIdlePct = nullptr, mReadSec = nullptr, mWriteSec = nullptr;
    PDH_HCOUNTER mReadBytes = nullptr, mWriteBytes = nullptr, mQueue = nullptr;
    PDH_HCOUNTER mReads = nullptr, mWrites = nullptr; // operations per second (issue #22)
    bool mQueryFailed = false, mCollected = false;
    std::vector<unsigned char> mBuffer;
    bool value(PDH_HCOUNTER counter, double* out);
#endif
};

bool Probe::sample(const QString& folder, Snapshot* s)
{
    const bool c = cpu(s);
    const bool m = memory(s);
    disk(folder, s);
    return c && m;
}

#ifdef Q_OS_WIN
bool Probe::cpu(Snapshot* s)
{
    FILETIME idle, kernel, user;
    if (!GetSystemTimes(&idle, &kernel, &user)) { mHaveCpu = false; return false; }
    const auto ticks = [](const FILETIME& f) { return (quint64(f.dwHighDateTime) << 32) | f.dwLowDateTime; };
    const quint64 i = ticks(idle), total = ticks(kernel) + ticks(user); // kernel time includes idle
    if (mHaveCpu) s->cpu = busyPercent(mIdle, mTotal, i, total);
    mIdle = i; mTotal = total; mHaveCpu = true;
    return true;
}

bool Probe::memory(Snapshot* s)
{
    MEMORYSTATUSEX m{};
    m.dwLength = sizeof(m);
    if (!GlobalMemoryStatusEx(&m) || m.ullTotalPhys == 0) return false;
    s->memory = Metric::of(100.0 * double(m.ullTotalPhys - m.ullAvailPhys) / double(m.ullTotalPhys));
    return true;
}

void Probe::map(const QString& folder)
{
    mFolder = folder; mMapped = true; mDisk = -1; mDiskLabel.clear(); mDiskWhy.clear();
    if (folder.isEmpty()) { mDiskWhy = QStringLiteral("no capture folder"); return; }
    const auto native = QDir::toNativeSeparators(QDir::cleanPath(QDir(folder).absolutePath())).toStdWString();
    wchar_t mount[MAX_PATH + 1] = {};
    if (!GetVolumePathNameW(native.c_str(), mount, MAX_PATH)) {
        mDiskWhy = QStringLiteral("volume of the capture folder not found (%1)").arg(GetLastError()); return;
    }
    const QString volume = QString::fromWCharArray(mount);
    if (GetDriveTypeW(mount) == DRIVE_REMOTE) { mDiskWhy = QStringLiteral("network drive %1").arg(volume); return; }
    wchar_t name[64] = {};
    if (!GetVolumeNameForVolumeMountPointW(mount, name, 64)) {
        mDiskWhy = QStringLiteral("%1 is not a local volume (%2)").arg(volume).arg(GetLastError()); return;
    }
    std::wstring device(name);
    if (!device.empty() && device.back() == L'\\') device.pop_back(); // the volume, not its root folder
    HANDLE h = CreateFileW(device.c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) { mDiskWhy = QStringLiteral("%1: volume not opened (%2)").arg(volume).arg(GetLastError()); return; }
    union { VOLUME_DISK_EXTENTS extents; unsigned char bytes[sizeof(VOLUME_DISK_EXTENTS) + 7 * sizeof(DISK_EXTENT)]; } out{};
    DWORD returned = 0;
    const BOOL ok = DeviceIoControl(h, IOCTL_VOLUME_GET_VOLUME_DISK_EXTENTS, nullptr, 0, &out, sizeof(out), &returned, nullptr);
    const DWORD error = GetLastError();
    CloseHandle(h);
    if (!ok) { mDiskWhy = QStringLiteral("%1: disk not identified (%2)").arg(volume).arg(error); return; }
    if (out.extents.NumberOfDiskExtents != 1) {
        mDiskWhy = QStringLiteral("%1 spans %2 disks").arg(volume).arg(out.extents.NumberOfDiskExtents); return;
    }
    mDisk = int(out.extents.Extents[0].DiskNumber);
    QString shown = volume;
    if (shown.endsWith(QLatin1Char('\\'))) shown.chop(1);
    mDiskLabel = QStringLiteral("%1 (PhysicalDisk %2)").arg(shown).arg(mDisk);
}

bool Probe::openQuery()
{
    if (mQuery) return true;
    if (mQueryFailed) return false;
    if (PdhOpenQueryW(nullptr, 0, &mQuery) != ERROR_SUCCESS) { mQuery = nullptr; mQueryFailed = true; return false; }
    // English names work on every display language. Wildcard instances: the capture disk is
    // picked by number at each sample, so a changed folder needs no new query.
    const struct { const wchar_t* path; PDH_HCOUNTER* counter; } counters[] = {
        {L"\\PhysicalDisk(*)\\% Idle Time", &mIdlePct},
        {L"\\PhysicalDisk(*)\\Avg. Disk sec/Read", &mReadSec},
        {L"\\PhysicalDisk(*)\\Avg. Disk sec/Write", &mWriteSec},
        {L"\\PhysicalDisk(*)\\Disk Read Bytes/sec", &mReadBytes},
        {L"\\PhysicalDisk(*)\\Disk Write Bytes/sec", &mWriteBytes},
        {L"\\PhysicalDisk(*)\\Current Disk Queue Length", &mQueue},
        {L"\\PhysicalDisk(*)\\Disk Reads/sec", &mReads},
        {L"\\PhysicalDisk(*)\\Disk Writes/sec", &mWrites},
    };
    for (const auto& c : counters)
        if (PdhAddEnglishCounterW(mQuery, c.path, 0, c.counter) != ERROR_SUCCESS) *c.counter = nullptr;
    if (!mIdlePct && !mReadSec && !mWriteSec && !mReadBytes && !mWriteBytes && !mQueue && !mReads && !mWrites) {
        PdhCloseQuery(mQuery); mQuery = nullptr; mQueryFailed = true; return false;
    }
    return true;
}

bool Probe::value(PDH_HCOUNTER counter, double* out)
{
    if (!counter) return false;
    DWORD size = 0, count = 0;
    PDH_STATUS status = PdhGetFormattedCounterArrayW(counter, PDH_FMT_DOUBLE | PDH_FMT_NOCAP100, &size, &count, nullptr);
    if (status != PDH_MORE_DATA || size == 0) return false;
    mBuffer.resize(size);
    auto* items = reinterpret_cast<PDH_FMT_COUNTERVALUE_ITEM_W*>(mBuffer.data());
    status = PdhGetFormattedCounterArrayW(counter, PDH_FMT_DOUBLE | PDH_FMT_NOCAP100, &size, &count, items);
    if (status != ERROR_SUCCESS) return false;
    for (DWORD i = 0; i < count; ++i) {
        if (diskNumberOfInstance(QString::fromWCharArray(items[i].szName)) != mDisk) continue;
        const auto& v = items[i].FmtValue;
        if (v.CStatus != PDH_CSTATUS_VALID_DATA && v.CStatus != PDH_CSTATUS_NEW_DATA) return false;
        *out = v.doubleValue;
        return true;
    }
    return false; // the disk has no instance (removed, or counters disabled)
}

void Probe::disk(const QString& folder, Snapshot* s)
{
    if (!mMapped || folder != mFolder) map(folder);
    s->disk = mDiskLabel;
    s->diskWhy = mDiskWhy;
    if (mDisk < 0) return;
    if (!openQuery()) { s->diskWhy = QStringLiteral("disk performance counters unavailable"); return; }
    if (PdhCollectQueryData(mQuery) != ERROR_SUCCESS) { s->diskWhy = QStringLiteral("disk counters not collected"); mCollected = false; return; }
    if (!mCollected) { mCollected = true; s->diskWhy = QStringLiteral("first sample"); return; } // rates need two
    double idle = 0, readSec = 0, writeSec = 0, readBytes = 0, writeBytes = 0, queue = 0, reads = 0, writes = 0;
    if (value(mIdlePct, &idle)) s->diskActive = Metric::of(qBound(0.0, 100.0 - idle, 100.0));
    const bool haveRead = value(mReadBytes, &readBytes), haveWrite = value(mWriteBytes, &writeBytes);
    if (haveRead) s->readBytesPerSec = Metric::of(readBytes);
    if (haveWrite) s->writeBytesPerSec = Metric::of(writeBytes);
    if (haveRead && value(mReadSec, &readSec)) s->readLatencyMs = latencyMs(readSec, readBytes);
    if (haveWrite && value(mWriteSec, &writeSec)) s->writeLatencyMs = latencyMs(writeSec, writeBytes);
    if (value(mQueue, &queue)) s->queueLength = Metric::of(queue);
    if (value(mReads, &reads)) s->readsPerSec = Metric::of(reads);
    if (value(mWrites, &writes)) s->writesPerSec = Metric::of(writes);
}

void Probe::close()
{
    if (mQuery) PdhCloseQuery(mQuery);
    mQuery = nullptr;
}
#else
// Other platforms: CPU and memory from /proc where present; the disk is not measured here.
bool Probe::cpu(Snapshot* s)
{
    QFile f(QStringLiteral("/proc/stat"));
    if (!f.open(QIODevice::ReadOnly)) return false;
    const auto fields = QString::fromLatin1(f.readLine()).simplified().split(QLatin1Char(' '));
    if (fields.size() < 5 || fields[0] != QLatin1String("cpu")) return false;
    quint64 total = 0, idle = 0;
    for (int i = 1; i < fields.size() && i <= 8; ++i) {
        const quint64 v = fields[i].toULongLong();
        total += v;
        if (i == 4 || i == 5) idle += v; // idle, iowait
    }
    if (mHaveCpu) s->cpu = busyPercent(mIdle, mTotal, idle, total);
    mIdle = idle; mTotal = total; mHaveCpu = true;
    return true;
}

bool Probe::memory(Snapshot* s)
{
    QFile f(QStringLiteral("/proc/meminfo"));
    if (!f.open(QIODevice::ReadOnly)) return false;
    double total = -1, available = -1;
    for (const auto& line : f.readAll().split('\n')) { // /proc files report size 0: no atEnd()
        const auto fields = QString::fromLatin1(line).simplified().split(QLatin1Char(' '));
        if (fields.size() < 2) continue;
        if (fields[0] == QLatin1String("MemTotal:")) total = fields[1].toDouble();
        else if (fields[0] == QLatin1String("MemAvailable:")) available = fields[1].toDouble();
    }
    if (total <= 0 || available < 0) return false;
    s->memory = Metric::of(100.0 * (total - available) / total);
    return true;
}

void Probe::map(const QString& folder) { mFolder = folder; mMapped = true; }

void Probe::disk(const QString& folder, Snapshot* s)
{
    if (!mMapped || folder != mFolder) map(folder);
    s->diskWhy = QStringLiteral("disk counters are read on Windows only");
}

void Probe::close() {}
#endif
}

Sampler::Sampler(int intervalMs, quint64 generation)
    : mIntervalMs(qMax(100, intervalMs)), mGeneration(generation), mTestHook(testSampleHook()), mTestPower(testPower())
{
    mFolderEpoch = shared().folderEpoch.load();
}
Sampler::~Sampler() = default;

std::function<Readiness::Power()>& Sampler::testPower()
{
    static std::function<Readiness::Power()> power;
    return power;
}

std::function<void()>& Sampler::testSampleHook()
{
    static std::function<void()> hook;
    return hook;
}

void Sampler::setFolder(const QString& folder, quint64 epoch)
{
    QMutexLocker lock(&mMutex);
    if (folder == mFolder && epoch == mFolderEpoch) return;
    mFolder = folder;
    mFolderEpoch = epoch;
    mFolderChanged = true;
    mWake.wakeAll(); // sample the new disk now rather than show nothing for up to an interval
}

void Sampler::requestStop()
{
    QMutexLocker lock(&mMutex);
    mStop = true;
    mWake.wakeAll();
}

void Sampler::run()
{
    ++shared().liveSamplers;
    Probe probe;
    quint64 sequence = 0, failures = 0;
    qint64 next = nowMs();
    for (;;) {
        QString folder;
        quint64 epoch = 0;
        { QMutexLocker lock(&mMutex); if (mStop) break; folder = mFolder; epoch = mFolderEpoch; mFolderChanged = false; }
        if (mTestHook) mTestHook();
        const qint64 started = nowMs();
        Snapshot s;
        s.intervalMs = mIntervalMs;
        s.generation = mGeneration;
        s.folderEpoch = epoch;
        if (!probe.sample(folder, &s)) ++failures;
        const Readiness::Power power = mTestPower ? mTestPower() : Readiness::queryPower();
        if (power.queried && power.battery != 0) s.batteryPercent = power.percent;
        s.pluggedIn = power.ac == 1;
        s.observedMs = nowMs();
        s.sampleMs = s.observedMs - started;
        s.sequence = ++sequence;
        s.failures = failures;
        s.samplerCpuMs = threadCpuMs();
        { QMutexLocker lock(&mMutex); if (mStop) break; } // stopped meanwhile: the result is not published
        if (!publishIfCurrent(s)) break;                   // monitoring restarted: this run is over
        // A slow sample skips the samples it overran: none are queued or taken late in a burst.
        const qint64 now = nowMs();
        next += mIntervalMs;
        if (next <= now) next = now + mIntervalMs - (now - next) % mIntervalMs;
        QMutexLocker lock(&mMutex);
        if (!mStop && !mFolderChanged) mWake.wait(&mMutex, static_cast<unsigned long>(qMax<qint64>(1, next - now)));
    }
    --shared().liveSamplers;
}

namespace {
QString color(Level level)
{
    switch (level) {
    case Level::Ok: return QStringLiteral("#2e7d32");
    case Level::Warn: return QStringLiteral("#ef6c00");
    case Level::High: return QStringLiteral("#c62828");
    default: return QStringLiteral("#757575");
    }
}
QString shown(const Metric& m, const QString& number)
{
    if (m.state == State::NotApplicable) return QStringLiteral("N/A");
    if (m.state != State::Value) return QStringLiteral("UNKNOWN");
    return number;
}
// Colored when a threshold applies; grey whenever the value is not known; plain otherwise.
QString span(const Metric& m, const QString& number, const Thresholds* t)
{
    const QString text = shown(m, number).toHtmlEscaped();
    if (!m.known()) return QStringLiteral("<span style=\"color:%1\">%2</span>").arg(color(Level::Unknown), text);
    if (!t) return text;
    return QStringLiteral("<span style=\"color:%1\">%2</span>").arg(color(level(m, *t)), text);
}
QString mbps(double bytes) { return QString::number(bytes / (1024.0 * 1024.0), 'f', 1); }
}

QString BlueV8Load::driveShown(const QString& disk)
{
    QString shown = disk;
    const qsizetype at = shown.lastIndexOf(QStringLiteral(" (PhysicalDisk "));
    if (at >= 0) shown.truncate(at);
    if (shown.size() == 2 && shown[0].isLetter() && shown[1] == QLatin1Char(':')) shown += QLatin1Char('\\');
    return shown;
}

bool BlueV8Load::batteryLow(const Snapshot& s, qint64 now)
{
    return s.sequence != 0 && now - s.observedMs <= staleAfterMs(s.intervalMs) && !s.pluggedIn && s.batteryPercent >= 0 &&
           s.batteryPercent < Readiness::batteryFailPercent;
}

QString BlueV8Load::summaryHtml(const Snapshot& s, bool haveSnapshot, qint64 now, const Capture& capture, bool uploadActive, bool blinkOn)
{
    Snapshot v = s;
    dropOldDisk(&v); // measured for an earlier capture folder: not this disk
    QString note;
    if (!haveSnapshot || s.sequence == 0) { v = Snapshot{}; note = QObject::tr(" (waiting for the first sample)"); }
    else if (now - s.observedMs > staleAfterMs(s.intervalMs)) { // never show old values as current
        v = Snapshot{}; v.disk = s.disk;
        note = QObject::tr(" (sample stale %1 s)").arg((now - s.observedMs) / 1000);
    }
    const auto cpuT = cpuThresholds(), memT = memoryThresholds(), diskT = diskActiveThresholds(), wlT = writeLatencyThresholds();
    QStringList parts;
    // Issue #22 7772193321: no "System Load" in front, every item's name bold, the drive as Active(C:\).
    parts << QObject::tr("<b>CPU</b> %1").arg(span(v.cpu, QString::number(v.cpu.value, 'f', 0) + '%', &cpuT));
    parts << QObject::tr("<b>Memory</b> %1").arg(span(v.memory, QString::number(v.memory.value, 'f', 0) + '%', &memT));
    if (v.batteryPercent >= 0) { // issue #22 7783328597; a PC without a battery shows none
        const bool low = batteryLow(v, now);
        const QString style = low && blinkOn ? QStringLiteral("color:#ffffff;background-color:%1").arg(color(Level::High))
            : QStringLiteral("color:%1").arg(color(low ? Level::High : !v.pluggedIn && v.batteryPercent < Readiness::batteryNoticePercent
                                                   ? Level::Warn : Level::Ok));
        parts << QObject::tr("<b>Battery</b> %1").arg(QStringLiteral("<span style=\"%1\">%2%</span>").arg(style).arg(v.batteryPercent))
                     + (v.pluggedIn ? QObject::tr(" (plugged in)") : QString());
    }
    // Issue #4 7552123787: the capture folder's drive (C:\, D:\ since issue #15) and no Read / Write
    // words; the tool tip says which is which.
    const QString disk = v.disk.isEmpty() ? QStringLiteral("disk UNKNOWN") : driveShown(v.disk);
    parts << QObject::tr("<b>Active(%1)</b> %2").arg(disk.toHtmlEscaped(),
        span(v.diskActive, QString::number(v.diskActive.value, 'f', 0) + '%', &diskT));
    parts << QObject::tr("<b>Latency</b> %1 / %2 ms").arg(span(v.readLatencyMs, QString::number(v.readLatencyMs.value, 'f', 1), nullptr),
        span(v.writeLatencyMs, QString::number(v.writeLatencyMs.value, 'f', 1), &wlT));
    parts << QObject::tr("<b>Speed</b> %1 / %2 MB/s").arg(span(v.readBytesPerSec, mbps(v.readBytesPerSec.value), nullptr),
        span(v.writeBytesPerSec, mbps(v.writeBytesPerSec.value), nullptr));
    parts << QObject::tr("<b>Queue</b> %1").arg(span(v.queueLength, QString::number(v.queueLength.value, 'f', 1), nullptr));
    if (capture.valid) {
        parts << QObject::tr("<b>Receive OVERRUN</b> %1 / <b>QOVERRUN</b> %2").arg(capture.overruns).arg(capture.queueOverruns);
        if (capture.queueDepth >= 0)
            parts << QObject::tr("<b>Backlog</b> %1/%2").arg(capture.queueDepth).arg(capture.queueCapacity);
    }
    if (uploadActive) parts << QObject::tr("R2 upload/network operation in progress");
    return parts.join(QStringLiteral(" · ")) + note;
}

namespace {
// Review M1 (savvycan-cap#7, "Start must not move"): the bar is above the main area, so a second line
// moved everything below it (Start too) when its text grew (" (sample stale N s)", OVERRUN, Backlog,
// the R2 note). One line of fixed height: a text too long is cut with "…" at the right; the whole text
// is in the tool tip. Rich text (bold names, coloured values) is kept.
class OneLineRichLabel : public QLabel
{
public:
    explicit OneLineRichLabel(QWidget* parent) : QLabel(parent)
    {
        setTextFormat(Qt::RichText);
        setWordWrap(false);
        setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed); // never widens the window
        QTextDocument line;
        prepare(&line, QStringLiteral("<b>Ag</b> Ag"));
        setFixedHeight(qCeil(line.size().height()));
    }

protected:
    void paintEvent(QPaintEvent* event) override
    {
        QTextDocument doc;
        prepare(&doc, text());
        const QRect area = contentsRect();
        if (doc.idealWidth() <= area.width()) { QLabel::paintEvent(event); return; }
        const QString dots = QStringLiteral("\u2026");
        const int dotsWidth = fontMetrics().horizontalAdvance(dots);
        const int textWidth = qMax(0, area.width() - dotsWidth);
        const QColor ink = palette().color(foregroundRole());
        QPainter painter(this);
        painter.save();
        painter.translate(area.left(), area.top() + (area.height() - doc.size().height()) / 2);
        QAbstractTextDocumentLayout::PaintContext context;
        context.palette = palette();
        context.palette.setColor(QPalette::Text, ink);
        context.clip = QRectF(0, 0, textWidth, doc.size().height());
        painter.setClipRect(context.clip);
        doc.documentLayout()->draw(&painter, context);
        painter.restore();
        painter.setPen(ink);
        painter.drawText(QRect(area.left() + textWidth, area.top(), dotsWidth, area.height()), Qt::AlignLeft | Qt::AlignVCenter, dots);
    }

private:
    void prepare(QTextDocument* doc, const QString& html) const
    {
        doc->setDocumentMargin(0);
        doc->setDefaultFont(font());
        doc->setHtml(html);
    }
};
}

SystemLoadBar::SystemLoadBar(QWidget* parent, int intervalMs) : QWidget(parent), mIntervalMs(intervalMs)
{
    setObjectName(QStringLiteral("systemLoadBar"));
    auto* layout = new QHBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    mToggle = new QCheckBox(tr("Monitor"), this);
    mToggle->setObjectName(QStringLiteral("systemLoadToggle"));
    mToggle->setToolTip(tr("Turn this monitor on or off. Off stops its sampling thread."));
    setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed); // review M1: one line, its height fixed
    mText = new OneLineRichLabel(this);
    mText->setObjectName(QStringLiteral("systemLoadText"));
    mExplanation = Qt::convertFromPlainText(tr(
        "Whole-machine load, sampled every %1 s on a low-priority thread; the capture never waits for it.\n"
        "Colors are hints only: CPU 60/85%, memory 70/90%, disk activity 70/90%, write latency 15/50 ms.\n"
        "Battery: blinks below 20% while not plugged in.\n"
        "Active: how much of the time the disk is busy, with every program on the PC counted.\n"
        "C:\\, D:\\: the drive holding the capture folder, measured on its physical disk.\n"
        "Latency and Speed: read / write. Queue length is for reference only.\n"
        "N/A: no I/O in that direction. UNKNOWN: not measured (no counter, disk not mapped, stale).\n"
        "Neither means the system is fine.").arg(intervalMs / 1000.0), Qt::WhiteSpaceNormal);
    layout->addWidget(mToggle);
    layout->addWidget(mText, 1);
    connect(&mTimer, &QTimer::timeout, this, &SystemLoadBar::refresh);
    mTimer.start(1000);
    mBlink.setInterval(500);
    connect(&mBlink, &QTimer::timeout, this, [this] { mBlinkOn = !mBlinkOn; render(); });
    const bool on = QSettings().value(settingKey(), true).toBool();
    mToggle->setChecked(on);
    connect(mToggle, &QCheckBox::toggled, this, &SystemLoadBar::setMonitoring);
    if (on) startSampler();
    refresh();
}

SystemLoadBar::~SystemLoadBar()
{
    mWanted = false;
    stopSampler(1500);
    if (mRetiring) { orphan(mRetiring); mRetiring = nullptr; }
}

void SystemLoadBar::startSampler()
{
    mWanted = true;
    shared().enabled = true;
    if (mSampler) return;
    mHaveLast = false;
    // One sampler thread at a time: while a stopped one is still inside a slow system call the new
    // one waits for it (oldSamplerFinished). Its late sample belongs to an older run and is dropped.
    if (mRetiring) { beginGeneration(); return; }
    mSampler = new BlueV8Load::Sampler(mIntervalMs, beginGeneration());
    mSampler->setFolder(mFolder);
    mSampler->start(QThread::LowestPriority);
}

void SystemLoadBar::stopSampler(unsigned long waitMs)
{
    shared().enabled = false;
    beginGeneration(); // anything still being sampled is never published; the last values are cleared
    if (!mSampler) return;
    auto* sampler = mSampler;
    mSampler = nullptr;
    sampler->requestStop();
    if (waitMs && sampler->wait(waitMs)) { delete sampler; return; }
    // isFinished() is already true during the thread's last clean-up, when ~QThread would wait for it
    // without limit (review 7489223792): delete on the GUI thread only once it has fully ended.
    if (sampler->wait(0ul)) { delete sampler; return; }
    // Still inside a slow system call: never block the GUI for it. The bar keeps it until it ends.
    // Connected first, then checked: it may have ended in between (review 7488908618 item 2).
    mRetiring = sampler;
    connect(sampler, &QThread::finished, this, [this, sampler] { oldSamplerFinished(sampler); }, Qt::QueuedConnection);
    if (sampler->isFinished()) QMetaObject::invokeMethod(this, [this, sampler] { oldSamplerFinished(sampler); }, Qt::QueuedConnection);
}

void SystemLoadBar::oldSamplerFinished(BlueV8Load::Sampler* sampler)
{
    // Idempotent and bound to its own sampler: a callback of an earlier one does nothing.
    if (!mRetiring || mRetiring != sampler) return;
    // finished() comes just before the thread's last clean-up, which has no upper bound: never wait
    // for it on the GUI thread (review 7489133028); look again shortly, still not starting a new one.
    if (!sampler->wait(0ul)) {
        QTimer::singleShot(20, this, [this, sampler] { oldSamplerFinished(sampler); });
        return;
    }
    delete mRetiring;
    mRetiring = nullptr;
    if (mWanted && !mSampler) startSampler();
    refresh();
}

namespace {
// Deleted only after it has fully ended (wait(0) true): ~QThread never waits on the GUI thread.
void deleteWhenEnded(QThread* thread)
{
    if (thread->wait(0ul)) { thread->deleteLater(); return; }
    QTimer::singleShot(20, thread, [thread] { deleteWhenEnded(thread); });
}
}

void SystemLoadBar::orphan(BlueV8Load::Sampler* sampler)
{
    // The bar is going away; the thread ends after its current system call and deletes itself.
    // At exit the process ends without waiting for it.
    disconnect(sampler, nullptr, this, nullptr);
    deleteWhenEnded(sampler);
}

void SystemLoadBar::setMonitoring(bool on)
{
    QSettings().setValue(settingKey(), on);
    if (mToggle->isChecked() != on) { QSignalBlocker block(mToggle); mToggle->setChecked(on); }
    if (on) startSampler(); else { mWanted = false; stopSampler(0); }
    refresh();
}

bool SystemLoadBar::monitoring() const { return mWanted; }

void SystemLoadBar::setCaptureFolder(const QString& folder)
{
    if (folder == mFolder) return;
    mFolder = folder;
    // Disk values measured for the old folder become UNKNOWN at once (window and health.jsonl).
    const quint64 epoch = ++shared().folderEpoch;
    if (mSampler) mSampler->setFolder(folder, epoch);
}

void SystemLoadBar::refresh()
{
    if (!mWanted) {
        mBlink.stop();
        showText(tr("Off (not sampling)"));
        return;
    }
    if (!mSampler) {
        mBlink.stop();
        showText(tr("Restarts once the previous sample ends (old data not shown)"));
        return;
    }
    BlueV8Load::Snapshot s;
    if (tryLatest(&s)) { mLast = s; mHaveLast = true; } // busy: keep the previous copy this second
    if (!mHaveLast || !batteryLow(mLast, nowMs())) { mBlink.stop(); mBlinkOn = false; }
    else if (!mBlink.isActive()) mBlink.start();
    render();
}

void SystemLoadBar::render()
{
    showText(summaryHtml(mLast, mHaveLast, nowMs(), mCapture, shared().networkActive.load(), mBlinkOn));
}

void SystemLoadBar::showText(const QString& html)
{
    mText->setText(html);
    mText->setToolTip(QStringLiteral("<p>%1</p>").arg(html) + mExplanation);
}

QString SystemLoadBar::text() const { return mText->text(); }
