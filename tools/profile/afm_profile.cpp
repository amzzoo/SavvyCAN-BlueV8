// Issue #4 7515041492: short, repeatable profile of the AFM simulation input/logic path and of
// the shared PCAN send path. Offline synthetic frames and the Fake PCAN API only: no hardware,
// no vehicle, no change to production code or architecture. Built only with
// -DBLUEV8_AFM_PROFILE=ON (unit_tests/d2/CMakeLists.txt); not a test and not part of CI.
//
// Sections (each prints PROFILE lines; --json writes them all):
//  clock    cost of one steady_clock reading (the probe used everywhere below)
//  notify   the cross-thread wake used by AfmSimWorker::wake (queued invokeMethod): post cost on
//           the sending thread and post-to-run latency on an idle receiver
//  segments per-frame cost of the steps of AfmSimWorker::deliver/guarded/collect, replayed
//           step by step on a QJSEngine running the production bootstrap (extracted verbatim
//           from afm/afmsimworker.cpp at configure time). Checked against `replay`.
//  replay   the real AfmSimWorker on its own thread, replay input: wall time and worker-thread
//           CPU for several logic scripts; full bus mix vs only the frames of interest, and the
//           full mix with the C++ onFrameFilter declared (interest+filter)
//  prefilter C++ cost of an ID-set check per frame (what an optional onFrame prefilter would add)
//  live     the real PCANBasicConnection + Fake API reader + real AfmSimWorker at --rate frames/s
//           for --seconds: reader-side AfmSimShared::offer cost, thread CPU of reader, worker and
//           GUI, arrival-to-onFrame latency buckets, counts
//  send     PcanSendSink + PCANBasicConnection device worker + Fake CAN_Write: submit() cost,
//           submit-to-CAN_Write latency, paced and burst throughput, device-thread CPU
#include <QApplication>
#include <QElapsedTimer>
#include <QJSEngine>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QFile>
#include <QMutex>
#include <QSemaphore>
#include <QSettings>
#include <QSysInfo>
#include <QTemporaryDir>
#include <QThread>
#include <QTimer>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <memory>
#include <sys/resource.h>
#include <vector>
#include "afm/afmsimworker.h"
#include "connections/pcanbasicconnection.h"
#include "connections/pcansendsink.h"
#include "fake_pcan_api.h"
#include "afm_profile_bootstrap.h" // ProfileBootstrap: the production runtime, verbatim
#include "connections/canconfactory.h"

// The connection dialog compiled in with the PCAN sources references the factory; the profile
// opens no connections through it (as in the D2 executable).
CANConnection *CanConFactory::create(CANCon::type, QString, QString, int, int, bool, int, bool, bool) { return nullptr; }

// The connection's test hook (BLUEV8_PCAN_TEST_HOOKS): lets the injector start a read pass
// right after it queues frames, as the Windows receive event does. Without it Linux reads only
// on the 250 ms monitor, which is not the production wake path.
class PcanTest
{
public:
    static void drain(PCANBasicConnection &c) { c.drain(); }
};

namespace {
using Clock = std::chrono::steady_clock;
qint64 ns(Clock::time_point a, Clock::time_point b) { return std::chrono::duration_cast<std::chrono::nanoseconds>(b - a).count(); }
qint64 threadCpuNs()
{
    timespec ts{};
    clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts);
    return qint64(ts.tv_sec) * 1000000000 + ts.tv_nsec;
}
qint64 processCpuNs()
{
    timespec ts{};
    clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &ts);
    return qint64(ts.tv_sec) * 1000000000 + ts.tv_nsec;
}
qint64 cpuOn(QObject *o)
{
    qint64 v = 0;
    QMetaObject::invokeMethod(o, [&] { v = threadCpuNs(); }, Qt::BlockingQueuedConnection);
    return v;
}
double pct(const std::vector<qint64> &v, double p)
{
    if (v.empty()) return 0;
    std::vector<qint64> s(v);
    const size_t k = std::min(s.size() - 1, size_t(p * double(s.size() - 1) + 0.5));
    std::nth_element(s.begin(), s.begin() + long(k), s.end());
    return double(s[k]);
}
QJsonObject dist(const std::vector<qint64> &v, double scale = 1.0 / 1000.0) // ns -> us by default
{
    qint64 sum = 0, mx = 0;
    for (qint64 x : v) { sum += x; mx = std::max(mx, x); }
    return {{"n", qint64(v.size())}, {"mean", v.empty() ? 0 : double(sum) / double(v.size()) * scale},
            {"p50", pct(v, 0.5) * scale}, {"p99", pct(v, 0.99) * scale}, {"max", double(mx) * scale}};
}
QJsonObject results;
void report(const QString &section, const QJsonObject &o)
{
    results[section] = o;
    std::printf("PROFILE %s %s\n", qPrintable(section), QJsonDocument(o).toJson(QJsonDocument::Compact).constData());
    std::fflush(stdout);
}

