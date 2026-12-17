#include "afm/afmsimworker.h"
#include "connections/sendticket.h"

#include <QHash>
#include <QJSEngine>
#include <QMutexLocker>
#include <QTimer>
#include <algorithm>
#include <chrono>
#include <cmath>

namespace {
// Runs once in each new engine before the logic. Defines the frozen globals `sim`, `isotp`
// and `uds` and returns { take, call, dispatch, setGroups }: take() hands over what the logic
// produced since the last take; call(fn, arg) runs a handler and returns a description of any
// exception it threw; dispatch(e) gives the logic one diagnostic message or result the same way;
// setGroups(on, engaged) sets which of the declared send groups are on (issue #23) and whether the
// manual switch, Engage, is on (issue #23 7804476605: sim.engaged()).
const char Bootstrap[] = R"JS(
(function (global, maxPerCall, maxNotes, maxFlags, groups) {
    "use strict";
    // Issue #23 7803210799: the send groups the script declares (sendGroups), all on until the
    // menu's choice is set. A name not declared is the logic's mistake (a typo would never send).
    var groupOn = {}, engagedNow = false;
    for (var g = 0; g < groups.length; g++) groupOn[groups[g]] = true;
    function groupActive(name) {
        if (typeof name !== "string" || groups.indexOf(name) < 0)
            throw new RangeError("sim.groupActive: \"" + text(name) + "\" is not a group in sendGroups");
        return groupOn[name] === true;
    }
    var S = String, isInteger = Number.isInteger, freeze = Object.freeze;
    var out = [], flags = [], notes = [], overflow = 0;
    // Issue #4 7537201658: sim.setTickMs(ms) sets the onTick period; at least 1 ms. 0: not called.
    var tickMs = 0;
    // Issue #4 7528165437: isotp/uds calls, in call order; they share the per-call budget with sim.output.
    var diag = [], diagOverflow = 0, nextRequest = 1, isotpRx = null, udsRx = null;
    function integer(v, lo, hi) { return typeof v === "number" && isInteger(v) && v >= lo && v <= hi; }
    function full() { return out.length + diag.length >= maxPerCall; }
    function check(ok, where, what) { if (!ok) throw new RangeError(where + ": " + what); }
    function bytesOf(where, data, length) {
        if (length === 0 && (data === undefined || data === null)) return [];
        check(data !== null && typeof data === "object" && integer(data.length, length, 0xFFFFFFFF),
              where, "data must be an array of at least length bytes");
        var bytes = [];
        for (var i = 0; i < length; i++) {
            check(integer(data[i], 0, 255), where, "each byte must be an integer 0..255");
            bytes[i] = data[i];
        }
        return bytes;
    }
    function queue(command) {
        if (full()) { diagOverflow++; return false; }
        diag[diag.length] = command;
        return true;
    }
    function filter(kind, id, mask, bus) {
        check(integer(id, 0, 0x1FFFFFFF), kind, "id must be an integer 0..0x1FFFFFFF");
        check(integer(mask, 0, 0x1FFFFFFF), kind, "mask must be an integer 0..0x1FFFFFFF");
        check(integer(bus, 0, 65535), kind, "bus must be an integer 0..65535");
        return queue({ kind: kind, id: id, mask: mask, bus: bus });
    }
    function send(command) {
        command.request = nextRequest;
        if (!queue(command)) return false;
        return nextRequest++;
    }
    function callback(where, fn) {
        if (fn !== null && fn !== undefined && typeof fn !== "function")
            throw new TypeError(where + ": expects a function or null");
        return fn || null;
    }
    function output(id, data, extended) {
        if (!integer(id, 0, 0x1FFFFFFF))
            throw new RangeError("sim.output: id must be an integer 0..0x1FFFFFFF");
        if (data === null || typeof data !== "object" || !integer(data.length, 0, 8))
            throw new RangeError("sim.output: data must be an array of 0..8 bytes");
        var bytes = [];
        for (var i = 0; i < data.length; i++) {
            if (!integer(data[i], 0, 255)) throw new RangeError("sim.output: each byte must be an integer 0..255");
            bytes[i] = data[i];
        }
        if (full()) { overflow++; return false; }
        out[out.length] = [id, extended === true || id > 0x7FF, bytes];
        return true;
    }
    function text(v) { return S(v).slice(0, 200); }
    function describe(e) {
        try {
            if (e instanceof Error) return S(e.name) + ": " + S(e.message) + (e.stack ? " @ " + S(e.stack).slice(0, 160) : "");
            return "uncaught exception: " + text(e);
        } catch (x) { return "uncaught exception"; }
    }
    Object.defineProperty(global, "sim", { writable: false, enumerable: false, configurable: false,
        value: freeze({
            api: 1,
            output: output,
            flagInsufficient: function (reason) { if (flags.length < maxFlags) flags[flags.length] = text(reason); },
            note: function (message) { if (notes.length < maxNotes) notes[notes.length] = text(message); },
            // Below 1 ms counts as 1 ms; returns the period now in use. The upper bound is the timer's.
            setTickMs: function (ms) {
                check(typeof ms === "number" && ms > 0 && ms <= 2147483647, "sim.setTickMs",
                      "ms must be a number above 0 and at most 2147483647");
                tickMs = ms < 1 ? 1 : ms;
                return tickMs;
            },
            groupActive: groupActive,
            engaged: function () { return engagedNow; }
        }) });
    // The SavvyCAN script interface (scriptcontainer.cpp) on the C++ ISO-TP and UDS handlers.
    // A send returns its request number (results come by onDiagResult), or false over the budget.
    Object.defineProperty(global, "isotp", { writable: false, enumerable: false, configurable: false,
        value: freeze({
            setFilter: function (id, mask, bus) { return filter("isotp.setFilter", id, mask, bus); },
            clearFilters: function () { return queue({ kind: "isotp.clearFilters" }); },
            setPaddingByte: function (value) {
                check(integer(value, 0, 255), "isotp.setPaddingByte", "the byte must be an integer 0..255");
                return queue({ kind: "isotp.setPaddingByte", padding: value });
            },
            setRxCallback: function (fn) { isotpRx = callback("isotp.setRxCallback", fn); },
            sendISOTP: function (bus, id, length, data) {
                var where = "isotp.sendISOTP";
                check(integer(bus, 0, 65535), where, "bus must be an integer 0..65535");
                check(integer(id, 0, 0x1FFFFFFF), where, "id must be an integer 0..0x1FFFFFFF");
                check(integer(length, 1, 4095), where, "length must be an integer 1..4095");
                return send({ kind: "isotp.send", bus: bus, id: id, data: bytesOf(where, data, length) });
            }
        }) });
    Object.defineProperty(global, "uds", { writable: false, enumerable: false, configurable: false,
        value: freeze({
            setFilter: function (id, mask, bus) { return filter("uds.setFilter", id, mask, bus); },
            clearFilters: function () { return queue({ kind: "uds.clearFilters" }); },
            setRxCallback: function (fn) { udsRx = callback("uds.setRxCallback", fn); },
            sendUDS: function (bus, id, service, subFuncLength, subFunc, length, data) {
                var where = "uds.sendUDS";
                check(integer(bus, 0, 65535), where, "bus must be an integer 0..65535");
                check(integer(id, 0, 0x1FFFFFFF), where, "id must be an integer 0..0x1FFFFFFF");
                check(integer(service, 0, 255), where, "service must be an integer 0..255");
                check(integer(subFuncLength, 0, 4), where, "the sub function length must be an integer 0..4");
                check(integer(subFunc, 0, 0xFFFFFFFF), where, "subFunc must be an integer 0..0xFFFFFFFF");
                check(integer(length, 0, 4095), where, "length must be an integer 0..4095");
                return send({ kind: "uds.send", bus: bus, id: id, service: service, subFuncLen: subFuncLength,
                              subFunc: subFunc, data: bytesOf(where, data, length) });
            }
        }) });
    return freeze({
        take: function () {
            var batch = { out: out, flags: flags, notes: notes, overflow: overflow, diag: diag, diagOverflow: diagOverflow,
                          tickMs: tickMs };
            out = []; flags = []; notes = []; overflow = 0; diag = []; diagOverflow = 0; tickMs = 0;
            return batch;
        },
        call: function (fn, arg) {
            try { fn(arg); return undefined; } catch (e) { return describe(e) || "uncaught exception"; }
        },
        dispatch: function (e) {
            try {
                var fn;
                if (e.kind === "isotp") {
                    fn = isotpRx || global.gotISOTPMessage;
                    if (typeof fn === "function") fn(e.bus, e.id, e.data.length, e.data, e.info);
                } else if (e.kind === "uds") {
                    fn = udsRx || global.gotUDSMessage;
                    if (typeof fn === "function") fn(e.bus, e.id, e.service, e.subFunc, e.data.length, e.data, e.info);
                } else {
                    fn = global.onDiagResult;
                    if (typeof fn === "function") fn(e.result);
                }
                return undefined;
            } catch (x) { return describe(x) || "uncaught exception"; }
        },
        setGroups: function (on, engaged) {
            groupOn = {};
            for (var i = 0; i < on.length; i++) if (groups.indexOf(on[i]) >= 0) groupOn[on[i]] = true;
            engagedNow = engaged === true;
        }
    });
})
)JS";

