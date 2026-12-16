// BlueV8 issue #2; Claude Code. See sessionacceptance.h.
#include "sessionacceptance.h"
#include "connections/capturesettings.h"
#include <algorithm>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMap>
#include <QRegularExpression>
#include <QSaveFile>
#include <cmath>
#include <optional>

namespace Acceptance {
namespace {
constexpr qint64 maxLineBytes = 4096; // a TRC 1.1 record is under 100 bytes

void addIssue(Volume& v, qint64 line, const QString& what)
{
    ++v.issueCount;
    if (v.issues.size() < v.issueLimit) v.issues.append({v.name, line, what});
}

bool cancelled(const std::atomic_bool* cancel) { return cancel && cancel->load(); }

// One TRC 1.1 record. Basis: PEAK-System, "PEAK CAN TRC File Format" (last update 2025-08-04),
// Version 1.1, pp. 6-7, and Error Warnings under Version 1.0, p. 4:
//   number) offset-ms Type ID DLC bytes...   e.g. "     5)      1346.8  Warng  FFFFFFFF  4  00 00 00 04  BUSLIGHT"
// Type Rx/Tx/Warng/Error; ID 4 hex digits for 11-bit (0000-07FF), 8 for 29-bit (00000000-1FFFFFFF),
// FFFFFFFF for an Error Warning; DLC 0-8; hex bytes or RTR; a Warng carries a 4-byte code, most
// significant byte first, optionally followed by flag names. Code 0x00000002 is OVERRUN: the
// controller was read too late and not every frame was kept.
// Not yet checked against real files written by the PCAN-Basic Trace of this SDK.
struct Record {
    qint64 number = -1; double ms = 0; enum Kind { Data, Remote, Error, Warning } kind = Data;
    quint32 warningCode = 0;
};
constexpr quint32 warningOverrun = 0x00000002;
bool parseRecord(const QByteArray& simplified, Record& r, QString& why)
{
    const QList<QByteArray> t = simplified.split(' ');
    if (t.size() < 5) { why = QStringLiteral("too few fields"); return false; }
    QByteArray number = t[0];
    if (!number.endsWith(')')) { why = QStringLiteral("message number has no ')'"); return false; }
    number.chop(1);
    bool ok = false;
    r.number = number.toLongLong(&ok);
    if (!ok || r.number < 0) { why = QStringLiteral("message number is not a number"); return false; }
    r.ms = t[1].toDouble(&ok);
    if (!ok || !std::isfinite(r.ms) || r.ms < 0) { why = QStringLiteral("time offset is not a number"); return false; }
    const QByteArray type = t[2].toUpper();
    const bool warning = type == "WARNG", error = type == "ERROR";
    if (!warning && !error && type != "RX" && type != "TX") { why = QStringLiteral("unknown record type ") + QString::fromLatin1(t[2]); return false; }
    const quint32 id = t[3].toUInt(&ok, 16);
    if (!ok || (!warning && !error && id > 0x1fffffffU)) { why = QStringLiteral("bad ID"); return false; }
    if (warning && id != 0xffffffffU) { why = QStringLiteral("Warng ID is not FFFFFFFF"); return false; }
    if (!warning && !error && !((t[3].size() == 4 && id <= 0x7ffU) || t[3].size() == 8)) {
        why = QStringLiteral("ID is neither 4 digits up to 07FF nor 8 digits"); return false;
    }
    const int dlc = t[4].toInt(&ok);
    if (!ok || dlc < 0 || dlc > 8) { why = QStringLiteral("bad DLC"); return false; }
    const bool rtr = t.value(5) == "RTR" || t.value(5) == "R";
    if ((warning || error) && (rtr || dlc != 4)) { why = QStringLiteral("bad status record"); return false; }
    if (!rtr) {
        if (t.size() < 5 + dlc) { why = QStringLiteral("fewer data bytes than DLC"); return false; }
        for (int i = 0; i < dlc; ++i) {
            const uint b = t[5 + i].toUInt(&ok, 16);
            if (!ok || b > 255) { why = QStringLiteral("bad data byte"); return false; }
            if (warning) r.warningCode = (r.warningCode << 8) | b;
        }
    }
    r.kind = warning ? Record::Warning : error ? Record::Error : rtr ? Record::Remote : Record::Data;
    return true;
}

QJsonObject readSessionJson(const QString& folder, bool& ok)
{
    QFile f(QDir(folder).filePath(QStringLiteral("session.json")));
    ok = false;
    if (!f.open(QIODevice::ReadOnly) || f.size() > 16 * 1024 * 1024) return {};
    QJsonParseError e;
    const auto doc = QJsonDocument::fromJson(f.readAll(), &e);
    ok = e.error == QJsonParseError::NoError && doc.isObject();
    return ok ? doc.object() : QJsonObject();
}

// Last complete line of a JSON-lines file, read from the end of the file only.
QJsonObject lastJsonLine(const QString& folder, const QString& name)
{
    QFile f(QDir(folder).filePath(name));
    if (!f.open(QIODevice::ReadOnly)) return {};
    const qint64 tail = qMin<qint64>(f.size(), 256 * 1024);
    if (!f.seek(f.size() - tail)) return {};
    const QList<QByteArray> lines = f.read(tail).split('\n');
    for (auto it = lines.crbegin(); it != lines.crend(); ++it) {
        const auto doc = QJsonDocument::fromJson(it->trimmed());
        if (doc.isObject()) return doc.object();
    }
    return {};
}
QJsonObject lastHealthSample(const QString& folder)
{
    return lastJsonLine(folder, QStringLiteral("health.jsonl"));
}

// First line of a JSON-lines file (its header), read from the start of the file only.
QJsonObject firstJsonLine(const QString& folder, const QString& name)
{
    QFile f(QDir(folder).filePath(name));
    if (!f.open(QIODevice::ReadOnly)) return {};
    const auto doc = QJsonDocument::fromJson(f.readLine(1024 * 1024).trimmed());
    return doc.isObject() ? doc.object() : QJsonObject();
}

// Fields the writer always records. Absent or of the wrong type means UNKNOWN, never a pass.
std::optional<bool> flag(const QJsonObject& o, QLatin1StringView key)
{
    const QJsonValue v = o.value(key);
    if (!v.isBool()) return std::nullopt;
    return v.toBool();
}
std::optional<qint64> count(const QJsonObject& o, QLatin1StringView key)
{
    const QJsonValue v = o.value(key);
    if (!v.isDouble()) return std::nullopt;
    const double d = v.toDouble();
    if (!std::isfinite(d) || d < 0 || d != std::floor(d) || d > 9.0e15) return std::nullopt;
    return qint64(d);
}

bool hashFile(const QString& folder, const QString& name, Input& input)
{
    QFile f(QDir(folder).filePath(name));
    if (!f.open(QIODevice::ReadOnly)) return false;
    QCryptographicHash h(QCryptographicHash::Sha256);
    if (!h.addData(&f)) return false;
    input = {name, f.size(), h.result().toHex()};
    return true;
}

QString number(qint64 n) { return QString::number(n); }
QString bytesText(qint64 n)
{
    return n < 1024 * 1024 ? QStringLiteral("%1 bytes").arg(n)
                           : QStringLiteral("%1 MiB (%2 bytes)").arg(double(n) / (1024.0 * 1024.0), 0, 'f', 1).arg(n);
}
QString where(const Issue& i)
{
    return i.line > 0 ? QStringLiteral("%1 line %2: %3").arg(i.file).arg(i.line).arg(i.what)
                      : QStringLiteral("%1: %2").arg(i.file, i.what);
}
} // namespace

namespace {
// The position after the last line end of an open file (0: it has none; -1: it cannot be read),
// found from the end; the file is left at position 0.
qint64 lastLineEnd(QFile& f)
{
    constexpr qint64 chunk = 64 * 1024;
    for (qint64 end = f.size(); end > 0;) {
        const qint64 from = qMax<qint64>(0, end - chunk);
        if (!f.seek(from)) return -1;
        const QByteArray data = f.read(end - from);
        if (data.size() != end - from) return -1;
        const qsizetype at = data.lastIndexOf('\n');
        if (at >= 0) return f.seek(0) ? from + at + 1 : -1;
        end = from;
    }
    return f.seek(0) ? 0 : -1;
}
} // namespace

qint64 completeBytes(const QString& path)
{
    QFile f(path);
    return f.open(QIODevice::ReadOnly) ? lastLineEnd(f) : -1;
}

QDateTime lastRecordTime(const QString& path)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) return {};
    const qint64 complete = lastLineEnd(f);
    if (complete <= 0) return {};
    double startDays = 0;
    bool startValid = false;
    while (f.pos() < complete) { // the header, before the first record
        const QByteArray raw = f.readLine(maxLineBytes);
        if (raw.isEmpty()) return {};
        if (raw.startsWith(";$STARTTIME=")) { startDays = QString::fromLatin1(raw.mid(12).trimmed()).toDouble(&startValid); break; }
        if (!raw.startsWith(';') && !raw.trimmed().isEmpty()) break;
    }
    if (!startValid || !std::isfinite(startDays) || startDays < 0 || startDays > 2958465) return {};
    const qint64 tail = qMin<qint64>(complete, 64 * 1024);
    if (!f.seek(complete - tail)) return {};
    QList<QByteArray> lines = f.read(tail).split('\n');
    if (tail < complete && !lines.isEmpty()) lines.removeFirst(); // begins inside a line
    for (auto it = lines.crbegin(); it != lines.crend(); ++it) {
        const QByteArray s = it->simplified();
        if (s.isEmpty() || s.startsWith(';')) continue;
        Record r; QString why;
        if (!parseRecord(s, r, why)) continue;
        // Wall-clock local date and time of $STARTTIME (the days since 1899-12-30 and the time of
        // day, not an elapsed time: no historical time zone offset comes into it), then the offset.
        qint64 days = qint64(std::floor(startDays));
        qint64 ms = std::llround((startDays - double(days)) * 86400000.0);
        if (ms >= 86400000) { ++days; ms -= 86400000; }
        const QDateTime start(QDate(1899, 12, 30).addDays(days), QTime::fromMSecsSinceStartOfDay(int(ms)));
        return start.addMSecs(std::llround(r.ms));
    }
    return {};
}

