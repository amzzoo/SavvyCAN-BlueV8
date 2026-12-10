// BlueV8 issue #2; Claude Code. Session acceptance after a capture has stopped:
// a streaming check of every PEAK TRC 1.1 volume of one session folder, compared
// with the session's own session.json. Files are only read; the result goes to a
// new acceptance.json beside them. Qt Core only; run it off the GUI thread.
#ifndef SESSIONACCEPTANCE_H
#define SESSIONACCEPTANCE_H
#include <QDateTime>
#include <QJsonObject>
#include <QList>
#include <QPair>
#include <QStringList>
#include <QString>
#include <atomic>

namespace Acceptance {

// One problem with where it is. line is 1-based; 0 means the whole file.
struct Issue {
    QString file;
    qint64 line = 0;
    QString what;
};

// One TRC volume, checked on its own. Nothing is assumed about how volumes relate.
struct Volume {
    QString name;          // file name only
    int issueLimit = 100;  // problems listed (all counted): CaptureSettings::acceptanceIssues
    int index = 0;         // numeric _N suffix; 0 when the name has none
    qint64 bytes = 0;      // actual size read now, not the size sampled during capture
    QString version;       // from ;$FILEVERSION=, empty when missing
    QString startTime;     // raw ;$STARTTIME= value, empty when missing
    double startDays = 0;  // STARTTIME as written (days since 1899-12-30, PC local time)
    bool startValid = false;
    qint64 records = 0;    // record lines that parsed
    qint64 dataFrames = 0, remoteFrames = 0, errorRecords = 0, warningRecords = 0;
    qint64 overrunWarnings = 0; // Warng records with the OVERRUN flag (0x00000002)
    qint64 malformed = 0;  // record lines that did not parse
    qint64 firstNumber = -1, lastNumber = -1; // message numbers as written
    double firstMs = -1, lastMs = -1;         // time offsets as written
    qint64 numberGaps = 0;        // numbers skipped inside this volume
    qint64 numberBackwards = 0;   // repeated or decreasing numbers
    qint64 timeBackwards = 0;     // decreasing time offsets
    bool lastLineComplete = true; // false when the file does not end with a newline
    // Issue #18 7586310248 c: the bytes after the last line end (a last line cut off by a power loss
    // or a forced end). They are left out: not checked, not in sha256, not packed (SessionZip).
    qint64 cutBytes = 0;
    bool readError = false;
    QByteArray sha256;            // hex, of the bytes checked (all but cutBytes); empty when not read to the end
    QList<Issue> issues;          // first few only; the counters above are complete
    qint64 issueCount = 0;
};

struct TraceResult {
    bool folderReadable = false;
    QList<Volume> volumes;        // in suffix order
    QList<int> missingIndexes;    // suffix numbers absent between 1 and the highest found
    QStringList unexpectedFiles;  // .trc files that do not belong to this session's names
    bool canceled = false;
    qint64 totalBytes() const;
    qint64 totalRecords() const;
};

// Issue #18 7586310248 c: how many bytes of a TRC volume are checked and packed: up to and including
// its last line end (0 when it has none; -1 when it cannot be read). A cut-off last line is left out.
qint64 completeBytes(const QString& path);
// Issue #18 7586310248 b: the PC local date and time of a TRC volume's last complete record (its
// $STARTTIME plus the record's time offset); invalid without either. Reads the head and the tail only.
QDateTime lastRecordTime(const QString& path);
// This session's TRC volumes: (suffix index, absolute path) in suffix order; index 0 is a
// name without _N. Foreign or duplicate .trc names go to unexpected. Nothing is read.
QList<QPair<int, QString>> traceFiles(const QString& folder, const QString& prefix, QStringList* unexpected = nullptr);
// Streams one file; memory stays bounded whatever its size.
Volume checkVolume(const QString& path, const std::atomic_bool* cancel = nullptr);
// All volumes of one session. prefix is session.json trace_filename_prefix; the
// SDK's original names (before BlueV8 renames them at Stop) are accepted too.
TraceResult checkTrace(const QString& folder, const QString& prefix, const std::atomic_bool* cancel = nullptr);

enum class Mark { Pass, Fail, Unknown, Info };
QString markText(Mark mark); // ✓ ✗ ? i

struct Row {
    QString group;   // Capture, Files, Data quality
    QString title;
    Mark mark = Mark::Unknown;
    QString detail;
};

// A file the check read, as it was read: the check belongs to exactly these bytes.
struct Input {
    QString name;
    qint64 bytes = 0;
    QByteArray sha256; // hex
};

struct Report {
    QString folder;
    QString sessionId;
    QString checkedUtc;
    bool sessionJsonRead = false;
    TraceResult trace;
    // TRC volumes, session.json, health.jsonl and, of a send session, send-session.jsonl and
    // diagnostics.jsonl
    QList<Input> inputs;
    QList<Row> rows;
    int failures() const;
    int unknowns() const;
    QString headline() const;   // one line for the main window; never claims completeness
    QString plainText() const;  // copyable
    QJsonObject toJson() const;
};

// Reads session.json and the TRC volumes of a stopped session folder.
Report checkSession(const QString& folder, const std::atomic_bool* cancel = nullptr);
// Writes acceptance.json into the session folder; the TRC files are not touched.
bool save(const Report& report, QString* error = nullptr);

} // namespace Acceptance
#endif