// ---- synthetic bus ----------------------------------------------------------------------
// 40 standard IDs in equal share (a busy powertrain bus), 8 data bytes, frame clock at `rate`.
// The logic's "interesting" IDs are 3 of them (7.5 % of the traffic).
const QVector<quint32> &busIds()
{
    static const QVector<quint32> ids = [] {
        QVector<quint32> v;
        for (int i = 0; i < 40; ++i) v << quint32(0x0C0 + i * 0x2F); // 0x0C0..0x7E9: valid 11-bit IDs
        return v;
    }();
    return ids;
}
const QVector<quint32> InterestIds{0x0C0 + 3 * 0x2F, 0x0C0 + 17 * 0x2F, 0x0C0 + 31 * 0x2F};
CommFrame makeFrame(quint32 id, quint64 seq, qint64 us)
{
    CommFrame f;
    f.setFrameType(CommFrame::CANDataFrame);
    f.setFrameId(id);
    QByteArray d(8, 0);
    for (int b = 0; b < 8; ++b) d[b] = char((seq >> (b * 3)) + b);
    f.setPayload(d);
    f.setTimeStamp(CommFrame::TimeStamp(0, us));
    f.setReceived(true);
    f.setBus(0);
    return f;
}
QVector<CommFrame> busFrames(int count, int rate, bool onlyInterest)
{
    QVector<CommFrame> v;
    v.reserve(count);
    const auto &ids = busIds();
    for (int i = 0; i < count; ++i) {
        const quint32 id = ids[i % ids.size()];
        if (onlyInterest && !InterestIds.contains(id)) continue;
        v << makeFrame(id, quint64(i), qint64(i) * 1000000 / rate);
    }
    return v;
}

// ---- logic scripts ----------------------------------------------------------------------
QString hexIds()
{
    QStringList l;
    for (quint32 id : InterestIds) l << QStringLiteral("0x%1: 1").arg(id, 0, 16);
    return l.join(QStringLiteral(", "));
}
QString filterIds()
{
    QStringList l;
    for (quint32 id : InterestIds) l << QStringLiteral("'0x%1'").arg(id, 0, 16);
    return l.join(QStringLiteral(", "));
}
struct Script { QString name, text; };
QVector<Script> scripts()
{
    return {
        {"empty", "function onFrame(f) {}\n"},
        {"empty+tick", "var t = 0;\nfunction onFrame(f) {}\nfunction onTick(ms) { t++; }\n"},
        // P1 sustainedLiveLoad's script: one output per frame
        {"output", "var n = 0, ticks = 0;\n"
                   "function onFrame(f) { n++; sim.output(0x7E0, [f.data[0], f.data[1]]); }\n"
                   "function onTick(ms) { ticks++; }\n"
                   "function onStop() { sim.note('frames ' + n + ', ticks ' + ticks); }\n"},
        // an analysis logic that only uses 3 IDs: filters in JavaScript, decodes, outputs rarely
        {"interest", "var want = {" + hexIds() + "}, n = 0, acc = 0, ticks = 0;\n"
                     "function onFrame(f) {\n"
                     "  if (!want[f.id]) return;\n"
                     "  n++; acc = (acc + f.data[0] + (f.data[1] << 8) + (f.data[6] & 15)) | 0;\n"
                     "  if ((n & 63) === 0) sim.output(0x7E0, [acc & 255, (acc >> 8) & 255]);\n"
                     "}\n"
                     "function onTick(ms) { ticks++; }\n"},
        // the same logic with the C++ onFrame prefilter (issue #4 7516969432 item 2) declared
        // for its 3 IDs: the JavaScript check stays, so the business result must not change
        {"interest+filter", "var onFrameFilter = {mode: 'INCLUDE', rules: [{id: [" + filterIds() + "]}]};\n"
                            "var want = {" + hexIds() + "}, n = 0, acc = 0, ticks = 0;\n"
                            "function onFrame(f) {\n"
                            "  if (!want[f.id]) return;\n"
                            "  n++; acc = (acc + f.data[0] + (f.data[1] << 8) + (f.data[6] & 15)) | 0;\n"
                            "  if ((n & 63) === 0) sim.output(0x7E0, [acc & 255, (acc >> 8) & 255]);\n"
                            "}\n"
                            "function onTick(ms) { ticks++; }\n"},
    };
}

