// BlueV8 issue #2; Claude Code. See sessionzip.h.
#include "sessionzip.h"
#include "sessionacceptance.h"
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QSet>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QStorageInfo>
#include <memory>
#include "third_party/miniz/miniz.h"

namespace SessionZip {
namespace {
// send-session.jsonl and diagnostics.jsonl: a send session's sent frames and its diagnostic
// requests and answers (issue #4 7516969432). Packed when present, like the others.
const QStringList sessionRecords{QStringLiteral("session.json"), QStringLiteral("health.jsonl"),
                                 QStringLiteral("events.txt"), QStringLiteral("acceptance.json"),
                                 QStringLiteral("send-session.jsonl"), QStringLiteral("diagnostics.jsonl")};
const QString manifestJson = QStringLiteral("manifest.json");
const QString manifestSums = QStringLiteral("SHA256SUMS.txt");
constexpr mz_uint compression = 3; // fast; TRC text still shrinks several times

bool cancelled(const std::atomic_bool* cancel) { return cancel && cancel->load(); }

size_t writeToFile(void* opaque, mz_uint64 offset, const void* data, size_t n)
{
    auto* file = static_cast<QFile*>(opaque);
    if ((file->pos() != qint64(offset) && !file->seek(qint64(offset)))) return 0;
    return file->write(static_cast<const char*>(data), qint64(n)) == qint64(n) ? n : 0;
}

size_t readFromFile(void* opaque, mz_uint64 offset, void* data, size_t n)
{
    auto* file = static_cast<QFile*>(opaque);
    if ((file->pos() != qint64(offset) && !file->seek(qint64(offset)))) return 0;
    const qint64 got = file->read(static_cast<char*>(data), qint64(n));
    return got < 0 ? 0 : size_t(got);
}

// One input file streamed into the ZIP; SHA-256 and size are taken from the same bytes.
struct Source {
    QFile file;
    QCryptographicHash hash{QCryptographicHash::Sha256};
    qint64 hashed = 0;       // bytes hashed, in order
    bool outOfOrder = false; // miniz read the same bytes again or skipped: hash separately
    const std::atomic_bool* cancel = nullptr;
    const Progress* progress = nullptr;
    qint64 base = 0, total = 0;
    qint64 limit = -1; // bytes to pack (issue #18 7586310248 c: a TRC volume's cut-off last line is left out); -1: all
};

size_t readSource(void* opaque, mz_uint64 offset, void* data, size_t n)
{
    auto* s = static_cast<Source*>(opaque);
    if (cancelled(s->cancel)) return 0; // miniz treats a short read as a failure
    // miniz asks for a whole buffer and fails on more than the size it was given: never past limit.
    if (s->limit >= 0) n = size_t(qBound<qint64>(0, s->limit - qint64(offset), qint64(n)));
    if (n == 0) return 0;
    if (s->file.pos() != qint64(offset) && !s->file.seek(qint64(offset))) return 0;
    const qint64 got = s->file.read(static_cast<char*>(data), qint64(n));
    if (got <= 0) return 0;
    if (qint64(offset) == s->hashed) {
        s->hash.addData(QByteArrayView(static_cast<const char*>(data), got));
        s->hashed += got;
        if (s->progress && *s->progress) (*s->progress)(s->base + s->hashed, s->total);
    } else if (qint64(offset) > s->hashed) {
        s->outOfOrder = true;
    }
    return size_t(got);
}

QByteArray fileSha256(const QString& path, qint64* bytes, qint64 limit = -1)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) return {};
    QCryptographicHash h(QCryptographicHash::Sha256);
    if (limit < 0) {
        if (!h.addData(&f)) return {};
        if (bytes) *bytes = f.size();
        return h.result().toHex();
    }
    qint64 total = 0;
    while (total < limit) {
        const QByteArray data = f.read(qMin<qint64>(limit - total, 1 << 20));
        if (data.isEmpty()) break;
        h.addData(data);
        total += data.size();
    }
    if (bytes) *bytes = total;
    return h.result().toHex();
}

QString sessionPrefix(const QString& folder)
{
    QFile f(QDir(folder).filePath(QStringLiteral("session.json")));
    if (!f.open(QIODevice::ReadOnly) || f.size() > 16 * 1024 * 1024) return {};
    return QJsonDocument::fromJson(f.readAll()).object().value(QStringLiteral("trace_filename_prefix")).toString();
}

QString mzError(mz_zip_archive& zip) { return QString::fromLatin1(mz_zip_get_error_string(mz_zip_get_last_error(&zip))); }

