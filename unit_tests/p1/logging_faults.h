#ifndef BLUEV8_P1_LOGGING_FAULTS_H
#define BLUEV8_P1_LOGGING_FAULTS_H
#include <QtGlobal>

// Linked only by the P1 test translation unit. Calls count attempted operations,
// including the header. Positive short writes leave that prefix in the real QFile.
namespace P1LoggingFaults {
void reset();
void failWrite(int call, qint64 result);
void failFlush(int call);
int writeCalls();
int flushCalls();
}
#endif
