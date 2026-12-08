// BlueV8 issue #2; Claude Code. See acceptancepanel.h.
#include "acceptancepanel.h"
#include "connections/capturelocation.h"
#include "r2dialogs.h"
#include <QApplication>
#include <QClipboard>
#include <QDesktopServices>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QTextBrowser>
#include <QThread>
#include <QUrl>
#include <QVBoxLayout>

using Acceptance::Mark;

namespace {
QString markColor(Mark mark)
{
    switch (mark) {
    case Mark::Pass: return QStringLiteral("#1b7f3b");
    case Mark::Fail: return QStringLiteral("#b3261e");
    case Mark::Unknown: return QStringLiteral("#9a6700");
    case Mark::Info: return QStringLiteral("#555555");
    }
    return QStringLiteral("#555555");
}
}

AcceptancePanel::AcceptancePanel(QWidget* parent) : QWidget(parent)
{
    auto* layout = new QHBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    mSummary = new QLabel(tr("Session check: runs after a capture stops."), this);
    mSummary->setObjectName(QStringLiteral("lblSessionCheck"));
    mSummary->setWordWrap(true);
    mSummary->setTextInteractionFlags(Qt::TextSelectableByMouse);
    mDetailsButton = new QPushButton(tr("Check details…"), this);
    mDetailsButton->setObjectName(QStringLiteral("btnSessionCheckDetails"));
    mDetailsButton->setEnabled(false);
    mAgain = new QPushButton(tr("Check a session folder…"), this);
    mAgain->setObjectName(QStringLiteral("btnSessionCheckFolder"));
    mAgain->setToolTip(tr("Check the TRC files of an earlier session. Files are only read."));
    mZipButton = new QPushButton(tr("Pack ZIP"), this);
    mZipButton->setObjectName(QStringLiteral("btnSessionZip"));
    mZipButton->setToolTip(tr("Pack this session's TRC files, records, check result and a SHA-256 list into one "
                              "verified ZIP next to the session folder. The original files are not changed."));
    mZipButton->setEnabled(false);
    layout->addWidget(mSummary, 1);
    layout->addWidget(mDetailsButton);
    layout->addWidget(mZipButton);
    mUploadButton = new QPushButton(tr("Upload to R2…"), this);
    mUploadButton->setObjectName(QStringLiteral("btnSessionUpload"));
    mUploadButton->setToolTip(tr("Upload the verified ZIP to the private R2 bucket. Shows the destination first; "
                                 "nothing is sent until you press Upload."));
    mUploadButton->setEnabled(false);
    layout->addWidget(mUploadButton);
    connect(mUploadButton, &QPushButton::clicked, this, &AcceptancePanel::uploadZip);
    layout->addWidget(mAgain);
    mSummary->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::LinksAccessibleByMouse);
    mSummary->setOpenExternalLinks(true);
    connect(mZipButton, &QPushButton::clicked, this, &AcceptancePanel::packZip);
    mZipProgress.setInterval(250);
    connect(&mZipProgress, &QTimer::timeout, this, [this] {
        if (!mZipDone) return;
        const qint64 total = qMax<qint64>(1, mZipTotal->load());
        mSummary->setText(tr("Packing ZIP… %1% of %2 MiB read")
                              .arg(qMin<qint64>(100, mZipDone->load() * 100 / total))
                              .arg(double(mZipTotal->load()) / (1024.0 * 1024.0), 0, 'f', 1));
    });
    connect(mDetailsButton, &QPushButton::clicked, this, &AcceptancePanel::showDetails);
    connect(mAgain, &QPushButton::clicked, this, &AcceptancePanel::chooseFolder);
}

AcceptancePanel::~AcceptancePanel()
{
    // Workers own their copies of the flags and results; a canceled ZIP leaves no partial file.
    if (mCancel) mCancel->store(true);
    if (mZipCancel) mZipCancel->store(true);
}

