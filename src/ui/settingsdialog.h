// In-app settings overlay matching the original modal: scrim, rounded card,
// left section list and a stacked page area with Save/Cancel. Widgets use the
// theme palette; no native window frame is involved.
#pragma once

#include "core/settings.h"

#include <QHash>
#include <QSet>
#include <QWidget>

class QComboBox;
class QLabel;
class QTextEdit;
class QHBoxLayout;
class QLineEdit;
class QListWidget;
class QPushButton;
class QSlider;
class QSpinBox;
class QStackedWidget;

namespace lazycoder {

class SwitchButton;
class ThemePicker;

class SettingsDialog : public QWidget {
  Q_OBJECT
public:
  SettingsDialog(AppSettings *settings, const QString &apiKey, QWidget *parent = nullptr);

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

protected:
  void paintEvent(QPaintEvent *event) override;
  void showEvent(QShowEvent *event) override;
  void mousePressEvent(QMouseEvent *event) override;
  void keyPressEvent(QKeyEvent *event) override;
  void resizeEvent(QResizeEvent *event) override;

private:
  QRectF cardRect() const;
  QWidget *buildGeneralPage();
  QWidget *buildModelsPage();
  QWidget *buildPermissionsPage();
  QWidget *buildSecretsPage();
  QWidget *buildMcpPage();
  QWidget *buildAboutPage();
  void refreshSecretsRows();
  void updateKeyState();

  AppSettings draft_;
  QString apiKey_;
  QWidget *card_ = nullptr;
  QLabel *navKeyState_ = nullptr;
  QListWidget *nav_ = nullptr;
  QStackedWidget *stack_ = nullptr;

  QComboBox *theme_ = nullptr;
  ThemePicker *themePicker_ = nullptr;
  QString themeChoice_;
  QLineEdit *profileName_ = nullptr;
  QLineEdit *profileEmail_ = nullptr;
  QComboBox *density_ = nullptr;
  QComboBox *language_ = nullptr;
  QSlider *fontSize_ = nullptr;
  QSlider *sidebarWidth_ = nullptr;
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
  SwitchButton *sandbox_ = nullptr;
  SwitchButton *acpHost_ = nullptr;
  SwitchButton *subagents_ = nullptr;
  SwitchButton *enableTools_ = nullptr;
  QSpinBox *maxToolRounds_ = nullptr;
  QSpinBox *maxGoalRounds_ = nullptr;
  QSpinBox *subagentDepth_ = nullptr;
  QSpinBox *goalBlockedAfter_ = nullptr;
  SwitchButton *notifications_ = nullptr;
  // Secrets tab state (settings.js secretDraft semantics).
  QHash<QString, QString> secretDraft_;
  QSet<QString> secretRemoved_;
  QWidget *secretsListHost_ = nullptr;
  QLineEdit *secretNameEdit_ = nullptr;
  QLineEdit *secretValueEdit_ = nullptr;
  QTextEdit *mcp_ = nullptr;
  QLineEdit *updateUrl_ = nullptr;
  // Models tab state.
  QComboBox *preset_ = nullptr;
  QLabel *keyStateLabel_ = nullptr;
  QPushButton *clearKeyButton_ = nullptr;
  QPushButton *testButton_ = nullptr;
  QLabel *testNoteLabel_ = nullptr;
  QLabel *testResultLabel_ = nullptr;
  QWidget *chipsHost_ = nullptr;
  QHBoxLayout *chipsLayout_ = nullptr;
  QWidget *extrasHost_ = nullptr;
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
  QLineEdit *antigravityPath_ = nullptr;
};

} // namespace lazycoder
