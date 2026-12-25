// Part 5: background app control tests — isolated process launch, bounded
// logs, wait/close, process-tree termination, throwaway profile cleanup, and
// web-session delegation bookkeeping.
#include "agent/appcontrol.h"

#include <QtTest>
#include <QDir>
#include <QFileInfo>
#include <QScopedPointer>
#include <QTemporaryDir>

using namespace lazycoder;

namespace {

QStringList shellArgs(const QString &script)
{
#if defined(Q_OS_WIN)
  return {QStringLiteral("/c"), script};
#else
  return {QStringLiteral("-c"), script};
#endif
}

QString shellCommand()
{
#if defined(Q_OS_WIN)
  return QStringLiteral("cmd");
#else
  return QStringLiteral("/bin/sh");
#endif
}

} // namespace

class TestAppControl : public QObject {
  Q_OBJECT

private slots:
  void initTestCase()
  {
    userDir_.reset(new QTemporaryDir);
    QVERIFY(userDir_->isValid());
    qputenv("LAZYCODER_USER_DATA", userDir_->path().toUtf8());
  }

  void cleanupTestCase()
  {
    qunsetenv("LAZYCODER_USER_DATA");
  }

  void launchLogsWaitAndExitCode()
  {
    QTemporaryDir ws;
    QVERIFY(ws.isValid());
    AppController controller;
    QString error;
    const QString id = controller.launchProcess(
        shellCommand(), shellArgs(QStringLiteral("echo hello-app; exit 3")),
        ws.path(), QStringLiteral("echo-test"), &error);
    QVERIFY2(!id.isEmpty(), qPrintable(error));
    QVERIFY(controller.hasSession(id));
    QCOMPARE(controller.backendFor(id), QStringLiteral("process"));
    const QJsonObject session = controller.session(id);
    QCOMPARE(session.value(QStringLiteral("id")).toString(), id);
    QCOMPARE(session.value(QStringLiteral("name")).toString(), QStringLiteral("echo-test"));
    QVERIFY(session.value(QStringLiteral("pid")).toDouble() > 0);

    QString out;
    QVERIFY(controller.wait(id, 5000, &out));
    QVERIFY2(out.contains(QStringLiteral("exited")), qPrintable(out));
    QVERIFY(controller.logs(id, 50, &out, nullptr));
    QVERIFY2(out.contains(QStringLiteral("hello-app")), qPrintable(out));
    QJsonObject listed = controller.list().at(0).toObject();
    QCOMPARE(listed.value(QStringLiteral("exitCode")).toInt(), 3);
    QVERIFY(!listed.value(QStringLiteral("running")).toBool());

    // Profile directory is created under LAZYCODER_USER_DATA and removed on close.
    const QString profileRoot =
        QDir(userDir_->path()).filePath(QStringLiteral("app-sessions/") + id);
    QVERIFY(QFileInfo::exists(QDir(profileRoot).filePath(QStringLiteral("browser"))));
    QVERIFY(controller.close(id, &out));
    QVERIFY(!QFileInfo::exists(profileRoot));
  }

  void launchIsolatesEnvironmentAndAppliesQtOffscreen()
  {
    QTemporaryDir ws;
    QVERIFY(ws.isValid());
    AppController controller;
    QString error;
#if defined(Q_OS_WIN)
    const QString id = controller.launchProcess(
        shellCommand(),
        shellArgs(QStringLiteral("echo platform=%QT_QPA_PLATFORM%& echo data=%LAZYCODER_USER_DATA%& timeout /t 30 >nul")),
        ws.path(), QStringLiteral("env-test"), &error);
#else
    const QString id = controller.launchProcess(
        shellCommand(),
        shellArgs(QStringLiteral("echo platform=$QT_QPA_PLATFORM; "
                                 "echo data=$LAZYCODER_USER_DATA; "
                                 "echo config=$XDG_CONFIG_HOME; "
                                 "echo pwd=$(pwd); sleep 30")),
        ws.path(), QStringLiteral("env-test"), &error);
#endif
    QVERIFY2(!id.isEmpty(), qPrintable(error));
    QString out;
    bool alive = false;
    QTRY_VERIFY_WITH_TIMEOUT(([&] {
      controller.logs(id, 50, &out, &alive);
      return out.contains(QStringLiteral("platform=offscreen"));
    })(), 5000);
#if !defined(Q_OS_WIN)
    QVERIFY(out.contains(QStringLiteral("data=") + userDir_->path()));
    QVERIFY(out.contains(QStringLiteral("config=") + userDir_->path()));
    QVERIFY(out.contains(QStringLiteral("pwd=") + QDir::cleanPath(ws.path())));
#endif
    QVERIFY(alive);
    const QString profile =
        QDir(userDir_->path()).filePath(QStringLiteral("app-sessions/") + id);
    for (const QString &sub : {QStringLiteral("config"), QStringLiteral("cache"),
                               QStringLiteral("data"), QStringLiteral("browser")}) {
      QVERIFY2(QDir(QDir(profile).filePath(sub)).exists(), qPrintable(sub));
    }
    QVERIFY(controller.processTree(id).value(QStringLiteral("running")).toBool());
    controller.close(id, &out);
    QVERIFY(out.contains(QStringLiteral("process tree")));
    QVERIFY(!controller.session(id).value(QStringLiteral("running")).toBool());
    QVERIFY(!QDir(profile).exists());
  }

