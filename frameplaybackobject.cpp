#include "frameplaybackobject.h"

FramePlaybackObject::FramePlaybackObject()
{
    mThread_p = new QThread();

    currentPosition = 0;
    playbackInterval = 1;
    playbackBurst = 1;
    statusCounter = 0;
    numBuses = 0;
    playbackActive = false;
    playbackForward = true;
    useOrigTiming = false;
    forceCanFD = false;
    forceBRS = true;
    whichBusSend = 0;
    currentSeqItem = nullptr;
}

//Adds a frame to the batch to send. With "send all frames as CAN FD" on, data frames go out as CAN FD (classic
//lengths 0-8 are valid CAN FD lengths too), for logs that don't record which frames were CAN FD, e.g. candump's
//screen format. Remote frames are left alone: CAN FD has no remote frames.
void FramePlaybackObject::queueFrame(CommFrame frame)
{
    if (forceCanFD && frame.isDataFrame())
    {
        frame.setFlexibleDataRateFormat(true);
        frame.setBitrateSwitch(forceBRS);
    }
    sendingBuffer.append(frame);
}

FramePlaybackObject::~FramePlaybackObject()
{
    finalize();
    delete mThread_p;
}

quint64 FramePlaybackObject::updatePosition(bool forward)
{
    //qDebug() << "updatePosition";
    if (!currentSeqItem || currentSeqItem->data.isEmpty()) {
        playbackTimer->stop(); //pushing this button halts automatic playback
        playbackActive = false;
        currentPosition = 0;
        return 0;
    }

    //only send frame out if its ID is checked in the list. Otherwise discard it.
    CommFrame *thisFrame = &currentSeqItem->data[currentPosition];
    uint32_t originalBus = thisFrame->getBus();
    if (currentSeqItem->idFilters.find(thisFrame->frameId()).value())
    {
        if (whichBusSend > -1)
        {
            thisFrame->setBus(whichBusSend);
            queueFrame(*thisFrame);
        }
        else if (whichBusSend == -1)
        {
            for (int c = 0; c < numBuses; c++)
            {
                thisFrame->setBus(c);
                queueFrame(*thisFrame);
            }
        }
        else //from file so retain original bus and send as-is
        {
            queueFrame(*thisFrame);
        }

        thisFrame->setBus(originalBus);
    }

    if (forward)
    {
        if (currentPosition < (currentSeqItem->data.count() - 1)) currentPosition++; //still in same file so keep going
        else //hit the end of the current file
        {
            qDebug() << "hit end of current sequence";
            currentSeqItem->currentLoopCount++;
            currentPosition = 0;
            if (currentSeqItem->currentLoopCount == currentSeqItem->maxLoops) //have we looped enough times?
            {
                playbackActive = false;
                playbackTimer->stop();
                emit EndOfFrameCache();
            }
        }
    }
    else
    {
        if (currentPosition > 0) currentPosition--;
        else //hit the beginning of the current sequence
        {
            qDebug() << "hit start of current sequence";
            currentSeqItem->currentLoopCount++;
            currentPosition = currentSeqItem->data.count() - 1;
            if (currentSeqItem->currentLoopCount == currentSeqItem->maxLoops) //have we looped enough times?
            {
                playbackActive = false;
                playbackTimer->stop();
                emit EndOfFrameCache();
            }
        }
    }

    return thisFrame->timeStamp().microSeconds();
}

quint64 FramePlaybackObject::peekPosition(bool forward)
{
    int peekCurrentPosition = currentPosition;
    if (forward)
    {
        if (peekCurrentPosition < (currentSeqItem->data.count() - 1)) peekCurrentPosition++; //still in same file so keep going
        else //hit the end of the current file
        {
            return 0xFFFFFFFFFFFFFFFFull;
        }
    }
    else
    {
        if (peekCurrentPosition > 0) peekCurrentPosition--;
        else //hit the beginning of the current sequence
        {
            return 0xFFFFFFFFFFFFFFFFull;
        }
    }
    CommFrame *thisFrame = &currentSeqItem->data[peekCurrentPosition];
    return thisFrame->timeStamp().microSeconds();
}

void FramePlaybackObject::piStart()
{
    if (playbackTimer) return;
    playbackTimer = new QTimer(this);
    playbackTimer->setTimerType(Qt::PreciseTimer);
    playbackTimer->setInterval(1);

    currentPosition = 0;
    playbackActive = false;
    playbackForward = true;
    whichBusSend = 0;

    connect(playbackTimer, &QTimer::timeout, this, &FramePlaybackObject::timerTriggered);
}

void FramePlaybackObject::piStop()
{
    if (!playbackTimer) return;
    playbackTimer->stop();
    delete playbackTimer;
    playbackTimer = nullptr;
}

