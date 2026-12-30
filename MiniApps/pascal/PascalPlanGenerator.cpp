#include "PascalPlanGenerator.h"

#include <QHash>
#include <QSizeF>
#include <functional>
#include <utility>
#include <QPointF>
#include <QRegularExpression>
#include <QSet>
#include <QtMath>
#include <algorithm>
#include <cmath>

namespace lazycoder::pascal {

namespace {

QString lowerPrompt(const QString& prompt) { return prompt.trimmed().toLower(); }

QString detectTemplateExplicit(const QString& prompt)
{
    const QString l = lowerPrompt(prompt);
    if (QRegularExpression(QStringLiteral("\\b(cafe|café|coffee\\s*shop|coffeehouse|bakery|bistro|restaurant)\\b")).match(l).hasMatch())
        return QStringLiteral("cafe");
    if (QRegularExpression(QStringLiteral("\\b(clinic|medical|dental|doctor|hospital|health\\s*centre|health\\s*center)\\b")).match(l).hasMatch())
        return QStringLiteral("clinic");
    if (QRegularExpression(QStringLiteral("\\b(school|classroom|academy|kindergarten|university|college)\\b")).match(l).hasMatch())
        return QStringLiteral("school");
    if (QRegularExpression(QStringLiteral("\\b(retail|boutique|shop|store|showroom)\\b")).match(l).hasMatch())
        return QStringLiteral("retail");
    if (QRegularExpression(QStringLiteral("\\b(villa|mansion|estate)\\b")).match(l).hasMatch())
        return QStringLiteral("villa");
    if (QRegularExpression(QStringLiteral("\\b(apartment|flat|condo|penthouse)\\b")).match(l).hasMatch())
        return QStringLiteral("apartment");
    if (QRegularExpression(QStringLiteral("\\b(office|workplace|co-?working|coworking|workspace)\\b")).match(l).hasMatch())
        return QStringLiteral("office");
    if (QRegularExpression(QStringLiteral("\\b(studio|gallery|atelier)\\b")).match(l).hasMatch())
        return QStringLiteral("studio");
    if (QRegularExpression(QStringLiteral("\\b(house|home|cottage|cabin|residence|duplex|townhouse|bungalow)\\b")).match(l).hasMatch())
        return QStringLiteral("house");
    return QString();
}

QString detectStyle(const QString& prompt)
{
    const QString l = lowerPrompt(prompt);
    if (l.contains(QStringLiteral("industrial"))) return QStringLiteral("industrial");
    if (l.contains(QStringLiteral("mediterranean")) || l.contains(QStringLiteral("spanish"))
        || l.contains(QStringLiteral("italian")))
        return QStringLiteral("mediterranean");
    if (l.contains(QStringLiteral("scandinavian")) || l.contains(QStringLiteral("nordic")))
        return QStringLiteral("scandinavian");
    if (l.contains(QStringLiteral("luxury")) || l.contains(QStringLiteral("luxurious"))
        || l.contains(QStringLiteral("premium")))
        return QStringLiteral("luxury");
    if (l.contains(QStringLiteral("japandi")) || l.contains(QStringLiteral("zen")))
        return QStringLiteral("japandi");
    if (l.contains(QStringLiteral("traditional")) || l.contains(QStringLiteral("classic"))
        || l.contains(QStringLiteral("rustic")))
        return QStringLiteral("traditional");
    if (l.contains(QStringLiteral("contemporary"))) return QStringLiteral("contemporary");
    return QStringLiteral("modern");
}

QString styleTitle(const QString& style)
{
    if (style == QStringLiteral("modern")) return QStringLiteral("Modern");
    if (style == QStringLiteral("industrial")) return QStringLiteral("Industrial");
    if (style == QStringLiteral("mediterranean")) return QStringLiteral("Mediterranean");
    if (style == QStringLiteral("scandinavian")) return QStringLiteral("Scandinavian");
    if (style == QStringLiteral("luxury")) return QStringLiteral("Luxury");
    if (style == QStringLiteral("japandi")) return QStringLiteral("Japandi");
    if (style == QStringLiteral("traditional")) return QStringLiteral("Traditional");
    if (style == QStringLiteral("contemporary")) return QStringLiteral("Contemporary");
    return QStringLiteral("Modern");
}

struct Palette {
    QString wall;
    QString floor;
    QString roof;
    QString roofType;
};

Palette paletteForStyle(const QString& style)
{
    if (style == QStringLiteral("industrial"))
        return {QStringLiteral("concrete"), QStringLiteral("concrete"), QStringLiteral("roof_slate"), QStringLiteral("gable")};
    if (style == QStringLiteral("mediterranean"))
        return {QStringLiteral("warm_beige"), QStringLiteral("terracotta"), QStringLiteral("roof_tile"), QStringLiteral("hip")};
    if (style == QStringLiteral("scandinavian"))
        return {QStringLiteral("plaster_white"), QStringLiteral("oak_wood"), QStringLiteral("roof_slate"), QStringLiteral("gable")};
    if (style == QStringLiteral("luxury"))
        return {QStringLiteral("warm_beige"), QStringLiteral("marble"), QStringLiteral("roof_slate"), QStringLiteral("hip")};
    if (style == QStringLiteral("japandi"))
        return {QStringLiteral("warm_beige"), QStringLiteral("oak_wood"), QStringLiteral("roof_slate"), QStringLiteral("gable")};
    if (style == QStringLiteral("traditional"))
        return {QStringLiteral("warm_beige"), QStringLiteral("oak_wood"), QStringLiteral("roof_tile"), QStringLiteral("gable")};
    if (style == QStringLiteral("contemporary"))
        return {QStringLiteral("plaster_white"), QStringLiteral("oak_wood"), QStringLiteral("roof_slate"), QStringLiteral("flat")};
    return {QStringLiteral("plaster_white"), QStringLiteral("oak_wood"), QStringLiteral("roof_slate"), QStringLiteral("gable")};
}

bool wantsUpperStorey(const QString& type, const QString& prompt)
{
    const QString l = lowerPrompt(prompt);
    if (QRegularExpression(QStringLiteral("\\b(single[- ]storey|single[- ]story|one[- ]storey|one[- ]story|one[- ]floor|single[- ]floor|bungalow)\\b")).match(l).hasMatch())
        return false;
    if (QRegularExpression(QStringLiteral("\\b(two[- ]storey|two[- ]story|2[- ]storey|2[- ]story|two[- ]floor|two[- ]floors|2[- ]floor|double[- ]storey|duplex|multi[- ]storey|multi[- ]story|upstairs|second[- ]floor|first[- ]floor|upper[- ]floor|another[- ]floor|another[- ]storey|extra[- ]floor)\\b")).match(l).hasMatch())
        return true;
    return type == QStringLiteral("villa");
}

QVector<PascalCatalogItem> buildCatalog()
{
    return {
        {QStringLiteral("sofa"), QStringLiteral("Sofa"), QStringLiteral("Seating"), 2.2, 0.9, 0.85, QStringLiteral("fabric_grey")},
        {QStringLiteral("armchair"), QStringLiteral("Armchair"), QStringLiteral("Seating"), 0.9, 0.9, 0.85, QStringLiteral("fabric_cream")},
        {QStringLiteral("lounge_chair"), QStringLiteral("Lounge chair"), QStringLiteral("Seating"), 0.8, 0.8, 0.8, QStringLiteral("fabric_grey")},
        {QStringLiteral("dining_chair"), QStringLiteral("Dining chair"), QStringLiteral("Seating"), 0.48, 0.48, 0.9, QStringLiteral("fabric_cream")},
        {QStringLiteral("office_chair"), QStringLiteral("Office chair"), QStringLiteral("Seating"), 0.6, 0.6, 1.0, QStringLiteral("metal_black")},
        {QStringLiteral("conference_chair"), QStringLiteral("Conference chair"), QStringLiteral("Seating"), 0.56, 0.56, 0.95, QStringLiteral("metal_black")},
        {QStringLiteral("cafe_chair"), QStringLiteral("Cafe chair"), QStringLiteral("Seating"), 0.46, 0.46, 0.85, QStringLiteral("metal_black")},
        {QStringLiteral("waiting_chair"), QStringLiteral("Waiting chair"), QStringLiteral("Seating"), 0.6, 0.6, 0.85, QStringLiteral("fabric_grey")},
        {QStringLiteral("stool"), QStringLiteral("Bar stool"), QStringLiteral("Seating"), 0.4, 0.4, 0.75, QStringLiteral("oak_wood")},
        {QStringLiteral("bench"), QStringLiteral("Bench"), QStringLiteral("Seating"), 1.5, 0.5, 0.45, QStringLiteral("oak_wood")},
        {QStringLiteral("bean_bag"), QStringLiteral("Bean bag"), QStringLiteral("Seating"), 0.8, 0.8, 0.7, QStringLiteral("fabric_cream")},
        {QStringLiteral("coffee_table"), QStringLiteral("Coffee table"), QStringLiteral("Tables"), 1.2, 0.6, 0.4, QStringLiteral("oak_wood")},
        {QStringLiteral("dining_table"), QStringLiteral("Dining table"), QStringLiteral("Tables"), 1.8, 0.9, 0.75, QStringLiteral("oak_wood")},
        {QStringLiteral("side_table"), QStringLiteral("Side table"), QStringLiteral("Tables"), 0.45, 0.45, 0.55, QStringLiteral("walnut")},
        {QStringLiteral("meeting_table"), QStringLiteral("Meeting table"), QStringLiteral("Tables"), 2.6, 1.2, 0.75, QStringLiteral("walnut")},
        {QStringLiteral("conference_table"), QStringLiteral("Conference table"), QStringLiteral("Tables"), 3.2, 1.4, 0.75, QStringLiteral("walnut")},
        {QStringLiteral("cafe_table"), QStringLiteral("Cafe table"), QStringLiteral("Tables"), 0.8, 0.8, 0.75, QStringLiteral("oak_wood")},
        {QStringLiteral("desk"), QStringLiteral("Desk"), QStringLiteral("Tables"), 1.4, 0.7, 0.75, QStringLiteral("oak_wood")},
        {QStringLiteral("student_desk"), QStringLiteral("Student desk"), QStringLiteral("Tables"), 0.7, 0.5, 0.75, QStringLiteral("oak_wood")},
        {QStringLiteral("lab_bench"), QStringLiteral("Lab bench"), QStringLiteral("Tables"), 2.4, 0.8, 0.9, QStringLiteral("marble")},
        {QStringLiteral("reception_desk"), QStringLiteral("Reception desk"), QStringLiteral("Tables"), 2.4, 0.8, 1.1, QStringLiteral("oak_wood")},
        {QStringLiteral("bed_double"), QStringLiteral("Double bed"), QStringLiteral("Beds"), 1.8, 2.1, 0.55, QStringLiteral("fabric_cream")},
        {QStringLiteral("bed_single"), QStringLiteral("Single bed"), QStringLiteral("Beds"), 1.0, 2.1, 0.55, QStringLiteral("fabric_cream")},
        {QStringLiteral("bunk_bed"), QStringLiteral("Bunk bed"), QStringLiteral("Beds"), 1.0, 2.1, 1.7, QStringLiteral("oak_wood")},
        {QStringLiteral("exam_bed"), QStringLiteral("Exam bed"), QStringLiteral("Beds"), 0.8, 2.0, 0.7, QStringLiteral("fabric_cream")},
        {QStringLiteral("crib"), QStringLiteral("Crib"), QStringLiteral("Beds"), 0.7, 1.3, 0.9, QStringLiteral("oak_wood")},
        {QStringLiteral("wardrobe"), QStringLiteral("Wardrobe"), QStringLiteral("Storage"), 1.8, 0.6, 2.2, QStringLiteral("walnut")},
        {QStringLiteral("nightstand"), QStringLiteral("Nightstand"), QStringLiteral("Storage"), 0.5, 0.4, 0.5, QStringLiteral("oak_wood")},
        {QStringLiteral("bookshelf"), QStringLiteral("Bookshelf"), QStringLiteral("Storage"), 1.2, 0.35, 2.0, QStringLiteral("walnut")},
        {QStringLiteral("cabinet"), QStringLiteral("Cabinet"), QStringLiteral("Storage"), 1.2, 0.45, 1.8, QStringLiteral("plaster_white")},
        {QStringLiteral("display_shelf"), QStringLiteral("Display shelf"), QStringLiteral("Storage"), 1.8, 0.4, 1.8, QStringLiteral("oak_wood")},
        {QStringLiteral("clothing_rack"), QStringLiteral("Clothing rack"), QStringLiteral("Storage"), 1.4, 0.5, 1.6, QStringLiteral("metal_black")},
        {QStringLiteral("locker"), QStringLiteral("Locker"), QStringLiteral("Storage"), 0.5, 0.5, 1.8, QStringLiteral("concrete")},
        {QStringLiteral("sideboard"), QStringLiteral("Sideboard"), QStringLiteral("Storage"), 1.8, 0.45, 0.8, QStringLiteral("walnut")},
        {QStringLiteral("tv_unit"), QStringLiteral("TV unit"), QStringLiteral("Storage"), 1.8, 0.4, 0.5, QStringLiteral("walnut")},
        {QStringLiteral("filing_cabinet"), QStringLiteral("Filing cabinet"), QStringLiteral("Storage"), 0.5, 0.5, 1.3, QStringLiteral("metal_black")},
        {QStringLiteral("safe"), QStringLiteral("Safe"), QStringLiteral("Storage"), 0.5, 0.5, 0.6, QStringLiteral("metal_black")},
        {QStringLiteral("counter"), QStringLiteral("Kitchen counter"), QStringLiteral("Kitchen"), 2.4, 0.65, 0.9, QStringLiteral("marble")},
        {QStringLiteral("island"), QStringLiteral("Kitchen island"), QStringLiteral("Kitchen"), 1.8, 0.9, 0.9, QStringLiteral("marble")},
        {QStringLiteral("fridge"), QStringLiteral("Refrigerator"), QStringLiteral("Kitchen"), 0.75, 0.7, 1.9, QStringLiteral("stainless")},
        {QStringLiteral("stove"), QStringLiteral("Stove"), QStringLiteral("Kitchen"), 0.75, 0.65, 0.9, QStringLiteral("metal_black")},
        {QStringLiteral("sink_unit"), QStringLiteral("Kitchen sink"), QStringLiteral("Kitchen"), 1.0, 0.6, 0.9, QStringLiteral("stainless")},
        {QStringLiteral("espresso_machine"), QStringLiteral("Espresso machine"), QStringLiteral("Kitchen"), 0.6, 0.5, 0.55, QStringLiteral("stainless")},
        {QStringLiteral("bar_counter"), QStringLiteral("Bar counter"), QStringLiteral("Kitchen"), 3.0, 0.7, 1.1, QStringLiteral("walnut")},
        {QStringLiteral("dishwasher"), QStringLiteral("Dishwasher"), QStringLiteral("Kitchen"), 0.6, 0.6, 0.85, QStringLiteral("stainless")},
        {QStringLiteral("bathtub"), QStringLiteral("Bathtub"), QStringLiteral("Bath"), 1.7, 0.8, 0.6, QStringLiteral("marble")},
        {QStringLiteral("shower"), QStringLiteral("Shower"), QStringLiteral("Bath"), 1.0, 1.0, 2.0, QStringLiteral("glass")},
        {QStringLiteral("toilet"), QStringLiteral("Toilet"), QStringLiteral("Bath"), 0.45, 0.7, 0.8, QStringLiteral("plaster_white")},
        {QStringLiteral("sink"), QStringLiteral("Wash basin"), QStringLiteral("Bath"), 0.6, 0.45, 0.85, QStringLiteral("marble")},
        {QStringLiteral("towel_radiator"), QStringLiteral("Towel radiator"), QStringLiteral("Bath"), 0.5, 0.12, 1.2, QStringLiteral("stainless")},
        {QStringLiteral("printer"), QStringLiteral("Printer"), QStringLiteral("Office"), 0.6, 0.5, 0.4, QStringLiteral("plaster_white")},
        {QStringLiteral("whiteboard"), QStringLiteral("Whiteboard"), QStringLiteral("Office"), 1.8, 0.08, 1.2, QStringLiteral("plaster_white")},
        {QStringLiteral("floor_lamp"), QStringLiteral("Floor lamp"), QStringLiteral("Lighting"), 0.4, 0.4, 1.6, QStringLiteral("metal_black")},
        {QStringLiteral("table_lamp"), QStringLiteral("Table lamp"), QStringLiteral("Lighting"), 0.3, 0.3, 0.5, QStringLiteral("fabric_cream")},
        {QStringLiteral("pendant"), QStringLiteral("Pendant light"), QStringLiteral("Lighting"), 0.4, 0.4, 0.5, QStringLiteral("metal_black")},
        {QStringLiteral("rug"), QStringLiteral("Rug"), QStringLiteral("Decor"), 2.4, 1.6, 0.03, QStringLiteral("fabric_cream")},
        {QStringLiteral("plant"), QStringLiteral("Indoor plant"), QStringLiteral("Decor"), 0.5, 0.5, 1.2, QStringLiteral("sage_green")},
        {QStringLiteral("planter"), QStringLiteral("Planter"), QStringLiteral("Decor"), 0.7, 0.7, 0.8, QStringLiteral("terracotta")},
        {QStringLiteral("mirror"), QStringLiteral("Mirror"), QStringLiteral("Decor"), 0.8, 0.08, 1.4, QStringLiteral("glass")},
        {QStringLiteral("art_frame"), QStringLiteral("Art frame"), QStringLiteral("Decor"), 1.0, 0.06, 0.8, QStringLiteral("walnut")},
        {QStringLiteral("fireplace"), QStringLiteral("Fireplace"), QStringLiteral("Decor"), 1.6, 0.5, 1.2, QStringLiteral("brick")},
        {QStringLiteral("tv"), QStringLiteral("Television"), QStringLiteral("Decor"), 1.3, 0.08, 0.75, QStringLiteral("charcoal")},
        {QStringLiteral("car"), QStringLiteral("Car"), QStringLiteral("Outdoor"), 4.3, 1.9, 1.5, QStringLiteral("metal_black")},
        {QStringLiteral("bbq_grill"), QStringLiteral("BBQ grill"), QStringLiteral("Outdoor"), 1.2, 0.6, 1.0, QStringLiteral("metal_black")},
        {QStringLiteral("sun_lounger"), QStringLiteral("Sun lounger"), QStringLiteral("Outdoor"), 1.9, 0.7, 0.35, QStringLiteral("fabric_cream")},
        {QStringLiteral("patio_umbrella"), QStringLiteral("Patio umbrella"), QStringLiteral("Outdoor"), 2.2, 2.2, 2.4, QStringLiteral("fabric_cream")},
        {QStringLiteral("bike"), QStringLiteral("Bicycle"), QStringLiteral("Outdoor"), 1.7, 0.4, 1.0, QStringLiteral("metal_black")},
        {QStringLiteral("mannequin"), QStringLiteral("Mannequin"), QStringLiteral("Outdoor"), 0.5, 0.5, 1.8, QStringLiteral("plaster_white")},
        {QStringLiteral("mailbox"), QStringLiteral("Mailbox"), QStringLiteral("Outdoor"), 0.4, 0.4, 1.1, QStringLiteral("charcoal")},
    };
}

QString canonicalEdgeKey(const QPointF& a, const QPointF& b)
{
    auto fmt = [](double v) { return QString::number(qRound(v * 100.0)); };
    const QString p1 = fmt(a.x()) + QLatin1Char(',') + fmt(a.y());
    const QString p2 = fmt(b.x()) + QLatin1Char(',') + fmt(b.y());
    return p1 <= p2 ? p1 + QLatin1Char('|') + p2 : p2 + QLatin1Char('|') + p1;
}

QString sceneNextId(const PascalSceneData& scene, const QString& prefix)
{
    int maxValue = 0;
    const QRegularExpression re(QStringLiteral("^%1-(\\d+)$").arg(QRegularExpression::escape(prefix)));
    for (const PascalNode& n : scene.nodes) {
        const QRegularExpressionMatch m = re.match(n.id);
        if (m.hasMatch()) maxValue = qMax(maxValue, m.captured(1).toInt());
    }
    return QStringLiteral("%1-%2").arg(prefix).arg(maxValue + 1);
}

QString addSceneNode(PascalSceneData& scene, PascalNode node)
{
    if (node.id.isEmpty()) node.id = sceneNextId(scene, pascalNodeTypeName(node.type));
    if (node.name.isEmpty()) node.name = pascalNodeTypeName(node.type);
    scene.nodes.append(node);
    return node.id;
}

QString addSceneWall(PascalSceneData& scene, const QString& levelId, const QPointF& a, const QPointF& b,
                     double thickness, const QString& material, const QString& wallType,
                     double height = 3.0, const QString& name = QString())
{
    PascalNode wall;
    wall.type = PascalNodeType::Wall;
    wall.levelId = levelId;
    wall.name = name.isEmpty() ? (wallType == QStringLiteral("exterior") ? QStringLiteral("Exterior wall") : QStringLiteral("Interior wall")) : name;
    wall.start = a;
    wall.end = b;
    wall.thickness = thickness;
    wall.height = height;
    wall.material = material;
    wall.wallType = wallType;
    wall.position = Vec3((a.x() + b.x()) / 2.0, 0.0, (a.y() + b.y()) / 2.0);
    return addSceneNode(scene, wall);
}

QString addSceneOpening(PascalSceneData& scene, const QString& levelId, PascalNodeType type, const QString& wallId,
                        const QPointF& position, double rotation, double width, double height,
                        double sill, const QString& material, const QString& name, bool exterior)
{
    PascalNode node;
    node.type = type;
    node.levelId = levelId;
    node.name = name;
    node.position = Vec3(position.x(), 0.0, position.y());
    node.rotation = rotation;
    node.width = width;
    node.depth = 0.14;
    node.height = height;
    node.sill = sill;
    node.material = material;
    node.wallType = exterior ? QStringLiteral("exterior") : QStringLiteral("interior");
    node.extra[QStringLiteral("wallId")] = wallId;
    return addSceneNode(scene, node);
}

struct SceneBuilder {
    PascalSceneData& scene;
    QString prompt;
    QString levelId;
    QString wallMat = QStringLiteral("plaster_white");
    QString floorMat = QStringLiteral("oak_wood");
    QString roofMat = QStringLiteral("roof_slate");
    QString roofType = QStringLiteral("gable");
    double wallHeight = 3.0;
    double wallThickness = 0.22;
    double interiorThickness = 0.14;

