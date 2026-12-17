#include "afm/afmlogic.h"
#include "afm/afmrunsettings.h"
#include "third_party/monocypher/monocypher-ed25519.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>

namespace {
bool fail(QString *error, const QString &text)
{
    if (error) *error = text;
    return false;
}
}

namespace AfmLogic {

qint64 maxPackageBytes() { return qint64(AfmRunSettings::load().maxPackageKiB) * 1024; }
qint64 maxScriptBytes() { return qint64(AfmRunSettings::load().maxScriptKiB) * 1024; }

QList<AfmTrustedKey> builtInKeys()
{
    // Public keys only; the matching secret keys never enter a repository or a build.
    // bluev8-afm-2: generated 2026-12-08 by the maintainer on their Mac (issue #4 7523653633);
    // the current signing key. Its secret key never leaves that Mac.
    // bluev8-afm-1: generated 2026-12-06 by Claude Code; kept only so packages already published
    // with it still install during the move to bluev8-afm-2, then retired as approved (afm/API.md).
    return {{QStringLiteral("bluev8-afm-2"),
             QByteArray::fromHex("653c7186b3c2abbdb1eee71f65c35289ac9288fe5947a6749fce5489b376b85c")},
            {QStringLiteral("bluev8-afm-1"),
             QByteArray::fromHex("4484475e2aae8235a1c4252f77dfb166ba20442e37414d93fb1a9cb224d2a6f3")}};
}

QByteArray signedMessage(const QString &keyId, const QString &version, const QString &sha256Hex)
{
    return QByteArray(Format) + '\n' + keyId.toUtf8() + '\n' + version.toUtf8() + '\n'
           + sha256Hex.toUtf8() + '\n';
}

bool validVersion(const QString &version)
{
    static const QRegularExpression pattern(QStringLiteral("^[0-9]{1,9}(\\.[0-9]{1,9}){0,3}$"));
    return pattern.match(version).hasMatch();
}

int compareVersions(const QString &a, const QString &b)
{
    const QStringList left = a.split('.'), right = b.split('.');
    for (int i = 0; i < qMax(left.size(), right.size()); ++i) {
        const qint64 x = i < left.size() ? left[i].toLongLong() : 0;
        const qint64 y = i < right.size() ? right[i].toLongLong() : 0;
        if (x != y) return x < y ? -1 : 1;
    }
    return 0;
}

bool verify(const QByteArray &package, const QList<AfmTrustedKey> &keys,
            AfmLogicPackage *out, QString *error)
{
    if (package.isEmpty()) return fail(error, QStringLiteral("empty package"));
    // Issue #4 7537201658: the refusal names both sizes; the update record (sessions.jsonl) keeps it.
    const auto tooLarge = [](const char *what, qint64 size, qint64 limit) {
        return QStringLiteral("%1 too large (%2 KiB; the limit is %3 KiB, File > BlueV8 Settings)")
            .arg(QLatin1String(what)).arg((size + 1023) / 1024).arg(limit / 1024);
    };
    if (package.size() > maxPackageBytes()) return fail(error, tooLarge("package", package.size(), maxPackageBytes()));
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(package, &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject())
        return fail(error, QStringLiteral("not a logic package (JSON object expected)"));
    const QJsonObject object = document.object();
    if (object.value(QStringLiteral("format")).toString() != QLatin1String(Format))
        return fail(error, QStringLiteral("unknown package format"));

    AfmLogicPackage candidate;
    candidate.version = object.value(QStringLiteral("version")).toString();
    candidate.keyId = object.value(QStringLiteral("key")).toString();
    candidate.sha256 = object.value(QStringLiteral("sha256")).toString();
    candidate.script = object.value(QStringLiteral("script")).toString();
    if (!validVersion(candidate.version)) return fail(error, QStringLiteral("invalid version"));
    const QByteArray script = candidate.script.toUtf8();
    if (script.isEmpty()) return fail(error, QStringLiteral("script missing"));
    if (script.size() > maxScriptBytes()) return fail(error, tooLarge("script", script.size(), maxScriptBytes()));

    const AfmTrustedKey *key = nullptr;
    for (const AfmTrustedKey &trusted : keys) {
        if (trusted.id == candidate.keyId && trusted.publicKey.size() == 32) { key = &trusted; break; }
    }
    if (!key) {
        return fail(error, keys.isEmpty() ? QStringLiteral("this build has no trusted signing key")
                                          : QStringLiteral("signed with an untrusted key"));
    }
    const QString digest = QString::fromLatin1(
        QCryptographicHash::hash(script, QCryptographicHash::Sha256).toHex());
    if (candidate.sha256 != digest) return fail(error, QStringLiteral("integrity check failed (SHA-256)"));

    const QByteArray signature = QByteArray::fromBase64(
        object.value(QStringLiteral("signature")).toString().toLatin1(),
        QByteArray::AbortOnBase64DecodingErrors);
    if (signature.size() != 64) return fail(error, QStringLiteral("signature missing or malformed"));
    const QByteArray message = signedMessage(candidate.keyId, candidate.version, candidate.sha256);
    if (crypto_ed25519_check(reinterpret_cast<const uint8_t *>(signature.constData()),
                             reinterpret_cast<const uint8_t *>(key->publicKey.constData()),
                             reinterpret_cast<const uint8_t *>(message.constData()),
                             size_t(message.size())) != 0)
        return fail(error, QStringLiteral("authenticity check failed (signature)"));
    QString why;
    if (!declaredGroups(candidate.script, &candidate.groups, &why, &candidate.engageGroups)) return fail(error, why);
    if (out) *out = candidate;
    return true;
}

namespace {
// One top-level list of names, `var <name> = ["A", "B"];`, read from the script's text.
bool declaredList(const QString &script, const QString &name, QStringList *names, QString *error)
{
    names->clear();
    // var, let or const <name> = [   (not the end of a longer name, nor a property x.<name>)
    const QRegularExpression declaration(QStringLiteral("(?<![\\w$.])(?:var|let|const)\\s+%1\\s*=\\s*\\[").arg(name));
    QRegularExpressionMatchIterator matches = declaration.globalMatch(script);
    if (!matches.hasNext()) return true;
    const QRegularExpressionMatch first = matches.next();
    const QString hint = QStringLiteral(" (write it once as: var %1 = [\"Idle\", \"Cylinders\"];)").arg(name);
    if (matches.hasNext()) return fail(error, name + QStringLiteral(": declared more than once") + hint);
    // The list ends at the first ] outside a double-quoted string.
    const qsizetype begin = first.capturedEnd() - 1;
    qsizetype end = -1;
    bool inString = false, escaped = false;
    for (qsizetype i = begin + 1; i < script.size() && end < 0; ++i) {
        const QChar c = script.at(i);
        if (inString) {
            if (escaped) escaped = false;
            else if (c == u'\\') escaped = true;
            else if (c == u'"') inString = false;
        } else if (c == u'"') {
            inString = true;
        } else if (c == u']') {
            end = i;
        }
    }
    if (end < 0) return fail(error, name + QStringLiteral(": the list is not closed with ]") + hint);
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(script.mid(begin, end - begin + 1).toUtf8(), &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isArray())
        return fail(error, name + QStringLiteral(": must be a list of names in double quotes") + hint);
    QStringList found;
    const QJsonArray list = document.array();
    for (const QJsonValue &value : list) {
        if (!value.isString() || value.toString().trimmed().isEmpty())
            return fail(error, name + QStringLiteral(": each group must be a name, not empty") + hint);
        if (found.contains(value.toString()))
            return fail(error, QStringLiteral("%1: \"%2\" is listed twice").arg(name, value.toString()));
        found.append(value.toString());
    }
    *names = found;
    return true;
}
} // namespace

bool declaredGroups(const QString &script, QStringList *groups, QString *error, QStringList *engage)
{
    if (groups) groups->clear();
    if (engage) engage->clear();
    QStringList send, waiting;
    if (!declaredList(script, QStringLiteral("sendGroups"), &send, error)) return false;
    // Issue #23 7804476605 (the manual switch, Engage): each group that waits for it is a send group.
    if (!declaredList(script, QStringLiteral("engageGroups"), &waiting, error)) return false;
    for (const QString &group : waiting)
        if (!send.contains(group))
            return fail(error, QStringLiteral("engageGroups: \"%1\" is not in sendGroups").arg(group));
    if (groups) *groups = send;
    if (engage) *engage = waiting;
    return true;
}

} // namespace AfmLogic

