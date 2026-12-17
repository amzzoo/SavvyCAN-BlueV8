// BlueV8 issue #4 7540360218, issue #16 part 1; Claude Code. One name for a capture session's
// folder, its ZIP and its R2 object (the ZIP is <name>.zip, the object <key prefix><name>.zip):
//   <local yyyyMMdd_HH-mm-ss>_<Vehicle State>_jsv<version>_<send|listen>_S<nn>_<seconds>s
//   e.g. 20261209_11-44-25_DoorUnlock_KeyRun_Idle_jsv1.5_send_S01_120s(.zip)
// Start time in local time to the second; the Vehicle State (the capture's scenario) with spaces
// as _, Chinese and any other text as typed (scenarioPart); jsv and the JS Logic version that ran
// in the session (logicPart; left out when none ran); send when the session sends frames (Send
// frames checked); S<nn> the session's number since this program started (capture_sequence); the
// duration from Start to the end of the session, rounded to the second.
// The duration is known only after Stop, so the folder is made at Start as
// <time>_<send|listen>_S<nn> (ASCII whatever the scenario: the PCAN SDK takes the Trace location as
// an ANSI path) and renamed to the full name once nothing writes in it any more. A name already in
// use (a folder, or a ZIP or upload record of that name beside it) gets -2, -3, ... The session's
// UUID stays in session.json (session_id) and SHA-256 sums in the check and upload records.
// Issue #16: the name has no length limit of its own. Only where a real limit would be passed
// (kMaxNameUnits for one file or folder name, kMaxPathUnits for a whole path) is the Vehicle State
// part shortened, at a character boundary, to nothing if need be; the time, JS version, send or
// listen, number and duration always stay.
// savvycan-cap#2 (maintainer 2026-12-17): two more parts, so the name says how the capture was made:
//   <time>_<Vehicle State>_disabler-<choice>_jsv<version>_grp-<groups>_<send|listen>_S<nn>_<seconds>s
// disabler-<choice> is the AFM disabler fitted, as chosen at Start (Boost, MaxCylinder, Carbyte,
// BlueV8, None; session.json afm_disabler); left out where the Vehicle State is (a session
// without Trace). grp-<group>+<group> is the Send Logic groups on at any time while the logic sent
// in the session (session.json send_logic_groups); grp-none: the logic has groups but all were off;
// left out when no logic with groups sent in it. Where a limit needs it, the groups part is
// shortened after the Vehicle State has gone; session.json keeps all of both.
#ifndef CAPTURENAMING_H
#define CAPTURENAMING_H
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QMutex>
#include <QMutexLocker>
#include <QRegularExpression>
#include <QString>
#include <QStringList>
#include <QTextBoundaryFinder>
#include <QThread>
#include <QTimeZone>
#ifdef Q_OS_WIN
#include <qt_windows.h>
#endif

