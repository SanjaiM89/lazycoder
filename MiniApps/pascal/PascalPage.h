#pragma once

#include "PascalDocument.h"
#include "PascalOpenMap.h"

#include <QIcon>
#include <QString>
#include <QWidget>

class QButtonGroup;
class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QFrame;
class QLabel;
class QLineEdit;
class QListWidget;
class QPlainTextEdit;
class QPushButton;
class QResizeEvent;
class QSlider;
class QSpinBox;
class QStackedWidget;
class QTabWidget;
class QToolButton;
class QTreeWidget;
class QVBoxLayout;

namespace lazycoder::pascal {

class PascalMapWidget;
class PascalViewport;

class PascalPage : public QWidget {
    Q_OBJECT
public:
    explicit PascalPage(QWidget* parent = nullptr);
    ~PascalPage() override;

    PascalDocument* document() const { return doc_; }
    PascalViewport* viewport() const { return viewport_; }
    QString lastSummary() const { return lastSummary_; }
    QString currentPrompt() const { return currentPrompt_; }

    QString openFromPrompt(const QString& prompt);
    QString applyPrompt(const QString& prompt);
    bool saveSceneTo(const QString& path, QString* error = nullptr);
    bool loadSceneFrom(const QString& path, QString* error = nullptr);
    bool exportObjTo(const QString& path, QString* error = nullptr);
    bool exportSvgTo(const QString& path, QString* error = nullptr);
    bool exportPngTo(const QString& path);