void appendBounded(QStringList &list, const QString &value, int maximum, bool unique)
{
    if (list.size() >= maximum || (unique && list.contains(value))) return;
    list.append(value);
}

void raiseTo(std::atomic<qint64> &value, qint64 candidate)
{
    qint64 current = value.load();
    while (candidate > current && !value.compare_exchange_weak(current, candidate)) {}
}
}

// ---- AfmSimShared ----------------------------------------------------------------------

AfmSimShared::AfmSimShared(int inputCapacity, int outputCapacity, int maxNotes, int maxInsufficient, int tickUs)
    : mStartUs(nowUs()), mCapacity(inputCapacity), mOutputCapacity(outputCapacity),
      mMaxNotes(maxNotes < 0 ? 0 : maxNotes), mMaxInsufficient(maxInsufficient < 0 ? 0 : maxInsufficient),
      mTickUs(tickUs < MinTickUs ? MinTickUs : tickUs)
{
}

qint64 AfmSimShared::nowUs()
{
    using namespace std::chrono;
    return duration_cast<microseconds>(steady_clock::now().time_since_epoch()).count();
}

void AfmSimShared::offer(const CommFrame &frame)
{
    enqueue(frame, mBusOffset.load());
}

void AfmSimShared::push(const QVector<CommFrame> &frames)
{
    for (const CommFrame &frame : frames) enqueue(frame, 0); // the manager numbers buses globally
}

