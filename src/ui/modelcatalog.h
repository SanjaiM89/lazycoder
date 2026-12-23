#pragma once
#include <QHash>
#include <QString>
#include <QStringList>
#include <vector>

#include "ui/modelpickerdata.h"

namespace lazycoder {

class ModelPicker;

// One owner of the model data behind every picker. The MainWindow creates it,
// pushes settings/detected/endpoint/effort updates into it, and both the chat
// composer and Team Mode role fields read snapshots from it. Pickers attach to
// receive live updates while their popover is open.
class ModelCatalog {
public:
  ModelCatalog();

  ModelPickerData snapshot() const;

  void setEngineState(const QString &engine, const QString &endpointModel,
                      const QStringList &recentModels, const QString &claudeModel,
                      const QString &opencodeModel, const QString &antigravityModel,
                      bool hasClaudeKey, const QString &reasoningEffort);
  void setDetectedModels(const QString &provider, const QStringList &models);
  void setDetectedNote(const QString &provider, const QString &note);
  void addEndpointModels(const QStringList &models);
  void setProviderEfforts(const QHash<QString, QStringList> &efforts);
  void setEndpointEfforts(const QHash<QString, QStringList> &efforts);
  void setReasoningEffort(const QString &effort);
  void setFavorites(const QStringList &favorites);

  void attach(ModelPicker *picker);
  void detach(ModelPicker *picker);
  void notifyChanged();

private:
  ModelPickerData data_;
  std::vector<ModelPicker *> pickers_;
};

} // namespace lazycoder