#pragma once

#include <QColor>
#include <QHash>
#include <QJsonObject>
#include <QPointF>
#include <QString>
#include <QStringList>
#include <QVector>
#include <cmath>

namespace lazycoder::pascal {

struct Vec3 {
    double x = 0.0;
    double y = 0.0;
    double z = 0.0;

    Vec3() = default;
    Vec3(double x_, double y_, double z_) : x(x_), y(y_), z(z_) {}

    Vec3 operator+(const Vec3& o) const { return {x + o.x, y + o.y, z + o.z}; }
    Vec3 operator-(const Vec3& o) const { return {x - o.x, y - o.y, z - o.z}; }
    Vec3 operator*(double s) const { return {x * s, y * s, z * s}; }
    Vec3 operator/(double s) const { return s == 0.0 ? Vec3() : Vec3{x / s, y / s, z / s}; }
    double length() const { return std::sqrt(x * x + y * y + z * z); }
    Vec3 normalized() const { const double l = length(); return l > 1e-9 ? (*this) / l : Vec3(); }
    double dot(const Vec3& o) const { return x * o.x + y * o.y + z * o.z; }
    Vec3 cross(const Vec3& o) const {
        return {y * o.z - z * o.y, z * o.x - x * o.z, x * o.y - y * o.x};
    }
};

inline double degToRad(double d) { return d * 3.14159265358979323846 / 180.0; }
inline double radToDeg(double r) { return r * 180.0 / 3.14159265358979323846; }

enum class PascalNodeType {
    Site,
    Building,
    Wall,
    Slab,
    Roof,
    Room,
    Door,
    Window,
    Column,
    Stair,
    Furniture,
    Fence,
    Tree,
    Measurement,
    Guide,
    Scan,
    Ceiling,
    Zone
};

inline QString pascalNodeTypeName(PascalNodeType type)
{
    switch (type) {
    case PascalNodeType::Site: return QStringLiteral("site");
    case PascalNodeType::Building: return QStringLiteral("building");
    case PascalNodeType::Wall: return QStringLiteral("wall");
    case PascalNodeType::Slab: return QStringLiteral("slab");
    case PascalNodeType::Roof: return QStringLiteral("roof");
    case PascalNodeType::Room: return QStringLiteral("room");
    case PascalNodeType::Door: return QStringLiteral("door");
    case PascalNodeType::Window: return QStringLiteral("window");
    case PascalNodeType::Column: return QStringLiteral("column");
    case PascalNodeType::Stair: return QStringLiteral("stair");
    case PascalNodeType::Furniture: return QStringLiteral("item");
    case PascalNodeType::Fence: return QStringLiteral("fence");
    case PascalNodeType::Tree: return QStringLiteral("tree");
    case PascalNodeType::Measurement: return QStringLiteral("measurement");
    case PascalNodeType::Guide: return QStringLiteral("guide");
    case PascalNodeType::Scan: return QStringLiteral("scan");
    case PascalNodeType::Ceiling: return QStringLiteral("ceiling");
    case PascalNodeType::Zone: return QStringLiteral("zone");
    }
    return QStringLiteral("item");
}

inline PascalNodeType pascalNodeTypeFromName(const QString& name)
{
    const QString n = name.trimmed().toLower();
    if (n == QStringLiteral("site")) return PascalNodeType::Site;
    if (n == QStringLiteral("building")) return PascalNodeType::Building;
    if (n == QStringLiteral("wall")) return PascalNodeType::Wall;
    if (n == QStringLiteral("slab") || n == QStringLiteral("floor")) return PascalNodeType::Slab;
    if (n == QStringLiteral("roof")) return PascalNodeType::Roof;
    if (n == QStringLiteral("room")) return PascalNodeType::Room;
    if (n == QStringLiteral("door")) return PascalNodeType::Door;
    if (n == QStringLiteral("window")) return PascalNodeType::Window;
    if (n == QStringLiteral("column") || n == QStringLiteral("pillar")) return PascalNodeType::Column;
    if (n == QStringLiteral("stair") || n == QStringLiteral("stairs")) return PascalNodeType::Stair;
    if (n == QStringLiteral("fence")) return PascalNodeType::Fence;
    if (n == QStringLiteral("tree") || n == QStringLiteral("plant")) return PascalNodeType::Tree;
    if (n == QStringLiteral("measurement")) return PascalNodeType::Measurement;
    if (n == QStringLiteral("guide")) return PascalNodeType::Guide;
    if (n == QStringLiteral("scan")) return PascalNodeType::Scan;
    if (n == QStringLiteral("ceiling")) return PascalNodeType::Ceiling;
    if (n == QStringLiteral("zone")) return PascalNodeType::Zone;
    return PascalNodeType::Furniture;
}

struct PascalNode {
    QString id;
    QString name;
    QString parentId;
    QString levelId;
    PascalNodeType type = PascalNodeType::Furniture;

    Vec3 position;
    double rotation = 0.0;
    double width = 2.0;
    double depth = 1.0;
    double height = 1.0;
    double thickness = 0.2;
    double elevation = 0.0;

    QPointF start;
    QPointF end;
    QVector<QPointF> footprint;

