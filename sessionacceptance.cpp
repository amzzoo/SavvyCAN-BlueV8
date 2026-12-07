// BlueV8 issue #2; Claude Code. See sessionacceptance.h.
#include "sessionacceptance.h"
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

namespace Acceptance {
namespace {
constexpr int maxIssuesPerVolume = 20;
constexpr qint64 maxLineBytes = 4096; // a TRC 1.1 record is under 100 bytes

void addIssue(Volume& v, qint64 line, const QString& what)
{
    ++v.issueCount;
    if (v.issues.size() < maxIssuesPerVolume) v.issues.append({v.name, line, what});
}

bool cancelled(const std::atomic_bool* cancel) { return cancel && cancel->load(); }

// One TRC 1.1 record, with the same acceptance rules as the importer
// (FrameFileIO::loadPCANFile): Rx/Tx/Warng/Error, hex ID, DLC 0..8, hex bytes or RTR.
struct Record { qint64 number = -1; double ms = 0; enum Kind { Data, Remote, Error, Warning } kind = Data; };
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
    const int dlc = t[4].toInt(&ok);
    if (!ok || dlc < 0 || dlc > 8) { why = QStringLiteral("bad DLC"); return false; }
    const bool rtr = t.value(5) == "RTR" || t.value(5) == "R";
    if ((warning || error) && (rtr || dlc != 4)) { why = QStringLiteral("bad status record"); return false; }
    if (!rtr) {
        if (t.size() < 5 + dlc) { why = QStringLiteral("fewer data bytes than DLC"); return false; }
        for (int i = 0; i < dlc; ++i) {
            const uint b = t[5 + i].toUInt(&ok, 16);
            if (!ok || b > 255) { why = QStringLiteral("bad data byte"); return false; }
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

// Last complete line of health.jsonl, read from the end of the file only.
QJsonObject lastHealthSample(const QString& folder)
{
    QFile f(QDir(folder).filePath(QStringLiteral("health.jsonl")));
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

qint64 TraceResult::totalBytes() const { qint64 n = 0; for (const auto& v : volumes) n += v.bytes; return n; }
qint64 TraceResult::totalRecords() const { qint64 n = 0; for (const auto& v : volumes) n += v.records; return n; }

Volume checkVolume(const QString& path, const std::atomic_bool* cancel)
{
    Volume v;
    v.name = QFileInfo(path).fileName();
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) { v.readError = true; addIssue(v, 0, QStringLiteral("cannot open: ") + f.errorString()); return v; }
    v.bytes = f.size();
    qint64 line = 0;
    bool sawRecord = false;
    while (!f.atEnd()) {
        if ((line & 0xfff) == 0 && cancelled(cancel)) return v;
        QByteArray raw = f.readLine(maxLineBytes);
        if (raw.isEmpty() && !f.atEnd()) { v.readError = true; addIssue(v, line + 1, QStringLiteral("read failed: ") + f.errorString()); break; }
        ++line;
        if (!raw.endsWith('\n')) {
            if (f.atEnd()) { v.lastLineComplete = false; addIssue(v, line, QStringLiteral("last line has no line end (file may be cut off)")); }
            else { // over-long line: skip the rest of it
                while (!f.atEnd()) { const QByteArray more = f.readLine(maxLineBytes); if (more.endsWith('\n') || more.isEmpty()) break; }
                ++v.malformed; addIssue(v, line, QStringLiteral("line longer than %1 bytes").arg(maxLineBytes)); continue;
            }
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
        case Record::Warning: ++v.warningRecords; break;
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
            {"warning_records", v.warningRecords}, {"malformed_lines", v.malformed},
            {"first_number", v.firstNumber}, {"last_number", v.lastNumber},
            {"first_offset_ms", v.firstMs}, {"last_offset_ms", v.lastMs},
            {"number_gaps", v.numberGaps}, {"number_backwards", v.numberBackwards},
            {"time_backwards", v.timeBackwards}, {"last_line_complete", v.lastLineComplete},
            {"read_error", v.readError}, {"issue_count", v.issueCount}, {"issues_first", issues}});
    }
    QJsonArray missing; for (int i : trace.missingIndexes) missing.append(i);
    return QJsonObject{{"schema", 1}, {"tool", "BlueV8 session acceptance (issue #2)"},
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
    report.sessionId = s.value("session_id").toString(QFileInfo(folder).fileName());
    report.trace = checkTrace(folder, s.value("trace_filename_prefix").toString(), cancel);
    if (report.trace.canceled) return report;
    auto add = [&](const QString& group, const QString& title, Mark mark, const QString& detail) {
        report.rows.append({group, title, mark, detail});
    };
    const QString capture = QStringLiteral("Capture"), files = QStringLiteral("Files"), quality = QStringLiteral("Data quality");
    const auto& volumes = report.trace.volumes;
    const bool received = fin.contains("received");
    const qint64 receivedCount = fin.value("received").toInteger(-1);

    // ---- Capture: how the session ended, from its own record.
    if (!report.sessionJsonRead) {
        add(capture, QStringLiteral("Session record"), Mark::Unknown, QStringLiteral("session.json missing or unreadable; capture state UNKNOWN"));
    } else {
        const QString end = s.value("end_reason").toString();
        const bool failure = fin.value("capture_failure").toBool();
        add(capture, QStringLiteral("Ended"), failure ? Mark::Fail : end == QStringLiteral("normal_stop") ? Mark::Pass : Mark::Unknown,
            QStringLiteral("end reason %1%2").arg(end.isEmpty() ? QStringLiteral("not recorded") : end,
                                                 failure ? QStringLiteral("; a capture failure was recorded") : QString()));
        const QString traceState = s.value("trace_final").toObject().value("state").toString();
        add(capture, QStringLiteral("Trace closed"), traceState == QStringLiteral("confirmed_off") ? Mark::Pass :
            traceState.isEmpty() || traceState == QStringLiteral("unknown") ? Mark::Unknown : Mark::Fail,
            QStringLiteral("Trace state at Stop: %1").arg(traceState.isEmpty() ? QStringLiteral("not recorded") : traceState));
        add(capture, QStringLiteral("Device released"), fin.value("resource_release_unknown").toBool() ? Mark::Unknown : Mark::Pass,
            fin.value("resource_release_unknown").toBool() ? QStringLiteral("release not confirmed") : QStringLiteral("released"));
        const bool incomplete = s.value("diagnostic_incomplete").toBool() || s.value("startup_timed_out").toBool();
        add(capture, QStringLiteral("Diagnostics"), incomplete ? Mark::Unknown : Mark::Pass,
            incomplete ? QStringLiteral("diagnostic record incomplete (write errors %1)").arg(s.value("write_errors").toInteger())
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
        if (volumes.isEmpty()) {
            found = received && receivedCount > 0 ? Mark::Fail : Mark::Unknown;
            detail = received && receivedCount > 0 ? QStringLiteral("no TRC file, but %1 frames were received").arg(receivedCount)
                                                   : QStringLiteral("no TRC file");
        }
        add(files, QStringLiteral("TRC volumes"), found, detail);
        if (!volumes.isEmpty()) {
            QStringList missing; for (int i : report.trace.missingIndexes) missing << number(i);
            add(files, QStringLiteral("Volume sequence"), missing.isEmpty() ? Mark::Pass : Mark::Fail,
                missing.isEmpty() ? (volumes.last().index > 0 ? QStringLiteral("no volume missing between _1 and _%1").arg(volumes.last().index)
                                                              : QStringLiteral("single volume"))
                                  : QStringLiteral("missing volume(s) _%1").arg(missing.join(QStringLiteral(", _"))));
            QStringList bad;
            for (const auto& v : volumes) if (v.version != QStringLiteral("1.1") || v.startTime.isEmpty() || !v.startValid) bad << v.name;
            add(files, QStringLiteral("TRC 1.1 headers"), bad.isEmpty() ? Mark::Pass : Mark::Fail,
                bad.isEmpty() ? QStringLiteral("every volume has $FILEVERSION=1.1 and a $STARTTIME")
                              : QStringLiteral("header missing or wrong in %1").arg(bad.join(QStringLiteral(", "))));
            QStringList cut;
            for (const auto& v : volumes) if (!v.lastLineComplete || v.readError) cut << v.name;
            add(files, QStringLiteral("Files readable and ended"), cut.isEmpty() ? Mark::Pass : Mark::Fail,
                cut.isEmpty() ? QStringLiteral("every volume read to the end; last line complete")
                              : QStringLiteral("unreadable or cut off: %1").arg(cut.join(QStringLiteral(", "))));
        }
        if (!report.trace.unexpectedFiles.isEmpty())
            add(files, QStringLiteral("Other TRC files"), Mark::Unknown,
                QStringLiteral("not part of this session's names, not checked: %1").arg(report.trace.unexpectedFiles.join(QStringLiteral(", "))));
        if (fin.contains("trace_total_bytes"))
            add(files, QStringLiteral("Size recorded during capture"), Mark::Info,
                QStringLiteral("session.json last sampled %1; actual size now %2 (the actual size is the one to trust)")
                    .arg(bytesText(fin.value("trace_total_bytes").toInteger())).arg(bytesText(report.trace.totalBytes())));
    }

    // ---- Data quality: inside the records.
    if (!volumes.isEmpty()) {
        qint64 malformed = 0, gaps = 0, back = 0, timeBack = 0, errors = 0, warnings = 0;
        QList<Issue> first;
        for (const auto& v : volumes) {
            malformed += v.malformed; gaps += v.numberGaps; back += v.numberBackwards; timeBack += v.timeBackwards;
            errors += v.errorRecords; warnings += v.warningRecords;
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
        const qint64 errorFrames = fin.value("error_frames").toInteger();
        add(quality, QStringLiteral("Bus errors"), errors || warnings || errorFrames ? Mark::Unknown : Mark::Pass,
            QStringLiteral("%1 Error and %2 Warng records in TRC; %3 error frames counted by the API").arg(errors).arg(warnings).arg(errorFrames));
    }
    const QJsonObject runtime = health.value("runtime_evidence").toObject();
    if (!health.isEmpty()) {
        const qint64 overruns = runtime.value("read_overrun_occurrences").toInteger() + runtime.value("read_qoverrun_occurrences").toInteger();
        add(quality, QStringLiteral("Driver overruns"), overruns ? Mark::Fail : Mark::Pass,
            overruns ? QStringLiteral("%1 overrun occurrence(s) reported by the driver: frames were lost").arg(overruns)
                     : QStringLiteral("none reported in the last health sample"));
    } else {
        add(quality, QStringLiteral("Driver overruns"), Mark::Unknown, QStringLiteral("health.jsonl missing or unreadable"));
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
