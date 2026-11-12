// Real C++ tests of LFQueue and verbatim-extracted production methods.
// Qt containers/UI/atomics are test doubles. This is NOT Qt integration testing.
#include <algorithm>
#include <array>
#include <atomic>
#include <cassert>
#include <chrono>
#include <functional>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>
#include "utils/lfqueue.h"

#define CHECK(condition) do { if (!(condition)) throw std::runtime_error(#condition); } while (false)

// These definitions let the real synchronous sendFrame body compile without Qt.
namespace Qt { enum { BlockingQueuedConnection }; }
struct QThread { static QThread* currentThread() { return nullptr; } };
struct QMetaObject { template<class... T> static bool invokeMethod(T...) { return true; } };
#define Q_ARG(...) 0
#define Q_RETURN_ARG(...) 0
struct CommFrame { int id = 0; };
// Instrument only the test connection's queue facade. Storage/index code is real LFQueue.
// The hook schedules a controlled consumer step after a failed get, without real Qt.
struct EchoQueue : LFQueue<CommFrame> {
    std::function<void()> afterFailedGet;
    int commits = 0;
    CommFrame* get() {
        auto* result = LFQueue<CommFrame>::get();
        if (!result && afterFailedGet) afterFailedGet();
        return result;
    }
    void queue() { ++commits; LFQueue<CommFrame>::queue(); }
};
namespace CANCon { enum type { NONE, PCAN_BASIC }; }
struct CANConnection {
    CANCon::type getType() const { return CANCon::NONE; }
    inline static std::array<int, 16> destroyed{};
    int id;
    int sendCalls = 0;
    bool sendResult = true;
    int lastSent = -1;
    QThread* mThread_p = nullptr; // No threaded Qt path is exercised in this harness.
    EchoQueue frames;
    explicit CANConnection(int value): id(value) { frames.setSize(4); }
    virtual ~CANConnection() { ++destroyed.at(id); }
    EchoQueue& getQueue() { return frames; }
    bool piSendFrame(const CommFrame& frame) { ++sendCalls; lastSent = frame.id; return sendResult; }
    bool sendFrame(const CommFrame&);
};

template<class T> struct PointerList {
    std::vector<T> values;
    int size() const { return static_cast<int>(values.size()); }
    T& operator[](int i) { return values[static_cast<std::size_t>(i)]; }
    void replace(int i, T value) { values[static_cast<std::size_t>(i)] = value; }
    void move(int from, int to) {
        auto value = values.at(from);
        values.erase(values.begin() + from);
        values.insert(values.begin() + to, value);
    }
};
template<class T> struct PointerMap {
    std::unordered_map<CANConnection*, T> values;
    void remove(CANConnection* key) { values.erase(key); }
    T& operator[](CANConnection* key) { return values[key]; }
};
struct CANConManager {
    PointerList<CANConnection*> mConns;
    PointerMap<int> mConnFrameCount;
    PointerMap<bool> mConnHadFrames;
    static CANConManager* getInstance() { static CANConManager instance; return &instance; }
    PointerList<CANConnection*>& getConnections() { return mConns; }
    void replace(int, CANConnection*);
    bool moveConnection(int, int);
};
struct CANConnectionModel {
    int beginCount = 0, endCount = 0;
    void beginResetModel() { ++beginCount; }
    void endResetModel() { ++endCount; }
    int rowCount() const { return CANConManager::getInstance()->mConns.size(); }
    CANConnection* getAtIdx(int i) const {
        auto& list = CANConManager::getInstance()->mConns;
        return i >= 0 && i < list.size() ? list[i] : nullptr;
    }
    void replace(int, CANConnection*);
    bool moveConnection(int, int);
};
struct FakeIndex { int value; int row() const { return value; } };
struct FakeTable {
    int selected = -1;
    FakeTable* selectionModel() { return this; }
    FakeIndex currentIndex() const { return {selected}; }
    void selectRow(int row) { selected = row; }
};
struct FakeUI { FakeTable* tableConnections; };
struct ConnectionWindow {
    CANConnectionModel* connModel;
    FakeUI* ui;
    void moveConnUp();
    void moveConnDown();
};

// Generated directly from the source being tested, not reimplementations.
#include "production_methods.inc"

