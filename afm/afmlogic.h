#ifndef AFMLOGIC_H
#define AFMLOGIC_H

#include <QByteArray>
#include <QList>
#include <QString>

// BlueV8 AFM simulation logic package (issue #4): one JSON file
//   {"format":"bluev8-afm-logic/1","version":"1.0.0","key":"<id>","sha256":"<hex>",
//    "signature":"<base64 Ed25519>","script":"<JavaScript>"}
// The Ed25519 signature covers  format\nkey\nversion\nsha256\n  and sha256 is the
// lowercase hex SHA-256 of the UTF-8 script. tools/afm_logic_sign.py makes packages.

struct AfmTrustedKey
{
    QString id;
    QByteArray publicKey; // 32 bytes
};

struct AfmLogicPackage
{
    QString version, keyId, sha256, script;
    bool isValid() const { return !version.isEmpty(); }
};

namespace AfmLogic {
inline constexpr char Format[] = "bluev8-afm-logic/1";
inline constexpr qint64 MaxPackageBytes = 512 * 1024;
inline constexpr qint64 MaxScriptBytes = 256 * 1024;
// Issue #4 7524658816: a logic download that transfers nothing for this long ends with an
// error (QNetworkRequest transfer timeout), so a stalled channel never holds an update open.
inline constexpr int FetchTimeoutMs = 30000;
// Issue #4 7525872004: and one not finished after this long ends with an error even while
// bytes still trickle in, so an older request never stays open behind a retry.
inline constexpr int FetchDeadlineMs = 60000;

// Default download location for the AFM logic: a reviewed, signed package in the private
// savvycan-cap repository (issue #4 7523944624), fetched at program start and by "Update AFM
// Logic" with the user's own GitHub token, else the build's default read-only token
// (BuiltInCredentials). Settings AFM/UpdateOwner, AFM/UpdateRepo, AFM/UpdateRef and
// AFM/UpdatePath select another channel; the signature check is the same for every channel.
inline constexpr char ChannelOwner[] = "amzzoo";
inline constexpr char ChannelRepo[] = "savvycan-cap";
inline constexpr char ChannelRef[] = "main";
inline constexpr char ChannelPath[] = "afm-logic/afm-logic.json";

// Public keys this build accepts; a package signed by any other key is refused.
QList<AfmTrustedKey> builtInKeys();
QByteArray signedMessage(const QString &keyId, const QString &version, const QString &sha256Hex);
bool validVersion(const QString &version);
int compareVersions(const QString &a, const QString &b); // <0, 0, >0
// Parses and checks format, size, version, key, SHA-256 and signature.
bool verify(const QByteArray &package, const QList<AfmTrustedKey> &keys,
            AfmLogicPackage *out, QString *error);
}

// The installed logic lives in memory and is replaced only by a verified newer package.
// A rejected or failed update leaves the installed version untouched.
class AfmLogicStore
{
public:
    enum class Result { Installed, AlreadyCurrent, Rejected };

    // Issue #4 7523944624: the verified package and its JavaScript live in this process's
    // memory only; nothing is written to or read from disk.
    explicit AfmLogicStore(const QList<AfmTrustedKey> &keys);
    Result install(const QByteArray &package, QString *message);
    // Older builds kept the package in <dataDirectory>/logic/afm-logic.json. That file is never
    // read again; this removes it when it is such a package (and the logic folder if then
    // empty). Returns a note for the status line, empty when there was nothing to remove.
    static QString removeLegacyCache(const QString &dataDirectory);
    bool startupFetchDone = false; // the automatic download at program start was attempted
    const AfmLogicPackage &current() const { return mCurrent; }
    bool hasLogic() const { return mCurrent.isValid(); }
    QString describe() const; // "v1.0.0 (SHA-256 1a2b3c4d…)" or "none installed"

private:
    QList<AfmTrustedKey> mKeys;
    AfmLogicPackage mCurrent;
};

#endif // AFMLOGIC_H
