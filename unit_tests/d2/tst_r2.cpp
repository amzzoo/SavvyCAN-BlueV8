// BlueV8 issue #2; Claude Code. R2 upload: SigV4 against the AWS examples, settings, the
// credential store seam, and the uploader against an in-process fake S3 (fake_s3.h):
// single PUT, multipart with bounded memory, cancel/restart resume through ListParts,
// tampered/missing/unrecorded parts, retries (5xx, dropped connection, timeout), rejected
// credentials, never overwriting, lost uploads, completion retry, connection test,
// download check and abandon. Synthetic data only; no network beyond 127.0.0.1.
// Issue #4 7552123787: the settings fields one by one, File > Upload to R2 (any ZIP, a folder packed
// first) and the folder ZIP (SessionZip::packFolder).
#include "fake_s3.h"
#include "r2client.h"
#include "r2upload.h"
#include "r2dialogs.h"
#include "sessionzip.h"
#include "systemloadstate.h"
#include "third_party/miniz/miniz.h"
#include <QElapsedTimer>
#include <QPointer>
#include <QSemaphore>
#include <QThread>
#include <QTimer>
#include <QApplication>
#include <QCoreApplication>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSettings>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QRandomGenerator>
#include <QSaveFile>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QTimeZone>
#include <QUrl>

using R2::Uploader;

namespace {
QDateTime awsDate()
{
    return QDateTime(QDate(2013, 5, 24), QTime(0, 0, 0), QTimeZone::UTC);
}
const R2::Credentials kAwsExample{QStringLiteral("AKIAIOSFODNN7EXAMPLE"), QStringLiteral("wJalrXUtnFEMI/K7MDENG/bPxRfiCYEXAMPLEKEY")};

QByteArray randomBytes(qint64 n, quint32 seed)
{
    QByteArray b(n, Qt::Uninitialized);
    QRandomGenerator g(seed);
    for (qint64 i = 0; i < n; ++i) b[i] = char(g.generate() & 0xff);
    return b;
}
} // namespace

class R2Test : public QObject
{
    Q_OBJECT
    QTemporaryDir mDir;
    QMap<QString, R2::Credentials> mStore;
    R2::CredentialStore::Backend mBackend;