// ---- clock ------------------------------------------------------------------------------
qint64 clockCostNs = 0;
void profileClock()
{
    constexpr int N = 1000000;
    volatile qint64 sink = 0;
    const auto a = Clock::now();
    for (int i = 0; i < N; ++i) sink = sink + Clock::now().time_since_epoch().count();
    const auto b = Clock::now();
    clockCostNs = ns(a, b) / N;
    const auto c = Clock::now();
    for (int i = 0; i < N; ++i) sink = sink + threadCpuNs();
    const auto d = Clock::now();
    report("clock", {{"steadyClockNs", double(ns(a, b)) / N}, {"threadCpuClockNs", double(ns(c, d)) / N}});
}

// ---- notify -----------------------------------------------------------------------------
class Receiver : public QObject {};
void profileNotify()
{
    constexpr int N = 20000;
    QThread thread;
    Receiver receiver;
    receiver.moveToThread(&thread);
    thread.start();
    std::vector<qint64> post, latency;
    post.reserve(N); latency.reserve(N);
    QSemaphore done;
    std::atomic<qint64> ran{0};
    for (int i = 0; i < N; ++i) {
        const auto a = Clock::now();
        QMetaObject::invokeMethod(&receiver, [&] { ran = Clock::now().time_since_epoch().count(); done.release(); }, Qt::QueuedConnection);
        const auto b = Clock::now();
        done.acquire();
        post.push_back(ns(a, b));
        latency.push_back(ran.load() - a.time_since_epoch().count());
    }
    thread.quit();
    thread.wait();
    report("notify", {{"what", "QMetaObject::invokeMethod(lambda, Qt::QueuedConnection) to an idle QThread, as AfmSimWorker::wake"},
                      {"postUs", dist(post)}, {"postToRunUs", dist(latency)}});
}

