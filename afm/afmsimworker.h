#ifndef AFMSIMWORKER_H
#define AFMSIMWORKER_H

#include "afm/afmframefilter.h"
#include "can_structs.h"
#include "connections/canconnection.h"

#include <limits>
#include <QJSValue>
#include <QMetaType>
#include <QMutex>
#include <QObject>
#include <QStringList>
#include <QVector>
#include <array>
#include <atomic>
#include <deque>
#include <functional>
#include <memory>

class QJSEngine;
class QTimer;

// One output from sim.output. A replay and a run with Trace Capture count it; a run on a PCAN
// send session takes it from the bounded output queue.
struct AfmSimOutput
{
    quint32 id = 0;
    bool extended = false;
    QByteArray data;
};

// Issue #4 7528165437: one isotp/uds call of the logic, for the diagnostics bridge
// (afmdiagbridge.h). Bus numbers are global, as frame.bus in onFrame.
struct AfmDiagCommand
{
    enum Kind { IsoTpFilter, IsoTpClear, IsoTpPadding, IsoTpSend, UdsFilter, UdsClear, UdsSend };
    Kind kind = IsoTpSend;
    quint64 request = 0; // sends: the number the logic got back
    int bus = 0;
    quint32 id = 0, mask = 0;
    int padding = 0, service = 0, subFuncLen = 0;
    quint32 subFunc = 0;
    QByteArray data; // isotp: the whole payload; uds: what follows service and sub function
    bool isSend() const { return kind == IsoTpSend || kind == UdsSend; }
    QString protocol() const { return kind <= IsoTpSend ? QStringLiteral("isotp") : QStringLiteral("uds"); }
};

// What the logic is told about its diagnostic requests: a received message (gotISOTPMessage /
// gotUDSMessage) or a result (onDiagResult: event "send" with a transmit state, or "timeout").
struct AfmDiagEvent
{
    enum Kind { IsoTp, Uds, Result };
    Kind kind = Result;
    int bus = 0;
    quint32 id = 0;
    int service = 0, subFunc = 0;
    QByteArray data;
    quint64 request = 0; // 0: not tied to a request of this run
    QString attribution, protocol, event, state, detail;
};

struct AfmSimSummary
{
    quint64 inputFrames = 0;   // data frames delivered to onFrame
    quint64 filtered = 0;      // data frames the logic's onFrameFilter kept from onFrame
    quint64 liveFrames = 0;    // live frames received for this run (not local echoes)
    quint64 inputDropped = 0;  // live frames lost because the input queue was full
    quint64 unprocessed = 0;   // frames received but not delivered before Stop or a fault
    // Received but never given to onFrame: CAN error/status frames, remote requests, and
    // frames that are not a valid Classic CAN data frame (FD, over 8 bytes, invalid).
    quint64 errorFrames = 0, remoteFrames = 0, invalidFrames = 0;
    quint64 outputs = 0;        // sim.output calls accepted
    quint64 outputOverflow = 0; // sim.output calls refused: over MaxOutputsPerCall in one call (none since 7535146172)
    quint64 outputDropped = 0;  // accepted for sending, lost because the output queue was full
    quint64 ticks = 0, tickGaps = 0; // tickGaps: clock jumps over MaxTickGapUs, skipped
    quint64 maxBacklog = 0;     // largest live input queue seen
    qint64 maxLatencyUs = 0;    // live: longest arrival-to-onFrame delay
    QVector<quint64> latency;   // live: onFrame deliveries per AfmSimShared::LatencyBoundsMs bucket
    QStringList insufficient, notes; // reported by the logic, bounded
    QString fault;                   // empty: the logic did not fail
    QString inputFilter;             // AfmFrameFilter::describe() of the run; empty before it loaded
};

