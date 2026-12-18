// BlueV8 issue #4 7538044052; Claude Code. See capturesessionspanel.h.
#include "capturesessionspanel.h"
#include "connections/capturelocation.h"
#include "connections/capturenaming.h"
#include "connections/pcandiagnostics.h"
#include "r2client.h"
#include "r2dialogs.h"
#include <QBrush>
#include <QCheckBox>
#include <QColor>
#include <QCryptographicHash>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLockFile>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QPushButton>
#include <QRegularExpression>
#include <QScopedValueRollback>
#include <QSet>
#include <QTableWidget>
#include <QThread>
#include <QTimeZone>
#include <QUrl>
#include <QVBoxLayout>
#include <algorithm>

namespace {
// Session folders as pcanbasicconnection.cpp names them (capturenaming.h, issue #4 7540360218):
// <local yyyyMMdd_HH-mm-ss>_..._S<nn>...; and as it named them before: <UTC yyyyMMddTHHmmsszzz>-<uuid>.
// The start time in UTC; invalid for any other folder.
QDateTime sessionStartUtc(const QString& name)
{
    static const QRegularExpression before(QStringLiteral(
        "^(\\d{8})T(\\d{9})-[0-9a-fA-F]{8}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{12}$"));
    if (const auto m = before.match(name); m.hasMatch())
        return QDateTime(QDate::fromString(m.captured(1), QStringLiteral("yyyyMMdd")),
                         QTime::fromString(m.captured(2), QStringLiteral("HHmmsszzz")), QTimeZone::UTC);
    return CaptureNaming::parseStart(name).toUTC();
}

// One spelling per folder, so paths from the capture state and from the disk compare equal.
QString keyOf(const QString& path)
{
    if (path.isEmpty()) return {};
    const QString clean = QDir::cleanPath(QFileInfo(path).absoluteFilePath());
#ifdef Q_OS_WIN
    return clean.toLower();
#else
    return clean;
#endif
}

// Issue #4 7539704374: each ZIP the Upload chain drops (a resumed one that no longer verifies, a broken
// or outdated one, a .zip.partial left by an interrupted pack) is logged with why. The log is in the
// capture folder beside the sessions (capture-sessions.log), so the files a session check stands for
// are never written.
void logDropped(const QString& folder, const QString& file, const QString& level, const QString& why)
{
    const QFileInfo info(QDir::cleanPath(folder));
    CaptureNaming::appendLog(info.absolutePath(), level, info.fileName(), file, why); // the upload goes on without it
}

enum class Beside { Zip, Partial, Any };
// The session's files beside its folder (SessionZip::targetPath): <name>.zip, <name>_N.zip, their
// .partial and .r2upload.json. Zip: finished ZIPs in name order; Partial: half-made ones; Any: all.
// listing: the parent's files when already read (one listing for the whole list, not one per row).
QStringList besideFiles(const QString& folder, Beside kind, const QStringList* listing = nullptr)
{
    const QFileInfo info(QDir::cleanPath(folder));
    const QDir parent = info.dir();
    const QString name = info.fileName();
    const QString tail = kind == Beside::Zip ? QString() : kind == Beside::Partial ? QStringLiteral("\\.partial")
                                                                                   : QStringLiteral("(\\.partial|\\.r2upload\\.json)?");
    const QRegularExpression re(QStringLiteral("^%1(_(\\d+))?\\.zip%2$").arg(QRegularExpression::escape(name), tail),
                                QRegularExpression::CaseInsensitiveOption);
    QList<QPair<int, QString>> found;
    const QStringList files = listing ? *listing : parent.entryList({name + QStringLiteral("*")}, QDir::Files | QDir::Hidden | QDir::System);
    for (const QString& file : files) {
        const auto m = re.match(file);
        if (m.hasMatch()) found.append({m.captured(2).isEmpty() ? 1 : m.captured(2).toInt(), parent.filePath(file)});
    }
    std::sort(found.begin(), found.end());
    QStringList out;
    for (const auto& f : found) out << f.second;
    return out;
}

bool belongsTo(const QString& zipPath, const QString& folder)
{
    const QFileInfo zip(zipPath), session(QDir::cleanPath(folder));
    if (keyOf(zip.absolutePath()) != keyOf(session.absolutePath())) return false;
    const QRegularExpression re(QStringLiteral("^%1(_\\d+)?\\.zip$").arg(QRegularExpression::escape(session.fileName())),
                                QRegularExpression::CaseInsensitiveOption);
    return re.match(zip.fileName()).hasMatch();
}

// Of the bytes a ZIP packs (SessionZip::packedSize: a TRC volume's cut-off last line is left out).
QByteArray fileSha256(const QString& path, qint64* bytes, const std::atomic_bool* cancel)
{
    const qint64 limit = SessionZip::packedSize(path);
    QFile f(path);
    if (limit < 0 || !f.open(QIODevice::ReadOnly)) return {};
    QCryptographicHash hash(QCryptographicHash::Sha256);
    QByteArray buffer(1 << 20, Qt::Uninitialized);
    qint64 total = 0;
    while (total < limit) {
        if (cancel && cancel->load()) return {};
        const qint64 n = f.read(buffer.data(), qMin<qint64>(buffer.size(), limit - total));
        if (n < 0) return {};
        if (n == 0) break;
        hash.addData(QByteArrayView(buffer.constData(), n));
        total += n;
    }
    if (bytes) *bytes = total;
    return hash.result().toHex();
}

// The files a session check stands for (as SessionZip's acceptance link): TRC volumes and records.
bool checkedKind(const QString& name)
{
    return name.endsWith(QStringLiteral(".trc"), Qt::CaseInsensitive) || name == QStringLiteral("session.json") ||
           name == QStringLiteral("health.jsonl") || name == QStringLiteral("send-session.jsonl") ||
           name == QStringLiteral("diagnostics.jsonl");
}

struct SavedCheck {
    bool read = false, pass = false, fail = false;
    QJsonArray inputs;
    QString problems; // the failed items, "title: detail; ..."
};

// acceptance.json as saved by Acceptance::save. A canceled or unreadable one counts as no check.
SavedCheck readSavedCheck(const QString& folder)
{
    SavedCheck c;
    QFile f(QDir(folder).filePath(QStringLiteral("acceptance.json")));
    if (!f.open(QIODevice::ReadOnly) || f.size() > 16 * 1024 * 1024) return c;
    const QJsonObject o = QJsonDocument::fromJson(f.readAll()).object();
    if (o.value(QStringLiteral("canceled")).toBool() || !o.value(QStringLiteral("failures")).isDouble()) return c;
    c.read = true;
    c.fail = o.value(QStringLiteral("failures")).toInteger() > 0;
    c.pass = !c.fail;
    c.inputs = o.value(QStringLiteral("inputs")).toArray();
    QStringList problems;
    const QString failMark = Acceptance::markText(Acceptance::Mark::Fail);
    for (const auto& v : o.value(QStringLiteral("rows")).toArray()) {
        const QJsonObject row = v.toObject();
        if (row.value(QStringLiteral("mark")).toString() == failMark)
            problems << row.value(QStringLiteral("title")).toString() + QStringLiteral(": ") + row.value(QStringLiteral("detail")).toString();
    }
    c.problems = problems.join(QStringLiteral("; "));
    return c;
}

QString problemsOf(const Acceptance::Report& report)
{
    QStringList problems;
    for (const auto& row : report.rows)
        if (row.mark == Acceptance::Mark::Fail) problems << row.title + QStringLiteral(": ") + row.detail;
    return problems.isEmpty() ? report.headline() : problems.join(QStringLiteral("; "));
}

// A PASS check is reused only for the bytes it read: every input is read again and its size and
// SHA-256 compared, and every TRC volume or record now in the folder must be one it read.
bool verifySavedCheck(const QString& folder, const QJsonArray& inputs, const std::atomic_bool* cancel,
                      QHash<QString, SessionZip::Entry>& current)
{
    if (inputs.isEmpty()) return false; // made by an older version without hashes: checked again
    QSet<QString> checked;
    for (const auto& v : inputs) {
        const QJsonObject i = v.toObject();
        const QString name = i.value(QStringLiteral("name")).toString();
        if (name.isEmpty() || name.contains(QLatin1Char('/')) || name.contains(QLatin1Char('\\'))) return false;
        qint64 bytes = -1;
        const QByteArray sha = fileSha256(QDir(folder).filePath(name), &bytes, cancel);
        if (sha.isEmpty() || bytes != i.value(QStringLiteral("bytes")).toInteger(-1) ||
            sha != i.value(QStringLiteral("sha256")).toString().toLatin1())
            return false;
        checked.insert(name);
        current.insert(name, {name, bytes, sha});
    }
    for (const QString& path : SessionZip::sessionFiles(folder)) {
        const QString name = QFileInfo(path).fileName();
        if (checkedKind(name) && !checked.contains(name)) return false;
    }
    return true;
}

bool removeFile(const QString& path)
{
    if (QFile::remove(path)) return true;
    QFile::setPermissions(path, QFile::permissions(path) | QFileDevice::WriteUser); // read-only file
    return QFile::remove(path);
}

// Deletes what is inside dirPath except skip. A link or junction is removed itself, never followed.
bool removeContents(const QString& dirPath, const QString& skip, QString* why)
{
    const QDir dir(dirPath);
    for (const QFileInfo& fi : dir.entryInfoList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System)) {
        const QString path = fi.absoluteFilePath();
        if (keyOf(path) == keyOf(skip)) continue;
        bool ok = false;
        if (fi.isJunction() || fi.isSymLink()) ok = (fi.isDir() && QDir().rmdir(path)) || removeFile(path);
        else if (fi.isDir()) ok = removeContents(path, skip, why) && QDir().rmdir(path);
        else ok = removeFile(path);
        if (!ok) {
            if (why->isEmpty()) *why = CaptureSessionsPanel::tr("cannot delete %1").arg(QDir::toNativeSeparators(path));
            return false;
        }
    }
    return true;
}