void AcceptancePanel::updateButtons()
{
    mAgain->setEnabled(!mCaptureBusy && !mZipCancel);
    mZipButton->setEnabled(!mCaptureBusy && !mCancel && !mZipCancel && !mReport.folder.isEmpty());
    mUploadButton->setEnabled(!mCaptureBusy && !mZipCancel && mZip.ok && QFileInfo::exists(mZip.zipPath));
}

void AcceptancePanel::packZip()
{
    if (mCaptureBusy || mCancel || mZipCancel || mReport.folder.isEmpty()) return;
    const QString folder = mReport.folder;
    auto cancel = std::make_shared<std::atomic_bool>(false);
    auto done = std::make_shared<std::atomic<qint64>>(0), total = std::make_shared<std::atomic<qint64>>(0);
    mZipCancel = cancel; mZipDone = done; mZipTotal = total;
    mZip = {}; // a new ZIP replaces the last one as the one to upload
    updateButtons();
    mSummary->setText(tr("Packing ZIP of %1…").arg(QDir::toNativeSeparators(folder)));
    mZipProgress.start();
    auto result = std::make_shared<SessionZip::Result>();
    // Reads every session file and the whole ZIP again: never on the GUI thread, never during a capture.
    QThread* thread = QThread::create([result, folder, cancel, done, total] {
        *result = SessionZip::pack(folder, [done, total](qint64 d, qint64 t) { done->store(d); total->store(t); }, cancel.get());
    });
    QPointer<AcceptancePanel> self(this);
    connect(thread, &QThread::finished, this, [self, result, cancel] {
        if (!self) return;
        if (self->mZipCancel == cancel) { self->mZipCancel.reset(); self->mZipDone.reset(); self->mZipTotal.reset(); }
        self->zipFinished(*result);
    });
    connect(thread, &QThread::finished, thread, &QObject::deleteLater);
    thread->start(QThread::LowPriority);
}

void AcceptancePanel::zipFinished(const SessionZip::Result& result)
{
    mZipProgress.stop();
    mZip = result;
    updateButtons();
    if (result.ok) {
        const QString folder = QFileInfo(result.zipPath).absolutePath();
        // Only a check made from exactly these bytes is reported as this ZIP's check.
        const bool checkedZip = result.acceptance == QStringLiteral("current");
        const QString check = checkedZip
            ? tr("Session check included and matches the packed files.")
            : tr("<b style='color:%1'>Session check %2 (%3): this ZIP is kept as evidence but is not a checked package.</b>")
                  .arg(markColor(Mark::Unknown), result.acceptance.toHtmlEscaped(), result.acceptanceDetail.toHtmlEscaped());
        mSummary->setText(tr("ZIP ready and verified: %1 (%2 MiB, %3 files + manifest). Original files unchanged. %4 "
                             "<a href=\"%5\">Open folder</a>")
                              .arg(QFileInfo(result.zipPath).fileName().toHtmlEscaped())
                              .arg(double(result.zipBytes) / (1024.0 * 1024.0), 0, 'f', 1)
                              .arg(result.entries.size())
                              .arg(check)
                              .arg(QUrl::fromLocalFile(folder).toString(QUrl::FullyEncoded).toHtmlEscaped()));
        mSummary->setToolTip(QDir::toNativeSeparators(result.zipPath) + QStringLiteral("\n") + result.acceptanceDetail);
    } else {
        mSummary->setText(QStringLiteral("<b style='color:%1'>%2</b>").arg(markColor(Mark::Fail),
            (result.canceled ? tr("ZIP canceled; no ZIP was kept. Original files unchanged.")
                             : tr("ZIP not made: %1. Original files unchanged.").arg(result.error)).toHtmlEscaped()));
    }
    emit packed(result.ok);
}

QString AcceptancePanel::headline() const { return mSummary->text(); }

void AcceptancePanel::setLiveBusy(bool busy)
{
    mLiveBusy = busy;
    applyBusy();
}

