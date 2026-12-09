// BlueV8 issue #4 7540360218; Claude Code. One name for a capture session's folder, its ZIP and
// its R2 object:
//   <local yyyyMMdd_HH-mm-ss>_<scenario>_<send|listen>_S<nn>_<seconds>s
//   e.g. 20261209_11-44-25_Cruise_restart_both_send_S01_120s(.zip)
// Start time in local time to the second; the scenario with spaces as _; send when the session
// sends frames (Send frames checked); S<nn> the session's number since this program started
// (capture_sequence); the duration from Start to the end of the session, rounded to the second.
// The duration is known only after Stop, so the folder is made at Start as
// <time>_<send|listen>_S<nn> (ASCII whatever the scenario: the PCAN SDK takes the Trace location as
// an ANSI path) and renamed to the full name once nothing writes in it any more. A name already in
// use (a folder, or a ZIP or upload record of that name beside it) gets -2, -3, ... The session's
// UUID stays in session.json (session_id) and SHA-256 sums in the check and upload records.
#ifndef CAPTURENAMING_H
#define CAPTURENAMING_H
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QMutex>
#include <QMutexLocker>
#include <QRegularExpression>
#include <QString>
#include <QStringList>
#include <QThread>
#ifdef Q_OS_WIN
#include <qt_windows.h>
#endif