    QString writeFile(const QString& name, const QByteArray& data)
    {
        const QString path = mDir.filePath(name);
        QFile f(path);
        if (!f.open(QIODevice::WriteOnly) || f.write(data) != data.size()) qFatal("cannot write test file");
        return path;
    }
    static Uploader::Options smallParts(qint64 part = 256 * 1024)
    {
        Uploader::Options o;
        o.partSize = part;
        o.singleRequestMax = part;
        o.parallel = 2;
        o.backoffBaseMs = 10;
        o.backoffMaxMs = 40;
        o.maxAttempts = 4;
        o.transferTimeoutMs = 5000;
        return o;
    }
    // Every entry of a ZIP: name -> data (a folder entry ends in / and has none).
    static QMap<QString, QByteArray> zipContents(const QString& path)
    {
        QMap<QString, QByteArray> out;
        QFile f(path);
        if (!f.open(QIODevice::ReadOnly)) return out;
        const QByteArray data = f.readAll();
        mz_zip_archive zip;
        mz_zip_zero_struct(&zip);
        if (!mz_zip_reader_init_mem(&zip, data.constData(), size_t(data.size()), 0)) return out;
        for (mz_uint i = 0; i < mz_zip_reader_get_num_files(&zip); ++i) {
            mz_zip_archive_file_stat stat;
            if (!mz_zip_reader_file_stat(&zip, i, &stat)) break;
            size_t size = 0;
            void* bytes = mz_zip_reader_is_file_a_directory(&zip, i) ? nullptr : mz_zip_reader_extract_to_heap(&zip, i, &size, 0);
            out.insert(QString::fromUtf8(stat.m_filename), bytes ? QByteArray(static_cast<const char*>(bytes), qsizetype(size)) : QByteArray());
            mz_free(bytes);
        }
        mz_zip_reader_end(&zip);
        return out;
    }
    static Uploader::Result run(Uploader& u, const QString& file, const QString& session = QStringLiteral("S1"))
    {
        QSignalSpy spy(&u, &Uploader::finished);
        u.start(file, session);
        if (spy.isEmpty() && !spy.wait(30000)) return {};
        return spy.takeFirst().at(0).value<Uploader::Result>();
    }

private slots:
    void initTestCase()
    {
        QVERIFY(mDir.isValid());
        // Keep R2 settings of this test away from the user's real settings.
        QCoreApplication::setOrganizationName(QStringLiteral("BlueV8Test"));
        QCoreApplication::setApplicationName(QStringLiteral("r2-test"));
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, mDir.path());
        mBackend.save = [this](const QString& t, const R2::Credentials& c, QString*) { mStore.insert(t, c); return true; };
        mBackend.load = [this](const QString& t, QString*) -> std::optional<R2::Credentials> {
            if (!mStore.contains(t)) return std::nullopt;
            return mStore.value(t);
        };
        mBackend.remove = [this](const QString& t, QString*) { mStore.remove(t); return true; };
    }

    // The four S3 examples of the AWS SigV4 documentation ("Examples: Signature Calculations"),
    // region us-east-1, 2013-05-24, the documented example key.
    void sigv4AwsExamples()
    {
        const QByteArray empty = R2::SigV4::emptyPayloadHash();
        QCOMPARE(R2::SigV4::sha256Hex(""), empty);
        const QString region = QStringLiteral("us-east-1");
        R2::SigV4::Request get{"GET", "/test.txt", {}, {{"Host", "examplebucket.s3.amazonaws.com"}, {"Range", "bytes=0-9"},
                               {"x-amz-content-sha256", empty}, {"x-amz-date", "20130524T000000Z"}}, empty};
        QCOMPARE(R2::SigV4::authorization(get, kAwsExample, awsDate(), region),
                 QByteArray("AWS4-HMAC-SHA256 Credential=AKIAIOSFODNN7EXAMPLE/20130524/us-east-1/s3/aws4_request, "
                            "SignedHeaders=host;range;x-amz-content-sha256;x-amz-date, "
                            "Signature=f0e8bdb87c964420e857bd35b5d6ed310bd44f0170aba48dd91039c6036bdb41"));

        const QByteArray body = "Welcome to Amazon S3.";
        QCOMPARE(R2::SigV4::sha256Hex(body), QByteArray("44ce7dd67c959e0d3524ffac1771dfbba87d2b6b4b4e99e42034a8b803f8b072"));
        R2::SigV4::Request put{"PUT", "/test$file.text", {}, {{"Host", "examplebucket.s3.amazonaws.com"},
                               {"Date", "Fri, 24 May 2013 00:00:00 GMT"}, {"x-amz-date", "20130524T000000Z"},
                               {"x-amz-storage-class", "REDUCED_REDUNDANCY"}, {"x-amz-content-sha256", R2::SigV4::sha256Hex(body)}},
                               R2::SigV4::sha256Hex(body)};
        QVERIFY(R2::SigV4::canonicalRequest(put).startsWith("PUT\n/test%24file.text\n\n"));
        QVERIFY(R2::SigV4::authorization(put, kAwsExample, awsDate(), region)
                    .endsWith("Signature=98ad721746da40c64f1a55b78f14c238d841ea1380cd77a1b5971af0ece108bd"));

        R2::SigV4::Request lifecycle{"GET", "/", {{"lifecycle", ""}}, {{"Host", "examplebucket.s3.amazonaws.com"},
                                     {"x-amz-date", "20130524T000000Z"}, {"x-amz-content-sha256", empty}}, empty};
        QVERIFY(R2::SigV4::authorization(lifecycle, kAwsExample, awsDate(), region)
                    .endsWith("Signature=fea454ca298b7da1c68078a5d1bdbfbbe0d65c699e0f91ac7a200a0136783543"));

        R2::SigV4::Request list{"GET", "/", {{"prefix", "J"}, {"max-keys", "2"}}, {{"Host", "examplebucket.s3.amazonaws.com"},
                                {"x-amz-date", "20130524T000000Z"}, {"x-amz-content-sha256", empty}}, empty};
        QVERIFY(R2::SigV4::canonicalRequest(list).contains("\nmax-keys=2&prefix=J\n"));
        QVERIFY(R2::SigV4::authorization(list, kAwsExample, awsDate(), region)
                    .endsWith("Signature=34b48302e7b5fa45bde8084f4b7868a86f0a534bc59db6670ed5711ef69dc6f7"));
    }

    // Issue #4 7523944624: a build's defaults (fake values here). What the user set by hand
    // comes first; clearing it brings the default back; an ordinary build has none.
    void builtInCredentialsPrecedence()
    {
        const auto v = BuiltInCredentials::parse(R"({"AFM_CHANNEL_TOKEN":" ghp_fake ","r2_access_key_id":"AKFAKE","r2_secret_access_key":"s3cr3t"})");
        QCOMPARE(v.githubToken, QStringLiteral("ghp_fake"));
        const QString api = QStringLiteral("https://api.github.com");
        const QString owner = QStringLiteral("amzzoo");
        const QString repo = QStringLiteral("savvycan-cap");
        const QString customApi = QStringLiteral("https://github.example.test/api/v3");
        QCOMPARE(BuiltInCredentials::gitHubToken({}, api, owner, repo, v), QStringLiteral("ghp_fake"));
        QCOMPARE(BuiltInCredentials::gitHubToken(QStringLiteral(" mine "), customApi, owner, repo, v),
                 QStringLiteral("mine"));
        QVERIFY(BuiltInCredentials::gitHubToken({}, customApi, owner, repo, v).isEmpty());
        QVERIFY(BuiltInCredentials::gitHubToken({}, QStringLiteral("http://api.github.com"), owner, repo, v).isEmpty());
        QVERIFY(BuiltInCredentials::gitHubToken({}, api, owner, QStringLiteral("other-repo"), v).isEmpty());
        const R2::Credentials mine{QStringLiteral("AKMINE"), QStringLiteral("x")};
        QCOMPARE(BuiltInCredentials::r2(mine, v)->accessKeyId, QStringLiteral("AKMINE"));
        QCOMPARE(BuiltInCredentials::r2(std::nullopt, v)->accessKeyId, QStringLiteral("AKFAKE"));
        QCOMPARE(BuiltInCredentials::r2(R2::Credentials{}, v)->accessKeyId, QStringLiteral("AKFAKE"));
        const auto none = BuiltInCredentials::parse("not json");
        QVERIFY(none.githubToken.isEmpty() && !none.r2.isComplete());
        QVERIFY(!BuiltInCredentials::r2(std::nullopt, none));
        // This (CI/ordinary) build compiles none in: nothing to unlock, the password is never asked.
        QVERIFY(BuiltInCredentials::current().githubToken.isEmpty());
        QVERIFY(!BuiltInCredentials::current().r2.isComplete());
        QVERIFY(!BuiltInCredentials::locked());
        QVERIFY(!BuiltInCredentials::gitHubTokenLocked({}, api, owner, repo));
    }

    // Issue #21: the EXE has the defaults only encrypted. The file is the output of
    // tools/ci/seal_credentials.mjs for fake values, so the two implementations are checked together.
    void sealedCredentialsUnlock()
    {
#ifndef Q_OS_WIN
        QSKIP("only the Windows build carries credentials");
#else
        const QByteArray sealed = QByteArray::fromHex("29f30929a1c1ef89bc2e38be3d6ec43fe4996865443d8b229a478ffd8e1ba4bbf50c855bde4182ba84b5a3ec0e0ecf67d2a81c8c1335a7fb341378e6be0f4e5efd0663a135e3a3d961dd9abbab0aaa99f0d69a400f59d069830a8ba4cd0e7b07d8704d091494aabd45ca00651c90c652a8819e65f46caa45");
        const QString password = QStringLiteral("correct horse battery staple 测试");
        QVERIFY(!sealed.contains("ghp_fake") && !sealed.contains("AKFAKE") && !sealed.contains("s3cr3t"));
        const QString api = QStringLiteral("https://api.github.com"), owner = QStringLiteral("amzzoo"), repo = QStringLiteral("savvycan-cap");
        const QString keyTarget = QStringLiteral("BlueV8/BuiltInCredentials");
        R2::CredentialStore::setBackendForTest(&mBackend);
        BuiltInCredentials::setSealedForTest(sealed);
        auto cleanup = qScopeGuard([&] {
            R2::CredentialStore::remove(keyTarget);
            BuiltInCredentials::setSealedForTest({});
            R2::CredentialStore::setBackendForTest(nullptr);
        });
        // Locked: no credential, and the password is needed only where the default would be used.
        QVERIFY(BuiltInCredentials::locked());
        QVERIFY(BuiltInCredentials::gitHubToken({}, api, owner, repo).isEmpty());
        QVERIFY(!BuiltInCredentials::r2(std::nullopt));
        QVERIFY(BuiltInCredentials::gitHubTokenLocked({}, api, owner, repo));
        QVERIFY(!BuiltInCredentials::gitHubTokenLocked(QStringLiteral("mine"), api, owner, repo));
        QVERIFY(!BuiltInCredentials::gitHubTokenLocked({}, QStringLiteral("https://github.example.test/api/v3"), owner, repo));
        // A wrong password or changed data gives nothing and keeps nothing.
        QVERIFY(!BuiltInCredentials::unlock(QStringLiteral("correct horse battery staple")));
        QVERIFY(BuiltInCredentials::locked() && !R2::CredentialStore::load(keyTarget));
        const QByteArray key = BuiltInCredentials::deriveKey(password);
        QCOMPARE(key.size(), 32);
        for (const qsizetype at : {qsizetype(0), qsizetype(12), qsizetype(28), sealed.size() - 1}) {
            QByteArray changed = sealed;
            changed[at] = char(changed[at] ^ 1);
            QVERIFY(!BuiltInCredentials::open(changed, key));
        }
        QVERIFY(!BuiltInCredentials::open(sealed.left(28), key) && !BuiltInCredentials::open({}, key));
        // The password (spaces around it do not matter) unlocks; only the key is kept, not the password.
        QString warning;
        QVERIFY(BuiltInCredentials::unlock(QStringLiteral("  ") + password + QStringLiteral("\n"), &warning));
        QVERIFY(warning.isEmpty() && !BuiltInCredentials::locked());
        QCOMPARE(BuiltInCredentials::gitHubToken({}, api, owner, repo), QStringLiteral("ghp_fake"));
        QCOMPARE(BuiltInCredentials::r2(std::nullopt)->accessKeyId, QStringLiteral("AKFAKE"));
        QCOMPARE(BuiltInCredentials::r2(std::nullopt)->secretAccessKey, QStringLiteral("s3cr3t"));
        QCOMPARE(R2::CredentialStore::load(keyTarget)->secretAccessKey, QString::fromLatin1(key.toHex()));
        // The next start opens them with the kept key; a build made with another password asks again.
        BuiltInCredentials::setSealedForTest(sealed);
        QVERIFY(!BuiltInCredentials::locked());
        QByteArray other = sealed;
        other[20] = char(other[20] ^ 1);
        BuiltInCredentials::setSealedForTest(other);
        QVERIFY(BuiltInCredentials::locked());
        // The key cannot be kept: unlocked for this run, and it says so.
        const R2::CredentialStore::Backend failing{[](const QString&, const R2::Credentials&, QString* e) { if (e) *e = QStringLiteral("disk full"); return false; },
                                                   [](const QString&, QString*) { return std::optional<R2::Credentials>(); },
                                                   [](const QString&, QString*) { return true; }};
        R2::CredentialStore::setBackendForTest(&failing);
        BuiltInCredentials::setSealedForTest(sealed);
        QVERIFY(BuiltInCredentials::unlock(password, &warning));
        QCOMPARE(warning, QStringLiteral("disk full"));
        QVERIFY(!BuiltInCredentials::locked());
        R2::CredentialStore::setBackendForTest(&mBackend);
#endif
    }

    // Issue #21: the password window. One at a time; Cancel and a wrong password leave it locked; the
    // connection test of the R2 settings goes on by itself after Unlock.
    void unlockDialog()
    {
#ifndef Q_OS_WIN
        QSKIP("only the Windows build carries credentials");
#else
        R2::CredentialStore::setBackendForTest(&mBackend);
        BuiltInCredentials::setSealedForTest(QByteArray::fromHex("29f30929a1c1ef89bc2e38be3d6ec43fe4996865443d8b229a478ffd8e1ba4bbf50c855bde4182ba84b5a3ec0e0ecf67d2a81c8c1335a7fb341378e6be0f4e5efd0663a135e3a3d961dd9abbab0aaa99f0d69a400f59d069830a8ba4cd0e7b07d8704d091494aabd45ca00651c90c652a8819e65f46caa45"));
        auto cleanup = qScopeGuard([&] {
            R2::CredentialStore::remove(QStringLiteral("BlueV8/BuiltInCredentials"));
            BuiltInCredentials::setSealedForTest({});
            R2::CredentialStore::setBackendForTest(nullptr);
        });
        const auto window = [] { return qobject_cast<BuiltInUnlockDialog*>(QApplication::activeModalWidget()); };
        QList<bool> answers;
        BuiltInUnlockDialog::request(nullptr, [&](bool ok) { answers << ok; });
        QPointer<BuiltInUnlockDialog> dialog = window();
        QVERIFY(dialog);
        BuiltInUnlockDialog::request(nullptr, [&](bool ok) { answers << ok; });
        QCOMPARE(window(), dialog.data()); // the same window answers both
        dialog->reject();
        QCOMPARE(answers, QList<bool>({false, false}));
        QVERIFY(BuiltInCredentials::locked());
        QTRY_VERIFY(!dialog);

        answers.clear();
        BuiltInUnlockDialog::request(nullptr, [&](bool ok) { answers << ok; });
        dialog = window();
        QVERIFY(dialog);
        auto* password = dialog->findChild<QLineEdit*>(QStringLiteral("builtInPassword"));
        auto* button = dialog->findChild<QPushButton*>(QStringLiteral("builtInUnlockButton"));
        QVERIFY(password && button && !button->isEnabled());
        QCOMPARE(password->echoMode(), QLineEdit::Password);
        password->setText(QStringLiteral("wrong"));
        button->click();
        QVERIFY(dialog && dialog->isVisible() && answers.isEmpty());
        QVERIFY(dialog->findChild<QLabel*>(QStringLiteral("builtInUnlockStatus"))->text().contains(QStringLiteral("Wrong password")));
        password->setText(QStringLiteral("correct horse battery staple 测试"));
        button->click();
        QCOMPARE(answers, QList<bool>({true}));
        QVERIFY(!BuiltInCredentials::locked());
#endif
    }

    // Issue #21, CI only: opens the file compiled into the installer with its password and keeps the key
    // in this Windows user's real Credential Manager, as entering the password does. The installed
    // program then starts unlocked and the workflow checks that it downloads the AFM logic.
    void unlockThisRunner()
    {
        const QString file = qEnvironmentVariable("BLUEV8_TEST_SEALED_FILE"), password = qEnvironmentVariable("BLUEV8_TEST_PASSWORD");
        if (file.isEmpty()) QSKIP("CI only: BLUEV8_TEST_SEALED_FILE");
        QFile f(file);
        QVERIFY(f.open(QIODevice::ReadOnly));
        BuiltInCredentials::setSealedForTest(f.readAll());
        auto cleanup = qScopeGuard([] { BuiltInCredentials::setSealedForTest({}); });
        QString warning;
        QVERIFY(BuiltInCredentials::unlock(password, &warning));
        QVERIFY2(warning.isEmpty(), qPrintable(warning));
        QVERIFY(!BuiltInCredentials::current().githubToken.isEmpty() && BuiltInCredentials::current().r2.isComplete());
    }
    void settingsKeysAndCredentialStore()
    {
        const R2::Settings d = R2::Settings::defaults();
        QCOMPARE(d.validate(), QString());
        QCOMPARE(d.bucket, QStringLiteral("bluev8-capture"));
        QCOMPARE(d.region, QStringLiteral("auto"));
        QVERIFY(d.endpoint.startsWith(QStringLiteral("https://")) && d.endpoint.endsWith(QStringLiteral(".r2.cloudflarestorage.com")));
        R2::Settings bad = d;
        bad.endpoint += QStringLiteral("/bluev8-capture");
        QVERIFY(!bad.validate().isEmpty());
        bad = d;
        bad.bucket = QStringLiteral("Bad_Bucket");
        QVERIFY(!bad.validate().isEmpty());
        // Issue #4 7522363555 item 3: HTTPS only; plain HTTP only on this computer (loopback).
        for (const char* endpoint : {"http://example.r2.cloudflarestorage.com", "http://192.168.1.10:9000", "ftp://127.0.0.1"}) {
            bad = d; bad.endpoint = QString::fromLatin1(endpoint);
            QVERIFY2(bad.validate().contains(QStringLiteral("https://")), endpoint);
        }
        for (const char* endpoint : {"http://127.0.0.1:9000", "http://localhost:9000", "http://[::1]:9000"}) {
            R2::Settings local = d; local.endpoint = QString::fromLatin1(endpoint);
            QVERIFY2(local.validate().isEmpty(), endpoint);
        }
        QCOMPARE(d.objectUrl(QStringLiteral("captures/a b/x+y.zip"), {{"partNumber", "3"}, {"uploadId", "a/b=c"}}).toEncoded(),
                 QByteArray(d.endpoint.toUtf8() + "/bluev8-capture/captures/a%20b/x%2By.zip?partNumber=3&uploadId=a%2Fb%3Dc"));

        // Issue #4 7540360218: the object has the ZIP's name (no session folder, no SHA-256), -N for the
        // next copy; it never leaves the prefix. Issue #16: Chinese is kept and nothing is cut; only
        // spaces and what a Windows file name cannot hold become _ (as in the session names).
        const QString zip = QStringLiteral("20261209_11-44-25_Cruise_restart_both_send_S01_120s.zip");
        QCOMPARE(R2::objectKeyFor(d, zip), QStringLiteral("captures/20261209_11-44-25_Cruise_restart_both_send_S01_120s.zip"));
        QCOMPARE(R2::objectKeyFor(d, zip, 2), QStringLiteral("captures/20261209_11-44-25_Cruise_restart_both_send_S01_120s-2.zip"));
        QCOMPARE(R2::objectKeyFor(d, QStringLiteral("a b?.zip")), QStringLiteral("captures/a_b_.zip"));
        QCOMPARE(R2::objectKeyFor(d, QStringLiteral("../evil/会话.zip")), QStringLiteral("captures/会话.zip"));
        const QString chinese = QStringLiteral("20261209_11-44-25_车门解锁_钥匙运行_怠速_jsv1.5_send_S01_120s.zip");
        QCOMPARE(R2::objectKeyFor(d, chinese), QStringLiteral("captures/") + chinese);
        QCOMPARE(R2::objectKeyFor(d, chinese, 2),
                 QStringLiteral("captures/20261209_11-44-25_车门解锁_钥匙运行_怠速_jsv1.5_send_S01_120s-2.zip"));
        const QString longName = QStringLiteral("20261209_11-44-25_") + QString(200, QChar(0x95E8)) + QStringLiteral("_jsv1.5_listen_S02_7s.zip");
        QCOMPARE(R2::objectKeyFor(d, longName), QStringLiteral("captures/") + longName); // no 120-character cut
        QCOMPARE(R2::objectKeyFor(d, QStringLiteral("a\tb\x01<c>|d\"e\".zip")), QStringLiteral("captures/a_b__c__d_e_.zip"));
        QCOMPARE(R2::objectKeyFor(d, QStringLiteral("x+y(1)~&.zip")), QStringLiteral("captures/x+y(1)~&.zip"));
        QCOMPARE(R2::objectKeyFor(d, QString(QStringLiteral("a")) + QChar(0xD800) + QStringLiteral("b.zip")), QStringLiteral("captures/a_b.zip")); // lone surrogate
        QCOMPARE(R2::objectKeyFor(d, QString::fromUtf8("a\xF0\x9F\x9A\x97" "b.zip")), QString::fromUtf8("captures/a\xF0\x9F\x9A\x97" "b.zip")); // a pair stays
        QCOMPARE(R2::objectKeyFor(d, QStringLiteral("..zip")), QStringLiteral("captures/capture.zip"));
        QCOMPARE(R2::maskedKeyId(QStringLiteral("0123456789abcdef")), QStringLiteral("0123…cdef"));
        QVERIFY(!R2::maskedKeyId(QStringLiteral("0123456789abcdef")).contains(QStringLiteral("4567")));

#ifndef Q_OS_WIN
        QVERIFY(!R2::CredentialStore::available());
        QString error;
        QVERIFY(!R2::CredentialStore::save(QStringLiteral("t"), {QStringLiteral("a"), QStringLiteral("b")}, &error));
        QVERIFY(!error.isEmpty());
#endif
        R2::CredentialStore::setBackendForTest(&mBackend);
        const QString target = d.credentialTarget();
        QCOMPARE(target, QStringLiteral("BlueV8/R2/bluev8-capture@5d6b524fafd57da2bd6990edc13015c1.r2.cloudflarestorage.com"));
        QVERIFY(!R2::CredentialStore::save(target, {QStringLiteral("id"), QString()}));
        QVERIFY(R2::CredentialStore::save(target, {QStringLiteral("id"), QStringLiteral("secret")}));
        QCOMPARE(R2::CredentialStore::load(target)->secretAccessKey, QStringLiteral("secret"));
        QVERIFY(R2::CredentialStore::remove(target));
        QVERIFY(!R2::CredentialStore::load(target));
        R2::CredentialStore::setBackendForTest(nullptr);
    }

    // Issue #2 audit 7488363509 item 2: a ZIP replaced by other bytes of the same size (even with the
    // same modification time) after it was hashed is never completed on R2 under the old SHA-256.
    // The upload record is replaced even while another handle has it open for a moment (the Capture
    // Sessions list reading it on Windows): the save is retried instead of failing the upload.
    void uploadRecordSaveRetriesWhileOpen()
    {
        QTemporaryDir dir; QVERIFY(dir.isValid());
        const QString zip = dir.filePath(QStringLiteral("a.zip"));
        R2::UploadState state;
        state.fileName = QStringLiteral("a.zip");
        state.bytes = 1;
        QVERIFY(state.save(zip));
        QSemaphore opened, release;
        QThread* reader = QThread::create([&] {
            QFile f(R2::UploadState::pathFor(zip));
            const bool ok = f.open(QIODevice::ReadOnly);
            opened.release();
            if (ok) { release.tryAcquire(1, 5000); QThread::msleep(30); }
        });
        reader->start();
        QVERIFY(opened.tryAcquire(1, 5000));
#ifdef Q_OS_WIN
        { // one plain replace fails while the reader has the file open
            QSaveFile once(R2::UploadState::pathFor(zip));
            QVERIFY(once.open(QIODevice::WriteOnly));
            once.write("{}");
            QVERIFY(!once.commit());
        }
#endif
        state.uploadId = QStringLiteral("held");
        release.release(); // the reader closes 30 ms from now, inside the retries
        QString error;
        const bool saved = state.save(zip, &error);
        reader->wait(5000);
        delete reader;
        QVERIFY2(saved, qPrintable(error));
        bool loaded = false;
        QCOMPARE(R2::UploadState::load(zip, &loaded).uploadId, QStringLiteral("held"));
        QVERIFY(loaded);
    }
    void sameSizeChangeIsNeverUploaded()
    {
        FakeS3 s3;
        const qint64 part = 128 * 1024;
        const auto replace = [](const QString& path, const QByteArray& bytes) {
            const QDateTime modified = QFileInfo(path).lastModified();
            QFile f(path);
            if (!f.open(QIODevice::ReadWrite) || f.write(bytes) != bytes.size()) return false;
            f.close();
            if (!f.open(QIODevice::ReadWrite)) return false;
            const bool ok = f.setFileTime(modified, QFileDevice::FileModificationTime);
            f.close();
            return ok && QFileInfo(path).lastModified() == modified;
        };
        // Multipart: parts read after the change differ from the parts hashed.
        const QByteArray data = randomBytes(10 * part, 50), other = randomBytes(10 * part, 51);
        const QString file = writeFile(QStringLiteral("changing.zip"), data);
        std::atomic_bool changed{false}, replaced{false};
        s3.fault = [&](const FakeS3::Request& r) {
            if (r.kind == "PART" && r.part == 2 && !changed.exchange(true)) replaced = replace(file, other);
            return FakeS3::Fault{};
        };
        Uploader u(s3.settings(), s3.credentials(), smallParts(part));
        const auto r = run(u, file, QStringLiteral("2026-12-07_170000"));
        QVERIFY(changed.load()); QVERIFY(replaced.load());
        QCOMPARE(r.outcome, Uploader::Outcome::Failed);
        QVERIFY2(r.error.contains(QStringLiteral("changed after it was read")), qPrintable(r.error));
        QCOMPARE(s3.count("COMPLETE"), 0);
        QVERIFY(s3.objects.isEmpty());
        // Upload again: the file as it is now, under its own SHA-256, arrives whole.
        s3.fault = {};
        const auto again = run(u, file, QStringLiteral("2026-12-07_170000"));
        QCOMPARE(again.outcome, Uploader::Outcome::Uploaded);
        QCOMPARE(s3.objects.value(again.key).data, other);
        QCOMPARE(again.sha256, R2::SigV4::sha256Hex(other));
        // Single PUT: changed between the hash and the PUT.
        const QByteArray half = randomBytes(part / 2, 52), small2 = randomBytes(part / 2, 53);
        const QString file2 = writeFile(QStringLiteral("changing-single.zip"), half);
        changed = false; replaced = false;
        s3.fault = [&](const FakeS3::Request& r) {
            if (r.kind == "HEAD" && !changed.exchange(true)) replaced = replace(file2, small2);
            return FakeS3::Fault{};
        };
        const int objects = s3.objects.size();
        const auto single = run(u, file2, QStringLiteral("2026-12-07_171500"));
        QVERIFY(changed.load()); QVERIFY(replaced.load());
        QCOMPARE(single.outcome, Uploader::Outcome::Failed);
        QVERIFY2(single.error.contains(QStringLiteral("changed after it was read")), qPrintable(single.error));
        QCOMPARE(s3.objects.size(), objects);
        s3.fault = {};
    }
    void singlePutThenAlreadyUploaded()
    {
        FakeS3 s3;
        const QByteArray data = randomBytes(200 * 1024, 1);
        const QString file = writeFile(QStringLiteral("single.zip"), data);
        Uploader u(s3.settings(), s3.credentials(), smallParts());
        const auto r = run(u, file, QStringLiteral("2026-12-07_101500"));
        QCOMPARE(r.outcome, Uploader::Outcome::Uploaded);
        QVERIFY2(r.error.isEmpty(), qPrintable(r.error));
        QVERIFY(!r.multipart);
        QVERIFY(r.sizeVerified && r.sha256MetadataVerified);
        QVERIFY(r.verification.contains(QStringLiteral("whole file")));
        QCOMPARE(s3.count("PUT"), 1);
        QCOMPARE(s3.objects.value(r.key).data, data);
        QCOMPARE(s3.objects.value(r.key).meta.value("sha256"), R2::SigV4::sha256Hex(data));
        QCOMPARE(r.key, QStringLiteral("captures/single.zip")); // issue #4 7540360218: the ZIP's name
        QCOMPARE(s3.signatureFailures, 0);
        QCOMPARE(u.progress().confirmed, qint64(data.size()));

        bool ok = false;
        const auto state = R2::UploadState::load(file, &ok);
        QVERIFY(ok && !state.completedUtc.isEmpty() && state.uploadId.isEmpty());

        // Upload again: checked, not sent again.
        s3.log.clear();
        const auto again = run(u, file, QStringLiteral("2026-12-07_101500"));
        QCOMPARE(again.outcome, Uploader::Outcome::AlreadyUploaded);
        QCOMPARE(s3.log, QList<QByteArray>{"HEAD " + r.key.toUtf8()});
        // Same file, record deleted: the HEAD check still finds it and nothing is re-sent.
        QVERIFY(QFile::remove(R2::UploadState::pathFor(file)));
        s3.log.clear();
        QCOMPARE(run(u, file, QStringLiteral("2026-12-07_101500")).outcome, Uploader::Outcome::AlreadyUploaded);
        QCOMPARE(s3.count("PUT"), 0);
    }

    // Issue #16: a session folder with a Chinese name becomes a ZIP of the same name (its Chinese file
    // names inside as UTF-8), and that ZIP, like one with a long name (no 120-character cut), goes up
    // under that name, in one request and in parts. The name travels UTF-8 percent-encoded (ASCII only
    // on the wire), every request's signature holds, and the stored object has the name as it is.
    void chineseLongNameUploadsAsItIs()
    {
        FakeS3 s3;
        const qint64 part = 256 * 1024;
        const QString session = QStringLiteral("20261209_11-44-25_车门解锁_钥匙运行_怠速_jsv1.5_send_S01_120s");
        const QString trc = QStringLiteral("20261209T034425Z_车门解锁 钥匙运行 怠速_PCAN_USBBUS1_1.trc");
        QDir root(mDir.filePath(QStringLiteral("issue16")));
        QVERIFY(root.mkpath(session));
        {
            QFile f(QDir(root.filePath(session)).filePath(trc));
            QVERIFY(f.open(QIODevice::WriteOnly) && f.write(randomBytes(100 * 1024, 16)) == 100 * 1024);
        }
        const SessionZip::Result packed = SessionZip::packFolder(root.filePath(session));
        QVERIFY2(packed.ok, qPrintable(packed.error));
        QCOMPARE(QFileInfo(packed.zipPath).fileName(), session + QStringLiteral(".zip"));
        QVERIFY(zipContents(packed.zipPath).contains(trc));
        const QString multi = QStringLiteral("20261209_11-50-02_") + QString(150, QChar(0x95E8)) + QStringLiteral("_jsv1.5.2_listen_S02_7s.zip");
        for (const QString& file : {packed.zipPath, writeFile(multi, randomBytes(3 * part + 7, 17))}) {
            const QString name = QFileInfo(file).fileName();
            QFile read(file);
            QVERIFY(read.open(QIODevice::ReadOnly));
            const QByteArray data = read.readAll();
            read.close();
            Uploader u(s3.settings(), s3.credentials(), smallParts(part));
            s3.targets.clear();
            const auto r = run(u, file);
            QCOMPARE(r.outcome, Uploader::Outcome::Uploaded);
            QCOMPARE(r.multipart, name == multi);
            QCOMPARE(r.key, QStringLiteral("captures/") + name);
            QCOMPARE(s3.objects.value(r.key).data, data);
            QCOMPARE(s3.signatureFailures, 0);
            const QByteArray encoded = "/" + s3.bucket.toUtf8() + "/" + QUrl::toPercentEncoding(r.key, "/");
            QVERIFY(!s3.targets.isEmpty());
            for (const QByteArray& target : s3.targets) {
                for (const char c : target) QVERIFY2(uchar(c) > 32 && uchar(c) < 127, target.constData());
                QVERIFY2(target.startsWith(encoded) && (target.size() == encoded.size() || target.at(encoded.size()) == '?'),
                         target.constData());
            }
            bool ok = false;
            QCOMPARE(R2::UploadState::load(file, &ok).key, r.key);
            QVERIFY(ok);
        }
    }

    void existingDifferentObjectIsNotOverwritten()
    {
        // Issue #4 7540360218: R2 already has different files of the ZIP's name and of its -2: the
        // upload goes to -3, recorded before anything is sent; nothing is overwritten.
        FakeS3 s3;
        const QByteArray data = randomBytes(100 * 1024, 2);
        const QString file = writeFile(QStringLiteral("conflict.zip"), data);
        const QString key = R2::objectKeyFor(s3.settings(), QStringLiteral("conflict.zip"));
        const QString key2 = R2::objectKeyFor(s3.settings(), QStringLiteral("conflict.zip"), 2);
        const QString key3 = R2::objectKeyFor(s3.settings(), QStringLiteral("conflict.zip"), 3);
        s3.objects.insert(key, {QByteArray("someone else's"), "\"x\"", "application/zip", {}});
        s3.objects.insert(key2, {QByteArray("another file"), "\"y\"", "application/zip", {}});
        Uploader u(s3.settings(), s3.credentials(), smallParts());
        const auto r = run(u, file);
        QCOMPARE(r.outcome, Uploader::Outcome::Uploaded);
        QCOMPARE(r.key, key3);
        QCOMPARE(s3.log.mid(0, 3), (QList<QByteArray>{"HEAD " + key.toUtf8(), "HEAD " + key2.toUtf8(), "HEAD " + key3.toUtf8()}));
        QCOMPARE(s3.objects.value(key).data, QByteArray("someone else's"));
        QCOMPARE(s3.objects.value(key2).data, QByteArray("another file"));
        QCOMPARE(s3.objects.value(key3).data, data);
        QCOMPARE(s3.count("PUT"), 1);
        QCOMPARE(R2::UploadState::load(file).key, key3);
        // Again, and again without the record: found under -3, nothing sent a second time.
        s3.log.clear();
        QCOMPARE(run(u, file).outcome, Uploader::Outcome::AlreadyUploaded);
        QVERIFY(QFile::remove(R2::UploadState::pathFor(file)));
        const auto found = run(u, file);
        QCOMPARE(found.outcome, Uploader::Outcome::AlreadyUploaded);
        QCOMPARE(found.key, key3);
        QCOMPARE(s3.count("PUT") + s3.count("CREATE"), 0);

        // Every name taken by other files: not uploaded, nothing overwritten.
        FakeS3 full;
        const QString other = writeFile(QStringLiteral("full.zip"), data);
        for (int copy = 1; copy <= R2::kMaxKeyCopies; ++copy)
            full.objects.insert(R2::objectKeyFor(full.settings(), QStringLiteral("full.zip"), copy),
                                {QByteArray("taken"), "\"t\"", "application/zip", {}});
        Uploader v(full.settings(), full.credentials(), smallParts());
        const auto refused = run(v, other);
        QCOMPARE(refused.outcome, Uploader::Outcome::Conflict);
        QVERIFY(refused.error.contains(QStringLiteral("not overwritten")));
        QCOMPARE(full.count("HEAD"), R2::kMaxKeyCopies);
        QCOMPARE(full.count("PUT") + full.count("CREATE"), 0);
        for (const auto& o : std::as_const(full.objects)) QCOMPARE(o.data, QByteArray("taken"));

        // A record written before (key <prefix><session>/<base>-<sha16>.zip) is resumed under its own key.
        FakeS3 old;
        const QString resumed = writeFile(QStringLiteral("resumed.zip"), data);
        R2::UploadState state;
        state.fileName = QStringLiteral("resumed.zip");
        state.bytes = data.size();
        state.sha256 = R2::SigV4::sha256Hex(data);
        state.endpoint = old.settings().endpoint;
        state.bucket = old.settings().bucket;
        state.key = QStringLiteral("captures/20261208T101500000-S/resumed-") + QString::fromLatin1(state.sha256.left(16)) + ".zip";
        state.partSize = smallParts().partSize;
        QVERIFY(state.save(resumed));
        Uploader w(old.settings(), old.credentials(), smallParts());
        const auto again = run(w, resumed);
        QCOMPARE(again.outcome, Uploader::Outcome::Uploaded);
        QCOMPARE(again.key, state.key);
        QCOMPARE(old.objects.keys(), QStringList{state.key});
    }

    void multipartParallelBoundedMemory()
    {
        FakeS3 s3;
        const qint64 part = 256 * 1024;
        const QByteArray data = randomBytes(10 * part + 1234, 3); // 11 parts, the last one short
        const QString file = writeFile(QStringLiteral("multi.zip"), data);
        Uploader u(s3.settings(), s3.credentials(), smallParts(part));
        QList<Uploader::Progress> seen;
        connect(&u, &Uploader::progressChanged, this, [&seen](const Uploader::Progress& p) { seen.append(p); });
        const auto r = run(u, file);
        QCOMPARE(r.outcome, Uploader::Outcome::Uploaded);
        QVERIFY(r.multipart);
        QCOMPARE(r.partsSent, 11);
        QCOMPARE(s3.count("PART"), 11);
        QCOMPARE(s3.count("CREATE"), 1);
        QCOMPARE(s3.count("COMPLETE"), 1);
        QCOMPARE(s3.objects.value(r.key).data, data);
        QVERIFY(s3.objects.value(r.key).etag.endsWith("-11\""));
        QVERIFY(r.verification.contains(QStringLiteral("Verify by download")));
        QVERIFY2(u.peakBufferedBytes() <= 2 * part, qPrintable(QString::number(u.peakBufferedBytes())));
        QVERIFY(s3.uploads.isEmpty());
        qint64 last = -1;
        for (const auto& p : seen) {
            QVERIFY(p.confirmed <= p.total);
            QVERIFY(p.confirmed >= last); // confirmed bytes never go back or double count
            last = p.confirmed;
        }
        QCOMPARE(seen.last().phase, Uploader::Phase::Finished);
    }

    void cancelRestartResumesOnlyMissingParts()
    {
        FakeS3 s3;
        const qint64 part = 128 * 1024;
        const QByteArray data = randomBytes(12 * part, 4);
        const QString file = writeFile(QStringLiteral("resume.zip"), data);
        {
            Uploader first(s3.settings(), s3.credentials(), smallParts(part));
            connect(&first, &Uploader::progressChanged, &first, [&first](const Uploader::Progress& p) {
                if (p.partsDone >= 4) first.requestCancel();
            });
            const auto r = run(first, file);
            QCOMPARE(r.outcome, Uploader::Outcome::Canceled);
        }
        bool ok = false;
        const auto state = R2::UploadState::load(file, &ok);
        QVERIFY(ok && !state.uploadId.isEmpty());
        const int kept = state.parts.size();
        QVERIFY2(kept >= 4 && kept < 12, qPrintable(QString::number(kept)));
        QCOMPARE(s3.uploads.size(), 1);

        // "Restart": a new uploader with the same file. Tamper with one confirmed part on the
        // server, lose another, and drop a third from the local record (sent but not recorded).
        auto& remoteParts = s3.uploads.first().parts;
        const int tampered = state.parts.firstKey(), missing = state.parts.keys().at(1), unrecorded = state.parts.keys().at(2);
        remoteParts[tampered][0] = char(remoteParts[tampered][0] ^ 0x55);
        remoteParts.remove(missing);
        auto edited = state;
        edited.parts.remove(unrecorded);
        QVERIFY(edited.save(file));
        s3.log.clear();
        s3.listPageSize = 2; // at least 3 parts remain on R2: ListParts must follow pagination
        Uploader second(s3.settings(), s3.credentials(), smallParts(part));
        const auto r = run(second, file);
        QCOMPARE(r.outcome, Uploader::Outcome::Uploaded);
        QVERIFY(s3.count("LIST") >= 2);
        QCOMPARE(s3.count("CREATE"), 0);
        // Parts in flight at cancel may still reach R2 afterwards without being recorded: like the
        // "unrecorded" part they are accepted after the MD5 check, so at least kept - 2 are reused.
        QVERIFY2(r.partsReused >= kept - 2, qPrintable(QString::number(r.partsReused)));
        QCOMPARE(r.partsSent, 12 - r.partsReused);
        QVERIFY(s3.log.contains("PART " + r.key.toUtf8() + ' ' + QByteArray::number(tampered)));
        QVERIFY(s3.log.contains("PART " + r.key.toUtf8() + ' ' + QByteArray::number(missing)));
        QVERIFY(!s3.log.contains("PART " + r.key.toUtf8() + ' ' + QByteArray::number(unrecorded)));
        QCOMPARE(s3.objects.value(r.key).data, data);
    }

    void transientFailuresAreRetried()
    {
        FakeS3 s3;
        const qint64 part = 128 * 1024;
        const QByteArray data = randomBytes(8 * part, 5);
        const QString file = writeFile(QStringLiteral("retry.zip"), data);
        QHash<QByteArray, int> seen;
        s3.fault = [&seen](const FakeS3::Request& r) {
            const QByteArray id = r.kind + QByteArray::number(r.part);
            const int n = ++seen[id];
            if (r.kind == "CREATE" && n == 1) return FakeS3::Fault{FakeS3::FaultKind::Status, 503, "SlowDown"};
            if (r.kind == "PART" && r.part == 2 && n == 1) return FakeS3::Fault{FakeS3::FaultKind::Status, 500, "InternalError"};
            if (r.kind == "PART" && r.part == 5 && n <= 2) return FakeS3::Fault{FakeS3::FaultKind::Drop};
            if (r.kind == "PART" && r.part == 7 && n == 1) return FakeS3::Fault{FakeS3::FaultKind::Stall};
            if (r.kind == "PART" && r.part == 8 && n == 1) return FakeS3::Fault{FakeS3::FaultKind::Status, 429, "TooManyRequests"};
            return FakeS3::Fault{};
        };
        auto options = smallParts(part);
        options.transferTimeoutMs = 400;
        Uploader u(s3.settings(), s3.credentials(), options);
        const auto r = run(u, file);
        QVERIFY2(r.outcome == Uploader::Outcome::Uploaded, qPrintable(r.error));
        // Every fault was hit and recovered from. Qt itself resends once on a connection closed before
        // any answer, so a dropped connection is not always one of our retries.
        QCOMPARE(seen.value("CREATE0"), 2);
        QCOMPARE(seen.value("PART2"), 2);
        QVERIFY(seen.value("PART5") >= 3);
        QCOMPARE(seen.value("PART7"), 2);
        QCOMPARE(seen.value("PART8"), 2);
        QVERIFY2(r.retries >= 5, qPrintable(QString::number(r.retries)));
        QCOMPARE(s3.objects.value(r.key).data, data);
        QCOMPARE(u.progress().confirmed, qint64(data.size())); // retries are not counted twice
    }

    void retriesExhaustedKeepState()
    {
        FakeS3 s3;
        const qint64 part = 128 * 1024;
        const QString file = writeFile(QStringLiteral("down.zip"), randomBytes(4 * part, 6));
        s3.fault = [](const FakeS3::Request& r) {
            return r.kind == "PART" && r.part == 3 ? FakeS3::Fault{FakeS3::FaultKind::Status, 502, "BadGateway"} : FakeS3::Fault{};
        };
        Uploader u(s3.settings(), s3.credentials(), smallParts(part));
        const auto r = run(u, file);
        QCOMPARE(r.outcome, Uploader::Outcome::Failed);
        QVERIFY(r.error.contains(QStringLiteral("502")));
        int part3 = 0;
        for (const auto& line : s3.log) part3 += line.endsWith(" 3") && line.startsWith("PART");
        QCOMPARE(part3, 4); // maxAttempts
        bool ok = false;
        QVERIFY(!R2::UploadState::load(file, &ok).uploadId.isEmpty() && ok);
        s3.fault = {};
        QCOMPARE(run(u, file).outcome, Uploader::Outcome::Uploaded); // network back: resumes
    }

    void rejectedCredentialsStopThenResume()
    {
        FakeS3 s3;
        const qint64 part = 128 * 1024;
        const QByteArray data = randomBytes(6 * part, 7);
        const QString file = writeFile(QStringLiteral("auth.zip"), data);
        Uploader u(s3.settings(), s3.credentials(), smallParts(part));
        const auto revoke = connect(&u, &Uploader::progressChanged, this, [&s3](const Uploader::Progress& p) {
            if (p.partsDone >= 2) s3.rejectAll = true; // token revoked mid-upload
        });
        const auto r = run(u, file);
        QCOMPARE(r.outcome, Uploader::Outcome::CredentialsRejected);
        QVERIFY(r.error.contains(QStringLiteral("BlueV8 Settings")));
        QVERIFY(!r.error.contains(s3.secret));
        bool ok = false;
        const int kept = R2::UploadState::load(file, &ok).parts.size();
        QVERIFY(ok && kept >= 2);
        disconnect(revoke);

        // Wrong secret: signature rejected, also reported as a key problem.
        s3.rejectAll = false;
        u.setCredentials({s3.accessKeyId, QStringLiteral("wrong")});
        QCOMPARE(run(u, file).outcome, Uploader::Outcome::CredentialsRejected);
        QVERIFY(s3.signatureFailures > 0);

        u.setCredentials(s3.credentials());
        s3.log.clear();
        const auto resumed = run(u, file);
        QCOMPARE(resumed.outcome, Uploader::Outcome::Uploaded);
        QVERIFY(resumed.partsReused >= kept);
        QCOMPARE(resumed.partsSent + resumed.partsReused, 6);
        QCOMPARE(s3.objects.value(resumed.key).data, data);
    }

    void completionAnswerLostAndUploadLost()
    {
        FakeS3 s3;
        const qint64 part = 128 * 1024;
        const QByteArray data = randomBytes(3 * part, 8);
        const QString file = writeFile(QStringLiteral("complete.zip"), data);
        s3.fault = [](const FakeS3::Request& r) {
            static int completes = 0;
            return r.kind == "COMPLETE" && ++completes == 1 ? FakeS3::Fault{FakeS3::FaultKind::DropAfter} : FakeS3::Fault{};
        };
        Uploader u(s3.settings(), s3.credentials(), smallParts(part));
        const auto r = run(u, file);
        QVERIFY2(r.outcome == Uploader::Outcome::Uploaded, qPrintable(r.error)); // retry got NoSuchUpload, object checked
        QCOMPARE(s3.count("COMPLETE"), 2);
        QCOMPARE(s3.objects.value(r.key).data, data);

        // The object disappears from R2 later: reported, record reset, the next start sends it anew.
        s3.fault = {};
        s3.objects.clear();
        const auto lost = run(u, file);
        QCOMPARE(lost.outcome, Uploader::Outcome::Failed);
        QVERIFY(lost.error.contains(QStringLiteral("no longer has")));
        QCOMPARE(run(u, file).outcome, Uploader::Outcome::Uploaded);
        QCOMPARE(s3.objects.value(r.key).data, data);
    }

    void multipartCompletionNeverOverwrites()
    {
        // Issue #19 item 3: another computer stores a different ZIP of the same name after this
        // upload's HEAD and before its completion. The completion carries If-None-Match: *; R2
        // refuses it (412, the upload aborted): the other object stays, this ZIP goes to -2.
        FakeS3 s3;
        const qint64 part = 128 * 1024;
        const QByteArray data = randomBytes(3 * part + 99, 19);
        const QString file = writeFile(QStringLiteral("race.zip"), data);
        const QString key = R2::objectKeyFor(s3.settings(), QStringLiteral("race.zip"));
        const QString key2 = R2::objectKeyFor(s3.settings(), QStringLiteral("race.zip"), 2);
        int completes = 0;
        s3.fault = [&s3, &completes, key](const FakeS3::Request& r) {
            if (r.kind == "COMPLETE" && ++completes == 1)
                s3.objects.insert(key, {QByteArray("the other computer's ZIP"), "\"o\"", "application/zip", {}});
            return FakeS3::Fault{};
        };
        Uploader u(s3.settings(), s3.credentials(), smallParts(part));
        const auto r = run(u, file);
        QVERIFY2(r.outcome == Uploader::Outcome::Uploaded, qPrintable(r.error));
        QCOMPARE(r.key, key2);
        QCOMPARE(s3.objects.value(key).data, QByteArray("the other computer's ZIP"));
        QCOMPARE(s3.objects.value(key2).data, data);
        QCOMPARE(s3.count("COMPLETE"), 2);
        QCOMPARE(s3.count("CREATE"), 2); // the refused upload was aborted by R2: sent again under -2
        QVERIFY(s3.uploads.isEmpty());
        QCOMPARE(R2::UploadState::load(file).key, key2);

        // The same ZIP already stored under the name (an earlier completion of it went through):
        // 412, then found to be this file: uploaded, nothing overwritten, no second copy.
        FakeS3 same;
        const QString file2 = writeFile(QStringLiteral("same.zip"), data);
        const QString sameKey = R2::objectKeyFor(same.settings(), QStringLiteral("same.zip"));
        same.fault = [&same, sameKey, data](const FakeS3::Request& r) {
            if (r.kind == "COMPLETE" && !same.objects.contains(sameKey))
                same.objects.insert(sameKey, {data, "\"s-4\"", "application/zip",
                                              {{"sha256", R2::SigV4::sha256Hex(data)}}});
            return FakeS3::Fault{};
        };
        Uploader v(same.settings(), same.credentials(), smallParts(part));
        const auto again = run(v, file2);
        QVERIFY2(again.outcome == Uploader::Outcome::Uploaded || again.outcome == Uploader::Outcome::AlreadyUploaded,
                 qPrintable(again.error));
        QCOMPARE(again.key, sameKey);
        QCOMPARE(same.objects.size(), 1);
        QCOMPARE(same.count("COMPLETE"), 1);
    }

    void repeatedStartWhileBusyIsIgnored()
    {
        FakeS3 s3;
        const QString file = writeFile(QStringLiteral("busy.zip"), randomBytes(4 * 128 * 1024, 9));
        Uploader u(s3.settings(), s3.credentials(), smallParts(128 * 1024));
        QSignalSpy spy(&u, &Uploader::finished);
        u.start(file, QStringLiteral("S1"));
        QVERIFY(u.busy());
        u.start(file, QStringLiteral("S1"));
        u.testConnection();
        QVERIFY(spy.wait(30000));
        QTest::qWait(200);
        QCOMPARE(spy.size(), 1);
        QCOMPARE(s3.count("CREATE"), 1);
    }

    void connectionTestTouchesOnlyItsOwnObject()
    {
        FakeS3 s3;
        s3.objects.insert(QStringLiteral("captures/S0/keep.zip"), {QByteArray("data"), "\"e\"", "application/zip", {}});
        Uploader u(s3.settings(), s3.credentials(), smallParts());
        QSignalSpy spy(&u, &Uploader::connectionTested);
        u.testConnection();
        QVERIFY(spy.wait(10000));
        QVERIFY2(spy.first().at(0).toBool(), qPrintable(spy.first().at(1).toString()));
        QCOMPARE(s3.objects.keys(), QStringList{QStringLiteral("captures/S0/keep.zip")});
        for (const auto& line : s3.log) QVERIFY2(line.contains(" captures/_connection-test/"), line.constData());
        QCOMPARE(s3.log.size(), 3);

        Uploader wrong(s3.settings(), {s3.accessKeyId, QStringLiteral("nope")}, smallParts());
        QSignalSpy spy2(&wrong, &Uploader::connectionTested);
        wrong.testConnection();
        QVERIFY(spy2.wait(10000));
        QVERIFY(!spy2.first().at(0).toBool());
        QVERIFY(spy2.first().at(1).toString().contains(QStringLiteral("rejected")));
    }

    // Issue #4 7522363555 item 3: a redirect (here to another object) is never followed,
    // so credentials never go to another address and HTTPS is never given up.
    void redirectIsNotFollowed()
    {
        FakeS3 s3;
        const QByteArray target = (s3.settings().endpoint + QStringLiteral("/bluev8-capture/redirected-target")).toLatin1();
        s3.fault = [&](const FakeS3::Request& r) {
            FakeS3::Fault f;
            if (r.key.contains(QStringLiteral("redirected-target"))) return f; // only reached if followed
            f.kind = FakeS3::FaultKind::Status; f.status = 307; f.code = "TemporaryRedirect"; f.location = target;
            return f;
        };
        Uploader u(s3.settings(), s3.credentials(), smallParts());
        QSignalSpy spy(&u, &Uploader::connectionTested);
        u.testConnection();
        QVERIFY(spy.wait(20000));
        QVERIFY(!spy.first().at(0).toBool());
        QVERIFY(!s3.log.isEmpty());
        for (const auto& line : s3.log) QVERIFY2(!line.contains("redirected-target"), line.constData());
    }

    void downloadCheckAndAbandon()
    {
        FakeS3 s3;
        const qint64 part = 128 * 1024;
        const QByteArray data = randomBytes(3 * part + 7, 10);
        const QString file = writeFile(QStringLiteral("check.zip"), data);
        Uploader u(s3.settings(), s3.credentials(), smallParts(part));
        const auto r = run(u, file);
        QCOMPARE(r.outcome, Uploader::Outcome::Uploaded);
        QSignalSpy verified(&u, &Uploader::downloadVerified);
        u.verifyByDownload(file);
        QVERIFY(verified.wait(10000));
        QVERIFY2(verified.last().at(0).toBool(), qPrintable(verified.last().at(1).toString()));
        s3.objects[r.key].data[5] = char(s3.objects[r.key].data[5] ^ 1);
        u.verifyByDownload(file);
        QVERIFY(verified.wait(10000));
        QVERIFY(!verified.last().at(0).toBool());
        QVERIFY(verified.last().at(1).toString().contains(QStringLiteral("FAILED")));

        // Abandon an unfinished multipart upload: removed on R2 and locally; the ZIP stays.
        const QString file2 = writeFile(QStringLiteral("abandon.zip"), randomBytes(6 * part, 11));
        Uploader v(s3.settings(), s3.credentials(), smallParts(part));
        connect(&v, &Uploader::progressChanged, &v, [&v](const Uploader::Progress& p) { if (p.partsDone >= 2) v.requestCancel(); });
        QCOMPARE(run(v, file2).outcome, Uploader::Outcome::Canceled);
        QCOMPARE(s3.uploads.size(), 1);
        QSignalSpy abandoned(&v, &Uploader::abandoned);
        v.abandon(file2);
        QVERIFY(abandoned.wait(10000));
        QVERIFY(abandoned.first().at(0).toBool());
        QVERIFY(s3.uploads.isEmpty());
        QVERIFY(!QFile::exists(R2::UploadState::pathFor(file2)));
        QVERIFY(QFile::exists(file2));
        // Issue #21 audit: the discarded record does not come back when the next start ends before it has one.
        QVERIFY(QFile::rename(file2, file2 + ".away"));
        QCOMPARE(run(v, file2).outcome, Uploader::Outcome::Failed);
        QVERIFY(!QFile::exists(R2::UploadState::pathFor(file2)));
        QVERIFY(QFile::rename(file2 + ".away", file2));
        // A completed upload is never "abandoned".
        QSignalSpy abandoned2(&u, &Uploader::abandoned);
        u.abandon(file);
        QVERIFY(!abandoned2.isEmpty() || abandoned2.wait(10000));
        QVERIFY(!abandoned2.first().at(0).toBool());
        QVERIFY(s3.objects.contains(r.key));
    }

    void missingCredentialsAndChangedFile()
    {
        FakeS3 s3;
        const QString file = writeFile(QStringLiteral("nokey.zip"), randomBytes(1000, 12));
        Uploader u(s3.settings(), {}, smallParts());
        const auto r = run(u, file);
        QCOMPARE(r.outcome, Uploader::Outcome::CredentialsRejected);
        QVERIFY(s3.log.isEmpty());

        // The file is replaced by different content after a partial upload: a new upload (issue #4
        // 7540360218: under the same name, the ZIP's; nothing of it was stored, so nothing is overwritten).
        const qint64 part = 128 * 1024;
        const QString file2 = writeFile(QStringLiteral("changing.zip"), randomBytes(4 * part, 13));
        Uploader v(s3.settings(), s3.credentials(), smallParts(part));
        const auto stop = connect(&v, &Uploader::progressChanged, &v, [&v](const Uploader::Progress& p) {
            if (p.partsDone >= 1) v.requestCancel();
        });
        const auto first = run(v, file2);
        QCOMPARE(first.outcome, Uploader::Outcome::Canceled);
        disconnect(stop);
        const QByteArray other = randomBytes(4 * part, 14);
        writeFile(QStringLiteral("changing.zip"), other);
        const auto second = run(v, file2);
        QCOMPARE(second.outcome, Uploader::Outcome::Uploaded);
        QCOMPARE(second.key, first.key);
        QCOMPARE(second.partsReused, 0);
        QCOMPARE(s3.objects.value(second.key).data, other);
    }
    void settingsDialogSaveTestClear()
    {
        FakeS3 s3;
        s3.settings().save();
        R2::CredentialStore::setBackendForTest(&mBackend);
        mStore.clear();
        R2SettingsDialog dialog;
        auto* keyId = dialog.findChild<QLineEdit*>(QStringLiteral("r2KeyId"));
        auto* secret = dialog.findChild<QLineEdit*>(QStringLiteral("r2Secret"));
        QVERIFY(keyId && secret);
        // Issue #4 7533130257: the fields are empty and show the value in use; empty keeps it.
        auto* endpoint = dialog.findChild<QLineEdit*>(QStringLiteral("r2Endpoint"));
        QVERIFY(endpoint->text().isEmpty());
        QCOMPARE(endpoint->placeholderText(), s3.settings().endpoint);
        QCOMPARE(secret->echoMode(), QLineEdit::Password);
        QVERIFY(dialog.findChild<QLabel*>(QStringLiteral("r2KeyState"))->text().contains(QStringLiteral("No key saved")));

        keyId->setText(s3.accessKeyId);
        QVERIFY(!dialog.saveAll()); // secret missing
        QVERIFY(mStore.isEmpty());
        secret->setText(s3.secret);
        QVERIFY(dialog.saveAll());
        QCOMPARE(mStore.value(s3.settings().credentialTarget()).secretAccessKey, s3.secret);
        QVERIFY(secret->text().isEmpty() && keyId->text().isEmpty()); // not left on screen
        const QString state = dialog.findChild<QLabel*>(QStringLiteral("r2KeyState"))->text();
        QVERIFY(state.contains(R2::maskedKeyId(s3.accessKeyId)) && !state.contains(s3.secret));

        QSignalSpy tested(&dialog, &R2SettingsDialog::connectionTested);
        dialog.findChild<QPushButton*>(QStringLiteral("r2Test"))->click(); // uses the saved key
        QVERIFY(tested.wait(10000));
        QVERIFY2(tested.first().at(0).toBool(), qPrintable(dialog.statusText()));
        QVERIFY(s3.objects.isEmpty());

        dialog.findChild<QPushButton*>(QStringLiteral("r2Clear"))->click();
        QVERIFY(mStore.isEmpty());
        QVERIFY(!dialog.findChild<QPushButton*>(QStringLiteral("r2Clear"))->isEnabled());
        R2::CredentialStore::setBackendForTest(nullptr);
    }

    // Issue #4 7552123787: what is wrong with a typed field shows beside it, in red, while typing.
    // On Save each field is taken on its own: allowed ones are saved, a refused one keeps the value
    // in use (its text stays), and a key typed with a refused endpoint or bucket is not saved under
    // the old ones.
    void settingsFieldsAreSavedOnTheirOwn()
    {
        FakeS3 s3;
        s3.settings().save();
        R2::CredentialStore::setBackendForTest(&mBackend);
        mStore.clear();
        auto cleanup = qScopeGuard([] { R2::CredentialStore::setBackendForTest(nullptr); });
        R2SettingsDialog dialog;
        const auto edit = [&dialog](const char* name) { return dialog.findChild<QLineEdit*>(QLatin1String(name)); };
        const auto problem = [&dialog](const char* name) {
            return dialog.findChild<QLabel*>(QLatin1String(name) + QStringLiteral("Problem"));
        };
        for (const char* name : {"r2Endpoint", "r2Bucket", "r2Region", "r2Prefix", "r2KeyId", "r2Secret"}) {
            QVERIFY2(edit(name) && problem(name), name);
            QVERIFY2(problem(name)->isHidden(), name);
            QVERIFY(problem(name)->styleSheet().contains(QStringLiteral("#b00020")));
            QCOMPARE(problem(name)->parentWidget(), edit(name)->parentWidget()); // in the field's row
        }
        edit("r2Bucket")->setText(QStringLiteral("Bad_Bucket"));
        QVERIFY(!problem("r2Bucket")->isHidden());
        QVERIFY2(problem("r2Bucket")->text().contains(QStringLiteral("3 to 63 characters")), qPrintable(problem("r2Bucket")->text()));
        edit("r2Bucket")->setText(QStringLiteral("good-bucket"));
        QVERIFY(problem("r2Bucket")->isHidden());
        edit("r2Bucket")->clear();
        edit("r2Endpoint")->setText(QStringLiteral("http://example.com"));
        QVERIFY(problem("r2Endpoint")->text().contains(QStringLiteral("https://")));
        edit("r2Endpoint")->clear();
        QVERIFY(problem("r2Endpoint")->isHidden()); // empty keeps the value in use
        edit("r2Prefix")->setText(QStringLiteral("/x"));
        QVERIFY(!problem("r2Prefix")->isHidden());
        edit("r2Prefix")->clear();
        edit("r2KeyId")->setText(s3.accessKeyId);
        QVERIFY(!problem("r2Secret")->isHidden()); QVERIFY(problem("r2KeyId")->isHidden());
        edit("r2KeyId")->clear();
        QVERIFY(problem("r2Secret")->isHidden());

        // A refused endpoint keeps the one in use; the region and prefix typed with it are saved.
        edit("r2Endpoint")->setText(QStringLiteral("ftp://example.com"));
        edit("r2Region")->setText(QStringLiteral("wnam"));
        edit("r2Prefix")->setText(QStringLiteral("manual/"));
        QVERIFY(!dialog.saveAll());
        QVERIFY2(dialog.statusText().contains(QStringLiteral("endpoint must be"))
                     && dialog.statusText().contains(QStringLiteral("other R2 fields were saved")), qPrintable(dialog.statusText()));
        QCOMPARE(R2::Settings::load().endpoint, s3.settings().endpoint);
        QCOMPARE(R2::Settings::load().region, QStringLiteral("wnam"));
        QCOMPARE(R2::Settings::load().keyPrefix, QStringLiteral("manual/"));
        QCOMPARE(edit("r2Endpoint")->text(), QStringLiteral("ftp://example.com")); // left to correct
        QVERIFY(!problem("r2Endpoint")->isHidden());
        QVERIFY(edit("r2Region")->text().isEmpty());
        QCOMPARE(edit("r2Region")->placeholderText(), QStringLiteral("wnam"));
        edit("r2Endpoint")->clear();

        // The key belongs to an endpoint and bucket: not saved under the old bucket while the typed one
        // is refused; saved once the bucket is corrected (here: left empty, the one in use).
        edit("r2Bucket")->setText(QStringLiteral("-bad"));
        edit("r2KeyId")->setText(s3.accessKeyId);
        edit("r2Secret")->setText(s3.secret);
        QVERIFY(!dialog.saveAll());
        QVERIFY2(dialog.statusText().contains(QStringLiteral("key not saved")), qPrintable(dialog.statusText()));
        QVERIFY(mStore.isEmpty());
        edit("r2Bucket")->clear();
        QVERIFY2(dialog.saveAll(), qPrintable(dialog.statusText()));
        QCOMPARE(mStore.value(s3.settings().credentialTarget()).secretAccessKey, s3.secret);
        QVERIFY(edit("r2Secret")->text().isEmpty() && edit("r2KeyId")->text().isEmpty());
        // Half a key is never saved; the fields typed with it are.
        edit("r2KeyId")->setText(QStringLiteral("other-id"));
        edit("r2Region")->setText(QStringLiteral("auto"));
        QVERIFY(!dialog.saveAll());
        QVERIFY2(dialog.statusText().contains(QStringLiteral("enter both")), qPrintable(dialog.statusText()));
        QCOMPARE(R2::Settings::load().region, QStringLiteral("auto"));
        QCOMPARE(mStore.value(s3.settings().credentialTarget()).accessKeyId, s3.accessKeyId);
        s3.settings().save();
    }

    // Issue #4 7552123787: a folder as a plain ZIP next to it: its files under their relative paths,
    // empty subfolders kept, no manifest; never overwriting; free space checked first; canceled or
    // failed, nothing is left; a whole drive is not packed.
    void packFolderMakesAPlainZip()
    {
        QDir root(mDir.filePath(QStringLiteral("pack-folder")));
        QVERIFY(root.mkpath(QStringLiteral("f/sub/deeper")) && root.mkpath(QStringLiteral("f/empty")));
        const QString folder = root.filePath(QStringLiteral("f"));
        const QByteArray big = randomBytes(300 * 1024, 50);
        const QMap<QString, QByteArray> files{{QStringLiteral("a.txt"), QByteArrayLiteral("hello")},
                                              {QStringLiteral("manifest.json"), QByteArrayLiteral("{\"not\": \"a session\"}")},
                                              {QStringLiteral("sub/b.bin"), big},
                                              {QStringLiteral("sub/deeper/c.trc"), QByteArray(1000, 'x')}};
        for (auto it = files.cbegin(); it != files.cend(); ++it) {
            QFile f(QDir(folder).filePath(it.key()));
            QVERIFY(f.open(QIODevice::WriteOnly) && f.write(it.value()) == it.value().size());
        }
        QList<qint64> seen;
        const SessionZip::Result r = SessionZip::packFolder(folder + QStringLiteral("/"), [&seen](qint64 done, qint64) { seen << done; });
        QVERIFY2(r.ok, qPrintable(r.error));
        QCOMPARE(QDir::cleanPath(r.zipPath), QDir::cleanPath(root.filePath(QStringLiteral("f.zip"))));
        QCOMPARE(r.entries.size(), files.size());
        for (const auto& e : r.entries) {
            QVERIFY2(files.contains(e.name), qPrintable(e.name));
            QCOMPARE(e.sha256, QCryptographicHash::hash(files.value(e.name), QCryptographicHash::Sha256).toHex());
        }
        QVERIFY(!seen.isEmpty());
        QCOMPARE(zipContents(r.zipPath).value(QStringLiteral("empty/")), QByteArray());
        QMap<QString, QByteArray> inZip = zipContents(r.zipPath);
        QVERIFY(inZip.remove(QStringLiteral("empty/")) == 1);
        QCOMPARE(inZip, files);
        QVERIFY(!SessionZip::isFinalZip(r.zipPath)); // a plain ZIP: no session manifest
        QVERIFY(!QFile::exists(r.zipPath + QStringLiteral(".partial")));
        // Never overwriting: the same folder again gets another name.
        const SessionZip::Result again = SessionZip::packFolder(folder);
        QVERIFY2(again.ok, qPrintable(again.error));
        QCOMPARE(QFileInfo(again.zipPath).fileName(), QStringLiteral("f_2.zip"));
        // Not enough free space: refused before anything is written.
        const SessionZip::Result full = SessionZip::packFolder(folder, {}, nullptr, [](const QString&) { return qint64(1000); });
        QVERIFY(!full.ok); QVERIFY2(full.error.contains(QStringLiteral("free space")), qPrintable(full.error));
        std::atomic_bool cancel{true};
        const SessionZip::Result canceled = SessionZip::packFolder(folder, {}, &cancel);
        QVERIFY(!canceled.ok && canceled.canceled);
        const QStringList left = root.entryList(QDir::Files);
        QCOMPARE(left, QStringList({QStringLiteral("f.zip"), QStringLiteral("f_2.zip")}));
        const SessionZip::Result missing = SessionZip::packFolder(root.filePath(QStringLiteral("missing")));
        QVERIFY(!missing.ok && !missing.error.isEmpty());
        const SessionZip::Result drive = SessionZip::packFolder(QDir::rootPath());
        QVERIFY(!drive.ok); QVERIFY2(drive.error.contains(QStringLiteral("whole drive")), qPrintable(drive.error));
    }

    // Issue #4 7552123787, File > Upload to R2. Any ZIP is uploaded as it is: the session-ZIP check
    // of the Capture Sessions path does not apply. A folder is packed into a ZIP next to it when
    // Upload is pressed (not before, not during a capture), then that ZIP is uploaded the same way:
    // its SHA-256 computed here, its resume record, the check on R2; Check again does not pack again.
    void manualZipAndFolderUpload()
    {
        FakeS3 s3;
        s3.settings().save();
        R2::CredentialStore::setBackendForTest(&mBackend);
        mStore.clear();
        QVERIFY(R2::CredentialStore::save(s3.settings().credentialTarget(), s3.credentials()));
        const qint64 part = 128 * 1024;
        R2UploadDialog::optionsForTest = [part] { return smallParts(part); };
        R2UploadDialog::finalZipCheck = [](const QString&, QString* why) { *why = QStringLiteral("not a BlueV8 session ZIP"); return false; };
        auto cleanup = qScopeGuard([] {
            R2UploadDialog::setCaptureBusy(false);
            R2UploadDialog::finalZipCheck = {};
            R2UploadDialog::optionsForTest = {};
            R2::CredentialStore::setBackendForTest(nullptr);
        });
        const QByteArray zipData = randomBytes(3 * part + 7, 40);
        const QString zip = writeFile(QStringLiteral("plain-upload.zip"), zipData);
        {
            R2UploadDialog session(zip, QStringLiteral("plain-upload")); // the Capture Sessions path: unchanged
            session.startUpload();
            QVERIFY(!session.running()); QVERIFY(session.statusText().contains(QStringLiteral("not a BlueV8 session ZIP")));
        }
        {
            R2UploadDialog dialog(R2UploadDialog::Manual::Zip, zip);
            QCOMPARE(dialog.windowTitle(), QStringLiteral("Upload to R2"));
            QSignalSpy done(&dialog, &R2UploadDialog::uploadFinished);
            QVERIFY(s3.log.isEmpty()); // nothing before Upload
            dialog.findChild<QPushButton*>(QStringLiteral("r2Upload"))->click();
            QVERIFY(dialog.running());
            QVERIFY(done.wait(30000));
            QCOMPARE(dialog.lastResult().outcome, Uploader::Outcome::Uploaded);
            QCOMPARE(dialog.lastResult().key, QStringLiteral("captures/plain-upload.zip"));
            QCOMPARE(s3.objects.value(dialog.lastResult().key).data, zipData);
            QCOMPARE(dialog.lastResult().sha256, R2::SigV4::sha256Hex(zipData));
            QVERIFY(QFile::exists(R2::UploadState::pathFor(zip)));
        }

        QDir root(mDir.filePath(QStringLiteral("folder-upload")));
        QVERIFY(root.mkpath(QStringLiteral("run 1/sub")) && root.mkpath(QStringLiteral("run 1/empty")));
        const QString folder = root.filePath(QStringLiteral("run 1"));
        const QMap<QString, QByteArray> files{{QStringLiteral("a.txt"), QByteArrayLiteral("first")},
                                              {QStringLiteral("sub/b.bin"), randomBytes(2 * part + 5, 41)}};
        for (auto it = files.cbegin(); it != files.cend(); ++it) {
            QFile f(QDir(folder).filePath(it.key()));
            QVERIFY(f.open(QIODevice::WriteOnly) && f.write(it.value()) == it.value().size());
        }
        const QString packedZip = root.filePath(QStringLiteral("run 1.zip"));
        R2UploadDialog dialog(R2UploadDialog::Manual::Folder, folder);
        QVERIFY(dialog.zipPath().isEmpty());
        QVERIFY(dialog.findChild<QLabel*>(QStringLiteral("r2File"))->text().contains(QStringLiteral("run 1.zip")));
        QVERIFY(dialog.findChild<QLabel*>(QStringLiteral("r2Destination"))->text().contains(QStringLiteral("captures/run_1.zip")));
        QVERIFY(!QFile::exists(packedZip)); // nothing packed before Upload
        QSignalSpy done(&dialog, &R2UploadDialog::uploadFinished);
        R2UploadDialog::setCaptureBusy(true); // capture first: not packed during a capture
        QVERIFY(!dialog.findChild<QPushButton*>(QStringLiteral("r2Upload"))->isEnabled());
        dialog.startUpload();
        QVERIFY(!dialog.running()); QVERIFY(!QFile::exists(packedZip));
        R2UploadDialog::setCaptureBusy(false);
        dialog.findChild<QPushButton*>(QStringLiteral("r2Upload"))->click();
        QVERIFY(dialog.running());
        QVERIFY(done.wait(30000));
        QCOMPARE(dialog.lastResult().outcome, Uploader::Outcome::Uploaded);
        QCOMPARE(QDir::cleanPath(dialog.zipPath()), QDir::cleanPath(packedZip));
        QFile packed(packedZip);
        QVERIFY(packed.open(QIODevice::ReadOnly));
        const QByteArray packedData = packed.readAll();
        packed.close();
        QCOMPARE(dialog.lastResult().key, QStringLiteral("captures/run_1.zip"));
        QCOMPARE(s3.objects.value(dialog.lastResult().key).data, packedData);
        QMap<QString, QByteArray> inZip = zipContents(packedZip);
        QVERIFY(inZip.remove(QStringLiteral("empty/")) == 1);
        QCOMPARE(inZip, files);
        QVERIFY(!QFile::exists(packedZip + QStringLiteral(".partial")));
        QCOMPARE(dialog.findChild<QPushButton*>(QStringLiteral("r2Upload"))->text(), QStringLiteral("Check again"));
        done.clear();
        dialog.startUpload(); // the same ZIP: not packed again
        QVERIFY(done.wait(30000));
        QCOMPARE(dialog.lastResult().outcome, Uploader::Outcome::AlreadyUploaded);
        QVERIFY(!QFile::exists(root.filePath(QStringLiteral("run 1_2.zip"))));
    }

    // Issue #4 7552123787: packing is the upload's first step. A capture stops it (nothing sent, no
    // .partial left) and it starts again by itself after Stop; the operator's Cancel stops it for good.
    void folderPackingPausesForCaptureAndCancels()
    {
        FakeS3 s3;
        s3.settings().save();
        R2::CredentialStore::setBackendForTest(&mBackend);
        mStore.clear();
        QVERIFY(R2::CredentialStore::save(s3.settings().credentialTarget(), s3.credentials()));
        R2UploadDialog::optionsForTest = [] { return smallParts(1024 * 1024); };
        auto cleanup = qScopeGuard([] {
            R2UploadDialog::setCaptureBusy(false);
            R2UploadDialog::optionsForTest = {};
            R2::CredentialStore::setBackendForTest(nullptr);
        });
        QDir root(mDir.filePath(QStringLiteral("pause-folder")));
        QVERIFY(root.mkpath(QStringLiteral("big")));
        for (int i = 0; i < 24; ++i) { // large enough to be still packing when the capture starts
            QFile f(root.filePath(QStringLiteral("big/part%1.bin").arg(i)));
            QVERIFY(f.open(QIODevice::WriteOnly) && f.write(randomBytes(1024 * 1024, 60 + i)) == 1024 * 1024);
        }
        const QString folder = root.filePath(QStringLiteral("big"));
        {
            R2UploadDialog dialog(R2UploadDialog::Manual::Folder, folder);
            dialog.confirmForTest = [](const QString&) { return true; };
            QSignalSpy done(&dialog, &R2UploadDialog::uploadFinished);
            dialog.startUpload();
            QVERIFY(dialog.running() && dialog.packing());
            QCOMPARE(R2UploadDialog::activeDialog(), &dialog); // one upload at a time, packing included
            R2UploadDialog::setCaptureBusy(true);
            QVERIFY(dialog.pausedForCapture());
            QVERIFY(done.wait(30000));
            QCOMPARE(dialog.lastResult().outcome, Uploader::Outcome::Canceled);
            QVERIFY2(dialog.statusText().startsWith(QStringLiteral("Paused")), qPrintable(dialog.statusText()));
            QVERIFY(!dialog.running());
            QVERIFY(s3.log.isEmpty());
            QVERIFY(!QFile::exists(root.filePath(QStringLiteral("big.zip.partial"))));
            done.clear();
            R2UploadDialog::setCaptureBusy(false); // Stop: packed and uploaded by itself
            QVERIFY(dialog.running());
            QVERIFY(done.wait(60000));
            QCOMPARE(dialog.lastResult().outcome, Uploader::Outcome::Uploaded);
            QCOMPARE(QFileInfo(dialog.zipPath()).fileName(), QStringLiteral("big.zip"));
            QVERIFY(!QFile::exists(root.filePath(QStringLiteral("big_2.zip"))));
        }
        {
            s3.log.clear();
            R2UploadDialog dialog(R2UploadDialog::Manual::Folder, folder);
            QSignalSpy done(&dialog, &R2UploadDialog::uploadFinished);
            dialog.startUpload();
            QVERIFY(dialog.packing());
            dialog.findChild<QPushButton*>(QStringLiteral("r2Cancel"))->click();
            QVERIFY(done.wait(30000));
            QCOMPARE(dialog.lastResult().outcome, Uploader::Outcome::Canceled);
            QVERIFY2(dialog.statusText().startsWith(QStringLiteral("Canceled")), qPrintable(dialog.statusText()));
            QVERIFY(!dialog.running() && !dialog.packing());
            R2UploadDialog::setCaptureBusy(true);
            R2UploadDialog::setCaptureBusy(false);
            QVERIFY(!dialog.running()); // a cancel is not undone by a capture's end
            QVERIFY(s3.log.isEmpty());
            QVERIFY(!QFile::exists(root.filePath(QStringLiteral("big_2.zip.partial"))));
        }
        QCOMPARE(R2UploadDialog::activeDialog(), nullptr);
    }

    void uploadDialogUploadVerifyCancelDiscard()
    {
        FakeS3 s3;
        s3.settings().save();
        R2::CredentialStore::setBackendForTest(&mBackend);
        mStore.clear();
        const qint64 part = 128 * 1024;
        R2UploadDialog::optionsForTest = [part] { return smallParts(part); };
        const QByteArray data = randomBytes(5 * part + 99, 20);
        const QString file = writeFile(QStringLiteral("2026-12-07_120000.zip"), data);
        {
            // No key saved yet: nothing is sent, the operator is told what to do.
            R2UploadDialog dialog(file, QStringLiteral("2026-12-07_120000"));
            dialog.startUpload();
            QVERIFY(!dialog.running());
            QVERIFY(dialog.statusText().contains(QStringLiteral("No R2 key")));
            QVERIFY(s3.log.isEmpty());
        }
        QVERIFY(R2::CredentialStore::save(s3.settings().credentialTarget(), s3.credentials()));
        {
            R2UploadDialog dialog(file, QStringLiteral("2026-12-07_120000"));
            dialog.show();
            QVERIFY(s3.log.isEmpty()); // opening the window sends nothing
            QSignalSpy done(&dialog, &R2UploadDialog::uploadFinished);
            dialog.findChild<QPushButton*>(QStringLiteral("r2Upload"))->click();
            QVERIFY(dialog.running());
            QVERIFY(done.wait(30000));
            QCOMPARE(dialog.lastResult().outcome, Uploader::Outcome::Uploaded);
            QVERIFY2(dialog.statusText().startsWith(QStringLiteral("Uploaded and verified")), qPrintable(dialog.statusText()));
            QCOMPARE(dialog.findChild<QPushButton*>(QStringLiteral("r2Upload"))->text(), QStringLiteral("Check again"));
            QCOMPARE(s3.objects.value(dialog.lastResult().key).data, data);
            QCOMPARE(dialog.lastResult().key, QStringLiteral("captures/2026-12-07_120000.zip"));
            auto* verify = dialog.findChild<QPushButton*>(QStringLiteral("r2Verify"));
            QVERIFY(verify->isEnabled());
            QSignalSpy op(&dialog, &R2UploadDialog::operationFinished);
            verify->click();
            QVERIFY(op.wait(10000));
            QVERIFY2(op.first().at(0).toBool(), qPrintable(dialog.statusText()));
        }
        {
            // Reopened later: the record says it is done.
            R2UploadDialog dialog(file, QStringLiteral("2026-12-07_120000"));
            QVERIFY(dialog.statusText().startsWith(QStringLiteral("Uploaded and verified on")));
        }

        // Cancel a running upload, close refused while running, then discard the unfinished upload.
        const QString file2 = writeFile(QStringLiteral("2026-12-07_130000.zip"), randomBytes(6 * part, 21));
        s3.fault = [](const FakeS3::Request& r) {
            return r.kind == "PART" && r.part >= 3 ? FakeS3::Fault{FakeS3::FaultKind::Stall} : FakeS3::Fault{};
        };
        R2UploadDialog dialog(file2, QStringLiteral("2026-12-07_130000"));
        dialog.confirmForTest = [](const QString&) { return false; };
        dialog.show();
        QSignalSpy done(&dialog, &R2UploadDialog::uploadFinished);
        {
            // Cancel pressed at once, before the upload thread has begun: still canceled.
            dialog.startUpload();
            dialog.cancelUpload();
            QVERIFY(done.wait(10000));
            QCOMPARE(dialog.lastResult().outcome, Uploader::Outcome::Canceled);
            done.clear();
        }
        s3.log.clear();
        dialog.startUpload();
        QTRY_VERIFY_WITH_TIMEOUT(s3.count("PART") >= 3, 10000);
        dialog.close(); // "stop the upload?" -> No: stays open, keeps running
        QVERIFY(dialog.isVisible() && dialog.running());
        QVERIFY(dialog.findChild<QPushButton*>(QStringLiteral("r2Cancel"))->isEnabled());
        dialog.findChild<QPushButton*>(QStringLiteral("r2Cancel"))->click();
        QVERIFY2(done.wait(10000), qPrintable(dialog.statusText()));
        QCOMPARE(dialog.lastResult().outcome, Uploader::Outcome::Canceled);
        QCOMPARE(dialog.findChild<QPushButton*>(QStringLiteral("r2Upload"))->text(), QStringLiteral("Resume upload"));
        auto* discard = dialog.findChild<QPushButton*>(QStringLiteral("r2Discard"));
        QVERIFY(discard->isEnabled());
        s3.fault = {};
        discard->click(); // confirm -> No: nothing happens
        QCOMPARE(s3.uploads.size(), 1);
        dialog.confirmForTest = [](const QString&) { return true; };
        QSignalSpy op(&dialog, &R2UploadDialog::operationFinished);
        discard->click();
        QVERIFY(op.wait(10000));
        QVERIFY(op.first().at(0).toBool());
        QVERIFY(s3.uploads.isEmpty());
        QVERIFY(QFile::exists(file2));
        QCOMPARE(dialog.findChild<QPushButton*>(QStringLiteral("r2Upload"))->text(), QStringLiteral("Upload"));
        R2UploadDialog::optionsForTest = {};
        R2::CredentialStore::setBackendForTest(nullptr);
    }
    // Issue #2 audit 7488363509 items 1 and 6: an upload thread stuck in a slow step is never deleted
    // while it runs nor waited for long; the connection test is admitted like any R2 operation.
    void uploadThreadRetiresAndConnectionTestIsAdmitted()
    {
        FakeS3 s3;
        s3.settings().save();
        R2::CredentialStore::setBackendForTest(&mBackend);
        mStore.clear();
        QVERIFY(R2::CredentialStore::save(s3.settings().credentialTarget(), s3.credentials()));
        const qint64 part = 128 * 1024;
        R2UploadDialog::optionsForTest = [part] { return smallParts(part); };
        // Shared with the worker threads (they may outlive a failed check); their waits are bounded
        // so a regression fails the test instead of hanging it (review 7489223792).
        struct Gate { QSemaphore entered, release; };
        const auto gate = std::make_shared<Gate>();
        auto cleanup = qScopeGuard([gate] {
            gate->release.release(4);
            R2UploadDialog::setCaptureBusy(false);
            R2UploadDialog::optionsForTest = {};
            R2::CredentialStore::setBackendForTest(nullptr);
        });
        // A slow step that cannot be interrupted (like a SHA-256 read) on an upload thread.
        const auto blockThread = [&](QThread* thread) {
            auto* step = new QObject;
            step->moveToThread(thread);
            QObject::connect(thread, &QThread::finished, step, &QObject::deleteLater);
            QMetaObject::invokeMethod(step, [gate] { gate->entered.release(); gate->release.tryAcquire(1, 15000); }, Qt::QueuedConnection);
            return gate->entered.tryAcquire(1, 5000);
        };
        const QString file = writeFile(QStringLiteral("2026-12-07_160000.zip"), randomBytes(2 * part, 40));

        // 1. The window closes while its thread is stuck: it returns at once, the thread lives on.
        auto* a = new R2UploadDialog(file, QStringLiteral("2026-12-07_160000"));
        a->confirmForTest = [](const QString&) { return true; };
        QSignalSpy doneA(a, &R2UploadDialog::uploadFinished);
        a->startUpload();
        QVERIFY(doneA.wait(20000));
        QPointer<QThread> threadA = a->findChild<QThread*>(QStringLiteral("R2 upload"));
        QVERIFY(threadA);
        QVERIFY(blockThread(threadA));
        QElapsedTimer t; t.start();
        delete a;
        QVERIFY2(t.elapsed() < 1000, qPrintable(QString::number(t.elapsed())));
        QVERIFY(threadA); QVERIFY(threadA->isRunning()); // never deleted while it runs
        QCOMPARE(R2UploadDialog::retiringThreads(), 1);
        R2UploadDialog b(file, QStringLiteral("2026-12-07_160000"));
        b.confirmForTest = [](const QString&) { return true; };
        b.startUpload();
        QVERIFY(!b.running()); QVERIFY2(b.statusText().contains(QStringLiteral("still ending")), qPrintable(b.statusText()));
        R2SettingsDialog settings;
        QSignalSpy tested(&settings, &R2SettingsDialog::connectionTested);
        settings.testConnection();
        QCOMPARE(tested.count(), 1); QVERIFY(!tested.first().at(0).toBool());
        QVERIFY(settings.statusText().contains(QStringLiteral("still ending")));
        gate->release.release();
        QTRY_VERIFY_WITH_TIMEOUT(!threadA, 5000); // it deleted itself after the step
        QCOMPARE(R2UploadDialog::retiringThreads(), 0);

        // 2. The settings change while the window's thread is stuck: no 15 s wait, the new thread waits.
        QSignalSpy doneB(&b, &R2UploadDialog::uploadFinished);
        b.startUpload(); QVERIFY(b.running());
        QVERIFY(doneB.wait(20000));
        QPointer<QThread> threadB = b.findChild<QThread*>(QStringLiteral("R2 upload"));
        QVERIFY(threadB);
        QVERIFY(blockThread(threadB));
        R2::Settings moved = s3.settings();
        moved.keyPrefix = QStringLiteral("moved/");
        moved.save();
        t.restart();
        b.startUpload();
        QVERIFY2(t.elapsed() < 1000, qPrintable(QString::number(t.elapsed())));
        QVERIFY(!b.running()); QVERIFY(b.statusText().contains(QStringLiteral("still ending")));
        QVERIFY(threadB); QVERIFY(threadB->isRunning());
        gate->release.release();
        QTRY_VERIFY_WITH_TIMEOUT(!threadB, 5000);
        b.startUpload(); QVERIFY(b.running());
        QVERIFY(doneB.wait(20000));

        // 3. The connection test: refused during a capture; while it runs nothing else starts; a
        // capture stops it, and the network state shows it.
        tested.clear();
        R2UploadDialog::setCaptureBusy(true);
        settings.testConnection();
        QCOMPARE(tested.count(), 1); QVERIFY(settings.statusText().contains(QStringLiteral("capture")));
        R2UploadDialog::setCaptureBusy(false);
        tested.clear();
        s3.fault = [](const FakeS3::Request& r) {
            return r.key.contains(QStringLiteral("_connection-test/")) ? FakeS3::Fault{FakeS3::FaultKind::Stall} : FakeS3::Fault{};
        };
        settings.testConnection();
        QVERIFY(BlueV8Load::shared().networkActive.load());
        b.startUpload();
        QVERIFY(!b.running()); QVERIFY(b.statusText().contains(QStringLiteral("connection test")));
        R2UploadDialog::setCaptureBusy(true);
        QVERIFY(tested.wait(10000));
        QVERIFY(!tested.first().at(0).toBool());
        QVERIFY2(settings.statusText().contains(QStringLiteral("capture has priority")), qPrintable(settings.statusText()));
        QVERIFY(!BlueV8Load::shared().networkActive.load());
        R2UploadDialog::setCaptureBusy(false);
        s3.fault = {};
        // Review 7488908618 item 1: a thread that has already ended when it is let go (it finished
        // between the short wait and the hand-over) is still reaped; later operations may start.
        auto* ended = new QThread;
        ended->start(); ended->quit(); QVERIFY(ended->wait(5000));
        QPointer<QThread> endedRef = ended;
        R2UploadDialog::retireThreadForTest(ended);
        QTRY_COMPARE_WITH_TIMEOUT(R2UploadDialog::retiringThreads(), 0, 5000);
        QTRY_VERIFY_WITH_TIMEOUT(!endedRef, 5000);
        tested.clear();
        settings.testConnection();
        QVERIFY(tested.wait(10000)); QVERIFY2(tested.first().at(0).toBool(), qPrintable(settings.statusText()));
        // Review 7489133028: the reaper never waits on the GUI thread for the thread's last clean-up.
        // The thread is held inside its own finished() handler (after the reaper was queued); the GUI
        // keeps running, the thread stays counted, and it is reaped once after it is let go.
        struct Slow { QSemaphore stepEntered, stepRelease, cleanupRelease; };
        const auto held = std::make_shared<Slow>();
        bool handedOver = false;
        auto* slow = new QThread;
        auto releaseAll = qScopeGuard([held, &handedOver, slow] {
            held->stepRelease.release(); held->cleanupRelease.release();
            if (!handedOver) { slow->quit(); if (slow->wait(20000)) delete slow; } // failed before the hand-over
        });
        slow->start();
        auto* step = new QObject;
        step->moveToThread(slow);
        QObject::connect(slow, &QThread::finished, step, &QObject::deleteLater);
        QMetaObject::invokeMethod(step, [held] { held->stepEntered.release(); held->stepRelease.tryAcquire(1, 10000); }, Qt::QueuedConnection);
        QVERIFY(held->stepEntered.tryAcquire(1, 5000));
        QPointer<QThread> slowRef = slow;
        R2UploadDialog::retireThreadForTest(slow); // its reaper is connected first
        handedOver = true;
        QObject::connect(slow, &QThread::finished, slow, [held] { held->cleanupRelease.tryAcquire(1, 10000); }, Qt::DirectConnection);
        int ticks = 0;
        QTimer tick;
        QObject::connect(&tick, &QTimer::timeout, &tick, [&] { ++ticks; });
        tick.start(10);
        held->stepRelease.release();
        QTest::qWait(400);
        QVERIFY2(ticks >= 10, qPrintable(QString::number(ticks))); // the GUI was never blocked
        QCOMPARE(R2UploadDialog::retiringThreads(), 1); QVERIFY(slowRef);
        held->cleanupRelease.release();
        QTRY_COMPARE_WITH_TIMEOUT(R2UploadDialog::retiringThreads(), 0, 15000);
        QTRY_VERIFY_WITH_TIMEOUT(!slowRef, 5000);
    }
    // Issue #2 audit: capture first, one upload at a time, finished ZIPs only.
    void uploadPausesForCaptureOneAtATime()
    {
        FakeS3 s3;
        s3.settings().save();
        R2::CredentialStore::setBackendForTest(&mBackend);
        mStore.clear();
        QVERIFY(R2::CredentialStore::save(s3.settings().credentialTarget(), s3.credentials()));
        const qint64 part = 128 * 1024;
        R2UploadDialog::optionsForTest = [part] { return smallParts(part); };
        auto cleanup = qScopeGuard([] {
            R2UploadDialog::setCaptureBusy(false);
            R2UploadDialog::finalZipCheck = {};
            R2UploadDialog::optionsForTest = {};
            R2::CredentialStore::setBackendForTest(nullptr);
        });
        const QByteArray data = randomBytes(6 * part, 30), other = randomBytes(6 * part, 31);
        const QString file = writeFile(QStringLiteral("2026-12-07_140000.zip"), data);
        const QString file2 = writeFile(QStringLiteral("2026-12-07_150000.zip"), other);
        std::atomic_bool stall{true};
        s3.fault = [&](const FakeS3::Request& r) {
            return r.kind == "PART" && r.part >= 3 && stall.load() ? FakeS3::Fault{FakeS3::FaultKind::Stall} : FakeS3::Fault{};
        };
        R2UploadDialog a(file, QStringLiteral("2026-12-07_140000")), b(file2, QStringLiteral("2026-12-07_150000"));
        a.confirmForTest = b.confirmForTest = [](const QString&) { return true; };
        QSignalSpy doneA(&a, &R2UploadDialog::uploadFinished), doneB(&b, &R2UploadDialog::uploadFinished);
        a.startUpload();
        QTRY_VERIFY_WITH_TIMEOUT(s3.count("PART") >= 3, 10000);
        // One network operation across all windows.
        QCOMPARE(R2UploadDialog::activeDialog(), &a);
        b.startUpload();
        QVERIFY(!b.running()); QVERIFY(b.statusText().contains(QStringLiteral("one upload at a time")));
        // A capture starts: A pauses at once (confirmed parts kept), nothing new may start.
        R2UploadDialog::setCaptureBusy(true);
        QVERIFY(doneA.wait(10000));
        QCOMPARE(a.lastResult().outcome, Uploader::Outcome::Canceled);
        QVERIFY(a.pausedForCapture()); QVERIFY(a.statusText().startsWith(QStringLiteral("Paused")));
        QVERIFY(!a.findChild<QPushButton*>(QStringLiteral("r2Upload"))->isEnabled());
        a.startUpload(); QVERIFY(!a.running()); QVERIFY(a.statusText().contains(QStringLiteral("capture")));
        b.startUpload(); QVERIFY(!b.running());
        const int requestsDuringCapture = s3.log.size();
        QTest::qWait(300);
        QCOMPARE(s3.log.size(), requestsDuringCapture); // nothing sent while capturing
        // Stop: A continues by itself with only the missing parts; B still has to be started by hand.
        stall = false;
        R2UploadDialog::setCaptureBusy(false);
        QVERIFY(a.running()); QVERIFY(!b.running());
        QVERIFY(doneA.wait(30000));
        QCOMPARE(a.lastResult().outcome, Uploader::Outcome::Uploaded);
        QVERIFY(a.lastResult().partsReused >= 2);
        QCOMPARE(s3.objects.value(a.lastResult().key).data, data);
        QCOMPARE(doneB.count(), 0);
        // The operator's cancel during a pause is kept: no automatic resume after Stop.
        stall = true;
        b.startUpload(); QVERIFY(b.running());
        auto partsOf = [&](const QString& session) {
            int n = 0;
            for (const QByteArray& line : s3.log) n += line.startsWith("PART ") && line.contains(session.toUtf8());
            return n;
        };
        QTRY_VERIFY_WITH_TIMEOUT(partsOf(QStringLiteral("2026-12-07_150000")) >= 3, 10000);
        R2UploadDialog::setCaptureBusy(true);
        QVERIFY(doneB.wait(10000)); QVERIFY(b.pausedForCapture());
        QVERIFY(b.findChild<QPushButton*>(QStringLiteral("r2Cancel"))->isEnabled());
        b.cancelUpload();
        QVERIFY(!b.pausedForCapture()); QVERIFY(b.statusText().contains(QStringLiteral("will not continue")));
        stall = false;
        R2UploadDialog::setCaptureBusy(false);
        QTest::qWait(200);
        QVERIFY(!b.running()); QCOMPARE(doneB.count(), 1);
        // Only finished session ZIPs: the application's check refuses before anything is sent.
        R2UploadDialog::finalZipCheck = [](const QString&, QString* why) { *why = QStringLiteral("not a BlueV8 session ZIP"); return false; };
        s3.log.clear();
        b.startUpload();
        QVERIFY(!b.running()); QVERIFY(b.statusText().contains(QStringLiteral("not a BlueV8 session ZIP")));
        QVERIFY(s3.log.isEmpty());
        R2UploadDialog::finalZipCheck = {};
        b.startUpload(); QVERIFY(b.running());
        QVERIFY(doneB.wait(30000));
        QCOMPARE(b.lastResult().outcome, Uploader::Outcome::Uploaded);
        QCOMPARE(R2UploadDialog::activeDialog(), nullptr);
    }
};

QTEST_MAIN(R2Test)
#include "tst_r2.moc"
