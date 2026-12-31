// Regression: detected OpenCode/Antigravity CLI models must reach the model
// picker (including a picker that is already open) instead of leaving its
// tabs blank with "No matching models". Hermetic: fake CLI scripts stand in
// for `opencode models` / `agy models`.
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QTemporaryDir>
#include <QTest>

#include "core/paths.h"
#include "ui/composer.h"
#include "ui/mainwindow.h"

using namespace lazycoder;

namespace {

bool writeScript(const QString &path, const QByteArray &content)
{
  QFile file(path);
  if (!file.open(QIODevice::WriteOnly)) return false;
  file.write(content);
  file.close();
  return QFile::setPermissions(path, QFileDevice::ExeOwner | QFileDevice::ReadOwner);
}

bool labelVisible(QWidget *root, const QString &needle, bool substring = false)
{
  for (const QLabel *label : root->findChildren<QLabel *>()) {
    const bool hit = substring ? label->text().contains(needle) : label->text() == needle;
    if (hit && label->isVisible()) return true;
  }
  return false;
}

} // namespace

class ModelPickerFetchTest : public QObject {
  Q_OBJECT
private slots:
  void modelsArriveInOpenPicker()
  {
    QTemporaryDir dataDir;
    QVERIFY(dataDir.isValid());
    qputenv("LAZYCODER_USER_DATA", dataDir.path().toUtf8());

    // Slow enough that the startup prefetch is still in flight when the
    // picker opens: models must land in the already-open popover.
    const QString fakeOc = dataDir.path() + QStringLiteral("/fake-opencode");
    QVERIFY(writeScript(fakeOc, "#!/bin/sh\nsleep 1\nprintf 'opencode/fake-one\nopencode/fake-two\n'\n"));
    const QString fakeAgy = dataDir.path() + QStringLiteral("/fake-agy");
    QVERIFY(writeScript(fakeAgy, "#!/bin/sh\nprintf 'agy-model-a\tFast\nagy-model-b\tSmart\n'\n"));

    {
      QFile settings(paths::settingsFile());
      QVERIFY(settings.open(QIODevice::WriteOnly));
      const QJsonObject raw{{QStringLiteral("opencodePath"), fakeOc},
                            {QStringLiteral("antigravityPath"), fakeAgy},
                            {QStringLiteral("onboarded"), true},
                            {QStringLiteral("signedIn"), true}};
      settings.write(QJsonDocument(raw).toJson());
    }

    QTemporaryDir workspace;
    QVERIFY(workspace.isValid());
    MainWindow window(workspace.path());
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));

    auto *composer = window.findChild<Composer *>();
    QVERIFY(composer != nullptr);
    composer->showModelPopover();

    QTRY_VERIFY_WITH_TIMEOUT(labelVisible(&window, QStringLiteral("opencode/fake-one")), 15000);
    QTRY_VERIFY_WITH_TIMEOUT(labelVisible(&window, QStringLiteral("agy-model-a")), 15000);
  }

  void modelsArriveWhenCliWaitsForStdinEof()
  {
    QTemporaryDir dataDir;
    QVERIFY(dataDir.isValid());
    qputenv("LAZYCODER_USER_DATA", dataDir.path().toUtf8());

    // OpenCode's `models` command prints its list and then waits for stdin
    // EOF before exiting. The probe must close stdin or it times out and the
    // catalog is discarded.
    const QString fakeOc = dataDir.path() + QStringLiteral("/fake-opencode");
    QVERIFY(writeScript(fakeOc, "#!/bin/sh\n"
                                 "printf 'opencode/fake-one\nopencode/fake-two\n'\n"
                                 "cat >/dev/null\n"));
    const QString fakeAgy = dataDir.path() + QStringLiteral("/fake-agy");
    QVERIFY(writeScript(fakeAgy, "#!/bin/sh\nprintf 'agy-model-a\tFast\n'\n"));

    {
      QFile settings(paths::settingsFile());
      QVERIFY(settings.open(QIODevice::WriteOnly));
      const QJsonObject raw{{QStringLiteral("opencodePath"), fakeOc},
                            {QStringLiteral("antigravityPath"), fakeAgy},
                            {QStringLiteral("onboarded"), true},
                            {QStringLiteral("signedIn"), true}};
      settings.write(QJsonDocument(raw).toJson());
    }

    QTemporaryDir workspace;
    QVERIFY(workspace.isValid());
    MainWindow window(workspace.path());
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));

    auto *composer = window.findChild<Composer *>();
    QVERIFY(composer != nullptr);
    composer->showModelPopover();

    QTRY_VERIFY_WITH_TIMEOUT(labelVisible(&window, QStringLiteral("opencode/fake-one")), 10000);
  }

  void signedOutAntigravityExplainsItself()
  {
    QTemporaryDir dataDir;
    QVERIFY(dataDir.isValid());
    qputenv("LAZYCODER_USER_DATA", dataDir.path().toUtf8());

    const QString fakeOc = dataDir.path() + QStringLiteral("/fake-opencode");
    QVERIFY(writeScript(fakeOc, "#!/bin/sh\nprintf 'opencode/fake-one\n'\n"));
    const QString fakeAgy = dataDir.path() + QStringLiteral("/fake-agy");
    QVERIFY(writeScript(fakeAgy, "#!/bin/sh\n"
                                 "printf 'Fetching available models...\n' >&2\n"
                                 "printf 'Error: Please sign in to view available models.\n' >&2\n"
                                 "exit 1\n"));

    {
      QFile settings(paths::settingsFile());
      QVERIFY(settings.open(QIODevice::WriteOnly));
      const QJsonObject raw{{QStringLiteral("opencodePath"), fakeOc},
                            {QStringLiteral("antigravityPath"), fakeAgy},
                            {QStringLiteral("onboarded"), true},
                            {QStringLiteral("signedIn"), true}};
      settings.write(QJsonDocument(raw).toJson());
    }

    QTemporaryDir workspace;
    QVERIFY(workspace.isValid());
    MainWindow window(workspace.path());
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));

    auto *composer = window.findChild<Composer *>();
    QVERIFY(composer != nullptr);
    composer->showModelPopover();

    // Signed-out Antigravity: no models, but the tab must say why.
    QTRY_VERIFY_WITH_TIMEOUT(labelVisible(&window, QStringLiteral("opencode/fake-one")), 15000);
    QTRY_VERIFY_WITH_TIMEOUT(labelVisible(&window, QStringLiteral("not signed in"), true), 15000);
  }
};

QTEST_MAIN(ModelPickerFetchTest)
#include "test_modelpickerfetch.moc"