// Issue #18 7586310248 (audit): the folder's files (and subfolders, as name/) that no session ZIP
// packs (SessionZip::sessionFiles); active.lock is not a file of the session.
QStringList notPacked(const QString& folder)
{
    QSet<QString> packed{keyOf(QDir(folder).filePath(QStringLiteral("active.lock")))};
    for (const QString& file : SessionZip::sessionFiles(folder)) packed.insert(keyOf(file));
    QStringList out;
    for (const QFileInfo& fi : QDir(folder).entryInfoList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System,
                                                          QDir::Name)) {
        if (packed.contains(keyOf(fi.absoluteFilePath()))) continue;
        out << (fi.isDir() ? fi.fileName() + QLatin1Char('/') : fi.fileName());
    }
    return out;
}

// Issue #19 item 8: a ZIP beside the folder under the session's name but without manifest is
// Upload to R2 > Folder's (SessionZip::isPlainZip), as the Upload chain judges it: it and its upload
// record are not the session's and are kept.
QStringList keptBeside(const QString& folder)
{
    QStringList kept;
    for (const QString& zip : besideFiles(folder, Beside::Zip))
        if (SessionZip::isPlainZip(zip)) {
            kept << zip;
            if (QFileInfo::exists(R2::UploadState::pathFor(zip))) kept << R2::UploadState::pathFor(zip);
        }
    return kept;
}

// Issue #4 7538044052 section 7: the session folder, its ZIP(s), .zip.partial and .r2upload.json.
// Nothing on R2. A live session holds active.lock (pcandiagnostics.cpp), in this BlueV8 or another,
// so a session that cannot be locked is being captured and is not touched.
bool removeSession(const QString& folder, QString* why)
{
    const QString lockPath = QDir(folder).filePath(QStringLiteral("active.lock"));
    QLockFile lock(lockPath);
    lock.setStaleLockTime(0);
    if (!lock.tryLock(0)) {
        *why = CaptureSessionsPanel::tr("a capture is using this session (its active.lock is held); nothing was deleted");
        return false;
    }
    // ZIP and upload record first: if they cannot go, the folder (and so the row) stays.
    const QStringList kept = keptBeside(folder);
    for (const QString& file : besideFiles(folder, Beside::Any))
        if (!kept.contains(file) && !removeFile(file)) {
            *why = CaptureSessionsPanel::tr("cannot delete %1").arg(QDir::toNativeSeparators(file));
            return false;
        }
    if (!removeContents(folder, lockPath, why)) return false;
    lock.unlock(); // removes active.lock
    if (QFileInfo::exists(lockPath)) removeFile(lockPath);
    if (!QDir().rmdir(folder)) {
        *why = CaptureSessionsPanel::tr("cannot delete the folder %1").arg(QDir::toNativeSeparators(folder));
        return false;
    }
    return true;
}

const QColor kErrorColor(0xb3, 0x26, 0x1e);
} // namespace

struct CaptureSessionsPanel::WorkResult {
    bool ok = false, canceled = false;
    Stage failed = Stage::None;
    QString error;
    bool checkedNow = false, saved = false;
    Acceptance::Report report;
    SessionZip::Result zip;
};

