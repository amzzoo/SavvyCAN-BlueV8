// BlueV8 issue #2; Claude Code. A small in-process S3/R2 stand-in for the upload tests:
// HTTP/1.1 on 127.0.0.1, path-style bucket, SigV4 Authorization checked for every request
// (same canonical rules as the client; the rules themselves are pinned by the AWS examples in
// tst_r2.cpp), x-amz-content-sha256 checked against the body (as R2 does), and the S3 calls the
// uploader uses: HEAD/GET/PUT/DELETE object, CreateMultipartUpload, UploadPart, ListParts,
// CompleteMultipartUpload, AbortMultipartUpload. Faults: any status/code, dropped connection
// (before or after the request is applied) and a stalled request (for client timeouts).
#ifndef FAKE_S3_H
#define FAKE_S3_H
#include "r2client.h"
#include <QCryptographicHash>
#include <QHash>
#include <QMap>
#include <QPointer>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimeZone>
#include <QUrlQuery>
#include <functional>
#include <memory>

class FakeS3
{
public:
    struct Request {
        QByteArray method, path;
        QMap<QByteArray, QByteArray> query;
        QHash<QByteArray, QByteArray> headers;
        QByteArray body;
        QString key;
        QByteArray kind; // HEAD GET PUT DELETE CREATE PART LIST COMPLETE ABORT
        int part = 0;
    };
    enum class FaultKind { None, Status, Drop, DropAfter, Stall };
    struct Fault {
        FaultKind kind = FaultKind::None;
        int status = 500;
        QByteArray code = "InternalError";
        QByteArray location; // sent as Location (a redirect)
    };
    struct Object {
        QByteArray data, etag, contentType;
        QHash<QByteArray, QByteArray> meta;
    };
    struct Upload {
        QString key;
        QMap<int, QByteArray> parts;
        QHash<QByteArray, QByteArray> meta;
    };

    QString accessKeyId = QStringLiteral("AKIDBLUEV8TEST");
    QString secret = QStringLiteral("test/secret+key");
    QString bucket = QStringLiteral("bluev8-capture");
    bool rejectAll = false;          // every request answers 403 ExpiredToken
    int listPageSize = 1000;
    std::function<Fault(const Request&)> fault;
    QMap<QString, Object> objects;
    QMap<QString, Upload> uploads;
    QList<QByteArray> log;           // "KIND key [part]" per request seen (after the signature check)
    QList<QByteArray> targets;       // issue #16: each request's target as sent (the encoded object name)
    int signatureFailures = 0, payloadMismatches = 0;

    FakeS3()
    {
        mServer.listen(QHostAddress::LocalHost);
        QObject::connect(&mServer, &QTcpServer::newConnection, &mServer, [this] {
            while (QTcpSocket* s = mServer.nextPendingConnection()) {
                auto buffer = std::make_shared<QByteArray>();
                QObject::connect(s, &QTcpSocket::readyRead, s, [this, s, buffer] {
                    buffer->append(s->readAll());
                    process(s, *buffer);
                });
                QObject::connect(s, &QTcpSocket::disconnected, s, &QObject::deleteLater);
            }
        });
    }

    R2::Settings settings() const
    {
        return {QStringLiteral("http://127.0.0.1:%1").arg(mServer.serverPort()), bucket, QStringLiteral("auto"),
                QStringLiteral("captures/")};
    }
    R2::Credentials credentials() const { return {accessKeyId, secret}; }
    int count(const QByteArray& kind) const
    {
        int n = 0;
        for (const auto& line : log) n += line.startsWith(kind + ' ');
        return n;
    }
    static QByteArray md5(const QByteArray& d) { return QCryptographicHash::hash(d, QCryptographicHash::Md5).toHex(); }

private:
    QTcpServer mServer;
    int mNextUpload = 1;
    bool mSilent = false;