// acceptance.json belongs to this ZIP only if every file it checked is packed with the same size
// and SHA-256, every packed TRC volume and record it relies on was checked, and the copy read
// here is the one packed.
void linkAcceptance(const QString& folder, Result& r)
{
    QHash<QString, const Entry*> packed;
    for (const auto& e : r.entries) packed.insert(e.name, &e);
    const Entry* own = packed.value(QStringLiteral("acceptance.json"));
    if (!own) { r.acceptance = QStringLiteral("missing"); r.acceptanceDetail = QStringLiteral("no acceptance.json: the session was not checked"); return; }
    QFile f(QDir(folder).filePath(QStringLiteral("acceptance.json")));
    QByteArray data;
    if (f.open(QIODevice::ReadOnly) && f.size() <= 16 * 1024 * 1024) data = f.readAll();
    const QJsonObject o = QJsonDocument::fromJson(data).object();
    r.acceptance = QStringLiteral("stale");
    if (QCryptographicHash::hash(data, QCryptographicHash::Sha256).toHex() != own->sha256) {
        r.acceptanceDetail = QStringLiteral("acceptance.json changed while packing"); return;
    }
    if (!o.value(QStringLiteral("inputs")).isArray()) {
        r.acceptanceDetail = QStringLiteral("acceptance.json has no file hashes (made by an older version, or damaged): check the session again");
        return;
    }
    if (o.value(QStringLiteral("canceled")).toBool()) { r.acceptanceDetail = QStringLiteral("the session check was canceled"); return; }
    QStringList differs, unchecked;
    QSet<QString> checked;
    for (const auto& v : o.value(QStringLiteral("inputs")).toArray()) {
        const QJsonObject i = v.toObject();
        const QString name = i.value(QStringLiteral("name")).toString();
        checked.insert(name);
        const Entry* e = packed.value(name);
        if (!e || e->bytes != i.value(QStringLiteral("bytes")).toInteger(-1) ||
            e->sha256 != i.value(QStringLiteral("sha256")).toString().toLatin1())
            differs << name;
    }
    for (const auto& e : r.entries)
        if ((e.name.endsWith(QStringLiteral(".trc"), Qt::CaseInsensitive) || e.name == QStringLiteral("session.json") ||
             e.name == QStringLiteral("health.jsonl") || e.name == QStringLiteral("send-session.jsonl") ||
             e.name == QStringLiteral("diagnostics.jsonl")) && !checked.contains(e.name))
            unchecked << e.name;
    if (!differs.isEmpty() || !unchecked.isEmpty()) {
        QStringList parts;
        if (!differs.isEmpty()) parts << QStringLiteral("changed or missing since the check: ") + differs.join(QStringLiteral(", "));
        if (!unchecked.isEmpty()) parts << QStringLiteral("not checked: ") + unchecked.join(QStringLiteral(", "));
        r.acceptanceDetail = parts.join(QStringLiteral("; "));
        return;
    }
    r.acceptance = QStringLiteral("current");
    r.acceptanceDetail = QStringLiteral("checked %1: %2 problem(s), %3 open question(s); completeness UNKNOWN")
        .arg(o.value(QStringLiteral("checked_utc")).toString())
        .arg(o.value(QStringLiteral("failures")).toInteger(-1)).arg(o.value(QStringLiteral("open_questions")).toInteger(-1));
}
} // namespace

QStringList sessionFiles(const QString& folder, QString* error)
{
    const QDir dir(folder);
    if (!dir.exists() || !dir.isReadable()) { if (error) *error = QStringLiteral("session folder not readable"); return {}; }
    QStringList files;
    for (const auto& volume : Acceptance::traceFiles(folder, sessionPrefix(folder))) files << volume.second;
    for (const auto& name : sessionRecords)
        if (QFileInfo(dir.filePath(name)).isFile()) files << dir.absoluteFilePath(name);
    if (!QFileInfo(dir.filePath(QStringLiteral("session.json"))).isFile()) {
        if (error) *error = QStringLiteral("no session.json: this is not a capture session folder");
        return {};
    }
    return files;
}

qint64 packedSize(const QString& path)
{
    if (path.endsWith(QStringLiteral(".trc"), Qt::CaseInsensitive)) return Acceptance::completeBytes(path);
    const QFileInfo info(path);
    return info.isFile() ? info.size() : -1;
}

qint64 spaceNeeded(qint64 inputBytes)
{
    // Stored data plus ZIP headers, never less than 64 MiB to spare.
    return inputBytes + qMax<qint64>(64LL * 1024 * 1024, inputBytes / 50);
}

