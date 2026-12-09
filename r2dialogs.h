// BlueV8 issue #2; Claude Code. R2 upload windows:
// - R2SettingsDialog: endpoint/bucket/region/prefix prefilled (a field left empty keeps the saved
//   value); the S3 Access Key ID and Secret Access Key are entered once, as a pair, and kept in the
//   Windows Credential Manager. Test Connection, Save, Clear saved key. The secret is masked and
//   never shown again after saving. Shown in File > BlueV8 Settings (bluev8settingsdialog.h),
//   whose Save calls saveAll().
// - R2UploadDialog: uploads one session ZIP after the operator presses Upload, with total progress,
//   bytes, speed, time left, status, Cancel/resume, Verify by download and Discard unfinished
//   upload. The upload runs on its own thread (r2upload.h).
#ifndef R2DIALOGS_H
#define R2DIALOGS_H
#include "r2upload.h"
#include <QDialog>
#include <QPointer>
#include <functional>
#include <optional>

class QCheckBox;
class QLabel;
class QLineEdit;
class QProgressBar;
class QPushButton;
class QThread;

class R2SettingsDialog : public QDialog
{
    Q_OBJECT
public:
    explicit R2SettingsDialog(QWidget* parent = nullptr);
    ~R2SettingsDialog() override;
    bool saveAll();     // Save button; false (with status text) when nothing usable was saved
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
    QLineEdit *mEndpoint, *mBucket, *mRegion, *mPrefix, *mKeyId, *mSecret;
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
    R2UploadDialog(const QString& zipPath, const QString& sessionId, QWidget* parent = nullptr);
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
    QString zipPath() const { return mZipPath; }
    QString statusText() const;
    const R2::Uploader::Result& lastResult() const { return mResult; }

    // Test seams: options for the uploader, and the answer to yes/no questions (stop on close, discard).
    static std::function<R2::Uploader::Options()> optionsForTest;
    std::function<bool(const QString& question)> confirmForTest;

signals:
    // Issue #4 7538044052: the uploader's progress, for the Capture Sessions row (capturesessionspanel.h).
    void progressChanged(const R2::Uploader::Progress& progress);
    void uploadFinished(const R2::Uploader::Result& result);
    void operationFinished(bool ok, const QString& message);

protected:
    void closeEvent(QCloseEvent* event) override;
    void reject() override;

private:
    bool ensureUploader(const R2::Credentials& credentials); // false (status set) when it cannot run now
    std::optional<R2::Credentials> credentialsOrAsk();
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
    QLabel* mNote;

    QString mZipPath, mSessionId;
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
