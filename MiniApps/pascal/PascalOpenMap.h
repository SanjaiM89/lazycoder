#pragma once

#include "PascalTypes.h"

#include <QHash>
#include <QImage>
#include <QMetaType>
#include <QObject>
#include <QSet>
#include <QString>
#include <QVector>

class QNetworkAccessManager;
class QNetworkReply;

namespace lazycoder::pascal {

struct OpenMapPlace {
    QString name;
    QString displayName;
    double latitude = 0.0;
    double longitude = 0.0;
    QString category;
    QString type;

    bool isValid() const
    {
        return std::isfinite(latitude) && std::isfinite(longitude)
            && latitude >= -85.0 && latitude <= 85.0
            && longitude >= -180.0 && longitude <= 180.0;
    }
};

class OpenMapClient : public QObject {
    Q_OBJECT
public:
    explicit OpenMapClient(QObject* parent = nullptr);
    ~OpenMapClient() override;

    static double lonToWorldX(double longitude, int zoom);
    static double latToWorldY(double latitude, int zoom);
    static double worldXToLon(double worldX, int zoom);
    static double worldYToLat(double worldY, int zoom);
    static double metersPerPixel(double latitude, int zoom);
    static QString formatCoordinates(double latitude, double longitude);
    static QVector<OpenMapPlace> parseSearchResults(const QByteArray& json);
    static OpenMapPlace parseReverseResult(const QByteArray& json);

    QString tileUrlTemplate() const { return tileUrlTemplate_; }
    QString searchEndpoint() const { return searchEndpoint_; }
    QString reverseEndpoint() const { return reverseEndpoint_; }
    QString providerLabel() const;
    QString attribution() const;
    QString cacheDirectory() const { return cacheDir_; }

    void setCacheDirectory(const QString& dir);
    void setTileUrlTemplate(const QString& templ);
    void setSearchEndpoint(const QString& url);
    void setReverseEndpoint(const QString& url);
    void setApiKey(const QString& key);

    QImage cachedTile(int zoom, int x, int y) const;
    bool hasCachedTile(int zoom, int x, int y) const;
    void requestTile(int zoom, int x, int y);
    void search(const QString& query);
    void reverse(double latitude, double longitude);
    void cancelPending();
    void retryFailedTiles();

signals:
    void tileReady(int zoom, int x, int y);
    void tileFailed(int zoom, int x, int y, const QString& error);
    void searchFinished(const QVector<lazycoder::pascal::OpenMapPlace>& places);
    void searchFailed(const QString& error);
    void reverseFinished(const lazycoder::pascal::OpenMapPlace& place);
    void reverseFailed(const QString& error);

private:
    struct TileCoord {
        int zoom = 0;
        int x = 0;
        int y = 0;
    };

    QString tileKey(int zoom, int x, int y) const;
    QImage loadTileFromDisk(int zoom, int x, int y) const;
    void saveTileToDisk(int zoom, int x, int y, const QImage& image) const;
    QString expandTileUrl(int zoom, int x, int y) const;
    QString withApiKey(QUrl url) const;
    void pumpTileQueue();
    void finishTileRequest(QNetworkReply* reply, int zoom, int x, int y);

    QNetworkAccessManager* nam_ = nullptr;
    QString tileUrlTemplate_;
    QString searchEndpoint_;
    QString reverseEndpoint_;
    QString apiKey_;
    QString cacheDir_;
    mutable QHash<QString, QImage> memoryTiles_;
    QSet<QString> failedTiles_;
    QSet<QString> inFlightTiles_;
    QVector<TileCoord> tileQueue_;
    QNetworkReply* searchReply_ = nullptr;
    QNetworkReply* reverseReply_ = nullptr;
};

} // namespace lazycoder::pascal

Q_DECLARE_METATYPE(lazycoder::pascal::OpenMapPlace)