void AcceptancePanel::applyBusy()
{
    mCaptureBusy = mLiveBusy || mStateBusy;
    updateButtons();
    if (mCaptureBusy) {
        // A live session has the disk to itself: stop any check or ZIP of an earlier session.
        if (mCancel) mCancel->store(true);
        if (mZipCancel) mZipCancel->store(true);
    }
}

void AcceptancePanel::sessionRecorded(const QString& folder)
{
    mRecorded = folder;
}

void AcceptancePanel::observe(const CANConnection::CaptureControlState& info, bool checkSession)
{
    mStateBusy = info.active || info.startInFlight || info.stopInFlight || info.stopPending || info.releaseUnknown;
    applyBusy();
    if (mCaptureBusy) return;
    const bool ended = info.deviceReleased && info.diagnosticsComplete && info.namingComplete && !info.namingPending;
    if (!mRecorded.isEmpty()) {
        // A send session's folder: checked whatever checkSession says. While the state still
        // shows that same session not fully ended (session.json not final), wait.
        if (info.directory == mRecorded && !ended) return;
        if (checkFolder(mRecorded)) { mAutoChecked = mRecorded; mRecorded.clear(); }
        return;
    }
    if (!checkSession) return;
    if (info.directory.isEmpty() || info.directory == mAutoChecked) return;
    if (!ended) return;
    // Marked only once the check is under way: while an earlier session's canceled ZIP is
    // still winding down the check is refused, and the next tick tries again.
    if (checkFolder(info.directory)) mAutoChecked = info.directory;
}

bool AcceptancePanel::checkFolder(const QString& folder)
{
    if (folder.isEmpty() || mCaptureBusy || mZipCancel) return false;
    if (mCancel) { mPendingFolder = folder; mCancel->store(true); return true; }
    auto cancel = std::make_shared<std::atomic_bool>(false);
    mCancel = cancel;
    mDetailsButton->setEnabled(false);
    updateButtons();
    mSummary->setText(tr("Session check: reading %1…").arg(QDir::toNativeSeparators(folder)));
    struct Result { Acceptance::Report report; bool saved = false; QString error; };
    auto result = std::make_shared<Result>();
    // Reads every TRC volume: never on the GUI thread, never during a capture.
    QThread* thread = QThread::create([result, folder, cancel] {
        result->report = Acceptance::checkSession(folder, cancel.get());
        if (!result->report.trace.canceled) result->saved = Acceptance::save(result->report, &result->error);
    });
    QPointer<AcceptancePanel> self(this);
    connect(thread, &QThread::finished, this, [self, result, cancel] {
        if (!self) return;
        if (self->mCancel == cancel) self->mCancel.reset();
        self->finished(result->report, result->saved, result->error);
    });
    connect(thread, &QThread::finished, thread, &QObject::deleteLater);
    thread->start(QThread::LowPriority);
    return true;
}

void AcceptancePanel::finished(const Acceptance::Report& report, bool saved, const QString& saveError)
{
    if (!mPendingFolder.isEmpty() && !mCaptureBusy) {
        const QString next = mPendingFolder;
        mPendingFolder.clear();
        checkFolder(next);
        return;
    }
    mPendingFolder.clear();
    if (report.trace.canceled) {
        updateButtons();
        mSummary->setText(tr("Session check stopped (a capture started or another folder was chosen); nothing concluded."));
        return;
    }
    // The report first, then the buttons that act on it; a ZIP of another folder is not this
    // report's ZIP and can no longer be uploaded from here.
    mReport = report;
    if (QDir::cleanPath(mZip.folder) != QDir::cleanPath(report.folder)) mZip = {};
    updateButtons();
    mSaveNote = saved ? tr("Result saved as acceptance.json in the session folder; TRC files were only read.")
                      : tr("Result could not be saved (%1); TRC files were only read.").arg(saveError);
    const Mark worst = report.failures() ? Mark::Fail : report.unknowns() ? Mark::Unknown : Mark::Pass;
    mSummary->setText(QStringLiteral("<b style='color:%1'>%2</b>").arg(markColor(worst), report.headline().toHtmlEscaped()));
    mSummary->setToolTip(report.plainText());
    mDetailsButton->setEnabled(true);
    updateDetails();
    emit checked(report.folder);
}

