#include "afm/afmsimworker.h"

#include <QJSEngine>
#include <QMutexLocker>
#include <chrono>

namespace {
// Runs once in each new engine before the logic. Defines the frozen global `sim` and
// returns { take, call }: take() hands over what the logic produced since the last take;
// call(fn, arg) runs a handler and returns a description of any exception it threw.
const char Bootstrap[] = R"JS(
(function (global, maxPerCall) {
    "use strict";
    var S = String, isInteger = Number.isInteger, freeze = Object.freeze;
    var out = [], flags = [], notes = [], overflow = 0;
    function integer(v, lo, hi) { return typeof v === "number" && isInteger(v) && v >= lo && v <= hi; }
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
        if (out.length >= maxPerCall) { overflow++; return false; }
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
            flagInsufficient: function (reason) { if (flags.length < 20) flags[flags.length] = text(reason); },
            note: function (message) { if (notes.length < 50) notes[notes.length] = text(message); }
        }) });
    return freeze({
        take: function () {
            var batch = { out: out, flags: flags, notes: notes, overflow: overflow };
            out = []; flags = []; notes = []; overflow = 0;
            return batch;
        },
        call: function (fn, arg) {
            try { fn(arg); return undefined; } catch (e) { return describe(e) || "uncaught exception"; }
        }
    });
})
)JS";

void appendBounded(QStringList &list, const QString &value, int maximum, bool unique)
{
    if (list.size() >= maximum || (unique && list.contains(value))) return;
    list.append(value);
}
}

// ---- AfmSimShared ----------------------------------------------------------------------