// ---- segments (replica of deliver/guarded/collect on the production bootstrap) ------------
struct Engine
{
    QJSEngine engine;
    QJSValue take, call, onFrame, onTick;
    explicit Engine(const QString &script)
    {
        const QJSValue runtime = engine.evaluate(QString::fromLatin1(ProfileBootstrap)).call({engine.globalObject(), AfmSimWorker::MaxOutputsPerCall});
        take = runtime.property("take");
        call = runtime.property("call");
        engine.evaluate(script);
        onFrame = engine.globalObject().property("onFrame");
        onTick = engine.globalObject().property("onTick");
    }
    // AfmSimWorker::collect without the shared queue (transmit off: counted only)
    quint64 collect()
    {
        const QJSValue batch = take.call();
        const QJSValue out = batch.property(QStringLiteral("out"));
        const quint32 count = out.property(QStringLiteral("length")).toUInt();
        quint64 produced = 0;
        for (quint32 i = 0; i < count; ++i) {
            const QJSValue item = out.property(i);
            const double id = item.property(0).toNumber();
            const QJSValue bytes = item.property(2);
            const quint32 length = bytes.property(QStringLiteral("length")).toUInt();
            AfmSimOutput output;
            output.id = quint32(id);
            output.extended = item.property(1).toBool() || output.id > 0x7FF;
            for (quint32 j = 0; j < length; ++j) output.data.append(char(int(bytes.property(j).toNumber())));
            ++produced;
        }
        (void)batch.property(QStringLiteral("overflow")).toUInt();
        (void)batch.property(QStringLiteral("flags")).property(QStringLiteral("length")).toUInt();
        (void)batch.property(QStringLiteral("notes")).property(QStringLiteral("length")).toUInt();
        return produced;
    }
    QJSValue convert(const CommFrame &frame, qint64 timeUs, QJSValue *array = nullptr)
    {
        const QByteArray payload = frame.payload();
        QJSValue data = engine.newArray(uint(payload.size()));
        for (int i = 0; i < payload.size(); ++i) data.setProperty(quint32(i), int(quint8(payload.at(i))));
        if (array) *array = data;
        QJSValue object = engine.newObject();
        object.setProperty(QStringLiteral("id"), uint(frame.frameId()));
        object.setProperty(QStringLiteral("ext"), frame.hasExtendedFrameFormat());
        object.setProperty(QStringLiteral("bus"), int(frame.getBus()));
        object.setProperty(QStringLiteral("t"), double(timeUs));
        object.setProperty(QStringLiteral("data"), data);
        return object;
    }
};
void profileSegments(int frames)
{
    const QVector<CommFrame> bus = busFrames(frames, 8000, false);
    QJsonObject all;
    for (const Script &s : scripts()) {
        if (s.name == "interest+filter") continue; // the replica has no prefilter: see replay
        if (s.name == "empty+tick") continue; // ticks are timed in replay (frame clock)
        // (a) whole step, one clock around the loop: the replica's own cost per frame
        {
            Engine e(s.text);
            quint64 out = 0;
            const auto a = Clock::now();
            for (const CommFrame &f : bus) {
                const qint64 t = f.timeStamp().microSeconds();
                (void)AfmSimShared::nowMs(); // guarded(): call start for the watchdog
                const QJSValue r = e.call.call({e.onFrame, e.convert(f, t)});
                if (r.isUndefined()) out += e.collect();
                (void)e.engine.isInterrupted();
            }
            all[s.name + ".wholeUsPerFrame"] = double(ns(a, Clock::now())) / bus.size() / 1000.0;
            all[s.name + ".outputs"] = qint64(out);
        }
        // (b) the same steps, each between two clock readings (probe cost reported apart)
        Engine e(s.text);
        std::vector<qint64> arr, obj, call, coll;
        arr.reserve(bus.size()); obj.reserve(bus.size()); call.reserve(bus.size()); coll.reserve(bus.size());
        for (const CommFrame &f : bus) {
            const qint64 t = f.timeStamp().microSeconds();
            const QByteArray payload = f.payload();
            const auto t0 = Clock::now();
            QJSValue data = e.engine.newArray(uint(payload.size()));
            for (int i = 0; i < payload.size(); ++i) data.setProperty(quint32(i), int(quint8(payload.at(i))));
            const auto t1 = Clock::now();
            QJSValue object = e.engine.newObject();
            object.setProperty(QStringLiteral("id"), uint(f.frameId()));
            object.setProperty(QStringLiteral("ext"), f.hasExtendedFrameFormat());
            object.setProperty(QStringLiteral("bus"), int(f.getBus()));
            object.setProperty(QStringLiteral("t"), double(t));
            object.setProperty(QStringLiteral("data"), data);
            const auto t2 = Clock::now();
            const QJSValue r = e.call.call({e.onFrame, object});
            const auto t3 = Clock::now();
            if (r.isUndefined()) e.collect();
            const auto t4 = Clock::now();
            arr.push_back(ns(t0, t1)); obj.push_back(ns(t1, t2)); call.push_back(ns(t2, t3)); coll.push_back(ns(t3, t4));
        }
        all[s.name] = QJsonObject{{"arrayUs", dist(arr)}, {"objectUs", dist(obj)}, {"callUs", dist(call)}, {"collectUs", dist(coll)}};
    }
    all["probeNsPerReading"] = double(clockCostNs);
    all["frames"] = qint64(bus.size());
    report("segments", all);
}