QString targetPath(const QString& folder)
{
    const QFileInfo info(QDir::cleanPath(folder));
    const QDir parent = info.dir();
    QString path = parent.filePath(info.fileName() + QStringLiteral(".zip"));
    for (int n = 2; QFileInfo::exists(path) || QFileInfo::exists(path + QStringLiteral(".partial")); ++n)
        path = parent.filePath(QStringLiteral("%1_%2.zip").arg(info.fileName()).arg(n));
    return path;
}

Result pack(const QString& folder, const Progress& progress, const std::atomic_bool* cancel,
            std::function<qint64(const QString&)> freeBytesForTest)
{
    Result result;
    result.folder = folder;
    const QStringList files = sessionFiles(folder, &result.error);
    if (files.isEmpty()) { if (result.error.isEmpty()) result.error = QStringLiteral("nothing to pack"); return result; }
    // Issue #18 7586310248 c: a TRC volume is packed up to its last line end; a cut-off last line is
    // left out, as the session check leaves it out (Acceptance::completeBytes).
    QList<qint64> sizes;
    qint64 total = 0;
    for (const auto& f : files) {
        const qint64 size = packedSize(f);
        if (size < 0) { result.error = QStringLiteral("cannot read %1").arg(QFileInfo(f).fileName()); return result; }
        sizes << size;
        total += size;
    }
    const QString target = targetPath(folder);
    const QString partial = target + QStringLiteral(".partial");
    const QString volume = QFileInfo(target).absolutePath();
    const qint64 freeBytes = freeBytesForTest ? freeBytesForTest(volume) : QStorageInfo(volume).bytesAvailable();
    // Always checked (issue #4 7537201658: the BlueV8 Settings switch was removed).
    if (freeBytes >= 0 && freeBytes < spaceNeeded(total)) {
        result.error = QStringLiteral("not enough free space for the ZIP: %1 bytes free, up to %2 bytes needed")
                           .arg(freeBytes).arg(spaceNeeded(total));
        return result;
    }

    QFile out(partial);
    if (!out.open(QIODevice::ReadWrite | QIODevice::NewOnly)) {
        result.error = QStringLiteral("cannot create %1: %2").arg(QDir::toNativeSeparators(partial), out.errorString());
        return result;
    }
    bool written = false;
    auto removePartial = [&] { out.close(); if (!written) QFile::remove(partial); };
    mz_zip_archive zip;
    mz_zip_zero_struct(&zip);
    zip.m_pWrite = writeToFile;
    zip.m_pIO_opaque = &out;
    if (!mz_zip_writer_init_v2(&zip, 0, 0)) { result.error = QStringLiteral("ZIP start: ") + mzError(zip); removePartial(); return result; }
    auto fail = [&](const QString& why) {
        result.error = why;
        mz_zip_writer_end(&zip);
        removePartial();
        return result;
    };

    qint64 done = 0;
    QStringList sums;
    QJsonArray manifest;
    for (qsizetype n = 0; n < files.size(); ++n) {
        const QString& path = files.at(n);
        if (cancelled(cancel)) { result.canceled = true; return fail(QStringLiteral("canceled")); }
        Source s;
        s.file.setFileName(path); s.cancel = cancel; s.progress = &progress; s.base = done; s.total = total;
        if (!s.file.open(QIODevice::ReadOnly)) return fail(QStringLiteral("cannot read %1: %2").arg(QFileInfo(path).fileName(), s.file.errorString()));
        const qint64 actual = s.file.size();
        const qint64 size = sizes.at(n); // the bytes packed: all but a TRC volume's cut-off last line
        if (size > actual) return fail(QStringLiteral("%1 changed while packing").arg(QFileInfo(path).fileName()));
        s.limit = size;
        const QFileInfo info(path);
        const QByteArray name = info.fileName().toUtf8();
        const MZ_TIME_T modified = MZ_TIME_T(info.lastModified().toSecsSinceEpoch());
        if (!mz_zip_writer_add_read_buf_callback(&zip, name.constData(), readSource, &s, mz_uint64(size), &modified,
                                                 nullptr, 0, compression, nullptr, 0, nullptr, 0)) {
            if (cancelled(cancel)) { result.canceled = true; return fail(QStringLiteral("canceled")); }
            return fail(QStringLiteral("adding %1: %2").arg(info.fileName(), mzError(zip)));
        }
        QByteArray sha;
        if (s.outOfOrder || s.hashed != size) {
            qint64 again = -1;
            sha = fileSha256(path, &again, size);
            if (again != size) return fail(QStringLiteral("%1 changed while packing").arg(info.fileName()));
        } else {
            sha = s.hash.result().toHex();
        }
        if (QFileInfo(path).size() != actual) return fail(QStringLiteral("%1 changed while packing").arg(info.fileName()));
        result.entries.append({info.fileName(), size, sha});
        sums << QStringLiteral("%1  %2").arg(QString::fromLatin1(sha), info.fileName());
        QJsonObject entry{{"name", info.fileName()}, {"bytes", size}, {"sha256", QString::fromLatin1(sha)}};
        if (actual > size) entry.insert("cut_off_bytes_left_out", actual - size); // issue #18 c
        manifest.append(entry);
        done += size;
    }
    linkAcceptance(folder, result);
    const QJsonObject index{{"schema", 1}, {"tool", "BlueV8 session ZIP (issue #2)"},
        {"acceptance", QJsonObject{{"status", result.acceptance}, {"detail", result.acceptanceDetail}}},
        {"session_folder", QFileInfo(QDir::cleanPath(folder)).fileName()},
        {"packed_utc", QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs)},
        {"files", manifest},
        {"note", "Original files were only read. SHA-256 is of each file as packed."}};
    const QByteArray indexData = QJsonDocument(index).toJson();
    const QByteArray sumsData = (sums.join('\n') + '\n').toUtf8();
    if (!mz_zip_writer_add_mem(&zip, manifestJson.toUtf8().constData(), indexData.constData(), size_t(indexData.size()), compression) ||
        !mz_zip_writer_add_mem(&zip, manifestSums.toUtf8().constData(), sumsData.constData(), size_t(sumsData.size()), compression))
        return fail(QStringLiteral("adding manifest: ") + mzError(zip));
    if (!mz_zip_writer_finalize_archive(&zip)) return fail(QStringLiteral("finishing ZIP: ") + mzError(zip));
    mz_zip_writer_end(&zip);
    if (!out.flush()) { result.error = QStringLiteral("writing ZIP: ") + out.errorString(); removePartial(); return result; }
    out.close();

    QList<Entry> checked;
    QString why;
    if (!verify(partial, &why, &checked, cancel)) {
        result.canceled = cancelled(cancel);
        result.error = QStringLiteral("ZIP check failed: ") + why;
        QFile::remove(partial);
        return result;
    }
    QHash<QString, Entry> byName;
    for (const auto& e : checked) byName.insert(e.name, e);
    for (const auto& e : result.entries) {
        const auto it = byName.constFind(e.name);
        if (it == byName.cend() || it->bytes != e.bytes || it->sha256 != e.sha256) {
            result.error = QStringLiteral("ZIP check failed: %1 differs from the original").arg(e.name);
            QFile::remove(partial);
            return result;
        }
    }
    if (QFileInfo::exists(target) || !QFile::rename(partial, target)) {
        result.error = QStringLiteral("cannot name the ZIP %1").arg(QDir::toNativeSeparators(target));
        QFile::remove(partial);
        return result;
    }
    written = true;
    result.ok = true;
    result.zipPath = target;
    result.zipBytes = QFileInfo(target).size();
    return result;
}