// State shared by the GUI thread, the simulation thread and (as the live-input sink) a
// PCAN reader thread. Everything here is atomic or guarded by its own mutex, so neither the
// GUI nor the reader ever waits for JavaScript.
class AfmSimShared : public CANConnection::LiveInputSink
{
public:
    // Issue #4 7535146172 part 2: notes / insufficient reasons kept per run are settings
    // (AFM/MaxNotes, AFM/MaxInsufficient); these are their defaults.
    static constexpr int DefaultMaxNotes = 50, DefaultMaxInsufficient = 20;
    // Issue #4 7536403933: the onTick period, µs (the "onTick period" setting): 1 ms by default.
    // It was a fixed 10 ms. At least 1 ms (issue #4 7537201658), also for sim.setTickMs().
    static constexpr int DefaultTickUs = 1000, MinTickUs = 1000;
    // Live arrival-to-onFrame delay buckets: up to 1 ms, over 1 up to 2 ms, ... and a last
    // bucket for over 1000 ms.
    static constexpr int LatencyBounds = 10;
    static constexpr std::array<int, LatencyBounds> LatencyBoundsMs{1, 2, 5, 10, 20, 50, 100, 200, 500, 1000};
    struct Input
    {
        CommFrame frame;
        qint64 arrivalUs = 0; // run clock when it was received
    };

    // Created at Start: the run clock starts here.
    explicit AfmSimShared(int inputCapacity, int outputCapacity = 4096, int maxNotes = DefaultMaxNotes,
                          int maxInsufficient = DefaultMaxInsufficient, int tickUs = DefaultTickUs);
    qint64 tickUs() const { return mTickUs; } // the setting the run started with
    std::atomic<qint64> tickUsInUse{0};     // set by sim.setTickMs(); 0: the setting
    int maxNotes() const { return mMaxNotes; }
    int maxInsufficient() const { return mMaxInsufficient; }

    // Any thread: one received live frame of this run (local echoes are not input). It is
    // stamped with the run clock in queue order (so arrival times never go back); what does
    // not fit is dropped and counted. Nothing is taken once the run is stopping.
    void offer(const CommFrame &frame) override;
    // GUI thread: offer() for each frame of a non-PCAN connection.
    void push(const QVector<CommFrame> &frames);
    // Before the session starts: global bus number of the sink's bus 0.
    void setBusOffset(int offset) { mBusOffset = offset; }
    std::deque<Input> take(int maximum);
    bool hasInput() const;

    // Simulation thread: enqueue the output, counting overflow. The GUI takes it for the send session.
    bool pushOutput(const AfmSimOutput &output);
    QVector<AfmSimOutput> takeOutputs();

    // Microseconds since this run started, on a monotonic clock.
    qint64 runUs() const { return nowUs() - mStartUs; }
    static qint64 nowUs();
    static qint64 nowMs() { return nowUs() / 1000; }

    // Watchdog, any thread: interrupts the JavaScript call in progress when it has run
    // longer than limitMs. True when it interrupted.
    bool interruptIfOverdue(qint64 limitMs);
    // Any thread: interrupts whatever JavaScript runs now and anything after it.
    void interrupt();
    // Any thread: how long the logic call in progress has run so far; 0 when none is.
    qint64 callRunningMs() const;

    // Simulation thread: one live frame given to onFrame latencyUs after it arrived.
    void countLatency(qint64 latencyUs);

    // Issue #4 7528165437: the logic's isotp/uds calls (simulation thread to the GUI's bridge)
    // and what comes back (bridge to the simulation thread). Both hold up to the output
    // capacity and take nothing once the run is stopping; an event that does not fit is
    // counted in diagEventsDropped. pushDiagEvent wakes the simulation thread.
    bool pushDiagCommand(const AfmDiagCommand &command);
    QVector<AfmDiagCommand> takeDiagCommands();
    void pushDiagEvent(const AfmDiagEvent &event);
    QVector<AfmDiagEvent> takeDiagEvents();
    bool hasDiagEvents() const;
    // requests: sends the logic made; refused: of them, refused (by the session, the handler or
    // because no send session runs); answered: requests that got their answer; timeouts: no
    // answer in the response window, or replaced by the next request first; overflow: calls
    // over MaxOutputsPerCall; notSent: sends taken after the run's diagnostics had ended;
    // resent (issue #17): requests sent again after a confirmed send got no answer in time.
    std::atomic<quint64> diagRequests{0}, diagRefused{0}, diagAnswered{0}, diagTimeouts{0},
        diagEventsDropped{0}, diagOverflow{0}, diagNotSent{0}, diagResent{0};

