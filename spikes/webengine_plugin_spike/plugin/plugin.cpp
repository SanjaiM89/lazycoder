#include "spike_interface.h"

#include <QDebug>
#include <QDir>
#include <QFileInfo>
#include <QWebEnginePage>
#include <QWebEngineSettings>
#include <QWebEngineView>

#include <utility>

class BrowserSpike final : public QObject, public BrowserSpikeInterface
{
  Q_OBJECT
  Q_INTERFACES(BrowserSpikeInterface)
  Q_PLUGIN_METADATA(IID BrowserSpikeInterface_iid FILE "browser_spike.json")

public:
  void setInstallDir(const QString &dir) override
  {
    installDir_ = QDir(dir).absolutePath();
    const QDir root(installDir_);
    const QString helper = root.filePath(QStringLiteral("bin/QtWebEngineProcess"));
    const QString resources = root.filePath(QStringLiteral("resources"));
    const QString locales = root.filePath(QStringLiteral("translations/qtwebengine_locales"));
    const QString libs = root.filePath(QStringLiteral("lib"));

    // Must happen before QWebEngine* allocates the first profile.
    qputenv("QTWEBENGINEPROCESS_PATH", QDir::toNativeSeparators(helper).toUtf8());
    qputenv("QTWEBENGINE_RESOURCES_PATH", QDir::toNativeSeparators(resources).toUtf8());
    qputenv("QTWEBENGINE_LOCALES_PATH", QDir::toNativeSeparators(locales).toUtf8());

    // The helper is a normal ELF binary living in the downloaded folder; it
    // inherits this so it can find libQt6WebEngineCore without system packages.
    const QByteArray existing = qgetenv("LD_LIBRARY_PATH");
    const QByteArray combined = QDir::toNativeSeparators(libs).toUtf8()
        + (existing.isEmpty() ? QByteArray() : QByteArray(":") + existing);
    qputenv("LD_LIBRARY_PATH", combined);

    // Keep sandbox and web security on; refuse to run if someone disabled them.
    if (qEnvironmentVariableIsSet("QTWEBENGINE_DISABLE_SANDBOX")
        || qEnvironmentVariableIntValue("QTWEBENGINE_DISABLE_SANDBOX") != 0) {
      qWarning("Refusing to start browser spike with sandbox disabled");
    }

    qInfo().noquote() << "SPIKE_PLUGIN installDir=" << installDir_
                      << "helper=" << helper
                      << "resources=" << resources
                      << "locales=" << locales;
  }

  QWidget *createView(QWidget *parent) override
  {
    view_ = new QWebEngineView(parent);
    QWebEngineSettings *settings = view_->settings();
    settings->setAttribute(QWebEngineSettings::JavascriptEnabled, true);
    // Default web security stays enabled (LocalContentCanAccessRemoteUrls etc.
    // left at Qt defaults; no --disable-web-security anywhere).

    connect(view_, &QWebEngineView::loadFinished, this, [this](bool ok) {
      if (loadFinished_) loadFinished_(ok);
    });
    connect(view_, &QWebEngineView::titleChanged, this, [this](const QString &title) {
      if (titleChanged_) titleChanged_(title);
    });
    return view_;
  }

  void load(const QUrl &url) override
  {
    if (view_) view_->load(url);
  }

  bool isLoading() const override
  {
    return view_ ? view_->page()->isLoading() : false;
  }

  QString title() const override
  {
    return view_ ? view_->title() : QString();
  }

  void runJavaScript(const QString &script,
                     std::function<void(const QVariant &)> done) override
  {
    if (!view_) {
      if (done) done(QVariant());
      return;
    }
    view_->page()->runJavaScript(script, [done = std::move(done)](const QVariant &value) {
      if (done) done(value);
    });
  }

  void setLoadFinishedCallback(std::function<void(bool)> done) override
  {
    loadFinished_ = std::move(done);
  }

  void setTitleChangedCallback(std::function<void(const QString &)> done) override
  {
    titleChanged_ = std::move(done);
  }

  void teardown() override
  {
    if (!view_) return;
    view_->deleteLater();
    view_ = nullptr;
  }

private:
  QString installDir_;
  QWebEngineView *view_ = nullptr;
  std::function<void(bool)> loadFinished_;
  std::function<void(const QString &)> titleChanged_;
};

#include "plugin.moc"