// Issue #4 7538044052 sections 4 and 5, on a worker thread: Check, then (for an Upload) the ZIP.
CaptureSessionsPanel::WorkResult CaptureSessionsPanel::runFileWork(const QString& folder, bool chain, const QStringList& resumable,
                                                                   const QStringList& others, WorkProgress& progress,
                                                                   const std::atomic_bool* cancel)
{
    WorkResult r;
    const auto stop = [&r, cancel](Stage stage, const QString& error = QString()) {
        r.failed = stage;
        r.error = error;
        r.canceled = cancel->load();
        return r;
    };
    // ---- Check. Done and PASS: the original files are verified against its SHA-256 list, not checked
    // again. Not done, FAIL, interrupted, or the files are no longer the ones checked: checked again.
    QHash<QString, SessionZip::Entry> current; // session files as read now
    bool verified = false;
    if (chain) {
        const SavedCheck saved = readSavedCheck(folder);
        if (saved.pass && !saved.inputs.isEmpty()) {
            progress.step = 2;
            verified = verifySavedCheck(folder, saved.inputs, cancel, current);
            if (cancel->load()) return stop(Stage::Check);
        }
    }
    if (!verified) {
        progress.step = 1;
        current.clear();
        r.report = Acceptance::checkSession(folder, cancel);
        if (r.report.trace.canceled) return stop(Stage::Check);
        r.checkedNow = true;
        QString saveError;
        r.saved = Acceptance::save(r.report, &saveError);
        if (!r.saved) return stop(Stage::Check, tr("the check result could not be saved (%1)").arg(saveError));
        if (!chain) {
            if (r.report.failures()) return stop(Stage::Check, problemsOf(r.report));
            r.ok = true;
            return r;
        }
        // savvycan-cap#7 ("检测错误的行 也可以上传，不要禁止上传，方便排错"): an Upload goes on after a FAIL
        // too; the ZIP's acceptance.json holds the check with its problems.
        progress.checkFailed = r.report.failures() > 0;
        for (const auto& i : r.report.inputs) current.insert(i.name, {i.name, i.bytes, i.sha256});
    }

    // ---- ZIP. One valid ZIP per session: a ZIP whose upload has begun is verified and resumed, never
    // packed again (section 6); another finished ZIP is reused when it verifies and holds exactly the
    // session files as they are now. Otherwise the session is packed again through .zip.partial.
    progress.step = 3;
    QString why;
    const QStringList files = SessionZip::sessionFiles(folder, &why);
    if (files.isEmpty()) return stop(Stage::Zip, why.isEmpty() ? tr("nothing to pack") : why);
    QHash<QString, SessionZip::Entry> now;
    for (const QString& path : files) {
        const QString name = QFileInfo(path).fileName();
        if (!current.contains(name)) {
            qint64 bytes = -1;
            const QByteArray sha = fileSha256(path, &bytes, cancel);
            if (cancel->load()) return stop(Stage::Zip);
            if (sha.isEmpty()) return stop(Stage::Zip, tr("cannot read %1").arg(name));
            current.insert(name, {name, bytes, sha});
        }
        now.insert(name, current.value(name));
    }
    const auto sameFiles = [&now](const QList<SessionZip::Entry>& entries) {
        if (entries.size() != now.size()) return false;
        QSet<QString> seen;
        for (const auto& e : entries) {
            const auto it = now.constFind(e.name);
            if (it == now.cend() || it->bytes != e.bytes || it->sha256 != e.sha256 || seen.contains(e.name)) return false;
            seen.insert(e.name);
        }
        return true;
    };
    // Only a ZIP that holds the session files as they are now is uploaded for the session.
    const auto reuse = [&r, &folder](const QString& zip, const QList<SessionZip::Entry>& entries) {
        r.zip = {};
        r.zip.ok = true;
        r.zip.zipPath = zip;
        r.zip.zipBytes = QFileInfo(zip).size();
        r.zip.entries = entries;
        r.zip.folder = folder;
        r.zip.acceptance = QStringLiteral("current");
        r.zip.acceptanceDetail = tr("verified and reused: it holds the session files as they are now");
        r.ok = true;
        return r;
    };
    struct Dropped { QString path, level, why; }; // for capture-sessions.log
    QList<Dropped> stale;
    for (const QString& zip : resumable) {
        QList<SessionZip::Entry> entries;
        why.clear();
        if (SessionZip::verify(zip, &why, &entries, cancel)) {
            if (sameFiles(entries)) return reuse(zip, entries);
            // Issue #19 item 4: whole, but the session files changed since it was packed (a record
            // added, a TRC restored): its upload would not be this session's as it is now. It and its
            // upload record are kept as they are, its upload is not continued; the session is packed
            // again under the next name (SessionZip::targetPath) and that ZIP is uploaded.
            logDropped(folder, QFileInfo(zip).fileName(), QStringLiteral("INFO"),
                       QStringLiteral("the ZIP of an unfinished upload does not hold the session files as they are now; "
                                      "it and its upload record are kept, its upload is not continued, and the session "
                                      "is packed and uploaded again under the next name"));
            continue;
        }
        if (cancel->load()) return stop(Stage::Zip);
        // It verified when it was packed; since then it was changed, cut short or partly deleted.
        const R2::UploadState state = R2::UploadState::load(zip);
        QString what = QStringLiteral("the ZIP of an unfinished upload no longer verifies (%1); it and its upload record "
                                      "are deleted and the session is packed and uploaded again").arg(why);
        if (!state.uploadId.isEmpty())
            what += QStringLiteral("; its unfinished R2 multipart upload %1 (%2) is left on R2").arg(state.uploadId, state.key);
        stale.append({zip, QStringLiteral("ERROR"), what});
    }
    for (const QString& zip : others) {
        QList<SessionZip::Entry> entries;
        why.clear();
        const bool valid = SessionZip::isFinalZip(zip, &why) && SessionZip::verify(zip, &why, &entries, cancel);
        if (valid && sameFiles(entries)) return reuse(zip, entries);
        if (cancel->load()) return stop(Stage::Zip);
        if (valid)
            stale.append({zip, QStringLiteral("INFO"), QStringLiteral("it does not hold the session files as they are now; "
                                                                      "deleted, the session is packed again")});
        else
            stale.append({zip, QStringLiteral("ERROR"),
                          QStringLiteral("it does not verify (%1); deleted, the session is packed again").arg(why)});
    }
    for (const QString& partial : besideFiles(folder, Beside::Partial))
        stale.append({partial, QStringLiteral("INFO"), QStringLiteral("left by an interrupted pack; deleted, the session is packed again")});
    // A half-made .partial (crash, power loss) and ZIPs that are not valid for the session now go
    // first, so the new ZIP takes the session's name and no second ZIP is made.
    progress.step = 4;
    for (const Dropped& d : stale) {
        for (const QString& file : {d.path, R2::UploadState::pathFor(d.path)})
            if (QFileInfo::exists(file) && !removeFile(file))
                return stop(Stage::Zip, tr("cannot remove the old %1").arg(QFileInfo(file).fileName()));
        logDropped(folder, QFileInfo(d.path).fileName(), d.level, d.why);
    }
    r.zip = SessionZip::pack(folder, [&progress](qint64 done, qint64 total) { progress.done = done; progress.total = total; }, cancel);
    if (!r.zip.ok) return stop(Stage::Zip, r.zip.error);
    if (r.zip.acceptance != QStringLiteral("current")) { // a file changed between the check and the ZIP
        QFile::remove(r.zip.zipPath);
        const QString detail = r.zip.acceptanceDetail;
        r.zip.ok = false;
        r.zip.zipPath.clear();
        return stop(Stage::Zip, tr("the ZIP did not match the session check (%1); it was not kept").arg(detail));
    }
    r.ok = true;
    return r;
}

CaptureSessionsPanel::CaptureSessionsPanel(QWidget* parent) : QWidget(parent)
{
    setObjectName(QStringLiteral("captureSessionsPanel"));
    auto* layout = new QVBoxLayout(this);
    setWindowTitle(tr("Capture Result")); // issue #15: was Capture Status (#4 7552123787: Capture Sessions)
    // Issue #23 7803651042: the menus Select (the sessions of a day), Delete and Upload to R2 (the main
    // window puts File > Upload to R2's two actions in it).
    auto* menus = new QMenuBar(this);
    menus->setObjectName(QStringLiteral("captureResultMenus"));
    mSelectMenu = menus->addMenu(tr("Select"));
    mSelectMenu->setObjectName(QStringLiteral("menuSelectDay"));
    connect(mSelectMenu, &QMenu::aboutToShow, this, [this] {
        mSelectMenu->clear(); // the days as the folder holds them now
        const QList<QDate> list = days();
        if (list.isEmpty()) mSelectMenu->addAction(tr("No sessions"))->setEnabled(false);
        for (const QDate& day : list) {
            int count = 0;
            for (const auto& s : std::as_const(mSessions)) // review L6: rows hidden by Hide FAIL are not counted
                count += s.startedUtc.toLocalTime().date() == day && !hidden(s);
            QAction* action = mSelectMenu->addAction(tr("%1 (%2)").arg(day.toString(Qt::ISODate)).arg(count));
            action->setEnabled(!mBatch.on);
            connect(action, &QAction::triggered, this, [this, day] { selectDay(day); });
        }
    });
    QMenu* deleteMenu = menus->addMenu(tr("Delete"));
    mDeleteSelected = deleteMenu->addAction(tr("Delete Selected…"));
    mDeleteSelected->setObjectName(QStringLiteral("actionDeleteSelected"));
    connect(mDeleteSelected, &QAction::triggered, this, &CaptureSessionsPanel::deleteSelected);
    mUploadMenu = menus->addMenu(tr("Upload to R2"));
    mUploadMenu->setObjectName(QStringLiteral("menuCaptureUploadToR2"));
    layout->setMenuBar(menus);
    mSelectAll = new QPushButton(this); // issue #22 7783328597
    mSelectAll->setObjectName(QStringLiteral("btnSelectAll"));
    mSelectAll->setToolTip(tr("Ticks every session not uploaded yet whose Check is not FAIL (Select FAIL ticks those)."));
    connect(mSelectAll, &QPushButton::clicked, this, &CaptureSessionsPanel::selectAll);
    // savvycan-cap#7: a FAIL session is uploaded like the others (its ZIP holds the check and its problems).
    mSelectFailed = new QPushButton(tr("Select FAIL"), this);
    mSelectFailed->setObjectName(QStringLiteral("btnSelectFailed"));
    mSelectFailed->setToolTip(tr("Ticks every session not uploaded yet whose Check is FAIL. They are uploaded like the "
                                 "others; the ZIP holds the check with its problems."));
    connect(mSelectFailed, &QPushButton::clicked, this, &CaptureSessionsPanel::selectFailed);
    mHideFailed = new QCheckBox(tr("Hide FAIL rows"), this);
    mHideFailed->setObjectName(QStringLiteral("cbHideFailed"));
    mHideFailed->setToolTip(tr("Hides the sessions whose Check is FAIL; a hidden session is not ticked. The one being "
                               "checked or uploaded stays shown."));
    connect(mHideFailed, &QCheckBox::toggled, this, &CaptureSessionsPanel::updateRows);
    mUploadSelected = new QPushButton(this); // issue #22 7781783595
    mUploadSelected->setObjectName(QStringLiteral("btnUploadSelected"));
    mUploadSelectedText = new QLabel(this);
    mUploadSelectedText->setObjectName(QStringLiteral("lblUploadSelected"));
    mUploadSelectedText->setWordWrap(true);
    connect(mUploadSelected, &QPushButton::clicked, this, [this] { mBatch.on ? stopUploads() : uploadSelected(); });
    mBatchTimer.setInterval(250);
    connect(&mBatchTimer, &QTimer::timeout, this, &CaptureSessionsPanel::continueUploads);
    auto* buttons = new QHBoxLayout;
    buttons->addWidget(mSelectAll);
    buttons->addWidget(mSelectFailed);
    buttons->addWidget(mUploadSelected);
    buttons->addWidget(mUploadSelectedText, 1);
    buttons->addWidget(mHideFailed);
    mOpenFolder = new QPushButton(tr("Open Capture Folder"), this); // issue #23 7803651042
    mOpenFolder->setObjectName(QStringLiteral("btnOpenCaptureFolder"));
    connect(mOpenFolder, &QPushButton::clicked, this, &CaptureSessionsPanel::openCaptureFolder);
    buttons->addWidget(mOpenFolder);
    layout->addLayout(buttons);
    mTable = new QTableWidget(0, 5, this);
    mTable->setObjectName(QStringLiteral("tblCaptureSessions"));
    mTable->setHorizontalHeaderLabels({tr("Date / time"), tr("Check"), tr("ZIP"), tr("Upload"), tr("Action")});
    mTable->verticalHeader()->hide();
    mTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    mTable->setSelectionMode(QAbstractItemView::NoSelection);
    mTable->setWordWrap(true);
    QHeaderView* header = mTable->horizontalHeader();
    header->setSectionResizeMode(QHeaderView::ResizeToContents);
    for (int column : {CheckColumn, ZipColumn, UploadColumn}) header->setSectionResizeMode(column, QHeaderView::Stretch);
    layout->addWidget(mTable);
    connect(mTable, &QTableWidget::itemChanged, this, [this](QTableWidgetItem* item) {
        if (mRendering || item->column() != DateTimeColumn || item->row() >= mSessions.size()) return;
        setSelected(mSessions.at(item->row()).folder, item->checkState() == Qt::Checked);
    });
    mTicker.setInterval(250);
    connect(&mTicker, &QTimer::timeout, this, &CaptureSessionsPanel::updateRows);
    refresh(); // the list as it is on disk: also after a restart
    // Issue #18 7586310248 b: sessions an earlier run left unfinished (a crash, power loss) are marked
    // interrupted and renamed as Stop names them, off the GUI thread; then the list is read again.
    const QString root = CaptureLocation::root();
    QThread* recovery = QThread::create([root] { PcanDiagnostics::recoverInterrupted(root); });
    connect(recovery, &QThread::finished, this, [this] { refresh(); });
    connect(recovery, &QThread::finished, recovery, &QObject::deleteLater);
    recovery->start(QThread::LowPriority);
}