void AfmSimShared::enqueue(const CommFrame &frame, int busOffset)
{
    if (!frame.isReceived() || stopping) return; // a local echo is not bus input
    Input input{frame, 0};
    if (busOffset) input.frame.setBus(input.frame.getBus() + busOffset);
    QMutexLocker lock(&mInputMutex);
    ++mOffered;
    if (int(mInput.size()) >= mCapacity) { ++mDropped; return; }
    // Stamped under the lock: queue order is arrival order, and a frame queued after the
    // worker read the clock and found the queue empty arrived no earlier than that reading.
    input.arrivalUs = runUs();
    mInput.push_back(std::move(input));
    mMaxBacklog = qMax<quint64>(mMaxBacklog, mInput.size());
    // The worker re-schedules itself while input remains: wake it when the queue fills.
    if (mInput.size() == 1 && mWaker) mWaker();
}

std::deque<AfmSimShared::Input> AfmSimShared::take(int maximum)
{
    QMutexLocker lock(&mInputMutex);
    const size_t count = qMin(size_t(qMax(0, maximum)), mInput.size());
    std::deque<Input> frames(std::make_move_iterator(mInput.begin()), std::make_move_iterator(mInput.begin() + count));
    mInput.erase(mInput.begin(), mInput.begin() + count);
    return frames;
}

bool AfmSimShared::hasInput() const
{
    QMutexLocker lock(&mInputMutex);
    return !mInput.empty();
}

void AfmSimShared::setWaker(std::function<void()> waker)
{
    QMutexLocker lock(&mInputMutex);
    mWaker = std::move(waker);
}

bool AfmSimShared::pushOutput(const AfmSimOutput &output)
{
    QMutexLocker lock(&mOutputMutex);
    if (mOutput.size() >= mOutputCapacity) { ++mOutputDropped; return false; }
    mOutput.append(output);
    return true;
}

QVector<AfmSimOutput> AfmSimShared::takeOutputs()
{
    QMutexLocker lock(&mOutputMutex);
    QVector<AfmSimOutput> outputs;
    outputs.swap(mOutput);
    return outputs;
}

bool AfmSimShared::pushDiagCommand(const AfmDiagCommand &command)
{
    QMutexLocker lock(&mDiagMutex);
    if (stopping || mDiagCommands.size() >= mOutputCapacity) return false;
    mDiagCommands.append(command);
    return true;
}

QVector<AfmDiagCommand> AfmSimShared::takeDiagCommands()
{
    QMutexLocker lock(&mDiagMutex);
    QVector<AfmDiagCommand> commands;
    commands.swap(mDiagCommands);
    return commands;
}

void AfmSimShared::pushDiagEvent(const AfmDiagEvent &event)
{
    if (event.kind == AfmDiagEvent::Result && event.event == QLatin1String("send")
        && event.state == transmitStateName(TransmitState::Refused))
        ++diagRefused;
    {
        QMutexLocker lock(&mDiagMutex);
        if (stopping) return;
        if (mDiagEvents.size() >= mOutputCapacity) { ++diagEventsDropped; return; }
        mDiagEvents.append(event);
    }
    QMutexLocker lock(&mInputMutex);
    if (mWaker) mWaker();
}

QVector<AfmDiagEvent> AfmSimShared::takeDiagEvents()
{
    QMutexLocker lock(&mDiagMutex);
    QVector<AfmDiagEvent> events;
    events.swap(mDiagEvents);
    return events;
}

bool AfmSimShared::hasDiagEvents() const
{
    QMutexLocker lock(&mDiagMutex);
    return !mDiagEvents.isEmpty();
}

bool AfmSimShared::interruptIfOverdue(qint64 limitMs)
{
    const qint64 started = mCallStartedMs.load();
    if (limitMs <= 0) return false; // 0: no call limit (issue #4 7535146172)
    if (started < 0 || nowMs() - started <= limitMs) return false;
    QMutexLocker lock(&mEngineMutex);
    if (!mEngine || mCallStartedMs.load() != started) return false;
    mEngine->setInterrupted(true);
    return true;
}

qint64 AfmSimShared::callRunningMs() const
{
    const qint64 started = mCallStartedMs.load();
    return started < 0 ? 0 : nowMs() - started;
}

void AfmSimShared::interrupt()
{
    QMutexLocker lock(&mEngineMutex);
    if (mEngine) mEngine->setInterrupted(true);
}

