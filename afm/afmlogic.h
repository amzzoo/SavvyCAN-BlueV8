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

// Default download location for "Update AFM Logic": a reviewed, signed test package in the
// public savvycan-cap repository, fetched anonymously (no sign-in, no token). Settings
// AFM/UpdateOwner, AFM/UpdateRepo, AFM/UpdateRef, AFM/UpdatePath and AFM/UpdateUseGitHubSignIn
// select another (e.g. private) channel; the signature check is the same for every channel.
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

// The installed logic: one verified file, replaced only by a verified newer package.
// A rejected or failed update leaves the installed file and version untouched.
class AfmLogicStore
{
public:
    enum class Result { Installed, AlreadyCurrent, Rejected };

    AfmLogicStore(const QString &directory, const QList<AfmTrustedKey> &keys);
    // Reads and re-verifies the installed file. False when none is usable; error is
    // empty when nothing is installed.
    bool load(QString *error);
    Result install(const QByteArray &package, QString *message);
    const AfmLogicPackage &current() const { return mCurrent; }
    bool hasLogic() const { return mCurrent.isValid(); }
    QString filePath() const;
    QString describe() const; // "v1.0.0 (SHA-256 1a2b3c4d…)" or "none installed"

private:
    QString mDirectory;
    QList<AfmTrustedKey> mKeys;
    AfmLogicPackage mCurrent;
};

#endif // AFMLOGIC_H
