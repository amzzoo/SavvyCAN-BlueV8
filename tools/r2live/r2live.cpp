// BlueV8 issue #7; Claude Code. Real Cloudflare R2 test of the product upload code
// (r2upload.cpp / r2client.cpp / sessionzip.cpp, unchanged): synthetic finished session ZIPs of
// about 10/100/500 MiB, upload speed with 1 and 2 parts at a time, an upload cut off mid-way
// (the process ends abruptly, connections drop) and resumed, and a download check of every object.
//
// Credentials come only from BLUEV8_R2_ID / BLUEV8_R2_KEY (GitHub Actions secrets R2ID / R2KEY in
// the opt-in workflow step). They are never printed or written: the report holds sizes, times,
// counts, object keys and the products' own result texts (which never contain the secret).
// Every object goes under its own prefix ci-r2live/<run>/; at the end everything under that prefix,
// and only that, is deleted (objects and unfinished multipart uploads), then listed again.
//
//   bluev8_r2_live run <work dir> <report dir>
//   bluev8_r2_live interrupt <zip> <session id> <fraction> <prefix>   (used by run)
//   bluev8_r2_live zip <work dir> <MiB>                                 (local check, no network)
#include "r2client.h"
#include "r2upload.h"
#include "sessionzip.h"
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QMetaEnum>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QProcess>
#include <QRandomGenerator>
#include <QTextStream>
#include <QTimer>
#include <QUrl>
#include <QXmlStreamReader>
#include <cstdio>
#include <cstdlib>
#include <vector>

namespace {

QTextStream out(stdout);

void say(const QString& line)
{
    out << QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs) << ' ' << line << Qt::endl;
}

R2::Credentials credentialsFromEnv()
{
    R2::Credentials c;
    c.accessKeyId = qEnvironmentVariable("BLUEV8_R2_ID").trimmed();
    c.secretAccessKey = qEnvironmentVariable("BLUEV8_R2_KEY").trimmed();
    return c;
}

R2::Settings settingsFor(const QString& prefix)
{
    R2::Settings s = R2::Settings::defaults();
    s.keyPrefix = prefix;
    return s;
}

QByteArray fileSha256(const QString& path)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) return {};
    QCryptographicHash h(QCryptographicHash::Sha256);
    if (!h.addData(&f)) return {};
    return h.result().toHex();
}

// A capture session folder as the app writes it, with one TRC volume of incompressible bytes
// (so the ZIP is about as large as asked), packed by the product's SessionZip::pack().
QJsonObject makeZip(const QString& root, const QString& name, qint64 mib, quint32 seed, QString* zipPath)
{
    QJsonObject r{{"session", name}, {"trc_mib", mib}};
    const QString folder = QDir(root).filePath(name);
    QDir(folder).removeRecursively();
    if (!QDir().mkpath(folder)) { r["error"] = "cannot make session folder"; return r; }
    const QString prefix = QStringLiteral("20261208T080000000_Cruise_");
    const QJsonObject session{{"session_id", name}, {"trace_filename_prefix", prefix},
                              {"note", "synthetic session for the issue #7 R2 test; TRC content is random bytes"}};
    auto write = [&](const QString& file, const QByteArray& data) {
        QFile f(QDir(folder).filePath(file));
        return f.open(QIODevice::WriteOnly) && f.write(data) == data.size();
    };
    if (!write("session.json", QJsonDocument(session).toJson()) || !write("health.jsonl", "{}\n")
        || !write("events.txt", "synthetic session\n")) { r["error"] = "cannot write session records"; return r; }
    QFile trc(QDir(folder).filePath(prefix + "PCAN_USBBUS1_1.trc"));
    if (!trc.open(QIODevice::WriteOnly)) { r["error"] = "cannot write TRC"; return r; }
    QRandomGenerator gen(seed);
    std::vector<quint32> chunk(256 * 1024); // 1 MiB
    for (qint64 i = 0; i < mib; ++i) {
        gen.fillRange(chunk.data(), qsizetype(chunk.size()));
        if (trc.write(reinterpret_cast<const char*>(chunk.data()), qint64(chunk.size() * 4)) != qint64(chunk.size() * 4)) {
            r["error"] = "TRC write failed"; return r;
        }
    }
    trc.close();
    QElapsedTimer t; t.start();
    const SessionZip::Result packed = SessionZip::pack(folder);
    r["pack_seconds"] = t.elapsed() / 1000.0;
    QDir(folder).removeRecursively(); // the ZIP is what is uploaded; keep the runner's disk free
    if (!packed.ok) { r["error"] = "pack failed: " + packed.error; return r; }
    QString why;
    r["is_final_zip"] = SessionZip::isFinalZip(packed.zipPath, &why);
    if (!why.isEmpty()) r["is_final_zip_why"] = why;
    r["zip_bytes"] = double(packed.zipBytes);
    *zipPath = packed.zipPath;
    return r;
}

