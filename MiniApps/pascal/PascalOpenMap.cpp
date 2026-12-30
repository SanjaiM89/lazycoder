#include "PascalOpenMap.h"

#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QStandardPaths>
#include <QUrl>
#include <QUrlQuery>
#include <cmath>

namespace lazycoder::pascal {

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kTileSize = 256.0;
constexpr double kEarthCircumferenceMeters = 40075016.686;
constexpr int kMaxConcurrentTiles = 6;

QString defaultTileTemplate()
{
    const QString env = qEnvironmentVariable("LAZYCODER_OPENMAP_TILE_URL").trimmed();
    return env.isEmpty() ? QStringLiteral("https://tile.openstreetmap.org/{z}/{x}/{y}.png") : env;
}

QString defaultSearchEndpoint()
{
    const QString env = qEnvironmentVariable("LAZYCODER_OPENMAP_SEARCH_URL").trimmed();
    return env.isEmpty() ? QStringLiteral("https://nominatim.openstreetmap.org/search") : env;
}

QString defaultReverseEndpoint()
{
    const QString env = qEnvironmentVariable("LAZYCODER_OPENMAP_REVERSE_URL").trimmed();
    return env.isEmpty() ? QStringLiteral("https://nominatim.openstreetmap.org/reverse") : env;
}

QString defaultCacheDir()
{
    const QString env = qEnvironmentVariable("LAZYCODER_OPENMAP_CACHE_DIR").trimmed();
    if (!env.isEmpty()) return env;
    QString base = QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
    if (base.isEmpty()) base = QDir::tempPath() + QStringLiteral("/lazycoder-cache");
    return base + QStringLiteral("/openmap-tiles");
}

QString userAgent()
{
    return QStringLiteral("LazyCoderStudio/0.1 (OpenMap location picker; https://github.com/SanjaiM89/lazycoder)");
}

double parseCoordinate(const QJsonValue& value)
{
    if (value.isDouble()) return value.toDouble();
    if (value.isString()) return value.toString().toDouble();
    return 0.0;
}

} // namespace

OpenMapClient::OpenMapClient(QObject* parent)
    : QObject(parent)
    , nam_(new QNetworkAccessManager(this))
    , tileUrlTemplate_(defaultTileTemplate())
    , searchEndpoint_(defaultSearchEndpoint())
    , reverseEndpoint_(defaultReverseEndpoint())
    , apiKey_(qEnvironmentVariable("LAZYCODER_OPENMAP_API_KEY").trimmed())
{
    qRegisterMetaType<OpenMapPlace>("lazycoder::pascal::OpenMapPlace");
    qRegisterMetaType<QVector<OpenMapPlace>>("QVector<lazycoder::pascal::OpenMapPlace>");
    setCacheDirectory(defaultCacheDir());
}

OpenMapClient::~OpenMapClient()
{
    if (searchReply_) searchReply_->abort();
    if (reverseReply_) reverseReply_->abort();
}

double OpenMapClient::lonToWorldX(double longitude, int zoom)
{
    const double scale = kTileSize * std::pow(2.0, qBound(0, zoom, 24));
    return (qBound(-180.0, longitude, 180.0) + 180.0) / 360.0 * scale;
}

double OpenMapClient::latToWorldY(double latitude, int zoom)
{
    const double scale = kTileSize * std::pow(2.0, qBound(0, zoom, 24));
    const double lat = qBound(-85.05112878, latitude, 85.05112878);
    const double rad = degToRad(lat);
    const double merc = std::log(std::tan(kPi / 4.0 + rad / 2.0));
    return (0.5 - merc / (2.0 * kPi)) * scale;
}

double OpenMapClient::worldXToLon(double worldX, int zoom)
{
    const double scale = kTileSize * std::pow(2.0, qBound(0, zoom, 24));
    return worldX / scale * 360.0 - 180.0;
}

