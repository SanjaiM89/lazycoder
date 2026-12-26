// Part 3/4: shared FileViewer rendering across file kinds, hostile-input
// failures, preview-panel routing and viewer lifecycle release.
#include "ui/filepreview.h"
#include "ui/fileviewer.h"
#include "ui/previewpanel.h"

#include "filetesthelpers.h"

#include <QtTest>
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QFile>
#include <QImage>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPlainTextEdit>
#include <QPointer>
#include <QPushButton>
#include <QScopedPointer>
#include <QTableView>
#include <QTabWidget>
#include <QTextBrowser>
#include <QTextEdit>
#include <QTreeWidget>

#ifdef LAZYCODER_WEBENGINE
#include <QWebEngineSettings>
#include <QWebEngineView>
#endif

using namespace lazycoder;
using namespace filetest;

namespace {

bool waitForState(FileViewer *viewer, const QString &wanted, int timeoutMs = 12000)
{
  QElapsedTimer timer;
  timer.start();
  while (timer.elapsed() < timeoutMs) {
    if (viewer->state() == wanted) return true;
    QTest::qWait(15);
  }
  return viewer->state() == wanted;
}

QString viewerErrorLabel(FileViewer *viewer)
{
  auto *label = viewer->findChild<QLabel *>(QStringLiteral("fileViewerError"));
  return label ? label->text() : QString();
}

// Waits for the error page and returns its message (empty when the viewer
// never entered the error state).
QString waitForErrorText(FileViewer *viewer, int timeoutMs = 12000)
{
  if (!waitForState(viewer, QStringLiteral("error"), timeoutMs)) return {};
  return viewerErrorLabel(viewer);
}

void flushDeferredDeletes()
{
  QCoreApplication::processEvents();
  QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
  QCoreApplication::processEvents();
}

} // namespace