struct Run {
    R2::Uploader::Result result;
    double uploadSeconds = -1; // from the first Uploading progress to finished()
    double totalSeconds = 0;   // start() to finished(), hashing included
};

Run upload(const R2::Settings& s, const R2::Credentials& c, int parallel, const QString& zip, const QString& session)
{
    R2::Uploader::Options o;
    o.parallel = parallel;
    R2::Uploader up(s, c, o);
    Run run;
    QElapsedTimer total; total.start();
    qint64 uploadingFrom = -1;
    QEventLoop loop;
    QObject::connect(&up, &R2::Uploader::progressChanged, &loop, [&](const R2::Uploader::Progress& p) {
        if (uploadingFrom < 0 && p.phase == R2::Uploader::Phase::Uploading) uploadingFrom = total.elapsed();
    });
    QObject::connect(&up, &R2::Uploader::finished, &loop, [&](const R2::Uploader::Result& r) {
        run.result = r;
        run.totalSeconds = total.elapsed() / 1000.0;
        if (uploadingFrom >= 0) run.uploadSeconds = (total.elapsed() - uploadingFrom) / 1000.0;
        loop.quit();
    });
    QTimer::singleShot(0, &up, [&] { up.start(zip, session); });
    loop.exec();
    return run;
}

QJsonObject downloadCheck(const R2::Settings& s, const R2::Credentials& c, const QString& zip, qint64 bytes)
{
    R2::Uploader up(s, c, R2::Uploader::Options());
    QJsonObject r;
    QElapsedTimer t; t.start();
    QEventLoop loop;
    QObject::connect(&up, &R2::Uploader::downloadVerified, &loop, [&](bool ok, const QString& message) {
        r["ok"] = ok; r["message"] = message; loop.quit();
    });
    QTimer::singleShot(0, &up, [&] { up.verifyByDownload(zip); });
    loop.exec();
    const double seconds = t.elapsed() / 1000.0;
    r["seconds"] = seconds;
    if (seconds > 0) r["mib_per_s"] = bytes / 1048576.0 / seconds;
    return r;
}

QJsonObject describe(const Run& run, qint64 bytes)
{
    const auto& r = run.result;
    QJsonObject o{{"outcome", QString::fromLatin1(QMetaEnum::fromType<R2::Uploader::Outcome>().valueToKey(int(r.outcome)))},
                  {"key", r.key}, {"bytes", double(r.bytes)}, {"sha256", QString::fromLatin1(r.sha256)},
                  {"multipart", r.multipart}, {"parts_sent", r.partsSent}, {"parts_reused", r.partsReused},
                  {"retries", r.retries}, {"size_verified", r.sizeVerified},
                  {"sha256_metadata_verified", r.sha256MetadataVerified}, {"product_seconds", r.seconds},
                  {"total_seconds", run.totalSeconds}, {"upload_seconds", run.uploadSeconds},
                  {"verification", r.verification}};
    if (!r.error.isEmpty()) o["error"] = r.error;
    if (run.uploadSeconds > 0) o["upload_mib_per_s"] = bytes / 1048576.0 / run.uploadSeconds;
    return o;
}