    QString addItem(const QString& type, double x, double z, double rotation = 0.0,
                    double baseY = 0.0, const QString& levelOverride = QString())
    {
        const PascalCatalogItem* item = pascalCatalogItem(type);
        PascalNode node;
        node.type = PascalNodeType::Furniture;
        node.levelId = levelOverride.isEmpty() ? levelId : levelOverride;
        node.name = item ? item->name : type;
        node.itemType = type;
        node.category = item ? item->category : QStringLiteral("Decor");
        node.position = Vec3(x, baseY, z);
        node.rotation = rotation;
        node.width = item ? item->width : 1.0;
        node.depth = item ? item->depth : 1.0;
        node.height = item ? item->height : 1.0;
        node.material = item ? item->material : QStringLiteral("oak_wood");
        return addSceneNode(scene, node);
    }
};

struct RoomSpec {
    QString type;
    QString name;
    double x = 0.0;
    double z = 0.0;
    double w = 3.0;
    double d = 3.0;
    QString floorMaterial;
};

struct TemplateLayout {
    double W = 14.0;
    double D = 10.0;
    double entryX = 7.0;
    double stairX = 1.0;
    double stairZ = 7.5;
    QVector<RoomSpec> rooms;
};

RoomSpec room(const QString& type, const QString& name, double x, double z, double w, double d,
              const QString& floorMaterial = QString())
{
    return {type, name, x, z, w, d, floorMaterial};
}

TemplateLayout houseLayout(bool upper, const QString& floor)
{
    TemplateLayout l;
    l.W = 14.0; l.D = 10.0; l.entryX = 3.0; l.stairX = 0.95; l.stairZ = 7.6;
    const QString wood = floor == QStringLiteral("terracotta") ? floor : QStringLiteral("oak_wood");
    if (!upper) {
        l.rooms = {
            room(QStringLiteral("master"), QStringLiteral("Master bedroom"), 0.0, 0.0, 4.5, 4.2, wood),
            room(QStringLiteral("bedroom"), QStringLiteral("Bedroom 2"), 4.5, 0.0, 4.0, 4.2, wood),
            room(QStringLiteral("bedroom"), QStringLiteral("Bedroom 3"), 8.5, 0.0, 3.0, 4.2, wood),
            room(QStringLiteral("bathroom"), QStringLiteral("Bathroom"), 11.5, 0.0, 2.5, 4.2, QStringLiteral("marble")),
            room(QStringLiteral("corridor"), QStringLiteral("Corridor"), 0.0, 4.2, 14.0, 1.2, wood),
            room(QStringLiteral("living"), QStringLiteral("Living room"), 0.0, 5.4, 6.0, 4.6, wood),
            room(QStringLiteral("kitchen"), QStringLiteral("Kitchen"), 6.0, 5.4, 3.5, 4.6, QStringLiteral("marble")),
            room(QStringLiteral("dining"), QStringLiteral("Dining"), 9.5, 5.4, 4.5, 4.6, wood),
        };
    } else {
        l.rooms = {
            room(QStringLiteral("master"), QStringLiteral("Master suite"), 0.0, 0.0, 4.5, 4.2, wood),
            room(QStringLiteral("bedroom"), QStringLiteral("Bedroom 5"), 4.5, 0.0, 4.0, 4.2, wood),
            room(QStringLiteral("bathroom"), QStringLiteral("Bathroom 2"), 8.5, 0.0, 2.5, 4.2, QStringLiteral("marble")),
            room(QStringLiteral("study"), QStringLiteral("Study"), 11.0, 0.0, 3.0, 4.2, wood),
            room(QStringLiteral("corridor"), QStringLiteral("Landing"), 0.0, 4.2, 14.0, 1.2, wood),
            room(QStringLiteral("family"), QStringLiteral("Family lounge"), 0.0, 5.4, 6.0, 4.6, wood),
            room(QStringLiteral("bedroom"), QStringLiteral("Bedroom 6"), 6.0, 5.4, 3.5, 4.6, wood),
            room(QStringLiteral("lounge"), QStringLiteral("Lounge"), 9.5, 5.4, 4.5, 4.6, wood),
        };
    }
    return l;
}

TemplateLayout apartmentLayout(bool upper, const QString& floor)
{
    TemplateLayout l;
    l.W = 10.5; l.D = 9.0; l.entryX = 2.5; l.stairX = 0.95; l.stairZ = 6.5;
    const QString wood = floor == QStringLiteral("terracotta") ? floor : QStringLiteral("oak_wood");
    if (!upper) {
        l.rooms = {
            room(QStringLiteral("master"), QStringLiteral("Master bedroom"), 0.0, 0.0, 4.5, 3.6, wood),
            room(QStringLiteral("bedroom"), QStringLiteral("Bedroom 2"), 4.5, 0.0, 3.0, 3.6, wood),
            room(QStringLiteral("bathroom"), QStringLiteral("Bathroom"), 7.5, 0.0, 3.0, 3.6, QStringLiteral("marble")),
            room(QStringLiteral("corridor"), QStringLiteral("Hallway"), 0.0, 3.6, 10.5, 1.2, wood),
            room(QStringLiteral("living"), QStringLiteral("Living / dining"), 0.0, 4.8, 6.5, 4.2, wood),
            room(QStringLiteral("kitchen"), QStringLiteral("Kitchen"), 6.5, 4.8, 4.0, 4.2, QStringLiteral("marble")),
        };
    } else {
        l.rooms = {
            room(QStringLiteral("master"), QStringLiteral("Master bedroom"), 0.0, 0.0, 4.5, 3.6, wood),
            room(QStringLiteral("bedroom"), QStringLiteral("Bedroom 3"), 4.5, 0.0, 3.0, 3.6, wood),
            room(QStringLiteral("bathroom"), QStringLiteral("Bathroom 2"), 7.5, 0.0, 3.0, 3.6, QStringLiteral("marble")),
            room(QStringLiteral("corridor"), QStringLiteral("Landing"), 0.0, 3.6, 10.5, 1.2, wood),
            room(QStringLiteral("family"), QStringLiteral("Family lounge"), 0.0, 4.8, 6.5, 4.2, wood),
            room(QStringLiteral("study"), QStringLiteral("Study"), 6.5, 4.8, 4.0, 4.2, wood),
        };
    }
    return l;
}

TemplateLayout officeLayout(bool upper, const QString& floor)
{
    TemplateLayout l;
    l.W = 18.0; l.D = 12.0; l.entryX = 15.75; l.stairX = 0.95; l.stairZ = 8.6;
    const QString wood = floor == QStringLiteral("terracotta") ? floor : QStringLiteral("oak_wood");
    if (!upper) {
        l.rooms = {
            room(QStringLiteral("meeting"), QStringLiteral("Meeting room A"), 0.0, 0.0, 4.5, 4.5, wood),
            room(QStringLiteral("meeting"), QStringLiteral("Meeting room B"), 4.5, 0.0, 4.5, 4.5, wood),
            room(QStringLiteral("office"), QStringLiteral("Manager office"), 9.0, 0.0, 4.0, 4.5, wood),
            room(QStringLiteral("office"), QStringLiteral("Focus room"), 13.0, 0.0, 2.5, 4.5, wood),
            room(QStringLiteral("storage"), QStringLiteral("Storage"), 15.5, 0.0, 2.5, 4.5, QStringLiteral("concrete")),
            room(QStringLiteral("corridor"), QStringLiteral("Corridor"), 0.0, 4.5, 18.0, 1.3, wood),
            room(QStringLiteral("workspace"), QStringLiteral("Open workspace"), 0.0, 5.8, 10.0, 6.2, wood),
            room(QStringLiteral("pantry"), QStringLiteral("Pantry"), 10.0, 5.8, 3.5, 6.2, QStringLiteral("marble")),
            room(QStringLiteral("reception"), QStringLiteral("Reception"), 13.5, 5.8, 4.5, 6.2, wood),
        };
    } else {
        l.rooms = {
            room(QStringLiteral("meeting"), QStringLiteral("Meeting room C"), 0.0, 0.0, 4.5, 4.5, wood),
            room(QStringLiteral("classroom"), QStringLiteral("Training room"), 4.5, 0.0, 4.5, 4.5, wood),
            room(QStringLiteral("office"), QStringLiteral("Director office"), 9.0, 0.0, 4.0, 4.5, wood),
            room(QStringLiteral("storage"), QStringLiteral("Server room"), 13.0, 0.0, 2.5, 4.5, QStringLiteral("concrete")),
            room(QStringLiteral("office"), QStringLiteral("Wellness room"), 15.5, 0.0, 2.5, 4.5, wood),
            room(QStringLiteral("corridor"), QStringLiteral("Corridor"), 0.0, 4.5, 18.0, 1.3, wood),
            room(QStringLiteral("workspace"), QStringLiteral("Open workspace"), 0.0, 5.8, 10.0, 6.2, wood),
            room(QStringLiteral("lounge"), QStringLiteral("Cafe lounge"), 10.0, 5.8, 3.5, 6.2, wood),
            room(QStringLiteral("library"), QStringLiteral("Library"), 13.5, 5.8, 4.5, 6.2, wood),
        };
    }
    return l;
}

TemplateLayout cafeLayout(const QString& floor)
{
    TemplateLayout l;
    l.W = 14.0; l.D = 10.0; l.entryX = 7.0; l.stairX = 1.0; l.stairZ = 7.0;
    const QString wood = floor == QStringLiteral("terracotta") ? floor : QStringLiteral("oak_wood");
    l.rooms = {
        room(QStringLiteral("bar"), QStringLiteral("Bar"), 0.0, 0.0, 4.5, 4.0, QStringLiteral("concrete")),
        room(QStringLiteral("kitchen"), QStringLiteral("Kitchen"), 4.5, 0.0, 4.5, 4.0, QStringLiteral("concrete")),
        room(QStringLiteral("storage"), QStringLiteral("Storage"), 9.0, 0.0, 2.0, 4.0, QStringLiteral("concrete")),
        room(QStringLiteral("restroom"), QStringLiteral("Restrooms"), 11.0, 0.0, 3.0, 4.0, QStringLiteral("marble")),
        room(QStringLiteral("dining_cafe"), QStringLiteral("Dining area"), 0.0, 4.0, 14.0, 6.0, wood),
    };
    return l;
}

TemplateLayout clinicLayout(const QString& floor)
{
    TemplateLayout l;
    l.W = 16.0; l.D = 11.0; l.entryX = 8.25; l.stairX = 1.0; l.stairZ = 7.5;
    const QString wood = floor == QStringLiteral("terracotta") ? floor : QStringLiteral("oak_wood");
    l.rooms = {
        room(QStringLiteral("clinic"), QStringLiteral("Consult room 1"), 0.0, 0.0, 4.0, 4.5, wood),
        room(QStringLiteral("clinic"), QStringLiteral("Consult room 2"), 4.0, 0.0, 4.0, 4.5, wood),
        room(QStringLiteral("clinic"), QStringLiteral("Consult room 3"), 8.0, 0.0, 4.0, 4.5, wood),
        room(QStringLiteral("clinic"), QStringLiteral("Treatment room"), 12.0, 0.0, 4.0, 4.5, QStringLiteral("marble")),
        room(QStringLiteral("corridor"), QStringLiteral("Corridor"), 0.0, 4.5, 16.0, 1.2, QStringLiteral("concrete")),
        room(QStringLiteral("waiting"), QStringLiteral("Waiting area"), 0.0, 5.7, 6.0, 5.3, wood),
        room(QStringLiteral("reception"), QStringLiteral("Reception"), 6.0, 5.7, 4.5, 5.3, wood),
        room(QStringLiteral("retail"), QStringLiteral("Pharmacy"), 10.5, 5.7, 5.5, 5.3, QStringLiteral("marble")),
    };
    return l;
}

TemplateLayout schoolLayout(const QString& floor)
{
    TemplateLayout l;
    l.W = 20.0; l.D = 12.0; l.entryX = 1.5; l.stairX = 1.0; l.stairZ = 8.0;
    const QString wood = floor == QStringLiteral("terracotta") ? floor : QStringLiteral("oak_wood");
    l.rooms = {
        room(QStringLiteral("classroom"), QStringLiteral("Classroom 1"), 0.0, 0.0, 5.5, 5.0, wood),
        room(QStringLiteral("classroom"), QStringLiteral("Classroom 2"), 5.5, 0.0, 5.5, 5.0, wood),
        room(QStringLiteral("classroom"), QStringLiteral("Classroom 3"), 11.0, 0.0, 5.5, 5.0, wood),
        room(QStringLiteral("staff"), QStringLiteral("Staff room"), 16.5, 0.0, 3.5, 5.0, wood),
        room(QStringLiteral("corridor"), QStringLiteral("Corridor"), 0.0, 5.0, 20.0, 1.3, QStringLiteral("concrete")),
        room(QStringLiteral("foyer"), QStringLiteral("Entrance hall"), 0.0, 6.3, 3.0, 5.7, QStringLiteral("concrete")),
        room(QStringLiteral("library"), QStringLiteral("Library"), 3.0, 6.3, 5.5, 5.7, wood),
        room(QStringLiteral("lab"), QStringLiteral("Science lab"), 8.5, 6.3, 5.5, 5.7, QStringLiteral("marble")),
        room(QStringLiteral("cafeteria"), QStringLiteral("Cafeteria"), 14.0, 6.3, 3.5, 5.7, wood),
        room(QStringLiteral("admin"), QStringLiteral("Admin office"), 17.5, 6.3, 2.5, 5.7, wood),
    };
    return l;
}

TemplateLayout retailLayout(const QString& floor)
{
    TemplateLayout l;
    l.W = 14.0; l.D = 10.0; l.entryX = 7.0; l.stairX = 1.0; l.stairZ = 7.0;
    const QString wood = floor == QStringLiteral("terracotta") ? floor : QStringLiteral("oak_wood");
    l.rooms = {
        room(QStringLiteral("storage"), QStringLiteral("Stockroom"), 0.0, 0.0, 5.0, 3.0, QStringLiteral("concrete")),
        room(QStringLiteral("office"), QStringLiteral("Office"), 5.0, 0.0, 4.0, 3.0, wood),
        room(QStringLiteral("storage"), QStringLiteral("Fitting rooms"), 9.0, 0.0, 2.0, 3.0, wood),
        room(QStringLiteral("restroom"), QStringLiteral("Restrooms"), 11.0, 0.0, 3.0, 3.0, QStringLiteral("marble")),
        room(QStringLiteral("retail"), QStringLiteral("Retail floor"), 0.0, 3.0, 14.0, 7.0, wood),
    };
    return l;
}

TemplateLayout studioLayout(const QString& floor)
{
    TemplateLayout l;
    l.W = 12.0; l.D = 9.0; l.entryX = 4.0; l.stairX = 1.0; l.stairZ = 6.5;
    const QString wood = floor == QStringLiteral("terracotta") ? floor : QStringLiteral("oak_wood");
    l.rooms = {
        room(QStringLiteral("studio"), QStringLiteral("Open studio"), 0.0, 0.0, 8.0, 9.0, wood),
        room(QStringLiteral("meeting"), QStringLiteral("Meeting room"), 8.0, 0.0, 4.0, 4.0, wood),
        room(QStringLiteral("kitchenette"), QStringLiteral("Kitchenette"), 8.0, 4.0, 4.0, 2.5, QStringLiteral("marble")),
        room(QStringLiteral("bathroom"), QStringLiteral("Bathroom"), 8.0, 6.5, 4.0, 2.5, QStringLiteral("marble")),
    };
    return l;
}

TemplateLayout villaLayout(bool upper, const QString& floor)
{
    TemplateLayout l;
    l.W = 18.0; l.D = 12.0; l.entryX = 3.0; l.stairX = 0.95; l.stairZ = 8.6;
    const QString wood = floor == QStringLiteral("terracotta") ? floor : QStringLiteral("oak_wood");
    if (!upper) {
        l.rooms = {
            room(QStringLiteral("master"), QStringLiteral("Master suite"), 0.0, 0.0, 5.0, 5.0, wood),
            room(QStringLiteral("bedroom"), QStringLiteral("Bedroom 2"), 5.0, 0.0, 4.0, 5.0, wood),
            room(QStringLiteral("bedroom"), QStringLiteral("Bedroom 3"), 9.0, 0.0, 4.0, 5.0, wood),
            room(QStringLiteral("bathroom"), QStringLiteral("Bathroom"), 13.0, 0.0, 2.5, 5.0, QStringLiteral("marble")),
            room(QStringLiteral("storage"), QStringLiteral("Dressing room"), 15.5, 0.0, 2.5, 5.0, wood),
            room(QStringLiteral("corridor"), QStringLiteral("Gallery corridor"), 0.0, 5.0, 18.0, 1.4, wood),
            room(QStringLiteral("living"), QStringLiteral("Living room"), 0.0, 6.4, 7.0, 5.6, wood),
            room(QStringLiteral("dining"), QStringLiteral("Dining"), 7.0, 6.4, 4.5, 5.6, wood),
            room(QStringLiteral("kitchen"), QStringLiteral("Kitchen"), 11.5, 6.4, 3.5, 5.6, QStringLiteral("marble")),
            room(QStringLiteral("bedroom"), QStringLiteral("Guest room"), 15.0, 6.4, 3.0, 5.6, wood),
        };
    } else {
        l.rooms = {
            room(QStringLiteral("master"), QStringLiteral("Master suite 2"), 0.0, 0.0, 5.0, 5.0, wood),
            room(QStringLiteral("bedroom"), QStringLiteral("Bedroom 4"), 5.0, 0.0, 4.0, 5.0, wood),
            room(QStringLiteral("bedroom"), QStringLiteral("Bedroom 5"), 9.0, 0.0, 4.0, 5.0, wood),
            room(QStringLiteral("bathroom"), QStringLiteral("Bathroom 2"), 13.0, 0.0, 2.5, 5.0, QStringLiteral("marble")),
            room(QStringLiteral("study"), QStringLiteral("Study"), 15.5, 0.0, 2.5, 5.0, wood),
            room(QStringLiteral("corridor"), QStringLiteral("Landing"), 0.0, 5.0, 18.0, 1.4, wood),
            room(QStringLiteral("family"), QStringLiteral("Family lounge"), 0.0, 6.4, 7.0, 5.6, wood),
            room(QStringLiteral("lounge"), QStringLiteral("Home cinema"), 7.0, 6.4, 4.5, 5.6, wood),
            room(QStringLiteral("bedroom"), QStringLiteral("Guest suite"), 11.5, 6.4, 3.5, 5.6, wood),
            room(QStringLiteral("bathroom"), QStringLiteral("Bathroom 3"), 15.0, 6.4, 3.0, 5.6, QStringLiteral("marble")),
        };
    }
    return l;
}

TemplateLayout layoutFor(const QString& type, bool upper, const QString& floor)
{
    if (type == QStringLiteral("apartment")) return apartmentLayout(upper, floor);
    if (type == QStringLiteral("office")) return officeLayout(upper, floor);
    if (type == QStringLiteral("cafe")) return cafeLayout(floor);
    if (type == QStringLiteral("clinic")) return clinicLayout(floor);
    if (type == QStringLiteral("school")) return schoolLayout(floor);
    if (type == QStringLiteral("retail")) return retailLayout(floor);
    if (type == QStringLiteral("studio")) return studioLayout(floor);
    if (type == QStringLiteral("villa")) return villaLayout(upper, floor);
    return houseLayout(upper, floor);
}

} // namespace

QVector<PascalCatalogItem> pascalCatalog()
{
    static const QVector<PascalCatalogItem> items = buildCatalog();
    return items;
}

const PascalCatalogItem* pascalCatalogItem(const QString& id)
{
    static const QVector<PascalCatalogItem> items = buildCatalog();
    for (const PascalCatalogItem& item : items)
        if (item.id == id) return &item;
    return nullptr;
}

QStringList pascalCatalogCategories()
{
    static const QStringList categories{
        QStringLiteral("All"), QStringLiteral("Seating"), QStringLiteral("Tables"), QStringLiteral("Beds"),
        QStringLiteral("Storage"), QStringLiteral("Kitchen"), QStringLiteral("Bath"), QStringLiteral("Office"),
        QStringLiteral("Lighting"), QStringLiteral("Decor"), QStringLiteral("Outdoor")};
    return categories;
}

QStringList pascalBuildingTemplates()
{
    return {QStringLiteral("house"), QStringLiteral("apartment"), QStringLiteral("villa"), QStringLiteral("office"),
            QStringLiteral("cafe"), QStringLiteral("clinic"), QStringLiteral("school"), QStringLiteral("retail"),
            QStringLiteral("studio")};
}

QString pascalTemplateLabel(const QString& id)
{
    if (id == QStringLiteral("house")) return QStringLiteral("Family house");
    if (id == QStringLiteral("apartment")) return QStringLiteral("City apartment");
    if (id == QStringLiteral("villa")) return QStringLiteral("Luxury villa");
    if (id == QStringLiteral("office")) return QStringLiteral("Modern office");
    if (id == QStringLiteral("cafe")) return QStringLiteral("Boutique cafe");
    if (id == QStringLiteral("clinic")) return QStringLiteral("Medical clinic");
    if (id == QStringLiteral("school")) return QStringLiteral("School");
    if (id == QStringLiteral("retail")) return QStringLiteral("Retail store");
    if (id == QStringLiteral("studio")) return QStringLiteral("Creative studio");
    return id;
}

PascalIntentResult detectPascalIntent(const QString& prompt)
{
    PascalIntentResult result;
    const QString l = lowerPrompt(prompt);
    if (l.isEmpty()) return result;

    const QString explicitPattern = QStringLiteral(
        "\\b(pascal(?:\\s+editor)?|lazycoder\\s+studio|lazy\\s*coder\\s+studio|3d\\s+(?:editor|architecture|building\\s+editor)|"
        "floor\\s*plan\\s+editor|bim\\s+editor|architecture\\s+studio|3d\\s+design\\s+studio)\\b");
    if (QRegularExpression(explicitPattern).match(l).hasMatch()) {
        result.matched = true;
        result.category = QStringLiteral("studio");
        result.reason = QStringLiteral("Explicit LazyCoder Studio / Pascal command");
        result.confidence = 0.99;
        result.suggestedTemplate = detectTemplateExplicit(l);
        if (result.suggestedTemplate.isEmpty()) result.suggestedTemplate = QStringLiteral("house");
        return result;
    }

    const bool hasPhysicalBuildingWord = QRegularExpression(QStringLiteral(
        "\\b(house|home|villa|apartment|flat|condo|penthouse|cafe|café|restaurant|coffee\\s*shop|bakery|bistro|clinic|medical|dental|school|classroom|retail|boutique|showroom|shop|store|studio|gallery|building|floor\\s*plan|floorplan|blueprint|bedroom|kitchen|living\\s+room|bathroom|garage|garden|patio|terrace|pool|roof|wall|walls|interior|room\\s+layout|site\\s+plan|landscape|office|workspace|classroom|cabin|cottage|residence|duplex|townhouse|bungalow|master\\s*plan|masterplan|bim|aeco)\\b")).match(l).hasMatch();

    const bool softwareContext = QRegularExpression(QStringLiteral(
        "\\b(code|codebase|repo|repository|api|database|schema|software|backend|frontend|server|microservice|class|function|algorithm|sprint|ticket|bug|deploy|refactor|compiler|library|framework|react|typescript|python|java|sql|json|endpoint|service|microsoft\\s+office|powerpoint|excel\\s+sheet)\\b")).match(l).hasMatch();

    const bool strongArchitectureNoun = QRegularExpression(QStringLiteral(
        "\\b(floor\\s*plans?|floorplans?|blueprints?|architectural|architecture|building\\s+(?:design|plan|layout|model)|"
        "3d\\s+(?:model|scene|building|house|design|render|visuali[sz]ation)|interior\\s+design|space\\s+planning|"
        "site\\s+plan|master\\s*plan|masterplan|bim|aeco|room\\s+layout|garden\\s+design|landscape\\s+design|"
        "house\\s+plans?|home\\s+plans?|floor\\s+plan\\s+design)\\b")).match(l).hasMatch();

    const bool designVerb = QRegularExpression(QStringLiteral(
        "\\b(design|designing|plan|planning|create|creating|build|building|draw|drawing|layout|model|modeling|"
        "render|rendering|sketch|sketching|remodel|remodeling|renovate|renovating|furnish|furnishing|arrange|"
        "generate|generating|make|making|draft|drafting|visuali[sz]e|visuali[sz]ing|concept|blueprint)\\b")).match(l).hasMatch();

    if (hasPhysicalBuildingWord && softwareContext && !strongArchitectureNoun) {
        result.matched = false;
        return result;
    }

    if (strongArchitectureNoun && (designVerb || !softwareContext)) {
        result.matched = true;
        result.category = QStringLiteral("architecture");
        result.reason = QStringLiteral("Architectural planning / spatial design request");
        result.confidence = 0.92;
        result.suggestedTemplate = detectTemplateExplicit(l);
        if (result.suggestedTemplate.isEmpty()) result.suggestedTemplate = QStringLiteral("house");
        return result;
    }

    const bool designRequest = QRegularExpression(QStringLiteral(
        "\\b(design|plan|create|build|draw|layout|model|sketch|remodel|renovate|furnish|arrange|generate|make|draft)\\b.{0,100}"
        "\\b(house|home|villa|apartment|flat|condo|penthouse|cafe|café|restaurant|coffee\\s*shop|bakery|bistro|clinic|medical|dental|"
        "school|classroom|retail|boutique|showroom|shop|store|studio|gallery|building|room|rooms|bedroom|kitchen|living\\s+room|"
        "bathroom|garage|garden|patio|terrace|pool|roof|walls?|interior|landscape|spaces?|floor\\s*plan|floorplan|blueprint|office)\\b")).match(l).hasMatch();

    if (designRequest && !softwareContext) {
        result.matched = true;
        result.category = QStringLiteral("design");
        result.reason = QStringLiteral("Design / planning request for a physical space");
        result.confidence = 0.84;
        result.suggestedTemplate = detectTemplateExplicit(l);
        if (result.suggestedTemplate.isEmpty()) result.suggestedTemplate = QStringLiteral("house");
        return result;
    }

    if (hasPhysicalBuildingWord && !softwareContext && l.split(QRegularExpression(QStringLiteral("\\s+")), Qt::SkipEmptyParts).size() <= 5
        && QRegularExpression(QStringLiteral("\\b(house|villa|apartment|cafe|clinic|school|retail|studio|office|building|floor\\s*plan|floorplan|blueprint|interior)\\b")).match(l).hasMatch()) {
        result.matched = true;
        result.category = QStringLiteral("design");
        result.reason = QStringLiteral("Building / space subject");
        result.confidence = 0.68;
        result.suggestedTemplate = detectTemplateExplicit(l);
        if (result.suggestedTemplate.isEmpty()) result.suggestedTemplate = QStringLiteral("house");
        return result;
    }

    return result;
}


namespace {

void furnishRoom(SceneBuilder& b, const QString& levelId, const RoomSpec& r)
{
    const double x = r.x, z = r.z, w = r.w, d = r.d;
    const QString& type = r.type;
    auto put = [&](const QString& item, double px, double pz, double rot = 0.0, double baseY = 0.0) {
        return b.addItem(item, px, pz, rot, baseY, levelId);
    };
    auto clampX = [&](double px, double half) { return qBound(x + half + 0.05, px, x + w - half - 0.05); };
    auto clampZ = [&](double pz, double half) { return qBound(z + half + 0.05, pz, z + d - half - 0.05); };

    if (type == QStringLiteral("living") || type == QStringLiteral("family")) {
        const double lx = x + w * 0.42;
        put(QStringLiteral("rug"), clampX(lx, 1.2), clampZ(z + d * 0.58, 0.8));
        put(QStringLiteral("sofa"), clampX(lx, 1.1), clampZ(z + d * 0.82, 0.45), 0.0);
        put(QStringLiteral("coffee_table"), clampX(lx, 0.6), clampZ(z + d * 0.57, 0.3), 0.0);
        put(QStringLiteral("tv_unit"), clampX(lx, 0.9), z + 0.35, 0.0);
        put(QStringLiteral("tv"), clampX(lx, 0.65), z + 0.14, 0.0, 1.05);
        if (w >= 4.2) put(QStringLiteral("armchair"), clampX(x + w * 0.76, 0.45), clampZ(z + d * 0.62, 0.45), 220.0);
        put(QStringLiteral("floor_lamp"), clampX(x + w - 0.35, 0.2), clampZ(z + d - 0.35, 0.2));
        put(QStringLiteral("plant"), clampX(x + 0.4, 0.25), clampZ(z + 0.45, 0.25));
        if (w >= 5.5) put(QStringLiteral("bookshelf"), x + 0.35, clampZ(z + d * 0.42, 0.6), 90.0);
        if (type == QStringLiteral("family") && w >= 6.0) {
            put(QStringLiteral("bean_bag"), clampX(x + w - 0.8, 0.4), clampZ(z + d - 0.8, 0.4));
            put(QStringLiteral("side_table"), clampX(x + w - 0.4, 0.25), clampZ(z + d - 0.4, 0.25));
        }
    } else if (type == QStringLiteral("kitchen")) {
        put(QStringLiteral("counter"), x + 1.3, z + 0.38, 0.0);
        put(QStringLiteral("stove"), x + 1.3, z + 0.34, 0.0);
        put(QStringLiteral("sink_unit"), qMin(x + 2.2, x + w - 0.7), z + 0.35, 0.0);
        if (w >= 3.0) put(QStringLiteral("fridge"), x + w - 0.52, z + 0.5, 0.0);
        if (w >= 3.2) put(QStringLiteral("dishwasher"), x + w - 0.5, z + 1.35, 0.0);
        if (w >= 3.2 && d >= 3.8) put(QStringLiteral("island"), clampX(x + w * 0.48, 0.9), clampZ(z + d * 0.64, 0.45));
        if (w >= 4.0 && d >= 4.2) {
            put(QStringLiteral("dining_table"), x + w * 0.5, z + d * 0.82, 0.0);
            put(QStringLiteral("dining_chair"), x + w * 0.5 - 0.6, z + d * 0.82 - 0.72, 0.0);
            put(QStringLiteral("dining_chair"), x + w * 0.5 + 0.6, z + d * 0.82 - 0.72, 0.0);
        }
        put(QStringLiteral("plant"), x + 0.38, clampZ(z + d - 0.38, 0.22));
    } else if (type == QStringLiteral("dining")) {
        const double cx = x + w * 0.5;
        const double cz = z + d * 0.46;
        put(QStringLiteral("rug"), cx, cz, 0.0);
        put(QStringLiteral("dining_table"), cx, cz, 0.0);
        const int perSide = w >= 4.2 ? 3 : 2;
        for (int i = 0; i < perSide; ++i) {
            const double off = (i - (perSide - 1) / 2.0) * 0.6;
            put(QStringLiteral("dining_chair"), cx + off, cz - 0.72, 0.0);
            put(QStringLiteral("dining_chair"), cx + off, cz + 0.72, 180.0);
        }
        if (w >= 4.0) put(QStringLiteral("sideboard"), cx, z + d - 0.3, 0.0);
        if (w >= 4.5) put(QStringLiteral("plant"), x + 0.42, z + d - 0.42);
        put(QStringLiteral("floor_lamp"), x + 0.35, z + 0.4);
    } else if (type == QStringLiteral("master") || type == QStringLiteral("bedroom")) {
        const bool master = type == QStringLiteral("master");
        const bool doubleBed = master || w >= 3.4;
        const double bx = x + w * (doubleBed ? 0.46 : 0.5);
        const double bz = z + 1.25;
        put(doubleBed ? QStringLiteral("bed_double") : QStringLiteral("bed_single"), bx, bz, 0.0);
        if (doubleBed) {
            put(QStringLiteral("nightstand"), qBound(x + 0.3, bx - 1.15, x + w - 0.3), z + 0.55, 0.0);
            put(QStringLiteral("nightstand"), qBound(x + 0.3, bx + 1.15, x + w - 0.3), z + 0.55, 0.0);
            put(QStringLiteral("rug"), bx, clampZ(z + d * 0.58, 0.8));
            if (master && d >= 4.0) put(QStringLiteral("bench"), bx, clampZ(bz + 1.38, 0.25));
        } else {
            put(QStringLiteral("nightstand"), qBound(x + 0.3, bx + 0.85, x + w - 0.3), z + 0.55, 0.0);
        }
        if (w >= 3.0) put(QStringLiteral("wardrobe"), qBound(x + 0.95, x + w * 0.68, x + w - 0.95), z + d - 0.42, 0.0);
        if (w >= 3.8 && d >= 4.0) {
            put(QStringLiteral("desk"), x + w - 0.45, clampZ(z + d * 0.52, 0.7), 90.0);
            put(QStringLiteral("office_chair"), x + w - 1.15, clampZ(z + d * 0.52, 0.3), 270.0);
            put(QStringLiteral("table_lamp"), x + w - 0.45, clampZ(z + d * 0.52 - 0.4, 0.2), 90.0, 0.75);
        }
        if (master && d >= 4.6) put(QStringLiteral("armchair"), x + w - 0.75, clampZ(z + d * 0.62, 0.45), 210.0);
        put(QStringLiteral("plant"), x + 0.38, clampZ(z + d - 0.4, 0.22));
    } else if (type == QStringLiteral("bathroom") || type == QStringLiteral("restroom")) {
        if (w >= 2.3 && d >= 3.0) {
            put(QStringLiteral("bathtub"), x + qMin(w * 0.34, 1.05), z + 0.58, 0.0);
            put(QStringLiteral("shower"), x + w - 0.65, z + 0.7, 0.0);
        } else if (w >= 1.7) {
            put(QStringLiteral("shower"), x + 0.6, z + 0.65, 0.0);
            put(QStringLiteral("toilet"), x + w - 0.45, z + 0.55, 270.0);
        }
        if (d >= 2.0) {
            put(QStringLiteral("toilet"), x + 0.42, z + d - 0.6, 90.0);
            put(QStringLiteral("sink"), x + w - 0.48, z + d - 0.42, 0.0);
            put(QStringLiteral("towel_radiator"), x + w - 0.12, z + d * 0.5, 90.0, 0.8);
            if (w >= 3.4) put(QStringLiteral("plant"), x + 0.4, z + d - 0.35);
        }
    } else if (type == QStringLiteral("corridor")) {
        if (w >= d) {
            if (w >= 5.0) {
                put(QStringLiteral("bench"), x + w * 0.22, z + d - 0.3, 0.0);
                put(QStringLiteral("plant"), x + w * 0.86, z + d * 0.5, 0.0);
                put(QStringLiteral("art_frame"), x + w * 0.58, z + 0.08, 0.0, 1.2);
            } else {
                put(QStringLiteral("plant"), x + w * 0.85, z + d * 0.5, 0.0);
            }
        } else {
            put(QStringLiteral("bench"), x + w - 0.35, z + d * 0.55, 90.0);
            put(QStringLiteral("plant"), x + 0.35, z + d * 0.85, 0.0);
        }
    } else if (type == QStringLiteral("foyer")) {
        put(QStringLiteral("bench"), x + w * 0.3, z + d - 0.4, 0.0);
        put(QStringLiteral("cabinet"), x + w - 0.35, z + d * 0.45, 90.0);
        put(QStringLiteral("mirror"), x + w - 0.12, z + d * 0.45, 90.0, 0.9);
        put(QStringLiteral("plant"), x + 0.4, z + 0.45, 0.0);
        put(QStringLiteral("rug"), x + w * 0.5, z + d * 0.5, 0.0);
    } else if (type == QStringLiteral("workspace") || type == QStringLiteral("studio")) {
        const bool studio = type == QStringLiteral("studio");
        int cols = qMax(1, int(w / 2.6));
        int rows = qMax(1, int((d - 1.8) / 2.3));
        cols = qMin(cols, studio ? 2 : 4);
        rows = qMin(rows, studio ? 2 : 3);
        const double spacingX = studio ? qMin(3.0, w * 0.36) : 2.5;
        const double startX = x + w * 0.5 - (cols - 1) * spacingX / 2.0;
        const double startZ = z + 1.75;
        for (int rr = 0; rr < rows; ++rr) {
            for (int cc = 0; cc < cols; ++cc) {
                const double px = startX + cc * spacingX;
                const double pz = startZ + rr * 2.2;
                if (px < x + 0.6 || px > x + w - 0.6 || pz > z + d - 0.8) continue;
                put(QStringLiteral("desk"), px, pz, 0.0);
                put(QStringLiteral("office_chair"), px, pz + 0.72, 180.0);
                if ((rr + cc) % 2 == 0) put(QStringLiteral("table_lamp"), px + 0.5, pz - 0.15, 0.0, 0.75);
            }
        }
        if (studio) {
            put(QStringLiteral("sofa"), x + w * 0.32, clampZ(z + d - 1.0, 0.45), 0.0);
            put(QStringLiteral("coffee_table"), x + w * 0.32, clampZ(z + d - 2.0, 0.3), 0.0);
            put(QStringLiteral("rug"), x + w * 0.35, clampZ(z + d - 1.5, 0.8), 0.0);
            put(QStringLiteral("bookshelf"), x + 0.35, clampZ(z + d * 0.55, 0.6), 90.0);
            put(QStringLiteral("printer"), x + w - 0.7, z + d - 0.5, 0.0);
            put(QStringLiteral("plant"), x + w - 0.45, z + 0.5, 0.0);
        } else {
            put(QStringLiteral("plant"), x + 0.42, z + d - 0.42, 0.0);
            put(QStringLiteral("plant"), x + w - 0.42, z + d - 0.42, 0.0);
            if (w >= 8.0) put(QStringLiteral("bookshelf"), x + 0.35, clampZ(z + d * 0.45, 0.6), 90.0);
        }
        put(QStringLiteral("whiteboard"), x + w * 0.5, z + 0.12, 0.0, 1.1);
    } else if (type == QStringLiteral("office") || type == QStringLiteral("study") || type == QStringLiteral("admin")) {
        put(QStringLiteral("desk"), x + w * 0.5, z + 0.95, 0.0);
        put(QStringLiteral("office_chair"), x + w * 0.5, z + 1.65, 180.0);
        put(QStringLiteral("table_lamp"), x + w * 0.5 - 0.45, z + 0.85, 0.0, 0.75);
        if (w >= 2.8) put(QStringLiteral("bookshelf"), x + w - 0.3, clampZ(z + d * 0.55, 0.6), 90.0);
        if (d >= 3.2) put(QStringLiteral("filing_cabinet"), x + 0.35, z + d - 0.45, 0.0);
        if (w >= 3.2) put(QStringLiteral("plant"), x + 0.42, z + 0.45, 0.0);
        put(QStringLiteral("rug"), x + w * 0.5, clampZ(z + d * 0.58, 0.7), 0.0);
        if (d >= 4.2 && w >= 3.6) {
            put(QStringLiteral("armchair"), x + w - 0.8, z + d - 0.85, 210.0);
            put(QStringLiteral("side_table"), x + w - 0.8, z + d - 0.35, 0.0);
        }
    } else if (type == QStringLiteral("meeting")) {
        const bool compact = w < 3.8;
        const QString table = compact ? QStringLiteral("dining_table") : QStringLiteral("meeting_table");
        const double cx = x + w * 0.5;
        const double cz = z + d * 0.52;
        put(table, cx, cz, 0.0);
        const int perSide = compact ? 2 : 3;
        for (int i = 0; i < perSide; ++i) {
            const double off = (i - (perSide - 1) / 2.0) * 0.72;
            put(QStringLiteral("conference_chair"), cx + off, cz - 0.9, 0.0);
            put(QStringLiteral("conference_chair"), cx + off, cz + 0.9, 180.0);
        }
        if (!compact && w >= 4.2) {
            put(QStringLiteral("conference_chair"), cx - 1.65, cz, 90.0);
            put(QStringLiteral("conference_chair"), cx + 1.65, cz, 270.0);
        }
        put(QStringLiteral("whiteboard"), cx, z + 0.12, 0.0, 1.1);
        if (d >= 4.0) put(QStringLiteral("sideboard"), cx, z + d - 0.3, 0.0);
        put(QStringLiteral("plant"), x + 0.4, z + d - 0.4, 0.0);
    } else if (type == QStringLiteral("reception")) {
        const double cx = x + w * 0.5;
        put(QStringLiteral("reception_desk"), cx, z + d * 0.3, 0.0);
        put(QStringLiteral("office_chair"), cx, z + d * 0.3 - 0.72, 0.0);
        if (w >= 4.0) {
            put(QStringLiteral("sofa"), x + w * 0.32, z + d * 0.78, 0.0);
            put(QStringLiteral("coffee_table"), x + w * 0.32, z + d * 0.6, 0.0);
            put(QStringLiteral("waiting_chair"), x + w * 0.75, z + d * 0.72, 180.0);
        }
        put(QStringLiteral("plant"), x + w - 0.42, z + 0.5, 0.0);
        put(QStringLiteral("rug"), cx, z + d * 0.56, 0.0);
    } else if (type == QStringLiteral("pantry") || type == QStringLiteral("kitchenette")) {
        put(QStringLiteral("counter"), qMin(x + 1.3, x + w - 0.7), z + 0.38, 0.0);
        put(QStringLiteral("sink_unit"), qMin(x + 0.9, x + w - 0.5), z + 0.35, 0.0);
        if (w >= 2.8) put(QStringLiteral("fridge"), x + w - 0.52, z + 0.5, 0.0);
        put(QStringLiteral("espresso_machine"), x + 1.8, z + 0.35, 0.0, 0.9);
        if (w >= 2.8 && d >= 3.0) {
            const double cx = x + w * 0.5;
            const double cz = z + d * 0.7;
            put(QStringLiteral("cafe_table"), cx, cz, 0.0);
            put(QStringLiteral("cafe_chair"), cx - 0.65, cz, 90.0);
            put(QStringLiteral("cafe_chair"), cx + 0.65, cz, 270.0);
        }
        if (w >= 3.4 && d >= 2.4) put(QStringLiteral("plant"), x + 0.35, z + d - 0.35, 0.0);
    } else if (type == QStringLiteral("storage")) {
        put(QStringLiteral("display_shelf"), x + w * 0.5, z + 0.35, 0.0);
        if (d >= 3.4) put(QStringLiteral("display_shelf"), x + w * 0.5, z + d - 0.35, 0.0);
        if (w >= 2.6) put(QStringLiteral("cabinet"), x + 0.35, z + d * 0.5, 90.0);
        if (w >= 3.6) put(QStringLiteral("locker"), x + w - 0.4, z + d * 0.5, 90.0);
        if (w >= 2.8) put(QStringLiteral("safe"), x + w - 0.5, z + d - 0.6, 0.0);
    } else if (type == QStringLiteral("dining_cafe") || type == QStringLiteral("cafeteria")) {
        const double barW = qMin(3.0, w - 1.2);
        if (type == QStringLiteral("dining_cafe") && barW >= 1.8) {
            const double barX = x + w * 0.34;
            put(QStringLiteral("bar_counter"), barX, z + 0.38, 0.0);
            put(QStringLiteral("espresso_machine"), barX - 0.8, z + 0.38, 0.0, 1.1);
            put(QStringLiteral("stool"), barX - 0.9, z + 1.05, 0.0);
            put(QStringLiteral("stool"), barX, z + 1.05, 0.0);
            put(QStringLiteral("stool"), barX + 0.9, z + 1.05, 0.0);
            put(QStringLiteral("display_shelf"), x + 0.32, clampZ(z + d * 0.55, 0.9), 90.0);
        }
        const double top = type == QStringLiteral("dining_cafe") ? z + 1.6 : z + 1.2;
        const double availD = qMax(1.8, d - (top - z) - 0.5);
        const int cols = qMax(1, qMin(4, int((w - 1.0) / 2.3)));
        const int rows = qMax(1, qMin(3, int(availD / 2.1)));
        for (int rr = 0; rr < rows; ++rr) {
            for (int cc = 0; cc < cols; ++cc) {
                const double px = x + w * (cc + 0.5) / cols;
                const double pz = top + availD * (rr + 0.5) / rows;
                if (px < x + 0.6 || px > x + w - 0.6) continue;
                put(QStringLiteral("cafe_table"), px, pz, 0.0);
                put(QStringLiteral("cafe_chair"), px - 0.68, pz, 90.0);
                put(QStringLiteral("cafe_chair"), px + 0.68, pz, 270.0);
                if ((rr + cc) % 2 == 0) put(QStringLiteral("cafe_chair"), px, pz - 0.68, 0.0);
            }
        }
        if (w >= 8.0) {
            put(QStringLiteral("plant"), x + 0.42, z + d - 0.42, 0.0);
            put(QStringLiteral("plant"), x + w - 0.42, z + d - 0.42, 0.0);
        }
    } else if (type == QStringLiteral("bar")) {
        put(QStringLiteral("bar_counter"), x + w * 0.5, z + 0.9, 0.0);
        for (double off : {-0.9, 0.0, 0.9})
            put(QStringLiteral("stool"), x + w * 0.5 + off, z + 1.65, 0.0);
        put(QStringLiteral("espresso_machine"), x + w * 0.5 - 0.7, z + 0.85, 0.0, 1.1);
        put(QStringLiteral("display_shelf"), x + w * 0.5, z + d - 0.35, 0.0);
        if (d >= 3.4) put(QStringLiteral("fridge"), x + w - 0.55, z + d - 0.55, 0.0);
        put(QStringLiteral("plant"), x + 0.4, z + d - 0.4, 0.0);
    } else if (type == QStringLiteral("clinic")) {
        const double cx = x + w * 0.34;
        put(QStringLiteral("exam_bed"), cx, z + d * 0.5, 0.0);
        put(QStringLiteral("cabinet"), x + w * 0.55, z + 0.35, 0.0);
        put(QStringLiteral("desk"), x + w - 0.45, clampZ(z + d * 0.35, 0.7), 90.0);
        put(QStringLiteral("office_chair"), x + w - 1.1, clampZ(z + d * 0.35, 0.3), 270.0);
        put(QStringLiteral("sink"), x + w - 0.45, z + d - 0.42, 0.0);
        put(QStringLiteral("plant"), x + 0.4, z + d - 0.4, 0.0);
        put(QStringLiteral("whiteboard"), x + w * 0.55, z + 0.12, 0.0, 1.1);
    } else if (type == QStringLiteral("waiting")) {
        const int cols = qMax(1, qMin(5, int((w - 1.0) / 0.8)));
        const int rows = qMin(2, qMax(1, int((d - 2.2) / 1.0)));
        for (int rr = 0; rr < rows; ++rr)
            for (int cc = 0; cc < cols; ++cc)
                put(QStringLiteral("waiting_chair"), x + 0.7 + cc * 0.82, z + 0.9 + rr * 1.0, 0.0);
        if (d >= 4.4) put(QStringLiteral("coffee_table"), x + w * 0.45, z + d - 1.05, 0.0);
        if (w >= 4.6) put(QStringLiteral("plant"), x + w - 0.42, z + d - 0.42, 0.0);
    } else if (type == QStringLiteral("classroom")) {
        const int cols = qMax(2, qMin(4, int((w - 1.0) / 1.35)));
        const int rows = qMax(1, qMin(3, int((d - 2.0) / 1.45)));
        const double cx = x + w * 0.5;
        put(QStringLiteral("desk"), cx, z + 0.65, 0.0);
        put(QStringLiteral("office_chair"), cx, z + 1.25, 180.0);
        put(QStringLiteral("whiteboard"), cx, z + 0.1, 0.0, 1.1);
        for (int rr = 0; rr < rows; ++rr) {
            for (int cc = 0; cc < cols; ++cc) {
                const double px = cx + (cc - (cols - 1) / 2.0) * 1.32;
                const double pz = z + 2.15 + rr * 1.45;
                if (pz > z + d - 0.45) continue;
                put(QStringLiteral("student_desk"), px, pz, 0.0);
                put(QStringLiteral("dining_chair"), px, pz + 0.55, 180.0);
            }
        }
        if (w >= 5.0) put(QStringLiteral("bookshelf"), x + 0.32, clampZ(z + d * 0.55, 0.6), 90.0);
        put(QStringLiteral("plant"), x + w - 0.42, z + d - 0.42, 0.0);
    } else if (type == QStringLiteral("retail")) {
        const int cols = qMax(1, qMin(4, int((w - 2.2) / 2.2)));
        const int rows = qMax(2, qMin(3, int((d - 1.6) / 2.0)));
        for (int rr = 0; rr < rows; ++rr) {
            for (int cc = 0; cc < cols; ++cc) {
                const double px = x + 1.3 + cc * 2.15;
                const double pz = z + 1.15 + rr * 2.05;
                if (px > x + w - 3.6 || pz > z + d - 1.4) continue;
                put(QStringLiteral("display_shelf"), px, pz, 0.0);
            }
        }
        put(QStringLiteral("clothing_rack"), x + w * 0.22, z + d * 0.55, 90.0);
        put(QStringLiteral("clothing_rack"), x + w * 0.48, z + d * 0.55, 90.0);
        put(QStringLiteral("mannequin"), x + w * 0.78, z + d * 0.32, 0.0);
        put(QStringLiteral("mannequin"), x + w * 0.84, z + d * 0.52, 0.0);
        put(QStringLiteral("reception_desk"), x + w * 0.82, z + d - 0.65, 0.0);
        put(QStringLiteral("plant"), x + 0.42, z + d - 0.42, 0.0);
    } else if (type == QStringLiteral("lounge")) {
        put(QStringLiteral("rug"), x + w * 0.45, clampZ(z + d * 0.58, 0.8), 0.0);
        put(QStringLiteral("sofa"), x + w * 0.4, clampZ(z + d * 0.8, 0.45), 0.0);
        put(QStringLiteral("coffee_table"), x + w * 0.4, clampZ(z + d * 0.56, 0.3), 0.0);
        put(QStringLiteral("armchair"), clampX(x + w * 0.75, 0.45), clampZ(z + d * 0.6, 0.45), 215.0);
        put(QStringLiteral("tv_unit"), x + w * 0.4, z + 0.35, 0.0);
        put(QStringLiteral("tv"), x + w * 0.4, z + 0.14, 0.0, 1.05);
        put(QStringLiteral("plant"), x + w - 0.4, z + 0.45, 0.0);
        if (w >= 4.0) put(QStringLiteral("bookshelf"), x + 0.32, clampZ(z + d * 0.45, 0.6), 90.0);
    } else if (type == QStringLiteral("library")) {
        put(QStringLiteral("bookshelf"), x + w * 0.5, z + 0.33, 0.0);
        if (d >= 4.4) put(QStringLiteral("bookshelf"), x + w * 0.5, z + d - 0.33, 0.0);
        const double cx = x + w * 0.52;
        const double cz = z + d * 0.5;
        put(QStringLiteral("dining_table"), cx, cz, 0.0);
        for (double off : {-0.55, 0.55}) {
            put(QStringLiteral("dining_chair"), cx + off, cz - 0.72, 0.0);
            put(QStringLiteral("dining_chair"), cx + off, cz + 0.72, 180.0);
        }
        if (w >= 4.4) {
            put(QStringLiteral("armchair"), x + 0.7, clampZ(z + d * 0.4, 0.45), 180.0);
            put(QStringLiteral("floor_lamp"), x + 0.55, clampZ(z + d * 0.22, 0.2));
        }
        put(QStringLiteral("plant"), x + w - 0.42, z + d - 0.42, 0.0);
    } else if (type == QStringLiteral("lab")) {
        const int rows = qMax(1, qMin(2, int((d - 1.6) / 2.0)));
        for (int rr = 0; rr < rows; ++rr) {
            const double pz = z + 1.55 + rr * 2.0;
            put(QStringLiteral("lab_bench"), x + w * 0.5, pz, 0.0);
            put(QStringLiteral("stool"), x + w * 0.5 - 0.7, pz + 0.62, 0.0);
            put(QStringLiteral("stool"), x + w * 0.5 + 0.7, pz + 0.62, 0.0);
        }
        put(QStringLiteral("cabinet"), x + 0.32, clampZ(z + d * 0.55, 0.6), 90.0);
        put(QStringLiteral("sink"), x + w - 0.45, z + 0.42, 0.0);
        put(QStringLiteral("whiteboard"), x + w * 0.5, z + 0.1, 0.0, 1.1);
        put(QStringLiteral("plant"), x + w - 0.42, z + d - 0.42, 0.0);
    } else if (type == QStringLiteral("staff")) {
        const int cols = qMax(1, qMin(2, int((w - 1.0) / 1.8)));
        for (int cc = 0; cc < cols; ++cc) {
            const double px = x + w * (cc + 0.5) / cols;
            put(QStringLiteral("desk"), px, z + 1.1, 0.0);
            put(QStringLiteral("office_chair"), px, z + 1.8, 180.0);
        }
        if (w >= 3.0) put(QStringLiteral("locker"), x + w - 0.35, clampZ(z + d * 0.65, 0.9), 90.0);
        if (d >= 4.0) {
            put(QStringLiteral("sofa"), x + w * 0.4, z + d - 0.9, 0.0);
            put(QStringLiteral("coffee_table"), x + w * 0.4, z + d - 1.75, 0.0);
        }
        put(QStringLiteral("plant"), x + 0.4, z + 0.42, 0.0);
    } else if (type == QStringLiteral("garage")) {
        put(QStringLiteral("car"), x + w * 0.5, z + d * 0.52, 0.0);
        put(QStringLiteral("display_shelf"), x + w * 0.5, z + 0.3, 0.0);
        if (w >= 4.0) put(QStringLiteral("bike"), x + w - 0.6, z + d - 0.8, 90.0);
    } else {
        put(QStringLiteral("plant"), x + 0.42, z + 0.42, 0.0);
        put(QStringLiteral("bench"), x + w * 0.5, z + d - 0.45, 0.0);
        put(QStringLiteral("rug"), x + w * 0.5, z + d * 0.5, 0.0);
    }
}

struct BuildOptions {
    double wallHeight = 3.0;
    double entryX = 5.0;
    bool entryDoor = true;
    bool roof = true;
    bool windows = true;
    bool furnish = true;
};

void buildLevel(SceneBuilder& b, const QString& levelId, const TemplateLayout& layout,
                const QVector<RoomSpec>& rooms, const BuildOptions& opts)
{
    PascalSceneData& scene = b.scene;
    b.levelId = levelId;
    const double W = layout.W;
    const double D = layout.D;

    PascalNode slab;
    slab.type = PascalNodeType::Slab;
    slab.levelId = levelId;
    slab.name = QStringLiteral("Floor slab");
    slab.position = Vec3(W / 2.0, 0.0, D / 2.0);
    slab.width = W;
    slab.depth = D;
    slab.height = 0.18;
    slab.thickness = 0.18;
    slab.material = QStringLiteral("concrete");
    slab.footprint = {QPointF(0, 0), QPointF(W, 0), QPointF(W, D), QPointF(0, D)};
    addSceneNode(scene, slab);

    for (const RoomSpec& r : rooms) {
        PascalNode roomNode;
        roomNode.type = PascalNodeType::Room;
        roomNode.levelId = levelId;
        roomNode.name = r.name;
        roomNode.roomType = r.type;
        roomNode.position = Vec3(r.x + r.w / 2.0, 0.0, r.z + r.d / 2.0);
        roomNode.width = r.w;
        roomNode.depth = r.d;
        roomNode.height = opts.wallHeight;
        roomNode.area = r.w * r.d;
        roomNode.material = r.floorMaterial.isEmpty() ? b.floorMat : r.floorMaterial;
        roomNode.footprint = {QPointF(r.x, r.z), QPointF(r.x + r.w, r.z),
                              QPointF(r.x + r.w, r.z + r.d), QPointF(r.x, r.z + r.d)};
        addSceneNode(scene, roomNode);
    }

    struct EdgeInfo {
        QPointF a;
        QPointF b;
        QVector<int> rooms;
    };
    QHash<QString, EdgeInfo> edges;
    QStringList edgeOrder;
    QVector<double> splitX;
    QVector<double> splitZ;
    auto addUniqueCoord = [](QVector<double>& values, double v) {
        v = qRound(v * 100.0) / 100.0;
        for (double existing : values) {
            if (std::abs(existing - v) < 0.005) return;
        }
        values.append(v);
    };
    for (const RoomSpec& r : rooms) {
        addUniqueCoord(splitX, r.x);
        addUniqueCoord(splitX, r.x + r.w);
        addUniqueCoord(splitZ, r.z);
        addUniqueCoord(splitZ, r.z + r.d);
    }
    std::sort(splitX.begin(), splitX.end());
    std::sort(splitZ.begin(), splitZ.end());
    auto registerEdge = [&](int roomIndex, const QPointF& p1, const QPointF& p2) {
        const bool horizontal = std::abs(p1.y() - p2.y()) < 0.005;
        const double lo = horizontal ? qMin(p1.x(), p2.x()) : qMin(p1.y(), p2.y());
        const double hi = horizontal ? qMax(p1.x(), p2.x()) : qMax(p1.y(), p2.y());
        QVector<QPointF> points;
        points.append(p1);
        const QVector<double>& cuts = horizontal ? splitX : splitZ;
        for (double c : cuts) {
            if (c > lo + 0.005 && c < hi - 0.005)
                points.append(horizontal ? QPointF(c, p1.y()) : QPointF(p1.x(), c));
        }
        points.append(p2);
        std::sort(points.begin(), points.end(), [horizontal](const QPointF& a, const QPointF& b) {
            return horizontal ? a.x() < b.x() : a.y() < b.y();
        });
        for (int k = 0; k + 1 < points.size(); ++k) {
            const QPointF a = points.at(k);
            const QPointF bb = points.at(k + 1);
            if (std::abs(a.x() - bb.x()) < 0.005 && std::abs(a.y() - bb.y()) < 0.005) continue;
            const QString key = canonicalEdgeKey(a, bb);
            if (!edges.contains(key)) {
                QPointF ea = a, eb = bb;
                if (ea.x() > eb.x() || (qFuzzyCompare(ea.x() + 1.0, eb.x() + 1.0) && ea.y() > eb.y()))
                    std::swap(ea, eb);
                edges.insert(key, EdgeInfo{ea, eb, {}});
                edgeOrder.append(key);
            }
            edges[key].rooms.append(roomIndex);
        }
    };
    for (int i = 0; i < rooms.size(); ++i) {
        const RoomSpec& r = rooms.at(i);
        const QPointF p0(r.x, r.z), p1(r.x + r.w, r.z), p2(r.x + r.w, r.z + r.d), p3(r.x, r.z + r.d);
        registerEdge(i, p0, p1);
        registerEdge(i, p1, p2);
        registerEdge(i, p2, p3);
        registerEdge(i, p3, p0);
    }

    const QStringList outerIds = {
        addSceneWall(scene, levelId, QPointF(0, D), QPointF(W, D), b.wallThickness, b.wallMat, QStringLiteral("exterior"), opts.wallHeight, QStringLiteral("Front exterior wall")),
        addSceneWall(scene, levelId, QPointF(W, 0), QPointF(W, D), b.wallThickness, b.wallMat, QStringLiteral("exterior"), opts.wallHeight, QStringLiteral("Right exterior wall")),
        addSceneWall(scene, levelId, QPointF(0, 0), QPointF(W, 0), b.wallThickness, b.wallMat, QStringLiteral("exterior"), opts.wallHeight, QStringLiteral("Rear exterior wall")),
        addSceneWall(scene, levelId, QPointF(0, 0), QPointF(0, D), b.wallThickness, b.wallMat, QStringLiteral("exterior"), opts.wallHeight, QStringLiteral("Left exterior wall")),
    };

    struct SharedSpan {
        QPointF a;
        QPointF b;
        int roomA = -1;
        int roomB = -1;
    };
    QHash<QString, SharedSpan> sharedSpans;
    QStringList sharedOrder;
    auto sharedSpanKey = [](int roomA, int roomB, const QPointF& a, const QPointF& b) {
        auto fmt = [](double v) { return QString::number(qRound(v * 100.0)); };
        const bool horizontal = std::abs(a.y() - b.y()) < 0.005;
        const double line = horizontal ? a.y() : a.x();
        return QStringLiteral("%1:%2:%3:%4").arg(qMin(roomA, roomB)).arg(qMax(roomA, roomB))
            .arg(horizontal ? 1 : 0).arg(fmt(line));
    };
    for (const QString& key : edgeOrder) {
        const EdgeInfo& e = edges[key];
        if (e.rooms.size() < 2) continue;
        const int roomA = e.rooms.at(0);
        const int roomB = e.rooms.at(1);
        const QString spanKey = sharedSpanKey(roomA, roomB, e.a, e.b);
        auto it = sharedSpans.find(spanKey);
        if (it == sharedSpans.end()) {
            sharedSpans.insert(spanKey, SharedSpan{e.a, e.b, roomA, roomB});
            sharedOrder.append(spanKey);
            continue;
        }
        SharedSpan& span = it.value();
        const bool horizontal = std::abs(span.a.y() - span.b.y()) < 0.005;
        if (horizontal) {
            const double minX = qMin(qMin(span.a.x(), span.b.x()), qMin(e.a.x(), e.b.x()));
            const double maxX = qMax(qMax(span.a.x(), span.b.x()), qMax(e.a.x(), e.b.x()));
            span.a = QPointF(minX, span.a.y());
            span.b = QPointF(maxX, span.b.y());
        } else {
            const double minY = qMin(qMin(span.a.y(), span.b.y()), qMin(e.a.y(), e.b.y()));
            const double maxY = qMax(qMax(span.a.y(), span.b.y()), qMax(e.a.y(), e.b.y()));
            span.a = QPointF(span.a.x(), minY);
            span.b = QPointF(span.b.x(), maxY);
        }
    }

    QHash<QString, QString> interiorWallIds;
    for (const QString& key : sharedOrder) {
        const SharedSpan& span = sharedSpans.value(key);
        interiorWallIds.insert(key, addSceneWall(scene, levelId, span.a, span.b, b.interiorThickness, b.wallMat,
                                                 QStringLiteral("interior"), opts.wallHeight, QStringLiteral("Interior wall")));
    }

    const double entryX = qBound(0.9, opts.entryX, W - 0.9);
    if (opts.entryDoor) {
        addSceneOpening(scene, levelId, PascalNodeType::Door, outerIds.at(0), QPointF(entryX, D), 0.0,
                        1.1, 2.2, 0.0, QStringLiteral("oak_wood"), QStringLiteral("Entrance door"), true);
    }

    auto isOpenPlan = [](const QString& a, const QString& c) {
        auto open = [](const QString& t) {
            return t == QStringLiteral("living") || t == QStringLiteral("dining") || t == QStringLiteral("kitchen")
                || t == QStringLiteral("dining_cafe") || t == QStringLiteral("workspace") || t == QStringLiteral("studio")
                || t == QStringLiteral("lounge") || t == QStringLiteral("family") || t == QStringLiteral("retail")
                || t == QStringLiteral("cafeteria") || t == QStringLiteral("open");
        };
        return open(a) && open(c);
    };

    for (const QString& key : sharedOrder) {
        const SharedSpan& span = sharedSpans.value(key);
        const RoomSpec& ra = rooms.at(span.roomA);
        const RoomSpec& rb = rooms.at(span.roomB);
        if (isOpenPlan(ra.type, rb.type)) continue;
        if (ra.type == QStringLiteral("garage") || rb.type == QStringLiteral("garage")) continue;
        const QPointF mid = (span.a + span.b) / 2.0;
        const double angle = radToDeg(std::atan2(span.b.y() - span.a.y(), span.b.x() - span.a.x()));
        const bool corridor = ra.type == QStringLiteral("corridor") || rb.type == QStringLiteral("corridor")
            || ra.type == QStringLiteral("foyer") || rb.type == QStringLiteral("foyer");
        const double width = corridor ? 1.0 : 0.9;
        addSceneOpening(scene, levelId, PascalNodeType::Door, interiorWallIds.value(key), mid, angle,
                        width, 2.1, 0.0, QStringLiteral("oak_wood"), QStringLiteral("Interior door"), false);
    }

    if (opts.windows) {
        const double eps = 0.02;
        for (int i = 0; i < rooms.size(); ++i) {
            const RoomSpec& r = rooms.at(i);
            if (r.type == QStringLiteral("storage") || r.type == QStringLiteral("garage")
                || r.type == QStringLiteral("corridor"))
                continue;
            const QPointF corners[4] = {QPointF(r.x, r.z), QPointF(r.x + r.w, r.z),
                                        QPointF(r.x + r.w, r.z + r.d), QPointF(r.x, r.z + r.d)};
            for (int e = 0; e < 4; ++e) {
                const QPointF p1 = corners[e];
                const QPointF p2 = corners[(e + 1) % 4];
                int side = -1;
                if (std::abs(p1.y() - D) < eps && std::abs(p2.y() - D) < eps) side = 0;
                else if (std::abs(p1.x() - W) < eps && std::abs(p2.x() - W) < eps) side = 1;
                else if (std::abs(p1.y()) < eps && std::abs(p2.y()) < eps) side = 2;
                else if (std::abs(p1.x()) < eps && std::abs(p2.x()) < eps) side = 3;
                if (side < 0) continue;
                const double len = std::hypot(p2.x() - p1.x(), p2.y() - p1.y());
                if (len < 1.8) continue;
                const bool small = r.type == QStringLiteral("bathroom") || r.type == QStringLiteral("restroom");
                const int count = (small || len < 5.4) ? 1 : 2;
                const double winWidth = small ? 0.8 : 1.4;
                for (int k = 0; k < count; ++k) {
                    const double t = (k + 0.5) / count;
                    if (len * t < 0.85 || len * (1.0 - t) < 0.85) continue;
                    const QPointF pos = p1 + (p2 - p1) * t;
                    if (side == 0 && opts.entryDoor && std::abs(pos.x() - entryX) < 1.45) continue;
                    const double angle = radToDeg(std::atan2(p2.y() - p1.y(), p2.x() - p1.x()));
                    addSceneOpening(scene, levelId, PascalNodeType::Window, outerIds.at(side), pos, angle,
                                    winWidth, small ? 1.0 : 1.4, small ? 1.2 : 0.9, QStringLiteral("glass"),
                                    QStringLiteral("Window"), true);
                }
            }
        }
    }

    if (opts.roof) {
        PascalNode roof;
        roof.type = PascalNodeType::Roof;
        roof.levelId = levelId;
        roof.name = b.roofType == QStringLiteral("flat") ? QStringLiteral("Flat roof") : QStringLiteral("Pitched roof");
        roof.roofType = b.roofType;
        roof.pitch = 30.0;
        roof.overhang = 0.45;
        roof.elevation = opts.wallHeight;
        roof.position = Vec3(W / 2.0, 0.0, D / 2.0);
        roof.width = W + roof.overhang * 2.0;
        roof.depth = D + roof.overhang * 2.0;
        roof.material = b.roofMat;
        roof.footprint = {QPointF(-roof.overhang, -roof.overhang), QPointF(W + roof.overhang, -roof.overhang),
                          QPointF(W + roof.overhang, D + roof.overhang), QPointF(-roof.overhang, D + roof.overhang)};
        if (b.roofType == QStringLiteral("flat")) {
            roof.height = 0.35;
        } else {
            const double span = b.roofType == QStringLiteral("hip") ? qMin(W, D) / 2.0 : D / 2.0;
            roof.height = (span + roof.overhang) * std::tan(degToRad(roof.pitch)) * 0.85;
        }
        addSceneNode(scene, roof);
    }

    if (opts.furnish) {
        for (const RoomSpec& r : rooms)
            furnishRoom(b, levelId, r);
    }
}

void addTree(PascalSceneData& scene, const QString& levelId, double x, double z, double scale, int variant)
{
    PascalNode tree;
    tree.type = PascalNodeType::Tree;
    tree.levelId = levelId;
    tree.name = variant % 3 == 0 ? QStringLiteral("Maple tree") : (variant % 3 == 1 ? QStringLiteral("Oak tree") : QStringLiteral("Birch tree"));
    tree.position = Vec3(x, 0.0, z);
    tree.width = 2.0 * scale;
    tree.depth = 2.0 * scale;
    tree.height = 3.4 * scale;
    tree.material = variant % 2 == 0 ? QStringLiteral("grass") : QStringLiteral("sage_green");
    tree.segments = 8 + (variant % 3);
    addSceneNode(scene, tree);
}

void addFenceSegment(PascalSceneData& scene, const QString& levelId, const QPointF& a, const QPointF& b)
{
    PascalNode fence;
    fence.type = PascalNodeType::Fence;
    fence.levelId = levelId;
    fence.name = QStringLiteral("Boundary fence");
    fence.start = a;
    fence.end = b;
    fence.position = Vec3((a.x() + b.x()) / 2.0, 0.0, (a.y() + b.y()) / 2.0);
    fence.height = 1.1;
    fence.thickness = 0.08;
    fence.material = QStringLiteral("charcoal");
    addSceneNode(scene, fence);
}

void addPool(SceneBuilder& b, const QString& levelId, double cx, double cz)
{
    PascalSceneData& scene = b.scene;
    PascalNode deck;
    deck.type = PascalNodeType::Slab;
    deck.levelId = levelId;
    deck.name = QStringLiteral("Pool deck");
    deck.position = Vec3(cx, 0.0, cz);
    deck.width = 6.6;
    deck.depth = 4.6;
    deck.height = 0.12;
    deck.thickness = 0.12;
    deck.material = QStringLiteral("concrete");
    deck.elevation = 0.0;
    deck.extra[QStringLiteral("site")] = true;
    deck.footprint = {QPointF(cx - 3.3, cz - 2.3), QPointF(cx + 3.3, cz - 2.3),
                      QPointF(cx + 3.3, cz + 2.3), QPointF(cx - 3.3, cz + 2.3)};
    addSceneNode(scene, deck);

    PascalNode pool;
    pool.type = PascalNodeType::Slab;
    pool.levelId = levelId;
    pool.name = QStringLiteral("Swimming pool");
    pool.position = Vec3(cx, 0.0, cz);
    pool.width = 4.8;
    pool.depth = 2.8;
    pool.height = 0.2;
    pool.thickness = 0.2;
    pool.material = QStringLiteral("water");
    pool.elevation = 0.14;
    pool.extra[QStringLiteral("pool")] = true;
    pool.footprint = {QPointF(cx - 2.4, cz - 1.4), QPointF(cx + 2.4, cz - 1.4),
                      QPointF(cx + 2.4, cz + 1.4), QPointF(cx - 2.4, cz + 1.4)};
    addSceneNode(scene, pool);

    b.addItem(QStringLiteral("sun_lounger"), cx - 1.2, cz - 1.9, 0.0, 0.0, levelId);
    b.addItem(QStringLiteral("sun_lounger"), cx + 1.2, cz - 1.9, 0.0, 0.0, levelId);
    b.addItem(QStringLiteral("patio_umbrella"), cx + 2.7, cz + 1.5, 0.0, 0.0, levelId);
}

void addDetachedGarage(SceneBuilder& b, const QString& levelId, double gx, double gz)
{
    PascalSceneData& scene = b.scene;
    const double gw = 5.0, gd = 6.0, h = 2.8;
    PascalNode slab;
    slab.type = PascalNodeType::Slab;
    slab.levelId = levelId;
    slab.name = QStringLiteral("Garage slab");
    slab.position = Vec3(gx + gw / 2.0, 0.0, gz + gd / 2.0);
    slab.width = gw;
    slab.depth = gd;
    slab.height = 0.18;
    slab.thickness = 0.18;
    slab.material = QStringLiteral("concrete");
    slab.footprint = {QPointF(gx, gz), QPointF(gx + gw, gz), QPointF(gx + gw, gz + gd), QPointF(gx, gz + gd)};
    addSceneNode(scene, slab);

    const QString bottom = addSceneWall(scene, levelId, QPointF(gx, gz + gd), QPointF(gx + gw, gz + gd), 0.22, b.wallMat, QStringLiteral("exterior"), h, QStringLiteral("Garage front wall"));
    addSceneWall(scene, levelId, QPointF(gx + gw, gz), QPointF(gx + gw, gz + gd), 0.22, b.wallMat, QStringLiteral("exterior"), h, QStringLiteral("Garage right wall"));
    addSceneWall(scene, levelId, QPointF(gx, gz), QPointF(gx + gw, gz), 0.22, b.wallMat, QStringLiteral("exterior"), h, QStringLiteral("Garage rear wall"));
    addSceneWall(scene, levelId, QPointF(gx, gz), QPointF(gx, gz + gd), 0.22, b.wallMat, QStringLiteral("exterior"), h, QStringLiteral("Garage left wall"));
    addSceneOpening(scene, levelId, PascalNodeType::Door, bottom, QPointF(gx + gw / 2.0, gz + gd), 0.0,
                    3.0, 2.25, 0.0, QStringLiteral("metal_black"), QStringLiteral("Garage door"), true);

    PascalNode roof;
    roof.type = PascalNodeType::Roof;
    roof.levelId = levelId;
    roof.name = QStringLiteral("Garage roof");
    roof.roofType = QStringLiteral("flat");
    roof.elevation = h;
    roof.position = Vec3(gx + gw / 2.0, 0.0, gz + gd / 2.0);
    roof.width = gw + 0.6;
    roof.depth = gd + 0.6;
    roof.height = 0.3;
    roof.material = b.roofMat;
    roof.footprint = {QPointF(gx - 0.3, gz - 0.3), QPointF(gx + gw + 0.3, gz - 0.3),
                      QPointF(gx + gw + 0.3, gz + gd + 0.3), QPointF(gx - 0.3, gz + gd + 0.3)};
    addSceneNode(scene, roof);

    RoomSpec garageRoom;
    garageRoom.type = QStringLiteral("garage");
    garageRoom.name = QStringLiteral("Garage");
    garageRoom.x = gx; garageRoom.z = gz; garageRoom.w = gw; garageRoom.d = gd;
    furnishRoom(b, levelId, garageRoom);
}

void addSite(SceneBuilder& b, const QString& levelId, const TemplateLayout& layout,
             const QString& type, const QString& prompt)
{
    PascalSceneData& scene = b.scene;
    const double W = layout.W, D = layout.D;
    const double siteW = qMax(W + 14.0, 24.0);
    const double siteD = qMax(D + 12.0, 20.0);
    const double cx = W / 2.0, cz = D / 2.0;

    PascalNode site;
    site.type = PascalNodeType::Site;
    site.levelId = levelId;
    site.name = QStringLiteral("Site terrain");
    site.position = Vec3(cx, 0.0, cz);
    site.width = siteW;
    site.depth = siteD;
    site.height = 0.1;
    site.material = QStringLiteral("grass");
    site.elevation = -0.22;
    site.footprint = {QPointF(cx - siteW / 2, cz - siteD / 2), QPointF(cx + siteW / 2, cz - siteD / 2),
                      QPointF(cx + siteW / 2, cz + siteD / 2), QPointF(cx - siteW / 2, cz + siteD / 2)};
    addSceneNode(scene, site);

    const bool noTrees = prompt.contains(QStringLiteral("no trees")) || prompt.contains(QStringLiteral("urban"))
        || prompt.contains(QStringLiteral("dense city"));
    const bool pool = prompt.contains(QStringLiteral("pool")) || prompt.contains(QStringLiteral("swim"));
    const bool garage = prompt.contains(QStringLiteral("garage")) || prompt.contains(QStringLiteral("parking"))
        || prompt.contains(QStringLiteral("car ")) || prompt.contains(QStringLiteral(" carpark"));
    const bool garden = prompt.contains(QStringLiteral("garden")) || prompt.contains(QStringLiteral("yard"))
        || prompt.contains(QStringLiteral("landscape")) || prompt.contains(QStringLiteral("outdoor"))
        || prompt.contains(QStringLiteral("backyard")) || type == QStringLiteral("villa");
    const bool patio = garden || prompt.contains(QStringLiteral("patio")) || prompt.contains(QStringLiteral("terrace"))
        || prompt.contains(QStringLiteral("deck")) || prompt.contains(QStringLiteral("porch"))
        || prompt.contains(QStringLiteral("veranda")) || prompt.contains(QStringLiteral("barbecue"))
        || prompt.contains(QStringLiteral("bbq")) || type == QStringLiteral("house") || type == QStringLiteral("villa");
    const bool fence = garden || prompt.contains(QStringLiteral("fence")) || prompt.contains(QStringLiteral("plot"))
        || prompt.contains(QStringLiteral("boundary")) || type == QStringLiteral("house") || type == QStringLiteral("villa");
    const bool entryPorch = type == QStringLiteral("house") || type == QStringLiteral("villa") || type == QStringLiteral("apartment");

    // Entry path
    PascalNode path;
    path.type = PascalNodeType::Slab;
    path.levelId = levelId;
    path.name = QStringLiteral("Entry path");
    path.position = Vec3(layout.entryX, 0.0, D + 2.0);
    path.width = 1.5;
    path.depth = 3.6;
    path.height = 0.08;
    path.thickness = 0.08;
    path.material = QStringLiteral("concrete");
    path.elevation = 0.02;
    path.extra[QStringLiteral("site")] = true;
    path.footprint = {QPointF(layout.entryX - 0.75, D), QPointF(layout.entryX + 0.75, D),
                      QPointF(layout.entryX + 0.75, D + 3.8), QPointF(layout.entryX - 0.75, D + 3.8)};
    addSceneNode(scene, path);

    if (entryPorch && type != QStringLiteral("apartment")) {
        PascalNode porch;
        porch.type = PascalNodeType::Slab;
        porch.levelId = levelId;
        porch.name = QStringLiteral("Entry porch");
        porch.position = Vec3(layout.entryX, 0.0, D + 0.95);
        porch.width = 3.2;
        porch.depth = 1.8;
        porch.height = 0.14;
        porch.thickness = 0.14;
        porch.material = QStringLiteral("concrete");
        porch.elevation = 0.04;
        porch.extra[QStringLiteral("site")] = true;
        porch.footprint = {QPointF(layout.entryX - 1.6, D), QPointF(layout.entryX + 1.6, D),
                           QPointF(layout.entryX + 1.6, D + 1.9), QPointF(layout.entryX - 1.6, D + 1.9)};
        addSceneNode(scene, porch);
        for (double off : {-1.25, 1.25}) {
            PascalNode col;
            col.type = PascalNodeType::Column;
            col.levelId = levelId;
            col.name = QStringLiteral("Porch column");
            col.position = Vec3(layout.entryX + off, 0.0, D + 1.65);
            col.width = 0.28;
            col.depth = 0.28;
            col.height = 2.8;
            col.material = b.wallMat;
            addSceneNode(scene, col);
        }
        PascalNode canopy;
        canopy.type = PascalNodeType::Slab;
        canopy.levelId = levelId;
        canopy.name = QStringLiteral("Porch canopy");
        canopy.elevation = 3.05;
        canopy.position = Vec3(layout.entryX, 0.0, D + 0.95);
        canopy.width = 3.4;
        canopy.depth = 2.0;
        canopy.height = 0.25;
        canopy.thickness = 0.25;
        canopy.material = b.roofMat;
        canopy.footprint = {QPointF(layout.entryX - 1.7, D), QPointF(layout.entryX + 1.7, D),
                            QPointF(layout.entryX + 1.7, D + 2.0), QPointF(layout.entryX - 1.7, D + 2.0)};
        canopy.extra[QStringLiteral("canopy")] = true;
        addSceneNode(scene, canopy);
    }

    if (pool) {
        const double px = W + 4.0;
        const double pz = D * 0.55;
        addPool(b, levelId, px, pz);
    }

    if (garage) {
        addDetachedGarage(b, levelId, -6.2, qMax(1.0, D * 0.25 - 1.0));
    }

    if (patio) {
        const double pw = qMin(5.6, qMax(3.0, W * 0.38));
        const double px = qMin(W - pw / 2.0 - 0.8, qMax(pw / 2.0 + 0.8, W * 0.72));
        const double pz = D + 1.45;
        PascalNode deck;
        deck.type = PascalNodeType::Slab;
        deck.levelId = levelId;
        deck.name = QStringLiteral("Patio deck");
        deck.position = Vec3(px, 0.0, pz);
        deck.width = pw;
        deck.depth = 2.6;
        deck.height = 0.1;
        deck.thickness = 0.1;
        deck.material = QStringLiteral("oak_wood");
        deck.elevation = 0.06;
        deck.extra[QStringLiteral("site")] = true;
        deck.footprint = {QPointF(px - pw / 2, pz - 1.3), QPointF(px + pw / 2, pz - 1.3),
                          QPointF(px + pw / 2, pz + 1.3), QPointF(px - pw / 2, pz + 1.3)};
        addSceneNode(scene, deck);
        b.addItem(QStringLiteral("dining_table"), px, pz, 0.0, 0.0, levelId);
        b.addItem(QStringLiteral("dining_chair"), px - 0.55, pz - 0.72, 0.0, 0.0, levelId);
        b.addItem(QStringLiteral("dining_chair"), px + 0.55, pz - 0.72, 0.0, 0.0, levelId);
        b.addItem(QStringLiteral("dining_chair"), px - 0.55, pz + 0.72, 180.0, 0.0, levelId);
        b.addItem(QStringLiteral("dining_chair"), px + 0.55, pz + 0.72, 180.0, 0.0, levelId);
        b.addItem(QStringLiteral("patio_umbrella"), px + pw * 0.32, pz + 0.1, 0.0, 0.0, levelId);
        if (type == QStringLiteral("villa") || type == QStringLiteral("house"))
            b.addItem(QStringLiteral("sun_lounger"), px - pw * 0.32, pz + 0.55, 0.0, 0.0, levelId);
        if (garden) b.addItem(QStringLiteral("planter"), px - pw * 0.42, pz - 0.85, 0.0, 0.0, levelId);
    }

    if (garden && !noTrees) {
        const QVector<QPointF> spots{
            QPointF(-2.4, -2.2), QPointF(W + 2.6, -2.0), QPointF(-2.8, D + 2.2),
            QPointF(W + 2.2, D + 2.4), QPointF(W * 0.18, -3.2), QPointF(W * 0.82, -3.0),
            QPointF(W + 3.4, D * 0.15), QPointF(-3.0, D * 0.7), QPointF(W * 0.08, D + 3.4),
        };
        int idx = 0;
        for (const QPointF& p : spots) {
            if (pool && p.x() > W + 0.5 && p.y() > D * 0.25 && p.y() < D * 0.9) continue;
            if (garage && p.x() < 0.0 && p.y() < 10.0) continue;
            addTree(scene, levelId, p.x(), p.y(), 0.9 + (idx % 3) * 0.2, idx);
            ++idx;
        }
        for (int i = 0; i < 3; ++i)
            b.addItem(QStringLiteral("planter"), W * 0.14 + i * 1.1, D + 2.4, 0.0, 0.0, levelId);
    } else if (!noTrees) {
        const QVector<QPointF> spots{
            QPointF(-2.4, -2.0), QPointF(W + 2.4, D + 1.8), QPointF(W * 0.15, D + 2.6),
            QPointF(W + 2.2, -2.0), QPointF(W * 0.85, D + 2.8),
        };
        int idx = 0;
        for (const QPointF& p : spots) {
            if (pool && p.x() > W + 0.5 && p.y() > D * 0.25 && p.y() < D * 0.9) continue;
            if (garage && p.x() < 0.0 && p.y() < 10.0) continue;
            addTree(scene, levelId, p.x(), p.y(), 0.85 + (idx % 3) * 0.18, idx);
            ++idx;
        }
    }

    if (fence) {
        const double minX = cx - siteW / 2.0 + 0.6;
        const double maxX = cx + siteW / 2.0 - 0.6;
        const double minZ = cz - siteD / 2.0 + 0.6;
        const double maxZ = cz + siteD / 2.0 - 0.6;
        addFenceSegment(scene, levelId, QPointF(minX, minZ), QPointF(maxX, minZ));
        addFenceSegment(scene, levelId, QPointF(maxX, minZ), QPointF(maxX, maxZ));
        addFenceSegment(scene, levelId, QPointF(maxX, maxZ), QPointF(minX, maxZ));
        addFenceSegment(scene, levelId, QPointF(minX, maxZ), QPointF(minX, minZ));
    }

    if (prompt.contains(QStringLiteral("balcony"))) {
        const double bx = qMin(W - 1.5, 2.4);
        const double bz = D + 0.9;
        PascalNode balc;
        balc.type = PascalNodeType::Slab;
        balc.levelId = levelId;
        balc.name = QStringLiteral("Balcony");
        balc.position = Vec3(bx, 0.0, bz);
        balc.width = 4.2;
        balc.depth = 1.8;
        balc.height = 0.14;
        balc.thickness = 0.14;
        balc.material = QStringLiteral("concrete");
        balc.elevation = 0.06;
        balc.extra[QStringLiteral("site")] = true;
        balc.footprint = {QPointF(bx - 2.1, D), QPointF(bx + 2.1, D), QPointF(bx + 2.1, D + 1.8), QPointF(bx - 2.1, D + 1.8)};
        addSceneNode(scene, balc);
        addFenceSegment(scene, levelId, QPointF(bx - 2.1, D + 1.8), QPointF(bx + 2.1, D + 1.8));
        addFenceSegment(scene, levelId, QPointF(bx - 2.1, D), QPointF(bx - 2.1, D + 1.8));
        addFenceSegment(scene, levelId, QPointF(bx + 2.1, D), QPointF(bx + 2.1, D + 1.8));
        b.addItem(QStringLiteral("lounge_chair"), bx - 0.8, bz, 0.0, 0.0, levelId);
        b.addItem(QStringLiteral("lounge_chair"), bx + 0.8, bz, 0.0, 0.0, levelId);
        b.addItem(QStringLiteral("side_table"), bx, bz, 0.0, 0.0, levelId);
    }
}

QString makeProjectName(const QString& type, const QString& style, const QString& prompt)
{
    const QString prefix = styleTitle(style);
    const QString l = lowerPrompt(prompt);
    QString base;
    if (type == QStringLiteral("house")) {
        if (l.contains(QStringLiteral("3-bedroom")) || l.contains(QStringLiteral("3 bedroom")) || l.contains(QStringLiteral("three-bedroom")))
            base = QStringLiteral("3-bedroom house");
        else if (l.contains(QStringLiteral("2-bedroom")) || l.contains(QStringLiteral("2 bedroom")) || l.contains(QStringLiteral("two-bedroom")))
            base = QStringLiteral("2-bedroom house");
        else
            base = QStringLiteral("family house");
    } else if (type == QStringLiteral("apartment")) base = QStringLiteral("apartment");
    else if (type == QStringLiteral("villa")) base = QStringLiteral("villa");
    else if (type == QStringLiteral("office")) base = QStringLiteral("office workspace");
    else if (type == QStringLiteral("cafe")) base = QStringLiteral("cafe");
    else if (type == QStringLiteral("clinic")) base = QStringLiteral("clinic");
    else if (type == QStringLiteral("school")) base = QStringLiteral("school");
    else if (type == QStringLiteral("retail")) base = QStringLiteral("retail store");
    else if (type == QStringLiteral("studio")) base = QStringLiteral("creative studio");
    else base = pascalTemplateLabel(type);
    return prefix + QLatin1Char(' ') + base;
}

} // namespace

QString generatePlan(PascalDocument* doc, const QString& prompt)
{
    if (!doc) return QString();
    const QString l = lowerPrompt(prompt);
    QString type = detectTemplateExplicit(l);
    if (type.isEmpty()) type = QStringLiteral("house");
    const QString style = detectStyle(l);
    const Palette pal = paletteForStyle(style);
    const bool two = wantsUpperStorey(type, l);

    PascalSceneData scene;
    scene.location = doc->scene().location;
    scene.name = makeProjectName(type, style, l);
    scene.prompt = prompt.trimmed();
    scene.buildingType = type;
    scene.units = QStringLiteral("m");
    scene.activeLevel = 0;
    scene.environment.skyPreset = QStringLiteral("day");
    scene.environment.groundMaterial = QStringLiteral("grass");
    scene.environment.showDimensions = true;
    scene.environment.showRoomLabels = true;
    scene.environment.showFurniture = true;
    scene.environment.showRoof = true;
    scene.environment.snapToGrid = true;
    scene.environment.snapSize = 0.25;
    scene.metadata[QStringLiteral("style")] = style;
    scene.metadata[QStringLiteral("template")] = type;
    scene.metadata[QStringLiteral("generatedBy")] = QStringLiteral("LazyCoder Studio");
    scene.metadata[QStringLiteral("prompt")] = prompt.trimmed();

    SceneBuilder b{scene, prompt};
    b.wallMat = pal.wall;
    b.floorMat = pal.floor;
    b.roofMat = pal.roof;
    b.roofType = pal.roofType;
    b.wallHeight = 3.0;

    PascalLevel ground;
    ground.id = QStringLiteral("level-1");
    ground.name = QStringLiteral("Ground floor");
    ground.elevation = 0.0;
    ground.height = 3.0;
    scene.levels.append(ground);

    const TemplateLayout groundLayout = layoutFor(type, false, pal.floor);
    BuildOptions groundOpts;
    groundOpts.wallHeight = 3.0;
    groundOpts.entryX = groundLayout.entryX;
    groundOpts.entryDoor = true;
    groundOpts.roof = !two;
    groundOpts.windows = true;
    groundOpts.furnish = true;
    buildLevel(b, ground.id, groundLayout, groundLayout.rooms, groundOpts);

    TemplateLayout upperLayout = groundLayout;
    if (two) {
        PascalLevel upper;
        upper.id = QStringLiteral("level-2");
        upper.name = QStringLiteral("Upper floor");
        upper.elevation = 3.0;
        upper.height = 3.0;
        scene.levels.append(upper);
        upperLayout = layoutFor(type, true, pal.floor);
        if (type != QStringLiteral("house") && type != QStringLiteral("villa") && type != QStringLiteral("apartment")) {
            upperLayout = groundLayout;
            for (RoomSpec& r : upperLayout.rooms) {
                if (!r.name.startsWith(QStringLiteral("Upper "))) r.name = QStringLiteral("Upper ") + r.name;
            }
        }
        BuildOptions upperOpts = groundOpts;
        upperOpts.entryDoor = false;
        upperOpts.roof = true;
        buildLevel(b, upper.id, upperLayout, upperLayout.rooms, upperOpts);

        PascalNode stair;
        stair.type = PascalNodeType::Stair;
        stair.levelId = ground.id;
        stair.name = QStringLiteral("Main staircase");
        stair.position = Vec3(groundLayout.stairX, 0.0, groundLayout.stairZ);
        stair.width = 1.1;
        stair.depth = 3.2;
        stair.height = 3.0;
        stair.segments = 16;
        stair.material = QStringLiteral("oak_wood");
        stair.extra[QStringLiteral("toLevel")] = upper.id;
        addSceneNode(scene, stair);
    }

    addSite(b, ground.id, groundLayout, type, l);
    scene.activeLevel = 0;
    doc->setScene(scene, false);
    doc->clearHistory();
    const int roomCount = doc->stats().rooms;
    return QStringLiteral("Created %1 in LazyCoder Studio (%2 template, %3 rooms, %4 levels).\n%5")
        .arg(scene.name, pascalTemplateLabel(type))
        .arg(roomCount)
        .arg(scene.levels.size())
        .arg(doc->summaryText());
}


namespace {

struct BuildingBounds {
    double minX = 0.0, maxX = 14.0, minZ = 0.0, maxZ = 10.0, maxW = 14.0, maxD = 10.0;
    bool valid = false;
};

BuildingBounds buildingBounds(const PascalSceneData& scene, const QString& levelId)
{
    BuildingBounds b;
    for (const PascalNode& n : scene.nodes) {
        if (!levelId.isEmpty() && n.levelId != levelId) continue;
        if (n.type != PascalNodeType::Room) continue;
        if (n.footprint.size() >= 3) {
            for (const QPointF& p : n.footprint) {
                if (!b.valid) { b.minX = b.maxX = p.x(); b.minZ = b.maxZ = p.y(); }
                b.minX = qMin(b.minX, p.x()); b.maxX = qMax(b.maxX, p.x());
                b.minZ = qMin(b.minZ, p.y()); b.maxZ = qMax(b.maxZ, p.y());
                b.valid = true;
            }
        } else if (n.width > 0.0 && n.depth > 0.0) {
            const double x1 = n.position.x - n.width / 2, x2 = n.position.x + n.width / 2;
            const double z1 = n.position.z - n.depth / 2, z2 = n.position.z + n.depth / 2;
            if (!b.valid) { b.minX = x1; b.maxX = x2; b.minZ = z1; b.maxZ = z2; }
            b.minX = qMin(b.minX, x1); b.maxX = qMax(b.maxX, x2);
            b.minZ = qMin(b.minZ, z1); b.maxZ = qMax(b.maxZ, z2);
            b.valid = true;
        }
    }
    if (!b.valid) {
        for (const PascalNode& n : scene.nodes) {
            if (n.type != PascalNodeType::Wall) continue;
            if (!levelId.isEmpty() && n.levelId != levelId) continue;
            for (const QPointF& p : {n.start, n.end}) {
                if (!b.valid) { b.minX = b.maxX = p.x(); b.minZ = b.maxZ = p.y(); }
                b.minX = qMin(b.minX, p.x()); b.maxX = qMax(b.maxX, p.x());
                b.minZ = qMin(b.minZ, p.y()); b.maxZ = qMax(b.maxZ, p.y());
                b.valid = true;
            }
        }
    }
    b.maxW = qMax(1.0, b.maxX - b.minX);
    b.maxD = qMax(1.0, b.maxZ - b.minZ);
    return b;
}

QString levelIdFor(const PascalSceneData& scene)
{
    if (scene.levels.isEmpty()) return QStringLiteral("level-1");
    const int idx = qBound(0, scene.activeLevel, int(scene.levels.size()) - 1);
    return scene.levels.at(idx).id;
}

double levelHeightFor(const PascalSceneData& scene, const QString& levelId)
{
    for (const PascalLevel& l : scene.levels)
        if (l.id == levelId) return l.height;
    return 3.0;
}

QString existingWallMaterial(const PascalSceneData& scene, const QString& levelId)
{
    for (const PascalNode& n : scene.nodes)
        if (n.type == PascalNodeType::Wall && (levelId.isEmpty() || n.levelId == levelId))
            return n.material;
    return QStringLiteral("plaster_white");
}

QString existingFloorMaterial(const PascalSceneData& scene, const QString& levelId)
{
    const PascalNode* best = nullptr;
    double bestArea = -1.0;
    for (const PascalNode& n : scene.nodes) {
        if (n.type != PascalNodeType::Room) continue;
        if (!levelId.isEmpty() && n.levelId != levelId) continue;
        const double area = n.area > 0.0 ? n.area : n.width * n.depth;
        if (area > bestArea) { bestArea = area; best = &n; }
    }
    return best ? best->material : QStringLiteral("oak_wood");
}

QString existingRoofMaterial(const PascalSceneData& scene)
{
    for (const PascalNode& n : scene.nodes)
        if (n.type == PascalNodeType::Roof) return n.material;
    return QStringLiteral("roof_slate");
}

QString addAnnexRoom(PascalSceneData& scene, const QString& type, const QString& name,
                     double w, double d, const QString& prompt)
{
    const QString levelId = levelIdFor(scene);
    const BuildingBounds bounds = buildingBounds(scene, levelId);
    const double ax = bounds.valid ? bounds.maxX : 0.0;
    const double az = bounds.valid ? bounds.minZ + qMin(1.0, qMax(0.0, bounds.maxD - d)) : 0.0;
    const double levelHeight = levelHeightFor(scene, levelId);
    const QString wallMat = existingWallMaterial(scene, levelId);
    const QString floorMat = existingFloorMaterial(scene, levelId);
    const QString roofMat = existingRoofMaterial(scene);

    SceneBuilder b{scene, prompt};
    b.levelId = levelId;
    b.wallMat = wallMat;
    b.floorMat = floorMat;
    b.roofMat = roofMat;
    b.wallHeight = levelHeight;

    PascalNode slab;
    slab.type = PascalNodeType::Slab;
    slab.levelId = levelId;
    slab.name = name + QStringLiteral(" slab");
    slab.position = Vec3(ax + w / 2.0, 0.0, az + d / 2.0);
    slab.width = w;
    slab.depth = d;
    slab.height = 0.18;
    slab.thickness = 0.18;
    slab.material = QStringLiteral("concrete");
    slab.footprint = {QPointF(ax, az), QPointF(ax + w, az), QPointF(ax + w, az + d), QPointF(ax, az + d)};
    addSceneNode(scene, slab);

    PascalNode roomNode;
    roomNode.type = PascalNodeType::Room;
    roomNode.levelId = levelId;
    roomNode.name = name;
    roomNode.roomType = type;
    roomNode.position = Vec3(ax + w / 2.0, 0.0, az + d / 2.0);
    roomNode.width = w;
    roomNode.depth = d;
    roomNode.height = levelHeight;
    roomNode.area = w * d;
    roomNode.material = (type == QStringLiteral("bathroom") || type == QStringLiteral("restroom")
                         || type == QStringLiteral("kitchen") || type == QStringLiteral("kitchenette"))
        ? QStringLiteral("marble") : floorMat;
    roomNode.footprint = {QPointF(ax, az), QPointF(ax + w, az), QPointF(ax + w, az + d), QPointF(ax, az + d)};
    addSceneNode(scene, roomNode);

    const QString topWall = addSceneWall(scene, levelId, QPointF(ax, az), QPointF(ax + w, az), 0.22, wallMat, QStringLiteral("exterior"), levelHeight, name + QStringLiteral(" wall"));
    const QString rightWall = addSceneWall(scene, levelId, QPointF(ax + w, az), QPointF(ax + w, az + d), 0.22, wallMat, QStringLiteral("exterior"), levelHeight, name + QStringLiteral(" wall"));
    addSceneWall(scene, levelId, QPointF(ax + w, az + d), QPointF(ax, az + d), 0.22, wallMat, QStringLiteral("exterior"), levelHeight, name + QStringLiteral(" wall"));

    QString leftWallId;
    for (const PascalNode& n : scene.nodes) {
        if (n.type != PascalNodeType::Wall || n.levelId != levelId) continue;
        if (std::abs(n.start.x() - ax) < 0.05 && std::abs(n.end.x() - ax) < 0.05) {
            const double z1 = qMin(n.start.y(), n.end.y());
            const double z2 = qMax(n.start.y(), n.end.y());
            if (az + d / 2.0 >= z1 - 0.05 && az + d / 2.0 <= z2 + 0.05) { leftWallId = n.id; break; }
        }
    }
    if (leftWallId.isEmpty())
        leftWallId = addSceneWall(scene, levelId, QPointF(ax, az), QPointF(ax, az + d), 0.14, wallMat, QStringLiteral("interior"), levelHeight, name + QStringLiteral(" partition wall"));

    addSceneOpening(scene, levelId, PascalNodeType::Door, leftWallId, QPointF(ax, az + d / 2.0), 90.0,
                    0.9, 2.1, 0.0, QStringLiteral("oak_wood"), name + QStringLiteral(" door"), false);
    if (type != QStringLiteral("garage") && type != QStringLiteral("storage")) {
        addSceneOpening(scene, levelId, PascalNodeType::Window, rightWall, QPointF(ax + w, az + d * 0.5), 90.0,
                        w >= 3.0 ? 1.4 : 0.9, 1.4, 0.9, QStringLiteral("glass"), name + QStringLiteral(" window"), true);
    }
    Q_UNUSED(topWall);

    PascalNode roof;
    roof.type = PascalNodeType::Roof;
    roof.levelId = levelId;
    roof.name = name + QStringLiteral(" roof");
    roof.roofType = QStringLiteral("flat");
    roof.elevation = levelHeight;
    roof.position = Vec3(ax + w / 2.0, 0.0, az + d / 2.0);
    roof.width = w + 0.6;
    roof.depth = d + 0.6;
    roof.height = 0.3;
    roof.material = roofMat;
    roof.footprint = {QPointF(ax - 0.3, az - 0.3), QPointF(ax + w + 0.3, az - 0.3),
                      QPointF(ax + w + 0.3, az + d + 0.3), QPointF(ax - 0.3, az + d + 0.3)};
    addSceneNode(scene, roof);

    RoomSpec spec;
    spec.type = type;
    spec.name = name;
    spec.x = ax; spec.z = az; spec.w = w; spec.d = d;
    spec.floorMaterial = roomNode.material;
    furnishRoom(b, levelId, spec);
    return name;
}

bool hasNodeNamedContaining(const PascalSceneData& scene, const QString& text)
{
    const QString t = text.toLower();
    for (const PascalNode& n : scene.nodes)
        if (n.name.toLower().contains(t)) return true;
    return false;
}

bool hasPool(const PascalSceneData& scene)
{
    for (const PascalNode& n : scene.nodes)
        if (n.extra.value(QStringLiteral("pool")).toBool() || n.name.toLower().contains(QStringLiteral("pool")))
            return true;
    return false;
}

void addPoolEdit(PascalSceneData& scene, const QString& prompt)
{
    if (hasPool(scene)) return;
    const QString levelId = levelIdFor(scene);
    const BuildingBounds bounds = buildingBounds(scene, levelId);
    SceneBuilder b{scene, prompt};
    b.levelId = levelId;
    b.wallMat = existingWallMaterial(scene, levelId);
    b.floorMat = existingFloorMaterial(scene, levelId);
    b.roofMat = existingRoofMaterial(scene);
    addPool(b, levelId, bounds.maxX + 4.0, bounds.minZ + bounds.maxD * 0.55);
}

void addGarageEdit(PascalSceneData& scene, const QString& prompt)
{
    if (hasNodeNamedContaining(scene, QStringLiteral("garage"))) return;
    const QString levelId = levelIdFor(scene);
    const BuildingBounds bounds = buildingBounds(scene, levelId);
    SceneBuilder b{scene, prompt};
    b.levelId = levelId;
    b.wallMat = existingWallMaterial(scene, levelId);
    b.floorMat = existingFloorMaterial(scene, levelId);
    b.roofMat = existingRoofMaterial(scene);
    addDetachedGarage(b, levelId, bounds.minX - 6.2, qMax(0.5, bounds.minZ + 1.0));
}

void addGardenEdit(PascalSceneData& scene, const QString& prompt)
{
    const QString levelId = levelIdFor(scene);
    const BuildingBounds bounds = buildingBounds(scene, levelId);
    const double W = bounds.maxW, D = bounds.maxD;
    const double ox = bounds.minX, oz = bounds.minZ;
    SceneBuilder b{scene, prompt};
    b.levelId = levelId;
    const QVector<QPointF> spots{
        QPointF(ox - 2.4, oz - 2.0), QPointF(ox + W + 2.4, oz - 2.0),
        QPointF(ox - 2.6, oz + D * 0.55), QPointF(ox + W + 2.2, oz + D + 1.8),
        QPointF(ox + W * 0.16, oz + D + 2.8), QPointF(ox + W * 0.84, oz + D + 2.6),
        QPointF(ox + W * 0.08, oz - 3.0), QPointF(ox + W * 0.9, oz - 2.8),
    };
    int idx = 0;
    for (const QPointF& p : spots) {
        bool blocked = false;
        for (const PascalNode& n : scene.nodes) {
            if (n.type == PascalNodeType::Tree && std::hypot(n.position.x - p.x(), n.position.z - p.y()) < 1.4) { blocked = true; break; }
            if ((n.extra.value(QStringLiteral("pool")).toBool() || n.extra.value(QStringLiteral("site")).toBool())
                && n.width > 0 && std::abs(n.position.x - p.x()) < n.width / 2.0 + 0.4
                && std::abs(n.position.z - p.y()) < n.depth / 2.0 + 0.4) { blocked = true; break; }
        }
        if (blocked) continue;
        addTree(scene, levelId, p.x(), p.y(), 0.95 + (idx % 3) * 0.2, idx + 3);
        ++idx;
    }
    for (int i = 0; i < 3; ++i)
        b.addItem(QStringLiteral("planter"), ox + W * 0.18 + i * 1.2, oz + D + 2.4, 0.0, 0.0, levelId);
    if (!hasNodeNamedContaining(scene, QStringLiteral("fence"))) {
        const double minX = ox - 7.0, maxX = ox + W + 7.0, minZ = oz - 6.0, maxZ = oz + D + 6.0;
        addFenceSegment(scene, levelId, QPointF(minX, minZ), QPointF(maxX, minZ));
        addFenceSegment(scene, levelId, QPointF(maxX, minZ), QPointF(maxX, maxZ));
        addFenceSegment(scene, levelId, QPointF(maxX, maxZ), QPointF(minX, maxZ));
        addFenceSegment(scene, levelId, QPointF(minX, maxZ), QPointF(minX, minZ));
    }
}

void addPatioEdit(PascalSceneData& scene, const QString& prompt)
{
    const QString levelId = levelIdFor(scene);
    const BuildingBounds bounds = buildingBounds(scene, levelId);
    SceneBuilder b{scene, prompt};
    b.levelId = levelId;
    const double pw = qMin(5.6, qMax(3.0, bounds.maxW * 0.38));
    const double px = qMin(bounds.maxX - pw / 2.0 - 0.5, bounds.maxX - pw / 2.0);
    const double pz = bounds.maxZ + 1.45;
    PascalNode deck;
    deck.type = PascalNodeType::Slab;
    deck.levelId = levelId;
    deck.name = QStringLiteral("Patio deck");
    deck.position = Vec3(px, 0.0, pz);
    deck.width = pw;
    deck.depth = 2.6;
    deck.height = 0.1;
    deck.thickness = 0.1;
    deck.material = QStringLiteral("oak_wood");
    deck.elevation = 0.06;
    deck.extra[QStringLiteral("site")] = true;
    deck.footprint = {QPointF(px - pw / 2, pz - 1.3), QPointF(px + pw / 2, pz - 1.3),
                      QPointF(px + pw / 2, pz + 1.3), QPointF(px - pw / 2, pz + 1.3)};
    addSceneNode(scene, deck);
    b.addItem(QStringLiteral("dining_table"), px, pz, 0.0, 0.0, levelId);
    for (double sx : {-0.55, 0.55}) {
        b.addItem(QStringLiteral("dining_chair"), px + sx, pz - 0.72, 0.0, 0.0, levelId);
        b.addItem(QStringLiteral("dining_chair"), px + sx, pz + 0.72, 180.0, 0.0, levelId);
    }
    b.addItem(QStringLiteral("patio_umbrella"), px + pw * 0.32, pz, 0.0, 0.0, levelId);
    b.addItem(QStringLiteral("sun_lounger"), px - pw * 0.32, pz + 0.5, 0.0, 0.0, levelId);
    if (prompt.contains(QStringLiteral("bbq")) || prompt.contains(QStringLiteral("barbecue")))
        b.addItem(QStringLiteral("bbq_grill"), px - pw * 0.4, pz - 0.8, 0.0, 0.0, levelId);
}

void addBalconyEdit(PascalSceneData& scene, const QString& prompt)
{
    const QString levelId = levelIdFor(scene);
    const BuildingBounds bounds = buildingBounds(scene, levelId);
    const double bx = bounds.minX + 2.4;
    const double bz = bounds.maxZ + 0.95;
    SceneBuilder b{scene, prompt};
    b.levelId = levelId;
    PascalNode balc;
    balc.type = PascalNodeType::Slab;
    balc.levelId = levelId;
    balc.name = QStringLiteral("Balcony");
    balc.position = Vec3(bx, 0.0, bz);
    balc.width = 4.2;
    balc.depth = 1.8;
    balc.height = 0.14;
    balc.thickness = 0.14;
    balc.material = QStringLiteral("concrete");
    balc.elevation = 0.06;
    balc.extra[QStringLiteral("site")] = true;
    balc.footprint = {QPointF(bx - 2.1, bounds.maxZ), QPointF(bx + 2.1, bounds.maxZ),
                      QPointF(bx + 2.1, bounds.maxZ + 1.8), QPointF(bx - 2.1, bounds.maxZ + 1.8)};
    addSceneNode(scene, balc);
    addFenceSegment(scene, levelId, QPointF(bx - 2.1, bounds.maxZ + 1.8), QPointF(bx + 2.1, bounds.maxZ + 1.8));
    addFenceSegment(scene, levelId, QPointF(bx - 2.1, bounds.maxZ), QPointF(bx - 2.1, bounds.maxZ + 1.8));
    addFenceSegment(scene, levelId, QPointF(bx + 2.1, bounds.maxZ), QPointF(bx + 2.1, bounds.maxZ + 1.8));
    b.addItem(QStringLiteral("lounge_chair"), bx - 0.8, bz, 0.0, 0.0, levelId);
    b.addItem(QStringLiteral("lounge_chair"), bx + 0.8, bz, 0.0, 0.0, levelId);
    b.addItem(QStringLiteral("side_table"), bx, bz, 0.0, 0.0, levelId);
}

bool addRoofEdit(PascalSceneData& scene)
{
    for (const PascalNode& n : scene.nodes)
        if (n.type == PascalNodeType::Roof) return false;
    const QString levelId = levelIdFor(scene);
    const BuildingBounds bounds = buildingBounds(scene, levelId);
    const double levelHeight = levelHeightFor(scene, levelId);
    const double W = bounds.maxW, D = bounds.maxD;
    const double ox = bounds.minX, oz = bounds.minZ;
    PascalNode roof;
    roof.type = PascalNodeType::Roof;
    roof.levelId = levelId;
    roof.name = QStringLiteral("Pitched roof");
    roof.roofType = QStringLiteral("gable");
    roof.pitch = 30.0;
    roof.overhang = 0.45;
    roof.elevation = levelHeight;
    roof.position = Vec3(ox + W / 2.0, 0.0, oz + D / 2.0);
    roof.width = W + 0.9;
    roof.depth = D + 0.9;
    roof.height = (D / 2.0 + roof.overhang) * std::tan(degToRad(roof.pitch)) * 0.85;
    roof.material = existingRoofMaterial(scene);
    roof.footprint = {QPointF(ox - 0.45, oz - 0.45), QPointF(ox + W + 0.45, oz - 0.45),
                      QPointF(ox + W + 0.45, oz + D + 0.45), QPointF(ox - 0.45, oz + D + 0.45)};
    addSceneNode(scene, roof);
    return true;
}

bool addStoreyEdit(PascalSceneData& scene, const QString& prompt)
{
    if (scene.levels.isEmpty()) return false;
    const PascalLevel top = scene.levels.last();
    const QString topId = top.id;
    int maxLevel = 0;
    const QRegularExpression re(QStringLiteral("^level-(\\d+)$"));
    for (const PascalLevel& l : scene.levels) {
        const QRegularExpressionMatch m = re.match(l.id);
        if (m.hasMatch()) maxLevel = qMax(maxLevel, m.captured(1).toInt());
    }
    PascalLevel next;
    next.id = QStringLiteral("level-%1").arg(maxLevel + 1);
    next.name = top.name == QStringLiteral("Ground floor") ? QStringLiteral("Upper floor") : QStringLiteral("Level %1").arg(scene.levels.size() + 1);
    next.elevation = top.elevation + top.height;
    next.height = top.height;
    next.visible = true;

    QHash<QString, QString> wallIdMap;
    QVector<PascalNode> newNodes;
    for (const PascalNode& n : scene.nodes) {
        if (n.levelId != topId) continue;
        if (n.type == PascalNodeType::Roof) continue;
        if (n.type == PascalNodeType::Stair) continue;
        if (n.type == PascalNodeType::Site || n.type == PascalNodeType::Tree || n.type == PascalNodeType::Fence) continue;
        PascalNode copy = n;
        copy.id.clear();
        copy.levelId = next.id;
        copy.parentId.clear();
        if (copy.type == PascalNodeType::Room) copy.name = QStringLiteral("Upper ") + copy.name;
        if (copy.type == PascalNodeType::Wall) {
            const QString oldId = n.id;
            const QString newId = sceneNextId(scene, QStringLiteral("wall"));
            copy.id = newId;
            scene.nodes.append(copy);
            wallIdMap.insert(oldId, newId);
            continue;
        }
        if (copy.extra.contains(QStringLiteral("wallId"))) {
            const QString oldWall = copy.extra.value(QStringLiteral("wallId")).toString();
            copy.extra[QStringLiteral("wallId")] = wallIdMap.value(oldWall, oldWall);
        }
        newNodes.append(copy);
    }
    for (const PascalNode& n : newNodes)
        addSceneNode(scene, n);

    bool movedRoof = false;
    for (int i = 0; i < scene.nodes.size(); ++i) {
        PascalNode& n = scene.nodes[i];
        if (n.type == PascalNodeType::Roof && n.levelId == topId) {
            n.levelId = next.id;
            movedRoof = true;
        }
    }
    scene.levels.append(next);
    if (!movedRoof) {
        scene.activeLevel = scene.levels.size() - 1;
        addRoofEdit(scene);
    }
    scene.activeLevel = scene.levels.size() - 1;

    bool hasStair = false;
    for (const PascalNode& n : scene.nodes)
        if (n.type == PascalNodeType::Stair) { hasStair = true; break; }
    if (!hasStair) {
        const QString groundId = scene.levels.first().id;
        const BuildingBounds bounds = buildingBounds(scene, groundId);
        PascalNode stair;
        stair.type = PascalNodeType::Stair;
        stair.levelId = groundId;
        stair.name = QStringLiteral("Main staircase");
        stair.position = Vec3(bounds.minX + 1.0, 0.0, bounds.minZ + bounds.maxD * 0.5);
        stair.width = 1.1;
        stair.depth = 3.2;
        stair.height = top.height;
        stair.segments = 16;
        stair.material = QStringLiteral("oak_wood");
        stair.extra[QStringLiteral("toLevel")] = next.id;
        addSceneNode(scene, stair);
    }
    Q_UNUSED(prompt);
    return true;
}

bool removeTopStorey(PascalSceneData& scene)
{
    if (scene.levels.size() <= 1) return false;
    const PascalLevel top = scene.levels.last();
    PascalNode roofCopy;
    bool haveRoof = false;
    for (const PascalNode& n : scene.nodes) {
        if (n.levelId == top.id && n.type == PascalNodeType::Roof && !n.extra.value(QStringLiteral("canopy")).toBool()) {
            roofCopy = n;
            haveRoof = true;
            break;
        }
    }
    for (int i = scene.nodes.size() - 1; i >= 0; --i)
        if (scene.nodes.at(i).levelId == top.id) scene.nodes.removeAt(i);
    scene.levels.removeLast();
    scene.activeLevel = qBound(0, scene.activeLevel, int(scene.levels.size()) - 1);
    const PascalLevel& newTop = scene.levels.last();
    if (haveRoof) {
        roofCopy.id.clear();
        roofCopy.levelId = newTop.id;
        roofCopy.elevation = newTop.height;
        addSceneNode(scene, roofCopy);
    }
    if (scene.levels.size() == 1) {
        for (int i = scene.nodes.size() - 1; i >= 0; --i)
            if (scene.nodes.at(i).type == PascalNodeType::Stair) scene.nodes.removeAt(i);
    }
    return true;
}

void scaleScene(PascalSceneData& scene, double factor)
{
    const QString levelId = levelIdFor(scene);
    const BuildingBounds bounds = buildingBounds(scene, levelId);
    const double cx = bounds.valid ? (bounds.minX + bounds.maxX) / 2.0 : 0.0;
    const double cz = bounds.valid ? (bounds.minZ + bounds.maxZ) / 2.0 : 0.0;
    for (PascalNode& n : scene.nodes) {
        if (n.type == PascalNodeType::Site) {
            n.width *= factor;
            n.depth *= factor;
            continue;
        }
        n.position.x = cx + (n.position.x - cx) * factor;
        n.position.z = cz + (n.position.z - cz) * factor;
        n.start = QPointF(cx + (n.start.x() - cx) * factor, cz + (n.start.y() - cz) * factor);
        n.end = QPointF(cx + (n.end.x() - cx) * factor, cz + (n.end.y() - cz) * factor);
        for (QPointF& p : n.footprint)
            p = QPointF(cx + (p.x() - cx) * factor, cz + (p.y() - cz) * factor);
        n.width *= factor;
        n.depth *= factor;
        if (n.type == PascalNodeType::Room) {
            n.area = (n.area > 0.0 ? n.area : n.width * n.depth) * factor * factor;
            if (n.footprint.size() >= 3) {
                double area = 0.0;
                for (int i = 0; i < n.footprint.size(); ++i) {
                    const QPointF& a = n.footprint.at(i);
                    const QPointF& b = n.footprint.at((i + 1) % n.footprint.size());
                    area += a.x() * b.y() - b.x() * a.y();
                }
                n.area = std::abs(area) * 0.5;
            }
        }
        if (n.type == PascalNodeType::Roof) {
            n.height = n.roofType == QStringLiteral("flat") ? n.height : n.height * factor;
        }
    }
}

void applyStylePalette(PascalSceneData& scene, const QString& style)
{
    const Palette pal = paletteForStyle(style);
    for (PascalNode& n : scene.nodes) {
        if (n.type == PascalNodeType::Wall) n.material = pal.wall;
        else if (n.type == PascalNodeType::Room) n.material = pal.floor;
        else if (n.type == PascalNodeType::Roof && !n.extra.value(QStringLiteral("canopy")).toBool()) {
            n.material = pal.roof;
            n.roofType = pal.roofType;
            if (n.roofType == QStringLiteral("flat")) n.height = 0.35;
        }
    }
}

void setWallMaterial(PascalSceneData& scene, const QString& material)
{
    for (PascalNode& n : scene.nodes)
        if (n.type == PascalNodeType::Wall) n.material = material;
}

void setFloorMaterial(PascalSceneData& scene, const QString& material)
{
    for (PascalNode& n : scene.nodes)
        if (n.type == PascalNodeType::Room) n.material = material;
}

void setRoofMaterial(PascalSceneData& scene, const QString& material, const QString& roofType = QString())
{
    for (PascalNode& n : scene.nodes) {
        if (n.type != PascalNodeType::Roof || n.extra.value(QStringLiteral("canopy")).toBool()) continue;
        n.material = material;
        if (!roofType.isEmpty()) {
            n.roofType = roofType;
            if (roofType == QStringLiteral("flat")) n.height = 0.35;
        }
    }
}

bool addWindowEdit(PascalSceneData& scene)
{
    const QString levelId = levelIdFor(scene);
    const QString wallId = [&]() {
        QString bestId;
        double bestLen = 0.0;
        for (const PascalNode& n : scene.nodes) {
            if (n.type != PascalNodeType::Wall || n.levelId != levelId) continue;
            if (n.wallType != QStringLiteral("exterior")) continue;
            const double len = std::hypot(n.end.x() - n.start.x(), n.end.y() - n.start.y());
            if (len > bestLen) { bestLen = len; bestId = n.id; }
        }
        return bestId;
    }();
    const PascalNode* wall = nullptr;
    for (const PascalNode& n : scene.nodes)
        if (n.id == wallId) { wall = &n; break; }
    if (!wall || wall->locked) return false;
    const QPointF a = wall->start, b = wall->end;
    const QPointF pos = a + (b - a) * 0.35;
    const double angle = radToDeg(std::atan2(b.y() - a.y(), b.x() - a.x()));
    addSceneOpening(scene, levelId, PascalNodeType::Window, wall->id, pos, angle, 1.4, 1.4, 0.9,
                    QStringLiteral("glass"), QStringLiteral("Window"), true);
    return true;
}

bool addDoorEdit(PascalSceneData& scene)
{
    const QString levelId = levelIdFor(scene);
    QString wallId;
    double bestLen = 0.0;
    for (const PascalNode& n : scene.nodes) {
        if (n.type != PascalNodeType::Wall || n.levelId != levelId) continue;
        if (n.wallType != QStringLiteral("exterior")) continue;
        const double len = std::hypot(n.end.x() - n.start.x(), n.end.y() - n.start.y());
        if (len > bestLen) { bestLen = len; wallId = n.id; }
    }
    const PascalNode* wall = nullptr;
    for (const PascalNode& n : scene.nodes)
        if (n.id == wallId) { wall = &n; break; }
    if (!wall || wall->locked) return false;
    const QPointF a = wall->start, b = wall->end;
    const QPointF pos = a + (b - a) * 0.65;
    const double angle = radToDeg(std::atan2(b.y() - a.y(), b.x() - a.x()));
    addSceneOpening(scene, levelId, PascalNodeType::Door, wall->id, pos, angle, 0.95, 2.1, 0.0,
                    QStringLiteral("oak_wood"), QStringLiteral("Door"), true);
    return true;
}

bool addFurnitureEdit(PascalSceneData& scene, const QString& itemId, const QString& levelId, const QString& prompt)
{
    const PascalNode* room = nullptr;
    double bestArea = -1.0;
    for (const PascalNode& n : scene.nodes) {
        if (n.type != PascalNodeType::Room || n.levelId != levelId) continue;
        const double area = n.area > 0.0 ? n.area : n.width * n.depth;
        if (area > bestArea) { bestArea = area; room = &n; }
    }
    SceneBuilder b{scene, prompt};
    b.levelId = levelId;
    const double cx = room ? room->position.x : 0.0;
    const double cz = room ? room->position.z : 0.0;
    double px = cx, pz = cz;
    if (room && room->footprint.size() >= 3) {
        double sx = 0, sz = 0;
        for (const QPointF& p : room->footprint) { sx += p.x(); sz += p.y(); }
        px = sx / room->footprint.size();
        pz = sz / room->footprint.size();
    }
    const bool wallItem = itemId == QStringLiteral("tv") || itemId == QStringLiteral("whiteboard")
        || itemId == QStringLiteral("mirror") || itemId == QStringLiteral("art_frame");
    if (wallItem && room) {
        double topZ = 1e9;
        for (const QPointF& p : room->footprint) topZ = qMin(topZ, p.y());
        if (topZ < 1e8) pz = topZ + 0.25;
    }
    b.addItem(itemId, px, pz, 0.0, wallItem ? 0.9 : 0.0, levelId);
    return true;
}

QString furnitureKeywordToId(const QString& prompt)
{
    const QString l = lowerPrompt(prompt);
    if (l.contains(QStringLiteral("wall art")) || l.contains(QStringLiteral("art frame")) || l.contains(QStringLiteral("painting")))
        return QStringLiteral("art_frame");
    if (l.contains(QStringLiteral("pendant"))) return QStringLiteral("pendant");
    if (l.contains(QStringLiteral("nightstand")) || l.contains(QStringLiteral("bedside table"))) return QStringLiteral("nightstand");
    if (l.contains(QStringLiteral("side table"))) return QStringLiteral("side_table");
    if (l.contains(QStringLiteral("stool"))) return QStringLiteral("stool");
    if (l.contains(QStringLiteral("bean bag"))) return QStringLiteral("bean_bag");
    if (l.contains(QStringLiteral("sideboard"))) return QStringLiteral("sideboard");
    if (l.contains(QStringLiteral("tv unit"))) return QStringLiteral("tv_unit");
    if (l.contains(QStringLiteral("cabinet"))) return QStringLiteral("cabinet");
    if (l.contains(QStringLiteral("sink unit")) || l.contains(QStringLiteral("kitchen sink"))) return QStringLiteral("sink_unit");
    if (l.contains(QStringLiteral("wash basin")) || l.contains(QStringLiteral("basin"))) return QStringLiteral("sink");
    if (l.contains(QStringLiteral("stove"))) return QStringLiteral("stove");
    if (l.contains(QStringLiteral("printer"))) return QStringLiteral("printer");
    if (l.contains(QStringLiteral("whiteboard"))) return QStringLiteral("whiteboard");
    if (l.contains(QStringLiteral("patio umbrella")) || l.contains(QStringLiteral("umbrella"))) return QStringLiteral("patio_umbrella");
    if (l.contains(QStringLiteral("sun lounger")) || l.contains(QStringLiteral("lounger"))) return QStringLiteral("sun_lounger");
    if (l.contains(QStringLiteral("coffee table"))) return QStringLiteral("coffee_table");
    if (l.contains(QStringLiteral("dining table"))) return QStringLiteral("dining_table");
    if (l.contains(QStringLiteral("meeting table")) || l.contains(QStringLiteral("conference table"))) return QStringLiteral("meeting_table");
    if (l.contains(QStringLiteral("cafe table"))) return QStringLiteral("cafe_table");
    if (l.contains(QStringLiteral("reception desk"))) return QStringLiteral("reception_desk");
    if (l.contains(QStringLiteral("office chair"))) return QStringLiteral("office_chair");
    if (l.contains(QStringLiteral("armchair"))) return QStringLiteral("armchair");
    if (l.contains(QStringLiteral("sofa")) || l.contains(QStringLiteral("couch"))) return QStringLiteral("sofa");
    if (l.contains(QStringLiteral("bookshelf")) || l.contains(QStringLiteral("bookcase"))) return QStringLiteral("bookshelf");
    if (l.contains(QStringLiteral("wardrobe"))) return QStringLiteral("wardrobe");
    if (l.contains(QStringLiteral("bathtub")) || l.contains(QStringLiteral("bath tub"))) return QStringLiteral("bathtub");
    if (l.contains(QStringLiteral("shower"))) return QStringLiteral("shower");
    if (l.contains(QStringLiteral("toilet"))) return QStringLiteral("toilet");
    if (l.contains(QStringLiteral("fridge")) || l.contains(QStringLiteral("refrigerator"))) return QStringLiteral("fridge");
    if (l.contains(QStringLiteral("island"))) return QStringLiteral("island");
    if (l.contains(QStringLiteral("counter"))) return QStringLiteral("counter");
    if (l.contains(QStringLiteral("desk"))) return QStringLiteral("desk");
    if (l.contains(QStringLiteral("dining chair")) || l.contains(QStringLiteral("chair"))) return QStringLiteral("dining_chair");
    if (l.contains(QStringLiteral("double bed"))) return QStringLiteral("bed_double");
    if (l.contains(QStringLiteral("bed"))) return QStringLiteral("bed_double");
    if (l.contains(QStringLiteral("rug"))) return QStringLiteral("rug");
    if (l.contains(QStringLiteral("floor lamp")) || l.contains(QStringLiteral("lamp"))) return QStringLiteral("floor_lamp");
    if (l.contains(QStringLiteral("fireplace"))) return QStringLiteral("fireplace");
    if (l.contains(QStringLiteral("mirror"))) return QStringLiteral("mirror");
    if (l.contains(QStringLiteral("tv")) || l.contains(QStringLiteral("television"))) return QStringLiteral("tv");
    if (l.contains(QStringLiteral("plant"))) return QStringLiteral("plant");
    if (l.contains(QStringLiteral("bench"))) return QStringLiteral("bench");
    if (l.contains(QStringLiteral("table"))) return QStringLiteral("dining_table");
    return QString();
}

QString roomTypeFromKeyword(const QString& kw)
{
    if (kw == QStringLiteral("master bedroom")) return QStringLiteral("master");
    if (kw == QStringLiteral("bedroom")) return QStringLiteral("bedroom");
    if (kw == QStringLiteral("bathroom") || kw == QStringLiteral("toilet") || kw == QStringLiteral("restroom")) return QStringLiteral("bathroom");
    if (kw == QStringLiteral("kitchenette")) return QStringLiteral("kitchenette");
    if (kw == QStringLiteral("kitchen")) return QStringLiteral("kitchen");
    if (kw == QStringLiteral("living room")) return QStringLiteral("living");
    if (kw == QStringLiteral("lounge")) return QStringLiteral("lounge");
    if (kw == QStringLiteral("dining room") || kw == QStringLiteral("dining")) return QStringLiteral("dining");
    if (kw == QStringLiteral("study")) return QStringLiteral("study");
    if (kw == QStringLiteral("office")) return QStringLiteral("office");
    if (kw == QStringLiteral("meeting room") || kw == QStringLiteral("conference room")) return QStringLiteral("meeting");
    if (kw == QStringLiteral("storage room") || kw == QStringLiteral("storage") || kw == QStringLiteral("laundry room") || kw == QStringLiteral("laundry")) return QStringLiteral("storage");
    if (kw == QStringLiteral("classroom")) return QStringLiteral("classroom");
    if (kw == QStringLiteral("gym")) return QStringLiteral("lounge");
    if (kw == QStringLiteral("retail space") || kw == QStringLiteral("shop")) return QStringLiteral("retail");
    if (kw == QStringLiteral("workspace")) return QStringLiteral("workspace");
    if (kw == QStringLiteral("studio")) return QStringLiteral("studio");
    return QStringLiteral("bedroom");
}

QSizeF roomSizeFromKeyword(const QString& kw)
{
    if (kw == QStringLiteral("master bedroom")) return QSizeF(4.4, 4.4);
    if (kw == QStringLiteral("bedroom")) return QSizeF(3.6, 4.0);
    if (kw == QStringLiteral("bathroom") || kw == QStringLiteral("toilet") || kw == QStringLiteral("restroom")) return QSizeF(2.5, 3.0);
    if (kw == QStringLiteral("kitchen") || kw == QStringLiteral("kitchenette")) return QSizeF(3.5, 4.0);
    if (kw == QStringLiteral("living room")) return QSizeF(5.0, 4.5);
    if (kw == QStringLiteral("lounge")) return QSizeF(4.2, 4.2);
    if (kw == QStringLiteral("dining") || kw == QStringLiteral("dining room")) return QSizeF(4.0, 3.8);
    if (kw == QStringLiteral("office")) return QSizeF(3.8, 3.8);
    if (kw == QStringLiteral("study")) return QSizeF(3.4, 3.6);
    if (kw == QStringLiteral("meeting room") || kw == QStringLiteral("conference room")) return QSizeF(4.5, 4.2);
    if (kw == QStringLiteral("storage room") || kw == QStringLiteral("storage") || kw == QStringLiteral("laundry room") || kw == QStringLiteral("laundry")) return QSizeF(2.8, 3.0);
    if (kw == QStringLiteral("classroom")) return QSizeF(5.5, 5.0);
    if (kw == QStringLiteral("gym")) return QSizeF(4.5, 4.0);
    if (kw == QStringLiteral("retail space") || kw == QStringLiteral("shop")) return QSizeF(5.0, 4.5);
    if (kw == QStringLiteral("workspace")) return QSizeF(5.0, 4.5);
    if (kw == QStringLiteral("studio")) return QSizeF(4.5, 4.5);
    return QSizeF(3.6, 4.0);
}

bool pointInFootprint(const QPointF& p, const PascalNode& room)
{
    if (room.footprint.size() >= 3) {
        bool inside = false;
        for (int i = 0, j = room.footprint.size() - 1; i < room.footprint.size(); j = i++) {
            const QPointF& a = room.footprint.at(i);
            const QPointF& b = room.footprint.at(j);
            if (((a.y() > p.y()) != (b.y() > p.y()))
                && (p.x() < (b.x() - a.x()) * (p.y() - a.y()) / (b.y() - a.y() + 1e-12) + a.x()))
                inside = !inside;
        }
        return inside;
    }
    return qAbs(p.x() - room.position.x) <= room.width / 2.0
        && qAbs(p.y() - room.position.z) <= room.depth / 2.0;
}

double distanceToRoom(const QPointF& p, const PascalNode& room)
{
    if (pointInFootprint(p, room)) return 0.0;
    double minX = 1e9, maxX = -1e9, minZ = 1e9, maxZ = -1e9;
    if (room.footprint.size() >= 3) {
        for (const QPointF& f : room.footprint) {
            minX = qMin(minX, f.x()); maxX = qMax(maxX, f.x());
            minZ = qMin(minZ, f.y()); maxZ = qMax(maxZ, f.y());
        }
    } else {
        minX = room.position.x - room.width / 2.0; maxX = room.position.x + room.width / 2.0;
        minZ = room.position.z - room.depth / 2.0; maxZ = room.position.z + room.depth / 2.0;
    }
    const double dx = p.x() < minX ? minX - p.x() : (p.x() > maxX ? p.x() - maxX : 0.0);
    const double dz = p.y() < minZ ? minZ - p.y() : (p.y() > maxZ ? p.y() - maxZ : 0.0);
    return std::hypot(dx, dz);
}

const PascalNode* roomNearPoint(const PascalSceneData& scene, const QString& levelId, const QPointF& p, double maxDistance = 3.0)
{
    const PascalNode* best = nullptr;
    double bestDist = maxDistance + 1e-6;
    for (const PascalNode& n : scene.nodes) {
        if (n.type != PascalNodeType::Room || !n.visible) continue;
        if (!levelId.isEmpty() && n.levelId != levelId) continue;
        const double d = distanceToRoom(p, n);
        if (d < bestDist) { bestDist = d; best = &n; }
    }
    if (best) return best;
    for (const PascalNode& n : scene.nodes) {
        if (n.type != PascalNodeType::Room || !n.visible) continue;
        const double d = distanceToRoom(p, n);
        if (d < bestDist) { bestDist = d; best = &n; }
    }
    return best;
}

struct RoomBounds { double minX = 1e9, maxX = -1e9, minZ = 1e9, maxZ = -1e9; bool valid = false; };

RoomBounds boundsOfRoom(const PascalNode& room)
{
    RoomBounds b;
    if (room.footprint.size() >= 3) {
        for (const QPointF& p : room.footprint) {
            b.minX = qMin(b.minX, p.x()); b.maxX = qMax(b.maxX, p.x());
            b.minZ = qMin(b.minZ, p.y()); b.maxZ = qMax(b.maxZ, p.y());
        }
        b.valid = b.maxX > b.minX + 0.2 && b.maxZ > b.minZ + 0.2;
    } else if (room.width > 0.2 && room.depth > 0.2) {
        b.minX = room.position.x - room.width / 2.0; b.maxX = room.position.x + room.width / 2.0;
        b.minZ = room.position.z - room.depth / 2.0; b.maxZ = room.position.z + room.depth / 2.0;
        b.valid = true;
    }
    return b;
}

const PascalNode* nearestWallTo(const PascalSceneData& scene, const QString& levelId, const QPointF& p,
                               QPointF* projection = nullptr, double* distanceOut = nullptr)
{
    const PascalNode* best = nullptr;
    double bestDist = 1e9;
    QPointF bestProj = p;
    for (const PascalNode& n : scene.nodes) {
        if (n.type != PascalNodeType::Wall || !n.visible) continue;
        if (!levelId.isEmpty() && n.levelId != levelId) continue;
        const QPointF ab = n.end - n.start;
        const double len2 = ab.x() * ab.x() + ab.y() * ab.y();
        if (len2 < 1e-6) continue;
        double t = ((p.x() - n.start.x()) * ab.x() + (p.y() - n.start.y()) * ab.y()) / len2;
        t = qBound(0.0, t, 1.0);
        const QPointF proj = n.start + ab * t;
        const double d = std::hypot(p.x() - proj.x(), p.y() - proj.y());
        if (d < bestDist) { bestDist = d; best = &n; bestProj = proj; }
    }
    if (projection) *projection = bestProj;
    if (distanceOut) *distanceOut = bestDist;
    return best;
}

QString materialForColorWords(const QString& l)
{
    if (l.contains(QStringLiteral("brick"))) return QStringLiteral("brick");
    if (l.contains(QStringLiteral("oak")) || l.contains(QStringLiteral("wood")) || l.contains(QStringLiteral("timber")))
        return QStringLiteral("oak_wood");
    if (l.contains(QStringLiteral("walnut"))) return QStringLiteral("walnut");
    if (l.contains(QStringLiteral("marble"))) return QStringLiteral("marble");
    if (l.contains(QStringLiteral("stainless")) || l.contains(QStringLiteral("steel")) || l.contains(QStringLiteral("silver")))
        return QStringLiteral("stainless");
    if (l.contains(QStringLiteral("white"))) return QStringLiteral("plaster_white");
    if (l.contains(QStringLiteral("beige")) || l.contains(QStringLiteral("warm")) || l.contains(QStringLiteral("cream")))
        return QStringLiteral("warm_beige");
    if (l.contains(QStringLiteral("sage")) || l.contains(QStringLiteral("green"))) return QStringLiteral("sage_green");
    if (l.contains(QStringLiteral("blue")) || l.contains(QStringLiteral("slate")) || l.contains(QStringLiteral("navy")))
        return QStringLiteral("slate_blue");
    if (l.contains(QStringLiteral("terracotta")) || l.contains(QStringLiteral("orange")) || l.contains(QStringLiteral("rust")))
        return QStringLiteral("terracotta");
    if (l.contains(QStringLiteral("charcoal")) || l.contains(QStringLiteral("black")) || l.contains(QStringLiteral("dark")))
        return QStringLiteral("charcoal");
    if (l.contains(QStringLiteral("concrete")) || l.contains(QStringLiteral("grey")) || l.contains(QStringLiteral("gray")))
        return QStringLiteral("concrete");
    return QString();
}

QString addMarkedFurniture(PascalSceneData& scene, const QString& itemId, const PascalMarkedSpot& mark,
                           const PascalNode* room, const QString& levelId)
{
    const PascalCatalogItem* item = pascalCatalogItem(itemId);
    if (!item) return QString();
    double px = mark.plan.x(), pz = mark.plan.y();
    const RoomBounds roomBounds = room ? boundsOfRoom(*room) : RoomBounds{};
    auto clampToRoom = [&](double& x, double& z) {
        if (!roomBounds.valid) return;
        const double minPx = roomBounds.minX + item->width / 2.0 + 0.12;
        const double maxPx = roomBounds.maxX - item->width / 2.0 - 0.12;
        const double minPz = roomBounds.minZ + item->depth / 2.0 + 0.12;
        const double maxPz = roomBounds.maxZ - item->depth / 2.0 - 0.12;
        if (minPx <= maxPx) x = qBound(minPx, x, maxPx);
        if (minPz <= maxPz) z = qBound(minPz, z, maxPz);
    };
    clampToRoom(px, pz);
    double rotation = 0.0;
    QPointF wallProj;
    double wallDist = 1e9;
    const PascalNode* wall = nearestWallTo(scene, levelId, QPointF(px, pz), &wallProj, &wallDist);
    const bool wallItem = itemId == QStringLiteral("tv") || itemId == QStringLiteral("whiteboard")
        || itemId == QStringLiteral("mirror") || itemId == QStringLiteral("art_frame")
        || itemId == QStringLiteral("bookshelf") || itemId == QStringLiteral("wardrobe")
        || itemId == QStringLiteral("sideboard") || itemId == QStringLiteral("tv_unit")
        || itemId == QStringLiteral("cabinet");
    const bool alignToWall = wall && wallDist < 1.5
        && (wallItem || itemId == QStringLiteral("sofa") || itemId == QStringLiteral("desk")
            || itemId == QStringLiteral("bed_double") || itemId == QStringLiteral("bed_single")
            || itemId == QStringLiteral("dining_table") || itemId == QStringLiteral("sideboard"));
    if (alignToWall) {
        rotation = radToDeg(std::atan2(wall->end.y() - wall->start.y(), wall->end.x() - wall->start.x()));
        if (wallItem) {
            const QPointF normal(-(wall->end.y() - wall->start.y()), wall->end.x() - wall->start.x());
            const double nlen = std::hypot(normal.x(), normal.y());
            if (nlen > 1e-6) {
                QPointF n(normal.x() / nlen, normal.y() / nlen);
                QPointF centroid = room ? QPointF(room->position.x, room->position.z) : QPointF(px, pz);
                if (room && room->footprint.size() >= 3) {
                    centroid = QPointF(0, 0);
                    for (const QPointF& fp : room->footprint) centroid += fp;
                    centroid /= double(room->footprint.size());
                }
                if ((centroid.x() - wallProj.x()) * n.x() + (centroid.y() - wallProj.y()) * n.y() < 0.0)
                    n = -n;
                px = wallProj.x() + n.x() * (item->depth / 2.0 + 0.08);
                pz = wallProj.y() + n.y() * (item->depth / 2.0 + 0.08);
            }
        }
    } else {
        auto overlapsExisting = [&](double cx, double cz) {
            for (const PascalNode& n : scene.nodes) {
                if (n.type != PascalNodeType::Furniture || !n.visible) continue;
                if (!levelId.isEmpty() && n.levelId != levelId) continue;
                const double minDist = qMax(0.3, (qMin(item->width, item->depth) + qMin(n.width, n.depth)) * 0.5);
                if (std::hypot(cx - n.position.x, cz - n.position.z) < minDist) return true;
            }
            return false;
        };
        if (overlapsExisting(px, pz)) {
            const QVector<QPointF> offsets = {
                QPointF(0.55, 0.0), QPointF(-0.55, 0.0), QPointF(0.0, 0.55), QPointF(0.0, -0.55),
                QPointF(0.5, 0.5), QPointF(-0.5, 0.5), QPointF(0.5, -0.5), QPointF(-0.5, -0.5)
            };
            for (const QPointF& off : offsets) {
                double nx = px + off.x(), nz = pz + off.y();
                clampToRoom(nx, nz);
                if (!overlapsExisting(nx, nz)) { px = nx; pz = nz; break; }
            }
        }
    }
    double baseOffset = 0.0;
    if (itemId == QStringLiteral("tv") || itemId == QStringLiteral("mirror")
        || itemId == QStringLiteral("art_frame") || itemId == QStringLiteral("whiteboard"))
        baseOffset = 0.9;
    else if (itemId == QStringLiteral("pendant")) {
        double lh = 3.0;
        for (const PascalLevel& l : scene.levels)
            if (l.id == levelId) { lh = l.height; break; }
        baseOffset = qMax(0.6, lh - 0.55);
    }
    SceneBuilder b{scene, QString()};
    b.levelId = levelId;
    return b.addItem(itemId, px, pz, rotation, baseOffset, levelId);
}

bool addMarkedOpening(PascalSceneData& scene, const PascalMarkedSpot& mark, bool door, const QString& l)
{
    const QString levelId = mark.levelId.isEmpty() ? levelIdFor(scene) : mark.levelId;
    const PascalNode* wall = nullptr;
    if (!mark.targetId.isEmpty()) {
        for (const PascalNode& n : scene.nodes)
            if (n.id == mark.targetId && n.type == PascalNodeType::Wall) { wall = &n; break; }
    }
    QPointF proj = mark.plan;
    if (!wall) {
        double dist = 1e9;
        wall = nearestWallTo(scene, levelId, mark.plan, &proj, &dist);
        if (wall && dist > 5.0) wall = nullptr;
    }
    if (!wall || wall->locked) return false;
    const QPointF a = wall->start, b = wall->end;
    const double length = std::hypot(b.x() - a.x(), b.y() - a.y());
    if (length < 0.6) return false;
    const bool large = l.contains(QStringLiteral("large")) || l.contains(QStringLiteral("big"))
        || l.contains(QStringLiteral("wide")) || l.contains(QStringLiteral("sliding"))
        || l.contains(QStringLiteral("floor to ceiling")) || l.contains(QStringLiteral("floor-to-ceiling"));
    const bool small = l.contains(QStringLiteral("small")) || l.contains(QStringLiteral("narrow"));
    double width = door ? 0.95 : (large ? 2.2 : (small ? 0.9 : 1.4));
    double height = door ? 2.1 : (large ? 1.9 : (small ? 1.1 : 1.4));
    width = qMin(width, qMax(0.6, length - 0.5));
    if (width < 0.5) return false;
    const QPointF u((b.x() - a.x()) / length, (b.y() - a.y()) / length);
    double s = (mark.plan.x() - a.x()) * u.x() + (mark.plan.y() - a.y()) * u.y();
    s = qBound(width / 2.0 + 0.25, s, length - width / 2.0 - 0.25);
    const QPointF pos(a.x() + u.x() * s, a.y() + u.y() * s);
    const double angle = radToDeg(std::atan2(u.y(), u.x()));
    const double sill = door ? 0.0 : (l.contains(QStringLiteral("tall")) ? 0.45 : 0.9);
    if (!door) height = qMin(height, qMax(0.6, wall->height - sill - 0.2));
    const QString wallId = wall->id;
    const QString wallLevelId = wall->levelId;
    const QString wallType = wall->wallType;
    addSceneOpening(scene, wallLevelId, door ? PascalNodeType::Door : PascalNodeType::Window, wallId,
                    pos, angle, width, height, sill, door ? QStringLiteral("oak_wood") : QStringLiteral("glass"),
                    door ? QStringLiteral("Door") : QStringLiteral("Window"), wallType == QStringLiteral("exterior"));
    for (int i = scene.nodes.size() - 1; i >= 0; --i) {
        const PascalNode& n = scene.nodes.at(i);
        if (n.type != PascalNodeType::Furniture || !n.visible) continue;
        if (n.itemType != QStringLiteral("tv") && n.itemType != QStringLiteral("art_frame")
            && n.itemType != QStringLiteral("mirror") && n.itemType != QStringLiteral("whiteboard"))
            continue;
        if (!n.levelId.isEmpty() && !wallLevelId.isEmpty() && n.levelId != wallLevelId) continue;
        const QPointF rel(n.position.x - a.x(), n.position.z - a.y());
        const double along = rel.x() * u.x() + rel.y() * u.y();
        const double perp = std::abs(rel.x() * u.y() - rel.y() * u.x());
        if (perp > 0.6) continue;
        if (along < s - width / 2.0 - n.width / 2.0 - 0.15
            || along > s + width / 2.0 + n.width / 2.0 + 0.15)
            continue;
        const double ny0 = n.position.y;
        const double ny1 = n.position.y + n.height;
        if (ny1 < sill - 0.1 || ny0 > sill + height + 0.1) continue;
        scene.nodes.removeAt(i);
    }
    return true;
}

QString displayRoomName(const QString& kw, int count)
{
    QString base;
    if (kw == QStringLiteral("master bedroom")) base = QStringLiteral("Master bedroom");
    else if (kw == QStringLiteral("bedroom")) base = QStringLiteral("Bedroom");
    else if (kw == QStringLiteral("bathroom") || kw == QStringLiteral("toilet") || kw == QStringLiteral("restroom")) base = QStringLiteral("Bathroom");
    else if (kw == QStringLiteral("kitchenette")) base = QStringLiteral("Kitchenette");
    else if (kw == QStringLiteral("kitchen")) base = QStringLiteral("Kitchen");
    else if (kw == QStringLiteral("living room")) base = QStringLiteral("Living room");
    else if (kw == QStringLiteral("lounge")) base = QStringLiteral("Lounge");
    else if (kw == QStringLiteral("dining") || kw == QStringLiteral("dining room")) base = QStringLiteral("Dining room");
    else if (kw == QStringLiteral("office")) base = QStringLiteral("Office");
    else if (kw == QStringLiteral("study")) base = QStringLiteral("Study");
    else if (kw == QStringLiteral("meeting room") || kw == QStringLiteral("conference room")) base = QStringLiteral("Meeting room");
    else if (kw == QStringLiteral("laundry") || kw == QStringLiteral("laundry room")) base = QStringLiteral("Laundry room");
    else if (kw == QStringLiteral("storage") || kw == QStringLiteral("storage room")) base = QStringLiteral("Storage room");
    else if (kw == QStringLiteral("classroom")) base = QStringLiteral("Classroom");
    else if (kw == QStringLiteral("gym")) base = QStringLiteral("Gym");
    else if (kw == QStringLiteral("retail space") || kw == QStringLiteral("shop")) base = QStringLiteral("Retail space");
    else if (kw == QStringLiteral("workspace")) base = QStringLiteral("Workspace");
    else if (kw == QStringLiteral("studio")) base = QStringLiteral("Studio");
    else base = QStringLiteral("Room");
    return count > 1 ? QStringLiteral("%1 %2").arg(base).arg(count) : base;
}

} // namespace

QString applyPromptEdit(PascalDocument* doc, const QString& prompt)
{
    if (!doc) return QString();
    const QString l = lowerPrompt(prompt);
    if (l.isEmpty()) return doc->summaryText();
    if (doc->nodes().isEmpty()) return generatePlan(doc, prompt);

    const QString explicitType = detectTemplateExplicit(l);
    const bool rebuildWord = QRegularExpression(QStringLiteral("\\b(rebuild|regenerate|start over|from scratch|new design|completely redesign|redesign the (?:whole|entire)|reset the design|new plan)\\b")).match(l).hasMatch();
    const bool startsWithAdd = QRegularExpression(QStringLiteral("^\\s*(add|include|put|install|remove|delete|paint|change|turn|make it|give it|move|attach)\\b")).match(l).hasMatch();
    const bool creationVerb = QRegularExpression(QStringLiteral("\\b(create|design|plan|build|generate|make|redesign|new)\\b")).match(l).hasMatch();
    if (rebuildWord || (!explicitType.isEmpty() && explicitType != doc->scene().buildingType && !startsWithAdd && creationVerb))
        return generatePlan(doc, prompt);

    PascalSceneData scene = doc->scene();
    const QString levelId = levelIdFor(scene);
    const double levelHeight = levelHeightFor(scene, levelId);
    QStringList changes;

    // Storeys
    const bool singleStorey = QRegularExpression(QStringLiteral("\\b(single[- ]storey|single[- ]story|one[- ]storey|one[- ]floor|remove (?:the )?upper (?:floor|storey|story|level)|remove (?:the )?(?:second|top) floor|only one floor)\\b")).match(l).hasMatch();
    if (singleStorey) {
        if (removeTopStorey(scene)) changes << QStringLiteral("removed upper floor");
    } else if (QRegularExpression(QStringLiteral("\\b(add|another|second|third|extra|more)\\b.{0,24}\\b(floor|storey|story|level)\\b|\\b(two[- ]storey|two[- ]story|2[- ]storey|duplex|second floor|another storey|another floor)\\b")).match(l).hasMatch()) {
        if (addStoreyEdit(scene, prompt)) changes << QStringLiteral("added upper floor");
    }

    // Removals
    auto removeWhere = [&](const std::function<bool(const PascalNode&)>& pred, const QString& label) {
        int removed = 0;
        for (int i = scene.nodes.size() - 1; i >= 0; --i) {
            if (pred(scene.nodes.at(i))) { scene.nodes.removeAt(i); ++removed; }
        }
        if (removed > 0) changes << label;
        return removed > 0;
    };
    if (QRegularExpression(QStringLiteral("\\b(remove|delete|get rid of|without|no)\\b.{0,30}\\bpool\\b")).match(l).hasMatch()) {
        removeWhere([](const PascalNode& n) { return n.extra.value(QStringLiteral("pool")).toBool() || n.name.toLower().contains(QStringLiteral("pool")); }, QStringLiteral("removed pool"));
    }
    if (QRegularExpression(QStringLiteral("\\b(remove|delete|get rid of|without|no)\\b.{0,30}\\b(trees?|plants?)\\b")).match(l).hasMatch()) {
        removeWhere([](const PascalNode& n) { return n.type == PascalNodeType::Tree; }, QStringLiteral("removed trees"));
    }
    if (QRegularExpression(QStringLiteral("\\b(remove|delete|get rid of|without|no)\\b.{0,30}\\bgarage\\b")).match(l).hasMatch()) {
        removeWhere([](const PascalNode& n) { return n.name.toLower().contains(QStringLiteral("garage")) || n.itemType == QStringLiteral("car"); }, QStringLiteral("removed garage"));
    }
    if (QRegularExpression(QStringLiteral("\\b(remove|delete|no|without)\\b.{0,24}\\broof\\b")).match(l).hasMatch()) {
        removeWhere([](const PascalNode& n) { return n.type == PascalNodeType::Roof; }, QStringLiteral("removed roof"));
    }
    if (QRegularExpression(QStringLiteral("\\b(remove|delete|get rid of)\\b.{0,30}\\b(sofa|couch|table|desk|chair|bed|plant|bookshelf|wardrobe|rug|fridge|bathtub|tv)\\b")).match(l).hasMatch()) {
        const QString kw = furnitureKeywordToId(l);
        if (!kw.isEmpty()) {
            bool removed = false;
            for (int i = scene.nodes.size() - 1; i >= 0; --i) {
                const PascalNode& n = scene.nodes.at(i);
                if (n.type == PascalNodeType::Furniture && (n.itemType == kw || n.name.toLower().contains(kw))) {
                    scene.nodes.removeAt(i);
                    removed = true;
                    break;
                }
            }
            if (removed) changes << QStringLiteral("removed %1").arg(kw);
        }
    }

    // Site additions
    if (QRegularExpression(QStringLiteral("\\b(add|include|install|create|put|want|need|with)\\b.{0,36}\\b(pool|swimming pool)\\b")).match(l).hasMatch()) {
        if (!hasPool(scene)) { addPoolEdit(scene, prompt); changes << QStringLiteral("added swimming pool"); }
    }
    if (QRegularExpression(QStringLiteral("\\b(add|include|build|create|want|need|with)\\b.{0,36}\\bgarage\\b")).match(l).hasMatch()) {
        if (!hasNodeNamedContaining(scene, QStringLiteral("garage"))) { addGarageEdit(scene, prompt); changes << QStringLiteral("added detached garage"); }
    }
    if (QRegularExpression(QStringLiteral("\\b(add|more|include|create|plant|want|need|with)\\b.{0,36}\\b(garden|trees?|landscap\\w*|yard|backyard|greenery)\\b")).match(l).hasMatch()) {
        addGardenEdit(scene, prompt);
        changes << QStringLiteral("added garden and trees");
    }
    if (QRegularExpression(QStringLiteral("\\b(add|include|build|create|want|need|with)\\b.{0,36}\\b(patio|terrace|deck|porch|veranda|bbq|barbecue|outdoor dining)\\b")).match(l).hasMatch()) {
        addPatioEdit(scene, prompt);
        changes << QStringLiteral("added patio deck");
    }
    if (QRegularExpression(QStringLiteral("\\b(add|include|create|want|need|with)\\b.{0,36}\\bbalcony\\b")).match(l).hasMatch()) {
        addBalconyEdit(scene, prompt);
        changes << QStringLiteral("added balcony");
    }
    if (QRegularExpression(QStringLiteral("\\b(add|put|include|create|want|need|with)\\b.{0,30}\\broof\\b")).match(l).hasMatch()
        && !QRegularExpression(QStringLiteral("\\b(remove|delete|no|without)\\b")).match(l).hasMatch()) {
        if (addRoofEdit(scene)) changes << QStringLiteral("added roof");
    }

    // Add rooms
    QRegularExpression addRoomRe(QStringLiteral(
        "\\b(?:add|create|include|build|put|need|want)\\s+(?:a|an|another|one\\s+more|one|new|second|third|extra|small|large|big|tiny|guest|master|ensuite|en-suite)?\\s*(?:[a-z-]+\\s+){0,1}?"
        "(bedroom|master\\s+bedroom|bathroom|toilet|restroom|kitchenette|kitchen|living\\s+room|lounge|dining\\s+room|dining|office|study|meeting\\s+room|conference\\s+room|storage\\s+room|storage|laundry\\s+room|laundry|classroom|gym|retail\\s+space|shop|workspace|studio)\\b"));
    QRegularExpressionMatch addRoomMatch = addRoomRe.match(l);
    if (addRoomMatch.hasMatch()) {
        const QString kw = addRoomMatch.captured(1);
        const QString type = roomTypeFromKeyword(kw);
        int existing = 0;
        for (const PascalNode& n : scene.nodes) {
            if (n.type == PascalNodeType::Room && n.roomType == type) ++existing;
            if (n.type == PascalNodeType::Room && n.name.toLower().contains(kw)) ++existing;
        }
        const QSizeF size = roomSizeFromKeyword(kw);
        const QString name = displayRoomName(kw, existing + 1);
        addAnnexRoom(scene, type, name, size.width(), size.height(), prompt);
        changes << QStringLiteral("added %1").arg(name);
    }

    // Openings
    if (QRegularExpression(QStringLiteral("\\b(add|more|extra|another|put|include|need|want)\\b.{0,24}\\bwindows?\\b")).match(l).hasMatch()) {
        const bool plural = l.contains(QStringLiteral("windows")) || l.contains(QStringLiteral("more windows")) || l.contains(QStringLiteral("extra windows"));
        int added = 0;
        if (addWindowEdit(scene)) ++added;
        if (plural && addWindowEdit(scene)) ++added;
        if (added > 0) changes << QStringLiteral("added %1 window%2").arg(added).arg(added == 1 ? QString() : QStringLiteral("s"));
    }
    if (QRegularExpression(QStringLiteral("\\b(add|another|extra|put|include|need|want)\\b.{0,24}\\bdoors?\\b")).match(l).hasMatch()
        && !QRegularExpression(QStringLiteral("\\b(remove|delete)\\b")).match(l).hasMatch()) {
        if (addDoorEdit(scene)) changes << QStringLiteral("added door");
    }

    // Add furniture
    if (QRegularExpression(QStringLiteral("\\b(add|put|include|place|need|want|bring in)\\b.{0,36}\\b(sofa|couch|armchair|coffee\\s+table|dining\\s+table|meeting\\s+table|conference\\s+table|cafe\\s+table|reception\\s+desk|table|desk|office\\s+chair|chair|bed|double\\s+bed|plant|bookshelf|bookcase|wardrobe|rug|lamp|floor\\s+lamp|tv|television|fridge|refrigerator|bathtub|shower|toilet|sink|counter|island|bench|mirror|fireplace)\\b")).match(l).hasMatch()) {
        const QString item = furnitureKeywordToId(l);
        if (!item.isEmpty() && addFurnitureEdit(scene, item, levelId, prompt)) {
            const PascalCatalogItem* ci = pascalCatalogItem(item);
            changes << QStringLiteral("added %1").arg(ci ? ci->name : item);
        }
    }

    // Scale
    if (QRegularExpression(QStringLiteral("\\b(make it bigger|make it larger|bigger|larger|expand|more space|more spacious|spacious|double the size|increase the size)\\b")).match(l).hasMatch()) {
        scaleScene(scene, 1.15);
        changes << QStringLiteral("expanded layout by 15%");
    } else if (QRegularExpression(QStringLiteral("\\b(make it smaller|smaller|compact|shrink|reduce the size|less space)\\b")).match(l).hasMatch()) {
        scaleScene(scene, 0.88);
        changes << QStringLiteral("reduced layout by 12%");
    }

    // Materials and style
    if (QRegularExpression(QStringLiteral("\\b(brick|white|beige|warm|sage|green|blue|slate|terracotta|orange|charcoal|black|dark|concrete)\\b.{0,16}\\b(walls?|facade|exterior|interior)\\b|\\bpaint\\b.{0,20}\\b(walls?|interior|facade)\\b")).match(l).hasMatch()) {
        QString mat;
        if (l.contains(QStringLiteral("brick"))) mat = QStringLiteral("brick");
        else if (l.contains(QStringLiteral("white"))) mat = QStringLiteral("plaster_white");
        else if (l.contains(QStringLiteral("beige")) || l.contains(QStringLiteral("warm"))) mat = QStringLiteral("warm_beige");
        else if (l.contains(QStringLiteral("sage")) || l.contains(QStringLiteral("green"))) mat = QStringLiteral("sage_green");
        else if (l.contains(QStringLiteral("blue")) || l.contains(QStringLiteral("slate"))) mat = QStringLiteral("slate_blue");
        else if (l.contains(QStringLiteral("terracotta")) || l.contains(QStringLiteral("orange"))) mat = QStringLiteral("terracotta");
        else if (l.contains(QStringLiteral("charcoal")) || l.contains(QStringLiteral("black")) || l.contains(QStringLiteral("dark"))) mat = QStringLiteral("charcoal");
        else if (l.contains(QStringLiteral("concrete"))) mat = QStringLiteral("concrete");
        if (!mat.isEmpty()) { setWallMaterial(scene, mat); changes << QStringLiteral("walls finished in %1").arg(mat); }
    }
    if (QRegularExpression(QStringLiteral("\\b(marble|concrete|wood|oak|hardwood|terracotta)\\b.{0,12}\\bfloors?\\b|\\bfloors?\\b.{0,12}\\b(marble|concrete|wood|oak|hardwood|terracotta)\\b")).match(l).hasMatch()) {
        QString mat;
        if (l.contains(QStringLiteral("marble"))) mat = QStringLiteral("marble");
        else if (l.contains(QStringLiteral("concrete"))) mat = QStringLiteral("concrete");
        else if (l.contains(QStringLiteral("terracotta"))) mat = QStringLiteral("terracotta");
        else mat = QStringLiteral("oak_wood");
        setFloorMaterial(scene, mat);
        changes << QStringLiteral("flooring set to %1").arg(mat);
    }
    if (QRegularExpression(QStringLiteral("\\b(slate|tile|terracotta|dark|flat|metal)\\b.{0,10}\\broof\\b|\\broof\\b.{0,14}\\b(slate|tile|terracotta|dark|flat|metal)\\b")).match(l).hasMatch()) {
        if (l.contains(QStringLiteral("flat"))) { setRoofMaterial(scene, existingRoofMaterial(scene), QStringLiteral("flat")); changes << QStringLiteral("flat roof"); }
        else if (l.contains(QStringLiteral("tile")) || l.contains(QStringLiteral("terracotta"))) { setRoofMaterial(scene, QStringLiteral("roof_tile")); changes << QStringLiteral("tile roof"); }
        else if (l.contains(QStringLiteral("slate")) || l.contains(QStringLiteral("dark")) || l.contains(QStringLiteral("metal"))) { setRoofMaterial(scene, QStringLiteral("roof_slate")); changes << QStringLiteral("slate roof"); }
    }
    if (QRegularExpression(QStringLiteral("\\b(industrial|scandinavian|mediterranean|japandi|traditional|luxury|contemporary|minimalist|modern)\\b")).match(l).hasMatch()
        && QRegularExpression(QStringLiteral("\\b(style|theme|look|vibe|make it|give it|moderni[sz]e|renovate|refresh|redesign)\\b")).match(l).hasMatch()) {
        const QString style = detectStyle(l);
        applyStylePalette(scene, style);
        changes << QStringLiteral("%1 style palette").arg(style);
    }

    if (changes.isEmpty()) {
        return QStringLiteral("No direct edit matched \"%1\". Try \"add a bedroom\", \"add a pool\", \"add a garage\", \"add a floor\", \"make it bigger\", \"remove roof\", or \"brick walls\".\n%2")
            .arg(prompt.trimmed(), doc->summaryText());
    }
    doc->setScene(scene, true);
    return QStringLiteral("Updated the plan: %1.\n%2").arg(changes.join(QStringLiteral(", ")), doc->summaryText());
}

QString applyPromptEditAt(PascalDocument* doc, const QString& prompt, const PascalMarkedSpot& mark)
{
    if (!doc) return QString();
    if (doc->nodes().isEmpty()) return generatePlan(doc, prompt);
    if (!mark.active) return applyPromptEdit(doc, prompt);
    const QString l = lowerPrompt(prompt);
    if (l.isEmpty()) return doc->summaryText();

    const bool rebuildWord = QRegularExpression(QStringLiteral("\\b(rebuild|regenerate|start over|from scratch|new design|completely redesign|redesign the (?:whole|entire)|reset the design|new plan)\\b")).match(l).hasMatch();
    if (rebuildWord) return generatePlan(doc, prompt);

    PascalSceneData scene = doc->scene();
    QString levelId = mark.levelId;
    bool levelExists = false;
    for (const PascalLevel& lv : scene.levels)
        if (lv.id == levelId) { levelExists = true; break; }
    if (!levelExists) levelId = levelIdFor(scene);

    const PascalNode* room = nullptr;
    if (!mark.roomId.isEmpty()) {
        for (const PascalNode& n : scene.nodes)
            if (n.id == mark.roomId && n.type == PascalNodeType::Room) { room = &n; break; }
    }
    if (!room) room = roomNearPoint(scene, levelId, mark.plan, 3.0);
    const QString where = room ? room->name : (mark.roomName.isEmpty() ? QStringLiteral("marked spot") : mark.roomName);

    int targetIndex = -1;
    if (!mark.targetId.isEmpty()) {
        for (int i = 0; i < scene.nodes.size(); ++i)
            if (scene.nodes.at(i).id == mark.targetId) { targetIndex = i; break; }
    }
    if (targetIndex < 0 && (mark.targetType == QStringLiteral("item") || mark.targetType == QStringLiteral("floor"))) {
        double bestDist = 1.4;
        for (int i = 0; i < scene.nodes.size(); ++i) {
            const PascalNode& n = scene.nodes.at(i);
            if (n.type != PascalNodeType::Furniture || !n.visible) continue;
            if (!levelId.isEmpty() && n.levelId != levelId) continue;
            const double d = std::hypot(n.position.x - mark.plan.x(), n.position.z - mark.plan.y());
            if (d < bestDist) { bestDist = d; targetIndex = i; }
        }
    }
    auto targetNode = [&]() -> const PascalNode* {
        return (targetIndex >= 0 && targetIndex < scene.nodes.size()) ? &scene.nodes.at(targetIndex) : nullptr;
    };

    auto finish = [&](const QStringList& changes) {
        doc->setScene(scene, true);
        return QStringLiteral("Updated at marked spot (%1): %2.\n%3")
            .arg(where, changes.join(QStringLiteral(", ")), doc->summaryText());
    };

    // Openings at the marked wall or nearest wall.
    const bool addWindowRe = QRegularExpression(QStringLiteral("\\b(add|put|place|install|include|want|need|give|more|extra|another)\\b.{0,30}\\bwindows?\\b")).match(l).hasMatch();
    if (addWindowRe && !QRegularExpression(QStringLiteral("\\b(remove|delete|no|without)\\b")).match(l).hasMatch()) {
        const bool plural = l.contains(QStringLiteral("windows")) || l.contains(QStringLiteral("more windows"));
        int added = addMarkedOpening(scene, mark, false, l) ? 1 : 0;
        if (plural && addMarkedOpening(scene, mark, false, l)) ++added;
        if (added > 0)
            return finish({QStringLiteral("added %1 window%2").arg(added).arg(added == 1 ? QString() : QStringLiteral("s"))});
    }
    const bool addDoorRe = QRegularExpression(QStringLiteral("\\b(add|put|place|install|include|want|need|give|another|extra)\\b.{0,30}\\bdoors?\\b")).match(l).hasMatch();
    if (addDoorRe && !QRegularExpression(QStringLiteral("\\b(remove|delete|no|without)\\b")).match(l).hasMatch()) {
        if (addMarkedOpening(scene, mark, true, l))
            return finish({QStringLiteral("added a door")});
    }

    // Furniture placed exactly at the mark.
    const bool addVerb = QRegularExpression(QStringLiteral("^\\s*(add|put|place|install|include|bring|give|hang|set)\\b")).match(l).hasMatch()
        || QRegularExpression(QStringLiteral("\\b(here|right here|at this spot|at the mark|in this spot|at this location|this spot)\\b")).match(l).hasMatch();
    const QString itemId = furnitureKeywordToId(l);
    if (addVerb && !itemId.isEmpty()
        && !QRegularExpression(QStringLiteral("\\b(window|door|pool|garage|garden|tree|trees|patio|balcony|roof|room|bedroom|kitchen|bathroom|office|storey|story)\\b")).match(l).hasMatch()) {
        const QString added = addMarkedFurniture(scene, itemId, mark, room, levelId);
        if (!added.isEmpty()) {
            const PascalCatalogItem* ci = pascalCatalogItem(itemId);
            return finish({QStringLiteral("added %1").arg(ci ? ci->name : itemId)});
        }
    }
    if (addVerb && (itemId == QStringLiteral("floor_lamp") || itemId == QStringLiteral("pendant") || itemId == QStringLiteral("table_lamp"))) {
        const QString added = addMarkedFurniture(scene, itemId, mark, room, levelId);
        if (!added.isEmpty()) {
            const PascalCatalogItem* ci = pascalCatalogItem(itemId);
            return finish({QStringLiteral("added %1").arg(ci ? ci->name : itemId)});
        }
    }

    // Lighting at the mark.
    if (QRegularExpression(QStringLiteral("\\b(brighter|brighten|more light|more lights|add lights?|add lighting|lighting|illuminat\\w*|well lit)\\b")).match(l).hasMatch()) {
        double lh = levelHeightFor(scene, levelId);
        SceneBuilder b{scene, prompt};
        b.levelId = levelId;
        if (room) {
            QPointF center(room->position.x, room->position.z);
            if (room->footprint.size() >= 3) {
                center = QPointF(0, 0);
                for (const QPointF& fp : room->footprint) center += fp;
                center /= double(room->footprint.size());
            }
            const RoomBounds rb = boundsOfRoom(*room);
            const bool wide = rb.valid && qMax(rb.maxX - rb.minX, rb.maxZ - rb.minZ) > 4.6;
            const double base = qMax(0.45, lh - 0.55);
            if (wide) {
                const bool alongX = (rb.maxX - rb.minX) >= (rb.maxZ - rb.minZ);
                const double off = alongX ? (rb.maxX - rb.minX) * 0.22 : (rb.maxZ - rb.minZ) * 0.22;
                b.addItem(QStringLiteral("pendant"), center.x() - (alongX ? off : 0.0), center.y() - (alongX ? 0.0 : off), 0.0, base, levelId);
                b.addItem(QStringLiteral("pendant"), center.x() + (alongX ? off : 0.0), center.y() + (alongX ? 0.0 : off), 0.0, base, levelId);
            } else {
                b.addItem(QStringLiteral("pendant"), center.x(), center.y(), 0.0, base, levelId);
            }
            return finish({QStringLiteral("added ceiling lighting")});
        }
        b.addItem(QStringLiteral("floor_lamp"), mark.plan.x(), mark.plan.y(), 0.0, 0.0, levelId);
        return finish({QStringLiteral("added a floor lamp")});
    }

    // Paint / finish at the marked element.
    const QString material = materialForColorWords(l);
    const bool paintVerb = QRegularExpression(QStringLiteral("\\b(paint|painted|colour|color|finish|stain|turn|make it|change|repaint|refinish)\\b")).match(l).hasMatch();
    if (!material.isEmpty() && paintVerb) {
        const bool wallWord = l.contains(QStringLiteral("wall"));
        const bool floorWord = QRegularExpression(QStringLiteral("\\bfloor|flooring|tiles?\\b")).match(l).hasMatch();
        if (wallWord || (!floorWord && (mark.targetType == QStringLiteral("wall") || l.contains(QStringLiteral("room"))))) {
            const bool allRoomWalls = QRegularExpression(QStringLiteral("\\b(walls|this room|the room|whole room|entire room)\\b")).match(l).hasMatch();
            int painted = 0;
            if (allRoomWalls && room) {
                const RoomBounds rb = boundsOfRoom(*room);
                for (PascalNode& n : scene.nodes) {
                    if (n.type != PascalNodeType::Wall || n.levelId != room->levelId || !n.visible) continue;
                    const QPointF mid((n.start.x() + n.end.x()) / 2.0, (n.start.y() + n.end.y()) / 2.0);
                    if (!rb.valid || (mid.x() >= rb.minX - 0.7 && mid.x() <= rb.maxX + 0.7
                                      && mid.y() >= rb.minZ - 0.7 && mid.y() <= rb.maxZ + 0.7)) {
                        n.material = material;
                        ++painted;
                    }
                }
            }
            if (painted == 0) {
                const PascalNode* wall = nullptr;
                if (const PascalNode* tn = targetNode())
                    if (tn->type == PascalNodeType::Wall) wall = tn;
                if (!wall) wall = nearestWallTo(scene, levelId, mark.plan);
                if (wall) {
                    for (PascalNode& n : scene.nodes)
                        if (n.id == wall->id) { n.material = material; ++painted; break; }
                }
            }
            if (painted > 0)
                return finish({QStringLiteral("painted %1 wall%2 %3").arg(painted).arg(painted == 1 ? QString() : QStringLiteral("s"), material)});
        }
        if (floorWord && room) {
            for (PascalNode& n : scene.nodes)
                if (n.id == room->id) { n.material = material; break; }
            return finish({QStringLiteral("set %1 floor to %2").arg(where, material)});
        }
        if (const PascalNode* tn = targetNode()) {
            if (tn->type == PascalNodeType::Furniture || tn->type == PascalNodeType::Door
                || tn->type == PascalNodeType::Window || tn->type == PascalNodeType::Wall
                || tn->type == PascalNodeType::Roof) {
                const QString name = tn->name;
                for (PascalNode& n : scene.nodes)
                    if (n.id == tn->id) { n.material = material; break; }
                return finish({QStringLiteral("changed %1 finish to %2").arg(name, material)});
            }
        }
    }

    // Resize / duplicate / remove the marked element.
    if (const PascalNode* tn = targetNode()) {
        const bool bigger = QRegularExpression(QStringLiteral("\\b(make it bigger|make it larger|bigger|larger|expand|increase the size|double the size|wider)\\b")).match(l).hasMatch();
        const bool smaller = QRegularExpression(QStringLiteral("\\b(make it smaller|smaller|compact|shrink|reduce the size|narrower)\\b")).match(l).hasMatch();
        if ((bigger || smaller) && (tn->type == PascalNodeType::Furniture || tn->type == PascalNodeType::Door
                                    || tn->type == PascalNodeType::Window || tn->type == PascalNodeType::Column)) {
            const double f = bigger ? 1.15 : 0.88;
            const QString name = tn->name;
            for (PascalNode& n : scene.nodes) {
                if (n.id != tn->id) continue;
                n.width = qMax(0.15, n.width * f);
                if (n.type == PascalNodeType::Furniture) {
                    n.depth = qMax(0.15, n.depth * f);
                    n.height = qMax(0.1, n.height * f);
                } else if (n.type == PascalNodeType::Window) {
                    n.height = qMax(0.4, n.height * f);
                }
                break;
            }
            return finish({QStringLiteral("%1 %2").arg(bigger ? QStringLiteral("enlarged") : QStringLiteral("shrunk"), name)});
        }
        if (QRegularExpression(QStringLiteral("\\b(duplicate|copy|clone)\\b")).match(l).hasMatch()
            && (tn->type == PascalNodeType::Furniture || tn->type == PascalNodeType::Door || tn->type == PascalNodeType::Window)) {
            PascalNode copy = *tn;
            copy.id.clear();
            copy.position.x += qMax(0.35, copy.width * 0.65);
            if (copy.type == PascalNodeType::Door || copy.type == PascalNodeType::Window) copy.name += QStringLiteral(" copy");
            addSceneNode(scene, copy);
            return finish({QStringLiteral("duplicated %1").arg(tn->name)});
        }
        if (QRegularExpression(QStringLiteral("\\b(remove|delete|get rid of|take out|clear)\\b")).match(l).hasMatch()
            && (tn->type == PascalNodeType::Furniture || tn->type == PascalNodeType::Door || tn->type == PascalNodeType::Window)) {
            const QString name = tn->name;
            scene.nodes.removeAt(targetIndex);
            return finish({QStringLiteral("removed %1").arg(name)});
        }
    }

    // "Make this room bigger / smaller" scales the marked room footprint around its centre.
    if (room && QRegularExpression(QStringLiteral("\\b(make this room bigger|make this room larger|bigger room|larger room|expand this room|make this room smaller|smaller room|shrink this room|compact this room)\\b")).match(l).hasMatch()) {
        const double f = l.contains(QStringLiteral("smaller")) || l.contains(QStringLiteral("shrink")) || l.contains(QStringLiteral("compact")) ? 0.9 : 1.1;
        const QString roomId = room->id;
        QPointF center(room->position.x, room->position.z);
        if (room->footprint.size() >= 3) {
            center = QPointF(0, 0);
            for (const QPointF& fp : room->footprint) center += fp;
            center /= double(room->footprint.size());
        }
        for (PascalNode& n : scene.nodes) {
            if (n.id != roomId) continue;
            for (QPointF& fp : n.footprint) fp = center + (fp - center) * f;
            n.width *= f; n.depth *= f; n.area *= f * f;
            n.position = Vec3(center.x(), n.position.y, center.y());
            break;
        }
        return finish({QStringLiteral("%1 room %2").arg(where, f > 1.0 ? QStringLiteral("expanded") : QStringLiteral("reduced"))});
    }

    const QString fallback = applyPromptEdit(doc, prompt);
    if (fallback.startsWith(QStringLiteral("No direct edit matched"))) {
        return QStringLiteral("No direct edit matched \"%1\" at the marked spot in %2. Try \"add a plant here\", \"add a floor lamp here\", \"add a window here\", \"paint this wall sage green\", or \"make this room brighter\".")
            .arg(prompt.trimmed(), where);
    }
    return QStringLiteral("At marked spot (%1): %2").arg(where, fallback);
}

QStringList pascalMarkSuggestions(const PascalMarkedSpot& mark, const PascalDocument* doc)
{
    Q_UNUSED(doc);
    if (!mark.active) return {};
    const QString type = mark.targetType;
    if (type == QStringLiteral("wall"))
        return {QStringLiteral("Add a window here"), QStringLiteral("Paint this wall sage green"),
                QStringLiteral("Add wall art here"), QStringLiteral("Make this room brighter")};
    if (type == QStringLiteral("item"))
        return {QStringLiteral("Make it bigger"), QStringLiteral("Change its colour blue"),
                QStringLiteral("Duplicate it"), QStringLiteral("Remove it")};
    if (type == QStringLiteral("door") || type == QStringLiteral("window"))
        return {QStringLiteral("Make it bigger"), QStringLiteral("Change its colour oak wood"),
                QStringLiteral("Duplicate it"), QStringLiteral("Remove it")};
    return {QStringLiteral("Add a plant here"), QStringLiteral("Add a floor lamp here"),
            QStringLiteral("Add a window here"), QStringLiteral("Make this room brighter")};
}

} // namespace lazycoder::pascal