class TestFileViewer : public QObject {
  Q_OBJECT
private slots:
  void classificationAndHelpers()
  {
    QVERIFY(classifyFile(QStringLiteral("a.png")) == FileKind::Image);
    QVERIFY(classifyFile(QStringLiteral("a.JPG")) == FileKind::Image);
    QVERIFY(classifyFile(QStringLiteral("a.svg")) == FileKind::Image);
    QVERIFY(classifyFile(QStringLiteral("a.pdf")) == FileKind::Pdf);
    QVERIFY(classifyFile(QStringLiteral("a.mp4")) == FileKind::Media);
    QVERIFY(classifyFile(QStringLiteral("a.mp3")) == FileKind::Media);
    QVERIFY(classifyFile(QStringLiteral("a.csv")) == FileKind::Csv);
    QVERIFY(classifyFile(QStringLiteral("a.tsv")) == FileKind::Csv);
    QVERIFY(classifyFile(QStringLiteral("a.xlsx")) == FileKind::Spreadsheet);
    QVERIFY(classifyFile(QStringLiteral("a.xlsm")) == FileKind::Spreadsheet);
    QVERIFY(classifyFile(QStringLiteral("a.docx")) == FileKind::Document);
    QVERIFY(classifyFile(QStringLiteral("a.pptx")) == FileKind::Document);
    QVERIFY(classifyFile(QStringLiteral("a.html")) == FileKind::Html);
    QVERIFY(classifyFile(QStringLiteral("a.htm")) == FileKind::Html);
    QVERIFY(classifyFile(QStringLiteral("a.md")) == FileKind::Markdown);
    QVERIFY(classifyFile(QStringLiteral("a.markdown")) == FileKind::Markdown);
    QVERIFY(classifyFile(QStringLiteral("a.json")) == FileKind::Json);
    QVERIFY(classifyFile(QStringLiteral("a.jsonc")) == FileKind::Json);
    QVERIFY(classifyFile(QStringLiteral("a.zip")) == FileKind::Zip);
    // Legacy Office and native binaries fall back to the generic card.
    QVERIFY(classifyFile(QStringLiteral("a.doc")) == FileKind::Binary);
    QVERIFY(classifyFile(QStringLiteral("a.xls")) == FileKind::Binary);
    QVERIFY(classifyFile(QStringLiteral("a.ppt")) == FileKind::Binary);
    QVERIFY(classifyFile(QStringLiteral("a.exe")) == FileKind::Binary);
    QVERIFY(classifyFile(QStringLiteral("a.cpp")) == FileKind::Text);
    QVERIFY(classifyFile(QStringLiteral("README")) == FileKind::Text);

    QCOMPARE(fileKindLabel(FileKind::Image), QStringLiteral("Image"));
    QCOMPARE(fileKindLabel(FileKind::Pdf), QStringLiteral("PDF document"));
    QCOMPARE(fileKindLabel(FileKind::Media), QStringLiteral("Media"));
    QCOMPARE(fileKindLabel(FileKind::Csv), QStringLiteral("CSV spreadsheet"));
    QCOMPARE(fileKindLabel(FileKind::Spreadsheet), QStringLiteral("Spreadsheet"));
    QCOMPARE(fileKindLabel(FileKind::Document), QStringLiteral("Office document"));
    QCOMPARE(fileKindLabel(FileKind::Html), QStringLiteral("HTML page"));
    QCOMPARE(fileKindLabel(FileKind::Markdown), QStringLiteral("Markdown document"));
    QCOMPARE(fileKindLabel(FileKind::Json), QStringLiteral("JSON data"));
    QCOMPARE(fileKindLabel(FileKind::Zip), QStringLiteral("ZIP archive"));
    QCOMPARE(fileKindLabel(FileKind::Binary), QStringLiteral("Binary file"));
    QCOMPARE(fileKindLabel(FileKind::Text), QStringLiteral("Text file"));

    QVERIFY(isEditableTextKind(FileKind::Text));
    QVERIFY(isEditableTextKind(FileKind::Html));
    QVERIFY(isEditableTextKind(FileKind::Markdown));
    QVERIFY(isEditableTextKind(FileKind::Json));
    QVERIFY(!isEditableTextKind(FileKind::Image));
    QVERIFY(!isEditableTextKind(FileKind::Pdf));
    QVERIFY(!isEditableTextKind(FileKind::Csv));
    QVERIFY(!isEditableTextKind(FileKind::Spreadsheet));
    QVERIFY(!isEditableTextKind(FileKind::Document));
    QVERIFY(!isEditableTextKind(FileKind::Zip));
    QVERIFY(!isEditableTextKind(FileKind::Binary));

    QCOMPARE(fileTypeIcon(QStringLiteral("a.png"), false), QStringLiteral("image"));
    QCOMPARE(fileTypeIcon(QStringLiteral("a.png"), true), QStringLiteral("folder"));
    QCOMPARE(fileTypeIcon(QStringLiteral("a.mp4"), false), QStringLiteral("play"));
    QCOMPARE(fileTypeIcon(QStringLiteral("a.csv"), false), QStringLiteral("grid"));
    QCOMPARE(fileTypeIcon(QStringLiteral("a.xlsx"), false), QStringLiteral("grid"));
    QCOMPARE(fileTypeIcon(QStringLiteral("a.pdf"), false), QStringLiteral("file"));
    QCOMPARE(fileTypeIcon(QStringLiteral("a.docx"), false), QStringLiteral("file"));
    QCOMPARE(fileTypeIcon(QStringLiteral("a.html"), false), QStringLiteral("file"));
    QCOMPARE(fileTypeIcon(QStringLiteral("a.md"), false), QStringLiteral("file"));
    QCOMPARE(fileTypeIcon(QStringLiteral("a.json"), false), QStringLiteral("settings"));
    QCOMPARE(fileTypeIcon(QStringLiteral("a.yaml"), false), QStringLiteral("settings"));
    QCOMPARE(fileTypeIcon(QStringLiteral("a.zip"), false), QStringLiteral("files"));
    QCOMPARE(fileTypeIcon(QStringLiteral("a.exe"), false), QStringLiteral("files"));
    QCOMPARE(fileTypeIcon(QStringLiteral("a.cpp"), false), QStringLiteral("code"));

    QCOMPARE(humanFileSize(0), QStringLiteral("0 B"));
    QCOMPARE(humanFileSize(1023), QStringLiteral("1023 B"));
    QCOMPARE(humanFileSize(1024), QStringLiteral("1.0 KB"));
    QCOMPARE(humanFileSize(1536), QStringLiteral("1.5 KB"));
    QCOMPARE(humanFileSize(1024LL * 1024), QStringLiteral("1.0 MB"));
    QCOMPARE(humanFileSize(1024LL * 1024 * 1024), QStringLiteral("1.00 GB"));

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString pngPath = dir.filePath(QStringLiteral("shot.png"));
    QVERIFY(writeBytes(pngPath, makePngBytes(8, 8, Qt::red)));
    QVERIFY(makeFilePreview(dir.path(), nullptr) == nullptr);
    QScopedPointer<QWidget> preview(makeFilePreview(pngPath, nullptr));
    QVERIFY(qobject_cast<FileViewer *>(preview.data()) != nullptr);
  }

