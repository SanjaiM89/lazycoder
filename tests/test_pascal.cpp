#include <QtTest>

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QDoubleSpinBox>
#include <QFile>
#include <QFileInfo>
#include <QLineEdit>
#include <QImage>
#include <QLabel>
#include <QListWidget>
#include <QPainter>
#include <QTabWidget>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScopeGuard>
#include <QSet>
#include <QSignalSpy>
#include <QStackedWidget>
#include <QTemporaryDir>
#include <QToolButton>
#include <QTreeWidget>

#include "core/paths.h"
#include "core/settings.h"
#include "core/theme.h"
#include "pascal/PascalDocument.h"
#include "pascal/PascalMapWidget.h"
#include "pascal/PascalOpenMap.h"
#include "pascal/PascalPage.h"
#include "pascal/PascalPlanGenerator.h"
#include "pascal/PascalViewport.h"
#include "ui/mainwindow.h"

using namespace lazycoder;
using namespace lazycoder::pascal;

namespace lazycoder {

struct MainWindowPerfProbe {
    static bool maybeOpenPascal(MainWindow& w, const QString& prompt) { return w.maybeOpenPascalForPrompt(prompt); }
    static int sessionCount(MainWindow& w) { return w.store_ ? int(w.store_->sessions().size()) : 0; }
    static QString activeSession(MainWindow& w) { return w.activeSessionId_; }
    static QWidget* currentPage(MainWindow& w) { return w.pages_ ? w.pages_->currentWidget() : nullptr; }
    static Session* session(MainWindow& w, const QString& id) { return w.store_ ? w.store_->find(id) : nullptr; }
};

} // namespace lazycoder

namespace {

int countType(const PascalDocument& doc, PascalNodeType type)
{
    int n = 0;
    for (const PascalNode& node : doc.nodes())
        if (node.type == type) ++n;
    return n;
}

bool hasMaterial(const PascalDocument& doc, PascalNodeType type, const QString& material)
{
    for (const PascalNode& node : doc.nodes())
        if (node.type == type && node.material == material) return true;
    return false;
}

bool hasPool(const PascalDocument& doc)
{
    for (const PascalNode& node : doc.nodes())
        if (node.extra.value(QStringLiteral("pool")).toBool() || node.name.toLower().contains(QStringLiteral("pool"))) return true;
    return false;
}

QString shotDir()
{
    return qEnvironmentVariable("PASCAL_SHOT_DIR");
}

void saveShot(QWidget* widget, const QString& name)
{
    const QString dir = shotDir();
    if (dir.isEmpty() || !widget) return;
    QDir().mkpath(dir);
    widget->grab().save(dir + QLatin1Char('/') + name);
}


void writeFakeMapTile(const QString& cacheDir, int zoom, int x, int y)
{
    const QString dir = QDir(cacheDir).filePath(QStringLiteral("%1/%2").arg(zoom).arg(x));
    QDir().mkpath(dir);
    QImage image(256, 256, QImage::Format_RGB32);
    QPainter p(&image);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.fillRect(image.rect(), ((x + y) % 2 == 0) ? QColor(QStringLiteral("#e8e4d8")) : QColor(QStringLiteral("#e2ded2")));
    p.setPen(Qt::NoPen);
    p.setBrush(QColor(QStringLiteral("#cfe3c4")));
    p.drawRoundedRect(QRectF(16, 22, 86, 72), 7, 7);
    p.drawRoundedRect(QRectF(152, 150, 82, 66), 7, 7);
    p.setBrush(QColor(QStringLiteral("#b9daee")));
    p.drawRect(QRectF(0, 206, 256, 22));
    p.setPen(QPen(QColor(QStringLiteral("#ffffff")), 16, Qt::SolidLine, Qt::SquareCap));
    p.drawLine(QPointF(0, 128), QPointF(256, 128));
    p.drawLine(QPointF(128, 0), QPointF(128, 256));
    p.setPen(QPen(QColor(QStringLiteral("#f2c96d")), 6));
    p.drawLine(QPointF(0, 128), QPointF(256, 128));
    p.setPen(QPen(QColor(QStringLiteral("#ffffff")), 8));
    p.drawLine(QPointF(0, 64), QPointF(256, 64));
    p.drawLine(QPointF(0, 192), QPointF(256, 192));
    p.drawLine(QPointF(64, 0), QPointF(64, 256));
    p.drawLine(QPointF(192, 0), QPointF(192, 256));
    p.setPen(Qt::NoPen);
    p.setBrush(QColor(QStringLiteral("#d5d0c3")));
    for (int row = 0; row < 2; ++row) {
        for (int col = 0; col < 2; ++col)
            p.drawRoundedRect(QRectF(72 + col * 64, 70 + row * 64, 42, 44), 3, 3);
    }
    p.setBrush(QColor(QStringLiteral("#c9c3b5")));
    p.drawRoundedRect(QRectF(28, 116, 28, 24), 2, 2);
    p.drawRoundedRect(QRectF(200, 116, 28, 24), 2, 2);
    QFont f = p.font();
    f.setPixelSize(12);
    f.setWeight(QFont::DemiBold);
    p.setFont(f);
    p.setPen(QColor(QStringLiteral("#525866")));
    p.drawText(QRectF(10, 8, 236, 20), Qt::AlignLeft | Qt::AlignVCenter,
               QStringLiteral("OpenMap tile %1/%2/%3").arg(zoom).arg(x).arg(y));
    p.end();
    image.save(QDir(dir).filePath(QStringLiteral("%1.png").arg(y)), "PNG");
}

} // namespace

class TestPascal : public QObject {
    Q_OBJECT
private slots:
    void intentDetection()
    {
        const QVector<QPair<QString, bool>> cases{
            {QStringLiteral("Design a 3-bedroom modern house with a garden"), true},
            {QStringLiteral("plan a small cafe layout with 8 tables"), true},
            {QStringLiteral("architecture for a two-storey office building"), true},
            {QStringLiteral("create a floor plan for a clinic"), true},
            {QStringLiteral("Design a luxury villa with a pool"), true},
            {QStringLiteral("open LazyCoder Studio"), true},
            {QStringLiteral("draw the floorplan of my apartment"), true},
            {QStringLiteral("refactor the API architecture of the backend"), false},
            {QStringLiteral("plan the sprint tickets"), false},
            {QStringLiteral("fix the login bug"), false},
            {QStringLiteral("design a logo for my startup"), false},
            {QStringLiteral("help me plan the database schema"), false},
            {QStringLiteral("improve the tool call UI"), false},
        };
        for (const auto& c : cases) {
            const PascalIntentResult r = detectPascalIntent(c.first);
            QVERIFY2(r.matched == c.second, qPrintable(QStringLiteral("Unexpected intent for: %1").arg(c.first)));
        }
        QCOMPARE(detectPascalIntent(QStringLiteral("Design a boutique cafe with a patio")).suggestedTemplate, QStringLiteral("cafe"));
        QCOMPARE(detectPascalIntent(QStringLiteral("Design a modern office")).suggestedTemplate, QStringLiteral("office"));
        QCOMPARE(detectPascalIntent(QStringLiteral("Design a family house")).suggestedTemplate, QStringLiteral("house"));
        QCOMPARE(detectPascalIntent(QStringLiteral("open LazyCoder Studio")).category, QStringLiteral("studio"));
    }

