#pragma once
#include <QString>
#include <QStringList>
#include <QVector>

namespace lazycoder {

struct HouseModel {
  QString displayName;
  QString upstreamId;
};

QString defaultLazyCodeBaseUrl();
QString defaultLazyCodeModel();
// Resolves the LazyCode API key from runtime env vars or optional build-time
// secret (LAZYCODER_API_KEY). Never hardcoded in source control.
QString defaultLazyCodeApiKey();

QVector<HouseModel> houseModels();
QString houseGroupLabel();
QStringList claudePresetModels();
QString houseDisplayForModel(const QString &rawModel);
QString houseUpstreamForDisplay(const QString &displayName);
bool isHouseModel(const QString &engine, const QString &engineModel);

} // namespace lazycoder