// Issue #22 7781531899: what is wrong with a volume's header lines, empty when nothing is.
QString headerProblem(const Volume& v)
{
    if (v.readError && v.version.isEmpty()) return QStringLiteral("%1 could not be read").arg(v.name);
    if (v.bytes == 0) return QStringLiteral("%1 is empty (0 bytes)").arg(v.name);
    QStringList what;
    if (v.version.isEmpty()) what << QStringLiteral("no $FILEVERSION line");
    else if (v.version != QStringLiteral("1.1")) what << QStringLiteral("file version is %1, not 1.1").arg(v.version);
    if (v.startTime.isEmpty()) what << QStringLiteral("no $STARTTIME line");
    else if (!v.startValid) what << QStringLiteral("$STARTTIME is not a number");
    if (what.isEmpty()) return {};
    return QStringLiteral("%1 (%2, %3 records): %4").arg(v.name, bytesText(v.bytes), QString::number(v.records), what.join(QStringLiteral(", ")));
}

qint64 TraceResult::totalBytes() const { qint64 n = 0; for (const auto& v : volumes) n += v.bytes; return n; }
qint64 TraceResult::totalRecords() const { qint64 n = 0; for (const auto& v : volumes) n += v.records; return n; }

Volume checkVolume(const QString& path, const std::atomic_bool* cancel)
{
    Volume v;
    v.issueLimit = CaptureSettings::load().acceptanceIssues; // BlueV8 Settings (issue #4 7535146172)
    v.name = QFileInfo(path).fileName();
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) { v.readError = true; addIssue(v, 0, QStringLiteral("cannot open: ") + f.errorString()); return v; }
    v.bytes = f.size();
    // Issue #18 7586310248 c: a last line without a line end was cut off (a power loss, a forced end).
    // It is left out: not checked, not hashed, not packed (SessionZip packs the same bytes).
    const qint64 complete = lastLineEnd(f);
    if (complete < 0) { v.readError = true; addIssue(v, 0, QStringLiteral("read failed: ") + f.errorString()); return v; }
    v.cutBytes = v.bytes - complete;
    v.lastLineComplete = v.cutBytes == 0;
    QCryptographicHash hash(QCryptographicHash::Sha256); // of every byte checked, in order
    qint64 line = 0;
    bool sawRecord = false;
    while (f.pos() < complete) {
        if ((line & 0xfff) == 0 && cancelled(cancel)) return v;
        QByteArray raw = f.readLine(maxLineBytes);
        hash.addData(raw);
        if (raw.isEmpty() && !f.atEnd()) { v.readError = true; addIssue(v, line + 1, QStringLiteral("read failed: ") + f.errorString()); break; }
        ++line;
        if (!raw.endsWith('\n')) { // over-long line (it ends by complete): skip the rest of it
            while (f.pos() < complete) {
                const QByteArray more = f.readLine(maxLineBytes);
                hash.addData(more);
                if (more.endsWith('\n') || more.isEmpty()) break;
            }
            ++v.malformed; addIssue(v, line, QStringLiteral("line longer than %1 bytes").arg(maxLineBytes)); continue;
        }
        if (raw.startsWith(';')) {
            if (raw.startsWith(";$FILEVERSION=")) v.version = QString::fromLatin1(raw.mid(14).trimmed());
            else if (raw.startsWith(";$STARTTIME=")) {
                v.startTime = QString::fromLatin1(raw.mid(12).trimmed());
                v.startDays = v.startTime.toDouble(&v.startValid);
                if (!v.startValid) addIssue(v, line, QStringLiteral("STARTTIME is not a number"));
            }
            continue;
        }
        const QByteArray s = raw.simplified();
        if (s.isEmpty()) continue;
        if (!sawRecord) {
            sawRecord = true;
            if (v.version.isEmpty()) addIssue(v, line, QStringLiteral("record before any $FILEVERSION header"));
        }
        Record r; QString why;
        if (!parseRecord(s, r, why)) { ++v.malformed; addIssue(v, line, why); continue; }
        ++v.records;
        switch (r.kind) {
        case Record::Data: ++v.dataFrames; break;
        case Record::Remote: ++v.remoteFrames; break;
        case Record::Error: ++v.errorRecords; break;
        case Record::Warning:
            ++v.warningRecords;
            if (r.warningCode & warningOverrun) {
                ++v.overrunWarnings;
                addIssue(v, line, QStringLiteral("OVERRUN error warning: frames were lost"));
            }
            break;
        }
        if (v.firstNumber < 0) { v.firstNumber = r.number; v.firstMs = r.ms; }
        else {
            if (r.number > v.lastNumber + 1) {
                v.numberGaps += r.number - v.lastNumber - 1;
                addIssue(v, line, QStringLiteral("message number jumps from %1 to %2").arg(v.lastNumber).arg(r.number));
            } else if (r.number <= v.lastNumber) {
                ++v.numberBackwards;
                addIssue(v, line, QStringLiteral("message number %1 after %2").arg(r.number).arg(v.lastNumber));
            }
            if (r.ms < v.lastMs) {
                ++v.timeBackwards;
                addIssue(v, line, QStringLiteral("time offset goes back from %1 to %2 ms").arg(v.lastMs, 0, 'f', 1).arg(r.ms, 0, 'f', 1));
            }
        }
        v.lastNumber = r.number; v.lastMs = r.ms;
    }
    if (v.cutBytes > 0)
        addIssue(v, line + 1, QStringLiteral("last line has no line end (file cut off): its %1 bytes are left out of the check and the ZIP")
                                  .arg(v.cutBytes));
    if (!v.readError && f.pos() == complete) v.sha256 = hash.result().toHex();
    if (v.version.isEmpty()) addIssue(v, 0, QStringLiteral("no $FILEVERSION header"));
    else if (v.version != QStringLiteral("1.1")) addIssue(v, 0, QStringLiteral("file version is %1, not 1.1").arg(v.version));
    if (v.startTime.isEmpty()) addIssue(v, 0, QStringLiteral("no $STARTTIME header"));
    return v;
}

