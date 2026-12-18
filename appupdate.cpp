#include "appupdate.h"
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QRegularExpression>
#include <QSaveFile>
#include <QStandardPaths>
#include <memory>

AppUpdate::Version AppUpdate::parseVersion(const QString& text)
{
    static const QRegularExpression form(QStringLiteral("^(?:installer-)?V(\\d{1,9})\\.(\\d{1,9})$"));
    const auto match = form.match(text);
    if (!match.hasMatch()) return {};
    return {match.captured(1).toInt(), match.captured(2).toInt()};
}

bool AppUpdate::isNewer(const Version& candidate, const Version& running)
{
    if (!candidate.valid() || !running.valid()) return false;
    if (candidate.base != running.base) return candidate.base > running.base;
    return candidate.number > running.number;
}

QString AppUpdate::installerName()
{
    return QStringLiteral("BlueV8-Setup-x64.exe");
}

QString AppUpdate::downloadPath()
{
    // A folder of its own in the temporary folder; the installer must outlive this program.
    return QDir(QStandardPaths::writableLocation(QStandardPaths::TempLocation))
        .filePath(QStringLiteral("BlueV8-update/") + installerName());
}

QUrl AppUpdate::latestReleaseUrl()
{
    return QUrl(QStringLiteral("https://api.github.com/repos/amzzoo/SavvyCAN-BlueV8/releases/latest"));
}

bool AppUpdate::parseRelease(const QByteArray& json, Release* release)
{
    const QJsonDocument document = QJsonDocument::fromJson(json);
    if (!document.isObject()) return false;
    const QJsonObject object = document.object();
    const QString tag = object.value(QStringLiteral("tag_name")).toString();
    const Version version = parseVersion(tag);
    if (!version.valid()) return false;
    static const QRegularExpression digestForm(QStringLiteral("^sha256:([0-9a-fA-F]{64})$"));
    for (const QJsonValue& value : object.value(QStringLiteral("assets")).toArray()) {
        const QJsonObject asset = value.toObject();
        if (asset.value(QStringLiteral("name")).toString() != installerName()) continue;
        const QUrl url(asset.value(QStringLiteral("browser_download_url")).toString(), QUrl::StrictMode);
        const auto digest = digestForm.match(asset.value(QStringLiteral("digest")).toString());
        // Review L1: https only; plain http only from this PC (the tests' local server).
        const bool local = url.host() == QLatin1String("127.0.0.1") || url.host() == QLatin1String("localhost");
        if (!url.isValid() || url.host().isEmpty() || !digest.hasMatch()
            || !(url.scheme() == QLatin1String("https") || (url.scheme() == QLatin1String("http") && local))) return false;
        release->version = QStringLiteral("V%1.%2").arg(version.base).arg(version.number);
        release->parsed = version;
        release->installerUrl = url;
        release->sha256 = digest.captured(1).toLower().toLatin1();
        return true;
    }
    return false;
}

QString AppUpdate::checkSha256(const QString& path, const QByteArray& sha256)
{
    QFile file(path);
    QCryptographicHash hash(QCryptographicHash::Sha256);
    if (!file.open(QIODevice::ReadOnly) || !hash.addData(&file))
        return QObject::tr("Cannot read the downloaded installer %1: %2").arg(QDir::toNativeSeparators(path), file.errorString());
    const QByteArray actual = hash.result().toHex();
    if (actual != sha256.toLower())
        return QObject::tr("The downloaded installer's SHA-256 is %1, but GitHub gives %2.")
            .arg(QString::fromLatin1(actual), QString::fromLatin1(sha256));
    return {};
}

QString AppUpdate::checkBeforeStart(const QString& path, const QByteArray& sha256)
{
    const QString reason = checkSha256(path, sha256);
    if (reason.isEmpty()) return {};
    QFile file(path);
    if (!file.exists() || file.remove()) return reason;
    return reason + QObject::tr("\nIt could not be removed (%1); do not start %2.")
                        .arg(file.errorString(), QDir::toNativeSeparators(path));
}

