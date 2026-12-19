#include "core/update.h"
#include "platform/updater.h"
#include "platform/updater.h"

#include <QDateTime>
#include <QFile>
#include <QJsonArray>
#include <QTemporaryDir>
#include <QtTest>

using namespace lazycoder;

class TestUpdate : public QObject {
  Q_OBJECT
private slots:
  void parsesVersions()
  {
    const Version version = parseVersion(QStringLiteral("v0.7.1"));
    QVERIFY(version.valid);
    QCOMPARE(version.major, 0);
    QCOMPARE(version.minor, 7);
    QCOMPARE(version.patch, 1);
    QVERIFY(!parseVersion(QStringLiteral("not a version")).valid);
  }

  void comparesVersions()
  {
    QCOMPARE(compareVersions(QStringLiteral("0.7.0"), QStringLiteral("0.6.3")), 1);
    QCOMPARE(compareVersions(QStringLiteral("0.6.3"), QStringLiteral("0.7.0")), -1);
    QCOMPARE(compareVersions(QStringLiteral("1.0.0"), QStringLiteral("1.0.0")), 0);
    // A prerelease sorts before its release.
    QCOMPARE(compareVersions(QStringLiteral("1.0.0-beta"), QStringLiteral("1.0.0")), -1);
    QCOMPARE(compareVersions(QStringLiteral("1.0.0"), QStringLiteral("1.0.0-beta")), 1);
    // Unknown versions compare equal, never "newer".
    QCOMPARE(compareVersions(QStringLiteral("garbage"), QStringLiteral("1.0.0")), 0);
  }

  void selectsTheDebForLinuxAmd64()
  {
    const QJsonObject manifest{
        {QStringLiteral("version"), QStringLiteral("0.8.0")},
        {QStringLiteral("platforms"),
         QJsonObject{{QStringLiteral("linux"),
                      QJsonArray{
                          QJsonObject{{QStringLiteral("format"), QStringLiteral("appimage")},
                                      {QStringLiteral("url"), QStringLiteral("https://x/app")}},
                          QJsonObject{{QStringLiteral("format"), QStringLiteral("deb")},
                                      {QStringLiteral("arch"), QStringLiteral("amd64")},
                                      {QStringLiteral("url"), QStringLiteral("https://x/deb")}},
                          QJsonObject{{QStringLiteral("format"), QStringLiteral("rpm")},
                                      {QStringLiteral("url"), QStringLiteral("https://x/rpm")}},
                      }}}}};
    const UpdateManifest parsed = UpdateManifest::fromJson(manifest);
    const UpdateFile file = selectUpdateFile(parsed, QStringLiteral("linux"), QStringLiteral("x64"));
    QCOMPARE(file.format, QStringLiteral("deb"));
    QCOMPARE(file.url, QStringLiteral("https://x/deb"));
  }

  // An AppImage install must update the image it actually runs, not the deb.
  void prefersTheAppImageForAppImageInstalls()
  {
    const QJsonObject manifest{
        {QStringLiteral("version"), QStringLiteral("0.8.0")},
        {QStringLiteral("platforms"),
         QJsonObject{{QStringLiteral("linux"),
                      QJsonArray{
                          QJsonObject{{QStringLiteral("format"), QStringLiteral("deb")},
                                      {QStringLiteral("arch"), QStringLiteral("amd64")},
                                      {QStringLiteral("url"), QStringLiteral("https://x/deb")}},
                          QJsonObject{{QStringLiteral("format"), QStringLiteral("appimage")},
                                      {QStringLiteral("arch"), QStringLiteral("amd64")},
                                      {QStringLiteral("url"), QStringLiteral("https://x/app")}},
                      }}}}};
    const UpdateManifest parsed = UpdateManifest::fromJson(manifest);
    QCOMPARE(selectUpdateFile(parsed, QStringLiteral("linux"), QStringLiteral("x64"),
                              QStringLiteral("appimage"))
                 .url,
             QStringLiteral("https://x/app"));
    // Default order still prefers the deb.
    QCOMPARE(selectUpdateFile(parsed, QStringLiteral("linux"), QStringLiteral("x64")).url,
             QStringLiteral("https://x/deb"));
  }

  void replacesTheRunningAppImage()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString target = dir.path() + QStringLiteral("/lazycoder_0.10.7_amd64.AppImage");
    {
      QFile old(target);
      QVERIFY(old.open(QIODevice::WriteOnly));
      old.write("old-image");
    }
    QVERIFY(QFile::setPermissions(target, QFileDevice::ReadOwner | QFileDevice::WriteOwner
                                           | QFileDevice::ExeOwner));
    const QString package = dir.path() + QStringLiteral("/lazycoder_0.10.8_amd64.AppImage");
    {
      QFile fresh(package);
      QVERIFY(fresh.open(QIODevice::WriteOnly));
      fresh.write("new-image");
    }
    qputenv("APPIMAGE", target.toUtf8());
    QCOMPARE(Updater::preferredUpdateFormat(), QStringLiteral("appimage"));

    Updater updater;
    QSignalSpy installed(&updater, &Updater::installed);
    QSignalSpy failed(&updater, &Updater::installFailed);
    updater.install(package);
    qunsetenv("APPIMAGE");

