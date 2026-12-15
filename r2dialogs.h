// BlueV8 issue #2; Claude Code. R2 upload windows:
// - R2SettingsDialog: endpoint/bucket/region/prefix prefilled (a field left empty keeps the saved
//   value); the S3 Access Key ID and Secret Access Key are entered once, as a pair, and kept in the
//   Windows Credential Manager. Test Connection, Save, Clear saved key. The secret is masked and
//   never shown again after saving. Shown in File > BlueV8 Settings (bluev8settingsdialog.h),
//   whose Save calls saveAll().
// - R2UploadDialog: uploads one session ZIP after the operator presses Upload, with total progress,
//   bytes, speed, time left, status, Cancel/resume, Verify by download and Discard unfinished
//   upload. The upload runs on its own thread (r2upload.h). Issue #4 7552123787: File > Upload to
//   R2 opens it for any ZIP, or for a folder that is packed into a ZIP first (Manual below).
#ifndef R2DIALOGS_H
#define R2DIALOGS_H
#include "r2upload.h"
#include <QDialog>
#include <QHash>
#include <QPointer>
#include <atomic>
#include <functional>
#include <memory>
#include <optional>

class QCheckBox;
class QLabel;
class QLineEdit;
class QProgressBar;
class QPushButton;
class QThread;

// Issue #21 7745437398: asks once per PC for the password that decrypts this build's default
// credentials (BuiltInCredentials in r2client.h). Asked when they are first needed: at program
// start, for the AFM logic, and for an R2 upload. Cancel leaves everything else working.
class BuiltInUnlockDialog : public QDialog
{
    Q_OBJECT
public:
    // Shows it (no nested event loop; one at a time) and calls done with the result.
    static void request(QWidget* parent, std::function<void(bool unlocked)> done);

private:
    explicit BuiltInUnlockDialog(QWidget* parent);
    void tryUnlock();
    static QPointer<BuiltInUnlockDialog> sOpen;
    QLineEdit* mPassword;
    QLabel* mStatus;
    QPushButton* mUnlock;
    QList<std::function<void(bool)>> mDone;
};

class R2SettingsDialog : public QDialog
{
    Q_OBJECT
public:
    explicit R2SettingsDialog(QWidget* parent = nullptr);
    ~R2SettingsDialog() override;
    // Save button. Issue #4 7552123787: each typed field on its own: usable ones are saved, one that is
    // not keeps the value in use and does not stop the others; false (status says what) when any was not.
    bool saveAll();
    void testConnection(); // one R2 operation at a time, never while a capture is busy (see R2UploadDialog)
    void clearKey();
    void cancelForCapture(); // a capture starts: a running connection test stops
    QString statusText() const;

signals:
    void connectionTested(bool ok, const QString& message);
    void saved();

private:
    R2::Settings currentSettings() const;
    void refreshKeyState();
    // Issue #4 7552123787: what is wrong with each typed field, in red beside it, while typing.
    void showProblems();
    QString keyPairProblem(bool forSecret) const;
    QHash<QLineEdit*, QLabel*> mProblems;
    QLineEdit *mEndpoint = nullptr, *mBucket = nullptr, *mRegion = nullptr, *mPrefix = nullptr, *mKeyId = nullptr,
              *mSecret = nullptr;
    QCheckBox* mShowSecret;
    QLabel *mKeyState, *mStatus;
    QPushButton *mTest, *mSave, *mClear;
    QPointer<R2::Uploader> mTester;
    bool mTestCanceledForCapture = false;
};

class R2UploadDialog : public QDialog
{
    Q_OBJECT
public:
    // sessionId is recorded on the R2 object (x-amz-meta-session); the object has the ZIP's name.
    // A session ZIP (Capture Sessions): finalZipCheck applies.
    R2UploadDialog(const QString& zipPath, const QString& sessionId, QWidget* parent = nullptr);
    // Issue #4 7552123787, File > Upload to R2. Zip: any ZIP, uploaded as it is (finalZipCheck does
    // not apply: no session manifest, SHA-256 list or check result needed). Folder: when Upload is
    // pressed the folder is packed into a plain ZIP next to it (SessionZip::packFolder; the ZIP is
    // kept, like a session ZIP), then that ZIP is uploaded. Either way the rest is the same: the
    // SHA-256 is computed here, resume, the check on R2, no overwrite, capture first, one at a time.
    enum class Manual { Zip, Folder };
    R2UploadDialog(Manual kind, const QString& path, QWidget* parent = nullptr);
    ~R2UploadDialog() override;

