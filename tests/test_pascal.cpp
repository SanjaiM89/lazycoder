#include <QtTest>

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QDoubleSpinBox>
#include <QFile>
#include <QFileInfo>
#include <QLineEdit>
#include <QListWidget>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QStackedWidget>
#include <QTemporaryDir>
#include <QToolButton>
#include <QTreeWidget>

#include "core/paths.h"
#include "core/settings.h"
#include "core/theme.h"
#include "pascal/PascalDocument.h"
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
