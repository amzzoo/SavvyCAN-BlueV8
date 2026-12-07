// BlueV8 issue #2; Claude Code. One-click ZIP of a stopped session: its TRC volumes,
// session.json, health.jsonl, events.txt, acceptance.json and a manifest with the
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
// Bytes needed on the target volume: the uncompressed total plus headroom (a ZIP of
// TRC text is far smaller; the worst case is stored data).
qint64 spaceNeeded(qint64 inputBytes);
// Where pack() would write for this folder: next to the session folder, never overwriting.
QString targetPath(const QString& folder);

using Progress = std::function<void(qint64 done, qint64 total)>;
Result pack(const QString& folder, const Progress& progress = {}, const std::atomic_bool* cancel = nullptr,
            std::function<qint64(const QString&)> freeBytesForTest = {});
// Issue #2 audit: a finished session ZIP, ready to upload: an existing .zip whose central
// directory lists manifest.json (pack() renames the .partial only after verifying it). Reads
// only the central directory, not the data.
bool isFinalZip(const QString& zipPath, QString* why = nullptr);
// Re-reads an existing ZIP: every entry's CRC (by miniz) and SHA-256 against manifest.json.
bool verify(const QString& zipPath, QString* error = nullptr, QList<Entry>* entries = nullptr,
            const std::atomic_bool* cancel = nullptr);

} // namespace SessionZip
#endif
