// BlueV8 issue #4 7538044052; Claude Code. Capture Result (issue #15; titled Capture Sessions until
// #4 7552123787, which also moved it to the left above Send Logic, then Capture Status): one row
// per capture session folder under the capture root, rebuilt from disk (so the list comes back
// after a restart), with its Check, ZIP and upload state and the error of a failed stage. Upload runs Check -> ZIP -> Upload
// with the existing modules: the session check (sessionacceptance.h), the verified ZIP via
// .zip.partial (sessionzip.h) and the R2 upload with its .r2upload.json resume record (r2dialogs.h,
// r2upload.h). Delete removes the session's local folder, ZIP and upload record after a
// confirmation; nothing on R2 is deleted. It also keeps the duties of the former Session Check
// panel (issue #2): the check once after each Stop, and no file work while a capture is live.
// Issue #22 7783328597: a window of its own, opened by the button of launcher(), which the main
// window shows in its place with the latest session's check beside it.
#ifndef CAPTURESESSIONSPANEL_H
#define CAPTURESESSIONSPANEL_H
#include "connections/canconnection.h"
#include "r2upload.h"
#include "sessionacceptance.h"
#include "sessionzip.h"
#include <QDateTime>
#include <QElapsedTimer>
#include <QHash>
#include <QPointer>
#include <QSet>
#include <QTimer>
#include <QWidget>
#include <atomic>
#include <functional>
#include <memory>

class QAction;
class QCheckBox;
class QLabel;
class QMenu;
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
    // Issue #22 7783328597: sessions are ticked in their Date / time cell; one uploaded or being
    // captured has no box. Select All ticks every session not uploaded yet whose check is not FAIL,
    // or, all ticked, unticks them. savvycan-cap#7: a FAIL session is uploaded too (its ZIP holds the
    // check with its problems, for finding the fault); Select FAIL ticks every one not uploaded yet,
    // and Hide FAIL rows hides them (a hidden row is not ticked).
    bool selected(const QString& folder) const;
    void setSelected(const QString& folder, bool on);
    void selectAll();
    void selectFailed();
    QPushButton* selectAllButton() const { return mSelectAll; }
    QPushButton* selectFailedButton() const { return mSelectFailed; }
    QCheckBox* hideFailedBox() const { return mHideFailed; }
    // Issue #23 7803651042: the menus Select (a day's sessions), Delete (Delete Selected) and Upload to
    // R2, and the button Open Capture Folder. A ticked session can be uploaded or deleted; Select All
    // and Upload Selected take only those not uploaded yet.
    QList<QDate> days() const;        // the days (local) the sessions were started, oldest first
    void selectDay(const QDate& day); // ticks that day's sessions, and only those
    // Asks once; a session that cannot be deleted now keeps its tick and says why in its row.
    // Returns how many were deleted.
    int deleteSelected();
    QMenu* uploadMenu() const { return mUploadMenu; } // the main window's File > Upload to R2 actions
    void openCaptureFolder();
    // Issue #22 7781783595, the Upload Selected button: the ticked sessions, oldest first, one after the
    // other, each as its own Upload does it. One that fails keeps its error in its row and the next
    // goes on. It waits during a capture and continues after Stop.
    void uploadSelected();
    // The session being uploaded is finished; the ones after it are not started.
    void stopUploads();
    bool uploadingSelected() const { return mBatch.on; }
    QPushButton* uploadSelectedButton() const { return mUploadSelected; }
    QString uploadSelectedText() const; // the line under the buttons: progress, then the result
    // The main window's row: the button that opens this window and the latest session's check.
    QWidget* launcher(QWidget* parent);
    void openWindow();
    QString latestText() const; // as launcher() shows it, without colour
    // Asks first; false when refused, not confirmed, or not fully deleted (the row says why).
    bool deleteSession(const QString& folder);

    bool checking() const;                 // a check runs, alone or as the first stage of an Upload
    bool working() const;                  // a check, ZIP or Upload of this panel is under way
    const Acceptance::Report& report() const { return mReport; } // the last check completed
    const SessionZip::Result& zipResult() const { return mZip; } // the last ZIP made or reused
    R2UploadDialog* uploadDialog() const; // the upload window of the running Upload (never shown)

    // Test seam: the answer to the Delete question (as AfmSimPanel::answerForTest).
    static inline std::function<bool(const QString& question)> answerForTest;
    // Test seam: instead of opening the folder in the file manager.
    static inline std::function<void(const QString& folder)> openFolderForTest;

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
    // What an Upload that did not succeed means for Upload Selected: the next session, this one again when
    // it can run (a capture or another R2 operation came first), or the end (it would fail for each).
    enum class Then { Next, Again, StopAll };
    struct Batch {
        bool on = false, stopping = false;
        QStringList waiting; // keys, in upload order
        QString current;     // the key being uploaded, empty between two
        int total = 0, uploaded = 0, failed = 0, left = 0;
        QString reason;      // why it stopped early, empty when it did not
    };
    struct WorkProgress {
        std::atomic_int step{0}; // 1 checking, 2 verifying the check, 3 verifying a ZIP, 4 packing
        std::atomic<qint64> done{0}, total{0};
        std::atomic_bool checkFailed{false}; // savvycan-cap#7: the check went on to the ZIP with problems
    };

    QStringList roots() const;
    const Session* find(const QString& key) const;
    bool canSelect(const Session& s) const; // can be ticked
    bool canUpload(const Session& s) const; // ticked, Upload Selected takes it
    QStringList selectable(bool failed = false) const; // the keys Select All (or Select FAIL) ticks
    bool hidden(const Session& s) const; // savvycan-cap#7: Hide FAIL rows
    void renderLatest();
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
    void endChain(bool ok, Stage stage = Stage::None, const QString& error = {}, Then then = Then::Next);
    Then whenNotStarted() const;
    void continueUploads(); // starts the next session when it may run now
    void renderUploads();

    QTableWidget* mTable = nullptr;
    QPushButton* mSelectAll = nullptr;
    QPushButton* mSelectFailed = nullptr;
    QCheckBox* mHideFailed = nullptr;
    QPushButton* mOpenFolder = nullptr;
    QMenu* mSelectMenu = nullptr;
    QMenu* mUploadMenu = nullptr;
    QAction* mDeleteSelected = nullptr;
    QPushButton* mUploadSelected = nullptr;
    QLabel* mUploadSelectedText = nullptr;
    QPointer<QLabel> mLatest;
    QStringList mRowKeys;    // the sessions the table's rows were made for
    QSet<QString> mSelected; // keys
    bool mRendering = false; // the table is written by renderRow, not ticked by the operator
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

    Batch mBatch;             // Upload Selected: the running one, or the result of the last
    QTimer mBatchTimer;
    bool mCheckWanted = false; // the session just captured still waits for its automatic check
    QElapsedTimer mIdleSince;  // since the last capture ended

    Acceptance::Report mReport;
    SessionZip::Result mZip;
    QString mAutoChecked;   // last session folder checked automatically
    QString mRecorded;      // send session folder waiting for its check (sessionRecorded)
};
#endif
