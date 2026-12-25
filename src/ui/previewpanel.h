// Live preview panel: tabs, address bar with history, and a native viewer for
// local files (markdown, text/code, images). Web pages render in an embedded
// QWebEngineView when the build found Qt WebEngine (LAZYCODER_WEBENGINE);
// otherwise they open in the system browser.
#pragma once

#include <QJsonArray>
#include <QWidget>

#ifdef LAZYCODER_WEBENGINE
class QWebEngineView;
#endif

class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QStackedWidget;
class QTabBar;
class QTextEdit;
class QVBoxLayout;

namespace lazycoder {

#ifdef LAZYCODER_WEBENGINE
class RecordingInterceptor;
#endif
class IconButton;

class PreviewPanel : public QWidget {
  Q_OBJECT
public:
  explicit PreviewPanel(QWidget *parent = nullptr);
  ~PreviewPanel() override;

  void setWorkspace(const QString &root);
  void openFile(const QString &path);
  void openUrl(const QString &url);
  void openDefaultFile();
#ifdef LAZYCODER_WEBENGINE
  QWebEngineView *webViewAt(int index) const;
#endif
  QStringList consoleLogAt(int index) const;
  QJsonArray networkLogAt(int index) const;
  bool isLoadingAt(int index) const;
  void setViewportAt(int index, int width, int height);
  void openNewTab(const QString &target);
  int tabCount() const { return tabs_.size(); }
  QString tabTargetAt(int index) const;
  QString tabTitleAt(int index) const;
  int activeTabIndex() const { return activeTab_; }
  void selectTabAt(int index);
  void closeTabAt(int index);
  bool hasContent() const { return !tabs_.isEmpty() && !tabs_[activeTab_].target.isEmpty(); }

signals:
  void closeRequested();
  void toastRequested(const QString &message, bool error);
  // A tab row was erased (indices above it shift). Not emitted for the
  // sole-tab reset, which keeps the row and only destroys its web view.
  void tabClosed(int index);

protected:
  bool eventFilter(QObject *watched, QEvent *event) override;
  void paintEvent(QPaintEvent *event) override;
  void showEvent(QShowEvent *event) override;

private:
  struct Tab {
    QString title;
    QString target;
    QStringList history;
    int historyIndex = -1;
    QStringList consoleLog;
    QJsonArray networkLog;
    bool loading = false;
#ifdef LAZYCODER_WEBENGINE
    QWebEngineView *web = nullptr;
#endif
  };

  void addTab(const QString &target = QString());
  void closeTab(int index);
  void selectTab(int index);
  void navigate(const QString &target, bool push = true);
  void renderTarget(const QString &target);
  void goBack();
  void goForward();
  void updateNavigation();
  void setTabTitle(int index, const QString &title);
  void showText(const QString &text, bool mono);
  void showMarkdown(const QString &text);
  void showImage(const QString &path);
  void showPreviewWidget(QWidget *widget);
  void clearPreview();
  void showExternal(const QString &url);
#ifdef LAZYCODER_WEBENGINE
  bool showWeb(const QString &url);
#endif
  void destroyTabWeb(Tab &tab);
  void resetTab(int index);
  void showEmpty();
  QString resolve(const QString &target) const;

  QVector<Tab> tabs_;
  int activeTab_ = 0;
  QString workspace_;
  bool switching_ = false;

  QTabBar *tabBar_ = nullptr;
  QLineEdit *url_ = nullptr;
  QStackedWidget *body_ = nullptr;
  QLabel *emptyView_ = nullptr;
  QPlainTextEdit *textView_ = nullptr;
  QTextEdit *markdownView_ = nullptr;
  QLabel *imageView_ = nullptr;
  QWidget *externalView_ = nullptr;
  QLabel *externalLabel_ = nullptr;
  QWidget *previewHost_ = nullptr;
  QVBoxLayout *previewLayout_ = nullptr;
  IconButton *back_ = nullptr;
  IconButton *forward_ = nullptr;
#ifdef LAZYCODER_WEBENGINE
  RecordingInterceptor *interceptor_ = nullptr;
  bool downloadHookInstalled_ = false;
#endif
};

} // namespace lazycoder
