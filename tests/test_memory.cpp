#include "core/attachmentstore.h"
#include "core/memory.h"
#include "core/paths.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QtTest>

using namespace lazycoder;

class TestMemory : public QObject {
  Q_OBJECT
private slots:
  void snapshotReportsSystemAndProcessMemory()
  {
    const memory::Snapshot snap = memory::snapshot();
#ifdef Q_OS_LINUX
    QVERIFY(snap.valid());
    QVERIFY(snap.totalBytes > 0);
    QVERIFY(snap.availableBytes >= 0);
    QVERIFY(snap.availableBytes <= snap.totalBytes);
    QVERIFY(snap.processBytes > 0);
#else
    Q_UNUSED(snap);
#endif
  }

  void pressureThresholdsAreDeterministic()
  {
    constexpr qint64 kMiB = 1024LL * 1024LL;
    constexpr qint64 kGiB = 1024LL * kMiB;
    QCOMPARE(memory::pressureFor(0, 0), memory::Pressure::Normal);
    QCOMPARE(memory::pressureFor(0, 16 * kGiB), memory::Pressure::Critical);
    QCOMPARE(memory::pressureFor(-1, 16 * kGiB), memory::Pressure::Critical);
    QCOMPARE(memory::pressureFor(200 * kMiB, 16 * kGiB), memory::Pressure::Critical);
    QCOMPARE(memory::pressureFor(512 * kMiB, 16 * kGiB), memory::Pressure::Critical);
    QCOMPARE(memory::pressureFor(2 * kGiB, 64 * kGiB), memory::Pressure::Critical);
    QCOMPARE(memory::pressureFor(1 * kGiB, 16 * kGiB), memory::Pressure::Elevated);
    QCOMPARE(memory::pressureFor(1 * kGiB, 8 * kGiB), memory::Pressure::Elevated);
    QCOMPARE(memory::pressureFor(4 * kGiB, 16 * kGiB), memory::Pressure::Normal);
    QCOMPARE(memory::pressureFor(16 * kGiB, 64 * kGiB), memory::Pressure::Normal);
  }

  void budgetsStayBoundedAndAdaptive()
  {
    constexpr qint64 kMiB = 1024LL * 1024LL;
    const qint64 cache = memory::cacheBudgetBytes();
    QVERIFY(cache >= 8 * kMiB);
    QVERIFY(cache <= 256 * kMiB);
    const qint64 thumb = memory::thumbnailCacheBudgetBytes();
    QVERIFY(thumb >= 4 * kMiB);
    QVERIFY(thumb <= 64 * kMiB);
    QVERIFY(thumb <= cache);
    const qint64 embed = memory::maxEmbeddedImageBytes();
    QVERIFY(embed >= 256 * 1024);
    QVERIFY(embed <= 5 * kMiB);
    QVERIFY(embed <= cache);
    QVERIFY(memory::maxDecodePixels() >= 8'000'000);
    QVERIFY(memory::maxDecodePixels() <= 48'000'000);
    QVERIFY(memory::sessionCacheLimit() >= 1);
    QVERIFY(memory::sessionCacheLimit() <= 6);
    QVERIFY(memory::iconCacheLimit() >= 128);
    QVERIFY(memory::iconCacheLimit() <= 768);
    QVERIFY(memory::maxPastedImageDimension() >= 1600);
    QVERIFY(memory::maxPastedImageDimension() <= 4096);
  }

  void canAdmitPrioritizesInteractiveWork()
  {
    constexpr qint64 kMiB = 1024LL * 1024LL;
    constexpr qint64 kGiB = 1024LL * kMiB;
    QVERIFY(memory::canAdmit(0, memory::Priority::Background));
    QVERIFY(memory::canAdmit(-1, memory::Priority::Background));
    QVERIFY(memory::canAdmit(1024, memory::Priority::Interactive));
    QVERIFY(!memory::canAdmit(1024LL * kGiB, memory::Priority::Background));
    QVERIFY(!memory::canAdmit(1024LL * kGiB, memory::Priority::Interactive));

    // Available memory can fluctuate between snapshot() and canAdmit();
    // retry with a fresh snapshot and a small safety margin.
    bool verified = false;
    for (int attempt = 0; attempt < 5 && !verified; ++attempt) {
      const memory::Snapshot snap = memory::snapshot();
      if (!snap.valid()) return;
      const qint64 interactiveReserve = qMin<qint64>(snap.totalBytes / 16, 256 * kMiB);
      const qint64 backgroundReserve = qMin<qint64>(snap.totalBytes / 4, 1024 * kMiB);
      if (backgroundReserve <= interactiveReserve + 4 * kMiB) return;
      const qint64 bytes = snap.availableBytes - interactiveReserve - 4 * kMiB;
      if (bytes <= 0) return;
      if (!memory::canAdmit(bytes, memory::Priority::Interactive)) continue;
      QVERIFY(!memory::canAdmit(bytes, memory::Priority::Background));
      verified = true;
    }
    QVERIFY(verified);
  }

  void attachmentStoreRoundTripsAndDeduplicates()
  {
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QByteArray previous = qgetenv("LAZYCODER_USER_DATA");
    qputenv("LAZYCODER_USER_DATA", temp.path().toUtf8());
    const auto restore = qScopeGuard([&previous] {
      if (previous.isEmpty()) qunsetenv("LAZYCODER_USER_DATA");
      else qputenv("LAZYCODER_USER_DATA", previous);
    });

    const QByteArray payload("attachment payload bytes 0123456789");
    const QString path = attachments::storeBytes(payload, QStringLiteral("Photo.PNG"),
                                                 QStringLiteral("image/png"));
    QVERIFY(!path.isEmpty());
    QVERIFY(QFileInfo::exists(path));
    QVERIFY(attachments::isStorePath(path));
    QCOMPARE(QFileInfo(path).suffix(), QStringLiteral("png"));
    const QString expectedHash = QString::fromLatin1(
        QCryptographicHash::hash(payload, QCryptographicHash::Sha256).toHex());
    QCOMPARE(QFileInfo(path).completeBaseName(), expectedHash);

    const QString again = attachments::storeBytes(payload, QStringLiteral("another.png"),
                                                  QStringLiteral("image/png"));
    QCOMPARE(again, path);

    const QString jpg = attachments::storeBytes(payload + "2", QStringLiteral("blob"),
                                                QStringLiteral("image/jpeg"));
    QVERIFY(!jpg.isEmpty());
    QCOMPARE(QFileInfo(jpg).suffix(), QStringLiteral("jpg"));

    QString error;
    const QByteArray loaded = attachments::loadBytes(path, 1024, &error);
    QCOMPARE(loaded, payload);
    QVERIFY(error.isEmpty());

    const QByteArray rejected = attachments::loadBytes(path, payload.size() - 1, &error);
    QVERIFY(rejected.isEmpty());
    QVERIFY(error.contains(QStringLiteral("too large")));

    const QByteArray missing = attachments::loadBytes(temp.path() + QStringLiteral("/missing.bin"),
                                                      1024, &error);
    QVERIFY(missing.isEmpty());
    QVERIFY(!error.isEmpty());

    QVERIFY(attachments::storeBytes(QByteArray(), QStringLiteral("empty.png")).isEmpty());
    QVERIFY(!attachments::isStorePath(QString()));
    QVERIFY(!attachments::isStorePath(temp.path() + QStringLiteral("/outside.png")));
    QVERIFY(attachments::directory().startsWith(temp.path()));
  }
};

QTEST_MAIN(TestMemory)
#include "test_memory.moc"