namespace CaptureNaming {

// When this program started (static initialization): session.json app_started_utc.
inline const QDateTime gAppStartedUtc = QDateTime::currentDateTimeUtc();
inline QDateTime appStartedUtc() { return gAppStartedUtc; }

// Candidates tried for a free name (name, name-2, ... name-<this>); then the folder keeps its name.
constexpr int kMaxCopies = 99;

inline QString scenarioPart(const QString& scenario)
{
    QString out = scenario.simplified();
    for (QChar& c : out)
        if (c == QLatin1Char(' ') || c.unicode() < 32 || QStringLiteral("<>:\"/\\|?*").contains(c)) c = QLatin1Char('_');
    return out;
}
inline qint64 durationSeconds(qint64 ms) { return ms <= 0 ? 0 : (ms + 500) / 1000; }
inline QString timePart(const QDateTime& localStart) { return localStart.toString(QStringLiteral("yyyyMMdd_HH-mm-ss")); }
inline QString sequencePart(int sequence) { return QStringLiteral("S") + QString::number(sequence).rightJustified(2, QLatin1Char('0')); }
inline QString kindPart(bool send) { return send ? QStringLiteral("send") : QStringLiteral("listen"); }

// The folder's name at Start.
inline QString startName(const QDateTime& localStart, bool send, int sequence)
{
    return timePart(localStart) + QLatin1Char('_') + kindPart(send) + QLatin1Char('_') + sequencePart(sequence);
}
// Its name after Stop. An empty scenario (a Trace-off live session has none) is left out.
inline QString finalName(const QDateTime& localStart, const QString& scenario, bool send, int sequence, qint64 durationMs)
{
    const QString s = scenarioPart(scenario);
    return timePart(localStart) + QLatin1Char('_') + (s.isEmpty() ? QString() : s + QLatin1Char('_')) + kindPart(send) +
           QLatin1Char('_') + sequencePart(sequence) + QLatin1Char('_') + QString::number(durationSeconds(durationMs)) +
           QLatin1Char('s');
}
inline QString copyName(const QString& name, int copy)
{
    return copy <= 1 ? name : name + QLatin1Char('-') + QString::number(copy);
}

// Local start time of a folder named here (either name, with or without -N); invalid otherwise.
inline QDateTime parseStart(const QString& folderName)
{
    static const QRegularExpression re(QStringLiteral(
        "^(\\d{8})_(\\d{2})-(\\d{2})-(\\d{2})_(?:.+_)?(?:send|listen)_S\\d{2,}(?:_\\d+s)?(?:-\\d+)?$"));
    const auto m = re.match(folderName);
    if (!m.hasMatch()) return {};
    const QDateTime t(QDate::fromString(m.captured(1), QStringLiteral("yyyyMMdd")),
                      QTime(m.captured(2).toInt(), m.captured(3).toInt(), m.captured(4).toInt()));
    return t.isValid() ? t : QDateTime();
}

// A folder of that name, or that name's ZIP, its .partial or upload record (SessionZip::targetPath,
// <name>_N.zip included), is already beside it: the name would mix two sessions' files.
inline bool nameTaken(const QDir& parent, const QString& name)
{
    if (QFileInfo::exists(parent.filePath(name))) return true;
    const QRegularExpression re(QStringLiteral("^%1(_\\d+)?\\.zip(\\.partial|\\.r2upload\\.json)?$")
                                    .arg(QRegularExpression::escape(name)), QRegularExpression::CaseInsensitiveOption);
    for (const QString& file : parent.entryList(QDir::Files | QDir::Hidden | QDir::System))
        if (re.match(file).hasMatch()) return true;
    return false;
}

// Process-wide: the session number since this program started, and the folders still to be renamed.
struct State
{
    QMutex mutex;
    int lastSequence = 0;
    QHash<QString, QPair<QString, bool>> folders; // key of the path at Start -> (path now, rename pending)
};
inline State& state() { static State s; return s; }
inline QString keyOf(const QString& path)
{
    const QString clean = QDir::cleanPath(QFileInfo(path).absoluteFilePath());
#ifdef Q_OS_WIN
    return clean.toLower();
#else
    return clean;
#endif
}

// Makes the next session's folder in root (startName, -2, -3, ... when taken) and takes its number.
// A Start that never gets a folder takes no number. Returns the folder's path, empty on failure.
inline QString createSessionFolder(const QDir& root, const QDateTime& localStart, bool send, int* sequence, QString* why)
{
    State& s = state();
    QMutexLocker lock(&s.mutex);
    const int next = s.lastSequence + 1;
    const QString base = startName(localStart, send, next);
    for (int copy = 1; copy <= kMaxCopies; ++copy) {
        const QString name = copyName(base, copy);
        if (nameTaken(root, name)) continue;
        if (!root.mkdir(name)) {
            if (QFileInfo::exists(root.filePath(name))) continue; // made by someone else meanwhile
            if (why) *why = QStringLiteral("cannot create %1").arg(root.filePath(name));
            return {};
        }
        s.lastSequence = next;
        if (sequence) *sequence = next;
        const QString path = root.filePath(name);
        s.folders.insert(keyOf(path), {path, true});
        return path;
    }
    if (why) *why = QStringLiteral("no free folder name for %1 in %2").arg(base, root.path());
    return {};
}

// Where a session folder known by its path at Start is now; pending while it may still be renamed.
// A path this program never made is its own answer.
inline QString currentPath(const QString& path, bool* pending = nullptr)
{
    State& s = state();
    QMutexLocker lock(&s.mutex);
    const auto it = s.folders.constFind(keyOf(path));
    if (pending) *pending = it != s.folders.cend() && it->second;
    return it == s.folders.cend() ? path : it->first;
}
inline bool renamePending(const QString& path)
{
    bool pending = false;
    currentPath(path, &pending);
    return pending;
}
// The folder will not be renamed any more; it is at path now.
inline void settle(const QString& startPath, const QString& path)
{
    State& s = state();
    QMutexLocker lock(&s.mutex);
    s.folders.insert(keyOf(startPath), {path, false});
}

// The capture root's log (CaptureSessionsPanel): one line per event, time in UTC.
inline void appendLog(const QString& root, const QString& level, const QString& name, const QString& file, const QString& why)
{
    QFile log(QDir(root).filePath(QStringLiteral("capture-sessions.log")));
    if (!log.open(QIODevice::WriteOnly | QIODevice::Append | QIODevice::Text)) return;
    log.write(QStringLiteral("%1 %2 %3 %4: %5\n")
                  .arg(QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs), level, name, file, why).toUtf8());
}

// Renames a session folder; never replaces an existing one. Brief retries: an indexer or virus
// scanner may still hold a file of the folder open for a moment.
inline bool renameFolder(const QString& from, const QString& to, QString* why)
{
    QString reason;
    for (int attempt = 1;; ++attempt) {
#ifdef Q_OS_WIN
        const QString a = QDir::toNativeSeparators(from), b = QDir::toNativeSeparators(to);
        if (MoveFileExW(reinterpret_cast<const wchar_t*>(a.utf16()), reinterpret_cast<const wchar_t*>(b.utf16()), 0)) return true;
        const DWORD error = GetLastError();
        reason = QStringLiteral("Windows error %1: %2").arg(error).arg(qt_error_string(int(error)));
#else
        if (!QFileInfo::exists(to) && QDir().rename(from, to)) return true;
        reason = QStringLiteral("rename failed");
#endif
        if (attempt >= 5) break;
        QThread::msleep(100);
    }
    if (why) *why = reason;
    return false;
}

} // namespace CaptureNaming
#endif // CAPTURENAMING_H
