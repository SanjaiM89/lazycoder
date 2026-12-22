#pragma once
#include <QEventLoop>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QTimer>
#include <QString>

namespace lazycoder {
namespace team {

class SupermemoryClient {
    QString baseUrl_;
    QString apiKey_;
public:
    SupermemoryClient(const QString& baseUrl, const QString& apiKey)
        : baseUrl_(baseUrl), apiKey_(apiKey) {}
    bool available() const { return !apiKey_.isEmpty(); }
    // Returns true on HTTP 2xx.
    bool addNote(const QString& content, const QString& containerTag, const QString& customId) {
        QJsonObject body;
        body[QStringLiteral("content")] = content;
        body[QStringLiteral("containerTag")] = containerTag;
        body[QStringLiteral("customId")] = customId;
        for (int i = 0; i < 3; ++i) {
            QNetworkAccessManager nam;
            QNetworkRequest req(QUrl(baseUrl_ + QStringLiteral("/v3/documents")));
            req.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
            req.setRawHeader(QByteArray("Authorization"),  (QStringLiteral("Bearer ") + apiKey_).toUtf8());
            QNetworkReply* reply = nam.post(req, QJsonDocument(body).toJson());
            QEventLoop loop;
            QTimer timer; timer.setSingleShot(true);
            QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
            QObject::connect(&timer, &QTimer::timeout, &loop, &QEventLoop::quit);
            timer.start(10000);
            loop.exec();
            if (timer.isActive()) timer.stop();
            if (reply->error() == QNetworkReply::NoError) {
                reply->deleteLater();
                return true;
            }
            reply->deleteLater();
        }
        return false;
    }
    QString search(const QString& q, const QString& containerTag) {
        QJsonObject body;
        body[QStringLiteral("q")] = q;
        body[QStringLiteral("containerTag")] = containerTag;
        body[QStringLiteral("searchMode")] = QStringLiteral("hybrid");
        for (int i = 0; i < 3; ++i) {
            QNetworkAccessManager nam;
            QNetworkRequest req(QUrl(baseUrl_ + QStringLiteral("/v4/search")));
            req.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
            req.setRawHeader(QByteArray("Authorization"),  (QStringLiteral("Bearer ") + apiKey_).toUtf8());
            QNetworkReply* reply = nam.post(req, QJsonDocument(body).toJson());
            QEventLoop loop;
            QTimer timer; timer.setSingleShot(true);
            QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
            QObject::connect(&timer, &QTimer::timeout, &loop, &QEventLoop::quit);
            timer.start(10000);
            loop.exec();
            if (timer.isActive()) timer.stop();
            if (reply->error() == QNetworkReply::NoError) {
                const QByteArray data = reply->readAll();
                reply->deleteLater();
                return QString::fromUtf8(data);
            }
            reply->deleteLater();
        }
        return QString();
    }
};

} // namespace team
} // namespace lazycoder