CaptureSessionsPanel::~CaptureSessionsPanel()
{
    // The worker keeps its own copies of the flag and results; a canceled ZIP leaves no .partial.
    if (mFileCancel) mFileCancel->store(true);
    // The upload window (a child) is deleted with this panel; its record keeps every confirmed part.
    if (mUploader) mUploader->disconnect(this);
}

QStringList CaptureSessionsPanel::roots() const
{
    QStringList out{CaptureLocation::root()};
    if (!mSeenRoot.isEmpty() && keyOf(mSeenRoot) != keyOf(out.first())) out << mSeenRoot;
    return out;
}

const CaptureSessionsPanel::Session* CaptureSessionsPanel::find(const QString& key) const
{
    for (const auto& s : mSessions)
        if (s.key == key) return &s;
    return nullptr;
}

void CaptureSessionsPanel::refresh()
{
    const R2::Settings r2 = R2::Settings::load();
    QList<Session> list;
    QSet<QString> keys;
    for (const QString& root : roots()) {
        const QStringList files = QDir(root).entryList(QDir::Files | QDir::Hidden | QDir::System);
        for (const QFileInfo& info : QDir(root).entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot)) {
            const QDateTime started = sessionStartUtc(info.fileName());
            if (!started.isValid() || info.isSymLink() || info.isJunction()) continue;
            Session s;
            s.folder = QDir::cleanPath(info.absoluteFilePath());
            s.key = keyOf(s.folder);
            if (keys.contains(s.key)) continue;
            keys.insert(s.key);
            s.startedUtc = started;
            const SavedCheck check = readSavedCheck(s.folder);
            s.check = !check.read ? Session::Check::None : check.fail ? Session::Check::Fail : Session::Check::Pass;
            s.checkProblems = check.problems;
            // As the upload window reads its record (R2UploadDialog::loadRecord): only a record for the
            // bucket set now counts; completed_utc is written only after R2 confirmed the object.
            QString completed, partial, finished;
            for (const QString& zip : besideFiles(s.folder, Beside::Zip, &files)) {
                bool ok = false;
                const R2::UploadState state = R2::UploadState::load(zip, &ok);
                // Issue #18 7586310248 (audit): the upload of a ZIP without manifest (Upload to R2 > Folder)
                // is not the session's (and isFinalZip below does not take that ZIP either).
                const bool sameTarget = ok && state.bucket == r2.bucket && state.endpoint == r2.endpoint && !SessionZip::isPlainZip(zip);
                if (sameTarget && !state.completedUtc.isEmpty()) {
                    if (completed.isEmpty()) completed = zip;
                } else if (sameTarget && (!state.uploadId.isEmpty() || !state.parts.isEmpty() || state.completeSent)) {
                    { // the last (newest) one: an older one kept by issue #19 item 4 is not continued
                        partial = zip;
                        qint64 sent = 0;
                        for (const auto& p : state.parts) sent += p.bytes;
                        s.uploadedPermille = state.completeSent ? 1000
                                             : state.bytes > 0 ? int(qMin<qint64>(1000, sent * 1000 / state.bytes)) : 0;
                    }
                } else if (finished.isEmpty() && SessionZip::isFinalZip(zip)) {
                    finished = zip;
                }
            }
            s.zipPath = !completed.isEmpty() ? completed : !partial.isEmpty() ? partial : finished;
            s.zipDone = !s.zipPath.isEmpty() && (s.zipPath == finished || SessionZip::isFinalZip(s.zipPath));
            s.upload = !completed.isEmpty() ? Session::Upload::Done
                       : !partial.isEmpty() ? Session::Upload::Partial : Session::Upload::None;
            list << s;
        }
    }
    // By start time (folders named before and after issue #4 7540360218 side by side), then name.
    std::sort(list.begin(), list.end(), [](const Session& a, const Session& b) {
        if (a.startedUtc != b.startedUtc) return a.startedUtc < b.startedUtc;
        return QFileInfo(a.folder).fileName() < QFileInfo(b.folder).fileName();
    });
    mSessions = list;
    mSelected.intersect(keys);
    rebuild();
}

void CaptureSessionsPanel::rebuild()
{
    // Only the rows from the first changed one on are made again, so the list does not jump to its
    // top under the operator each time a capture or an upload ends (issue #22 7783328597).
    // Removed rows' buttons are deleted later by the view, so a row may go from its own button's click.
    QStringList keys;
    for (const auto& s : mSessions) keys << s.key;
    int same = 0;
    while (same < keys.size() && same < mRowKeys.size() && keys.at(same) == mRowKeys.at(same)) ++same;
    mTable->setRowCount(same);
    mTable->setRowCount(int(keys.size()));
    mRowKeys = keys;
    updateRows();
}

void CaptureSessionsPanel::updateRows()
{
    for (int row = 0; row < mSessions.size(); ++row) renderRow(row);
    mTable->resizeRowsToContents();
    renderUploads();
    renderLatest();
}

