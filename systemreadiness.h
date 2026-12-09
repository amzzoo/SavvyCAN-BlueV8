// BlueV8 issue #2; Claude Code. Read-only readiness checks of the capture PC:
// capture folder, free disk space and battery/AC power. No CAN access.
#ifndef SYSTEMREADINESS_H
#define SYSTEMREADINESS_H
#include <QList>
#include <QString>

namespace Readiness {
// Ordered by severity. Unknown and NotApplicable never ask the user to act.
enum class Level { Ok, NotApplicable, Unknown, Warning, Severe, ActionRequired };

struct Item {
    QString key;    // stable id, e.g. "capture_folder"
    QString title;
    Level level = Level::Unknown;
    QString detail; // what was observed: paths, bytes, codes
    QString action; // what to do; empty when nothing is needed
};

QString levelText(Level level);
Level worst(const QList<Item>& items);
const Item* find(const QList<Item>& items, const QString& key);
// Issue #4 7552123787: no item needs a warning or an action. The main window shows "Ready: Yes" or
// "Ready: No" (with an alert icon); Details lists the items.
bool ready(const QList<Item>& items);
QString summary(const QList<Item>& items);   // one line for the main window
QString plainText(const QList<Item>& items); // copyable report
QString html(const QList<Item>& items);

// Thresholds shared by preflight and in-capture monitoring (issue #2).
constexpr qint64 lowSpaceBytes = 1024LL * 1024 * 1024;
constexpr qint64 criticalSpaceBytes = 256LL * 1024 * 1024;
constexpr int batteryLowPercent = 30;
constexpr int batteryCriticalPercent = 15;
// Issue #4 7552123787: at this charge or more the battery never alerts, also on battery power.
constexpr int batteryNoAlertPercent = 60;

QString formatBytes(qint64 bytes);
// availableBytes < 0 means the query failed. extraBytes is reserved on top (e.g. a ZIP).
Item spaceItem(qint64 availableBytes, const QString& volume, qint64 extraBytes = 0);
Item checkDiskSpace(const QString& folder, qint64 extraBytes = 0);
// Writes and removes one temporary file in the folder (or in its nearest existing
// parent when the folder does not exist yet). Nothing else is created.
Item checkCaptureFolder(const QString& folder);

struct Power {
    bool supported = false; // only Windows reports power status
    bool queried = false;
    int battery = -1;       // -1 unknown, 0 no system battery, 1 present
    int percent = -1;       // 0..100, -1 unknown
    int ac = -1;            // -1 unknown, 0 on battery, 1 AC connected
    bool charging = false;
};
Power queryPower();
Item powerItem(const Power& power);      // before Start: on battery below 60%, or < 30%, asks to confirm
Level powerAlert(const Power& power);    // during capture: < 30% / < 15% without AC only
Level spaceAlert(qint64 availableBytes); // during capture

QList<Item> systemChecks(const QString& captureFolder);
}
#endif
