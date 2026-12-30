#include "PascalDocument.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QRegularExpression>
#include <QSet>
#include <algorithm>

namespace lazycoder::pascal {

namespace {

QJsonArray pointJson(const QPointF& p)
{
    return QJsonArray{p.x(), p.y()};
}

QPointF pointFromJson(const QJsonValue& value)
{
    const QJsonArray a = value.toArray();
    if (a.size() >= 2) return QPointF(a.at(0).toDouble(), a.at(1).toDouble());
    return QPointF();
}

QJsonArray vec3Json(const Vec3& v)
{
    return QJsonArray{v.x, v.y, v.z};
}

Vec3 vec3FromJson(const QJsonValue& value)
{
    const QJsonArray a = value.toArray();
    if (a.size() >= 3) return Vec3(a.at(0).toDouble(), a.at(1).toDouble(), a.at(2).toDouble());
    return Vec3();
}

QJsonObject environmentToJson(const PascalEnvironment& e)
{
    QJsonObject o;
    o[QStringLiteral("sunTime")] = e.sunTime;
    o[QStringLiteral("sunAzimuth")] = e.sunAzimuth;
    o[QStringLiteral("sunAltitude")] = e.sunAltitude;
    o[QStringLiteral("exposure")] = e.exposure;
    o[QStringLiteral("ambient")] = e.ambient;
    o[QStringLiteral("skyPreset")] = e.skyPreset;
    o[QStringLiteral("groundMaterial")] = e.groundMaterial;
    o[QStringLiteral("showGrid")] = e.showGrid;
    o[QStringLiteral("snapToGrid")] = e.snapToGrid;
    o[QStringLiteral("snapSize")] = e.snapSize;
    o[QStringLiteral("showWallsBelow")] = e.showWallsBelow;
    o[QStringLiteral("cutaway")] = e.cutaway;
    o[QStringLiteral("xray")] = e.xray;
    o[QStringLiteral("exploded")] = e.exploded;
    o[QStringLiteral("explodedAmount")] = e.explodedAmount;
    o[QStringLiteral("showDimensions")] = e.showDimensions;
    o[QStringLiteral("showRoomLabels")] = e.showRoomLabels;
    o[QStringLiteral("showFurniture")] = e.showFurniture;
    o[QStringLiteral("showRoof")] = e.showRoof;
    o[QStringLiteral("showMapContext")] = e.showMapContext;
    return o;
}

PascalEnvironment environmentFromJson(const QJsonObject& o)
{
    PascalEnvironment e;
    e.sunTime = o.value(QStringLiteral("sunTime")).toDouble(e.sunTime);
    e.sunAzimuth = o.value(QStringLiteral("sunAzimuth")).toDouble(e.sunAzimuth);
    e.sunAltitude = o.value(QStringLiteral("sunAltitude")).toDouble(e.sunAltitude);
    e.exposure = o.value(QStringLiteral("exposure")).toDouble(e.exposure);
    e.ambient = o.value(QStringLiteral("ambient")).toDouble(e.ambient);
    e.skyPreset = o.value(QStringLiteral("skyPreset")).toString(e.skyPreset);
    e.groundMaterial = o.value(QStringLiteral("groundMaterial")).toString(e.groundMaterial);
    e.showGrid = o.value(QStringLiteral("showGrid")).toBool(e.showGrid);
    e.snapToGrid = o.value(QStringLiteral("snapToGrid")).toBool(e.snapToGrid);
    e.snapSize = o.value(QStringLiteral("snapSize")).toDouble(e.snapSize);
    e.showWallsBelow = o.value(QStringLiteral("showWallsBelow")).toBool(e.showWallsBelow);
    e.cutaway = o.value(QStringLiteral("cutaway")).toBool(e.cutaway);
    e.xray = o.value(QStringLiteral("xray")).toBool(e.xray);
    e.exploded = o.value(QStringLiteral("exploded")).toBool(e.exploded);
    e.explodedAmount = o.value(QStringLiteral("explodedAmount")).toDouble(e.explodedAmount);
    e.showDimensions = o.value(QStringLiteral("showDimensions")).toBool(e.showDimensions);
    e.showRoomLabels = o.value(QStringLiteral("showRoomLabels")).toBool(e.showRoomLabels);
    e.showFurniture = o.value(QStringLiteral("showFurniture")).toBool(e.showFurniture);
    e.showRoof = o.value(QStringLiteral("showRoof")).toBool(e.showRoof);
    e.showMapContext = o.value(QStringLiteral("showMapContext")).toBool(e.showMapContext);
    return e;
}

QJsonObject locationToJson(const PascalGeoLocation& l)
{
    if (!l.valid) return QJsonObject();
    QJsonObject o;
    o[QStringLiteral("name")] = l.name;
    o[QStringLiteral("displayName")] = l.displayName;
    o[QStringLiteral("provider")] = l.provider;
    o[QStringLiteral("latitude")] = l.latitude;
    o[QStringLiteral("longitude")] = l.longitude;
    o[QStringLiteral("zoom")] = l.zoom;
    return o;
}

PascalGeoLocation locationFromJson(const QJsonObject& o)
{
    PascalGeoLocation l;
    if (o.isEmpty()) return l;
    l.valid = o.contains(QStringLiteral("latitude")) && o.contains(QStringLiteral("longitude"));
    l.name = o.value(QStringLiteral("name")).toString();
    l.displayName = o.value(QStringLiteral("displayName")).toString();
    l.provider = o.value(QStringLiteral("provider")).toString(QStringLiteral("OpenStreetMap"));
    l.latitude = o.value(QStringLiteral("latitude")).toDouble();
    l.longitude = o.value(QStringLiteral("longitude")).toDouble();
    l.zoom = qBound(2, o.value(QStringLiteral("zoom")).toInt(17), 19);
    return l;
}

QJsonObject nodeToJson(const PascalNode& n)
{
    QJsonObject o;
    o[QStringLiteral("id")] = n.id;
    o[QStringLiteral("type")] = pascalNodeTypeName(n.type);
    o[QStringLiteral("name")] = n.name;
    o[QStringLiteral("parentId")] = n.parentId;
    o[QStringLiteral("levelId")] = n.levelId;
    o[QStringLiteral("position")] = vec3Json(n.position);
    o[QStringLiteral("rotation")] = n.rotation;
    o[QStringLiteral("width")] = n.width;
    o[QStringLiteral("depth")] = n.depth;
    o[QStringLiteral("height")] = n.height;
    o[QStringLiteral("thickness")] = n.thickness;
    o[QStringLiteral("elevation")] = n.elevation;
    o[QStringLiteral("start")] = pointJson(n.start);
    o[QStringLiteral("end")] = pointJson(n.end);
    QJsonArray fp;
    for (const QPointF& p : n.footprint) fp.append(pointJson(p));
    o[QStringLiteral("footprint")] = fp;
    o[QStringLiteral("material")] = n.material;
    o[QStringLiteral("category")] = n.category;
    o[QStringLiteral("itemType")] = n.itemType;
    o[QStringLiteral("roomType")] = n.roomType;
    o[QStringLiteral("roofType")] = n.roofType;
    o[QStringLiteral("wallType")] = n.wallType;
    o[QStringLiteral("label")] = n.label;
    o[QStringLiteral("description")] = n.description;
    o[QStringLiteral("pitch")] = n.pitch;
    o[QStringLiteral("overhang")] = n.overhang;
    o[QStringLiteral("sill")] = n.sill;
    o[QStringLiteral("area")] = n.area;
    o[QStringLiteral("value")] = n.value;
    o[QStringLiteral("segments")] = n.segments;
    o[QStringLiteral("visible")] = n.visible;
    o[QStringLiteral("locked")] = n.locked;
    o[QStringLiteral("extra")] = n.extra;
    return o;
}

PascalNode nodeFromJson(const QJsonObject& o)
{
    PascalNode n;
    n.id = o.value(QStringLiteral("id")).toString();
    n.type = pascalNodeTypeFromName(o.value(QStringLiteral("type")).toString());
    n.name = o.value(QStringLiteral("name")).toString();
    n.parentId = o.value(QStringLiteral("parentId")).toString();
    n.levelId = o.value(QStringLiteral("levelId")).toString();
    n.position = vec3FromJson(o.value(QStringLiteral("position")));
    n.rotation = o.value(QStringLiteral("rotation")).toDouble();
    n.width = o.value(QStringLiteral("width")).toDouble(2.0);
    n.depth = o.value(QStringLiteral("depth")).toDouble(1.0);
    n.height = o.value(QStringLiteral("height")).toDouble(1.0);
    n.thickness = o.value(QStringLiteral("thickness")).toDouble(0.2);
    n.elevation = o.value(QStringLiteral("elevation")).toDouble();
    n.start = pointFromJson(o.value(QStringLiteral("start")));
    n.end = pointFromJson(o.value(QStringLiteral("end")));
    for (const QJsonValue& v : o.value(QStringLiteral("footprint")).toArray())
        n.footprint.append(pointFromJson(v));
    n.material = o.value(QStringLiteral("material")).toString(QStringLiteral("plaster_white"));
    n.category = o.value(QStringLiteral("category")).toString();
    n.itemType = o.value(QStringLiteral("itemType")).toString();
    n.roomType = o.value(QStringLiteral("roomType")).toString();
    n.roofType = o.value(QStringLiteral("roofType")).toString(QStringLiteral("gable"));
    n.wallType = o.value(QStringLiteral("wallType")).toString(QStringLiteral("standard"));
    n.label = o.value(QStringLiteral("label")).toString();
    n.description = o.value(QStringLiteral("description")).toString();
    n.pitch = o.value(QStringLiteral("pitch")).toDouble(30.0);
    n.overhang = o.value(QStringLiteral("overhang")).toDouble(0.4);
    n.sill = o.value(QStringLiteral("sill")).toDouble(0.9);
    n.area = o.value(QStringLiteral("area")).toDouble();
    n.value = o.value(QStringLiteral("value")).toDouble();
    n.segments = o.value(QStringLiteral("segments")).toInt(1);
    n.visible = o.value(QStringLiteral("visible")).toBool(true);
    n.locked = o.value(QStringLiteral("locked")).toBool(false);
    n.extra = o.value(QStringLiteral("extra")).toObject();
    return n;
}

QJsonObject levelToJson(const PascalLevel& l)
{
    QJsonObject o;
    o[QStringLiteral("id")] = l.id;
    o[QStringLiteral("name")] = l.name;
    o[QStringLiteral("elevation")] = l.elevation;
    o[QStringLiteral("height")] = l.height;
    o[QStringLiteral("visible")] = l.visible;
    o[QStringLiteral("locked")] = l.locked;
    return o;
}

PascalLevel levelFromJson(const QJsonObject& o)
{
    PascalLevel l;
    l.id = o.value(QStringLiteral("id")).toString();
    l.name = o.value(QStringLiteral("name")).toString();
    l.elevation = o.value(QStringLiteral("elevation")).toDouble();
    l.height = o.value(QStringLiteral("height")).toDouble(3.0);
    l.visible = o.value(QStringLiteral("visible")).toBool(true);
    l.locked = o.value(QStringLiteral("locked")).toBool(false);
    return l;
}

QString svgEscape(const QString& text)
{
    return text.toHtmlEscaped();
}

void appendBoxObj(QString& out, const QString& name, const Vec3& center, double w, double d, double h,
                  double rotationDeg, double baseY)
{
    const double rad = degToRad(rotationDeg);
    const double c = std::cos(rad), s = std::sin(rad);
    const double hw = w / 2.0, hd = d / 2.0;
    QVector<Vec3> corners;
    for (int i = 0; i < 4; ++i) {
        const double x = (i == 0 || i == 3) ? -hw : hw;
        const double z = (i < 2) ? -hd : hd;
        corners.append(Vec3(center.x + x * c - z * s, baseY, center.z + x * s + z * c));
    }
    out += QStringLiteral("o %1\n").arg(name);
    for (int layer = 0; layer < 2; ++layer) {
        const double y = baseY + (layer == 0 ? 0.0 : h);
        for (const Vec3& p : corners)
            out += QStringLiteral("v %1 %2 %3\n").arg(p.x, 0, 'f', 4).arg(y, 0, 'f', 4).arg(p.z, 0, 'f', 4);
    }
    const int base = 1;
    const QVector<QVector<int>> faces{
        {1, 2, 3, 4}, {5, 8, 7, 6}, {1, 5, 6, 2}, {2, 6, 7, 3},
        {3, 7, 8, 4}, {4, 8, 5, 1}};
    for (const QVector<int>& f : faces) {
        out += QStringLiteral("f");
        for (int idx : f) out += QStringLiteral(" %1").arg(base + idx - 1);
        out += QLatin1Char('\n');
    }
}

} // namespace

PascalDocument::PascalDocument(QObject* parent) : QObject(parent)
{
    reset();
}

void PascalDocument::reset()
{
    scene_ = PascalSceneData();
    PascalLevel ground;
    ground.id = QStringLiteral("level-1");
    ground.name = QStringLiteral("Ground floor");
    ground.elevation = 0.0;
    ground.height = 3.0;
    scene_.levels.append(ground);
    scene_.activeLevel = 0;
    selectedId_.clear();
    undoStack_.clear();
    redoStack_.clear();
    emitAll();
}

void PascalDocument::emitAll()
{
    emit changed();
    emit selectionChanged();
    emit historyChanged();
}

void PascalDocument::setScene(const PascalSceneData& scene, bool recordUndo)
{
    if (recordUndo) pushUndo();
    scene_ = scene;
    if (scene_.levels.isEmpty()) {
        PascalLevel ground;
        ground.id = QStringLiteral("level-1");
        ground.name = QStringLiteral("Ground floor");
        ground.elevation = 0.0;
        ground.height = 3.0;
        scene_.levels.append(ground);
    }
    scene_.activeLevel = qBound(0, scene_.activeLevel, int(scene_.levels.size()) - 1);
    if (!selectedId_.isEmpty() && !node(selectedId_)) selectedId_.clear();
    emitAll();
}

const PascalLevel& PascalDocument::activeLevel() const
{
    static const PascalLevel fallback;
    if (scene_.levels.isEmpty()) return fallback;
    return scene_.levels.at(qBound(0, scene_.activeLevel, int(scene_.levels.size()) - 1));
}

QString PascalDocument::activeLevelId() const
{
    return activeLevel().id;
}

QString PascalDocument::nextId(const QString& prefix) const
{
    int maxValue = 0;
    const QRegularExpression re(QStringLiteral("^%1-(\\d+)$").arg(QRegularExpression::escape(prefix)));
    for (const PascalNode& n : scene_.nodes) {
        const QRegularExpressionMatch m = re.match(n.id);
        if (m.hasMatch()) maxValue = qMax(maxValue, m.captured(1).toInt());
    }
    return QStringLiteral("%1-%2").arg(prefix).arg(maxValue + 1);
}

QString PascalDocument::addNode(PascalNode node, bool recordUndo)
{
    if (recordUndo) pushUndo();
    if (node.id.isEmpty()) node.id = nextId(pascalNodeTypeName(node.type));
    if (node.levelId.isEmpty()) node.levelId = activeLevelId();
    if (node.name.isEmpty()) {
        if (node.type == PascalNodeType::Furniture && !node.itemType.isEmpty())
            node.name = node.itemType;
        else if (node.type == PascalNodeType::Room && !node.roomType.isEmpty())
            node.name = pascalRoomTypeLabel(node.roomType);
        else
            node.name = pascalNodeTypeName(node.type);
    }
    scene_.nodes.append(node);
    emit changed();
    emit historyChanged();
    return node.id;
}

bool PascalDocument::updateNode(const PascalNode& node, bool recordUndo)
{
    for (int i = 0; i < scene_.nodes.size(); ++i) {
        if (scene_.nodes.at(i).id != node.id) continue;
        if (scene_.nodes.at(i).locked && node.locked) return false;
        if (recordUndo) pushUndo();
        scene_.nodes[i] = node;
        emit changed();
        emit historyChanged();
        return true;
    }
    return false;
}

bool PascalDocument::removeNode(const QString& id, bool recordUndo)
{
    for (int i = 0; i < scene_.nodes.size(); ++i) {
        if (scene_.nodes.at(i).id != id) continue;
        if (scene_.nodes.at(i).locked) return false;
        if (recordUndo) pushUndo();
        const QString removedId = id;
        scene_.nodes.removeAt(i);
        for (int j = scene_.nodes.size() - 1; j >= 0; --j) {
            if (scene_.nodes.at(j).parentId == removedId) scene_.nodes.removeAt(j);
        }
        if (selectedId_ == id) selectedId_.clear();
        emit changed();
        emit selectionChanged();
        emit historyChanged();
        return true;
    }
    return false;
}

QString PascalDocument::duplicateNode(const QString& id)
{
    const PascalNode* source = node(id);
    if (!source) return QString();
    PascalNode copy = *source;
    copy.id.clear();
    copy.position.x += 1.0;
    copy.start += QPointF(1.0, 0.0);
    copy.end += QPointF(1.0, 0.0);
    copy.footprint.clear();
    for (const QPointF& p : source->footprint) copy.footprint.append(p + QPointF(1.0, 0.0));
    const QString newId = addNode(copy);
    selectNode(newId);
    return newId;
}

const PascalNode* PascalDocument::node(const QString& id) const
{
    if (id.isEmpty()) return nullptr;
    for (const PascalNode& n : scene_.nodes)
        if (n.id == id) return &n;
    return nullptr;
}

PascalNode* PascalDocument::node(const QString& id)
{
    if (id.isEmpty()) return nullptr;
    for (PascalNode& n : scene_.nodes)
        if (n.id == id) return &n;
    return nullptr;
}

const PascalNode* PascalDocument::selectedNode() const
{
    return node(selectedId_);
}

void PascalDocument::selectNode(const QString& id)
{
    const QString next = node(id) ? id : QString();
    if (next == selectedId_) return;
    selectedId_ = next;
    emit selectionChanged();
}

void PascalDocument::clearSelection()
{
    selectNode(QString());
}

QVector<PascalNode> PascalDocument::nodesOfType(PascalNodeType type) const
{
    QVector<PascalNode> out;
    for (const PascalNode& n : scene_.nodes)
        if (n.type == type) out.append(n);
    return out;
}

QVector<PascalNode> PascalDocument::nodesOnActiveLevel() const
{
    QVector<PascalNode> out;
    const QString levelId = activeLevelId();
    for (const PascalNode& n : scene_.nodes)
        if (n.levelId.isEmpty() || n.levelId == levelId) out.append(n);
    return out;
}

QString PascalDocument::addLevel(const QString& name, double elevation, double height)
{
    pushUndo();
    PascalLevel level;
    int maxLevel = 0;
    const QRegularExpression re(QStringLiteral("^level-(\\d+)$"));
    for (const PascalLevel& l : scene_.levels) {
        const QRegularExpressionMatch m = re.match(l.id);
        if (m.hasMatch()) maxLevel = qMax(maxLevel, m.captured(1).toInt());
    }
    level.id = QStringLiteral("level-%1").arg(maxLevel + 1);
    level.name = name.trimmed().isEmpty() ? QStringLiteral("Level %1").arg(scene_.levels.size() + 1) : name.trimmed();
    level.elevation = elevation;
    level.height = height;
    scene_.levels.append(level);
    emit changed();
    emit historyChanged();
    return level.id;
}

void PascalDocument::setActiveLevel(int index)
{
    if (index < 0 || index >= scene_.levels.size() || index == scene_.activeLevel) return;
    scene_.activeLevel = index;
    emit changed();
}

bool PascalDocument::removeLevel(int index)
{
    if (index < 0 || index >= scene_.levels.size() || scene_.levels.size() <= 1) return false;
    pushUndo();
    const QString levelId = scene_.levels.at(index).id;
    scene_.levels.removeAt(index);
    for (int i = scene_.nodes.size() - 1; i >= 0; --i)
        if (scene_.nodes.at(i).levelId == levelId) scene_.nodes.removeAt(i);
    scene_.activeLevel = qBound(0, scene_.activeLevel >= index ? scene_.activeLevel - 1 : scene_.activeLevel,
                                int(scene_.levels.size()) - 1);
    if (selectedId_.isEmpty() || !node(selectedId_)) selectedId_.clear();
    emit changed();
    emit selectionChanged();
    emit historyChanged();
    return true;
}

void PascalDocument::setLevelVisible(int index, bool visible)
{
    if (index < 0 || index >= scene_.levels.size()) return;
    if (scene_.levels.at(index).visible == visible) return;
    scene_.levels[index].visible = visible;
    emit changed();
}

void PascalDocument::setLevelName(int index, const QString& name)
{
    if (index < 0 || index >= scene_.levels.size()) return;
    scene_.levels[index].name = name;
    emit changed();
}

void PascalDocument::setEnvironment(const PascalEnvironment& env, bool recordUndo)
{
    if (recordUndo) pushUndo();
    scene_.environment = env;
    emit changed();
    emit historyChanged();
}

void PascalDocument::setLocation(const PascalGeoLocation& location, bool recordUndo)
{
    if (recordUndo) pushUndo();
    scene_.location = location;
    emit changed();
    emit historyChanged();
}

void PascalDocument::pushUndo(const QString&)
{
    undoStack_.append(scene_);
    if (undoStack_.size() > 80) undoStack_.removeFirst();
    redoStack_.clear();
}

void PascalDocument::clearHistory()
{
    undoStack_.clear();
    redoStack_.clear();
    emit historyChanged();
}

bool PascalDocument::undo()
{
    if (undoStack_.isEmpty()) return false;
    redoStack_.append(scene_);
    scene_ = undoStack_.takeLast();
    if (!selectedId_.isEmpty() && !node(selectedId_)) selectedId_.clear();
    emit changed();
    emit selectionChanged();
    emit historyChanged();
    return true;
}

bool PascalDocument::redo()
{
    if (redoStack_.isEmpty()) return false;
    undoStack_.append(scene_);
    scene_ = redoStack_.takeLast();
    if (!selectedId_.isEmpty() && !node(selectedId_)) selectedId_.clear();
    emit changed();
    emit selectionChanged();
    emit historyChanged();
    return true;
}

QJsonObject PascalDocument::toJson() const
{
    QJsonObject root;
    root[QStringLiteral("format")] = QStringLiteral("lazycoder-pascal-scene");
    root[QStringLiteral("version")] = 1;
    root[QStringLiteral("app")] = QStringLiteral("LazyCoder Studio");
    root[QStringLiteral("name")] = scene_.name;
    root[QStringLiteral("prompt")] = scene_.prompt;
    root[QStringLiteral("buildingType")] = scene_.buildingType;
    root[QStringLiteral("units")] = scene_.units;
    root[QStringLiteral("activeLevel")] = scene_.activeLevel;
    root[QStringLiteral("environment")] = environmentToJson(scene_.environment);
    if (scene_.location.valid) root[QStringLiteral("location")] = locationToJson(scene_.location);
    root[QStringLiteral("metadata")] = scene_.metadata;
    QJsonArray levels;
    for (const PascalLevel& l : scene_.levels) levels.append(levelToJson(l));
    root[QStringLiteral("levels")] = levels;
    QJsonArray nodes;
    for (const PascalNode& n : scene_.nodes) nodes.append(nodeToJson(n));
    root[QStringLiteral("nodes")] = nodes;
    return root;
}

bool PascalDocument::fromJson(const QJsonObject& root, QString* error)
{
    if (root.isEmpty()) {
        if (error) *error = QStringLiteral("The scene file is empty.");
        return false;
    }
    const QString format = root.value(QStringLiteral("format")).toString();
    if (!format.isEmpty() && format != QStringLiteral("lazycoder-pascal-scene")
        && format != QStringLiteral("pascal-scene")) {
        if (error) *error = QStringLiteral("Unsupported scene format: %1").arg(format);
        return false;
    }
    PascalSceneData data;
    data.name = root.value(QStringLiteral("name")).toString(QStringLiteral("Untitled Studio Project"));
    data.prompt = root.value(QStringLiteral("prompt")).toString();
    data.buildingType = root.value(QStringLiteral("buildingType")).toString(QStringLiteral("house"));
    data.units = root.value(QStringLiteral("units")).toString(QStringLiteral("m"));
    data.activeLevel = root.value(QStringLiteral("activeLevel")).toInt();
    data.environment = environmentFromJson(root.value(QStringLiteral("environment")).toObject());
    data.location = locationFromJson(root.value(QStringLiteral("location")).toObject());
    data.metadata = root.value(QStringLiteral("metadata")).toObject();
    for (const QJsonValue& v : root.value(QStringLiteral("levels")).toArray())
        data.levels.append(levelFromJson(v.toObject()));
    if (data.levels.isEmpty()) {
        PascalLevel ground;
        ground.id = QStringLiteral("level-1");
        ground.name = QStringLiteral("Ground floor");
        data.levels.append(ground);
    }
    for (const QJsonValue& v : root.value(QStringLiteral("nodes")).toArray())
        data.nodes.append(nodeFromJson(v.toObject()));
    setScene(data, true);
    return true;
}

bool PascalDocument::saveToFile(const QString& path, QString* error) const
{
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        if (error) *error = QStringLiteral("Could not write %1: %2").arg(path, file.errorString());
        return false;
    }
    file.write(QJsonDocument(toJson()).toJson(QJsonDocument::Indented));
    return true;
}

