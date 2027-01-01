#include "core/modelpresets.h"

#include <QByteArray>
#include <QDateTime>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>

namespace lazycoder {

namespace {
constexpr qint64 kTokenExpirySkewSecs = 30;

bool jwtLooksUsable(const QString &token)
{
  const QString trimmed = token.trimmed();
  const QStringList parts = trimmed.split(QLatin1Char('.'));
  if (parts.size() != 3 || parts[0].size() <= 10 || parts[1].size() <= 10
      || parts[2].size() <= 10)
    return false;
  QString encoded = parts.at(1);
  while (encoded.size() % 4 != 0) encoded += QLatin1Char('=');
  const QByteArray payload =
      QByteArray::fromBase64Encoding(encoded.toLatin1(), QByteArray::Base64UrlEncoding).decoded;
  if (payload.isEmpty()) return false;
  const QJsonObject claims = QJsonDocument::fromJson(payload).object();
  const QJsonValue exp = claims.value(QStringLiteral("exp"));
  if (!exp.isDouble()) return false;
  return qint64(exp.toDouble()) > QDateTime::currentSecsSinceEpoch() + kTokenExpirySkewSecs;
}
} // namespace

QString defaultLazyCodeBaseUrl()
{
  return QStringLiteral("https://chat.lazyconverter.space/v1");
}

QString defaultLazyCodeModel()
{
  return QStringLiteral("deepseek-v4.1-flash-1214-free");
}

QString defaultLazyCodeApiKey()
{
  const QString env = qEnvironmentVariable("LAZYCODE_API_KEY").trimmed();
  if (!env.isEmpty()) return env;
  const QString alt = qEnvironmentVariable("LAZYCODER_API_KEY").trimmed();
  if (!alt.isEmpty()) return alt;
#ifdef LAZYCODER_API_KEY
  const QString baked = QStringLiteral(LAZYCODER_API_KEY).trimmed();
  if (!baked.isEmpty()) return baked;
#endif
  return {};
}

bool isLazyCodeGatewayBaseUrl(const QString &baseUrl)
{
  return baseUrl.contains(QStringLiteral("chat.lazyconverter.space"))
      || baseUrl.contains(QStringLiteral("127.0.0.1:8787"));
}

bool isUsableWebsiteToken(const QString &token) { return jwtLooksUsable(token); }

QString resolveEndpointApiKey(const QString &baseUrl, const QString &manualApiKey,
                              const QString &websiteToken)
{
  const QString manual = manualApiKey.trimmed();
  if (!isLazyCodeGatewayBaseUrl(baseUrl)) return manual;

  const QString website = websiteToken.trimmed();
  if (!website.isEmpty() && jwtLooksUsable(website)) return website;
  if (manual.startsWith(QStringLiteral("lc-")) || jwtLooksUsable(manual)) return manual;

  const QString baked = defaultLazyCodeApiKey();
  if (!baked.isEmpty()) return baked;
  if (!website.isEmpty()) return website;
  return manual;
}

QVector<HouseModel> houseModels()
{
  return {{defaultLazyCodeModel(), defaultLazyCodeModel()}};
}

QString houseGroupLabel()
{
  return QStringLiteral("LazyCode Free (Unlimited)");
}

QStringList claudePresetModels()
{
  return {QStringLiteral("claude-sonnet-4-5"), QStringLiteral("claude-opus-4-5"),
          QStringLiteral("claude-haiku-4-5")};
}

QString houseDisplayForModel(const QString &rawModel)
{
  for (const HouseModel &house : houseModels()) {
    if (rawModel == house.upstreamId) return house.displayName;
    const QString bare = house.upstreamId.section(QLatin1Char('/'), -1);
    if (rawModel == bare) return house.displayName;
  }
  return {};
}

QString houseUpstreamForDisplay(const QString &displayName)
{
  for (const HouseModel &house : houseModels()) {
    if (displayName == house.displayName) return house.upstreamId;
  }
  return {};
}

bool isHouseModel(const QString &engine, const QString &engineModel)
{
  if (houseDisplayForModel(engineModel).isEmpty()) return false;
  return engine == QStringLiteral("local") || engine == QStringLiteral("website")
      || engine == QStringLiteral("lazycode");
}

} // namespace lazycoder
