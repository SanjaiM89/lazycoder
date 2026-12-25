// In-app settings overlay matching the original modal: scrim, rounded card,
// left section list and a stacked page area with Save/Cancel. Widgets use the
// theme palette; no native window frame is involved.
#pragma once

#include "core/permissions.h"
#include "core/settings.h"

#include <QHash>
#include <QSet>
#include <QVariant>
#include <QVector>
#include <QWidget>

class QAbstractButton;
class QComboBox;
class QDoubleSpinBox;
class QEvent;
class QLabel;
class QLayout;
class QTextEdit;
class QHBoxLayout;
class QLineEdit;
class QListWidget;
class QPlainTextEdit;
class QPushButton;
class QSlider;
class QSpinBox;
class QStackedWidget;
class QCheckBox;
class QVBoxLayout;

namespace lazycoder {

class Avatar;
class SwitchButton;
class ThemePicker;

class SettingsDialog : public QWidget {
  Q_OBJECT
public:
  SettingsDialog(AppSettings *settings, const QString &apiKey, QWidget *parent = nullptr,
                 const QString &workspaceRoot = QString());

  void applyTo(AppSettings *settings) const;
  QString apiKey() const;
  void setTab(const QString &tab);
  void setTestResult(bool ok, const QStringList &models, const QString &message);

signals:
  void saved();
  void cancelled();
  void toastRequested(const QString &message, bool error);
  void resetRequested();
  void testConnectionRequested(const QString &baseUrl, const QString &apiKey);
  void signOutRequested();
  void rolesChanged();
  void skillsChanged();

protected:
  void paintEvent(QPaintEvent *event) override;
  void showEvent(QShowEvent *event) override;
  void mousePressEvent(QMouseEvent *event) override;
  void keyPressEvent(QKeyEvent *event) override;
  void resizeEvent(QResizeEvent *event) override;
  bool eventFilter(QObject *watched, QEvent *event) override;

private:
  QRectF cardRect() const;
  QWidget *buildGeneralPage();
  QWidget *buildModelsPage();
  QWidget *buildPermissionsPage();
  QWidget *buildSecretsPage();
  QWidget *buildMcpPage();
  QWidget *buildAgentsPage();
  QWidget *buildAccountPage();
  QWidget *buildAboutPage();
  QWidget *buildSkillsPage();
  QWidget *buildMemoryPage();
  void refreshSkillsPage();
  void refreshMemoryPage();
  QString memoryDbPath() const;
  QString memoryScope() const;
  void refreshSecretsRows();
  void refreshRoles();
  void updateKeyState();
  void rebuildMcpList();
  void updateMcpValidation();
  bool parseMcpObject(QJsonObject *out, QString *error) const;
  void openAddServer();
  void applyDialogStyle();
  QWidget *addSettingRow(QVBoxLayout *layout, int pageIndex, const QString &title,
                         const QString &hint, QWidget *control);
  QVBoxLayout *addSection(QVBoxLayout *layout, const QString &title,
                          const QString &subtitle = QString());
  void indexPageKeywords();
  void filterNav(const QString &query);
  void cycleTab(int step);
  void requestClose();
  bool confirmDiscard();
  bool isDirty() const;
  void updateDirtyState();
  void syncPermissionPreset();
  void applyPermissionPreset(PermissionPreset preset);
  QHash<const QObject *, QVariant> snapshotValues() const;
  QString specialState() const;
  struct PricingRow {
    QWidget *host = nullptr;
    QLineEdit *model = nullptr;
    QDoubleSpinBox *input = nullptr;
    QDoubleSpinBox *output = nullptr;
    QDoubleSpinBox *cache = nullptr;
    bool removed = false;
  };
  void addPricingRow(const QString &model, double input, double output, double cache);
  QString pricingState() const;

  AppSettings draft_;
  QString apiKey_;
  QString workspaceRoot_;
  QListWidget *rolesList_ = nullptr;
  QPlainTextEdit *roleEditor_ = nullptr;
  QLabel *rolePathLabel_ = nullptr;
  QPushButton *roleSave_ = nullptr;
  QPushButton *roleDelete_ = nullptr;
  QString currentRolePath_;
  QWidget *card_ = nullptr;
  QListWidget *nav_ = nullptr;
  QStackedWidget *stack_ = nullptr;
  QLineEdit *search_ = nullptr;
  QLabel *searchEmpty_ = nullptr;
  QWidget *skillsHost_ = nullptr;
  QVBoxLayout *skillsLayout_ = nullptr;
  QLineEdit *skillsSearch_ = nullptr;
  // Memory page state.
  QWidget *memoryListHost_ = nullptr;
  QVBoxLayout *memoryListLayout_ = nullptr;
  QLineEdit *memorySearch_ = nullptr;
  QCheckBox *memoryShowClosed_ = nullptr;
  SwitchButton *memoryEnabled_ = nullptr;
  SwitchButton *memoryPaused_ = nullptr;
  SwitchButton *memoryProjectOff_ = nullptr;
  QLabel *memoryStatus_ = nullptr;
  QLabel *skillsTokenLabel_ = nullptr;
  QLabel *skillsPythonLabel_ = nullptr;
  QStringList pageKeywords_;
  QPushButton *saveButton_ = nullptr;
  QLabel *dirtyLabel_ = nullptr;
  // Baseline for unsaved-changes detection: every input widget's value plus
  // the non-widget state (engine choice, theme preview, secret drafts).
  QHash<const QObject *, QVariant> baseline_;
  QString baselineSpecial_;

