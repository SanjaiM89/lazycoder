// Message composer shared by the home and task views: auto-growing input,
// attachments, agent/ask mode switch, model chip and a send button that turns
// into stop (or queue) while a turn runs.
#pragma once

#include <QHash>
#include <QJsonArray>
#include <QLineEdit>
#include <QJsonObject>
#include <QMimeData>
#include <QWidget>

class QPlainTextEdit;

namespace lazycoder {

class IconButton;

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
};

class Composer : public QWidget {
  Q_OBJECT
public:
  explicit Composer(QWidget *parent = nullptr, bool compact = false);

  void setBusy(bool busy);
  bool isBusy() const { return busy_; }
  void setPlaceholder(const QString &text);
  void setMode(const QString &mode);
  QString mode() const { return mode_; }
  void setSendKey(const QString &key) { sendKey_ = key; }
  void setModelLabel(const QString &label, bool connected = true);
  void setPermissions(bool read, bool write, bool commands);
  void setModelOptions(const QStringList &models);
  void showModelPopover();
  void showAccessPopover();
  void updateStats(const ComposerStats &stats);
  // Full model-picker state (composer.js openModel groups).
  void setEngineState(const QString &engine, const QString &endpointModel,
                      const QStringList &recentModels, const QString &claudeModel,
                      const QString &opencodeModel, const QString &antigravityModel,
                      bool hasClaudeKey, const QString &reasoningEffort);
  void setDetectedModels(const QString &provider, const QStringList &models);
  void addEndpointModels(const QStringList &models);
  void focusInput();
  void clear();
  QString text() const;
  void setText(const QString &text);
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
  void modelSettingsRequested();
  void modelPickerOpened();

protected:
  bool eventFilter(QObject *watched, QEvent *event) override;

  void paintEvent(QPaintEvent *event) override;
  void resizeEvent(QResizeEvent *event) override;
  void dragEnterEvent(QDragEnterEvent *event) override;
  void dropEvent(QDropEvent *event) override;

private:
  void updateSend();
  void submit();
  void addAttachment(const QString &path);
  void grow();
  void updateSlashMenu();
  void applyCommand(const QString &command);
  bool addPasted(const QMimeData *data);
  void addFiles(const QList<QUrl> &urls);
  void addRecord(const QJsonObject &record);
  void updateAccessLabel();

  QPlainTextEdit *input_ = nullptr;
  IconButton *attach_ = nullptr;
  QWidget *send_ = nullptr;
  QWidget *modelChip_ = nullptr;
  QWidget *accessChip_ = nullptr;
  QWidget *accessPopover_ = nullptr;
  bool pasteAsText_ = false;
  void trackPopover(QWidget *card);
  void hidePopovers();
  QWidget *modelPopover_ = nullptr;
  QWidget *attachmentHost_ = nullptr;
  QWidget *statsHost_ = nullptr;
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
  QVector<QPair<QString, QString>> pickerRows_;
  QString pickerSelected_;
  QString pickerFilter_ = QStringLiteral("all");
  QLineEdit *pickerSearch_ = nullptr;
  QWidget *modeSwitchWidget_ = nullptr;
  bool compact_ = false;
  bool busy_ = false;
  QString mode_ = QStringLiteral("agent");
  QString sendKey_ = QStringLiteral("enter");
  QString modelLabel_ = QStringLiteral("Configure a model");
  bool modelConnected_ = true;
  bool permissionRead_ = true;
  bool permissionWrite_ = false;
  bool permissionCommands_ = false;
  QStringList modelOptions_;
  QJsonArray attachments_;
  QWidget *slash_ = nullptr;
};

} // namespace lazycoder
