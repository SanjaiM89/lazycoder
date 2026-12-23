#pragma once
#include <QHash>
#include <QString>
#include <QStringList>

namespace lazycoder {

// Snapshot of everything the model picker needs, so another widget can host
// an independent instance of the same selector without touching chat state.
struct ModelPickerData {
  QString engineId = QStringLiteral("local");
  QString endpointModel;
  QStringList recentModels;
  QStringList endpointFetchedModels;
  QString claudeModel;
  QString opencodeModel;
  QString antigravityModel;
  QStringList websiteModels;
  QStringList claudeModels;
  QStringList endpointModels;
  bool hasClaudeKey = false;
  QHash<QString, QStringList> detectedModels;
  // Why a detected provider's list is empty (CLI missing, signed out, ...),
  // shown in place of a blank group. Empty when models are available.
  QHash<QString, QString> detectedNotes;
  QHash<QString, QStringList> providerEfforts;
  QHash<QString, QStringList> endpointEfforts;
  bool effortsCatalogLoaded = false;
  QString reasoningEffort = QStringLiteral("auto");
  QStringList favorites;
  // Optional current-row override (used by role pickers); when empty the
  // picker derives the current row from the engine/model fields.
  QString currentProvider;
  QString currentModel;
  QString currentEffort;
  // When true the caller owns the current row: even if provider/model are
  // empty (an unsaved/new role), the picker must not fall back to the chat
  // engine/model and must not highlight any row.
  bool currentOverride = false;
};

} // namespace lazycoder