void AfmSimShared::countLatency(qint64 latencyUs)
{
    size_t bucket = 0;
    while (bucket < LatencyBoundsMs.size() && latencyUs > qint64(LatencyBoundsMs[bucket]) * 1000) ++bucket;
    ++latencyCounts[bucket];
}

void AfmSimShared::setActiveGroups(const QStringList &groups, bool engaged)
{
    QMutexLocker lock(&mGroupsMutex);
    mActiveGroups = groups;
    mEngaged = engaged;
    ++mGroupsVersion;
}

bool AfmSimShared::activeGroupsSince(quint64 *seen, QStringList *groups, bool *engaged) const
{
    if (mGroupsVersion.load() == *seen) return false; // the usual case: no lock
    QMutexLocker lock(&mGroupsMutex);
    *seen = mGroupsVersion.load();
    *groups = mActiveGroups;
    *engaged = mEngaged;
    return true;
}

AfmSimSummary AfmSimShared::snapshot() const
{
    AfmSimSummary summary;
    summary.inputFrames = inputFrames;
    summary.filtered = filtered;
    summary.errorFrames = errorFrames;
    summary.remoteFrames = remoteFrames;
    summary.invalidFrames = invalidFrames;
    summary.outputs = outputs;
    summary.outputOverflow = outputOverflow;
    summary.ticks = ticks;
    summary.tickGaps = tickGaps;
    summary.maxLatencyUs = maxLatencyUs;
    for (const auto &count : latencyCounts) summary.latency.append(count.load());
    {
        QMutexLocker lock(&mInputMutex);
        summary.liveFrames = mOffered;
        summary.inputDropped = mDropped;
        summary.unprocessed = mInput.size();
        summary.maxBacklog = mMaxBacklog;
    }
    {
        QMutexLocker lock(&mOutputMutex);
        summary.outputDropped = mOutputDropped;
    }
    QMutexLocker lock(&mInfoMutex);
    summary.insufficient = mInsufficient;
    summary.notes = mNotes;
    summary.fault = mFault;
    summary.inputFilter = mInputFilter;
    return summary;
}

// ---- AfmSimWorker ----------------------------------------------------------------------

AfmSimWorker::AfmSimWorker(std::shared_ptr<AfmSimShared> shared)
    : mShared(std::move(shared))
{
}

AfmSimWorker::~AfmSimWorker()
{
    destroyEngine();
}

void AfmSimWorker::wake()
{
    if (!mScheduled.exchange(true))
        QMetaObject::invokeMethod(this, [this] { process(); }, Qt::QueuedConnection);
}

