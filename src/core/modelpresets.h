#pragma once
#include <QString>
#include <QStringList>
#include <QVector>

namespace lazycoder {

struct HouseModel {
  QString displayName;
  QString upstreamId;
};

QString defaultFlyRouterBaseUrl();
QString defaultFlyRouterModel();
// Resolves the FlyRouter API key from runtime env vars or optional build-time
// secret (LAZYCODER_FLYROUTER_API_KEY). Never hardcoded in source control.
QString defaultFlyRouterApiKey();

QVector<HouseModel> houseModels();
QString houseGroupLabel();
QStringList claudePresetModels();
QString houseDisplayForModel(const QString &rawModel);
QString houseUpstreamForDisplay(const QString &displayName);
bool isHouseModel(const QString &engine, const QString &engineModel);

} // namespace lazycoder
