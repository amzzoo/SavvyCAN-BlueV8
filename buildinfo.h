#pragma once
#include <QString>

// Issue #22 7780447578: which build this program is, the same build number that the installer
// (Windows Settings > Apps, file properties) and the release page show.
namespace BlueV8Build
{
// "build 243 (4f60e7d)"; without a CI run number "local build (4f60e7d)" or "local build".
QString label(const QString& number, const QString& sha);
QString label();       // this program's
QString windowTitle(); // the main window's title
}