void AfmSimWorker::begin(const QString &script, const QVector<CommFrame> &replay, bool live, bool transmit,
                         bool diagnostics, const QStringList &groups, const QStringList &engageGroups)
{
    mLive = live;
    mTransmit = transmit;
    mDiagnostics = diagnostics;
    mTickUs = mShared->tickUs(); // the setting; the logic may change it (sim.setTickMs)
    mEngine = new QJSEngine; // no extensions: no console, timers, translation or Qt objects
    {
        QMutexLocker lock(&mShared->mEngineMutex);
        mShared->mEngine = mEngine;
    }
    if (!live) mReplay = replay;
    QJSValue declared = mEngine->newArray(quint32(groups.size()));
    for (int i = 0; i < groups.size(); ++i) declared.setProperty(quint32(i), groups.at(i));
    const QJSValue runtime = mEngine->evaluate(QString::fromLatin1(Bootstrap), QStringLiteral("afm-sim-runtime.js"))
                                 .call({mEngine->globalObject(), MaxOutputsPerCall, mShared->maxNotes(), mShared->maxInsufficient(),
                                        declared});
    mTake = runtime.property(QStringLiteral("take"));
    mCall = runtime.property(QStringLiteral("call"));
    mDispatch = runtime.property(QStringLiteral("dispatch"));
    mSetGroups = runtime.property(QStringLiteral("setGroups"));
    if (!mTake.isCallable() || !mCall.isCallable() || !mDispatch.isCallable() || !mSetGroups.isCallable()) {
        fault(QStringLiteral("internal: the simulation runtime did not start"));
        return;
    }
    QJSValue onStart;
    const bool loaded = guarded(QStringLiteral("loading the logic"), [&] {
        QStringList trace;
        const QJSValue result = mEngine->evaluate(script, QStringLiteral("afm-logic.js"), 1, &trace);
        if (result.isError() || !trace.isEmpty())
            return QJSValue(QStringLiteral("uncaught exception: ") + result.toString());
        const QJSValue global = mEngine->globalObject();
        // Issue #23: the menu lists the groups read from the script's text; the logic must have
        // that same list (a sendGroups built in code, or one only in a comment, would differ).
        // let/const are not properties of the global object, so the name is looked up.
        const QJSValue own = mEngine->evaluate(QStringLiteral("typeof sendGroups === \"undefined\" ? undefined : sendGroups"));
        const bool sameGroups = own.isUndefined() ? groups.isEmpty()
                              : own.isArray() && own.toVariant().toStringList() == groups
                                    && own.property(QStringLiteral("length")).toInt() == groups.size();
        if (!sameGroups)
            return QJSValue(QStringLiteral("sendGroups: the logic's list is not the one written in the script "
                                           "(write it once as: var sendGroups = [\"Idle\", \"Cylinders\"];)"));
        // Issue #23 7804476605: the same for the groups that wait for Engage.
        const QJSValue ownEngage = mEngine->evaluate(QStringLiteral("typeof engageGroups === \"undefined\" ? undefined : engageGroups"));
        const bool sameEngage = ownEngage.isUndefined() ? engageGroups.isEmpty()
                              : ownEngage.isArray() && ownEngage.toVariant().toStringList() == engageGroups
                                    && ownEngage.property(QStringLiteral("length")).toInt() == engageGroups.size();
        if (!sameEngage)
            return QJSValue(QStringLiteral("engageGroups: the logic's list is not the one written in the script "
                                           "(write it once as: var engageGroups = [\"Cylinders\"];)"));
        mOnFrame = global.property(QStringLiteral("onFrame"));
        mOnTick = global.property(QStringLiteral("onTick"));
        mOnStop = global.property(QStringLiteral("onStop"));
        onStart = global.property(QStringLiteral("onStart"));
        // The optional input prefilter is read and checked once, here: a filter that is not
        // valid refuses the logic. Converted under the watchdog (the object is the logic's).
        const QJSValue filter = global.property(QStringLiteral("onFrameFilter"));
        // A function (e.g. written as a callback by mistake) would convert to nothing and be
        // taken as "not declared" (ALL): it is refused like any other invalid declaration.
        if (filter.isCallable())
            return QJSValue(QStringLiteral("onFrameFilter: must be an object {mode, rules}, not a function"));
        QString why;
        if (!AfmFrameFilter::parse(filter.isUndefined() ? QVariant() : filter.toVariant(QJSValue::ConvertJSObjects),
                                   &mFilter, &why))
            return QJSValue(why);
        QMutexLocker lock(&mShared->mInfoMutex);
        mShared->mInputFilter = mFilter.describe();
        return QJSValue();
    });
    if (!loaded) return;
    if (!mOnFrame.isCallable()) {
        fault(QStringLiteral("the logic does not define function onFrame(frame)"));
        return;
    }
    if (onStart.isCallable()
        && !guarded(QStringLiteral("onStart"), [&] { return mCall.call({onStart}); }))
        return;
    notifyOutputs();
    if (live) {
        // The run clock ticks on its own: silence is seen without waiting for a frame.
        runTicks(mShared->runUs());
        mClock = new QTimer(this);
        mClock->setTimerType(Qt::PreciseTimer);
        connect(mClock, &QTimer::timeout, this, [this] { process(); });
        mClock->start(clockMs()); // due ticks catch up
        mShared->setWaker([this] { wake(); });
    }
    wake();
}

void AfmSimWorker::process()
{
    mScheduled = false;
    if (!mEngine || mFaulted || mShared->stopping) return;
    if (!mLive) {
        int budget = ChunkFrames;
        while (budget > 0 && mReplayIndex < mReplay.size() && !mShared->stopping) {
            if (!deliver(mReplay.at(mReplayIndex++), 0)) break;
            --budget;
        }
        if (mReplayIndex >= mReplay.size()) { // all replayed: release the copy
            mReplay = {};
            mReplayIndex = 0;
        }
        dispatchDiagEvents();
        notifyOutputs();
        if (!mFaulted && !mShared->stopping && (mReplayIndex < mReplay.size() || mShared->hasDiagEvents())) wake();
        return;
    }
    const std::deque<AfmSimShared::Input> batch = mShared->take(ChunkFrames);
    size_t delivered = 0;
    while (delivered < batch.size() && !mShared->stopping) {
        const AfmSimShared::Input &input = batch[delivered++];
        if (!deliver(input.frame, input.arrivalUs)) break;
    }
    mDiscarded += quint64(batch.size() - delivered);
    // The clock is read before the queue is checked: anything queued after the check arrived
    // at or after `now`, so ticks up to `now` never pass a frame not yet delivered. With
    // input still waiting, ticks stay at the delivered frames' arrival times.
    const qint64 now = mShared->runUs();
    const bool more = mShared->hasInput();
    if (!mFaulted && !mShared->stopping && !more) runTicks(now);
    dispatchDiagEvents();
    notifyOutputs();
    if (!mFaulted && !mShared->stopping && (more || mShared->hasDiagEvents())) wake();
}