    void process(QTcpSocket* s, QByteArray& buffer)
    {
        while (true) {
            const int end = buffer.indexOf("\r\n\r\n");
            if (end < 0) return;
            const QList<QByteArray> lines = buffer.left(end).split('\n');
            Request r;
            const QList<QByteArray> first = lines.value(0).trimmed().split(' ');
            r.method = first.value(0);
            const QByteArray target = first.value(1);
            for (int i = 1; i < lines.size(); ++i) {
                const int colon = lines[i].indexOf(':');
                if (colon > 0) r.headers.insert(lines[i].left(colon).trimmed().toLower(), lines[i].mid(colon + 1).trimmed());
            }
            const qint64 length = r.headers.value("content-length", "0").toLongLong();
            if (buffer.size() < end + 4 + length) return;
            r.body = buffer.mid(end + 4, length);
            buffer.remove(0, end + 4 + length);
            targets.append(target);
            const int q = target.indexOf('?');
            r.path = QByteArray::fromPercentEncoding(q < 0 ? target : target.left(q));
            if (q >= 0) {
                for (const QByteArray& pair : target.mid(q + 1).split('&')) {
                    const int eq = pair.indexOf('=');
                    r.query.insert(QByteArray::fromPercentEncoding(eq < 0 ? pair : pair.left(eq)),
                                   eq < 0 ? QByteArray() : QByteArray::fromPercentEncoding(pair.mid(eq + 1)));
                }
            }
            handle(s, r);
            if (s->state() != QAbstractSocket::ConnectedState) return;
        }
    }

    static QByteArray xmlError(const QByteArray& code, const QByteArray& message = "fake")
    {
        return "<?xml version=\"1.0\" encoding=\"UTF-8\"?><Error><Code>" + code + "</Code><Message>" + message +
               "</Message></Error>";
    }

    void reply(QTcpSocket* s, int status, const QByteArray& body = {}, const QList<QPair<QByteArray, QByteArray>>& headers = {},
                      bool head = false, qint64 headLength = -1)
    {
        QByteArray out = "HTTP/1.1 " + QByteArray::number(status) + " X\r\n";
        for (const auto& [name, value] : headers) out += name + ": " + value + "\r\n";
        out += "Content-Length: " + QByteArray::number(head && headLength >= 0 ? headLength : body.size()) + "\r\n\r\n";
        if (!head) out += body;
        if (mSilent) return;
        s->write(out);
        s->flush();
    }

    bool signatureOk(const Request& r)
    {
        const QByteArray auth = r.headers.value("authorization");
        const auto field = [&auth](const QByteArray& name) {
            const int at = auth.indexOf(name + '=');
            if (at < 0) return QByteArray();
            const int start = at + name.size() + 1;
            const int stop = auth.indexOf(',', start);
            return auth.mid(start, stop < 0 ? -1 : stop - start).trimmed();
        };
        const QList<QByteArray> scope = field("Credential").split('/');
        if (scope.value(0) != accessKeyId.toUtf8()) return false;
        R2::SigV4::Request canonical;
        canonical.method = r.method;
        canonical.path = r.path;
        for (auto it = r.query.cbegin(); it != r.query.cend(); ++it) canonical.query.append({it.key(), it.value()});
        for (const QByteArray& name : field("SignedHeaders").split(';')) canonical.headers.append({name, r.headers.value(name)});
        canonical.payloadHash = r.headers.value("x-amz-content-sha256");
        QDateTime when = QDateTime::fromString(QString::fromLatin1(r.headers.value("x-amz-date")), QStringLiteral("yyyyMMdd'T'HHmmss'Z'"));
        when.setTimeZone(QTimeZone::UTC);
        return R2::SigV4::authorization(canonical, {accessKeyId, secret}, when, QString::fromLatin1(scope.value(2))) == auth;
    }

