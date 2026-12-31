// Message composer shared by the home and task views: auto-growing input,
// attachments, agent/ask mode switch, model chip and a send button that turns
// into stop (or queue) while a turn runs.
#pragma once

#include <QHash>
#include <QJsonArray>
#include <QLineEdit>
#include <QJsonObject>
#include <QMimeData>
#include <QPixmap>
#include <QStringList>
#include <QVector>
#include <QWidget>
#include "ui/modelpickerdata.h"
#include "ui/motion.h"

#include <functional>
#include <memory>

class QAbstractButton;
class QLabel;
class QPlainTextEdit;

namespace lazycoder {

class IconButton;

// Per-model token/cost totals shown in the usage panel.
struct ComposerModelUsage {
  QString name;
  qint64 input = 0;
  qint64 output = 0;
  double cost = 0;
  bool hasCost = false;
  bool estimated = false;
};

// composer.js updateStats input: session aggregates plus live extras.
struct ComposerStats {
  bool live = false;
  double liveSpeed = 0;
  qint64 liveTokens = 0;
  QJsonObject sessionUsage;
  qint64 sessionTokens = 0;
  QJsonObject lastUsage;
  QJsonObject timing;
  double tokensPerSecond = 0;
  // Context occupancy (unknown until an exact prompt count exists).
  bool hasContext = false;
  qint64 contextUsed = 0;
  int contextLimit = 0;
  bool contextEstimated = false;
  // Character-based estimates shown before the engine reports real usage.
  bool inputEstimated = false;
  bool outputEstimated = false;
  bool liveSpeedEstimated = false;
  // Provider-reported or user-priced cost; flags distinguish "free" ($0.00)
  // from "unknown" (—). Input/output breakdown exists only when prices are
  // configured (or provider cost plus configured prices).
  bool hasSessionCost = false;
  double sessionCost = 0;
  bool hasLastTurnCost = false;
  double lastTurnCost = 0;
  bool hasInputCost = false;
  double inputCost = 0;
  bool hasOutputCost = false;
  double outputCost = 0;
  QVector<ComposerModelUsage> models;
};

// Provider-reported reasoning effort levels. Levels vary per model (a
// gpt-5 offers minimal..high, an OpenCode free model low/high/max), so the
// picker list comes from the provider catalog (models.dev, the same source
// OpenCode itself uses) and from effort fields on endpoint /models entries
// when a gateway exposes them - never from a hardcoded list.
QStringList effortValuesFromOptions(const QJsonArray &reasoningOptions);
QStringList effortValuesFromModelObject(const QJsonObject &model);
// Catalog shape: {provider: {models: {id: {reasoning_options: [...]}}}}.
// Result is keyed by both "provider/model" and the bare model id (first
// provider in priority order wins the bare key).
QHash<QString, QStringList> parseProviderEffortCatalog(const QJsonObject &catalog);

#include "ui/modelpickerdata.h"

class IconButton;
class ModelCatalog;
class ModelPicker;

namespace audio {
class MicButton;
class AudioWaveWidget;
class AudioDownloadBar;
}

class Composer : public QWidget {
  Q_OBJECT
public:
  explicit Composer(QWidget *parent = nullptr, bool compact = false);
  ~Composer() override;