double OpenMapClient::worldYToLat(double worldY, int zoom)
{
    const double scale = kTileSize * std::pow(2.0, qBound(0, zoom, 24));
    const double n = kPi - 2.0 * kPi * worldY / scale;
    return radToDeg(std::atan(std::sinh(n)));
}

double OpenMapClient::metersPerPixel(double latitude, int zoom)
{
    const double lat = qBound(-85.05112878, latitude, 85.05112878);
    return kEarthCircumferenceMeters * std::cos(degToRad(lat)) / (kTileSize * std::pow(2.0, qBound(0, zoom, 24)));
}

QString OpenMapClient::formatCoordinates(double latitude, double longitude)
{
    const QString ns = latitude >= 0.0 ? QStringLiteral("N") : QStringLiteral("S");
    const QString ew = longitude >= 0.0 ? QStringLiteral("E") : QStringLiteral("W");
    return QStringLiteral("%1° %2, %3° %4")
        .arg(std::abs(latitude), 0, 'f', 5).arg(ns)
        .arg(std::abs(longitude), 0, 'f', 5).arg(ew);
}

QVector<OpenMapPlace> OpenMapClient::parseSearchResults(const QByteArray& json)
{
    QVector<OpenMapPlace> places;
    QJsonParseError error;
    const QJsonDocument doc = QJsonDocument::fromJson(json, &error);
    if (error.error != QJsonParseError::NoError || !doc.isArray()) return places;
    for (const QJsonValue& value : doc.array()) {
        const QJsonObject o = value.toObject();
        OpenMapPlace place;
        place.displayName = o.value(QStringLiteral("display_name")).toString().trimmed();
        place.name = o.value(QStringLiteral("name")).toString().trimmed();
        if (place.name.isEmpty() && !place.displayName.isEmpty())
            place.name = place.displayName.section(QLatin1Char(','), 0, 0).trimmed();
        place.latitude = parseCoordinate(o.value(QStringLiteral("lat")));
        place.longitude = parseCoordinate(o.value(QStringLiteral("lon")));
        place.category = o.value(QStringLiteral("category")).toString();
        place.type = o.value(QStringLiteral("type")).toString();
        if (place.name.isEmpty()) place.name = formatCoordinates(place.latitude, place.longitude);
        if (place.displayName.isEmpty()) place.displayName = place.name;
        if (place.isValid()) places.append(place);
        if (places.size() >= 8) break;
    }
    return places;
}

OpenMapPlace OpenMapClient::parseReverseResult(const QByteArray& json)
{
    OpenMapPlace place;
    QJsonParseError error;
    const QJsonDocument doc = QJsonDocument::fromJson(json, &error);
    if (error.error != QJsonParseError::NoError || !doc.isObject()) return place;
    const QJsonObject o = doc.object();
    place.displayName = o.value(QStringLiteral("display_name")).toString().trimmed();
    place.name = o.value(QStringLiteral("name")).toString().trimmed();
    if (place.name.isEmpty() && !place.displayName.isEmpty())
        place.name = place.displayName.section(QLatin1Char(','), 0, 0).trimmed();
    place.latitude = parseCoordinate(o.value(QStringLiteral("lat")));
    place.longitude = parseCoordinate(o.value(QStringLiteral("lon")));
    place.category = o.value(QStringLiteral("category")).toString();
    place.type = o.value(QStringLiteral("type")).toString();
    if (!place.isValid()) return OpenMapPlace();
    if (place.name.isEmpty()) place.name = formatCoordinates(place.latitude, place.longitude);
    if (place.displayName.isEmpty()) place.displayName = place.name;
    return place;
}

QString OpenMapClient::providerLabel() const
{
    if (tileUrlTemplate_.contains(QStringLiteral("openstreetmap"), Qt::CaseInsensitive)
        || tileUrlTemplate_.contains(QStringLiteral("openmap"), Qt::CaseInsensitive))
        return QStringLiteral("OpenStreetMap");
    const QUrl url(tileUrlTemplate_);
    return url.host().isEmpty() ? QStringLiteral("OpenMap") : url.host();
}