// --- cleanup of this run's prefix only -------------------------------------------------------

struct Http { int status = 0; QByteArray body; QString error; };

Http call(QNetworkAccessManager& net, const R2::Settings& s, const R2::Credentials& c, const QByteArray& method,
          const QString& key, const R2::ByteList& query)
{
    const QNetworkRequest req = R2::SigV4::signedRequest(s, c, method, key, query, R2::SigV4::emptyPayloadHash());
    QNetworkReply* reply = net.sendCustomRequest(req, method);
    QEventLoop loop;
    QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
    QTimer::singleShot(120000, reply, &QNetworkReply::abort);
    loop.exec();
    Http h;
    h.status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    h.body = reply->readAll();
    if (reply->error() != QNetworkReply::NoError && h.status == 0) h.error = reply->errorString();
    reply->deleteLater();
    return h;
}

// <tag> texts of each <group> element, in order (Key / UploadId pairs).
QList<QPair<QString, QString>> pairs(const QByteArray& xml, const QString& group, const QString& a, const QString& b)
{
    QList<QPair<QString, QString>> list;
    QXmlStreamReader x(xml);
    QString first, second; bool in = false;
    while (!x.atEnd()) {
        x.readNext();
        if (x.isStartElement()) {
            if (x.name() == group) { in = true; first.clear(); second.clear(); }
            else if (in && x.name() == a) first = x.readElementText();
            else if (in && !b.isEmpty() && x.name() == b) second = x.readElementText();
        } else if (x.isEndElement() && x.name() == group) { in = false; list.append({first, second}); }
    }
    return list;
}

QJsonObject cleanup(const R2::Settings& s, const R2::Credentials& c)
{
    QNetworkAccessManager net;
    QJsonObject r{{"prefix", s.keyPrefix}};
    QJsonArray deleted, aborted, errors;
    const R2::ByteList listObjects{{"list-type", "2"}, {"prefix", s.keyPrefix.toUtf8()}, {"max-keys", "1000"}};
    const R2::ByteList listUploads{{"uploads", ""}, {"prefix", s.keyPrefix.toUtf8()}};
    auto own = [&](const QString& key) { return !s.keyPrefix.isEmpty() && key.startsWith(s.keyPrefix); };
    Http h = call(net, s, c, "GET", QString(), listUploads);
    if (h.status != 200) errors.append(QString("list multipart uploads: HTTP %1 %2").arg(h.status).arg(h.error));
    for (const auto& [key, id] : pairs(h.body, "Upload", "Key", "UploadId")) {
        if (!own(key) || id.isEmpty()) continue;
        const Http d = call(net, s, c, "DELETE", key, {{"uploadId", id.toUtf8()}});
        if (d.status == 204 || d.status == 200 || d.status == 404) aborted.append(key);
        else errors.append(QString("abort %1: HTTP %2 %3").arg(key).arg(d.status).arg(d.error));
    }
    h = call(net, s, c, "GET", QString(), listObjects);
    if (h.status != 200) errors.append(QString("list objects: HTTP %1 %2").arg(h.status).arg(h.error));
    for (const auto& [key, unused] : pairs(h.body, "Contents", "Key", QString())) {
        Q_UNUSED(unused);
        if (!own(key)) continue;
        const Http d = call(net, s, c, "DELETE", key, {});
        if (d.status == 204 || d.status == 200) deleted.append(key);
        else errors.append(QString("delete %1: HTTP %2 %3").arg(key).arg(d.status).arg(d.error));
    }
    h = call(net, s, c, "GET", QString(), listObjects);
    const int left = pairs(h.body, "Contents", "Key", QString()).size();
    const Http u = call(net, s, c, "GET", QString(), listUploads);
    int uploadsLeft = 0;
    for (const auto& p : pairs(u.body, "Upload", "Key", "UploadId")) if (own(p.first)) ++uploadsLeft;
    r["deleted"] = deleted; r["aborted_uploads"] = aborted; r["errors"] = errors;
    r["objects_left"] = h.status == 200 ? left : -1;
    r["uploads_left"] = u.status == 200 ? uploadsLeft : -1;
    r["ok"] = errors.isEmpty() && h.status == 200 && left == 0 && u.status == 200 && uploadsLeft == 0;
    return r;
}

