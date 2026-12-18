// BlueV8 issue #2 (System Load, maintainer-approved 2026-12-07); Claude Code.
// Low-overhead whole-machine load beside the capture controls: CPU, memory and the physical disk
// holding the capture folder. One low-priority sampler thread, every 2 s by default; the GUI and
// health.jsonl read only its latest snapshot (systemloadstate.h). Capture, Reader, send and Stop
// paths never call into it. Thresholds are hints; nothing here measures by writing or reading
// test data, and nothing is logged anywhere but the existing health.jsonl line.
#ifndef SYSTEMLOAD_H
#define SYSTEMLOAD_H
#include "systemloadstate.h"
#include "systemreadiness.h"
#include <QMutex>
#include <QThread>
#include <QTimer>
#include <QWaitCondition>
#include <QWidget>
#include <functional>

class QCheckBox;
class QLabel;

namespace BlueV8Load {
// Pure helpers, public for tests.
// "1 D: E:" -> 1; "_Total" or anything without a leading disk number -> -1.
int diskNumberOfInstance(const QString& pdhInstance);
// Busy percent from two (idle, total) tick pairs; Unknown when nothing elapsed or out of range.
Metric busyPercent(quint64 idle0, quint64 total0, quint64 idle1, quint64 total1);
// Latency for one direction: N/A when no bytes moved that way during the interval.
Metric latencyMs(double secondsPerOperation, double bytesPerSecond);
// The one-line main-window text (rich text) for a snapshot observed at `now`.
struct Capture {
    bool valid = false;            // a PCAN capture's health is available
    qint64 overruns = -1, queueOverruns = -1, displayDropped = -1;
    int queueDepth = -1, queueCapacity = -1;
};
// blinkOn: the battery's value in its highlighted phase, when batteryLow().
QString summaryHtml(const Snapshot& s, bool haveSnapshot, qint64 now, const Capture& capture,
                    bool uploadActive, bool blinkOn = false);
// Issue #22 7783328597: below 20% and not plugged in, by a sample that is not stale.
bool batteryLow(const Snapshot& s, qint64 now);
// Issue #15 item 2: the drive shown for a disk label, C:\ for "C: (PhysicalDisk 0)" (issue #4
// 7552123787 showed C); a volume mounted in a folder shows that folder. health.jsonl keeps the full label.
QString driveShown(const QString& disk);

class Sampler final : public QThread
{
public:
    // generation: the run this sampler publishes for (beginGeneration()); any later run drops its samples.
    explicit Sampler(int intervalMs = 2000, quint64 generation = shared().generation.load());
    ~Sampler() override; // only after the thread has finished
    // Any thread. The epoch is the folder's Shared::folderEpoch; the new disk is sampled at once.
    void setFolder(const QString& folder, quint64 epoch = shared().folderEpoch.load());
    void requestStop();                    // returns at once; the thread ends after its current sample
    // Tests only: called at the start of every sample on the sampler thread (e.g. to make it slow).
    // Copied when the sampler is constructed (GUI thread): the thread only calls its own copy, so
    // a test may reset the hook while an old sampler is still ending (Codex 7489314844).
    static std::function<void()>& testSampleHook();
    static std::function<Readiness::Power()>& testPower(); // instead of the PC's own power status
protected:
    void run() override;
private:
    QMutex mMutex;
    QWaitCondition mWake;
    QString mFolder;
    quint64 mFolderEpoch = 0;
    bool mStop = false, mFolderChanged = false;
    const int mIntervalMs;
    const quint64 mGeneration;
    const std::function<void()> mTestHook;
    const std::function<Readiness::Power()> mTestPower;
};
}

class SystemLoadBar : public QWidget
{
    Q_OBJECT
public:
    explicit SystemLoadBar(QWidget* parent = nullptr, int intervalMs = 2000);
    ~SystemLoadBar() override;
    void setCaptureFolder(const QString& folder);
    QString captureFolder() const { return mFolder; }
    void setCapture(const BlueV8Load::Capture& capture) { mCapture = capture; }
    void setMonitoring(bool on); // saved; off stops the sampler thread entirely
    bool monitoring() const;            // switched on (a sampler runs, or starts once the old one ends)
    bool waitingForOldSampler() const { return mRetiring != nullptr && mWanted && !mSampler; }
    void refresh();
    QString text() const;
    static const char* settingKey() { return "SystemLoad/Enabled"; }
private:
    void startSampler();
    void stopSampler(unsigned long waitMs);
    void oldSamplerFinished(BlueV8Load::Sampler* sampler);
    void orphan(BlueV8Load::Sampler* sampler);
    void render();
    void showText(const QString& html); // the line and, with the explanation, its tool tip
    QCheckBox* mToggle = nullptr;
    QLabel* mText = nullptr;
    QString mExplanation; // the tool tip under the whole line
    QTimer mTimer;
    QTimer mBlink; // runs only while the battery is low
    bool mBlinkOn = false;
    BlueV8Load::Sampler* mSampler = nullptr;
    // A stopped sampler still inside a slow system call. No second thread starts until it ends.
    BlueV8Load::Sampler* mRetiring = nullptr;
    bool mWanted = false;
    QString mFolder;
    BlueV8Load::Capture mCapture;
    BlueV8Load::Snapshot mLast;
    bool mHaveLast = false;
    const int mIntervalMs;
};
#endif
