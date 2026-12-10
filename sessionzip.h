// BlueV8 issue #2; Claude Code. One-click ZIP of a stopped session: its TRC volumes,
// session.json, health.jsonl, events.txt, acceptance.json, a send session's
// send-session.jsonl and diagnostics.jsonl (issue #4 7516969432; its TRC volumes too
// since 2026-12-08) and a manifest with the
// name, size and SHA-256 of every file. Streams each file (bounded memory), writes
// <capture root>/<session>.zip via a .partial file, then re-reads the whole ZIP and
// checks every entry against the manifest. The session's files are only read.
// Uses miniz 3.0.2 (third_party/miniz, MIT). Run it off the GUI thread.
#ifndef SESSIONZIP_H
#define SESSIONZIP_H
#include <QByteArray>
#include <QList>
#include <QString>
#include <QStringList>
#include <atomic>
#include <functional>

namespace SessionZip {

struct Entry {
    QString name;      // name inside the ZIP (the file name in the session folder)
    qint64 bytes = 0;
    QByteArray sha256; // hex
};

struct Result {
    bool ok = false;        // written AND verified
    bool canceled = false;
    QString zipPath;        // final path when ok; empty otherwise (no partial file is left)
    qint64 zipBytes = 0;
    QList<Entry> entries;   // session files, in ZIP order (manifest files not listed)
    QString error;          // what failed; the session's own files are untouched either way
    QString folder;         // the session folder packed
    // Issue #2 audit: whether acceptance.json was made from exactly the bytes in this ZIP.
    // "current" only then; "stale" when any checked file differs or a packed TRC/record was not
    // checked; "missing" without acceptance.json. A ZIP is made either way (evidence is kept).
    QString acceptance;
    QString acceptanceDetail;
};

// The session files that go into the ZIP, in order. Missing optional files are skipped;
// foreign .trc files and lock/partial files are never included.
QStringList sessionFiles(const QString& folder, QString* error = nullptr);
// Issue #18 7586310248 c: how many bytes of a session file pack() packs: a TRC volume up to its last
// line end (a cut-off last line is left out, as the session check leaves it out), any other file
// whole; -1 when it cannot be read.
qint64 packedSize(const QString& path);
// Bytes needed on the target volume: the uncompressed total plus headroom (a ZIP of
// TRC text is far smaller; the worst case is stored data).
qint64 spaceNeeded(qint64 inputBytes);
// Where pack() would write for this folder: next to the session folder, never overwriting.
QString targetPath(const QString& folder);

using Progress = std::function<void(qint64 done, qint64 total)>;
Result pack(const QString& folder, const Progress& progress = {}, const std::atomic_bool* cancel = nullptr,
            std::function<qint64(const QString&)> freeBytesForTest = {});
// Issue #4 7552123787 (File > Upload to R2 > Folder): any folder as a plain ZIP, no manifest: every
// file in it and in its subfolders (paths relative to the folder, empty subfolders kept). Written
// like pack(): at targetPath(folder) next to the folder (never overwriting), via a .partial file,
// after the same free-space check; then every entry is read back and compared (size and SHA-256)
// with the file as it was packed. The folder's files are only read. entries lists the files.
Result packFolder(const QString& folder, const Progress& progress = {}, const std::atomic_bool* cancel = nullptr,
                  std::function<qint64(const QString&)> freeBytesForTest = {});
// Issue #2 audit: a finished session ZIP, ready to upload: an existing .zip (pack() renames the
// .partial only after verifying it) whose manifest.json has the Pack ZIP schema (schema 1, tool,
// session_folder, files with name/bytes/SHA-256, session.json listed), with SHA256SUMS.txt, and whose
// central directory holds exactly the listed files at the listed sizes. Bounded: reads the central
// directory and decompresses only manifest.json (at most 4 MiB). Structure only: it does not say the
// content is correct (verify() re-hashes; acceptance judges the session).
bool isFinalZip(const QString& zipPath, QString* why = nullptr);
// Issue #18 7586310248 (audit): a readable ZIP without manifest.json, as File > Upload to R2 > Folder
// makes (packFolder) beside a session folder under the same name: not a session ZIP of the Capture
// sessions panel, which neither deletes it nor counts its upload. Reads the central directory only.
bool isPlainZip(const QString& zipPath);
// Re-reads an existing ZIP: every entry's CRC (by miniz) and SHA-256 against manifest.json.
bool verify(const QString& zipPath, QString* error = nullptr, QList<Entry>* entries = nullptr,
            const std::atomic_bool* cancel = nullptr);

} // namespace SessionZip
#endif