// ---- replay (real worker) ---------------------------------------------------------------
struct Run { double beginMs = 0, wallMs = 0, cpuMs = 0; AfmSimSummary summary; };
Run runWorker(const QString &script, const QVector<CommFrame> &replay)
{
    Run r;
    auto shared = std::make_shared<AfmSimShared>(100000, 4096);
    QThread thread;
    auto *worker = new AfmSimWorker(shared, false);
    worker->moveToThread(&thread);
    QObject::connect(&thread, &QThread::finished, worker, &QObject::deleteLater);
    thread.start();
    const qint64 cpu0 = cpuOn(worker);
    QElapsedTimer clock;
    clock.start();
    QMetaObject::invokeMethod(worker, [&] { worker->begin(script, replay, false, false); }, Qt::BlockingQueuedConnection);
    r.beginMs = double(clock.nsecsElapsed()) / 1e6;
    const quint64 expected = quint64(replay.size());
    while (shared->inputFrames.load() + shared->filtered.load() < expected && shared->snapshot().fault.isEmpty()) QThread::usleep(500);
    r.wallMs = double(clock.nsecsElapsed()) / 1e6;
    r.cpuMs = double(cpuOn(worker) - cpu0) / 1e6;
    QMetaObject::invokeMethod(worker, [&] { worker->finish(); }, Qt::BlockingQueuedConnection);
    r.summary = shared->snapshot();
    thread.quit();
    thread.wait();
    return r;
}
void profileReplay(int frames)
{
    QJsonObject all;
    const QVector<CommFrame> full = busFrames(frames, 8000, false), interest = busFrames(frames, 8000, true);
    for (const Script &s : scripts()) {
        QJsonArray rounds;
        const QVector<QPair<QString, const QVector<CommFrame> *>> inputs = s.name == "interest"
            ? QVector<QPair<QString, const QVector<CommFrame> *>>{{"full", &full}, {"interestOnly", &interest}}
            : QVector<QPair<QString, const QVector<CommFrame> *>>{{"full", &full}};
        for (const auto &in : inputs) {
            std::vector<double> perFrameCpu;
            Run last;
            for (int round = 0; round < 3; ++round) {
                last = runWorker(s.text, *in.second);
                perFrameCpu.push_back(last.cpuMs * 1000.0 / double(in.second->size()));
            }
            std::sort(perFrameCpu.begin(), perFrameCpu.end());
            all[s.name + "." + in.first] = QJsonObject{
                {"frames", in.second->size()}, {"processed", qint64(last.summary.inputFrames)},
                {"filtered", qint64(last.summary.filtered)},
                {"outputs", qint64(last.summary.outputs)}, {"ticks", qint64(last.summary.ticks)},
                {"fault", last.summary.fault},
                {"beginMs", last.beginMs}, {"wallMs", last.wallMs}, {"workerCpuMs", last.cpuMs},
                {"workerCpuUsPerInputFrame", QJsonArray{perFrameCpu[0], perFrameCpu[1], perFrameCpu[2]}},
                {"framesPerCpuSecond", 1e6 / perFrameCpu[1]}};
        }
    }
    report("replay", all);
}

// ---- prefilter --------------------------------------------------------------------------
void profilePrefilter(int frames)
{
    const QVector<CommFrame> full = busFrames(frames, 8000, false);
    // what an onFrame subscription check would cost: sorted id list, binary search per frame
    std::vector<quint32> wanted(InterestIds.begin(), InterestIds.end());
    std::sort(wanted.begin(), wanted.end());
    quint64 kept = 0;
    const auto a = Clock::now();
    for (int round = 0; round < 10; ++round)
        for (const CommFrame &f : full) kept += std::binary_search(wanted.begin(), wanted.end(), quint32(f.frameId()));
    const double nsPerFrame = double(ns(a, Clock::now())) / (10.0 * full.size());
    report("prefilter", {{"nsPerFrame", nsPerFrame}, {"kept", qint64(kept / 10)}, {"filtered", qint64(full.size() - kept / 10)},
                         {"ids", qint64(wanted.size())}});
}

