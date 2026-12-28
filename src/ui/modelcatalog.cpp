#include "ui/modelcatalog.h"

#include "core/modelpresets.h"
#include "ui/composer.h"

#include <algorithm>

namespace lazycoder {

ModelCatalog::ModelCatalog()
{
  // The deepseek-v4.1-flash free model lists are shared with the terminal client; never duplicate
  // them here.
  data_.websiteModels.reserve(houseModels().size());
  for (const HouseModel &house : houseModels()) data_.websiteModels.append(house.displayName);
  data_.claudeModels = claudePresetModels();
}

ModelPickerData ModelCatalog::snapshot() const
{
  ModelPickerData d = data_;
  // Endpoint list = configured/recent models plus everything fetched from the
  // user's endpoint. The picker needs the merged list, not the raw parts.
  d.endpointModels = data_.recentModels;
  for (const QString &model : data_.endpointFetchedModels) {
    if (!model.isEmpty() && !d.endpointModels.contains(model)) d.endpointModels.append(model);
  }
  return d;
}

void ModelCatalog::setEngineState(const QString &engine, const QString &endpointModel,
                                 const QStringList &recentModels, const QString &claudeModel,
                                 const QString &opencodeModel, const QString &antigravityModel,
                                 bool hasClaudeKey, const QString &reasoningEffort)
{
  data_.engineId = engine.isEmpty() ? QStringLiteral("local") : engine;
  data_.endpointModel = endpointModel;
  data_.recentModels = recentModels;
  data_.claudeModel = claudeModel;
  data_.opencodeModel = opencodeModel;
  data_.antigravityModel = antigravityModel;
  data_.hasClaudeKey = hasClaudeKey;
  data_.reasoningEffort = reasoningEffort.isEmpty() ? QStringLiteral("auto") : reasoningEffort;
  notifyChanged();
}

void ModelCatalog::setDetectedModels(const QString &provider, const QStringList &models)
{
  data_.detectedModels.insert(provider, models);
  notifyChanged();
}

void ModelCatalog::setDetectedNote(const QString &provider, const QString &note)
{
  if (note.isEmpty())
    data_.detectedNotes.remove(provider);
  else
    data_.detectedNotes.insert(provider, note);
  notifyChanged();
}

void ModelCatalog::addEndpointModels(const QStringList &models)
{
  for (const QString &model : models) {
    if (!model.isEmpty() && !data_.endpointFetchedModels.contains(model))
      data_.endpointFetchedModels.append(model);
  }
  notifyChanged();
}

void ModelCatalog::setProviderEfforts(const QHash<QString, QStringList> &efforts)
{
  data_.providerEfforts = efforts;
  data_.effortsCatalogLoaded = true;
  notifyChanged();
}

void ModelCatalog::setEndpointEfforts(const QHash<QString, QStringList> &efforts)
{
  data_.endpointEfforts = efforts;
  data_.effortsCatalogLoaded = true;
  notifyChanged();
}

void ModelCatalog::setReasoningEffort(const QString &effort)
{
  data_.reasoningEffort = effort.isEmpty() ? QStringLiteral("auto") : effort;
  notifyChanged();
}

void ModelCatalog::setFavorites(const QStringList &favorites)
{
  if (data_.favorites == favorites) return;
  data_.favorites = favorites;
  notifyChanged();
}

void ModelCatalog::attach(ModelPicker *picker)
{
  if (picker && std::find(pickers_.begin(), pickers_.end(), picker) == pickers_.end())
    pickers_.push_back(picker);
}

void ModelCatalog::detach(ModelPicker *picker)
{
  pickers_.erase(std::remove(pickers_.begin(), pickers_.end(), picker), pickers_.end());
}

void ModelCatalog::notifyChanged()
{
  for (ModelPicker *picker : pickers_) picker->refresh();
}

} // namespace lazycoder