    AfmSimSummary snapshot() const;

    // Issue #23 7803210799: the logic's send groups that are on (Send Logic > Groups). The GUI sets
    // them before the run starts and whenever the menu changes; the logic sees the change
    // (sim.groupActive) from its next call on. engaged (issue #23 7804476605): the manual switch,
    // Send Logic > Engage (sim.engaged()); a group in engageGroups is in `groups` only while it is on.
    void setActiveGroups(const QStringList &groups, bool engaged = false);
    // Simulation thread: true, with the groups on now, when they changed since *seen (then updated).
    bool activeGroupsSince(quint64 *seen, QStringList *groups, bool *engaged) const;

    std::atomic<bool> stopping{false};
    std::atomic<bool> ended{false}; // simulation thread: finish() is done, its report is on its way
    std::atomic<quint64> inputFrames{0}, filtered{0}, errorFrames{0}, remoteFrames{0}, invalidFrames{0};
    std::atomic<quint64> outputs{0}, outputOverflow{0}, ticks{0}, tickGaps{0};
    std::atomic<qint64> maxLatencyUs{0};
    std::array<std::atomic<quint64>, LatencyBounds + 1> latencyCounts{};

private:
    friend class AfmSimWorker;
    // Simulation thread: called (under the input lock) when input arrives; empty to detach.
    void setWaker(std::function<void()> waker);
    void enqueue(const CommFrame &frame, int busOffset);

    const qint64 mStartUs;
    std::atomic<int> mBusOffset{0};

    mutable QMutex mInputMutex;
    std::deque<Input> mInput;
    int mCapacity;
    quint64 mOffered = 0, mDropped = 0, mMaxBacklog = 0;
    std::function<void()> mWaker;

    mutable QMutex mOutputMutex;
    QVector<AfmSimOutput> mOutput;
    int mOutputCapacity;
    const int mMaxNotes, mMaxInsufficient;
    const qint64 mTickUs;
    quint64 mOutputDropped = 0;

    mutable QMutex mDiagMutex;
    QVector<AfmDiagCommand> mDiagCommands;
    QVector<AfmDiagEvent> mDiagEvents;

    QMutex mEngineMutex;
    QJSEngine *mEngine = nullptr;
    std::atomic<qint64> mCallStartedMs{-1};

    mutable QMutex mInfoMutex;
    QStringList mInsufficient, mNotes;
    QString mFault, mInputFilter;

    mutable QMutex mGroupsMutex;
    QStringList mActiveGroups;
    bool mEngaged = false;
    std::atomic<quint64> mGroupsVersion{0}; // 0: never set (the run starts with every group on)
};