  void missingAndCorruptFilesReportErrors()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    // Missing path errors immediately after the async load.
    {
      FileViewer viewer(dir.filePath(QStringLiteral("missing.png")));
      QVERIFY2(viewer.state() == QStringLiteral("loading"), "viewer should start in loading state");
      const QString err = waitForErrorText(&viewer);
      QVERIFY2(!err.isEmpty(), "missing file should show an error");
      QVERIFY2(err.contains(QStringLiteral("no longer exists")), qPrintable(err));
    }

    // Corrupt image.
    {
      const QString path = dir.filePath(QStringLiteral("bad.png"));
      QVERIFY(writeText(path, QStringLiteral("this is not an image")));
      FileViewer viewer(path);
      const QString err = waitForErrorText(&viewer);
      QVERIFY2(!err.isEmpty(), "corrupt image should show an error");
      QVERIFY(!viewer.findChild<QWidget *>(QStringLiteral("imageViewer")));
    }

    // Corrupt ZIP archive.
    {
      const QString path = dir.filePath(QStringLiteral("bad.zip"));
      QVERIFY(writeText(path, QStringLiteral("this is definitely not a zip archive at all!")));
      FileViewer viewer(path);
      const QString err = waitForErrorText(&viewer);
      QVERIFY2(err.contains(QStringLiteral("not a readable ZIP")), qPrintable(err));
    }

    // Corrupt Word/PowerPoint/Excel packages.
    const QStringList officeNames{QStringLiteral("bad.docx"), QStringLiteral("bad.pptx"),
                                  QStringLiteral("bad.xlsx")};
    for (const QString &name : officeNames) {
      const QString path = dir.filePath(name);
      QVERIFY(writeText(path, QStringLiteral("garbage bytes")));
      FileViewer viewer(path);
      const QString err = waitForErrorText(&viewer);
      QVERIFY2(!err.isEmpty(), qPrintable(name + QStringLiteral(": expected error")));
    }