QString OpenMapClient::attribution() const
{
    return QStringLiteral("© OpenStreetMap contributors · ODbL");
}

void OpenMapClient::setCacheDirectory(const QString& dir)
{
    cacheDir_ = dir.trimmed().isEmpty() ? defaultCacheDir() : dir.trimmed();
    QDir().mkpath(cacheDir_);
    memoryTiles_.clear();
}

void OpenMapClient::setTileUrlTemplate(const QString& templ)
{
    tileUrlTemplate_ = templ.trimmed().isEmpty() ? defaultTileTemplate() : templ.trimmed();
}

void OpenMapClient::setSearchEndpoint(const QString& url)
{
    searchEndpoint_ = url.trimmed().isEmpty() ? defaultSearchEndpoint() : url.trimmed();
}

void OpenMapClient::setReverseEndpoint(const QString& url)
{
    reverseEndpoint_ = url.trimmed().isEmpty() ? defaultReverseEndpoint() : url.trimmed();
}

void OpenMapClient::setApiKey(const QString& key)
{
    apiKey_ = key.trimmed();
}

QString OpenMapClient::tileKey(int zoom, int x, int y) const
{
    return QStringLiteral("%1/%2/%3").arg(zoom).arg(x).arg(y);
}

QString OpenMapClient::expandTileUrl(int zoom, int x, int y) const
{
    QString url = tileUrlTemplate_;
    url.replace(QStringLiteral("{z}"), QString::number(zoom));
    url.replace(QStringLiteral("{x}"), QString::number(x));
    url.replace(QStringLiteral("{y}"), QString::number(y));
    if (!apiKey_.isEmpty()) {
        url.replace(QStringLiteral("{key}"), QString::fromLatin1(QUrl::toPercentEncoding(apiKey_)));
        if (!tileUrlTemplate_.contains(QStringLiteral("{key}"))) {
            QUrl parsed(url);
            QUrlQuery query(parsed);
            query.addQueryItem(QStringLiteral("apikey"), apiKey_);
            parsed.setQuery(query);
            url = parsed.toString();
        }
    }
    if (url.contains(QStringLiteral("{s}"))) {
        static const QStringList subdomains{QStringLiteral("a"), QStringLiteral("b"), QStringLiteral("c")};
        url.replace(QStringLiteral("{s}"), subdomains.at(std::abs(x + y) % subdomains.size()));
    }
    return url;
}

QImage OpenMapClient::loadTileFromDisk(int zoom, int x, int y) const
{
    const QString path = QDir(cacheDir_).filePath(QStringLiteral("%1/%2/%3.png").arg(zoom).arg(x).arg(y));
    QImage image;
    if (QFileInfo::exists(path) && image.load(path) && image.format() != QImage::Format_RGB32)
        image = image.convertToFormat(QImage::Format_RGB32);
    return image;
}

void OpenMapClient::saveTileToDisk(int zoom, int x, int y, const QImage& image) const
{
    if (image.isNull()) return;
    const QString dir = QDir(cacheDir_).filePath(QStringLiteral("%1/%2").arg(zoom).arg(x));
    QDir().mkpath(dir);
    image.save(QDir(dir).filePath(QStringLiteral("%1.png").arg(y)), "PNG");
}

QImage OpenMapClient::cachedTile(int zoom, int x, int y) const
{
    if (zoom < 0 || zoom > 24) return QImage();
    const int max = int(std::pow(2.0, zoom));
    if (x < 0 || y < 0 || x >= max || y >= max) return QImage();
    const QString key = tileKey(zoom, x, y);
    auto it = memoryTiles_.constFind(key);
    if (it != memoryTiles_.constEnd()) return it.value();
    QImage disk = loadTileFromDisk(zoom, x, y);
    if (!disk.isNull()) {
        memoryTiles_.insert(key, disk);
        return disk;
    }
    return QImage();
}