bool PascalDocument::loadFromFile(const QString& path, QString* error)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        if (error) *error = QStringLiteral("Could not open %1: %2").arg(path, file.errorString());
        return false;
    }
    QJsonParseError parseError;
    const QJsonDocument doc = QJsonDocument::fromJson(file.readAll(), &parseError);
    if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
        if (error) *error = QStringLiteral("Invalid scene JSON: %1").arg(parseError.errorString());
        return false;
    }
    return fromJson(doc.object(), error);
}

PascalDocument::Stats PascalDocument::stats() const
{
    Stats s;
    s.levels = scene_.levels.size();
    for (const PascalNode& n : scene_.nodes) {
        switch (n.type) {
        case PascalNodeType::Room:
            ++s.rooms;
            if (n.area > 0.0) s.floorArea += n.area;
            else if (n.footprint.size() >= 3) {
                double area = 0.0;
                for (int i = 0; i < n.footprint.size(); ++i) {
                    const QPointF& a = n.footprint.at(i);
                    const QPointF& b = n.footprint.at((i + 1) % n.footprint.size());
                    area += a.x() * b.y() - b.x() * a.y();
                }
                s.floorArea += std::abs(area) * 0.5;
            }
            break;
        case PascalNodeType::Wall:
            ++s.walls;
            s.wallLength += std::hypot(n.end.x() - n.start.x(), n.end.y() - n.start.y());
            break;
        case PascalNodeType::Door: ++s.doors; break;
        case PascalNodeType::Window: ++s.windows; break;
        case PascalNodeType::Stair: ++s.stairs; break;
        case PascalNodeType::Tree: ++s.trees; break;
        case PascalNodeType::Furniture: ++s.items; break;
        default: break;
        }
    }
    return s;
}

