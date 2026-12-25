#include "core/backgroundstore.h"
#include "core/paths.h"
#include "core/settings.h"

#include <QBuffer>
#include <QDir>
#include <QFile>
#include <QImage>
#include <QImageReader>
#include <QPainter>
#include <QTemporaryDir>
#include <QtTest>

using namespace lazycoder;

class TestBackgroundStore : public QObject {
  Q_OBJECT
private:
  QString writeImage(const QDir &dir, const QString &name, const QSize &size,
                     const QColor &color) const
  {
    QImage image(size, QImage::Format_ARGB32_Premultiplied);
    image.fill(color);
    const QString path = dir.filePath(name);
    return image.save(path) ? path : QString();
  }

private slots:
  void cleanup()
  {
    BackgroundStore::instance().previewPath(QString(), 50, true);
    BackgroundStore::instance().setFromSettings(QString(), 50, true);
    QDir(paths::backgroundsDir()).removeRecursively();
  }

  void settingsAcceptOnlyManagedBackgroundNames()
  {
    AppSettings settings;
    settings.backgroundImage = QStringLiteral("../../outside.webp");
    settings.sanitize();
    QVERIFY(settings.backgroundImage.isEmpty());

    settings.backgroundImage = QStringLiteral("staged-not-persisted.webp");
    settings.sanitize();
    QVERIFY(settings.backgroundImage.isEmpty());

    const QString valid = QStringLiteral("bg-") + QString(24, QLatin1Char('a'))
        + QStringLiteral(".webp");
    settings.backgroundImage = valid;
    settings.backgroundDim = 5;
    settings.backgroundFocused = false;
    settings.backgroundImageModel = QStringLiteral("  gpt-image-1  ");
    settings.backgroundImageBaseUrl = QStringLiteral("  https://images.example/v1///  ");
    settings.backgroundImagePrompt = QStringLiteral("  ") + QString(2100, QLatin1Char('x'));
    settings.sanitize();
    QCOMPARE(settings.backgroundImage, valid);
    QCOMPARE(settings.backgroundDim, 20);
    QVERIFY(!settings.backgroundFocused);
    QCOMPARE(settings.backgroundImageModel, QStringLiteral("gpt-image-1"));
    QCOMPARE(settings.backgroundImageBaseUrl, QStringLiteral("https://images.example/v1"));
    QCOMPARE(settings.backgroundImagePrompt.size(), 2000);

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString file = dir.filePath(QStringLiteral("settings.json"));
    settings.backgroundDim = 65;
    QVERIFY(settings.save(file));
    const AppSettings loaded = AppSettings::load(file);
    QCOMPARE(loaded.backgroundImage, valid);
    QCOMPARE(loaded.backgroundDim, 65);
    QVERIFY(!loaded.backgroundFocused);
    QCOMPARE(loaded.backgroundImageModel, QStringLiteral("gpt-image-1"));
    QCOMPARE(loaded.backgroundImageBaseUrl, QStringLiteral("https://images.example/v1"));
    QCOMPARE(loaded.backgroundImagePrompt.size(), 2000);
  }

  void stageImageValidatesAndReencodesGeneratedBytes()
  {
    QImage image(640, 360, QImage::Format_RGB32);
    image.fill(QColor(90, 150, 210));
    QByteArray bytes;
    QBuffer buffer(&bytes);
    QVERIFY(buffer.open(QIODevice::WriteOnly));
    QVERIFY(image.save(&buffer, "PNG"));
    buffer.close();

    QString error;
    const QString staged = BackgroundStore::instance().stageImage(bytes, &error);
    QVERIFY2(!staged.isEmpty(), qPrintable(error));
    QVERIFY(BackgroundStore::validStagedName(staged));
    const QString path = BackgroundStore::instance().resolve(staged);
    QVERIFY(QFileInfo(path).isFile());
    QImageReader reader(path);
    QCOMPARE(reader.format().toLower(), QByteArray("webp"));
    QCOMPARE(reader.size(), QSize(640, 360));
    QVERIFY(!reader.read().isNull());
    BackgroundStore::instance().discardStaged(staged);
    QVERIFY(BackgroundStore::instance().resolve(staged).isEmpty());

    error.clear();
    QVERIFY(BackgroundStore::instance().stageImage(QByteArray(), &error).isEmpty());
    QVERIFY(!error.isEmpty());
    error.clear();
    QVERIFY(BackgroundStore::instance().stageImage(QByteArrayLiteral("not an image"), &error)
                .isEmpty());
    QVERIFY(!error.isEmpty());
  }