bool OpenMapClient::hasCachedTile(int zoom, int x, int y) const
{
    return !cachedTile(zoom, x, y).isNull();
}

void OpenMapClient::requestTile(int zoom, int x, int y)
{
    if (zoom < 0 || zoom > 19) return;
    const int max = int(std::pow(2.0, zoom));
    if (x < 0 || y < 0 || x >= max || y >= max) return;
    const QString key = tileKey(zoom, x, y);
    if (memoryTiles_.contains(key) || failedTiles_.contains(key) || inFlightTiles_.contains(key)) return;
    const QImage disk = loadTileFromDisk(zoom, x, y);
    if (!disk.isNull()) {
        memoryTiles_.insert(key, disk);
        return;
    }
    for (const TileCoord& c : tileQueue_)
        if (c.zoom == zoom && c.x == x && c.y == y) return;
    if (inFlightTiles_.size() >= kMaxConcurrentTiles) {
        tileQueue_.append(TileCoord{zoom, x, y});
        return;
    }
    inFlightTiles_.insert(key);
    QNetworkRequest request(QUrl(expandTileUrl(zoom, x, y)));
    request.setHeader(QNetworkRequest::UserAgentHeader, userAgent());
    request.setRawHeader("Accept", "image/png,image/jpeg,image/webp,*/*");
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    QNetworkReply* reply = nam_->get(request);
    connect(reply, &QNetworkReply::finished, this, [this, reply, zoom, x, y]() {
        finishTileRequest(reply, zoom, x, y);
    });
}

void OpenMapClient::finishTileRequest(QNetworkReply* reply, int zoom, int x, int y)
{
    const QString key = tileKey(zoom, x, y);
    inFlightTiles_.remove(key);
    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    const QByteArray data = reply->readAll();
    QImage image;
    if (reply->error() == QNetworkReply::NoError && (status == 0 || status == 200))
        image.loadFromData(data);
    if (!image.isNull()) {
        if (image.format() != QImage::Format_RGB32) image = image.convertToFormat(QImage::Format_RGB32);
        memoryTiles_.insert(key, image);
        saveTileToDisk(zoom, x, y, image);
        failedTiles_.remove(key);
        emit tileReady(zoom, x, y);
    } else {
        failedTiles_.insert(key);
        const QString error = status >= 400
            ? QStringLiteral("Map tile server returned HTTP %1").arg(status)
            : (reply->error() != QNetworkReply::NoError ? reply->errorString() : QStringLiteral("Invalid map tile image"));
        emit tileFailed(zoom, x, y, error);
    }
    reply->deleteLater();
    pumpTileQueue();
}

void OpenMapClient::pumpTileQueue()
{
    while (!tileQueue_.isEmpty() && inFlightTiles_.size() < kMaxConcurrentTiles) {
        const TileCoord c = tileQueue_.takeFirst();
        requestTile(c.zoom, c.x, c.y);
    }
}

QString OpenMapClient::withApiKey(QUrl url) const
{
    if (apiKey_.isEmpty()) return url.toString();
    QUrlQuery query(url);
    if (!query.hasQueryItem(QStringLiteral("apikey"))) query.addQueryItem(QStringLiteral("apikey"), apiKey_);
    url.setQuery(query);
    return url.toString();
}