// --- modes -----------------------------------------------------------------------------------

// Uploads two parts at a time and ends the process the moment `fraction` of the file is confirmed:
// no cancel, no clean shutdown, connections and in-flight parts are dropped (as with a cable pulled
// and the app killed). Only the state file the product saved after each confirmed part remains.
int interrupt(const QString& zip, const QString& session, double fraction, const QString& prefix)
{
    const R2::Credentials c = credentialsFromEnv();
    if (!c.isComplete()) return 2;
    R2::Uploader::Options o; o.parallel = 2;
    auto* up = new R2::Uploader(settingsFor(prefix), c, o);
    QObject::connect(up, &R2::Uploader::progressChanged, up, [=](const R2::Uploader::Progress& p) {
        if (p.phase == R2::Uploader::Phase::Uploading && p.total > 0 && p.confirmed >= fraction * p.total) {
            std::printf("INTERRUPT confirmed=%lld of %lld parts=%d/%d inFlight=%lld\n", p.confirmed, p.total,
                        p.partsDone, p.partsTotal, p.inFlight);
            std::fflush(stdout);
            std::_Exit(42);
        }
    });
    QObject::connect(up, &R2::Uploader::finished, up, [](const R2::Uploader::Result& r) {
        std::printf("FINISHED before the cut: outcome %d\n", int(r.outcome));
        std::fflush(stdout);
        std::_Exit(3);
    });
    QTimer::singleShot(0, up, [=] { up->start(zip, session); });
    return QCoreApplication::exec();
}

bool caseOk(const QJsonObject& u, const QJsonObject& d, const QString& localSha)
{
    return u["outcome"].toString() == "Uploaded" && u["size_verified"].toBool() && u["sha256_metadata_verified"].toBool()
        && u["sha256"].toString() == localSha && d["ok"].toBool();
}