void CaptureSessionsPanel::renderRow(int row)
{
    const QScopedValueRollback<bool> rendering(mRendering, true);
    const Session& s = mSessions.at(row);
    const RowError e = mErrors.value(s.key);
    const bool chain = s.key == mChainKey;
    const int step = s.key == mFileKey && mFileProgress ? qMax(1, mFileProgress->step.load()) : 0;
    const auto cell = [this, row](int column, QString text, const QString& more, bool red) {
        if (!more.isEmpty()) text += QLatin1Char('\n') + more;
        QTableWidgetItem* item = mTable->item(row, column);
        if (!item) {
            item = new QTableWidgetItem;
            mTable->setItem(row, column, item);
        }
        if (item->text() != text) {
            item->setText(text);
            item->setToolTip(text);
        }
        item->setForeground(red ? QBrush(kErrorColor) : QBrush());
    };
    const auto errorOf = [&e](Stage stage) { return e.stage == stage ? e.text : QString(); };

    cell(DateTimeColumn, s.startedUtc.toLocalTime().toString(QStringLiteral("MM-dd HH:mm:ss")), errorOf(Stage::Delete),
         !errorOf(Stage::Delete).isEmpty());
    {
        QTableWidgetItem* tick = mTable->item(row, DateTimeColumn);
        const bool hide = hidden(s);
        if (mTable->isRowHidden(row) != hide) mTable->setRowHidden(row, hide);
        const bool can = canSelect(s) && !hide; // savvycan-cap#7: a hidden row is not ticked
        if (!can) mSelected.remove(s.key);
        Qt::ItemFlags flags = Qt::ItemIsEnabled;
        if (can && !mBatch.on) flags |= Qt::ItemIsUserCheckable; // fixed while the ticked ones are uploaded
        if (tick->flags() != flags) tick->setFlags(flags);
        const QVariant state = can ? QVariant(int(mSelected.contains(s.key) ? Qt::Checked : Qt::Unchecked)) : QVariant();
        if (tick->data(Qt::CheckStateRole) != state) tick->setData(Qt::CheckStateRole, state);
    }

    QString check = s.check == Session::Check::Pass ? tr("PASS") : s.check == Session::Check::Fail ? tr("FAIL") : tr("Not checked");
    QString checkMore = errorOf(Stage::Check);
    bool checkRed = !checkMore.isEmpty() || s.check == Session::Check::Fail;
    if (step == 1 || step == 2) {
        check = step == 1 ? tr("Checking…") : tr("Verifying…");
        checkMore.clear();
        checkRed = false;
    } else if (step >= 3) { // the Upload goes on to the ZIP after the check, PASS or FAIL (savvycan-cap#7)
        const bool failed = mFileProgress->checkFailed.load();
        check = failed ? tr("FAIL") : tr("PASS");
        checkMore.clear();
        checkRed = failed;
    } else if (checkMore.isEmpty() && s.check == Session::Check::Fail) {
        checkMore = s.checkProblems;
    }
    cell(CheckColumn, check, checkMore, checkRed);

    QString zip = s.zipDone ? tr("Done") : QStringLiteral("—");
    if (step == 3) zip = tr("Verifying…");
    if (step == 4) {
        const qint64 total = mFileProgress->total.load();
        zip = tr("Packing %1%").arg(total > 0 ? qMin<qint64>(100, mFileProgress->done.load() * 100 / total) : 0);
    }
    cell(ZipColumn, zip, step ? QString() : errorOf(Stage::Zip), !step && !errorOf(Stage::Zip).isEmpty());

    QString uploadText = s.upload == Session::Upload::Done ? tr("Uploaded")
                     : s.upload == Session::Upload::Partial ? tr("Interrupted %1%").arg(s.uploadedPermille / 10)
                                                             : QStringLiteral("—");
    QString uploadMore = errorOf(Stage::Upload);
    if (chain && mUploader) {
        if (mUploader->running() || mUploader->waitingForPassword()) {
            uploadText = QStringLiteral("%1%").arg(mUploadPermille / 10);
        } else { // paused for a capture: the upload window continues after Stop
            uploadText = tr("Interrupted %1%").arg(mUploadPermille / 10);
            uploadMore = mUploader->statusText();
        }
    }
    cell(UploadColumn, uploadText, uploadMore, !errorOf(Stage::Upload).isEmpty());

    QWidget* box = mTable->cellWidget(row, ActionColumn);
    if (!box) {
        box = new QWidget;
        auto* buttons = new QHBoxLayout(box);
        buttons->setContentsMargins(2, 0, 2, 0);
        auto* up = new QPushButton(box);
        up->setObjectName(QStringLiteral("btnSessionUpload"));
        auto* del = new QPushButton(tr("Delete"), box);
        del->setObjectName(QStringLiteral("btnSessionDelete"));
        buttons->addWidget(up);
        buttons->addWidget(del);
        const QString folder = s.folder;
        connect(up, &QPushButton::clicked, this, [this, folder] { upload(folder); });
        connect(del, &QPushButton::clicked, this, [this, folder] { deleteSession(folder); });
        mTable->setCellWidget(row, ActionColumn, box);
    }
    auto* up = box->findChild<QPushButton*>(QStringLiteral("btnSessionUpload"));
    auto* del = box->findChild<QPushButton*>(QStringLiteral("btnSessionDelete"));
    up->setText(chain ? tr("Uploading") : s.upload == Session::Upload::Partial ? tr("Resume Upload") : tr("Upload"));
    up->setVisible(chain || s.upload != Session::Upload::Done);
    up->setEnabled(!chain && !mCaptureBusy && !mFileCancel && mChainKey.isEmpty() && s.key != mCapturingKey &&
                   !CaptureNaming::renamePending(s.folder));
    del->setEnabled(deleteRefusal(s.key).isEmpty());
}

QStringList CaptureSessionsPanel::sessions() const
{
    QStringList out;
    for (const auto& s : mSessions) out << s.folder;
    return out;
}

QString CaptureSessionsPanel::cellText(const QString& folder, Column column) const
{
    const QString key = keyOf(folder);
    for (int row = 0; row < mSessions.size(); ++row) {
        if (mSessions.at(row).key != key) continue;
        if (column != ActionColumn) return mTable->item(row, column) ? mTable->item(row, column)->text() : QString();
        QStringList texts;
        if (QWidget* box = mTable->cellWidget(row, ActionColumn))
            for (const char* name : {"btnSessionUpload", "btnSessionDelete"})
                if (auto* b = box->findChild<QPushButton*>(QLatin1String(name)); b && !b->isHidden()) texts << b->text();
        return texts.join(QStringLiteral(" / "));
    }
    return {};
}

QPushButton* CaptureSessionsPanel::uploadButton(const QString& folder) const
{
    const QString key = keyOf(folder);
    for (int row = 0; row < mSessions.size(); ++row)
        if (mSessions.at(row).key == key)
            if (QWidget* box = mTable->cellWidget(row, ActionColumn)) return box->findChild<QPushButton*>(QStringLiteral("btnSessionUpload"));
    return nullptr;
}

QPushButton* CaptureSessionsPanel::deleteButton(const QString& folder) const
{
    const QString key = keyOf(folder);
    for (int row = 0; row < mSessions.size(); ++row)
        if (mSessions.at(row).key == key)
            if (QWidget* box = mTable->cellWidget(row, ActionColumn)) return box->findChild<QPushButton*>(QStringLiteral("btnSessionDelete"));
    return nullptr;
}

QString CaptureSessionsPanel::error(const QString& folder) const { return mErrors.value(keyOf(folder)).text; }

void CaptureSessionsPanel::setError(const QString& key, Stage stage, const QString& text) { mErrors.insert(key, {stage, text}); }

R2UploadDialog* CaptureSessionsPanel::uploadDialog() const { return mUploader; }

bool CaptureSessionsPanel::checking() const { return mFileCancel && mFileProgress && mFileProgress->step.load() <= 2; }

bool CaptureSessionsPanel::working() const { return mFileCancel || !mChainKey.isEmpty(); }

void CaptureSessionsPanel::setLiveBusy(bool busy)
{
    mLiveBusy = busy;
    applyBusy();
}

void CaptureSessionsPanel::applyBusy()
{
    const bool was = mCaptureBusy;
    mCaptureBusy = mLiveBusy || mStateBusy;
    // A live session has the disk to itself: a check or ZIP of an earlier session stops now
    // (an upload pauses by itself: R2UploadDialog::setCaptureBusy).
    if (mCaptureBusy && mFileCancel) mFileCancel->store(true);
    if (was && !mCaptureBusy) mIdleSince.start();
    if (was && !mCaptureBusy) refresh(); // the session just captured is final now
    else if (was != mCaptureBusy) updateRows();
    continueWaitingChain();
}

void CaptureSessionsPanel::continueWaitingChain()
{
    if (!mChainWaits || mCaptureBusy || mFileCancel || mChainKey.isEmpty()) return;
    mChainWaits = false;
    startChainWork();
}

void CaptureSessionsPanel::sessionRecorded(const QString& folder)
{
    mRecorded = folder;
    mSeenRoot = QFileInfo(folder).absolutePath();
}

