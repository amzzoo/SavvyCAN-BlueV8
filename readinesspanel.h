// BlueV8 issue #2; Claude Code. Main-window System Readiness summary, capture folder
// controls, pre-Start check and low-frequency monitoring during a capture.
#ifndef READINESSPANEL_H
#define READINESSPANEL_H
#include "systemreadiness.h"
#include <QPointer>
#include <QTimer>
#include <QWidget>
#include <functional>

class CANConnection;
class QDialog;
class QLabel;
class QPushButton;
class QTextBrowser;

class ReadinessPanel : public QWidget
{
    Q_OBJECT
public:
    explicit ReadinessPanel(QWidget* parent = nullptr);

    // Full check on a background thread; the summary updates when it returns.
    void refresh(bool refreshRuntime = false);
    // Before Start: runs the checks in the background, then calls done(true) only when
    // nothing blocks the capture and the user accepted any warning. done(false) otherwise.
    void checkBeforeStart(CANConnection* connection, std::function<void(bool)> done);

    QList<Readiness::Item> items() const { return mItems; }
    bool checking() const { return mPending > 0; }
    bool monitoring() const { return mMonitorBusy; }
    // Folder/monitor actions, public for the main window and tests.
    void openCaptureFolder();
    void chooseCaptureFolder();
    void showDetails();
    void monitorTick();
    // Issue #2 audit: the capture folder is fixed from the pre-Start check until the session
    // is finalized (Stop done, Trace confirmed closed, files named). Updated every 500 ms.
    bool captureFolderLocked() const;
    void updateFolderLock();
    // The folder checked by the last checkBeforeStart(); the session is created in it.
    QString sessionRoot() const { return mSessionRoot; }

    // Test seams: no message boxes; record what would have been shown.
    std::function<int(const QString& title, const QString& text, bool question)> messageForTest;
    std::function<QList<Readiness::Item>(const QString& folder)> systemChecksForTest;
    std::function<Readiness::Power()> powerForTest;
    std::function<qint64(const QString& folder)> spaceForTest;
    std::function<bool()> captureActiveForTest;
    std::function<bool()> captureBusyForTest;          // starting, running or being finalized
    std::function<QString()> captureDirectoryForTest;  // the running session's folder

signals:
    void itemsChanged();
    // Change... beside the capture folder: File > BlueV8 Settings, Capture (issue #4 7533130257),
    // which changes it with chooseCaptureFolder().
    void captureFolderSettingsRequested();
    void monitorAlert(const QString& text);

private:
    template <typename Result, typename Work, typename Done>
    void runInBackground(Work work, Done done);
    void setItems(const QList<Readiness::Item>& items);
    void updateFolder();
    int message(const QString& title, const QString& text, bool question);
    static CANConnection* activeCapture();
    static bool captureBusy();

    QLabel* mSummary = nullptr;
    QLabel* mFolder = nullptr;
    QPushButton* mRecheck = nullptr;
    QPushButton* mChange = nullptr;
    QPushButton* mLegacy = nullptr;
    QPointer<QDialog> mDetails;
    QTextBrowser* mDetailsText = nullptr;
    QList<Readiness::Item> mItems;
    int mPending = 0;
    QTimer mMonitor;
    bool mMonitorBusy = false;
    bool mCaptureActive = false;
    bool mStartCheckPending = false;
    QString mSessionRoot;
    QTimer mLockTimer;
    Readiness::Level mSpaceAlert = Readiness::Level::Ok;
    Readiness::Level mPowerAlert = Readiness::Level::Ok;
};
#endif