Result packFolder(const QString& folder, const Progress& progress, const std::atomic_bool* cancel,
                  std::function<qint64(const QString&)> freeBytesForTest)
{
    Result result;
    result.folder = folder;
    const QDir dir(QDir::cleanPath(folder));
    if (!dir.exists() || !dir.isReadable()) { result.error = QStringLiteral("the folder cannot be read"); return result; }
    // The ZIP goes next to the folder; a drive has no "next to it" (the ZIP would be inside it).
    if (dir.isRoot()) { result.error = QStringLiteral("a whole drive is not packed: choose a folder on it"); return result; }
    // Every file, and every empty subfolder (a name ending in /), by its path in the ZIP. Linked
    // folders (symbolic links, junctions) are not followed.
    QStringList names;
    const auto entries = QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot;
    QDirIterator it(dir.absolutePath(), entries, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        const QString path = it.next();
        const QFileInfo info = it.fileInfo();
        if (info.isDir()) {
            if (!info.isSymbolicLink() && !info.isJunction() && QDir(path).isEmpty(entries))
                names << dir.relativeFilePath(path) + QLatin1Char('/');
        } else if (info.isFile()) {
            names << dir.relativeFilePath(path);
        }
    }
    names.sort();
    qint64 total = 0;
    for (const auto& name : names)
        if (!name.endsWith(QLatin1Char('/'))) total += QFileInfo(dir.filePath(name)).size();
    const QString target = targetPath(dir.absolutePath());
    const QString partial = target + QStringLiteral(".partial");
    const QString volume = QFileInfo(target).absolutePath();
    const qint64 freeBytes = freeBytesForTest ? freeBytesForTest(volume) : QStorageInfo(volume).bytesAvailable();
    if (freeBytes >= 0 && freeBytes < spaceNeeded(total)) { // as pack(): always checked
        result.error = QStringLiteral("not enough free space for the ZIP: %1 bytes free, up to %2 bytes needed")
                           .arg(freeBytes).arg(spaceNeeded(total));
        return result;
    }

    QFile out(partial);
    if (!out.open(QIODevice::ReadWrite | QIODevice::NewOnly)) {
        result.error = QStringLiteral("cannot create %1: %2").arg(QDir::toNativeSeparators(partial), out.errorString());
        return result;
    }
    auto removePartial = [&] { out.close(); QFile::remove(partial); };
    mz_zip_archive zip;
    mz_zip_zero_struct(&zip);
    zip.m_pWrite = writeToFile;
    zip.m_pIO_opaque = &out;
    if (!mz_zip_writer_init_v2(&zip, 0, 0)) { result.error = QStringLiteral("ZIP start: ") + mzError(zip); removePartial(); return result; }
    auto fail = [&](const QString& why) {
        result.error = why;
        mz_zip_writer_end(&zip);
        removePartial();
        return result;
    };
    qint64 done = 0;
    for (const auto& name : names) {
        if (cancelled(cancel)) { result.canceled = true; return fail(QStringLiteral("canceled")); }
        const QByteArray zipName = name.toUtf8();
        if (name.endsWith(QLatin1Char('/'))) {
            if (!mz_zip_writer_add_mem(&zip, zipName.constData(), nullptr, 0, 0))
                return fail(QStringLiteral("adding %1: %2").arg(name, mzError(zip)));
            continue;
        }
        const QString path = dir.filePath(name);
        Source s;
        s.file.setFileName(path); s.cancel = cancel; s.progress = &progress; s.base = done; s.total = total;
        if (!s.file.open(QIODevice::ReadOnly)) return fail(QStringLiteral("cannot read %1: %2").arg(name, s.file.errorString()));
        const qint64 size = s.file.size();
        const MZ_TIME_T modified = MZ_TIME_T(QFileInfo(path).lastModified().toSecsSinceEpoch());
        if (!mz_zip_writer_add_read_buf_callback(&zip, zipName.constData(), readSource, &s, mz_uint64(size), &modified,
                                                 nullptr, 0, compression, nullptr, 0, nullptr, 0)) {
            if (cancelled(cancel)) { result.canceled = true; return fail(QStringLiteral("canceled")); }
            return fail(QStringLiteral("adding %1: %2").arg(name, mzError(zip)));
        }
        QByteArray sha;
        if (s.outOfOrder || s.hashed != size) {
            qint64 again = -1;
            sha = fileSha256(path, &again);
            if (again != size) return fail(QStringLiteral("%1 changed while packing").arg(name));
        } else {
            sha = s.hash.result().toHex();
        }
        if (QFileInfo(path).size() != size) return fail(QStringLiteral("%1 changed while packing").arg(name));
        result.entries.append({name, size, sha});
        done += size;
    }
    if (!mz_zip_writer_finalize_archive(&zip)) return fail(QStringLiteral("finishing ZIP: ") + mzError(zip));
    mz_zip_writer_end(&zip);
    if (!out.flush()) { result.error = QStringLiteral("writing ZIP: ") + out.errorString(); removePartial(); return result; }
    out.close();

    // Read back: every entry (miniz checks CRC and size) against the file as it was packed.
    {
        QHash<QString, Entry> packed;
        for (const auto& e : result.entries) packed.insert(e.name, e);
        QFile in(partial);
        QString why;
        if (!in.open(QIODevice::ReadOnly)) {
            why = QStringLiteral("cannot open: ") + in.errorString();
        } else {
            mz_zip_archive check;
            mz_zip_zero_struct(&check);
            check.m_pRead = readFromFile;
            check.m_pIO_opaque = &in;
            if (!mz_zip_reader_init(&check, mz_uint64(in.size()), 0)) {
                why = QStringLiteral("not a readable ZIP: ") + mzError(check);
            } else {
                std::unique_ptr<char[]> buffer(new char[1 << 16]);
                const mz_uint count = mz_zip_reader_get_num_files(&check);
                if (count != mz_uint(names.size())) why = QStringLiteral("the ZIP holds %1 entries, %2 were packed").arg(count).arg(names.size());
                for (mz_uint i = 0; why.isEmpty() && i < count; ++i) {
                    if (cancelled(cancel)) { why = QStringLiteral("canceled"); break; }
                    if (mz_zip_reader_is_file_a_directory(&check, i)) continue;
                    mz_zip_archive_file_stat stat;
                    if (!mz_zip_reader_file_stat(&check, i, &stat)) { why = QStringLiteral("entry %1: ").arg(i) + mzError(check); break; }
                    const QString name = QString::fromUtf8(stat.m_filename);
                    auto* reader = mz_zip_reader_extract_iter_new(&check, i, 0);
                    if (!reader) { why = name + QStringLiteral(": ") + mzError(check); break; }
                    QCryptographicHash hash(QCryptographicHash::Sha256);
                    qint64 bytes = 0;
                    for (size_t n; (n = mz_zip_reader_extract_iter_read(reader, buffer.get(), 1 << 16)) > 0;) {
                        hash.addData(QByteArrayView(buffer.get(), qsizetype(n)));
                        bytes += qint64(n);
                    }
                    const auto original = packed.constFind(name);
                    if (!mz_zip_reader_extract_iter_free(reader) || bytes != qint64(stat.m_uncomp_size))
                        why = name + QStringLiteral(": data does not match its CRC/size");
                    else if (original == packed.cend() || original->bytes != bytes || original->sha256 != hash.result().toHex())
                        why = QStringLiteral("%1 differs from the original").arg(name);
                    else
                        packed.erase(original);
                }
                if (why.isEmpty() && !packed.isEmpty()) why = QStringLiteral("%1 is missing").arg(packed.constBegin().key());
                mz_zip_reader_end(&check);
            }
            in.close();
        }
        if (!why.isEmpty()) {
            result.canceled = cancelled(cancel);
            result.error = QStringLiteral("ZIP check failed: ") + why;
            QFile::remove(partial);
            return result;
        }
    }
    if (QFileInfo::exists(target) || !QFile::rename(partial, target)) {
        result.error = QStringLiteral("cannot name the ZIP %1").arg(QDir::toNativeSeparators(target));
        QFile::remove(partial);
        return result;
    }
    result.ok = true;
    result.zipPath = target;
    result.zipBytes = QFileInfo(target).size();
    return result;
}