    void planGeneration()
    {
        PascalDocument doc;
        const QString summary = generatePlan(&doc, QStringLiteral("Design a modern 3-bedroom family house with a garden, patio and pool"));
        QVERIFY(summary.contains(QStringLiteral("LazyCoder Studio")));
        QVERIFY(doc.scene().name.contains(QStringLiteral("house"), Qt::CaseInsensitive));
        QVERIFY(countType(doc, PascalNodeType::Room) >= 8);
        QVERIFY(countType(doc, PascalNodeType::Wall) >= 10);
        QVERIFY(countType(doc, PascalNodeType::Door) >= 5);
        QVERIFY(countType(doc, PascalNodeType::Window) >= 8);
        QVERIFY(countType(doc, PascalNodeType::Furniture) >= 25);
        QVERIFY(countType(doc, PascalNodeType::Roof) >= 1);
        QVERIFY(hasPool(doc));
        QVERIFY(countType(doc, PascalNodeType::Tree) >= 4);
        QVERIFY(doc.stats().floorArea > 80.0);
        QVERIFY(doc.stats().levels == 1);
        // Openings reference existing walls.
        for (const PascalNode& n : doc.nodes()) {
            if (n.type != PascalNodeType::Door && n.type != PascalNodeType::Window) continue;
            const QString wallId = n.extra.value(QStringLiteral("wallId")).toString();
            QVERIFY2(!wallId.isEmpty(), qPrintable(n.name));
            QVERIFY2(doc.node(wallId) != nullptr, qPrintable(n.name));
        }

        const QString twoStorey = generatePlan(&doc, QStringLiteral("Design a two-storey modern house with 4 bedrooms"));
        QVERIFY(twoStorey.contains(QStringLiteral("levels")));
        QCOMPARE(doc.stats().levels, 2);
        QVERIFY(countType(doc, PascalNodeType::Stair) >= 1);
        QCOMPARE(countType(doc, PascalNodeType::Roof), 1);

        generatePlan(&doc, QStringLiteral("Design a luxury two-storey villa with a pool, garden and 6 bedrooms"));
        QCOMPARE(doc.stats().levels, 2);
        QVERIFY(hasPool(doc));
        QVERIFY(countType(doc, PascalNodeType::Room) >= 18);

        const QVector<QString> prompts{
            QStringLiteral("Design a boutique cafe with a bar, dining area, kitchen and outdoor patio"),
            QStringLiteral("Design a modern open-plan office with meeting rooms, reception and pantry"),
            QStringLiteral("Design a modern medical clinic with 4 consult rooms, waiting area and pharmacy"),
            QStringLiteral("Design a modern school with 3 classrooms, science lab, library and cafeteria"),
            QStringLiteral("Design a modern retail boutique store with display floor and stockroom"),
            QStringLiteral("Design a creative studio workspace with an open studio, meeting room and kitchenette"),
            QStringLiteral("Design a modern city apartment with 2 bedrooms and an open living space"),
        };
        for (const QString& prompt : prompts) {
            const QString out = generatePlan(&doc, prompt);
            QVERIFY(!out.isEmpty());
            QVERIFY2(doc.stats().rooms >= 4, qPrintable(prompt));
            QVERIFY2(doc.stats().walls >= 8, qPrintable(prompt));
            QVERIFY2(doc.stats().doors >= 2, qPrintable(prompt));
            QVERIFY2(doc.stats().windows >= 3, qPrintable(prompt));
            QVERIFY2(doc.stats().items >= 8, qPrintable(prompt));
        }
        generatePlan(&doc, QStringLiteral("Design a boutique cafe with a bar, dining area, kitchen and outdoor patio"));
        QCOMPARE(doc.scene().buildingType, QStringLiteral("cafe"));
        bool hasDining = false;
        for (const PascalNode& n : doc.nodes())
            if (n.type == PascalNodeType::Room && n.roomType == QStringLiteral("dining_cafe")) hasDining = true;
        QVERIFY(hasDining);
    }

    void documentEditingUndoRoundtripExports()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        PascalDocument doc;
        doc.reset();
        QCOMPARE(doc.levels().size(), 1);
        PascalNode room;
        room.type = PascalNodeType::Room;
        room.name = QStringLiteral("Test room");
        room.roomType = QStringLiteral("living");
        room.position = Vec3(3.0, 0.0, 2.0);
        room.width = 6.0;
        room.depth = 4.0;
        room.height = 3.0;
        room.area = 24.0;
        room.material = QStringLiteral("oak_wood");
        room.footprint = {QPointF(0, 0), QPointF(6, 0), QPointF(6, 4), QPointF(0, 4)};
        const QString id = doc.addNode(room);
        QVERIFY(!id.isEmpty());
        QCOMPARE(doc.nodes().size(), 1);
        QCOMPARE(doc.stats().rooms, 1);
        QVERIFY(qAbs(doc.stats().floorArea - 24.0) < 0.01);

        doc.selectNode(id);
        QVERIFY(doc.selectedNode() != nullptr);
        PascalNode edited = *doc.selectedNode();
        edited.name = QStringLiteral("Renamed room");
        edited.material = QStringLiteral("marble");
        QVERIFY(doc.updateNode(edited));
        QCOMPARE(doc.node(id)->name, QStringLiteral("Renamed room"));
        QVERIFY(doc.canUndo());
        QVERIFY(doc.undo());
        QCOMPARE(doc.node(id)->name, QStringLiteral("Test room"));
        QVERIFY(doc.redo());
        QCOMPARE(doc.node(id)->name, QStringLiteral("Renamed room"));

        const QString dupId = doc.duplicateNode(id);
        QVERIFY(!dupId.isEmpty());
        QCOMPARE(doc.nodes().size(), 2);
        QVERIFY(doc.removeNode(dupId));
        QCOMPARE(doc.nodes().size(), 1);

        PascalNode locked = *doc.node(id);
        locked.locked = true;
        QVERIFY(doc.updateNode(locked));
        PascalNode blocked = *doc.node(id);
        blocked.name = QStringLiteral("Should not change");
        QVERIFY(!doc.updateNode(blocked));
        QCOMPARE(doc.node(id)->name, QStringLiteral("Renamed room"));
        PascalNode unlocked = *doc.node(id);
        unlocked.locked = false;
        QVERIFY(doc.updateNode(unlocked));

        const QString levelId = doc.addLevel(QStringLiteral("Upper floor"), 3.0, 3.0);
        QVERIFY(!levelId.isEmpty());
        QCOMPARE(doc.levels().size(), 2);
        doc.setActiveLevel(1);
        QCOMPARE(doc.activeLevel().name, QStringLiteral("Upper floor"));
        QVERIFY(doc.removeLevel(1));
        QCOMPARE(doc.levels().size(), 1);

        PascalEnvironment env = doc.environment();
        env.cutaway = true;
        env.xray = true;
        env.showGrid = false;
        env.sunTime = 17.5;
        env.skyPreset = QStringLiteral("golden");
        doc.setEnvironment(env, true);
        QVERIFY(doc.environment().cutaway);
        QCOMPARE(doc.environment().sunTime, 17.5);

        const QString jsonPath = dir.filePath(QStringLiteral("scene.json"));
        QString error;
        QVERIFY2(doc.saveToFile(jsonPath, &error), qPrintable(error));
        QVERIFY(QFileInfo(jsonPath).size() > 100);
        PascalDocument loaded;
        QVERIFY2(loaded.loadFromFile(jsonPath, &error), qPrintable(error));
        QCOMPARE(loaded.nodes().size(), doc.nodes().size());
        QCOMPARE(loaded.levels().size(), doc.levels().size());
        QCOMPARE(loaded.scene().name, doc.scene().name);
        QVERIFY(loaded.environment().cutaway);
        QCOMPARE(loaded.node(id)->material, QStringLiteral("marble"));
        QVERIFY(loaded.loadFromFile(dir.filePath(QStringLiteral("missing.json")), &error) == false);
        QVERIFY(!error.isEmpty());

        const QString obj = doc.exportObj();
        QVERIFY(obj.contains(QStringLiteral("v ")));
        QVERIFY(obj.contains(QStringLiteral("f ")));
        QVERIFY(obj.contains(QStringLiteral("o ")));
        const QString svg = doc.exportSvg();
        QVERIFY(svg.contains(QStringLiteral("<svg")));
        QVERIFY(svg.contains(QStringLiteral("LazyCoder Studio")));
        QVERIFY(svg.contains(QStringLiteral("Renamed room")));