    QString material = QStringLiteral("plaster_white");
    QString category;
    QString itemType;
    QString roomType;
    QString roofType = QStringLiteral("gable");
    QString wallType = QStringLiteral("standard");
    QString label;
    QString description;

    double pitch = 30.0;
    double overhang = 0.4;
    double sill = 0.9;
    double area = 0.0;
    double value = 0.0;
    int segments = 1;
    bool visible = true;
    bool locked = false;
    bool selected = false;
    QJsonObject extra;

    bool isStructural() const
    {
        return type == PascalNodeType::Wall || type == PascalNodeType::Slab
            || type == PascalNodeType::Roof || type == PascalNodeType::Room
            || type == PascalNodeType::Column || type == PascalNodeType::Stair;
    }
};

struct PascalLevel {
    QString id;
    QString name;
    double elevation = 0.0;
    double height = 3.0;
    bool visible = true;
    bool locked = false;
};

struct PascalGeoLocation {
    bool valid = false;
    QString name;
    QString displayName;
    QString provider = QStringLiteral("OpenStreetMap");
    double latitude = 0.0;
    double longitude = 0.0;
    int zoom = 17;
};

struct PascalEnvironment {
    double sunTime = 14.0;      // 6..20 hours
    double sunAzimuth = 135.0;  // degrees
    double sunAltitude = 48.0;  // degrees
    double exposure = 1.0;
    double ambient = 0.42;
    QString skyPreset = QStringLiteral("day");
    QString groundMaterial = QStringLiteral("grass");
    bool showGrid = true;
    bool snapToGrid = true;
    double snapSize = 0.25;
    bool showWallsBelow = false;
    bool cutaway = false;
    bool xray = false;
    bool exploded = false;
    double explodedAmount = 0.0;
    bool showDimensions = true;
    bool showRoomLabels = true;
    bool showFurniture = true;
    bool showRoof = true;
    bool showMapContext = true;
};

struct PascalMarkedSpot {
    bool active = false;
    QPointF plan;
    Vec3 hitPoint;
    Vec3 normal = Vec3(0.0, 1.0, 0.0);
    QString levelId;
    QString levelName;
    QString roomId;
    QString roomName;
    QString targetId;
    QString targetName;
    QString targetType = QStringLiteral("floor");
    double floorY = 0.0;

    QString label() const
    {
        const QString where = roomName.isEmpty() ? levelName : roomName;
        if ((targetType == QStringLiteral("item") || targetType == QStringLiteral("wall")
             || targetType == QStringLiteral("door") || targetType == QStringLiteral("window"))
            && !targetName.isEmpty()) {
            return where.isEmpty() ? targetName : QStringLiteral("%1 · %2").arg(targetName, where);
        }
        return where.isEmpty() ? QStringLiteral("Marked spot") : where;
    }