  void closeKillsChildProcessTree()
  {
#if defined(Q_OS_WIN)
    QSKIP("Process-tree test uses POSIX signal 0 checks");
#else
    QTemporaryDir ws;
    QVERIFY(ws.isValid());
    AppController controller;
    QString error;
    const QString id = controller.launchProcess(
        shellCommand(),
        shellArgs(QStringLiteral("sleep 30 & echo child=$!; wait")),
        ws.path(), QStringLiteral("tree-test"), &error);
    QVERIFY2(!id.isEmpty(), qPrintable(error));
    QString out;
    QTRY_VERIFY_WITH_TIMEOUT(([&] {
      controller.logs(id, 50, &out, nullptr);
      return out.contains(QStringLiteral("child="));
    })(), 5000);
    const QString line = out.split(QLatin1Char('\n')).filter(QStringLiteral("child=")).value(0);
    const qint64 childPid = line.mid(line.indexOf(QLatin1Char('=')) + 1).trimmed().toLongLong();
    QVERIFY(childPid > 0);
    QVERIFY(QFileInfo::exists(QStringLiteral("/proc/%1").arg(childPid)));
    // processTree reports the child while the parent is alive.
    const QJsonObject tree = controller.processTree(id);
    QVERIFY(tree.contains(QStringLiteral("children")));
    QVERIFY(controller.close(id, &out));
    // The whole process group receives SIGTERM/SIGKILL; the child must vanish.
    QTRY_VERIFY_WITH_TIMEOUT(!QFileInfo::exists(QStringLiteral("/proc/%1").arg(childPid)), 5000);
#endif
  }

  void logsAreBoundedByStoreAndTail()
  {
    QTemporaryDir ws;
    QVERIFY(ws.isValid());
    AppController controller;
    QString error;
#if defined(Q_OS_WIN)
    QSKIP("Large log generation script is POSIX-specific");
#else
    const QString id = controller.launchProcess(
        shellCommand(),
        shellArgs(QStringLiteral("i=0; while [ $i -lt 6000 ]; do "
                                 "echo \"line $i padding padding padding padding padding padding padding padding\"; "
                                 "i=$((i+1)); done")),
        ws.path(), QStringLiteral("logs-test"), &error);
    QVERIFY2(!id.isEmpty(), qPrintable(error));
    QVERIFY(controller.wait(id, 15000, nullptr));
    QString out;
    bool alive = true;
    QVERIFY(controller.logs(id, 500, &out, &alive));
    QVERIFY(!alive);
    // Tail limit keeps the output to at most 500 lines and the newest line.
    QVERIFY(out.contains(QStringLiteral("line 5999")));
    QVERIFY(out.split(QLatin1Char('\n')).size() <= 501);
    QVERIFY(out.toUtf8().size() < 256 * 1024);
    // A small tail returns only the last line.
    QString small;
    QVERIFY(controller.logs(id, 1, &small, nullptr));
    QVERIFY(small.contains(QStringLiteral("line 5999")));
    QVERIFY(!small.contains(QStringLiteral("line 5998")));
#endif
  }