QList<QPair<int, QString>> traceFiles(const QString& folder, const QString& prefix, QStringList* unexpected)
{
    const QDir dir(folder);
    const QRegularExpression own(QStringLiteral("^(?:%1)?PCAN_USBBUS1(?:_([0-9]+))?\\.trc$")
                                     .arg(QRegularExpression::escape(prefix)),
                                 QRegularExpression::CaseInsensitiveOption);
    QMap<int, QString> byIndex;
    const auto entries = dir.entryInfoList({QStringLiteral("*.trc"), QStringLiteral("*.TRC")},
                                           QDir::Files | QDir::Hidden | QDir::NoSymLinks, QDir::Name);
    QStringList seen;
    for (const auto& info : entries) {
        if (seen.contains(info.fileName(), Qt::CaseInsensitive)) continue;
        seen << info.fileName();
        const auto m = own.match(info.fileName());
        bool ok = true;
        const int index = m.hasMatch() && m.capturedLength(1) ? m.captured(1).toInt(&ok) : 0;
        if (!m.hasMatch() || !ok || byIndex.contains(index)) { if (unexpected) *unexpected << info.fileName(); continue; }
        byIndex.insert(index, info.absoluteFilePath());
    }
    QList<QPair<int, QString>> files;
    for (auto it = byIndex.cbegin(); it != byIndex.cend(); ++it) files.append({it.key(), it.value()});
    return files;
}

