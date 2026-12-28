#include "core/modelpresets.h"

namespace lazycoder {

QVector<HouseModel> houseModels()
{
  return {{QStringLiteral("Muse Ember 1.1"), QStringLiteral("opencode/muse-ember-1.1-free")},
          {QStringLiteral("SubQ Savant 1.4"), QStringLiteral("opencode/subq-savant-1.4-free")}};
}

QString houseGroupLabel()
{
  return QStringLiteral("deepseek-v4.1-flash Free Models");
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
  return engine == QStringLiteral("opencode") && !houseDisplayForModel(engineModel).isEmpty();
}

} // namespace lazycoder