#pragma once
#include <QString>
#include <QStringList>
#include <QVector>

namespace lazycoder {

struct HouseModel {
  QString displayName;
  QString upstreamId; // OpenCode engine id, e.g. opencode/muse-ember-1.1-free
};

QVector<HouseModel> houseModels();
QString houseGroupLabel(); // user-facing label: the models are deepseek-v4.1-flash free models
QStringList claudePresetModels();
QString houseDisplayForModel(const QString &rawModel);
QString houseUpstreamForDisplay(const QString &displayName);
bool isHouseModel(const QString &engine, const QString &engineModel);

} // namespace lazycoder