bool isPlainZip(const QString& zipPath)
{
    QFile in(zipPath);
    if (!in.open(QIODevice::ReadOnly)) return false;
    mz_zip_archive zip;
    mz_zip_zero_struct(&zip);
    zip.m_pRead = readFromFile;
    zip.m_pIO_opaque = &in;
    if (!mz_zip_reader_init(&zip, mz_uint64(in.size()), 0)) return false; // broken: not known to be another window's
    const int manifest = mz_zip_reader_locate_file(&zip, manifestJson.toUtf8().constData(), nullptr, 0);
    bool plain = manifest < 0;
    if (!plain) {
        // Issue #19 round 2: a manifest.json of the operator's own (any ZIP may hold one) does not make
        // it a session ZIP: only BlueV8 Pack ZIP's (schema 1, its tool). Read bounded, as isFinalZip.
        mz_zip_archive_file_stat stat;
        if (mz_zip_reader_file_stat(&zip, mz_uint(manifest), &stat) && stat.m_uncomp_size > 0 &&
            stat.m_uncomp_size <= 4 * 1024 * 1024) {
            size_t length = 0;
            if (void* raw = mz_zip_reader_extract_to_heap(&zip, mz_uint(manifest), &length, 0)) {
                const QJsonObject index = QJsonDocument::fromJson(QByteArray(static_cast<const char*>(raw), qsizetype(length))).object();
                mz_free(raw);
                plain = index.value(QStringLiteral("schema")).toInt(-1) != 1 ||
                        !index.value(QStringLiteral("tool")).toString().startsWith(QStringLiteral("BlueV8 session ZIP"));
            }
        } else {
            plain = true; // not a session manifest's size
        }
    }
    mz_zip_reader_end(&zip);
    return plain;
}