    // Corrupt PDF (module missing message or parse failure).
    {
      const QString path = dir.filePath(QStringLiteral("bad.pdf"));
      QVERIFY(writeText(path, QStringLiteral("%PDF-1.4\ngarbage")));
      FileViewer viewer(path);
      const QString err = waitForErrorText(&viewer);
      QVERIFY2(!err.isEmpty(), "corrupt PDF should show an error");
    }
  }

  void hugeImageDimensionsAreRejected()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("huge.png"));
    QVERIFY(writeBytes(path, hugePngHeader()));
    FileViewer viewer(path);
    const QString err = waitForErrorText(&viewer);
    QVERIFY2(!err.isEmpty(), "huge image should fail instead of decoding");
    QVERIFY2(err.contains(QStringLiteral("too large")), qPrintable(err));
    QVERIFY(!viewer.findChild<QWidget *>(QStringLiteral("imageViewer")));
  }

  void pdfViewerHandlesValidAndPasswordFiles()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    {
      const QString encrypted = dir.filePath(QStringLiteral("locked.pdf"));
      QVERIFY(writeBytes(encrypted, passwordPdfPlaceholder()));
      FileViewer viewer(encrypted);
      const QString err = waitForErrorText(&viewer);
      QVERIFY2(!err.isEmpty(), "encrypted PDF must not open silently");
#ifdef LAZYCODER_PDF
      QVERIFY2(err.contains(QStringLiteral("password-protected"), Qt::CaseInsensitive),
               qPrintable(err));
#else
      QVERIFY2(err.contains(QStringLiteral("PDF preview requires")), qPrintable(err));
#endif
    }

    {
      const QString valid = dir.filePath(QStringLiteral("hello.pdf"));
      QVERIFY(writeBytes(valid, minimalPdf()));
      FileViewer viewer(valid);
#ifdef LAZYCODER_PDF
      QVERIFY2(waitForState(&viewer, QStringLiteral("ready")),
               qPrintable(viewerErrorLabel(&viewer)));
      QVERIFY(viewer.findChild<QWidget *>(QStringLiteral("pdfViewer")) != nullptr);
#else
      const QString err = waitForErrorText(&viewer);
      QVERIFY2(err.contains(QStringLiteral("PDF preview requires")), qPrintable(err));
      QVERIFY(viewer.findChild<QWidget *>(QStringLiteral("pdfViewer")) == nullptr);
#endif
    }
  }

  void imageViewerReadyAndHeader()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("shot.png"));
    QVERIFY(writeBytes(path, makePngBytes(40, 30, QColor(QStringLiteral("#3366cc")))));

    FileViewer viewer(path);
    QVERIFY2(waitForState(&viewer, QStringLiteral("ready")),
             qPrintable(viewerErrorLabel(&viewer)));
    QVERIFY(viewer.findChild<QWidget *>(QStringLiteral("imageViewer")) != nullptr);
    auto *name = viewer.findChild<QLabel *>(QStringLiteral("fileViewerName"));
    QVERIFY(name);
    QCOMPARE(name->text(), QStringLiteral("shot.png"));
    auto *meta = viewer.findChild<QLabel *>(QStringLiteral("fileViewerMeta"));
    QVERIFY(meta);
    QVERIFY(meta->text().contains(QStringLiteral("Image")));
    auto *info = viewer.findChild<QLabel *>(QStringLiteral("imageInfo"));
    QVERIFY(info);
    QVERIFY2(info->text().contains(QStringLiteral("40")), qPrintable(info->text()));
    QVERIFY2(info->text().contains(QStringLiteral("30")), qPrintable(info->text()));
    viewer.stopPlayback();
  }

  void markdownViewerReady()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("notes.md"));
    QVERIFY(writeText(path, QStringLiteral("# Title\n\nHello **world**\n")));
    FileViewer viewer(path);
    QVERIFY2(waitForState(&viewer, QStringLiteral("ready")),
             qPrintable(viewerErrorLabel(&viewer)));
    QVERIFY(viewer.findChild<QWidget *>(QStringLiteral("markdownViewer")) != nullptr);
    auto *preview = viewer.findChild<QTextBrowser *>(QStringLiteral("markdownPreview"));
    QVERIFY(preview);
    QVERIFY2(preview->toPlainText().contains(QStringLiteral("Title")),
             qPrintable(preview->toPlainText()));
    QVERIFY(preview->toPlainText().contains(QStringLiteral("Hello world")));
    auto *source = viewer.findChild<QPlainTextEdit *>(QStringLiteral("markdownSource"));
    QVERIFY(source);
    QVERIFY(source->toPlainText().contains(QStringLiteral("Hello **world**")));
  }

  void htmlViewerIsInertAndSafe()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("page.html"));
    QVERIFY(writeText(path, QStringLiteral(
        "<!doctype html><html><body><h1>Hi</h1>"
        "<script>window.evil = 1;</script></body></html>")));
    FileViewer viewer(path);
    QVERIFY2(waitForState(&viewer, QStringLiteral("ready")),
             qPrintable(viewerErrorLabel(&viewer)));
    QVERIFY(viewer.findChild<QWidget *>(QStringLiteral("htmlViewer")) != nullptr);
    auto *source = viewer.findChild<QPlainTextEdit *>(QStringLiteral("htmlSource"));
    QVERIFY(source);
    QVERIFY(source->toPlainText().contains(QStringLiteral("<h1>Hi</h1>")));
#ifdef LAZYCODER_WEBENGINE
    auto *web = viewer.findChild<QWebEngineView *>(QStringLiteral("htmlWebView"));
    QVERIFY(web);
    QVERIFY(!web->settings()->testAttribute(QWebEngineSettings::JavascriptEnabled));
    QVERIFY(!web->settings()->testAttribute(QWebEngineSettings::PluginsEnabled));
    QVERIFY(!web->settings()->testAttribute(QWebEngineSettings::LocalContentCanAccessRemoteUrls));
    QVERIFY(!web->settings()->testAttribute(QWebEngineSettings::LocalContentCanAccessFileUrls));
#else
    QVERIFY(viewer.findChild<QTextBrowser *>() != nullptr);
    // No WebEngine in this build: nothing may carry the web view's object name.
    QVERIFY(viewer.findChild<QWidget *>(QStringLiteral("htmlWebView")) == nullptr);