    QString detail() const
    {
        QString kind = QStringLiteral("Floor spot");
        if (targetType == QStringLiteral("wall")) kind = QStringLiteral("Wall");
        else if (targetType == QStringLiteral("door")) kind = QStringLiteral("Door");
        else if (targetType == QStringLiteral("window")) kind = QStringLiteral("Window");
        else if (targetType == QStringLiteral("item")) kind = targetName.isEmpty() ? QStringLiteral("Item") : targetName;
        return QStringLiteral("%1 · %2 m, %3 m").arg(kind).arg(plan.x(), 0, 'f', 2).arg(plan.y(), 0, 'f', 2);
    }
};

struct PascalSceneData {
    QString name = QStringLiteral("Untitled Studio Project");
    QString prompt;
    QString buildingType = QStringLiteral("house");
    QString units = QStringLiteral("m");
    int activeLevel = 0;
    QVector<PascalLevel> levels;
    QVector<PascalNode> nodes;
    PascalGeoLocation location;
    PascalEnvironment environment;
    QJsonObject metadata;
};

struct PascalMaterial {
    QString id;
    QString name;
    QColor color;
    QString category;
    double roughness = 0.7;
    double metallic = 0.0;
};

inline QVector<PascalMaterial> pascalMaterials()
{
    return {
        {QStringLiteral("plaster_white"), QStringLiteral("Plaster White"), QColor(QStringLiteral("#e4dfd3")), QStringLiteral("wall"), 0.85, 0.0},
        {QStringLiteral("warm_beige"), QStringLiteral("Warm Beige"), QColor(QStringLiteral("#d8c3a5")), QStringLiteral("wall"), 0.8, 0.0},
        {QStringLiteral("sage_green"), QStringLiteral("Sage Green"), QColor(QStringLiteral("#9caf88")), QStringLiteral("wall"), 0.8, 0.0},
        {QStringLiteral("slate_blue"), QStringLiteral("Slate Blue"), QColor(QStringLiteral("#71869b")), QStringLiteral("wall"), 0.8, 0.0},
        {QStringLiteral("terracotta"), QStringLiteral("Terracotta"), QColor(QStringLiteral("#c06c4e")), QStringLiteral("wall"), 0.85, 0.0},
        {QStringLiteral("charcoal"), QStringLiteral("Charcoal"), QColor(QStringLiteral("#3a3d42")), QStringLiteral("wall"), 0.8, 0.0},
        {QStringLiteral("concrete"), QStringLiteral("Concrete"), QColor(QStringLiteral("#a8a8a3")), QStringLiteral("floor"), 0.9, 0.0},
        {QStringLiteral("oak_wood"), QStringLiteral("Oak Wood"), QColor(QStringLiteral("#c79a63")), QStringLiteral("floor"), 0.65, 0.0},
        {QStringLiteral("walnut"), QStringLiteral("Walnut"), QColor(QStringLiteral("#6e4b35")), QStringLiteral("wood"), 0.6, 0.0},
        {QStringLiteral("marble"), QStringLiteral("Marble"), QColor(QStringLiteral("#e6e4df")), QStringLiteral("floor"), 0.25, 0.0},
        {QStringLiteral("brick"), QStringLiteral("Brick"), QColor(QStringLiteral("#9d5644")), QStringLiteral("wall"), 0.9, 0.0},
        {QStringLiteral("glass"), QStringLiteral("Glass"), QColor(QStringLiteral("#9ec9d8")), QStringLiteral("glass"), 0.1, 0.0},
        {QStringLiteral("roof_tile"), QStringLiteral("Roof Tile"), QColor(QStringLiteral("#7b4a3a")), QStringLiteral("roof"), 0.8, 0.0},
        {QStringLiteral("roof_slate"), QStringLiteral("Slate Roof"), QColor(QStringLiteral("#4b5563")), QStringLiteral("roof"), 0.7, 0.0},
        {QStringLiteral("asphalt"), QStringLiteral("Asphalt"), QColor(QStringLiteral("#3f4145")), QStringLiteral("site"), 0.95, 0.0},
        {QStringLiteral("grass"), QStringLiteral("Grass"), QColor(QStringLiteral("#6f9c5b")), QStringLiteral("site"), 0.95, 0.0},
        {QStringLiteral("water"), QStringLiteral("Water"), QColor(QStringLiteral("#4fa6c8")), QStringLiteral("site"), 0.15, 0.0},
        {QStringLiteral("fabric_grey"), QStringLiteral("Fabric Grey"), QColor(QStringLiteral("#8a8f98")), QStringLiteral("fabric"), 0.95, 0.0},
        {QStringLiteral("fabric_cream"), QStringLiteral("Fabric Cream"), QColor(QStringLiteral("#d9d2c3")), QStringLiteral("fabric"), 0.95, 0.0},
        {QStringLiteral("metal_black"), QStringLiteral("Black Metal"), QColor(QStringLiteral("#2b2d31")), QStringLiteral("metal"), 0.35, 0.8},
        {QStringLiteral("stainless"), QStringLiteral("Stainless Steel"), QColor(QStringLiteral("#c0c4c8")), QStringLiteral("metal"), 0.3, 0.85},
    };
}

inline PascalMaterial pascalMaterial(const QString& id)
{
    for (const PascalMaterial& m : pascalMaterials())
        if (m.id == id) return m;
    return pascalMaterials().first();
}

inline QColor pascalMaterialColor(const QString& id)
{
    return pascalMaterial(id).color;
}

inline QString pascalRoomTypeLabel(const QString& type)
{
    static const QHash<QString, QString> labels{
        {QStringLiteral("living"), QStringLiteral("Living room")},
        {QStringLiteral("kitchen"), QStringLiteral("Kitchen")},
        {QStringLiteral("dining"), QStringLiteral("Dining")},
        {QStringLiteral("bedroom"), QStringLiteral("Bedroom")},
        {QStringLiteral("master"), QStringLiteral("Master bedroom")},
        {QStringLiteral("bathroom"), QStringLiteral("Bathroom")},
        {QStringLiteral("corridor"), QStringLiteral("Corridor")},
        {QStringLiteral("foyer"), QStringLiteral("Foyer")},
        {QStringLiteral("office"), QStringLiteral("Office")},
        {QStringLiteral("workspace"), QStringLiteral("Open workspace")},
        {QStringLiteral("meeting"), QStringLiteral("Meeting room")},
        {QStringLiteral("reception"), QStringLiteral("Reception")},
        {QStringLiteral("pantry"), QStringLiteral("Pantry")},
        {QStringLiteral("storage"), QStringLiteral("Storage")},
        {QStringLiteral("garage"), QStringLiteral("Garage")},
        {QStringLiteral("terrace"), QStringLiteral("Terrace")},
        {QStringLiteral("balcony"), QStringLiteral("Balcony")},
        {QStringLiteral("dining_cafe"), QStringLiteral("Dining area")},
        {QStringLiteral("bar"), QStringLiteral("Bar / counter")},
        {QStringLiteral("clinic"), QStringLiteral("Consult room")},
        {QStringLiteral("waiting"), QStringLiteral("Waiting area")},
        {QStringLiteral("classroom"), QStringLiteral("Classroom")},
        {QStringLiteral("retail"), QStringLiteral("Retail floor")},
    };
    return labels.value(type, type.isEmpty() ? QStringLiteral("Room") : type);
}

} // namespace lazycoder::pascal
