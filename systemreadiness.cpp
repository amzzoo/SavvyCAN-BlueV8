// BlueV8 issue #2; Claude Code.
#include "systemreadiness.h"
#include <QDir>
#include <QFileInfo>
#include <QStorageInfo>
#include <QStringList>
#include <QTemporaryFile>
#ifdef Q_OS_WIN
#include <qt_windows.h>
#endif

namespace Readiness {

QString levelText(Level level)
{
    switch (level) {
    case Level::Ok: return QStringLiteral("OK");
    case Level::NotApplicable: return QStringLiteral("N/A");
    case Level::Unknown: return QStringLiteral("Unknown");
    case Level::Warning: return QStringLiteral("Warning");
    case Level::Severe: return QStringLiteral("Severe warning");
    case Level::ActionRequired: return QStringLiteral("Action required");
    }
    return QStringLiteral("Unknown");
}

Level worst(const QList<Item>& items)
{
    Level result = Level::Ok;
    for (const auto& item : items) result = qMax(result, item.level);
    return result;
}

const Item* find(const QList<Item>& items, const QString& key)
{
    for (const auto& item : items)
        if (item.key == key) return &item;
    return nullptr;
}

QString summary(const QList<Item>& items)
{
    int action = 0, warning = 0;
    for (const auto& item : items) {
        if (item.level == Level::ActionRequired) ++action;
        else if (item.level == Level::Warning || item.level == Level::Severe) ++warning;
    }
    if (items.isEmpty()) return QStringLiteral("System readiness: checking…");
    if (!action && !warning) return QStringLiteral("System readiness: OK");
    QStringList parts;
    if (action) parts << QStringLiteral("%1 action required").arg(action);
    if (warning) parts << QStringLiteral("%1 warning%2").arg(warning).arg(warning == 1 ? "" : "s");
    QStringList titles;
    for (const auto& item : items)
        if (item.level >= Level::Warning) titles << item.title;
    return QStringLiteral("System readiness: %1 (%2)").arg(parts.join(QStringLiteral(", ")), titles.join(QStringLiteral(", ")));
}

QString plainText(const QList<Item>& items)
{
    QStringList lines;
    for (const auto& item : items) {
        lines << QStringLiteral("[%1] %2: %3").arg(levelText(item.level), item.title, item.detail);
        if (!item.action.isEmpty()) lines << QStringLiteral("    What to do: %1").arg(item.action);
    }
    return lines.join('\n');
}

QString html(const QList<Item>& items)
{
    QString out = QStringLiteral("<table cellspacing='0' cellpadding='4'>");
    for (const auto& item : items) {
        const char* color = item.level == Level::ActionRequired ? "#b00020" :
                            item.level == Level::Severe ? "#c04000" :
                            item.level == Level::Warning ? "#a06000" :
                            item.level == Level::Ok ? "#1b7a1b" : "#555555";
        out += QStringLiteral("<tr><td valign='top'><b style='color:%1'>%2</b></td><td><b>%3</b><br>%4")
                   .arg(QLatin1String(color), levelText(item.level).toHtmlEscaped(),
                        item.title.toHtmlEscaped(), item.detail.toHtmlEscaped());
        if (!item.action.isEmpty()) {
            // Plain links in the guidance become clickable.
            QString action = item.action.toHtmlEscaped();
            for (const auto& word : item.action.split(' ', Qt::SkipEmptyParts))
                if (word.startsWith(QStringLiteral("https://")))
                    action.replace(word.toHtmlEscaped(), QStringLiteral("<a href='%1'>%1</a>").arg(word.toHtmlEscaped()));
            out += QStringLiteral("<br><i>What to do:</i> %1").arg(action);
        }
        out += QStringLiteral("</td></tr>");
    }
    return out + QStringLiteral("</table>");
}

QString formatBytes(qint64 bytes)
{
    if (bytes < 0) return QStringLiteral("unknown");
    const double gib = double(bytes) / (1024.0 * 1024 * 1024);
    if (gib >= 1.0) return QStringLiteral("%1 GiB (%2 bytes)").arg(gib, 0, 'f', 2).arg(bytes);
    return QStringLiteral("%1 MiB (%2 bytes)").arg(double(bytes) / (1024.0 * 1024), 0, 'f', 1).arg(bytes);
}

Level spaceAlert(qint64 availableBytes)
{
    if (availableBytes < 0) return Level::Unknown;
    if (availableBytes < criticalSpaceBytes) return Level::Severe;
    if (availableBytes < lowSpaceBytes) return Level::Warning;
    return Level::Ok;
}

Item spaceItem(qint64 availableBytes, const QString& volume, qint64 extraBytes)
{
    Item item{QStringLiteral("disk_space"), QStringLiteral("Free disk space")};
    if (availableBytes < 0) {
        item.level = Level::Unknown;
        item.detail = QStringLiteral("Free space on %1 could not be read").arg(volume);
        return item;
    }
    const qint64 usable = availableBytes - qMax<qint64>(0, extraBytes);
    item.level = spaceAlert(qMax<qint64>(0, usable));
    item.detail = QStringLiteral("%1 free on %2").arg(formatBytes(availableBytes), volume);
    if (extraBytes > 0)
        item.detail += QStringLiteral("; %1 reserved for the ZIP").arg(formatBytes(extraBytes));
    if (item.level == Level::Severe)
        item.action = QStringLiteral("Less than 256 MiB left: free up disk space or choose a capture folder on another drive before recording.");
    else if (item.level == Level::Warning)
        item.action = QStringLiteral("Less than 1 GiB left: space may run out during a long capture. Free up space or choose another drive.");
    return item;
}

Item checkDiskSpace(const QString& folder, qint64 extraBytes)
{
    // QStorageInfo needs an existing path: use the nearest existing parent.
    QString path = QDir::cleanPath(QDir(folder).absolutePath());
    while (!QFileInfo::exists(path)) {
        const QString parent = QFileInfo(path).path();
        if (parent == path) break;
        path = parent;
    }
    const QStorageInfo volume(path);
    const qint64 available = volume.isValid() && volume.isReady() ? volume.bytesAvailable() : -1;
    return spaceItem(available, volume.isValid() ? QDir::toNativeSeparators(volume.rootPath()) : QDir::toNativeSeparators(path), extraBytes);
}

Item checkCaptureFolder(const QString& folder)
{
    Item item{QStringLiteral("capture_folder"), QStringLiteral("Capture folder")};
    const QString native = QDir::toNativeSeparators(folder);
    const QString choose = QStringLiteral("Click \"Change…\" next to the capture folder and choose a folder you can write to (for example on the Desktop or a data drive).");
    if (folder.isEmpty()) {
        item.level = Level::ActionRequired; item.detail = QStringLiteral("No capture folder is set"); item.action = choose;
        return item;
    }
    const QFileInfo info(folder);
    QString probeDir = folder;
    bool exists = info.exists();
    if (exists && !info.isDir()) {
        item.level = Level::ActionRequired;
        item.detail = QStringLiteral("%1 exists but is a file, not a folder").arg(native);
        item.action = choose;
        return item;
    }
    if (!exists) {
        QString parent = QDir::cleanPath(QDir(folder).absolutePath());
        while (!QFileInfo(parent).isDir()) {
            const QString up = QFileInfo(parent).path();
            if (up == parent) { parent.clear(); break; }
            parent = up;
        }
        if (parent.isEmpty()) {
            item.level = Level::ActionRequired;
            item.detail = QStringLiteral("Neither %1 nor any parent folder exists").arg(native);
            item.action = choose;
            return item;
        }
        probeDir = parent;
    }
    QTemporaryFile probe(QDir(probeDir).filePath(QStringLiteral(".bluev8-write-test-XXXXXX")));
    if (!probe.open()) {
        item.level = Level::ActionRequired;
        item.detail = QStringLiteral("%1 is not writable (%2)").arg(QDir::toNativeSeparators(probeDir), probe.errorString());
        item.action = choose;
        return item;
    }
    probe.close(); // QTemporaryFile removes it
    item.level = Level::Ok;
    item.detail = exists ? QStringLiteral("%1 is writable").arg(native)
                         : QStringLiteral("%1 will be created at the first Start (%2 is writable)")
                               .arg(native, QDir::toNativeSeparators(probeDir));
    return item;
}

Power queryPower()
{
    Power power;
#ifdef Q_OS_WIN
    power.supported = true;
    SYSTEM_POWER_STATUS status{};
    if (!GetSystemPowerStatus(&status)) return power;
    power.queried = true;
    power.ac = status.ACLineStatus == 1 ? 1 : status.ACLineStatus == 0 ? 0 : -1;
    if (status.BatteryFlag == 255) power.battery = -1;      // unknown
    else if (status.BatteryFlag & 128) power.battery = 0;    // no system battery
    else power.battery = 1;
    power.percent = status.BatteryLifePercent <= 100 ? int(status.BatteryLifePercent) : -1;
    power.charging = status.BatteryFlag != 255 && (status.BatteryFlag & 8);
#endif
    return power;
}

Level powerAlert(const Power& power)
{
    if (!power.queried || power.battery == 0 || power.ac != 0 || power.percent < 0) return Level::Ok;
    if (power.percent < batteryCriticalPercent) return Level::Severe;
    if (power.percent < batteryLowPercent) return Level::Warning;
    return Level::Ok;
}

Item powerItem(const Power& power)
{
    Item item{QStringLiteral("power"), QStringLiteral("Battery and AC power")};
    if (!power.supported) {
        item.level = Level::NotApplicable; item.detail = QStringLiteral("Power status is only checked on Windows");
        return item;
    }
    if (!power.queried) {
        item.level = Level::Unknown; item.detail = QStringLiteral("Windows did not report the power status");
        return item;
    }
    const QString ac = power.ac == 1 ? QStringLiteral("AC power connected") :
                       power.ac == 0 ? QStringLiteral("running on battery") : QStringLiteral("AC state unknown");
    if (power.battery == 0) {
        item.level = Level::NotApplicable;
        item.detail = QStringLiteral("No battery (desktop PC); %1").arg(ac);
        return item;
    }
    const QString percent = power.percent >= 0 ? QStringLiteral("battery %1%").arg(power.percent) : QStringLiteral("battery level unknown");
    item.detail = QStringLiteral("%1; %2%3").arg(ac, percent, power.charging ? QStringLiteral(" (charging)") : QString());
    if (power.ac == 0 && power.percent >= 0 && power.percent < batteryCriticalPercent) {
        item.level = Level::Severe;
        item.action = QStringLiteral("Battery below 15% and not charging: connect the AC adapter now. The laptop may shut down during the capture.");
    } else if (power.ac == 0) {
        item.level = Level::Warning;
        item.action = QStringLiteral("The laptop is running on battery: connect the AC adapter, or confirm the battery will last for the whole capture.");
    } else if (power.percent >= 0 && power.percent < batteryLowPercent) {
        item.level = Level::Warning;
        item.action = QStringLiteral("Battery below 30%: keep the AC adapter connected during the capture.");
    } else if (power.ac == 1) {
        item.level = Level::Ok;
    } else {
        item.level = Level::Unknown; // never warn on an unknown state alone
    }
    return item;
}

QList<Item> systemChecks(const QString& captureFolder)
{
    return {checkCaptureFolder(captureFolder), checkDiskSpace(captureFolder), powerItem(queryPower())};
}
}
