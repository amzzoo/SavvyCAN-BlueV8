#pragma once
#include <QHash>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTcpServer>
#include <QTcpSocket>

// savvycan-cap#7: a GET /releases/latest reply with one asset, in GitHub's form (other fields left
// out). A null url leaves it out; a null digest is JSON null (assets uploaded before GitHub had digests).
inline QByteArray releaseJson(const QString& tag, const QString& url, const QString& digest,
                              const QString& name = QStringLiteral("BlueV8-Setup-x64.exe"))
{
    QJsonObject asset{{"name", name}, {"size", 19803525}, {"content_type", "application/octet-stream"}};
    if (!url.isNull()) asset["browser_download_url"] = url;
    asset["digest"] = digest.isNull() ? QJsonValue() : QJsonValue(digest);
    return QJsonDocument(QJsonObject{{"tag_name", tag}, {"name", "BlueV8 " + tag.mid(10)}, {"draft", false},
                                     {"prerelease", false}, {"assets", QJsonArray{asset}}}).toJson();
}

// savvycan-cap#7 update tests: a minimal HTTP/1.1 server on 127.0.0.1. GET <path> gets the answer set
// for that path (status and body); other paths get 404. One request per connection. An answer with
// `sendBytes` set sends only that much of its body and then stalls (a download still running).
class LocalHttp : public QObject
{
public:
    struct Answer { int status = 200; QByteArray body; int sendBytes = -1; };
    QHash<QString, Answer> answers;
    int requests = 0;

    LocalHttp()
    {
        mServer.listen(QHostAddress::LocalHost);
        connect(&mServer, &QTcpServer::newConnection, this, [this] {
            while (QTcpSocket* socket = mServer.nextPendingConnection()) {
                connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
                connect(socket, &QTcpSocket::readyRead, this, [this, socket] { serve(socket); });
            }
        });
    }
    QString url(const QString& path) const
    {
        return QStringLiteral("http://127.0.0.1:%1%2").arg(mServer.serverPort()).arg(path);
    }

private:
    void serve(QTcpSocket* socket)
    {
        QByteArray request = socket->property("request").toByteArray() + socket->readAll();
        socket->setProperty("request", request);
        if (!request.contains("\r\n\r\n") || socket->property("answered").toBool()) return;
        socket->setProperty("answered", true);
        ++requests;
        const QString path = QString::fromLatin1(request.split(' ').value(1));
        const Answer answer = answers.value(path, Answer{404, "not found"});
        const QByteArray reason = answer.status == 200 ? "OK" : answer.status == 404 ? "Not Found" : "Error";
        const bool stall = answer.sendBytes >= 0;
        socket->write("HTTP/1.1 " + QByteArray::number(answer.status) + ' ' + reason + "\r\n"
                      "Content-Type: application/octet-stream\r\n"
                      "Content-Length: " + QByteArray::number(answer.body.size()) + "\r\n"
                      "Connection: close\r\n\r\n" + (stall ? answer.body.left(answer.sendBytes) : answer.body));
        if (!stall) socket->disconnectFromHost();
    }
    QTcpServer mServer;
};