AppUpdater::AppUpdater(const AppUpdate::Version& running, QObject* parent)
    : QObject(parent), mRunning(running), mNetwork(new QNetworkAccessManager(this))
{
}

void AppUpdater::check(const QUrl& url)
{
    if (!mRunning.valid()) return; // a local build: nothing to compare with
    QNetworkRequest request(url);
    request.setRawHeader("Accept", "application/vnd.github+json");
    request.setRawHeader("X-GitHub-Api-Version", "2022-11-28");
    request.setRawHeader("User-Agent", "SavvyCAN");
    request.setTransferTimeout(stallMs);
    QNetworkReply* reply = mNetwork->get(request);
    connect(reply, &QNetworkReply::finished, this, [this, reply] {
        reply->deleteLater();
        AppUpdate::Release release;
        if (reply->error() != QNetworkReply::NoError || !AppUpdate::parseRelease(reply->readAll(), &release)
            || !AppUpdate::isNewer(release.parsed, mRunning)) return;
        mRelease = release;
        emit newerVersion();
    });
}

void AppUpdater::download(const QString& path)
{
    if (mDownload) return; // guard: one download at a time
    QDir().mkpath(QFileInfo(path).absolutePath());
    // QSaveFile: the file appears under its name only once it is complete; a failed or interrupted
    // download leaves nothing there.
    auto file = std::make_unique<QSaveFile>(path);
    if (!file->open(QIODevice::WriteOnly)) {
        emit downloadFailed(tr("Cannot write %1: %2").arg(QDir::toNativeSeparators(path), file->errorString()));
        return;
    }
    mFile = file.release();
    mFile->setParent(this);
    mWriteError.clear();
    mDownloaded.clear();
    mCancelled = false;
    QNetworkRequest request(mRelease.installerUrl);
    request.setRawHeader("User-Agent", "SavvyCAN");
    request.setTransferTimeout(stallMs);
    mDownload = mNetwork->get(request);
    connect(mDownload, &QNetworkReply::readyRead, this, [this] {
        if (!mWriteError.isEmpty()) return;
        const QByteArray data = mDownload->readAll();
        if (mFile->write(data) != data.size()) {
            mWriteError = mFile->errorString();
            mDownload->abort(); // finishes the download with the reason
        }
    });
    connect(mDownload, &QNetworkReply::downloadProgress, this, &AppUpdater::downloadProgress);
    connect(mDownload, &QNetworkReply::finished, this, &AppUpdater::finishDownload);
}

void AppUpdater::cancel()
{
    mCancelled = true;
    if (mDownload) {
        mDownload->abort(); // finishDownload: the unsaved file is removed, nothing is reported
    } else if (!mDownloaded.isEmpty()) {
        QFile::remove(mDownloaded);
        mDownloaded.clear();
    }
}

void AppUpdater::finishDownload()
{
    QNetworkReply* reply = mDownload;
    mDownload = nullptr;
    reply->deleteLater();
    std::unique_ptr<QSaveFile> file(mFile); // not committed: its temporary file is removed with it
    mFile = nullptr;
    if (mCancelled) return;
    const QString path = file->fileName();
    QString reason;
    if (!mWriteError.isEmpty()) {
        reason = tr("Cannot write %1: %2").arg(QDir::toNativeSeparators(path), mWriteError);
    } else if (reply->error() != QNetworkReply::NoError) {
        reason = tr("The download failed: %1").arg(reply->errorString());
    } else {
        const QByteArray rest = reply->readAll();
        if (file->write(rest) != rest.size() || !file->commit())
            reason = tr("Cannot write %1: %2").arg(QDir::toNativeSeparators(path), file->errorString());
    }
    if (reason.isEmpty()) // a file that does not match is never left where it could be started
        reason = AppUpdate::checkBeforeStart(path, mRelease.sha256);
    if (!reason.isEmpty()) { emit downloadFailed(reason); return; }
    mDownloaded = path;
    emit downloaded(path);
}
