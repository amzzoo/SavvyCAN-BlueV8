#include <QtTest>
#include <QTemporaryDir>
#include <QThread>
#include <deque>
#include <map>
#include <atomic>
#include "connections/pcanbasicconnection.h"
#include "framefileio.h"
#include "connections/canconnectionmodel.h"
#include "connections/canconmanager.h"
#include <QScopeGuard>
#include <QSemaphore>
#include <QSettings>
#include <QPointer>
#include "connections/connectionwindow.h"
#include "connections/canconfactory.h"
#include "ui_connectionwindow.h"

class FakeApi : public PCANBasicApi
{
public:
    struct Record { TPCANMsg msg{}; TPCANTimestamp stamp{}; TPCANStatus result=PCAN_ERROR_OK; };
    std::deque<Record> records;
    std::map<TPCANParameter,DWORD> values{{PCAN_CHANNEL_CONDITION,PCAN_CHANNEL_AVAILABLE},
        {PCAN_RECEIVE_STATUS,PCAN_PARAMETER_ON}, {PCAN_ALLOW_RTR_FRAMES,PCAN_PARAMETER_ON},
        {PCAN_ALLOW_STATUS_FRAMES,PCAN_PARAMETER_ON}, {PCAN_ALLOW_ERROR_FRAMES,PCAN_PARAMETER_OFF}};
    std::function<void()> initializedHook;
    QList<TPCANParameter> sets;
    QString location;
    std::atomic<int> initializes{0}, uninitializes{0}, reads{0};
    int failSet=-1, failGet=-1, mismatch=-1;
    bool loadOK=true, postListenMismatch=false;
    TPCANStatus initResult=PCAN_ERROR_OK, uninitResult=PCAN_ERROR_OK, currentStatus=PCAN_ERROR_OK;
    bool listenBeforeInit=false;
    Qt::HANDLE owner=nullptr;
    std::atomic<bool> wrongThread{false};
#ifdef Q_OS_WIN
    HANDLE receiveEvent=nullptr;
#endif
    void checkThread() {
        if (!owner) owner=QThread::currentThreadId();
        if (owner!=QThread::currentThreadId()) wrongThread=true;
    }
    bool available() const override { return loadOK; }
    QString loadError() const override { return "injected DLL unavailable"; }
    TPCANStatus initialize(TPCANHandle c,TPCANBaudrate b) override {
        checkThread(); ++initializes;
        listenBeforeInit=c==PCAN_USBBUS1 && b==PCAN_BAUD_500K && values[PCAN_LISTEN_ONLY]==PCAN_PARAMETER_ON;
        if (initializedHook) initializedHook();
        return initResult;
    }
    TPCANStatus uninitialize(TPCANHandle) override { checkThread(); ++uninitializes; return uninitResult; }
    TPCANStatus status(TPCANHandle) override { checkThread(); return currentStatus; }
    TPCANStatus get(TPCANHandle,TPCANParameter p,void* v,DWORD n) override {
        checkThread();
        if (p==failGet) return PCAN_ERROR_ILLPARAMTYPE;
        if (n!=sizeof(DWORD)) return PCAN_ERROR_ILLPARAMVAL;
        *static_cast<DWORD*>(v) = (p==mismatch || (postListenMismatch && initializes && p==PCAN_LISTEN_ONLY)) ? 0 : values[p];
        return PCAN_ERROR_OK;
    }
    TPCANStatus set(TPCANHandle,TPCANParameter p,void* v,DWORD n) override {
        checkThread(); sets.append(p);
        if (p==failSet) return PCAN_ERROR_ILLPARAMVAL;
        if (p==PCAN_TRACE_LOCATION) { location=QString::fromLocal8Bit(static_cast<char*>(v)); return PCAN_ERROR_OK; }
#ifdef Q_OS_WIN
        if (p==PCAN_RECEIVE_EVENT) { receiveEvent=*static_cast<HANDLE*>(v); return PCAN_ERROR_OK; }
#endif
        if (n!=sizeof(DWORD)) return PCAN_ERROR_ILLPARAMVAL;
        values[p]=*static_cast<DWORD*>(v); return PCAN_ERROR_OK;
    }
    TPCANStatus read(TPCANHandle,TPCANMsg* msg,TPCANTimestamp* stamp) override {
        checkThread(); ++reads;
        if (values[PCAN_RECEIVE_STATUS] != PCAN_PARAMETER_ON || records.empty()) return PCAN_ERROR_QRCVEMPTY;
        auto r=records.front(); records.pop_front(); *msg=r.msg; *stamp=r.stamp; return r.result;
    }
    void data(int count) {
        for (int i=0;i<count;++i) {
            Record r; r.msg.ID=0x321; r.msg.LEN=2; r.msg.DATA[0]=BYTE(i); r.msg.DATA[1]=0x55;
            r.stamp={1234,1,567}; records.push_back(r);
        }
    }
};
// The SDK boundary is injected; the actual ConnectionWindow create/Reset,
// model, connection and worker implementations remain production code.
static std::function<std::shared_ptr<FakeApi>()> guiApiFactory;
static QList<std::shared_ptr<FakeApi>> guiApis;
static QString guiCaptureRoot;
CANConnection* CanConFactory::create(CANCon::type type, QString port, QString,
                                     int, int bitrate, bool fd, int, bool, bool active)
{
    if (type!=CANCon::PCAN_BASIC || fd || !active || !guiApiFactory) return nullptr;
    auto api=guiApiFactory(); guiApis.append(api);
    return new PCANBasicConnection(port,bitrate,guiCaptureRoot,api);
}
static void worker(PCANBasicConnection& c, const std::function<void()>& f)
{ QMetaObject::invokeMethod(&c,f,Qt::BlockingQueuedConnection); }
static QByteArray journal(PCANBasicConnection& c)
{ QFile f(QDir(c.sessionDirectory()).filePath("events.txt")); if (!f.open(QIODevice::ReadOnly)) return {}; return f.readAll(); }

