// BlueV8 issue #2; Claude Code. Main-window session check: after a capture has fully
// stopped, its folder is checked once on a background thread (sessionacceptance.h);
// the result is shown here with a details view, and any earlier session folder can
// be checked on request. Nothing runs while a capture is active.
#ifndef ACCEPTANCEPANEL_H
#define ACCEPTANCEPANEL_H
#include "connections/canconnection.h"
#include "sessionacceptance.h"
#include "sessionzip.h"
#include <QTimer>
#include <QPointer>
#include <QWidget>
#include <atomic>
#include <functional>
#include <memory>

class QDialog;
class R2UploadDialog;
class QLabel;
class QPushButton;
class QTextBrowser;

class AcceptancePanel : public QWidget
{
    Q_OBJECT
public:
    explicit AcceptancePanel(QWidget* parent = nullptr);
    ~AcceptancePanel() override;

    // Called with the capture state on every UI tick. Starts one check per session folder
    // once the session has fully ended (device released, diagnostics and naming done).
    // The session's own busy state always applies (cancels and disables file work); the automatic
    // TRC check runs only when checkSession (a Trace-off AFM live session is never checked).
    void observe(const CANConnection::CaptureControlState& info, bool checkSession = true);
    // Issue #4 audit: any live work the capture state does not show yet (AFM starting or running,
    // the pre-Start check). While set, file checks and ZIPs are canceled and none may start.
    void setLiveBusy(bool busy);
    // Issue #4 7516969432: a send session (TRC recorded since 2026-12-08) has ended and written its records
    // (send-session.jsonl, diagnostics.jsonl). Its folder is checked once at the next observe()
    // that finds the capture ended, so it can be packed like a Trace session.
    void sessionRecorded(const QString& folder);
    bool captureBusy() const { return mCaptureBusy; }
    // true when the check started or was queued; false when refused (capture or ZIP busy).
    bool checkFolder(const QString& folder);
    void chooseFolder();
    void showDetails();
    // Packs the checked session folder into a verified ZIP beside it (sessionzip.h).
    void packZip();

    bool packing() const { return bool(mZipCancel); }
    // Opens the R2 upload window for the verified ZIP (r2dialogs.h); nothing is sent until Upload.
    void uploadZip();
    R2UploadDialog* uploadDialog() const { return mUploadDialog; }
    const SessionZip::Result& zipResult() const { return mZip; }

    bool checking() const { return bool(mCancel); }
    const Acceptance::Report& report() const { return mReport; }
    QString headline() const;

    // Test seam: replaces the folder dialog.
    std::function<QString()> chooseFolderForTest;

signals:
    void checked(const QString& folder);
    void packed(bool ok);

private:
    void finished(const Acceptance::Report& report, bool saved, const QString& saveError);
    void updateDetails();

    QLabel* mSummary = nullptr;
    QPushButton* mDetailsButton = nullptr;
    QPushButton* mAgain = nullptr;
    QPushButton* mZipButton = nullptr;
    QPushButton* mUploadButton = nullptr;
    QPointer<R2UploadDialog> mUploadDialog;
    void updateButtons();
    void zipFinished(const SessionZip::Result& result);
    std::shared_ptr<std::atomic_bool> mZipCancel; // set while packing
    std::shared_ptr<std::atomic<qint64>> mZipDone, mZipTotal;
    QTimer mZipProgress;
    SessionZip::Result mZip;
    QPointer<QDialog> mDetails;
    QTextBrowser* mDetailsText = nullptr;
    Acceptance::Report mReport;
    QString mSaveNote;
    QString mAutoChecked;   // last session folder checked automatically
    QString mRecorded;      // send session folder waiting for its check (sessionRecorded)
    QString mPendingFolder; // asked for while another check was running
    std::shared_ptr<std::atomic_bool> mCancel; // set while a check runs
    bool mCaptureBusy = false;
    bool mLiveBusy = false, mStateBusy = false;
    void applyBusy();
};
#endif