void CaptureSessionsPanel::observe(const CANConnection::CaptureControlState& info, bool checkSession)
{
    mStateBusy = info.active || info.startInFlight || info.stopInFlight || info.stopPending || info.releaseUnknown;
    const bool ended = info.deviceReleased && info.diagnosticsComplete && info.namingComplete && !info.namingPending;
    // The session being captured (until its files are final and its folder has its name after
    // Stop, issue #4 7540360218) is never deleted.
    const QString capturing = !info.directory.isEmpty() && (mStateBusy || !ended || CaptureNaming::renamePending(info.directory))
                              ? keyOf(info.directory) : QString();
    const bool capturingChanged = capturing != mCapturingKey;
    mCapturingKey = capturing;
    if (!info.directory.isEmpty() && info.directory != mLastDirectory) {
        // A new session: its row appears, and its root is the one in use.
        mLastDirectory = info.directory;
        mSeenRoot = QFileInfo(info.directory).absolutePath();
        refresh();
    } else if (capturingChanged) {
        updateRows();
    }
    // Upload Selected starts its next session after the automatic check below, not before it.
    mCheckWanted = !mRecorded.isEmpty() || (checkSession && !info.directory.isEmpty() && info.directory != mAutoChecked);
    applyBusy();
    pollUploader();
    if (mCaptureBusy) return;
    if (!mRecorded.isEmpty()) {
        // A send session's folder: checked whatever checkSession says. It is renamed once its
        // records are final (issue #4 7540360218): wait for that, then check it where it is now.
        bool pending = false;
        const QString now = CaptureNaming::currentPath(mRecorded, &pending);
        if (pending) return;
        if (now != mRecorded) { mRecorded = now; refresh(); }
        // While the state still shows that same session not fully ended (session.json not final), wait.
        if (info.directory == mRecorded && !ended) return;
        if (checkFolder(mRecorded)) { mAutoChecked = mRecorded; mRecorded.clear(); mCheckWanted = false; }
        return;
    }
    if (!checkSession) return;
    if (info.directory.isEmpty() || info.directory == mAutoChecked) return;
    if (!ended) return;
    // Marked only once the check is under way: while other file work is still running (or a
    // canceled ZIP winding down) the check is refused, and the next tick tries again.
    if (checkFolder(info.directory)) { mAutoChecked = info.directory; mCheckWanted = false; }
}

bool CaptureSessionsPanel::checkFolder(const QString& folder)
{
    if (folder.isEmpty() || mCaptureBusy || mFileCancel) return false;
    startFileWork(folder, false, {}, {});
    return true;
}

bool CaptureSessionsPanel::upload(const QString& folder)
{
    const QString key = keyOf(folder);
    const Session* s = find(key);
    if (!s || mCaptureBusy || mFileCancel || !mChainKey.isEmpty() || key == mCapturingKey || s->upload == Session::Upload::Done ||
        CaptureNaming::renamePending(folder))
        return false;
    // One R2 operation at a time (r2dialogs.h): a ZIP another window is sending is not packed again.
    if (const QString why = R2UploadDialog::networkBusyReason(this); !why.isEmpty()) {
        setError(key, Stage::Upload, why);
        updateRows();
        return false;
    }
    mErrors.remove(key);
    mChainFolder = s->folder;
    mChainKey = key;
    startChainWork();
    return true;
}

void CaptureSessionsPanel::startChainWork()
{
    // A ZIP whose upload has begun (for the bucket set now) is resumed, never packed again, when it
    // still holds the session files as they are (startFileWork checks).
    const R2::Settings r2 = R2::Settings::load();
    QStringList resumable, others;
    for (const QString& zip : besideFiles(mChainFolder, Beside::Zip)) {
        // Issue #18 7586310248 (audit): a ZIP without manifest (Upload to R2 > Folder) is that window's:
        // not resumed, not deleted; the session's ZIP takes the next free name (SessionZip::targetPath).
        if (SessionZip::isPlainZip(zip)) continue;
        bool ok = false;
        const R2::UploadState state = R2::UploadState::load(zip, &ok);
        const bool begun = ok && state.bucket == r2.bucket && state.endpoint == r2.endpoint && state.completedUtc.isEmpty() &&
                           (!state.uploadId.isEmpty() || !state.parts.isEmpty() || state.completeSent);
        (begun ? resumable : others) << zip;
    }
    startFileWork(mChainFolder, true, resumable, others);
}

void CaptureSessionsPanel::startFileWork(const QString& folder, bool chain, const QStringList& resumable, const QStringList& others)
{
    auto cancel = std::make_shared<std::atomic_bool>(false);
    auto progress = std::make_shared<WorkProgress>();
    mFileKey = keyOf(folder);
    mFileCancel = cancel;
    mFileProgress = progress;
    if (mErrors.value(mFileKey).stage == Stage::Check) mErrors.remove(mFileKey);
    auto result = std::make_shared<WorkResult>();
    // Reads every session file (and the ZIP): never on the GUI thread, never during a capture.
    QThread* thread = QThread::create([result, folder, chain, resumable, others, progress, cancel] {
        *result = runFileWork(folder, chain, resumable, others, *progress, cancel.get());
    });
    connect(thread, &QThread::finished, this, [this, result, cancel, folder, chain] {
        if (mFileCancel == cancel) {
            mFileCancel.reset();
            mFileProgress.reset();
            mFileKey.clear();
            mTicker.stop();
        }
        fileWorkFinished(folder, chain, *result);
        continueWaitingChain();
    });
    connect(thread, &QThread::finished, thread, &QObject::deleteLater);
    thread->start(QThread::LowPriority);
    mTicker.start();
    updateRows();
}

void CaptureSessionsPanel::fileWorkFinished(const QString& folder, bool chain, const WorkResult& r)
{
    const QString key = keyOf(folder);
    const QString interrupted = tr("Interrupted: a capture has priority.");
    if (r.checkedNow) mReport = r.report;
    if (!chain) {
        if (r.canceled && !r.checkedNow) setError(key, Stage::Check, interrupted);
        else if (r.checkedNow && !r.saved) setError(key, Stage::Check, r.error);
        refresh();
        if (r.checkedNow) emit checked(folder);
        return;
    }
    if (r.failed == Stage::Zip || r.ok) mZip = r.zip;
    if (r.checkedNow) emit checked(folder);
    if (!r.ok) {
        endChain(false, r.failed, r.canceled ? interrupted : r.error, r.canceled ? Then::Again : Then::Next);
        return;
    }
    refresh();
    startUploadStage(folder, r.zip.zipPath);
}

void CaptureSessionsPanel::startUploadStage(const QString& folder, const QString& zipPath)
{
    // Section 6 by the existing upload window: one R2 operation at a time, paused during a capture,
    // resumed from .r2upload.json (only missing or differing parts are sent), Uploaded after R2 has
    // confirmed the object. It is never shown: this row shows its progress.
    auto* dialog = new R2UploadDialog(zipPath, QFileInfo(folder).fileName(), this);
    mUploader = dialog;
    // Issue #19 round 2 (P2-6): after a capture the upload continues through the same check as Upload:
    // the session files may have changed meanwhile (a record restored), and the ZIP would no longer
    // hold them. Unchanged, the same ZIP is reused and its upload continues from .r2upload.json.
    dialog->setOwnerResumes(true);
    connect(dialog, &R2UploadDialog::resumeWanted, this, [this, dialog] {
        if (dialog != mUploader || mChainKey.isEmpty()) return;
        mUploader->disconnect(this);
        mUploader->deleteLater();
        mUploader = nullptr;
        if (mCaptureBusy || mFileCancel) { // not now: continueWaitingChain starts it
            mChainWaits = true;
            updateRows();
            return;
        }
        startChainWork();
    });
    bool ok = false;
    const R2::UploadState state = R2::UploadState::load(zipPath, &ok);
    qint64 sent = 0;
    for (const auto& p : state.parts) sent += p.bytes;
    mUploadPermille = ok && state.bytes > 0 ? int(qMin<qint64>(1000, sent * 1000 / state.bytes)) : 0;
    connect(dialog, &R2UploadDialog::progressChanged, this, [this, dialog](const R2::Uploader::Progress& p) {
        using Phase = R2::Uploader::Phase;
        if (dialog != mUploader || p.total <= 0 || p.phase == Phase::Hashing || p.phase == Phase::Checking) return;
        mUploadPermille = int(qMin(p.total, p.confirmed + p.inFlight) * 1000 / p.total);
        updateRows();
    });
    connect(dialog, &R2UploadDialog::uploadFinished, this, &CaptureSessionsPanel::uploadStageFinished);
    connect(dialog, &R2UploadDialog::passwordAnswered, this, [this] { pollUploader(); updateRows(); });
    dialog->startUpload();
    if (!dialog->running() && !dialog->waitingForPassword()) { // no key, another R2 operation, not a finished ZIP: the window says which
        endChain(false, Stage::Upload, dialog->statusText(), whenNotStarted());
        return;
    }
    updateRows();
}