bool AfmSimWorker::deliver(const CommFrame &frame, qint64 arrivalUs)
{
    if (!frame.isReceived()) return true; // a logged Tx frame or local echo is not bus input
    // Only valid Classic CAN data frames are data to the logic; the rest is counted apart.
    switch (frame.frameType()) {
    case CommFrame::ErrorFrame: ++mShared->errorFrames; return true;
    case CommFrame::RemoteRequestFrame: ++mShared->remoteFrames; return true;
    case CommFrame::CANDataFrame:
        if (frame.isValid() && frame.payload().size() <= 8) break;
        ++mShared->invalidFrames;
        return true;
    default: ++mShared->invalidFrames; return true;
    }
    const qint64 timeUs = mLive ? arrivalUs
                                : frame.timeStamp().seconds() * 1000000 + frame.timeStamp().microSeconds();
    // A tick due before this frame faulted: the frame was taken but never reached onFrame.
    if (!runTicks(timeUs)) { ++mDiscarded; return false; }
    const QByteArray payload = frame.payload();
    // The prefilter only decides whether onFrame is called: the frame has already moved the
    // logic clock (onTick runs as without a filter) and was received, recorded and displayed.
    if (!mFilter.passes(quint32(frame.frameId()), frame.hasExtendedFrameFormat(), int(payload.size()))) {
        ++mShared->filtered;
        return true;
    }
    if (mLive) {
        const qint64 latencyUs = mShared->runUs() - arrivalUs;
        raiseTo(mShared->maxLatencyUs, latencyUs);
        mShared->countLatency(latencyUs);
    }
    ++mShared->inputFrames;
    return guarded(QStringLiteral("onFrame"), [&] {
        QJSValue data = mEngine->newArray(uint(payload.size()));
        for (int i = 0; i < payload.size(); ++i) data.setProperty(quint32(i), int(quint8(payload.at(i))));
        QJSValue object = mEngine->newObject();
        object.setProperty(QStringLiteral("id"), uint(frame.frameId()));
        object.setProperty(QStringLiteral("ext"), frame.hasExtendedFrameFormat());
        object.setProperty(QStringLiteral("bus"), int(frame.getBus()));
        object.setProperty(QStringLiteral("t"), double(timeUs));
        object.setProperty(QStringLiteral("data"), data);
        return mCall.call({mOnFrame, object});
    });
}

bool AfmSimWorker::runTicks(qint64 timeUs)
{
    if (!mOnTick.isCallable()) return true;
    const qint64 maxGapUs = std::max(MaxTickGapUs, mTickUs);
    if (mNextTickUs < 0 || timeUs + maxGapUs < mNextTickUs) {
        mNextTickUs = timeUs + mTickUs; // first frame, or the clock went back: restart ticks
        return true;
    }
    if (timeUs - mNextTickUs > maxGapUs) { // a gap is skipped, not replayed
        mNextTickUs = timeUs;
        ++mShared->tickGaps;
    }
    while (mNextTickUs <= timeUs && !mShared->stopping) {
        const double ms = double(mNextTickUs) / 1000.0;
        mInTick = true; // a sim.setTickMs() in this call: the next tick is this one + the new period
        const bool ok = guarded(QStringLiteral("onTick"), [&] { return mCall.call({mOnTick, ms}); });
        mInTick = false;
        if (!ok) return false;
        ++mShared->ticks;
        mNextTickUs += mTickUs;
    }
    return true;
}

bool AfmSimWorker::guarded(const QString &what, const std::function<QJSValue()> &body)
{
    if (mFaulted || !mEngine) return false;
    QStringList on; // issue #23: the groups on as the menu has them now, before this call
    bool engaged = false;
    if (mShared->activeGroupsSince(&mGroupsSeen, &on, &engaged)) {
        QJSValue list = mEngine->newArray(quint32(on.size()));
        for (int i = 0; i < on.size(); ++i) list.setProperty(quint32(i), on.at(i));
        mSetGroups.call({list, engaged});
    }
    mShared->mCallStartedMs = AfmSimShared::nowMs();
    const QJSValue result = body();
    const QString collectError = result.isUndefined() ? collect() : QString();
    mShared->mCallStartedMs = -1;
    bool interrupted;
    {
        QMutexLocker lock(&mShared->mEngineMutex);
        interrupted = mEngine->isInterrupted();
    }
    if (interrupted) return fault(what + QStringLiteral(": the logic ran too long in one call and was interrupted"));
    if (result.isError() || result.isString()) return fault(what + QStringLiteral(": ") + result.toString());
    if (!collectError.isEmpty()) return fault(what + QStringLiteral(": ") + collectError);
    return true;
}