// Runs one logic script in its own QJSEngine on the simulation thread. The logic gets no
// Qt objects and no extensions: frames in (onFrame/onTick) and one frozen `sim` object out
// (output, flagInsufficient, note); frozen `isotp` and `uds` objects send diagnostic requests
// through the diagnostics bridge, answered by gotISOTPMessage/gotUDSMessage/onDiagResult (only
// on a PCAN send session; refused otherwise). One worker serves one Start..Stop run and is deleted
// on its thread when that thread finishes.
//
// A run has exactly one input (issue #4):
// - replay: the frames given to begin(), in order, on their own timestamps (frame clock:
//   deterministic, no real-time waits). Nothing live is taken.
// - live: only frames received for this run (AfmSimShared::offer), on the monotonic run
//   clock: frame.t is the arrival time and onTick runs every tick period whether or not frames
//   arrive, so silence is seen when it happens. Ticks follow the input: the clock passes
//   the present only once every frame received before it has been delivered, so the logic
//   never gets a frame older than a tick it has already run (a backlog is worked off on
//   its own timeline, and its delay is measured, not mistaken for silence).
class AfmSimWorker : public QObject
{
    Q_OBJECT
public:
    static constexpr int ChunkFrames = 500;
    // Issue #4 7535146172: no per-call cap any more (it was 64); the output queue still counts drops.
    static constexpr int MaxOutputsPerCall = std::numeric_limits<int>::max();
    // onTick runs every AfmSimShared::tickUs() of the run's clock, or the period the logic set with
    // sim.setTickMs() (issue #4 7537201658). Live, a timer (about 1 ms
    // precision on Windows) runs the ticks that are due, each with its own time: below 1 ms
    // several run back to back.
    static constexpr qint64 MaxTickGapUs = 1000000; // larger gaps (or one period, if longer) are skipped, not filled

    explicit AfmSimWorker(std::shared_ptr<AfmSimShared> shared);
    ~AfmSimWorker() override;

    // Thread-safe: asks the simulation thread to process newly offered input.
    void wake();

    // Simulation thread only (queued from the GUI). live: take live input on the run
    // clock, else replay `replay`. transmit: queue outputs for the send
    // session; otherwise outputs are only counted. diagnostics: isotp/uds calls go to
    // the diagnostics bridge (a PCAN send session runs); otherwise every send is refused.
    // groups (issue #23): the send groups the script declares (AfmLogic::declaredGroups); which
    // are on comes from AfmSimShared::setActiveGroups. engageGroups (issue #23 7804476605): those of
    // them that wait for Engage, checked against the logic's own list like groups.
    void begin(const QString &script, const QVector<CommFrame> &replay, bool live, bool transmit,
               bool diagnostics = false, const QStringList &groups = {}, const QStringList &engageGroups = {});
    void finish();

signals:
    void outputsReady(); // transmit: the shared output queue has outputs
    void faulted(const QString &error);
    void finished(const AfmSimSummary &summary);

private:
    friend class TestP1Afm;
    void process();
    bool runTicks(qint64 timeUs);
    void setTickUs(qint64 tickUs);
    int clockMs() const; // the live timer's interval for the tick period
    bool deliver(const CommFrame &frame, qint64 arrivalUs);
    // Runs body (which may run logic code) and collects what the logic produced, under
    // the watchdog. body returns a string to report an exception, undefined otherwise.
    bool guarded(const QString &what, const std::function<QJSValue()> &body);
    QString collect();
    QString collectDiagnostics(const QJSValue &batch);
    void refuseLocally(const AfmDiagCommand &command, const QString &why);
    void dispatchDiagEvents();
    bool fault(const QString &error);
    void notifyOutputs();
    void destroyEngine();

    std::shared_ptr<AfmSimShared> mShared;
    QJSEngine *mEngine = nullptr;
    QTimer *mClock = nullptr; // live: the run clock's tick
    QJSValue mTake, mCall, mDispatch, mSetGroups, mOnFrame, mOnTick, mOnStop;
    quint64 mGroupsSeen = 0; // the AfmSimShared groups version the logic has (issue #23)
    AfmFrameFilter mFilter; // what reaches onFrame; ALL unless the logic declares onFrameFilter
    bool mLive = false, mTransmit = false, mDiagnostics = false;
    QVector<CommFrame> mReplay;
    int mReplayIndex = 0;
    quint64 mDiscarded = 0;
    qint64 mNextTickUs = -1;
    qint64 mTickUs = AfmSimShared::DefaultTickUs; // the period in use (begin(): the setting)
    bool mInTick = false;
    bool mOutputsQueued = false;
    std::atomic<bool> mScheduled{false};
    bool mFaulted = false;
};

Q_DECLARE_METATYPE(AfmSimOutput)
Q_DECLARE_METATYPE(AfmSimSummary)

#endif // AFMSIMWORKER_H