  void setBusy(bool busy);
  bool isBusy() const { return busy_; }
  // Translucent, frosted card over a custom Home background image.
  void setBackdropActive(bool active);
  // Re-reads snow::enabled() after the setting changes.
  void applySnow();
  // Lets embedded chat surfaces opt out of the decorative snow drift.
  void setSnowCapEnabled(bool enabled);
  void setPlaceholder(const QString &text);
  void setMode(const QString &mode);
  QString mode() const { return mode_; }
  void setSendKey(const QString &key) { sendKey_ = key; }
  void setModelLabel(const QString &label, bool connected = true);
  void setPermissions(bool read, bool write, bool commands);
  // Looks up a stored attachment record by (kind, contextId) so pasting
  // copied chat text containing inline tokens restores thumbnails.
  void setAttachmentResolver(std::function<QJsonObject(const QString &, const QString &)> resolver)
  {
    attachmentResolver_ = std::move(resolver);
  }
  void setModelOptions(const QStringList &models);
  void setFavourites(const QStringList &favourites);
  QStringList favourites() const { return favourites_; }
  void setWorkspaceInfo(const QString &location, const QString &branch);
  void setStatusRowVisible(bool visible);
  void showModelPopover();
  void showAccessPopover();
  void showModeMenu();
  void updateStats(const ComposerStats &stats);
  // Full model-picker state (composer.js openModel groups).
  void setEngineState(const QString &engine, const QString &endpointModel,
                      const QStringList &recentModels, const QString &claudeModel,
                      const QString &opencodeModel, const QString &antigravityModel,
                      bool hasClaudeKey, const QString &reasoningEffort);
  void setDetectedModels(const QString &provider, const QStringList &models);
  void setDetectedNote(const QString &provider, const QString &note);
  void addEndpointModels(const QStringList &models);
  void setProviderEfforts(const QHash<QString, QStringList> &efforts);
  void setEndpointEfforts(const QHash<QString, QStringList> &efforts);
  void setModelCatalog(ModelCatalog *catalog);
  ModelPickerData pickerData() const;
  void focusInput();
  // Slash-menu skill rows (/skill:<name>), fed by MainWindow from skill
  // discovery for the current workspace.
  void setSlashSkills(const QVector<QPair<QString, QString>> &skills);
  // Skill body loaded via /skill:<name> with no argument: prepended to the
  // next submitted message (MainWindow sets it after loading the skill).
  void setPendingSkill(const QString &name, const QString &body);
  void clear();
  QString text() const;
  void setText(const QString &text);
  void setAttachments(const QJsonArray &attachments);
  void openAttachDialog();

signals:
  void submitted(const QString &content, const QString &mode, const QJsonArray &attachments);
  void commandRequested(const QString &command, const QString &argument);
  void stopRequested();
  void modelRequested();
  void modeChanged(const QString &mode);
  void permissionsChanged(bool read, bool write, bool commands);
  void settingsRequested();
  void modelSelected(const QString &model);
  void providerModelSelected(const QString &provider, const QString &model);
  void reasoningChanged(const QString &level);
  void favouritesChanged(const QStringList &favourites);
  void modelSettingsRequested();
  void modelPickerOpened();
  void skillRequested(const QString &name, const QString &argument);
  void compressRequested();

protected:
  bool eventFilter(QObject *watched, QEvent *event) override;

  void paintEvent(QPaintEvent *event) override;
  void resizeEvent(QResizeEvent *event) override;
  void hideEvent(QHideEvent *event) override;
  void dragEnterEvent(QDragEnterEvent *event) override;
  void dragLeaveEvent(QDragLeaveEvent *event) override;
  void dropEvent(QDropEvent *event) override;

private:
  void updateSend();
  void submit();
  void addAttachment(const QString &path);
  void refreshAttachments();
  // Inline attachment tokens (T3 composer context references): inserting a
  // token at the cursor links the words to the attachment for the agent.
  void insertAttachmentToken(const QJsonObject &record);
  void removeAttachmentToken(const QString &contextId);
  void ensureInlineTokens();
  void refreshTokenSelections();
  void grow();
  void updateResponsiveLayout();
  void refreshPlaceholder();
  void updateSlashMenu();
  // Menu selection fills the command into the input (does not execute);
  // pressing Enter submits it through the normal slash parsing in submit().
  void fillCommand(const QString &command);
  bool addPasted(const QMimeData *data);
  void addFiles(const QList<QUrl> &urls);
  // Returns the assigned display label (empty when rejected).
  QString addRecord(const QJsonObject &record, bool insertToken = true);
  QWidget *makeAttachmentWidget(const QJsonObject &record);
  void updateAccessLabel();
  void updateInputPalette();
  void updateStatusRow();
  void showUsagePanel();
  void placePopover(QWidget *card, QWidget *anchor, bool alignRight);
  void onAudioMicClicked();
  void showAudioSetup();
  void beginAudioDictation();
  void applyLiveAudioText();
  void restoreAudioBaseText();
  void finishAudioUi();
  void updateAudioUi();

