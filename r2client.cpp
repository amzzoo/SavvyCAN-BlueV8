// BlueV8 issue #2; Claude Code. See r2client.h.
#include "r2client.h"
#include "afm/afmlogic.h"
#include <QHostAddress>
#include <QJsonDocument>
#include <QJsonObject>
#include <QCryptographicHash>
#include <QMessageAuthenticationCode>
#include <QRegularExpression>
#include <QSettings>
#include <QTimeZone>
#include <algorithm>
#ifdef Q_OS_WIN
#include <windows.h>
#include <wincred.h>
#pragma comment(lib, "advapi32.lib")
#endif

namespace R2 {

Settings Settings::defaults()
{
    // Maintainer's private bucket (issue #2, 2026-12-06): Western North America, private access.
    return {QStringLiteral("https://5d6b524fafd57da2bd6990edc13015c1.r2.cloudflarestorage.com"),
            QStringLiteral("bluev8-capture"), QStringLiteral("auto"), QStringLiteral("captures/")};
}

Settings Settings::load()
{
    const Settings d = defaults();
    QSettings s;
    Settings r;
    r.endpoint = s.value(QStringLiteral("R2/Endpoint"), d.endpoint).toString().trimmed();
    r.bucket = s.value(QStringLiteral("R2/Bucket"), d.bucket).toString().trimmed();
    r.region = s.value(QStringLiteral("R2/Region"), d.region).toString().trimmed();
    r.keyPrefix = s.value(QStringLiteral("R2/KeyPrefix"), d.keyPrefix).toString().trimmed();
    while (r.endpoint.endsWith(QLatin1Char('/'))) r.endpoint.chop(1);
    return r;
}

void Settings::save() const
{
    QSettings s;
    s.setValue(QStringLiteral("R2/Endpoint"), endpoint);
    s.setValue(QStringLiteral("R2/Bucket"), bucket);
    s.setValue(QStringLiteral("R2/Region"), region);
    s.setValue(QStringLiteral("R2/KeyPrefix"), keyPrefix);
}

QString Settings::validate() const
{
    for (const QString& problem : {endpointProblem(endpoint), bucketProblem(bucket), regionProblem(region),
                                   keyPrefixProblem(keyPrefix)})
        if (!problem.isEmpty()) return problem;
    return {};
}

QString Settings::endpointProblem(const QString& endpoint)
{
    // Issue #4 7522363555 item 3: the remote is HTTPS only. Plain HTTP is accepted only for an
    // endpoint on this computer (loopback: the in-process fake S3 of the tests), never across a
    // network. Redirects are not followed (ManualRedirectPolicy below), so nothing is downgraded.
    const QUrl url(endpoint, QUrl::StrictMode);
    const bool loopback = url.host() == QLatin1String("localhost") || QHostAddress(url.host()).isLoopback();
    if (!url.isValid() || url.host().isEmpty()
        || !(url.scheme() == QLatin1String("https") || (url.scheme() == QLatin1String("http") && loopback)))
        return QStringLiteral("endpoint must be an https:// URL (http:// only for a loopback test endpoint)");
    if (!url.path().isEmpty() && url.path() != QLatin1String("/"))
        return QStringLiteral("endpoint must not contain a path; put the bucket name in Bucket");
    return {};
}

QString Settings::bucketProblem(const QString& bucket)
{
    static const QRegularExpression bucketName(QStringLiteral("^[a-z0-9][a-z0-9.-]{1,61}[a-z0-9]$"));
    if (!bucketName.match(bucket).hasMatch())
        return QStringLiteral("bucket name is not valid (3 to 63 characters: a-z, 0-9, dot and dash, starting and ending "
                              "with a letter or digit)");
    return {};
}

QString Settings::regionProblem(const QString& region)
{
    if (region.isEmpty()) return QStringLiteral("region is empty (R2 uses \"auto\")");
    return {};
}

QString Settings::keyPrefixProblem(const QString& keyPrefix)
{
    if (keyPrefix.startsWith(QLatin1Char('/'))) return QStringLiteral("key prefix must not start with /");
    return {};
}

QUrl Settings::objectUrl(const QString& key, const ByteList& query) const
{
    QByteArray path = "/" + SigV4::uriEncode(bucket.toUtf8(), false);
    if (!key.isEmpty()) path += "/" + SigV4::uriEncode(key.toUtf8(), true);
    QByteArray q;
    ByteList sorted = query;
    std::sort(sorted.begin(), sorted.end());
    for (const auto& [name, value] : sorted) {
        if (!q.isEmpty()) q += '&';
        q += SigV4::uriEncode(name, false) + '=' + SigV4::uriEncode(value, false);
    }
    QByteArray base = endpoint.toUtf8();
    while (base.endsWith('/')) base.chop(1);
    return QUrl::fromEncoded(base + path + (q.isEmpty() ? QByteArray() : "?" + q), QUrl::StrictMode);
}

QString Settings::credentialTarget() const
{
    return QStringLiteral("BlueV8/R2/%1@%2").arg(bucket, QUrl(endpoint).host());
}

QString maskedKeyId(const QString& id)
{
    const QString t = id.trimmed();
    if (t.size() <= 8) return QString(t.size(), QLatin1Char('*'));
    return t.left(4) + QStringLiteral("…") + t.right(4);
}

namespace SigV4 {

QByteArray sha256Hex(const QByteArray& data)
{
    return QCryptographicHash::hash(data, QCryptographicHash::Sha256).toHex();
}

QByteArray emptyPayloadHash()
{
    return QByteArrayLiteral("e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
}

QByteArray uriEncode(const QByteArray& raw, bool keepSlash)
{
    // RFC 3986 unreserved characters stay; everything else is %XX with upper-case hex (SigV4 rule).
    QByteArray out;
    out.reserve(raw.size() * 3);
    static const char hex[] = "0123456789ABCDEF";
    for (const char ch : raw) {
        const auto c = static_cast<unsigned char>(ch);
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_' ||
            c == '.' || c == '~' || (keepSlash && c == '/')) {
            out += char(c);
        } else {
            out += '%';
            out += hex[c >> 4];
            out += hex[c & 15];
        }
    }
    return out;
}

QByteArray amzDate(const QDateTime& utc)
{
    return utc.toUTC().toString(QStringLiteral("yyyyMMdd'T'HHmmss'Z'")).toLatin1();
}

static QByteArray trimmedValue(const QByteArray& value)
{
    // Canonical header values: leading/trailing spaces removed, inner runs of spaces collapsed.
    return value.simplified();
}

QByteArray canonicalRequest(const Request& r)
{
    ByteList query;
    for (const auto& [name, value] : r.query) query.append({uriEncode(name, false), uriEncode(value, false)});
    std::sort(query.begin(), query.end());
    QByteArray canonicalQuery;
    for (const auto& [name, value] : query) {
        if (!canonicalQuery.isEmpty()) canonicalQuery += '&';
        canonicalQuery += name + '=' + value;
    }
    ByteList headers;
    for (const auto& [name, value] : r.headers) headers.append({name.toLower().trimmed(), trimmedValue(value)});
    std::sort(headers.begin(), headers.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    QByteArray canonicalHeaders, signedHeaders;
    for (const auto& [name, value] : headers) {
        canonicalHeaders += name + ':' + value + '\n';
        if (!signedHeaders.isEmpty()) signedHeaders += ';';
        signedHeaders += name;
    }
    return r.method + '\n' + uriEncode(r.path.isEmpty() ? QByteArray("/") : r.path, true) + '\n' + canonicalQuery +
           '\n' + canonicalHeaders + '\n' + signedHeaders + '\n' + r.payloadHash;
}

static QByteArray scope(const QDateTime& utc, const QString& region)
{
    return utc.toUTC().toString(QStringLiteral("yyyyMMdd")).toLatin1() + '/' + region.toUtf8() + "/s3/aws4_request";
}

QByteArray stringToSign(const QByteArray& canonical, const QDateTime& utc, const QString& region)
{
    return "AWS4-HMAC-SHA256\n" + amzDate(utc) + '\n' + scope(utc, region) + '\n' + sha256Hex(canonical);
}

static QByteArray hmac(const QByteArray& key, const QByteArray& message)
{
    return QMessageAuthenticationCode::hash(message, key, QCryptographicHash::Sha256);
}

QByteArray signature(const QByteArray& toSign, const QString& secret, const QDateTime& utc, const QString& region)
{
    QByteArray key = hmac("AWS4" + secret.toUtf8(), utc.toUTC().toString(QStringLiteral("yyyyMMdd")).toLatin1());
    key = hmac(key, region.toUtf8());
    key = hmac(key, "s3");
    key = hmac(key, "aws4_request");
    return hmac(key, toSign).toHex();
}

QByteArray authorization(const Request& r, const Credentials& c, const QDateTime& utc, const QString& region)
{
    QByteArray signedHeaders;
    QList<QByteArray> names;
    for (const auto& header : r.headers) names.append(header.first.toLower().trimmed());
    std::sort(names.begin(), names.end());
    for (const auto& name : names) {
        if (!signedHeaders.isEmpty()) signedHeaders += ';';
        signedHeaders += name;
    }
    const QByteArray sig = signature(stringToSign(canonicalRequest(r), utc, region), c.secretAccessKey, utc, region);
    return "AWS4-HMAC-SHA256 Credential=" + c.accessKeyId.trimmed().toUtf8() + '/' + scope(utc, region) +
           ", SignedHeaders=" + signedHeaders + ", Signature=" + sig;
}

QNetworkRequest signedRequest(const Settings& s, const Credentials& c, const QByteArray& method, const QString& key,
                              const ByteList& query, const QByteArray& payloadHash, const ByteList& extraHeaders,
                              const ByteList& unsignedHeaders, const QDateTime& when)
{
    const QDateTime utc = when.isValid() ? when.toUTC() : QDateTime::currentDateTimeUtc();
    const QUrl url = s.objectUrl(key, query);
    QByteArray host = url.host(QUrl::FullyEncoded).toUtf8();
    if (url.port() != -1) host += ':' + QByteArray::number(url.port());
    Request r;
    r.method = method;
    r.path = "/" + s.bucket.toUtf8() + (key.isEmpty() ? QByteArray() : "/" + key.toUtf8());
    r.query = query;
    r.payloadHash = payloadHash;
    r.headers = {{"host", host}, {"x-amz-date", amzDate(utc)}, {"x-amz-content-sha256", payloadHash}};
    r.headers += extraHeaders;
    QNetworkRequest request(url);
    for (const auto& [name, value] : extraHeaders) request.setRawHeader(name, value);
    for (const auto& [name, value] : unsignedHeaders) request.setRawHeader(name, value);
    request.setRawHeader("x-amz-date", amzDate(utc));
    request.setRawHeader("x-amz-content-sha256", payloadHash);
    request.setRawHeader("Authorization", authorization(r, c, utc, s.region));
    // Never follow redirects with credentials; never cache.
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    request.setAttribute(QNetworkRequest::CacheLoadControlAttribute, QNetworkRequest::AlwaysNetwork);
    request.setAttribute(QNetworkRequest::CacheSaveControlAttribute, false);
    return request;
}

} // namespace SigV4

namespace CredentialStore {

static const Backend* gTestBackend = nullptr;

void setBackendForTest(const Backend* backend) { gTestBackend = backend; }

#ifdef Q_OS_WIN
static QString lastError()
{
    return QStringLiteral("Windows error %1").arg(GetLastError());
}
#endif

bool available()
{
    if (gTestBackend) return true;
#ifdef Q_OS_WIN
    return true;
#else
    return false;
#endif
}

bool save(const QString& target, const Credentials& c, QString* error)
{
    if (!c.isComplete()) {
        if (error) *error = QStringLiteral("Access Key ID and Secret Access Key are both required");
        return false;
    }
    if (gTestBackend) return gTestBackend->save(target, c, error);
#ifdef Q_OS_WIN
    const std::wstring targetName = target.toStdWString();
    const std::wstring user = c.accessKeyId.trimmed().toStdWString();
    QByteArray secret = c.secretAccessKey.toUtf8();
    CREDENTIALW cred{};
    cred.Type = CRED_TYPE_GENERIC;
    cred.TargetName = const_cast<LPWSTR>(targetName.c_str());
    cred.UserName = const_cast<LPWSTR>(user.c_str());
    cred.CredentialBlobSize = DWORD(secret.size());
    cred.CredentialBlob = reinterpret_cast<LPBYTE>(secret.data());
    cred.Persist = CRED_PERSIST_LOCAL_MACHINE; // this Windows user on this PC; survives app upgrade/uninstall
    static const std::wstring comment = L"BlueV8 SavvyCAN capture upload (Cloudflare R2 S3 key)";
    cred.Comment = const_cast<LPWSTR>(comment.c_str());
    const bool ok = CredWriteW(&cred, 0);
    if (!ok && error) *error = QStringLiteral("could not save to Windows Credential Manager (%1)").arg(lastError());
    secret.fill('\0');
    return ok;
#else
    Q_UNUSED(target);
    if (error) *error = QStringLiteral("no secure credential store on this platform");
    return false;
#endif
}

std::optional<Credentials> load(const QString& target, QString* error)
{
    if (gTestBackend) return gTestBackend->load(target, error);
#ifdef Q_OS_WIN
    PCREDENTIALW cred = nullptr;
    const std::wstring targetName = target.toStdWString();
    if (!CredReadW(targetName.c_str(), CRED_TYPE_GENERIC, 0, &cred)) {
        if (GetLastError() != ERROR_NOT_FOUND && error)
            *error = QStringLiteral("could not read Windows Credential Manager (%1)").arg(lastError());
        return std::nullopt;
    }
    Credentials c;
    c.accessKeyId = QString::fromWCharArray(cred->UserName ? cred->UserName : L"");
    c.secretAccessKey = QString::fromUtf8(reinterpret_cast<const char*>(cred->CredentialBlob), int(cred->CredentialBlobSize));
    SecureZeroMemory(cred->CredentialBlob, cred->CredentialBlobSize);
    CredFree(cred);
    if (!c.isComplete()) return std::nullopt;
    return c;
#else
    Q_UNUSED(target);
    Q_UNUSED(error);
    return std::nullopt;
#endif
}

bool remove(const QString& target, QString* error)
{
    if (gTestBackend) return gTestBackend->remove(target, error);
#ifdef Q_OS_WIN
    const std::wstring targetName = target.toStdWString();
    if (CredDeleteW(targetName.c_str(), CRED_TYPE_GENERIC, 0) || GetLastError() == ERROR_NOT_FOUND) return true;
    if (error) *error = QStringLiteral("could not delete from Windows Credential Manager (%1)").arg(lastError());
    return false;
#else
    Q_UNUSED(target);
    Q_UNUSED(error);
    return true;
#endif
}

} // namespace CredentialStore
} // namespace R2

#if __has_include("bluev8_builtin_credentials.h")
#include "bluev8_builtin_credentials.h" // generated by CMake when given BLUEV8_BUILTIN_CREDENTIALS_FILE
#endif
#ifndef BLUEV8_BUILTIN_CREDENTIALS_HEX
#define BLUEV8_BUILTIN_CREDENTIALS_HEX ""
#endif

namespace BuiltInCredentials {

Values parse(const QByteArray& json)
{
    const QJsonObject o = QJsonDocument::fromJson(json).object();
    Values v;
    v.githubToken = o.value(QStringLiteral("AFM_CHANNEL_TOKEN")).toString().trimmed();
    v.r2.accessKeyId = o.value(QStringLiteral("r2_access_key_id")).toString().trimmed();
    v.r2.secretAccessKey = o.value(QStringLiteral("r2_secret_access_key")).toString().trimmed();
    return v;
}

const Values& compiled()
{
    static const Values values = parse(QByteArray::fromHex(QByteArrayLiteral(BLUEV8_BUILTIN_CREDENTIALS_HEX)));
    return values;
}

QString gitHubToken(const QString& manual, const QString& apiUrl, const QString& owner,
                    const QString& repository, const Values& builtIn)
{
    const QString manualToken = manual.trimmed();
    if (!manualToken.isEmpty()) return manualToken;

    const QUrl endpoint = QUrl(apiUrl, QUrl::StrictMode).adjusted(QUrl::StripTrailingSlash);
    const bool defaultChannel = endpoint == QUrl(QStringLiteral("https://api.github.com"))
                                && owner == QLatin1String(AfmLogic::ChannelOwner)
                                && repository == QLatin1String(AfmLogic::ChannelRepo);
    return defaultChannel ? builtIn.githubToken : QString();
}

std::optional<R2::Credentials> r2(const std::optional<R2::Credentials>& saved, const Values& builtIn)
{
    if (saved && saved->isComplete()) return saved;
    if (builtIn.r2.isComplete()) return builtIn.r2;
    return std::nullopt;
}

} // namespace BuiltInCredentials