void AcceptancePanel::chooseFolder()
{
    if (mCaptureBusy) return;
    const QString folder = chooseFolderForTest ? chooseFolderForTest()
        : QFileDialog::getExistingDirectory(this, tr("Choose a session folder to check"), CaptureLocation::root());
    if (!folder.isEmpty()) checkFolder(folder);
}

void AcceptancePanel::updateDetails()
{
    if (!mDetails || !mDetailsText) return; // the dialog deletes itself on close
    QString html = QStringLiteral("<p><b>%1</b><br>%2<br>%3</p>")
        .arg(mReport.headline().toHtmlEscaped(), QDir::toNativeSeparators(mReport.folder).toHtmlEscaped(), mSaveNote.toHtmlEscaped());
    html += QStringLiteral("<table cellspacing='0' cellpadding='3'>");
    QString group;
    for (const auto& r : mReport.rows) {
        if (r.group != group) {
            group = r.group;
            html += QStringLiteral("<tr><td colspan='3'><br><b>%1</b></td></tr>").arg(group.toHtmlEscaped());
        }
        html += QStringLiteral("<tr><td style='color:%1'><b>%2</b></td><td>%3</td><td>%4</td></tr>")
            .arg(markColor(r.mark), Acceptance::markText(r.mark), r.title.toHtmlEscaped(), r.detail.toHtmlEscaped());
    }
    html += QStringLiteral("</table><p>%1<br>%2</p>")
        .arg(tr("✓ checked and fine &nbsp; ✗ problem &nbsp; ? not known / needs a look &nbsp; i information"),
             tr("Continuous message numbers do not prove that no frame was lost. The capture's completeness stays UNKNOWN."));
    mDetailsText->setHtml(html);
}

void AcceptancePanel::showDetails()
{
    if (!mDetails) {
        auto* dialog = new QDialog(this);
        dialog->setObjectName(QStringLiteral("dlgSessionCheck"));
        dialog->setWindowTitle(tr("Session check"));
        dialog->setAttribute(Qt::WA_DeleteOnClose);
        dialog->resize(760, 520);
        auto* layout = new QVBoxLayout(dialog);
        mDetailsText = new QTextBrowser(dialog);
        layout->addWidget(mDetailsText);
        auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close, dialog);
        auto* copy = buttons->addButton(tr("Copy"), QDialogButtonBox::ActionRole);
        auto* open = buttons->addButton(tr("Open session folder"), QDialogButtonBox::ActionRole);
        connect(copy, &QPushButton::clicked, this, [this] { QApplication::clipboard()->setText(mReport.plainText()); });
        connect(open, &QPushButton::clicked, this, [this] { QDesktopServices::openUrl(QUrl::fromLocalFile(mReport.folder)); });
        connect(buttons, &QDialogButtonBox::rejected, dialog, &QDialog::close);
        layout->addWidget(buttons);
        mDetails = dialog;
    }
    updateDetails();
    mDetails->show();
    mDetails->raise();
}

void AcceptancePanel::uploadZip()
{
    if (!mZip.ok || mZipCancel) return;
    if (mUploadDialog && mUploadDialog->property("zipPath").toString() != mZip.zipPath && !mUploadDialog->running())
        mUploadDialog->close();
    if (!mUploadDialog) {
        const QString session = mReport.sessionId.isEmpty() ? QFileInfo(mZip.zipPath).completeBaseName() : mReport.sessionId;
        mUploadDialog = new R2UploadDialog(mZip.zipPath, session, window());
        mUploadDialog->setProperty("zipPath", mZip.zipPath);
        mUploadDialog->setAttribute(Qt::WA_DeleteOnClose);
    }
    mUploadDialog->show();
    mUploadDialog->raise();
    mUploadDialog->activateWindow();
}