QString PascalDocument::summaryText() const
{
    const Stats s = stats();
    QStringList lines;
    lines << QStringLiteral("%1 · %2").arg(scene_.name, scene_.buildingType);
    lines << QStringLiteral("%1 level%2 · %3 rooms · %4 walls · %5 doors · %6 windows · %7 items · %8 m²")
                 .arg(s.levels)
                 .arg(s.levels == 1 ? QString() : QStringLiteral("s"))
                 .arg(s.rooms)
                 .arg(s.walls)
                 .arg(s.doors)
                 .arg(s.windows)
                 .arg(s.items)
                 .arg(s.floorArea, 0, 'f', 1);
    QStringList rooms;
    for (const PascalNode& n : scene_.nodes) {
        if (n.type != PascalNodeType::Room) continue;
        rooms << QStringLiteral("%1 (%2 m²)").arg(n.name).arg(n.area, 0, 'f', 1);
        if (rooms.size() >= 8) break;
    }
    if (!rooms.isEmpty()) lines << QStringLiteral("Rooms: ") + rooms.join(QStringLiteral(", "));
    if (scene_.location.valid) {
        lines << QStringLiteral("Location: %1 (%2, %3)")
                     .arg(scene_.location.name.isEmpty() ? QStringLiteral("Pinned location") : scene_.location.name)
                     .arg(scene_.location.latitude, 0, 'f', 5)
                     .arg(scene_.location.longitude, 0, 'f', 5);
    }
    if (!scene_.prompt.trimmed().isEmpty())
        lines << QStringLiteral("Brief: ") + scene_.prompt.trimmed().left(180);
    return lines.join(QLatin1Char('\n'));
}