// ---- live (Fake PCAN + real worker) -----------------------------------------------------
class TimedSink : public CANConnection::LiveInputSink
{
public:
    explicit TimedSink(std::shared_ptr<AfmSimShared> s) : shared(std::move(s)) {}
    void offer(const CommFrame &frame) override
    {
        const auto a = Clock::now();
        shared->offer(frame);
        const qint64 d = ns(a, Clock::now());
        totalNs += d;
        if (d > maxNs) maxNs = d;
        ++count;
    }
    std::shared_ptr<AfmSimShared> shared;
    std::atomic<qint64> totalNs{0}, maxNs{0};
    std::atomic<quint64> count{0};
};
void profileLive(const QString &name, const QString &script, int rate, int seconds)
{
    QTemporaryDir dir;
    auto api = std::make_shared<FakeApi>();
    PCANBasicConnection capture("PCAN_USBBUS1", 500000, dir.path(), api);
    auto shared = std::make_shared<AfmSimShared>(100000, 4096);
    auto sink = std::make_shared<TimedSink>(shared);
    if (!capture.startLiveInput(sink)) { report("live." + name, {{"error", "startLiveInput refused"}}); return; }
    QElapsedTimer wait;
    wait.start();
    while (capture.captureControlState().startInFlight && wait.elapsed() < 4000) { QCoreApplication::processEvents(); QThread::msleep(5); }
    if (!capture.captureControlState().active) { report("live." + name, {{"error", capture.captureControlState().health}}); return; }

    QThread thread;
    auto *worker = new AfmSimWorker(shared, false);
    worker->moveToThread(&thread);
    QObject::connect(&thread, &QThread::finished, worker, &QObject::deleteLater);
    thread.start();
    QMetaObject::invokeMethod(worker, [&] { worker->begin(script, {}, true, false); }, Qt::BlockingQueuedConnection);

    // Injector on the reader's thread (the Fake API is not thread-safe): frames at `rate` of real
    // time from the bus mix, then a read pass, as the receive event would start it.
    QElapsedTimer injectClock;
    quint64 injected = 0;
    QTimer *injector = nullptr;
    const auto &ids = busIds();
    auto topUp = [&] {
        const quint64 due = quint64(injectClock.nsecsElapsed() / 1000) * quint64(rate) / 1000000;
        while (injected < due) {
            FakeApi::Record r;
            r.msg.ID = ids[int(injected % quint64(ids.size()))];
            r.msg.LEN = 8;
            for (int b = 0; b < 8; ++b) r.msg.DATA[b] = BYTE((injected >> (b * 3)) + quint64(b));
            r.stamp = {quint32(injected / 8), 0, 0};
            api->records.push_back(r);
            ++injected;
        }
        PcanTest::drain(capture);
    };
    const qint64 cpuReader0 = cpuOn(&capture), cpuWorker0 = cpuOn(worker), cpuGui0 = threadCpuNs(), cpuProc0 = processCpuNs();
    QMetaObject::invokeMethod(&capture, [&] {
        injectClock.start();
        injector = new QTimer;
        injector->setTimerType(Qt::PreciseTimer);
        QObject::connect(injector, &QTimer::timeout, injector, topUp);
        injector->start(2);
    }, Qt::BlockingQueuedConnection);
    QElapsedTimer wall;
    wall.start();
    while (wall.elapsed() < qint64(seconds) * 1000) { QCoreApplication::processEvents(); QThread::msleep(10); }
    QMetaObject::invokeMethod(&capture, [&] { topUp(); delete injector; injector = nullptr; }, Qt::BlockingQueuedConnection);
    const quint64 total = injected;
    QElapsedTimer catchUp;
    catchUp.start();
    // Filtered frames are consumed too: without them a filtered stage never catches up.
    while (shared->inputFrames.load() + shared->filtered.load() < total && catchUp.elapsed() < 30000 && !capture.captureControlState().failed) { QCoreApplication::processEvents(); QThread::msleep(2); }
    const double catchUpMs = double(catchUp.nsecsElapsed()) / 1e6, wallMs = double(wall.nsecsElapsed()) / 1e6;
    const qint64 cpuReader = cpuOn(&capture) - cpuReader0, cpuWorker = cpuOn(worker) - cpuWorker0;
    const qint64 cpuGui = threadCpuNs() - cpuGui0, cpuProc = processCpuNs() - cpuProc0;
    const bool failed = capture.captureControlState().failed;
    const QString health = capture.captureControlState().health;
    QMetaObject::invokeMethod(worker, [&] { worker->finish(); }, Qt::BlockingQueuedConnection);
    const AfmSimSummary s = shared->snapshot();
    thread.quit();
    thread.wait();
    (void)capture.requestCaptureStop();
    wait.restart();
    while (capture.captureControlState().active && wait.elapsed() < 6000) { QCoreApplication::processEvents(); QThread::msleep(5); }
    capture.prepareForDestruction();

    QJsonArray buckets;
    for (quint64 c : s.latency) buckets << qint64(c);
    QJsonArray bounds;
    for (int b : AfmSimShared::LatencyBoundsMs) bounds << b;
    // Per arrived frame (injected), so stages with and without the prefilter compare directly.
    const double frames = double(std::max<quint64>(1, total));
    report("live." + name, {
        {"rate", rate}, {"seconds", seconds}, {"wallMs", wallMs}, {"sessionFailed", failed}, {"health", health}, {"catchUpMs", catchUpMs},
        {"injected", qint64(total)}, {"live", qint64(s.liveFrames)}, {"processed", qint64(s.inputFrames)},
        {"filtered", qint64(s.filtered)}, {"dropped", qint64(s.inputDropped)}, {"unprocessed", qint64(s.unprocessed)}, {"outputs", qint64(s.outputs)},
        {"ticks", qint64(s.ticks)}, {"tickGaps", qint64(s.tickGaps)}, {"maxBacklog", qint64(s.maxBacklog)},
        {"maxLatencyMs", double(s.maxLatencyUs) / 1000.0}, {"latencyBoundsMs", bounds}, {"latencyCounts", buckets},
        {"offerNsMean", double(sink->totalNs.load()) / double(std::max<quint64>(1, sink->count.load()))},
        {"offerUsMax", double(sink->maxNs.load()) / 1000.0},
        {"cpuMs", QJsonObject{{"reader", cpuReader / 1e6}, {"worker", cpuWorker / 1e6}, {"gui", cpuGui / 1e6}, {"process", cpuProc / 1e6}}},
        {"cpuUsPerFrame", QJsonObject{{"reader", cpuReader / 1e3 / frames}, {"worker", cpuWorker / 1e3 / frames},
                                      {"process", cpuProc / 1e3 / frames}}},
        {"cpuShareOfOneCore", QJsonObject{{"reader", cpuReader / 1e6 / wallMs}, {"worker", cpuWorker / 1e6 / wallMs},
                                          {"process", cpuProc / 1e6 / wallMs}}},
    });
}