void CaptureSessionsPanel::uploadStageFinished(const R2::Uploader::Result& result)
{
    using O = R2::Uploader::Outcome;
    if (!mUploader) return;
    if (result.outcome == O::Uploaded || result.outcome == O::AlreadyUploaded) {
        endChain(true);
        return;
    }
    if (result.outcome == O::Canceled && mUploader->pausedForCapture()) { // continues after Stop
        updateRows();
        return;
    }
    endChain(false, Stage::Upload, result.error.isEmpty() ? mUploader->statusText() : result.error);
}

void CaptureSessionsPanel::pollUploader()
{
    // A paused upload continues by itself after Stop. When it cannot (no key, another R2 operation),
    // the window stops waiting, and so does this Upload.
    if (!mUploader || mUploader->running() || mUploader->waitingForPassword() || mUploader->pausedForCapture()) return;
    endChain(false, Stage::Upload, mUploader->statusText(), whenNotStarted());
}

CaptureSessionsPanel::Then CaptureSessionsPanel::whenNotStarted() const
{
    // Another R2 operation ends by itself; a missing key or password stays missing for every session.
    return R2UploadDialog::networkBusyReason(this).isEmpty() ? Then::StopAll : Then::Again;
}

bool CaptureSessionsPanel::canSelect(const Session& s) const
{
    // Issue #23 7803651042: an uploaded session can be ticked too, to be deleted.
    return s.key != mCapturingKey && !CaptureNaming::renamePending(s.folder);
}
bool CaptureSessionsPanel::canUpload(const Session& s) const { return canSelect(s) && s.upload != Session::Upload::Done; }

bool CaptureSessionsPanel::hidden(const Session& s) const
{
    // savvycan-cap#7: Hide FAIL rows. The session being checked or uploaded, and those an Upload
    // Selected still has to upload, stay shown.
    return mHideFailed && mHideFailed->isChecked() && s.check == Session::Check::Fail && s.key != mChainKey &&
           s.key != mFileKey && !(mBatch.on && (mBatch.current == s.key || mBatch.waiting.contains(s.key)));
}

QStringList CaptureSessionsPanel::selectable(bool failed) const
{
    QStringList keys;
    for (const auto& s : mSessions)
        if (canUpload(s) && !hidden(s) && (s.check == Session::Check::Fail) == failed) keys << s.key;
    return keys;
}

bool CaptureSessionsPanel::selected(const QString& folder) const { return mSelected.contains(keyOf(folder)); }

void CaptureSessionsPanel::setSelected(const QString& folder, bool on)
{
    const Session* s = find(keyOf(folder));
    if (!s || mBatch.on) return;
    if (on && canSelect(*s) && !hidden(*s)) mSelected.insert(s->key);
    else mSelected.remove(s->key);
    updateRows();
}

void CaptureSessionsPanel::selectAll()
{
    if (mBatch.on) return;
    const QStringList keys = selectable();
    const QSet<QString> all(keys.begin(), keys.end());
    mSelected = mSelected.contains(all) ? QSet<QString>() : mSelected + all;
    updateRows();
}

void CaptureSessionsPanel::selectFailed()
{
    if (mBatch.on) return;
    const QStringList keys = selectable(true);
    mSelected += QSet<QString>(keys.begin(), keys.end());
    updateRows();
}

void CaptureSessionsPanel::uploadSelected()
{
    if (mBatch.on) return;
    QStringList keys;
    for (const auto& s : mSessions)
        if (mSelected.contains(s.key) && canUpload(s) && !hidden(s) && s.key != mChainKey) keys << s.key; // review L6
    if (keys.isEmpty()) return;
    mBatch = {};
    mBatch.waiting = keys;
    mBatch.total = int(keys.size());
    mBatch.on = true;
    mBatchTimer.start();
    continueUploads();
    updateRows();
}

void CaptureSessionsPanel::stopUploads()
{
    if (!mBatch.on || mBatch.stopping) return;
    mBatch.stopping = true;
    mBatch.left += int(mBatch.waiting.size());
    mBatch.waiting.clear();
    continueUploads();
}

void CaptureSessionsPanel::continueUploads()
{
    // Any refusal here passes (a capture, another check or upload): the timer asks again.
    if (mBatch.on && mBatch.current.isEmpty()) {
        while (!mBatch.waiting.isEmpty()) {
            const Session* s = find(mBatch.waiting.first());
            if (!s) --mBatch.total; // deleted meanwhile
            else if (s->upload == Session::Upload::Done) ++mBatch.uploaded; // by its own button
            else break;
            mBatch.waiting.removeFirst();
        }
        if (mBatch.waiting.isEmpty()) {
            mBatch.on = false;
            mBatchTimer.stop();
            updateRows(); // the boxes can be ticked again
        } else if (!mCaptureBusy && !mFileCancel && mChainKey.isEmpty() && R2UploadDialog::networkBusyReason(this).isEmpty() &&
                   // The check after Stop first: its PASS or FAIL is what the operator waits for. A session
                   // that never becomes final has no check, so this does not wait for it without end.
                   !(mCheckWanted && mIdleSince.isValid() && mIdleSince.elapsed() < 30000)) {
            mBatch.current = mBatch.waiting.takeFirst();
            if (!upload(find(mBatch.current)->folder)) {
                mBatch.waiting.prepend(mBatch.current);
                mBatch.current.clear();
            }
        }
    }
    renderUploads();
}

QString CaptureSessionsPanel::uploadSelectedText() const
{
    QStringList parts;
    if (mBatch.on) {
        if (mBatch.stopping) return tr("Stopping after the session being uploaded.");
        parts << tr("%1 of %2 uploaded").arg(mBatch.uploaded).arg(mBatch.total);
        if (mCaptureBusy) parts << tr("waiting for the capture to stop");
    } else {
        if (!mBatch.total) return {};
        parts << (mBatch.left ? tr("Stopped: %1 of %2 uploaded") : tr("Done: %1 of %2 uploaded")).arg(mBatch.uploaded).arg(mBatch.total);
    }
    if (mBatch.failed) parts << tr("%1 failed (see its row)").arg(mBatch.failed);
    QString text = parts.join(QStringLiteral(", "));
    if (!mBatch.reason.isEmpty()) text += QStringLiteral(". ") + mBatch.reason;
    return text;
}

void CaptureSessionsPanel::renderUploads()
{
    const QStringList keys = selectable();
    mSelectAll->setText(!keys.isEmpty() && mSelected.contains(QSet<QString>(keys.begin(), keys.end())) ? tr("Select None") : tr("Select All"));
    mSelectAll->setEnabled(!mBatch.on && (!keys.isEmpty() || !mSelected.isEmpty()));
    mSelectFailed->setEnabled(!mBatch.on && !selectable(true).isEmpty());
    int uploadable = 0; // issue #23 7803651042: the ticked uploaded ones are for Delete Selected
    for (const auto& s : std::as_const(mSessions)) uploadable += mSelected.contains(s.key) && canUpload(s);
    mUploadSelected->setText(mBatch.on ? tr("Stop Upload") : tr("Upload Selected (%1)").arg(uploadable));
    mUploadSelected->setEnabled(mBatch.on ? !mBatch.stopping : uploadable > 0);
    mDeleteSelected->setEnabled(!mBatch.on && !mSelected.isEmpty()); // not while the ticked ones are uploaded
    mUploadSelectedText->setText(uploadSelectedText());
}

QWidget* CaptureSessionsPanel::launcher(QWidget* parent)
{
    auto* row = new QWidget(parent);
    row->setObjectName(QStringLiteral("captureResultRow"));
    auto* layout = new QHBoxLayout(row);
    layout->setContentsMargins(0, 0, 0, 0);
    auto* open = new QPushButton(tr("Capture Result…"), row);
    open->setObjectName(QStringLiteral("btnCaptureResult"));
    connect(open, &QPushButton::clicked, this, &CaptureSessionsPanel::openWindow);
    mLatest = new QLabel(row);
    mLatest->setObjectName(QStringLiteral("lblCaptureResultLatest"));
    mLatest->setTextFormat(Qt::PlainText);
    mLatest->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred); // one line: cut off, whole in the tool tip
    layout->addWidget(open);
    layout->addWidget(mLatest, 1);
    renderLatest();
    return row;
}

void CaptureSessionsPanel::openWindow()
{
    const bool opening = !isVisible();
    if (isMinimized()) showNormal();
    else show();
    raise();
    activateWindow();
    if (opening) mTable->scrollToBottom(); // the latest session
}