        PascalNode wall;
        wall.type = PascalNodeType::Wall;
        wall.start = QPointF(0, 0);
        wall.end = QPointF(5, 0);
        wall.height = 3.0;
        wall.thickness = 0.2;
        wall.material = QStringLiteral("plaster_white");
        const QString wallId = doc.addNode(wall);
        PascalNode door;
        door.type = PascalNodeType::Door;
        door.position = Vec3(2.5, 0.0, 0.0);
        door.width = 0.9;
        door.height = 2.1;
        door.extra[QStringLiteral("wallId")] = wallId;
        doc.addNode(door);
        QCOMPARE(countType(doc, PascalNodeType::Wall), 1);
        QCOMPARE(countType(doc, PascalNodeType::Door), 1);
    }

    void promptEdits()
    {
        PascalDocument doc;
        generatePlan(&doc, QStringLiteral("Design a modern 3-bedroom family house with a garden"));
        const int baseRooms = doc.stats().rooms;
        const int baseWindows = doc.stats().windows;
        const double baseArea = doc.stats().floorArea;

        applyPromptEdit(&doc, QStringLiteral("add a bedroom"));
        QCOMPARE(doc.stats().rooms, baseRooms + 1);

        applyPromptEdit(&doc, QStringLiteral("add a pool"));
        QVERIFY(hasPool(doc));

        applyPromptEdit(&doc, QStringLiteral("add a garage"));
        bool garage = false;
        for (const PascalNode& n : doc.nodes())
            if (n.name.toLower().contains(QStringLiteral("garage"))) garage = true;
        QVERIFY(garage);

        applyPromptEdit(&doc, QStringLiteral("add a floor"));
        QCOMPARE(doc.stats().levels, 2);

        applyPromptEdit(&doc, QStringLiteral("make it bigger"));
        QVERIFY(doc.stats().floorArea > baseArea * 1.1);

        applyPromptEdit(&doc, QStringLiteral("paint the walls brick"));
        QVERIFY(hasMaterial(doc, PascalNodeType::Wall, QStringLiteral("brick")));

        applyPromptEdit(&doc, QStringLiteral("wood floors"));
        QVERIFY(hasMaterial(doc, PascalNodeType::Room, QStringLiteral("oak_wood")));

        applyPromptEdit(&doc, QStringLiteral("add a window"));
        QVERIFY(doc.stats().windows > baseWindows);

        applyPromptEdit(&doc, QStringLiteral("remove roof"));
        QCOMPARE(countType(doc, PascalNodeType::Roof), 0);

        applyPromptEdit(&doc, QStringLiteral("add a slate roof"));
        QVERIFY(countType(doc, PascalNodeType::Roof) >= 1);

        applyPromptEdit(&doc, QStringLiteral("single storey"));
        QCOMPARE(doc.stats().levels, 1);

        const QString rebuild = applyPromptEdit(&doc, QStringLiteral("Design a modern boutique cafe with a patio"));
        QVERIFY(rebuild.contains(QStringLiteral("LazyCoder Studio")));
        QCOMPARE(doc.scene().buildingType, QStringLiteral("cafe"));

        const QString noMatch = applyPromptEdit(&doc, QStringLiteral("make the logo purple"));
        QVERIFY(noMatch.contains(QStringLiteral("No direct edit matched")));
    }

    void pageUiInteractionsAndScreenshots()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        PascalPage page;
        page.setObjectName(QStringLiteral("pascalPage"));
        page.resize(1440, 900);
        page.show();
        QVERIFY(QTest::qWaitForWindowExposed(&page));
        QCoreApplication::processEvents();

        // Required object names.
        const QStringList required{
            QStringLiteral("pascalBackButton"), QStringLiteral("pascalMode3d"), QStringLiteral("pascalMode2d"),
            QStringLiteral("pascalModeOrtho"), QStringLiteral("pascalUndoButton"), QStringLiteral("pascalRedoButton"),
            QStringLiteral("pascalSaveButton"), QStringLiteral("pascalOpenButton"), QStringLiteral("pascalExportButton"),
            QStringLiteral("pascalNewButton"), QStringLiteral("pascalRailBuild"), QStringLiteral("pascalRailItems"),
            QStringLiteral("pascalRailSite"), QStringLiteral("pascalRailPaint"), QStringLiteral("pascalRailLevels"),
            QStringLiteral("pascalRailScenes"), QStringLiteral("pascalRailAI"), QStringLiteral("pascalTool_wall"),
            QStringLiteral("pascalTool_room"), QStringLiteral("pascalTool_door"), QStringLiteral("pascalItemSearch"),
            QStringLiteral("pascalItemCategory"), QStringLiteral("pascalItemList"), QStringLiteral("pascalAiPrompt"),
            QStringLiteral("pascalAiSend"), QStringLiteral("pascalViewport"), QStringLiteral("pascalLevelCombo"),
            QStringLiteral("pascalToggleGrid"), QStringLiteral("pascalToggleCutaway"), QStringLiteral("pascalToggleXray"),
            QStringLiteral("pascalToggleRoof"), QStringLiteral("pascalFitButton"), QStringLiteral("pascalDockSelect"),
            QStringLiteral("pascalDockDelete"), QStringLiteral("pascalDockMeasure"), QStringLiteral("pascalDockPaint"),
            QStringLiteral("pascalDockOrbit"), QStringLiteral("pascalDockPan"), QStringLiteral("pascalInspectorName"),
            QStringLiteral("pascalInspectorMaterial"), QStringLiteral("pascalSceneTree"), QStringLiteral("pascalEnvSunTime"),
            QStringLiteral("pascalEnvSky"), QStringLiteral("pascalPlanSummary"), QStringLiteral("pascalPlanEdit"),
            QStringLiteral("pascalPlanApply"), QStringLiteral("pascalTemplate_house"), QStringLiteral("pascalPaint_oak_wood"),
        };
        for (const QString& name : required)
            QVERIFY2(page.findChild<QWidget*>(name) != nullptr, qPrintable(QStringLiteral("Missing widget %1").arg(name)));

        PascalViewport* viewport = page.viewport();
        QVERIFY(viewport);
        PascalDocument* doc = page.document();
        QVERIFY(doc);

        // AI prompt generation.
        auto* aiPrompt = page.findChild<QPlainTextEdit*>(QStringLiteral("pascalAiPrompt"));
        auto* aiSend = page.findChild<QPushButton*>(QStringLiteral("pascalAiSend"));
        QVERIFY(aiPrompt && aiSend);
        aiPrompt->setPlainText(QStringLiteral("Design a modern 3-bedroom family house with a garden, patio and pool"));
        QTest::mouseClick(aiSend, Qt::LeftButton);
        QCoreApplication::processEvents();
        QVERIFY(doc->stats().rooms >= 8);
        QVERIFY(page.lastSummary().contains(QStringLiteral("LazyCoder Studio")));
        QVERIFY(page.findChild<QPlainTextEdit*>(QStringLiteral("pascalPlanSummary"))->toPlainText().contains(QStringLiteral("house"), Qt::CaseInsensitive));

        // 3D screenshot and 2D floor plan screenshot.
        QTest::qWait(80);
        saveShot(&page, QStringLiteral("pascal-studio-3d.png"));
        auto* mode2d = page.findChild<QPushButton*>(QStringLiteral("pascalMode2d"));
        QVERIFY(mode2d);
        QTest::mouseClick(mode2d, Qt::LeftButton);
        QCoreApplication::processEvents();
        QCOMPARE(viewport->viewMode(), QStringLiteral("2d"));
        QTest::qWait(80);
        saveShot(&page, QStringLiteral("pascal-studio-2d.png"));

        auto* mode3d = page.findChild<QPushButton*>(QStringLiteral("pascalMode3d"));
        QTest::mouseClick(mode3d, Qt::LeftButton);
        QCoreApplication::processEvents();
        QCOMPARE(viewport->viewMode(), QStringLiteral("3d"));

        // Panels.
        auto* railItems = page.findChild<QToolButton*>(QStringLiteral("pascalRailItems"));
        auto* railScenes = page.findChild<QToolButton*>(QStringLiteral("pascalRailScenes"));
        auto* railAI = page.findChild<QToolButton*>(QStringLiteral("pascalRailAI"));
        auto* railPaint = page.findChild<QToolButton*>(QStringLiteral("pascalRailPaint"));
        auto* railLevels = page.findChild<QToolButton*>(QStringLiteral("pascalRailLevels"));
        QVERIFY(railItems && railScenes && railAI && railPaint && railLevels);
        QTest::mouseClick(railItems, Qt::LeftButton);
        QCoreApplication::processEvents();
        saveShot(&page, QStringLiteral("pascal-studio-items.png"));
        auto* itemSearch = page.findChild<QLineEdit*>(QStringLiteral("pascalItemSearch"));
        itemSearch->setText(QStringLiteral("sofa"));
        QCoreApplication::processEvents();
        auto* itemList = page.findChild<QListWidget*>(QStringLiteral("pascalItemList"));
        QVERIFY(itemList->count() >= 1);
        itemList->setCurrentRow(0);
        QCoreApplication::processEvents();
        QCOMPARE(viewport->tool(), QStringLiteral("furniture"));
        QCOMPARE(viewport->furnitureItem(), QStringLiteral("sofa"));

        QTest::mouseClick(railPaint, Qt::LeftButton);
        QCoreApplication::processEvents();
        saveShot(&page, QStringLiteral("pascal-studio-paint.png"));
        auto* paintBrick = page.findChild<QPushButton*>(QStringLiteral("pascalPaint_brick"));
        QVERIFY(paintBrick);
        QTest::mouseClick(paintBrick, Qt::LeftButton);
        QCoreApplication::processEvents();
        QCOMPARE(viewport->tool(), QStringLiteral("paint"));
        QCOMPARE(viewport->paintMaterial(), QStringLiteral("brick"));

        QTest::mouseClick(railLevels, Qt::LeftButton);
        QCoreApplication::processEvents();
        auto* levelList = page.findChild<QListWidget*>(QStringLiteral("pascalLevelList"));
        QVERIFY(levelList && levelList->count() >= 1);

        QTest::mouseClick(railScenes, Qt::LeftButton);
        QCoreApplication::processEvents();
        saveShot(&page, QStringLiteral("pascal-studio-scenes.png"));
        auto* houseTemplate = page.findChild<QPushButton*>(QStringLiteral("pascalTemplate_cafe"));
        QVERIFY(houseTemplate);
        QTest::mouseClick(houseTemplate, Qt::LeftButton);
        QCoreApplication::processEvents();
        QCOMPARE(doc->scene().buildingType, QStringLiteral("cafe"));

        QTest::mouseClick(railAI, Qt::LeftButton);
        QCoreApplication::processEvents();
        saveShot(&page, QStringLiteral("pascal-studio-ai.png"));

        // Inspector editing and undo.
        QString roomId;
        for (const PascalNode& n : doc->nodes())
            if (n.type == PascalNodeType::Room) { roomId = n.id; break; }
        QVERIFY(!roomId.isEmpty());
        doc->selectNode(roomId);
        QCoreApplication::processEvents();
        const QString originalRoomName = doc->node(roomId)->name;
        auto* inspName = page.findChild<QLineEdit*>(QStringLiteral("pascalInspectorName"));
        QVERIFY(inspName && inspName->isVisible());
        QCOMPARE(inspName->text(), originalRoomName);
        inspName->setFocus();
        inspName->setText(QStringLiteral("Renamed Studio Room"));
        QTest::keyClick(inspName, Qt::Key_Return);
        QCoreApplication::processEvents();
        QCOMPARE(doc->node(roomId)->name, QStringLiteral("Renamed Studio Room"));
        auto* undo = page.findChild<QToolButton*>(QStringLiteral("pascalUndoButton"));
        QVERIFY(undo && undo->isEnabled());
        QTest::mouseClick(undo, Qt::LeftButton);
        QCoreApplication::processEvents();
        QCOMPARE(doc->node(roomId)->name, originalRoomName);
        auto* redo = page.findChild<QToolButton*>(QStringLiteral("pascalRedoButton"));
        QTest::mouseClick(redo, Qt::LeftButton);
        QCoreApplication::processEvents();

        // Scene tree selection.
        auto* tree = page.findChild<QTreeWidget*>(QStringLiteral("pascalSceneTree"));
        QVERIFY(tree && tree->topLevelItemCount() >= 1);
        QVERIFY(tree->topLevelItem(0)->childCount() >= 1);

        // View toggles.
        auto* cutaway = page.findChild<QPushButton*>(QStringLiteral("pascalToggleCutaway"));
        QVERIFY(cutaway);
        QTest::mouseClick(cutaway, Qt::LeftButton);
        QCoreApplication::processEvents();
        QVERIFY(doc->environment().cutaway);
        QTest::mouseClick(cutaway, Qt::LeftButton);
        QCoreApplication::processEvents();
        QVERIFY(!doc->environment().cutaway);

        // Viewport tool interactions in 2D on a blank scene.
        doc->reset();
        page.setViewMode(QStringLiteral("2d"));
        page.fitView();
        QCoreApplication::processEvents();
        viewport->resize(900, 620);
        QCoreApplication::processEvents();
        page.fitView();
        auto* railBuild = page.findChild<QToolButton*>(QStringLiteral("pascalRailBuild"));
        QVERIFY(railBuild);
        QTest::mouseClick(railBuild, Qt::LeftButton);
        QCoreApplication::processEvents();
        auto* toolWall = page.findChild<QPushButton*>(QStringLiteral("pascalTool_wall"));
        QVERIFY(toolWall);
        QTest::mouseClick(toolWall, Qt::LeftButton);
        QCoreApplication::processEvents();
        QCOMPARE(viewport->tool(), QStringLiteral("wall"));
        const QPoint p1 = viewport->rect().center() - QPoint(120, 0);
        const QPoint p2 = viewport->rect().center() + QPoint(120, 0);
        QTest::mouseClick(viewport, Qt::LeftButton, Qt::NoModifier, p1);
        QTest::mouseClick(viewport, Qt::LeftButton, Qt::NoModifier, p2);
        QCoreApplication::processEvents();
        QCOMPARE(countType(*doc, PascalNodeType::Wall), 1);
        // Select the new wall in 2D.
        auto* dockSelect = page.findChild<QPushButton*>(QStringLiteral("pascalDockSelect"));
        QVERIFY(dockSelect);
        QTest::mouseClick(dockSelect, Qt::LeftButton);
        QCoreApplication::processEvents();
        viewport->grab();
        const QPoint mid = (p1 + p2) / 2;
        QTest::mouseClick(viewport, Qt::LeftButton, Qt::NoModifier, mid);
        QCoreApplication::processEvents();
        QCOMPARE(countType(*doc, PascalNodeType::Wall), 1);
        QVERIFY(!doc->selectedId().isEmpty());

        // Save / load / export roundtrips.
        doc->reset();
        generatePlan(doc, QStringLiteral("Design a modern 3-bedroom house"));
        const QString scenePath = dir.filePath(QStringLiteral("studio-scene.json"));
        QString error;
        QVERIFY2(page.saveSceneTo(scenePath, &error), qPrintable(error));
        const QString objPath = dir.filePath(QStringLiteral("studio-scene.obj"));
        const QString svgPath = dir.filePath(QStringLiteral("studio-scene.svg"));
        const QString pngPath = dir.filePath(QStringLiteral("studio-scene.png"));
        QVERIFY2(page.exportObjTo(objPath, &error), qPrintable(error));
        QVERIFY2(page.exportSvgTo(svgPath, &error), qPrintable(error));
        QVERIFY(page.exportPngTo(pngPath));
        QVERIFY(QFileInfo(objPath).size() > 100);
        QVERIFY(QFileInfo(svgPath).size() > 100);
        QVERIFY(QFileInfo(pngPath).size() > 1000);
        PascalPage page2;
        page2.resize(1200, 760);
        QVERIFY2(page2.loadSceneFrom(scenePath, &error), qPrintable(error));
        QCOMPARE(page2.document()->stats().rooms, doc->stats().rooms);
        QCOMPARE(page2.document()->stats().levels, doc->stats().levels);
    }

    void openMapLocationAndMapContext()
    {
        QTemporaryDir cacheDir;
        QVERIFY(cacheDir.isValid());
        const QByteArray previousCache = qgetenv("LAZYCODER_OPENMAP_CACHE_DIR");
        const QByteArray previousTile = qgetenv("LAZYCODER_OPENMAP_TILE_URL");
        const QByteArray previousSearch = qgetenv("LAZYCODER_OPENMAP_SEARCH_URL");
        const QByteArray previousReverse = qgetenv("LAZYCODER_OPENMAP_REVERSE_URL");
        qputenv("LAZYCODER_OPENMAP_CACHE_DIR", cacheDir.path().toUtf8());
        qputenv("LAZYCODER_OPENMAP_TILE_URL", "http://127.0.0.1:1/{z}/{x}/{y}.png");
        qputenv("LAZYCODER_OPENMAP_SEARCH_URL", "http://127.0.0.1:1/search");
        qputenv("LAZYCODER_OPENMAP_REVERSE_URL", "http://127.0.0.1:1/reverse");
        const auto restoreEnv = QScopeGuard([&] {
            if (previousCache.isEmpty()) qunsetenv("LAZYCODER_OPENMAP_CACHE_DIR"); else qputenv("LAZYCODER_OPENMAP_CACHE_DIR", previousCache);
            if (previousTile.isEmpty()) qunsetenv("LAZYCODER_OPENMAP_TILE_URL"); else qputenv("LAZYCODER_OPENMAP_TILE_URL", previousTile);
            if (previousSearch.isEmpty()) qunsetenv("LAZYCODER_OPENMAP_SEARCH_URL"); else qputenv("LAZYCODER_OPENMAP_SEARCH_URL", previousSearch);
            if (previousReverse.isEmpty()) qunsetenv("LAZYCODER_OPENMAP_REVERSE_URL"); else qputenv("LAZYCODER_OPENMAP_REVERSE_URL", previousReverse);
        });

        const double lat = 18.9219661;
        const double lon = 72.8345657;
        QVERIFY(std::abs(OpenMapClient::worldXToLon(OpenMapClient::lonToWorldX(lon, 19), 19) - lon) < 1e-6);
        QVERIFY(std::abs(OpenMapClient::worldYToLat(OpenMapClient::latToWorldY(lat, 19), 19) - lat) < 1e-6);
        QVERIFY(OpenMapClient::metersPerPixel(lat, 19) > 0.0);
        QVERIFY(OpenMapClient::formatCoordinates(lat, lon).contains(QStringLiteral("N")));

        const QByteArray searchJson = R"JSON([
            {"name":"Gateway of India","display_name":"Gateway of India, Colaba, Mumbai, Maharashtra, India","lat":"18.9219661","lon":"72.8345657","category":"tourism","type":"attraction"},
            {"name":"Taj Mahal Palace","display_name":"Taj Mahal Palace, Colaba, Mumbai, India","lat":"18.9217","lon":"72.8332","category":"tourism","type":"hotel"}
        ])JSON";
        const QVector<OpenMapPlace> parsed = OpenMapClient::parseSearchResults(searchJson);
        QCOMPARE(parsed.size(), 2);
        QCOMPARE(parsed.first().name, QStringLiteral("Gateway of India"));
        QVERIFY(std::abs(parsed.first().latitude - lat) < 1e-6);
        const OpenMapPlace reversed = OpenMapClient::parseReverseResult(
            R"JSON({"name":"Gateway of India","display_name":"Gateway of India, Mumbai","lat":"18.9219661","lon":"72.8345657","category":"tourism"})JSON");
        QVERIFY(reversed.isValid());
        QCOMPARE(reversed.name, QStringLiteral("Gateway of India"));

        for (int z : {17, 19}) {
            const int tx = int(OpenMapClient::lonToWorldX(lon, z) / 256.0);
            const int ty = int(OpenMapClient::latToWorldY(lat, z) / 256.0);
            const int radius = z == 17 ? 2 : 6;
            for (int dx = -radius; dx <= radius; ++dx)
                for (int dy = -radius; dy <= radius; ++dy)
                    writeFakeMapTile(cacheDir.path(), z, tx + dx, ty + dy);
        }
        OpenMapClient probeClient;
        probeClient.setCacheDirectory(cacheDir.path());
        QVERIFY(probeClient.hasCachedTile(19, int(OpenMapClient::lonToWorldX(lon, 19) / 256.0), int(OpenMapClient::latToWorldY(lat, 19) / 256.0)));
        QVERIFY(!probeClient.cachedTile(19, int(OpenMapClient::lonToWorldX(lon, 19) / 256.0), int(OpenMapClient::latToWorldY(lat, 19) / 256.0)).isNull());

        PascalDocument doc;
        generatePlan(&doc, QStringLiteral("Design a modern 3-bedroom family house with a garden, patio and pool"));
        PascalGeoLocation location;
        location.valid = true;
        location.name = QStringLiteral("Gateway of India");
        location.displayName = QStringLiteral("Gateway of India, Colaba, Mumbai, India");
        location.provider = QStringLiteral("OpenStreetMap");
        location.latitude = lat;
        location.longitude = lon;
        location.zoom = 17;
        doc.setLocation(location, true);
        QVERIFY(doc.toJson().value(QStringLiteral("location")).toObject().value(QStringLiteral("name")).toString() == QStringLiteral("Gateway of India"));
        QVERIFY(doc.summaryText().contains(QStringLiteral("Location: Gateway of India")));
        PascalDocument loadedDoc;
        QVERIFY(loadedDoc.fromJson(doc.toJson()));
        QVERIFY(loadedDoc.location().valid);
        QVERIFY(std::abs(loadedDoc.location().latitude - lat) < 1e-6);
        QVERIFY(doc.undo());
        QVERIFY(!doc.location().valid);
        QVERIFY(doc.redo());
        QVERIFY(doc.location().valid);

        PascalPage page;
        page.resize(1440, 900);
        page.show();
        QCoreApplication::processEvents();
        QTest::qWait(50);
        page.openFromPrompt(QStringLiteral("Design a modern 3-bedroom family house with a garden, patio and pool"));
        QCoreApplication::processEvents();
        QTest::qWait(80);

        auto* tabs = page.findChild<QTabWidget*>(QStringLiteral("pascalRightTabs"));
        auto* mapTab = page.findChild<QWidget*>(QStringLiteral("pascalMapTab"));
        auto* mapWidget = page.findChild<PascalMapWidget*>(QStringLiteral("pascalMapWidget"));
        auto* searchEdit = page.findChild<QLineEdit*>(QStringLiteral("pascalMapSearch"));
        auto* coords = page.findChild<QLabel*>(QStringLiteral("pascalMapCoords"));
        auto* applyButton = page.findChild<QPushButton*>(QStringLiteral("pascalMapApplyButton"));
        auto* clearButton = page.findChild<QPushButton*>(QStringLiteral("pascalMapClearButton"));
        auto* showContext = page.findChild<QCheckBox*>(QStringLiteral("pascalMapShowContext"));
        QVERIFY(tabs && mapTab && mapWidget && searchEdit && coords && applyButton && clearButton && showContext);
        mapWidget->setCenter(lat, lon, 17);
        tabs->setCurrentWidget(mapTab);
        QCoreApplication::processEvents();
        QTest::qWait(80);
        const QPointF centerScreen = mapWidget->screenFor(lat, lon);
        QVERIFY((centerScreen - QPointF(mapWidget->rect().center())).manhattanLength() < 3.0);
        const QPointF centerGeo = mapWidget->latLonForScreen(mapWidget->rect().center());
        QVERIFY(std::abs(centerGeo.x() - lat) < 1e-4);
        QVERIFY(std::abs(centerGeo.y() - lon) < 1e-4);
        saveShot(&page, QStringLiteral("pascal-studio-map-tab.png"));

        QTest::mouseClick(mapWidget, Qt::LeftButton, Qt::NoModifier, mapWidget->rect().center());
        QCoreApplication::processEvents();
        QTest::qWait(60);
        QVERIFY(applyButton->isEnabled());
        QVERIFY(coords->text().contains(QStringLiteral("Selected:")));
        QTest::mouseClick(applyButton, Qt::LeftButton);
        QCoreApplication::processEvents();
        QTest::qWait(120);
        PascalDocument* pageDoc = page.document();
        QVERIFY(pageDoc->location().valid);
        QVERIFY(std::abs(pageDoc->location().latitude - lat) < 0.002);
        QVERIFY(std::abs(pageDoc->location().longitude - lon) < 0.002);
        QVERIFY(!pageDoc->location().name.isEmpty());
        QVERIFY(page.viewport()->mapContextActive());
        QVERIFY(showContext->isChecked());

        page.setViewMode(QStringLiteral("3d"));
        page.fitView();
        QCoreApplication::processEvents();
        QTest::qWait(120);
        saveShot(&page, QStringLiteral("pascal-studio-map-3d.png"));
        page.setViewMode(QStringLiteral("2d"));
        page.fitView();
        QCoreApplication::processEvents();
        QTest::qWait(120);
        saveShot(&page, QStringLiteral("pascal-studio-map-2d.png"));

        showContext->setChecked(false);
        QCoreApplication::processEvents();
        QVERIFY(!page.viewport()->mapContextActive());
        QVERIFY(!pageDoc->environment().showMapContext);
        showContext->setChecked(true);
        QCoreApplication::processEvents();
        QVERIFY(page.viewport()->mapContextActive());

        QTemporaryDir outDir;
        const QString scenePath = outDir.filePath(QStringLiteral("located-scene.json"));
        QVERIFY(page.saveSceneTo(scenePath));
        PascalPage loadedPage;
        QVERIFY(loadedPage.loadSceneFrom(scenePath));
        QVERIFY(loadedPage.document()->location().valid);
        QCOMPARE(loadedPage.document()->location().name, pageDoc->location().name);

        page.setViewMode(QStringLiteral("3d"));
        tabs->setCurrentWidget(mapTab);
        QCoreApplication::processEvents();
        QTest::mouseClick(clearButton, Qt::LeftButton);
        QCoreApplication::processEvents();
        QTest::qWait(80);
        QVERIFY(!pageDoc->location().valid);
        QVERIFY(!page.viewport()->mapContextActive());
        QVERIFY(!clearButton->isEnabled());
    }

    void walkthroughFlyAndMarkedSpotAi()
    {
        PascalPage page;
        page.setObjectName(QStringLiteral("pascalPage"));
        page.resize(1440, 900);
        page.show();
        QVERIFY(QTest::qWaitForWindowExposed(&page));
        QCoreApplication::processEvents();
        page.openFromPrompt(QStringLiteral("Design a modern 3-bedroom family house with a garden, patio and pool"));
        QCoreApplication::processEvents();
        QTest::qWait(80);

        PascalViewport* vp = page.viewport();
        PascalDocument* doc = page.document();
        QVERIFY(vp && doc);
        auto countItems = [&](const QString& itemType) {
            int count = 0;
            for (const PascalNode& n : doc->nodes())
                if (n.type == PascalNodeType::Furniture && n.itemType == itemType) ++count;
            return count;
        };

        const PascalNode* living = nullptr;
        for (const PascalNode& n : doc->nodes()) {
            if (n.type == PascalNodeType::Room && n.name.contains(QStringLiteral("Living"), Qt::CaseInsensitive)) {
                living = &n;
                break;
            }
        }
        QVERIFY(living);
        const PascalNode livingCopy = *living;
        QPointF livingCenter(0, 0);
        if (livingCopy.footprint.size() >= 3) {
            for (const QPointF& p : livingCopy.footprint) livingCenter += p;
            livingCenter /= double(livingCopy.footprint.size());
        } else {
            livingCenter = QPointF(livingCopy.position.x, livingCopy.position.z);
        }

        // Mark a floor spot and ask the AI to add a floor lamp exactly there.
        const QPointF markPlan = livingCenter + QPointF(1.4, -1.1);
        QVERIFY(vp->placeMarkAtPlan(markPlan));
        QCoreApplication::processEvents();
        QVERIFY(vp->hasMarkedSpot());
        const PascalMarkedSpot floorMark = vp->markedSpot();
        QVERIFY(floorMark.roomName.contains(QStringLiteral("Living"), Qt::CaseInsensitive));
        auto* markCard = page.findChild<QWidget*>(QStringLiteral("pascalAiMarkCard"));
        auto* markLabel = page.findChild<QLabel*>(QStringLiteral("pascalAiMarkLabel"));
        auto* markDetail = page.findChild<QLabel*>(QStringLiteral("pascalAiMarkDetail"));
        auto* aiPrompt = page.findChild<QPlainTextEdit*>(QStringLiteral("pascalAiPrompt"));
        auto* aiSend = page.findChild<QPushButton*>(QStringLiteral("pascalAiSend"));
        QVERIFY(markCard && markLabel && markDetail && aiPrompt && aiSend);
        QVERIFY(markCard->isVisible());
        QVERIFY(markLabel->text().contains(QStringLiteral("Living"), Qt::CaseInsensitive));
        QVERIFY(markDetail->text().contains(QStringLiteral("floor"), Qt::CaseInsensitive));
        QVERIFY(aiPrompt->placeholderText().contains(QStringLiteral("marked"), Qt::CaseInsensitive));
        QCOMPARE(aiSend->text(), QStringLiteral("Apply at marked spot"));

        const int lampsBefore = countItems(QStringLiteral("floor_lamp"));
        QPushButton* lampChip = nullptr;
        for (int i = 0; i < 4; ++i) {
            auto* chip = page.findChild<QPushButton*>(QStringLiteral("pascalAiMarkSuggestion%1").arg(i));
            QVERIFY(chip);
            if (chip->isVisible() && chip->text().contains(QStringLiteral("floor lamp"), Qt::CaseInsensitive))
                lampChip = chip;
        }
        QVERIFY(lampChip);
        QTest::mouseClick(lampChip, Qt::LeftButton);
        QCoreApplication::processEvents();
        QTest::qWait(50);
        QCOMPARE(countItems(QStringLiteral("floor_lamp")), lampsBefore + 1);
        double lampDist = 1e9;
        for (const PascalNode& n : doc->nodes()) {
            if (n.type != PascalNodeType::Furniture || n.itemType != QStringLiteral("floor_lamp")) continue;
            lampDist = qMin(lampDist, std::hypot(n.position.x - floorMark.plan.x(), n.position.z - floorMark.plan.y()));
        }
        QVERIFY2(lampDist < 1.6, qPrintable(QStringLiteral("Lamp landed %1 m from the mark").arg(lampDist)));
        QVERIFY(page.lastSummary().contains(QStringLiteral("marked spot"), Qt::CaseInsensitive));
        QVERIFY(page.lastSummary().contains(QStringLiteral("Living"), Qt::CaseInsensitive));
        QVERIFY(vp->hasMarkedSpot());
        QVERIFY(aiSend->text().contains(QStringLiteral("marked spot"), Qt::CaseInsensitive));

        // Free-text request at the marked floor spot.
        const int plantsBefore = countItems(QStringLiteral("plant"));
        aiPrompt->setPlainText(QStringLiteral("add a plant here"));
        QTest::mouseClick(aiSend, Qt::LeftButton);
        QCoreApplication::processEvents();
        QTest::qWait(50);
        QCOMPARE(countItems(QStringLiteral("plant")), plantsBefore + 1);
        saveShot(&page, QStringLiteral("pascal-studio-mark.png"));

        vp->clearMark();
        QCoreApplication::processEvents();
        QVERIFY(!vp->hasMarkedSpot());
        QVERIFY(!markCard->isVisible());

        // Walk mode: enter the house, move, and take a first-person screenshot.
        auto* walkBtn = page.findChild<QPushButton*>(QStringLiteral("pascalWalkButton"));
        auto* flyBtn = page.findChild<QPushButton*>(QStringLiteral("pascalFlyButton"));
        QVERIFY(walkBtn && flyBtn);
        QTest::mouseClick(walkBtn, Qt::LeftButton);
        QCoreApplication::processEvents();
        QCOMPARE(vp->cameraMode(), QStringLiteral("walk"));
        QCOMPARE(vp->viewMode(), QStringLiteral("3d"));
        QVERIFY(walkBtn->isChecked());
        const Vec3 spawn = vp->firstPersonPosition();
        QVERIFY2(std::abs(spawn.y - 1.7) < 0.35, qPrintable(QStringLiteral("Unexpected eye height %1").arg(spawn.y)));
        QVERIFY(page.findChild<QLabel*>(QStringLiteral("pascalHint"))->text().contains(QStringLiteral("WASD")));
        QTest::qWait(60);

        vp->setFocus();
        QTest::keyPress(vp, Qt::Key_W);
        QTest::qWait(320);
        QTest::keyRelease(vp, Qt::Key_W);
        QCoreApplication::processEvents();
        const Vec3 walked = vp->firstPersonPosition();
        QVERIFY2(std::hypot(walked.x - spawn.x, walked.z - spawn.z) > 0.2, "Walk mode did not move with W");

        // Mark a clear wall from inside the living room via the crosshair and M hotkey.
        const double floorY = doc->levels().first().elevation + 0.025;
        vp->setFirstPersonPose(1.0, floorY + 1.68, 6.0, 142.0, -2.0);
        QCoreApplication::processEvents();
        QTest::qWait(40);
        saveShot(&page, QStringLiteral("pascal-studio-walk.png"));
        QString markedWallId;
        QString markedWallMaterialBefore;
        for (const PascalNode& wall : doc->nodes()) {
            if (wall.type != PascalNodeType::Wall || !wall.visible || wall.levelId != livingCopy.levelId) continue;
            const double len = std::hypot(wall.end.x() - wall.start.x(), wall.end.y() - wall.start.y());
            if (len < 1.4) continue;
            const QPointF u((wall.end.x() - wall.start.x()) / len, (wall.end.y() - wall.start.y()) / len);
            const QPointF wallMid((wall.start.x() + wall.end.x()) / 2.0, (wall.start.y() + wall.end.y()) / 2.0);
            if (std::hypot(wallMid.x() - livingCenter.x(), wallMid.y() - livingCenter.y()) > 7.5) continue;
            QPointF toRoom(livingCenter.x() - wallMid.x(), livingCenter.y() - wallMid.y());
            const double along = toRoom.x() * u.x() + toRoom.y() * u.y();
            QPointF perp(toRoom.x() - u.x() * along, toRoom.y() - u.y() * along);
            const double perpLen = std::hypot(perp.x(), perp.y());
            if (perpLen < 0.6) continue;
            perp /= perpLen;
            for (double frac : {0.5, 0.35, 0.65, 0.25, 0.75}) {
                const QPointF wp(wall.start.x() + u.x() * len * frac, wall.start.y() + u.y() * len * frac);
                bool blocked = false;
                for (const PascalNode& op : doc->nodes()) {
                    if ((op.type != PascalNodeType::Door && op.type != PascalNodeType::Window) || !op.visible) continue;
                    if (op.extra.value(QStringLiteral("wallId")).toString() != wall.id) continue;
                    const double s = (op.position.x - wall.start.x()) * u.x() + (op.position.z - wall.start.y()) * u.y();
                    if (std::abs(s - len * frac) < op.width / 2.0 + 0.35) { blocked = true; break; }
                }
                if (blocked) continue;
                const QPointF stand = wp + perp * 1.25;
                const QPointF dir = wp - stand;
                const double yaw = radToDeg(std::atan2(dir.x(), -dir.y()));
                vp->setFirstPersonPose(stand.x(), floorY + 1.68, stand.y(), yaw, 0.0);
                QCoreApplication::processEvents();
                vp->setFocus();
                QTest::keyClick(vp, Qt::Key_M);
                QCoreApplication::processEvents();
                if (vp->hasMarkedSpot() && vp->markedSpot().targetType == QStringLiteral("wall")
                    && vp->markedSpot().targetId == wall.id) {
                    markedWallId = wall.id;
                    markedWallMaterialBefore = wall.material;
                    break;
                }
            }
            if (!markedWallId.isEmpty()) break;
        }
        QVERIFY2(!markedWallId.isEmpty(), "Could not mark a wall from walkthrough crosshair");
        QVERIFY(markCard->isVisible());
        QVERIFY(markLabel->text().contains(QStringLiteral("Wall"), Qt::CaseInsensitive));

        QSet<QString> windowIdsBefore;
        for (const PascalNode& n : doc->nodes())
            if (n.type == PascalNodeType::Window) windowIdsBefore.insert(n.id);
        const int windowsBefore = windowIdsBefore.size();
        aiPrompt->setPlainText(QStringLiteral("add a window here"));
        QTest::mouseClick(aiSend, Qt::LeftButton);
        QCoreApplication::processEvents();
        QTest::qWait(60);
        QCOMPARE(countType(*doc, PascalNodeType::Window), windowsBefore + 1);
        bool windowOnMarkedWall = false;
        for (const PascalNode& n : doc->nodes()) {
            if (n.type == PascalNodeType::Window && !windowIdsBefore.contains(n.id)
                && n.extra.value(QStringLiteral("wallId")).toString() == markedWallId) {
                windowOnMarkedWall = true;
            }
        }
        QVERIFY(windowOnMarkedWall);
        QVERIFY(page.lastSummary().contains(QStringLiteral("marked spot"), Qt::CaseInsensitive));

        aiPrompt->setPlainText(QStringLiteral("paint this wall sage green"));
        QTest::mouseClick(aiSend, Qt::LeftButton);
        QCoreApplication::processEvents();
        QTest::qWait(50);
        QVERIFY(doc->node(markedWallId) && doc->node(markedWallId)->material == QStringLiteral("sage_green"));
        QVERIFY(doc->node(markedWallId)->material != markedWallMaterialBefore);

        // Wall collision keeps the walker inside the room.
        const PascalNode* markedWall = doc->node(markedWallId);
        QVERIFY(markedWall);
        const double wallLen = std::hypot(markedWall->end.x() - markedWall->start.x(), markedWall->end.y() - markedWall->start.y());
        const QPointF wallU((markedWall->end.x() - markedWall->start.x()) / wallLen, (markedWall->end.y() - markedWall->start.y()) / wallLen);
        const QPointF wallMid((markedWall->start.x() + markedWall->end.x()) / 2.0, (markedWall->start.y() + markedWall->end.y()) / 2.0);
        QPointF toLiving(livingCenter.x() - wallMid.x(), livingCenter.y() - wallMid.y());
        const double alongLiving = toLiving.x() * wallU.x() + toLiving.y() * wallU.y();
        QPointF inward(toLiving.x() - wallU.x() * alongLiving, toLiving.y() - wallU.y() * alongLiving);
        const double inwardLen = std::hypot(inward.x(), inward.y());
        QVERIFY(inwardLen > 0.4);
        inward /= inwardLen;
        const QPointF stand = wallMid + inward * 0.55;
        const double yawToWall = radToDeg(std::atan2(-inward.x(), inward.y()));
        vp->setFirstPersonPose(stand.x(), floorY + 1.68, stand.y(), yawToWall, 0.0);
        vp->setFocus();
        QTest::keyPress(vp, Qt::Key_W);
        QTest::qWait(360);
        QTest::keyRelease(vp, Qt::Key_W);
        QCoreApplication::processEvents();
        const Vec3 blockedPos = vp->firstPersonPosition();
        const double signedDist = (blockedPos.x - wallMid.x()) * inward.x() + (blockedPos.z - wallMid.y()) * inward.y();
        QVERIFY2(signedDist > 0.22, qPrintable(QStringLiteral("Walker crossed wall; inward distance %1").arg(signedDist)));
        QVERIFY(std::abs(blockedPos.y - (floorY + 1.68)) < 0.1);

        vp->clearMark();
        QCoreApplication::processEvents();
        vp->setFocus();
        QTest::keyClick(vp, Qt::Key_Escape);
        QCoreApplication::processEvents();
        QCOMPARE(vp->cameraMode(), QStringLiteral("orbit"));
        QVERIFY(!walkBtn->isChecked());

        // Free-roam Fly camera: move in 3D and take an interior screenshot.
        QTest::mouseClick(flyBtn, Qt::LeftButton);
        QCoreApplication::processEvents();
        QCOMPARE(vp->cameraMode(), QStringLiteral("fly"));
        QVERIFY(flyBtn->isChecked());
        vp->setFirstPersonPose(livingCenter.x() - 0.8, floorY + 1.85, livingCenter.y() - 1.7, 170.0, -14.0);
        QCoreApplication::processEvents();
        QTest::qWait(60);
        saveShot(&page, QStringLiteral("pascal-studio-roam.png"));
        vp->setFocus();
        const Vec3 flyStart = vp->firstPersonPosition();
        QTest::keyPress(vp, Qt::Key_E);
        QTest::qWait(220);
        QTest::keyRelease(vp, Qt::Key_E);
        QTest::keyPress(vp, Qt::Key_W);
        QTest::qWait(260);
        QTest::keyRelease(vp, Qt::Key_W);
        QCoreApplication::processEvents();
        const Vec3 flyMoved = vp->firstPersonPosition();
        QVERIFY2(flyMoved.y > flyStart.y + 0.2, "Fly mode did not ascend with E");
        QVERIFY2(std::hypot(flyMoved.x - flyStart.x, flyMoved.z - flyStart.z) > 0.2, "Fly mode did not move with W");
        vp->setFocus();
        QTest::keyClick(vp, Qt::Key_Escape);
        QCoreApplication::processEvents();
        QCOMPARE(vp->cameraMode(), QStringLiteral("orbit"));
        QVERIFY(!flyBtn->isChecked());
    }

    void responsiveLayoutAndLightTheme()
    {
        const QString previousTheme = ThemeManager::instance().theme().name;
        const auto restoreTheme = QScopeGuard([&] { ThemeManager::instance().setTheme(previousTheme); });

        PascalPage page;
        page.resize(1280, 800);
        page.show();
        QCoreApplication::processEvents();
        QTest::qWait(50);
        page.openFromPrompt(QStringLiteral("Design a modern 3-bedroom family house with a garden, patio and pool"));
        QCoreApplication::processEvents();
        QTest::qWait(80);
        saveShot(&page, QStringLiteral("pascal-studio-1280.png"));

        auto* bar = page.findChild<QWidget*>(QStringLiteral("pascalViewBar"));
        auto* cutaway = page.findChild<QPushButton*>(QStringLiteral("pascalToggleCutaway"));
        auto* fit = page.findChild<QToolButton*>(QStringLiteral("pascalFitButton"));
        QVERIFY(bar && cutaway && fit);
        QVERIFY(cutaway->text().isEmpty());
        QVERIFY2(bar->rect().contains(cutaway->geometry()), "Compact view toggle overflows the view bar");
        QVERIFY2(bar->rect().contains(fit->geometry()), "Fit button overflows the view bar");
        auto* dock = page.findChild<QWidget*>(QStringLiteral("pascalDock"));
        auto* walkDock = page.findChild<QPushButton*>(QStringLiteral("pascalWalkButton"));
        auto* roamDock = page.findChild<QPushButton*>(QStringLiteral("pascalFlyButton"));
        QVERIFY(dock && walkDock && roamDock);
        QVERIFY2(dock->parentWidget() && dock->geometry().left() >= 0
                     && dock->geometry().right() <= dock->parentWidget()->width(),
                 "Floating tool dock overflows the viewport at 1280px");
        QVERIFY2(dock->rect().contains(walkDock->geometry()), "Walk button is clipped by the dock");
        QVERIFY2(dock->rect().contains(roamDock->geometry()), "Roam button is clipped by the dock");

        ThemeManager::instance().setTheme(QStringLiteral("charcoal-light"));
        QCoreApplication::processEvents();
        QTest::qWait(80);
        saveShot(&page, QStringLiteral("pascal-studio-light.png"));
        QVERIFY(!ThemeManager::instance().isDark());

        page.resize(1440, 900);
        QCoreApplication::processEvents();
        QTest::qWait(50);
        QCOMPARE(cutaway->text(), QStringLiteral("Cutaway"));
        QVERIFY2(bar->rect().contains(cutaway->geometry()), "Expanded view toggle overflows the view bar");
        QVERIFY2(bar->rect().contains(fit->geometry()), "Fit button overflows the expanded view bar");
    }

    void mainWindowAutoOpensStudioInNewChat()
    {
        QTemporaryDir dataDir;
        QTemporaryDir workspace;
        QVERIFY(dataDir.isValid() && workspace.isValid());
        const QByteArray previousData = qgetenv("LAZYCODER_USER_DATA");
        qputenv("LAZYCODER_USER_DATA", dataDir.path().toUtf8());
        const auto restore = QScopeGuard([&] {
            if (previousData.isEmpty()) qunsetenv("LAZYCODER_USER_DATA");
            else qputenv("LAZYCODER_USER_DATA", previousData);
        });

        MainWindow window(workspace.path());
        window.resize(1400, 900);
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        QCoreApplication::processEvents();

        const int before = MainWindowPerfProbe::sessionCount(window);
        QVERIFY(MainWindowPerfProbe::maybeOpenPascal(window, QStringLiteral("Design a modern 3-bedroom family house with a garden")));
        QCoreApplication::processEvents();
        QVERIFY(window.pascalActive());
        QCOMPARE(MainWindowPerfProbe::sessionCount(window), before + 1);
        const QString sessionId = MainWindowPerfProbe::activeSession(window);
        QVERIFY(!sessionId.isEmpty());
        Session* session = MainWindowPerfProbe::session(window, sessionId);
        QVERIFY(session);
        QCOMPARE(session->messages.size(), 2);
        QCOMPARE(session->messages.at(0).role, QStringLiteral("user"));
        QVERIFY(session->messages.at(0).content.contains(QStringLiteral("3-bedroom")));
        QCOMPARE(session->messages.at(1).role, QStringLiteral("assistant"));
        QVERIFY(session->messages.at(1).content.contains(QStringLiteral("LazyCoder Studio")));
        QVERIFY(session->messages.at(1).extra.value(QStringLiteral("pascalStudio")).toBool());
        auto* pascal = qobject_cast<PascalPage*>(MainWindowPerfProbe::currentPage(window));
        QVERIFY(pascal != nullptr);
        QVERIFY(pascal->document()->stats().rooms >= 8);
        QVERIFY(pascal->document()->scene().prompt.contains(QStringLiteral("3-bedroom")));

        // Ordinary prompts are not hijacked and do not create a session.
        const int afterPascal = MainWindowPerfProbe::sessionCount(window);
        QVERIFY(!MainWindowPerfProbe::maybeOpenPascal(window, QStringLiteral("fix the login bug")));
        QVERIFY(!MainWindowPerfProbe::maybeOpenPascal(window, QStringLiteral("refactor the API architecture of the backend")));
        QCOMPARE(MainWindowPerfProbe::sessionCount(window), afterPascal);

        // Back returns to the new chat.
        auto* back = pascal->findChild<QPushButton*>(QStringLiteral("pascalBackButton"));
        QVERIFY(back);
        QTest::mouseClick(back, Qt::LeftButton);
        QCoreApplication::processEvents();
        QVERIFY(!window.pascalActive());
        QVERIFY(MainWindowPerfProbe::currentPage(window) != nullptr);
        QVERIFY(MainWindowPerfProbe::currentPage(window) != pascal);
    }
};

QTEST_MAIN(TestPascal)
#include "test_pascal.moc"