QString AfmSimWorker::collect()
{
    const QJSValue batch = mTake.call();
    const QJSValue out = batch.property(QStringLiteral("out"));
    const quint32 count = out.property(QStringLiteral("length")).toUInt();
    if (count > quint32(MaxOutputsPerCall)) return QStringLiteral("too many outputs");
    for (quint32 i = 0; i < count; ++i) {
        const QJSValue item = out.property(i);
        const double id = item.property(0).toNumber();
        const QJSValue bytes = item.property(2);
        const quint32 length = bytes.property(QStringLiteral("length")).toUInt();
        if (!(id >= 0 && id <= 0x1FFFFFFF) || id != double(quint32(id)) || length > 8)
            return QStringLiteral("invalid output");
        AfmSimOutput output;
        output.id = quint32(id);
        output.extended = item.property(1).toBool() || output.id > 0x7FF;
        for (quint32 j = 0; j < length; ++j) {
            const double value = bytes.property(j).toNumber();
            if (!(value >= 0 && value <= 255) || value != double(int(value))) return QStringLiteral("invalid output");
            output.data.append(char(int(value)));
        }
        ++mShared->outputs;
        // Only what the logic asked for is ever sent, and only on a send session; otherwise
        // it is counted, not handed to the GUI.
        if (mTransmit && mShared->pushOutput(output)) mOutputsQueued = true;
    }
    mShared->outputOverflow += batch.property(QStringLiteral("overflow")).toUInt();
    const double tickMs = batch.property(QStringLiteral("tickMs")).toNumber();
    if (tickMs >= 1 && tickMs <= 2147483647.0) setTickUs(qint64(std::llround(tickMs * 1000.0)));
    const QString diagError = collectDiagnostics(batch);
    if (!diagError.isEmpty()) return diagError;
    const QJSValue flags = batch.property(QStringLiteral("flags"));
    const QJSValue notes = batch.property(QStringLiteral("notes"));
    const quint32 flagCount = qMin(flags.property(QStringLiteral("length")).toUInt(), quint32(mShared->maxInsufficient()));
    const quint32 noteCount = qMin(notes.property(QStringLiteral("length")).toUInt(), quint32(mShared->maxNotes()));
    if (flagCount || noteCount) {
        QMutexLocker lock(&mShared->mInfoMutex);
        for (quint32 i = 0; i < flagCount; ++i)
            appendBounded(mShared->mInsufficient, flags.property(i).toString(), mShared->maxInsufficient(), true);
        for (quint32 i = 0; i < noteCount; ++i)
            appendBounded(mShared->mNotes, notes.property(i).toString(), mShared->maxNotes(), false);
    }
    return {};
}

// Issue #4 7528165437: the isotp/uds calls of one logic call, in order. With a PCAN send
// session they go to the diagnostics bridge (GUI); without one every send is refused here.
QString AfmSimWorker::collectDiagnostics(const QJSValue &batch)
{
    const QJSValue diag = batch.property(QStringLiteral("diag"));
    const quint32 count = diag.property(QStringLiteral("length")).toUInt();
    if (count > quint32(MaxOutputsPerCall)) return QStringLiteral("too many diagnostic calls");
    static const QHash<QString, AfmDiagCommand::Kind> kinds{
        {QStringLiteral("isotp.setFilter"), AfmDiagCommand::IsoTpFilter},
        {QStringLiteral("isotp.clearFilters"), AfmDiagCommand::IsoTpClear},
        {QStringLiteral("isotp.setPaddingByte"), AfmDiagCommand::IsoTpPadding},
        {QStringLiteral("isotp.send"), AfmDiagCommand::IsoTpSend},
        {QStringLiteral("uds.setFilter"), AfmDiagCommand::UdsFilter},
        {QStringLiteral("uds.clearFilters"), AfmDiagCommand::UdsClear},
        {QStringLiteral("uds.send"), AfmDiagCommand::UdsSend}};
    const auto number = [](const QJSValue &v) { return v.isNumber() ? v.toNumber() : 0.0; };
    for (quint32 i = 0; i < count; ++i) {
        const QJSValue item = diag.property(i);
        const auto kind = kinds.constFind(item.property(QStringLiteral("kind")).toString());
        if (kind == kinds.constEnd()) return QStringLiteral("invalid diagnostic call");
        AfmDiagCommand command;
        command.kind = *kind;
        // The runtime checked every value; these are its own copies, out of the logic's reach.
        command.request = quint64(number(item.property(QStringLiteral("request"))));
        command.bus = int(number(item.property(QStringLiteral("bus"))));
        command.id = quint32(number(item.property(QStringLiteral("id"))));
        command.mask = quint32(number(item.property(QStringLiteral("mask"))));
        command.padding = int(number(item.property(QStringLiteral("padding"))));
        command.service = int(number(item.property(QStringLiteral("service"))));
        command.subFuncLen = int(number(item.property(QStringLiteral("subFuncLen"))));
        command.subFunc = quint32(number(item.property(QStringLiteral("subFunc"))));
        const QJSValue bytes = item.property(QStringLiteral("data"));
        const quint32 length = bytes.isArray() ? bytes.property(QStringLiteral("length")).toUInt() : 0;
        if (length > 4095) return QStringLiteral("invalid diagnostic call");
        command.data.reserve(int(length));
        for (quint32 j = 0; j < length; ++j) command.data.append(char(bytes.property(j).toInt()));
        if (command.isSend()) ++mShared->diagRequests;
        if (!mDiagnostics) {
            if (command.isSend())
                refuseLocally(command, QStringLiteral("no PCAN send session (isotp/uds run only on a send "
                                                      "session: Start with Send frames checked)"));
        } else if (mShared->pushDiagCommand(command)) {
            mOutputsQueued = true;
        } else if (command.isSend()) {
            refuseLocally(command, mShared->stopping ? QStringLiteral("the run is stopping")
                                                     : QStringLiteral("the diagnostic command queue is full"));
        }
    }
    mShared->diagOverflow += batch.property(QStringLiteral("diagOverflow")).toUInt();
    return {};
}