bool isFinalZip(const QString& zipPath, QString* why)
{
    auto no = [why](const QString& text) { if (why) *why = text; return false; };
    const QFileInfo info(zipPath);
    if (!info.isFile()) return no(QStringLiteral("the ZIP does not exist"));
    if (info.suffix().compare(QStringLiteral("zip"), Qt::CaseInsensitive) != 0)
        return no(QStringLiteral("not a finished .zip (a ZIP still being written ends in .partial)"));
    QFile in(zipPath);
    if (!in.open(QIODevice::ReadOnly)) return no(QStringLiteral("cannot open the ZIP: ") + in.errorString());
    mz_zip_archive zip;
    mz_zip_zero_struct(&zip);
    zip.m_pRead = readFromFile;
    zip.m_pIO_opaque = &in;
    if (!mz_zip_reader_init(&zip, mz_uint64(in.size()), 0)) return no(QStringLiteral("not a readable ZIP: ") + mzError(zip));
    const auto end = qScopeGuard([&zip] { mz_zip_reader_end(&zip); });
    const int manifest = mz_zip_reader_locate_file(&zip, manifestJson.toUtf8().constData(), nullptr, 0);
    if (manifest < 0)
        return no(QStringLiteral("not a BlueV8 session ZIP (no manifest.json): only ZIPs made by Pack ZIP after Stop are uploaded"));
    // Issue #2 audit (7488363509 item 5): the manifest's structure and the central directory must
    // agree. Bounded: only manifest.json (at most 4 MiB) is decompressed, no data entry is read, and
    // nothing here says the content is correct: verify() and acceptance do that.
    mz_zip_archive_file_stat stat;
    if (!mz_zip_reader_file_stat(&zip, mz_uint(manifest), &stat)) return no(QStringLiteral("manifest.json unreadable: ") + mzError(zip));
    if (stat.m_uncomp_size == 0 || stat.m_uncomp_size > 4 * 1024 * 1024)
        return no(QStringLiteral("manifest.json size %1 is not that of a session manifest").arg(stat.m_uncomp_size));
    size_t length = 0;
    void* raw = mz_zip_reader_extract_to_heap(&zip, mz_uint(manifest), &length, 0);
    if (!raw) return no(QStringLiteral("manifest.json unreadable: ") + mzError(zip));
    const QByteArray data(static_cast<const char*>(raw), qsizetype(length));
    mz_free(raw);
    QJsonParseError parse{};
    const QJsonObject index = QJsonDocument::fromJson(data, &parse).object();
    if (parse.error != QJsonParseError::NoError) return no(QStringLiteral("manifest.json is not valid JSON: ") + parse.errorString());
    if (index.value(QStringLiteral("schema")).toInt(-1) != 1) return no(QStringLiteral("manifest.json: unknown schema"));
    if (!index.value(QStringLiteral("tool")).toString().startsWith(QStringLiteral("BlueV8 session ZIP")))
        return no(QStringLiteral("manifest.json: not written by BlueV8 Pack ZIP"));
    if (index.value(QStringLiteral("session_folder")).toString().isEmpty()) return no(QStringLiteral("manifest.json: no session_folder"));
    const QJsonArray files = index.value(QStringLiteral("files")).toArray();
    if (files.isEmpty()) return no(QStringLiteral("manifest.json lists no files"));
    QHash<QString, qint64> listed;
    for (const auto& v : files) {
        const QJsonObject o = v.toObject();
        const QString name = o.value(QStringLiteral("name")).toString();
        const qint64 bytes = o.value(QStringLiteral("bytes")).toInteger(-1);
        const QString sha = o.value(QStringLiteral("sha256")).toString();
        if (name.isEmpty() || name.contains(QLatin1Char('/')) || name.contains(QLatin1Char('\\')) || name == manifestJson ||
            name == manifestSums || name == QStringLiteral(".") || name == QStringLiteral(".."))
            return no(QStringLiteral("manifest.json: bad file name '%1'").arg(name));
        if (bytes < 0) return no(QStringLiteral("manifest.json: %1 has no size").arg(name));
        static const QRegularExpression hex(QStringLiteral("^[0-9a-f]{64}$"));
        if (!hex.match(sha).hasMatch()) return no(QStringLiteral("manifest.json: %1 has no SHA-256").arg(name));
        if (listed.contains(name)) return no(QStringLiteral("manifest.json lists %1 twice").arg(name));
        listed.insert(name, bytes);
    }
    if (!listed.contains(QStringLiteral("session.json"))) return no(QStringLiteral("manifest.json does not list session.json"));
    if (mz_zip_reader_locate_file(&zip, manifestSums.toUtf8().constData(), nullptr, 0) < 0)
        return no(QStringLiteral("no SHA256SUMS.txt"));
    const mz_uint count = mz_zip_reader_get_num_files(&zip);
    if (count != mz_uint(listed.size() + 2))
        return no(QStringLiteral("manifest.json lists %1 files, the ZIP holds %2").arg(listed.size()).arg(qint64(count) - 2));
    // One to one (review 7488908618 item 3): each listed file matched once, the two index files once
    // each, so a duplicate cannot stand in for a missing file.
    QHash<QString, qint64> unmatched = listed;
    int manifests = 0, sums = 0;
    for (mz_uint i = 0; i < count; ++i) {
        if (!mz_zip_reader_file_stat(&zip, i, &stat)) return no(QStringLiteral("central directory unreadable: ") + mzError(zip));
        const QString name = QString::fromUtf8(stat.m_filename);
        if (name == manifestJson) { ++manifests; continue; }
        if (name == manifestSums) { ++sums; continue; }
        const auto it = unmatched.constFind(name);
        if (it == unmatched.constEnd())
            return no(listed.contains(name) ? QStringLiteral("%1 appears twice in the ZIP").arg(name)
                                            : QStringLiteral("%1 is in the ZIP but not in manifest.json").arg(name));
        if (qint64(stat.m_uncomp_size) != it.value())
            return no(QStringLiteral("%1: size in the ZIP differs from manifest.json").arg(name));
        unmatched.erase(it);
    }
    if (manifests != 1 || sums != 1) return no(QStringLiteral("manifest.json or SHA256SUMS.txt appears more than once"));
    if (!unmatched.isEmpty()) return no(QStringLiteral("%1 is listed in manifest.json but not in the ZIP").arg(unmatched.constBegin().key()));
    return true;
}