// ---- send (PcanSendSink + device worker + Fake CAN_Write) ----------------------------------
class WriteApi : public FakeApi
{
public:
    bool supportsWrite() const override { return true; }
    TPCANStatus write(TPCANHandle, TPCANMsg *message) override
    {
        const auto now = Clock::now();
        checkThread();
        quint32 seq = 0;
        std::memcpy(&seq, message->DATA, 4);
        if (seq < writtenAt.size()) writtenAt[seq] = now.time_since_epoch().count();
        ++calls;
        return PCAN_ERROR_OK;
    }
    std::vector<qint64> writtenAt;
    std::atomic<int> calls{0};
};
void profileSend(int pacedRate, int seconds, int burst)
{
    QTemporaryDir dir;
    auto api = std::make_shared<WriteApi>();
    const int paced = pacedRate * seconds;
    api->writtenAt.assign(size_t(paced + burst), 0);
    PCANBasicConnection capture("PCAN_USBBUS1", 500000, dir.path(), api);
    PcanSendSink::Settings settings;
    settings.maxFramesPerSecond = PcanSendSink::Settings::MaxRate;
    settings.queueCapacity = PcanSendSink::Settings::MaxQueue;
    auto sink = std::make_shared<PcanSendSink>(PcanSendSink::Mode::IsolatedBench, settings);
    if (!capture.startSendSession(sink)) { report("send", {{"error", "startSendSession refused"}}); return; }
    QElapsedTimer wait;
    wait.start();
    while (capture.captureControlState().startInFlight && wait.elapsed() < 4000) { QCoreApplication::processEvents(); QThread::msleep(5); }
    if (!capture.captureControlState().active) { report("send", {{"error", capture.captureControlState().health}}); return; }
    std::vector<qint64> submittedAt(size_t(paced + burst), 0), submitCost;
    submitCost.reserve(size_t(paced + burst));
    quint64 refused = 0;
    auto submitOne = [&](quint32 seq) {
        CommFrame f;
        f.setFrameType(CommFrame::CANDataFrame);
        f.setFrameId(0x7E0);
        QByteArray d(8, 0);
        std::memcpy(d.data(), &seq, 4);
        f.setPayload(d);
        f.setBus(0);
        const auto a = Clock::now();
        const auto r = sink->submit(f);
        const auto b = Clock::now();
        submittedAt[seq] = a.time_since_epoch().count();
        submitCost.push_back(ns(a, b));
        if (r != PcanSendSink::Submit::Queued) ++refused;
    };
    const qint64 cpuDev0 = cpuOn(&capture), cpuGui0 = threadCpuNs();
    // paced: pacedRate frames/s from the GUI thread, as a sender window or script would
    QElapsedTimer clock;
    clock.start();
    quint32 seq = 0;
    while (seq < quint32(paced)) {
        const quint32 due = quint32(std::min<qint64>(paced, clock.nsecsElapsed() / 1000 * pacedRate / 1000000));
        while (seq < due) submitOne(seq++);
        QCoreApplication::processEvents();
        QThread::usleep(500);
    }
    while (api->calls.load() < paced && clock.elapsed() < qint64(seconds) * 1000 + 5000) QThread::usleep(200);
    const double pacedWallMs = double(clock.nsecsElapsed()) / 1e6;
    const qint64 cpuDevPaced = cpuOn(&capture) - cpuDev0, cpuGuiPaced = threadCpuNs() - cpuGui0;
    // burst: `burst` frames at once (the rate guard allows a 1 s burst): drain time = device path cost
    QThread::msleep(1100); // refill the rate guard
    const qint64 cpuDev1 = cpuOn(&capture);
    const int before = api->calls.load();
    const auto burstStart = Clock::now();
    for (int i = 0; i < burst; ++i) submitOne(seq++);
    const auto burstQueued = Clock::now();
    while (api->calls.load() < before + burst && ns(burstStart, Clock::now()) < 10000000000LL) QThread::usleep(100);
    const auto burstDone = Clock::now();
    const qint64 cpuDevBurst = cpuOn(&capture) - cpuDev1;
    const auto counters = sink->counters();
    (void)capture.requestCaptureStop();
    wait.restart();
    while (capture.captureControlState().active && wait.elapsed() < 6000) { QCoreApplication::processEvents(); QThread::msleep(5); }
    capture.prepareForDestruction();

    std::vector<qint64> pacedLatency, burstLatency;
    for (size_t i = 0; i < submittedAt.size(); ++i)
        if (api->writtenAt[i] && submittedAt[i]) (i < size_t(paced) ? pacedLatency : burstLatency).push_back(api->writtenAt[i] - submittedAt[i]);
    report("send", {
        {"settings", QJsonObject{{"maxFramesPerSecond", settings.maxFramesPerSecond}, {"queueCapacity", settings.queueCapacity}}},
        {"paced", QJsonObject{{"rate", pacedRate}, {"frames", paced}, {"wallMs", pacedWallMs},
                              {"submitToWriteUs", dist(pacedLatency)},
                              {"deviceCpuMs", cpuDevPaced / 1e6}, {"deviceCpuUsPerFrame", cpuDevPaced / 1e3 / std::max(1, paced)},
                              {"guiCpuMs", cpuGuiPaced / 1e6}}},
        {"burst", QJsonObject{{"frames", burst}, {"queueMs", double(ns(burstStart, burstQueued)) / 1e6},
                              {"drainMs", double(ns(burstStart, burstDone)) / 1e6},
                              {"framesPerSecond", burst / (double(ns(burstStart, burstDone)) / 1e9)},
                              {"submitToWriteUs", dist(burstLatency)},
                              {"deviceCpuMs", cpuDevBurst / 1e6}, {"deviceCpuUsPerFrame", cpuDevBurst / 1e3 / std::max(1, burst)}}},
        {"submitUs", dist(submitCost)}, {"refused", qint64(refused)},
        {"counters", QJsonObject{{"submitted", qint64(counters.submitted)}, {"queued", qint64(counters.queued)},
                                 {"accepted", qint64(counters.accepted)}, {"rateLimited", qint64(counters.rateLimited)},
                                 {"queueFull", qint64(counters.queueFull)}, {"failed", qint64(counters.failed)}}},
        {"fakeWriteCalls", api->calls.load()},
    });
}
} // namespace

