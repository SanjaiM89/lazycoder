#include "PascalViewport.h"
#include "PascalOpenMap.h"
#include "PascalPlanGenerator.h"

#include <QFocusEvent>
#include <QFontMetricsF>
#include <QKeyEvent>
#include <QLinearGradient>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPathStroker>
#include <QPolygonF>
#include <QRadialGradient>
#include <QResizeEvent>
#include <QTimer>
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

double hash01(int n)
{
    const double x = std::sin(double(n) * 12.9898 + 78.233) * 43758.5453;
    return x - std::floor(x);
}

int patternForMaterial(const QString& material)
{
    if (material == QStringLiteral("brick")) return 2;
    if (material == QStringLiteral("oak_wood") || material == QStringLiteral("walnut")) return 3;
    if (material == QStringLiteral("marble")) return 4;
    if (material == QStringLiteral("roof_tile")) return 5;
    if (material == QStringLiteral("roof_slate")) return 13;
    if (material == QStringLiteral("concrete")) return 6;
    if (material == QStringLiteral("metal_black") || material == QStringLiteral("stainless")) return 7;
    if (material == QStringLiteral("fabric_grey") || material == QStringLiteral("fabric_cream")) return 8;
    if (material == QStringLiteral("grass")) return 9;
    if (material == QStringLiteral("asphalt")) return 10;
    if (material == QStringLiteral("water")) return 11;
    if (material == QStringLiteral("glass")) return 12;
    if (material == QStringLiteral("plaster_white") || material == QStringLiteral("warm_beige")
        || material == QStringLiteral("sage_green") || material == QStringLiteral("slate_blue")
        || material == QStringLiteral("terracotta") || material == QStringLiteral("charcoal"))
        return 1;
    return 0;
}

} // namespace

PascalViewport::PascalViewport(PascalDocument* document, QWidget* parent)
    : QWidget(parent), doc_(document)
{
    setMouseTracking(true);
    setFocusPolicy(Qt::StrongFocus);
    setMinimumSize(320, 220);
    setAttribute(Qt::WA_OpaquePaintEvent, true);
    moveTimer_ = new QTimer(this);
    moveTimer_->setInterval(16);
    connect(moveTimer_, &QTimer::timeout, this, [this]() { advanceFirstPerson(1.0 / 60.0); });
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
    if (normalized == QStringLiteral("2d") && cameraMode_ != QStringLiteral("orbit"))
        setCameraMode(QStringLiteral("orbit"));
    if (viewMode_ == normalized) return;
    viewMode_ = normalized;
    camera_.ortho = (viewMode_ == QStringLiteral("ortho"));
    update();
    emit viewModeChanged(viewMode_);
}

void PascalViewport::startFirstPersonTimer()
{
    if (!moveTimer_) return;
    moveClock_.restart();
    if (!firstPersonTimerActive_) {
        moveTimer_->start();
        firstPersonTimerActive_ = true;
    }
}

void PascalViewport::stopFirstPersonTimer()
{
    if (moveTimer_ && firstPersonTimerActive_) moveTimer_->stop();
    firstPersonTimerActive_ = false;
    keysDown_.clear();
    firstPersonLooking_ = false;
    firstPersonDragged_ = false;
    walkBobPhase_ = 0.0;
}

void PascalViewport::setCameraMode(const QString& mode)
{
    const QString normalized = (mode == QStringLiteral("walk") || mode == QStringLiteral("fly"))
        ? mode : QStringLiteral("orbit");
    if (cameraMode_ == normalized) {
        if (normalized != QStringLiteral("orbit")) setFocus();
        return;
    }
    const QString previous = cameraMode_;
    Vec3 orbitEye;
    Vec3 orbitForward;
    if (previous == QStringLiteral("orbit")) {
        Vec3 right, up;
        orbitEye = cameraEye();
        cameraBasis(orbitForward, right, up);
    }
    if (normalized != QStringLiteral("orbit") && viewMode_ == QStringLiteral("2d")) {
        viewMode_ = QStringLiteral("3d");
        camera_.ortho = false;
        emit viewModeChanged(viewMode_);
    }
    cameraMode_ = normalized;
    if (normalized == QStringLiteral("orbit")) {
        stopFirstPersonTimer();
        updateCursorForTool();
        emit cameraModeChanged(cameraMode_);
        emit statusMessage(QStringLiteral("Orbit view"));
        update();
        return;
    }
    if (normalized == QStringLiteral("fly")) {
        if (previous == QStringLiteral("orbit")) {
            fpPos_ = orbitEye;
            fpPitch_ = radToDeg(std::asin(qBound(-1.0, orbitForward.y, 1.0)));
            fpYaw_ = radToDeg(std::atan2(orbitForward.x, -orbitForward.z));
        }
        fpPos_.y = qBound(-1.0, fpPos_.y, 90.0);
    } else {
        // Walk: start at the doorway of the largest room, facing into the room.
        if (previous == QStringLiteral("fly")) {
            const double floor = floorHeightAt(fpPos_.x, fpPos_.z, fpPos_.y - 1.68);
            fpFloorY_ = floor;
            fpPos_.y = floor + 1.68;
            fpPitch_ = qBound(-25.0, fpPitch_, 25.0);
        } else {
            const PascalSceneData& scene = doc_ ? doc_->scene() : PascalSceneData();
            const PascalNode* bestRoom = nullptr;
            double bestArea = -1.0;
            const QString activeId = doc_ ? doc_->activeLevelId() : QString();
            for (const PascalNode& n : scene.nodes) {
                if (n.type != PascalNodeType::Room || !n.visible) continue;
                if (!activeId.isEmpty() && n.levelId != activeId) continue;
                const double area = n.area > 0.0 ? n.area : n.width * n.depth;
                if (area > bestArea) { bestArea = area; bestRoom = &n; }
            }
            if (!bestRoom) {
                for (const PascalNode& n : scene.nodes) {
                    if (n.type != PascalNodeType::Room || !n.visible) continue;
                    const double area = n.area > 0.0 ? n.area : n.width * n.depth;
                    if (area > bestArea) { bestArea = area; bestRoom = &n; }
                }
            }
            double baseElevation = 0.0;
            if (bestRoom) {
                for (const PascalLevel& l : scene.levels)
                    if (l.id == bestRoom->levelId) { baseElevation = l.elevation; break; }
            }
            QPointF center = bestRoom ? QPointF(bestRoom->position.x, bestRoom->position.z) : QPointF(0.0, 0.0);
            if (bestRoom && bestRoom->footprint.size() >= 3) {
                center = QPointF(0, 0);
                for (const QPointF& p : bestRoom->footprint) center += p;
                center /= double(bestRoom->footprint.size());
            }
            if (!bestRoom) {
                double minX = 1e9, maxX = -1e9, minZ = 1e9, maxZ = -1e9;
                bool any = false;
                for (const PascalNode& n : scene.nodes) {
                    if (n.type == PascalNodeType::Site || !n.visible) continue;
                    if (n.type == PascalNodeType::Wall) {
                        minX = qMin(minX, qMin(n.start.x(), n.end.x())); maxX = qMax(maxX, qMax(n.start.x(), n.end.x()));
                        minZ = qMin(minZ, qMin(n.start.y(), n.end.y())); maxZ = qMax(maxZ, qMax(n.start.y(), n.end.y()));
                        any = true;
                    } else if (!n.footprint.isEmpty()) {
                        for (const QPointF& p : n.footprint) {
                            minX = qMin(minX, p.x()); maxX = qMax(maxX, p.x());
                            minZ = qMin(minZ, p.y()); maxZ = qMax(maxZ, p.y());
                            any = true;
                        }
                    }
                }
                if (any) center = QPointF((minX + maxX) / 2.0, (minZ + maxZ) / 2.0);
            }
            auto insideRoom = [&](const QPointF& p) {
                if (!bestRoom || bestRoom->footprint.size() < 3) return true;
                const QVector<QPointF>& poly = bestRoom->footprint;
                bool inside = false;
                for (int i = 0, j = poly.size() - 1; i < poly.size(); j = i++) {
                    const QPointF& a = poly.at(i);
                    const QPointF& b = poly.at(j);
                    if (((a.y() > p.y()) != (b.y() > p.y()))
                        && (p.x() < (b.x() - a.x()) * (p.y() - a.y()) / (b.y() - a.y() + 1e-12) + a.x()))
                        inside = !inside;
                }
                return inside;
            };
            const double floorProbe = baseElevation + 0.5;
            auto roomBounds = [&](double& minX, double& maxX, double& minZ, double& maxZ) {
                minX = 1e9; maxX = -1e9; minZ = 1e9; maxZ = -1e9;
                if (!bestRoom) return false;
                if (bestRoom->footprint.size() >= 3) {
                    for (const QPointF& p : bestRoom->footprint) {
                        minX = qMin(minX, p.x()); maxX = qMax(maxX, p.x());
                        minZ = qMin(minZ, p.y()); maxZ = qMax(maxZ, p.y());
                    }
                } else {
                    minX = center.x() - bestRoom->width / 2.0; maxX = center.x() + bestRoom->width / 2.0;
                    minZ = center.y() - bestRoom->depth / 2.0; maxZ = center.y() + bestRoom->depth / 2.0;
                }
                return maxX > minX && maxZ > minZ;
            };
            auto clearAt = [&](const QPointF& p, double fl) {
                if (!insideRoom(p)) return false;
                const QPointF pushed = collideWalkPosition(p, p, fl);
                return std::hypot(pushed.x() - p.x(), pushed.y() - p.y()) < 0.035;
            };
            auto clearWithMargin = [&](const QPointF& p, double fl, double margin) {
                if (!clearAt(p, fl)) return false;
                for (int i = 0; i < 8; ++i) {
                    const double a = i * 3.14159265358979323846 / 4.0;
                    const QPointF q(p.x() + std::cos(a) * margin, p.y() + std::sin(a) * margin);
                    if (!insideRoom(q) || !clearAt(q, fl)) return false;
                }
                return true;
            };
            auto clearAhead = [&](const QPointF& p, const QPointF& dir, double fl, double maxDist) {
                double clear = 0.0;
                for (double step = 0.25; step <= maxDist + 1e-6; step += 0.25) {
                    const QPointF q = p + dir * step;
                    if (!insideRoom(q) || !clearAt(q, fl)) break;
                    clear = step;
                }
                return clear;
            };
            auto wallAhead = [&](const QPointF& p, const QPointF& dir) {
                double bestT = 1e9;
                if (bestRoom && bestRoom->footprint.size() >= 3) {
                    const QVector<QPointF>& poly = bestRoom->footprint;
                    for (int i = 0; i < poly.size(); ++i) {
                        const QPointF a = poly.at(i);
                        const QPointF b = poly.at((i + 1) % poly.size());
                        const QPointF e = b - a;
                        const double denom = dir.x() * e.y() - dir.y() * e.x();
                        if (std::abs(denom) < 1e-9) continue;
                        const QPointF ap = a - p;
                        const double t = (ap.x() * e.y() - ap.y() * e.x()) / denom;
                        const double u = (ap.x() * dir.y() - ap.y() * dir.x()) / denom;
                        if (t > 0.05 && u >= -0.001 && u <= 1.001) bestT = qMin(bestT, t);
                    }
                    return bestT;
                }
                double minX, maxX, minZ, maxZ;
                if (!roomBounds(minX, maxX, minZ, maxZ)) return 1e9;
                double t = 1e9;
                if (dir.x() > 1e-6) t = qMin(t, (maxX - p.x()) / dir.x());
                else if (dir.x() < -1e-6) t = qMin(t, (minX - p.x()) / dir.x());
                if (dir.y() > 1e-6) t = qMin(t, (maxZ - p.y()) / dir.y());
                else if (dir.y() < -1e-6) t = qMin(t, (minZ - p.y()) / dir.y());
                return t > 0.05 ? t : 1e9;
            };
            QPointF spawn = center;
            double yaw = 0.0;
            bool foundSpawn = false;
            double bestScore = -1e9;
            if (bestRoom) {
                const QVector<double> lateralOffsets = {0.0, -0.85, 0.85, -1.55, 1.55};
                const QVector<double> depths = {0.95, 1.35, 1.75, 2.15};
                for (const PascalNode& n : scene.nodes) {
                    if (n.type != PascalNodeType::Door || !n.visible) continue;
                    if (!bestRoom->levelId.isEmpty() && n.levelId != bestRoom->levelId) continue;
                    const QPointF doorPos(n.position.x, n.position.z);
                    if (!insideRoom(doorPos)) {
                        double minX, maxX, minZ, maxZ;
                        if (roomBounds(minX, maxX, minZ, maxZ)) {
                            const double dx = doorPos.x() < minX ? minX - doorPos.x() : (doorPos.x() > maxX ? doorPos.x() - maxX : 0.0);
                            const double dz = doorPos.y() < minZ ? minZ - doorPos.y() : (doorPos.y() > maxZ ? doorPos.y() - maxZ : 0.0);
                            if (std::hypot(dx, dz) > 1.2) continue;
                        }
                    }
                    QPointF toRoom = center - doorPos;
                    const double len = std::hypot(toRoom.x(), toRoom.y());
                    if (len < 0.25) continue;
                    toRoom /= len;
                    const QPointF perp(-toRoom.y(), toRoom.x());
                    for (double lateral : lateralOffsets) {
                        for (double depth : depths) {
                            const QPointF p = doorPos + toRoom * depth + perp * lateral;
                            if (!insideRoom(p)) continue;
                            const double floor = floorHeightAt(p.x(), p.y(), floorProbe);
                            if (!clearWithMargin(p, floor, 0.42)) continue;
                            QPointF facing = center - p;
                            const double flen = std::hypot(facing.x(), facing.y());
                            if (flen < 0.5) facing = toRoom;
                            else facing /= flen;
                            const double wall = wallAhead(p, facing);
                            if (wall < 1.8) continue;
                            const double ahead = clearAhead(p, facing, floor, 3.0);
                            if (ahead < 0.85) continue;
                            const double doorDist = std::hypot(p.x() - doorPos.x(), p.y() - doorPos.y());
                            const double score = ahead + 0.3 * qMin(wall, 4.5) + 0.6 - 0.12 * doorDist;
                            if (score > bestScore) {
                                bestScore = score;
                                spawn = p;
                                yaw = radToDeg(std::atan2(facing.x(), -facing.y()));
                                foundSpawn = true;
                            }
                        }
                    }
                }
                if (!foundSpawn) {
                    double minX, maxX, minZ, maxZ;
                    if (roomBounds(minX, maxX, minZ, maxZ)) {
                        const QVector<QPointF> dirs = {
                            QPointF(1, 0), QPointF(-1, 0), QPointF(0, 1), QPointF(0, -1),
                            QPointF(0.707, 0.707), QPointF(-0.707, 0.707), QPointF(0.707, -0.707), QPointF(-0.707, -0.707)
                        };
                        for (double x = minX + 0.7; x <= maxX - 0.7 + 1e-6; x += 0.45) {
                            for (double z = minZ + 0.7; z <= maxZ - 0.7 + 1e-6; z += 0.45) {
                                const QPointF p(x, z);
                                if (!insideRoom(p)) continue;
                                const double floor = floorHeightAt(p.x(), p.y(), floorProbe);
                                if (!clearWithMargin(p, floor, 0.38)) continue;
                                const double centerDist = std::hypot(p.x() - center.x(), p.y() - center.y());
                                for (const QPointF& dir : dirs) {
                                    const double wall = wallAhead(p, dir);
                                    if (wall < 1.6) continue;
                                    const double ahead = clearAhead(p, dir, floor, 3.0);
                                    if (ahead < 0.85) continue;
                                    const double towardCenter = ((center.x() - p.x()) * dir.x() + (center.y() - p.y()) * dir.y())
                                        / qMax(0.001, centerDist);
                                    const double score = ahead + 0.35 * centerDist + 0.45 * towardCenter + 0.2 * qMin(wall, 4.0);
                                    if (score > bestScore) {
                                        bestScore = score;
                                        spawn = p;
                                        yaw = radToDeg(std::atan2(dir.x(), -dir.y()));
                                        foundSpawn = true;
                                    }
                                }
                            }
                        }
                    }
                }
            }
            if (!foundSpawn) {
                const double fl = floorHeightAt(center.x(), center.y(), floorProbe);
                if (!clearAt(center, fl)) {
                    double minX, maxX, minZ, maxZ;
                    if (roomBounds(minX, maxX, minZ, maxZ)) {
                        const QPointF corner(minX + 0.55, minZ + 0.55);
                        if (clearAt(corner, floorHeightAt(corner.x(), corner.y(), floorProbe))) spawn = corner;
                    }
                }
                double minX, maxX, minZ, maxZ;
                if (roomBounds(minX, maxX, minZ, maxZ) && (maxX - minX) >= (maxZ - minZ)) yaw = 90.0;
            }
            fpPos_ = Vec3(spawn.x(), baseElevation + 1.68, spawn.y());
            fpFloorY_ = floorHeightAt(spawn.x(), spawn.y(), baseElevation + 0.5);
            fpPos_.y = fpFloorY_ + 1.68;
            fpYaw_ = yaw;
            fpPitch_ = 0.0;
        }
    }
    setFocus();
    updateCursorForTool();
    startFirstPersonTimer();
    emit cameraModeChanged(cameraMode_);
    emit statusMessage(normalized == QStringLiteral("walk")
        ? QStringLiteral("Walk mode — WASD move, drag to look, Shift to run, M to mark, Esc to exit")
        : QStringLiteral("Free roam — WASD fly, Q/E up/down, drag to look, Shift boost, M mark, Esc exit"));
    update();
}