    void setActivePanel(const QString& panel);
    void setActiveTool(const QString& tool);
    void setViewMode(const QString& mode);
    void setCameraMode(const QString& mode);
    void fitView();
    void focusViewport();

signals:
    void backRequested();
    void statusMessage(const QString& message);
    void planGenerated(const QString& prompt, const QString& summary);

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;
    void showEvent(QShowEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;

private:
    void buildUi();
    void buildTopBar(QVBoxLayout* root);
    void buildBody(QVBoxLayout* root);
    QWidget* buildRail();
    QWidget* buildLeftPanel();
    QWidget* buildBuildPanel();
    QWidget* buildItemsPanel();
    QWidget* buildSitePanel();
    QWidget* buildPaintPanel();
    QWidget* buildLevelsPanel();
    QWidget* buildScenesPanel();
    QWidget* buildAiPanel();
    QWidget* buildCenter();
    QWidget* buildViewBar();
    QWidget* buildStatusBar();
    QWidget* buildRightPanel();
    QWidget* buildInspectorTab();
    QWidget* buildSceneTab();
    QWidget* buildEnvironmentTab();
    QWidget* buildMapTab();
    QWidget* buildPlanTab();

    void connectDocument();
    void connectSignals();
    void applyTheme();
    void refreshThemedIcons();
    void refreshIconsForTheme();

    void onDocumentChanged();
    void onSelectionChanged();
    void onToolChanged(const QString& tool);
    void onViewModeChanged(const QString& mode);
    void onCameraModeChanged(const QString& mode);
    void onMarkedSpotChanged();
    void updateMarkCard();
    void updateCameraModeButtons();
    void onCursorMoved(double x, double z);
    void onStatusMessage(const QString& message);
    void onItemSelectionChanged();
    void onInspectorEdited();
    void onEnvironmentEdited();
    void onMapSearch();
    void onMapResultSelected();
    void onMapClicked(double latitude, double longitude);
    void onMapApplyLocation();
    void onMapClearLocation();
    void onMapContextToggled(bool enabled);
    void onLevelSelected(int row);
    void onSceneTreeClicked();
    void onPanelButton(const QString& panel);
    void onTemplateClicked(const QString& id);
    void onAiSend();
    void onPlanApply();
    void onUndo();
    void onRedo();
    void onSave();
    void onOpen();
    void onNewBlank();
    void onExportObj();
    void onExportSvg();
    void onExportPng();
    void onExportJson();
    void onBack();
    void onDuplicateSelected();
    void onDeleteSelected();
    void onAddLevel();
    void onRemoveLevel();

    void updateAll();
    void updateProjectName();
    void updateSummary();
    void updateSceneTree();
    void updateLevels();
    void updateLevelCombo();
    void updateInspector();
    void updateEnvironmentControls();
    void updateMapPanel();
    void updateToolButtons();
    void updateViewModeButtons();
    void updateUndoRedo();
    void updateItemsList();
    void updatePaintSwatches();
    void updateViewBarToggles();
    void updateViewBarDensity();
    void updateDockDensity();
    void setStatus(const QString& message);
    void setInspectorEnabled(bool enabled);
    QString defaultSaveDir() const;
    void refreshProjectNameEdit();

    PascalDocument* doc_ = nullptr;
    PascalViewport* viewport_ = nullptr;
    QWidget* viewportHost_ = nullptr;
    QFrame* dock_ = nullptr;
    bool viewBarCompact_ = false;

    // top bar
    QPushButton* backButton_ = nullptr;
    QLabel* logoBadge_ = nullptr;
    QLabel* brandTitle_ = nullptr;
    QLineEdit* projectNameEdit_ = nullptr;
    QPushButton* mode3DButton_ = nullptr;
    QPushButton* mode2DButton_ = nullptr;
    QPushButton* modeOrthoButton_ = nullptr;
    QToolButton* undoButton_ = nullptr;
    QToolButton* redoButton_ = nullptr;
    QToolButton* saveButton_ = nullptr;
    QToolButton* openButton_ = nullptr;
    QToolButton* exportButton_ = nullptr;
    QToolButton* newButton_ = nullptr;
    QButtonGroup* modeGroup_ = nullptr;

    // rail / panels
    QStackedWidget* panelStack_ = nullptr;
    QButtonGroup* railGroup_ = nullptr;
    QHash<QString, QToolButton*> railButtons_;
    QHash<QString, QPushButton*> toolButtons_;
    QButtonGroup* dockGroup_ = nullptr;
    QHash<QString, QPushButton*> dockButtons_;

    // build panel
    QLabel* buildHintLabel_ = nullptr;

    // items panel
    QLineEdit* itemSearch_ = nullptr;
    QComboBox* itemCategory_ = nullptr;
    QListWidget* itemList_ = nullptr;
    QLabel* itemDetailLabel_ = nullptr;

    // paint panel
    QLabel* paintCurrentLabel_ = nullptr;
    QHash<QString, QPushButton*> paintButtons_;

    // levels panel
    QListWidget* levelList_ = nullptr;
    QLabel* levelStatsLabel_ = nullptr;

    // scenes panel
    QHash<QString, QPushButton*> templateButtons_;

    // AI panel
    QPlainTextEdit* aiPromptEdit_ = nullptr;
    QPushButton* aiSendButton_ = nullptr;
    QPushButton* aiEditButton_ = nullptr;
    QLabel* aiOutputLabel_ = nullptr;
    QLabel* aiStatusLabel_ = nullptr;
    QFrame* aiMarkCard_ = nullptr;
    QLabel* aiMarkLabel_ = nullptr;
    QLabel* aiMarkDetail_ = nullptr;
    QPushButton* aiMarkClearButton_ = nullptr;
    QVector<QPushButton*> aiMarkSuggestionButtons_;

    // center view bar
    QComboBox* levelCombo_ = nullptr;
    QPushButton* toggleGrid_ = nullptr;
    QPushButton* toggleCutaway_ = nullptr;
    QPushButton* toggleXray_ = nullptr;
    QPushButton* toggleExploded_ = nullptr;
    QPushButton* toggleRoof_ = nullptr;
    QPushButton* toggleLabels_ = nullptr;
    QPushButton* toggleDims_ = nullptr;
    QPushButton* walkButton_ = nullptr;
    QPushButton* flyButton_ = nullptr;
    QToolButton* fitButton_ = nullptr;
    QToolButton* zoomInButton_ = nullptr;
    QToolButton* zoomOutButton_ = nullptr;
    QLabel* coordsLabel_ = nullptr;
    QLabel* hintLabel_ = nullptr;
    QLabel* measureLabel_ = nullptr;
    QLabel* viewStatsLabel_ = nullptr;

    // right panel
    QTabWidget* rightTabs_ = nullptr;
    QLabel* inspectorEmptyLabel_ = nullptr;
    QWidget* inspectorForm_ = nullptr;
    QLineEdit* inspName_ = nullptr;
    QLabel* inspTypeLabel_ = nullptr;
    QLabel* inspSubTypeLabel_ = nullptr;
    QComboBox* inspLevel_ = nullptr;
    QComboBox* inspMaterial_ = nullptr;
    QDoubleSpinBox* inspX_ = nullptr;
    QDoubleSpinBox* inspY_ = nullptr;
    QDoubleSpinBox* inspZ_ = nullptr;
    QDoubleSpinBox* inspRotation_ = nullptr;
    QDoubleSpinBox* inspWidth_ = nullptr;
    QDoubleSpinBox* inspDepth_ = nullptr;
    QDoubleSpinBox* inspHeight_ = nullptr;
    QDoubleSpinBox* inspThickness_ = nullptr;
    QDoubleSpinBox* inspSill_ = nullptr;
    QCheckBox* inspVisible_ = nullptr;
    QCheckBox* inspLocked_ = nullptr;
    QLabel* inspInfoLabel_ = nullptr;
    QPushButton* duplicateButton_ = nullptr;
    QPushButton* deleteButton_ = nullptr;

    QTreeWidget* sceneTree_ = nullptr;
    QLabel* sceneStatsLabel_ = nullptr;

    QSlider* envSunTime_ = nullptr;
    QSlider* envSunAzimuth_ = nullptr;
    QSlider* envSunAltitude_ = nullptr;
    QSlider* envExposure_ = nullptr;
    QSlider* envAmbient_ = nullptr;
    QLabel* envSunTimeValue_ = nullptr;
    QLabel* envSunAzimuthValue_ = nullptr;
    QLabel* envSunAltitudeValue_ = nullptr;
    QLabel* envExposureValue_ = nullptr;
    QLabel* envAmbientValue_ = nullptr;
    QComboBox* envSkyPreset_ = nullptr;
    QComboBox* envGroundMaterial_ = nullptr;
    QCheckBox* envShowGrid_ = nullptr;
    QCheckBox* envSnap_ = nullptr;
    QDoubleSpinBox* envSnapSize_ = nullptr;
    QCheckBox* envShowWallsBelow_ = nullptr;

    QPlainTextEdit* planSummary_ = nullptr;
    QLineEdit* planEdit_ = nullptr;
    QPushButton* planApplyButton_ = nullptr;

    // map / location tab
    OpenMapClient* openMap_ = nullptr;
    PascalMapWidget* mapWidget_ = nullptr;
    QLineEdit* mapSearchEdit_ = nullptr;
    QPushButton* mapSearchButton_ = nullptr;
    QListWidget* mapResultsList_ = nullptr;
    QLabel* mapCoordsLabel_ = nullptr;
    QLabel* mapStatusLabel_ = nullptr;
    QPushButton* mapApplyButton_ = nullptr;
    QPushButton* mapClearButton_ = nullptr;
    QCheckBox* mapShowContextCheck_ = nullptr;
    QVector<OpenMapPlace> mapSearchResults_;
    PascalGeoLocation pendingLocation_;
    bool hasPendingLocation_ = false;
    QString syncedLocationKey_;

    bool updatingUi_ = false;
    bool updatingInspector_ = false;
    bool inspectorDirtyGuard_ = false;
    QString activePanel_ = QStringLiteral("build");
    QString lastSummary_;
    QString currentPrompt_;
    QString lastStatus_;
};

} // namespace lazycoder::pascal