bool verify(const QString& zipPath, QString* error, QList<Entry>* entries, const std::atomic_bool* cancel)
{
    auto failed = [&](const QString& why) { if (error) *error = why; return false; };
    QFile in(zipPath);
    if (!in.open(QIODevice::ReadOnly)) return failed(QStringLiteral("cannot open: ") + in.errorString());
    mz_zip_archive zip;
    mz_zip_zero_struct(&zip);
    zip.m_pRead = readFromFile;
    zip.m_pIO_opaque = &in;
    if (!mz_zip_reader_init(&zip, mz_uint64(in.size()), 0)) return failed(QStringLiteral("not a readable ZIP: ") + mzError(zip));
    std::unique_ptr<mz_zip_archive, void (*)(mz_zip_archive*)> guard(&zip, [](mz_zip_archive* z) { mz_zip_reader_end(z); });
    QHash<QString, QByteArray> listed; // from manifest.json
    QHash<QString, qint64> listedBytes;
    QList<Entry> found;
    std::unique_ptr<char[]> buffer(new char[1 << 16]);
    const mz_uint count = mz_zip_reader_get_num_files(&zip);
    for (mz_uint i = 0; i < count; ++i) {
        if (cancelled(cancel)) return failed(QStringLiteral("canceled"));
        mz_zip_archive_file_stat stat;
        if (!mz_zip_reader_file_stat(&zip, i, &stat)) return failed(QStringLiteral("entry %1: ").arg(i) + mzError(zip));
        const QString name = QString::fromUtf8(stat.m_filename);
        auto* it = mz_zip_reader_extract_iter_new(&zip, i, 0);
        if (!it) return failed(name + QStringLiteral(": ") + mzError(zip));
        QCryptographicHash hash(QCryptographicHash::Sha256);
        QByteArray manifestBytes; // manifest.json is kept to read the list
        qint64 bytes = 0;
        for (;;) {
            if (cancelled(cancel)) { mz_zip_reader_extract_iter_free(it); return failed(QStringLiteral("canceled")); }
            const size_t n = mz_zip_reader_extract_iter_read(it, buffer.get(), 1 << 16);
            if (n == 0) break;
            hash.addData(QByteArrayView(buffer.get(), qsizetype(n)));
            if (name == manifestJson && manifestBytes.size() < 16 * 1024 * 1024) manifestBytes.append(buffer.get(), qsizetype(n));
            bytes += qint64(n);
        }
        // Frees the iterator and reports a CRC or size mismatch found while reading.
        if (!mz_zip_reader_extract_iter_free(it) || bytes != qint64(stat.m_uncomp_size))
            return failed(name + QStringLiteral(": data does not match its CRC/size"));
        if (name == manifestJson) {
            for (const auto& v : QJsonDocument::fromJson(manifestBytes).object().value(QStringLiteral("files")).toArray()) {
                const auto o = v.toObject();
                listed.insert(o.value(QStringLiteral("name")).toString(), o.value(QStringLiteral("sha256")).toString().toLatin1());
                listedBytes.insert(o.value(QStringLiteral("name")).toString(), o.value(QStringLiteral("bytes")).toInteger(-1));
            }
        } else if (name != manifestSums) {
            found.append({name, bytes, hash.result().toHex()});
        }
    }
    if (listed.isEmpty()) return failed(QStringLiteral("manifest.json missing or empty"));
    if (listed.size() != found.size()) return failed(QStringLiteral("manifest lists %1 files, ZIP holds %2").arg(listed.size()).arg(found.size()));
    for (const auto& e : found)
        if (listed.value(e.name) != e.sha256 || listedBytes.value(e.name, -2) != e.bytes)
            return failed(e.name + QStringLiteral(": SHA-256 or size differs from manifest.json"));
    if (entries) *entries = found;
    return true;
}

} // namespace SessionZip
