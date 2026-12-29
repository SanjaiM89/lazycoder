// lazycoderd: background service for LazyCoder. Runs queued tasks, approvals,
// schedules and the Telegram connector for the logged-in OS user's profile.
#include "core/paths.h"
#include "service/servicecore.h"

#include <QCoreApplication>
#include <QDir>
#include <QJsonDocument>
#include <QTextStream>
#include <QTimer>
#include <csignal>

namespace {
QCoreApplication *gApp = nullptr;

void quitSignal(int)
{
  if (gApp) QMetaObject::invokeMethod(gApp, "quit", Qt::QueuedConnection);
}
} // namespace

int main(int argc, char *argv[])
{
  QCoreApplication app(argc, argv);
  gApp = &app;
  QCoreApplication::setApplicationName(QStringLiteral("LazyCoder"));
  QCoreApplication::setOrganizationName(QStringLiteral("LazyCoder"));
  QCoreApplication::setApplicationVersion(QStringLiteral(LAZYCODER_VERSION));

  std::signal(SIGINT, quitSignal);
  std::signal(SIGTERM, quitSignal);

  QString dbPath;
  const QStringList args = QCoreApplication::arguments();
  for (int i = 1; i < args.size(); ++i) {
    if (args.at(i) == QLatin1String("--db") && i + 1 < args.size()) dbPath = args.at(i + 1);
    if (args.at(i) == QLatin1String("--version")) {
      QTextStream(stdout) << "lazycoderd " << LAZYCODER_VERSION << "\n";
      return 0;
    }
  }

  lazycoder::service::ServiceCore core(dbPath);
  core.setDetachedNotifications(true);
  QString error;
  if (!core.start(&error)) {
    QTextStream(stderr) << "lazycoderd: " << error << "\n";
    return 1;
  }
  QTextStream out(stdout);
  out << "lazycoderd listening on " << core.socketName() << " (profile "
      << lazycoder::paths::userDataDir() << ")\n";
  out.flush();

  QObject::connect(&app, &QCoreApplication::aboutToQuit, &core, [&core] { core.stop(); });
  return app.exec();
}