QString CaptureSessionsPanel::latestText() const
{
    if (mSessions.isEmpty()) return tr("No captures yet");
    const Session& s = mSessions.last();
    const QString what = s.key == mCapturingKey ? tr("capturing")
                                                : cellText(s.folder, CheckColumn).replace(QLatin1Char('\n'), QStringLiteral(": "));
    return tr("Latest: %1  %2").arg(s.startedUtc.toLocalTime().toString(QStringLiteral("MM-dd HH:mm:ss")), what);
}

void CaptureSessionsPanel::renderLatest()
{
    if (!mLatest) return;
    const QString text = latestText();
    if (mLatest->text() == text) return;
    mLatest->setText(text);
    mLatest->setToolTip(text);
    const QTableWidgetItem* check = mSessions.isEmpty() ? nullptr : mTable->item(int(mSessions.size()) - 1, CheckColumn);
    const bool red = check && check->foreground().color() == kErrorColor && check->foreground().style() != Qt::NoBrush;
    mLatest->setStyleSheet(red ? QStringLiteral("color: %1; font-weight: bold;").arg(kErrorColor.name()) : QString());
}

void CaptureSessionsPanel::endChain(bool ok, Stage stage, const QString& error, Then then)
{
    const QString folder = mChainFolder, key = mChainKey;
    mChainFolder.clear();
    mChainKey.clear();
    mChainWaits = false;
    if (mUploader) {
        mUploader->disconnect(this);
        mUploader->deleteLater(); // not running: its thread ends at once
        mUploader = nullptr;
    }
    if (ok) mErrors.remove(key);
    else if (stage != Stage::None) setError(key, stage, error);
    if (mBatch.on && key == mBatch.current) { // the timer starts the next one
        mBatch.current.clear();
        if (ok) ++mBatch.uploaded;
        else if (then == Then::Next) ++mBatch.failed;
        else if (then == Then::Again && !mBatch.stopping) mBatch.waiting.prepend(key);
        else {
            mBatch.left += 1 + int(mBatch.waiting.size());
            mBatch.waiting.clear();
            if (then == Then::StopAll) mBatch.reason = error;
        }
    }
    if (ok) mSelected.remove(key); // done: Upload Selected has no more to do with it (it can be ticked again to delete it)
    refresh();
    emit uploadFinished(folder, ok);
}

QString CaptureSessionsPanel::deleteRefusal(const QString& key) const
{
    if (key == mCapturingKey || CaptureNaming::renamePending(key)) return tr("This session is being captured: it cannot be deleted.");
    if (key == mChainKey) return tr("This session is being uploaded: it cannot be deleted.");
    if (key == mFileKey) return tr("This session is being checked: delete it when the check has finished.");
    if (const R2UploadDialog* active = R2UploadDialog::activeDialog())
        if (const Session* s = find(key); s && belongsTo(active->zipPath(), s->folder))
            return tr("This session's ZIP is being uploaded: it cannot be deleted.");
    return {};
}

bool CaptureSessionsPanel::ask(const QString& question)
{
    if (answerForTest) return answerForTest(question);
    return QMessageBox::question(this, tr("Delete capture session"), question, QMessageBox::Yes | QMessageBox::No,
                                 QMessageBox::No) == QMessageBox::Yes;
}

bool CaptureSessionsPanel::deleteSession(const QString& folder)
{
    const QString key = keyOf(folder);
    const Session* found = find(key);
    if (!found) return false;
    const Session s = *found; // refresh() replaces the list
    const auto refused = [this, &key] {
        const QString why = deleteRefusal(key);
        if (why.isEmpty()) return false;
        setError(key, Stage::Delete, why);
        updateRows();
        return true;
    };
    if (refused()) return false;
    const QString when = s.startedUtc.toLocalTime().toString(QStringLiteral("MM-dd HH:mm:ss"));
    QString question = tr("Delete the capture session of %1?\n\nIts folder, ZIP and upload record are deleted from this PC. "
                          "Files already on R2 are not deleted.").arg(when);
    // Issue #18 7586310248 (audit): what the folder holds besides the session's files is in no
    // session ZIP (and so not on R2 by Upload); the question names it, as it is deleted too.
    if (const QStringList extra = notPacked(s.folder); !extra.isEmpty()) {
        QStringList shown = extra.mid(0, 10);
        if (extra.size() > shown.size()) shown << tr("and %n more", nullptr, int(extra.size() - shown.size()));
        question += QStringLiteral("\n\n") + tr("These files in the folder are in no session ZIP and are deleted too:") +
                    QStringLiteral("\n") + shown.join(QLatin1Char('\n'));
    }
    // Issue #19 item 8: kept beside it, and so named: Upload to R2 > Folder's ZIP of this folder.
    if (const QStringList kept = keptBeside(s.folder); !kept.isEmpty()) {
        QStringList names;
        for (const QString& file : kept) names << QFileInfo(file).fileName();
        question += QStringLiteral("\n\n") + tr("Kept: not made by this session's Upload (Upload to R2 > Folder):") +
                    QStringLiteral("\n") + names.join(QLatin1Char('\n'));
    }
    if (!ask(question))
        return false;
    if (refused()) return false; // a capture or an upload may have started while the question was open
    QString why;
    const bool ok = removeSession(s.folder, &why);
    if (ok) mErrors.remove(key);
    else setError(key, Stage::Delete, why);
    refresh();
    return ok;
}

QList<QDate> CaptureSessionsPanel::days() const
{
    QList<QDate> out;
    for (const auto& s : mSessions)
        if (const QDate day = s.startedUtc.toLocalTime().date(); !out.contains(day)) out << day;
    std::sort(out.begin(), out.end());
    return out;
}

void CaptureSessionsPanel::selectDay(const QDate& day)
{
    if (mBatch.on) return;
    mSelected.clear();
    for (const auto& s : std::as_const(mSessions))
        if (s.startedUtc.toLocalTime().date() == day && canSelect(s) && !hidden(s)) mSelected.insert(s.key);
    updateRows();
}

int CaptureSessionsPanel::deleteSelected()
{
    if (mBatch.on) return 0; // the ticked sessions are being uploaded
    QList<Session> ticked, now;
    for (const auto& s : std::as_const(mSessions))
        if (mSelected.contains(s.key)) ticked << s;
    for (const auto& s : std::as_const(ticked)) {
        if (const QString why = deleteRefusal(s.key); why.isEmpty()) now << s;
        else setError(s.key, Stage::Delete, why);
    }
    updateRows();
    if (now.isEmpty()) return 0;
    QStringList when, extra;
    for (const auto& s : std::as_const(now)) {
        when << s.startedUtc.toLocalTime().toString(QStringLiteral("yyyy-MM-dd HH:mm:ss"));
        if (!notPacked(s.folder).isEmpty()) extra << when.last();
    }
    const auto list = [this](QStringList lines) {
        const qsizetype all = lines.size();
        lines = lines.mid(0, 20);
        if (all > lines.size()) lines << tr("and %n more", nullptr, int(all - lines.size()));
        return lines.join(QLatin1Char('\n'));
    };
    QString question = tr("Delete these %1 capture sessions?").arg(now.size()) + QStringLiteral("\n\n") + list(when) +
                       QStringLiteral("\n\n") + tr("Their folders, ZIPs and upload records are deleted from this PC. "
                                                    "Files already on R2 are not deleted.");
    if (!extra.isEmpty())
        question += QStringLiteral("\n\n") + tr("These folders also hold files that are in no session ZIP; they are deleted too:") +
                    QStringLiteral("\n") + list(extra);
    if (now.size() < ticked.size())
        question += QStringLiteral("\n\n") + tr("%1 of the ticked sessions cannot be deleted now: their rows say why.")
                                                  .arg(ticked.size() - now.size());
    if (!ask(question)) return 0;
    int deleted = 0;
    for (const auto& s : std::as_const(now)) {
        QString why = deleteRefusal(s.key); // a capture or an upload may have started while the question was open
        if (why.isEmpty() && removeSession(s.folder, &why)) {
            mErrors.remove(s.key);
            ++deleted;
        } else {
            setError(s.key, Stage::Delete, why);
        }
    }
    refresh();
    return deleted;
}

void CaptureSessionsPanel::openCaptureFolder()
{
    const QString folder = CaptureLocation::root();
    QDir().mkpath(folder); // nothing captured on this PC yet
    if (openFolderForTest) openFolderForTest(folder);
    else QDesktopServices::openUrl(QUrl::fromLocalFile(folder));
}