void AfmSimWorker::refuseLocally(const AfmDiagCommand &command, const QString &why)
{
    AfmDiagEvent event;
    event.request = command.request;
    event.protocol = command.protocol();
    event.event = QStringLiteral("send");
    event.state = transmitStateName(TransmitState::Refused);
    event.detail = why;
    mShared->pushDiagEvent(event);
}

// Gives the logic the diagnostic messages and results that have arrived, each in its own call.
void AfmSimWorker::dispatchDiagEvents()
{
    if (mFaulted || mShared->stopping || !mEngine) return;
    const QVector<AfmDiagEvent> events = mShared->takeDiagEvents();
    for (const AfmDiagEvent &e : events) {
        if (mFaulted || mShared->stopping) return;
        const QString what = e.kind == AfmDiagEvent::IsoTp ? QStringLiteral("gotISOTPMessage")
                           : e.kind == AfmDiagEvent::Uds   ? QStringLiteral("gotUDSMessage")
                                                           : QStringLiteral("onDiagResult");
        const bool ok = guarded(what, [&] {
            QJSValue object = mEngine->newObject();
            if (e.kind == AfmDiagEvent::Result) {
                QJSValue result = mEngine->newObject();
                result.setProperty(QStringLiteral("request"), double(e.request));
                result.setProperty(QStringLiteral("protocol"), e.protocol);
                result.setProperty(QStringLiteral("event"), e.event);
                if (e.event == QLatin1String("send")) result.setProperty(QStringLiteral("state"), e.state);
                result.setProperty(QStringLiteral("detail"), e.detail);
                object.setProperty(QStringLiteral("kind"), QStringLiteral("result"));
                object.setProperty(QStringLiteral("result"), result);
            } else {
                QJSValue data = mEngine->newArray(uint(e.data.size()));
                for (int i = 0; i < e.data.size(); ++i) data.setProperty(quint32(i), int(quint8(e.data.at(i))));
                QJSValue info = mEngine->newObject();
                info.setProperty(QStringLiteral("request"), double(e.request));
                info.setProperty(QStringLiteral("attribution"), e.attribution);
                object.setProperty(QStringLiteral("kind"), e.kind == AfmDiagEvent::IsoTp ? QStringLiteral("isotp")
                                                                                         : QStringLiteral("uds"));
                object.setProperty(QStringLiteral("bus"), e.bus);
                object.setProperty(QStringLiteral("id"), uint(e.id));
                object.setProperty(QStringLiteral("service"), e.service);
                object.setProperty(QStringLiteral("subFunc"), e.subFunc);
                object.setProperty(QStringLiteral("data"), data);
                object.setProperty(QStringLiteral("info"), info);
            }
            return mDispatch.call({object});
        });
        if (!ok) return;
    }
}

bool AfmSimWorker::fault(const QString &error)
{
    if (mFaulted) return false;
    mFaulted = true;
    {
        QMutexLocker lock(&mShared->mInfoMutex);
        mShared->mFault = error;
    }
    emit faulted(error);
    return false;
}

void AfmSimWorker::notifyOutputs()
{
    if (!mOutputsQueued) return;
    mOutputsQueued = false;
    emit outputsReady();
}

int AfmSimWorker::clockMs() const
{
    return int(std::clamp<qint64>(mTickUs / 1000, 1, std::numeric_limits<int>::max()));
}

// Issue #4 7537201658: sim.setTickMs(). Outside onTick the tick already due moves with the period.
void AfmSimWorker::setTickUs(qint64 tickUs)
{
    tickUs = std::max<qint64>(tickUs, AfmSimShared::MinTickUs);
    if (tickUs == mTickUs) return;
    if (!mInTick && mNextTickUs >= 0) mNextTickUs += tickUs - mTickUs;
    mTickUs = tickUs;
    mShared->tickUsInUse = tickUs;
    if (mClock) mClock->setInterval(clockMs());
}

void AfmSimWorker::finish()
{
    if (mClock) mClock->stop();
    mShared->setWaker({});
    if (mEngine && !mFaulted && mOnStop.isCallable())
        guarded(QStringLiteral("onStop"), [&] { return mCall.call({mOnStop}); });
    notifyOutputs();
    AfmSimSummary summary = mShared->snapshot();
    summary.unprocessed += quint64(mReplay.size() - mReplayIndex) + mDiscarded;
    destroyEngine();
    mShared->ended = true;
    emit finished(summary);
}

void AfmSimWorker::destroyEngine()
{
    if (mClock) mClock->stop();
    mShared->setWaker({}); // nothing may wake a worker that is going away
    if (!mEngine) return;
    mTake = mCall = mDispatch = mOnFrame = mOnTick = mOnStop = QJSValue();
    {
        QMutexLocker lock(&mShared->mEngineMutex);
        mShared->mEngine = nullptr;
    }
    delete mEngine;
    mEngine = nullptr;
    mReplay = {};
    mReplayIndex = 0;
}