    void startUpload();
    void cancelUpload();
    // Issue #2 audit, capture first. While a capture is being checked, started, running or
    // stopped, no upload window sends anything: a running upload is paused (confirmed parts are
    // kept) and resumes after Stop only if the operator started it and has not canceled since,
    // with the saved key (never by asking). Called by the main window; Start is never delayed.
    static void setCaptureBusy(bool busy);
    static bool captureBusy();
    // One network operation at a time across every upload window.
    static R2UploadDialog* activeDialog();
    // Why a new R2 network operation (upload, verify, discard, connection test) may not start now,
    // empty when it may: a capture, another window's operation, a connection test, or an upload
    // thread still ending a slow step after its window closed or its settings changed.
    static QString networkBusyReason(const QObject* asking);
    static int retiringThreads();
    static void retireThreadForTest(QThread* thread); // test seam: let go of a thread as a closing window does
    bool pausedForCapture() const { return mPausedForCapture; }
    // "R2 Settings…" opens File > BlueV8 Settings; set by the application.
    static std::function<void(QWidget* parent)> openSettings;
    // Only finished session ZIPs are uploaded; set by the application (SessionZip::isFinalZip).
    static std::function<bool(const QString& zipPath, QString* why)> finalZipCheck;
    void verifyByDownload();
    void discardUnfinished();
    bool running() const { return mRunning; }
    bool waitingForPassword() const { return mAsksPassword; } // not running yet: goes on, or not, once it is answered
    bool packing() const { return bool(mPackCancel); } // a folder is being packed (the upload's first step)
    QString zipPath() const { return mZipPath; } // a folder's ZIP once it is packed; empty before
    QString statusText() const;
    const R2::Uploader::Result& lastResult() const { return mResult; }

    // Test seams: options for the uploader, and the answer to yes/no questions (stop on close, discard).
    static std::function<R2::Uploader::Options()> optionsForTest;
    std::function<bool(const QString& question)> confirmForTest;
    // Issue #19 round 2 (P2-6): the owner (the Capture sessions panel) continues a paused upload itself
    // after the capture, checking first that the ZIP still holds the session files: the window then
    // emits resumeWanted instead of sending its ZIP again on its own.
    void setOwnerResumes(bool on) { mOwnerResumes = on; }

signals:
    // Issue #4 7538044052: the uploader's progress, for the Capture Sessions row (capturesessionspanel.h).
    void progressChanged(const R2::Uploader::Progress& progress);
    void uploadFinished(const R2::Uploader::Result& result);
    void operationFinished(bool ok, const QString& message);
    void resumeWanted(); // the capture has stopped (setOwnerResumes)
    void passwordAnswered(); // waitingForPassword() is over: running() now, or statusText() says why not

protected:
    void closeEvent(QCloseEvent* event) override;
    void reject() override;

private:
    bool ensureUploader(const R2::Credentials& credentials); // false (status set) when it cannot run now
    std::optional<R2::Credentials> credentialsOrAsk();
    bool unlockFirst(void (R2UploadDialog::*again)()); // true: the password is asked, then again() runs
    void showProgress(const R2::Uploader::Progress& p);
    void finished(const R2::Uploader::Result& result);
    void refreshButtons();
    void setStatus(const QString& text, bool error = false);
    bool confirm(const QString& question);
    void loadRecord();
    bool beginOperation();
    void operationEnded();
    void markRunning(bool upload);
    void pauseForCapture();
    void resumeAfterCapture();
    bool needsPacking() const { return !mFolder.isEmpty() && mZipPath.isEmpty(); }
    void startPacking();
    void packed(bool ok, bool canceled, const QString& zipPath, const QString& error);
    QString displayName() const;
    QLabel* mNote;

    QString mZipPath, mSessionId;
    bool mManual = false;  // File > Upload to R2 (Manual): finalZipCheck does not apply
    bool mOwnerResumes = false;
    bool mAsksPassword = false;
    QString mFolder;       // Manual::Folder: packed into mZipPath when Upload is first pressed
    std::shared_ptr<std::atomic_bool> mPackCancel; // set while the folder is being packed
    bool mNetwork = false; // BlueV8Load was told of this window's network operation
    QLabel *mFile, *mDestination, *mPhase, *mBytes, *mSpeed, *mStatus;
    QProgressBar* mBar;
    QPushButton *mUpload, *mCancel, *mVerify, *mDiscard, *mSettings, *mClose;
    QThread* mThread = nullptr;
    R2::Uploader* mUploader = nullptr; // lives on mThread
    R2::Settings mUploaderSettings;
    bool mRunning = false;
    bool mUploading = false;        // the running operation is an upload (not verify/discard)
    bool mPausedForCapture = false; // canceled by a capture; resumes after it
    R2::Uploader::Result mResult;
};
#endif
