// BlueV8 issue #2 (System Load, maintainer-approved 2026-12-07); Claude Code.
// Low-overhead whole-machine load beside the capture controls: CPU, memory and the physical disk
// holding the capture folder. One low-priority sampler thread, every 2 s by default; the GUI and
// health.jsonl read only its latest snapshot (systemloadstate.h). Capture, Reader, send and Stop
// paths never call into it. Thresholds are hints; nothing here measures by writing or reading
// test data, and nothing is logged anywhere but the existing health.jsonl line.
#ifndef SYSTEMLOAD_H
#define SYSTEMLOAD_H
#include "systemloadstate.h"
#include <QMutex>
#include <QThread>
#include <QTimer>
#include <QWaitCondition>
#include <QWidget>

class QCheckBox;
class QLabel;

namespace SystemLoad {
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
QString summaryHtml(const Snapshot& s, bool haveSnapshot, qint64 now, const Capture& capture,
                    bool uploadActive);

class Sampler final : public QThread
{
public:
    explicit Sampler(int intervalMs = 2000);
    ~Sampler() override; // only after the thread has finished
    void setFolder(const QString& folder); // any thread; remapped on the next sample
    void requestStop();                    // returns at once; the thread ends after its current sample
protected:
    void run() override;
private:
    QMutex mMutex;
    QWaitCondition mWake;
    QString mFolder;
    bool mStop = false;
    const int mIntervalMs;
};
}

class SystemLoadBar : public QWidget
{
    Q_OBJECT
public:
    explicit SystemLoadBar(QWidget* parent = nullptr, int intervalMs = 2000);
    ~SystemLoadBar() override;
    void setCaptureFolder(const QString& folder);
    void setCapture(const SystemLoad::Capture& capture) { mCapture = capture; }
    void setMonitoring(bool on); // saved; off stops the sampler thread entirely
    bool monitoring() const;
    void refresh();
    QString text() const;
    static const char* settingKey() { return "SystemLoad/Enabled"; }
private:
    void startSampler();
    void stopSampler(unsigned long waitMs);
    QCheckBox* mToggle = nullptr;
    QLabel* mText = nullptr;
    QTimer mTimer;
    SystemLoad::Sampler* mSampler = nullptr;
    QString mFolder;
    SystemLoad::Capture mCapture;
    SystemLoad::Snapshot mLast;
    bool mHaveLast = false;
    const int mIntervalMs;
};
#endif