struct Fixture {
    CANConManager* manager = CANConManager::getInstance();
    CANConnectionModel model;
    FakeTable table;
    FakeUI ui{&table};
    ConnectionWindow window{&model, &ui};
    explicit Fixture(int count) {
        CHECK(manager->mConns.size() == 0);
        CANConnection::destroyed.fill(0);
        for (int i = 0; i < count; ++i) {
            auto* p = new CANConnection(i);
            manager->mConns.values.push_back(p);
            manager->mConnFrameCount[p] = 100 + i;
            manager->mConnHadFrames[p] = true;
        }
    }
    ~Fixture() {
        for (auto* p : manager->mConns.values) delete p;
        manager->mConns.values.clear();
        manager->mConnFrameCount.values.clear();
        manager->mConnHadFrames.values.clear();
    }
    void order(std::initializer_list<int> ids) {
        CHECK(manager->mConns.size() == static_cast<int>(ids.size()));
        int i = 0;
        for (int id : ids) {
            auto* p = manager->mConns[i++];
            // Baseline's old up/down path deliberately triggers ASan here.
            CHECK(p && p->id == id);
            CHECK(CANConnection::destroyed[id] == 0);
            CHECK(manager->mConnFrameCount.values.at(p) == 100 + id);
            CHECK(manager->mConnHadFrames.values.at(p));
        }
    }
};

