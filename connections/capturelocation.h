// BlueV8 issue #2; Claude Code. Where PCAN capture sessions are written.
#ifndef CAPTURELOCATION_H
#define CAPTURELOCATION_H
#include <QCoreApplication>
#include <QDir>
#include <QSettings>
#include <QStandardPaths>

namespace CaptureLocation {
inline const char* settingKey() { return "Capture/Directory"; }

// Portable default: captures/ beside the executable. When that folder is not writable
// the preflight says so and the user chooses another; it is never silently moved.
inline QString defaultRoot()
{
    return QDir::cleanPath(QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("captures")));
}

inline QString root()
{
    const QString chosen = QSettings().value(settingKey()).toString();
    return chosen.isEmpty() ? defaultRoot() : QDir::cleanPath(chosen);
}

// An empty path returns to the default.
inline void setRoot(const QString& path)
{
    QSettings settings;
    if (path.isEmpty()) settings.remove(settingKey());
    else settings.setValue(settingKey(), QDir::cleanPath(path));
}

// Issue #2 (maintainer, 2026-12-06): saved connections are restored by default and the
// capture notes dialog no longer opens at every Start (still available from the menu).
// Earlier builds stored the old defaults for everyone at first start (MainSettingsDialog
// writes every setting), so those values were never a user's choice: switch them once.
// A later explicit choice in Preferences is kept.
inline void applyFieldDefaults()
{
    QSettings settings;
    if (settings.value(QStringLiteral("Main/FieldDefaultsVersion"), 0).toInt() >= 1) return;
    settings.setValue(QStringLiteral("Main/SaveRestoreConnections"), true);
    settings.setValue(QStringLiteral("LogNotes/AskOnCapture"), false);
    settings.setValue(QStringLiteral("Main/FieldDefaultsVersion"), 1);
}

// Builds before issue #2 wrote here. Kept as is: never migrated or deleted.
inline QString legacyRoot()
{
    return QDir::cleanPath(QDir(QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation)).filePath(QStringLiteral("captures")));
}
}
#endif