qint64 AfmSimShared::nowMs()
{
    using namespace std::chrono;
    return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

int AfmSimShared::push(const QVector<CommFrame> &frames)
{
    QMutexLocker lock(&mInputMutex);
    int offered = 0;
    for (const CommFrame &frame : frames) {
        if (!frame.isReceived()) continue; // our own Tx echo, not bus input
        ++offered;
        if (int(mInput.size()) >= mCapacity) { ++mDropped; continue; }
        mInput.push_back(frame);
    }
    return offered;
}

QVector<CommFrame> AfmSimShared::take(int maximum)
{
    QMutexLocker lock(&mInputMutex);
    const int count = qMin(maximum, int(mInput.size()));
    QVector<CommFrame> frames;
    frames.reserve(count);
    for (int i = 0; i < count; ++i) {
        frames.append(std::move(mInput.front()));
        mInput.pop_front();
    }
    return frames;
}

bool AfmSimShared::hasInput() const
{
    QMutexLocker lock(&mInputMutex);
    return !mInput.empty();
}

bool AfmSimShared::interruptIfOverdue(qint64 limitMs)
{
    const qint64 started = mCallStartedMs.load();
    if (started < 0 || nowMs() - started <= limitMs) return false;
    QMutexLocker lock(&mEngineMutex);
    if (!mEngine || mCallStartedMs.load() != started) return false;
    mEngine->setInterrupted(true);
    return true;
}

void AfmSimShared::interrupt()
{
    QMutexLocker lock(&mEngineMutex);
    if (mEngine) mEngine->setInterrupted(true);
}

AfmSimSummary AfmSimShared::snapshot() const
{
    AfmSimSummary summary;
    summary.inputFrames = inputFrames;
    summary.outputs = outputs;
    summary.outputOverflow = outputOverflow;
    summary.ticks = ticks;
    {
        QMutexLocker lock(&mInputMutex);
        summary.inputDropped = mDropped;
        summary.unprocessed = mInput.size();
    }
    QMutexLocker lock(&mInfoMutex);
    summary.insufficient = mInsufficient;
    summary.notes = mNotes;
    summary.fault = mFault;
    return summary;
}

// ---- AfmSimWorker ----------------------------------------------------------------------

AfmSimWorker::AfmSimWorker(std::shared_ptr<AfmSimShared> shared) : mShared(std::move(shared))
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

void AfmSimWorker::begin(const QString &script, const QVector<CommFrame> &offline)
{
    mEngine = new QJSEngine; // no extensions: no console, timers, translation or Qt objects
    {
        QMutexLocker lock(&mShared->mEngineMutex);
        mShared->mEngine = mEngine;
    }
    mOffline = offline;
    const QJSValue runtime = mEngine->evaluate(QString::fromLatin1(Bootstrap), QStringLiteral("afm-sim-runtime.js"))
                                 .call({mEngine->globalObject(), MaxOutputsPerCall});
    mTake = runtime.property(QStringLiteral("take"));
    mCall = runtime.property(QStringLiteral("call"));
    if (!mTake.isCallable() || !mCall.isCallable()) {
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
        mOnFrame = global.property(QStringLiteral("onFrame"));
        mOnTick = global.property(QStringLiteral("onTick"));
        mOnStop = global.property(QStringLiteral("onStop"));
        onStart = global.property(QStringLiteral("onStart"));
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
    flushOutputs();
    wake();
}

void AfmSimWorker::process()
{
    mScheduled = false;
    if (!mEngine || mFaulted || mShared->stopping) return;
    int budget = ChunkFrames;
    while (budget > 0 && mOfflineIndex < mOffline.size() && !mShared->stopping) {
        if (!deliver(mOffline.at(mOfflineIndex++))) break;
        --budget;
    }
    if (mOfflineIndex >= mOffline.size() && !mOffline.isEmpty()) {
        mOffline = {};
        mOfflineIndex = 0;
    }
    if (budget > 0 && mOffline.isEmpty() && !mFaulted && !mShared->stopping) {
        const QVector<CommFrame> frames = mShared->take(budget);
        int delivered = 0;
        while (delivered < frames.size() && !mShared->stopping) {
            if (!deliver(frames.at(delivered++))) break;
        }
        mDiscarded += quint64(frames.size() - delivered);
    }
    flushOutputs();
    if (!mFaulted && !mShared->stopping && (!mOffline.isEmpty() || mShared->hasInput())) wake();
}

bool AfmSimWorker::deliver(const CommFrame &frame)
{
    if (!frame.isReceived()) return true; // a logged Tx frame is not bus input
    const qint64 timeUs = frame.timeStamp().seconds() * 1000000 + frame.timeStamp().microSeconds();
    if (!runTicks(timeUs)) return false;
    ++mShared->inputFrames;
    const QByteArray payload = frame.payload();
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
    if (mNextTickUs < 0 || timeUs + MaxTickGapUs < mNextTickUs) {
        mNextTickUs = timeUs + TickUs; // first frame, or the clock went back: restart ticks
        return true;
    }
    if (timeUs - mNextTickUs > MaxTickGapUs) mNextTickUs = timeUs; // a gap is skipped, not replayed
    while (mNextTickUs <= timeUs && !mShared->stopping) {
        const double ms = double(mNextTickUs) / 1000.0;
        if (!guarded(QStringLiteral("onTick"), [&] { return mCall.call({mOnTick, ms}); })) return false;
        ++mShared->ticks;
        mNextTickUs += TickUs;
    }
    return true;
}

bool AfmSimWorker::guarded(const QString &what, const std::function<QJSValue()> &body)
{
    if (mFaulted || !mEngine) return false;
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
        mPending.append(output);
        ++mShared->outputs;
    }
    mShared->outputOverflow += batch.property(QStringLiteral("overflow")).toUInt();
    const QJSValue flags = batch.property(QStringLiteral("flags"));
    const QJSValue notes = batch.property(QStringLiteral("notes"));
    const quint32 flagCount = qMin(flags.property(QStringLiteral("length")).toUInt(), quint32(AfmSimShared::MaxInsufficient));
    const quint32 noteCount = qMin(notes.property(QStringLiteral("length")).toUInt(), quint32(AfmSimShared::MaxNotes));
    if (flagCount || noteCount) {
        QMutexLocker lock(&mShared->mInfoMutex);
        for (quint32 i = 0; i < flagCount; ++i)
            appendBounded(mShared->mInsufficient, flags.property(i).toString(), AfmSimShared::MaxInsufficient, true);
        for (quint32 i = 0; i < noteCount; ++i)
            appendBounded(mShared->mNotes, notes.property(i).toString(), AfmSimShared::MaxNotes, false);
    }
    return {};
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

void AfmSimWorker::flushOutputs()
{
    if (mPending.isEmpty()) return;
    emit outputsReady(mPending);
    mPending.clear();
}

void AfmSimWorker::finish()
{
    if (mEngine && !mFaulted && mOnStop.isCallable())
        guarded(QStringLiteral("onStop"), [&] { return mCall.call({mOnStop}); });
    flushOutputs();
    AfmSimSummary summary = mShared->snapshot();
    summary.unprocessed += quint64(mOffline.size() - mOfflineIndex) + mDiscarded;
    destroyEngine();
    emit finished(summary);
}

void AfmSimWorker::destroyEngine()
{
    if (!mEngine) return;
    mTake = mCall = mOnFrame = mOnTick = mOnStop = QJSValue();
    {
        QMutexLocker lock(&mShared->mEngineMutex);
        mShared->mEngine = nullptr;
    }
    delete mEngine;
    mEngine = nullptr;
    mOffline = {};
    mOfflineIndex = 0;
}