QString PascalDocument::exportObj() const
{
    QString out;
    out += QStringLiteral("# LazyCoder Studio OBJ export\n");
    out += QStringLiteral("# %1\n").arg(scene_.name);
    for (const PascalNode& n : scene_.nodes) {
        if (!n.visible) continue;
        double baseY = n.elevation;
        for (const PascalLevel& l : scene_.levels)
            if (l.id == n.levelId) { baseY += l.elevation; break; }
        if (n.type == PascalNodeType::Wall) {
            const double dx = n.end.x() - n.start.x();
            const double dz = n.end.y() - n.start.y();
            const double len = std::hypot(dx, dz);
            if (len < 1e-4) continue;
            const double angle = radToDeg(std::atan2(dz, dx));
            const Vec3 center((n.start.x() + n.end.x()) / 2.0, 0.0, (n.start.y() + n.end.y()) / 2.0);
            appendBoxObj(out, n.id, center, len, n.thickness, n.height, angle, baseY);
        } else if (n.type == PascalNodeType::Slab || n.type == PascalNodeType::Room
                   || n.type == PascalNodeType::Roof) {
            double minX = 1e9, maxX = -1e9, minZ = 1e9, maxZ = -1e9;
            if (n.footprint.size() >= 3) {
                for (const QPointF& p : n.footprint) {
                    minX = qMin(minX, p.x()); maxX = qMax(maxX, p.x());
                    minZ = qMin(minZ, p.y()); maxZ = qMax(maxZ, p.y());
                }
            } else {
                minX = n.position.x - n.width / 2; maxX = n.position.x + n.width / 2;
                minZ = n.position.z - n.depth / 2; maxZ = n.position.z + n.depth / 2;
            }
            const double h = n.type == PascalNodeType::Room ? 0.06 : (n.type == PascalNodeType::Roof ? 1.4 : n.thickness);
            const double y = n.type == PascalNodeType::Room ? baseY + 0.02 : baseY;
            appendBoxObj(out, n.id, Vec3((minX + maxX) / 2, 0, (minZ + maxZ) / 2),
                         maxX - minX, maxZ - minZ, h, n.rotation, y);
        } else if (n.type == PascalNodeType::Furniture || n.type == PascalNodeType::Tree
                   || n.type == PascalNodeType::Column || n.type == PascalNodeType::Stair) {
            appendBoxObj(out, n.id, Vec3(n.position.x, 0, n.position.z), n.width, n.depth,
                         n.height, n.rotation, baseY + n.position.y);
        }
    }
    return out;
}

