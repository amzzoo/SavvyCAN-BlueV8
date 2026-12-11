// BlueV8 issue #4 7538044052; Claude Code. Capture Result (issue #15; titled Capture Sessions until
// #4 7552123787, which also moved it to the left above Send Logic, then Capture Status): one row
// per capture session folder under the capture root, rebuilt from disk (so the list comes back
// after a restart), with its Check, ZIP and upload state and the error of a failed stage. Upload runs Check -> ZIP -> Upload
// with the existing modules: the session check (sessionacceptance.h), the verified ZIP via
// .zip.partial (sessionzip.h) and the R2 upload with its .r2upload.json resume record (r2dialogs.h,
// r2upload.h). Delete removes the session's local folder, ZIP and upload record after a
// confirmation; nothing on R2 is deleted. It also keeps the duties of the former Session Check
// panel (issue #2): the check once after each Stop, and no file work while a capture is live.
#ifndef CAPTURESESSIONSPANEL_H
#define CAPTURESESSIONSPANEL_H
#include "connections/canconnection.h"
#include "r2upload.h"
#include "sessionacceptance.h"
#include "sessionzip.h"
#include <QDateTime>
#include <QHash>
#include <QPointer>
#include <QTimer>
#include <QWidget>
#include <atomic>
#include <functional>
#include <memory>

class QPushButton;
class QTableWidget;
class R2UploadDialog;

class CaptureSessionsPanel : public QWidget
{
    Q_OBJECT
public:
    enum Column { DateTimeColumn, CheckColumn, ZipColumn, UploadColumn, ActionColumn };

    explicit CaptureSessionsPanel(QWidget* parent = nullptr);
    ~CaptureSessionsPanel() override;

    // ---- Main window entry points (as the former AcceptancePanel).
    // Called with the capture state on every UI tick. Checks each session once after it has fully
    // ended (device released, diagnostics and naming done); the automatic TRC check runs only when
    // checkSession (a Trace-off AFM live session is never checked). The busy state always applies.
    void observe(const CANConnection::CaptureControlState& info, bool checkSession = true);
    // Live work the capture state does not show yet (AFM starting or running, the pre-Start check):
    // while set, checks and ZIPs are canceled and none may start.
    void setLiveBusy(bool busy);
    // A send session has ended and written its records: its folder is checked at the next observe()
    // that finds the capture ended.
    void sessionRecorded(const QString& folder);
    bool captureBusy() const { return mCaptureBusy; }

    // ---- The list.
    void refresh(); // reads the capture root(s) again
    QStringList sessions() const; // session folders in row order (oldest first)
    QString cellText(const QString& folder, Column column) const; // Action: button texts joined by " / "
    QPushButton* uploadButton(const QString& folder) const;
    QPushButton* deleteButton(const QString& folder) const;
    QString error(const QString& folder) const; // the error shown in the row, empty when none

    // The check alone (after Stop). false when refused (capture, or other file work running).
    bool checkFolder(const QString& folder);
    // Upload / Resume Upload: Check -> ZIP -> Upload. false when refused at once.
    bool upload(const QString& folder);
    // Asks first; false when refused, not confirmed, or not fully deleted (the row says why).
    bool deleteSession(const QString& folder);

    bool checking() const;                 // a check runs, alone or as the first stage of an Upload
    bool working() const;                  // a check, ZIP or Upload of this panel is under way
    const Acceptance::Report& report() const { return mReport; } // the last check completed
    const SessionZip::Result& zipResult() const { return mZip; } // the last ZIP made or reused
    R2UploadDialog* uploadDialog() const; // the upload window of the running Upload (never shown)

    // Test seam: the answer to the Delete question (as AfmSimPanel::answerForTest).
    static inline std::function<bool(const QString& question)> answerForTest;

signals:
    void checked(const QString& folder);               // a check has completed (not canceled)
    void uploadFinished(const QString& folder, bool ok); // an Upload ended: uploaded, or stopped at a stage

private:
    enum class Stage { None, Check, Zip, Upload, Delete };
    struct Session {
        QString folder, key;
        QDateTime startedUtc;
        enum class Check { None, Pass, Fail } check = Check::None;
        QString checkProblems; // the failed items of acceptance.json
        QString zipPath;       // the ZIP this row stands for, empty when none
        bool zipDone = false;  // a finished .zip (never a .partial)
        enum class Upload { None, Partial, Done } upload = Upload::None;
        int uploadedPermille = 0;
    };
    struct RowError { Stage stage = Stage::None; QString text; };
    struct WorkProgress {
        std::atomic_int step{0}; // 1 checking, 2 verifying the check, 3 verifying a ZIP, 4 packing
        std::atomic<qint64> done{0}, total{0};
    };

    QStringList roots() const;
    const Session* find(const QString& key) const;
    void rebuild();
    void renderRow(int row);
    void updateRows();
    void applyBusy();
    void setError(const QString& key, Stage stage, const QString& text);
    bool ask(const QString& question);
    QString deleteRefusal(const QString& key) const;
    void startFileWork(const QString& folder, bool chain, const QStringList& resumable, const QStringList& others);
    struct WorkResult;
    static WorkResult runFileWork(const QString& folder, bool chain, const QStringList& resumable, const QStringList& others,
                                  WorkProgress& progress, const std::atomic_bool* cancel);
    void fileWorkFinished(const QString& folder, bool chain, const WorkResult& result);
    void startUploadStage(const QString& folder, const QString& zipPath);
    void startChainWork(); // mChainFolder: check, reuse the ZIP that still holds its files or pack, upload
    void continueWaitingChain();
    void uploadStageFinished(const R2::Uploader::Result& result);
    void pollUploader();
    void endChain(bool ok, Stage stage = Stage::None, const QString& error = {});

    QTableWidget* mTable = nullptr;
    QList<Session> mSessions;
    QHash<QString, RowError> mErrors;  // by folder key
    QString mSeenRoot;                 // root of the last session observed (the one in use)
    QString mLastDirectory;
    QString mCapturingKey;             // the session being captured: never deleted
    bool mCaptureBusy = false, mLiveBusy = false, mStateBusy = false;

    // File work (a check, or the Check and ZIP stages of an Upload): one at a time, off the GUI thread.
    QString mFileKey;
    std::shared_ptr<std::atomic_bool> mFileCancel;
    std::shared_ptr<WorkProgress> mFileProgress;
    QTimer mTicker;

    // The Upload in progress (any stage) and its upload window, which is never shown.
    QString mChainFolder, mChainKey;
    QPointer<R2UploadDialog> mUploader;
    bool mChainWaits = false; // the chain's upload paused for a capture: startChainWork after it
    int mUploadPermille = 0;

    Acceptance::Report mReport;
    SessionZip::Result mZip;
    QString mAutoChecked;   // last session folder checked automatically
    QString mRecorded;      // send session folder waiting for its check (sessionRecorded)
};
#endif
