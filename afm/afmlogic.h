#ifndef AFMLOGIC_H
#define AFMLOGIC_H

#include <QByteArray>
#include <QList>
#include <QString>
#include <QStringList>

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
    // Issue #23 7803210799: the send groups the script declares (AfmLogic::declaredGroups), in
    // its order; empty when it declares none. Send Logic > Groups lists them.
    QStringList groups;
    // Issue #23 7804476605: the send groups that also wait for the manual switch (Send Logic >
    // Engage), declared as   var engageGroups = ["Cylinders"];   each one of `groups`.
    QStringList engageGroups;
    bool isValid() const { return !version.isEmpty(); }
};

namespace AfmLogic {
inline constexpr char Format[] = "bluev8-afm-logic/1";
// Issue #4 7535146172 part 2: the largest package and script are settings (AFM/MaxPackageKiB,
// AFM/MaxScriptKiB, File > BlueV8 Settings); these are their defaults, the functions the values
// in use (read when a package is checked).
// Issue #4 7537201658: 32 MiB by default (the "Largest logic package / script" settings).
inline constexpr qint64 DefaultMaxPackageBytes = 32LL * 1024 * 1024;
inline constexpr qint64 DefaultMaxScriptBytes = 32LL * 1024 * 1024;
qint64 maxPackageBytes();
qint64 maxScriptBytes();
// Issue #4 7524658816 / 7525872004: a logic download that transfers nothing for a while, or is
// not finished after a longer while, ends with an error, so a stalled channel never holds an
// update open and an older request never stays open behind a retry. The limits are
// AfmRunSettings::downloadIdleS and downloadDeadlineS (adjustable, issue #4 7526447639).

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
// Issue #23 7803210799: the send groups a script declares, read from its text (no JavaScript
// runs), so the menu lists them before any Start. The declaration is written once, at the top
// level, as a JSON list of names:   var sendGroups = ["Idle", "Cylinders"];   (let or const too).
// No declaration: true with no groups. Written twice, not a JSON list of distinct non-empty
// names, or not closed: false with the reason. The run checks that the logic's own sendGroups
// is this same list once the script has loaded (AfmSimWorker::begin).
// Issue #23 7804476605: engageGroups, written the same way, is read too (into *engage); a name in
// it that is not in sendGroups: false with the reason.
bool declaredGroups(const QString &script, QStringList *groups, QString *error, QStringList *engage = nullptr);
// Parses and checks format, size, version, key, SHA-256, signature and the send groups.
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