  void failedLaunchReportsError()
  {
    QTemporaryDir ws;
    QVERIFY(ws.isValid());
    AppController controller;
    QString error;
    QVERIFY(controller.launchProcess(QStringLiteral(""), {}, ws.path(),
                                     QStringLiteral("empty"), &error).isEmpty());
    QVERIFY(error.contains(QStringLiteral("requires a command")));
    error.clear();
    const QString id = controller.launchProcess(
        QStringLiteral("lazycoder-definitely-not-a-real-binary-xyz"), {}, ws.path(),
        QStringLiteral("missing"), &error);
    QVERIFY(id.isEmpty());
    QVERIFY(!error.isEmpty());
    QVERIFY(controller.list().isEmpty());
  }

  void webSessionsRegisterDelegateAndUnregister()
  {
    AppController controller;
    const QString id = controller.registerWebSession(
        QStringLiteral("http://localhost:5173"), QStringLiteral("preview-tab-7"),
        QStringLiteral("Vite dev"));
    QVERIFY(!id.isEmpty());
    QCOMPARE(controller.backendFor(id), QStringLiteral("web"));
    QCOMPARE(controller.tabIdFor(id), QStringLiteral("preview-tab-7"));
    QCOMPARE(controller.urlFor(id), QStringLiteral("http://localhost:5173"));
    QCOMPARE(controller.idForTab(QStringLiteral("preview-tab-7")), id);
    QVERIFY(controller.idForTab(QStringLiteral("nope")).isEmpty());
    const QJsonObject session = controller.session(id);
    QCOMPARE(session.value(QStringLiteral("backend")).toString(), QStringLiteral("web"));
    QVERIFY(session.value(QStringLiteral("running")).toBool());
    QCOMPARE(controller.list().size(), 1);

    QString out;
    QVERIFY(controller.logs(id, 10, &out, nullptr));
    QVERIFY(controller.wait(id, 100, &out));
    QVERIFY(out.contains(QStringLiteral("preview browser")));
    QVERIFY(controller.close(id, &out));
    QVERIFY(controller.list().isEmpty());
    QVERIFY(!controller.hasSession(id));

    const QString second = controller.registerWebSession(
        QStringLiteral("http://localhost:3000"), QStringLiteral("tab-2"), QStringLiteral(""));
    QCOMPARE(controller.session(second).value(QStringLiteral("name")).toString(),
             QStringLiteral("http://localhost:3000"));
    controller.unregisterWebSession(second);
    QVERIFY(!controller.hasSession(second));
  }

  void unknownSessionOperationsFail()
  {
    AppController controller;
    QString out;
    QVERIFY(!controller.logs(QStringLiteral("app-404"), 10, &out, nullptr));
    QVERIFY(!controller.wait(QStringLiteral("app-404"), 10, &out));
    QVERIFY(!controller.close(QStringLiteral("app-404"), &out));
    QVERIFY(controller.session(QStringLiteral("app-404")).isEmpty());
    QVERIFY(controller.processTree(QStringLiteral("app-404")).isEmpty());
    QVERIFY(controller.backendFor(QStringLiteral("app-404")).isEmpty());
  }

  void destructorStopsRunningProcesses()
  {
    QTemporaryDir ws;
    QVERIFY(ws.isValid());
    QString id;
    qint64 pid = 0;
    QString profile;
    {
      AppController controller;
      QString error;
      id = controller.launchProcess(shellCommand(),
                                    shellArgs(QStringLiteral("sleep 30")),
                                    ws.path(), QStringLiteral("destructor-test"), &error);
      QVERIFY2(!id.isEmpty(), qPrintable(error));
      pid = qint64(controller.session(id).value(QStringLiteral("pid")).toDouble());
      profile = QDir(userDir_->path()).filePath(QStringLiteral("app-sessions/") + id);
      QVERIFY(pid > 0);
    }
#ifndef Q_OS_WIN
    QTRY_VERIFY_WITH_TIMEOUT(!QFileInfo::exists(QStringLiteral("/proc/%1").arg(pid)), 5000);
#endif
    QVERIFY(!QDir(profile).exists());
  }

private:
  QScopedPointer<QTemporaryDir> userDir_;
};

QTEST_MAIN(TestAppControl)
#include "test_appcontrol.moc"