  QPlainTextEdit *input_ = nullptr;
  QWidget *attach_ = nullptr;
  QWidget *send_ = nullptr;
  QWidget *cardArea_ = nullptr;
  bool backdropActive_ = false;
  QWidget *statusRow_ = nullptr;
  QWidget *statusLeft_ = nullptr;
  QLabel *statusBranchIcon_ = nullptr;
  QLabel *statusFolderIcon_ = nullptr;
  QLabel *statusLocationLabel_ = nullptr;
  QLabel *statusBranchLabel_ = nullptr;
  QLabel *statusInputLabel_ = nullptr;
  QLabel *statusOutputLabel_ = nullptr;
  QLabel *statusCostLabel_ = nullptr;
  QWidget *modelChip_ = nullptr;
  QWidget *accessChip_ = nullptr;
  QWidget *accessPopover_ = nullptr;
  QWidget *statPopover_ = nullptr;
  QVector<QPair<QString, QString>> slashSkills_;
  QString pendingSkillName_;
  QString pendingSkillBody_;
  bool pasteAsText_ = false;
  void trackPopover(QWidget *card);
  void refreshModelChip();
  void hidePopovers();
  void hideSlashMenu();
  QStringList effortsFor(const QString &selectedKey) const;
  QWidget *modelPopover_ = nullptr;
  QWidget *modePopover_ = nullptr;
  QWidget *attachmentHost_ = nullptr;
  QWidget *statsHost_ = nullptr;
  // Stat pills are created once and reused (text/visibility updated per
  // tick); recreating them at 4Hz churned widgets and signal connections.
  QAbstractButton *speedPill_ = nullptr; // StatPillButton (cpp-local type)
  QAbstractButton *usagePill_ = nullptr;
  QLabel *sessionStatsLabel_ = nullptr;
  ComposerStats lastStats_;
  QStringList favourites_;
  QString workspaceLocation_ = QStringLiteral("Local");
  QString workspaceBranch_;
  bool statusRowVisible_ = true;
  bool snowCapEnabled_ = true;
  bool dragOver_ = false;
  motion::HoverTransition focusTransition_;
  qreal focusT_ = 0.0;

  // Model picker state.
  QString engineId_ = QStringLiteral("local");
  QString endpointModel_;
  QStringList recentModels_;
  QString claudeModel_;
  QString opencodeModel_;
  QString antigravityModel_;
  bool hasClaudeKey_ = false;
  QString reasoningEffort_ = QStringLiteral("auto");
  QStringList endpointFetchedModels_;
  QHash<QString, QStringList> detectedModels_;
  QHash<QString, QString> detectedNotes_;
  QHash<QString, QStringList> providerEfforts_;
  QHash<QString, QStringList> endpointEfforts_;
  // True once either effort catalog has landed. Model picks must not
  // reset a chosen effort to Auto while the catalog is still in flight
  // (effortsFor() is empty then, which used to wipe e.g. Max on the
  // first picker open of a session).
  bool effortsCatalogLoaded_ = false;
  std::shared_ptr<std::function<void()>> pickerRenderList_;
  std::shared_ptr<std::function<void()>> pickerRenderReasoning_;
  QVector<QPair<QString, QString>> pickerRows_;
  QString pickerSelected_;
  QString pickerFilter_ = QStringLiteral("all");
  QLineEdit *pickerSearch_ = nullptr;
  ModelPicker *picker_ = nullptr;
  ModelCatalog *catalog_ = nullptr;
  QWidget *modeSwitchWidget_ = nullptr;
  bool compact_ = false;
  bool busy_ = false;
  QString mode_ = QStringLiteral("agent");
  QString sendKey_ = QStringLiteral("enter");
  QString modelLabel_ = QStringLiteral("Configure a model");
  int growWidth_ = -1; // last viewport width grow() ran at (layout freshness)
  QString fullPlaceholder_;
  bool modelConnected_ = true;
  bool permissionRead_ = true;
  bool permissionWrite_ = false;
  bool permissionCommands_ = false;
  QStringList modelOptions_;
  QJsonArray attachments_;
  QHash<QString, QPixmap> attachmentThumbs_;
  qint64 attachmentThumbBytes_ = 0;
  std::function<QJsonObject(const QString &, const QString &)> attachmentResolver_;
  QWidget *slash_ = nullptr;

