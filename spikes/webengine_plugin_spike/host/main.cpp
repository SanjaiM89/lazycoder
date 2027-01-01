#include "spike_interface.h"

#include <QApplication>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QJsonDocument>
#include <QMainWindow>
#include <QMap>
#include <QPluginLoader>
#include <QSet>
#include <QTextStream>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>

#include <functional>

#ifdef Q_OS_LINUX
#include <unistd.h>
#endif

namespace {

QTextStream &out()
{
  static QTextStream stream(stdout);
  return stream;
}

#ifdef Q_OS_LINUX
struct ProcInfo {
  int pid = 0;
  int ppid = 0;
  QString cmdline;
  QString name;
  QString seccomp;
  QString noNewPrivs;
};

QMap<int, ProcInfo> scanProcesses()
{
  QMap<int, ProcInfo> result;
  const QDir proc(QStringLiteral("/proc"));
  const QStringList entries = proc.entryList(QDir::Dirs | QDir::NoDotAndDotDot);
  for (const QString &entry : entries) {
    bool ok = false;
    const int pid = entry.toInt(&ok);
    if (!ok) continue;
    const QString base = QStringLiteral("/proc/") + entry;
    QFile statFile(base + QStringLiteral("/stat"));
    if (!statFile.open(QIODevice::ReadOnly)) continue;
    const QByteArray stat = statFile.readAll();
    const int closeParen = stat.lastIndexOf(')');
    if (closeParen < 0) continue;
    const QList<QByteArray> fields = stat.mid(closeParen + 1).trimmed().split(' ');
    if (fields.size() < 2) continue;

    ProcInfo info;
    info.pid = pid;
    info.ppid = fields.at(1).toInt();

    QFile cmdFile(base + QStringLiteral("/cmdline"));
    if (cmdFile.open(QIODevice::ReadOnly)) {
      QByteArray cmd = cmdFile.readAll();
      cmd.replace('\0', ' ');
      info.cmdline = QString::fromLocal8Bit(cmd).trimmed();
    }
    QFile statusFile(base + QStringLiteral("/status"));
    if (statusFile.open(QIODevice::ReadOnly)) {
      const QString status = QString::fromLocal8Bit(statusFile.readAll());
      for (const QString &line : status.split('\n')) {
        if (line.startsWith(QStringLiteral("Name:")))
          info.name = line.mid(5).trimmed();
        else if (line.startsWith(QStringLiteral("Seccomp:")))
          info.seccomp = line.mid(8).trimmed();
        else if (line.startsWith(QStringLiteral("NoNewPrivs:")))
          info.noNewPrivs = line.mid(11).trimmed();
      }
    }
    result.insert(pid, info);
  }
  return result;
}

QList<ProcInfo> descendants(const QMap<int, ProcInfo> &procs, int rootPid)
{
  QList<ProcInfo> result;
  QSet<int> seen;
  QStringList queue;
  queue.append(QString::number(rootPid));
  while (!queue.isEmpty()) {
    const QString parent = queue.takeFirst();
    for (const ProcInfo &info : procs) {
      if (QString::number(info.ppid) == parent && !seen.contains(info.pid)) {
        seen.insert(info.pid);
        result.append(info);
        queue.append(QString::number(info.pid));
      }
    }
  }
  return result;
}

QStringList mappedWebEngineLibs()
{
  QStringList libs;
  QFile maps(QStringLiteral("/proc/self/maps"));
  if (!maps.open(QIODevice::ReadOnly)) return libs;
  const QString all = QString::fromLocal8Bit(maps.readAll());
  for (const QString &line : all.split('\n')) {
    const QString path = line.section(QLatin1Char(' '), 5).trimmed();
    if (path.contains(QStringLiteral("WebEngine"))
        || path.contains(QStringLiteral("WebChannel"))
        || path.contains(QStringLiteral("Positioning"))) {
      if (!libs.contains(path)) libs.append(path);
    }
  }
  return libs;
}
#endif

bool waitForFinished(BrowserSpikeInterface *iface, QWidget *view, const QUrl &url,
                     int timeoutMs, bool *loadOk)
{
  QEventLoop loop;
  bool timedOut = false;
  bool result = false;
  iface->setLoadFinishedCallback([&](bool ok) {
    result = ok;
    loop.quit();
  });
  QTimer timeout;
  timeout.setSingleShot(true);
  QObject::connect(&timeout, &QTimer::timeout, &loop, [&] {
    timedOut = true;
    loop.quit();
  });
  timeout.start(timeoutMs);
  iface->load(url);
  loop.exec();
  *loadOk = result && !timedOut;
  Q_UNUSED(view);
  return !timedOut;
}

void pump(int ms)
{
  QEventLoop loop;
  QTimer::singleShot(ms, &loop, &QEventLoop::quit);
  loop.exec();
}

} // namespace

