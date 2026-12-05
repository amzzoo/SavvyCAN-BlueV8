#ifndef AFMSIMWORKER_H
#define AFMSIMWORKER_H

#include "can_structs.h"

#include <QJSValue>
#include <QMetaType>
#include <QMutex>
#include <QObject>
#include <QStringList>
#include <QVector>
#include <atomic>
#include <deque>
#include <functional>
#include <memory>

class QJSEngine;

// One output the logic produced. Never transmitted to a vehicle: in Shadow mode it is
// only counted; in Bench mode the GUI may send it to a Qt virtualcan bus.
struct AfmSimOutput
{
    quint32 id = 0;
    bool extended = false;
    QByteArray data;
};

struct AfmSimSummary
{
    quint64 inputFrames = 0;  // frames delivered to onFrame
    quint64 inputDropped = 0; // live frames lost because the input queue was full
    quint64 unprocessed = 0;  // frames received but not delivered before Stop or a fault
    quint64 outputs = 0, outputOverflow = 0, ticks = 0;
    QStringList insufficient, notes; // reported by the logic, bounded
    QString fault;                   // empty: the logic did not fail
};

// State shared by the GUI thread and the simulation thread. Everything here is atomic or
// guarded by its own mutex, so the GUI never waits for JavaScript.
class AfmSimShared
{
public:
    static constexpr int MaxNotes = 50, MaxInsufficient = 20;

    explicit AfmSimShared(int inputCapacity) : mCapacity(inputCapacity) {}

    // GUI thread: queue received frames (local echoes are not input); what does not fit
    // is dropped and counted. Returns how many received frames were offered.
    int push(const QVector<CommFrame> &frames);
    QVector<CommFrame> take(int maximum);
    bool hasInput() const;

    // Watchdog, any thread: interrupts the JavaScript call in progress when it has run
    // longer than limitMs. True when it interrupted.
    bool interruptIfOverdue(qint64 limitMs);
    // Any thread: interrupts whatever JavaScript runs now and anything after it.
    void interrupt();
    static qint64 nowMs();

    AfmSimSummary snapshot() const;

    std::atomic<bool> stopping{false};
    std::atomic<quint64> inputFrames{0}, outputs{0}, outputOverflow{0}, ticks{0};

private:
    friend class AfmSimWorker;
    mutable QMutex mInputMutex;
    std::deque<CommFrame> mInput;
    int mCapacity;
    quint64 mDropped = 0;

    QMutex mEngineMutex;
    QJSEngine *mEngine = nullptr;
    std::atomic<qint64> mCallStartedMs{-1};

    mutable QMutex mInfoMutex;
    QStringList mInsufficient, mNotes;
    QString mFault;
};

// Runs one logic script in its own QJSEngine on the simulation thread. The logic gets no
// Qt objects and no extensions: frames in (onFrame/onTick) and one frozen `sim` object out
// (output, flagInsufficient, note). One worker serves one Start..Stop run and is deleted
// on its thread when that thread finishes.
class AfmSimWorker : public QObject
{
    Q_OBJECT
public:
    static constexpr int ChunkFrames = 500;
    static constexpr int MaxOutputsPerCall = 64;
    static constexpr qint64 TickUs = 10000;         // onTick every 10 ms of frame time
    static constexpr qint64 MaxTickGapUs = 1000000; // larger gaps are skipped, not filled

    explicit AfmSimWorker(std::shared_ptr<AfmSimShared> shared);
    ~AfmSimWorker() override;

    // Thread-safe: asks the simulation thread to process newly pushed input.
    void wake();

    // Simulation thread only (queued from the GUI).
    void begin(const QString &script, const QVector<CommFrame> &offline);
    void finish();

signals:
    void outputsReady(const QVector<AfmSimOutput> &outputs);
    void faulted(const QString &error);
    void finished(const AfmSimSummary &summary);

private:
    void process();
    bool runTicks(qint64 timeUs);
    bool deliver(const CommFrame &frame);
    // Runs body (which may run logic code) and collects what the logic produced, under
    // the watchdog. body returns a string to report an exception, undefined otherwise.
    bool guarded(const QString &what, const std::function<QJSValue()> &body);
    QString collect();
    bool fault(const QString &error);
    void flushOutputs();
    void destroyEngine();

    std::shared_ptr<AfmSimShared> mShared;
    QJSEngine *mEngine = nullptr;
    QJSValue mTake, mCall, mOnFrame, mOnTick, mOnStop;
    QVector<CommFrame> mOffline;
    int mOfflineIndex = 0;
    quint64 mDiscarded = 0;
    qint64 mNextTickUs = -1;
    QVector<AfmSimOutput> mPending;
    std::atomic<bool> mScheduled{false};
    bool mFaulted = false;
};

Q_DECLARE_METATYPE(AfmSimOutput)
Q_DECLARE_METATYPE(AfmSimSummary)

#endif // AFMSIMWORKER_H
