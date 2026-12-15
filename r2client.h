// BlueV8 issue #2; Claude Code. Cloudflare R2 (S3 API) basics for the capture upload:
// AWS Signature Version 4 request signing, the upload settings (endpoint, bucket, region,
// key prefix; plain QSettings, nothing secret) and the credential store (S3 Access Key ID
// and Secret Access Key in the Windows Credential Manager, never in QSettings, logs or files).
//
// Signing is done here with Qt's HMAC-SHA256 rather than an S3 SDK: the AWS SDK for C++
// would add a large native dependency to the Windows package for the five S3 calls we use.
// The signer is checked against the published AWS SigV4 S3 examples (unit_tests/d2/tst_r2.cpp).
#ifndef R2CLIENT_H
#define R2CLIENT_H
#include <QByteArray>
#include <QDateTime>
#include <QList>
#include <QNetworkRequest>
#include <QPair>
#include <QString>
#include <QUrl>
#include <functional>
#include <optional>

namespace R2 {

using ByteList = QList<QPair<QByteArray, QByteArray>>;

struct Credentials {
    QString accessKeyId;
    QString secretAccessKey;
    bool isComplete() const { return !accessKeyId.trimmed().isEmpty() && !secretAccessKey.isEmpty(); }
};

// Endpoint, bucket and region for the maintainer's private capture bucket (issue #2, 2026-12-06).
struct Settings {
    QString endpoint;  // https://<account>.r2.cloudflarestorage.com (no bucket, no trailing slash)
    QString bucket;
    QString region;    // R2: "auto"
    QString keyPrefix; // object keys start with this, e.g. "captures/"
    static Settings defaults();
    static Settings load();  // QSettings "R2/…", falling back to defaults()
    void save() const;
    QString validate() const; // empty when usable
    // The same checks one field at a time (issue #4 7552123787: BlueV8 Settings shows the problem
    // beside the field and saves the other fields); empty when the value is usable.
    static QString endpointProblem(const QString& endpoint);
    static QString bucketProblem(const QString& bucket);
    static QString regionProblem(const QString& region);
    static QString keyPrefixProblem(const QString& keyPrefix);
    // https://host/bucket/<key>, key percent-encoded per S3 (slashes kept).
    QUrl objectUrl(const QString& key, const ByteList& query = {}) const;
    QString credentialTarget() const; // Credential Manager target name for this endpoint+bucket
};

namespace SigV4 {
QByteArray sha256Hex(const QByteArray& data);
QByteArray emptyPayloadHash(); // SHA-256 of ""
QByteArray uriEncode(const QByteArray& raw, bool keepSlash);
QByteArray amzDate(const QDateTime& utc); // yyyyMMddTHHmmssZ

struct Request {
    QByteArray method;
    QByteArray path;     // decoded path, e.g. "/bucket/captures/x.zip"
    ByteList query;      // decoded name/value pairs
    ByteList headers;    // must include host, x-amz-date and x-amz-content-sha256; all are signed
    QByteArray payloadHash;
};
QByteArray canonicalRequest(const Request& request);
QByteArray stringToSign(const QByteArray& canonical, const QDateTime& utc, const QString& region);
QByteArray signature(const QByteArray& stringToSign, const QString& secret, const QDateTime& utc, const QString& region);
QByteArray authorization(const Request& request, const Credentials& credentials, const QDateTime& utc,
                         const QString& region);

// Builds a signed request for settings' bucket. extraHeaders are signed too (x-amz-meta-*,
// content-type, …). unsignedHeaders (e.g. If-None-Match) are sent but not signed.
QNetworkRequest signedRequest(const Settings& settings, const Credentials& credentials, const QByteArray& method,
                              const QString& key, const ByteList& query, const QByteArray& payloadHash,
                              const ByteList& extraHeaders = {}, const ByteList& unsignedHeaders = {},
                              const QDateTime& utc = QDateTime());
} // namespace SigV4

// Secrets live in the Windows Credential Manager (per user, kept across app upgrades and
// uninstall). Other platforms have no store: save() fails and load() finds nothing.
// Tests replace the backend with an in-memory one.
namespace CredentialStore {
struct Backend {
    std::function<bool(const QString& target, const Credentials&, QString* error)> save;
    std::function<std::optional<Credentials>(const QString& target, QString* error)> load;
    std::function<bool(const QString& target, QString* error)> remove;
};
bool available();
bool save(const QString& target, const Credentials& credentials, QString* error = nullptr);
std::optional<Credentials> load(const QString& target, QString* error = nullptr);
bool remove(const QString& target, QString* error = nullptr);
void setBackendForTest(const Backend* backend); // nullptr restores the platform store
} // namespace CredentialStore

// "AKIA…1234" style: enough to recognise which key is saved, never the secret.
QString maskedKeyId(const QString& accessKeyId);

} // namespace R2

// Issue #4 7523944624: default credentials — a read-only GitHub token for the private AFM logic
// channel and a dedicated least-privilege R2 key. Issue #21 7745437398: the EXE carries them only
// encrypted (tools/ci/seal_credentials.mjs, CMake BLUEV8_SEALED_CREDENTIALS_FILE: this repository's
// Windows CI, for the published installer); an ordinary build has none. The key comes from a
// password the operator enters once per PC (BuiltInUnlockDialog in r2dialogs.h): there is no
// password check to bypass, without the password they cannot be decrypted. What the user sets by
// hand always comes first; clearing it brings the default back.
// GUI thread only.
namespace BuiltInCredentials {
struct Values {
    QString githubToken;
    R2::Credentials r2;
};
// {"AFM_CHANNEL_TOKEN":"…","r2_access_key_id":"…","r2_secret_access_key":"…"}; missing fields stay empty.
Values parse(const QByteArray& json);
// nonce | tag | AES-256-GCM(JSON); nothing when the key is wrong or the data was changed.
QByteArray deriveKey(const QString& password); // slow on purpose (PBKDF2); empty when it failed
std::optional<Values> open(const QByteArray& sealed, const QByteArray& key);
// This build's defaults once unlocked (empty before, and in an ordinary build). Unlocked by the key
// kept in the Windows Credential Manager, also after an update made with the same password.
const Values& current();
bool locked(); // this build carries defaults and this PC has not unlocked them
// Decrypts them and keeps the key (never the password). False: wrong password. *warning is set when
// it worked but the key could not be kept: the password is asked again at the next start.
bool unlock(const QString& password, QString* warning = nullptr);
void setSealedForTest(const QByteArray& sealed); // and forget what was unlocked
// The embedded token is scoped to the default AFM repository on the official HTTPS API.
QString gitHubToken(const QString& manual, const QString& apiUrl, const QString& owner,
                    const QString& repository, const Values& builtIn = current());
// The token for this download would be the default one, which is still locked.
bool gitHubTokenLocked(const QString& manual, const QString& apiUrl, const QString& owner, const QString& repository);
std::optional<R2::Credentials> r2(const std::optional<R2::Credentials>& saved, const Values& builtIn = current());
} // namespace BuiltInCredentials
#endif