  audio::MicButton *mic_ = nullptr;
  audio::AudioWaveWidget *audioWave_ = nullptr;
  audio::AudioDownloadBar *audioDownloadBar_ = nullptr;
  QWidget *audioLiveRow_ = nullptr;
  QLabel *audioLiveLabel_ = nullptr;
  bool audioRecording_ = false;
  bool audioFinalReceived_ = false;
  QString audioPrefix_;
  QString audioSuffix_;
  QString audioLiveCommitted_;
  QString audioLivePartial_;
};

// Options for one picker instance. Chat uses defaults; Team passes compact
// placement/help/shortcut settings.
struct ModelPickerOptions {
  bool compact = false;
  bool shortcuts = true;
  bool autoPosition = true;
  int wantedHeight = 440;
  bool showComposerFooterText = true;
  bool showReasoningHelp = true;
  // Called right before the card is shown; used by Team to position/size the
  // popup with placePopup instead of the picker's default placement.
  std::function<void(QWidget *, QWidget *)> place;
};

// Reusable model selector popover. The chat composer drives one instance;
// other screens (Team Mode roles) can host their own so picking a model
// never mutates the chat's selected model.
class ModelPicker : public QWidget {
public:
  explicit ModelPicker(QWidget *parent = nullptr);
  ~ModelPicker() override;
  void setDataSource(std::function<ModelPickerData()> source) { dataSource_ = std::move(source); }
  void setOptions(const ModelPickerOptions &options) {
    options_ = options;
    shortcutsEnabled_ = options.shortcuts;
  }
  void setCatalog(ModelCatalog *catalog) { catalog_ = catalog; }
  void refresh();
  void open(QWidget *anchor);
  void close();
  void setFavourites(const QStringList &favourites) { favourites_ = favourites; if (open_) refresh(); }
  bool isOpen() const { return open_; }

  std::function<void(const QString &provider, const QString &model)> onModelSelected;
  std::function<void(const QString &level)> onReasoningChanged;
  std::function<void(const QStringList &favourites)> onFavouritesChanged;
  std::function<void()> onModelSettingsRequested;
  std::function<void()> onPickerOpened;
  std::function<void()> onClosed;

protected:
  bool eventFilter(QObject *watched, QEvent *event) override;

private:
  void syncData();
  QString currentKey() const;
  QStringList effortsFor(const QString &selectedKey) const;

  QString engineId_ = QStringLiteral("local");
  QString endpointModel_;
  QStringList recentModels_;
  QStringList endpointFetchedModels_;
  QString claudeModel_;
  QString opencodeModel_;
  QString antigravityModel_;
  QStringList websiteModels_;
  QStringList claudeModels_;
  QStringList endpointModels_;
  QString currentProvider_;
  QString currentModel_;
  QString currentEffort_;
  bool hasClaudeKey_ = false;
  QString reasoningEffort_ = QStringLiteral("auto");
  QHash<QString, QStringList> detectedModels_;
  QHash<QString, QString> detectedNotes_;
  QHash<QString, QStringList> providerEfforts_;
  QHash<QString, QStringList> endpointEfforts_;
  bool effortsCatalogLoaded_ = false;
  QStringList favourites_;
  QString pickerSelected_;
  QString pickerFilter_ = QStringLiteral("all");
  QVector<QPair<QString, QString>> pickerRows_;
  QLineEdit *pickerSearch_ = nullptr;
  std::shared_ptr<std::function<void()>> pickerRenderList_;
  std::shared_ptr<std::function<void()>> pickerRenderReasoning_;
  QWidget *card_ = nullptr;
  QWidget *anchor_ = nullptr;
  bool open_ = false;
  bool pendingEffortPick_ = false;
  ModelPickerOptions options_;
  ModelCatalog *catalog_ = nullptr;
  bool currentOverride_ = false;
  bool shortcutsEnabled_ = true;
  std::function<ModelPickerData()> dataSource_;
};

// Create a picker filled from a ModelCatalog and kept up to date while open.
// Chosen/reasoning callbacks are deliberately not connected here: chat and
// Team each handle their own choice.
ModelPicker *createModelPicker(QWidget *anchor, ModelCatalog *catalog,
                              const ModelPickerOptions &options);

} // namespace lazycoder
