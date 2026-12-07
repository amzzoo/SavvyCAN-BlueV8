// BlueV8 issue #2; Claude Code. See acceptancepanel.h.
#include "acceptancepanel.h"
#include "connections/capturelocation.h"
#include <QApplication>
#include <QClipboard>
#include <QDesktopServices>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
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
    layout->addWidget(mSummary, 1);
    layout->addWidget(mDetailsButton);
    layout->addWidget(mAgain);
    connect(mDetailsButton, &QPushButton::clicked, this, &AcceptancePanel::showDetails);
    connect(mAgain, &QPushButton::clicked, this, &AcceptancePanel::chooseFolder);
}

AcceptancePanel::~AcceptancePanel()
{
    if (mCancel) mCancel->store(true); // the worker owns its own copy of the flag and result
}

QString AcceptancePanel::headline() const { return mSummary->text(); }

void AcceptancePanel::observe(const CANConnection::CaptureControlState& info)
{
    mCaptureBusy = info.active || info.startInFlight || info.stopInFlight || info.stopPending || info.releaseUnknown;
    mAgain->setEnabled(!mCaptureBusy);
    if (mCaptureBusy) {
        // A new capture has the disk to itself: stop any check of an earlier session.
        if (mCancel) mCancel->store(true);
        return;
    }
    if (info.directory.isEmpty() || info.directory == mAutoChecked) return;
    if (!info.deviceReleased || !info.diagnosticsComplete || !info.namingComplete || info.namingPending) return;
    mAutoChecked = info.directory;
    checkFolder(info.directory);
}

void AcceptancePanel::checkFolder(const QString& folder)
{
    if (folder.isEmpty() || mCaptureBusy) return;
    if (mCancel) { mPendingFolder = folder; mCancel->store(true); return; }
    auto cancel = std::make_shared<std::atomic_bool>(false);
    mCancel = cancel;
    mDetailsButton->setEnabled(false);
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
        mSummary->setText(tr("Session check stopped (a capture started or another folder was chosen); nothing concluded."));
        return;
    }
    mReport = report;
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