class PcanTest : public QObject
{
    Q_OBJECT
    QTemporaryDir isolatedSettings;
private slots:
    void initTestCase() {
        QVERIFY(isolatedSettings.isValid());
        QCoreApplication::setOrganizationName("BlueV8D2Regression");
        QCoreApplication::setApplicationName("IsolatedPcanQtTest");
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,isolatedSettings.path());
        QSettings cfg; cfg.setValue("Main/SaveRestoreConnections",false);
        cfg.setValue("Main/SaveRestorePositions",false); cfg.setValue("Main/TimeClock",false);
    }
    void guiCreationAndReset_data() {
        QTest::addColumn<QString>("fault");
        for (const auto* name : {"dll","initialize","trace","none"}) QTest::newRow(name)<<QString(name);
    }
    void guiCreationAndReset() {
        QFETCH(QString,fault); QTemporaryDir dir;
        guiCaptureRoot=dir.path(); guiApis.clear();
        guiApiFactory=[&] {
            auto api=std::make_shared<FakeApi>();
            if (fault=="dll") api->loadOK=false;
            if (fault=="initialize") api->initResult=PCAN_ERROR_ILLHW;
            if (fault=="trace") api->failSet=PCAN_TRACE_STATUS;
            return api;
        };
        ConnectionWindow window;
        // This fixture does not listen for remote-device discovery or restore
        // saved adapters. No native CAN call can pass the injected factory.
        window.rxBroadcastGVRET->close(); window.rxBroadcastKayak->close();
        auto cleanup=qScopeGuard([&] {
            while (window.connModel->rowCount()) {
                window.ui->tableConnections->selectRow(0); window.handleRemoveConn();
            }
            guiApiFactory={}; guiApis.clear(); guiCaptureRoot.clear();
        });
        auto* first=window.create(CANCon::PCAN_BASIC,"PCAN_USBBUS1",{},0,250000,false,0,true,true);
        QVERIFY(first); window.connModel->add(first); window.ui->tableConnections->selectRow(0);
        auto label=[&] { return window.connModel->data(window.connModel->index(0,5),Qt::DisplayRole).toString(); };
        QCOMPARE(window.connModel->data(window.connModel->index(0,3),Qt::DisplayRole).toInt(),250000);
        if (fault=="none") { QCOMPARE(first->getStatus(),CANCon::CONNECTED); QVERIFY(label().contains("completeness UNKNOWN")); }
        else { QCOMPARE(first->getStatus(),CANCon::NOT_CONNECTED); QVERIFY(label().startsWith("Not Connected")); QVERIFY(label().contains("FAILED/UNKNOWN")); }
        QPointer<CANConnection> old=first;
        window.handleResetConn(); QCoreApplication::processEvents();
        QVERIFY(old.isNull()); QCOMPARE(guiApis.size(),2); QCOMPARE(window.connModel->rowCount(),1);
        auto* reset=static_cast<PCANBasicConnection*>(window.connModel->getAtIdx(0));
        QCOMPARE(reset->requestedBitrate(),250000);
        QCOMPARE(window.connModel->data(window.connModel->index(0,3),Qt::DisplayRole).toInt(),250000);
        if (fault=="none") { QCOMPARE(reset->getStatus(),CANCon::CONNECTED); QVERIFY(label().contains("completeness UNKNOWN")); }
        else { QCOMPARE(reset->getStatus(),CANCon::NOT_CONNECTED); QVERIFY(label().startsWith("Not Connected")); QVERIFY(label().contains("FAILED/UNKNOWN")); }
        QVERIFY(!label().contains("completeness COMPLETE"));
    }
    void guiResetBlockedOnUncertainRelease() {
        QTemporaryDir dir; guiCaptureRoot=dir.path(); guiApis.clear();
        guiApiFactory=[] { return std::make_shared<FakeApi>(); };
        ConnectionWindow window; window.rxBroadcastGVRET->close(); window.rxBroadcastKayak->close();
        auto cleanup=qScopeGuard([&] {
            if (window.connModel->rowCount()) {
                auto* current=static_cast<PCANBasicConnection*>(window.connModel->getAtIdx(0));
                worker(*current,[&] { for (const auto& api : guiApis) api->uninitResult=PCAN_ERROR_OK; });
                window.ui->tableConnections->selectRow(0); window.handleRemoveConn();
            }
            guiApiFactory={}; guiApis.clear(); guiCaptureRoot.clear();
        });
        auto* c=static_cast<PCANBasicConnection*>(window.create(CANCon::PCAN_BASIC,"PCAN_USBBUS1",{},0,250000,false,0,true,true));
        QVERIFY(c); window.connModel->add(c); window.ui->tableConnections->selectRow(0);
        worker(*c,[&] { guiApis[0]->uninitResult=PCAN_ERROR_ILLHW; });
        QPointer<PCANBasicConnection> old=c;
        window.handleResetConn(); QCoreApplication::processEvents();
        QVERIFY(!old.isNull()); QCOMPARE(window.connModel->getAtIdx(0),static_cast<CANConnection*>(c));
        QCOMPARE(guiApis.size(),1); QCOMPARE(guiApis[0]->initializes.load(),1); QCOMPARE(guiApis[0]->uninitializes.load(),1);
        QVERIFY(c->resourceReleaseUnknown()); QCOMPARE(c->getStatus(),CANCon::NOT_CONNECTED);
        const auto label=window.connModel->data(window.connModel->index(0,5),Qt::DisplayRole).toString();
        QVERIFY(label.contains("FAILED/UNKNOWN")); QVERIFY(label.contains("release UNKNOWN; Reset blocked"));
    }
    void startFailures_data() {
        QTest::addColumn<QString>("fault");
        for (auto name : {"dll","occupied","listen_set","listen_get","listen_mismatch","post_listen","initialize","initialize_caution",
                          "receive_set","receive_get","receive_mismatch","rtr_set","rtr_get","rtr_mismatch",
                          "error_get","error_mismatch","status_get","status_mismatch","error_frames","status_frames","trace_location","trace_size","trace_configure","trace_enable","trace_verify"})
            QTest::newRow(name)<<QString(name);
    }
    void startFailures() {
        QFETCH(QString,fault); QTemporaryDir dir; QVERIFY(dir.isValid());
        auto api=std::make_shared<FakeApi>();
        if(fault=="dll") api->loadOK=false;
        if(fault=="occupied") api->values[PCAN_CHANNEL_CONDITION]=PCAN_CHANNEL_OCCUPIED;
        if(fault=="listen_set") api->failSet=PCAN_LISTEN_ONLY;
        if(fault=="listen_get") api->failGet=PCAN_LISTEN_ONLY;
        if(fault=="listen_mismatch") api->mismatch=PCAN_LISTEN_ONLY;
        if(fault=="post_listen") api->postListenMismatch=true;
        if(fault=="initialize") api->initResult=PCAN_ERROR_ILLHW;
        if(fault=="initialize_caution") api->initResult=PCAN_ERROR_CAUTION;
        if(fault=="error_frames") api->failSet=PCAN_ALLOW_ERROR_FRAMES;
        if(fault=="status_frames") api->failSet=PCAN_ALLOW_STATUS_FRAMES;
        if(fault=="trace_location") api->failSet=PCAN_TRACE_LOCATION;
        if(fault=="trace_size") api->failSet=PCAN_TRACE_SIZE;
        if(fault=="trace_configure") api->failSet=PCAN_TRACE_CONFIGURE;
        if(fault=="trace_enable") api->failSet=PCAN_TRACE_STATUS;
        if(fault=="trace_verify") api->mismatch=PCAN_TRACE_STATUS;
        for (const auto entry : {qMakePair(QString("receive"),PCAN_RECEIVE_STATUS),
                                qMakePair(QString("rtr"),PCAN_ALLOW_RTR_FRAMES),
                                qMakePair(QString("error"),PCAN_ALLOW_ERROR_FRAMES),
                                qMakePair(QString("status"),PCAN_ALLOW_STATUS_FRAMES)}) {
            if (fault==entry.first+"_set") api->failSet=entry.second;
            if (fault==entry.first+"_get") api->failGet=entry.second;
            if (fault==entry.first+"_mismatch") api->mismatch=entry.second;
        }
        PCANBasicConnection c("PCAN_USBBUS1",500000,dir.path(),api);
        c.start(); QCOMPARE(c.getStatus(),CANCon::NOT_CONNECTED); QVERIFY(c.hasCaptureFailure());
        c.stop(); QVERIFY(!api->wrongThread);
        const bool before=fault=="dll" || fault=="occupied" || fault.startsWith("listen_");
        QCOMPARE(api->initializes.load(),before ? 0 : 1);
        QCOMPARE(api->uninitializes.load(),(before || fault=="initialize") ? 0 : 1);
        QVERIFY(journal(c).contains("FAILED/UNKNOWN")); QVERIFY(c.getQueue().peek()==nullptr);
    }
    void unsafeFlushReservationCounterexample() {
        // Deterministic replay of the old manager's flush between get()/queue().
        // No concurrent memory access: this demonstrates the broken index contract.
        LFQueue<CommFrame> q; QVERIFY(q.setSize(4));
        q.get()->setFrameId(0x111); q.queue();
        auto* reserved=q.get(); QVERIFY(reserved); reserved->setFrameId(0x222);
        q.flush(); q.queue();
        QVERIFY(q.peek()); QCOMPARE(q.peek()->frameId(),quint32(0x111));
        QVERIFY(q.peek()->frameId()!=quint32(0x222));
        qInfo("COUNTEREXAMPLE old flush publishes the wrong slot while producer holds a reservation");
    }
    void resetTimeBasisDuringPcanReservation() {
        QTemporaryDir dir; auto api=std::make_shared<FakeApi>();
        PCANBasicConnection c("PCAN_USBBUS1",500000,dir.path(),api,4);
        auto* manager=CANConManager::getInstance(); manager->add(&c);
        auto remove=qScopeGuard([&] { manager->remove(&c); });
        c.start();
        worker(c,[&] { c.getQueue().get()->setFrameId(0x111); c.getQueue().queue(); });
        QSemaphore reserved, resume;
        bool slotPresent=false;
        // The callback really runs on PCAN's producer thread and holds its slot.
        QVERIFY(QMetaObject::invokeMethod(&c,[&] {
            auto* slot=c.getQueue().get(); slotPresent=slot!=nullptr;
            if (slot) slot->setFrameId(0x222);
            reserved.release(); resume.acquire();
            if (slot) c.getQueue().queue();
        },Qt::QueuedConnection));
        bool resumed=false;
        auto unblock=qScopeGuard([&] { if (!resumed) resume.release(); worker(c,[] {}); });
        QVERIFY(reserved.tryAcquire(1,3000)); QVERIFY(slotPresent);
        manager->resetTimeBasis();
        QVERIFY(!c.getQueue().peek());
        resume.release(); resumed=true; worker(c,[] {});
        QVERIFY(c.getQueue().peek()); QCOMPARE(c.getQueue().peek()->frameId(),quint32(0x222));
        c.getQueue().dequeue(); QVERIFY(!c.getQueue().peek());
        // Exercise index wrap/fullness after the reset as well.
        for (int i=0;i<8;++i) {
            worker(c,[&] { auto* slot=c.getQueue().get(); QVERIFY(slot); slot->setFrameId(quint32(i)); c.getQueue().queue(); });
            QVERIFY(c.getQueue().peek()); QCOMPARE(c.getQueue().peek()->frameId(),quint32(i)); c.getQueue().dequeue();
        }
        QCOMPARE(api->initializes.load(),1); QCOMPARE(api->values[PCAN_TRACE_STATUS],DWORD(PCAN_PARAMETER_ON));
        QCOMPARE(c.getStatus(),CANCon::CONNECTED); QVERIFY(!c.hasCaptureFailure());
        c.stop(); QVERIFY(journal(c).contains("completeness=UNKNOWN"));
    }
    void creationAndStartupState_data() {
        QTest::addColumn<QString>("fault");
        for (const auto* name : {"dll","initialize","trace","directory","none"}) QTest::newRow(name)<<QString(name);
    }
    void creationAndStartupState() {
        QFETCH(QString,fault); QTemporaryDir dir; QTemporaryFile file; QVERIFY(file.open());
        auto api=std::make_shared<FakeApi>();
        if (fault=="dll") api->loadOK=false;
        if (fault=="initialize") api->initResult=PCAN_ERROR_ILLHW;
        if (fault=="trace") api->failSet=PCAN_TRACE_STATUS;
        PCANBasicConnection c("PCAN_USBBUS1",250000,fault=="directory" ? file.fileName() : dir.path(),api);
        CANConnectionModel model; model.add(&c); auto remove=qScopeGuard([&] { model.remove(&c); });
        QSignalSpy states(&c,&CANConnection::status);
        auto label=[&] { return model.data(model.index(0,5),Qt::DisplayRole).toString(); };
        QCOMPARE(c.requestedBitrate(),250000); QCOMPARE(model.data(model.index(0,3),Qt::DisplayRole).toInt(),250000);
        QCOMPARE(c.getStatus(),CANCon::NOT_CONNECTED); QVERIFY(label().startsWith("Not Connected"));
        CANBus bus; QVERIFY(!c.getBusSettings(0,bus)); QCOMPARE(api->initializes.load(),0);
        c.start();
        if (fault=="none") { QCOMPARE(c.getStatus(),CANCon::CONNECTED); QVERIFY(label().contains("completeness UNKNOWN")); }
        else {
            QCOMPARE(c.getStatus(),CANCon::NOT_CONNECTED); QVERIFY(c.hasCaptureFailure());
            QVERIFY(label().startsWith("Not Connected")); QVERIFY(label().contains("FAILED/UNKNOWN"));
            QVERIFY(!c.getBusSettings(0,bus));
            for (const auto& args : states) QVERIFY(qvariant_cast<CANConStatus>(args[0]).conStatus!=CANCon::CONNECTED);
        }
        c.stop(); QCOMPARE(c.requestedBitrate(),250000);
        QCOMPARE(model.data(model.index(0,3),Qt::DisplayRole).toInt(),250000);
        QVERIFY(label().startsWith("Not Connected"));
    }
    void receiveConfigurationFromDisabledState() {
        QTemporaryDir dir; auto api=std::make_shared<FakeApi>();
        api->values[PCAN_RECEIVE_STATUS]=PCAN_PARAMETER_OFF;
        api->values[PCAN_ALLOW_RTR_FRAMES]=PCAN_PARAMETER_OFF;
        PCANBasicConnection c("PCAN_USBBUS1",500000,dir.path(),api); c.start();
        QCOMPARE(c.getStatus(),CANCon::CONNECTED);
        worker(c,[&] {
            for (auto p : {PCAN_RECEIVE_STATUS,PCAN_ALLOW_RTR_FRAMES,PCAN_ALLOW_ERROR_FRAMES,PCAN_ALLOW_STATUS_FRAMES}) {
                QVERIFY(api->sets.contains(p)); QCOMPARE(api->values[p],DWORD(PCAN_PARAMETER_ON));
            }
            FakeApi::Record r; r.msg.ID=0x123; r.msg.MSGTYPE=PCAN_MESSAGE_RTR; r.msg.LEN=8;
            api->records.push_back(r); c.drain();
        });
        QVERIFY(c.getQueue().peek()); QCOMPARE(c.getQueue().peek()->frameType(),CommFrame::RemoteRequestFrame);
        c.stop(); QVERIFY(!api->wrongThread);
    }
    void preTraceArrivalRemainsUnknown() {
        QTemporaryDir dir; auto api=std::make_shared<FakeApi>(); bool beforeTrace=false;
        api->initializedHook=[&] { beforeTrace=api->values[PCAN_TRACE_STATUS]!=PCAN_PARAMETER_ON; api->data(1); };
        PCANBasicConnection c("PCAN_USBBUS1",500000,dir.path(),api); c.start();
        QVERIFY(beforeTrace); QVERIFY(c.getQueue().peek());
        c.stop(); auto log=journal(c);
        QVERIFY(log.contains("initial pre-Trace interval not covered")); QVERIFY(log.contains("completeness=UNKNOWN"));
        QVERIFY(!log.contains("completeness=COMPLETE"));
    }
    void boundedStopLeavesTailUnknown() {
        QTemporaryDir dir; auto api=std::make_shared<FakeApi>();
        PCANBasicConnection c("PCAN_USBBUS1",500000,dir.path(),api,6002); c.start();
        int pending=-1, drained=-1;
        worker(c,[&] { api->data(5000); const int before=api->reads; c.stop(); drained=api->reads-before; pending=int(api->records.size()); });
        QCOMPARE(drained,4096); QCOMPARE(pending,904); QCOMPARE(api->uninitializes.load(),1);
        QCOMPARE(c.getStatus(),CANCon::NOT_CONNECTED); QVERIFY(!c.hasCaptureFailure());
        const auto log=journal(c); QVERIFY(log.contains("unread tail/arrivals at stop not guaranteed"));
        QVERIFY(log.contains("completeness=UNKNOWN"));
    }
    void releaseFaults_data() {
        QTest::addColumn<QString>("fault");
        for (const auto* name : {"trace_disable","trace_readback","uninitialize","unregister_event"}) QTest::newRow(name)<<QString(name);
    }
    void releaseFaults() {
        QFETCH(QString,fault);
#ifndef Q_OS_WIN
        if (fault=="unregister_event") QSKIP("Windows receive event ownership only");
#endif
        QTemporaryDir dir; auto api=std::make_shared<FakeApi>();
        auto c=std::make_unique<PCANBasicConnection>("PCAN_USBBUS1",500000,dir.path(),api); c->start();
        worker(*c,[&] {
            if (fault=="trace_disable") api->failSet=PCAN_TRACE_STATUS;
            if (fault=="trace_readback") api->mismatch=PCAN_TRACE_STATUS;
            if (fault=="uninitialize") api->uninitResult=PCAN_ERROR_ILLHW;
#ifdef Q_OS_WIN
            if (fault=="unregister_event") api->failSet=PCAN_RECEIVE_EVENT;
#endif
        });
#ifdef Q_OS_WIN
        HANDLE retained=c->mReceiveEvent;
#endif
        c->stop(); QVERIFY(c->hasCaptureFailure()); QCOMPARE(c->getStatus(),CANCon::NOT_CONNECTED);
#ifdef Q_OS_WIN
        if (fault=="uninitialize") {
            DWORD flags=0; QVERIFY(GetHandleInformation(retained,&flags));
            QCOMPARE(c->mReceiveEvent,static_cast<void*>(retained));
        } else { QCOMPARE(c->mReceiveEvent,static_cast<void*>(nullptr)); }
#endif
        QVERIFY(journal(*c).contains("FAILED/UNKNOWN"));
        if (fault=="uninitialize") {
            const auto session=c->sessionDirectory(); c->start();
            QCOMPARE(api->initializes.load(),1); QCOMPARE(c->sessionDirectory(),session);
            QVERIFY(journal(*c).contains("resource release UNKNOWN"));
            worker(*c,[&] { api->uninitResult=PCAN_ERROR_OK; c->release(); });
            QVERIFY(!c->resourceReleaseUnknown());
#ifdef Q_OS_WIN
            QCOMPARE(c->mReceiveEvent,static_cast<void*>(nullptr));
#endif
            c.reset(); QCOMPARE(api->uninitializes.load(),2);
        }
    }
    void journalWriteFailures_data() {
        QTest::addColumn<QString>("phase");
        for (const auto* name : {"startup","display_drop","stop"}) QTest::newRow(name)<<QString(name);
    }
    void journalWriteFailures() {
        QFETCH(QString,phase); QTemporaryDir dir; auto api=std::make_shared<FakeApi>();
        PCANBasicConnection c("PCAN_USBBUS1",500000,dir.path(),api,2);
        auto denyWrites=[&] { c.mEvents.close(); QVERIFY(c.mEvents.open(QIODevice::ReadOnly)); };
        if (phase=="startup") api->initializedHook=denyWrites;
        QSignalSpy errors(&c,&CANConnection::error);
        c.start();
        if (phase=="display_drop") worker(c,[&] { denyWrites(); api->data(3); c.drain(); });
        if (phase=="stop") { worker(c,denyWrites); c.stop(); }
        QCOMPARE(c.getStatus(),CANCon::NOT_CONNECTED); QVERIFY(c.hasCaptureFailure());
        QVERIFY(!errors.isEmpty()); QCOMPARE(api->uninitializes.load(),1);
        c.stop();
    }
    void receiveAndBackpressure() {
        QTemporaryDir dir; auto api=std::make_shared<FakeApi>(); api->data(10000);
        PCANBasicConnection c("PCAN_USBBUS1",500000,dir.path(),api,4);
        c.start(); QTRY_VERIFY_WITH_TIMEOUT(api->reads.load()>=10001,3000);
        QCOMPARE(c.getStatus(),CANCon::CONNECTED); QCOMPARE(c.displayDroppedFrames(),quint64(9997));
        QVERIFY(api->listenBeforeInit);
        auto* frame=c.getQueue().peek(); QVERIFY(frame); QCOMPARE(frame->frameId(),quint32(0x321));
        QCOMPARE(frame->payload(),QByteArray::fromHex("0055"));
        QCOMPARE(frame->timeStamp().seconds()*1000000+frame->timeStamp().microSeconds(),qint64(4294968530567LL));
        c.getQueue().dequeue();
        worker(c,[&] { api->data(1); });
        QTRY_VERIFY_WITH_TIMEOUT(api->reads.load()>=10003,1000);
        c.stop(); QVERIFY(!api->wrongThread); QCOMPARE(api->uninitializes.load(),1);
        QVERIFY(journal(c).contains("displayDroppedFrames=9997"));
        QVERIFY(journal(c).contains("completeness=UNKNOWN"));
    }
    void visibleIntegrityAndDrops() {
        QTemporaryDir dir; auto api=std::make_shared<FakeApi>(); api->data(5);
        PCANBasicConnection c("PCAN_USBBUS1",500000,dir.path(),api,4);
        CANConnectionModel model;
        model.add(&c);
        auto remove=qScopeGuard([&] { model.remove(&c); });
        c.start();
        QCOMPARE(model.data(model.index(0,0),Qt::DisplayRole).toString(),QString("PCAN-Basic passive"));
        auto label=model.data(model.index(0,5),Qt::DisplayRole).toString();
        QVERIFY(label.contains("completeness UNKNOWN")); QVERIFY(label.contains("display dropped 2"));
        worker(c,[&] { api->currentStatus=PCAN_ERROR_QOVERRUN; });
        QTRY_VERIFY_WITH_TIMEOUT(c.hasCaptureFailure(),1200);
        label=model.data(model.index(0,5),Qt::DisplayRole).toString(); QVERIFY(label.contains("FAILED/UNKNOWN"));
        c.stop();
    }
    void traceConfigurationAndIndependentSessions() {
        QTemporaryDir dir; auto api=std::make_shared<FakeApi>();
        PCANBasicConnection c("PCAN_USBBUS1",500000,dir.path(),api);
        c.start(); const auto first=c.sessionDirectory();
        QCOMPARE(api->location,QDir::toNativeSeparators(first));
        worker(c,[&] {
            QCOMPARE(api->values[PCAN_TRACE_CONFIGURE],DWORD(TRACE_FILE_SEGMENTED));
            QCOMPARE(api->values[PCAN_TRACE_SIZE],DWORD(100));
            QCOMPARE(api->values[PCAN_TRACE_STATUS],DWORD(PCAN_PARAMETER_ON));
            QCOMPARE(api->values[PCAN_ALLOW_ERROR_FRAMES],DWORD(PCAN_PARAMETER_ON));
            QCOMPARE(api->values[PCAN_ALLOW_STATUS_FRAMES],DWORD(PCAN_PARAMETER_ON));
        });
        c.start(); QCOMPARE(c.sessionDirectory(),first); // idempotent while active
        c.stop(); c.stop(); QCOMPARE(api->uninitializes.load(),1);
        c.start(); QVERIFY(c.sessionDirectory()!=first); c.stop(); QCOMPARE(api->uninitializes.load(),2);
        QVERIFY(QFile::exists(QDir(first).filePath("events.txt")));
    }
    void transmitRejectedBeforeEcho() {
        QTemporaryDir dir; auto api=std::make_shared<FakeApi>();
        PCANBasicConnection c("PCAN_USBBUS1",500000,dir.path(),api);
        CANConnection* base=&c; CommFrame frame;
        QVERIFY(!base->sendFrame(frame)); QVERIFY(!base->sendFrames({frame,frame}));
        c.start(); QVERIFY(!base->sendFrame(frame)); QVERIFY(!base->sendFrames({frame,frame}));
        worker(c,[&] { QVERIFY(!base->sendFrame(frame)); QVERIFY(!base->sendFrames({frame})); });
        QVERIFY(!c.getQueue().peek()); c.stop();
    }
    void errors_data() {
        QTest::addColumn<quint32>("code"); QTest::addColumn<bool>("fatal");
        QTest::newRow("controller_overrun")<<quint32(PCAN_ERROR_OVERRUN)<<false;
        QTest::newRow("driver_overrun")<<quint32(PCAN_ERROR_QOVERRUN)<<false;
        QTest::newRow("combined_overrun_empty")<<quint32(PCAN_ERROR_QOVERRUN|PCAN_ERROR_QRCVEMPTY)<<true;
        QTest::newRow("busoff")<<quint32(PCAN_ERROR_BUSOFF)<<true;
        QTest::newRow("disconnect")<<quint32(PCAN_ERROR_ILLHW)<<true;
    }
    void errors() {
        QFETCH(quint32,code); QFETCH(bool,fatal); QTemporaryDir dir; auto api=std::make_shared<FakeApi>();
        FakeApi::Record r; r.result=code; api->records.push_back(r); api->data(1);
        PCANBasicConnection c("PCAN_USBBUS1",500000,dir.path(),api); c.start();
        QCOMPARE(c.hasCaptureFailure(),true); QCOMPARE(c.getStatus(),fatal ? CANCon::NOT_CONNECTED : CANCon::CONNECTED);
        if(!fatal) QVERIFY(c.getQueue().peek()); // loss indicators must not starve reception
        c.stop(); QVERIFY(journal(c).contains(QByteArray::number(code,16).rightJustified(8,'0')));
    }
    void healthFramesAndRemote() {
        QTemporaryDir dir; auto api=std::make_shared<FakeApi>();
        FakeApi::Record r; r.msg.MSGTYPE=PCAN_MESSAGE_STATUS; r.msg.LEN=0; r.msg.DATA[3]=PCAN_ERROR_BUSLIGHT;
        r.result=PCAN_ERROR_BUSLIGHT; r.stamp={44,2,99}; api->records.push_back(r);
        r={}; r.msg.MSGTYPE=PCAN_MESSAGE_ERRFRAME; r.msg.LEN=4; r.msg.DATA[2]=12; r.msg.DATA[3]=34; api->records.push_back(r);
        r={}; r.msg.MSGTYPE=PCAN_MESSAGE_RTR|PCAN_MESSAGE_EXTENDED; r.msg.ID=0x1fffffff; r.msg.LEN=8; api->records.push_back(r);
        PCANBasicConnection c("PCAN_USBBUS1",500000,dir.path(),api); c.start();
        auto* frame=c.getQueue().peek(); QVERIFY(frame); QCOMPARE(frame->frameType(),CommFrame::ErrorFrame); c.getQueue().dequeue();
        frame=c.getQueue().peek(); QVERIFY(frame); QCOMPARE(frame->payload().toHex(),QByteArray("00000c2200000000")); c.getQueue().dequeue();
        frame=c.getQueue().peek(); QVERIFY(frame); QCOMPARE(frame->frameType(),CommFrame::RemoteRequestFrame);
        QCOMPARE(frame->payload().size(),8); QCOMPARE(frame->frameId(),quint32(0x1fffffff));
        c.stop(); QVERIFY(journal(c).contains("hw_overflow=2 hw_micros=99")); QVERIFY(journal(c).contains("len=0 data8="));
    }
    void watchdogTraceFailure() {
        QTemporaryDir dir; auto api=std::make_shared<FakeApi>();
        PCANBasicConnection c("PCAN_USBBUS1",500000,dir.path(),api); c.start();
        worker(c,[&] { api->values[PCAN_TRACE_STATUS]=PCAN_PARAMETER_OFF; });
        QTRY_COMPARE_WITH_TIMEOUT(c.getStatus(),CANCon::NOT_CONNECTED,1200);
        c.stop(); QVERIFY(c.hasCaptureFailure()); QVERIFY(journal(c).contains("Trace inactive/failed"));
        QCOMPARE(api->uninitializes.load(),1);
    }
    void watchdogDisconnect() {
        QTemporaryDir dir; auto api=std::make_shared<FakeApi>();
        PCANBasicConnection c("PCAN_USBBUS1",500000,dir.path(),api); c.start();
        worker(c,[&] { api->currentStatus=PCAN_ERROR_ILLHW; });
        QTRY_COMPARE_WITH_TIMEOUT(c.getStatus(),CANCon::NOT_CONNECTED,1200);
        c.stop(); QVERIFY(journal(c).contains("CAN_GetStatus"));
    }
    void displaySuspendKeepsReceiver() {
        QTemporaryDir dir; auto api=std::make_shared<FakeApi>();
        PCANBasicConnection c("PCAN_USBBUS1",500000,dir.path(),api); c.start(); c.suspend(true);
        worker(c,[&] { api->data(20); });
        QTRY_COMPARE_WITH_TIMEOUT(c.displayDroppedFrames(),quint64(20),1200);
        QVERIFY(!c.getQueue().peek()); QCOMPARE(c.getStatus(),CANCon::CONNECTED);
        c.suspend(false); c.stop(); QVERIFY(journal(c).contains("display suspended"));
    }
    void immutablePassiveSettings() {
        QTemporaryDir dir; auto api=std::make_shared<FakeApi>();
        PCANBasicConnection c("PCAN_USBBUS1",500000,dir.path(),api); c.start();
        CANBus bus; QVERIFY(c.getBusSettings(0,bus)); QVERIFY(bus.isListenOnly());
        bus.setListenOnly(false); bus.setCanFD(true); c.setBusSettings(0,bus);
        QVERIFY(c.getBusSettings(0,bus)); QVERIFY(bus.isListenOnly()); QVERIFY(!bus.isCanFD());
        QCOMPARE(api->initializes.load(),1); c.stop();
    }
    void invalidChannelAndBitrate() {
        QTemporaryDir dir;
        for(const auto port : {QString("PCAN_USBBUS2"),QString("PCAN_USBBUS1")}) {
            auto api=std::make_shared<FakeApi>();
            PCANBasicConnection c(port,port.endsWith('2') ? 500000 : 123456,dir.path(),api); c.start(); c.stop();
            QVERIFY(c.hasCaptureFailure()); QCOMPARE(api->initializes.load(),0);
        }
    }
    void sessionDirectoryFailure() {
        QTemporaryFile file; QVERIFY(file.open()); auto api=std::make_shared<FakeApi>();
        PCANBasicConnection c("PCAN_USBBUS1",500000,file.fileName(),api); c.start(); c.stop();
        QVERIFY(c.hasCaptureFailure()); QCOMPARE(api->initializes.load(),0);
    }
    void failedReleaseIsRecorded() {
        QTemporaryDir dir; auto api=std::make_shared<FakeApi>();
        PCANBasicConnection c("PCAN_USBBUS1",500000,dir.path(),api); c.start();
        worker(c,[&] { api->uninitResult=PCAN_ERROR_ILLHW; }); c.stop();
        QVERIFY(c.hasCaptureFailure()); QVERIFY(journal(c).contains("resource release UNKNOWN"));
        worker(c,[&] { api->uninitResult=PCAN_ERROR_OK; }); // destructor retries cleanup once
    }
    void journalFailureStopsCapture() {
        QTemporaryDir dir; auto api=std::make_shared<FakeApi>();
        PCANBasicConnection c("PCAN_USBBUS1",500000,dir.path(),api); c.start();
        // Force an actual QFile write failure; the error signal remains the fallback evidence.
        worker(c,[&] { c.mEvents.close(); });
        c.suspend(true);
        QCOMPARE(c.getStatus(),CANCon::NOT_CONNECTED); QVERIFY(c.hasCaptureFailure());
        QCOMPARE(api->uninitializes.load(),1); c.stop();
    }
    void destructorReleasesWithoutExplicitStop() {
        QTemporaryDir dir; auto api=std::make_shared<FakeApi>();
        {
            PCANBasicConnection c("PCAN_USBBUS1",500000,dir.path(),api); c.start();
            QCOMPARE(api->uninitializes.load(),0);
        }
        QCOMPARE(api->uninitializes.load(),1); QVERIFY(!api->wrongThread);
    }
    void trc11Records() {
        QTemporaryFile file; QVERIFY(file.open());
        file.write(";$FILEVERSION=1.1\n1) 1059.9 Rx 0300 2 11 22\n2) 1283.2 Tx 0400 0\n3) 1346.8 Warng FFFFFFFF 4 00 00 00 04 BUSLIGHT\n4) 1349.2 Error 0008 4 00 19 08 08\n5) 1352.7 Rx 0100 3 RTR\n6) 1353.0 Rx 1FFFFFFF 1 FF\n"); file.flush();
        QVector<CommFrame> frames; QVERIFY(FrameFileIO::loadPCANFile(file.fileName(),&frames)); QCOMPARE(frames.size(),6);
        for (const auto& frame : frames) QVERIFY(frame.isValid());
        QVERIFY(frames[0].isReceived()); // getter name checked by real compilation
        QCOMPARE(frames[1].frameType(),CommFrame::CANDataFrame);
        QVERIFY(!frames[1].isReceived());
        QCOMPARE(frames[2].frameType(),CommFrame::ErrorFrame); QCOMPARE(frames[2].payload().toHex(),QByteArray("ffffffff00000004"));
        QCOMPARE(frames[3].frameType(),CommFrame::ErrorFrame); QCOMPARE(frames[3].payload().toHex(),QByteArray("0000000800190808"));
        QCOMPARE(frames[4].frameType(),CommFrame::RemoteRequestFrame); QCOMPARE(frames[4].payload().size(),3);
        QCOMPARE(frames[4].timeStamp().seconds()*1000000+frames[4].timeStamp().microSeconds(),qint64(1352700));
        QCOMPARE(frames[5].frameId(),quint32(0x1fffffff)); QVERIFY(frames[5].hasExtendedFrameFormat());
    }
    void trc11Malformed_data() {
        QTest::addColumn<QByteArray>("line");
        QTest::newRow("truncated")<<QByteArray("1) 1 Rx 0123 2 00");
        QTest::newRow("bad_dlc")<<QByteArray("1) 1 Rx 0123 9 RTR");
        QTest::newRow("bad_byte")<<QByteArray("1) 1 Rx 0123 1 XX");
        QTest::newRow("bad_time")<<QByteArray("1) NaN Rx 0123 0");
        QTest::newRow("not_can_id")<<QByteArray("1) 1 Rx FFFFFFFF 0");
    }
    void trc11Malformed() {
        QFETCH(QByteArray,line); QTemporaryFile file; QVERIFY(file.open()); file.write(";$FILEVERSION=1.1\n"+line+"\n"); file.flush();
        QVector<CommFrame> frames; QVERIFY(!FrameFileIO::loadPCANFile(file.fileName(),&frames)); QVERIFY(frames.isEmpty());
    }
    void windowsNativeDllLoader() {
#ifdef Q_OS_WIN
        if (qEnvironmentVariableIntValue("BLUEV8_PCAN_DLL_SMOKE") != 1)
            QSKIP("Set BLUEV8_PCAN_DLL_SMOKE=1 and supply the pinned x64 DLL for this loader check");
        QTemporaryDir dir;
        // Exercise the actual NativeApi/QLibrary constructor and six export resolutions.
        // No start(): no Initialize/GetValue/device operation is called on the native DLL.
        PCANBasicConnection c("PCAN_USBBUS1",500000,dir.path());
        QVERIFY(c.mApi);
        QVERIFY2(c.mApi->available(), qPrintable(c.mApi->loadError()));
        QCOMPARE(c.getStatus(), CANCon::NOT_CONNECTED);
#else
        QSKIP("Native PCANBasic.dll loading requires Windows x64");
#endif
    }
    void windowsReceiveEvent() {
#ifdef Q_OS_WIN
        QTemporaryDir dir; auto api=std::make_shared<FakeApi>();
        PCANBasicConnection c("PCAN_USBBUS1",500000,dir.path(),api); c.start();
        const int before=api->reads;
        worker(c,[&] { api->data(1); QVERIFY(SetEvent(api->receiveEvent)); });
        QTRY_VERIFY_WITH_TIMEOUT(api->reads.load()>before,150); c.stop();
        QCOMPARE(api->receiveEvent,HANDLE(nullptr));
#else
        QSKIP("Windows HANDLE/QWinEventNotifier requires a Windows x64 runtime");
#endif
    }
};
QTEST_MAIN(PcanTest)
#include "tst_pcan.moc"
