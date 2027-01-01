#include "core/modelpresets.h"

#include <QByteArray>
#include <QDateTime>
#include <QJsonDocument>
#include <QJsonObject>
#include <QScopeGuard>
#include <QtTest>

using namespace lazycoder;

namespace {

QString base64Url(const QByteArray &bytes)
{
  return QString::fromLatin1(
      bytes.toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals));
}

QString jwtWithExpiry(qint64 exp)
{
  const QString header = base64Url(QByteArrayLiteral("{\"alg\":\"RS256\",\"kid\":\"test-key-id\"}"));
  const QJsonObject claims{{QStringLiteral("sub"), QStringLiteral("test-user")},
                           {QStringLiteral("exp"), double(exp)}};
  const QString payload = base64Url(QJsonDocument(claims).toJson(QJsonDocument::Compact));
  const QString signature = base64Url(QByteArray(48, 's'));
  return header + QLatin1Char('.') + payload + QLatin1Char('.') + signature;
}

} // namespace

class TestModelPresets : public QObject {
  Q_OBJECT
private slots:
  void gatewayUrlDetection()
  {
    QVERIFY(isLazyCodeGatewayBaseUrl(QStringLiteral("https://chat.lazyconverter.space/v1")));
    QVERIFY(isLazyCodeGatewayBaseUrl(QStringLiteral("http://127.0.0.1:8787/v1")));
    QVERIFY(!isLazyCodeGatewayBaseUrl(QStringLiteral("https://api.openai.com/v1")));
  }

  void customEndpointKeepsManualKey()
  {
    const QString fresh = jwtWithExpiry(QDateTime::currentSecsSinceEpoch() + 3600);
    QCOMPARE(resolveEndpointApiKey(QStringLiteral("https://api.example.com/v1"),
                                   QStringLiteral("manual-key"), fresh),
             QStringLiteral("manual-key"));
  }

  void freshWebsiteTokenWinsOverManualKey()
  {
    const QString fresh = jwtWithExpiry(QDateTime::currentSecsSinceEpoch() + 3600);
    QCOMPARE(resolveEndpointApiKey(QStringLiteral("https://chat.lazyconverter.space/v1"),
                                   QStringLiteral("ms_stale_key"), fresh),
             fresh);
  }

  void expiredWebsiteTokenFallsBackToPortalKey()
  {
    const QString expired = jwtWithExpiry(QDateTime::currentSecsSinceEpoch() - 3600);
    QCOMPARE(resolveEndpointApiKey(QStringLiteral("https://chat.lazyconverter.space/v1"),
                                   QStringLiteral("lc-desktop-key"), expired),
             QStringLiteral("lc-desktop-key"));
  }

  void expiredWebsiteTokenFallsBackToDefaultKey()
  {
    const QByteArray previous = qgetenv("LAZYCODE_API_KEY");
    const auto restore = qScopeGuard([&previous] {
      if (previous.isEmpty()) qunsetenv("LAZYCODE_API_KEY");
      else qputenv("LAZYCODE_API_KEY", previous);
    });
    qputenv("LAZYCODE_API_KEY", QByteArrayLiteral("lc-env-default"));
    const QString expired = jwtWithExpiry(QDateTime::currentSecsSinceEpoch() - 3600);
    QCOMPARE(resolveEndpointApiKey(QStringLiteral("https://chat.lazyconverter.space/v1"),
                                   QStringLiteral("ms_stale_key"), expired),
             QStringLiteral("lc-env-default"));
  }

  void expiredWebsiteTokenSurfacedWithoutFallback()
  {
    const QByteArray previous = qgetenv("LAZYCODE_API_KEY");
    const QByteArray previousAlt = qgetenv("LAZYCODER_API_KEY");
    const auto restore = qScopeGuard([&] {
      if (previous.isEmpty()) qunsetenv("LAZYCODE_API_KEY");
      else qputenv("LAZYCODE_API_KEY", previous);
      if (previousAlt.isEmpty()) qunsetenv("LAZYCODER_API_KEY");
      else qputenv("LAZYCODER_API_KEY", previousAlt);
    });
    qunsetenv("LAZYCODE_API_KEY");
    qunsetenv("LAZYCODER_API_KEY");
    const QString expired = jwtWithExpiry(QDateTime::currentSecsSinceEpoch() - 3600);
    QCOMPARE(resolveEndpointApiKey(QStringLiteral("https://chat.lazyconverter.space/v1"),
                                   QStringLiteral("ms_stale_key"), expired),
             expired);
    QVERIFY(!isUsableWebsiteToken(expired));
    QVERIFY(isUsableWebsiteToken(jwtWithExpiry(QDateTime::currentSecsSinceEpoch() + 3600)));
  }
};

QTEST_MAIN(TestModelPresets)
#include "test_modelpresets.moc"