    void handle(QTcpSocket* s, Request& r)
    {
        const QByteArray prefix = "/" + bucket.toUtf8() + "/";
        r.key = r.path.startsWith(prefix) ? QString::fromUtf8(r.path.mid(prefix.size())) : QString();
        const bool head = r.method == "HEAD";
        if (r.method == "POST" && r.query.contains("uploads")) r.kind = "CREATE";
        else if (r.method == "PUT" && r.query.contains("partNumber")) { r.kind = "PART"; r.part = r.query.value("partNumber").toInt(); }
        else if (r.method == "GET" && r.query.contains("uploadId")) r.kind = "LIST";
        else if (r.method == "POST" && r.query.contains("uploadId")) r.kind = "COMPLETE";
        else if (r.method == "DELETE" && r.query.contains("uploadId")) r.kind = "ABORT";
        else r.kind = r.method;

        if (!signatureOk(r)) {
            ++signatureFailures;
            reply(s, 403, xmlError("SignatureDoesNotMatch"), {}, head);
            return;
        }
        if (R2::SigV4::sha256Hex(r.body) != r.headers.value("x-amz-content-sha256")) {
            ++payloadMismatches;
            reply(s, 400, xmlError("XAmzContentSHA256Mismatch"), {}, head);
            return;
        }
        log.append(r.kind + ' ' + r.key.toUtf8() + (r.part ? ' ' + QByteArray::number(r.part) : QByteArray()));
        if (rejectAll) {
            reply(s, 403, xmlError("ExpiredToken"), {}, head);
            return;
        }
        const Fault f = fault ? fault(r) : Fault{};
        switch (f.kind) {
        case FaultKind::Status:
            reply(s, f.status, xmlError(f.code), f.location.isEmpty() ? QList<QPair<QByteArray, QByteArray>>()
                                                                      : QList<QPair<QByteArray, QByteArray>>{{"Location", f.location}}, head);
            return;
        case FaultKind::Drop: s->abort(); return;
        case FaultKind::Stall: return; // never answer; the client's transfer timeout fires
        default: break;
        }
        mSilent = f.kind == FaultKind::DropAfter; // applied, but the answer is lost
        apply(s, r, head);
        if (mSilent) s->abort();
        mSilent = false;
    }

