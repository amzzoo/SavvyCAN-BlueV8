#pragma once

// QtTest's message handler (QTestLog) is not thread-safe: its loggers share buffers, so a
// qDebug() on a worker thread (CAN connection, frame sender) at the same moment as one on the GUI
// thread corrupts the heap. On Windows that surfaced as exit 0xc0000374 / 0xc0000005 in the P1
// isolation suite; MSVC AddressSanitizer reported a double-free inside Qt6Test.dll, reached from
// CANConnection::setStatus, FrameSenderObject::updatedFrames and MainWindow::updateFilterList
// on three different threads. The application itself keeps Qt's default handler, which is
// thread-safe, so only the tests need this.
//
// Call serializeQtTestMessages() from initTestCase(): QTest::qExec installs its handler before
// running the first test function, and restores the previous one when it finishes.

#include <QMutex>
#include <QMutexLocker>
#include <QString>
#include <QtGlobal>

namespace BlueV8Test {

inline QRecursiveMutex& qtestMessageMutex()
{
    static QRecursiveMutex mutex;
    return mutex;
}

inline QtMessageHandler& qtestMessageHandler()
{
    static QtMessageHandler handler = nullptr;
    return handler;
}

inline void serializedQtTestMessage(QtMsgType type, const QMessageLogContext& context, const QString& message)
{
    QMutexLocker lock(&qtestMessageMutex());
    if (QtMessageHandler handler = qtestMessageHandler())
        handler(type, context, message);
}

inline void serializeQtTestMessages()
{
    // Held while installing so no message reaches the wrapper before it knows QtTest's handler.
    QMutexLocker lock(&qtestMessageMutex());
    QtMessageHandler previous = qInstallMessageHandler(serializedQtTestMessage);
    if (previous != serializedQtTestMessage)
        qtestMessageHandler() = previous;
}

} // namespace BlueV8Test
