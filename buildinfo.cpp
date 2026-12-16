#include "buildinfo.h"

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
    const QString build = number.isEmpty() ? QStringLiteral("local build") : QStringLiteral("build ") + number;
    return sha.isEmpty() ? build : QStringLiteral("%1 (%2)").arg(build, sha.left(7));
}

QString BlueV8Build::label()
{
    return label(QStringLiteral(BLUEV8_BUILD_NUMBER), QStringLiteral(BLUEV8_BUILD_SHA));
}

QString BlueV8Build::windowTitle()
{
    return QStringLiteral("BlueV8 SavvyCAN - %1 [Built %2]").arg(label(), QStringLiteral(__DATE__));
}
