#include "core/crashguard.h"
#include "core/editorrecovery.h"
#include "ide/IdePage.h"
#include "ide/ext/ZedExtensionHost.h"
#include "ide/ui/CodeEditor.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QTextCursor>
#include <QtTest>
#include <QTemporaryDir>

#ifdef Q_OS_UNIX
#include <csignal>
#include <sys/wait.h>
#include <unistd.h>
#endif

using namespace lazycoder;

class TestRecovery : public QObject {
  Q_OBJECT
private slots:
  void crashGuardDetectsStaleSessionAndRecordsCrash()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QVERIFY(!CrashGuard::beginSession(dir.path()));
    QVERIFY(!CrashGuard::recoveredFromCrash());
    CrashGuard::recordCrash(QStringLiteral("boom"));
    QVERIFY(CrashGuard::lastCrashReport().contains(QStringLiteral("boom")));
    CrashGuard::endSession();
    QVERIFY(!QFileInfo::exists(CrashGuard::lockFilePath(dir.path())));
    QVERIFY(!CrashGuard::recoveredFromCrash());

    QDir().mkpath(dir.path() + QStringLiteral("/crash"));
    QFile stale(CrashGuard::lockFilePath(dir.path()));
    QVERIFY(stale.open(QIODevice::WriteOnly | QIODevice::Truncate));
    stale.write(QByteArray::number(QCoreApplication::applicationPid()) + " 1\n");
    stale.close();

    QVERIFY(CrashGuard::beginSession(dir.path()));
    QVERIFY(CrashGuard::recoveredFromCrash());
    QVERIFY(QFileInfo::exists(CrashGuard::lockFilePath(dir.path())));
    CrashGuard::endSession();
    QVERIFY(!QFileInfo::exists(CrashGuard::lockFilePath(dir.path())));
  }

  void crashSignalWritesReport()
  {
#ifdef Q_OS_UNIX
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const pid_t pid = ::fork();
    QVERIFY(pid >= 0);
    if (pid == 0) {
      CrashGuard::install(dir.path());
      ::raise(SIGSEGV);
      ::_exit(0);
    }
    int status = 0;
    QCOMPARE(::waitpid(pid, &status, 0), pid);
    QVERIFY(WIFSIGNALED(status));
    QCOMPARE(WTERMSIG(status), SIGSEGV);
    QFile log(CrashGuard::crashLogPath(dir.path()));
    QVERIFY(log.open(QIODevice::ReadOnly));
    QVERIFY(log.readAll().contains("SIGSEGV"));
#endif
  }

  void editorRecoveryRoundTripsAndPrunes()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString snapDir = dir.path() + QStringLiteral("/snapshots");
    const QString fileA = dir.path() + QStringLiteral("/a.txt");
    const QString fileB = dir.path() + QStringLiteral("/b.txt");

    EditorSnapshot first;
    first.filePath = fileA;
    first.text = QStringLiteral("unsaved A");
    first.line = 4;
    first.column = 7;
    first.savedAt = QDateTime::currentMSecsSinceEpoch() - 2000;
    QVERIFY(EditorRecovery::write(snapDir, first));
    QVERIFY(QFileInfo::exists(EditorRecovery::snapshotPath(snapDir, fileA)));

    EditorSnapshot second;
    second.filePath = fileB;
    second.text = QStringLiteral("unsaved B");
    second.savedAt = QDateTime::currentMSecsSinceEpoch() - 1000;
    QVERIFY(EditorRecovery::write(snapDir, second));

    QVector<EditorSnapshot> loaded = EditorRecovery::loadAll(snapDir);
    QCOMPARE(loaded.size(), 2);
    QCOMPARE(loaded.first().filePath, QFileInfo(fileB).absoluteFilePath());
    QCOMPARE(loaded.first().text, QStringLiteral("unsaved B"));

    EditorRecovery::remove(snapDir, fileB);
    loaded = EditorRecovery::loadAll(snapDir);
    QCOMPARE(loaded.size(), 1);
    QCOMPARE(loaded.first().filePath, QFileInfo(fileA).absoluteFilePath());
    QCOMPARE(loaded.first().line, 4);
    QCOMPARE(loaded.first().column, 7);

    // Corrupt snapshots are discarded instead of blocking recovery.
    QFile corrupt(EditorRecovery::snapshotPath(snapDir, fileB));
    QVERIFY(corrupt.open(QIODevice::WriteOnly | QIODevice::Truncate));
    corrupt.write("{not json");
    corrupt.close();
    loaded = EditorRecovery::loadAll(snapDir);
    QCOMPARE(loaded.size(), 1);

    // Retention keeps the newest snapshot.
    EditorSnapshot oldSnap;
    oldSnap.filePath = dir.path() + QStringLiteral("/old.txt");
    oldSnap.text = QStringLiteral("old");
    oldSnap.savedAt = QDateTime::currentMSecsSinceEpoch() - 3000;
    QVERIFY(EditorRecovery::write(snapDir, oldSnap));
    EditorRecovery::prune(snapDir, 1, 30LL * 24 * 60 * 60 * 1000);
    loaded = EditorRecovery::loadAll(snapDir);
    QCOMPARE(loaded.size(), 1);
  }

  void ideRestoresUnsavedEditorBuffer()
  {
    QTemporaryDir dataDir;
    QTemporaryDir workDir;
    QVERIFY(dataDir.isValid() && workDir.isValid());
    const QByteArray previousUserData = qgetenv("LAZYCODER_USER_DATA");
    qputenv("LAZYCODER_USER_DATA", dataDir.path().toUtf8());
    ZedExtensionHost::setBaseDirOverride(dataDir.path() + QStringLiteral("/extensions"));
    const QString settingsFile = dataDir.path() + QStringLiteral("/ide-settings.ini");
    const QString file = workDir.path() + QStringLiteral("/recover.cpp");
    {
      QFile seed(file);
      QVERIFY(seed.open(QIODevice::WriteOnly));
      seed.write("int main() { return 0; }\n");
    }
    const QString normalized = QFileInfo(file).absoluteFilePath();

    {
      IdePage page(nullptr, settingsFile);
      page.openFolderPath(workDir.path());
      page.openFilePath(file);
      CodeEditor *ed = page.activeEditor();
      QVERIFY(ed);
      QTextCursor cursor(ed->document());
      cursor.select(QTextCursor::Document);
      cursor.insertText(QStringLiteral("int main() { return 7; }\n"));
      QVERIFY(ed->isDirty());
      QTest::qWait(1500);
      const QVector<EditorSnapshot> snapshots = EditorRecovery::loadAll(EditorRecovery::directory());
      bool found = false;
      for (const EditorSnapshot &snapshot : snapshots)
        if (snapshot.filePath == normalized && snapshot.text.contains(QStringLiteral("return 7")))
          found = true;
      QVERIFY(found);
    }

    {
      IdePage restored(nullptr, settingsFile);
      CodeEditor *ed = nullptr;
      for (CodeEditor *candidate : restored.openEditors()) {
        if (QFileInfo(candidate->filePath()).absoluteFilePath() == normalized) {
          ed = candidate;
          break;
        }
      }
      QVERIFY(ed != nullptr);
      QVERIFY(ed->isDirty());
      QVERIFY(ed->toPlainText().contains(QStringLiteral("return 7")));
    }

    if (previousUserData.isEmpty()) qunsetenv("LAZYCODER_USER_DATA");
    else qputenv("LAZYCODER_USER_DATA", previousUserData);
  }
};

QTEST_MAIN(TestRecovery)
#include "test_recovery.moc"
