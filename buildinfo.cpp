#include "buildinfo.h"
#include "config.h"

// CMakeLists.txt defines both for this file only, so a new commit rebuilds just this file (which
// also keeps __DATE__ right).
#ifndef BLUEV8_BUILD_NUMBER
#define BLUEV8_BUILD_NUMBER ""
#endif
#ifndef BLUEV8_BUILD_SHA
#define BLUEV8_BUILD_SHA ""
#endif

QString BlueV8Build::label(const QString& number, const QString& sha)
{
    const QString version = QStringLiteral("V%1.%2").arg(QString::number(VERSION), number.isEmpty() ? QStringLiteral("local") : number);
    return sha.isEmpty() ? version : QStringLiteral("%1 (%2)").arg(version, sha.left(7));
}

QString BlueV8Build::label()
{
    return label(QStringLiteral(BLUEV8_BUILD_NUMBER), QStringLiteral(BLUEV8_BUILD_SHA));
}

QString BlueV8Build::version()
{
    return label(QStringLiteral(BLUEV8_BUILD_NUMBER), QString());
}

QString BlueV8Build::windowTitle()
{
    return QStringLiteral("BlueV8 SavvyCAN %1 [Built %2]").arg(label(), QStringLiteral(__DATE__));
}
