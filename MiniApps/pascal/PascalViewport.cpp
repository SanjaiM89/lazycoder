#include "PascalViewport.h"
#include "PascalOpenMap.h"
#include "PascalPlanGenerator.h"

#include <QFontMetricsF>
#include <QKeyEvent>
#include <QLinearGradient>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPathStroker>
#include <QPolygonF>
#include <QResizeEvent>
#include <QWheelEvent>
#include <QtMath>
#include <algorithm>
#include <cmath>

namespace lazycoder::pascal {

namespace {

const QColor kBgTop(QStringLiteral("#1d1f25"));
const QColor kBgBottom(QStringLiteral("#121317"));
const QColor kGridMinor(255, 255, 255, 16);
const QColor kGridMajor(255, 255, 255, 34);
const QColor kTextPrimary(QStringLiteral("#f4f4f5"));
const QColor kTextMuted(QStringLiteral("#a1a1aa"));

QColor shadeColor(const QColor& base, double factor, double alpha = 1.0)
{
    QColor c = base;
    c.setRedF(qBound(0.0, base.redF() * factor, 1.0));
    c.setGreenF(qBound(0.0, base.greenF() * factor, 1.0));
    c.setBlueF(qBound(0.0, base.blueF() * factor, 1.0));
    c.setAlphaF(qBound(0.0, alpha * base.alphaF(), 1.0));
    return c;
}

QColor withAlpha(const QColor& c, int alpha)
{
    QColor out = c;
    out.setAlpha(alpha);
    return out;
}

Vec3 rotateYVec(const Vec3& v, double degrees)
{
    const double r = degToRad(degrees);
    const double c = std::cos(r), s = std::sin(r);
    return Vec3(v.x * c + v.z * s, v.y, -v.x * s + v.z * c);
}

QPointF rotatedOffset(double ox, double oz, double degrees)
{
    const double r = degToRad(degrees);
    const double c = std::cos(r), s = std::sin(r);
    return QPointF(ox * c - oz * s, ox * s + oz * c);
}

double pointSegmentDistance(const QPointF& p, const QPointF& a, const QPointF& b, QPointF* projection = nullptr)
{
    const QPointF ab = b - a;
    const double len2 = ab.x() * ab.x() + ab.y() * ab.y();
    double t = len2 > 1e-9 ? ((p.x() - a.x()) * ab.x() + (p.y() - a.y()) * ab.y()) / len2 : 0.0;
    t = qBound(0.0, t, 1.0);
    const QPointF proj = a + ab * t;
    if (projection) *projection = proj;
    return std::hypot(p.x() - proj.x(), p.y() - proj.y());
}

QColor materialColor(const QString& material)
{
    return pascalMaterialColor(material);
}

} // namespace

PascalViewport::PascalViewport(PascalDocument* document, QWidget* parent)
    : QWidget(parent), doc_(document)
{
    setMouseTracking(true);
    setFocusPolicy(Qt::StrongFocus);
    setMinimumSize(320, 220);
    setAttribute(Qt::WA_OpaquePaintEvent, true);
    if (doc_) {
        connect(doc_, &PascalDocument::changed, this, qOverload<>(&QWidget::update));
        connect(doc_, &PascalDocument::selectionChanged, this, [this]() { update(); });
    }
}

void PascalViewport::setDocument(PascalDocument* document)
{
    if (doc_ == document) return;
    if (doc_) disconnect(doc_, nullptr, this, nullptr);
    doc_ = document;
    if (doc_) {
        connect(doc_, &PascalDocument::changed, this, qOverload<>(&QWidget::update));
        connect(doc_, &PascalDocument::selectionChanged, this, [this]() { update(); });
    }
    update();
}

void PascalViewport::setTool(const QString& tool)
{
    if (tool_ == tool) return;
    tool_ = tool;
    hasFirstPoint_ = false;
    if (tool_ != QStringLiteral("measure")) {
        measureWaiting_ = false;
    }
    draggingNode_ = false;
    updateCursorForTool();
    emit toolChanged(tool_);
    update();
}

void PascalViewport::setViewMode(const QString& mode)
{
    const QString normalized = (mode == QStringLiteral("2d") || mode == QStringLiteral("ortho")) ? mode : QStringLiteral("3d");
    if (viewMode_ == normalized) return;
    viewMode_ = normalized;
    camera_.ortho = (viewMode_ == QStringLiteral("ortho"));
    update();
    emit viewModeChanged(viewMode_);
}

void PascalViewport::setFurnitureItem(const QString& itemId)
{
    furnitureItem_ = itemId.isEmpty() ? QStringLiteral("sofa") : itemId;
    update();
}

void PascalViewport::setPaintMaterial(const QString& materialId)
{
    paintMaterial_ = materialId;
}

void PascalViewport::setSnapEnabled(bool enabled)
{
    snapEnabled_ = enabled;
    update();
}

void PascalViewport::setGridVisible(bool visible)
{
    gridVisible_ = visible;
    update();
}

void PascalViewport::setAccentColor(const QColor& color)
{
    accent_ = color;
    update();
}

void PascalViewport::setOpenMapClient(OpenMapClient* client)
{
    if (mapClient_ == client) return;
    if (mapClient_) disconnect(mapClient_, nullptr, this, nullptr);
    mapClient_ = client;
    if (mapClient_) {
        connect(mapClient_, &OpenMapClient::tileReady, this, [this](int, int, int) { update(); });
        connect(mapClient_, &OpenMapClient::tileFailed, this, [this](int, int, int, const QString&) { update(); });
    }
    update();
}

bool PascalViewport::mapContextActive() const
{
    return doc_ && mapClient_ && doc_->scene().location.valid && doc_->environment().showMapContext;
}

QPointF PascalViewport::mapAnchorPlan(const PascalSceneData& scene) const
{
    for (const PascalNode& n : scene.nodes) {
        if (n.type != PascalNodeType::Site || !n.visible || n.footprint.size() < 3) continue;
        double minX = 1e9, maxX = -1e9, minZ = 1e9, maxZ = -1e9;
        for (const QPointF& p : n.footprint) {
            minX = qMin(minX, p.x()); maxX = qMax(maxX, p.x());
            minZ = qMin(minZ, p.y()); maxZ = qMax(maxZ, p.y());
        }
        return QPointF((minX + maxX) / 2.0, (minZ + maxZ) / 2.0);
    }
    double minX = 1e9, maxX = -1e9, minZ = 1e9, maxZ = -1e9;
    bool any = false;
    for (const PascalNode& n : scene.nodes) {
        if (n.type == PascalNodeType::Site || !n.visible) continue;
        if (!n.footprint.isEmpty()) {
            for (const QPointF& p : n.footprint) {
                minX = qMin(minX, p.x()); maxX = qMax(maxX, p.x());
                minZ = qMin(minZ, p.y()); maxZ = qMax(maxZ, p.y());
                any = true;
            }
        } else if (n.type == PascalNodeType::Wall) {
            minX = qMin(minX, qMin(n.start.x(), n.end.x()));
            maxX = qMax(maxX, qMax(n.start.x(), n.end.x()));
            minZ = qMin(minZ, qMin(n.start.y(), n.end.y()));
            maxZ = qMax(maxZ, qMax(n.start.y(), n.end.y()));
            any = true;
        }
    }
    return any ? QPointF((minX + maxX) / 2.0, (minZ + maxZ) / 2.0) : QPointF(0.0, 0.0);
}

double PascalViewport::mapGroundPlaneY(const PascalSceneData& scene) const
{
    for (const PascalNode& n : scene.nodes) {
        if (n.type != PascalNodeType::Site || !n.visible || n.footprint.size() < 3) continue;
        double base = 0.0;
        for (const PascalLevel& l : scene.levels)
            if (l.id == n.levelId) { base = l.elevation; break; }
        return base + n.elevation + 0.012;
    }
    return 0.012;
}

Vec3 PascalViewport::cameraEye() const
{
    const double yawRad = degToRad(camera_.yaw);
    const double pitchRad = degToRad(camera_.pitch);
    const Vec3 dir(std::sin(yawRad) * std::cos(pitchRad), std::sin(pitchRad), std::cos(yawRad) * std::cos(pitchRad));
    return camera_.target + dir * camera_.distance;
}

void PascalViewport::cameraBasis(Vec3& forward, Vec3& right, Vec3& up) const
{
    const Vec3 eye = cameraEye();
    forward = (camera_.target - eye).normalized();
    right = forward.cross(Vec3(0.0, 1.0, 0.0)).normalized();
    if (right.length() < 1e-6) right = Vec3(1.0, 0.0, 0.0);
    up = right.cross(forward).normalized();
}

bool PascalViewport::project3D(const Vec3& point, QPointF* out, double* depth) const
{
    Vec3 forward, right, up;
    cameraBasis(forward, right, up);
    const Vec3 eye = cameraEye();
    const Vec3 v = point - eye;
    const double cx = v.dot(right);
    const double cy = v.dot(up);
    const double cz = v.dot(forward);
    if (depth) *depth = cz;
    const bool ortho = camera_.ortho || viewMode_ == QStringLiteral("ortho");
    if (!ortho && cz <= 0.05) return false;
    if (ortho) {
        const double focal = (height() / 2.0) / std::tan(degToRad(camera_.fov / 2.0));
        const double scale = focal / qMax(1.0, camera_.distance);
        if (out) *out = QPointF(width() / 2.0 + cx * scale, height() / 2.0 - cy * scale);
    } else {
        const double focal = (height() / 2.0) / std::tan(degToRad(camera_.fov / 2.0));
        const double z = qMax(0.05, cz);
        if (out) *out = QPointF(width() / 2.0 + cx * focal / z, height() / 2.0 - cy * focal / z);
    }
    return true;
}

QPointF PascalViewport::projectPlan(const QPointF& plan) const
{
    return QPointF(width() / 2.0 + (plan.x() - target2D_.x()) * scale2D_,
                   height() / 2.0 + (plan.y() - target2D_.y()) * scale2D_);
}

QPointF PascalViewport::projectToScreen(double x, double y, double z) const
{
    if (!is3D()) return projectPlan(QPointF(x, z));
    QPointF out;
    if (!project3D(Vec3(x, y, z), &out)) return QPointF(-99999, -99999);
    return out;
}

bool PascalViewport::hitTest(const QPointF& screen, QString* nodeId) const
{
    for (int i = hitRegions_.size() - 1; i >= 0; --i) {
        if (hitRegions_.at(i).path.contains(screen)) {
            if (nodeId) *nodeId = hitRegions_.at(i).nodeId;
            return true;
        }
    }
    return false;
}

QPointF PascalViewport::screenToPlan(const QPointF& screen) const
{
    if (!is3D()) {
        return QPointF(target2D_.x() + (screen.x() - width() / 2.0) / scale2D_,
                       target2D_.y() + (screen.y() - height() / 2.0) / scale2D_);
    }
    Vec3 forward, right, up;
    cameraBasis(forward, right, up);
    const Vec3 eye = cameraEye();
    const bool ortho = camera_.ortho || viewMode_ == QStringLiteral("ortho");
    const double focal = (height() / 2.0) / std::tan(degToRad(camera_.fov / 2.0));
    const double scale = focal / qMax(1.0, camera_.distance);
    double cx = 0.0, cy = 0.0;
    Vec3 rayDir;
    if (ortho) {
        cx = (screen.x() - width() / 2.0) / scale;
        cy = (height() / 2.0 - screen.y()) / scale;
        rayDir = forward;
    } else {
        cx = (screen.x() - width() / 2.0) / focal;
        cy = (height() / 2.0 - screen.y()) / focal;
        rayDir = (forward + right * cx + up * cy).normalized();
    }
    const Vec3 origin = ortho ? (eye + right * cx + up * cy) : eye;
    double planeY = 0.0;
    if (doc_) {
        const PascalLevel& l = doc_->activeLevel();
        planeY = l.elevation + 0.02;
    }
    if (std::abs(rayDir.y) < 1e-6) return QPointF(999999, 999999);
    const double t = (planeY - origin.y) / rayDir.y;
    if (t < 0.0) return QPointF(999999, 999999);
    const Vec3 hit = origin + rayDir * t;
    return QPointF(hit.x, hit.z);
}

QPointF PascalViewport::snapPlan(const QPointF& point) const
{
    if (!doc_ || !snapEnabled_) return point;
    const PascalEnvironment& env = doc_->environment();
    if (!env.snapToGrid) return point;
    const double step = qMax(0.05, env.snapSize);
    return QPointF(std::round(point.x() / step) * step, std::round(point.y() / step) * step);
}

void PascalViewport::fitView()
{
    if (!doc_) return;
    double minX = 1e9, maxX = -1e9, minZ = 1e9, maxZ = -1e9, maxH = 3.0;
    bool any = false;
    auto includePoint = [&](double x, double z) {
        minX = qMin(minX, x); maxX = qMax(maxX, x);
        minZ = qMin(minZ, z); maxZ = qMax(maxZ, z);
        any = true;
    };
    for (const PascalNode& n : doc_->nodes()) {
        if (n.type == PascalNodeType::Site) continue;
        if (!n.footprint.isEmpty()) {
            for (const QPointF& p : n.footprint) includePoint(p.x(), p.y());
        } else if (n.type == PascalNodeType::Wall) {
            includePoint(n.start.x(), n.start.y());
            includePoint(n.end.x(), n.end.y());
        } else if (n.type == PascalNodeType::Furniture || n.type == PascalNodeType::Tree
                   || n.type == PascalNodeType::Column || n.type == PascalNodeType::Door
                   || n.type == PascalNodeType::Window) {
            includePoint(n.position.x - n.width / 2.0, n.position.z - n.depth / 2.0);
            includePoint(n.position.x + n.width / 2.0, n.position.z + n.depth / 2.0);
        }
        if (n.type == PascalNodeType::Wall || n.type == PascalNodeType::Room || n.type == PascalNodeType::Roof)
            maxH = qMax(maxH, n.height + n.elevation);
    }
    if (!any) {
        minX = -6.0; maxX = 6.0; minZ = -4.0; maxZ = 4.0;
    }
    if (mapContextActive()) {
        const QPointF anchor = mapAnchorPlan(doc_->scene());
        const double halfW = 55.0;
        const double halfD = 45.0;
        includePoint(anchor.x() - halfW, anchor.y() - halfD);
        includePoint(anchor.x() + halfW, anchor.y() + halfD);
    }
    const double W = qMax(2.0, maxX - minX);
    const double D = qMax(2.0, maxZ - minZ);
    const double cx = (minX + maxX) / 2.0;
    const double cz = (minZ + maxZ) / 2.0;

    target2D_ = QPointF(cx, cz);
    const double availW = qMax(100.0, width() - 80.0);
    const double availH = qMax(100.0, height() - 80.0);
    scale2D_ = qBound(3.0, qMin(availW / (W + 4.0), availH / (D + 4.0)), 260.0);

    camera_.target = Vec3(cx, qMin(1.8, maxH * 0.35), cz);
    camera_.yaw = -35.0;
    camera_.pitch = 31.0;
    const double radius = std::sqrt(W * W + D * D + maxH * maxH) * 0.5 + 2.5;
    const double maxDistance = mapContextActive() ? 280.0 : 160.0;
    camera_.distance = qBound(5.0, radius / std::sin(degToRad(camera_.fov / 2.0)) * 1.02, maxDistance);
    update();
}

void PascalViewport::resetView()
{
    fitView();
}

void PascalViewport::zoomIn()
{
    if (is3D()) camera_.distance = qBound(2.0, camera_.distance * 0.85, 200.0);
    else scale2D_ = qBound(2.0, scale2D_ * 1.15, 400.0);
    update();
}

void PascalViewport::zoomOut()
{
    if (is3D()) camera_.distance = qBound(2.0, camera_.distance * 1.18, 200.0);
    else scale2D_ = qBound(2.0, scale2D_ / 1.15, 400.0);
    update();
}

void PascalViewport::cancelInteraction()
{
    hasFirstPoint_ = false;
    mouseDown_ = false;
    draggingNode_ = false;
    nodeDragPushedUndo_ = false;
    measureWaiting_ = false;
    hasMeasure_ = false;
    update();
    emit measurementChanged(QString());
}

void PascalViewport::deleteSelection()
{
    if (!doc_) return;
    const QString id = doc_->selectedId();
    if (id.isEmpty()) return;
    const PascalNode* n = doc_->node(id);
    if (!n) return;
    if (n->locked) {
        emit statusMessage(QStringLiteral("%1 is locked").arg(n->name));
        return;
    }
    const QString name = n->name;
    if (doc_->removeNode(id))
        emit statusMessage(QStringLiteral("Deleted %1").arg(name));
}

QString PascalViewport::nodeDisplayName(const PascalNode* node) const
{
    if (!node) return QString();
    if (!node->name.isEmpty()) return node->name;
    return pascalNodeTypeName(node->type);
}

QString PascalViewport::toolDisplayName(const QString& tool)
{
    if (tool == QStringLiteral("select")) return QStringLiteral("Select");
    if (tool == QStringLiteral("delete")) return QStringLiteral("Delete");
    if (tool == QStringLiteral("measure")) return QStringLiteral("Measure");
    if (tool == QStringLiteral("paint")) return QStringLiteral("Paint");
    if (tool == QStringLiteral("orbit")) return QStringLiteral("Orbit");
    if (tool == QStringLiteral("pan")) return QStringLiteral("Pan");
    if (tool == QStringLiteral("wall")) return QStringLiteral("Wall");
    if (tool == QStringLiteral("room")) return QStringLiteral("Room");
    if (tool == QStringLiteral("slab")) return QStringLiteral("Slab");
    if (tool == QStringLiteral("roof")) return QStringLiteral("Roof");
    if (tool == QStringLiteral("door")) return QStringLiteral("Door");
    if (tool == QStringLiteral("window")) return QStringLiteral("Window");
    if (tool == QStringLiteral("column")) return QStringLiteral("Column");
    if (tool == QStringLiteral("stair")) return QStringLiteral("Stair");
    if (tool == QStringLiteral("furniture")) return QStringLiteral("Furniture");
    if (tool == QStringLiteral("tree")) return QStringLiteral("Tree");
    if (tool == QStringLiteral("fence")) return QStringLiteral("Fence");
    if (tool == QStringLiteral("site")) return QStringLiteral("Site");
    return tool;
}

QString PascalViewport::hintText() const
{
    if (tool_ == QStringLiteral("wall")) return hasFirstPoint_ ? QStringLiteral("Click to finish the wall · Esc to cancel") : QStringLiteral("Click to start a wall");
    if (tool_ == QStringLiteral("fence")) return hasFirstPoint_ ? QStringLiteral("Click to finish the fence · Esc to cancel") : QStringLiteral("Click to start a fence segment");
    if (tool_ == QStringLiteral("room")) return QStringLiteral("Click and drag to draw a room");
    if (tool_ == QStringLiteral("slab")) return QStringLiteral("Click and drag to draw a slab");
    if (tool_ == QStringLiteral("roof")) return QStringLiteral("Click to place a roof over the building");
    if (tool_ == QStringLiteral("door")) return QStringLiteral("Click on a wall to insert a door");
    if (tool_ == QStringLiteral("window")) return QStringLiteral("Click on a wall to insert a window");
    if (tool_ == QStringLiteral("column")) return QStringLiteral("Click to place a column");
    if (tool_ == QStringLiteral("stair")) return QStringLiteral("Click to place a staircase");
    if (tool_ == QStringLiteral("furniture")) {
        const PascalCatalogItem* item = pascalCatalogItem(furnitureItem_);
        return QStringLiteral("Click to place %1 · Right-drag to orbit").arg(item ? item->name : furnitureItem_);
    }
    if (tool_ == QStringLiteral("tree")) return QStringLiteral("Click to plant a tree");
    if (tool_ == QStringLiteral("measure")) return measureWaiting_ ? QStringLiteral("Click a second point to measure · Esc to cancel") : QStringLiteral("Click two points to measure distance");
    if (tool_ == QStringLiteral("paint")) return QStringLiteral("Click an element to apply the selected material");
    if (tool_ == QStringLiteral("delete")) return QStringLiteral("Click an element to delete it");
    if (tool_ == QStringLiteral("orbit")) return QStringLiteral("Drag to orbit the camera · Right-drag also orbits");
    if (tool_ == QStringLiteral("pan")) return QStringLiteral("Drag to pan the view");
    if (viewMode_ == QStringLiteral("2d")) return QStringLiteral("Drag to select or move · Right-drag to pan · Wheel to zoom");
    return QStringLiteral("Click to select · Drag to move · Right-drag to orbit · Wheel to zoom");
}

QString PascalViewport::measurementText() const
{
    if (!hasMeasure_ && !measureWaiting_) return QString();
    QPointF end = measureWaiting_ ? hoverPlan_ : measureEnd_;
    if (!measureWaiting_ && !hasMeasure_) return QString();
    const double dist = std::hypot(end.x() - measureStart_.x(), end.y() - measureStart_.y());
    return QStringLiteral("%1 m").arg(dist, 0, 'f', 2);
}

void PascalViewport::updateCursorForTool()
{
    if (tool_ == QStringLiteral("orbit") || tool_ == QStringLiteral("pan") || spaceHeld_)
        setCursor(Qt::OpenHandCursor);
    else if (tool_ == QStringLiteral("select"))
        setCursor(Qt::ArrowCursor);
    else if (tool_ == QStringLiteral("delete"))
        setCursor(Qt::ForbiddenCursor);
    else
        setCursor(Qt::CrossCursor);
}

QString PascalViewport::nearestWallId(const QPointF& planPoint, QPointF* projection, double* distance) const
{
    if (!doc_) return QString();
    QString bestId;
    double bestDist = 1e9;
    QPointF bestProj;
    const QString levelId = doc_->activeLevelId();
    for (const PascalNode& n : doc_->nodes()) {
        if (n.type != PascalNodeType::Wall || n.levelId != levelId || !n.visible) continue;
        QPointF proj;
        const double d = pointSegmentDistance(planPoint, n.start, n.end, &proj);
        if (d < bestDist) { bestDist = d; bestId = n.id; bestProj = proj; }
    }
    if (projection) *projection = bestProj;
    if (distance) *distance = bestDist;
    return bestId;
}

void PascalViewport::addWallSegment(const QPointF& a, const QPointF& b)
{
    if (!doc_) return;
    if (std::hypot(b.x() - a.x(), b.y() - a.y()) < 0.15) return;
    PascalNode wall;
    wall.type = PascalNodeType::Wall;
    wall.levelId = doc_->activeLevelId();
    wall.name = QStringLiteral("Wall");
    wall.start = a;
    wall.end = b;
    wall.position = Vec3((a.x() + b.x()) / 2.0, 0.0, (a.y() + b.y()) / 2.0);
    wall.height = doc_->activeLevel().height;
    wall.thickness = 0.18;
    wall.material = QStringLiteral("plaster_white");
    for (const PascalNode& n : doc_->nodes())
        if (n.type == PascalNodeType::Wall) { wall.material = n.material; break; }
    wall.wallType = QStringLiteral("interior");
    const QString id = doc_->addNode(wall);
    emit nodeCreated(id);
    emit statusMessage(QStringLiteral("Added wall (%1 m)").arg(std::hypot(b.x() - a.x(), b.y() - a.y()), 0, 'f', 2));
}

void PascalViewport::addFenceSegment(const QPointF& a, const QPointF& b)
{
    if (!doc_) return;
    if (std::hypot(b.x() - a.x(), b.y() - a.y()) < 0.15) return;
    PascalNode fence;
    fence.type = PascalNodeType::Fence;
    fence.levelId = doc_->activeLevelId();
    fence.name = QStringLiteral("Fence");
    fence.start = a;
    fence.end = b;
    fence.position = Vec3((a.x() + b.x()) / 2.0, 0.0, (a.y() + b.y()) / 2.0);
    fence.height = 1.1;
    fence.thickness = 0.08;
    fence.material = QStringLiteral("charcoal");
    const QString id = doc_->addNode(fence);
    emit nodeCreated(id);
    emit statusMessage(QStringLiteral("Added fence segment"));
}

void PascalViewport::addRoomRect(const QPointF& a, const QPointF& b)
{
    if (!doc_) return;
    const double x1 = qMin(a.x(), b.x()), x2 = qMax(a.x(), b.x());
    const double z1 = qMin(a.y(), b.y()), z2 = qMax(a.y(), b.y());
    if (x2 - x1 < 0.3 || z2 - z1 < 0.3) return;
    int count = 0;
    for (const PascalNode& n : doc_->nodes())
        if (n.type == PascalNodeType::Room) ++count;
    PascalNode room;
    room.type = PascalNodeType::Room;
    room.levelId = doc_->activeLevelId();
    room.name = QStringLiteral("Room %1").arg(count + 1);
    room.roomType = QStringLiteral("room");
    room.position = Vec3((x1 + x2) / 2.0, 0.0, (z1 + z2) / 2.0);
    room.width = x2 - x1;
    room.depth = z2 - z1;
    room.height = doc_->activeLevel().height;
    room.area = room.width * room.depth;
    room.material = QStringLiteral("oak_wood");
    room.footprint = {QPointF(x1, z1), QPointF(x2, z1), QPointF(x2, z2), QPointF(x1, z2)};
    const QString id = doc_->addNode(room);
    doc_->selectNode(id);
    emit nodeCreated(id);
    emit statusMessage(QStringLiteral("Added %1 (%2 m²)").arg(room.name).arg(room.area, 0, 'f', 1));
}

void PascalViewport::addSlabRect(const QPointF& a, const QPointF& b)
{
    if (!doc_) return;
    const double x1 = qMin(a.x(), b.x()), x2 = qMax(a.x(), b.x());
    const double z1 = qMin(a.y(), b.y()), z2 = qMax(a.y(), b.y());
    if (x2 - x1 < 0.3 || z2 - z1 < 0.3) return;
    PascalNode slab;
    slab.type = PascalNodeType::Slab;
    slab.levelId = doc_->activeLevelId();
    slab.name = QStringLiteral("Slab");
    slab.position = Vec3((x1 + x2) / 2.0, 0.0, (z1 + z2) / 2.0);
    slab.width = x2 - x1;
    slab.depth = z2 - z1;
    slab.height = 0.18;
    slab.thickness = 0.18;
    slab.material = QStringLiteral("concrete");
    slab.footprint = {QPointF(x1, z1), QPointF(x2, z1), QPointF(x2, z2), QPointF(x1, z2)};
    const QString id = doc_->addNode(slab);
    doc_->selectNode(id);
    emit nodeCreated(id);
    emit statusMessage(QStringLiteral("Added slab"));
}

void PascalViewport::addRoofAt(const QPointF& planPoint)
{
    Q_UNUSED(planPoint);
    if (!doc_) return;
    double minX = 1e9, maxX = -1e9, minZ = 1e9, maxZ = -1e9;
    bool any = false;
    const QString levelId = doc_->activeLevelId();
    for (const PascalNode& n : doc_->nodes()) {
        if (n.type != PascalNodeType::Room || n.levelId != levelId) continue;
        for (const QPointF& p : n.footprint) {
            minX = qMin(minX, p.x()); maxX = qMax(maxX, p.x());
            minZ = qMin(minZ, p.y()); maxZ = qMax(maxZ, p.y());
            any = true;
        }
    }
    if (!any) {
        minX = 0; maxX = 8; minZ = 0; maxZ = 6;
    }
    const double W = maxX - minX, D = maxZ - minZ;
    PascalNode roof;
    roof.type = PascalNodeType::Roof;
    roof.levelId = levelId;
    roof.name = QStringLiteral("Roof");
    roof.roofType = QStringLiteral("gable");
    roof.pitch = 30.0;
    roof.overhang = 0.45;
    roof.elevation = doc_->activeLevel().height;
    roof.position = Vec3((minX + maxX) / 2.0, 0.0, (minZ + maxZ) / 2.0);
    roof.width = W + 0.9;
    roof.depth = D + 0.9;
    roof.height = (D / 2.0 + roof.overhang) * std::tan(degToRad(roof.pitch)) * 0.85;
    roof.material = QStringLiteral("roof_slate");
    roof.footprint = {QPointF(minX - 0.45, minZ - 0.45), QPointF(maxX + 0.45, minZ - 0.45),
                      QPointF(maxX + 0.45, maxZ + 0.45), QPointF(minX - 0.45, maxZ + 0.45)};
    const QString id = doc_->addNode(roof);
    doc_->selectNode(id);
    emit nodeCreated(id);
    emit statusMessage(QStringLiteral("Added roof"));
}

void PascalViewport::addColumnAt(const QPointF& planPoint)
{
    if (!doc_) return;
    PascalNode col;
    col.type = PascalNodeType::Column;
    col.levelId = doc_->activeLevelId();
    col.name = QStringLiteral("Column");
    col.position = Vec3(planPoint.x(), 0.0, planPoint.y());
    col.width = 0.32;
    col.depth = 0.32;
    col.height = doc_->activeLevel().height;
    col.material = QStringLiteral("plaster_white");
    const QString id = doc_->addNode(col);
    doc_->selectNode(id);
    emit nodeCreated(id);
    emit statusMessage(QStringLiteral("Added column"));
}

void PascalViewport::addStairAt(const QPointF& planPoint)
{
    if (!doc_) return;
    PascalNode stair;
    stair.type = PascalNodeType::Stair;
    stair.levelId = doc_->activeLevelId();
    stair.name = QStringLiteral("Staircase");
    stair.position = Vec3(planPoint.x(), 0.0, planPoint.y());
    stair.width = 1.1;
    stair.depth = 3.2;
    stair.height = doc_->activeLevel().height;
    stair.segments = 16;
    stair.material = QStringLiteral("oak_wood");
    const QString id = doc_->addNode(stair);
    doc_->selectNode(id);
    emit nodeCreated(id);
    emit statusMessage(QStringLiteral("Added staircase"));
}

void PascalViewport::addTreeAt(const QPointF& planPoint)
{
    if (!doc_) return;
    PascalNode tree;
    tree.type = PascalNodeType::Tree;
    tree.levelId = doc_->activeLevelId();
    tree.name = QStringLiteral("Tree");
    tree.position = Vec3(planPoint.x(), 0.0, planPoint.y());
    tree.width = 2.0;
    tree.depth = 2.0;
    tree.height = 3.6;
    tree.segments = 9;
    tree.material = QStringLiteral("grass");
    const QString id = doc_->addNode(tree);
    doc_->selectNode(id);
    emit nodeCreated(id);
    emit statusMessage(QStringLiteral("Added tree"));
}

void PascalViewport::addOpeningAt(const QPointF& screen, bool door)
{
    if (!doc_) return;
    const QPointF plan = snapPlan(screenToPlan(screen));
    QPointF proj;
    double dist = 0.0;
    const QString wallId = nearestWallId(plan, &proj, &dist);
    const double threshold = is3D() ? 1.4 : qMax(0.8, 10.0 / scale2D_);
    if (wallId.isEmpty() || dist > threshold) {
        emit statusMessage(QStringLiteral("Click closer to a wall to place a %1").arg(door ? QStringLiteral("door") : QStringLiteral("window")));
        return;
    }
    const PascalNode* wall = doc_->node(wallId);
    if (!wall) return;
    const QPointF a = wall->start, b = wall->end;
    const QPointF ab = b - a;
    const double len = std::hypot(ab.x(), ab.y());
    if (len < 0.4) return;
    const QPointF u = ab / len;
    double t = (proj.x() - a.x()) * u.x() + (proj.y() - a.y()) * u.y();
    t = qBound(0.25, t, qMax(0.25, len - 0.25));
    const QPointF pos = a + u * t;
    const double angle = radToDeg(std::atan2(ab.y(), ab.x()));
    PascalNode opening;
    opening.type = door ? PascalNodeType::Door : PascalNodeType::Window;
    opening.levelId = wall->levelId;
    opening.name = door ? QStringLiteral("Door") : QStringLiteral("Window");
    opening.position = Vec3(pos.x(), 0.0, pos.y());
    opening.rotation = angle;
    opening.width = door ? 0.9 : 1.4;
    opening.depth = 0.14;
    opening.height = door ? 2.1 : 1.4;
    opening.sill = door ? 0.0 : 0.9;
    opening.material = door ? QStringLiteral("oak_wood") : QStringLiteral("glass");
    opening.wallType = wall->wallType;
    opening.extra[QStringLiteral("wallId")] = wallId;
    const QString id = doc_->addNode(opening);
    doc_->selectNode(id);
    emit nodeCreated(id);
    emit statusMessage(door ? QStringLiteral("Added door") : QStringLiteral("Added window"));
}

void PascalViewport::addFurnitureAt(const QPointF& planPoint)
{
    if (!doc_) return;
    const PascalCatalogItem* item = pascalCatalogItem(furnitureItem_);
    PascalNode node;
    node.type = PascalNodeType::Furniture;
    node.levelId = doc_->activeLevelId();
    node.name = item ? item->name : QStringLiteral("Furniture");
    node.itemType = furnitureItem_;
    node.category = item ? item->category : QStringLiteral("Decor");
    node.position = Vec3(planPoint.x(), 0.0, planPoint.y());
    node.width = item ? item->width : 1.0;
    node.depth = item ? item->depth : 1.0;
    node.height = item ? item->height : 1.0;
    node.material = item ? item->material : QStringLiteral("oak_wood");
    const QString id = doc_->addNode(node);
    doc_->selectNode(id);
    emit nodeCreated(id);
    emit statusMessage(QStringLiteral("Placed %1").arg(node.name));
}

void PascalViewport::applyPaintAt(const QPointF& screen)
{
    if (!doc_) return;
    QString id;
    if (!hitTest(screen, &id)) {
        emit statusMessage(QStringLiteral("Click an element to paint"));
        return;
    }
    const PascalNode* node = doc_->node(id);
    if (!node || node->locked) return;
    if (node->type == PascalNodeType::Site || node->type == PascalNodeType::Tree) {
        emit statusMessage(QStringLiteral("This element cannot be painted"));
        return;
    }
    PascalNode copy = *node;
    copy.material = paintMaterial_;
    if (doc_->updateNode(copy)) {
        const PascalMaterial mat = pascalMaterial(paintMaterial_);
        emit statusMessage(QStringLiteral("Painted %1 with %2").arg(copy.name, mat.name));
    }
}

void PascalViewport::placeAt(const QPointF& planPoint)
{
    if (tool_ == QStringLiteral("wall")) addWallSegment(planPoint, planPoint);
    else if (tool_ == QStringLiteral("fence")) addFenceSegment(planPoint, planPoint);
    else if (tool_ == QStringLiteral("column")) addColumnAt(planPoint);
    else if (tool_ == QStringLiteral("stair")) addStairAt(planPoint);
    else if (tool_ == QStringLiteral("tree")) addTreeAt(planPoint);
    else if (tool_ == QStringLiteral("furniture")) addFurnitureAt(planPoint);
    else if (tool_ == QStringLiteral("roof")) addRoofAt(planPoint);
}

void PascalViewport::beginNodeDrag(const QString& id, const QPointF& planPoint)
{
    if (!doc_) return;
    const PascalNode* node = doc_->node(id);
    if (!node || node->locked) return;
    draggingNode_ = true;
    dragNodeId_ = id;
    dragOriginal_ = *node;
    QPointF origin(node->position.x, node->position.z);
    if (node->type == PascalNodeType::Wall) {
        dragOffset_ = planPoint - node->start;
    } else if (!node->footprint.isEmpty()) {
        dragOffset_ = planPoint - node->footprint.first();
    } else {
        dragOffset_ = planPoint - origin;
    }
    nodeDragPushedUndo_ = false;
}

void PascalViewport::updateNodeDrag(const QPointF& planPoint)
{
    if (!doc_ || !draggingNode_ || dragNodeId_.isEmpty()) return;
    PascalNode* current = doc_->node(dragNodeId_);
    if (!current) return;
    if (!nodeDragPushedUndo_) {
        doc_->pushUndo();
        nodeDragPushedUndo_ = true;
    }
    const QPointF rawDelta = planPoint - dragOffset_ - QPointF(dragOriginal_.position.x, dragOriginal_.position.z);
    const QPointF targetOrigin = snapPlan(planPoint - dragOffset_);
    const QPointF originNow(dragOriginal_.position.x, dragOriginal_.position.z);
    const QPointF delta = targetOrigin - (dragOriginal_.type == PascalNodeType::Wall
                                              ? dragOriginal_.start
                                              : (!dragOriginal_.footprint.isEmpty() ? dragOriginal_.footprint.first() : originNow));
    Q_UNUSED(rawDelta);
    PascalNode copy = dragOriginal_;
    copy.position.x += delta.x();
    copy.position.z += delta.y();
    copy.start += delta;
    copy.end += delta;
    for (QPointF& p : copy.footprint) p += delta;
    if (doc_->updateNode(copy, false)) {
        update();
        emit cursorMoved(copy.position.x, copy.position.z);
    }
}

void PascalViewport::finishNodeDrag()
{
    if (!draggingNode_) return;
    draggingNode_ = false;
    if (nodeDragPushedUndo_ && doc_) {
        doc_->setScene(doc_->scene(), false);
    }
    nodeDragPushedUndo_ = false;
    dragNodeId_.clear();
}

void PascalViewport::selectNodeAt(const QPointF& screen)
{
    if (!doc_) return;
    QString id;
    if (hitTest(screen, &id)) {
        doc_->selectNode(id);
        emit selectionChanged(id);
        const PascalNode* n = doc_->node(id);
        if (n) emit statusMessage(QStringLiteral("Selected %1").arg(nodeDisplayName(n)));
    } else {
        doc_->clearSelection();
        emit selectionChanged(QString());
    }
}

void PascalViewport::deleteNodeAt(const QPointF& screen)
{
    if (!doc_) return;
    QString id;
    if (!hitTest(screen, &id)) return;
    const PascalNode* n = doc_->node(id);
    if (!n) return;
    if (n->locked) { emit statusMessage(QStringLiteral("%1 is locked").arg(n->name)); return; }
    const QString name = n->name;
    if (doc_->removeNode(id)) emit statusMessage(QStringLiteral("Deleted %1").arg(name));
}

void PascalViewport::mousePressEvent(QMouseEvent* event)
{
    setFocus();
    if (!doc_) return;
    const QPointF pos = event->position();
    lastMouse_ = pos;
    pressScreen_ = pos;
    const QPointF planRaw = screenToPlan(pos);
    const QPointF plan = snapPlan(planRaw);
    pressPlan_ = plan;
    currentPlan_ = plan;

    if (event->button() == Qt::RightButton || event->button() == Qt::MiddleButton
        || (event->button() == Qt::LeftButton && (tool_ == QStringLiteral("orbit") || tool_ == QStringLiteral("pan") || spaceHeld_))) {
        mouseDown_ = true;
        if (tool_ == QStringLiteral("pan") || (viewMode_ == QStringLiteral("2d") && event->button() == Qt::RightButton && tool_ != QStringLiteral("orbit"))) {
            panning_ = true;
            setCursor(Qt::ClosedHandCursor);
        } else if (event->button() == Qt::MiddleButton || event->button() == Qt::RightButton) {
            if (viewMode_ == QStringLiteral("2d")) { panning_ = true; setCursor(Qt::ClosedHandCursor); }
            else { orbiting_ = true; setCursor(Qt::ClosedHandCursor); }
        } else if (tool_ == QStringLiteral("pan")) {
            panning_ = true;
        } else {
            orbiting_ = true;
            setCursor(Qt::ClosedHandCursor);
        }
        return;
    }

    if (event->button() != Qt::LeftButton) return;

    if (tool_ == QStringLiteral("select")) {
        QString id;
        if (hitTest(pos, &id)) {
            doc_->selectNode(id);
            emit selectionChanged(id);
            beginNodeDrag(id, plan);
            mouseDown_ = true;
            pressScreen_ = pos;
        } else {
            doc_->clearSelection();
            emit selectionChanged(QString());
        }
        return;
    }
    if (tool_ == QStringLiteral("delete")) { deleteNodeAt(pos); return; }
    if (tool_ == QStringLiteral("paint")) { applyPaintAt(pos); return; }
    if (tool_ == QStringLiteral("measure")) {
        if (!measureWaiting_) {
            measureStart_ = plan;
            measureEnd_ = plan;
            measureWaiting_ = true;
            hasMeasure_ = false;
        } else {
            measureEnd_ = plan;
            measureWaiting_ = false;
            hasMeasure_ = true;
            emit measurementChanged(measurementText());
            emit statusMessage(QStringLiteral("Distance: %1").arg(measurementText()));
        }
        update();
        return;
    }
    if (tool_ == QStringLiteral("door") || tool_ == QStringLiteral("window")) {
        addOpeningAt(pos, tool_ == QStringLiteral("door"));
        return;
    }
    if (tool_ == QStringLiteral("wall") || tool_ == QStringLiteral("fence")) {
        if (!hasFirstPoint_) {
            firstPoint_ = plan;
            hasFirstPoint_ = true;
            update();
        } else {
            if (tool_ == QStringLiteral("wall")) addWallSegment(firstPoint_, plan);
            else addFenceSegment(firstPoint_, plan);
            hasFirstPoint_ = false;
            update();
        }
        return;
    }
    if (tool_ == QStringLiteral("room") || tool_ == QStringLiteral("slab")) {
        mouseDown_ = true;
        pressPlan_ = plan;
        currentPlan_ = plan;
        return;
    }
    if (tool_ == QStringLiteral("column") || tool_ == QStringLiteral("stair") || tool_ == QStringLiteral("tree")
        || tool_ == QStringLiteral("furniture") || tool_ == QStringLiteral("roof")) {
        if (tool_ == QStringLiteral("roof")) addRoofAt(plan);
        else placeAt(plan);
        return;
    }
}

void PascalViewport::mouseMoveEvent(QMouseEvent* event)
{
    if (!doc_) return;
    const QPointF pos = event->position();
    const QPointF delta = pos - lastMouse_;
    lastMouse_ = pos;
    const QPointF planRaw = screenToPlan(pos);
    const QPointF plan = snapPlan(planRaw);
    currentPlan_ = plan;
    hoverPlan_ = plan;
    if (std::isfinite(plan.x()) && std::abs(plan.x()) < 10000 && std::isfinite(plan.y()) && std::abs(plan.y()) < 10000)
        emit cursorMoved(plan.x(), plan.y());

    if (orbiting_ || (mouseDown_ && event->buttons() & (Qt::RightButton | Qt::MiddleButton) && tool_ != QStringLiteral("pan") && viewMode_ != QStringLiteral("2d"))) {
        camera_.yaw -= delta.x() * 0.35;
        camera_.pitch = qBound(6.0, camera_.pitch + delta.y() * 0.28, 86.0);
        update();
        return;
    }
    if (panning_ || (mouseDown_ && event->buttons() & Qt::MiddleButton)) {
        if (is3D()) {
            Vec3 forward, right, up;
            cameraBasis(forward, right, up);
            const double focal = (height() / 2.0) / std::tan(degToRad(camera_.fov / 2.0));
            const double wpp = (camera_.ortho ? camera_.distance / focal : camera_.distance / focal) * 1.15;
            camera_.target = camera_.target - right * (delta.x() * wpp) + up * (delta.y() * wpp);
        } else {
            target2D_ = QPointF(target2D_.x() - delta.x() / scale2D_, target2D_.y() - delta.y() / scale2D_);
        }
        update();
        return;
    }
    if (draggingNode_ && (event->buttons() & Qt::LeftButton)) {
        updateNodeDrag(plan);
        return;
    }
    if (mouseDown_ && (tool_ == QStringLiteral("room") || tool_ == QStringLiteral("slab")) && (event->buttons() & Qt::LeftButton)) {
        currentPlan_ = plan;
        update();
        return;
    }
    if (tool_ == QStringLiteral("measure") && measureWaiting_) {
        update();
    }
    if (tool_ == QStringLiteral("select") && !(event->buttons() & Qt::LeftButton)) {
        QString id;
        const QString hover = hitTest(pos, &id) ? id : QString();
        if (hover != hoveredNodeId_) {
            hoveredNodeId_ = hover;
            update();
        }
    }
    if (hasFirstPoint_ || tool_ == QStringLiteral("room") || tool_ == QStringLiteral("slab")
        || tool_ == QStringLiteral("furniture") || tool_ == QStringLiteral("column")
        || tool_ == QStringLiteral("tree") || tool_ == QStringLiteral("stair")) {
        update();
    }
}

void PascalViewport::mouseReleaseEvent(QMouseEvent* event)
{
    Q_UNUSED(event);
    if (draggingNode_) {
        finishNodeDrag();
        mouseDown_ = false;
        return;
    }
    if (mouseDown_ && (tool_ == QStringLiteral("room") || tool_ == QStringLiteral("slab"))) {
        const QPointF a = snapPlan(pressPlan_);
        const QPointF b = snapPlan(currentPlan_);
        if (tool_ == QStringLiteral("room")) addRoomRect(a, b);
        else addSlabRect(a, b);
        mouseDown_ = false;
        update();
        return;
    }
    if (orbiting_ || panning_ || mouseDown_) {
        orbiting_ = false;
        panning_ = false;
        mouseDown_ = false;
        updateCursorForTool();
        update();
    }
}

void PascalViewport::mouseDoubleClickEvent(QMouseEvent* event)
{
    if (!doc_) return;
    if (event->button() == Qt::LeftButton && tool_ == QStringLiteral("select")) {
        QString id;
        if (hitTest(event->position(), &id)) {
            const PascalNode* n = doc_->node(id);
            if (n && n->type == PascalNodeType::Wall) {
                hasFirstPoint_ = true;
                firstPoint_ = n->end;
                setTool(QStringLiteral("wall"));
            }
        }
    }
}

void PascalViewport::wheelEvent(QWheelEvent* event)
{
    if (!doc_) return;
    const double steps = event->angleDelta().y() / 120.0;
    if (std::abs(steps) < 1e-4) return;
    if (is3D()) {
        camera_.distance = qBound(1.8, camera_.distance * std::pow(0.86, steps), 220.0);
    } else {
        const QPointF pos = event->position();
        const QPointF before = screenToPlan(pos);
        const double factor = std::pow(1.15, steps);
        scale2D_ = qBound(2.0, scale2D_ * factor, 420.0);
        const QPointF after = screenToPlan(pos);
        target2D_ += before - after;
    }
    update();
    event->accept();
}

void PascalViewport::keyPressEvent(QKeyEvent* event)
{
    if (!doc_) { QWidget::keyPressEvent(event); return; }
    if (event->key() == Qt::Key_Delete || event->key() == Qt::Key_Backspace) {
        deleteSelection();
        return;
    }
    if (event->key() == Qt::Key_Escape) {
        if (hasFirstPoint_ || mouseDown_ || measureWaiting_ || measureStart_ != measureEnd_) {
            cancelInteraction();
            if (tool_ == QStringLiteral("wall") || tool_ == QStringLiteral("fence")) setTool(QStringLiteral("select"));
        } else {
            doc_->clearSelection();
        }
        return;
    }
    if (event->key() == Qt::Key_Space) {
        spaceHeld_ = true;
        updateCursorForTool();
        return;
    }
    if (event->key() == Qt::Key_R && !(event->modifiers() & Qt::ControlModifier)) {
        fitView();
        return;
    }
    if (event->key() == Qt::Key_1) { setViewMode(QStringLiteral("3d")); return; }
    if (event->key() == Qt::Key_2) { setViewMode(QStringLiteral("2d")); return; }
    if (event->key() == Qt::Key_3) { setViewMode(QStringLiteral("ortho")); return; }
    if (event->key() == Qt::Key_F) { fitView(); return; }
    QWidget::keyPressEvent(event);
}

void PascalViewport::leaveEvent(QEvent* event)
{
    Q_UNUSED(event);
    if (!hoveredNodeId_.isEmpty()) {
        hoveredNodeId_.clear();
        update();
    }
}

void PascalViewport::resizeEvent(QResizeEvent* event)
{
    QWidget::resizeEvent(event);
}


void PascalViewport::paintEvent(QPaintEvent* event)
{
    Q_UNUSED(event);
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setRenderHint(QPainter::TextAntialiasing, true);
    hitRegions_.clear();

    QLinearGradient bg(0, 0, 0, height());
    bg.setColorAt(0.0, kBgTop);
    bg.setColorAt(0.55, QColor(QStringLiteral("#181a1f")));
    bg.setColorAt(1.0, kBgBottom);
    painter.fillRect(rect(), bg);

    if (!doc_) {
        painter.setPen(kTextMuted);
        painter.drawText(rect(), Qt::AlignCenter, QStringLiteral("LazyCoder Studio viewport"));
        return;
    }
    if (is3D()) paintScene3D(painter);
    else paintScene2D(painter);
    if (mapContextActive()) drawMapBadge(painter, doc_->scene());
}

QRectF PascalViewport::pillBounds(const QPointF& center, const QString& title, const QString& subtitle, bool compact) const
{
    QFont titleFont = font();
    titleFont.setPixelSize(compact ? 10 : 11);
    titleFont.setWeight(QFont::DemiBold);
    QFont subFont = font();
    subFont.setPixelSize(compact ? 8 : 9);
    const QFontMetricsF tm(titleFont);
    const QFontMetricsF sm(subFont);
    const double titleW = tm.horizontalAdvance(title);
    const double subW = subtitle.isEmpty() ? 0.0 : sm.horizontalAdvance(subtitle);
    const double w = qMax(titleW, subW) + (compact ? 10.0 : 18.0);
    const double h = subtitle.isEmpty() ? (compact ? 20.0 : 22.0) : (compact ? 30.0 : 34.0);
    return QRectF(center.x() - w / 2.0, center.y() - h / 2.0, w, h);
}

void PascalViewport::drawPill(QPainter& painter, const QPointF& center, const QString& title, const QString& subtitle, bool accent, bool compact)
{
    QFont titleFont = font();
    titleFont.setPixelSize(compact ? 10 : 11);
    titleFont.setWeight(QFont::DemiBold);
    QFont subFont = font();
    subFont.setPixelSize(compact ? 8 : 9);
    const QRectF r = pillBounds(center, title, subtitle, compact);
    QPainterPath path;
    path.addRoundedRect(r, compact ? 6.0 : 7.0, compact ? 6.0 : 7.0);
    painter.setPen(accent ? QPen(withAlpha(accent_, 230), 1.2) : QPen(QColor(255, 255, 255, 26), 0.8));
    painter.setBrush(QColor(14, 16, 21, 215));
    painter.drawPath(path);
    painter.setFont(titleFont);
    painter.setPen(kTextPrimary);
    if (subtitle.isEmpty()) {
        painter.drawText(r, Qt::AlignCenter, title);
    } else {
        painter.drawText(QRectF(r.left(), r.top() + (compact ? 2.0 : 3.0), r.width(), compact ? 15.0 : 16.0),
                         Qt::AlignHCenter | Qt::AlignVCenter, title);
        painter.setFont(subFont);
        painter.setPen(kTextMuted);
        painter.drawText(QRectF(r.left(), r.top() + (compact ? 15.0 : 17.0), r.width(), compact ? 13.0 : 14.0),
                         Qt::AlignHCenter | Qt::AlignVCenter, subtitle);
    }
}

QPointF PascalViewport::planToScreen3D(const QPointF& plan, double y) const
{
    QPointF out;
    if (!project3D(Vec3(plan.x(), y, plan.y()), &out)) return QPointF(-99999, -99999);
    return out;
}

void PascalViewport::paintScene3D(QPainter& painter)
{
    const PascalSceneData& scene = doc_->scene();
    const PascalEnvironment& env = scene.environment;
    const QString selectedId = doc_->selectedId();
    const int activeIndex = qBound(0, scene.activeLevel, qMax(0, int(scene.levels.size()) - 1));

    Vec3 forward, right, up;
    cameraBasis(forward, right, up);
    const Vec3 eye = cameraEye();
    const bool ortho = camera_.ortho || viewMode_ == QStringLiteral("ortho");
    const double focal = (height() / 2.0) / std::tan(degToRad(camera_.fov / 2.0));
    const double orthoScale = focal / qMax(1.0, camera_.distance);
    const bool mapActive = mapContextActive();
    if (mapActive) drawMapContext3D(painter, scene);

    auto toCam = [&](const Vec3& p) {
        const Vec3 v = p - eye;
        return Vec3(v.dot(right), v.dot(up), v.dot(forward));
    };
    auto camToScreen = [&](const Vec3& c) {
        if (ortho) return QPointF(width() / 2.0 + c.x * orthoScale, height() / 2.0 - c.y * orthoScale);
        const double z = qMax(0.05, c.z);
        return QPointF(width() / 2.0 + c.x * focal / z, height() / 2.0 - c.y * focal / z);
    };
    auto projectPoly = [&](const QVector<Vec3>& worldPts, QPolygonF* outPoly, double* avgDepth) -> bool {
        QVector<Vec3> cam;
        cam.reserve(worldPts.size());
        for (const Vec3& p : worldPts) cam.append(toCam(p));
        if (!ortho) {
            QVector<Vec3> clipped;
            const double nearZ = 0.2;
            const int n = cam.size();
            for (int i = 0; i < n; ++i) {
                const Vec3& a = cam.at(i);
                const Vec3& b = cam.at((i + 1) % n);
                const bool inA = a.z >= nearZ;
                const bool inB = b.z >= nearZ;
                if (inA) clipped.append(a);
                if (inA != inB) {
                    const double t = (nearZ - a.z) / (b.z - a.z);
                    clipped.append(Vec3(a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, nearZ));
                }
            }
            cam = clipped;
        }
        if (cam.size() < 3) return false;
        QPolygonF poly;
        double depth = 0.0;
        for (const Vec3& c : cam) {
            poly << camToScreen(c);
            depth += c.z;
        }
        if (avgDepth) *avgDepth = depth / cam.size();
        *outPoly = poly;
        return true;
    };

    auto levelBaseFor = [&](const QString& levelId) {
        double base = 0.0;
        for (int i = 0; i < scene.levels.size(); ++i) {
            if (scene.levels.at(i).id != levelId) continue;
            base = scene.levels.at(i).elevation;
            if (env.exploded && i > 0) base += i * (2.0 + env.explodedAmount);
            break;
        }
        return base;
    };
    auto levelIndexFor = [&](const QString& levelId) {
        for (int i = 0; i < scene.levels.size(); ++i)
            if (scene.levels.at(i).id == levelId) return i;
        return 0;
    };
    auto levelVisible = [&](const QString& levelId) {
        for (const PascalLevel& l : scene.levels)
            if (l.id == levelId && !l.visible) return false;
        const int idx = levelIndexFor(levelId);
        if (env.cutaway && idx > activeIndex) return false;
        if (!env.showWallsBelow && activeIndex > 0 && idx < activeIndex) return false;
        return true;
    };

    bool drewSite = false;
    double gridMinX = 1e9, gridMaxX = -1e9, gridMinZ = 1e9, gridMaxZ = -1e9, gridY = 0.0;
    for (const PascalNode& n : scene.nodes) {
        if (n.type != PascalNodeType::Site || !n.visible) continue;
        if (n.footprint.size() < 3) continue;
        const double base = levelBaseFor(n.levelId);
        const double topY = base + n.elevation;
        QVector<Vec3> pts;
        for (const QPointF& p : n.footprint) pts.append(Vec3(p.x(), topY, p.y()));
        QPolygonF poly;
        if (!projectPoly(pts, &poly, nullptr)) continue;
        if (mapActive) {
            painter.setPen(QPen(QColor(252, 199, 115, 150), 1.3, Qt::DashLine));
            painter.setBrush(Qt::NoBrush);
            painter.drawPolygon(poly);
        } else {
            const QColor grass = shadeColor(materialColor(n.material), 0.62);
            painter.setPen(QPen(QColor(255, 255, 255, 20), 1.0));
            painter.setBrush(grass);
            painter.drawPolygon(poly);
        }
        drewSite = true;
        gridY = topY + 0.01;
        for (const QPointF& p : n.footprint) {
            gridMinX = qMin(gridMinX, p.x()); gridMaxX = qMax(gridMaxX, p.x());
            gridMinZ = qMin(gridMinZ, p.y()); gridMaxZ = qMax(gridMaxZ, p.y());
        }
    }
    if (!drewSite) {
        for (const PascalNode& n : scene.nodes) {
            if (n.type == PascalNodeType::Site) continue;
            if (!n.footprint.isEmpty()) {
                for (const QPointF& p : n.footprint) {
                    gridMinX = qMin(gridMinX, p.x()); gridMaxX = qMax(gridMaxX, p.x());
                    gridMinZ = qMin(gridMinZ, p.y()); gridMaxZ = qMax(gridMaxZ, p.y());
                }
            } else if (n.type == PascalNodeType::Wall) {
                gridMinX = qMin(gridMinX, qMin(n.start.x(), n.end.x())); gridMaxX = qMax(gridMaxX, qMax(n.start.x(), n.end.x()));
                gridMinZ = qMin(gridMinZ, qMin(n.start.y(), n.end.y())); gridMaxZ = qMax(gridMaxZ, qMax(n.start.y(), n.end.y()));
            }
        }
        if (gridMinX > gridMaxX) { gridMinX = -8; gridMaxX = 16; gridMinZ = -6; gridMaxZ = 12; }
        gridMinX -= 8; gridMaxX += 8; gridMinZ -= 8; gridMaxZ += 8;
        gridY = 0.0;
    }
    if (gridVisible_ && !mapActive) {
        const double span = qMax(gridMaxX - gridMinX, gridMaxZ - gridMinZ);
        const double step = span > 42.0 ? 2.0 : 1.0;
        const double sx0 = std::floor(gridMinX / step) * step;
        const double sz0 = std::floor(gridMinZ / step) * step;
        for (double x = sx0; x <= gridMaxX + 0.001; x += step) {
            const bool major = qRound(std::abs(x) / step) % 5 == 0;
            painter.setPen(QPen(major ? kGridMajor : kGridMinor, major ? 1.1 : 0.8));
            QPointF a, b;
            if (!project3D(Vec3(x, gridY, gridMinZ), &a) || !project3D(Vec3(x, gridY, gridMaxZ), &b)) continue;
            painter.drawLine(a, b);
        }
        for (double z = sz0; z <= gridMaxZ + 0.001; z += step) {
            const bool major = qRound(std::abs(z) / step) % 5 == 0;
            painter.setPen(QPen(major ? kGridMajor : kGridMinor, major ? 1.1 : 0.8));
            QPointF a, b;
            if (!project3D(Vec3(gridMinX, gridY, z), &a) || !project3D(Vec3(gridMaxX, gridY, z), &b)) continue;
            painter.drawLine(a, b);
        }
    }

    struct Face {
        QVector<Vec3> pts;
        QColor color;
        double depth = 0.0;
        int layer = 1;
        double elevation = 0.0;
        QString nodeId;
    };
    QVector<Face> faces;
    faces.reserve(scene.nodes.size() * 16);
    const Vec3 lightDir = Vec3(-0.45, 0.82, 0.55).normalized();
    const double globalAlpha = env.xray ? 0.42 : 1.0;

    auto addFaceRaw = [&](const QVector<Vec3>& pts, const Vec3& normalIn, const QColor& baseColor,
                          const QString& nodeId, int layer, double elevation, bool cull, double alpha, bool shade) {
        if (pts.size() < 3) return;
        Vec3 normal = normalIn.normalized();
        if (normal.length() < 1e-6) return;
        Vec3 centroid;
        for (const Vec3& p : pts) centroid = centroid + p;
        centroid = centroid / double(pts.size());
        const Vec3 viewVec = ortho ? (forward * -1.0) : (eye - centroid);
        if (cull && normal.dot(viewVec) <= 0.0) return;
        double bright = 1.0;
        if (shade) bright = 0.56 + 0.52 * qMax(0.0, normal.dot(lightDir));
        QColor col = shadeColor(baseColor, bright, qBound(0.0, alpha * globalAlpha, 1.0));
        double depth = 0.0;
        for (const Vec3& p : pts) depth += toCam(p).z;
        depth /= double(pts.size());
        faces.append(Face{pts, col, depth, layer, elevation, nodeId});
    };

    auto addFlatPoly = [&](const QVector<QPointF>& footprint, double y, const QColor& color,
                           const QString& nodeId, int layer, double elevation, double alpha = 1.0) {
        if (footprint.size() < 3) return;
        QVector<Vec3> pts;
        pts.reserve(footprint.size());
        for (const QPointF& p : footprint) pts.append(Vec3(p.x(), y, p.y()));
        addFaceRaw(pts, Vec3(0.0, 1.0, 0.0), color, nodeId, layer, elevation, false, alpha, true);
    };

    auto addBox = [&](const QPointF& centerXZ, double rotation, double width, double depth, double y0, double y1,
                      const QColor& color, const QString& nodeId, int layer = 1, double alpha = 1.0,
                      bool cull = true, double elevation = 0.0) {
        if (width <= 1e-4 || depth <= 1e-4 || y1 <= y0 + 1e-4) return;
        const double rad = degToRad(rotation);
        const Vec3 ux(std::cos(rad), 0.0, std::sin(rad));
        const Vec3 uz(-std::sin(rad), 0.0, std::cos(rad));
        auto corner = [&](double lx, double lz, double y) {
            return Vec3(centerXZ.x() + ux.x * lx + uz.x * lz, y, centerXZ.y() + ux.z * lx + uz.z * lz);
        };
        const double hw = width / 2.0, hd = depth / 2.0;
        const Vec3 b0 = corner(-hw, -hd, y0), b1 = corner(hw, -hd, y0), b2 = corner(hw, hd, y0), b3 = corner(-hw, hd, y0);
        const Vec3 t0 = corner(-hw, -hd, y1), t1 = corner(hw, -hd, y1), t2 = corner(hw, hd, y1), t3 = corner(-hw, hd, y1);
        const Vec3 center((b0.x + b2.x) / 2.0, (y0 + y1) / 2.0, (b0.z + b2.z) / 2.0);
        auto face = [&](const QVector<Vec3>& vIn) {
            QVector<Vec3> v = vIn;
            Vec3 n = (v.at(1) - v.at(0)).cross(v.at(2) - v.at(0));
            if (n.length() < 1e-9) return;
            Vec3 fc;
            for (const Vec3& p : v) fc = fc + p;
            fc = fc / double(v.size());
            if (n.dot(fc - center) < 0.0) {
                std::reverse(v.begin(), v.end());
                n = n * -1.0;
            }
            addFaceRaw(v, n, color, nodeId, layer, elevation, cull, alpha, true);
        };
        face({b0, b1, b2, b3});
        face({t0, t1, t2, t3});
        face({b3, b2, t2, t3});
        face({b1, b0, t0, t1});
        face({b2, b1, t1, t2});
        face({b0, b3, t3, t0});
    };

    auto addCone = [&](const QPointF& center, double radius, double y0, double y1, int segments,
                       const QColor& color, const QString& nodeId, int layer = 1, double alpha = 1.0) {
        if (radius <= 1e-4 || y1 <= y0 + 1e-4) return;
        const int segs = qMax(4, segments);
        const Vec3 apex(center.x(), y1, center.y());
        const Vec3 baseCenter(center.x(), y0, center.y());
        for (int i = 0; i < segs; ++i) {
            const double a0 = 2.0 * 3.14159265358979323846 * i / segs;
            const double a1 = 2.0 * 3.14159265358979323846 * (i + 1) / segs;
            const Vec3 p0(center.x() + std::cos(a0) * radius, y0, center.y() + std::sin(a0) * radius);
            const Vec3 p1(center.x() + std::cos(a1) * radius, y0, center.y() + std::sin(a1) * radius);
            Vec3 n = (p1 - p0).cross(apex - p0);
            if (n.length() < 1e-9) continue;
            n = n.normalized();
            const Vec3 fc = (p0 + p1 + apex) / 3.0;
            if (n.dot(fc - baseCenter) < 0.0) n = n * -1.0;
            addFaceRaw({p0, p1, apex}, n, color, nodeId, layer, 0.0, true, alpha, true);
        }
    };

    QHash<QString, QVector<int>> openingsByWall;
    for (int i = 0; i < scene.nodes.size(); ++i) {
        const PascalNode& n = scene.nodes.at(i);
        if (n.type != PascalNodeType::Door && n.type != PascalNodeType::Window) continue;
        const QString wallId = n.extra.value(QStringLiteral("wallId")).toString();
        if (!wallId.isEmpty()) openingsByWall[wallId].append(i);
    }

    auto addFurniture = [&](const PascalNode& node, double baseY) {
        const double rot = node.rotation;
        const double px = node.position.x, pz = node.position.z;
        const QColor base = materialColor(node.material);
        const QColor dark(QStringLiteral("#26282d"));
        auto local = [&](double ox, double oz) {
            const QPointF off = rotatedOffset(ox, oz, rot);
            return QPointF(px + off.x(), pz + off.y());
        };
        auto box = [&](double ox, double oz, double w, double d, double y0, double y1, const QColor& c, double alpha = 1.0) {
            addBox(local(ox, oz), rot, w, d, baseY + y0, baseY + y1, c, node.id, 1, alpha, true);
        };
        auto cone = [&](double ox, double oz, double radius, double y0, double y1, int segs, const QColor& c, double alpha = 1.0) {
            addCone(local(ox, oz), radius, baseY + y0, baseY + y1, segs, c, node.id, 1, alpha);
        };
        const QString& t = node.itemType;
        const double w = node.width, d = node.depth, h = node.height;

        if (t == QStringLiteral("rug")) {
            box(0, 0, w, d, 0.012, 0.032, base);
            box(0, 0, w * 0.86, d * 0.78, 0.033, 0.04, base.lighter(114));
        } else if (t == QStringLiteral("sofa") || t == QStringLiteral("armchair") || t == QStringLiteral("lounge_chair")) {
            box(0, 0, w, d, 0.14, 0.46, base);
            box(0, -d / 2.0 + 0.12, w, 0.24, 0.46, h, base.darker(112));
            box(-w / 2.0 + 0.1, 0.03, 0.2, d - 0.06, 0.46, 0.68, base.darker(108));
            box(w / 2.0 - 0.1, 0.03, 0.2, d - 0.06, 0.46, 0.68, base.darker(108));
            const int cushions = w > 1.7 ? 3 : (w > 1.1 ? 2 : 1);
            for (int i = 0; i < cushions; ++i) {
                const double cw = (w - 0.44) / cushions;
                const double cx = -w / 2.0 + 0.22 + cw * (i + 0.5);
                box(cx, 0.06, cw - 0.04, d * 0.58, 0.46, 0.52, base.lighter(110));
            }
            for (double lx : {-w / 2.0 + 0.12, w / 2.0 - 0.12})
                for (double lz : {-d / 2.0 + 0.12, d / 2.0 - 0.12})
                    box(lx, lz, 0.07, 0.07, 0.0, 0.14, dark);
        } else if (t == QStringLiteral("bean_bag")) {
            box(0, 0, w * 0.88, d * 0.88, 0.0, h * 0.55, base);
            box(0, -d * 0.08, w * 0.68, d * 0.58, h * 0.5, h, base.lighter(110));
        } else if (t == QStringLiteral("bench")) {
            box(0, 0, w, d, 0.38, 0.46, base);
            box(0, 0, w * 0.94, d * 0.82, 0.46, 0.49, base.lighter(110));
            for (double lx : {-w / 2.0 + 0.1, w / 2.0 - 0.1})
                for (double lz : {-d / 2.0 + 0.1, d / 2.0 - 0.1})
                    box(lx, lz, 0.07, 0.07, 0.0, 0.38, dark);
        } else if (t == QStringLiteral("stool")) {
            box(0, 0, w * 0.78, d * 0.78, 0.0, h - 0.06, dark);
            box(0, 0, w * 0.95, d * 0.95, h - 0.06, h, base.lighter(112));
            box(0, 0, w * 0.6, 0.04, h * 0.35, h * 0.4, dark);
        } else if (t == QStringLiteral("office_chair")) {
            box(0, 0, w * 0.8, d * 0.8, 0.05, 0.12, dark);
            box(0, 0, 0.08, 0.08, 0.12, 0.42, dark);
            box(0, 0, w, d, 0.42, 0.52, base);
            box(0, -d / 2.0 + 0.05, w, 0.09, 0.52, h, base.darker(112));
            box(-w / 2.0 + 0.02, 0.0, 0.05, d * 0.55, 0.58, 0.66, dark);
            box(w / 2.0 - 0.02, 0.0, 0.05, d * 0.55, 0.58, 0.66, dark);
        } else if (t == QStringLiteral("dining_chair") || t == QStringLiteral("conference_chair")
                   || t == QStringLiteral("cafe_chair") || t == QStringLiteral("waiting_chair")) {
            const double seatY = 0.44;
            box(0, 0, w, d, seatY - 0.07, seatY, base);
            box(0, -d / 2.0 + 0.045, w, 0.08, seatY, h, base.darker(112));
            for (double lx : {-w / 2.0 + 0.05, w / 2.0 - 0.05})
                for (double lz : {-d / 2.0 + 0.05, d / 2.0 - 0.05})
                    box(lx, lz, 0.045, 0.045, 0.0, seatY - 0.07, dark);
        } else if (t == QStringLiteral("coffee_table") || t == QStringLiteral("dining_table")
                   || t == QStringLiteral("side_table") || t == QStringLiteral("meeting_table")
                   || t == QStringLiteral("conference_table") || t == QStringLiteral("desk")
                   || t == QStringLiteral("student_desk") || t == QStringLiteral("cafe_table")) {
            if (t == QStringLiteral("cafe_table")) {
                box(0, 0, w, d, h - 0.05, h, base.lighter(112));
                box(0, 0, 0.12, 0.12, 0.05, h - 0.05, base.darker(135));
                box(0, 0, w * 0.55, d * 0.55, 0.0, 0.05, base.darker(135));
            } else {
                box(0, 0, w, d, h - 0.06, h, base.lighter(112));
                if (t == QStringLiteral("desk") || t == QStringLiteral("student_desk")) {
                    box(-w / 2.0 + 0.06, 0, 0.06, d - 0.08, 0.0, h - 0.06, base.darker(120));
                    box(w / 2.0 - 0.06, 0, 0.06, d - 0.08, 0.0, h - 0.06, base.darker(120));
                    box(0, -d / 2.0 + 0.05, w - 0.16, 0.04, h * 0.55, h - 0.08, base.darker(115));
                } else {
                    for (double lx : {-w / 2.0 + 0.09, w / 2.0 - 0.09})
                        for (double lz : {-d / 2.0 + 0.09, d / 2.0 - 0.09})
                            box(lx, lz, 0.075, 0.075, 0.0, h - 0.06, base.darker(125));
                }
            }
        } else if (t == QStringLiteral("reception_desk")) {
            box(0, 0, w, d * 0.82, 0.0, h - 0.06, base);
            box(0, 0, w + 0.1, d + 0.08, h - 0.06, h + 0.02, base.lighter(122));
            box(0, d * 0.36, w * 0.86, 0.05, 0.12, h * 0.78, base.lighter(110));
        } else if (t == QStringLiteral("lab_bench")) {
            box(0, 0, w * 0.88, d * 0.86, 0.0, h - 0.06, base.darker(118));
            box(0, 0, w + 0.04, d + 0.03, h - 0.06, h, base.lighter(115));
            box(0, -d * 0.2, w * 0.86, 0.02, 0.15, h - 0.12, base.darker(130));
        } else if (t == QStringLiteral("bed_double") || t == QStringLiteral("bed_single")
                   || t == QStringLiteral("exam_bed")) {
            box(0, 0, w, d, 0.1, 0.34, dark);
            box(0, 0, w - 0.06, d - 0.08, 0.34, h, base);
            box(0, -d / 2.0 + 0.06, w, 0.12, 0.1, h + 0.42, base.darker(120));
            if (w > 1.2) {
                box(-w * 0.22, -d / 2.0 + 0.38, w * 0.34, 0.36, h, h + 0.09, QColor(QStringLiteral("#f5f2eb")));
                box(w * 0.22, -d / 2.0 + 0.38, w * 0.34, 0.36, h, h + 0.09, QColor(QStringLiteral("#f5f2eb")));
            } else {
                box(0, -d / 2.0 + 0.38, w * 0.62, 0.34, h, h + 0.08, QColor(QStringLiteral("#f5f2eb")));
            }
            box(0, d * 0.2, w - 0.08, d * 0.44, h - 0.02, h + 0.025, base.darker(107));
        } else if (t == QStringLiteral("bunk_bed")) {
            box(0, 0, w, d, 0.1, 0.34, dark);
            box(0, 0, w - 0.06, d - 0.08, 0.34, 0.55, base);
            box(0, 0, w + 0.04, d + 0.04, 0.9, 0.98, base.darker(120));
            box(0, 0, w - 0.06, d - 0.08, 0.98, 1.35, base.lighter(108));
            box(0, -d / 2.0 + 0.38, w * 0.6, 0.34, 1.35, 1.42, QColor(QStringLiteral("#f5f2eb")));
            for (double lx : {-w / 2.0 + 0.04, w / 2.0 - 0.04})
                for (double lz : {-d / 2.0 + 0.04, d / 2.0 - 0.04})
                    box(lx, lz, 0.08, 0.08, 0.0, h, base.darker(130));
        } else if (t == QStringLiteral("crib")) {
            box(0, 0, w, d, 0.3, 0.45, base);
            box(0, 0, w - 0.06, d - 0.06, 0.45, 0.52, QColor(QStringLiteral("#f5f2eb")));
            for (double lx : {-w / 2.0 + 0.03, w / 2.0 - 0.03})
                for (double lz : {-d / 2.0 + 0.03, d / 2.0 - 0.03})
                    box(lx, lz, 0.05, 0.05, 0.0, h, base.darker(115));
            for (double y : {0.6, 0.85}) {
                box(0, -d / 2.0 + 0.03, w, 0.04, y, y + 0.04, base.darker(110));
                box(0, d / 2.0 - 0.03, w, 0.04, y, y + 0.04, base.darker(110));
            }
        } else if (t == QStringLiteral("wardrobe")) {
            box(0, 0, w, d, 0.0, h, base);
            box(-w / 4.0, d / 2.0 - 0.02, w / 2.0 - 0.05, 0.04, 0.04, h - 0.04, base.lighter(108));
            box(w / 4.0, d / 2.0 - 0.02, w / 2.0 - 0.05, 0.04, 0.04, h - 0.04, base.lighter(108));
            box(-0.05, d / 2.0 + 0.015, 0.03, 0.04, h * 0.45, h * 0.58, dark);
            box(0.05, d / 2.0 + 0.015, 0.03, 0.04, h * 0.45, h * 0.58, dark);
        } else if (t == QStringLiteral("bookshelf") || t == QStringLiteral("display_shelf")) {
            box(0, -d / 2.0 + 0.03, w, 0.05, 0.0, h, base.darker(118));
            box(-w / 2.0 + 0.03, 0, 0.06, d, 0.0, h, base);
            box(w / 2.0 - 0.03, 0, 0.06, d, 0.0, h, base);
            box(0, 0, w, d, h - 0.04, h, base.lighter(108));
            const int shelves = 4;
            const QVector<QColor> bookColors{QColor(QStringLiteral("#c06c4e")), QColor(QStringLiteral("#71869b")),
                                             QColor(QStringLiteral("#9caf88")), QColor(QStringLiteral("#d9d2c3")),
                                             QColor(QStringLiteral("#6e4b35"))};
            for (int s = 0; s < shelves; ++s) {
                const double y = (s + 1) * (h - 0.08) / shelves;
                box(0, 0, w - 0.12, d - 0.06, y - 0.025, y + 0.015, base.lighter(108));
                if (h > 1.2) {
                    for (int b = 0; b < 3; ++b) {
                        const double bx = -w / 2.0 + 0.2 + b * (w - 0.45) / 2.6 + ((s + b) % 2) * 0.08;
                        const double bh = 0.16 + ((s + b) % 3) * 0.035;
                        box(bx, 0.01, 0.08 + (b % 2) * 0.035, d * 0.62, y + 0.02, y + 0.02 + bh, bookColors.at((s * 2 + b) % bookColors.size()));
                    }
                }
            }
        } else if (t == QStringLiteral("cabinet") || t == QStringLiteral("filing_cabinet") || t == QStringLiteral("locker")) {
            box(0, 0, w, d, 0.0, h, base);
            if (t == QStringLiteral("filing_cabinet")) {
                for (int i = 0; i < 3; ++i) {
                    const double y = 0.08 + i * (h - 0.16) / 3.0;
                    box(0, d / 2.0 - 0.02, w - 0.06, 0.04, y, y + (h - 0.18) / 3.0, base.lighter(108));
                    box(0, d / 2.0 + 0.01, w * 0.35, 0.04, y + 0.1, y + 0.15, dark);
                }
            } else {
                box(-w / 4.0, d / 2.0 - 0.02, w / 2.0 - 0.04, 0.04, 0.05, h - 0.05, base.lighter(108));
                box(w / 4.0, d / 2.0 - 0.02, w / 2.0 - 0.04, 0.04, 0.05, h - 0.05, base.lighter(108));
                box(-0.04, d / 2.0 + 0.015, 0.03, 0.04, h * 0.46, h * 0.56, dark);
                box(0.04, d / 2.0 + 0.015, 0.03, 0.04, h * 0.46, h * 0.56, dark);
            }
        } else if (t == QStringLiteral("sideboard") || t == QStringLiteral("tv_unit")) {
            box(0, 0, w, d, 0.1, h, base);
            box(0, 0, w + 0.04, d + 0.02, h, h + 0.04, base.lighter(116));
            box(-w / 4.0, d / 2.0 - 0.02, w / 2.0 - 0.04, 0.04, 0.14, h - 0.05, base.lighter(108));
            box(w / 4.0, d / 2.0 - 0.02, w / 2.0 - 0.04, 0.04, 0.14, h - 0.05, base.lighter(108));
            for (double lx : {-w / 2.0 + 0.1, w / 2.0 - 0.1})
                for (double lz : {-d / 2.0 + 0.08, d / 2.0 - 0.08})
                    box(lx, lz, 0.05, 0.05, 0.0, 0.1, dark);
        } else if (t == QStringLiteral("clothing_rack")) {
            for (double lx : {-w / 2.0 + 0.05, w / 2.0 - 0.05})
                box(lx, 0, 0.05, d * 0.8, 0.0, h, dark);
            box(0, 0, w, 0.05, h - 0.08, h - 0.03, dark);
            const QVector<QColor> cloth{QColor(QStringLiteral("#9caf88")), QColor(QStringLiteral("#d9d2c3")),
                                        QColor(QStringLiteral("#71869b")), QColor(QStringLiteral("#c06c4e"))};
            for (int i = 0; i < 4; ++i) {
                const double cx = -w * 0.3 + i * w * 0.2;
                box(cx, 0, w * 0.14, d * 0.7, 0.75 + (i % 2) * 0.1, h - 0.12, cloth.at(i));
            }
        } else if (t == QStringLiteral("safe")) {
            box(0, 0, w, d, 0.0, h, base);
            box(0, d / 2.0 - 0.02, w - 0.08, 0.05, 0.06, h - 0.06, base.darker(118));
            box(0.08, d / 2.0 + 0.015, 0.12, 0.05, h * 0.42, h * 0.58, dark);
        } else if (t == QStringLiteral("counter") || t == QStringLiteral("island") || t == QStringLiteral("bar_counter")) {
            box(0, 0, w, d, 0.0, h - 0.05, base.darker(118));
            box(0, 0, w + 0.06, d + 0.05, h - 0.05, h, base.lighter(114));
            if (t == QStringLiteral("island") || t == QStringLiteral("bar_counter")) {
                box(0, 0, w * 0.82, d * 0.82, 0.06, h - 0.08, base.darker(125));
            } else {
                for (int i = 0; i < 2; ++i) {
                    const double cx = -w / 4.0 + i * w / 2.0;
                    box(cx, d / 2.0 - 0.015, w / 2.0 - 0.05, 0.04, 0.06, h - 0.1, base.darker(105));
                }
            }
        } else if (t == QStringLiteral("stove")) {
            box(0, 0, w, d, 0.0, h, base);
            box(0, 0, w + 0.02, d + 0.02, h, h + 0.015, QColor(QStringLiteral("#18191c")));
            for (double bx : {-w * 0.22, w * 0.22})
                for (double bz : {-d * 0.2, d * 0.2})
                    box(bx, bz, w * 0.22, d * 0.22, h + 0.015, h + 0.03, QColor(QStringLiteral("#3f3f46")));
            box(0, d / 2.0 - 0.02, w - 0.08, 0.04, 0.1, h - 0.06, QColor(QStringLiteral("#111214")));
        } else if (t == QStringLiteral("sink_unit")) {
            box(0, 0, w, d, 0.0, h - 0.02, base.darker(120));
            box(0, 0, w + 0.02, d + 0.02, h - 0.02, h, base.lighter(108));
            box(0, 0, w * 0.64, d * 0.58, h - 0.015, h + 0.005, QColor(QStringLiteral("#7c8a94")));
            box(0, -d * 0.32, 0.05, 0.05, h, h + 0.24, dark);
            box(0, -d * 0.2, 0.05, 0.24, h + 0.2, h + 0.25, dark);
        } else if (t == QStringLiteral("fridge")) {
            box(0, 0, w, d, 0.0, h, base);
            box(0, d / 2.0 - 0.02, w - 0.02, 0.04, 0.02, h - 0.02, base.lighter(108));
            box(w * 0.35, d / 2.0 + 0.012, 0.04, 0.04, h * 0.42, h * 0.72, dark);
            box(0, d / 2.0 + 0.005, w - 0.04, 0.03, h * 0.35, h * 0.36, base.darker(125));
        } else if (t == QStringLiteral("dishwasher")) {
            box(0, 0, w, d, 0.0, h, base.darker(118));
            box(0, d / 2.0 - 0.02, w - 0.06, 0.04, 0.06, h - 0.06, base.lighter(106));
            box(0, d / 2.0 + 0.012, w * 0.5, 0.04, h - 0.18, h - 0.13, dark);
        } else if (t == QStringLiteral("espresso_machine")) {
            box(0, 0, w, d, 0.0, h, base);
            box(0, 0, w * 0.9, d * 0.9, h, h + 0.06, base.darker(125));
            box(0, d / 2.0 - 0.02, w * 0.55, 0.05, 0.08, h * 0.55, base.lighter(108));
            box(0, d / 2.0 + 0.03, w * 0.32, 0.16, 0.12, 0.18, dark);
        } else if (t == QStringLiteral("bathtub")) {
            box(0, 0, w, d, 0.0, h, base);
            box(0, 0, w - 0.16, d - 0.16, h - 0.12, h + 0.005, QColor(QStringLiteral("#9ec9d8")), 0.78);
            box(-w / 2.0 + 0.08, 0, 0.05, 0.05, h, h + 0.16, dark);
        } else if (t == QStringLiteral("shower")) {
            box(0, 0, w, d, 0.0, 0.08, QColor(QStringLiteral("#d4d4d8")));
            box(0, 0, w, d, 0.08, h, QColor(QStringLiteral("#9ec9d8")), 0.24);
            for (double lx : {-w / 2.0 + 0.03, w / 2.0 - 0.03})
                for (double lz : {-d / 2.0 + 0.03, d / 2.0 - 0.03})
                    box(lx, lz, 0.05, 0.05, 0.08, h, dark);
            box(0, -d / 2.0 + 0.12, w * 0.35, 0.08, h - 0.25, h - 0.18, dark);
        } else if (t == QStringLiteral("toilet")) {
            box(0, 0, w * 0.72, d * 0.58, 0.0, 0.35, base);
            box(0, d * 0.08, w, d * 0.56, 0.35, 0.45, base.lighter(106));
            box(0, -d / 2.0 + 0.13, w, d * 0.3, 0.35, 0.8, base);
            box(0, d * 0.08, w * 0.88, d * 0.44, 0.45, 0.48, QColor(QStringLiteral("#e7e5e4")));
        } else if (t == QStringLiteral("sink")) {
            box(0, 0, w * 0.35, d * 0.35, 0.0, h - 0.15, base.darker(115));
            box(0, 0, w, d, h - 0.15, h, base.lighter(110));
            box(0, 0, w * 0.64, d * 0.58, h - 0.01, h + 0.005, QColor(QStringLiteral("#c7d6dd")));
            box(0, -d * 0.3, 0.04, 0.04, h, h + 0.18, dark);
        } else if (t == QStringLiteral("towel_radiator")) {
            box(0, 0, w, 0.05, 0.0, h, base);
            for (double y : {h * 0.18, h * 0.42, h * 0.66, h * 0.88})
                box(0, 0.025, w * 0.92, 0.04, y - 0.025, y + 0.025, base.lighter(115));
        } else if (t == QStringLiteral("printer")) {
            box(0, 0, w, d, 0.0, h, base);
            box(0, 0, w * 0.7, d * 0.55, h, h + 0.03, QColor(QStringLiteral("#f4f4f5")));
            box(0, d / 2.0 - 0.02, w * 0.45, 0.04, 0.12, 0.2, dark);
        } else if (t == QStringLiteral("whiteboard")) {
            box(0, 0, w + 0.08, 0.05, 0.0, h + 0.08, QColor(QStringLiteral("#71717a")));
            box(0, 0.035, w, 0.04, 0.04, h + 0.04, QColor(QStringLiteral("#f8fafc")));
            box(0, 0.07, w * 0.85, 0.04, 0.14, 0.16, QColor(QStringLiteral("#e2e8f0")));
        } else if (t == QStringLiteral("floor_lamp") || t == QStringLiteral("table_lamp") || t == QStringLiteral("pendant")) {
            if (t == QStringLiteral("floor_lamp")) {
                box(0, 0, 0.28, 0.28, 0.0, 0.05, dark);
                box(0, 0, 0.05, 0.05, 0.05, h - 0.32, dark);
                cone(0, 0, 0.22, h - 0.38, h, 8, base, 1.0);
            } else if (t == QStringLiteral("table_lamp")) {
                box(0, 0, 0.18, 0.18, 0.0, 0.04, dark);
                box(0, 0, 0.04, 0.04, 0.04, h * 0.6, dark);
                cone(0, 0, 0.16, h * 0.45, h, 8, base, 1.0);
            } else {
                box(0, 0, 0.04, 0.04, h - 0.1, h, dark);
                cone(0, 0, 0.2, 0.0, h * 0.7, 8, base, 1.0);
            }
        } else if (t == QStringLiteral("mirror")) {
            box(0, 0, w + 0.08, 0.05, 0.0, h + 0.08, base);
            box(0, 0.035, w, 0.04, 0.04, h + 0.04, QColor(QStringLiteral("#b7d3df")), 0.78);
        } else if (t == QStringLiteral("art_frame")) {
            box(0, 0, w + 0.08, 0.05, 0.0, h + 0.08, base);
            box(0, 0.035, w - 0.06, 0.04, 0.05, h + 0.03, QColor(QStringLiteral("#e7d8c3")));
            box(-w * 0.12, 0.06, w * 0.28, 0.02, h * 0.3, h * 0.75, QColor(QStringLiteral("#c06c4e")));
            box(w * 0.14, 0.06, w * 0.2, 0.02, h * 0.25, h * 0.62, QColor(QStringLiteral("#71869b")));
        } else if (t == QStringLiteral("fireplace")) {
            box(0, 0, w, d, 0.0, h, base);
            box(0, d / 2.0 - 0.02, w * 0.55, 0.05, 0.15, h * 0.62, QColor(QStringLiteral("#1c1917")));
            box(0, 0, w + 0.12, d + 0.08, h - 0.08, h, base.lighter(112));
            box(0, d / 2.0 + 0.1, w * 0.8, 0.25, 0.0, 0.08, QColor(QStringLiteral("#57534e")));
        } else if (t == QStringLiteral("tv")) {
            box(0, 0, w, 0.08, 0.0, h, QColor(QStringLiteral("#18181b")));
            box(0, 0.045, w - 0.08, 0.03, 0.05, h - 0.05, QColor(QStringLiteral("#1e293b")));
        } else if (t == QStringLiteral("plant") || t == QStringLiteral("planter")) {
            const double potH = qMin(0.45, h * 0.38);
            const double potR = qMin(w, d) * 0.34;
            box(0, 0, potR * 2.0, potR * 2.0, 0.0, potH, QColor(QStringLiteral("#b5674c")));
            cone(0, 0, potR * 1.25, potH * 0.85, h * 0.72, 7, base.darker(105));
            cone(0, 0, potR * 0.9, h * 0.5, h, 7, base.lighter(108));
            cone(-potR * 0.6, potR * 0.35, potR * 0.7, potH, h * 0.78, 6, base);
            cone(potR * 0.65, -potR * 0.25, potR * 0.7, potH * 0.9, h * 0.82, 6, base.lighter(105));
        } else if (t == QStringLiteral("car")) {
            box(0, 0, w + 0.02, d + 0.02, 0.2, 0.36, QColor(QStringLiteral("#111214")));
            box(0, 0, w, d, 0.34, 0.95, base);
            box(0, -d * 0.04, w * 0.55, d * 0.8, 0.95, 1.48, base.darker(125));
            box(0, -d * 0.04, w * 0.5, d * 0.7, 1.48, 1.5, base.lighter(110));
            box(-w * 0.3, d / 2.0 - 0.01, 0.3, 0.05, 0.62, 0.74, QColor(QStringLiteral("#fef3c7")));
            box(w * 0.3, d / 2.0 - 0.01, 0.3, 0.05, 0.62, 0.74, QColor(QStringLiteral("#fef3c7")));
            box(-w * 0.3, -d / 2.0 + 0.01, 0.3, 0.05, 0.62, 0.74, QColor(QStringLiteral("#dc2626")));
            box(w * 0.3, -d / 2.0 + 0.01, 0.3, 0.05, 0.62, 0.74, QColor(QStringLiteral("#dc2626")));
        } else if (t == QStringLiteral("bbq_grill")) {
            box(0, 0, w * 0.9, d * 0.85, 0.45, h, base);
            box(0, 0, w, d, h - 0.08, h, base.lighter(115));
            for (double lx : {-w * 0.32, w * 0.32})
                box(lx, 0, 0.06, d * 0.8, 0.0, 0.45, dark);
        } else if (t == QStringLiteral("sun_lounger")) {
            box(0, 0, w, d, 0.22, 0.34, base.darker(125));
            box(0.1, 0, w - 0.3, d - 0.08, 0.34, 0.4, base);
            box(-w / 2.0 + 0.24, 0, 0.42, d, 0.34, 0.72, base.lighter(108));
        } else if (t == QStringLiteral("patio_umbrella")) {
            box(0, 0, 0.07, 0.07, 0.0, h, dark);
            cone(0, 0, w / 2.0, h - 0.45, h, 10, base, 1.0);
            cone(0, 0, 0.25, h - 0.62, h - 0.44, 8, base.darker(112), 1.0);
        } else if (t == QStringLiteral("bike")) {
            box(-w * 0.32, 0, 0.07, d, 0.25, h * 0.75, base);
            box(w * 0.32, 0, 0.07, d, 0.25, h * 0.75, base);
            box(0, 0, w * 0.65, 0.07, h * 0.62, h * 0.72, base);
            box(0, 0, 0.06, 0.06, h * 0.72, h * 0.95, dark);
        } else if (t == QStringLiteral("mannequin")) {
            box(0, 0, w * 0.7, d * 0.7, 0.0, 0.08, dark);
            box(0, 0, 0.06, 0.06, 0.08, 0.45, dark);
            box(0, 0, w * 0.62, d * 0.5, 0.45, 1.25, base);
            box(0, 0, w * 0.42, d * 0.4, 1.25, 1.45, base.lighter(108));
            box(0, 0, 0.28, 0.28, 1.45, 1.72, base);
        } else if (t == QStringLiteral("mailbox")) {
            box(0, 0, 0.1, 0.1, 0.0, h * 0.75, dark);
            box(0, 0, w, d, h * 0.72, h, base);
        } else {
            box(0, 0, w, d, 0.0, h, base);
        }
    };

    for (const PascalNode& n : scene.nodes) {
        if (!n.visible) continue;
        if (n.type == PascalNodeType::Site) continue;
        if (!levelVisible(n.levelId)) continue;
        const double base = levelBaseFor(n.levelId);
        const QString nodeId = n.id;
        const QColor baseColor = materialColor(n.material);

        if (n.type == PascalNodeType::Room) {
            if (n.footprint.size() < 3) continue;
            const double topY = base + 0.025 + n.elevation;
            addFlatPoly(n.footprint, topY, baseColor, nodeId, 0, topY, 1.0);
        } else if (n.type == PascalNodeType::Slab) {
            if (n.footprint.size() < 3) continue;
            if (env.cutaway && n.extra.value(QStringLiteral("canopy")).toBool()) continue;
            double minX = 1e9, maxX = -1e9, minZ = 1e9, maxZ = -1e9;
            for (const QPointF& p : n.footprint) {
                minX = qMin(minX, p.x()); maxX = qMax(maxX, p.x());
                minZ = qMin(minZ, p.y()); maxZ = qMax(maxZ, p.y());
            }
            const double topY = base + n.elevation;
            const double thickness = n.thickness > 0.001 ? n.thickness : (n.height > 0.001 ? n.height : 0.18);
            const QPointF center((minX + maxX) / 2.0, (minZ + maxZ) / 2.0);
            addBox(center, n.rotation, maxX - minX, maxZ - minZ, topY - thickness, topY, baseColor, nodeId, 0, 1.0, true, topY);
        } else if (n.type == PascalNodeType::Wall) {
            const double length = std::hypot(n.end.x() - n.start.x(), n.end.y() - n.start.y());
            if (length < 0.02) continue;
            const QPointF u((n.end.x() - n.start.x()) / length, (n.end.y() - n.start.y()) / length);
            const double angle = radToDeg(std::atan2(u.y(), u.x()));
            double wallH = n.height;
            if (env.cutaway) wallH = qMin(wallH, 1.25);
            const double thickness = n.thickness > 0.001 ? n.thickness : 0.2;
            struct Interval { double s0; double s1; const PascalNode* opening; };
            QVector<Interval> intervals;
            for (int idx : openingsByWall.value(nodeId)) {
                const PascalNode& op = scene.nodes.at(idx);
                if (!op.visible || op.levelId != n.levelId) continue;
                const double s = (op.position.x - n.start.x()) * u.x() + (op.position.z - n.start.y()) * u.y();
                const double s0 = qBound(0.0, s - op.width / 2.0, length);
                const double s1 = qBound(0.0, s + op.width / 2.0, length);
                if (s1 - s0 > 0.05) intervals.append({s0, s1, &op});
            }
            std::sort(intervals.begin(), intervals.end(), [](const Interval& a, const Interval& b) { return a.s0 < b.s0; });
            auto addWallBox = [&](double s0, double s1, double y0, double y1) {
                if (s1 - s0 < 0.025) return;
                y0 = qMax(0.0, y0);
                y1 = qMin(wallH, y1);
                if (y1 - y0 < 0.025) return;
                const QPointF mid(n.start.x() + u.x() * ((s0 + s1) / 2.0), n.start.y() + u.y() * ((s0 + s1) / 2.0));
                addBox(mid, angle, s1 - s0, thickness, base + n.elevation + y0, base + n.elevation + y1, baseColor, nodeId, 1, 1.0, true);
            };
            double cursor = 0.0;
            for (const Interval& iv : intervals) {
                addWallBox(cursor, iv.s0, 0.0, wallH);
                const PascalNode* op = iv.opening;
                if (op->type == PascalNodeType::Door) {
                    addWallBox(iv.s0, iv.s1, op->height, wallH);
                } else {
                    const double sill = qMax(0.0, op->sill);
                    addWallBox(iv.s0, iv.s1, 0.0, sill);
                    addWallBox(iv.s0, iv.s1, sill + op->height, wallH);
                }
                cursor = qMax(cursor, iv.s1);
            }
            addWallBox(cursor, length, 0.0, wallH);
        } else if (n.type == PascalNodeType::Roof) {
            const bool canopy = n.extra.value(QStringLiteral("canopy")).toBool();
            if (!env.showRoof && !canopy) continue;
            if (env.cutaway) continue;
            const double baseY = base + n.elevation;
            const double w = n.width > 0.2 ? n.width : 8.0;
            const double d = n.depth > 0.2 ? n.depth : 6.0;
            const double cx = n.position.x, cz = n.position.z;
            const QString& rt = n.roofType;
            if (rt == QStringLiteral("flat") || n.height <= 0.45) {
                addBox(QPointF(cx, cz), n.rotation, w, d, baseY, baseY + qMax(0.25, n.height), baseColor, nodeId, 2, 1.0, true);
            } else {
                const double peak = baseY + n.height;
                const bool ridgeAlongX = w >= d;
                const bool hip = rt == QStringLiteral("hip");
                auto pushRoof = [&](const QVector<Vec3>& pts, const Vec3& normal) {
                    addFaceRaw(pts, normal, baseColor, nodeId, 2, 0.0, true, 1.0, true);
                };
                if (ridgeAlongX) {
                    const double ridgeHalf = hip ? qMax(0.0, (w - d) / 2.0) : w / 2.0;
                    const Vec3 R1(cx - ridgeHalf, peak, cz);
                    const Vec3 R2(cx + ridgeHalf, peak, cz);
                    const Vec3 S1(cx - w / 2.0, baseY, cz + d / 2.0);
                    const Vec3 S2(cx + w / 2.0, baseY, cz + d / 2.0);
                    const Vec3 N1(cx + w / 2.0, baseY, cz - d / 2.0);
                    const Vec3 N2(cx - w / 2.0, baseY, cz - d / 2.0);
                    pushRoof({S1, S2, R2, R1}, Vec3(0.0, d / 2.0, n.height));
                    pushRoof({N1, N2, R1, R2}, Vec3(0.0, d / 2.0, -n.height));
                    pushRoof({N2, S1, R1}, Vec3(-d / 2.0, w / 2.0, 0.0));
                    pushRoof({S2, N1, R2}, Vec3(d / 2.0, w / 2.0, 0.0));
                } else {
                    const double ridgeHalf = hip ? qMax(0.0, (d - w) / 2.0) : d / 2.0;
                    const Vec3 R1(cx, peak, cz - ridgeHalf);
                    const Vec3 R2(cx, peak, cz + ridgeHalf);
                    const Vec3 E1(cx + w / 2.0, baseY, cz - d / 2.0);
                    const Vec3 E2(cx + w / 2.0, baseY, cz + d / 2.0);
                    const Vec3 W1(cx - w / 2.0, baseY, cz + d / 2.0);
                    const Vec3 W2(cx - w / 2.0, baseY, cz - d / 2.0);
                    pushRoof({E2, E1, R1, R2}, Vec3(w / 2.0, d / 2.0, 0.0));
                    pushRoof({W1, W2, R2, R1}, Vec3(-w / 2.0, d / 2.0, 0.0));
                    pushRoof({W1, E2, R2}, Vec3(0.0, w / 2.0, d / 2.0));
                    pushRoof({E1, W2, R1}, Vec3(0.0, w / 2.0, -d / 2.0));
                }
            }
        } else if (n.type == PascalNodeType::Door) {
            const double doorBase = base + n.elevation + n.position.y;
            double dh = n.height;
            if (env.cutaway) dh = qMin(dh, 1.25);
            const QPointF pos(n.position.x, n.position.z);
            const QColor frame = n.material == QStringLiteral("metal_black") ? QColor(QStringLiteral("#3f3f46")) : QColor(QStringLiteral("#3b322b"));
            addBox(pos, n.rotation, n.width + 0.12, 0.16, doorBase, doorBase + dh + 0.05, frame, nodeId, 1, 1.0, true);
            addBox(pos, n.rotation, qMax(0.1, n.width - 0.08), 0.2, doorBase + 0.01, doorBase + dh, baseColor, nodeId, 1, 1.0, true);
            if (n.width < 1.6 && dh > 1.0) {
                const QPointF off = rotatedOffset(n.width * 0.32, 0.0, n.rotation);
                addBox(QPointF(pos.x() + off.x(), pos.y() + off.y()), n.rotation, 0.04, 0.25, doorBase + 0.95, doorBase + 1.06, QColor(QStringLiteral("#d4d4d8")), nodeId, 1, 1.0, true);
            }
        } else if (n.type == PascalNodeType::Window) {
            if (env.cutaway) continue;
            const double winBase = base + n.elevation + n.position.y + qMax(0.0, n.sill);
            const QPointF pos(n.position.x, n.position.z);
            const QColor frame(QStringLiteral("#e4e4e7"));
            addBox(pos, n.rotation, n.width + 0.12, 0.14, winBase - 0.05, winBase + n.height + 0.05, frame, nodeId, 1, 1.0, true);
            addBox(pos, n.rotation, qMax(0.1, n.width - 0.06), 0.18, winBase, winBase + n.height, QColor(QStringLiteral("#9ec9d8")), nodeId, 1, 0.55, true);
            if (n.width >= 1.2)
                addBox(pos, n.rotation, 0.055, 0.22, winBase, winBase + n.height, frame, nodeId, 1, 1.0, true);
            addBox(pos, n.rotation, qMax(0.1, n.width - 0.06), 0.22, winBase + n.height * 0.5 - 0.03, winBase + n.height * 0.5 + 0.03, frame, nodeId, 1, 1.0, true);
        } else if (n.type == PascalNodeType::Column) {
            const QPointF pos(n.position.x, n.position.z);
            const double colBase = base + n.elevation;
            addBox(pos, n.rotation, n.width, n.depth, colBase, colBase + n.height, baseColor, nodeId, 1, 1.0, true);
            addBox(pos, n.rotation, n.width + 0.1, n.depth + 0.1, colBase + n.height - 0.12, colBase + n.height, baseColor.lighter(110), nodeId, 1, 1.0, true);
            addBox(pos, n.rotation, n.width + 0.1, n.depth + 0.1, colBase, colBase + 0.12, baseColor.darker(110), nodeId, 1, 1.0, true);
        } else if (n.type == PascalNodeType::Stair) {
            const QPointF pos(n.position.x, n.position.z);
            const double stairBase = base + n.elevation;
            const int steps = qBound(3, n.segments > 0 ? n.segments : 12, 16);
            const double stepH = n.height / steps;
            const double tread = n.depth / steps;
            for (int i = 0; i < steps; ++i) {
                const double oz = -n.depth / 2.0 + (i + 0.5) * tread;
                const QPointF off = rotatedOffset(0.0, oz, n.rotation);
                addBox(QPointF(pos.x() + off.x(), pos.y() + off.y()), n.rotation, n.width, tread * 0.96,
                       stairBase, stairBase + (i + 1) * stepH, baseColor, nodeId, 1, 1.0, true);
            }
        } else if (n.type == PascalNodeType::Furniture) {
            if (!env.showFurniture) continue;
            const double furnBase = base + n.elevation + n.position.y;
            addFurniture(n, furnBase);
        } else if (n.type == PascalNodeType::Tree) {
            const QPointF pos(n.position.x, n.position.z);
            const double treeBase = base + n.elevation;
            const double trunkH = n.height * 0.42;
            addBox(pos, 0.0, qMax(0.16, n.width * 0.09), qMax(0.16, n.depth * 0.09), treeBase, treeBase + trunkH,
                   QColor(QStringLiteral("#6b4b34")), nodeId, 1, 1.0, true);
            addCone(pos, n.width * 0.5, treeBase + trunkH * 0.65, treeBase + n.height * 0.78, n.segments > 4 ? n.segments : 8, baseColor, nodeId, 1, 1.0);
            addCone(pos, n.width * 0.36, treeBase + n.height * 0.52, treeBase + n.height, n.segments > 4 ? n.segments : 8, baseColor.lighter(112), nodeId, 1, 1.0);
        } else if (n.type == PascalNodeType::Fence) {
            const double length = std::hypot(n.end.x() - n.start.x(), n.end.y() - n.start.y());
            if (length < 0.05) continue;
            const QPointF u((n.end.x() - n.start.x()) / length, (n.end.y() - n.start.y()) / length);
            const double angle = radToDeg(std::atan2(u.y(), u.x()));
            const QPointF mid((n.start.x() + n.end.x()) / 2.0, (n.start.y() + n.end.y()) / 2.0);
            const double fenceBase = base + n.elevation;
            addBox(mid, angle, length, 0.07, fenceBase + 0.34, fenceBase + 0.46, baseColor, nodeId, 1, 1.0, true);
            addBox(mid, angle, length, 0.07, fenceBase + 0.78, fenceBase + 0.9, baseColor, nodeId, 1, 1.0, true);
            const int posts = qMax(2, int(std::ceil(length / 1.5)) + 1);
            for (int i = 0; i < posts; ++i) {
                const double t = posts > 1 ? double(i) / (posts - 1) : 0.0;
                const QPointF pp(n.start.x() + u.x() * length * t, n.start.y() + u.y() * length * t);
                addBox(pp, angle, 0.13, 0.13, fenceBase, fenceBase + n.height, baseColor.darker(112), nodeId, 1, 1.0, true);
            }
        }
    }

    std::sort(faces.begin(), faces.end(), [](const Face& a, const Face& b) {
        if (a.layer != b.layer) return a.layer < b.layer;
        if (a.layer == 0 && std::abs(a.elevation - b.elevation) > 1e-3) return a.elevation < b.elevation;
        return a.depth > b.depth;
    });

    for (const Face& face : faces) {
        QPolygonF poly;
        if (!projectPoly(face.pts, &poly, nullptr)) continue;
        QColor fill = face.color;
        const bool sel = !selectedId.isEmpty() && face.nodeId == selectedId;
        const bool hov = !hoveredNodeId_.isEmpty() && face.nodeId == hoveredNodeId_;
        if (sel) fill = fill.lighter(112);
        else if (hov) fill = fill.lighter(106);
        QPen pen;
        if (sel) pen = QPen(accent_, 2.0);
        else if (hov) pen = QPen(withAlpha(accent_, 190), 1.4);
        else pen = QPen(QColor(8, 9, 12, 38), 0.8);
        painter.setPen(pen);
        painter.setBrush(fill);
        painter.drawPolygon(poly);
        if (!face.nodeId.isEmpty()) {
            QPainterPath path;
            path.addPolygon(poly);
            path.closeSubpath();
            hitRegions_.append({face.nodeId, path});
        }
    }

    const double activeBase = levelBaseFor(doc_->activeLevelId());
    auto drawPlanLine3D = [&](const QPointF& a, const QPointF& b, const QPen& pen, double y) {
        QPointF sa, sb;
        if (!project3D(Vec3(a.x(), y, a.y()), &sa) || !project3D(Vec3(b.x(), y, b.y()), &sb)) return;
        painter.setPen(pen);
        painter.drawLine(sa, sb);
    };

    const bool show3DRoomLabels = env.showRoomLabels && (env.cutaway || env.xray || !env.showRoof);
    if (show3DRoomLabels) {
        QVector<const PascalNode*> labelRooms;
        for (const PascalNode& n : scene.nodes) {
            if (n.type != PascalNodeType::Room || !n.visible || !levelVisible(n.levelId)) continue;
            if (n.id == selectedId) continue;
            labelRooms.append(&n);
        }
        std::sort(labelRooms.begin(), labelRooms.end(), [](const PascalNode* a, const PascalNode* b) {
            return a->area > b->area;
        });
        QVector<QRectF> placed;
        const QRectF viewRect = rect().adjusted(6.0, 6.0, -6.0, -6.0);
        for (const PascalNode* n : labelRooms) {
            QPointF center(n->position.x, n->position.z);
            if (n->footprint.size() >= 3) {
                center = QPointF(0, 0);
                for (const QPointF& p : n->footprint) center += p;
                center /= double(n->footprint.size());
            }
            const double base = levelBaseFor(n->levelId);
            QPointF sp;
            if (!project3D(Vec3(center.x(), base + 0.6, center.y()), &sp)) continue;
            const QString subtitle = n->area > 0.0 ? QStringLiteral("%1 m²").arg(n->area, 0, 'f', 1) : QString();
            const QRectF bounds = pillBounds(sp, n->name, subtitle, true);
            if (!viewRect.contains(bounds)) continue;
            bool collides = false;
            for (const QRectF& r : placed) {
                if (r.adjusted(-2.0, -2.0, 2.0, 2.0).intersects(bounds)) { collides = true; break; }
            }
            if (collides) continue;
            placed.append(bounds);
            drawPill(painter, sp, n->name, subtitle, false, true);
        }
    }

    if (const PascalNode* sel = doc_->selectedNode()) {
        if (sel->visible && levelVisible(sel->levelId)) {
            QPointF c(sel->position.x, sel->position.z);
            if (sel->type == PascalNodeType::Wall) c = QPointF((sel->start.x() + sel->end.x()) / 2.0, (sel->start.y() + sel->end.y()) / 2.0);
            else if (!sel->footprint.isEmpty()) {
                c = QPointF(0, 0);
                for (const QPointF& p : sel->footprint) c += p;
                c /= double(sel->footprint.size());
            }
            const double base = levelBaseFor(sel->levelId);
            QPointF sp;
            if (project3D(Vec3(c.x(), base + qMin(sel->height * 0.6 + 0.4, 2.4), c.y()), &sp)) {
                QString dims;
                if (sel->type == PascalNodeType::Wall) {
                    dims = QStringLiteral("%1 m · h %2 m").arg(std::hypot(sel->end.x() - sel->start.x(), sel->end.y() - sel->start.y()), 0, 'f', 2).arg(sel->height, 0, 'f', 1);
                } else if (sel->type == PascalNodeType::Room) {
                    dims = QStringLiteral("%1 × %2 m · %3 m²").arg(sel->width, 0, 'f', 1).arg(sel->depth, 0, 'f', 1).arg(sel->area, 0, 'f', 1);
                } else if (sel->type == PascalNodeType::Door || sel->type == PascalNodeType::Window) {
                    dims = QStringLiteral("%1 × %2 m").arg(sel->width, 0, 'f', 2).arg(sel->height, 0, 'f', 2);
                } else {
                    dims = QStringLiteral("%1 × %2 × %3 m").arg(sel->width, 0, 'f', 1).arg(sel->depth, 0, 'f', 1).arg(sel->height, 0, 'f', 1);
                }
                drawPill(painter, sp + QPointF(0, -26), sel->name, dims, true);
            }
        }
    }

    if (measureWaiting_ || hasMeasure_) {
        const QPointF end = measureWaiting_ ? hoverPlan_ : measureEnd_;
        if (std::isfinite(measureStart_.x()) && std::isfinite(end.x()) && std::abs(measureStart_.x()) < 5000 && std::abs(end.x()) < 5000) {
            const double y = activeBase + 0.06;
            const QColor mc(QStringLiteral("#fbbf24"));
            drawPlanLine3D(measureStart_, end, QPen(mc, 2.0, Qt::DashLine), y);
            QPointF sa, sb;
            if (project3D(Vec3(measureStart_.x(), y, measureStart_.y()), &sa) && project3D(Vec3(end.x(), y, end.y()), &sb)) {
                painter.setPen(QPen(mc, 2.0));
                painter.setBrush(mc);
                painter.drawEllipse(sa, 4.0, 4.0);
                painter.drawEllipse(sb, 4.0, 4.0);
                const double dist = std::hypot(end.x() - measureStart_.x(), end.y() - measureStart_.y());
                drawPill(painter, (sa + sb) / 2.0 + QPointF(0, -18), QStringLiteral("%1 m").arg(dist, 0, 'f', 2), QString(), true);
            }
        }
    }

    const QColor accent = accent_;
    const double previewY = activeBase + 0.05;
    if (hasFirstPoint_ && (tool_ == QStringLiteral("wall") || tool_ == QStringLiteral("fence"))) {
        drawPlanLine3D(firstPoint_, currentPlan_, QPen(accent, 2.2, Qt::DashLine), previewY);
        QPointF sa, sb;
        if (project3D(Vec3(firstPoint_.x(), previewY, firstPoint_.y()), &sa) && project3D(Vec3(currentPlan_.x(), previewY, currentPlan_.y()), &sb)) {
            painter.setPen(QPen(accent, 2.0));
            painter.setBrush(accent);
            painter.drawEllipse(sa, 4.5, 4.5);
            const double dist = std::hypot(currentPlan_.x() - firstPoint_.x(), currentPlan_.y() - firstPoint_.y());
            drawPill(painter, (sa + sb) / 2.0 + QPointF(0, -16), QStringLiteral("%1 m").arg(dist, 0, 'f', 2), QString(), true);
        }
    }
    if (mouseDown_ && (tool_ == QStringLiteral("room") || tool_ == QStringLiteral("slab"))) {
        const double x1 = qMin(pressPlan_.x(), currentPlan_.x()), x2 = qMax(pressPlan_.x(), currentPlan_.x());
        const double z1 = qMin(pressPlan_.y(), currentPlan_.y()), z2 = qMax(pressPlan_.y(), currentPlan_.y());
        QVector<Vec3> pts{Vec3(x1, previewY, z1), Vec3(x2, previewY, z1), Vec3(x2, previewY, z2), Vec3(x1, previewY, z2)};
        QPolygonF poly;
        if (projectPoly(pts, &poly, nullptr)) {
            painter.setPen(QPen(accent, 2.0, Qt::DashLine));
            painter.setBrush(withAlpha(accent, 45));
            painter.drawPolygon(poly);
            drawPill(painter, poly.boundingRect().center(), QStringLiteral("%1 × %2 m").arg(x2 - x1, 0, 'f', 2).arg(z2 - z1, 0, 'f', 2), QString(), true);
        }
    }
    if (!mouseDown_ && (tool_ == QStringLiteral("furniture") || tool_ == QStringLiteral("column")
                        || tool_ == QStringLiteral("tree") || tool_ == QStringLiteral("stair"))
        && std::abs(hoverPlan_.x()) < 5000 && std::isfinite(hoverPlan_.x())) {
        double gw = 0.32, gd = 0.32;
        if (tool_ == QStringLiteral("furniture")) {
            const PascalCatalogItem* item = pascalCatalogItem(furnitureItem_);
            gw = item ? item->width : 1.0;
            gd = item ? item->depth : 1.0;
        } else if (tool_ == QStringLiteral("tree")) { gw = 2.0; gd = 2.0; }
        else if (tool_ == QStringLiteral("stair")) { gw = 1.1; gd = 3.2; }
        QVector<Vec3> pts;
        for (const QPointF& off : {QPointF(-gw / 2, -gd / 2), QPointF(gw / 2, -gd / 2), QPointF(gw / 2, gd / 2), QPointF(-gw / 2, gd / 2)})
            pts.append(Vec3(hoverPlan_.x() + off.x(), previewY, hoverPlan_.y() + off.y()));
        QPolygonF poly;
        if (projectPoly(pts, &poly, nullptr)) {
            painter.setPen(QPen(withAlpha(accent, 220), 1.8, Qt::DashLine));
            painter.setBrush(withAlpha(accent, 35));
            painter.drawPolygon(poly);
        }
    }

    const QPointF gizmo(width() - 54.0, 54.0);
    painter.setPen(QPen(QColor(255, 255, 255, 22), 1.0));
    painter.setBrush(QColor(14, 16, 21, 190));
    painter.drawEllipse(gizmo, 30.0, 30.0);
    auto gizmoAxis = [&](const Vec3& axis, const QColor& color, const QString& label) {
        const QPointF tip = gizmo + QPointF(axis.dot(right) * 21.0, -axis.dot(up) * 21.0);
        painter.setPen(QPen(color, 2.0));
        painter.drawLine(gizmo, tip);
        QFont f = font();
        f.setPixelSize(9);
        f.setWeight(QFont::DemiBold);
        painter.setFont(f);
        painter.setPen(color.lighter(130));
        painter.drawText(QRectF(tip.x() - 7, tip.y() - 7, 14, 14), Qt::AlignCenter, label);
    };
    gizmoAxis(Vec3(1, 0, 0), QColor(QStringLiteral("#f87171")), QStringLiteral("X"));
    gizmoAxis(Vec3(0, 1, 0), QColor(QStringLiteral("#4ade80")), QStringLiteral("Y"));
    gizmoAxis(Vec3(0, 0, 1), QColor(QStringLiteral("#60a5fa")), QStringLiteral("Z"));

    bool hasContent = false;
    for (const PascalNode& n : scene.nodes)
        if (n.type == PascalNodeType::Room || n.type == PascalNodeType::Wall) { hasContent = true; break; }
    if (!hasContent) {
        QFont f = font();
        f.setPixelSize(18);
        f.setWeight(QFont::DemiBold);
        painter.setFont(f);
        painter.setPen(kTextPrimary);
        painter.drawText(QRectF(0, height() / 2.0 - 34, width(), 28), Qt::AlignCenter, QStringLiteral("Start shaping your space"));
        f.setPixelSize(11);
        f.setWeight(QFont::Normal);
        painter.setFont(f);
        painter.setPen(kTextMuted);
        painter.drawText(QRectF(0, height() / 2.0 + 2, width(), 22), Qt::AlignCenter,
                         QStringLiteral("Pick a tool on the left, describe your project with AI, or choose a template."));
    }
}

void PascalViewport::paintScene2D(QPainter& painter)
{
    const PascalSceneData& scene = doc_->scene();
    const PascalEnvironment& env = scene.environment;
    const QString selectedId = doc_->selectedId();
    const QString activeLevelId = doc_->activeLevelId();
    const double activeBase = doc_->activeLevel().elevation;
    const double S = scale2D_;

    auto toS = [&](const QPointF& plan) { return projectPlan(plan); };
    const bool mapActive = mapContextActive();
    if (mapActive) drawMapContext2D(painter, scene);

    // site terrain
    for (const PascalNode& n : scene.nodes) {
        if (n.type != PascalNodeType::Site || !n.visible || n.footprint.size() < 3) continue;
        QPolygonF poly;
        for (const QPointF& p : n.footprint) poly << toS(p);
        if (mapActive) {
            painter.setPen(QPen(QColor(252, 199, 115, 185), 1.4, Qt::DashLine));
            painter.setBrush(Qt::NoBrush);
            painter.drawPolygon(poly);
        } else {
            painter.setPen(QPen(QColor(255, 255, 255, 22), 1.0));
            painter.setBrush(shadeColor(materialColor(n.material), 0.58));
            painter.drawPolygon(poly);
        }
    }

    // grid
    if (gridVisible_ && !mapActive) {
        const double xMin = target2D_.x() - width() / (2.0 * S);
        const double xMax = target2D_.x() + width() / (2.0 * S);
        const double zMin = target2D_.y() - height() / (2.0 * S);
        const double zMax = target2D_.y() + height() / (2.0 * S);
        const double step = S >= 18.0 ? 1.0 : (S >= 8.0 ? 2.0 : 5.0);
        const double startX = std::floor(xMin / step) * step;
        const double startZ = std::floor(zMin / step) * step;
        for (double x = startX; x <= xMax + 0.001; x += step) {
            const bool major = qRound(std::abs(x) / step) % 5 == 0;
            painter.setPen(QPen(major ? kGridMajor : kGridMinor, major ? 1.1 : 0.8));
            const double sx = projectPlan(QPointF(x, 0)).x();
            painter.drawLine(QPointF(sx, 0), QPointF(sx, height()));
        }
        for (double z = startZ; z <= zMax + 0.001; z += step) {
            const bool major = qRound(std::abs(z) / step) % 5 == 0;
            painter.setPen(QPen(major ? kGridMajor : kGridMinor, major ? 1.1 : 0.8));
            const double sy = projectPlan(QPointF(0, z)).y();
            painter.drawLine(QPointF(0, sy), QPointF(width(), sy));
        }
    }

    const QVector<PascalNode> activeNodes = [&]() {
        QVector<PascalNode> out;
        for (const PascalNode& n : scene.nodes)
            if ((n.levelId == activeLevelId || n.levelId.isEmpty()) && n.type != PascalNodeType::Site) out.append(n);
        return out;
    }();

    auto appendRectHit = [&](const QString& id, const QPointF& centerPlan, double rotation, double w, double d) {
        const QPointF c = toS(centerPlan);
        QTransform tr;
        tr.translate(c.x(), c.y());
        tr.rotate(rotation);
        QPainterPath local;
        local.addRect(-w * S / 2.0, -d * S / 2.0, w * S, d * S);
        hitRegions_.append({id, tr.map(local)});
    };

    // slabs
    for (const PascalNode& n : activeNodes) {
        if (n.type != PascalNodeType::Slab || !n.visible || n.footprint.size() < 3) continue;
        if (n.extra.value(QStringLiteral("canopy")).toBool()) continue;
        QPolygonF poly;
        for (const QPointF& p : n.footprint) poly << toS(p);
        const QColor base = materialColor(n.material);
        const bool pool = n.extra.value(QStringLiteral("pool")).toBool() || n.name.toLower().contains(QStringLiteral("pool"));
        QColor fill = pool ? QColor(QStringLiteral("#3b9bc4")) : base;
        fill.setAlpha(pool ? 210 : 120);
        painter.setPen(QPen(withAlpha(base.lighter(130), 180), 1.0));
        painter.setBrush(fill);
        painter.drawPolygon(poly);
        if (pool) {
            painter.setPen(QPen(QColor(255, 255, 255, 65), 1.0));
            const QRectF r = poly.boundingRect();
            for (int i = 1; i <= 2; ++i) {
                const double y = r.top() + r.height() * i / 3.0;
                painter.drawLine(QPointF(r.left() + r.width() * 0.15, y), QPointF(r.left() + r.width() * 0.35, y));
                painter.drawLine(QPointF(r.left() + r.width() * 0.55, y), QPointF(r.left() + r.width() * 0.85, y));
            }
        }
        QPainterPath path;
        path.addPolygon(poly);
        path.closeSubpath();
        hitRegions_.append({n.id, path});
    }

    // rooms
    for (const PascalNode& n : activeNodes) {
        if (n.type != PascalNodeType::Room || !n.visible || n.footprint.size() < 3) continue;
        QPolygonF poly;
        for (const QPointF& p : n.footprint) poly << toS(p);
        const QColor base = materialColor(n.material);
        QColor fill = base;
        fill.setAlpha(118);
        const bool sel = n.id == selectedId;
        const bool hov = n.id == hoveredNodeId_;
        painter.setPen(QPen(sel ? accent_ : (hov ? withAlpha(accent_, 190) : withAlpha(base.lighter(135), 210)), sel ? 2.0 : 1.0));
        painter.setBrush(fill);
        painter.drawPolygon(poly);
        QPainterPath path;
        path.addPolygon(poly);
        path.closeSubpath();
        hitRegions_.append({n.id, path});
    }

    // furniture
    auto drawFurniture2D = [&](const PascalNode& n) {
        const QPointF center = toS(QPointF(n.position.x, n.position.z));
        const double W = qMax(3.0, n.width * S);
        const double D = qMax(3.0, n.depth * S);
        QTransform tr;
        tr.translate(center.x(), center.y());
        tr.rotate(n.rotation);
        QPainterPath local;
        local.addRect(-W / 2.0, -D / 2.0, W, D);
        hitRegions_.append({n.id, tr.map(local)});
        const bool sel = n.id == selectedId;
        const bool hov = n.id == hoveredNodeId_;
        const QColor base = materialColor(n.material);
        const QColor ink(9, 10, 13, 110);
        painter.save();
        painter.setTransform(tr, true);
        painter.setRenderHint(QPainter::Antialiasing, true);
        const QString& t = n.itemType;
        const QRectF r(-W / 2.0, -D / 2.0, W, D);
        const double rad = qMin(4.0, qMin(W, D) * 0.16);
        auto fillRect = [&](const QRectF& rect, const QColor& c, const QColor& stroke = QColor(), double lw = 1.0, double radius = 0.0) {
            painter.setBrush(c);
            painter.setPen(stroke.isValid() ? QPen(stroke, lw) : QPen(ink, lw));
            if (radius > 0.0) painter.drawRoundedRect(rect, radius, radius);
            else painter.drawRect(rect);
        };
        if (W < 6.0 || D < 6.0) {
            fillRect(r, withAlpha(base, 230));
        } else if (t == QStringLiteral("rug")) {
            painter.setPen(QPen(withAlpha(base.lighter(120), 160), 1.0));
            painter.setBrush(withAlpha(base, 210));
            painter.drawRoundedRect(r, 3.0, 3.0);
            painter.setPen(QPen(withAlpha(base.darker(135), 150), 1.0, Qt::DashLine));
            painter.setBrush(Qt::NoBrush);
            painter.drawRoundedRect(r.adjusted(4, 4, -4, -4), 2.0, 2.0);
        } else if (t == QStringLiteral("sofa") || t == QStringLiteral("armchair") || t == QStringLiteral("lounge_chair") || t == QStringLiteral("bean_bag")) {
            if (t == QStringLiteral("bean_bag")) {
                painter.setBrush(withAlpha(base, 235));
                painter.setPen(QPen(ink, 1.0));
                painter.drawEllipse(r.adjusted(1, 1, -1, -1));
                painter.setPen(QPen(withAlpha(base.darker(130), 150), 1.0));
                painter.drawArc(r.adjusted(W * 0.18, D * 0.18, -W * 0.18, -D * 0.18), 20 * 16, 140 * 16);
            } else {
                fillRect(r, withAlpha(base, 235), ink, 1.0, rad);
                const double back = qMax(3.0, D * 0.24);
                fillRect(QRectF(-W / 2.0, -D / 2.0, W, back), base.darker(118), ink, 0.8, rad);
                const double arm = qMax(2.0, W * 0.09);
                fillRect(QRectF(-W / 2.0, -D / 2.0 + back, arm, D - back), base.darker(110), ink, 0.8, 2.0);
                fillRect(QRectF(W / 2.0 - arm, -D / 2.0 + back, arm, D - back), base.darker(110), ink, 0.8, 2.0);
                const int cushions = W > 34 ? 3 : (W > 22 ? 2 : 1);
                painter.setPen(QPen(withAlpha(base.darker(145), 130), 1.0));
                const double innerL = -W / 2.0 + arm + 2;
                const double innerW = W - 2 * arm - 4;
                for (int i = 1; i < cushions; ++i)
                    painter.drawLine(QPointF(innerL + innerW * i / cushions, -D / 2.0 + back + 1), QPointF(innerL + innerW * i / cushions, D / 2.0 - 2));
            }
        } else if (t == QStringLiteral("office_chair") || t == QStringLiteral("dining_chair") || t == QStringLiteral("conference_chair")
                   || t == QStringLiteral("cafe_chair") || t == QStringLiteral("waiting_chair")) {
            const double back = qMax(2.0, D * 0.2);
            fillRect(r.adjusted(0.5, 0.5, -0.5, -0.5), withAlpha(base, 232), ink, 1.0, rad);
            fillRect(QRectF(-W / 2.0, -D / 2.0, W, back), base.darker(118), ink, 0.8, 2.0);
            if (t == QStringLiteral("office_chair")) {
                painter.setPen(QPen(withAlpha(base.darker(140), 140), 1.0));
                painter.drawLine(QPointF(-W * 0.28, D * 0.18), QPointF(W * 0.28, D * 0.18));
            }
        } else if (t == QStringLiteral("stool")) {
            painter.setBrush(withAlpha(base, 232));
            painter.setPen(QPen(ink, 1.0));
            painter.drawEllipse(r.adjusted(1, 1, -1, -1));
        } else if (t == QStringLiteral("bed_double") || t == QStringLiteral("bed_single") || t == QStringLiteral("exam_bed")
                   || t == QStringLiteral("bunk_bed") || t == QStringLiteral("crib")) {
            fillRect(r, withAlpha(base, 235), ink, 1.0, 2.0);
            const double head = qMax(2.5, D * 0.13);
            fillRect(QRectF(-W / 2.0, -D / 2.0, W, head), base.darker(125), ink, 0.8, 1.5);
            if (W > 24) {
                fillRect(QRectF(-W * 0.38, -D / 2.0 + head + 1.5, W * 0.32, D * 0.16), QColor(QStringLiteral("#f5f2eb")), ink, 0.6, 2.0);
                fillRect(QRectF(W * 0.06, -D / 2.0 + head + 1.5, W * 0.32, D * 0.16), QColor(QStringLiteral("#f5f2eb")), ink, 0.6, 2.0);
            } else {
                fillRect(QRectF(-W * 0.3, -D / 2.0 + head + 1.5, W * 0.6, D * 0.16), QColor(QStringLiteral("#f5f2eb")), ink, 0.6, 2.0);
            }
            painter.setPen(QPen(withAlpha(base.darker(140), 140), 1.0));
            painter.drawLine(QPointF(-W / 2.0 + 2, -D / 2.0 + head + D * 0.24), QPointF(W / 2.0 - 2, -D / 2.0 + head + D * 0.24));
        } else if (t == QStringLiteral("bookshelf") || t == QStringLiteral("display_shelf")) {
            fillRect(r, withAlpha(base, 235), ink, 1.0, 1.5);
            painter.setPen(QPen(withAlpha(base.darker(150), 150), 1.0));
            for (int i = 1; i < 4; ++i) {
                const double y = -D / 2.0 + D * i / 4.0;
                painter.drawLine(QPointF(-W / 2.0 + 1.5, y), QPointF(W / 2.0 - 1.5, y));
            }
            painter.setPen(QPen(withAlpha(QColor(QStringLiteral("#c06c4e")), 220), qMax(1.5, D * 0.12)));
            painter.drawLine(QPointF(-W * 0.28, -D * 0.2), QPointF(-W * 0.28, D * 0.2));
            painter.setPen(QPen(withAlpha(QColor(QStringLiteral("#71869b")), 220), qMax(1.5, D * 0.12)));
            painter.drawLine(QPointF(W * 0.12, -D * 0.16), QPointF(W * 0.12, D * 0.22));
        } else if (t == QStringLiteral("wardrobe") || t == QStringLiteral("cabinet") || t == QStringLiteral("locker")
                   || t == QStringLiteral("fridge") || t == QStringLiteral("filing_cabinet") || t == QStringLiteral("safe")) {
            fillRect(r, withAlpha(base, 235), ink, 1.0, 1.5);
            painter.setPen(QPen(withAlpha(base.darker(145), 150), 1.0));
            if (t == QStringLiteral("wardrobe") || t == QStringLiteral("cabinet") || t == QStringLiteral("fridge")) {
                painter.drawLine(QPointF(0, -D / 2.0 + 1.5), QPointF(0, D / 2.0 - 1.5));
                painter.setPen(QPen(QColor(9, 10, 13, 170), 1.5));
                painter.drawPoint(QPointF(-2.5, 0));
                painter.drawPoint(QPointF(2.5, 0));
            } else {
                painter.drawLine(QPointF(-W / 2.0 + 2, D * 0.12), QPointF(W / 2.0 - 2, D * 0.12));
            }
        } else if (t == QStringLiteral("counter") || t == QStringLiteral("island") || t == QStringLiteral("bar_counter")
                   || t == QStringLiteral("sink_unit") || t == QStringLiteral("stove") || t == QStringLiteral("tv_unit")
                   || t == QStringLiteral("sideboard")) {
            fillRect(r, withAlpha(base, 235), ink, 1.0, 2.0);
            if (t == QStringLiteral("sink_unit") || t == QStringLiteral("counter")) {
                painter.setPen(QPen(withAlpha(base.darker(160), 180), 1.0));
                painter.setBrush(QColor(210, 225, 232, 180));
                const QRectF basin(W * 0.08, -D * 0.22, W * 0.3, D * 0.44);
                painter.drawEllipse(basin);
                if (t == QStringLiteral("sink_unit")) {
                    painter.setPen(QPen(QColor(40, 44, 52, 220), 1.5));
                    painter.drawLine(QPointF(basin.left() + 2, basin.top() - 2), QPointF(basin.left() + 2, basin.top() - 5));
                }
            } else if (t == QStringLiteral("stove")) {
                painter.setPen(QPen(QColor(20, 22, 26, 200), 1.0));
                painter.setBrush(QColor(50, 54, 62, 180));
                for (double ox : {-W * 0.22, W * 0.22})
                    for (double oy : {-D * 0.2, D * 0.2})
                        painter.drawEllipse(QPointF(ox, oy), qMax(1.5, W * 0.1), qMax(1.5, D * 0.16));
            }
        } else if (t == QStringLiteral("coffee_table") || t == QStringLiteral("dining_table") || t == QStringLiteral("meeting_table")
                   || t == QStringLiteral("conference_table") || t == QStringLiteral("desk") || t == QStringLiteral("student_desk")
                   || t == QStringLiteral("cafe_table") || t == QStringLiteral("side_table") || t == QStringLiteral("lab_bench")
                   || t == QStringLiteral("reception_desk")) {
            fillRect(r, withAlpha(base.lighter(108), 235), ink, 1.0, t == QStringLiteral("cafe_table") || t == QStringLiteral("side_table") ? W / 2.0 : rad);
            painter.setPen(QPen(withAlpha(base.darker(140), 140), 1.0));
            painter.setBrush(Qt::NoBrush);
            if (t == QStringLiteral("reception_desk")) {
                painter.drawRoundedRect(r.adjusted(W * 0.06, D * 0.1, -W * 0.06, -D * 0.28), 2.0, 2.0);
            } else if (t == QStringLiteral("cafe_table") || t == QStringLiteral("side_table")) {
                painter.drawEllipse(r.adjusted(W * 0.16, D * 0.16, -W * 0.16, -D * 0.16));
            } else {
                painter.drawRect(r.adjusted(2.5, 2.5, -2.5, -2.5));
            }
        } else if (t == QStringLiteral("bathtub")) {
            fillRect(r, withAlpha(base, 235), ink, 1.0, qMin(W, D) * 0.28);
            painter.setPen(QPen(withAlpha(base.darker(160), 180), 1.0));
            painter.setBrush(QColor(158, 201, 216, 200));
            painter.drawRoundedRect(r.adjusted(W * 0.08, D * 0.18, -W * 0.08, -D * 0.18), qMin(W, D) * 0.2, qMin(W, D) * 0.2);
            painter.setPen(QPen(QColor(40, 44, 52, 220), 1.5));
            painter.drawLine(QPointF(-W * 0.42, 0), QPointF(-W * 0.38, 0));
        } else if (t == QStringLiteral("shower")) {
            fillRect(r, QColor(158, 201, 216, 130), ink, 1.0, 1.5);
            painter.setPen(QPen(QColor(220, 238, 245, 160), 1.0));
            painter.drawLine(r.topLeft(), r.bottomRight());
            painter.drawLine(r.topRight(), r.bottomLeft());
            painter.setPen(QPen(QColor(60, 66, 76, 200), 2.0));
            painter.setBrush(Qt::NoBrush);
            painter.drawRect(r);
        } else if (t == QStringLiteral("toilet")) {
            fillRect(QRectF(-W / 2.0, -D / 2.0, W, D * 0.3), withAlpha(base, 235), ink, 1.0, 2.0);
            painter.setBrush(withAlpha(base.lighter(106), 235));
            painter.setPen(QPen(ink, 1.0));
            painter.drawEllipse(QRectF(-W * 0.45, -D * 0.18, W * 0.9, D * 0.64));
            painter.setBrush(QColor(231, 229, 228, 220));
            painter.setPen(QPen(ink, 0.7));
            painter.drawEllipse(QRectF(-W * 0.32, -D * 0.08, W * 0.64, D * 0.44));
        } else if (t == QStringLiteral("sink")) {
            painter.setBrush(withAlpha(base, 235));
            painter.setPen(QPen(ink, 1.0));
            painter.drawEllipse(QRectF(-W / 2.0, -D / 2.0, W, D));
            painter.setBrush(QColor(200, 218, 226, 200));
            painter.setPen(QPen(ink, 0.7));
            painter.drawEllipse(QRectF(-W * 0.32, -D * 0.3, W * 0.64, D * 0.6));
            painter.setPen(QPen(QColor(40, 44, 52, 220), 1.5));
            painter.drawLine(QPointF(0, -D * 0.5), QPointF(0, -D * 0.32));
        } else if (t == QStringLiteral("towel_radiator")) {
            fillRect(r, withAlpha(base, 235), ink, 1.0, 1.0);
            painter.setPen(QPen(withAlpha(base.darker(140), 150), 1.0));
            for (int i = 1; i < 4; ++i)
                painter.drawLine(QPointF(-W / 2.0 + 1.5, -D / 2.0 + D * i / 4.0), QPointF(W / 2.0 - 1.5, -D / 2.0 + D * i / 4.0));
        } else if (t == QStringLiteral("plant") || t == QStringLiteral("planter")) {
            const double radP = qMin(W, D) * 0.42;
            painter.setPen(QPen(QColor(12, 14, 18, 120), 1.0));
            painter.setBrush(withAlpha(base, 235));
            painter.drawEllipse(QPointF(0, 0), radP, radP);
            painter.setBrush(withAlpha(base.lighter(114), 220));
            painter.setPen(Qt::NoPen);
            painter.drawEllipse(QPointF(-radP * 0.3, -radP * 0.25), radP * 0.48, radP * 0.48);
            painter.drawEllipse(QPointF(radP * 0.32, radP * 0.2), radP * 0.42, radP * 0.42);
            painter.setBrush(QColor(181, 103, 76, 230));
            painter.setPen(QPen(ink, 0.8));
            painter.drawEllipse(QPointF(0, 0), radP * 0.26, radP * 0.26);
        } else if (t == QStringLiteral("floor_lamp") || t == QStringLiteral("table_lamp") || t == QStringLiteral("pendant")) {
            painter.setPen(QPen(ink, 1.0));
            painter.setBrush(withAlpha(base, 230));
            painter.drawEllipse(QPointF(0, 0), qMin(W, D) * 0.42, qMin(W, D) * 0.42);
            painter.setPen(QPen(withAlpha(base.lighter(125), 180), 1.0));
            painter.drawEllipse(QPointF(0, 0), qMin(W, D) * 0.22, qMin(W, D) * 0.22);
        } else if (t == QStringLiteral("tv")) {
            fillRect(r, QColor(24, 26, 30, 240), ink, 1.0, 1.5);
            fillRect(r.adjusted(1.5, 1.5, -1.5, -1.5), QColor(40, 52, 72, 220), ink, 0.5, 1.0);
        } else if (t == QStringLiteral("fireplace")) {
            fillRect(r, withAlpha(base, 235), ink, 1.0, 2.0);
            fillRect(QRectF(-W * 0.28, -D * 0.2, W * 0.56, D * 0.5), QColor(28, 25, 23, 240), ink, 0.8, 1.5);
        } else if (t == QStringLiteral("car")) {
            fillRect(r, withAlpha(base, 235), ink, 1.0, qMin(W, D) * 0.26);
            painter.setPen(QPen(withAlpha(base.lighter(135), 170), 1.0));
            painter.setBrush(withAlpha(QColor(30, 34, 42, 230), 200));
            painter.drawRoundedRect(QRectF(-W * 0.24, -D * 0.36, W * 0.48, D * 0.72), 2.0, 2.0);
            painter.setPen(QPen(QColor(254, 243, 199, 220), 2.0));
            painter.drawLine(QPointF(-W * 0.32, D * 0.5), QPointF(-W * 0.2, D * 0.5));
            painter.drawLine(QPointF(W * 0.2, D * 0.5), QPointF(W * 0.32, D * 0.5));
        } else if (t == QStringLiteral("patio_umbrella")) {
            painter.setPen(QPen(ink, 1.0));
            painter.setBrush(withAlpha(base, 225));
            painter.drawEllipse(QPointF(0, 0), W * 0.46, D * 0.46);
            painter.setPen(QPen(withAlpha(base.darker(140), 170), 1.0));
            for (int i = 0; i < 8; ++i) {
                const double a = 2.0 * 3.14159265358979323846 * i / 8.0;
                painter.drawLine(QPointF(0, 0), QPointF(std::cos(a) * W * 0.46, std::sin(a) * D * 0.46));
            }
            painter.setBrush(withAlpha(base.darker(130), 230));
            painter.drawEllipse(QPointF(0, 0), 2.0, 2.0);
        } else if (t == QStringLiteral("sun_lounger")) {
            fillRect(r, withAlpha(base, 235), ink, 1.0, 2.0);
            fillRect(QRectF(-W / 2.0, -D / 2.0, W * 0.24, D), base.lighter(112), ink, 0.7, 2.0);
        } else if (t == QStringLiteral("whiteboard") || t == QStringLiteral("mirror") || t == QStringLiteral("art_frame")) {
            fillRect(r, withAlpha(base, 235), ink, 1.0, 1.0);
            fillRect(r.adjusted(1.5, 1.5, -1.5, -1.5), QColor(248, 250, 252, 220), ink, 0.5, 0.8);
        } else if (t == QStringLiteral("mannequin")) {
            painter.setBrush(withAlpha(base, 235));
            painter.setPen(QPen(ink, 1.0));
            painter.drawEllipse(QPointF(0, 0), qMin(W, D) * 0.42, qMin(W, D) * 0.42);
            painter.setBrush(base.darker(115));
            painter.drawEllipse(QPointF(0, -qMin(W, D) * 0.08), qMin(W, D) * 0.22, qMin(W, D) * 0.22);
        } else {
            fillRect(r, withAlpha(base, 232), ink, 1.0, rad);
            if (t == QStringLiteral("espresso_machine") || t == QStringLiteral("printer") || t == QStringLiteral("bbq_grill")
                || t == QStringLiteral("bike") || t == QStringLiteral("mailbox") || t == QStringLiteral("dishwasher")) {
                painter.setPen(QPen(withAlpha(base.darker(140), 150), 1.0));
                painter.drawLine(QPointF(-W * 0.3, 0), QPointF(W * 0.3, 0));
            }
        }
        if (sel || hov) {
            painter.setBrush(Qt::NoBrush);
            painter.setPen(QPen(sel ? accent_ : withAlpha(accent_, 190), sel ? 2.2 : 1.5));
            painter.drawRoundedRect(r.adjusted(-1.5, -1.5, 1.5, 1.5), rad + 1.0, rad + 1.0);
        }
        painter.restore();
    };

    if (env.showFurniture) {
        for (const PascalNode& n : activeNodes)
            if (n.type == PascalNodeType::Furniture && n.visible) drawFurniture2D(n);
    }

    // walls + openings
    QHash<QString, QVector<int>> openingsByWall;
    QSet<QString> wallIds;
    for (int i = 0; i < scene.nodes.size(); ++i) {
        const PascalNode& n = scene.nodes.at(i);
        if (n.type == PascalNodeType::Wall) wallIds.insert(n.id);
        if (n.type != PascalNodeType::Door && n.type != PascalNodeType::Window) continue;
        const QString wallId = n.extra.value(QStringLiteral("wallId")).toString();
        if (!wallId.isEmpty()) openingsByWall[wallId].append(i);
    }

    for (const PascalNode& n : activeNodes) {
        if (n.type != PascalNodeType::Wall || !n.visible) continue;
        const double length = std::hypot(n.end.x() - n.start.x(), n.end.y() - n.start.y());
        if (length < 0.02) continue;
        const QPointF u((n.end.x() - n.start.x()) / length, (n.end.y() - n.start.y()) / length);
        const double thickness = n.thickness > 0.001 ? n.thickness : 0.2;
        const double lw = qMax(3.0, thickness * S);
        struct Interval { double s0; double s1; int index; };
        QVector<Interval> intervals;
        for (int idx : openingsByWall.value(n.id)) {
            const PascalNode& op = scene.nodes.at(idx);
            if (!op.visible || op.levelId != n.levelId) continue;
            const double s = (op.position.x - n.start.x()) * u.x() + (op.position.z - n.start.y()) * u.y();
            const double s0 = qBound(0.0, s - op.width / 2.0, length);
            const double s1 = qBound(0.0, s + op.width / 2.0, length);
            if (s1 - s0 > 0.05) intervals.append({s0, s1, idx});
        }
        std::sort(intervals.begin(), intervals.end(), [](const Interval& a, const Interval& b) { return a.s0 < b.s0; });
        const bool sel = n.id == selectedId;
        const bool hov = n.id == hoveredNodeId_;
        const QColor wallFill = shadeColor(materialColor(n.material), 0.94);
        auto drawSeg = [&](double s0, double s1) {
            if (s1 - s0 < 0.025) return;
            const QPointF a = toS(QPointF(n.start.x() + u.x() * s0, n.start.y() + u.y() * s0));
            const QPointF b = toS(QPointF(n.start.x() + u.x() * s1, n.start.y() + u.y() * s1));
            painter.setPen(QPen(QColor(8, 9, 12, 225), lw + 2.6, Qt::SolidLine, Qt::FlatCap));
            painter.drawLine(a, b);
            painter.setPen(QPen(sel ? accent_ : (hov ? withAlpha(accent_, 200) : wallFill), lw, Qt::SolidLine, Qt::FlatCap));
            painter.drawLine(a, b);
        };
        double cursor = 0.0;
        for (const Interval& iv : intervals) {
            drawSeg(cursor, iv.s0);
            cursor = qMax(cursor, iv.s1);
        }
        drawSeg(cursor, length);
        QPainterPath wallPath;
        wallPath.moveTo(toS(n.start));
        wallPath.lineTo(toS(n.end));
        QPainterPathStroker stroker;
        stroker.setWidth(lw + 4.0);
        stroker.setCapStyle(Qt::FlatCap);
        hitRegions_.append({n.id, stroker.createStroke(wallPath)});
    }

    // opening symbols
    for (const PascalNode& n : activeNodes) {
        if ((n.type != PascalNodeType::Door && n.type != PascalNodeType::Window) || !n.visible) continue;
        const QString wallId = n.extra.value(QStringLiteral("wallId")).toString();
        const bool sel = n.id == selectedId;
        const bool hov = n.id == hoveredNodeId_;
        const double w = qMax(0.3, n.width);
        QTransform hitTr;
        const QPointF centerS = toS(QPointF(n.position.x, n.position.z));
        hitTr.translate(centerS.x(), centerS.y());
        hitTr.rotate(n.rotation);
        QPainterPath localHit;
        localHit.addRect(-w * S / 2.0 - 3.0, -7.0, w * S + 6.0, 14.0);
        hitRegions_.append({n.id, hitTr.map(localHit)});

        if (wallId.isEmpty() || !wallIds.contains(wallId)) {
            painter.save();
            painter.setTransform(hitTr, true);
            const QRectF r(-w * S / 2.0, -5.0, w * S, 10.0);
            painter.setPen(QPen(sel ? accent_ : QColor(QStringLiteral("#f59e0b")), 2.0));
            painter.setBrush(n.type == PascalNodeType::Door ? QColor(245, 158, 11, 160) : QColor(56, 189, 248, 160));
            painter.drawRoundedRect(r, 2.0, 2.0);
            painter.restore();
            continue;
        }
        const PascalNode* wall = doc_->node(wallId);
        if (!wall) continue;
        const double length = std::hypot(wall->end.x() - wall->start.x(), wall->end.y() - wall->start.y());
        if (length < 0.05) continue;
        const QPointF u((wall->end.x() - wall->start.x()) / length, (wall->end.y() - wall->start.y()) / length);
        const double s = (n.position.x - wall->start.x()) * u.x() + (n.position.z - wall->start.y()) * u.y();
        const double s0 = qBound(0.0, s - w / 2.0, length);
        const double s1 = qBound(0.0, s + w / 2.0, length);
        const QPointF a(wall->start.x() + u.x() * s0, wall->start.y() + u.y() * s0);
        const QPointF b(wall->start.x() + u.x() * s1, wall->start.y() + u.y() * s1);
        const QPointF normal(-u.y(), u.x());
        if (n.type == PascalNodeType::Door) {
            const QPointF hinge = a;
            const QPointF closed = hinge + u * w;
            const QPointF open = hinge + normal * w;
            if (w > 1.8) {
                painter.setPen(QPen(sel ? accent_ : QColor(QStringLiteral("#94a3b8")), 3.0));
                painter.drawLine(toS(a), toS(b));
                painter.setPen(QPen(withAlpha(QColor(QStringLiteral("#cbd5e1")), 180), 1.0));
                for (int i = 1; i <= 2; ++i) {
                    const QPointF p0 = a + (b - a) * (i / 3.0);
                    painter.drawLine(toS(p0 + normal * 0.08), toS(p0 - normal * 0.08));
                }
            } else {
                const QColor doorColor = sel ? accent_ : QColor(QStringLiteral("#d4a373"));
                painter.setPen(QPen(withAlpha(QColor(QStringLiteral("#e4e4e7")), 105), 1.2, Qt::DashLine));
                painter.setBrush(Qt::NoBrush);
                const QPointF hs = toS(hinge);
                const double a0 = std::atan2(closed.y() - hinge.y(), closed.x() - hinge.x());
                const double a1 = std::atan2(open.y() - hinge.y(), open.x() - hinge.x());
                QPolygonF arc;
                for (int k = 0; k <= 12; ++k) {
                    const double ang = a0 + (a1 - a0) * k / 12.0;
                    arc << toS(hinge + QPointF(std::cos(ang), std::sin(ang)) * w);
                }
                painter.setPen(QPen(withAlpha(QColor(QStringLiteral("#e4e4e7")), 105), 1.2, Qt::DashLine));
                painter.drawPolyline(arc);
                painter.setPen(QPen(doorColor, qMax(2.0, qMin(3.0, S * 0.07))));
                painter.drawLine(hs, toS(open));
                painter.setBrush(doorColor);
                painter.setPen(Qt::NoPen);
                painter.drawEllipse(hs, 2.2, 2.2);
            }
        } else {
            const QPointF pA = a, pB = b;
            const QColor glass = sel ? accent_ : QColor(QStringLiteral("#7dd3fc"));
            const QColor frame = QColor(QStringLiteral("#e4e4e7"));
            painter.setPen(QPen(frame, 1.4));
            painter.drawLine(toS(pA + normal * 0.05), toS(pB + normal * 0.05));
            painter.drawLine(toS(pA - normal * 0.05), toS(pB - normal * 0.05));
            painter.setPen(QPen(glass, 2.4));
            painter.drawLine(toS(pA), toS(pB));
            painter.setPen(QPen(frame, 1.2));
            painter.drawLine(toS(pA + normal * 0.09), toS(pA - normal * 0.09));
            painter.drawLine(toS(pB + normal * 0.09), toS(pB - normal * 0.09));
        }
        if (sel || hov) {
            painter.setPen(QPen(sel ? accent_ : withAlpha(accent_, 180), 1.6, sel ? Qt::SolidLine : Qt::DashLine));
            painter.setBrush(Qt::NoBrush);
            painter.drawEllipse(centerS, qMax(7.0, w * S * 0.55), qMax(7.0, w * S * 0.55));
        }
    }

    // columns, stairs, trees, fences
    for (const PascalNode& n : activeNodes) {
        if (!n.visible) continue;
        const bool sel = n.id == selectedId;
        const bool hov = n.id == hoveredNodeId_;
        const QPointF c = toS(QPointF(n.position.x, n.position.z));
        const QColor base = materialColor(n.material);
        if (n.type == PascalNodeType::Column) {
            const double w = qMax(5.0, n.width * S), d = qMax(5.0, n.depth * S);
            QTransform tr;
            tr.translate(c.x(), c.y());
            tr.rotate(n.rotation);
            QPainterPath path;
            path.addRect(-w / 2.0, -d / 2.0, w, d);
            hitRegions_.append({n.id, tr.map(path)});
            painter.setPen(QPen(sel ? accent_ : QColor(8, 9, 12, 210), sel ? 2.0 : 1.4));
            painter.setBrush(shadeColor(base, 0.95));
            painter.save();
            painter.setTransform(tr, true);
            painter.drawRect(QRectF(-w / 2.0, -d / 2.0, w, d));
            painter.setPen(QPen(withAlpha(base.darker(135), 140), 1.0));
            painter.drawLine(QPointF(-w / 2.0, -d / 2.0), QPointF(w / 2.0, d / 2.0));
            painter.restore();
        } else if (n.type == PascalNodeType::Stair) {
            const double W = qMax(6.0, n.width * S), D = qMax(10.0, n.depth * S);
            QTransform tr;
            tr.translate(c.x(), c.y());
            tr.rotate(n.rotation);
            QPainterPath path;
            path.addRect(-W / 2.0, -D / 2.0, W, D);
            hitRegions_.append({n.id, tr.map(path)});
            painter.save();
            painter.setTransform(tr, true);
            painter.setPen(QPen(sel ? accent_ : QColor(8, 9, 12, 200), sel ? 2.0 : 1.2));
            painter.setBrush(withAlpha(base, 225));
            painter.drawRect(QRectF(-W / 2.0, -D / 2.0, W, D));
            painter.setPen(QPen(withAlpha(base.darker(150), 180), 1.0));
            const int steps = qBound(4, n.segments > 0 ? n.segments : 12, 16);
            for (int i = 1; i < steps; ++i) {
                const double y = -D / 2.0 + D * i / steps;
                painter.drawLine(QPointF(-W / 2.0 + 1.5, y), QPointF(W / 2.0 - 1.5, y));
            }
            painter.setPen(QPen(QColor(20, 22, 26, 180), 1.4));
            painter.drawLine(QPointF(0, D * 0.36), QPointF(0, -D * 0.36));
            painter.drawLine(QPointF(0, -D * 0.36), QPointF(-W * 0.16, -D * 0.26));
            painter.drawLine(QPointF(0, -D * 0.36), QPointF(W * 0.16, -D * 0.26));
            painter.restore();
        } else if (n.type == PascalNodeType::Tree) {
            const double radius = qMax(6.0, n.width * S * 0.46);
            QPainterPath path;
            path.addEllipse(c, radius, radius);
            hitRegions_.append({n.id, path});
            painter.setPen(QPen(sel ? accent_ : QColor(8, 9, 12, 150), sel ? 2.0 : 1.0));
            painter.setBrush(withAlpha(shadeColor(base, 0.9), 225));
            painter.drawEllipse(c, radius, radius);
            painter.setPen(Qt::NoPen);
            painter.setBrush(withAlpha(base.lighter(118), 170));
            painter.drawEllipse(c + QPointF(-radius * 0.22, -radius * 0.22), radius * 0.55, radius * 0.55);
            painter.setBrush(withAlpha(base.darker(135), 180));
            painter.drawEllipse(c, radius * 0.16, radius * 0.16);
        } else if (n.type == PascalNodeType::Fence) {
            const QPointF a = toS(n.start), b = toS(n.end);
            painter.setPen(QPen(sel ? accent_ : QColor(QStringLiteral("#a1a1aa")), sel ? 2.4 : 2.0, Qt::DashLine));
            painter.drawLine(a, b);
            QPainterPath path;
            path.moveTo(a);
            path.lineTo(b);
            QPainterPathStroker stroker;
            stroker.setWidth(9.0);
            hitRegions_.append({n.id, stroker.createStroke(path)});
            const double len = std::hypot(b.x() - a.x(), b.y() - a.y());
            const int posts = qMax(2, int(len / 18.0) + 1);
            painter.setPen(QPen(QColor(QStringLiteral("#d4d4d8")), 1.0));
            painter.setBrush(QColor(QStringLiteral("#a1a1aa")));
            for (int i = 0; i < posts; ++i) {
                const QPointF p = a + (b - a) * (posts > 1 ? double(i) / (posts - 1) : 0.0);
                painter.drawRect(QRectF(p.x() - 2.0, p.y() - 2.0, 4.0, 4.0));
            }
        }
    }

    // room labels
    if (env.showRoomLabels) {
        QVector<const PascalNode*> labelRooms;
        for (const PascalNode& n : activeNodes) {
            if (n.type != PascalNodeType::Room || !n.visible || n.id == selectedId) continue;
            if (n.area < 3.5) continue;
            labelRooms.append(&n);
        }
        std::sort(labelRooms.begin(), labelRooms.end(), [](const PascalNode* a, const PascalNode* b) {
            return a->area > b->area;
        });
        QVector<QRectF> placed;
        for (const PascalNode* n : labelRooms) {
            const QPointF center = toS(QPointF(n->position.x, n->position.z));
            const double sw = n->width * S, sd = n->depth * S;
            if (sw < 46.0 || sd < 30.0) continue;
            const bool showSubtitle = sw >= 82.0 && sd >= 46.0;
            const QString subtitle = showSubtitle ? QStringLiteral("%1 m²").arg(n->area, 0, 'f', 1) : QString();
            const QRectF bounds = pillBounds(center, n->name, subtitle, true);
            bool collides = false;
            for (const QRectF& r : placed) {
                if (r.adjusted(-2.0, -2.0, 2.0, 2.0).intersects(bounds)) { collides = true; break; }
            }
            if (collides) continue;
            placed.append(bounds);
            drawPill(painter, center, n->name, subtitle, false, true);
        }
    }

    if (const PascalNode* sel = doc_->selectedNode()) {
        if (sel->visible && (sel->levelId == activeLevelId || sel->levelId.isEmpty())) {
            QPointF c(sel->position.x, sel->position.z);
            if (sel->type == PascalNodeType::Wall) c = QPointF((sel->start.x() + sel->end.x()) / 2.0, (sel->start.y() + sel->end.y()) / 2.0);
            else if (!sel->footprint.isEmpty()) {
                c = QPointF(0, 0);
                for (const QPointF& p : sel->footprint) c += p;
                c /= double(sel->footprint.size());
            }
            const QPointF sp = toS(c) + QPointF(0, -24);
            QString dims;
            if (sel->type == PascalNodeType::Wall) {
                dims = QStringLiteral("%1 m · h %2 m").arg(std::hypot(sel->end.x() - sel->start.x(), sel->end.y() - sel->start.y()), 0, 'f', 2).arg(sel->height, 0, 'f', 1);
            } else if (sel->type == PascalNodeType::Room) {
                dims = QStringLiteral("%1 × %2 m · %3 m²").arg(sel->width, 0, 'f', 1).arg(sel->depth, 0, 'f', 1).arg(sel->area, 0, 'f', 1);
            } else if (sel->type == PascalNodeType::Door || sel->type == PascalNodeType::Window) {
                dims = QStringLiteral("%1 × %2 m").arg(sel->width, 0, 'f', 2).arg(sel->height, 0, 'f', 2);
            } else {
                dims = QStringLiteral("%1 × %2 × %3 m").arg(sel->width, 0, 'f', 1).arg(sel->depth, 0, 'f', 1).arg(sel->height, 0, 'f', 1);
            }
            drawPill(painter, sp, sel->name, dims, true);
        }
    }

    // overall dimensions
    if (env.showDimensions) {
        double minX = 1e9, maxX = -1e9, minZ = 1e9, maxZ = -1e9;
        bool any = false;
        for (const PascalNode& n : activeNodes) {
            if (n.type == PascalNodeType::Room || n.type == PascalNodeType::Slab) {
                for (const QPointF& p : n.footprint) {
                    minX = qMin(minX, p.x()); maxX = qMax(maxX, p.x());
                    minZ = qMin(minZ, p.y()); maxZ = qMax(maxZ, p.y());
                    any = true;
                }
            }
        }
        if (any) {
            const QPointF tl = toS(QPointF(minX, minZ));
            const QPointF br = toS(QPointF(maxX, maxZ));
            const QColor dimColor(QStringLiteral("#a1a1aa"));
            const QPointF bl = toS(QPointF(minX, maxZ));
            const QPointF tr = toS(QPointF(maxX, minZ));
            const double dimY = br.y() + 34.0;
            painter.setPen(QPen(withAlpha(dimColor, 170), 1.2));
            painter.drawLine(QPointF(bl.x(), dimY), QPointF(br.x(), dimY));
            painter.drawLine(QPointF(bl.x(), bl.y() + 4), QPointF(bl.x(), dimY + 5));
            painter.drawLine(QPointF(br.x(), br.y() + 4), QPointF(br.x(), dimY + 5));
            painter.drawLine(QPointF(bl.x(), dimY - 4), QPointF(bl.x() + 6, dimY + 4));
            painter.drawLine(QPointF(br.x(), dimY - 4), QPointF(br.x() - 6, dimY + 4));
            const QPointF dimLabel((bl.x() + br.x()) / 2.0, dimY - 12.0);
            drawPill(painter, dimLabel, QStringLiteral("%1 m").arg(maxX - minX, 0, 'f', 2), QString());

            const double dimX = tr.x() + 38.0;
            painter.setPen(QPen(withAlpha(dimColor, 170), 1.2));
            painter.drawLine(QPointF(dimX, tr.y()), QPointF(dimX, br.y()));
            painter.drawLine(QPointF(tr.x() + 4, tr.y()), QPointF(dimX + 5, tr.y()));
            painter.drawLine(QPointF(br.x() + 4, br.y()), QPointF(dimX + 5, br.y()));
            painter.drawLine(QPointF(dimX - 4, tr.y()), QPointF(dimX + 4, tr.y() + 6));
            painter.drawLine(QPointF(dimX - 4, br.y()), QPointF(dimX + 4, br.y() - 6));
            drawPill(painter, QPointF(dimX + 10.0, (tr.y() + br.y()) / 2.0), QStringLiteral("%1 m").arg(maxZ - minZ, 0, 'f', 2), QString());
        }
    }

    // measurement
    if (measureWaiting_ || hasMeasure_) {
        const QPointF end = measureWaiting_ ? hoverPlan_ : measureEnd_;
        if (std::isfinite(measureStart_.x()) && std::isfinite(end.x()) && std::abs(measureStart_.x()) < 5000) {
            const QPointF sa = toS(measureStart_), sb = toS(end);
            const QColor mc(QStringLiteral("#fbbf24"));
            painter.setPen(QPen(mc, 2.0, Qt::DashLine));
            painter.drawLine(sa, sb);
            painter.setBrush(mc);
            painter.setPen(QPen(mc, 1.5));
            painter.drawEllipse(sa, 4.0, 4.0);
            painter.drawEllipse(sb, 4.0, 4.0);
            const double dist = std::hypot(end.x() - measureStart_.x(), end.y() - measureStart_.y());
            drawPill(painter, (sa + sb) / 2.0 + QPointF(0, -18), QStringLiteral("%1 m").arg(dist, 0, 'f', 2), QString(), true);
        }
    }

    // previews
    const QColor accent = accent_;
    if (hasFirstPoint_ && (tool_ == QStringLiteral("wall") || tool_ == QStringLiteral("fence"))) {
        const QPointF sa = toS(firstPoint_), sb = toS(currentPlan_);
        painter.setPen(QPen(accent, 2.4, Qt::DashLine));
        painter.drawLine(sa, sb);
        painter.setBrush(accent);
        painter.setPen(QPen(accent, 1.5));
        painter.drawEllipse(sa, 4.5, 4.5);
        painter.drawEllipse(sb, 3.5, 3.5);
        const double dist = std::hypot(currentPlan_.x() - firstPoint_.x(), currentPlan_.y() - firstPoint_.y());
        drawPill(painter, (sa + sb) / 2.0 + QPointF(0, -16), QStringLiteral("%1 m").arg(dist, 0, 'f', 2), QString(), true);
    }
    if (mouseDown_ && (tool_ == QStringLiteral("room") || tool_ == QStringLiteral("slab"))) {
        const QPointF a = toS(pressPlan_), b = toS(currentPlan_);
        const QRectF r = QRectF(a, b).normalized();
        painter.setPen(QPen(accent, 2.0, Qt::DashLine));
        painter.setBrush(withAlpha(accent, 48));
        painter.drawRect(r);
        drawPill(painter, r.center(), QStringLiteral("%1 × %2 m").arg(std::abs(currentPlan_.x() - pressPlan_.x()), 0, 'f', 2).arg(std::abs(currentPlan_.y() - pressPlan_.y()), 0, 'f', 2), QString(), true);
    }
    if (!mouseDown_ && (tool_ == QStringLiteral("furniture") || tool_ == QStringLiteral("column")
                        || tool_ == QStringLiteral("tree") || tool_ == QStringLiteral("stair"))
        && std::abs(hoverPlan_.x()) < 5000 && std::isfinite(hoverPlan_.x())) {
        double gw = 0.32, gd = 0.32;
        if (tool_ == QStringLiteral("furniture")) {
            const PascalCatalogItem* item = pascalCatalogItem(furnitureItem_);
            gw = item ? item->width : 1.0;
            gd = item ? item->depth : 1.0;
        } else if (tool_ == QStringLiteral("tree")) { gw = 2.0; gd = 2.0; }
        else if (tool_ == QStringLiteral("stair")) { gw = 1.1; gd = 3.2; }
        const QPointF c = toS(hoverPlan_);
        painter.setPen(QPen(withAlpha(accent, 230), 1.8, Qt::DashLine));
        painter.setBrush(withAlpha(accent, 38));
        if (tool_ == QStringLiteral("tree"))
            painter.drawEllipse(c, gw * S / 2.0, gd * S / 2.0);
        else
            painter.drawRect(QRectF(c.x() - gw * S / 2.0, c.y() - gd * S / 2.0, gw * S, gd * S));
    }

    // compass
    const QPointF comp(width() - 48.0, 48.0);
    painter.setPen(QPen(QColor(255, 255, 255, 26), 1.0));
    painter.setBrush(QColor(14, 16, 21, 195));
    painter.drawEllipse(comp, 25.0, 25.0);
    painter.setPen(QPen(kTextPrimary, 1.8));
    painter.drawLine(comp + QPointF(0, 13), comp + QPointF(0, -14));
    painter.setBrush(accent_);
    painter.setPen(Qt::NoPen);
    QPolygonF arrow;
    arrow << comp + QPointF(0, -16) << comp + QPointF(-4.5, -8) << comp + QPointF(4.5, -8);
    painter.drawPolygon(arrow);
    QFont cf = font();
    cf.setPixelSize(8);
    cf.setWeight(QFont::DemiBold);
    painter.setFont(cf);
    painter.setPen(kTextMuted);
    painter.drawText(QRectF(comp.x() - 10, comp.y() + 6, 20, 12), Qt::AlignCenter, QStringLiteral("N"));

    // scale bar
    {
        const double targetPx = 92.0;
        const QVector<double> candidates{0.5, 1.0, 2.0, 5.0, 10.0, 20.0, 50.0, 100.0};
        double meters = 1.0;
        for (double c : candidates) {
            if (c * S <= targetPx) meters = c;
        }
        const double px = meters * S;
        const QPointF origin(20.0, height() - 24.0);
        painter.setPen(QPen(kTextMuted, 1.4));
        painter.drawLine(origin, origin + QPointF(px, 0));
        painter.drawLine(origin, origin + QPointF(0, -5));
        painter.drawLine(origin + QPointF(px, 0), origin + QPointF(px, -5));
        QFont sf = font();
        sf.setPixelSize(9);
        painter.setFont(sf);
        painter.drawText(QRectF(origin.x() + px + 6, origin.y() - 14, 60, 14), Qt::AlignLeft | Qt::AlignVCenter,
                         QStringLiteral("%1 m").arg(meters, 0, 'g', 3));
    }

    bool hasContent = false;
    for (const PascalNode& n : activeNodes)
        if (n.type == PascalNodeType::Room || n.type == PascalNodeType::Wall) { hasContent = true; break; }
    if (!hasContent) {
        QFont f = font();
        f.setPixelSize(18);
        f.setWeight(QFont::DemiBold);
        painter.setFont(f);
        painter.setPen(kTextPrimary);
        painter.drawText(QRectF(0, height() / 2.0 - 34, width(), 28), Qt::AlignCenter, QStringLiteral("Start shaping your space"));
        f.setPixelSize(11);
        f.setWeight(QFont::Normal);
        painter.setFont(f);
        painter.setPen(kTextMuted);
        painter.drawText(QRectF(0, height() / 2.0 + 2, width(), 22), Qt::AlignCenter,
                         QStringLiteral("Pick a tool on the left, describe your project with AI, or choose a template."));
    }
}


void PascalViewport::drawMapContext2D(QPainter& painter, const PascalSceneData& scene)
{
    if (!mapClient_ || !scene.location.valid || width() <= 0 || height() <= 0) return;
    const int zoom = 19;
    const double lat = scene.location.latitude;
    const double lon = scene.location.longitude;
    const double mpp = OpenMapClient::metersPerPixel(lat, zoom);
    if (mpp <= 1e-9) return;
    const QPointF anchor = mapAnchorPlan(scene);
    const double anchorWx = OpenMapClient::lonToWorldX(lon, zoom);
    const double anchorWy = OpenMapClient::latToWorldY(lat, zoom);
    const double S = scale2D_;
    const double xMin = target2D_.x() - width() / (2.0 * S);
    const double xMax = target2D_.x() + width() / (2.0 * S);
    const double zMin = target2D_.y() - height() / (2.0 * S);
    const double zMax = target2D_.y() + height() / (2.0 * S);
    const double worldLeft = anchorWx + (xMin - anchor.x()) / mpp;
    const double worldRight = anchorWx + (xMax - anchor.x()) / mpp;
    const double worldTop = anchorWy + (zMin - anchor.y()) / mpp;
    const double worldBottom = anchorWy + (zMax - anchor.y()) / mpp;
    const int maxTile = 1 << zoom;
    const int tx0 = qMax(0, int(std::floor(worldLeft / 256.0)));
    const int tx1 = qMin(maxTile - 1, int(std::floor(worldRight / 256.0)));
    const int ty0 = qMax(0, int(std::floor(worldTop / 256.0)));
    const int ty1 = qMin(maxTile - 1, int(std::floor(worldBottom / 256.0)));
    const double tileMeters = 256.0 * mpp;
    painter.save();
    painter.setClipRect(rect());
    for (int ty = ty0; ty <= ty1; ++ty) {
        for (int tx = tx0; tx <= tx1; ++tx) {
            const QPointF planTL = anchor + QPointF((tx * 256.0 - anchorWx) * mpp, (ty * 256.0 - anchorWy) * mpp);
            const QRectF target(projectPlan(planTL), QSizeF(tileMeters * S, tileMeters * S));
            const QImage image = mapClient_->cachedTile(zoom, tx, ty);
            if (image.isNull()) {
                mapClient_->requestTile(zoom, tx, ty);
                painter.fillRect(target, QColor(27, 33, 44));
                painter.setPen(QPen(QColor(255, 255, 255, 16), 1.0));
                painter.drawRect(target.adjusted(0.5, 0.5, -0.5, -0.5));
            } else {
                painter.drawImage(target, image);
            }
        }
    }
    painter.fillRect(rect(), QColor(8, 10, 14, 26));
    painter.restore();
}

void PascalViewport::drawMapContext3D(QPainter& painter, const PascalSceneData& scene)
{
    if (!mapClient_ || !scene.location.valid || width() <= 0 || height() <= 0) return;
    const int zoom = 19;
    const double lat = scene.location.latitude;
    const double lon = scene.location.longitude;
    const double mpp = OpenMapClient::metersPerPixel(lat, zoom);
    if (mpp <= 1e-9) return;
    const QPointF anchor = mapAnchorPlan(scene);
    const double anchorWx = OpenMapClient::lonToWorldX(lon, zoom);
    const double anchorWy = OpenMapClient::latToWorldY(lat, zoom);
    const double planeY = mapGroundPlaneY(scene);
    Vec3 forward, right, up;
    cameraBasis(forward, right, up);
    const Vec3 eye = cameraEye();
    const bool ortho = camera_.ortho || viewMode_ == QStringLiteral("ortho");
    const double focal = (height() / 2.0) / std::tan(degToRad(camera_.fov / 2.0));
    const double scale = focal / qMax(1.0, camera_.distance);
    const int step = 2;
    const int lw = qMax(1, (width() + step - 1) / step);
    const int lh = qMax(1, (height() + step - 1) / step);
    QImage layer(lw, lh, QImage::Format_ARGB32_Premultiplied);
    layer.fill(Qt::transparent);
    const int maxTile = 1 << zoom;
    QHash<int, QImage> tileLookup;
    const QRgb placeholder = qRgb(27, 33, 44);
    bool anyPainted = false;
    for (int iy = 0; iy < lh; ++iy) {
        QRgb* row = reinterpret_cast<QRgb*>(layer.scanLine(iy));
        const double sy = iy * step + step * 0.5;
        for (int ix = 0; ix < lw; ++ix) {
            const double sx = ix * step + step * 0.5;
            Vec3 origin;
            Vec3 rayDir;
            if (ortho) {
                const double cx = (sx - width() / 2.0) / scale;
                const double cy = (height() / 2.0 - sy) / scale;
                origin = eye + right * cx + up * cy;
                rayDir = forward;
            } else {
                const double cx = (sx - width() / 2.0) / focal;
                const double cy = (height() / 2.0 - sy) / focal;
                origin = eye;
                rayDir = (forward + right * cx + up * cy).normalized();
            }
            if (rayDir.y >= -1e-6) continue;
            const double t = (planeY - origin.y) / rayDir.y;
            if (t <= 0.0) continue;
            const Vec3 hit = origin + rayDir * t;
            const double wx = anchorWx + (hit.x - anchor.x()) / mpp;
            const double wy = anchorWy + (hit.z - anchor.y()) / mpp;
            const int tx = int(std::floor(wx / 256.0));
            const int ty = int(std::floor(wy / 256.0));
            if (tx < 0 || ty < 0 || tx >= maxTile || ty >= maxTile) continue;
            const int tileIndex = ty * maxTile + tx;
            auto it = tileLookup.find(tileIndex);
            if (it == tileLookup.end()) {
                QImage image = mapClient_->cachedTile(zoom, tx, ty);
                if (image.isNull()) mapClient_->requestTile(zoom, tx, ty);
                else if (image.format() != QImage::Format_RGB32) image = image.convertToFormat(QImage::Format_RGB32);
                it = tileLookup.insert(tileIndex, image);
            }
            const QImage& image = it.value();
            if (image.isNull()) {
                row[ix] = placeholder;
                anyPainted = true;
                continue;
            }
            const int px = qBound(0, int(wx - tx * 256.0), image.width() - 1);
            const int py = qBound(0, int(wy - ty * 256.0), image.height() - 1);
            const QRgb c = reinterpret_cast<const QRgb*>(image.constScanLine(py))[px];
            row[ix] = qRgb(int(qRed(c) * 0.84), int(qGreen(c) * 0.86), int(qBlue(c) * 0.88));
            anyPainted = true;
        }
    }
    if (anyPainted) {
        painter.save();
        painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
        painter.drawImage(QRectF(0.0, 0.0, width(), height()), layer);
        painter.restore();
    }
}

void PascalViewport::drawMapBadge(QPainter& painter, const PascalSceneData& scene)
{
    if (!scene.location.valid || !mapClient_) return;
    painter.save();
    const QString sub = OpenMapClient::formatCoordinates(scene.location.latitude, scene.location.longitude);
    QString name = scene.location.name.trimmed();
    if (name.isEmpty() || name == sub) name = QStringLiteral("Pinned location");
    if (name.size() > 34) name = name.left(33) + QStringLiteral("…");
    const QRectF b = pillBounds(QPointF(0.0, 0.0), name, sub, true);
    drawPill(painter, QPointF(12.0 + b.width() / 2.0, 12.0 + b.height() / 2.0), name, sub, false, true);
    const QString attr = mapClient_->attribution();
    const QRectF ab = pillBounds(QPointF(0.0, 0.0), attr, QString(), true);
    drawPill(painter, QPointF(width() - 12.0 - ab.width() / 2.0, height() - 12.0 - ab.height() / 2.0),
             attr, QString(), false, true);
    painter.restore();
}

} // namespace lazycoder::pascal
