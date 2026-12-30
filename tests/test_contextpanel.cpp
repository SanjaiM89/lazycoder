#include "ui/contextpanel.h"
#include "ui/codeeditor.h"
#include "ui/fileviewer.h"

#include <QAbstractItemModel>
#include <QElapsedTimer>
#include <QFile>
#include <QImage>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QTableView>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QtTest>

using namespace lazycoder;

class TestContextPanel : public QObject {
  Q_OBJECT
private slots:
  void tabsPreserveDirtyEditorsAndSplitShowsWorkingDiff()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("main.py"));
    {
      QFile file(path);
      QVERIFY(file.open(QIODevice::WriteOnly));
      file.write("def hello():\n    return 42  # answer\n");
    }

    ContextPanel panel;
    panel.resize(720, 520);
    panel.showFile(path);
    QVERIFY(panel.isVisible());
    QCOMPARE(panel.activeFilePath(), path);

    auto editors = panel.findChildren<CodeEditor *>();
    QCOMPARE(editors.size(), 1);
    CodeEditor *editor = editors.first();
    QCOMPARE(editor->languageLabel(), QStringLiteral("python"));
    QVERIFY(editor->content().contains(QStringLiteral("return 42")));
    QVERIFY(!panel.hasDirtyActive());

    // Dirty tracking mirrors the tab dot / footer state.
    QSignalSpy dirtySpy(editor, &CodeEditor::dirtyChanged);
    editor->setPlainText(QStringLiteral("def hello():\n    return 43  # changed\n"));
    QVERIFY(panel.hasDirtyActive());
    QCOMPARE(dirtySpy.count(), 1);

    // Switching to the environment tab keeps the dirty editor alive.
    EnvironmentData data;
    data.workspace = dir.path();
    panel.showEnvironment(data);
    QCOMPARE(panel.activeFilePath(), QString());
    QVERIFY(!editor->isVisible());
    panel.showFile(path);
    QCOMPARE(panel.activeFilePath(), path);
    QVERIFY(editor->content().contains(QStringLiteral("return 43")));
    QVERIFY(panel.hasDirtyActive());

    // Split opens the working diff as a table tab (editor.js split()).
    panel.toggleSplit();
    QCOMPARE(panel.activeFilePath(), QString());
    auto *table = panel.findChild<QTableWidget *>();
    QVERIFY(table);
    QVERIFY(table->rowCount() >= 2);
    // Split again returns to the file tab.
    panel.toggleSplit();
    QCOMPARE(panel.activeFilePath(), path);

    // Clean the editor, then an external write reloads it in place.
    editor->setPlainText(QStringLiteral("def hello():\n    return 42  # answer\n"));
    QVERIFY(!panel.hasDirtyActive());
    {
      QFile file(path);
      QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
      file.write("def hello():\n    return 44  # external\n");
    }
    panel.refreshFileTabs({path});
    QVERIFY(editor->content().contains(QStringLiteral("return 44")));
    QVERIFY(!panel.hasDirtyActive());

    // Footer reports language + Saved + char count for the active file.
    bool footerOk = false;
    for (QLabel *label : panel.findChildren<QLabel *>()) {
      if (label->text().startsWith(QStringLiteral("python · Saved"))) footerOk = true;
    }
    QVERIFY(footerOk);

    // closeForPath drops the clean file tab.
    panel.closeForPath(path);
    QCOMPARE(panel.activeFilePath(), QString());
    QCoreApplication::processEvents();
    QVERIFY(panel.findChildren<CodeEditor *>().isEmpty());
  }

  void showDiffBuildsTableWithStats()
  {
    ContextPanel panel;
    panel.resize(720, 520);
    Change change;
    change.id = QStringLiteral("c1");
    change.path = QStringLiteral("src/app.cpp");
    change.before = QStringLiteral("one\ntwo\nthree\n");
    change.after = QStringLiteral("one\nTWO\nthree\nfour\n");
    panel.showDiff(change);
    QVERIFY(panel.isVisible());
    auto *table = panel.findChild<QTableWidget *>();
    QVERIFY(table);
    // Side-by-side diff keeps surrounding context lines around changes.
    QCOMPARE(table->columnCount(), 4);
    QCOMPARE(table->rowCount(), 5);

    bool footerOk = false;
    for (QLabel *label : panel.findChildren<QLabel *>()) {
      if (label->text() == QStringLiteral("+2 −1")) footerOk = true;
    }
    QVERIFY(footerOk);
  }

  // Images (PNG/SVG) and spreadsheets open as previews, not code editors.
  void nonTextFilesOpenAsPreviews()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString pngPath = dir.filePath(QStringLiteral("shot.png"));
    QImage image(24, 24, QImage::Format_ARGB32);
    image.fill(Qt::darkCyan);
    QVERIFY(image.save(pngPath, "PNG"));
    const QString svgPath = dir.filePath(QStringLiteral("icon.svg"));
    {
      QFile file(svgPath);
      QVERIFY(file.open(QIODevice::WriteOnly));
      file.write("<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 24 24'>"
                 "<rect width='24' height='24' fill='#8b5cf6'/></svg>");
    }
    const QString csvPath = dir.filePath(QStringLiteral("data.csv"));
    {
      QFile file(csvPath);
      QVERIFY(file.open(QIODevice::WriteOnly));
      file.write("name,val\nalpha,1\nbeta,2\n");
    }

    ContextPanel panel;
    panel.resize(720, 520);
    panel.showFile(pngPath);
    QCOMPARE(panel.activeFilePath(), pngPath);
    QVERIFY(panel.findChildren<CodeEditor *>().isEmpty());

    panel.showFile(svgPath);
    QCOMPARE(panel.activeFilePath(), svgPath);
    QVERIFY(panel.findChildren<CodeEditor *>().isEmpty());

    panel.showFile(csvPath);
    QCOMPARE(panel.activeFilePath(), csvPath);
    FileViewer *viewer = nullptr;
    for (FileViewer *candidate : panel.findChildren<FileViewer *>()) {
      if (candidate->path() == csvPath) {
        viewer = candidate;
        break;
      }
    }
    QVERIFY(viewer != nullptr);
    QTRY_VERIFY_WITH_TIMEOUT(viewer->state() == QStringLiteral("ready"), 5000);
    auto *table = viewer->findChild<QTableView *>(QStringLiteral("sheetTable"));
    QVERIFY(table != nullptr);
    QAbstractItemModel *model = table->model();
    QVERIFY(model != nullptr);
    QCOMPARE(model->columnCount(), 2);
    QCOMPARE(model->rowCount(), 3);
    QCOMPARE(model->index(0, 0).data().toString(), QStringLiteral("name"));
    QCOMPARE(model->index(1, 0).data().toString(), QStringLiteral("alpha"));
    QCOMPARE(model->index(2, 1).data().toString(), QStringLiteral("2"));
  }
  void reviewPanelOpensLargeDiffWithoutBlocking()
  {
    QStringList before;
    QStringList after;
    for (int i = 0; i < 844; ++i) {
      const QString line = QStringLiteral("line %1 /home/sanjaim/worktree/file_%1.cpp").arg(i);
      before << line;
      after << ((i % 7 == 0) ? line + QStringLiteral(" changed") : line);
    }
    Change parse1;
    parse1.id = QStringLiteral("c1");
    parse1.path = QStringLiteral("build-we/CMakeFiles/lazycoder_cli_core_autogen.dir/ParseCache.txt");
    parse1.before = before.join(QLatin1Char('\n'));
    parse1.after = after.join(QLatin1Char('\n'));
    Change parse2 = parse1;
    parse2.id = QStringLiteral("c2");
    parse2.path = QStringLiteral("build-we/CMakeFiles/lazycoder_cli_autogen.dir/ParseCache.txt");
    Change logChange;
    logChange.id = QStringLiteral("c3");
    logChange.path = QStringLiteral("build-we/.ninja_log");
    logChange.before = QStringLiteral("start end name\n1 2 app\n");
    logChange.after = QStringLiteral("start end name\n1 3 app\n");
    QVector<Change> all{parse1, parse2, logChange};
    const QString focus = parse1.path;

    ContextPanel panel;
    panel.resize(720, 520);
    panel.show();
    QCoreApplication::processEvents();

    QElapsedTimer timer;
    timer.start();
    panel.showReview(QStringLiteral("/tmp/ws"), all, all, QStringLiteral("turn"), focus);
    const qint64 openMs = timer.elapsed();
    QVERIFY2(openMs < 250, qPrintable(QStringLiteral("Review panel blocked for %1 ms").arg(openMs)));

    // The panel is visible immediately with a loader while diff work happens off-thread.
    auto *review = panel.findChild<QWidget *>(QStringLiteral("reviewPanel"));
    QVERIFY(review && review->isVisible());
    auto *loading = panel.findChild<QLabel *>(QStringLiteral("reviewLoadingRow"));
    QVERIFY(loading != nullptr);
    QVERIFY(loading->isVisible());
    QVERIFY(loading->text().contains(QStringLiteral("Loading")));

    auto visibleLines = [&panel]() {
      int count = 0;
      for (QWidget *w : panel.findChildren<QWidget *>(QStringLiteral("reviewDiffLine"))) {
        if (w->isVisible()) ++count;
      }
      return count;
    };
    auto visibleShowMore = [&panel]() -> QPushButton * {
      for (QPushButton *b : panel.findChildren<QPushButton *>(QStringLiteral("reviewShowMore"))) {
        if (b->isVisible()) return b;
      }
      return nullptr;
    };

    QTRY_VERIFY_WITH_TIMEOUT(visibleShowMore() != nullptr, 5000);
    const int initialLines = visibleLines();
    QVERIFY2(initialLines > 0 && initialLines <= 140,
             qPrintable(QStringLiteral("Rendered %1 line widgets for a large diff").arg(initialLines)));
    QVERIFY(panel.findChild<QLabel *>(QStringLiteral("reviewLoadingRow")) == nullptr
            || !panel.findChild<QLabel *>(QStringLiteral("reviewLoadingRow"))->isVisible());

    QTest::mouseClick(visibleShowMore(), Qt::LeftButton);
    QCoreApplication::processEvents();
    const int expandedLines = visibleLines();
    QVERIFY(expandedLines > initialLines);
    QVERIFY(expandedLines <= 280);

    // Search still finds and reveals a line beyond the initially rendered chunk.
    QLineEdit *findEdit = nullptr;
    for (QLineEdit *edit : panel.findChildren<QLineEdit *>()) {
      if (edit->placeholderText() == QStringLiteral("Find")) { findEdit = edit; break; }
    }
    QVERIFY(findEdit);
    parse1.after.replace(QStringLiteral("line 840 /home/sanjaim/worktree/file_840.cpp changed"),
                         QStringLiteral("line 840 /home/sanjaim/worktree/file_840.cpp UNIQUE_MARKER"));
    all[0] = parse1;
    panel.showReview(QStringLiteral("/tmp/ws"), all, all, QStringLiteral("turn"), focus);
    review->setFocus();
    QTest::keyClick(review, Qt::Key_F, Qt::ControlModifier);
    QTRY_VERIFY_WITH_TIMEOUT(findEdit->isVisible(), 2000);
    findEdit->setText(QStringLiteral("UNIQUE_MARKER"));
    QTRY_VERIFY_WITH_TIMEOUT(panel.findChild<QLabel *>(QStringLiteral("reviewFindCount"))
                                 && panel.findChild<QLabel *>(QStringLiteral("reviewFindCount"))->text() == QStringLiteral("1 of 1"),
                             5000);
    bool revealed = false;
    for (QWidget *w : panel.findChildren<QWidget *>(QStringLiteral("reviewDiffLine"))) {
      if (w->isVisible() && w->property("reviewLineText").toString().contains(QStringLiteral("UNIQUE_MARKER"))) {
        revealed = true;
        break;
      }
    }
    QVERIFY2(revealed, "Search did not reveal the matching line in the large diff");
  }
};

QTEST_MAIN(TestContextPanel)
#include "test_contextpanel.moc"