namespace CaptureNaming {

// When this program started (static initialization): session.json app_started_utc.
inline const QDateTime gAppStartedUtc = QDateTime::currentDateTimeUtc();
inline QDateTime appStartedUtc() { return gAppStartedUtc; }

// Candidates tried for a free name (name, name-2, ... name-<this>); then the folder keeps its name.
constexpr int kMaxCopies = 99;

// Issue #16, the real limits, in UTF-16 units (Windows names and paths are UTF-16):
// one file or folder name (NTFS, exFAT and FAT32 long names) takes at most 255;
constexpr int kMaxNameUnits = 255;
// a whole path at most 259 (MAX_PATH 260 with its terminating NUL): this program's MoveFileExW
// rename, Explorer and most tools (PEAK's, unzip) are not long-path aware. R2 takes object keys of
// up to 1024 bytes of UTF-8: a session name (at most 234 units, maxSessionName) is at most 702 bytes,
// its key at most 712 bytes and the key prefix, so only a prefix of over 300 bytes could pass it (R2
// then refuses the upload; no name is shortened for it).
constexpr int kMaxPathUnits = 259;
// The longest name beside a session folder: its ZIP's upload record, the ZIP numbered
// (SessionZip::targetPath): <name>_99.zip.r2upload.json.
constexpr int kBesideTailUnits = 21; // "_99.zip.r2upload.json"
// A TRC volume's name: <session_id time, 18>_<Vehicle State>_PCAN_USBBUS1_<volume>.trc (tracePrefix
// in pcanbasicconnection.cpp), room for a 4-digit volume number.
constexpr int kTraceFixedUnits = 18 + 1 + 1 + 21; // "_" "_" "PCAN_USBBUS1_9999.trc"
// The longest record a session folder gets after it is named: the session check's.
constexpr int kLateRecordUnits = 15; // "acceptance.json"
// At Start (traceScenarioRoom), room kept for what is known only at Stop: more duration digits, a
// JS Logic version started on the session after it began, a -N copy.
constexpr int kStartReserveUnits = 16;

// Spaces and what Windows does not take in a file name (control characters, < > : " / \ | ? *)
// become _, as does a lone surrogate (half of a character); everything else stays as typed.
inline QString namePart(QString out)
{
    for (qsizetype i = 0; i < out.size(); ++i) {
        const QChar c = out.at(i);
        if (c.isHighSurrogate() && i + 1 < out.size() && out.at(i + 1).isLowSurrogate()) { ++i; continue; }
        if (c == QLatin1Char(' ') || c.unicode() < 32 || c.isSurrogate() || QStringLiteral("<>:\"/\\|?*").contains(c))
            out[i] = QLatin1Char('_');
    }
    return out;
}
inline QString scenarioPart(const QString& scenario) { return namePart(scenario.simplified()); }
// At most units UTF-16 units of text, cut at a character boundary (never inside a surrogate pair,
// never between a character and its combining marks); a cut text loses its trailing _ and spaces.
inline QString shortened(const QString& text, int units)
{
    if (text.size() <= units) return text;
    if (units <= 0) return {};
    QTextBoundaryFinder boundary(QTextBoundaryFinder::Grapheme, text);
    boundary.setPosition(units);
    const qsizetype at = boundary.isAtBoundary() ? units : boundary.toPreviousBoundary();
    QString out = text.left(qMax<qsizetype>(0, at));
    while (out.endsWith(QLatin1Char('_')) || out.endsWith(QLatin1Char(' '))) out.chop(1);
    return out;
}
inline qint64 durationSeconds(qint64 ms) { return ms <= 0 ? 0 : (ms + 500) / 1000; }
inline QString timePart(const QDateTime& localStart) { return localStart.toString(QStringLiteral("yyyyMMdd_HH-mm-ss")); }
inline QString sequencePart(int sequence) { return QStringLiteral("S") + QString::number(sequence).rightJustified(2, QLatin1Char('0')); }
// savvycan-cap#3 12:49: a capture with ACK checked (the PCAN acknowledges, sends nothing) is "ack".
inline QString kindPart(bool send, bool ack = false)
{
    return send ? QStringLiteral("send") : ack ? QStringLiteral("ack") : QStringLiteral("listen");
}
// Issue #16: a JS Logic version as the name shows it: only the .0 patch of a major.minor.patch
// version is left out (1.5.0 -> 1.5); 1.5.2, 1.5 and 1.5.0.1 stay as they are.
inline QString logicVersionPart(const QString& version)
{
    const QStringList parts = version.split(QLatin1Char('.'));
    if (parts.size() == 3 && !parts[2].isEmpty() && parts[2].count(QLatin1Char('0')) == parts[2].size())
        return parts[0] + QLatin1Char('.') + parts[1];
    return version;
}
// The versions run in the session, as jsv1.5 (two in one send session: jsv1.5+1.6); empty: none ran.
inline QString logicPart(const QStringList& versions)
{
    QStringList parts;
    for (const QString& version : versions) {
        const QString part = logicVersionPart(version.trimmed());
        if (!part.isEmpty() && !parts.contains(part)) parts << part;
    }
    return parts.isEmpty() ? QString() : namePart(QStringLiteral("jsv") + parts.join(QLatin1Char('+')));
}
// savvycan-cap#2: the AFM disabler chosen at Start; UNKNOWN or empty: not part of the name.
inline QString disablerPart(const QString& disabler)
{
    const QString d = disabler.trimmed();
    return d.isEmpty() || d == QLatin1String("UNKNOWN") ? QString() : namePart(QStringLiteral("disabler-") + d);
}
// savvycan-cap#2: send_logic_groups ([{at, on: [groups]}], the run's start and each change) as the
// groups on at any time, in the order they first were; empty array: no part.
inline QString groupsPart(const QJsonArray& changes)
{
    if (changes.isEmpty()) return {};
    QStringList on;
    for (const QJsonValue& change : changes)
        for (const QJsonValue& group : change.toObject().value(QLatin1String("on")).toArray())
            if (!on.contains(group.toString())) on << group.toString();
    return namePart(QStringLiteral("grp-") + (on.isEmpty() ? QStringLiteral("none") : on.join(QLatin1Char('+'))));
}
struct NameLabels { QString disabler; QJsonArray groups; bool ack = false; }; // ack: savvycan-cap#3
// A time as local time with its UTC offset, e.g. 2026-12-09T11:44:25.123+08:00 (session.json).
inline QString localIso(const QDateTime& time)
{
    const QDateTime local = time.toLocalTime();
    return QDateTime(local.date(), local.time(), QTimeZone(local.offsetFromUtc())).toString(Qt::ISODateWithMs);
}

// The folder's name at Start.
inline QString startName(const QDateTime& localStart, bool send, int sequence, bool ack = false)
{
    return timePart(localStart) + QLatin1Char('_') + kindPart(send, ack) + QLatin1Char('_') + sequencePart(sequence);
}
// Its name after Stop. An empty scenario (a Trace-off live session has none) and the JS part of a
// session no logic ran in are left out. Longer than maxUnits: only the Vehicle State is shortened
// (to nothing if need be; the other parts stay even if they alone are longer).
inline QString finalName(const QDateTime& localStart, const QString& scenario, const QStringList& logic, bool send,
                         int sequence, qint64 durationMs, int maxUnits = kMaxNameUnits - kBesideTailUnits,
                         const NameLabels& labels = {})
{
    const auto part = [](const QString& text) { return text.isEmpty() ? QString() : text + QLatin1Char('_'); };
    const QString head = timePart(localStart) + QLatin1Char('_');
    const QString lead = part(disablerPart(labels.disabler)) + part(logicPart(logic));
    const QString tail = kindPart(send, labels.ack) + QLatin1Char('_') + sequencePart(sequence) + QLatin1Char('_') +
                         QString::number(durationSeconds(durationMs)) + QLatin1Char('s');
    const int room = maxUnits - int(head.size() + lead.size() + tail.size());
    const QString all = groupsPart(labels.groups);
    const QString groups = all.size() + 1 <= room ? all : shortened(all, room - 1);
    const QString s = shortened(scenarioPart(scenario), room - int(part(groups).size()) - 1);
    return head + part(s) + lead + part(groups) + tail;
}
inline QString copyName(const QString& name, int copy)
{
    return copy <= 1 ? name : name + QLatin1Char('-') + QString::number(copy);
}
inline int pathUnits(const QString& root) { return int(QDir::toNativeSeparators(QDir(root).absolutePath()).size()); }
// The longest name a session folder in root may have (with a -N copy of suffixUnits) so that no
// name or path passes the limits: its files (the longest name of them, longestInside, and at least
// the session check's record) and its ZIP and upload record beside it.
inline int maxSessionName(const QString& root, int longestInside, int suffixUnits)
{
    const int below = 1 + qMax(longestInside, kLateRecordUnits);
    const int byPath = kMaxPathUnits - pathUnits(root) - 1 - qMax(below, kBesideTailUnits);
    return qMin(kMaxNameUnits - kBesideTailUnits, byPath) - suffixUnits;
}
// The longest file or folder name in a folder (0 when it cannot be read).
inline int longestName(const QString& folder)
{
    int longest = 0;
    for (const QString& name : QDir(folder).entryList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System))
        longest = qMax(longest, int(name.size()));
    return longest;
}
// How much of the Vehicle State the TRC volumes' names may keep: the folder's name comes first.
// Their paths must fit beside the folder's name after Stop as estimated at Start (estimatedName,
// with kStartReserveUnits for what only Stop knows); 0: the TRC names have none of it.
inline int traceScenarioRoom(const QString& root, const QString& estimatedName)
{
    const int byPath = kMaxPathUnits - pathUnits(root) - 1 - int(estimatedName.size()) - kStartReserveUnits - 1 - kTraceFixedUnits;
    return qMax(0, qMin(kMaxNameUnits - kTraceFixedUnits, byPath));
}

// Local start time of a folder named here (either name, with or without -N); invalid otherwise.
inline QDateTime parseStart(const QString& folderName)
{
    static const QRegularExpression re(QStringLiteral(
        "^(\\d{8})_(\\d{2})-(\\d{2})-(\\d{2})_(?:.+_)?(?:send|listen|ack)_S\\d{2,}(?:_\\d+s)?(?:-\\d+)?$"));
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
inline QString createSessionFolder(const QDir& root, const QDateTime& localStart, bool send, int* sequence, QString* why,
                                   bool ack = false)
{
    State& s = state();
    QMutexLocker lock(&s.mutex);
    const int next = s.lastSequence + 1;
    const QString base = startName(localStart, send, next, ack);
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
// A session folder this program made (by its path at Start).
inline bool madeHere(const QString& path)
{
    State& s = state();
    QMutexLocker lock(&s.mutex);
    return s.folders.contains(keyOf(path));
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