TraceResult checkTrace(const QString& folder, const QString& prefix, const std::atomic_bool* cancel)
{
    TraceResult result;
    const QDir dir(folder);
    result.folderReadable = dir.exists() && dir.isReadable();
    if (!result.folderReadable) return result;
    const auto files = traceFiles(folder, prefix, &result.unexpectedFiles);
    QList<int> indexes;
    for (const auto& file : files) {
        if (cancelled(cancel)) { result.canceled = true; return result; }
        Volume v = checkVolume(file.second, cancel);
        v.index = file.first;
        indexes << file.first;
        result.volumes << v;
    }
    if (cancelled(cancel)) { result.canceled = true; return result; }
    if (!indexes.isEmpty())
        for (int i = 1; i < indexes.last(); ++i) if (!indexes.contains(i)) result.missingIndexes << i;
    return result;
}

QString markText(Mark mark)
{
    switch (mark) {
    case Mark::Pass: return QStringLiteral("✓");
    case Mark::Fail: return QStringLiteral("✗");
    case Mark::Unknown: return QStringLiteral("?");
    case Mark::Info: return QStringLiteral("i");
    }
    return QStringLiteral("?");
}

int Report::failures() const { int n = 0; for (const auto& r : rows) n += r.mark == Mark::Fail; return n; }
int Report::unknowns() const { int n = 0; for (const auto& r : rows) n += r.mark == Mark::Unknown; return n; }

QString Report::headline() const
{
    const qint64 records = trace.totalRecords();
    const QString counts = QStringLiteral("%1 TRC volume(s), %2 records, %3")
                               .arg(trace.volumes.size()).arg(records).arg(bytesText(trace.totalBytes()));
    if (trace.canceled) return QStringLiteral("Session check canceled; nothing concluded");
    if (failures()) return QStringLiteral("Session check: %1 problem(s), %2 open question(s); %3. Original files kept.")
                               .arg(failures()).arg(unknowns()).arg(counts);
    if (unknowns()) return QStringLiteral("Session check: no problem found, %1 open question(s); %2. Completeness not proven.")
                               .arg(unknowns()).arg(counts);
    return QStringLiteral("Session check: no problem found in the checked items; %1. Completeness not proven.").arg(counts);
}

QString Report::plainText() const
{
    QStringList out{QStringLiteral("BlueV8 session check"), QStringLiteral("Folder: ") + QDir::toNativeSeparators(folder),
                    QStringLiteral("Session: ") + (sessionId.isEmpty() ? QStringLiteral("UNKNOWN") : sessionId),
                    QStringLiteral("Checked (UTC): ") + checkedUtc, headline(), QString()};
    QString group;
    for (const auto& r : rows) {
        if (r.group != group) { group = r.group; out << QStringLiteral("[%1]").arg(group); }
        out << QStringLiteral("%1 %2: %3").arg(markText(r.mark), r.title, r.detail);
    }
    out << QString() << QStringLiteral("✓ checked and fine  ✗ problem  ? not known / needs a look  i information");
    out << QStringLiteral("Continuous message numbers do not prove that no frame was lost.");
    return out.join('\n');
}

QJsonObject Report::toJson() const
{
    QJsonArray rowArray;
    for (const auto& r : rows)
        rowArray.append(QJsonObject{{"group", r.group}, {"title", r.title}, {"mark", markText(r.mark)}, {"detail", r.detail}});
    QJsonArray volumeArray;
    for (const auto& v : trace.volumes) {
        QJsonArray issues;
        for (const auto& i : v.issues) issues.append(QJsonObject{{"line", i.line}, {"what", i.what}});
        volumeArray.append(QJsonObject{{"file", v.name}, {"index", v.index}, {"bytes", v.bytes},
            {"file_version", v.version}, {"start_time_raw", v.startTime}, {"records", v.records},
            {"data_frames", v.dataFrames}, {"rtr_frames", v.remoteFrames}, {"error_records", v.errorRecords},
            {"warning_records", v.warningRecords}, {"overrun_warnings", v.overrunWarnings}, {"malformed_lines", v.malformed},
            {"first_number", v.firstNumber}, {"last_number", v.lastNumber},
            {"first_offset_ms", v.firstMs}, {"last_offset_ms", v.lastMs},
            {"number_gaps", v.numberGaps}, {"number_backwards", v.numberBackwards},
            {"time_backwards", v.timeBackwards}, {"last_line_complete", v.lastLineComplete}, {"cut_bytes_left_out", v.cutBytes},
            {"read_error", v.readError}, {"issue_count", v.issueCount}, {"issues_first", issues}});
    }
    QJsonArray missing; for (int i : trace.missingIndexes) missing.append(i);
    QJsonArray inputArray;
    for (const auto& i : inputs)
        inputArray.append(QJsonObject{{"name", i.name}, {"bytes", i.bytes}, {"sha256", QString::fromLatin1(i.sha256)}});
    // schema 2 (issue #2 audit): "inputs" ties the result to the exact bytes checked.
    return QJsonObject{{"schema", 2}, {"tool", "BlueV8 session acceptance (issue #2)"}, {"inputs", inputArray},
        {"session_id", sessionId}, {"checked_utc", checkedUtc}, {"headline", headline()},
        {"failures", failures()}, {"open_questions", unknowns()},
        {"completeness", "UNKNOWN: this check cannot prove that no frame was lost"},
        {"trc_volumes", volumeArray}, {"trc_missing_indexes", missing},
        {"trc_unexpected_files", QJsonArray::fromStringList(trace.unexpectedFiles)},
        {"trc_total_bytes", trace.totalBytes()}, {"trc_total_records", trace.totalRecords()},
        {"canceled", trace.canceled}, {"rows", rowArray}};
}