void PascalViewport::setFirstPersonPose(double x, double y, double z, double yaw, double pitch)
{
    fpPos_ = Vec3(x, y, z);
    fpYaw_ = yaw;
    fpPitch_ = qBound(-85.0, pitch, 85.0);
    fpFloorY_ = y - 1.68;
    update();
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
    if (cameraMode_ != QStringLiteral("orbit")) {
        const double bob = cameraMode_ == QStringLiteral("walk") ? std::sin(walkBobPhase_) * 0.014 : 0.0;
        return Vec3(fpPos_.x, fpPos_.y + bob, fpPos_.z);
    }
    const double yawRad = degToRad(camera_.yaw);
    const double pitchRad = degToRad(camera_.pitch);
    const Vec3 dir(std::sin(yawRad) * std::cos(pitchRad), std::sin(pitchRad), std::cos(yawRad) * std::cos(pitchRad));
    return camera_.target + dir * camera_.distance;
}

void PascalViewport::cameraBasis(Vec3& forward, Vec3& right, Vec3& up) const
{
    if (cameraMode_ != QStringLiteral("orbit")) {
        const double yawRad = degToRad(fpYaw_);
        const double pitchRad = degToRad(fpPitch_);
        forward = Vec3(std::sin(yawRad) * std::cos(pitchRad), std::sin(pitchRad), -std::cos(yawRad) * std::cos(pitchRad)).normalized();
        right = forward.cross(Vec3(0.0, 1.0, 0.0)).normalized();
        if (right.length() < 1e-6) right = Vec3(1.0, 0.0, 0.0);
        up = right.cross(forward).normalized();
        return;
    }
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
    const bool ortho = !isFirstPerson() && (camera_.ortho || viewMode_ == QStringLiteral("ortho"));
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
    const bool ortho = !isFirstPerson() && (camera_.ortho || viewMode_ == QStringLiteral("ortho"));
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

namespace {

bool pointInPolygon2D(const QPointF& p, const QVector<QPointF>& poly)
{
    if (poly.size() < 3) return false;
    bool inside = false;
    for (int i = 0, j = poly.size() - 1; i < poly.size(); j = i++) {
        const QPointF& a = poly.at(i);
        const QPointF& b = poly.at(j);
        if (((a.y() > p.y()) != (b.y() > p.y()))
            && (p.x() < (b.x() - a.x()) * (p.y() - a.y()) / (b.y() - a.y() + 1e-12) + a.x()))
            inside = !inside;
    }
    return inside;
}

} // namespace

QString PascalViewport::roomNameAtPlan(const QPointF& plan, const QString& levelId, QString* roomId) const
{
    if (!doc_) return QString();
    const PascalSceneData& scene = doc_->scene();
    auto contains = [&](const PascalNode& n) {
        if (n.footprint.size() >= 3) return pointInPolygon2D(plan, n.footprint);
        return std::abs(plan.x() - n.position.x) <= n.width / 2.0 + 0.35
            && std::abs(plan.y() - n.position.z) <= n.depth / 2.0 + 0.35;
    };
    const PascalNode* best = nullptr;
    double bestDist = 1e9;
    for (const PascalNode& n : scene.nodes) {
        if (n.type != PascalNodeType::Room || !n.visible) continue;
        if (!levelId.isEmpty() && n.levelId != levelId) continue;
        if (contains(n)) {
            if (roomId) *roomId = n.id;
            return n.name;
        }
        double minX = 1e9, maxX = -1e9, minZ = 1e9, maxZ = -1e9;
        if (n.footprint.size() >= 3) {
            for (const QPointF& p : n.footprint) {
                minX = qMin(minX, p.x()); maxX = qMax(maxX, p.x());
                minZ = qMin(minZ, p.y()); maxZ = qMax(maxZ, p.y());
            }
        } else {
            minX = n.position.x - n.width / 2.0; maxX = n.position.x + n.width / 2.0;
            minZ = n.position.z - n.depth / 2.0; maxZ = n.position.z + n.depth / 2.0;
        }
        const double dx = plan.x() < minX ? minX - plan.x() : (plan.x() > maxX ? plan.x() - maxX : 0.0);
        const double dz = plan.y() < minZ ? minZ - plan.y() : (plan.y() > maxZ ? plan.y() - maxZ : 0.0);
        const double d = std::hypot(dx, dz);
        if (d < bestDist) { bestDist = d; best = &n; }
    }
    if (best && bestDist <= 2.5) {
        if (roomId) *roomId = best->id;
        return best->name;
    }
    return QString();
}

double PascalViewport::floorHeightAt(double x, double z, double currentFloorY) const
{
    if (!doc_) return 0.0;
    const PascalSceneData& scene = doc_->scene();
    double best = 0.0;
    auto levelElevation = [&](const QString& levelId) {
        for (const PascalLevel& l : scene.levels)
            if (l.id == levelId) return l.elevation;
        return 0.0;
    };
    auto consider = [&](double h) {
        if (h <= currentFloorY + 0.55 && h > best) best = h;
    };
    const QPointF p(x, z);
    for (const PascalNode& n : scene.nodes) {
        if (!n.visible) continue;
        const double base = levelElevation(n.levelId);
        if (n.type == PascalNodeType::Room && n.footprint.size() >= 3) {
            if (pointInPolygon2D(p, n.footprint)) consider(base + n.elevation + 0.025);
        } else if (n.type == PascalNodeType::Slab && n.footprint.size() >= 3) {
            if (n.extra.value(QStringLiteral("site")).toBool() || n.extra.value(QStringLiteral("canopy")).toBool()
                || n.extra.value(QStringLiteral("pool")).toBool())
                continue;
            if (pointInPolygon2D(p, n.footprint)) consider(base + n.elevation);
        } else if (n.type == PascalNodeType::Stair) {
            const double rad = degToRad(n.rotation);
            const double dx = x - n.position.x;
            const double dz = z - n.position.z;
            const double lx = dx * std::cos(rad) + dz * std::sin(rad);
            const double lz = -dx * std::sin(rad) + dz * std::cos(rad);
            if (std::abs(lx) <= n.width / 2.0 + 0.15 && std::abs(lz) <= n.depth / 2.0 + 0.15) {
                const double t = qBound(0.0, (lz + n.depth / 2.0) / qMax(0.1, n.depth), 1.0);
                consider(base + n.elevation + t * n.height);
            }
        }
    }
    return best;
}

QPointF PascalViewport::collideWalkPosition(const QPointF& from, const QPointF& to, double floorY) const
{
    if (!doc_) return to;
    const PascalSceneData& scene = doc_->scene();
    const double radius = 0.24;
    QPointF p = to;
    auto levelElevation = [&](const QString& levelId) {
        for (const PascalLevel& l : scene.levels)
            if (l.id == levelId) return l.elevation;
        return 0.0;
    };
    for (int iteration = 0; iteration < 4; ++iteration) {
        bool pushed = false;
        for (const PascalNode& wall : scene.nodes) {
            if (wall.type != PascalNodeType::Wall || !wall.visible) continue;
            const double base = levelElevation(wall.levelId) + wall.elevation;
            if (base + wall.height < floorY + 0.35 || base > floorY + 1.65) continue;
            const double len = std::hypot(wall.end.x() - wall.start.x(), wall.end.y() - wall.start.y());
            if (len < 0.05) continue;
            const QPointF u((wall.end.x() - wall.start.x()) / len, (wall.end.y() - wall.start.y()) / len);
            const QPointF normal(-u.y(), u.x());
            const double thickness = wall.thickness > 0.001 ? wall.thickness : 0.2;
            QVector<QPair<double, double>> doorIntervals;
            for (const PascalNode& op : scene.nodes) {
                if (op.type != PascalNodeType::Door || !op.visible) continue;
                if (op.extra.value(QStringLiteral("wallId")).toString() != wall.id) continue;
                if (!op.levelId.isEmpty() && op.levelId != wall.levelId) continue;
                const double opBase = levelElevation(op.levelId) + op.elevation + op.position.y;
                if (opBase > floorY + 1.6 || opBase + op.height < floorY + 0.25) continue;
                const double s = (op.position.x - wall.start.x()) * u.x() + (op.position.z - wall.start.y()) * u.y();
                const double s0 = qBound(0.0, s - op.width / 2.0, len);
                const double s1 = qBound(0.0, s + op.width / 2.0, len);
                if (s1 - s0 > 0.1) doorIntervals.append({s0, s1});
            }
            std::sort(doorIntervals.begin(), doorIntervals.end());
            QVector<QPair<double, double>> solids;
            double cursor = 0.0;
            for (const auto& iv : doorIntervals) {
                if (iv.first > cursor + 0.01) solids.append({cursor, iv.first});
                cursor = qMax(cursor, iv.second);
            }
            if (cursor < len - 0.01) solids.append({cursor, len});
            for (const auto& solid : solids) {
                const double t = qBound(solid.first, (p.x() - wall.start.x()) * u.x() + (p.y() - wall.start.y()) * u.y(), solid.second);
                const QPointF closest(wall.start.x() + u.x() * t, wall.start.y() + u.y() * t);
                QPointF diff = p - closest;
                double dist = std::hypot(diff.x(), diff.y());
                const double minDist = radius + thickness / 2.0;
                if (dist < minDist) {
                    if (dist < 1e-4) {
                        const double side = (p.x() - closest.x()) * normal.x() + (p.y() - closest.y()) * normal.y();
                        diff = side >= 0.0 ? normal : QPointF(-normal.x(), -normal.y());
                        dist = 1.0;
                    }
                    const double push = minDist - dist;
                    p = QPointF(p.x() + diff.x() / dist * push, p.y() + diff.y() / dist * push);
                    pushed = true;
                }
            }
        }
        for (const PascalNode& n : scene.nodes) {
            if (n.type != PascalNodeType::Furniture || !n.visible) continue;
            const QString& t = n.itemType;
            if (t == QStringLiteral("rug") || t == QStringLiteral("pendant") || t == QStringLiteral("tv")
                || t == QStringLiteral("mirror") || t == QStringLiteral("art_frame") || t == QStringLiteral("whiteboard"))
                continue;
            if (n.height < 0.35) continue;
            const double base = levelElevation(n.levelId) + n.elevation + n.position.y;
            if (base > floorY + 1.35 || base + n.height < floorY + 0.25) continue;
            const double rad = degToRad(n.rotation);
            const double c = std::cos(rad), s = std::sin(rad);
            const double dx = p.x() - n.position.x, dz = p.y() - n.position.z;
            double lx = dx * c + dz * s;
            double lz = -dx * s + dz * c;
            const double hw = n.width / 2.0 + radius;
            const double hd = n.depth / 2.0 + radius;
            if (std::abs(lx) < hw && std::abs(lz) < hd) {
                const double penX = hw - std::abs(lx);
                const double penZ = hd - std::abs(lz);
                if (penX < penZ) lx = lx >= 0.0 ? hw : -hw;
                else lz = lz >= 0.0 ? hd : -hd;
                p = QPointF(n.position.x + c * lx - s * lz, n.position.z + s * lx + c * lz);
                pushed = true;
            }
        }
        if (!pushed) break;
    }
    Q_UNUSED(from);
    return p;
}

void PascalViewport::advanceFirstPerson(double)
{
    if (!isFirstPerson() || !moveClock_.isValid()) return;
    double dt = moveClock_.restart() / 1000.0;
    if (!std::isfinite(dt) || dt <= 0.0) dt = 1.0 / 60.0;
    dt = qBound(0.001, dt, 0.08);
    stepFirstPerson(dt);
}

void PascalViewport::stepFirstPerson(double dt)
{
    if (!isFirstPerson() || dt <= 0.0) return;
    auto down = [&](int key) { return keysDown_.contains(key); };
    double fwd = 0.0, strafe = 0.0, up = 0.0;
    if (down(Qt::Key_W) || down(Qt::Key_Up)) fwd += 1.0;
    if (down(Qt::Key_S) || down(Qt::Key_Down)) fwd -= 1.0;
    if (down(Qt::Key_D) || down(Qt::Key_Right)) strafe += 1.0;
    if (down(Qt::Key_A) || down(Qt::Key_Left)) strafe -= 1.0;
    if (down(Qt::Key_E) || down(Qt::Key_Space)) up += 1.0;
    if (down(Qt::Key_Q) || down(Qt::Key_Control)) up -= 1.0;
    const bool run = down(Qt::Key_Shift);
    const double yawRad = degToRad(fpYaw_);
    if (cameraMode_ == QStringLiteral("walk")) {
        const Vec3 fwdVec(std::sin(yawRad), 0.0, -std::cos(yawRad));
        const Vec3 rightVec(std::cos(yawRad), 0.0, std::sin(yawRad));
        Vec3 move = fwdVec * fwd + rightVec * strafe;
        const double len = std::sqrt(fwd * fwd + strafe * strafe);
        if (len > 1e-6) move = move / len;
        const double speed = run ? 4.8 : 2.5;
        const QPointF from(fpPos_.x, fpPos_.z);
        const QPointF to(from.x() + move.x * speed * dt, from.y() + move.z * speed * dt);
        const QPointF next = collideWalkPosition(from, to, fpFloorY_);
        const double newFloor = floorHeightAt(next.x(), next.y(), fpFloorY_);
        fpPos_.x = next.x();
        fpPos_.z = next.y();
        fpFloorY_ = newFloor;
        fpPos_.y = fpFloorY_ + 1.68;
        if (len > 1e-6) walkBobPhase_ += dt * (run ? 11.0 : 8.0);
        else walkBobPhase_ *= 0.82;
    } else {
        Vec3 forward, right, upVec;
        cameraBasis(forward, right, upVec);
        const Vec3 move = forward * fwd + right * strafe + Vec3(0.0, 1.0, 0.0) * up;
        const double speed = run ? 9.0 : 3.6;
        fpPos_ = fpPos_ + move * (speed * dt);
        fpPos_.x = qBound(-400.0, fpPos_.x, 400.0);
        fpPos_.y = qBound(-1.0, fpPos_.y, 90.0);
        fpPos_.z = qBound(-400.0, fpPos_.z, 400.0);
    }
    update();
}

Vec3 PascalViewport::screenRayOrigin(const QPointF& screen) const
{
    Vec3 forward, right, up;
    cameraBasis(forward, right, up);
    const Vec3 eye = cameraEye();
    const bool ortho = !isFirstPerson() && (camera_.ortho || viewMode_ == QStringLiteral("ortho"));
    if (!ortho) return eye;
    const double focal = (height() / 2.0) / std::tan(degToRad(camera_.fov / 2.0));
    const double scale = focal / qMax(1.0, camera_.distance);
    const double cx = (screen.x() - width() / 2.0) / scale;
    const double cy = (height() / 2.0 - screen.y()) / scale;
    return eye + right * cx + up * cy;
}

Vec3 PascalViewport::screenRayDirection(const QPointF& screen) const
{
    Vec3 forward, right, up;
    cameraBasis(forward, right, up);
    const bool ortho = !isFirstPerson() && (camera_.ortho || viewMode_ == QStringLiteral("ortho"));
    if (ortho) return forward;
    const double focal = (height() / 2.0) / std::tan(degToRad(camera_.fov / 2.0));
    const double cx = (screen.x() - width() / 2.0) / focal;
    const double cy = (height() / 2.0 - screen.y()) / focal;
    return (forward + right * cx + up * cy).normalized();
}

bool PascalViewport::raycastScene(const Vec3& origin, const Vec3& dirIn, Vec3* hitPoint, Vec3* hitNormal,
                                  QString* nodeId, QString* nodeType, double* distance) const
{
    if (!doc_) return false;
    const Vec3 dir = dirIn.normalized();
    if (dir.length() < 1e-6) return false;
    const PascalSceneData& scene = doc_->scene();
    double bestT = 1e9;
    Vec3 bestPoint;
    Vec3 bestNormal(0, 1, 0);
    QString bestId;
    QString bestType;
    auto accept = [&](double t, const Vec3& point, const Vec3& normal, const QString& id, const QString& type) {
        if (t > 0.02 && t < bestT) {
            bestT = t;
            bestPoint = point;
            bestNormal = normal;
            bestId = id;
            bestType = type;
        }
    };
    auto levelElevation = [&](const QString& levelId) {
        for (const PascalLevel& l : scene.levels)
            if (l.id == levelId) return l.elevation;
        return 0.0;
    };
    auto rayOBB = [&](double cx, double cz, double rotDeg, double w, double d, double y0, double y1,
                      double* outT, Vec3* outNormal) -> bool {
        if (w <= 1e-4 || d <= 1e-4 || y1 <= y0 + 1e-4) return false;
        const double rad = degToRad(rotDeg);
        const double c = std::cos(rad), s = std::sin(rad);
        const double rx = origin.x - cx, rz = origin.z - cz;
        const Vec3 lo(rx * c + rz * s, origin.y, -rx * s + rz * c);
        const Vec3 ld(dir.x * c + dir.z * s, dir.y, -dir.x * s + dir.z * c);
        double tmin = 1e-4, tmax = 1e9;
        int hitAxis = -1;
        double hitSign = 1.0;
        const double mins[3] = {-w / 2.0, y0, -d / 2.0};
        const double maxs[3] = {w / 2.0, y1, d / 2.0};
        const double los[3] = {lo.x, lo.y, lo.z};
        const double lds[3] = {ld.x, ld.y, ld.z};
        for (int axis = 0; axis < 3; ++axis) {
            if (std::abs(lds[axis]) < 1e-9) {
                if (los[axis] < mins[axis] || los[axis] > maxs[axis]) return false;
                continue;
            }
            double t1 = (mins[axis] - los[axis]) / lds[axis];
            double t2 = (maxs[axis] - los[axis]) / lds[axis];
            double sign = -1.0;
            if (t1 > t2) { std::swap(t1, t2); sign = 1.0; }
            if (t1 > tmin) { tmin = t1; hitAxis = axis; hitSign = sign; }
            if (t2 < tmax) tmax = t2;
            if (tmin > tmax) return false;
        }
        if (hitAxis < 0 || tmax < 1e-4) return false;
        if (outNormal) {
            if (hitAxis == 0) *outNormal = Vec3(c * hitSign, 0.0, s * hitSign);
            else if (hitAxis == 1) *outNormal = Vec3(0.0, hitSign, 0.0);
            else *outNormal = Vec3(-s * hitSign, 0.0, c * hitSign);
        }
        *outT = tmin;
        return true;
    };
    QHash<QString, QVector<const PascalNode*>> openingsByWall;
    for (const PascalNode& n : scene.nodes) {
        if (n.type != PascalNodeType::Door && n.type != PascalNodeType::Window) continue;
        const QString wallId = n.extra.value(QStringLiteral("wallId")).toString();
        if (!wallId.isEmpty()) openingsByWall[wallId].append(&n);
    }
    auto levelVisible = [&](const QString& levelId) {
        for (const PascalLevel& l : scene.levels)
            if (l.id == levelId && !l.visible) return false;
        return true;
    };
    for (const PascalNode& n : scene.nodes) {
        if (!n.visible || !levelVisible(n.levelId)) continue;
        const double base = levelElevation(n.levelId) + n.elevation;
        if (n.type == PascalNodeType::Site && n.footprint.size() >= 3) {
            if (std::abs(dir.y) < 1e-6) continue;
            const double t = (base - origin.y) / dir.y;
            if (t <= 0.02) continue;
            const Vec3 hp = origin + dir * t;
            if (pointInPolygon2D(QPointF(hp.x, hp.z), n.footprint)) accept(t, hp, Vec3(0, 1, 0), n.id, QStringLiteral("floor"));
        } else if (n.type == PascalNodeType::Room && n.footprint.size() >= 3) {
            if (std::abs(dir.y) < 1e-6) continue;
            const double topY = base + 0.025;
            const double t = (topY - origin.y) / dir.y;
            if (t <= 0.02) continue;
            const Vec3 hp = origin + dir * t;
            if (pointInPolygon2D(QPointF(hp.x, hp.z), n.footprint)) accept(t, hp, Vec3(0, 1, 0), n.id, QStringLiteral("floor"));
        } else if (n.type == PascalNodeType::Slab && n.footprint.size() >= 3) {
            if (n.extra.value(QStringLiteral("site")).toBool() || n.extra.value(QStringLiteral("canopy")).toBool()) continue;
            if (std::abs(dir.y) < 1e-6) continue;
            const double t = (base - origin.y) / dir.y;
            if (t <= 0.02) continue;
            const Vec3 hp = origin + dir * t;
            if (pointInPolygon2D(QPointF(hp.x, hp.z), n.footprint)) accept(t, hp, Vec3(0, 1, 0), n.id, QStringLiteral("floor"));
        } else if (n.type == PascalNodeType::Wall) {
            const double length = std::hypot(n.end.x() - n.start.x(), n.end.y() - n.start.y());
            if (length < 0.05) continue;
            const double thickness = n.thickness > 0.001 ? n.thickness : 0.2;
            const QPointF mid((n.start.x() + n.end.x()) / 2.0, (n.start.y() + n.end.y()) / 2.0);
            const double angle = radToDeg(std::atan2(n.end.y() - n.start.y(), n.end.x() - n.start.x()));
            double t = 0.0;
            Vec3 normal;
            if (!rayOBB(mid.x(), mid.y(), angle, length, thickness, base, base + n.height, &t, &normal)) continue;
            const Vec3 hp = origin + dir * t;
            bool insideOpening = false;
            const QPointF u((n.end.x() - n.start.x()) / length, (n.end.y() - n.start.y()) / length);
            for (const PascalNode* op : openingsByWall.value(n.id)) {
                if (!op->visible || op->levelId != n.levelId) continue;
                const double s = (hp.x - n.start.x()) * u.x() + (hp.z - n.start.y()) * u.y();
                const double opS = (op->position.x - n.start.x()) * u.x() + (op->position.z - n.start.y()) * u.y();
                if (std::abs(s - opS) > op->width / 2.0 + 0.02) continue;
                const double opBase = levelElevation(op->levelId) + op->elevation + op->position.y;
                const double y0 = opBase + (op->type == PascalNodeType::Window ? qMax(0.0, op->sill) : 0.0);
                const double y1 = y0 + op->height;
                if (hp.y >= y0 - 0.02 && hp.y <= y1 + 0.02) { insideOpening = true; break; }
            }
            if (!insideOpening) accept(t, hp, normal, n.id, QStringLiteral("wall"));
        } else if (n.type == PascalNodeType::Door || n.type == PascalNodeType::Window) {
            const double opBase = base + n.position.y;
            const double y0 = opBase + (n.type == PascalNodeType::Window ? qMax(0.0, n.sill) : 0.0);
            double t = 0.0;
            Vec3 normal;
            if (rayOBB(n.position.x, n.position.z, n.rotation, n.width, 0.18, y0, y0 + n.height, &t, &normal)) {
                const Vec3 hp = origin + dir * t;
                accept(t, hp, normal, n.id, n.type == PascalNodeType::Door ? QStringLiteral("door") : QStringLiteral("window"));
            }
        } else if (n.type == PascalNodeType::Furniture) {
            const double furnBase = base + n.position.y;
            double t = 0.0;
            Vec3 normal;
            if (rayOBB(n.position.x, n.position.z, n.rotation, n.width, n.depth, furnBase, furnBase + n.height, &t, &normal)) {
                const Vec3 hp = origin + dir * t;
                accept(t, hp, normal, n.id, QStringLiteral("item"));
            }
        } else if (n.type == PascalNodeType::Column) {
            double t = 0.0;
            Vec3 normal;
            if (rayOBB(n.position.x, n.position.z, n.rotation, n.width, n.depth, base, base + n.height, &t, &normal)) {
                const Vec3 hp = origin + dir * t;
                accept(t, hp, normal, n.id, QStringLiteral("item"));
            }
        }
    }
    if (bestT > 1e8 && std::abs(dir.y) > 1e-5) {
        const double planeY = doc_->activeLevel().elevation + 0.02;
        const double t = (planeY - origin.y) / dir.y;
        if (t > 0.02 && t < 1e8) {
            bestT = t;
            bestPoint = origin + dir * t;
            bestNormal = Vec3(0, 1, 0);
            bestId.clear();
            bestType = QStringLiteral("floor");
        }
    }
    if (bestT > 1e8) return false;
    if (hitPoint) *hitPoint = bestPoint;
    if (hitNormal) *hitNormal = bestNormal;
    if (nodeId) *nodeId = bestId;
    if (nodeType) *nodeType = bestType;
    if (distance) *distance = bestT;
    return true;
}

void PascalViewport::resolveMarkContext(PascalMarkedSpot& spot) const
{
    if (!doc_ || !spot.active) return;
    const PascalSceneData& scene = doc_->scene();
    const PascalNode* target = spot.targetId.isEmpty() ? nullptr : doc_->node(spot.targetId);
    if (target && !target->levelId.isEmpty()) spot.levelId = target->levelId;
    if (spot.levelId.isEmpty()) spot.levelId = doc_->activeLevelId();
    spot.levelName.clear();
    double elev = doc_->activeLevel().elevation;
    for (const PascalLevel& l : scene.levels) {
        if (l.id == spot.levelId) { spot.levelName = l.name; elev = l.elevation; break; }
    }
    if (spot.levelName.isEmpty() && !scene.levels.isEmpty()) {
        spot.levelId = doc_->activeLevelId();
        spot.levelName = doc_->activeLevel().name;
        elev = doc_->activeLevel().elevation;
    }
    spot.floorY = elev + 0.02;
    if (target && target->type == PascalNodeType::Room) {
        spot.roomId = target->id;
        spot.roomName = target->name;
    } else {
        QString roomId;
        const QString roomName = roomNameAtPlan(spot.plan, spot.levelId, &roomId);
        spot.roomId = roomId;
        spot.roomName = roomName;
    }
    if (target) {
        switch (target->type) {
        case PascalNodeType::Wall:
            spot.targetType = QStringLiteral("wall");
            spot.targetName = target->wallType == QStringLiteral("exterior") ? QStringLiteral("Exterior wall") : QStringLiteral("Wall");
            break;
        case PascalNodeType::Door:
            spot.targetType = QStringLiteral("door");
            spot.targetName = target->name.isEmpty() ? QStringLiteral("Door") : target->name;
            break;
        case PascalNodeType::Window:
            spot.targetType = QStringLiteral("window");
            spot.targetName = target->name.isEmpty() ? QStringLiteral("Window") : target->name;
            break;
        case PascalNodeType::Furniture:
            spot.targetType = QStringLiteral("item");
            spot.targetName = target->name.isEmpty() ? (target->itemType.isEmpty() ? QStringLiteral("Item") : target->itemType) : target->name;
            break;
        case PascalNodeType::Room:
            if (spot.targetType.isEmpty() || spot.targetType == QStringLiteral("room")) spot.targetType = QStringLiteral("floor");
            if (spot.targetName.isEmpty()) spot.targetName = target->name;
            break;
        case PascalNodeType::Site:
            spot.targetType = QStringLiteral("floor");
            spot.targetName = QStringLiteral("Ground");
            break;
        default:
            break;
        }
    }
    if (spot.targetType.isEmpty()) spot.targetType = QStringLiteral("floor");
    if (spot.targetName.isEmpty()) {
        if (spot.targetType == QStringLiteral("wall")) spot.targetName = QStringLiteral("Wall");
        else if (spot.targetType == QStringLiteral("floor"))
            spot.targetName = spot.roomName.isEmpty() ? QStringLiteral("Floor") : spot.roomName;
    }
}

bool PascalViewport::placeMarkFromRay(const Vec3& origin, const Vec3& dir)
{
    if (!doc_) return false;
    Vec3 hit;
    Vec3 normal;
    QString id;
    QString type;
    if (!raycastScene(origin, dir, &hit, &normal, &id, &type)) {
        emit statusMessage(QStringLiteral("Aim at the floor, wall or an object to mark a spot"));
        return false;
    }
    PascalMarkedSpot spot;
    spot.active = true;
    spot.plan = QPointF(hit.x, hit.z);
    spot.hitPoint = hit;
    spot.normal = normal;
    spot.targetId = id;
    spot.targetType = type;
    resolveMarkContext(spot);
    mark_ = spot;
    update();
    emit markedSpotChanged();
    emit statusMessage(QStringLiteral("Marked %1 — describe the work here in AI Planner").arg(mark_.label()));
    return true;
}

bool PascalViewport::placeMarkAtPlan(const QPointF& plan, double y)
{
    if (!doc_) return false;
    const PascalLevel& level = doc_->activeLevel();
    const double floorY = level.elevation + 0.02;
    PascalMarkedSpot spot;
    spot.active = true;
    spot.plan = plan;
    spot.hitPoint = Vec3(plan.x(), y >= 0.0 ? y : floorY, plan.y());
    spot.normal = Vec3(0.0, 1.0, 0.0);
    spot.levelId = level.id;
    spot.targetType = QStringLiteral("floor");
    QString roomId;
    const QString roomName = roomNameAtPlan(plan, level.id, &roomId);
    spot.roomId = roomId;
    spot.roomName = roomName;
    spot.targetId = roomId;
    resolveMarkContext(spot);
    if (spot.targetType != QStringLiteral("floor") && !roomId.isEmpty()) {
        // A floor mark is always for the room at the point; the AI uses the room/point context.
        spot.targetType = QStringLiteral("floor");
        spot.targetId = roomId;
        spot.targetName = roomName;
    }
    mark_ = spot;
    update();
    emit markedSpotChanged();
    emit statusMessage(QStringLiteral("Marked %1 — describe the work here in AI Planner").arg(mark_.label()));
    return true;
}

bool PascalViewport::markAtCrosshair()
{
    if (!doc_) return false;
    Vec3 forward, right, up;
    cameraBasis(forward, right, up);
    return placeMarkFromRay(cameraEye(), forward);
}

void PascalViewport::refreshMarkedSpot()
{
    if (!mark_.active || !doc_) return;
    if (!mark_.targetId.isEmpty() && !doc_->node(mark_.targetId)) {
        mark_.targetId.clear();
        mark_.targetType = QStringLiteral("floor");
        mark_.targetName.clear();
    }
    resolveMarkContext(mark_);
    update();
    emit markedSpotChanged();
}

void PascalViewport::clearMark()
{
    if (!mark_.active) return;
    mark_ = PascalMarkedSpot();
    update();
    emit markedSpotChanged();
}

void PascalViewport::fitView()
{
    if (!doc_) return;
    if (isFirstPerson()) setCameraMode(QStringLiteral("orbit"));
    double minX = 1e9, maxX = -1e9, minZ = 1e9, maxZ = -1e9, maxH = 3.0;
    bool any = false;
    auto includePoint = [&](double x, double z) {
        minX = qMin(minX, x); maxX = qMax(maxX, x);
        minZ = qMin(minZ, z); maxZ = qMax(maxZ, z);
        any = true;
    };
    auto includeNodeBounds = [&](const PascalNode& n, bool structuralOnly) {
        if (n.type == PascalNodeType::Site) return;
        if (structuralOnly && n.type != PascalNodeType::Wall && n.type != PascalNodeType::Room
            && n.type != PascalNodeType::Roof && n.type != PascalNodeType::Slab)
            return;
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
    };
    for (const PascalNode& n : doc_->nodes()) includeNodeBounds(n, true);
    if (!any) {
        for (const PascalNode& n : doc_->nodes()) includeNodeBounds(n, false);
    }
    if (any) {
        const double margin = 1.4;
        minX -= margin; maxX += margin; minZ -= margin; maxZ += margin;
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
    camera_.distance = qBound(5.0, radius / std::sin(degToRad(camera_.fov / 2.0)) * 0.84, maxDistance);
    update();
}

void PascalViewport::resetView()
{
    fitView();
}

void PascalViewport::zoomIn()
{
    if (isFirstPerson()) {
        Vec3 forward, right, up;
        cameraBasis(forward, right, up);
        if (cameraMode_ == QStringLiteral("walk")) {
            const Vec3 fwd(std::sin(degToRad(fpYaw_)), 0.0, -std::cos(degToRad(fpYaw_)));
            const QPointF from(fpPos_.x, fpPos_.z);
            const QPointF next = collideWalkPosition(from, QPointF(from.x() + fwd.x * 0.65, from.y() + fwd.z * 0.65), fpFloorY_);
            fpPos_.x = next.x(); fpPos_.z = next.y();
            fpFloorY_ = floorHeightAt(fpPos_.x, fpPos_.z, fpFloorY_);
            fpPos_.y = fpFloorY_ + 1.68;
        } else {
            fpPos_ = fpPos_ + forward * 0.65;
        }
        update();
        return;
    }
    if (is3D()) camera_.distance = qBound(2.0, camera_.distance * 0.85, 200.0);
    else scale2D_ = qBound(2.0, scale2D_ * 1.15, 400.0);
    update();
}

void PascalViewport::zoomOut()
{
    if (isFirstPerson()) {
        Vec3 forward, right, up;
        cameraBasis(forward, right, up);
        if (cameraMode_ == QStringLiteral("walk")) {
            const Vec3 fwd(std::sin(degToRad(fpYaw_)), 0.0, -std::cos(degToRad(fpYaw_)));
            const QPointF from(fpPos_.x, fpPos_.z);
            const QPointF next = collideWalkPosition(from, QPointF(from.x() - fwd.x * 0.65, from.y() - fwd.z * 0.65), fpFloorY_);
            fpPos_.x = next.x(); fpPos_.z = next.y();
            fpFloorY_ = floorHeightAt(fpPos_.x, fpPos_.z, fpFloorY_);
            fpPos_.y = fpFloorY_ + 1.68;
        } else {
            fpPos_ = fpPos_ - forward * 0.65;
        }
        update();
        return;
    }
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
    if (tool == QStringLiteral("mark")) return QStringLiteral("Mark");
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
    if (cameraMode_ == QStringLiteral("walk"))
        return QStringLiteral("WASD move · Drag to look · Shift run · M mark · Esc exit");
    if (cameraMode_ == QStringLiteral("fly"))
        return QStringLiteral("WASD fly · Q/E or Space/Ctrl down/up · Drag to look · Shift boost · M mark · Esc exit");
    if (tool_ == QStringLiteral("mark"))
        return markedSpot().active ? QStringLiteral("Click another surface to move the mark · Open AI Planner to work here")
                                   : QStringLiteral("Click a floor, wall or object to mark a spot for the AI");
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
    if (isFirstPerson()) {
        setCursor(tool_ == QStringLiteral("mark") ? Qt::CrossCursor : Qt::ArrowCursor);
    } else if (tool_ == QStringLiteral("orbit") || tool_ == QStringLiteral("pan") || spaceHeld_)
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

    if (isFirstPerson()) {
        mouseDown_ = true;
        firstPersonLooking_ = true;
        firstPersonDragged_ = false;
        lastMouse_ = pos;
        pressScreen_ = pos;
        setCursor(Qt::ClosedHandCursor);
        return;
    }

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
    if (tool_ == QStringLiteral("mark")) { placeMarkFromRay(screenRayOrigin(pos), screenRayDirection(pos)); return; }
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

    if (isFirstPerson()) {
        if (firstPersonLooking_ && (event->buttons() & (Qt::LeftButton | Qt::RightButton | Qt::MiddleButton))) {
            if ((pos - pressScreen_).manhattanLength() > 2.0) firstPersonDragged_ = true;
            fpYaw_ += delta.x() * 0.22;
            fpPitch_ = qBound(-78.0, fpPitch_ - delta.y() * 0.18, 78.0);
            update();
        }
        return;
    }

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
        || tool_ == QStringLiteral("tree") || tool_ == QStringLiteral("stair")
        || tool_ == QStringLiteral("mark")) {
        update();
    }
}

void PascalViewport::mouseReleaseEvent(QMouseEvent* event)
{
    Q_UNUSED(event);
    if (isFirstPerson()) {
        if (firstPersonLooking_ && !firstPersonDragged_ && tool_ == QStringLiteral("mark"))
            markAtCrosshair();
        firstPersonLooking_ = false;
        firstPersonDragged_ = false;
        mouseDown_ = false;
        updateCursorForTool();
        update();
        return;
    }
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
    if (isFirstPerson()) {
        Vec3 forward, right, up;
        cameraBasis(forward, right, up);
        const double dist = steps * 0.65;
        if (cameraMode_ == QStringLiteral("walk")) {
            const Vec3 fwd(std::sin(degToRad(fpYaw_)), 0.0, -std::cos(degToRad(fpYaw_)));
            const QPointF from(fpPos_.x, fpPos_.z);
            const QPointF next = collideWalkPosition(from, QPointF(from.x() + fwd.x * dist, from.y() + fwd.z * dist), fpFloorY_);
            fpPos_.x = next.x(); fpPos_.z = next.y();
            fpFloorY_ = floorHeightAt(fpPos_.x, fpPos_.z, fpFloorY_);
            fpPos_.y = fpFloorY_ + 1.68;
        } else {
            fpPos_ = fpPos_ + forward * dist;
            fpPos_.y = qBound(-1.0, fpPos_.y, 90.0);
        }
        update();
        event->accept();
        return;
    }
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
    if (isFirstPerson()) {
        const int key = event->key();
        if (key == Qt::Key_Escape) {
            setCameraMode(QStringLiteral("orbit"));
            return;
        }
        if (key == Qt::Key_M) {
            markAtCrosshair();
            return;
        }
        if (key == Qt::Key_W || key == Qt::Key_A || key == Qt::Key_S || key == Qt::Key_D
            || key == Qt::Key_Up || key == Qt::Key_Down || key == Qt::Key_Left || key == Qt::Key_Right
            || key == Qt::Key_Q || key == Qt::Key_E || key == Qt::Key_Space
            || key == Qt::Key_Shift || key == Qt::Key_Control) {
            keysDown_.insert(key);
            event->accept();
            return;
        }
    }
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
    if (event->key() == Qt::Key_M && !(event->modifiers() & Qt::ControlModifier)) {
        setTool(QStringLiteral("mark"));
        return;
    }
    QWidget::keyPressEvent(event);
}

void PascalViewport::keyReleaseEvent(QKeyEvent* event)
{
    keysDown_.remove(event->key());
    if (event->key() == Qt::Key_Space && !isFirstPerson()) {
        spaceHeld_ = false;
        updateCursorForTool();
    }
    QWidget::keyReleaseEvent(event);
}

void PascalViewport::focusOutEvent(QFocusEvent* event)
{
    keysDown_.clear();
    firstPersonLooking_ = false;
    firstPersonDragged_ = false;
    spaceHeld_ = false;
    updateCursorForTool();
    QWidget::focusOutEvent(event);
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
    const bool ortho = !isFirstPerson() && (camera_.ortho || viewMode_ == QStringLiteral("ortho"));
    const double focal = (height() / 2.0) / std::tan(degToRad(camera_.fov / 2.0));
    const double orthoScale = focal / qMax(1.0, camera_.distance);
    const bool mapActive = mapContextActive();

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

    // Sky and distant ground backdrop.
    {
        const QString preset = env.skyPreset.trimmed().toLower();
        QColor skyTop(QStringLiteral("#4f8fcf")), skyMid(QStringLiteral("#8ec1ea")), skyHorizon(QStringLiteral("#e6eef4"));
        QColor groundNear(QStringLiteral("#7e9a6c")), groundFar(QStringLiteral("#b9c9b4"));
        if (preset == QStringLiteral("golden")) {
            skyTop = QColor(QStringLiteral("#3f6da2")); skyMid = QColor(QStringLiteral("#e9b678")); skyHorizon = QColor(QStringLiteral("#ffe4b5"));
            groundNear = QColor(QStringLiteral("#6d7d57")); groundFar = QColor(QStringLiteral("#d7c39d"));
        } else if (preset == QStringLiteral("overcast")) {
            skyTop = QColor(QStringLiteral("#8b98a7")); skyMid = QColor(QStringLiteral("#b5bfc9")); skyHorizon = QColor(QStringLiteral("#d8dde2"));
            groundNear = QColor(QStringLiteral("#78856f")); groundFar = QColor(QStringLiteral("#b6bdb4"));
        } else if (preset == QStringLiteral("dusk")) {
            skyTop = QColor(QStringLiteral("#242a4d")); skyMid = QColor(QStringLiteral("#7a4f70")); skyHorizon = QColor(QStringLiteral("#e39a78"));
            groundNear = QColor(QStringLiteral("#3d4650")); groundFar = QColor(QStringLiteral("#8c6d68"));
        } else if (preset == QStringLiteral("night")) {
            skyTop = QColor(QStringLiteral("#0a1020")); skyMid = QColor(QStringLiteral("#121c30")); skyHorizon = QColor(QStringLiteral("#24324a"));
            groundNear = QColor(QStringLiteral("#1a222d")); groundFar = QColor(QStringLiteral("#26313f"));
        }
        double horizonY = height() * 0.45;
        if (ortho) {
            horizonY = height() * 0.5;
        } else if (isFirstPerson()) {
            horizonY = height() / 2.0 + focal * std::tan(degToRad(fpPitch_));
        } else {
            horizonY = height() / 2.0 - focal * std::tan(degToRad(camera_.pitch));
        }
        if (horizonY > 0.0) {
            const double bottom = qMin(double(height()), horizonY);
            QLinearGradient skyGrad(0, 0, 0, qMax(1.0, bottom));
            skyGrad.setColorAt(0.0, skyTop);
            skyGrad.setColorAt(0.62, skyMid);
            skyGrad.setColorAt(1.0, skyHorizon);
            painter.fillRect(QRectF(0, 0, width(), bottom), skyGrad);
            if (!ortho && horizonY > 24.0 && preset != QStringLiteral("night")) {
                const double sunAzR = degToRad(env.sunAzimuth);
                const double sunAltR = degToRad(qBound(4.0, env.sunAltitude, 88.0));
                const Vec3 sunDir(std::cos(sunAltR) * std::sin(sunAzR), std::sin(sunAltR), std::cos(sunAltR) * std::cos(sunAzR));
                const Vec3 sd(sunDir.dot(right), sunDir.dot(up), sunDir.dot(forward));
                if (sd.z > 0.1) {
                    const QPointF sunScreen(width() / 2.0 + sd.x * focal / sd.z, height() / 2.0 - sd.y * focal / sd.z);
                    if (sunScreen.y() < horizonY + 10.0) {
                        const QColor sunCol = preset == QStringLiteral("dusk") || preset == QStringLiteral("golden")
                            ? QColor(255, 180, 110) : QColor(255, 248, 220);
                        QRadialGradient halo(sunScreen, qMin(width(), height()) * 0.28);
                        halo.setColorAt(0.0, withAlpha(sunCol, 150));
                        halo.setColorAt(0.22, withAlpha(sunCol, 60));
                        halo.setColorAt(1.0, withAlpha(sunCol, 0));
                        painter.setPen(Qt::NoPen);
                        painter.setBrush(halo);
                        painter.drawEllipse(sunScreen, qMin(width(), height()) * 0.28, qMin(width(), height()) * 0.28);
                    }
                }
                const int cloudCount = preset == QStringLiteral("overcast") ? 10 : 6;
                for (int i = 0; i < cloudCount; ++i) {
                    const double cx = width() * (0.06 + 0.9 * hash01(i * 7 + 3));
                    const double cy = qMin(horizonY * 0.72, 18.0 + horizonY * 0.55 * hash01(i * 7 + 5));
                    const double cw = width() * (0.055 + 0.055 * hash01(i * 7 + 9));
                    const double ch = cw * 0.28;
                    painter.setPen(Qt::NoPen);
                    painter.setBrush(QColor(255, 255, 255, preset == QStringLiteral("overcast") ? 42 : 28));
                    painter.drawEllipse(QPointF(cx, cy), cw, ch);
                    painter.setBrush(QColor(255, 255, 255, preset == QStringLiteral("overcast") ? 30 : 18));
                    painter.drawEllipse(QPointF(cx + cw * 0.45, cy + ch * 0.3), cw * 0.72, ch * 0.8);
                }
            }
        }
        if (horizonY < height()) {
            const double top = qMax(0.0, horizonY);
            QLinearGradient groundGrad(0, top, 0, height());
            groundGrad.setColorAt(0.0, groundFar);
            groundGrad.setColorAt(0.25, shadeColor(groundNear, 1.08));
            groundGrad.setColorAt(1.0, shadeColor(groundNear, 0.82));
            painter.fillRect(QRectF(0, top, width(), height() - top), groundGrad);
        }
    }
    if (mapActive) drawMapContext3D(painter, scene);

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
            const QColor baseMat = materialColor(n.material);
            const QRectF bounds = poly.boundingRect();
            QLinearGradient grad(bounds.topLeft(), bounds.bottomRight());
            grad.setColorAt(0.0, shadeColor(baseMat, 0.98));
            grad.setColorAt(0.55, shadeColor(baseMat, 0.86));
            grad.setColorAt(1.0, shadeColor(baseMat, 0.74));
            painter.setPen(QPen(shadeColor(baseMat, 1.18, 0.7), 1.2));
            painter.setBrush(grad);
            painter.drawPolygon(poly);
            if (bounds.width() > 80.0 && bounds.height() > 60.0) {
                painter.save();
                QPainterPath clip;
                clip.addPolygon(poly);
                clip.closeSubpath();
                painter.setClipPath(clip);
                double minX = 1e9, maxX = -1e9, minZ = 1e9, maxZ = -1e9;
                for (const QPointF& p : n.footprint) {
                    minX = qMin(minX, p.x()); maxX = qMax(maxX, p.x());
                    minZ = qMin(minZ, p.y()); maxZ = qMax(maxZ, p.y());
                }
                const int pattern = patternForMaterial(n.material);
                if (pattern == 9) {
                    const QColor dark = shadeColor(baseMat, 0.62, 0.55);
                    const QColor light = shadeColor(baseMat, 1.32, 0.45);
                    for (int k = 0; k < 150; ++k) {
                        const double px = minX + (maxX - minX) * hash01(k * 5 + 11);
                        const double pz = minZ + (maxZ - minZ) * hash01(k * 5 + 13);
                        const Vec3 pp(px, topY + 0.005, pz);
                        const Vec3 cp = toCam(pp);
                        if (cp.z <= 0.2) continue;
                        const QPointF sp = camToScreen(cp);
                        const double len = 2.0 + 4.5 * hash01(k * 5 + 17);
                        const double ang = -1.1 + 2.2 * hash01(k * 5 + 19);
                        painter.setPen(QPen((k % 3 == 0) ? light : dark, 1.0 + 0.6 * hash01(k), Qt::SolidLine, Qt::RoundCap));
                        painter.drawLine(sp, sp + QPointF(std::cos(ang) * len, -std::abs(std::sin(ang)) * len * 0.75));
                    }
                } else if (pattern == 10) {
                    painter.setPen(Qt::NoPen);
                    for (int k = 0; k < 60; ++k) {
                        const double px = minX + (maxX - minX) * hash01(k * 3 + 21);
                        const double pz = minZ + (maxZ - minZ) * hash01(k * 3 + 23);
                        const Vec3 cp = toCam(Vec3(px, topY + 0.005, pz));
                        if (cp.z <= 0.2) continue;
                        const QPointF sp = camToScreen(cp);
                        painter.setBrush(QColor(255, 255, 255, 12 + int(hash01(k * 3 + 27) * 16)));
                        painter.drawEllipse(sp, 1.0 + hash01(k) * 1.6, 0.7 + hash01(k + 2) * 1.1);
                    }
                } else if (pattern == 3 || pattern == 6) {
                    const QColor line = shadeColor(baseMat, 0.66, 0.4);
                    painter.setPen(QPen(line, 1.0));
                    const double step = pattern == 3 ? 0.32 : 1.2;
                    const int count = qBound(2, int((maxZ - minZ) / step), 26);
                    for (int k = 1; k < count; ++k) {
                        const double pz = minZ + (maxZ - minZ) * k / count;
                        const QPointF a = camToScreen(toCam(Vec3(minX, topY + 0.004, pz)));
                        const QPointF b = camToScreen(toCam(Vec3(maxX, topY + 0.004, pz)));
                        painter.drawLine(a, b);
                    }
                }
                painter.restore();
            }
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

    // Soft sun shadows on the ground.
    if (!mapActive && !env.xray) {
        const double azR = degToRad(env.sunAzimuth);
        const double altR = degToRad(qBound(6.0, env.sunAltitude, 88.0));
        const Vec3 sunShadow(std::cos(altR) * std::sin(azR), std::sin(altR), std::cos(altR) * std::cos(azR));
        if (sunShadow.y > 0.06) {
            QVector<QPointF> pts;
            auto pushShadowPoint = [&](const Vec3& p) {
                const double t = (p.y - gridY) / sunShadow.y;
                if (t > 0.0) pts.append(QPointF(p.x - sunShadow.x * t, p.z - sunShadow.z * t));
            };
            for (const PascalNode& n : scene.nodes) {
                if (!n.visible || !levelVisible(n.levelId)) continue;
                const double base = levelBaseFor(n.levelId) + n.elevation;
                if (n.type == PascalNodeType::Wall) {
                    const double len = std::hypot(n.end.x() - n.start.x(), n.end.y() - n.start.y());
                    if (len < 0.05) continue;
                    double wallH = n.height;
                    if (env.cutaway) wallH = qMin(wallH, 1.25);
                    pushShadowPoint(Vec3(n.start.x(), base + wallH, n.start.y()));
                    pushShadowPoint(Vec3(n.end.x(), base + wallH, n.end.y()));
                } else if (n.type == PascalNodeType::Roof && env.showRoof && !env.cutaway) {
                    const double w = n.width > 0.2 ? n.width : 8.0;
                    const double d = n.depth > 0.2 ? n.depth : 6.0;
                    const double cx = n.position.x, cz = n.position.z;
                    const double topY = base + qMax(0.3, n.height);
                    for (const QPointF& corner : {QPointF(cx - w / 2.0, cz - d / 2.0), QPointF(cx + w / 2.0, cz - d / 2.0),
                                                  QPointF(cx + w / 2.0, cz + d / 2.0), QPointF(cx - w / 2.0, cz + d / 2.0)}) {
                        pushShadowPoint(Vec3(corner.x(), base, corner.y()));
                        pushShadowPoint(Vec3(corner.x(), topY, corner.y()));
                    }
                } else if (n.type == PascalNodeType::Column) {
                    pushShadowPoint(Vec3(n.position.x, base + n.height, n.position.z));
                }
            }
            if (pts.size() >= 3) {
                std::sort(pts.begin(), pts.end(), [](const QPointF& a, const QPointF& b) {
                    if (std::abs(a.x() - b.x()) > 1e-7) return a.x() < b.x();
                    return a.y() < b.y();
                });
                auto cross2 = [](const QPointF& o, const QPointF& a, const QPointF& b) {
                    return (a.x() - o.x()) * (b.y() - o.y()) - (a.y() - o.y()) * (b.x() - o.x());
                };
                QVector<QPointF> hull;
                for (const QPointF& p : pts) {
                    while (hull.size() >= 2 && cross2(hull.at(hull.size() - 2), hull.last(), p) <= 0.0) hull.removeLast();
                    hull.append(p);
                }
                const int lowerSize = hull.size();
                for (int i = pts.size() - 2; i >= 0; --i) {
                    const QPointF& p = pts.at(i);
                    while (hull.size() > lowerSize && cross2(hull.at(hull.size() - 2), hull.last(), p) <= 0.0) hull.removeLast();
                    hull.append(p);
                }
                if (hull.size() > 1) hull.removeLast();
                QPolygonF shadowPoly;
                bool valid = hull.size() >= 3;
                for (const QPointF& p : hull) {
                    const Vec3 cp = toCam(Vec3(p.x(), gridY + 0.008, p.y()));
                    if (cp.z <= 0.25) { valid = false; break; }
                    shadowPoly << camToScreen(cp);
                }
                if (valid) {
                    painter.save();
                    painter.setPen(Qt::NoPen);
                    painter.setBrush(QColor(20, 27, 38, 44));
                    painter.drawPolygon(shadowPoly);
                    painter.restore();
                }
            }
            for (const PascalNode& n : scene.nodes) {
                if (n.type != PascalNodeType::Tree || !n.visible) continue;
                const double base = levelBaseFor(n.levelId) + n.elevation;
                const double h = base + n.height * 0.45;
                const double t = (h - gridY) / sunShadow.y;
                if (t <= 0.0) continue;
                const QPointF center(n.position.x - sunShadow.x * t, n.position.z - sunShadow.z * t);
                const double r = qMax(0.5, n.width * 0.42);
                QPolygonF poly;
                bool valid = true;
                for (int k = 0; k < 14; ++k) {
                    const double a = 2.0 * 3.14159265358979323846 * k / 14.0;
                    const Vec3 cp = toCam(Vec3(center.x() + std::cos(a) * r, gridY + 0.01, center.y() + std::sin(a) * r));
                    if (cp.z <= 0.25) { valid = false; break; }
                    poly << camToScreen(cp);
                }
                if (valid) {
                    painter.setPen(Qt::NoPen);
                    painter.setBrush(QColor(20, 28, 38, 38));
                    painter.drawPolygon(poly);
                }
            }
        }
    }

    struct Face {
        QVector<Vec3> pts;
        QColor color;
        double depth = 0.0;
        int layer = 1;
        double elevation = 0.0;
        QString nodeId;
        QString material;
        Vec3 origin;
        Vec3 uAxis;
        Vec3 vAxis;
        double uMin = 0.0;
        double uMax = 0.0;
        double vMin = 0.0;
        double vMax = 0.0;
        bool hasUv = false;
        double alpha = 1.0;
    };
    struct Glow {
        Vec3 pos;
        double radius = 1.0;
        QColor color = QColor(255, 220, 160);
        double strength = 0.5;
    };
    QVector<Face> faces;
    QVector<Glow> glows;
    faces.reserve(scene.nodes.size() * 20);
    glows.reserve(32);

    const double sunAz = degToRad(env.sunAzimuth);
    const double sunAlt = degToRad(qBound(4.0, env.sunAltitude, 88.0));
    const Vec3 lightDir(std::cos(sunAlt) * std::sin(sunAz), std::sin(sunAlt), std::cos(sunAlt) * std::cos(sunAz));
    const QString skyPreset = env.skyPreset.trimmed().toLower();
    double sunStrength = 0.62;
    double ambientStrength = qBound(0.16, env.ambient * 0.72 + 0.16, 0.72);
    if (skyPreset == QStringLiteral("night")) { sunStrength = 0.18; ambientStrength = qMax(0.22, ambientStrength * 0.75); }
    else if (skyPreset == QStringLiteral("dusk")) { sunStrength = 0.38; ambientStrength = qMax(0.28, ambientStrength * 0.86); }
    else if (skyPreset == QStringLiteral("golden")) { sunStrength = 0.58; }
    else if (skyPreset == QStringLiteral("overcast")) { sunStrength = 0.28; ambientStrength = qMax(0.5, ambientStrength); }

    bool interiorView = false;
    if (isFirstPerson()) {
        const Vec3 eyeNow = cameraEye();
        for (const PascalNode& n : scene.nodes) {
            if (n.type != PascalNodeType::Room || !n.visible) continue;
            if (n.footprint.size() >= 3 && pointInPolygon2D(QPointF(eyeNow.x, eyeNow.z), n.footprint)) {
                interiorView = true;
                break;
            }
        }
    }
    const double globalAlpha = env.xray ? 0.42 : 1.0;

    auto addGlow = [&](const Vec3& pos, double radius, const QColor& color, double strength) {
        if (glows.size() < 80) glows.append(Glow{pos, radius, color, strength});
    };

    auto addFaceRaw = [&](const QVector<Vec3>& pts, const Vec3& normalIn, const QColor& baseColor,
                          const QString& nodeId, int layer, double elevation, bool cull, double alpha, bool shade,
                          const QString& materialId = QString()) {
        if (pts.size() < 3) return;
        Vec3 normal = normalIn.normalized();
        if (normal.length() < 1e-6) return;
        Vec3 centroid;
        for (const Vec3& p : pts) centroid = centroid + p;
        centroid = centroid / double(pts.size());
        const Vec3 viewVec = ortho ? (forward * -1.0) : (eye - centroid);
        if (cull && normal.dot(viewVec) <= 0.0) return;
        double bright = 1.0;
        if (shade) {
            const double ndl = qMax(0.0, normal.dot(lightDir));
            const double hemi = 0.5 + 0.5 * normal.y;
            double interiorFill = 0.0;
            double amb = ambientStrength;
            double sun = sunStrength * ndl;
            if (interiorView) {
                amb = qMax(ambientStrength, 0.48);
                interiorFill = 0.18 + 0.04 * (1.0 - std::abs(normal.y));
                if (normal.y < -0.5) interiorFill = 0.36;
                else if (normal.y > 0.5) interiorFill = 0.06;
                sun *= 0.32;
            }
            bright = (amb + sun + interiorFill + 0.08 * hemi) * env.exposure;
        }
        QColor col = shadeColor(baseColor, bright, qBound(0.0, alpha * globalAlpha, 1.0));
        if (shade) {
            const double ndl = qMax(0.0, normal.dot(lightDir));
            const double warm = ndl * (interiorView ? 0.35 : 1.0);
            col.setRedF(qBound(0.0, col.redF() * (1.0 + 0.075 * warm), 1.0));
            col.setGreenF(qBound(0.0, col.greenF() * (1.0 + 0.025 * warm), 1.0));
            col.setBlueF(qBound(0.0, col.blueF() * (1.0 - 0.055 * warm + (1.0 - ndl) * (interiorView ? 0.02 : 0.06)), 1.0));
        }
        double depth = 0.0;
        for (const Vec3& p : pts) depth += toCam(p).z;
        depth /= double(pts.size());
        Face f;
        f.pts = pts;
        f.color = col;
        f.depth = depth;
        f.layer = layer;
        f.elevation = elevation;
        f.nodeId = nodeId;
        f.material = materialId;
        f.alpha = qBound(0.0, alpha * globalAlpha, 1.0);
        if (!materialId.isEmpty()) {
            Vec3 u, v;
            if (std::abs(normal.y) < 0.92) {
                u = Vec3(0.0, 1.0, 0.0).cross(normal).normalized();
                if (u.length() < 1e-6) u = Vec3(1.0, 0.0, 0.0);
                v = normal.cross(u).normalized();
                if (v.y < 0.0) v = v * -1.0;
            } else {
                u = Vec3(1.0, 0.0, 0.0);
                v = Vec3(0.0, 0.0, 1.0);
            }
            const Vec3 o = pts.first();
            double uMin = 1e9, uMax = -1e9, vMin = 1e9, vMax = -1e9;
            for (const Vec3& p : pts) {
                const double du = (p - o).dot(u);
                const double dv = (p - o).dot(v);
                uMin = qMin(uMin, du); uMax = qMax(uMax, du);
                vMin = qMin(vMin, dv); vMax = qMax(vMax, dv);
            }
            f.origin = o;
            f.uAxis = u;
            f.vAxis = v;
            f.uMin = uMin; f.uMax = uMax; f.vMin = vMin; f.vMax = vMax;
            f.hasUv = (uMax - uMin > 1e-4 && vMax - vMin > 1e-4);
        }
        faces.append(f);
    };

    auto addFlatPoly = [&](const QVector<QPointF>& footprint, double y, const QColor& color,
                           const QString& nodeId, int layer, double elevation, double alpha = 1.0,
                           const QString& materialId = QString()) {
        if (footprint.size() < 3) return;
        QVector<Vec3> pts;
        pts.reserve(footprint.size());
        for (const QPointF& p : footprint) pts.append(Vec3(p.x(), y, p.y()));
        addFaceRaw(pts, Vec3(0.0, 1.0, 0.0), color, nodeId, layer, elevation, false, alpha, true, materialId);
    };

    auto addBox = [&](const QPointF& centerXZ, double rotation, double width, double depth, double y0, double y1,
                      const QColor& color, const QString& nodeId, int layer = 1, double alpha = 1.0,
                      bool cull = true, double elevation = 0.0, const QString& materialId = QString()) {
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
            addFaceRaw(v, n, color, nodeId, layer, elevation, cull, alpha, true, materialId);
        };
        face({b0, b1, b2, b3});
        face({t0, t1, t2, t3});
        face({b3, b2, t2, t3});
        face({b1, b0, t0, t1});
        face({b2, b1, t1, t2});
        face({b0, b3, t3, t0});
    };

    auto addCone = [&](const QPointF& center, double radius, double y0, double y1, int segments,
                       const QColor& color, const QString& nodeId, int layer = 1, double alpha = 1.0,
                       const QString& materialId = QString()) {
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
            addFaceRaw({p0, p1, apex}, n, color, nodeId, layer, 0.0, true, alpha, true, materialId);
        }
    };

    auto addCylinder = [&](const QPointF& center, double radius, double y0, double y1, int segments,
                           const QColor& color, const QString& nodeId, int layer = 1, double alpha = 1.0,
                           const QString& materialId = QString(), double topRadius = -1.0) {
        if (radius <= 1e-4 || y1 <= y0 + 1e-4) return;
        const double rTop = topRadius >= 0.0 ? topRadius : radius;
        const int segs = qMax(5, segments);
        for (int i = 0; i < segs; ++i) {
            const double a0 = 2.0 * 3.14159265358979323846 * i / segs;
            const double a1 = 2.0 * 3.14159265358979323846 * (i + 1) / segs;
            const Vec3 p0(center.x() + std::cos(a0) * radius, y0, center.y() + std::sin(a0) * radius);
            const Vec3 p1(center.x() + std::cos(a1) * radius, y0, center.y() + std::sin(a1) * radius);
            const Vec3 t0(center.x() + std::cos(a0) * rTop, y1, center.y() + std::sin(a0) * rTop);
            const Vec3 t1(center.x() + std::cos(a1) * rTop, y1, center.y() + std::sin(a1) * rTop);
            const double am = (a0 + a1) * 0.5;
            const Vec3 n = Vec3(std::cos(am) * (y1 - y0), radius - rTop, std::sin(am) * (y1 - y0)).normalized();
            addFaceRaw({p0, p1, t1, t0}, n, color, nodeId, layer, 0.0, true, alpha, true, materialId);
        }
        QVector<Vec3> topPts, bottomPts;
        for (int i = 0; i < segs; ++i) {
            const double a = 2.0 * 3.14159265358979323846 * i / segs;
            topPts.append(Vec3(center.x() + std::cos(a) * rTop, y1, center.y() + std::sin(a) * rTop));
            bottomPts.append(Vec3(center.x() + std::cos(a) * radius, y0, center.y() + std::sin(a) * radius));
        }
        addFaceRaw(topPts, Vec3(0.0, 1.0, 0.0), color, nodeId, layer, 0.0, true, alpha, true, materialId);
        addFaceRaw(bottomPts, Vec3(0.0, -1.0, 0.0), color, nodeId, layer, 0.0, true, alpha, true, materialId);
    };

    auto addEllipsoid = [&](const QPointF& centerPlan, double yCenter, double rx, double ry, double rz,
                            int segs, int rings, const QColor& color, const QString& nodeId,
                            int layer = 1, double alpha = 1.0, const QString& materialId = QString()) {
        if (rx <= 1e-4 || ry <= 1e-4 || rz <= 1e-4) return;
        const int nSegs = qMax(5, segs);
        const int nRings = qMax(3, rings);
        const double pi = 3.14159265358979323846;
        auto pointAt = [&](double lat, double lon) {
            return Vec3(centerPlan.x() + std::cos(lat) * std::cos(lon) * rx,
                        yCenter + std::sin(lat) * ry,
                        centerPlan.y() + std::cos(lat) * std::sin(lon) * rz);
        };
        for (int r = 0; r < nRings; ++r) {
            const double lat0 = -pi / 2.0 + pi * r / nRings;
            const double lat1 = -pi / 2.0 + pi * (r + 1) / nRings;
            for (int s = 0; s < nSegs; ++s) {
                const double lon0 = 2.0 * pi * s / nSegs;
                const double lon1 = 2.0 * pi * (s + 1) / nSegs;
                const Vec3 p00 = pointAt(lat0, lon0);
                const Vec3 p01 = pointAt(lat0, lon1);
                const Vec3 p11 = pointAt(lat1, lon1);
                const Vec3 p10 = pointAt(lat1, lon0);
                QVector<Vec3> poly;
                for (const Vec3& p : {p00, p01, p11, p10}) {
                    if (poly.isEmpty() || (poly.last() - p).length() > 1e-5) poly.append(p);
                }
                if (poly.size() >= 2 && (poly.first() - poly.last()).length() < 1e-5) poly.removeLast();
                if (poly.size() < 3) continue;
                Vec3 fc;
                for (const Vec3& p : poly) fc = fc + p;
                fc = fc / double(poly.size());
                Vec3 n((fc.x - centerPlan.x()) / (rx * rx), (fc.y - yCenter) / (ry * ry), (fc.z - centerPlan.y()) / (rz * rz));
                addFaceRaw(poly, n.normalized(), color, nodeId, layer, 0.0, true, alpha, true, materialId);
            }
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
        auto box = [&](double ox, double oz, double w, double d, double y0, double y1, const QColor& c,
                       double alpha = 1.0, const QString& mat = QString()) {
            addBox(local(ox, oz), rot, w, d, baseY + y0, baseY + y1, c, node.id, 1, alpha, true, 0.0, mat);
        };
        auto cone = [&](double ox, double oz, double radius, double y0, double y1, int segs, const QColor& c,
                        double alpha = 1.0, const QString& mat = QString()) {
            addCone(local(ox, oz), radius, baseY + y0, baseY + y1, segs, c, node.id, 1, alpha, mat);
        };
        auto cyl = [&](double ox, double oz, double radius, double y0, double y1, int segs, const QColor& c,
                       double alpha = 1.0, double topRadius = -1.0, const QString& mat = QString()) {
            addCylinder(local(ox, oz), radius, baseY + y0, baseY + y1, segs, c, node.id, 1, alpha, mat, topRadius);
        };
        auto ellip = [&](double ox, double oz, double yc, double rx, double ry, double rz, int segs, int rings,
                         const QColor& c, const QString& mat = QString()) {
            addEllipsoid(local(ox, oz), baseY + yc, rx, ry, rz, segs, rings, c, node.id, 1, 1.0, mat);
        };
        auto glowAt = [&](double ox, double oz, double y, double radius, const QColor& c, double strength) {
            const QPointF lp = local(ox, oz);
            addGlow(Vec3(lp.x(), baseY + y, lp.y()), radius, c, strength);
        };
        const QString& t = node.itemType;
        const double w = node.width, d = node.depth, h = node.height;

        if (t == QStringLiteral("rug")) {
            box(0, 0, w, d, 0.012, 0.032, base, 1.0, node.material);
            box(0, 0, w * 0.86, d * 0.78, 0.033, 0.04, base.lighter(114), 1.0, node.material);
        } else if (t == QStringLiteral("sofa") || t == QStringLiteral("armchair") || t == QStringLiteral("lounge_chair")) {
            box(0, 0, w, d, 0.14, 0.46, base, 1.0, node.material);
            box(0, -d / 2.0 + 0.12, w, 0.24, 0.46, h, base.darker(112), 1.0, node.material);
            box(-w / 2.0 + 0.1, 0.03, 0.2, d - 0.06, 0.46, 0.68, base.darker(108), 1.0, node.material);
            box(w / 2.0 - 0.1, 0.03, 0.2, d - 0.06, 0.46, 0.68, base.darker(108), 1.0, node.material);
            const int cushions = w > 1.7 ? 3 : (w > 1.1 ? 2 : 1);
            for (int i = 0; i < cushions; ++i) {
                const double cw = (w - 0.44) / cushions;
                const double cx = -w / 2.0 + 0.22 + cw * (i + 0.5);
                box(cx, 0.06, cw - 0.04, d * 0.58, 0.46, 0.52, base.lighter(110), 1.0, node.material);
            }
            if (w > 1.2) {
                box(-w * 0.26, -d * 0.18, 0.36, 0.14, 0.52, 0.78, QColor(QStringLiteral("#c98a6b")), 1.0, QStringLiteral("fabric_cream"));
                box(w * 0.24, -d * 0.16, 0.34, 0.14, 0.52, 0.76, QColor(QStringLiteral("#9caf88")), 1.0, QStringLiteral("fabric_cream"));
            }
            for (double lx : {-w / 2.0 + 0.12, w / 2.0 - 0.12})
                for (double lz : {-d / 2.0 + 0.12, d / 2.0 - 0.12})
                    box(lx, lz, 0.07, 0.07, 0.0, 0.14, dark);
        } else if (t == QStringLiteral("bean_bag")) {
            ellip(0, 0, h * 0.3, w * 0.46, h * 0.3, d * 0.46, 10, 6, base, node.material);
            ellip(0, -d * 0.05, h * 0.68, w * 0.3, h * 0.26, d * 0.3, 9, 5, base.lighter(110), node.material);
        } else if (t == QStringLiteral("bench")) {
            box(0, 0, w, d, 0.38, 0.46, base, 1.0, node.material);
            box(0, 0, w * 0.94, d * 0.82, 0.46, 0.49, base.lighter(110), 1.0, node.material);
            for (double lx : {-w / 2.0 + 0.1, w / 2.0 - 0.1})
                for (double lz : {-d / 2.0 + 0.1, d / 2.0 - 0.1})
                    box(lx, lz, 0.07, 0.07, 0.0, 0.38, dark);
        } else if (t == QStringLiteral("stool")) {
            cyl(0, 0, w * 0.09, 0.0, h - 0.06, 8, dark);
            cyl(0, 0, w * 0.48, h - 0.06, h, 14, base.lighter(112), 1.0, -1.0, node.material);
            cyl(0, 0, w * 0.28, h * 0.35, h * 0.39, 10, dark);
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
                cyl(0, 0, qMin(w, d) * 0.5, h - 0.05, h, 16, base.lighter(112), 1.0, -1.0, node.material);
                cyl(0, 0, 0.06, 0.05, h - 0.05, 10, dark);
                cyl(0, 0, qMin(w, d) * 0.27, 0.0, 0.05, 14, dark);
            } else if (t == QStringLiteral("side_table")) {
                cyl(0, 0, w * 0.5, h - 0.04, h, 16, base.lighter(112), 1.0, -1.0, node.material);
                cyl(0, 0, 0.05, 0.04, h - 0.04, 10, dark);
                cyl(0, 0, w * 0.3, 0.0, 0.04, 12, dark);
            } else {
                box(0, 0, w, d, h - 0.06, h, base.lighter(112), 1.0, node.material);
                box(0, 0, w * 0.94, d * 0.9, h - 0.075, h - 0.06, base.darker(112));
                if (t == QStringLiteral("desk") || t == QStringLiteral("student_desk")) {
                    box(-w / 2.0 + 0.06, 0, 0.06, d - 0.08, 0.0, h - 0.06, base.darker(120));
                    box(w / 2.0 - 0.06, 0, 0.06, d - 0.08, 0.0, h - 0.06, base.darker(120));
                    box(0, -d / 2.0 + 0.05, w - 0.16, 0.04, h * 0.55, h - 0.08, base.darker(115));
                    box(w * 0.22, -d * 0.08, 0.28, 0.28, h, h + 0.24, QColor(QStringLiteral("#2b2f36")));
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
            box(0, 0, w - 0.06, d - 0.08, 0.34, h, base, 1.0, node.material);
            box(0, -d / 2.0 + 0.06, w, 0.12, 0.1, h + 0.42, base.darker(120));
            box(0, -d / 2.0 + 0.12, w * 0.96, 0.02, h + 0.08, h + 0.38, base.darker(132));
            if (w > 1.2) {
                box(-w * 0.22, -d / 2.0 + 0.38, w * 0.34, 0.36, h, h + 0.09, QColor(QStringLiteral("#f5f2eb")));
                box(w * 0.22, -d / 2.0 + 0.38, w * 0.34, 0.36, h, h + 0.09, QColor(QStringLiteral("#f5f2eb")));
            } else {
                box(0, -d / 2.0 + 0.38, w * 0.62, 0.34, h, h + 0.08, QColor(QStringLiteral("#f5f2eb")));
            }
            box(0, d * 0.2, w - 0.08, d * 0.44, h - 0.02, h + 0.025, base.darker(107), 1.0, node.material);
            box(0, d * 0.02, w - 0.06, 0.16, h + 0.02, h + 0.055, QColor(QStringLiteral("#c98a6b")));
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
            box(0, 0, w, d, 0.0, h - 0.05, base.darker(118), 1.0, QStringLiteral("oak_wood"));
            box(0, 0, w + 0.06, d + 0.05, h - 0.05, h, base.lighter(114), 1.0, QStringLiteral("marble"));
            box(0, -d / 2.0 + 0.02, w, 0.05, 0.0, 0.08, QColor(QStringLiteral("#26282d")));
            if (t == QStringLiteral("island") || t == QStringLiteral("bar_counter")) {
                box(0, 0, w * 0.82, d * 0.82, 0.06, h - 0.08, base.darker(125));
                for (double cx : {-w * 0.25, 0.0, w * 0.25})
                    box(cx, -d * 0.25, w * 0.2, 0.04, 0.1, h - 0.1, base.darker(105));
            } else {
                for (int i = 0; i < 2; ++i) {
                    const double cx = -w / 4.0 + i * w / 2.0;
                    box(cx, d / 2.0 - 0.015, w / 2.0 - 0.05, 0.04, 0.06, h - 0.1, base.darker(105));
                    box(cx, d / 2.0 + 0.015, 0.16, 0.03, h - 0.2, h - 0.16, QColor(QStringLiteral("#d4d4d8")));
                }
            }
        } else if (t == QStringLiteral("stove")) {
            box(0, 0, w, d, 0.0, h, base, 1.0, QStringLiteral("stainless"));
            box(0, 0, w + 0.02, d + 0.02, h, h + 0.015, QColor(QStringLiteral("#18191c")));
            for (double bx : {-w * 0.22, w * 0.22})
                for (double bz : {-d * 0.2, d * 0.2})
                    cyl(bx, bz, qMin(w, d) * 0.11, h + 0.015, h + 0.03, 10, QColor(QStringLiteral("#3f3f46")));
            box(0, d / 2.0 - 0.02, w - 0.08, 0.04, 0.1, h - 0.06, QColor(QStringLiteral("#111214")));
            box(0, d / 2.0 + 0.01, w - 0.16, 0.03, h - 0.13, h - 0.09, QColor(QStringLiteral("#d4d4d8")));
        } else if (t == QStringLiteral("sink_unit")) {
            box(0, 0, w, d, 0.0, h - 0.02, base.darker(120));
            box(0, 0, w + 0.02, d + 0.02, h - 0.02, h, base.lighter(108), 1.0, QStringLiteral("stainless"));
            box(0, 0, w * 0.64, d * 0.58, h - 0.015, h + 0.005, QColor(QStringLiteral("#7c8a94")));
            cyl(0, -d * 0.32, 0.025, h, h + 0.24, 8, dark);
            cyl(0, -d * 0.22, 0.025, h + 0.21, h + 0.25, 8, dark);
            box(0, d / 2.0 - 0.015, w * 0.46, 0.04, 0.08, h - 0.1, base.darker(105));
        } else if (t == QStringLiteral("fridge")) {
            box(0, 0, w, d, 0.0, h, base, 1.0, QStringLiteral("stainless"));
            box(0, d / 2.0 - 0.02, w - 0.02, 0.04, 0.02, h - 0.02, base.lighter(108), 1.0, QStringLiteral("stainless"));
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
            box(0, 0, w, d, 0.0, h, base, 1.0, node.material);
            box(0, 0, w - 0.14, d - 0.14, h - 0.1, h + 0.006, QColor(QStringLiteral("#9ec9d8")), 0.72, QStringLiteral("glass"));
            box(0, 0, w - 0.3, d - 0.26, h - 0.08, h - 0.02, QColor(QStringLiteral("#e8f2f5")), 0.55);
            cyl(-w / 2.0 + 0.1, 0, 0.025, h, h + 0.2, 8, QColor(QStringLiteral("#c0c4c8")));
            cyl(-w / 2.0 + 0.1, 0, 0.03, h + 0.18, h + 0.22, 8, QColor(QStringLiteral("#c0c4c8")), 1.0, 0.04);
        } else if (t == QStringLiteral("shower")) {
            box(0, 0, w, d, 0.0, 0.07, QColor(QStringLiteral("#d4d4d8")));
            box(0, 0, w, d, 0.07, h, QColor(QStringLiteral("#9ec9d8")), 0.22, QStringLiteral("glass"));
            for (double lx : {-w / 2.0 + 0.03, w / 2.0 - 0.03})
                for (double lz : {-d / 2.0 + 0.03, d / 2.0 - 0.03})
                    box(lx, lz, 0.045, 0.045, 0.07, h, QColor(QStringLiteral("#3f3f46")));
            box(0, -d / 2.0 + 0.03, w, 0.04, h - 0.04, h, QColor(QStringLiteral("#3f3f46")));
            cyl(0, -d / 2.0 + 0.12, 0.07, h - 0.28, h - 0.2, 10, QColor(QStringLiteral("#c0c4c8")));
            cyl(0, -d / 2.0 + 0.12, 0.02, h - 0.2, h - 0.08, 8, QColor(QStringLiteral("#c0c4c8")));
        } else if (t == QStringLiteral("toilet")) {
            box(0, 0, w * 0.62, d * 0.5, 0.0, 0.32, base);
            ellip(0, d * 0.08, 0.34, w * 0.45, 0.14, d * 0.36, 12, 6, base.lighter(106));
            box(0, -d / 2.0 + 0.13, w, d * 0.3, 0.32, 0.82, base);
            ellip(0, d * 0.08, 0.42, w * 0.42, 0.06, d * 0.32, 12, 4, QColor(QStringLiteral("#f0efed")));
            box(w * 0.28, -d / 2.0 + 0.14, 0.08, 0.04, 0.72, 0.76, QColor(QStringLiteral("#c0c4c8")));
        } else if (t == QStringLiteral("sink")) {
            cyl(0, 0, w * 0.16, 0.0, h - 0.14, 12, base.darker(115));
            box(0, 0, w, d, h - 0.14, h, base.lighter(110), 1.0, node.material);
            box(0, 0, w * 0.66, d * 0.58, h - 0.08, h + 0.004, QColor(QStringLiteral("#c7d6dd")), 0.85, QStringLiteral("glass"));
            cyl(0, -d * 0.3, 0.022, h, h + 0.2, 8, QColor(QStringLiteral("#c0c4c8")));
            cyl(0, -d * 0.22, 0.022, h + 0.18, h + 0.21, 8, QColor(QStringLiteral("#c0c4c8")), 1.0, 0.026);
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
                cyl(0, 0, 0.16, 0.0, 0.035, 14, dark, 1.0, -1.0, QStringLiteral("metal_black"));
                cyl(0, 0, 0.022, 0.035, h - 0.34, 8, dark);
                cyl(0, 0, 0.11, h - 0.36, h - 0.34, 10, dark);
                const QColor shade(QStringLiteral("#f1e7d4"));
                cyl(0, 0, 0.21, h - 0.36, h - 0.04, 14, shade, 1.0, 0.14, QStringLiteral("fabric_cream"));
                ellip(0, 0, h - 0.2, 0.1, 0.1, 0.1, 8, 5, QColor(QStringLiteral("#fff2cf")));
                glowAt(0, 0, h - 0.2, 1.1, QColor(255, 214, 150), 0.55);
            } else if (t == QStringLiteral("table_lamp")) {
                cyl(0, 0, 0.1, 0.0, 0.03, 12, base.darker(120), 1.0, -1.0, node.material);
                cyl(0, 0, 0.018, 0.03, h * 0.58, 8, dark);
                cyl(0, 0, 0.17, h * 0.42, h, 14, base, 1.0, 0.11, node.material);
                glowAt(0, 0, h * 0.55, 0.75, QColor(255, 216, 156), 0.45);
            } else {
                const double cordTop = qMax(0.28, h);
                cyl(0, 0, 0.012, 0.28, cordTop + 0.02, 6, dark);
                cyl(0, 0, 0.06, cordTop - 0.02, cordTop + 0.02, 10, dark);
                cyl(0, 0, 0.24, 0.04, 0.26, 16, base, 1.0, 0.09, node.material);
                ellip(0, 0, 0.08, 0.075, 0.075, 0.075, 8, 5, QColor(QStringLiteral("#fff2cf")));
                glowAt(0, 0, 0.08, 1.35, QColor(255, 212, 146), 0.65);
            }
        } else if (t == QStringLiteral("mirror")) {
            box(0, 0, w + 0.08, 0.05, 0.0, h + 0.08, base, 1.0, node.material);
            box(0, 0.035, w, 0.04, 0.04, h + 0.04, QColor(QStringLiteral("#b7d3df")), 0.78, QStringLiteral("glass"));
        } else if (t == QStringLiteral("art_frame")) {
            box(0, 0, w + 0.08, 0.05, 0.0, h + 0.08, base, 1.0, node.material);
            box(0, 0.035, w - 0.06, 0.04, 0.05, h + 0.03, QColor(QStringLiteral("#e7d8c3")));
            box(-w * 0.12, 0.06, w * 0.28, 0.02, h * 0.3, h * 0.75, QColor(QStringLiteral("#c06c4e")));
            box(w * 0.14, 0.06, w * 0.2, 0.02, h * 0.25, h * 0.62, QColor(QStringLiteral("#71869b")));
        } else if (t == QStringLiteral("fireplace")) {
            box(0, 0, w, d, 0.0, h, base, 1.0, node.material);
            box(0, d / 2.0 - 0.02, w * 0.55, 0.05, 0.15, h * 0.62, QColor(QStringLiteral("#1c1917")));
            box(0, 0, w + 0.12, d + 0.08, h - 0.08, h, base.lighter(112));
            box(0, d / 2.0 + 0.1, w * 0.8, 0.25, 0.0, 0.08, QColor(QStringLiteral("#57534e")));
            ellip(-w * 0.08, d / 2.0 + 0.03, 0.26, 0.16, 0.22, 0.06, 8, 5, QColor(QStringLiteral("#f59e0b")));
            ellip(w * 0.08, d / 2.0 + 0.03, 0.22, 0.14, 0.18, 0.06, 8, 5, QColor(QStringLiteral("#fbbf24")));
            glowAt(0, d / 2.0 + 0.05, 0.3, 1.4, QColor(255, 160, 80), 0.45);
        } else if (t == QStringLiteral("tv")) {
            box(0, 0, w, 0.06, 0.02, h, QColor(QStringLiteral("#18181b")));
            box(0, 0.035, w - 0.08, 0.03, 0.05, h - 0.05, QColor(QStringLiteral("#1e293b")));
            box(0, 0.055, w * 0.7, 0.02, h * 0.25, h * 0.55, QColor(QStringLiteral("#60a5fa")), 0.16);
            box(-w * 0.28, 0.0, 0.1, 0.2, 0.0, 0.03, dark);
            box(w * 0.28, 0.0, 0.1, 0.2, 0.0, 0.03, dark);
        } else if (t == QStringLiteral("plant") || t == QStringLiteral("planter")) {
            const double potH = qMin(0.45, h * 0.36);
            const double potR = qMin(w, d) * 0.32;
            cyl(0, 0, potR * 0.82, 0.0, potH, 14, QColor(QStringLiteral("#b5674c")), 1.0, potR, QStringLiteral("terracotta"));
            cyl(0, 0, potR * 0.92, potH - 0.015, potH + 0.01, 14, QColor(QStringLiteral("#5a4637")));
            for (int s = 0; s < 3; ++s) {
                const double a = 2.0 * 3.14159265358979323846 * s / 3.0 + 0.5;
                cyl(std::cos(a) * potR * 0.3, std::sin(a) * potR * 0.3, 0.022, potH, potH + (h - potH) * 0.55, 6, QColor(QStringLiteral("#6b7a4a")));
            }
            ellip(0, 0, potH + (h - potH) * 0.62, potR * 1.15, (h - potH) * 0.34, potR * 1.1, 9, 6, base.darker(106), QStringLiteral("sage_green"));
            ellip(-potR * 0.75, potR * 0.3, potH + (h - potH) * 0.48, potR * 0.8, (h - potH) * 0.24, potR * 0.75, 8, 5, base);
            ellip(potR * 0.8, -potR * 0.2, potH + (h - potH) * 0.52, potR * 0.75, (h - potH) * 0.22, potR * 0.72, 8, 5, base.lighter(108));
            ellip(-potR * 0.25, -potR * 0.55, potH + (h - potH) * 0.78, potR * 0.65, (h - potH) * 0.2, potR * 0.62, 8, 5, base.lighter(114));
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
        if (interiorView && n.type == PascalNodeType::Roof) continue;
        if (!levelVisible(n.levelId)) continue;
        const double base = levelBaseFor(n.levelId);
        const QString nodeId = n.id;
        const QColor baseColor = materialColor(n.material);

        if (n.type == PascalNodeType::Room) {
            if (n.footprint.size() < 3) continue;
            const double topY = base + 0.025 + n.elevation;
            addFlatPoly(n.footprint, topY, baseColor, nodeId, 0, topY, 1.0, n.material);
            if (env.showRoof && !env.cutaway && !env.xray) {
                double levelH = 3.0;
                for (const PascalLevel& lv : scene.levels)
                    if (lv.id == n.levelId) { levelH = qMax(2.4, lv.height); break; }
                const double ceilY = base + levelH + n.elevation - 0.02;
                QVector<Vec3> cpts;
                QPointF rc(0, 0);
                for (const QPointF& p : n.footprint) {
                    cpts.append(Vec3(p.x(), ceilY, p.y()));
                    rc += p;
                }
                rc /= double(n.footprint.size());
                addFaceRaw(cpts, Vec3(0.0, -1.0, 0.0), QColor(QStringLiteral("#f2efe8")), nodeId, 1, ceilY, true, 1.0, true, QStringLiteral("plaster_white"));
                addCylinder(rc, 0.22, ceilY - 0.07, ceilY - 0.015, 14, QColor(QStringLiteral("#fbf7ee")), nodeId, 1, 1.0, QString());
                addGlow(Vec3(rc.x(), ceilY - 0.12, rc.y()), qMin(2.8, qMax(1.6, qMax(n.width, n.depth) * 0.5)),
                        QColor(255, 238, 205), 0.3);
            }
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
            const bool pool = n.extra.value(QStringLiteral("pool")).toBool() || n.name.toLower().contains(QStringLiteral("pool"));
            if (pool) {
                addBox(center, n.rotation, maxX - minX, maxZ - minZ, topY - thickness, topY - 0.02, QColor(QStringLiteral("#d8d6ce")), nodeId, 0, 1.0, true, topY, QStringLiteral("concrete"));
                addFlatPoly(n.footprint, topY - 0.01, QColor(QStringLiteral("#4fa6c8")), nodeId, 0, topY, 0.86, QStringLiteral("water"));
            } else {
                addBox(center, n.rotation, maxX - minX, maxZ - minZ, topY - thickness, topY, baseColor, nodeId, 0, 1.0, true, topY, n.material);
            }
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
                addBox(mid, angle, s1 - s0, thickness, base + n.elevation + y0, base + n.elevation + y1, baseColor, nodeId, 1, 1.0, true, 0.0, n.material);
                if (y0 <= 0.001 && y1 >= 0.35 && !env.cutaway) {
                    const QColor trim = n.material == QStringLiteral("charcoal") ? QColor(QStringLiteral("#d4d4d8")) : QColor(QStringLiteral("#f4f0e8"));
                    addBox(mid, angle, s1 - s0, thickness + 0.035, base + n.elevation, base + n.elevation + 0.1, trim, nodeId, 1, 1.0, true);
                }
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
                const double roofTop = baseY + qMax(0.25, n.height);
                addBox(QPointF(cx, cz), n.rotation, w, d, baseY, roofTop, baseColor, nodeId, 2, 1.0, true, 0.0, n.material);
                addBox(QPointF(cx, cz - d / 2.0 + 0.07), n.rotation, w, 0.14, roofTop, roofTop + 0.26, baseColor.lighter(112), nodeId, 2, 1.0, true);
                addBox(QPointF(cx, cz + d / 2.0 - 0.07), n.rotation, w, 0.14, roofTop, roofTop + 0.26, baseColor.lighter(112), nodeId, 2, 1.0, true);
                addBox(QPointF(cx - w / 2.0 + 0.07, cz), n.rotation, 0.14, d, roofTop, roofTop + 0.26, baseColor.lighter(112), nodeId, 2, 1.0, true);
                addBox(QPointF(cx + w / 2.0 - 0.07, cz), n.rotation, 0.14, d, roofTop, roofTop + 0.26, baseColor.lighter(112), nodeId, 2, 1.0, true);
            } else {
                const double peak = baseY + n.height;
                const bool ridgeAlongX = w >= d;
                const bool hip = rt == QStringLiteral("hip");
                auto pushRoof = [&](const QVector<Vec3>& pts, const Vec3& normal) {
                    addFaceRaw(pts, normal, baseColor, nodeId, 2, 0.0, true, 1.0, true, n.material);
                };
                double ridgeHalf = 0.0;
                if (ridgeAlongX) {
                    ridgeHalf = hip ? qMax(0.0, (w - d) / 2.0) : w / 2.0;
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
                    ridgeHalf = hip ? qMax(0.0, (d - w) / 2.0) : d / 2.0;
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
                const QColor trim(QStringLiteral("#ece6da"));
                if (ridgeAlongX) {
                    addBox(QPointF(cx, cz + d / 2.0), n.rotation, w, 0.13, baseY - 0.04, baseY + 0.14, trim, nodeId, 2, 1.0, true);
                    addBox(QPointF(cx, cz - d / 2.0), n.rotation, w, 0.13, baseY - 0.04, baseY + 0.14, trim, nodeId, 2, 1.0, true);
                    if (ridgeHalf > 0.2)
                        addBox(QPointF(cx, cz), n.rotation, ridgeHalf * 2.0 + 0.16, 0.24, peak - 0.03, peak + 0.08, baseColor.darker(122), nodeId, 2, 1.0, true, 0.0, n.material);
                } else {
                    addBox(QPointF(cx + w / 2.0, cz), n.rotation, 0.13, d, baseY - 0.04, baseY + 0.14, trim, nodeId, 2, 1.0, true);
                    addBox(QPointF(cx - w / 2.0, cz), n.rotation, 0.13, d, baseY - 0.04, baseY + 0.14, trim, nodeId, 2, 1.0, true);
                    if (ridgeHalf > 0.2)
                        addBox(QPointF(cx, cz), n.rotation, 0.24, ridgeHalf * 2.0 + 0.16, peak - 0.03, peak + 0.08, baseColor.darker(122), nodeId, 2, 1.0, true, 0.0, n.material);
                }
                if (hip) {
                    addBox(QPointF(cx - w / 2.0, cz), n.rotation, 0.13, d, baseY - 0.04, baseY + 0.14, trim, nodeId, 2, 1.0, true);
                    addBox(QPointF(cx + w / 2.0, cz), n.rotation, 0.13, d, baseY - 0.04, baseY + 0.14, trim, nodeId, 2, 1.0, true);
                }
            }
        } else if (n.type == PascalNodeType::Door) {
            const double doorBase = base + n.elevation + n.position.y;
            double dh = n.height;
            if (env.cutaway) dh = qMin(dh, 1.25);
            const QPointF pos(n.position.x, n.position.z);
            double wallThickness = 0.2;
            const QString wallId = n.extra.value(QStringLiteral("wallId")).toString();
            for (const PascalNode& wn : scene.nodes)
                if (wn.id == wallId && wn.type == PascalNodeType::Wall) { wallThickness = wn.thickness > 0.01 ? wn.thickness : 0.2; break; }
            const QColor frame = n.material == QStringLiteral("metal_black") ? QColor(QStringLiteral("#3f3f46")) : QColor(QStringLiteral("#e6dfd2"));
            const double w = n.width;
            addBox(pos + rotatedOffset(-w / 2.0 - 0.035, 0.0, n.rotation), n.rotation, 0.09, wallThickness + 0.05, doorBase, doorBase + dh + 0.06, frame, nodeId, 1, 1.0, true);
            addBox(pos + rotatedOffset(w / 2.0 + 0.035, 0.0, n.rotation), n.rotation, 0.09, wallThickness + 0.05, doorBase, doorBase + dh + 0.06, frame, nodeId, 1, 1.0, true);
            addBox(pos + rotatedOffset(0.0, 0.0, n.rotation), n.rotation, w + 0.16, wallThickness + 0.05, doorBase + dh, doorBase + dh + 0.08, frame, nodeId, 1, 1.0, true);
            const double leafW = qMax(0.15, w - 0.08);
            const double hingeX = -w / 2.0 + 0.04;
            const double swing = 82.0;
            const double leafRot = n.rotation + swing;
            const QPointF hinge = pos + rotatedOffset(hingeX, 0.0, n.rotation);
            const QPointF leafCenter = hinge + rotatedOffset(leafW / 2.0, 0.0, leafRot);
            addBox(leafCenter, leafRot, leafW, 0.05, doorBase + 0.02, doorBase + dh - 0.03, baseColor, nodeId, 1, 1.0, true, 0.0, n.material);
            if (dh > 1.2) {
                const QColor panelCol = baseColor.darker(112);
                for (double side : {-0.031, 0.031}) {
                    const QPointF p1 = leafCenter + rotatedOffset(0.0, side, leafRot);
                    addBox(p1, leafRot, leafW * 0.68, 0.014, doorBase + 0.24, doorBase + dh * 0.43, panelCol, nodeId, 1, 1.0, true, 0.0, n.material);
                    addBox(p1, leafRot, leafW * 0.68, 0.014, doorBase + dh * 0.52, doorBase + dh * 0.86, panelCol, nodeId, 1, 1.0, true, 0.0, n.material);
                }
                const QPointF handle = hinge + rotatedOffset(leafW * 0.82, 0.0, leafRot);
                addBox(handle, leafRot, 0.12, 0.065, doorBase + 0.98, doorBase + 1.02, QColor(QStringLiteral("#c0c4c8")), nodeId, 1, 1.0, true, 0.0, QStringLiteral("stainless"));
                addBox(handle + rotatedOffset(0.0, 0.04, leafRot), leafRot, 0.035, 0.03, doorBase + 0.94, doorBase + 1.03, QColor(QStringLiteral("#c0c4c8")), nodeId, 1, 1.0, true);
            }
        } else if (n.type == PascalNodeType::Window) {
            if (env.cutaway) continue;
            const double winBase = base + n.elevation + n.position.y + qMax(0.0, n.sill);
            const QPointF pos(n.position.x, n.position.z);
            double wallThickness = 0.2;
            const QString wallId = n.extra.value(QStringLiteral("wallId")).toString();
            for (const PascalNode& wn : scene.nodes)
                if (wn.id == wallId && wn.type == PascalNodeType::Wall) { wallThickness = wn.thickness > 0.01 ? wn.thickness : 0.2; break; }
            const QColor frame(QStringLiteral("#eae6dd"));
            const double w = n.width, h = n.height;
            const double depth = wallThickness + 0.04;
            addBox(pos + rotatedOffset(-w / 2.0 + 0.035, 0.0, n.rotation), n.rotation, 0.075, depth, winBase, winBase + h, frame, nodeId, 1, 1.0, true);
            addBox(pos + rotatedOffset(w / 2.0 - 0.035, 0.0, n.rotation), n.rotation, 0.075, depth, winBase, winBase + h, frame, nodeId, 1, 1.0, true);
            addBox(pos, n.rotation, qMax(0.1, w - 0.1), depth, winBase + h - 0.075, winBase + h, frame, nodeId, 1, 1.0, true);
            addBox(pos, n.rotation, qMax(0.1, w - 0.1), depth, winBase, winBase + 0.075, frame, nodeId, 1, 1.0, true);
            addBox(pos, n.rotation, qMax(0.1, w - 0.12), 0.04, winBase + 0.06, winBase + h - 0.06, QColor(QStringLiteral("#bfe0ef")), nodeId, 1, 0.42, true, 0.0, QStringLiteral("glass"));
            if (w >= 0.95)
                addBox(pos, n.rotation, 0.045, depth * 0.85, winBase + 0.06, winBase + h - 0.06, frame, nodeId, 1, 1.0, true);
            if (h >= 1.1)
                addBox(pos, n.rotation, qMax(0.1, w - 0.12), depth * 0.85, winBase + h * 0.5 - 0.025, winBase + h * 0.5 + 0.025, frame, nodeId, 1, 1.0, true);
            addBox(pos, n.rotation, w + 0.14, depth + 0.12, winBase - 0.035, winBase + 0.015, frame.lighter(106), nodeId, 1, 1.0, true);
        } else if (n.type == PascalNodeType::Column) {
            const QPointF pos(n.position.x, n.position.z);
            const double colBase = base + n.elevation;
            if (std::abs(n.width - n.depth) < 0.08) {
                const double r = qMax(0.06, (n.width + n.depth) * 0.25);
                addCylinder(pos, r, colBase, colBase + n.height, 12, baseColor, nodeId, 1, 1.0, n.material);
                addCylinder(pos, r * 1.28, colBase, colBase + 0.12, 12, baseColor.darker(110), nodeId, 1, 1.0);
                addCylinder(pos, r * 1.28, colBase + n.height - 0.12, colBase + n.height, 12, baseColor.lighter(110), nodeId, 1, 1.0);
            } else {
                addBox(pos, n.rotation, n.width, n.depth, colBase, colBase + n.height, baseColor, nodeId, 1, 1.0, true, 0.0, n.material);
                addBox(pos, n.rotation, n.width + 0.1, n.depth + 0.1, colBase + n.height - 0.12, colBase + n.height, baseColor.lighter(110), nodeId, 1, 1.0, true);
                addBox(pos, n.rotation, n.width + 0.1, n.depth + 0.1, colBase, colBase + 0.12, baseColor.darker(110), nodeId, 1, 1.0, true);
            }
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
                       stairBase, stairBase + (i + 1) * stepH, baseColor, nodeId, 1, 1.0, true, 0.0, n.material);
            }
            const double railX = n.width / 2.0 - 0.06;
            for (int i = 0; i <= steps; i += 2) {
                const double oz = -n.depth / 2.0 + qMin(double(i), double(steps)) * tread;
                const double oy = stairBase + qMin(double(i), double(steps)) * stepH;
                const QPointF off = rotatedOffset(railX, oz, n.rotation);
                addBox(QPointF(pos.x() + off.x(), pos.y() + off.y()), n.rotation, 0.045, 0.045, oy, oy + 0.92,
                       QColor(QStringLiteral("#3f3f46")), nodeId, 1, 1.0, true, 0.0, QStringLiteral("metal_black"));
            }
        } else if (n.type == PascalNodeType::Furniture) {
            if (!env.showFurniture) continue;
            double furnBase = base + n.elevation + n.position.y;
            if (n.itemType == QStringLiteral("pendant") && n.position.y < 0.5) {
                double lh = 3.0;
                for (const PascalLevel& lv : scene.levels)
                    if (lv.id == n.levelId) { lh = lv.height; break; }
                furnBase = base + qMax(0.6, lh - 0.55);
            }
            addFurniture(n, furnBase);
        } else if (n.type == PascalNodeType::Tree) {
            const QPointF pos(n.position.x, n.position.z);
            const double treeBase = base + n.elevation;
            const double trunkH = n.height * 0.52;
            const double trunkR = qMax(0.08, qMin(n.width, n.depth) * 0.055);
            addCylinder(pos, trunkR, treeBase, treeBase + trunkH, 9, QColor(QStringLiteral("#6b4b34")), nodeId, 1, 1.0, QString(), trunkR * 0.72);
            const double cy = treeBase + n.height * 0.68;
            addEllipsoid(pos, cy, n.width * 0.46, n.height * 0.25, n.depth * 0.46, 11, 7, baseColor.darker(108), nodeId);
            addEllipsoid(pos + rotatedOffset(-n.width * 0.22, n.depth * 0.12, 0.0), treeBase + n.height * 0.58,
                         n.width * 0.32, n.height * 0.19, n.depth * 0.32, 9, 6, baseColor, nodeId);
            addEllipsoid(pos + rotatedOffset(n.width * 0.24, -n.depth * 0.1, 0.0), treeBase + n.height * 0.63,
                         n.width * 0.3, n.height * 0.18, n.depth * 0.3, 9, 6, baseColor.lighter(110), nodeId);
            addEllipsoid(pos + rotatedOffset(n.width * 0.04, n.depth * 0.2, 0.0), treeBase + n.height * 0.8,
                         n.width * 0.28, n.height * 0.16, n.depth * 0.28, 9, 6, baseColor.lighter(116), nodeId);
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

        Vec3 faceNormal = (face.pts.size() >= 3) ? (face.pts.at(1) - face.pts.at(0)).cross(face.pts.at(2) - face.pts.at(0)).normalized() : Vec3(0, 1, 0);
        double yMin = 1e9, yMax = -1e9;
        for (const Vec3& p : face.pts) { yMin = qMin(yMin, p.y); yMax = qMax(yMax, p.y); }
        const QRectF bounds = poly.boundingRect();
        const bool largeFace = bounds.width() * bounds.height() > 180.0;
        QBrush brush(fill);
        if (largeFace && !sel && !hov) {
            if (std::abs(faceNormal.y) < 0.65 && yMax - yMin > 0.35) {
                QLinearGradient grad(0, bounds.top(), 0, bounds.bottom());
                grad.setColorAt(0.0, shadeColor(fill, 1.06, fill.alphaF()));
                grad.setColorAt(0.55, fill);
                grad.setColorAt(1.0, shadeColor(fill, 0.88, fill.alphaF()));
                brush = QBrush(grad);
            } else if (std::abs(faceNormal.y) >= 0.65) {
                QLinearGradient grad(bounds.topLeft(), bounds.bottomRight());
                grad.setColorAt(0.0, shadeColor(fill, 1.05, fill.alphaF()));
                grad.setColorAt(0.5, fill);
                grad.setColorAt(1.0, shadeColor(fill, 0.93, fill.alphaF()));
                brush = QBrush(grad);
            }
        }
        QPen pen;
        if (sel) pen = QPen(accent_, 2.0);
        else if (hov) pen = QPen(withAlpha(accent_, 190), 1.4);
        else pen = Qt::NoPen;
        painter.setPen(pen);
        painter.setBrush(brush);
        painter.drawPolygon(poly);
        if (!face.nodeId.isEmpty()) {
            QPainterPath path;
            path.addPolygon(poly);
            path.closeSubpath();
            hitRegions_.append({face.nodeId, path});
        }

        if (face.material.isEmpty() || !face.hasUv || !largeFace || env.xray) continue;
        const int pattern = patternForMaterial(face.material);
        if (pattern <= 0) continue;
        const double uSpan = face.uMax - face.uMin;
        const double vSpan = face.vMax - face.vMin;
        if (uSpan < 0.05 || vSpan < 0.05) continue;
        auto projUv = [&](double u, double v, QPointF* out) -> bool {
            const Vec3 wp = face.origin + face.uAxis * u + face.vAxis * v;
            const Vec3 c = toCam(wp);
            if (c.z <= 0.25) return false;
            *out = camToScreen(c);
            return true;
        };
        auto drawUvLine = [&](double u0, double v0, double u1, double v1, const QPen& p) {
            QPointF a, b;
            if (!projUv(u0, v0, &a) || !projUv(u1, v1, &b)) return;
            painter.setPen(p);
            painter.drawLine(a, b);
        };
        auto drawUvQuad = [&](double u0, double v0, double u1, double v1, const QColor& c) {
            QPointF a, b, cc, d;
            if (!projUv(u0, v0, &a) || !projUv(u1, v0, &b) || !projUv(u1, v1, &cc) || !projUv(u0, v1, &d)) return;
            painter.setPen(Qt::NoPen);
            painter.setBrush(c);
            painter.drawPolygon(QPolygonF() << a << b << cc << d);
        };
        QPainterPath clipPath;
        clipPath.addPolygon(poly);
        clipPath.closeSubpath();
        painter.save();
        painter.setClipPath(clipPath, Qt::IntersectClip);
        const QColor darkLine = withAlpha(shadeColor(fill, 0.42), 72);
        const QColor midLine = withAlpha(shadeColor(fill, 0.55), 52);
        const QColor lightLine = withAlpha(shadeColor(fill, 1.38), 46);
        const double u0 = face.uMin, u1 = face.uMax, v0 = face.vMin, v1 = face.vMax;
        if (pattern == 2) {
            const int courses = qBound(4, int(vSpan / 0.085), 26);
            const int joints = qBound(3, int(uSpan / 0.24), 8);
            const double ch = vSpan / courses;
            const double jw = uSpan / joints;
            const QPen mortar(darkLine, 0.9);
            for (int r = 0; r <= courses; ++r) {
                const double v = v0 + r * ch;
                drawUvLine(u0, v, u1, v, mortar);
                if (r < courses) {
                    const double offset = (r % 2) ? jw * 0.5 : 0.0;
                    for (int j = 0; j <= joints; ++j) {
                        const double u = u0 + j * jw + offset;
                        if (u >= u1 - 0.01) continue;
                        drawUvLine(u, v, u, v + ch, mortar);
                    }
                }
            }
        } else if (pattern == 3) {
            const int rows = qBound(4, int(vSpan / 0.17), 16);
            const double rh = vSpan / rows;
            const QPen seam(darkLine, 1.0);
            const QPen grain(lightLine, 0.8);
            for (int r = 0; r <= rows; ++r) {
                const double v = v0 + r * rh;
                drawUvLine(u0, v, u1, v, seam);
                if (r < rows) {
                    const int ends = qBound(1, int(uSpan / 1.4), 4);
                    for (int j = 1; j <= ends; ++j) {
                        const double u = u0 + uSpan * (j - 0.5 * (r % 2)) / ends;
                        if (u <= u0 + 0.05 || u >= u1 - 0.05) continue;
                        drawUvLine(u, v, u, v + rh, seam);
                    }
                    drawUvLine(u0, v + rh * 0.33, u1, v + rh * 0.3, grain);
                }
            }
        } else if (pattern == 4) {
            const int cols = qBound(2, int(uSpan / 0.55), 7);
            const int rows = qBound(2, int(vSpan / 0.55), 7);
            const QPen grout(midLine, 0.9);
            for (int c = 1; c < cols; ++c) drawUvLine(u0 + uSpan * c / cols, v0, u0 + uSpan * c / cols, v1, grout);
            for (int r = 1; r < rows; ++r) drawUvLine(u0, v0 + vSpan * r / rows, u1, v0 + vSpan * r / rows, grout);
            const QPen vein(withAlpha(shadeColor(fill, 0.68), 36), 1.2);
            for (int k = 0; k < 4; ++k) {
                const double ua = u0 + uSpan * (0.1 + 0.2 * k + 0.05 * hash01(k + int(u0 * 7)));
                const double va = v0 + vSpan * (0.15 + 0.2 * k);
                const double ub = qMin(u1, ua + uSpan * (0.28 + 0.12 * hash01(k + 31)));
                const double vb = qMin(v1, va + vSpan * (0.32 + 0.15 * hash01(k + 41)));
                drawUvLine(ua, va, ub, vb, vein);
            }
        } else if (pattern == 5 || pattern == 13) {
            const int rows = qBound(4, int(vSpan / 0.32), 14);
            const int cols = qBound(4, int(uSpan / 0.3), 10);
            const double rh = vSpan / rows;
            const double cw = uSpan / cols;
            const QPen rowPen(darkLine, 1.1);
            const QPen tickPen(withAlpha(shadeColor(fill, 0.45), 48), 0.9);
            for (int r = 0; r <= rows; ++r) {
                const double v = v0 + r * rh;
                drawUvLine(u0, v, u1, v, rowPen);
                if (r < rows) {
                    for (int c = 0; c <= cols; ++c) {
                        const double u = u0 + c * cw + ((r % 2) ? cw * 0.5 : 0.0);
                        if (u >= u1 - 0.01) continue;
                        drawUvLine(u, v, u, v + rh, tickPen);
                        if (hash01(r * 17 + c * 31 + int(uSpan * 3)) < 0.24)
                            drawUvQuad(u, v, qMin(u1, u + cw * 0.95), qMin(v1, v + rh * 0.94), QColor(0, 0, 0, 14));
                    }
                }
            }
        } else if (pattern == 6) {
            const QPen seam(midLine, 1.0);
            const int cols = qBound(1, int(uSpan / 1.2), 6);
            const int rows = qBound(1, int(vSpan / 1.2), 6);
            for (int c = 1; c < cols; ++c) drawUvLine(u0 + uSpan * c / cols, v0, u0 + uSpan * c / cols, v1, seam);
            for (int r = 1; r < rows; ++r) drawUvLine(u0, v0 + vSpan * r / rows, u1, v0 + vSpan * r / rows, seam);
            painter.setPen(Qt::NoPen);
            for (int k = 0; k < 14; ++k) {
                const double u = u0 + uSpan * hash01(k * 11 + 3);
                const double v = v0 + vSpan * hash01(k * 11 + 7);
                QPointF sp;
                if (!projUv(u, v, &sp)) continue;
                painter.setBrush(QColor(255, 255, 255, 10 + int(hash01(k) * 14)));
                painter.drawEllipse(sp, 1.2 + hash01(k + 1) * 1.6, 0.8 + hash01(k + 2));
            }
        } else if (pattern == 7) {
            const QPen sheen(lightLine, 1.1);
            for (int k = 1; k <= 4; ++k) {
                const double u = u0 + uSpan * k / 5.0;
                drawUvLine(u, v0, u, v1, sheen);
            }
        } else if (pattern == 8) {
            const QPen weave(midLine, 0.8);
            const int lines = qBound(3, int(uSpan / 0.18), 10);
            for (int k = 1; k < lines; ++k) drawUvLine(u0 + uSpan * k / lines, v0, u0 + uSpan * k / lines, v1, weave);
            const int hlines = qBound(3, int(vSpan / 0.18), 10);
            for (int k = 1; k < hlines; ++k) drawUvLine(u0, v0 + vSpan * k / hlines, u1, v0 + vSpan * k / hlines, weave);
        } else if (pattern == 9) {
            painter.setPen(QPen(withAlpha(shadeColor(fill, 0.6), 60), 1.0, Qt::SolidLine, Qt::RoundCap));
            for (int k = 0; k < 26; ++k) {
                const double u = u0 + uSpan * hash01(k * 5 + 3);
                const double v = v0 + vSpan * hash01(k * 5 + 9);
                QPointF a, b;
                if (!projUv(u, v, &a) || !projUv(u + 0.06, v + 0.1, &b)) continue;
                painter.drawLine(a, b);
            }
        } else if (pattern == 10) {
            painter.setPen(Qt::NoPen);
            for (int k = 0; k < 18; ++k) {
                QPointF sp;
                if (!projUv(u0 + uSpan * hash01(k * 7 + 1), v0 + vSpan * hash01(k * 7 + 5), &sp)) continue;
                painter.setBrush(QColor(255, 255, 255, 12 + int(hash01(k) * 16)));
                painter.drawEllipse(sp, 1.0 + hash01(k + 2), 0.7 + hash01(k + 4));
            }
        } else if (pattern == 11) {
            const QPen wave(QColor(255, 255, 255, 70), 1.4);
            for (int k = 1; k <= 5; ++k) {
                const double v = v0 + vSpan * k / 6.0;
                drawUvLine(u0 + uSpan * 0.08, v, u0 + uSpan * 0.32, v - 0.04, wave);
                drawUvLine(u0 + uSpan * 0.5, v + 0.05, u0 + uSpan * 0.8, v, wave);
            }
        } else if (pattern == 12) {
            const QPen shine(QColor(255, 255, 255, 95), 2.0);
            drawUvLine(u0 + uSpan * 0.12, v0, u0 + uSpan * 0.36, v1, shine);
            drawUvLine(u0 + uSpan * 0.42, v0, u0 + uSpan * 0.55, v1, QPen(QColor(255, 255, 255, 48), 1.4));
            drawUvLine(u0 + uSpan * 0.68, v0, u0 + uSpan * 0.8, v1, QPen(QColor(255, 255, 255, 35), 1.2));
        }
        painter.restore();
    }

    for (const Glow& glow : glows) {
        if (!interiorView) continue;
        const Vec3 c = toCam(glow.pos);
        if (c.z <= 0.3) continue;
        const QPointF sp = camToScreen(c);
        if (sp.x() < -200 || sp.x() > width() + 200 || sp.y() < -200 || sp.y() > height() + 200) continue;
        double radiusPx = ortho ? glow.radius * orthoScale : focal * glow.radius / c.z;
        radiusPx = qBound(8.0, radiusPx, 260.0);
        const int baseAlpha = qBound(0, int(glow.strength * 255.0 * (interiorView ? 1.0 : 0.5)), 190);
        QRadialGradient grad(sp, radiusPx);
        grad.setColorAt(0.0, withAlpha(glow.color, baseAlpha));
        grad.setColorAt(0.35, withAlpha(glow.color, int(baseAlpha * 0.4)));
        grad.setColorAt(1.0, withAlpha(glow.color, 0));
        painter.save();
        painter.setCompositionMode(QPainter::CompositionMode_Screen);
        painter.setPen(Qt::NoPen);
        painter.setBrush(grad);
        painter.drawEllipse(sp, radiusPx, radiusPx);
        painter.restore();
    }

    const double activeBase = levelBaseFor(doc_->activeLevelId());
    auto drawPlanLine3D = [&](const QPointF& a, const QPointF& b, const QPen& pen, double y) {
        QPointF sa, sb;
        if (!project3D(Vec3(a.x(), y, a.y()), &sa) || !project3D(Vec3(b.x(), y, b.y()), &sb)) return;
        painter.setPen(pen);
        painter.drawLine(sa, sb);
    };

    const bool show3DRoomLabels = env.showRoomLabels && (env.cutaway || env.xray || !env.showRoof) && !isFirstPerson();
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

    if (mark_.active) {
        const QColor markColor(QStringLiteral("#f59e0b"));
        const double ringY = mark_.floorY + 0.03;
        auto drawGroundRing = [&](double radius, const QPen& ringPen, const QColor& ringFill) {
            QPolygonF ring;
            bool valid = true;
            for (int k = 0; k < 24; ++k) {
                const double a = 2.0 * 3.14159265358979323846 * k / 24.0;
                const Vec3 p(mark_.plan.x() + std::cos(a) * radius, ringY, mark_.plan.y() + std::sin(a) * radius);
                const Vec3 c = toCam(p);
                if (c.z <= 0.25) { valid = false; break; }
                ring << camToScreen(c);
            }
            if (!valid) return;
            painter.setPen(ringPen);
            painter.setBrush(ringFill);
            painter.drawPolygon(ring);
        };
        drawGroundRing(0.42, QPen(markColor, 2.4), withAlpha(markColor, 44));
        drawGroundRing(0.24, QPen(withAlpha(markColor, 190), 1.4, Qt::DashLine), Qt::NoBrush);
        Vec3 basePoint = mark_.hitPoint;
        if (basePoint.y < mark_.floorY + 0.03) basePoint.y = mark_.floorY + 0.03;
        const Vec3 topPoint = basePoint + Vec3(0.0, 1.05, 0.0);
        QPointF sb, st;
        if (project3D(basePoint, &sb) && project3D(topPoint, &st)) {
            painter.setPen(QPen(withAlpha(markColor, 230), 2.2));
            painter.drawLine(sb, st);
            painter.setPen(QPen(QColor(255, 255, 255, 235), 2.0));
            painter.setBrush(markColor);
            painter.drawEllipse(st, 7.5, 7.5);
            painter.setPen(Qt::NoPen);
            painter.setBrush(QColor(255, 255, 255, 230));
            painter.drawEllipse(st, 2.6, 2.6);
            const QString title = mark_.label();
            const QString sub = mark_.detail();
            const QPointF pillCenter(st.x(), st.y() - 28.0);
            const QRectF pb = pillBounds(pillCenter, title, sub, false);
            QPainterPath pp;
            pp.addRoundedRect(pb, 8.0, 8.0);
            painter.setPen(QPen(withAlpha(markColor, 220), 1.3));
            painter.setBrush(QColor(15, 17, 23, 232));
            painter.drawPath(pp);
            QFont tf = font();
            tf.setPixelSize(11);
            tf.setWeight(QFont::DemiBold);
            painter.setFont(tf);
            painter.setPen(kTextPrimary);
            painter.drawText(QRectF(pb.left(), pb.top() + 2.0, pb.width(), 16.0), Qt::AlignCenter, title);
            QFont sf = font();
            sf.setPixelSize(9);
            painter.setFont(sf);
            painter.setPen(QColor(QStringLiteral("#fcd34d")));
            painter.drawText(QRectF(pb.left(), pb.top() + 16.0, pb.width(), 15.0), Qt::AlignCenter, sub);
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

    if (!isFirstPerson()) {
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
    }
    if (isFirstPerson()) paintWalkthroughHud(painter);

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

    if (mark_.active) drawMarkedSpot2D(painter);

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


void PascalViewport::drawMarkedSpot2D(QPainter& painter)
{
    if (!mark_.active) return;
    const QPointF sp = projectPlan(mark_.plan);
    const QColor markColor(QStringLiteral("#f59e0b"));
    painter.save();
    painter.setPen(QPen(markColor, 2.4));
    painter.setBrush(withAlpha(markColor, 48));
    painter.drawEllipse(sp, 11.0, 11.0);
    painter.setPen(QPen(QColor(255, 255, 255, 235), 2.0));
    painter.setBrush(markColor);
    painter.drawEllipse(sp, 4.5, 4.5);
    painter.setPen(QPen(withAlpha(markColor, 220), 1.8));
    painter.drawLine(sp + QPointF(-18, 0), sp + QPointF(-7, 0));
    painter.drawLine(sp + QPointF(7, 0), sp + QPointF(18, 0));
    painter.drawLine(sp + QPointF(0, -18), sp + QPointF(0, -7));
    painter.drawLine(sp + QPointF(0, 7), sp + QPointF(0, 18));
    const QString title = mark_.label();
    const QString sub = mark_.detail();
    const QPointF pillCenter(sp.x(), sp.y() - 34.0);
    const QRectF pb = pillBounds(pillCenter, title, sub, false);
    QPainterPath pp;
    pp.addRoundedRect(pb, 8.0, 8.0);
    painter.setPen(QPen(withAlpha(markColor, 225), 1.3));
    painter.setBrush(QColor(15, 17, 23, 232));
    painter.drawPath(pp);
    QFont tf = font();
    tf.setPixelSize(11);
    tf.setWeight(QFont::DemiBold);
    painter.setFont(tf);
    painter.setPen(kTextPrimary);
    painter.drawText(QRectF(pb.left(), pb.top() + 2.0, pb.width(), 16.0), Qt::AlignCenter, title);
    QFont sf = font();
    sf.setPixelSize(9);
    painter.setFont(sf);
    painter.setPen(QColor(QStringLiteral("#fcd34d")));
    painter.drawText(QRectF(pb.left(), pb.top() + 16.0, pb.width(), 15.0), Qt::AlignCenter, sub);
    painter.restore();
}

void PascalViewport::paintWalkthroughHud(QPainter& painter)
{
    painter.save();
    const QString activeLevelId = doc_ ? doc_->activeLevelId() : QString();
    QString levelId = activeLevelId;
    if (doc_) {
        for (const PascalLevel& l : doc_->levels()) {
            if (fpPos_.y >= l.elevation - 0.5 && fpPos_.y <= l.elevation + qMax(3.0, l.height) + 0.8) {
                levelId = l.id;
                break;
            }
        }
    }
    const QString room = doc_ ? roomNameAtPlan(QPointF(fpPos_.x, fpPos_.z), levelId) : QString();
    QString levelName;
    if (doc_) {
        for (const PascalLevel& l : doc_->levels())
            if (l.id == levelId) { levelName = l.name; break; }
    }
    const QString title = room.isEmpty() ? (cameraMode_ == QStringLiteral("walk") ? QStringLiteral("Walkthrough") : QStringLiteral("Free roam")) : room;
    const QString subtitle = levelName.isEmpty() ? (cameraMode_ == QStringLiteral("walk") ? QStringLiteral("Walk mode") : QStringLiteral("Free roam"))
                                                : QStringLiteral("%1 · %2").arg(levelName, cameraMode_ == QStringLiteral("walk") ? QStringLiteral("Walk") : QStringLiteral("Free roam"));
    auto drawGlassPill = [&](const QPointF& center, const QString& text, const QColor& border, const QColor& textColor, bool bold) {
        QFont f = font();
        f.setPixelSize(bold ? 11 : 10);
        f.setWeight(bold ? QFont::DemiBold : QFont::Normal);
        const QFontMetricsF fm(f);
        const double tw = fm.horizontalAdvance(text);
        const QRectF r(center.x() - tw / 2.0 - 12.0, center.y() - 12.0, tw + 24.0, 24.0);
        QPainterPath path;
        path.addRoundedRect(r, 12.0, 12.0);
        painter.setPen(QPen(border, 1.0));
        painter.setBrush(QColor(14, 16, 22, 210));
        painter.drawPath(path);
        painter.setFont(f);
        painter.setPen(textColor);
        painter.drawText(r, Qt::AlignCenter, text);
    };
    drawGlassPill(QPointF(width() / 2.0, 28.0), title, QColor(255, 255, 255, 36), kTextPrimary, true);
    drawGlassPill(QPointF(width() / 2.0, 55.0), subtitle, QColor(255, 255, 255, 24), kTextMuted, false);
    if (mark_.active) {
        const QString markText = QStringLiteral("Marked · %1").arg(mark_.label());
        QFont f = font();
        f.setPixelSize(10);
        f.setWeight(QFont::DemiBold);
        const QFontMetricsF fm(f);
        const QRectF r(width() / 2.0 - fm.horizontalAdvance(markText) / 2.0 - 12.0, 74.0, fm.horizontalAdvance(markText) + 24.0, 23.0);
        QPainterPath path;
        path.addRoundedRect(r, 11.5, 11.5);
        painter.setPen(QPen(QColor(245, 158, 11, 190), 1.0));
        painter.setBrush(QColor(30, 22, 10, 220));
        painter.drawPath(path);
        painter.setFont(f);
        painter.setPen(QColor(QStringLiteral("#fcd34d")));
        painter.drawText(r, Qt::AlignCenter, markText);
    }
    // Mode badge at top-right.
    {
        const QString badge = cameraMode_ == QStringLiteral("walk") ? QStringLiteral("WALK") : QStringLiteral("ROAM");
        const QPointF center(width() - 54.0, 26.0);
        QFont f = font();
        f.setPixelSize(9);
        f.setWeight(QFont::Bold);
        const QFontMetricsF fm(f);
        const QRectF r(center.x() - fm.horizontalAdvance(badge) / 2.0 - 10.0, center.y() - 10.0, fm.horizontalAdvance(badge) + 20.0, 20.0);
        QPainterPath path;
        path.addRoundedRect(r, 10.0, 10.0);
        const QColor modeCol = cameraMode_ == QStringLiteral("walk") ? QColor(QStringLiteral("#34d399")) : QColor(QStringLiteral("#60a5fa"));
        painter.setPen(QPen(withAlpha(modeCol, 170), 1.0));
        painter.setBrush(QColor(14, 16, 22, 200));
        painter.drawPath(path);
        painter.setFont(f);
        painter.setPen(modeCol);
        painter.drawText(r, Qt::AlignCenter, badge);
    }
    // Crosshair.
    {
        const QPointF c(width() / 2.0, height() / 2.0);
        painter.setPen(QPen(QColor(0, 0, 0, 110), 3.0));
        painter.setBrush(QColor(255, 255, 255, 225));
        painter.drawEllipse(c, 2.4, 2.4);
        if (tool_ == QStringLiteral("mark")) {
            painter.setPen(QPen(QColor(245, 158, 11, 230), 1.8));
            painter.setBrush(Qt::NoBrush);
            painter.drawEllipse(c, 10.0, 10.0);
            painter.drawLine(c + QPointF(-16, 0), c + QPointF(-8, 0));
            painter.drawLine(c + QPointF(8, 0), c + QPointF(16, 0));
            painter.drawLine(c + QPointF(0, -16), c + QPointF(0, -8));
            painter.drawLine(c + QPointF(0, 8), c + QPointF(0, 16));
        }
    }
    // Bottom control hints, above the floating dock.
    {
        const QString hints = cameraMode_ == QStringLiteral("walk")
            ? QStringLiteral("WASD move  ·  Shift run  ·  Drag to look  ·  M mark  ·  Esc exit")
            : QStringLiteral("WASD fly  ·  Q down  ·  E up  ·  Shift boost  ·  Drag to look  ·  M mark  ·  Esc exit");
        QFont f = font();
        f.setPixelSize(10);
        const QFontMetricsF fm(f);
        const double w = fm.horizontalAdvance(hints) + 26.0;
        const QRectF r(width() / 2.0 - w / 2.0, height() - 82.0, w, 25.0);
        QPainterPath path;
        path.addRoundedRect(r, 12.5, 12.5);
        painter.setPen(QPen(QColor(255, 255, 255, 30), 1.0));
        painter.setBrush(QColor(14, 16, 22, 200));
        painter.drawPath(path);
        painter.setFont(f);
        painter.setPen(QColor(230, 232, 238));
        painter.drawText(r, Qt::AlignCenter, hints);
    }
    painter.restore();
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
    const bool ortho = !isFirstPerson() && (camera_.ortho || viewMode_ == QStringLiteral("ortho"));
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
