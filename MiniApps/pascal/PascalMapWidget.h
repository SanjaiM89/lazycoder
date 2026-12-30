#pragma once

#include <QColor>
#include <QPoint>
#include <QPointF>
#include <QString>
#include <QWidget>

namespace lazycoder::pascal {

class OpenMapClient;

class PascalMapWidget : public QWidget {
    Q_OBJECT
public:
    explicit PascalMapWidget(OpenMapClient* client, QWidget* parent = nullptr);

    double centerLatitude() const { return centerLat_; }
    double centerLongitude() const { return centerLon_; }
    int zoom() const { return zoom_; }
    bool hasSelection() const { return hasSelection_; }
    double selectedLatitude() const { return selectedLat_; }
    double selectedLongitude() const { return selectedLon_; }
    QString selectedLabel() const { return selectedLabel_; }

    void setCenter(double latitude, double longitude, int zoom = -1);
    void setSelected(double latitude, double longitude, bool selected, const QString& label = QString());
    void setBuildingFootprint(double widthMeters, double depthMeters);
    void setAccentColor(const QColor& color);
    void setDarkTheme(bool dark);

    QPointF screenFor(double latitude, double longitude) const;
    // Returns (latitude, longitude) for a widget-space point.
    QPointF latLonForScreen(const QPointF& screen) const;
    QSize sizeHint() const override { return QSize(280, 230); }
    QSize minimumSizeHint() const override { return QSize(200, 170); }

signals:
    void locationClicked(double latitude, double longitude);
    void centerChanged();
    void statusMessage(const QString& message);

protected:
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;

private:
    void zoomAround(const QPointF& anchor, int newZoom);
    void drawTiles(QPainter& painter);
    void drawSelection(QPainter& painter);
    void drawOverlay(QPainter& painter);
    bool hasCachedVisibleTile() const;

    OpenMapClient* client_ = nullptr;
    double centerLat_ = 20.5937;
    double centerLon_ = 78.9629;
    int zoom_ = 5;
    bool hasSelection_ = false;
    double selectedLat_ = 0.0;
    double selectedLon_ = 0.0;
    QString selectedLabel_;
    double buildingWidth_ = 14.0;
    double buildingDepth_ = 10.0;
    QColor accent_ = QColor(QStringLiteral("#fcc773"));
    bool dark_ = true;
    bool dragging_ = false;
    bool moved_ = false;
    QPointF pressPos_;
    QPointF lastPos_;
    QString tileError_;
};

} // namespace lazycoder::pascal
