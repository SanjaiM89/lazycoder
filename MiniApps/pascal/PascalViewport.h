#pragma once

#include "PascalDocument.h"

#include <QPainterPath>
#include <QPointF>
#include <QString>
#include <QVector>
#include <QWidget>

class QPainter;

namespace lazycoder::pascal {

class OpenMapClient;
class PascalViewport : public QWidget {
    Q_OBJECT
public:
    explicit PascalViewport(PascalDocument* document, QWidget* parent = nullptr);

    void setDocument(PascalDocument* document);
    PascalDocument* document() const { return doc_; }

    void setTool(const QString& tool);
    QString tool() const { return tool_; }
    void setViewMode(const QString& mode);
    QString viewMode() const { return viewMode_; }
    void setFurnitureItem(const QString& itemId);
    QString furnitureItem() const { return furnitureItem_; }
    void setPaintMaterial(const QString& materialId);
    QString paintMaterial() const { return paintMaterial_; }
    void setSnapEnabled(bool enabled);
    bool snapEnabled() const { return snapEnabled_; }
    void setGridVisible(bool visible);
    bool gridVisible() const { return gridVisible_; }
    void setAccentColor(const QColor& color);
    QColor accentColor() const { return accent_; }
    void setOpenMapClient(OpenMapClient* client);
    OpenMapClient* openMapClient() const { return mapClient_; }
    bool mapContextActive() const;

    void fitView();
    void resetView();
    void zoomIn();
    void zoomOut();
    void cancelInteraction();
    void deleteSelection();

    QPointF projectToScreen(double x, double y, double z) const;
    bool hitTest(const QPointF& screen, QString* nodeId) const;
    QPointF screenToPlan(const QPointF& screen) const;
    QPointF snapPlan(const QPointF& point) const;
    QString hintText() const;
    static QString toolDisplayName(const QString& tool);
    QString measurementText() const;
    double zoom2D() const { return scale2D_; }
    double cameraDistance() const { return camera_.distance; }
    QString hoveredNodeId() const { return hoveredNodeId_; }

    QSize sizeHint() const override { return QSize(900, 620); }

signals:
    void toolChanged(const QString& tool);
    void viewModeChanged(const QString& mode);
    void statusMessage(const QString& message);
    void cursorMoved(double x, double z);
    void selectionChanged(const QString& id);
    void nodeCreated(const QString& id);
    void measurementChanged(const QString& text);

protected:
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    void leaveEvent(QEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;

private:
    struct Camera {
        Vec3 target = Vec3(7.0, 1.3, 5.0);
        double yaw = -35.0;
        double pitch = 31.0;
        double distance = 27.0;
        double fov = 45.0;
        bool ortho = false;
    };

    struct HitRegion {
        QString nodeId;
        QPainterPath path;
    };

    bool is3D() const { return viewMode_ != QStringLiteral("2d"); }
    Vec3 cameraEye() const;
    void cameraBasis(Vec3& forward, Vec3& right, Vec3& up) const;
    bool project3D(const Vec3& point, QPointF* out, double* depth = nullptr) const;
    QPointF projectPlan(const QPointF& plan) const;
    void beginNodeDrag(const QString& id, const QPointF& planPoint);
    void updateNodeDrag(const QPointF& planPoint);
    void finishNodeDrag();
    void applyPaintAt(const QPointF& screen);
    void placeAt(const QPointF& planPoint);
    void addWallSegment(const QPointF& a, const QPointF& b);
    void addFenceSegment(const QPointF& a, const QPointF& b);
    void addRoomRect(const QPointF& a, const QPointF& b);
    void addSlabRect(const QPointF& a, const QPointF& b);
    void addRoofAt(const QPointF& planPoint);
    void addColumnAt(const QPointF& planPoint);
    void addStairAt(const QPointF& planPoint);
    void addTreeAt(const QPointF& planPoint);
    void addOpeningAt(const QPointF& screen, bool door);
    void addFurnitureAt(const QPointF& planPoint);
    QString nearestWallId(const QPointF& planPoint, QPointF* projection, double* distance) const;
    void deleteNodeAt(const QPointF& screen);
    void selectNodeAt(const QPointF& screen);
    QString nodeDisplayName(const PascalNode* node) const;
    void updateCursorForTool();
    void paintScene3D(QPainter& painter);
    void paintScene2D(QPainter& painter);
    void drawPill(QPainter& painter, const QPointF& center, const QString& title, const QString& subtitle, bool accent = false, bool compact = false);
    QRectF pillBounds(const QPointF& center, const QString& title, const QString& subtitle, bool compact = false) const;
    QPointF planToScreen3D(const QPointF& plan, double y) const;
    QPointF mapAnchorPlan(const PascalSceneData& scene) const;
    double mapGroundPlaneY(const PascalSceneData& scene) const;
    void drawMapContext2D(QPainter& painter, const PascalSceneData& scene);
    void drawMapContext3D(QPainter& painter, const PascalSceneData& scene);
    void drawMapBadge(QPainter& painter, const PascalSceneData& scene);

    PascalDocument* doc_ = nullptr;
    OpenMapClient* mapClient_ = nullptr;
    QString tool_ = QStringLiteral("select");
    QString viewMode_ = QStringLiteral("3d");
    QString furnitureItem_ = QStringLiteral("sofa");
    QString paintMaterial_ = QStringLiteral("plaster_white");
    bool snapEnabled_ = true;
    bool gridVisible_ = true;
    QColor accent_ = QColor(QStringLiteral("#8b5cf6"));

    Camera camera_;
    double scale2D_ = 24.0;
    QPointF target2D_ = QPointF(7.0, 5.0);

    bool mouseDown_ = false;
    bool orbiting_ = false;
    bool panning_ = false;
    bool draggingNode_ = false;
    bool nodeDragPushedUndo_ = false;
    bool spaceHeld_ = false;
    QPointF lastMouse_;
    QPointF pressScreen_;
    QPointF pressPlan_;
    QPointF currentPlan_;
    QPointF hoverPlan_;
    QPointF dragOffset_;
    QString dragNodeId_;
    PascalNode dragOriginal_;

    bool hasFirstPoint_ = false;
    QPointF firstPoint_;

    bool measureWaiting_ = false;
    bool hasMeasure_ = false;
    QPointF measureStart_;
    QPointF measureEnd_;

    QString hoveredNodeId_;
    QString lastStatus_;
    QVector<HitRegion> hitRegions_;
};

} // namespace lazycoder::pascal