    QCOMPARE(failed.size(), 0);
    QCOMPARE(installed.size(), 1);
    QFile check(target);
    QVERIFY(check.open(QIODevice::ReadOnly));
    QCOMPARE(check.readAll(), QByteArray("new-image"));
    QVERIFY(QFileInfo(target).permissions() & QFileDevice::ExeOwner);
  }

  void skipsFilesWithoutUrl()
  {
    const UpdateManifest manifest = UpdateManifest::fromJson(QJsonObject{
        {QStringLiteral("version"), QStringLiteral("0.8.0")},
        {QStringLiteral("platforms"),
         QJsonObject{{QStringLiteral("linux"),
                      QJsonArray{QJsonObject{{QStringLiteral("format"), QStringLiteral("deb")}}}}}}});
    QVERIFY(!selectUpdateFile(manifest, QStringLiteral("linux"), QStringLiteral("amd64")).usable());
  }

  void policyForcesCriticalAndUnsupported()
  {
    UpdateManifest manifest;
    manifest.version = QStringLiteral("0.8.0");
    manifest.severity = QStringLiteral("critical");
    UpdateDecision decision = updatePolicy(manifest, QStringLiteral("0.7.0"));
    QVERIFY(decision.available);
    QVERIFY(decision.forced);
    QCOMPARE(decision.reason, QStringLiteral("critical"));

    manifest.severity = QStringLiteral("normal");
    manifest.minSupportedVersion = QStringLiteral("0.7.5");
    decision = updatePolicy(manifest, QStringLiteral("0.7.0"));
    QVERIFY(decision.forced);
    QCOMPARE(decision.reason, QStringLiteral("unsupported"));

    manifest.minSupportedVersion.clear();
    decision = updatePolicy(manifest, QStringLiteral("0.7.0"));
    QVERIFY(decision.available);
    QVERIFY(!decision.forced);
    QCOMPARE(decision.reason, QStringLiteral("update"));
  }

  void policyPostponesNormalUpdates()
  {
    UpdateManifest manifest;
    manifest.version = QStringLiteral("0.8.0");
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    UpdateDecision decision = updatePolicy(manifest, QStringLiteral("0.7.0"), -1, now + kUpdatePostponeMs, now);
    QVERIFY(decision.postponed);
    // After a week an ignored update is forced.
    const qint64 firstSeen = now - kUpdateForceAfterMs - 1;
    decision = updatePolicy(manifest, QStringLiteral("0.7.0"), firstSeen, -1, now);
    QVERIFY(decision.forced);
    QCOMPARE(decision.reason, QStringLiteral("ignored-too-long"));
  }


  void metaPersistsAcrossInstances()
  {
    // update-state.json: first-seen timestamps and postponement survive a
    // restart (Electron updater.js meta file).
    Updater first;
    const qint64 seen = first.firstSeenFor(QStringLiteral("9.9.9"));
    QVERIFY(seen > 0);
    QCOMPARE(first.firstSeenFor(QStringLiteral("9.9.9")), seen);

    Updater second;
    QCOMPARE(second.firstSeenFor(QStringLiteral("9.9.9")), seen);
    const qint64 before = QDateTime::currentMSecsSinceEpoch();
    second.postpone();
    QVERIFY(second.postponedUntil() >= before + kUpdatePostponeMs - 5000);
    QVERIFY(second.postponedUntil() <= before + kUpdatePostponeMs + 5000);

    Updater third;
    QCOMPARE(third.postponedUntil(), second.postponedUntil());
    QCOMPARE(third.firstSeenFor(QStringLiteral("9.9.9")), seen);
  }

  void manifestParsesTokenUrlAndProtectedFlag()
  {
    const UpdateManifest manifest = UpdateManifest::fromJson(
        QJsonObject{{QStringLiteral("version"), QStringLiteral("0.8.0")},
                    {QStringLiteral("tokenUrl"), QStringLiteral("https://host.example/api/token")},
                    {QStringLiteral("platforms"),
                     QJsonObject{{QStringLiteral("linux"),
                                  QJsonArray{QJsonObject{{QStringLiteral("format"), QStringLiteral("deb")},
                                                         {QStringLiteral("url"), QStringLiteral("https://host.example/app.deb")},
                                                         {QStringLiteral("protected"), true}}}}}}});
    QCOMPARE(manifest.tokenUrl, QStringLiteral("https://host.example/api/token"));
    const UpdateFile file = selectUpdateFile(manifest, QStringLiteral("linux"), QStringLiteral("x86_64"));
    QVERIFY(file.usable());
    QVERIFY(file.protectedDownload);
  }

  void policyHasNothingForCurrentOrOlderManifests()
  {
    UpdateManifest manifest;
    manifest.version = QStringLiteral("0.7.0");
    QVERIFY(!updatePolicy(manifest, QStringLiteral("0.7.0")).available);
    manifest.version = QStringLiteral("0.6.0");
    QVERIFY(!updatePolicy(manifest, QStringLiteral("0.7.0")).available);
    manifest.version = QStringLiteral("garbage");
    QVERIFY(!updatePolicy(manifest, QStringLiteral("0.7.0")).available);
  }
};

QTEST_MAIN(TestUpdate)
#include "test_update.moc"
