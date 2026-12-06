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

    // Test seams: no message boxes; record what would have been shown.
    std::function<int(const QString& title, const QString& text, bool question)> messageForTest;
    std::function<QList<Readiness::Item>(const QString& folder)> systemChecksForTest;
    std::function<Readiness::Power()> powerForTest;
    std::function<qint64(const QString& folder)> spaceForTest;
    std::function<bool()> captureActiveForTest;

signals:
    void itemsChanged();
    void monitorAlert(const QString& text);

private:
    template <typename Result, typename Work, typename Done>
    void runInBackground(Work work, Done done);
    void setItems(const QList<Readiness::Item>& items);
    void updateFolder();
    int message(const QString& title, const QString& text, bool question);
    static CANConnection* activeCapture();

    QLabel* mSummary = nullptr;
    QLabel* mFolder = nullptr;
    QPushButton* mRecheck = nullptr;
    QPushButton* mLegacy = nullptr;
    QPointer<QDialog> mDetails;
    QTextBrowser* mDetailsText = nullptr;
    QList<Readiness::Item> mItems;
    int mPending = 0;
    QTimer mMonitor;
    bool mMonitorBusy = false;
    bool mCaptureActive = false;
    Readiness::Level mSpaceAlert = Readiness::Level::Ok;
    Readiness::Level mPowerAlert = Readiness::Level::Ok;
};
#endif