int main(int argc, char *argv[])
{
  // Required before QApplication for WebEngine's OpenGL context sharing;
  // harmless when no WebEngine plugin is loaded.
  QCoreApplication::setAttribute(Qt::AA_ShareOpenGLContexts);
  QApplication app(argc, argv);
  app.setApplicationName(QStringLiteral("lazycoder_browser_spike_host"));

  const QStringList args = app.arguments();
  if (args.size() < 4) {
    out() << "usage: browser_spike_host <downloaded-install-dir> <url> <screenshot.png>\n";
    return 2;
  }
  const QString installDir = QDir(args.at(1)).absolutePath();
  const QUrl url = QUrl::fromUserInput(args.at(2));
  const QString screenshotPath = QDir(args.at(3)).absolutePath();

  bool passed = true;
  auto fail = [&](const QString &msg) {
    passed = false;
    out() << "CHECK FAIL: " << msg << "\n";
  };
  auto pass = [&](const QString &msg) { out() << "CHECK OK:   " << msg << "\n"; };

  out() << "HOST linked Qt " << QT_VERSION_STR
        << " AA_ShareOpenGLContexts=" << app.testAttribute(Qt::AA_ShareOpenGLContexts) << "\n";

#ifdef Q_OS_LINUX
  const QStringList beforeLibs = mappedWebEngineLibs();
  if (beforeLibs.isEmpty())
    pass(QStringLiteral("no WebEngine/WebChannel/Positioning libraries mapped at startup"));
  else
    fail(QStringLiteral("WebEngine libraries already mapped at startup: ") + beforeLibs.join(", "));
#endif

  if (qEnvironmentVariableIsSet("QTWEBENGINE_DISABLE_SANDBOX"))
    fail(QStringLiteral("QTWEBENGINE_DISABLE_SANDBOX is set"));
  if (qEnvironmentVariableIsSet("QTWEBENGINE_CHROMIUM_FLAGS"))
    out() << "NOTE: QTWEBENGINE_CHROMIUM_FLAGS="
          << qEnvironmentVariable("QTWEBENGINE_CHROMIUM_FLAGS") << "\n";

  const QString pluginPath = QDir(installDir).filePath(QStringLiteral("lazycoder_browser_spike.so"));
  if (!QFileInfo::exists(pluginPath)) {
    out() << "CHECK FAIL: missing plugin " << pluginPath << "\n";
    return 1;
  }
  pass(QStringLiteral("plugin file exists in download folder: ") + pluginPath);

  QPluginLoader loader(pluginPath);
  out() << "QPluginLoader loading " << pluginPath << "\n";
  QObject *instance = loader.instance();
  if (!instance) {
    out() << "CHECK FAIL: QPluginLoader error: " << loader.errorString() << "\n";
    return 1;
  }
  auto *iface = qobject_cast<BrowserSpikeInterface *>(instance);
  if (!iface) {
    out() << "CHECK FAIL: plugin does not implement BrowserSpikeInterface\n";
    return 1;
  }
  pass(QStringLiteral("QPluginLoader loaded plugin from download folder; metadata=")
       + QString::fromUtf8(QJsonDocument(loader.metaData()).toJson(QJsonDocument::Compact)));

  iface->setInstallDir(installDir);
  if (qgetenv("QTWEBENGINEPROCESS_PATH") !=
      QDir(installDir).filePath(QStringLiteral("bin/QtWebEngineProcess")).toLocal8Bit())
    fail(QStringLiteral("QTWEBENGINEPROCESS_PATH was not pointed at download folder"));
  else
    pass(QStringLiteral("QTWEBENGINEPROCESS_PATH -> download folder helper"));
  if (qgetenv("QTWEBENGINE_RESOURCES_PATH")
      != QDir(installDir).filePath(QStringLiteral("resources")).toLocal8Bit())
    fail(QStringLiteral("QTWEBENGINE_RESOURCES_PATH was not pointed at download folder"));
  else
    pass(QStringLiteral("QTWEBENGINE_RESOURCES_PATH -> download folder resources"));
  if (qgetenv("QTWEBENGINE_LOCALES_PATH")
      != QDir(installDir).filePath(QStringLiteral("translations/qtwebengine_locales")).toLocal8Bit())
    fail(QStringLiteral("QTWEBENGINE_LOCALES_PATH was not pointed at download folder"));
  else
    pass(QStringLiteral("QTWEBENGINE_LOCALES_PATH -> download folder locales"));

  QMainWindow window;
  window.setWindowTitle(QStringLiteral("LazyCoder WebEngine plugin spike"));
  window.resize(1100, 800);
  auto *central = new QWidget(&window);
  auto *layout = new QVBoxLayout(central);
  layout->setContentsMargins(0, 0, 0, 0);
  QWidget *view = iface->createView(central);
  layout->addWidget(view);
  window.setCentralWidget(central);
  window.show();
  pump(150);

  QElapsedTimer timer;
  timer.start();
  bool loadOk = false;
  const bool finished = waitForFinished(iface, view, url, 20000, &loadOk);
  const qint64 loadMs = timer.elapsed();
  out() << "loadFinished=" << (finished && loadOk) << " timedOut=" << !finished
        << " loadMs=" << loadMs << " title=" << iface->title() << "\n";
  if (!finished || !loadOk)
    fail(QStringLiteral("page load did not finish successfully"));
  else
    pass(QStringLiteral("page loaded in %1 ms: %2").arg(loadMs).arg(iface->title()));

  pump(900); // let the compositor paint before grabbing

  QString jsResult;
  {
    QEventLoop loop;
    QTimer timeout;
    timeout.setSingleShot(true);
    QObject::connect(&timeout, &QTimer::timeout, &loop, &QEventLoop::quit);
    iface->runJavaScript(
        QStringLiteral("document.title + ' || ' + document.body.innerText.replace(/\\s+/g,' ').trim()"),
        [&](const QVariant &value) {
          jsResult = value.toString();
          loop.quit();
        });
    timeout.start(5000);
    loop.exec();
  }
  out() << "JS_RESULT: " << jsResult << "\n";
  if (!jsResult.contains(QStringLiteral("LazyCoder Browser Spike OK"))
      || !jsResult.contains(QStringLiteral("js-executed")))
    fail(QStringLiteral("JavaScript/DOM check failed"));
  else
    pass(QStringLiteral("JavaScript executed in page and DOM text verified"));

  const QPixmap shot = window.grab();
  if (shot.isNull() || !shot.save(screenshotPath)) {
    fail(QStringLiteral("could not save screenshot ") + screenshotPath);
  } else {
    const QImage image = shot.toImage();
    QSet<QRgb> colors;
    for (int y = 0; y < image.height(); y += 8) {
      for (int x = 0; x < image.width(); x += 8) colors.insert(image.pixel(x, y));
    }
    out() << "SCREENSHOT " << screenshotPath << " " << shot.width() << "x" << shot.height()
          << " uniqueSampledColors=" << colors.size() << "\n";
    if (colors.size() < 8)
      fail(QStringLiteral("screenshot looks blank/uniform"));
    else
      pass(QStringLiteral("window screenshot saved with non-uniform rendered content"));
  }

#ifdef Q_OS_LINUX
  pump(300);
  const QMap<int, ProcInfo> procs = scanProcesses();
  const QList<ProcInfo> kids = descendants(procs, static_cast<int>(getpid()));
  bool sawHelper = false;
  bool sawRenderer = false;
  bool sawGpu = false;
  bool sawZygote = false;
  bool badFlag = false;
  bool seccompActive = false;
  for (const ProcInfo &info : kids) {
    if (!info.cmdline.contains(QStringLiteral("QtWebEngineProcess"))) continue;
    sawHelper = true;
    if (info.cmdline.contains(QStringLiteral("--type=renderer"))) sawRenderer = true;
    if (info.cmdline.contains(QStringLiteral("--type=gpu-process"))) sawGpu = true;
    if (info.cmdline.contains(QStringLiteral("--type=zygote"))) sawZygote = true;
    if (info.cmdline.contains(QStringLiteral("--no-sandbox"))
        || info.cmdline.contains(QStringLiteral("--disable-web-security"))
        || info.cmdline.contains(QStringLiteral("--disable-gpu-sandbox")))
      badFlag = true;
    if (info.cmdline.contains(QStringLiteral("--type=renderer"))
        && info.seccomp == QStringLiteral("2"))
      seccompActive = true;
    out() << "HELPER pid=" << info.pid << " ppid=" << info.ppid
          << " name=" << info.name << " seccomp=" << info.seccomp
          << " NoNewPrivs=" << info.noNewPrivs << "\n    cmdline=" << info.cmdline << "\n";
  }
  if (!sawHelper)
    fail(QStringLiteral("no QtWebEngineProcess child found (helper did not launch)"));
  else
    pass(QStringLiteral("QtWebEngineProcess helper launched from %1")
             .arg(QString::fromUtf8(qgetenv("QTWEBENGINEPROCESS_PATH"))));
  if (sawZygote) out() << "  zygote process present\n";
  if (sawRenderer)
    pass(QStringLiteral("renderer process running"));
  else
    fail(QStringLiteral("renderer process not found"));
  if (sawGpu) out() << "  gpu-process present\n";
  if (badFlag)
    fail(QStringLiteral("helper launched with sandbox/web-security disabled flag"));
  else
    pass(QStringLiteral("no --no-sandbox / --disable-web-security / --disable-gpu-sandbox flags"));
  if (seccompActive)
    pass(QStringLiteral("renderer has seccomp filter active (Seccomp: 2)"));
  else
    fail(QStringLiteral("renderer seccomp filter not active (is the sandbox disabled?)"));

  const QStringList afterLibs = mappedWebEngineLibs();
  for (const QString &lib : afterLibs) {
    out() << "MAPPED " << lib << "\n";
    if (!lib.startsWith(installDir + QLatin1Char('/')))
      fail(QStringLiteral("WebEngine library loaded from outside download folder: ") + lib);
  }
  if (afterLibs.isEmpty())
    fail(QStringLiteral("no WebEngine libraries mapped after plugin load"));
  else if (passed)
    pass(QStringLiteral("all WebEngine libraries resolved from the download folder"));
#endif

  iface->setLoadFinishedCallback(nullptr);
  iface->setTitleChangedCallback(nullptr);
  iface->teardown();
  Q_UNUSED(view);
  pump(800);
  window.hide();

  out() << "SPIKE_RESULT: " << (passed ? "PASS" : "FAIL") << "\n";
  return passed ? 0 : 1;
}
