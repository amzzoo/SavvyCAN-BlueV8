#pragma once
#include <QString>

// Issue #22 7780447578, 7780720498: which build this program is. The build number is the version's
// suffix, and the installer (Windows Settings > Apps, file properties) and the release page show
// the same text.
namespace BlueV8Build
{
// "V242.244 (4f60e7d)": SavvyCAN's VERSION, the CI run number, the commit. Built outside CI:
// "V242.local (4f60e7d)"; the commit is left out when it is not known.
QString label(const QString& number, const QString& sha);
QString label();       // this program's
QString version();     // this program's label without the commit: "V242.244", "V242.local" (savvycan-cap#7 update check)
QString windowTitle(); // the main window's title
}
