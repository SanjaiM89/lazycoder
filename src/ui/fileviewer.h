// Shared file viewer used everywhere a non-text file is shown: editor tabs,
// the live preview panel, attachment cards and tool results. One widget per
// file with a common header (name, size, Open externally, Show in folder,
// reload on disk change), async off-thread parsing, loading/empty/error
// states, and a renderer per kind.
#pragma once

#include "ui/filepreview.h"
#include "ui/fileviewerparts.h"

#include <QJsonDocument>
#include <QPointer>
#include <QString>
#include <QWidget>

class QLabel;
class QStackedWidget;
class QVBoxLayout;
class QFileSystemWatcher;
class QTimer;

namespace lazycoder {

// Platform-aware "Show in folder" (Explorer select / Finder reveal / file manager).
void revealInFolder(const QString &path);

class FileViewer : public QWidget {
  Q_OBJECT
public:
  explicit FileViewer(const QString &path, QWidget *parent = nullptr);
  ~FileViewer() override;

  QString path() const { return path_; }
  FileKind kind() const { return kind_; }
  void setPath(const QString &path);
  void reload();
  // "loading" | "ready" | "error" | "empty"
  QString state() const { return state_; }
  QWidget *contentWidget() const { return contentHost_; }
  // Stops media playback / releases web views (called when a tab closes).
  void stopPlayback();

  static QString cacheDirectory();

  struct Loaded;

signals:
  void toastRequested(const QString &message, bool error);
  void stateChanged(const QString &state);

private:
  void startLoad(bool diskChange);
  void applyLoaded(const Loaded &loaded, bool diskChange);
  void showError(const QString &message);
  void showEmpty(const QString &message);
  void showLoading();
  void clearContent();
  void watchPath();
  void updateHeader();
  QWidget *buildPdfView(const QString &file, const QString &message, bool showErrorOnFail = true);
  QWidget *buildMediaView();
  QWidget *buildHtmlView(const QByteArray &raw);
  QWidget *buildMarkdownView(const QByteArray &raw);
  QWidget *buildJsonView(const QJsonDocument &doc, const QString &error, const QString &rawExcerpt);
  QWidget *buildDocumentView(const Loaded &loaded);
  void openExternally();
  void showInFolder();

  QString path_;
  FileKind kind_ = FileKind::Binary;
  QString state_ = QStringLiteral("loading");

  QLabel *nameLabel_ = nullptr;
  QLabel *metaLabel_ = nullptr;
  QStackedWidget *stack_ = nullptr;
  QWidget *loadingPage_ = nullptr;
  QWidget *errorPage_ = nullptr;
  QLabel *errorLabel_ = nullptr;
  QWidget *contentHost_ = nullptr;
  QVBoxLayout *contentLayout_ = nullptr;
  QWidget *header_ = nullptr;

  QFileSystemWatcher *watcher_ = nullptr;
  QTimer *reloadTimer_ = nullptr;
  class LoadWatcher;
  LoadWatcher *loadWatcher_ = nullptr;
  quint64 loadGeneration_ = 0;
  qint64 lastSize_ = 0;
  qint64 lastMtime_ = 0;
  QImage previousImage_;
  bool hasPreviousImage_ = false;
  QPointer<ImageViewer> imageViewer_;
  QPointer<QWidget> networkView_;
  QPointer<QObject> mediaPlayer_;
};

} // namespace lazycoder