Report checkSession(const QString& folder, const std::atomic_bool* cancel)
{
    Report report;
    report.folder = folder;
    report.checkedUtc = QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs);
    const QJsonObject s = readSessionJson(folder, report.sessionJsonRead);
    const QJsonObject fin = s.value("final_state").toObject();
    const QJsonObject health = lastHealthSample(folder);
    // Issue #4 7516969432: a session that never enabled Trace (AFM live input; a send session records TRC)
    // says so in session.json; it has no TRC file and none is expected.
    const bool traceNotUsed = s.value("trace").toString().startsWith(QStringLiteral("not used"));
    report.sessionId = s.value("session_id").toString(QFileInfo(folder).fileName());
    report.trace = checkTrace(folder, s.value("trace_filename_prefix").toString(), cancel);
    if (report.trace.canceled) return report;
    for (const auto& v : report.trace.volumes)
        if (!v.sha256.isEmpty()) report.inputs.append({v.name, v.bytes - v.cutBytes, v.sha256}); // the bytes packed
    for (const QString& name : {QStringLiteral("session.json"), QStringLiteral("health.jsonl"),
                                QStringLiteral("send-session.jsonl"), QStringLiteral("diagnostics.jsonl")}) {
        Input input;
        if (hashFile(folder, name, input)) report.inputs.append(input);
    }
    auto add = [&](const QString& group, const QString& title, Mark mark, const QString& detail) {
        report.rows.append({group, title, mark, detail});
    };
    const QString capture = QStringLiteral("Capture"), files = QStringLiteral("Files"), quality = QStringLiteral("Data quality");
    const auto& volumes = report.trace.volumes;
    const std::optional<qint64> receivedField = count(fin, QLatin1StringView("received"));
    const bool received = receivedField.has_value();
    const qint64 receivedCount = receivedField.value_or(-1);

    // ---- Capture: how the session ended, from its own record.
    if (!report.sessionJsonRead) {
        add(capture, QStringLiteral("Session record"), Mark::Unknown, QStringLiteral("session.json missing or unreadable; capture state UNKNOWN"));
    } else {
        const QString end = s.value("end_reason").toString();
        const std::optional<bool> failure = flag(fin, QLatin1StringView("capture_failure"));
        add(capture, QStringLiteral("Ended"),
            failure.value_or(false) ? Mark::Fail : end == QStringLiteral("normal_stop") && failure ? Mark::Pass : Mark::Unknown,
            QStringLiteral("end reason %1%2").arg(end.isEmpty() ? QStringLiteral("not recorded") : end,
                                                 !failure ? QStringLiteral("; capture failure flag not recorded")
                                                 : *failure ? QStringLiteral("; a capture failure was recorded") : QString()));
        const QString traceState = s.value("trace_final").toObject().value("state").toString();
        const bool traceUnconfirmed = traceState.isEmpty() || traceState == QStringLiteral("unknown");
        add(capture, QStringLiteral("Trace closed"), traceState == QStringLiteral("confirmed_off") ? Mark::Pass :
            traceUnconfirmed ? (traceNotUsed ? Mark::Info : Mark::Unknown) : Mark::Fail,
            traceNotUsed && traceUnconfirmed
                ? QStringLiteral("Trace was never enabled in this session (live input or send session)")
                : QStringLiteral("Trace state at Stop: %1").arg(traceState.isEmpty() ? QStringLiteral("not recorded") : traceState));
        const std::optional<bool> releaseUnknown = flag(fin, QLatin1StringView("resource_release_unknown"));
        add(capture, QStringLiteral("Device released"), releaseUnknown == false ? Mark::Pass : Mark::Unknown,
            !releaseUnknown ? QStringLiteral("release not recorded") : *releaseUnknown ? QStringLiteral("release not confirmed")
                                                                     : QStringLiteral("released"));
        const std::optional<bool> incomplete = flag(s, QLatin1StringView("diagnostic_incomplete"));
        const std::optional<bool> timedOut = flag(s, QLatin1StringView("startup_timed_out"));
        const std::optional<qint64> writeErrors = count(s, QLatin1StringView("write_errors"));
        QStringList notRecorded;
        if (!incomplete) notRecorded << QStringLiteral("diagnostic_incomplete");
        if (!timedOut) notRecorded << QStringLiteral("startup_timed_out");
        if (!writeErrors) notRecorded << QStringLiteral("write_errors");
        const bool bad = incomplete.value_or(false) || timedOut.value_or(false) || writeErrors.value_or(0) > 0;
        add(capture, QStringLiteral("Diagnostics"), bad || !notRecorded.isEmpty() ? Mark::Unknown : Mark::Pass,
            bad ? QStringLiteral("diagnostic record incomplete (write errors %1%2)")
                      .arg(writeErrors ? number(*writeErrors) : QStringLiteral("not recorded"),
                           timedOut.value_or(false) ? QStringLiteral("; startup timed out") : QString())
                : !notRecorded.isEmpty() ? QStringLiteral("not recorded in session.json: %1").arg(notRecorded.join(QStringLiteral(", ")))
                : QStringLiteral("health and session records complete"));
        const auto started = QDateTime::fromString(s.value("started_utc").toString(), Qt::ISODateWithMs);
        const auto ended = QDateTime::fromString(s.value("ended_utc").toString(), Qt::ISODateWithMs);
        add(capture, QStringLiteral("Duration"), Mark::Info, started.isValid() && ended.isValid()
            ? QStringLiteral("%1 s (%2 to %3 UTC); API frames received %4")
                  .arg(started.msecsTo(ended) / 1000.0, 0, 'f', 1).arg(s.value("started_utc").toString(), s.value("ended_utc").toString())
                  .arg(received ? number(receivedCount) : QStringLiteral("UNKNOWN"))
            : QStringLiteral("start or end time not recorded"));
    }

    // ---- Files: what is on disk now.
    if (!report.trace.folderReadable) {
        add(files, QStringLiteral("Session folder"), Mark::Fail, QStringLiteral("cannot read ") + QDir::toNativeSeparators(folder));
    } else {
        Mark found = Mark::Pass;
        QString detail = QStringLiteral("%1 volume(s): %2").arg(volumes.size()).arg(bytesText(report.trace.totalBytes()));
        if (volumes.isEmpty() && traceNotUsed) {
            found = Mark::Info;
            detail = QStringLiteral("none expected: Trace was not used in this session (live input or send session)");
        } else if (volumes.isEmpty()) {
            found = received && receivedCount > 0 ? Mark::Fail : Mark::Unknown;
            detail = received && receivedCount > 0 ? QStringLiteral("no TRC file, but %1 frames were received").arg(receivedCount)
                                                   : QStringLiteral("no TRC file");
        }
        add(files, QStringLiteral("TRC volumes"), found, detail);
        // Issue #4 7516969432: a send session's own records, reported for a session that has
        // them or, by its mode in session.json, should have them.
        const bool haveSend = QFile::exists(QDir(folder).filePath(QStringLiteral("send-session.jsonl")));
        const bool haveDiagnostics = QFile::exists(QDir(folder).filePath(QStringLiteral("diagnostics.jsonl")));
        if (haveSend || haveDiagnostics || s.value("mode").toString().startsWith(QStringLiteral("active Classic CAN send session"))) {
            // Issue #4 7536403933: send-session.jsonl is appended as the session goes; its final
            // line (written once the session ended) has the send counters and the summary of
            // diagnostics.jsonl, and says whether every record was written.
            const QJsonObject sendHeader = haveSend ? firstJsonLine(folder, QStringLiteral("send-session.jsonl")) : QJsonObject();
            const QJsonObject sendLast = haveSend ? lastJsonLine(folder, QStringLiteral("send-session.jsonl")) : QJsonObject();
            const bool sendRead = sendLast.value("type").toString() == QStringLiteral("final");
            const QJsonObject send = sendRead ? sendLast : QJsonObject();
            Mark sendMark = Mark::Unknown;
            QString sendDetail;
            if (sendRead && sendLast.value("complete").toBool()) {
                sendMark = Mark::Pass;
                sendDetail = QStringLiteral("send-session.jsonl: mode %1, %2 frame record(s), closed (%3)")
                                 .arg(sendHeader.value("mode").toString(QStringLiteral("not recorded")))
                                 .arg(sendLast.value("entries_written").toInteger())
                                 .arg(sendLast.value("reason").toString(QStringLiteral("no reason recorded")));
            } else if (sendRead) {
                sendMark = Mark::Fail;
                sendDetail = QStringLiteral("send-session.jsonl is closed but NOT complete: %1 written, %2 not recorded (queue full), %3 lost (write failed)")
                                 .arg(sendLast.value("entries_written").toInteger())
                                 .arg(sendLast.value("dropped_queue_full").toInteger())
                                 .arg(sendLast.value("lost_write_failed").toInteger());
            } else if (haveSend) {
                if (sendHeader.isEmpty()) sendMark = Mark::Fail; // as an unreadable report was before
                sendDetail = sendHeader.isEmpty()
                    ? QStringLiteral("send-session.jsonl cannot be read: no header line")
                    : QStringLiteral("send-session.jsonl has no final line: it was cut off or is still being written; what is there is kept");
            } else {
                sendDetail = QStringLiteral("send-session.jsonl is missing");
            }
            add(files, QStringLiteral("Send session record"), sendMark, sendDetail);
            // diagnostics.jsonl is complete only with its final line (written once Stop was
            // complete) saying so; a queue overflow or a write failure is recorded in the file
            // and in send-session.jsonl's summary and is a failure here, never a silent gap.
            const QJsonObject summary = send.value("diagnostics").toObject();
            const QJsonObject last = haveDiagnostics ? lastJsonLine(folder, QStringLiteral("diagnostics.jsonl")) : QJsonObject();
            const bool closed = last.value("type").toString() == QStringLiteral("final");
            Mark record = Mark::Unknown;
            QString recordDetail;
            if (closed && last.value("complete").toBool()) {
                record = Mark::Pass;
                recordDetail = QStringLiteral("diagnostics.jsonl: %1 entries, closed (%2)")
                                   .arg(last.value("entries_written").toInteger())
                                   .arg(last.value("reason").toString(QStringLiteral("no reason recorded")));
            } else if (closed) {
                record = Mark::Fail;
                recordDetail = QStringLiteral("diagnostics.jsonl is closed but NOT complete: %1 written, %2 not recorded (queue full), %3 lost (write failed)")
                                   .arg(last.value("entries_written").toInteger())
                                   .arg(last.value("dropped_queue_full").toInteger())
                                   .arg(last.value("lost_write_failed").toInteger());
            } else if (summary.value("write_failed").toBool()) {
                record = Mark::Fail;
                recordDetail = QStringLiteral("diagnostics.jsonl could not be written: %1; what was written before is kept")
                                   .arg(summary.value("error").toString(QStringLiteral("no error text recorded")));
            } else if (haveDiagnostics) {
                recordDetail = QStringLiteral("diagnostics.jsonl has no final line: it was cut off or is still being written; what is there is kept");
            } else {
                recordDetail = QStringLiteral("diagnostics.jsonl is missing: the diagnostic requests and answers of this session were not recorded");
            }
            // Issue #4 7522133770 item 2: the record is the session's evidence only if the session
            // also gave every received frame and every send result to the diagnostic handlers. The
            // four losses are counted apart: received frames not delivered (receive_dropped), send
            // results not delivered (results_dropped), entries that did not fit the record's
            // queue, entries lost when writing failed. Any of them fails; not knowing the first two
            // (no final line in send-session.jsonl) leaves a closed record INCOMPLETE (UNKNOWN).
            const QJsonObject sendCounters = send.value("counters").toObject();
            const bool deliveryKnown = sendRead && sendCounters.contains(QStringLiteral("receive_dropped"))
                                       && sendCounters.contains(QStringLiteral("results_dropped"));
            const qint64 receiveDropped = sendCounters.value(QStringLiteral("receive_dropped")).toInteger();
            const qint64 resultsDropped = sendCounters.value(QStringLiteral("results_dropped")).toInteger();
            if (deliveryKnown && (receiveDropped > 0 || resultsDropped > 0)) {
                const QString lost = QStringLiteral("%1 received frame(s) not given to the diagnostic handlers (receive_dropped), "
                                                    "%2 send result(s) not given to them (results_dropped)")
                                         .arg(receiveDropped).arg(resultsDropped);
                if (record == Mark::Pass)
                    recordDetail = QStringLiteral("diagnostics.jsonl is closed (%1 entries), but the diagnostic evidence is NOT complete: %2")
                                       .arg(last.value("entries_written").toInteger()).arg(lost);
                else
                    recordDetail += QStringLiteral("; also %1").arg(lost);
                record = Mark::Fail;
            } else if (!deliveryKnown && record == Mark::Pass) {
                record = Mark::Unknown;
                recordDetail += QStringLiteral("; INCOMPLETE: send-session.jsonl does not say whether received frames or send results were lost");
            }
            add(files, QStringLiteral("Diagnostics record"), record, recordDetail);
        }
        if (!volumes.isEmpty()) {
            QStringList missing; for (int i : report.trace.missingIndexes) missing << number(i);
            add(files, QStringLiteral("Volume sequence"), missing.isEmpty() ? Mark::Pass : Mark::Fail,
                missing.isEmpty() ? (volumes.last().index > 0 ? QStringLiteral("no volume missing between _1 and _%1").arg(volumes.last().index)
                                                              : QStringLiteral("single volume"))
                                  : QStringLiteral("missing volume(s) _%1").arg(missing.join(QStringLiteral(", _"))));
            QStringList bad;
            for (const auto& v : volumes) if (const QString why = headerProblem(v); !why.isEmpty()) bad << why;
            // Tells a capture that received nothing from one whose frames are not in the file.
            if (!bad.isEmpty() && report.trace.totalRecords() == 0 && received)
                bad << QStringLiteral("frames received in this session: %1").arg(receivedCount);
            add(files, QStringLiteral("TRC 1.1 headers"), bad.isEmpty() ? Mark::Pass : Mark::Fail,
                bad.isEmpty() ? QStringLiteral("every volume has $FILEVERSION=1.1 and a $STARTTIME")
                              : bad.join(QStringLiteral("; ")));
            // Issue #18 7586310248 c: a volume whose last line was cut off (a power loss, a forced end) does
            // not stop the Upload: that line is left out of the check and the ZIP, the rest is checked as usual.
            QStringList unreadable, cut;
            for (const auto& v : volumes) {
                if (v.readError) unreadable << v.name;
                else if (!v.lastLineComplete) cut << QStringLiteral("%1 (%2 bytes)").arg(v.name).arg(v.cutBytes);
            }
            QStringList detail;
            if (!unreadable.isEmpty()) detail << QStringLiteral("unreadable: %1").arg(unreadable.join(QStringLiteral(", ")));
            if (!cut.isEmpty())
                detail << QStringLiteral("last line cut off (no line end), left out of the check and the ZIP: %1").arg(cut.join(QStringLiteral(", ")));
            add(files, QStringLiteral("Files readable and ended"),
                !unreadable.isEmpty() ? Mark::Fail : !cut.isEmpty() ? Mark::Unknown : Mark::Pass,
                detail.isEmpty() ? QStringLiteral("every volume read to the end; last line complete") : detail.join(QStringLiteral("; ")));
        }
        if (!report.trace.unexpectedFiles.isEmpty())
            add(files, QStringLiteral("Other TRC files"), Mark::Unknown,
                QStringLiteral("not part of this session's names, not checked: %1").arg(report.trace.unexpectedFiles.join(QStringLiteral(", "))));
        if (fin.contains("trace_total_bytes"))
            add(files, QStringLiteral("Size recorded during capture"), Mark::Info,
                QStringLiteral("session.json last sampled %1; actual size now %2 (the actual size is the one to trust)")
                    .arg(fin.value("trace_total_bytes").toInteger(-1) < 0 // -1/null: query failed or not run
                         ? QStringLiteral("UNKNOWN (storage query failed or not run)")
                         : bytesText(fin.value("trace_total_bytes").toInteger()))
                    .arg(bytesText(report.trace.totalBytes())));
    }

    // ---- Data quality: inside the records.
    if (!volumes.isEmpty()) {
        qint64 malformed = 0, gaps = 0, back = 0, timeBack = 0, errors = 0, warnings = 0, overrunWarnings = 0;
        QList<Issue> first;
        for (const auto& v : volumes) {
            malformed += v.malformed; gaps += v.numberGaps; back += v.numberBackwards; timeBack += v.timeBackwards;
            errors += v.errorRecords; warnings += v.warningRecords; overrunWarnings += v.overrunWarnings;
            for (const auto& i : v.issues) if (first.size() < 3) first << i;
        }
        auto firstText = [&] { QStringList t; for (const auto& i : first) t << where(i); return t.isEmpty() ? QString() : QStringLiteral("; first: ") + t.join(QStringLiteral("; ")); };
        add(quality, QStringLiteral("Record format"), malformed ? Mark::Fail : Mark::Pass,
            malformed ? QStringLiteral("%1 line(s) not valid TRC 1.1 records%2").arg(malformed).arg(firstText())
                      : QStringLiteral("%1 records, all valid TRC 1.1").arg(report.trace.totalRecords()));
        add(quality, QStringLiteral("Message numbers within each volume"), gaps || back ? Mark::Fail : Mark::Pass,
            gaps || back ? QStringLiteral("%1 number(s) skipped, %2 repeated or backwards%3").arg(gaps).arg(back).arg(firstText())
                         : QStringLiteral("continuous (this alone does not prove no frame was lost)"));
        add(quality, QStringLiteral("Time offsets within each volume"), timeBack ? Mark::Fail : Mark::Pass,
            timeBack ? QStringLiteral("%1 step(s) back in time%2").arg(timeBack).arg(firstText()) : QStringLiteral("never go back"));
        if (volumes.size() > 1) {
            // How the real SDK numbers and times segmented volumes is not yet verified on
            // hardware: report what is there, conclude nothing about the gap between volumes.
            QStringList seams;
            for (int i = 1; i < volumes.size(); ++i)
                seams << QStringLiteral("%1→%2: numbers %3→%4, STARTTIME %5→%6")
                             .arg(volumes[i - 1].index).arg(volumes[i].index).arg(volumes[i - 1].lastNumber).arg(volumes[i].firstNumber)
                             .arg(volumes[i - 1].startTime, volumes[i].startTime);
            add(quality, QStringLiteral("Between volumes"), Mark::Unknown,
                QStringLiteral("not judged until real segmented SDK files are verified; ") + seams.join(QStringLiteral("; ")));
        }
        if (received) {
            const qint64 records = report.trace.totalRecords();
            add(quality, QStringLiteral("Records vs frames received"), records == receivedCount ? Mark::Pass : Mark::Unknown,
                records == receivedCount ? QStringLiteral("%1 = %2 received by the PCAN API (not proof of zero loss on the bus)").arg(records).arg(receivedCount)
                                         : QStringLiteral("%1 records in TRC, %2 received by the PCAN API; needs a look").arg(records).arg(receivedCount));
        }
        if (overrunWarnings)
            add(quality, QStringLiteral("Overrun warnings in TRC"), Mark::Fail,
                QStringLiteral("%1 Warng record(s) with the OVERRUN flag: the controller lost frames").arg(overrunWarnings));
        const std::optional<qint64> errorFrames = count(fin, QLatin1StringView("error_frames"));
        add(quality, QStringLiteral("Bus errors"), errors || warnings || errorFrames.value_or(1) ? Mark::Unknown : Mark::Pass,
            QStringLiteral("%1 Error and %2 Warng records in TRC; %3 error frames counted by the API").arg(errors).arg(warnings)
                .arg(errorFrames ? number(*errorFrames) : QStringLiteral("UNKNOWN (not recorded)")));
    }
    {
        // The final evidence is the one session.json gets at Stop (closed_normally). The last
        // periodic health sample is older: an overrun at the end of the capture is not in it,
        // so on its own it can show a loss but never prove there was none.
        const bool isFinal = flag(s, QLatin1StringView("closed_normally")).value_or(false) && s.value("runtime_evidence").isObject();
        const QJsonObject runtime = (isFinal ? s : health).value("runtime_evidence").toObject();
        const QString source = isFinal ? QStringLiteral("session.json final runtime evidence") : QStringLiteral("the last health.jsonl sample");
        const std::optional<qint64> overrun = count(runtime, QLatin1StringView("read_overrun_occurrences"));
        const std::optional<qint64> queueOverrun = count(runtime, QLatin1StringView("read_qoverrun_occurrences"));
        const qint64 overruns = overrun.value_or(0) + queueOverrun.value_or(0);
        if (overruns > 0)
            add(quality, QStringLiteral("Driver overruns"), Mark::Fail,
                QStringLiteral("%1 overrun occurrence(s) reported by the driver in %2: frames were lost").arg(overruns).arg(source));
        else if (!isFinal && health.isEmpty())
            add(quality, QStringLiteral("Driver overruns"), Mark::Unknown,
                QStringLiteral("no final runtime evidence in session.json, and health.jsonl missing or unreadable"));
        else if (!overrun || !queueOverrun)
            add(quality, QStringLiteral("Driver overruns"), Mark::Unknown,
                QStringLiteral("overrun counters missing or not numbers in %1").arg(source));
        else if (!isFinal)
            add(quality, QStringLiteral("Driver overruns"), Mark::Unknown,
                QStringLiteral("none in the last health.jsonl sample, but session.json has no final runtime evidence: "
                               "an overrun after that sample would not show"));
        else
            add(quality, QStringLiteral("Driver overruns"), Mark::Pass, QStringLiteral("none reported in ") + source);
    }
    if (fin.value("storage_alert_latched").toBool())
        add(quality, QStringLiteral("Storage during capture"), Mark::Unknown, QStringLiteral("a storage alert was raised during the capture"));
    return report;
}

bool save(const Report& report, QString* error)
{
    QSaveFile file(QDir(report.folder).filePath(QStringLiteral("acceptance.json")));
    const QByteArray data = QJsonDocument(report.toJson()).toJson();
    if (!file.open(QIODevice::WriteOnly) || file.write(data) != data.size() || !file.commit()) {
        if (error) *error = file.errorString();
        return false;
    }
    return true;
}

} // namespace Acceptance