    void apply(QTcpSocket* s, const Request& r, bool head)
    {
        const QByteArray uploadId = r.query.value("uploadId");
        if (r.kind == "HEAD" || r.kind == "GET") {
            const auto it = objects.constFind(r.key);
            if (it == objects.cend()) {
                reply(s, 404, head ? QByteArray() : xmlError("NoSuchKey"), {}, head);
                return;
            }
            QList<QPair<QByteArray, QByteArray>> h{{"ETag", it->etag}, {"Content-Type", it->contentType}};
            for (auto m = it->meta.cbegin(); m != it->meta.cend(); ++m) h.append({"x-amz-meta-" + m.key(), m.value()});
            reply(s, 200, it->data, h, head, it->data.size());
        } else if (r.kind == "PUT") {
            if (r.headers.value("if-none-match") == "*" && objects.contains(r.key)) {
                reply(s, 412, xmlError("PreconditionFailed"));
                return;
            }
            Object o{r.body, '"' + md5(r.body) + '"', r.headers.value("content-type"), meta(r)};
            objects.insert(r.key, o);
            reply(s, 200, {}, {{"ETag", o.etag}});
        } else if (r.kind == "DELETE") {
            objects.remove(r.key);
            reply(s, 204);
        } else if (r.kind == "CREATE") {
            const QByteArray id = "upload-" + QByteArray::number(mNextUpload++);
            uploads.insert(QString::fromLatin1(id), {r.key, {}, meta(r)});
            reply(s, 200, "<?xml version=\"1.0\"?><InitiateMultipartUploadResult><Bucket>" + bucket.toUtf8() +
                              "</Bucket><Key>" + r.key.toUtf8() + "</Key><UploadId>" + id +
                              "</UploadId></InitiateMultipartUploadResult>");
        } else if (!uploads.contains(QString::fromLatin1(uploadId)) || uploads[QString::fromLatin1(uploadId)].key != r.key) {
            reply(s, 404, xmlError("NoSuchUpload"));
        } else if (r.kind == "PART") {
            uploads[QString::fromLatin1(uploadId)].parts.insert(r.part, r.body);
            reply(s, 200, {}, {{"ETag", '"' + md5(r.body) + '"'}});
        } else if (r.kind == "LIST") {
            const Upload& u = uploads[QString::fromLatin1(uploadId)];
            const int marker = r.query.value("part-number-marker").toInt();
            const int page = qMin(listPageSize, r.query.value("max-parts", "1000").toInt());
            QByteArray xml = "<?xml version=\"1.0\"?><ListPartsResult>";
            int listed = 0, last = 0;
            bool truncated = false;
            for (auto it = u.parts.cbegin(); it != u.parts.cend(); ++it) {
                if (it.key() <= marker) continue;
                if (listed == page) { truncated = true; break; }
                xml += "<Part><PartNumber>" + QByteArray::number(it.key()) + "</PartNumber><ETag>&quot;" + md5(it.value()) +
                       "&quot;</ETag><Size>" + QByteArray::number(it.value().size()) + "</Size></Part>";
                ++listed;
                last = it.key();
            }
            xml += "<IsTruncated>" + QByteArray(truncated ? "true" : "false") + "</IsTruncated>";
            if (truncated) xml += "<NextPartNumberMarker>" + QByteArray::number(last) + "</NextPartNumberMarker>";
            reply(s, 200, xml + "</ListPartsResult>");
        } else if (r.kind == "ABORT") {
            uploads.remove(QString::fromLatin1(uploadId));
            reply(s, 204);
        } else if (r.kind == "COMPLETE") {
            // As R2: If-None-Match evaluated atomically at completion; a failed condition aborts the upload.
            if (r.headers.value("if-none-match") == "*" && objects.contains(uploads[QString::fromLatin1(uploadId)].key)) {
                uploads.remove(QString::fromLatin1(uploadId));
                reply(s, 412, xmlError("PreconditionFailed"));
                return;
            }
            const Upload u = uploads[QString::fromLatin1(uploadId)];
            QByteArray data, md5s;
            int previous = 0, count = 0;
            const QList<QByteArray> chunks = r.body.split('<');
            int number = 0;
            for (const QByteArray& chunk : chunks) {
                if (chunk.startsWith("PartNumber>")) number = chunk.mid(11).toInt();
                if (chunk.startsWith("ETag>")) {
                    QByteArray etag = chunk.mid(5).replace("&quot;", "\"");
                    if (number <= previous || !u.parts.contains(number) || etag != '"' + md5(u.parts[number]) + '"') {
                        reply(s, 400, xmlError("InvalidPart"));
                        return;
                    }
                    previous = number;
                    data += u.parts[number];
                    md5s += QCryptographicHash::hash(u.parts[number], QCryptographicHash::Md5);
                    ++count;
                }
            }
            if (count != u.parts.size()) {
                reply(s, 400, xmlError("InvalidPart", "not all parts listed"));
                return;
            }
            Object o{data, '"' + md5(md5s) + '-' + QByteArray::number(count) + '"', "application/zip", u.meta};
            objects.insert(u.key, o);
            uploads.remove(QString::fromLatin1(uploadId));
            reply(s, 200, "<?xml version=\"1.0\"?><CompleteMultipartUploadResult><Key>" + u.key.toUtf8() +
                              "</Key><ETag>" + o.etag + "</ETag></CompleteMultipartUploadResult>");
        }
    }

    static QHash<QByteArray, QByteArray> meta(const Request& r)
    {
        QHash<QByteArray, QByteArray> m;
        for (auto it = r.headers.cbegin(); it != r.headers.cend(); ++it)
            if (it.key().startsWith("x-amz-meta-")) m.insert(it.key().mid(11), it.value());
        return m;
    }
};
#endif