void FramePlaybackObject::initialize()
{
    if( mThread_p && (mThread_p != QThread::currentThread()) )
    {
        if (mThread_p->isRunning()) return;
        /* move ourself to the thread */
        moveToThread(mThread_p); /*TODO handle errors */
        /* connect started() */
        connect(mThread_p, SIGNAL(started()), this, SLOT(initialize()));
        /* start the thread */
        mThread_p->start(QThread::HighPriority);
        return;
    }

    /* set started flag */
    //mStarted = true;

    /* in multithread case, this will be called before entering thread event loop */
    return piStart();

}

void FramePlaybackObject::finalize()
{
    if (!mThread_p || !mThread_p->isRunning()) return;
    if (QThread::currentThread() == mThread_p) { piStop(); return; }
    QThread *owner = QThread::currentThread();
    QMetaObject::invokeMethod(this, [this, owner] {
        piStop();
        currentSeqItem.clear();
        moveToThread(owner);
    }, Qt::BlockingQueuedConnection);
    mThread_p->quit();
    mThread_p->wait();
}

void FramePlaybackObject::startPlaybackForward()
{
    /* make sure we execute in mThread context */
    if( mThread_p && (mThread_p != QThread::currentThread()) ) {
        QMetaObject::invokeMethod(this, "startPlaybackForward",
                                  Qt::BlockingQueuedConnection);
        return;
    }

    if (!currentSeqItem || currentSeqItem->data.isEmpty()) return;
    playbackActive = true;
    playbackForward = true;

    if (useOrigTiming)
    {
        playbackTimer->setInterval(1);
        playbackElapsed.start();
        if (currentSeqItem->data[currentPosition].timeStamp().microSeconds() > 2000)
            playbackLastTimeStamp = currentSeqItem->data[currentPosition].timeStamp().microSeconds() - 2000;
        else playbackLastTimeStamp = 0;
    }
    playbackTimer->start();
}

void FramePlaybackObject::startPlaybackBackward()
{
    /* make sure we execute in mThread context */
    if( mThread_p && (mThread_p != QThread::currentThread()) ) {
        QMetaObject::invokeMethod(this, "startPlaybackBackward",
                                  Qt::BlockingQueuedConnection);
        return;
    }

    if (!currentSeqItem || currentSeqItem->data.isEmpty()) return;
    playbackActive = true;
    playbackForward = false;
    if (useOrigTiming)
    {
        playbackElapsed.start();
        playbackTimer->setInterval(1);
        playbackLastTimeStamp = currentSeqItem->data[currentPosition].timeStamp().microSeconds() + 2000;
    }
    playbackTimer->start();
}

void FramePlaybackObject::stepPlaybackForward()
{
    /* make sure we execute in mThread context */
    if( mThread_p && (mThread_p != QThread::currentThread()) ) {
        QMetaObject::invokeMethod(this, "stepPlaybackForward",
                                  Qt::BlockingQueuedConnection);
        return;
    }

    sendingBuffer.clear();
    playbackTimer->stop();
    playbackActive = false;
    updatePosition(true);
    CANConManager::getInstance()->sendFrames(sendingBuffer);
    emit statusUpdate(currentPosition);
}

void FramePlaybackObject::stepPlaybackBackward()
{
    /* make sure we execute in mThread context */
    if( mThread_p && (mThread_p != QThread::currentThread()) ) {
        QMetaObject::invokeMethod(this, "stepPlaybackBackward",
                                  Qt::BlockingQueuedConnection);
        return;
    }

    sendingBuffer.clear();
    playbackTimer->stop(); //pushing this button halts automatic playback
    playbackActive = false;

    updatePosition(false);
    CANConManager::getInstance()->sendFrames(sendingBuffer);
    emit statusUpdate(currentPosition);
}

void FramePlaybackObject::stopPlayback()
{
    /* make sure we execute in mThread context */
    if( mThread_p && (mThread_p != QThread::currentThread()) ) {
        QMetaObject::invokeMethod(this, "stopPlayback",
                                  Qt::BlockingQueuedConnection);
        return;
    }

    playbackTimer->stop(); //pushing this button halts automatic playback
    playbackActive = false;
    currentPosition = 0;
    emit statusUpdate(currentPosition);
}

void FramePlaybackObject::pausePlayback()
{
    /* make sure we execute in mThread context */
    if( mThread_p && (mThread_p != QThread::currentThread()) ) {
        QMetaObject::invokeMethod(this, "pausePlayback",
                                  Qt::BlockingQueuedConnection);
        return;
    }

    playbackActive = false;
    playbackTimer->stop();
    emit statusUpdate(currentPosition);
}

void FramePlaybackObject::setSequenceObject(QSharedPointer<SequenceItem> item)
{
    if (thread() != QThread::currentThread()) {
        QMetaObject::invokeMethod(this, [this, item] { setSequenceObject(item); }, Qt::BlockingQueuedConnection);
        return;
    }
    if (currentSeqItem != item) currentPosition = 0;
    currentSeqItem = item;
    if (!item || item->data.isEmpty()) {
        playbackTimer->stop();
        playbackActive = false;
    }
}