  void importReencodesAndBoundsWithoutTouchingSource()
  {
    QTemporaryDir sources;
    QVERIFY(sources.isValid());
    const QString source = writeImage(QDir(sources.path()), QStringLiteral("wide.png"),
                                      QSize(5000, 2500), QColor(30, 110, 200));
    QVERIFY(!source.isEmpty());
    QFile sourceFile(source);
    QVERIFY(sourceFile.open(QIODevice::ReadOnly));
    const QByteArray original = sourceFile.readAll();
    sourceFile.close();

    QString error;
    const QString staged = BackgroundStore::instance().stageImport(source, &error);
    QVERIFY2(!staged.isEmpty(), qPrintable(error));
    QVERIFY(BackgroundStore::validStagedName(staged));
    const QString stored = BackgroundStore::instance().resolve(staged);
    QVERIFY(QFileInfo(stored).isFile());
    const QImage output(stored);
    QVERIFY(!output.isNull());
    QCOMPARE(output.width(), 3840);
    QCOMPARE(output.height(), 1920);

    QFile sourceAfter(source);
    QVERIFY(sourceAfter.open(QIODevice::ReadOnly));
    QCOMPARE(sourceAfter.readAll(), original); // the upload is never modified

    BackgroundStore::instance().discardStaged(staged);
    QVERIFY(BackgroundStore::instance().resolve(staged).isEmpty());
  }

  void rejectsUnsupportedEmptyAndCorruptFiles()
  {
    QTemporaryDir sources;
    QVERIFY(sources.isValid());
    QString error;
    QVERIFY(BackgroundStore::instance().stageImport(QString(), &error).isEmpty());
    QVERIFY(!error.isEmpty());
    error.clear();

    const QString text = sources.filePath(QStringLiteral("fake.png"));
    QFile handle(text);
    QVERIFY(handle.open(QIODevice::WriteOnly));
    handle.write("not an image");
    handle.close();
    QVERIFY(BackgroundStore::instance().stageImport(text, &error).isEmpty());
    QVERIFY(!error.isEmpty());
    error.clear();

    const QString empty = sources.filePath(QStringLiteral("empty.png"));
    QFile emptyHandle(empty);
    QVERIFY(emptyHandle.open(QIODevice::WriteOnly));
    emptyHandle.close();
    QVERIFY(BackgroundStore::instance().stageImport(empty, &error).isEmpty());
    QVERIFY(!error.isEmpty());
  }

  void commitPromotesAndReplacingRemovesOnlyOldManagedFile()
  {
    QTemporaryDir sources;
    QVERIFY(sources.isValid());
    const QString firstSource = writeImage(QDir(sources.path()), QStringLiteral("one.png"),
                                           QSize(320, 180), QColor(200, 60, 40));
    const QString secondSource = writeImage(QDir(sources.path()), QStringLiteral("two.png"),
                                            QSize(320, 180), QColor(40, 160, 90));
    const QString firstStage = BackgroundStore::instance().stageImport(firstSource);
    const QString secondStage = BackgroundStore::instance().stageImport(secondSource);
    QVERIFY(!firstStage.isEmpty());
    QVERIFY(!secondStage.isEmpty());

    QString error;
    const QString first = BackgroundStore::instance().commitSelection(firstStage, &error);
    QVERIFY2(BackgroundStore::validManagedName(first), qPrintable(error));
    const QString firstPath = BackgroundStore::instance().resolve(first);
    QVERIFY(QFileInfo(firstPath).isFile());
    QVERIFY(BackgroundStore::instance().resolve(firstStage).isEmpty());

    const QString second = BackgroundStore::instance().commitSelection(secondStage, &error);
    QVERIFY2(BackgroundStore::validManagedName(second), qPrintable(error));
    QVERIFY(second != first);
    QVERIFY(QFileInfo(BackgroundStore::instance().resolve(second)).isFile());
    QVERIFY(!QFileInfo::exists(firstPath)); // replaced managed file is cleaned up

    // The rejected/unknown selection changes nothing.
    const QString before = BackgroundStore::instance().persistedManagedName();
    QVERIFY(BackgroundStore::instance().commitSelection(QStringLiteral("../escape.webp"),
                                                        &error).isEmpty());
    QVERIFY(!error.isEmpty());
    QCOMPARE(BackgroundStore::instance().persistedManagedName(), before);

    const QString finalPath = BackgroundStore::instance().resolve(second);
    QVERIFY(BackgroundStore::instance().commitSelection(QString(), &error).isEmpty());
    QVERIFY(error.isEmpty());
    QVERIFY(!QFileInfo::exists(finalPath));
    QVERIFY(BackgroundStore::instance().persistedManagedName().isEmpty());
  }

