#include "platform/sandbox.h"

#include <QtTest>

using namespace lazycoder;

class TestSandbox : public QObject {
  Q_OBJECT
private slots:
  void wrapsTheCommandWithWorkspaceWriteAccess()
  {
    SandboxOptions options;
    options.workspaceRoot = QStringLiteral("/home/user/project");
    const QStringList args = Sandbox::wrapArguments(QStringLiteral("ls"), options);
    QVERIFY(args.contains(QStringLiteral("--ro-bind")));
    const int bind = args.indexOf(QStringLiteral("--bind"));
    QVERIFY(bind > 0);
    QCOMPARE(args.at(bind + 1), QStringLiteral("/home/user/project"));
    QCOMPARE(args.last(), QStringLiteral("ls"));
    QCOMPARE(args.at(args.size() - 2), QStringLiteral("-lc"));
    QCOMPARE(args.at(args.size() - 3), QStringLiteral("/bin/bash"));
  }

  void masksOtherProjectsButNeverTheWorkspace()
  {
    QTemporaryDir dir;
    const QString root = dir.path() + QStringLiteral("/Projects/app");
    const QString other = dir.path() + QStringLiteral("/Projects/other");
    const QString parent = dir.path() + QStringLiteral("/Projects");
    QDir().mkpath(root);
    QDir().mkpath(other);
    SandboxOptions options;
    options.workspaceRoot = root;
    options.maskPaths = {other, root, parent, QStringLiteral("/usr")};
    const QStringList args = Sandbox::wrapArguments(QStringLiteral("true"), options);
    const QStringList masks = [&] {
      QStringList result;
      for (int i = 0; i < args.size(); ++i) {
        if (args[i] == QStringLiteral("--tmpfs") && i + 1 < args.size()) result << args[i + 1];
      }
      return result;
    }();
    QVERIFY(masks.contains(other));
    QVERIFY(masks.contains(QStringLiteral("/usr")));
    QVERIFY(!masks.contains(root));
    // A parent of the workspace would hide it, so it must not be masked either.
    QVERIFY(!masks.contains(parent));
  }

  void canDropTheNetwork()
  {
    SandboxOptions options;
    options.allowNetwork = false;
    QVERIFY(Sandbox::wrapArguments(QStringLiteral("true"), options).contains(QStringLiteral("--unshare-net")));
    options.allowNetwork = true;
    QVERIFY(!Sandbox::wrapArguments(QStringLiteral("true"), options).contains(QStringLiteral("--unshare-net")));
  }
};

QTEST_MAIN(TestSandbox)
#include "test_sandbox.moc"