void OpenMapClient::search(const QString& queryText)
{
    const QString q = queryText.trimmed();
    if (searchReply_) {
        searchReply_->abort();
        searchReply_->deleteLater();
        searchReply_ = nullptr;
    }
    if (q.isEmpty()) {
        emit searchFailed(QStringLiteral("Enter a place, address or landmark to search."));
        return;
    }
    QUrl url(searchEndpoint_);
    QUrlQuery query(url);
    query.addQueryItem(QStringLiteral("format"), QStringLiteral("jsonv2"));
    query.addQueryItem(QStringLiteral("limit"), QStringLiteral("6"));
    query.addQueryItem(QStringLiteral("addressdetails"), QStringLiteral("1"));
    query.addQueryItem(QStringLiteral("q"), q);
    url.setQuery(query);
    QNetworkRequest request(QUrl(withApiKey(url)));
    request.setHeader(QNetworkRequest::UserAgentHeader, userAgent());
    request.setRawHeader("Accept", "application/json");
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    QNetworkReply* reply = nam_->get(request);
    searchReply_ = reply;
    connect(reply, &QNetworkReply::finished, this, [this, reply, q]() {
        if (searchReply_ != reply) {
            reply->deleteLater();
            return;
        }
        searchReply_ = nullptr;
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const QByteArray body = reply->readAll();
        if (reply->error() != QNetworkReply::NoError || (status >= 400)) {
            const QString error = status == 429 ? QStringLiteral("Map search is rate limited — wait a moment and try again.")
                : (status >= 400 ? QStringLiteral("Map search returned HTTP %1").arg(status)
                                 : QStringLiteral("Map search failed: %1").arg(reply->errorString()));
            emit searchFailed(error);
        } else {
            const QVector<OpenMapPlace> places = parseSearchResults(body);
            if (places.isEmpty()) emit searchFailed(QStringLiteral("No places matched “%1”.").arg(q));
            else emit searchFinished(places);
        }
        reply->deleteLater();
    });
}

void OpenMapClient::reverse(double latitude, double longitude)
{
    if (reverseReply_) {
        reverseReply_->abort();
        reverseReply_->deleteLater();
        reverseReply_ = nullptr;
    }
    QUrl url(reverseEndpoint_);
    QUrlQuery query(url);
    query.addQueryItem(QStringLiteral("format"), QStringLiteral("jsonv2"));
    query.addQueryItem(QStringLiteral("lat"), QString::number(latitude, 'f', 7));
    query.addQueryItem(QStringLiteral("lon"), QString::number(longitude, 'f', 7));
    query.addQueryItem(QStringLiteral("zoom"), QStringLiteral("18"));
    query.addQueryItem(QStringLiteral("addressdetails"), QStringLiteral("1"));
    url.setQuery(query);
    QNetworkRequest request(QUrl(withApiKey(url)));
    request.setHeader(QNetworkRequest::UserAgentHeader, userAgent());
    request.setRawHeader("Accept", "application/json");
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    QNetworkReply* reply = nam_->get(request);
    reverseReply_ = reply;
    connect(reply, &QNetworkReply::finished, this, [this, reply, latitude, longitude]() {
        if (reverseReply_ != reply) {
            reply->deleteLater();
            return;
        }
        reverseReply_ = nullptr;
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const QByteArray body = reply->readAll();
        if (reply->error() != QNetworkReply::NoError || status >= 400) {
            const QString error = status >= 400 ? QStringLiteral("Reverse geocoding returned HTTP %1").arg(status)
                                                : reply->errorString();
            emit reverseFailed(error);
        } else {
            OpenMapPlace place = parseReverseResult(body);
            if (!place.isValid()) {
                place.latitude = latitude;
                place.longitude = longitude;
                place.name = formatCoordinates(latitude, longitude);
                place.displayName = place.name;
            }
            emit reverseFinished(place);
        }
        reply->deleteLater();
    });
}

void OpenMapClient::retryFailedTiles()
{
    failedTiles_.clear();
}

void OpenMapClient::cancelPending()
{
    if (searchReply_) {
        searchReply_->abort();
        searchReply_->deleteLater();
        searchReply_ = nullptr;
    }
    if (reverseReply_) {
        reverseReply_->abort();
        reverseReply_->deleteLater();
        reverseReply_ = nullptr;
    }
    tileQueue_.clear();
}

} // namespace lazycoder::pascal