  QComboBox *theme_ = nullptr;
  ThemePicker *themePicker_ = nullptr;
  QString themeChoice_;
  QLabel *profileName_ = nullptr;
  QLabel *profileEmail_ = nullptr;
  Avatar *accountAvatar_ = nullptr;
  QLabel *accountNameLabel_ = nullptr;
  QLabel *accountEmailLabel_ = nullptr;
  QPushButton *accountAuthButton_ = nullptr;
  QComboBox *density_ = nullptr;
  QComboBox *timelineDetail_ = nullptr;
  QComboBox *language_ = nullptr;
  QSlider *fontSize_ = nullptr;
  QSlider *sidebarWidth_ = nullptr;
  QComboBox *uiScale_ = nullptr;
  SwitchButton *animations_ = nullptr;
  QComboBox *sendKey_ = nullptr;
  QLineEdit *baseUrl_ = nullptr;
  QLineEdit *model_ = nullptr;
  QLineEdit *apiKeyEdit_ = nullptr;
  QSlider *temperature_ = nullptr;
  QSpinBox *maxTokens_ = nullptr;
  QTextEdit *systemPrompt_ = nullptr;
  SwitchButton *permissionRead_ = nullptr;
  SwitchButton *permissionWrite_ = nullptr;
  SwitchButton *permissionCommands_ = nullptr;
  QVector<QAbstractButton *> permissionPresetCards_;
  QLabel *permissionPresetSummary_ = nullptr;
  QWidget *permissionRiskCard_ = nullptr;
  QCheckBox *permissionRiskAck_ = nullptr;
  QPushButton *permissionRiskEnable_ = nullptr;
  PermissionPreset pendingPermissionPreset_ = PermissionPreset::Custom;
  SwitchButton *sandbox_ = nullptr;
  SwitchButton *acpHost_ = nullptr;
  SwitchButton *subagents_ = nullptr;
  SwitchButton *swarmEnabled_ = nullptr;
  SwitchButton *enableTools_ = nullptr;
  QSpinBox *maxToolRounds_ = nullptr;
  QSpinBox *maxGoalRounds_ = nullptr;
  QSpinBox *subagentDepth_ = nullptr;
  QSpinBox *subagentMaxLive_ = nullptr;
  QSpinBox *subagentMaxTurns_ = nullptr;
  QSpinBox *swarmConcurrent_ = nullptr;
  QSpinBox *swarmDepth_ = nullptr;
  QSpinBox *swarmBudget_ = nullptr;
  QSpinBox *swarmTimeout_ = nullptr;
  QSpinBox *goalBlockedAfter_ = nullptr;
  SwitchButton *notifications_ = nullptr;
  // Secrets tab state (settings.js secretDraft semantics).
  QHash<QString, QString> secretDraft_;
  QSet<QString> secretRemoved_;
  QWidget *secretsListHost_ = nullptr;
  QLabel *secretsNotice_ = nullptr;
  QPushButton *vaultButton_ = nullptr;
  QPushButton *changePasswordButton_ = nullptr;
  QPushButton *forgetPasswordButton_ = nullptr;
  QLineEdit *secretNameEdit_ = nullptr;
  QLineEdit *secretValueEdit_ = nullptr;
  QTextEdit *mcp_ = nullptr;
  QLabel *mcpError_ = nullptr;
  QWidget *mcpListHost_ = nullptr;
  QVBoxLayout *mcpListLayout_ = nullptr;
  QPushButton *addServerButton_ = nullptr;
  QWidget *mcpJsonContainer_ = nullptr;
  QPushButton *mcpJsonToggle_ = nullptr;
  // Models tab state.
  QComboBox *preset_ = nullptr;
  QLabel *keyStateLabel_ = nullptr;
  QPushButton *clearKeyButton_ = nullptr;
  QPushButton *testButton_ = nullptr;
  QLabel *testNoteLabel_ = nullptr;
  QLabel *testResultLabel_ = nullptr;
  QWidget *chipsHost_ = nullptr;
  QLayout *chipsLayout_ = nullptr;
  QWidget *extrasHost_ = nullptr;
  QWidget *pricingHost_ = nullptr;
  QVBoxLayout *pricingLayout_ = nullptr;
  QVector<PricingRow> pricingRows_;
  QLineEdit *claudeKeyEdit_ = nullptr;
  QLineEdit *opencodeKeyEdit_ = nullptr;
  QString activeEngine_;
  bool baseUrlTouched_ = false;
  bool modelTouched_ = false;
  bool keyTouched_ = false;
  bool keyCleared_ = false;
  QLineEdit *cliCommand_ = nullptr;
  QLineEdit *claudeModel_ = nullptr;
  QLineEdit *opencodeModel_ = nullptr;
  QLineEdit *antigravityModel_ = nullptr;
  QLineEdit *claudePath_ = nullptr;
  QLineEdit *opencodePath_ = nullptr;
  QLabel *opencodeStatus_ = nullptr;
  QLineEdit *antigravityPath_ = nullptr;
};

} // namespace lazycoder