//any time you touch objects that live in a potentially different thread you must switch into that thread.
//So this function is a bit different than the rest of the simple setters for that reason.
void FramePlaybackObject::setPlaybackInterval(int interval)
{
    /* make sure we execute in mThread context */
    if( mThread_p && (mThread_p != QThread::currentThread()) ) {
        QMetaObject::invokeMethod(this, "setPlaybackInterval",
                                  Qt::BlockingQueuedConnection,
                                  Q_ARG(int , interval) );
        return;
    }
    playbackInterval = interval;
    playbackTimer->setInterval(interval);
}

void FramePlaybackObject::timerTriggered()
{
    sendingBuffer.clear();

    if (useOrigTiming)
    {
        //get elapsed microseconds since last tick (in case timer skips or is otherwise inaccurate, though there are no guarantees about elapsed timer either)
        quint64 elapsed = playbackElapsed.nsecsElapsed() / 1000;
        playbackElapsed.start();
        if (playbackForward)
        {
            playbackLastTimeStamp += elapsed;
            //qDebug() << playbackLastTimeStamp;
            //qDebug() << "El: " << elapsed;
            while (peekPosition(true) <= playbackLastTimeStamp)
            {
                updatePosition(true);
            }
            if (peekPosition(true) == 0xFFFFFFFFFFFFFFFFull)
            {
                updatePosition(true); //this'll go to the next log (if there is one)
                if (currentSeqItem->data[currentPosition].timeStamp().microSeconds() > 1000)
                    playbackLastTimeStamp = currentSeqItem->data[currentPosition].timeStamp().microSeconds() - 1000;
                else playbackLastTimeStamp = 0;
            }
        }
        else
        {
            if (playbackLastTimeStamp > elapsed)
                playbackLastTimeStamp -= elapsed;
            else playbackLastTimeStamp = 0;
            while (peekPosition(false) >= playbackLastTimeStamp && peekPosition(false) != 0xFFFFFFFFFFFFFFFFull)
            {
                updatePosition(false);
            }
            if (peekPosition(false) == 0xFFFFFFFFFFFFFFFFull)
            {
                updatePosition(false); //this'll go to the next log (if there is one)
                playbackLastTimeStamp = currentSeqItem->data[currentPosition].timeStamp().microSeconds() + 1000;
            }
        }
        statusCounter++;
    }
    else
    {
        for (int count = 0; count < playbackBurst; count++)
        {
            if (!playbackActive)
            {
                //the end of the log was reached during this burst: still send the frames already queued below (this
                //returned instead, so with a burst over 1 the last frames of the log were never sent)
                playbackTimer->stop();
                break;
            }
            if (playbackForward)
            {
                updatePosition(true);
            }
            else
            {
                updatePosition(false);
            }
        }
        statusCounter += playbackInterval;
    }

    if (statusCounter > 249)
    {
        statusCounter = 0;
        emit statusUpdate(currentPosition);
    }

    //qDebug() << "sb: " << sendingBuffer.count();
    if (sendingBuffer.count() > 0) CANConManager::getInstance()->sendFrames(sendingBuffer);
}








void FramePlaybackObject::setForceCanFD(bool fd, bool brs)
{
    if (thread() != QThread::currentThread()) {
        QMetaObject::invokeMethod(this, [this, fd, brs] { setForceCanFD(fd, brs); }, Qt::BlockingQueuedConnection);
        return;
    }
    forceCanFD = fd;
    forceBRS = brs;
}

void FramePlaybackObject::setUseOriginalTiming(bool state)
{
    if (thread() != QThread::currentThread()) {
        QMetaObject::invokeMethod(this, [this, state] { setUseOriginalTiming(state); }, Qt::BlockingQueuedConnection);
        return;
    }
    useOrigTiming = state;
}

void FramePlaybackObject::setSendingBus(int bus)
{
    if (thread() != QThread::currentThread()) {
        QMetaObject::invokeMethod(this, [this, bus] { setSendingBus(bus); }, Qt::BlockingQueuedConnection);
        return;
    }
    whichBusSend = bus;
}

void FramePlaybackObject::setPlaybackBurst(int burst)
{
    if (thread() != QThread::currentThread()) {
        QMetaObject::invokeMethod(this, [this, burst] { setPlaybackBurst(burst); }, Qt::BlockingQueuedConnection);
        return;
    }
    playbackBurst = burst;
}

void FramePlaybackObject::setNumBuses(int buses)
{
    if (thread() != QThread::currentThread()) {
        QMetaObject::invokeMethod(this, [this, buses] { setNumBuses(buses); }, Qt::BlockingQueuedConnection);
        return;
    }
    numBuses = buses;
}