void test(const std::string& name) {
    if (name == "queue_normal") {
        LFQueue<int> q; CHECK(q.setSize(4));
        for (int i=0;i<3;++i) { auto* p=q.get(); CHECK(p); *p=i; q.queue(); }
        CHECK(!q.get());
        for (int i=0;i<3;++i) { CHECK(q.peek() && *q.peek()==i); q.dequeue(); }
        CHECK(!q.peek());
    } else if (name == "queue_full_commit") {
        LFQueue<int> q; q.setSize(4);
        for (int i=0;i<3;++i) { *q.get()=i; q.queue(); }
        CHECK(!q.get());
        for(int i=0;i<5;++i) q.queue();
        for(int i=0;i<3;++i) { CHECK(q.peek() && *q.peek()==i); q.dequeue(); }
        CHECK(!q.peek());
    } else if (name == "queue_empty_dequeue") {
        LFQueue<int> q; q.setSize(4); q.dequeue(); CHECK(!q.peek());
        *q.get()=42; q.queue(); CHECK(*q.peek()==42); q.dequeue(); CHECK(!q.peek());
    } else if (name == "queue_boundaries") {
        LFQueue<int> q;
        CHECK(!q.get()); CHECK(!q.peek()); q.queue(); q.dequeue();
        CHECK(!q.setSize(-1)); CHECK(q.setSize(0));
        CHECK(!q.get()); q.queue(); q.dequeue(); CHECK(!q.peek());
        CHECK(q.setSize(1)); CHECK(!q.get()); q.queue(); CHECK(!q.peek());
        CHECK(q.setSize(2)); *q.get()=7; q.queue(); CHECK(!q.get()); q.queue();
        CHECK(q.peek() && *q.peek()==7); q.dequeue(); CHECK(!q.peek());
    } else if (name == "queue_resize_stopped") {
        LFQueue<int> q; q.setSize(8);
        for(int i=0;i<5;++i) { *q.get()=i; q.queue(); }
        q.dequeue(); q.dequeue(); CHECK(q.setSize(2)); CHECK(!q.peek());
        *q.get()=99; q.queue(); CHECK(*q.peek()==99); q.dequeue();
        CHECK(q.setSize(0)); CHECK(!q.peek()); CHECK(!q.get()); q.queue(); q.dequeue();
        CHECK(q.setSize(4)); *q.get()=11; q.queue(); CHECK(*q.peek()==11);
        CHECK(!q.setSize(-1)); CHECK(*q.peek()==11);
    } else if (name == "queue_wraparound") {
        LFQueue<int> q; q.setSize(7);
        for(int round=0;round<1000;++round) {
            for(int i=0;i<6;++i) { *q.get()=round*6+i; q.queue(); }
            q.queue(); // Must be harmless while full, even after index wraparound.
            for(int i=0;i<6;++i) { CHECK(q.peek() && *q.peek()==round*6+i); q.dequeue(); }
        }
    } else if (name == "queue_spsc") {
        LFQueue<int> q; q.setSize(127);
        constexpr int count=1000000; std::atomic<bool> failed{false},timedOut{false};
        const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(20);
        std::thread consumer([&] {
            for(int i=0;i<count;++i) {
                int* p;
                while(!(p=q.peek())) {
                    if(timedOut || std::chrono::steady_clock::now()>deadline) { timedOut=true; return; }
                    std::this_thread::yield();
                }
                if(*p!=i) failed=true;
                q.dequeue();
            }
        });
        for(int i=0;i<count;++i) {
            int* p;
            while(!(p=q.get())) {
                if(timedOut || std::chrono::steady_clock::now()>deadline) { timedOut=true; break; }
                std::this_thread::yield();
            }
            if(timedOut) break;
            *p=i; q.queue();
        }
        consumer.join(); CHECK(!timedOut && !failed && !q.peek());
    } else if (name == "send_full") {
        { CANConnection c(0);
          for(int i=0;i<3;++i) { c.getQueue().get()->id=i; c.getQueue().queue(); }
          CHECK(c.sendFrame({99})); CHECK(c.sendCalls==1 && c.lastSent==99);
          for(int i=0;i<3;++i) { CHECK(c.getQueue().peek() && c.getQueue().peek()->id==i); c.getQueue().dequeue(); }
          CHECK(!c.getQueue().peek()); }
        { CANConnection c(1);
          for(int i=0;i<3;++i) { c.getQueue().get()->id=i; c.getQueue().queue(); }
          c.frames.afterFailedGet = [&] { c.frames.dequeue(); };
          CHECK(c.sendFrame({99})); CHECK(c.sendCalls==1 && c.lastSent==99);
          c.frames.afterFailedGet = {};
          // Consumer freed a slot after get returned null. An unconditional queue()
          // could now pass the full guard and publish an unwritten slot.
          for(int i=1;i<3;++i) { CHECK(c.frames.peek() && c.frames.peek()->id==i); c.frames.dequeue(); }
          CHECK(!c.frames.peek()); CHECK(c.frames.commits==3); }
    } else if (name == "send_normal_and_failed") {
        CANConnection c(0); CHECK(c.sendFrame({10})); CHECK(c.getQueue().peek()->id==10);
        c.getQueue().dequeue(); c.sendResult=false;
        CHECK(!c.sendFrame({11})); CHECK(c.sendCalls==2 && c.lastSent==11);
        CHECK(c.getQueue().peek()->id==11); // Existing attempted-send echo behavior is preserved.
    } else if (name == "move_up_down") {
        { Fixture f(3); f.table.selected=2; f.window.moveConnUp(); f.order({0,2,1});
          CHECK(f.table.selected==1); f.window.moveConnDown(); f.order({0,1,2});
          CHECK(f.table.selected==2 && f.model.beginCount==2 && f.model.endCount==2); }
        CHECK(CANConnection::destroyed[0]==1 && CANConnection::destroyed[1]==1 && CANConnection::destroyed[2]==1);
    } else if (name == "move_two_connections") {
        { Fixture f(2); f.table.selected=1; f.window.moveConnUp(); f.order({1,0});
          f.window.moveConnDown(); f.order({0,1}); }
        CHECK(CANConnection::destroyed[0]==1 && CANConnection::destroyed[1]==1);
    } else if (name == "move_ui_boundaries") {
        { Fixture f(0); f.window.moveConnUp(); f.window.moveConnDown(); CHECK(f.model.beginCount==0); }
        { Fixture f(1); f.table.selected=-1; f.window.moveConnDown(); f.window.moveConnUp();
          f.table.selected=0; f.window.moveConnUp(); f.window.moveConnDown(); f.order({0});
          CHECK(f.model.beginCount==0); }
        CHECK(CANConnection::destroyed[0]==1);
    } else if (name == "move_invalid_and_same") {
#ifndef BLUEV8_BASELINE
        Fixture f(3);
        for(auto [a,b]:std::vector<std::pair<int,int>>{{-1,0},{0,-1},{3,0},{0,3},{0,std::numeric_limits<int>::max()}}) {
            CHECK(!f.model.moveConnection(a,b)); CHECK(!f.manager->moveConnection(a,b));
        }
        CHECK(f.model.moveConnection(1,1)); CHECK(f.manager->moveConnection(1,1)); f.order({0,1,2});
        CHECK(f.model.beginCount==0 && f.model.endCount==0);
#endif
    } else if (name == "replace_still_destroys") {
        { Fixture f(2); auto* p=new CANConnection(2);
          f.model.replace(0,p); CHECK(CANConnection::destroyed[0]==1);
          CHECK(CANConnection::destroyed[1]==0 && CANConnection::destroyed[2]==0);
          CHECK(f.manager->mConns[0]==p && f.manager->mConns[1]->id==1); }
        CHECK(CANConnection::destroyed[0]==1 && CANConnection::destroyed[1]==1 && CANConnection::destroyed[2]==1);
    } else throw std::runtime_error("unknown test");
}
int main(int argc,char** argv) {
    if(argc!=2) return 2;
    try { test(argv[1]); std::cout<<"PASS "<<argv[1]<<" (standalone shims; not Qt/PCAN)\n"; return 0; }
    catch(const std::exception& e) { std::cerr<<"FAIL "<<argv[1]<<": "<<e.what()<<'\n'; return 1; }
}
