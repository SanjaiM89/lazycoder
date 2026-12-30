#include "PascalMapWidget.h"
#include "PascalOpenMap.h"

#include <QFontMetricsF>
#include <QLinearGradient>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPolygonF>
#include <QWheelEvent>
#include <cmath>

namespace lazycoder::pascal {

namespace {

QRectF zoomInRectFor(const QWidget* w)
{
    return QRectF(w->width() - 38.0, w->height() - 76.0, 28.0, 28.0);
}

QRectF zoomOutRectFor(const QWidget* w)
{
    return QRectF(w->width() - 38.0, w->height() - 42.0, 28.0, 28.0);
}

} // namespace

PascalMapWidget::PascalMapWidget(OpenMapClient* client, QWidget* parent)
    : QWidget(parent)
    , client_(client)
{
    setObjectName(QStringLiteral("pascalMapWidget"));
    setMinimumSize(200, 170);
    setCursor(Qt::OpenHandCursor);
    setAttribute(Qt::WA_OpaquePaintEvent, true);
    if (client_) {
        connect(client_, &OpenMapClient::tileReady, this, [this](int, int, int) {
            if (!tileError_.isEmpty()) tileError_.clear();
            update();
        });
        connect(client_, &OpenMapClient::tileFailed, this, [this](int, int, int, const QString& error) {
            if (tileError_.isEmpty() && !hasCachedVisibleTile()) {
                tileError_ = error;
                emit statusMessage(error);
            }
            update();
        });
    }
}

void PascalMapWidget::setCenter(double latitude, double longitude, int zoom)
{
    centerLat_ = qBound(-85.0, latitude, 85.0);
    centerLon_ = qBound(-180.0, longitude, 180.0);
    if (zoom >= 0) zoom_ = qBound(2, zoom, 19);
    tileError_.clear();
    if (client_) client_->retryFailedTiles();
    update();
}

bool PascalMapWidget::hasCachedVisibleTile() const
{
    if (!client_) return false;
    const double cx = OpenMapClient::lonToWorldX(centerLon_, zoom_);
    const double cy = OpenMapClient::latToWorldY(centerLat_, zoom_);
    const double left = cx - width() / 2.0;
    const double top = cy - height() / 2.0;
    const int maxTile = 1 << zoom_;
    const int tx0 = qMax(0, int(std::floor(left / 256.0)));
    const int ty0 = qMax(0, int(std::floor(top / 256.0)));
    const int tx1 = qMin(maxTile - 1, int(std::floor((left + width()) / 256.0)));
    const int ty1 = qMin(maxTile - 1, int(std::floor((top + height()) / 256.0)));
    for (int ty = ty0; ty <= ty1; ++ty)
        for (int tx = tx0; tx <= tx1; ++tx)
            if (client_->hasCachedTile(zoom_, tx, ty)) return true;
    return false;
}

void PascalMapWidget::setSelected(double latitude, double longitude, bool selected, const QString& label)
{
    hasSelection_ = selected;
    if (selected) {
        selectedLat_ = qBound(-85.0, latitude, 85.0);
        selectedLon_ = qBound(-180.0, longitude, 180.0);
        selectedLabel_ = label;
    } else {
        selectedLabel_.clear();
    }
    update();
}

void PascalMapWidget::setBuildingFootprint(double widthMeters, double depthMeters)
{
    buildingWidth_ = qMax(0.0, widthMeters);
    buildingDepth_ = qMax(0.0, depthMeters);
    update();
}

void PascalMapWidget::setAccentColor(const QColor& color)
{
    if (color.isValid()) accent_ = color;
    update();
}

void PascalMapWidget::setDarkTheme(bool dark)
{
    dark_ = dark;
    update();
}

QPointF PascalMapWidget::screenFor(double latitude, double longitude) const
{
    if (!client_) return rect().center();
    const double cx = OpenMapClient::lonToWorldX(centerLon_, zoom_);
    const double cy = OpenMapClient::latToWorldY(centerLat_, zoom_);
    const double wx = OpenMapClient::lonToWorldX(longitude, zoom_);
    const double wy = OpenMapClient::latToWorldY(latitude, zoom_);
    return QPointF(width() / 2.0 + (wx - cx), height() / 2.0 + (wy - cy));
}

QPointF PascalMapWidget::latLonForScreen(const QPointF& screen) const
{
    if (!client_) return QPointF(centerLat_, centerLon_);
    const double cx = OpenMapClient::lonToWorldX(centerLon_, zoom_);
    const double cy = OpenMapClient::latToWorldY(centerLat_, zoom_);
    const double wx = cx + (screen.x() - width() / 2.0);
    const double wy = cy + (screen.y() - height() / 2.0);
    return QPointF(OpenMapClient::worldYToLat(wy, zoom_), OpenMapClient::worldXToLon(wx, zoom_));
}

void PascalMapWidget::zoomAround(const QPointF& anchor, int newZoom)
{
    if (!client_) return;
    const int z = qBound(2, newZoom, 19);
    if (z == zoom_) return;
    const QPointF geo = latLonForScreen(anchor);
    zoom_ = z;
    const double geoX = OpenMapClient::lonToWorldX(geo.y(), zoom_);
    const double geoY = OpenMapClient::latToWorldY(geo.x(), zoom_);
    const double centerX = geoX - (anchor.x() - width() / 2.0);
    const double centerY = geoY - (anchor.y() - height() / 2.0);
    centerLon_ = qBound(-180.0, OpenMapClient::worldXToLon(centerX, zoom_), 180.0);
    centerLat_ = qBound(-85.0, OpenMapClient::worldYToLat(centerY, zoom_), 85.0);
    update();
}

void PascalMapWidget::paintEvent(QPaintEvent*)
{
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.fillRect(rect(), dark_ ? QColor(QStringLiteral("#15181f")) : QColor(QStringLiteral("#e5e0d6")));
    if (!client_) {
        painter.setPen(dark_ ? QColor(QStringLiteral("#a1a1aa")) : QColor(QStringLiteral("#52525b")));
        painter.drawText(rect(), Qt::AlignCenter, QStringLiteral("Map unavailable"));
        return;
    }
    drawTiles(painter);
    drawSelection(painter);
    drawOverlay(painter);
}

void PascalMapWidget::drawTiles(QPainter& painter)
{
    const double cx = OpenMapClient::lonToWorldX(centerLon_, zoom_);
    const double cy = OpenMapClient::latToWorldY(centerLat_, zoom_);
    const double left = cx - width() / 2.0;
    const double top = cy - height() / 2.0;
    const int maxTile = 1 << zoom_;
    const int tx0 = qMax(0, int(std::floor(left / 256.0)));
    const int ty0 = qMax(0, int(std::floor(top / 256.0)));
    const int tx1 = qMin(maxTile - 1, int(std::floor((left + width()) / 256.0)));
    const int ty1 = qMin(maxTile - 1, int(std::floor((top + height()) / 256.0)));
    const QColor placeholder = dark_ ? QColor(QStringLiteral("#1c222d")) : QColor(QStringLiteral("#d8d2c5"));
    const QColor placeholderLine = dark_ ? QColor(255, 255, 255, 14) : QColor(0, 0, 0, 16);
    bool drewCached = false;
    for (int ty = ty0; ty <= ty1; ++ty) {
        for (int tx = tx0; tx <= tx1; ++tx) {
            const QRectF target(width() / 2.0 + tx * 256.0 - cx, height() / 2.0 + ty * 256.0 - cy, 256.0, 256.0);
            const QImage image = client_->cachedTile(zoom_, tx, ty);
            if (image.isNull()) {
                client_->requestTile(zoom_, tx, ty);
                painter.fillRect(target, placeholder);
                painter.setPen(QPen(placeholderLine, 1.0));
                painter.drawRect(target.adjusted(0.5, 0.5, -0.5, -0.5));
                painter.drawLine(target.topLeft(), target.bottomRight());
                painter.drawLine(target.topRight(), target.bottomLeft());
            } else {
                painter.drawImage(target, image);
                drewCached = true;
            }
        }
    }
    if (drewCached && !tileError_.isEmpty()) tileError_.clear();
}

void PascalMapWidget::drawSelection(QPainter& painter)
{
    if (!hasSelection_) {
        const QPointF c = rect().center();
        painter.setPen(QPen(QColor(accent_.red(), accent_.green(), accent_.blue(), 170), 1.4, Qt::DashLine));
        painter.setBrush(Qt::NoBrush);
        painter.drawEllipse(c, 7.0, 7.0);
        painter.drawLine(c + QPointF(-12.0, 0.0), c + QPointF(12.0, 0.0));
        painter.drawLine(c + QPointF(0.0, -12.0), c + QPointF(0.0, 12.0));
        return;
    }
    const QPointF pin = screenFor(selectedLat_, selectedLon_);
    const double ppm = 1.0 / qMax(1e-6, OpenMapClient::metersPerPixel(selectedLat_, zoom_));
    const double bw = qMax(8.0, buildingWidth_ * ppm);
    const double bd = qMax(8.0, buildingDepth_ * ppm);
    const QRectF footprint(pin.x() - bw / 2.0, pin.y() - bd / 2.0, bw, bd);
    QColor fill = accent_;
    fill.setAlpha(58);
    painter.setPen(QPen(accent_, 1.8));
    painter.setBrush(fill);
    painter.drawRoundedRect(footprint, 3.0, 3.0);
    if (bw >= 46.0 && bd >= 28.0) {
        QFont f = font();
        f.setPixelSize(9);
        f.setWeight(QFont::DemiBold);
        painter.setFont(f);
        painter.setPen(dark_ ? QColor(QStringLiteral("#f4f4f5")) : QColor(QStringLiteral("#18181b")));
        painter.drawText(footprint.adjusted(3, 2, -3, -2), Qt::AlignCenter, QStringLiteral("Your building"));
    }

    const QPointF bubble = pin + QPointF(0.0, -15.0);
    QPainterPath pinPath;
    pinPath.addEllipse(bubble, 7.0, 7.0);
    pinPath.moveTo(bubble.x() - 4.2, bubble.y() + 5.0);
    pinPath.lineTo(pin.x(), pin.y());
    pinPath.lineTo(bubble.x() + 4.2, bubble.y() + 5.0);
    pinPath.closeSubpath();
    painter.setPen(QPen(QColor(10, 12, 16, 180), 1.0));
    painter.setBrush(accent_);
    painter.drawPath(pinPath);
    painter.setPen(Qt::NoPen);
    painter.setBrush(QColor(20, 22, 28, 235));
    painter.drawEllipse(bubble, 2.6, 2.6);

    const QString label = selectedLabel_.isEmpty()
        ? OpenMapClient::formatCoordinates(selectedLat_, selectedLon_)
        : selectedLabel_;
    QFont labelFont = font();
    labelFont.setPixelSize(10);
    labelFont.setWeight(QFont::DemiBold);
    const QFontMetricsF fm(labelFont);
    const double maxWidth = qMax(60.0, width() - 24.0);
    QString shown = label;
    if (fm.horizontalAdvance(shown) > maxWidth - 16.0) {
        while (shown.size() > 3 && fm.horizontalAdvance(shown + QStringLiteral("…")) > maxWidth - 16.0)
            shown.chop(1);
        shown += QStringLiteral("…");
    }
    const double pw = qMin(maxWidth, fm.horizontalAdvance(shown) + 16.0);
    const double ph = 22.0;
    double px = qBound(6.0, pin.x() - pw / 2.0, width() - pw - 6.0);
    double py = qMax(6.0, pin.y() - 62.0);
    const QRectF pill(px, py, pw, ph);
    painter.setPen(QPen(QColor(accent_.red(), accent_.green(), accent_.blue(), 190), 1.0));
    painter.setBrush(dark_ ? QColor(15, 18, 24, 232) : QColor(255, 255, 255, 238));
    painter.drawRoundedRect(pill, 7.0, 7.0);
    painter.setFont(labelFont);
    painter.setPen(dark_ ? QColor(QStringLiteral("#f4f4f5")) : QColor(QStringLiteral("#18181b")));
    painter.drawText(pill, Qt::AlignCenter, shown);
}

void PascalMapWidget::drawOverlay(QPainter& painter)
{
    QFont small = font();
    small.setPixelSize(9);
    const QFontMetricsF fm(small);

    const QString hint = QStringLiteral("Click map to pick · drag to pan · scroll to zoom");
    const double hintW = qMin(width() - 20.0, fm.horizontalAdvance(hint) + 16.0);
    const QRectF hintRect(10.0, 10.0, hintW, 22.0);
    painter.setPen(QPen(dark_ ? QColor(255, 255, 255, 26) : QColor(0, 0, 0, 24), 0.8));
    painter.setBrush(dark_ ? QColor(14, 16, 21, 200) : QColor(255, 255, 255, 225));
    painter.drawRoundedRect(hintRect, 7.0, 7.0);
    painter.setFont(small);
    painter.setPen(dark_ ? QColor(QStringLiteral("#d4d4d8")) : QColor(QStringLiteral("#3f3f46")));
    QString hintShown = hint;
    if (fm.horizontalAdvance(hintShown) > hintW - 12.0) hintShown = QStringLiteral("Click map to pick · drag to pan");
    painter.drawText(hintRect, Qt::AlignCenter, hintShown);

    const QString attribution = client_ ? client_->attribution() : QStringLiteral("© OpenStreetMap contributors");
    const double attrW = fm.horizontalAdvance(attribution) + 14.0;
    const QRectF attrRect(10.0, height() - 32.0, qMin(attrW, width() - 56.0), 22.0);
    painter.setPen(QPen(dark_ ? QColor(255, 255, 255, 22) : QColor(0, 0, 0, 22), 0.8));
    painter.setBrush(dark_ ? QColor(14, 16, 21, 200) : QColor(255, 255, 255, 225));
    painter.drawRoundedRect(attrRect, 6.0, 6.0);
    painter.setPen(dark_ ? QColor(QStringLiteral("#d4d4d8")) : QColor(QStringLiteral("#3f3f46")));
    painter.drawText(attrRect, Qt::AlignCenter, attribution);

    const QRectF zin = zoomInRectFor(this);
    const QRectF zout = zoomOutRectFor(this);
    for (const QRectF& r : {zin, zout}) {
        painter.setPen(QPen(dark_ ? QColor(255, 255, 255, 34) : QColor(0, 0, 0, 30), 0.9));
        painter.setBrush(dark_ ? QColor(18, 21, 28, 225) : QColor(255, 255, 255, 238));
        painter.drawRoundedRect(r, 7.0, 7.0);
    }
    painter.setPen(QPen(dark_ ? QColor(QStringLiteral("#f4f4f5")) : QColor(QStringLiteral("#18181b")), 1.6, Qt::SolidLine, Qt::RoundCap));
    const QPointF inC = zin.center();
    painter.drawLine(inC + QPointF(-5.0, 0.0), inC + QPointF(5.0, 0.0));
    painter.drawLine(inC + QPointF(0.0, -5.0), inC + QPointF(0.0, 5.0));
    const QPointF outC = zout.center();
    painter.drawLine(outC + QPointF(-5.0, 0.0), outC + QPointF(5.0, 0.0));

    if (!tileError_.isEmpty()) {
        const QString err = QStringLiteral("Map tiles unavailable — showing cached/offline view");
        const double ew = qMin(width() - 20.0, fm.horizontalAdvance(err) + 16.0);
        const QRectF er(10.0, height() - 60.0, ew, 22.0);
        painter.setPen(QPen(QColor(252, 165, 165, 120), 0.9));
        painter.setBrush(QColor(69, 26, 26, 225));
        painter.drawRoundedRect(er, 7.0, 7.0);
        painter.setPen(QColor(QStringLiteral("#fecaca")));
        painter.drawText(er, Qt::AlignCenter, err);
    }
}

void PascalMapWidget::mousePressEvent(QMouseEvent* event)
{
    if (event->button() != Qt::LeftButton) {
        QWidget::mousePressEvent(event);
        return;
    }
    const QPointF pos = event->position();
    if (zoomInRectFor(this).contains(pos)) {
        zoomAround(rect().center(), zoom_ + 1);
        emit centerChanged();
        event->accept();
        return;
    }
    if (zoomOutRectFor(this).contains(pos)) {
        zoomAround(rect().center(), zoom_ - 1);
        emit centerChanged();
        event->accept();
        return;
    }
    dragging_ = true;
    moved_ = false;
    pressPos_ = pos;
    lastPos_ = pos;
    setCursor(Qt::ClosedHandCursor);
    event->accept();
}

void PascalMapWidget::mouseMoveEvent(QMouseEvent* event)
{
    if (!dragging_ || !(event->buttons() & Qt::LeftButton)) {
        QWidget::mouseMoveEvent(event);
        return;
    }
    const QPointF pos = event->position();
    const QPointF delta = pos - lastPos_;
    if ((pos - pressPos_).manhattanLength() > 4.0) moved_ = true;
    if (client_ && !delta.isNull()) {
        const double cx = OpenMapClient::lonToWorldX(centerLon_, zoom_) - delta.x();
        const double cy = OpenMapClient::latToWorldY(centerLat_, zoom_) - delta.y();
        centerLon_ = qBound(-180.0, OpenMapClient::worldXToLon(cx, zoom_), 180.0);
        centerLat_ = qBound(-85.0, OpenMapClient::worldYToLat(cy, zoom_), 85.0);
        lastPos_ = pos;
        update();
    }
    event->accept();
}

void PascalMapWidget::mouseReleaseEvent(QMouseEvent* event)
{
    if (event->button() != Qt::LeftButton || !dragging_) {
        QWidget::mouseReleaseEvent(event);
        return;
    }
    dragging_ = false;
    setCursor(Qt::OpenHandCursor);
    const QPointF pos = event->position();
    if (!moved_ && (pos - pressPos_).manhattanLength() <= 4.0 && client_) {
        const QPointF geo = latLonForScreen(pos);
        const double lat = qBound(-85.0, geo.x(), 85.0);
        const double lon = qBound(-180.0, geo.y(), 180.0);
        setSelected(lat, lon, true, OpenMapClient::formatCoordinates(lat, lon));
        emit locationClicked(lat, lon);
    } else if (moved_) {
        emit centerChanged();
    }
    event->accept();
}

void PascalMapWidget::wheelEvent(QWheelEvent* event)
{
    const int delta = event->angleDelta().y();
    if (delta == 0) {
        QWidget::wheelEvent(event);
        return;
    }
    const int steps = delta > 0 ? 1 : -1;
    zoomAround(event->position(), zoom_ + steps);
    emit centerChanged();
    event->accept();
}

} // namespace lazycoder::pascal