int runAll(const QString& work, const QString& reportDir)
{
    const R2::Credentials c = credentialsFromEnv();
    if (!c.isComplete()) { say("BLUEV8_R2_ID / BLUEV8_R2_KEY not set"); return 2; }
    QString runId = qEnvironmentVariable("GITHUB_RUN_ID");
    runId = runId.isEmpty() ? QDateTime::currentDateTimeUtc().toString("yyyyMMddTHHmmss") + "-local"
                            : runId + "-" + qEnvironmentVariable("GITHUB_RUN_ATTEMPT", "1");
    const QString prefix = "ci-r2live/" + runId + "/";
    const R2::Settings s = settingsFor(prefix);
    QDir().mkpath(work); QDir().mkpath(reportDir);
    QJsonObject report{{"tool", "bluev8_r2_live"}, {"issue", 7}, {"started_utc", QDateTime::currentDateTimeUtc().toString(Qt::ISODate)},
                       {"endpoint_host", QUrl(s.endpoint).host()}, {"bucket", s.bucket}, {"prefix", prefix},
                       {"commit", qEnvironmentVariable("GITHUB_SHA")}, {"runner", qEnvironmentVariable("RUNNER_NAME")},
                       {"part_size_mib", double(R2::Uploader::Options().partSize) / 1048576.0},
                       {"single_put_max_mib", double(R2::Uploader::Options().singleRequestMax) / 1048576.0}};
    bool allOk = true;
    QJsonArray cases;

    { // Test Connection, as the settings window does it
        R2::Uploader up(s, c, R2::Uploader::Options());
        QEventLoop loop; QJsonObject t;
        QObject::connect(&up, &R2::Uploader::connectionTested, &loop, [&](bool ok, const QString& m) { t["ok"] = ok; t["message"] = m; loop.quit(); });
        QTimer::singleShot(0, &up, [&] { up.testConnection(); });
        loop.exec();
        report["connection_test"] = t;
        say(QString("connection test: %1 %2").arg(t["ok"].toBool()).arg(t["message"].toString()));
        if (!t["ok"].toBool()) {
            allOk = false;
            report["cleanup"] = cleanup(s, c);
            report["ok"] = false;
            QFile f(QDir(reportDir).filePath("r2-live.json")); f.open(QIODevice::WriteOnly); f.write(QJsonDocument(report).toJson());
            return 1;
        }
    }

    struct Plan { QString name; qint64 mib; int parallel; bool cut; };
    const QList<Plan> plans{{"z010-p2", 10, 2, false}, {"z100-p1", 100, 1, false}, {"z100-p2", 100, 2, false},
                            {"z500-p1", 500, 1, false}, {"z500-p2", 500, 2, false}, {"z500-cut", 500, 2, true}};
    quint32 seed = quint32(QDateTime::currentMSecsSinceEpoch());
    for (const auto& plan : plans) {
        QString zip;
        QJsonObject k = makeZip(work, "r2live-" + plan.name + "-" + runId, plan.mib, ++seed, &zip);
        k["name"] = plan.name; k["parallel"] = plan.parallel;
        if (zip.isEmpty()) { allOk = false; cases.append(k); say(plan.name + ": " + k["error"].toString()); continue; }
        const QString localSha = QString::fromLatin1(fileSha256(zip));
        const qint64 bytes = QFileInfo(zip).size();
        k["local_sha256"] = localSha;
        const QString session = "r2live-" + plan.name;
        if (plan.cut) {
            QProcess child;
            child.setProcessChannelMode(QProcess::MergedChannels);
            child.start(QCoreApplication::applicationFilePath(), {"interrupt", zip, session, "0.4", prefix});
            child.waitForFinished(30 * 60 * 1000);
            k["cut_exit_code"] = child.exitCode();
            k["cut_output"] = QString::fromUtf8(child.readAll()).trimmed();
            bool stateOk = false;
            const R2::UploadState st = R2::UploadState::load(zip, &stateOk);
            k["state_after_cut"] = QJsonObject{{"loaded", stateOk}, {"parts_recorded", st.parts.size()},
                                               {"upload_id_present", !st.uploadId.isEmpty()}};
            say(plan.name + ": cut " + k["cut_output"].toString());
        }
        const Run run = upload(s, c, plan.parallel, zip, session);
        const QJsonObject u = describe(run, bytes);
        k["upload"] = u;
        say(QString("%1: %2 %3 MiB/s parts sent %4 reused %5 retries %6 %7").arg(plan.name, u["outcome"].toString())
                .arg(u["upload_mib_per_s"].toDouble(), 0, 'f', 1).arg(u["parts_sent"].toInt()).arg(u["parts_reused"].toInt())
                .arg(u["retries"].toInt()).arg(u["error"].toString()));
        QJsonObject d;
        if (u["outcome"].toString() == "Uploaded") d = downloadCheck(s, c, zip, bytes);
        k["download_check"] = d;
        say(QString("%1: download check %2 %3 MiB/s %4").arg(plan.name).arg(d["ok"].toBool())
                .arg(d["mib_per_s"].toDouble(), 0, 'f', 1).arg(d["message"].toString()));
        bool ok = caseOk(u, d, localSha) && k["is_final_zip"].toBool();
        if (plan.cut) ok = ok && k["cut_exit_code"].toInt() == 42 && u["parts_reused"].toInt() > 0
                         && u["parts_reused"].toInt() + u["parts_sent"].toInt() == int((bytes + R2::Uploader::Options().partSize - 1) / R2::Uploader::Options().partSize);
        k["ok"] = ok;
        allOk = allOk && ok;
        cases.append(k);
        QFile::remove(zip); QFile::remove(R2::UploadState::pathFor(zip));
    }
    report["cases"] = cases;
    const QJsonObject cl = cleanup(s, c);
    report["cleanup"] = cl;
    say(QString("cleanup: deleted %1, aborted %2, left %3/%4, errors %5").arg(cl["deleted"].toArray().size())
            .arg(cl["aborted_uploads"].toArray().size()).arg(cl["objects_left"].toInt()).arg(cl["uploads_left"].toInt())
            .arg(QString::fromUtf8(QJsonDocument(cl["errors"].toArray()).toJson(QJsonDocument::Compact))));
    allOk = allOk && cl["ok"].toBool();
    report["ok"] = allOk;
    report["finished_utc"] = QDateTime::currentDateTimeUtc().toString(Qt::ISODate);

    QFile f(QDir(reportDir).filePath("r2-live.json"));
    if (f.open(QIODevice::WriteOnly)) f.write(QJsonDocument(report).toJson());
    QString md = "### Issue #7 real R2 test (product upload code)\n\n"
                 "| case | ZIP MiB | parts at a time | outcome | upload MiB/s | parts sent / reused | retries | download check | download MiB/s |\n"
                 "|---|---|---|---|---|---|---|---|---|\n";
    for (const auto& v : cases) {
        const QJsonObject k = v.toObject(), u = k["upload"].toObject(), d = k["download_check"].toObject();
        md += QString("| %1 | %2 | %3 | %4 | %5 | %6 / %7 | %8 | %9 | %10 |\n").arg(k["name"].toString())
                  .arg(k["zip_bytes"].toDouble() / 1048576.0, 0, 'f', 1).arg(k["parallel"].toInt()).arg(u["outcome"].toString())
                  .arg(u["upload_mib_per_s"].toDouble(), 0, 'f', 1).arg(u["parts_sent"].toInt()).arg(u["parts_reused"].toInt())
                  .arg(u["retries"].toInt()).arg(d["ok"].toBool() ? "SHA-256 match" : "FAILED").arg(d["mib_per_s"].toDouble(), 0, 'f', 1);
    }
    md += QString("\nCleanup of `%1`: deleted %2 objects, aborted %3 uploads, left %4 objects / %5 uploads. Overall: **%6**\n")
              .arg(prefix).arg(cl["deleted"].toArray().size()).arg(cl["aborted_uploads"].toArray().size())
              .arg(cl["objects_left"].toInt()).arg(cl["uploads_left"].toInt()).arg(allOk ? "PASS" : "FAIL");
    QFile m(QDir(reportDir).filePath("r2-live.md"));
    if (m.open(QIODevice::WriteOnly)) m.write(md.toUtf8());
    say(allOk ? "R2 LIVE: PASS" : "R2 LIVE: FAIL");
    return allOk ? 0 : 1;
}

} // namespace

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    qRegisterMetaType<R2::Uploader::Progress>();
    qRegisterMetaType<R2::Uploader::Result>();
    const QStringList a = app.arguments();
    if (a.size() == 4 && a[1] == "run") return runAll(a[2], a[3]);
    if (a.size() == 6 && a[1] == "interrupt") return interrupt(a[2], a[3], a[4].toDouble(), a[5]);
    if (a.size() == 4 && a[1] == "zip") { // local check of the synthetic ZIP only (no network)
        QString zip;
        const QJsonObject k = makeZip(a[2], "r2live-zipcheck", a[3].toLongLong(), 1, &zip);
        out << QJsonDocument(k).toJson(QJsonDocument::Compact) << Qt::endl;
        return zip.isEmpty() || !k["is_final_zip"].toBool() ? 1 : 0;
    }
    std::fprintf(stderr, "usage: bluev8_r2_live run <work dir> <report dir>\n"
                         "       bluev8_r2_live interrupt <zip> <session id> <fraction> <prefix>\n");
    return 2;
}
