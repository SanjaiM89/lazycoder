// Model catalog for the terminal client: the endpoint's /models list, the
// models.dev reasoning-effort catalog (the same source OpenCode reads) and
// locally detected OpenCode/Antigravity CLI models. The pure parsers mirror
// MainWindow/Composer in the GUI app so both front-ends agree on groups,
// efforts and context limits; ModelCatalog owns the async fetches + caches.
#pragma once

#include <QHash>
#include <QJsonObject>
#include <QObject>
#include <QSet>
#include <QStringList>

class QNetworkAccessManager;

namespace lazycoder {

struct HouseModel {
  QString displayName;
  QString upstreamId; // OpenCode engine id, e.g. opencode/muse-ember-1.1-free
};

QVector<HouseModel> houseModels();
QStringList claudePresetModels();
QString houseDisplayForModel(const QString &rawModel);
QString houseUpstreamForDisplay(const QString &displayName);

// Sentinel: the current selection is one of the unlimited house models.
bool isHouseModel(const QString &engine, const QString &engineModel);

QStringList effortValuesFromOptionsCli(const QJsonArray &reasoningOptions);
QStringList effortValuesFromModelObjectCli(const QJsonObject &model);
QHash<QString, QStringList> parseProviderEffortCatalogCli(const QJsonObject &catalog);
int contextLimitFromModelObject(const QJsonObject &model);

// Parse an OpenAI-style GET /models body (cap 80, mirrors the GUI fetcher).
void parseEndpointModelsCli(const QJsonObject &body, QStringList *models,
                            QHash<QString, QStringList> *efforts, QHash<QString, int> *limits);

// Parse `<exe> models` stdout for the picker (antigravity lines are
// tab-separated and may carry a "fetching..." progress line).
QStringList parseDetectedModelsCli(const QString &providerId, const QString &output);

// Reasoning levels available for an engine+model, endpoint catalog first.
// `engine` is a LazyCoder agentEngine value (local|claude|opencode|
// antigravity) or "website" for a house model picked by display name.
QStringList cliEffortsFor(const QString &engine, const QString &model,
                          const QHash<QString, QStringList> &providerEfforts,
                          const QHash<QString, QStringList> &endpointEfforts);

class ModelCatalog : public QObject {
  Q_OBJECT
public:
  explicit ModelCatalog(QObject *parent = nullptr);
  ~ModelCatalog() override;

  void loadLimitsCache();
  void saveLimitsCache() const;

  // Kick off (once per TTL) the three catalog sources. Safe to call often.
  void refresh(const QString &baseUrl, const QString &apiKey,
               const QString &opencodePath, const QString &antigravityPath);
  // Force the executable-detection pass (picker open).
  void refreshDetected(const QString &opencodePath, const QString &antigravityPath);

  const QStringList &endpointModels() const { return endpointModels_; }
  const QHash<QString, QStringList> &endpointEfforts() const { return endpointEfforts_; }
  const QHash<QString, QStringList> &providerEfforts() const { return providerEfforts_; }
  const QHash<QString, int> &limits() const { return limits_; }
  QStringList detectedModels(const QString &providerId) const
  {
    return detected_.value(providerId);
  }
  int contextLimitFor(const QString &model) const { return limits_.value(model, 0); }
  bool effortsLoaded() const { return effortsLoaded_; }
  QString lastError() const { return lastError_; }

signals:
  void catalogChanged();

private:
  void fetchEndpoint(const QString &baseUrl, const QString &apiKey);
  void fetchProviderEfforts();
  void fetchDetectedCli(const QString &providerId, const QString &executable, int timeoutMs,
                        qint64 ttlMs);

  QNetworkAccessManager *nam_ = nullptr;
  QStringList endpointModels_;
  QHash<QString, QStringList> endpointEfforts_;
  QHash<QString, QStringList> providerEfforts_;
  QHash<QString, int> limits_;
  QHash<QString, QStringList> detected_;
  QHash<QString, qint64> detectedAtMs_;
  QSet<QString> inFlightCli_;
  qint64 endpointFetchedMs_ = 0;
  bool effortsFetchStarted_ = false;
  bool effortsLoaded_ = false;
  QString lastError_;
};

} // namespace lazycoder