AfmLogicStore::AfmLogicStore(const QList<AfmTrustedKey> &keys) : mKeys(keys) {}

QString AfmLogicStore::removeLegacyCache(const QString &dataDirectory)
{
    const QDir folder(QDir(dataDirectory).filePath(QStringLiteral("logic")));
    const QString path = folder.filePath(QStringLiteral("afm-logic.json"));
    if (QFileInfo(folder.absolutePath()).isSymLink() || QFileInfo(path).isSymLink())
        return QStringLiteral("old logic cache path is a link; left in place and not used");
    QFile file(path);
    if (!file.exists()) return {};
    // Only this program's own package file: anything else under that name is left alone.
    QByteArray head;
    if (file.size() <= AfmLogic::maxPackageBytes() && file.open(QIODevice::ReadOnly)) head = file.readAll();
    file.close();
    const QJsonObject object = QJsonDocument::fromJson(head).object();
    if (object.value(QStringLiteral("format")).toString() != QLatin1String(AfmLogic::Format))
        return QStringLiteral("old logic file %1 left in place (not a BlueV8 logic package); it is not used").arg(path);
    if (!QFile::remove(path))
        return QStringLiteral("old plaintext logic copy %1 could not be removed; it is not used").arg(path);
    QDir().rmdir(folder.path()); // only when empty
    return QStringLiteral("old plaintext logic copy removed (logic now stays in memory only)");
}

QString AfmLogicStore::describe() const
{
    if (!hasLogic()) return QStringLiteral("none installed");
    return QStringLiteral("v%1 (SHA-256 %2…)").arg(mCurrent.version, mCurrent.sha256.left(8));
}

AfmLogicStore::Result AfmLogicStore::install(const QByteArray &package, QString *message)
{
    const QString keeping = QStringLiteral("; keeping ") + describe();
    AfmLogicPackage candidate;
    QString why;
    if (!AfmLogic::verify(package, mKeys, &candidate, &why)) {
        if (message) *message = QStringLiteral("Update rejected: ") + why + keeping;
        return Result::Rejected;
    }
    if (hasLogic()) {
        const int order = AfmLogic::compareVersions(candidate.version, mCurrent.version);
        if (order == 0 && candidate.sha256 == mCurrent.sha256) {
            if (message) *message = QStringLiteral("Already up to date: ") + describe();
            return Result::AlreadyCurrent;
        }
        if (order <= 0) {
            if (message)
                *message = QStringLiteral("Update rejected: v%1 is %2").arg(candidate.version,
                    order < 0 ? QStringLiteral("older than the installed version")
                              : QStringLiteral("the installed version with different content")) + keeping;
            return Result::Rejected;
        }
    }
    mCurrent = candidate;
    if (message) *message = QStringLiteral("Installed AFM logic ") + describe();
    return Result::Installed;
}