QString PascalDocument::exportSvg() const
{
    double minX = 1e9, maxX = -1e9, minZ = 1e9, maxZ = -1e9;
    bool any = false;
    for (const PascalNode& n : scene_.nodes) {
        if (n.type == PascalNodeType::Wall) {
            minX = qMin(minX, qMin(n.start.x(), n.end.x()));
            maxX = qMax(maxX, qMax(n.start.x(), n.end.x()));
            minZ = qMin(minZ, qMin(n.start.y(), n.end.y()));
            maxZ = qMax(maxZ, qMax(n.start.y(), n.end.y()));
            any = true;
        } else if (!n.footprint.isEmpty()) {
            for (const QPointF& p : n.footprint) {
                minX = qMin(minX, p.x()); maxX = qMax(maxX, p.x());
                minZ = qMin(minZ, p.y()); maxZ = qMax(maxZ, p.y());
                any = true;
            }
        } else if (n.type == PascalNodeType::Furniture || n.type == PascalNodeType::Tree
                   || n.type == PascalNodeType::Column) {
            minX = qMin(minX, n.position.x - n.width / 2); maxX = qMax(maxX, n.position.x + n.width / 2);
            minZ = qMin(minZ, n.position.z - n.depth / 2); maxZ = qMax(maxZ, n.position.z + n.depth / 2);
            any = true;
        }
    }
    if (!any) { minX = -8; maxX = 8; minZ = -6; maxZ = 6; }
    const double margin = 1.5;
    minX -= margin; maxX += margin; minZ -= margin; maxZ += margin;
    const double scale = 32.0;
    const double width = (maxX - minX) * scale;
    const double height = (maxZ - minZ) * scale + 64;
    auto sx = [&](double x) { return (x - minX) * scale; };
    auto sz = [&](double z) { return (z - minZ) * scale + 36; };

    QString svg;
    svg += QStringLiteral("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n");
    svg += QStringLiteral("<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"%1\" height=\"%2\" viewBox=\"0 0 %1 %2\">\n")
               .arg(width, 0, 'f', 0).arg(height, 0, 'f', 0);
    svg += QStringLiteral("<rect width=\"100%\" height=\"100%\" fill=\"#16171a\"/>\n");
    svg += QStringLiteral("<text x=\"20\" y=\"24\" fill=\"#f4f4f5\" font-family=\"sans-serif\" font-size=\"14\" font-weight=\"600\">%1 — LazyCoder Studio floor plan</text>\n")
               .arg(svgEscape(scene_.name));
    // Grid
    svg += QStringLiteral("<g stroke=\"#2a2c31\" stroke-width=\"0.5\">\n");
    for (double x = std::floor(minX); x <= maxX; x += 1.0)
        svg += QStringLiteral("<line x1=\"%1\" y1=\"%2\" x2=\"%1\" y2=\"%3\"/>\n")
                   .arg(sx(x), 0, 'f', 1).arg(sz(minZ), 0, 'f', 1).arg(sz(maxZ), 0, 'f', 1);
    for (double z = std::floor(minZ); z <= maxZ; z += 1.0)
        svg += QStringLiteral("<line x1=\"%1\" y1=\"%2\" x2=\"%3\" y2=\"%2\"/>\n")
                   .arg(sx(minX), 0, 'f', 1).arg(sz(z), 0, 'f', 1).arg(sx(maxX), 0, 'f', 1);
    svg += QStringLiteral("</g>\n");
    // Rooms
    for (const PascalNode& n : scene_.nodes) {
        if (n.type != PascalNodeType::Room || n.footprint.size() < 3) continue;
        const QColor c = pascalMaterialColor(n.material);
        QString pts;
        for (const QPointF& p : n.footprint)
            pts += QStringLiteral("%1,%2 ").arg(sx(p.x()), 0, 'f', 1).arg(sz(p.y()), 0, 'f', 1);
        svg += QStringLiteral("<polygon points=\"%1\" fill=\"%2\" fill-opacity=\"0.32\" stroke=\"#9ca3af\" stroke-width=\"1\"/>\n")
                   .arg(pts.trimmed(), c.name());
    }
    // Walls
    for (const PascalNode& n : scene_.nodes) {
        if (n.type != PascalNodeType::Wall || !n.visible) continue;
        svg += QStringLiteral("<line x1=\"%1\" y1=\"%2\" x2=\"%3\" y2=\"%4\" stroke=\"#f4f4f5\" stroke-width=\"%5\" stroke-linecap=\"square\"/>\n")
                   .arg(sx(n.start.x()), 0, 'f', 1).arg(sz(n.start.y()), 0, 'f', 1)
                   .arg(sx(n.end.x()), 0, 'f', 1).arg(sz(n.end.y()), 0, 'f', 1)
                   .arg(qMax(2.0, n.thickness * scale), 0, 'f', 1);
    }
    // Openings & furniture
    for (const PascalNode& n : scene_.nodes) {
        if (n.type == PascalNodeType::Door || n.type == PascalNodeType::Window) {
            const QColor c = n.type == PascalNodeType::Door ? QColor(QStringLiteral("#f59e0b")) : QColor(QStringLiteral("#38bdf8"));
            svg += QStringLiteral("<rect x=\"%1\" y=\"%2\" width=\"%3\" height=\"%4\" fill=\"%5\" fill-opacity=\"0.85\" rx=\"1\"/>\n")
                       .arg(sx(n.position.x) - 8, 0, 'f', 1).arg(sz(n.position.z) - 3, 0, 'f', 1)
                       .arg(qMax(8.0, n.width * scale * 0.4), 0, 'f', 1).arg(6.0, 0, 'f', 1).arg(c.name());
        } else if (n.type == PascalNodeType::Furniture) {
            svg += QStringLiteral("<rect x=\"%1\" y=\"%2\" width=\"%3\" height=\"%4\" fill=\"#94a3b8\" fill-opacity=\"0.35\" stroke=\"#cbd5e1\" stroke-width=\"0.8\" rx=\"2\"/>\n")
                       .arg(sx(n.position.x - n.width / 2), 0, 'f', 1).arg(sz(n.position.z - n.depth / 2), 0, 'f', 1)
                       .arg(qMax(4.0, n.width * scale), 0, 'f', 1).arg(qMax(4.0, n.depth * scale), 0, 'f', 1);
        } else if (n.type == PascalNodeType::Tree) {
            svg += QStringLiteral("<circle cx=\"%1\" cy=\"%2\" r=\"%3\" fill=\"#4d7c4a\" fill-opacity=\"0.7\"/>\n")
                       .arg(sx(n.position.x), 0, 'f', 1).arg(sz(n.position.z), 0, 'f', 1).arg(qMax(5.0, n.width * scale * 0.4), 0, 'f', 1);
        }
    }
    // Room labels
    for (const PascalNode& n : scene_.nodes) {
        if (n.type != PascalNodeType::Room) continue;
        QPointF c;
        if (n.footprint.size() >= 3) {
            for (const QPointF& p : n.footprint) c += p;
            c /= double(n.footprint.size());
        } else {
            c = QPointF(n.position.x, n.position.z);
        }
        svg += QStringLiteral("<text x=\"%1\" y=\"%2\" fill=\"#f4f4f5\" font-family=\"sans-serif\" font-size=\"10\" font-weight=\"600\" text-anchor=\"middle\">%3</text>\n")
                   .arg(sx(c.x()), 0, 'f', 1).arg(sz(c.y()), 0, 'f', 1).arg(svgEscape(n.name));
        svg += QStringLiteral("<text x=\"%1\" y=\"%2\" fill=\"#a1a1aa\" font-family=\"sans-serif\" font-size=\"8\" text-anchor=\"middle\">%3 m²</text>\n")
                   .arg(sx(c.x()), 0, 'f', 1).arg(sz(c.y()) + 12, 0, 'f', 1).arg(n.area, 0, 'f', 1);
    }
    svg += QStringLiteral("<text x=\"20\" y=\"%1\" fill=\"#71717a\" font-family=\"sans-serif\" font-size=\"9\">Generated by LazyCoder Studio · %2 m² · %3 rooms</text>\n")
               .arg(height - 12, 0, 'f', 0).arg(stats().floorArea, 0, 'f', 1).arg(stats().rooms);
    svg += QStringLiteral("</svg>\n");
    return svg;
}

} // namespace lazycoder::pascal
