#pragma once
#include <QByteArray>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QUrl>

class QNetworkAccessManager;
class QNetworkReply;
class QSaveFile;

// savvycan-cap#7 (maintainer 22:48): at start, when GitHub has a newer installer, ask whether to
// download it. The newest public installer is the latest release of amzzoo/SavvyCAN-BlueV8
// (scripts/README.md, publishing the installer): tag "installer-V242.<n>", asset
// "BlueV8-Setup-x64.exe", whose SHA-256 GitHub gives as the asset's "digest" ("sha256:<hex>").
namespace AppUpdate
{
struct Version
{
    int base = 0;    // config.h VERSION
    int number = -1; // the CI run number; -1: none (a local build, or not a version)
    bool valid() const { return number >= 0; }
};
// "V242.277" or the release tag "installer-V242.277"; anything else (a local build's "V242.local",
// the older tags "installer-<commit>") is not a version.
Version parseVersion(const QString& text);
// Both are versions and `candidate` is the later one.
bool isNewer(const Version& candidate, const Version& running);

struct Release
{
    QString version;   // "V242.277"
    Version parsed;
    QUrl installerUrl; // the asset's browser_download_url
    QByteArray sha256; // 64 lower-case hex digits, from the asset's digest
};
// The reply of GET /repos/amzzoo/SavvyCAN-BlueV8/releases/latest. False on anything unexpected:
// not JSON, a tag that is not a version, no BlueV8-Setup-x64.exe, no URL, no "sha256:" digest.
bool parseRelease(const QByteArray& json, Release* release);
// Empty when the file at `path` has this SHA-256 (hex); otherwise why not.
QString checkSha256(const QString& path, const QByteArray& sha256);
// Review L2: checkSha256 again just before the installer is started (main(), after the program has
// ended). Empty: start it. Otherwise the file is removed so nothing starts it later, and the reason
// says why; when the removal fails too, the reason says that as well.
QString checkBeforeStart(const QString& path, const QByteArray& sha256);

QUrl latestReleaseUrl();
QString installerName(); // BlueV8-Setup-x64.exe
QString downloadPath();  // <temp>/BlueV8-update/BlueV8-Setup-x64.exe
}

// The network side: asks GitHub at start, and downloads and checks the installer when the user
// chooses Download. Nothing here shows a window (MainWindow does).
class AppUpdater : public QObject
{
    Q_OBJECT
public:
    explicit AppUpdater(const AppUpdate::Version& running, QObject* parent = nullptr);
    // A reply that does not come or does not show a newer installer shows nothing: no network,
    // GitHub not reachable, an error status, an unexpected reply, a local build (no number to compare).
    void check(const QUrl& url = AppUpdate::latestReleaseUrl());
    const AppUpdate::Release& release() const { return mRelease; }
    // Downloads release() to `path`, then checks the file's SHA-256 against release().sha256. A file
    // that fails the check is removed. Ends with downloaded or downloadFailed (not after cancel()).
    void download(const QString& path);
    // Review M2: the user closed the progress window. A running download ends without a signal and
    // leaves no file; a downloaded installer is removed.
    void cancel();
    // Guard (stability): a check or download that receives nothing for this long ends; a download
    // then fails with the reason (otherwise a stalled one would never end).
    static constexpr int stallMs = 60000;

signals:
    void newerVersion();
    void downloadProgress(qint64 received, qint64 total);
    void downloaded(const QString& path);
    void downloadFailed(const QString& reason);

private:
    void finishDownload();
    AppUpdate::Version mRunning;
    AppUpdate::Release mRelease;
    QNetworkAccessManager* mNetwork;
    QPointer<QNetworkReply> mDownload;
    QSaveFile* mFile = nullptr;
    QString mWriteError;
    QString mDownloaded; // the verified installer, until cancel()
    bool mCancelled = false;
};