int main(int argc, char **argv)
{
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);
    QTemporaryDir settingsDir;
    QCoreApplication::setOrganizationName("BlueV8Profile");
    QCoreApplication::setApplicationName("AfmProfile");
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settingsDir.path());
    int frames = 200000, rate = 8000, seconds = 10;
    QString json, only;
    const QStringList args = app.arguments();
    for (int i = 1; i + 1 < args.size(); i += 2) {
        if (args[i] == "--frames") frames = args[i + 1].toInt();
        else if (args[i] == "--rate") rate = args[i + 1].toInt();
        else if (args[i] == "--seconds") seconds = args[i + 1].toInt();
        else if (args[i] == "--json") json = args[i + 1];
        else if (args[i] == "--only") only = args[i + 1];
    }
    auto want = [&](const char *s) { return only.isEmpty() || only.split(',').contains(QLatin1String(s)); };
    results["environment"] = QJsonObject{
        {"kernel", QSysInfo::kernelType() + " " + QSysInfo::kernelVersion()}, {"product", QSysInfo::prettyProductName()},
        {"cpuCores", QThread::idealThreadCount()}, {"qt", qVersion()},
        {"compiler", QStringLiteral("GCC %1.%2").arg(__GNUC__).arg(__GNUC_MINOR__)},
        {"frames", frames}, {"rate", rate}, {"seconds", seconds}};
    profileClock();
    if (want("notify")) profileNotify();
    if (want("segments")) profileSegments(frames);
    if (want("replay")) profileReplay(frames);
    if (want("prefilter")) profilePrefilter(frames);
    if (want("live")) {
        const auto list = scripts();
        for (const Script &s : list)
            if (s.name == "output" || s.name.startsWith("interest")) profileLive(s.name, s.text, rate, seconds);
    }
    if (want("send")) profileSend(1000, std::max(1, seconds / 2), 2000);
    struct rusage ru{};
    getrusage(RUSAGE_SELF, &ru);
    results["maxRssMB"] = double(ru.ru_maxrss) / 1024.0;
    if (!json.isEmpty()) {
        QFile f(json);
        if (f.open(QIODevice::WriteOnly)) f.write(QJsonDocument(results).toJson());
    }
    return 0;
}
