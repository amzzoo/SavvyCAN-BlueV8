#ifndef BLUEV8_FAKE_PCAN_API_H
#define BLUEV8_FAKE_PCAN_API_H
// Shared existing SDK boundary fake; no native CAN calls or hardware acceptance.
#include <QThread>
#include <QDir>
#include <QFile>
#include <deque>
#include <map>
#include <atomic>
#include <cstring>
#include <functional>
#include "connections/pcanbasicconnection.h"
class FakeApi : public PCANBasicApi
{
public:
    struct Record { TPCANMsg msg{}; TPCANTimestamp stamp{}; TPCANStatus result=PCAN_ERROR_OK; };
    std::deque<Record> records;
    std::map<TPCANParameter,DWORD> values{{PCAN_CHANNEL_CONDITION,PCAN_CHANNEL_AVAILABLE},
        {PCAN_RECEIVE_STATUS,PCAN_PARAMETER_ON}, {PCAN_ALLOW_RTR_FRAMES,PCAN_PARAMETER_ON},
        {PCAN_ALLOW_STATUS_FRAMES,PCAN_PARAMETER_ON}, {PCAN_ALLOW_ERROR_FRAMES,PCAN_PARAMETER_OFF}};
    std::function<void()> initializedHook;
    std::function<void()> uninitializeHook;
    std::function<void()> readHook;
    std::function<void(TPCANParameter)> getHook;
    bool traceStaysOn=false;
    bool traceOutputEnabled=true, traceFileCreated=false;
    // What the modelled driver writes into its Trace file (not a TRC encoding unless a test sets one).
    QByteArray traceContent="fake PCAN Trace bytes";
    bool continuousData=false;
    std::map<TPCANParameter,QByteArray> texts; // issue #2 identity strings (API/channel version, names)
    QList<TPCANParameter> sets;
    QString location;
    QString locationReadback = QStringLiteral("C:\\elsewhere"); // returned when mismatch==PCAN_TRACE_LOCATION
    enum { LocationTerminated, LocationUnterminated, LocationFillsBuffer } locationTerminator=LocationTerminated;
    std::atomic<int> initializes{0}, uninitializes{0}, reads{0};
    std::atomic<TPCANBaudrate> initializedBitrate{0};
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
    bool installed=false; int reloads=0; // issue #22: the driver was installed after a failed load
    bool reload() override { ++reloads; loadOK = loadOK || installed; return loadOK; }
    QString loadError() const override { return "injected DLL unavailable"; }
    TPCANStatus initialize(TPCANHandle c,TPCANBaudrate b) override {
        checkThread(); ++initializes; initializedBitrate=b;
        listenBeforeInit=c==PCAN_USBBUS1 && b==PCAN_BAUD_500K && values[PCAN_LISTEN_ONLY]==PCAN_PARAMETER_ON;
        if (initializedHook) initializedHook();
        return initResult;
    }
    TPCANStatus uninitialize(TPCANHandle) override {
        checkThread(); ++uninitializes;
        if (uninitializeHook) uninitializeHook();
        return uninitResult;
    }
    TPCANStatus status(TPCANHandle) override { checkThread(); return currentStatus; }
    TPCANStatus get(TPCANHandle,TPCANParameter p,void* v,DWORD n) override {
        checkThread();
        if (getHook) getHook(p);
        if (p==failGet) return PCAN_ERROR_ILLPARAMTYPE;
        if (p==PCAN_TRACE_LOCATION) { // string parameter: copy with terminator, honor buffer size
            const QByteArray value = p==mismatch ? locationReadback.toLocal8Bit() : location.toLocal8Bit();
            if (n < DWORD(value.size()+1)) return PCAN_ERROR_ILLPARAMVAL;
            if (locationTerminator==LocationFillsBuffer) { memset(v, 'A', n); return PCAN_ERROR_OK; }
            memcpy(v, value.constData(), size_t(value.size() + (locationTerminator==LocationUnterminated ? 0 : 1)));
            return PCAN_ERROR_OK;
        }
        if (const auto t=texts.find(p); t!=texts.end()) {
            if (n < DWORD(t->second.size()+1)) return PCAN_ERROR_ILLPARAMVAL;
            memcpy(v, t->second.constData(), size_t(t->second.size()+1));
            return PCAN_ERROR_OK;
        }
        if (n!=sizeof(DWORD)) return PCAN_ERROR_ILLPARAMVAL;
        *static_cast<DWORD*>(v) = (p==mismatch || (postListenMismatch && initializes && p==PCAN_LISTEN_ONLY)) ? 0 : values[p];
        return PCAN_ERROR_OK;
    }
    TPCANStatus set(TPCANHandle,TPCANParameter p,void* v,DWORD n) override {
        checkThread(); sets.append(p);
        if (p==failSet) return PCAN_ERROR_ILLPARAMVAL;
        if (p==PCAN_TRACE_LOCATION) { location=QString::fromLocal8Bit(static_cast<char*>(v)); traceFileCreated=false; return PCAN_ERROR_OK; }
#ifdef Q_OS_WIN
        if (p==PCAN_RECEIVE_EVENT) { receiveEvent=*static_cast<HANDLE*>(v); return PCAN_ERROR_OK; }
#endif
        if (n!=sizeof(DWORD)) return PCAN_ERROR_ILLPARAMVAL;
        if (!(traceStaysOn && p==PCAN_TRACE_STATUS)) values[p]=*static_cast<DWORD*>(v);
        return PCAN_ERROR_OK;
    }
    TPCANStatus read(TPCANHandle,TPCANMsg* msg,TPCANTimestamp* stamp) override {
        checkThread(); ++reads;
        if (readHook) readHook();
        if (values[PCAN_RECEIVE_STATUS] != PCAN_PARAMETER_ON) return PCAN_ERROR_QRCVEMPTY;
        if (records.empty() && continuousData) data(1);
        if (records.empty()) return PCAN_ERROR_QRCVEMPTY;
        auto r=records.front(); records.pop_front(); *msg=r.msg; *stamp=r.stamp;
        // Model the official driver's file side effect, not its TRC encoding.
        // Trace finalization tests disable this and inject their own file faults.
        if (r.result==PCAN_ERROR_OK && traceOutputEnabled && !traceFileCreated &&
            values[PCAN_TRACE_STATUS]==PCAN_PARAMETER_ON && !location.isEmpty()) {
            QFile trace(QDir(location).filePath("PCAN_USBBUS1.trc"));
            if (trace.open(QIODevice::WriteOnly|QIODevice::Truncate))
                traceFileCreated=trace.write(traceContent)>0 && trace.flush();
        }
        return r.result;
    }
    void data(int count) {
        for (int i=0;i<count;++i) {
            Record r; r.msg.ID=0x321; r.msg.LEN=2; r.msg.DATA[0]=BYTE(i); r.msg.DATA[1]=0x55;
            r.stamp={1234,1,567}; records.push_back(r);
        }
    }
};

#endif
