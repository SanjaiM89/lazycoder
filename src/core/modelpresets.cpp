#include "core/modelpresets.h"

namespace lazycoder {

QString defaultFlyRouterBaseUrl()
{
  return QStringLiteral("https://api.flyrouter.ai/v1");
}

QString defaultFlyRouterModel()
{
  return QStringLiteral("deepseek-v4.1-flash-1214-free");
}

QString defaultFlyRouterApiKey()
{
  const QString env = qEnvironmentVariable("FLYROUTER_API_KEY").trimmed();
  if (!env.isEmpty()) return env;
  const QString alt = qEnvironmentVariable("LAZYCODER_FLYROUTER_API_KEY").trimmed();
  if (!alt.isEmpty()) return alt;
#ifdef LAZYCODER_FLYROUTER_API_KEY
  const QString baked = QStringLiteral(LAZYCODER_FLYROUTER_API_KEY).trimmed();
  if (!baked.isEmpty()) return baked;
#endif
  return {};
}

QVector<HouseModel> houseModels()
{
  return {{defaultFlyRouterModel(), defaultFlyRouterModel()}};
}

QString houseGroupLabel()
{
  return QStringLiteral("FlyRouter Free (Unlimited)");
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
      || engine == QStringLiteral("flyrouter");
}

} // namespace lazycoder