#endif
    viewer.stopPlayback();
  }

  void jsonViewerValidAndInvalid()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    {
      const QString path = dir.filePath(QStringLiteral("config.json"));
      QVERIFY(writeText(path, QStringLiteral("{\"name\":\"lazy\",\"count\":3}")));
      FileViewer viewer(path);
      QVERIFY2(waitForState(&viewer, QStringLiteral("ready")),
               qPrintable(viewerErrorLabel(&viewer)));
      QVERIFY(viewer.findChild<QWidget *>(QStringLiteral("jsonViewer")) != nullptr);
      auto *tree = viewer.findChild<QTreeWidget *>(QStringLiteral("jsonTree"));
      QVERIFY(tree);
      QCOMPARE(tree->topLevelItemCount(), 2);
      bool nameOk = false;
      bool countOk = false;
      for (int i = 0; i < tree->topLevelItemCount(); ++i) {
        QTreeWidgetItem *item = tree->topLevelItem(i);
        if (item->text(0) == QStringLiteral("name") && item->text(1) == QStringLiteral("\"lazy\""))
          nameOk = true;
        if (item->text(0) == QStringLiteral("count") && item->text(1) == QStringLiteral("3"))
          countOk = true;
      }
      QVERIFY(nameOk);
      QVERIFY(countOk);
      QVERIFY(viewer.findChild<QLabel *>(QStringLiteral("jsonError")) == nullptr);
    }
    {
      const QString path = dir.filePath(QStringLiteral("broken.json"));
      QVERIFY(writeText(path, QStringLiteral("{bad")));
      FileViewer viewer(path);
      // Invalid JSON is a successful load that renders an error banner plus
      // the bounded raw source, not the generic error page.
      QVERIFY2(waitForState(&viewer, QStringLiteral("ready")),
               qPrintable(viewerErrorLabel(&viewer)));
      QVERIFY(viewer.findChild<QWidget *>(QStringLiteral("jsonViewer")) != nullptr);
      auto *error = viewer.findChild<QLabel *>(QStringLiteral("jsonError"));
      QVERIFY(error);
      QVERIFY(!error->text().isEmpty());
      auto *source = viewer.findChild<QPlainTextEdit *>(QStringLiteral("jsonSource"));
      QVERIFY(source);
      QVERIFY(source->toPlainText().contains(QStringLiteral("{bad")));
      QVERIFY(viewer.findChild<QTreeWidget *>(QStringLiteral("jsonTree")) == nullptr);
    }
  }

  void csvAndXlsxSpreadsheets()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    {
      const QString path = dir.filePath(QStringLiteral("people.csv"));
      QVERIFY(writeBytes(path, makeCsv()));
      FileViewer viewer(path);
      QVERIFY2(waitForState(&viewer, QStringLiteral("ready")),
               qPrintable(viewerErrorLabel(&viewer)));
      QVERIFY(viewer.findChild<QWidget *>(QStringLiteral("spreadsheetViewer")) != nullptr);
      auto *table = viewer.findChild<QTableView *>(QStringLiteral("sheetTable"));
      QVERIFY(table);
      QAbstractItemModel *model = table->model();
      QVERIFY(model);
      QCOMPARE(model->rowCount(), 2);
      QCOMPARE(model->columnCount(), 3);
      QCOMPARE(model->index(0, 0).data().toString(), QStringLiteral("name"));
      QCOMPARE(model->index(1, 0).data().toString(), QStringLiteral("Ada, Lovelace"));
      QCOMPARE(model->index(1, 1).data().toString(), QStringLiteral("line1\nline2"));
      QCOMPARE(model->index(1, 2).data().toString(), QStringLiteral("10"));
    }
    {
      const QString path = dir.filePath(QStringLiteral("sample.xlsx"));
      QVERIFY(writeBytes(path, makeXlsx()));
      FileViewer viewer(path);
      QVERIFY2(waitForState(&viewer, QStringLiteral("ready")),
               qPrintable(viewerErrorLabel(&viewer)));
      QVERIFY(viewer.findChild<QWidget *>(QStringLiteral("spreadsheetViewer")) != nullptr);
      auto *tabs = viewer.findChild<QTabWidget *>(QStringLiteral("sheetTabs"));
      QVERIFY(tabs);
      QCOMPARE(tabs->count(), 1);
      auto *table = viewer.findChild<QTableView *>(QStringLiteral("sheetTable"));
      QVERIFY(table);
      QAbstractItemModel *model = table->model();
      QVERIFY(model);
      QCOMPARE(model->rowCount(), 3);
      QCOMPARE(model->columnCount(), 3);
      QCOMPARE(model->index(0, 0).data().toString(), QStringLiteral("Hello"));
      QCOMPARE(model->index(1, 1).data().toString(), QStringLiteral("TRUE"));
      const QString dateDisplay = model->index(0, 2).data().toString();
      QVERIFY2(!dateDisplay.isEmpty() && dateDisplay != QStringLiteral("45123"),
               qPrintable(dateDisplay));

      auto *formulaBar = viewer.findChild<QLineEdit *>(QStringLiteral("sheetFormulaBar"));
      QVERIFY(formulaBar);
      table->setCurrentIndex(model->index(1, 0));
      QCOMPARE(formulaBar->text(), QStringLiteral("=SUM(B1:B2)"));
    }
  }

  void officeDocumentViewers()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    {
      const QString path = dir.filePath(QStringLiteral("sample.docx"));
      QVERIFY(writeBytes(path, makeDocx()));
      FileViewer viewer(path);
      QVERIFY2(waitForState(&viewer, QStringLiteral("ready"), 20000),
               qPrintable(viewerErrorLabel(&viewer)));
      if (!viewer.findChild<QWidget *>(QStringLiteral("pdfViewer"))) {
        auto *word = viewer.findChild<QTextBrowser *>(QStringLiteral("wordViewer"));
        QVERIFY(word);
        const QString text = word->toPlainText();
        QVERIFY2(text.contains(QStringLiteral("Title Text")), qPrintable(text));
        QVERIFY(text.contains(QStringLiteral("Bold plain")));
        QVERIFY(text.contains(QStringLiteral("Item one")));
        QVERIFY(text.contains(QStringLiteral("Cell A")));
        QVERIFY(text.contains(QStringLiteral("Outside")));
      }
    }
    {
      const QString path = dir.filePath(QStringLiteral("slides.pptx"));
      QVERIFY(writeBytes(path, makePptx()));
      FileViewer viewer(path);
      QVERIFY2(waitForState(&viewer, QStringLiteral("ready"), 20000),
               qPrintable(viewerErrorLabel(&viewer)));
      if (!viewer.findChild<QWidget *>(QStringLiteral("pdfViewer"))) {
        QVERIFY(viewer.findChild<QWidget *>(QStringLiteral("presentationViewer")) != nullptr);
        QVERIFY(viewer.findChild<QWidget *>(QStringLiteral("slideCanvas")) != nullptr);
        auto *thumbs = viewer.findChild<QListWidget *>(QStringLiteral("slideThumbs"));
        QVERIFY(thumbs);
        QCOMPARE(thumbs->count(), 1);
        auto *notes = viewer.findChild<QLabel *>(QStringLiteral("slideNotes"));
        QVERIFY(notes);
        QVERIFY2(notes->text().contains(QStringLiteral("Speaker notes text")),
                 qPrintable(notes->text()));
      }
    }
  }

  void mediaAndZipViewers()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    {
      const QString path = dir.filePath(QStringLiteral("clip.mp4"));
      QVERIFY(writeBytes(path, QByteArray("not really a video")));
      FileViewer viewer(path);
#ifdef LAZYCODER_MULTIMEDIA
      QVERIFY2(waitForState(&viewer, QStringLiteral("ready")),
               qPrintable(viewerErrorLabel(&viewer)));
      QVERIFY(viewer.findChild<QWidget *>(QStringLiteral("mediaViewer")) != nullptr);
      QVERIFY(viewer.findChild<QObject *>(QStringLiteral("mediaPlayer")) != nullptr);
#elif defined(LAZYCODER_WEBENGINE)
      QVERIFY2(waitForState(&viewer, QStringLiteral("ready")),
               qPrintable(viewerErrorLabel(&viewer)));
      auto *web = viewer.findChild<QWebEngineView *>(QStringLiteral("mediaWebView"));
      QVERIFY(web);
      QVERIFY(!web->settings()->testAttribute(QWebEngineSettings::JavascriptEnabled));
      QVERIFY(web->settings()->testAttribute(QWebEngineSettings::LocalContentCanAccessFileUrls));
#else
      const QString err = waitForErrorText(&viewer);
      QVERIFY2(!err.isEmpty(), "media should explain the missing module");
#endif
      viewer.stopPlayback();
    }
    {
      const QString path = dir.filePath(QStringLiteral("bundle.zip"));
      QVERIFY(writeBytes(path, makeZipStored({
          {QStringLiteral("alpha.txt"), QByteArray("alpha")},
          {QStringLiteral("folder/"), QByteArray()},
      })));
      FileViewer viewer(path);
      QVERIFY2(waitForState(&viewer, QStringLiteral("ready")),
               qPrintable(viewerErrorLabel(&viewer)));
      QVERIFY(viewer.findChild<QWidget *>(QStringLiteral("zipViewer")) != nullptr);
      auto *list = viewer.findChild<QTreeWidget *>(QStringLiteral("zipList"));
      QVERIFY(list);
      QCOMPARE(list->topLevelItemCount(), 2);
      QCOMPARE(list->topLevelItem(0)->text(0), QStringLiteral("alpha.txt"));
      QCOMPARE(list->topLevelItem(0)->text(1), QStringLiteral("5 B"));
      QCOMPARE(list->topLevelItem(1)->text(0), QStringLiteral("folder/"));
    }
    {
      // A zero-byte archive is empty, not corrupt.
      const QString path = dir.filePath(QStringLiteral("empty.zip"));
      QVERIFY(writeBytes(path, QByteArray()));
      FileViewer viewer(path);
      QVERIFY2(waitForState(&viewer, QStringLiteral("ready")),
               qPrintable(viewerErrorLabel(&viewer)));
      QVERIFY(viewer.findChild<QWidget *>(QStringLiteral("zipViewer")) != nullptr);
      auto *list = viewer.findChild<QTreeWidget *>(QStringLiteral("zipList"));
      QVERIFY(list);
      QCOMPARE(list->topLevelItemCount(), 0);
    }
  }

  void binaryFilesFallBackToInfoCard()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QStringList names{QStringLiteral("tool.exe"), QStringLiteral("legacy.doc"),
                            QStringLiteral("legacy.xls"), QStringLiteral("legacy.ppt")};
    for (const QString &name : names) {
      const QString path = dir.filePath(name);
      QVERIFY(writeBytes(path, QByteArray("MZ binary data")));
      FileViewer viewer(path);
      QVERIFY2(waitForState(&viewer, QStringLiteral("ready")), qPrintable(name));
      QVERIFY2(viewer.findChild<QWidget *>(QStringLiteral("fileInfoCard")) != nullptr,
               qPrintable(name));
      QVERIFY(viewer.kind() == classifyFile(path));
    }
  }

  void setPathReloadAndMissing()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString pngPath = dir.filePath(QStringLiteral("shot.png"));
    QVERIFY(writeBytes(pngPath, makePngBytes(16, 16, Qt::green)));
    const QString csvPath = dir.filePath(QStringLiteral("data.csv"));
    QVERIFY(writeText(csvPath, QStringLiteral("a,b\n1,2\n")));

    FileViewer viewer(pngPath);
    QVERIFY2(waitForState(&viewer, QStringLiteral("ready")),
             qPrintable(viewerErrorLabel(&viewer)));
    QVERIFY(viewer.kind() == FileKind::Image);
    viewer.setPath(csvPath);
    QVERIFY(viewer.kind() == FileKind::Csv);
    QVERIFY2(waitForState(&viewer, QStringLiteral("ready")),
             qPrintable(viewerErrorLabel(&viewer)));
    QVERIFY(viewer.findChild<QWidget *>(QStringLiteral("imageViewer")) == nullptr);
    auto *table = viewer.findChild<QTableView *>(QStringLiteral("sheetTable"));
    QVERIFY(table);
    QCOMPARE(table->model()->rowCount(), 2);

    // Reloading after an on-disk change picks up the new rows.
    QVERIFY(writeText(csvPath, QStringLiteral("a,b\n1,2\n3,4\n")));
    viewer.reload();
    QTRY_VERIFY_WITH_TIMEOUT([&] {
      auto *current = viewer.findChild<QTableView *>(QStringLiteral("sheetTable"));
      return current && current->model() && current->model()->rowCount() == 3;
    }(), 5000);

    viewer.setPath(dir.filePath(QStringLiteral("gone.md")));
    const QString err = waitForErrorText(&viewer);
    QVERIFY2(err.contains(QStringLiteral("no longer exists")), qPrintable(err));
  }

  void previewPanelRoutesAndReleasesSharedViewer()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString png1 = dir.filePath(QStringLiteral("shot.png"));
    const QString png2 = dir.filePath(QStringLiteral("shot2.png"));
    QVERIFY(writeBytes(png1, makePngBytes(20, 20, Qt::red)));
    QVERIFY(writeBytes(png2, makePngBytes(20, 20, Qt::blue)));
    const QString md = dir.filePath(QStringLiteral("notes.md"));
    QVERIFY(writeText(md, QStringLiteral("# Notes\n\nBody\n")));

    PreviewPanel panel;
    panel.resize(640, 480);
    panel.setWorkspace(dir.path());
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));

    // Non-editable files route through the shared FileViewer.
    panel.openFile(png1);
    QCOMPARE(panel.tabCount(), 1);
    QCOMPARE(panel.tabTitleAt(0), QStringLiteral("shot.png"));
    QPointer<FileViewer> first = panel.findChild<FileViewer *>();
    QVERIFY(first);
    QVERIFY2(waitForState(first, QStringLiteral("ready")), qPrintable(viewerErrorLabel(first)));

    // Switching to Markdown falls back to the panel's own viewer and must
    // release the previous FileViewer.
    panel.openFile(md);
    QCOMPARE(panel.tabTitleAt(0), QStringLiteral("notes.md"));
    flushDeferredDeletes();
    QVERIFY2(first.isNull(), "old FileViewer still alive after switching to Markdown");
    QVERIFY(panel.findChildren<FileViewer *>().isEmpty());
    auto *markdown = panel.findChild<QTextEdit *>();
    QVERIFY(markdown);
    QVERIFY2(markdown->toPlainText().contains(QStringLiteral("Notes")),
             qPrintable(markdown->toPlainText()));

    // Opening a second tab releases the FileViewer of the first tab too.
    panel.openFile(png2);
    QPointer<FileViewer> second = panel.findChild<FileViewer *>();
    QVERIFY(second);
    QVERIFY2(waitForState(second, QStringLiteral("ready")), qPrintable(viewerErrorLabel(second)));
    panel.openNewTab(md);
    QCOMPARE(panel.tabCount(), 2);
    flushDeferredDeletes();
    QVERIFY2(second.isNull(), "FileViewer still alive after opening a new tab");

    // Switching back re-creates a viewer for the image; switching away frees it.
    panel.selectTabAt(0);
    flushDeferredDeletes();
    QPointer<FileViewer> third = panel.findChild<FileViewer *>();
    QVERIFY(third);
    QVERIFY2(waitForState(third, QStringLiteral("ready")), qPrintable(viewerErrorLabel(third)));
    QCOMPARE(panel.tabTitleAt(0), QStringLiteral("shot2.png"));
    panel.selectTabAt(1);
    flushDeferredDeletes();
    QVERIFY2(third.isNull(), "FileViewer still alive after switching tabs");

    // Closing an active multi-tab tab frees the current viewer.
    panel.selectTabAt(0);
    flushDeferredDeletes();
    QPointer<FileViewer> fourth = panel.findChild<FileViewer *>();
    QVERIFY(fourth);
    QVERIFY2(waitForState(fourth, QStringLiteral("ready")), qPrintable(viewerErrorLabel(fourth)));
    panel.closeTabAt(0);
    QCOMPARE(panel.tabCount(), 1);
    flushDeferredDeletes();
    QVERIFY2(fourth.isNull(), "FileViewer still alive after closing its tab");
    QVERIFY(panel.findChildren<FileViewer *>().isEmpty());
    QCOMPARE(panel.tabTitleAt(0), QStringLiteral("notes.md"));

    // Closing the last tab clears its viewer and resets the tab title.
    panel.openFile(png1);
    QPointer<FileViewer> fifth = panel.findChild<FileViewer *>();
    QVERIFY(fifth);
    QVERIFY2(waitForState(fifth, QStringLiteral("ready")), qPrintable(viewerErrorLabel(fifth)));
    panel.closeTabAt(0);
    QCOMPARE(panel.tabCount(), 1);
    QCOMPARE(panel.tabTitleAt(0), QStringLiteral("New tab"));
    flushDeferredDeletes();
    QVERIFY2(fifth.isNull(), "FileViewer still alive after closing the last tab");
    QVERIFY(panel.findChildren<FileViewer *>().isEmpty());
  }
};

QTEST_MAIN(TestFileViewer)
#include "test_fileviewer.moc"