  void committedSelectionSurvivesSettingsReapply()
  {
    QTemporaryDir sources;
    QVERIFY(sources.isValid());
    const QString source = writeImage(QDir(sources.path()), QStringLiteral("home.png"),
                                      QSize(640, 360), QColor(70, 90, 180));
    const QString staged = BackgroundStore::instance().stageImport(source);
    const QString managed = BackgroundStore::instance().commitSelection(staged);
    QVERIFY(BackgroundStore::validManagedName(managed));
    const QString path = BackgroundStore::instance().resolve(managed);

    BackgroundStore::instance().setFromSettings(managed, 55, false);
    QVERIFY(QFileInfo::exists(path));
    QCOMPARE(BackgroundStore::instance().activePath(), path);
    QCOMPARE(BackgroundStore::instance().dim(), 55);
    QVERIFY(!BackgroundStore::instance().focused());

    // Saved settings that name a missing file fall back to the built-in art.
    BackgroundStore::instance().setFromSettings(
        QStringLiteral("bg-") + QString(24, QLatin1Char('f')) + QStringLiteral(".webp"),
        55, false);
    QVERIFY(BackgroundStore::instance().activePath().isEmpty());
    QVERIFY(!QFileInfo::exists(path)); // the previous managed image is removed
  }

  void previewDoesNotCommitAndPaintsWithCoverCrop()
  {
    QTemporaryDir sources;
    QVERIFY(sources.isValid());
    const QString source = writeImage(QDir(sources.path()), QStringLiteral("preview.png"),
                                      QSize(400, 200), QColor(230, 120, 40));
    QString error;
    const QString staged = BackgroundStore::instance().stageImport(source, &error);
    QVERIFY2(!staged.isEmpty(), qPrintable(error));
    const QString stagedPath = BackgroundStore::instance().resolve(staged);

    BackgroundStore::instance().previewPath(stagedPath, 65, true);
    QCOMPARE(BackgroundStore::instance().activePath(), stagedPath);
    QCOMPARE(BackgroundStore::instance().dim(), 65);
    QVERIFY(BackgroundStore::instance().focused());
    QVERIFY(BackgroundStore::instance().persistedManagedName().isEmpty());

    QImage wide(200, 100, QImage::Format_ARGB32_Premultiplied);
    QPainter sourcePainter(&wide);
    sourcePainter.fillRect(0, 0, 100, 100, QColor(255, 0, 0));
    sourcePainter.fillRect(100, 0, 100, 100, QColor(0, 0, 255));
    sourcePainter.end();
    QImage canvas(100, 100, QImage::Format_ARGB32_Premultiplied);
    canvas.fill(Qt::black);
    QPainter painter(&canvas);
    paintImageCover(painter, QRectF(0, 0, 100, 100), wide);
    painter.end();
    const QColor left = canvas.pixelColor(15, 50);
    const QColor right = canvas.pixelColor(85, 50);
    QVERIFY(left.red() > 200 && left.blue() < 40);
    QVERIFY(right.blue() > 200 && right.red() < 40);

    // Discarding the draft removes the staged file and leaves no persisted
    // managed selection behind.
    BackgroundStore::instance().discardStaged(staged);
    QVERIFY(!QFileInfo::exists(stagedPath));
    QVERIFY(BackgroundStore::instance().persistedManagedName().isEmpty());
    BackgroundStore::instance().previewPath(QString(), 50, true);
  }
};

QTEST_MAIN(TestBackgroundStore)
#include "test_backgroundstore.moc"
