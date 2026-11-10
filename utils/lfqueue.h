#ifndef LFQUEUE_H
#define LFQUEUE_H

#include <QObject>
#include <QDebug>


/* macros */
#define IS_EMPTY()  (  mWIdx.loadAcquire()             == mRIdx.loadAcquire() )
#define IS_FULL()   ( (mWIdx.loadAcquire()+1)%mSize    == mRIdx.loadAcquire() )


template<class T>
class LFQueue
{
public:
    LFQueue() : mSize(0), mArray(nullptr) { flush(); }

    ~LFQueue() {setSize(0);}

    // Resizing and flushing require the producer and consumer to be stopped.
    bool setSize(int size) {
        if(size<0)
            return false;

        if(mArray) {
            delete[] mArray;
            mArray = nullptr;
        }
        mSize = 0;
        flush();

        if(size>0) {
            mArray = new T[size];
            if(mArray)
                mSize = size;
            return ( mArray != nullptr );
        }

        return true;
    }

    void flush() {
        mRIdx.storeRelease(0);
        mWIdx.storeRelease(0);
    }

    // Consumer only, with no outstanding peek(). Discard the published snapshot
    // without changing the producer's write index or its reserved get() slot.
    // A record published after this snapshot remains available to the consumer.
    void discardPending() {
        mRIdx.storeRelease(mWIdx.loadAcquire());
    }

    // Read-only telemetry; independently sampled indices are not a consistent snapshot.
    // Capacity/storage must remain fixed while any observer is running.
    int approximateDepth() const {
        if (mSize < 2) return 0;
        const int read = mRIdx.loadAcquire(), write = mWIdx.loadAcquire();
        return (write - read + mSize) % mSize;
    }
    int capacity() const { return mSize > 1 ? mSize - 1 : 0; }

    T* get() {
        if(!mArray || mSize < 2 || IS_FULL())
            return nullptr;

        return &(mArray[mWIdx.loadAcquire()]); /* prevent memory reordering (belt and braces) */
    }


    void queue() {
        if (!mArray || mSize < 2)
            return;

        if(IS_FULL()) {
        #ifdef QT_DEBUG
            qCritical() << "BUG: queueing in full queue";
        #endif
            return;
        }

        int wIdx = mWIdx.loadAcquire();
        mWIdx.storeRelease((wIdx+1)%mSize);
    }


    T* peek() {
        if(!mArray || mSize < 2 || IS_EMPTY())
            return nullptr;

        return &(mArray[mRIdx.loadAcquire()]); /* prevent memory reordering (belt and braces) */
    }


    void dequeue() {
        if (!mArray || mSize < 2)
            return;

        if(IS_EMPTY()) {
        #ifdef QT_DEBUG
            qCritical() << "BUG: dequeueing an empty queue";
        #endif
            return;
        }

        int rIdx = mRIdx.loadAcquire();
        mRIdx.storeRelease((rIdx+1)%mSize);
    }


private:
    int mSize;
    T*  mArray;

    QAtomicInt mRIdx;
    QAtomicInt mWIdx;
};

#endif // LFQUEUE_H
