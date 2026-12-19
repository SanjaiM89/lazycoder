#include "catalog.h"

#include "agent/externalagent.h"
#include "agent/context.h"
#include "core/paths.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPointer>
#include <QProcess>
#include <QRegularExpression>
#include <QSaveFile>
#include <QTimer>

namespace lazycoder {
namespace {

qint64 nowMs()
{
  return QDateTime::currentMSecsSinceEpoch();
}

QStringList effortValuesFromOptions(const QJsonArray &reasoningOptions)
{
  for (const QJsonValue &optionValue : reasoningOptions) {
    const QJsonObject option = optionValue.toObject();
    if (option.value(QStringLiteral("type")).toString() != QStringLiteral("effort")) continue;
    QStringList values;
    for (const QJsonValue &value : option.value(QStringLiteral("values")).toArray()) {
      const QString id = value.toString();
      if (!id.isEmpty() && id != QStringLiteral("auto") && !values.contains(id)) values.append(id);
    }
    return values;
  }
  return {};
}

bool writeJsonFile(const QString &path, const QJsonObject &root)
{
  QSaveFile out(path);
  if (!out.open(QIODevice::WriteOnly)) return false;
  const QByteArray bytes = QJsonDocument(root).toJson(QJsonDocument::Indented);
  return out.write(bytes) == bytes.size() && out.commit();
}

} // namespace

QVector<HouseModel> houseModels()
{
  return {{QStringLiteral("Muse Ember 1.1"), QStringLiteral("opencode/muse-ember-1.1-free")},
          {QStringLiteral("SubQ Savant 1.4"), QStringLiteral("opencode/subq-savant-1.4-free")}};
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

QStringList effortValuesFromOptionsCli(const QJsonArray &reasoningOptions)
{
  return effortValuesFromOptions(reasoningOptions);
}

QStringList effortValuesFromModelObjectCli(const QJsonObject &model)
{
  QStringList values = effortValuesFromOptions(model.value(QStringLiteral("reasoning_options")).toArray());
  if (!values.isEmpty()) return values;
  for (const char *key : {"reasoning_efforts", "effort_levels", "thinking_levels", "efforts"}) {
    for (const QJsonValue &value : model.value(QLatin1String(key)).toArray()) {
      const QString id = value.toString();
      if (!id.isEmpty() && id != QStringLiteral("auto") && !values.contains(id)) values.append(id);
    }
    if (!values.isEmpty()) return values;
  }
  const QJsonObject variants = model.value(QStringLiteral("variants")).toObject();
  for (auto it = variants.constBegin(); it != variants.constEnd(); ++it) {
    if (!it.key().isEmpty() && it.key() != QStringLiteral("auto") && !values.contains(it.key())) {
      values.append(it.key());
    }
  }
  return values;
}

QHash<QString, QStringList> parseProviderEffortCatalogCli(const QJsonObject &catalog)
{
  QHash<QString, QStringList> result;
  QStringList providers = {QStringLiteral("opencode"), QStringLiteral("openai"),
                           QStringLiteral("anthropic"), QStringLiteral("google"),
                           QStringLiteral("xai"), QStringLiteral("mistral"),
                           QStringLiteral("deepseek"), QStringLiteral("qwen")};
  for (auto it = catalog.constBegin(); it != catalog.constEnd(); ++it) {
    if (!providers.contains(it.key())) providers.append(it.key());
  }
  for (const QString &provider : providers) {
    const QJsonObject models = catalog.value(provider).toObject().value(QStringLiteral("models")).toObject();
    for (auto it = models.constBegin(); it != models.constEnd(); ++it) {
      const QStringList values =
          effortValuesFromOptions(it.value().toObject().value(QStringLiteral("reasoning_options")).toArray());
      if (values.isEmpty()) continue;
      result.insert(provider + QLatin1Char('/') + it.key(), values);
      if (!result.contains(it.key())) result.insert(it.key(), values);
    }
  }
  return result;
}

int contextLimitFromModelObject(const QJsonObject &model)
{
  const auto limitOf = [](const QJsonValue &v) {
    return int(qBound(0.0, v.toDouble(), 1e8));
  };
  int limit = limitOf(model.value(QStringLiteral("limit")).toObject().value(QStringLiteral("context")));
  if (!limit) limit = limitOf(model.value(QStringLiteral("context_length")));
  if (!limit) limit = limitOf(model.value(QStringLiteral("max_model_len")));
  if (!limit) limit = limitOf(model.value(QStringLiteral("maxModelLen")));
  return limit;
}

void parseEndpointModelsCli(const QJsonObject &body, QStringList *models,
                            QHash<QString, QStringList> *efforts, QHash<QString, int> *limits)
{
  if (models) models->clear();
  for (const QJsonValue &value : body.value(QStringLiteral("data")).toArray()) {
    const QJsonObject object = value.toObject();
    const QString id = object.value(QStringLiteral("id")).toString();
    if (id.isEmpty()) continue;
    if (models) models->append(id);
    if (efforts) {
      if (const QStringList levels = effortValuesFromModelObjectCli(object); !levels.isEmpty()) {
        efforts->insert(id, levels);
      }
    }
    if (limits) {
      if (const int limit = contextLimitFromModelObject(object); limit > 0) limits->insert(id, limit);
    }
    if (models && models->size() >= 80) break;
  }
}

QStringList parseDetectedModelsCli(const QString &providerId, const QString &output)
{
  QStringList models;
  for (const QString &rawLine : output.split(QLatin1Char('\n'))) {
    const QString line = rawLine.trimmed();
    if (line.isEmpty()) continue;
    if (providerId == QStringLiteral("antigravity")) {
      if (!line.contains(QLatin1Char('\t'))) continue;
      if (QRegularExpression(QStringLiteral("^fetching"), QRegularExpression::CaseInsensitiveOption)
              .match(line)
              .hasMatch()) {
        continue;
      }
      const QString name = line.split(QLatin1Char('\t')).first().trimmed();
      if (!name.isEmpty()) models.append(name);
    } else {
      models.append(line);
    }
    if (models.size() >= 80) break;
  }
  return models;
}

QStringList cliEffortsFor(const QString &engine, const QString &model,
                          const QHash<QString, QStringList> &providerEfforts,
                          const QHash<QString, QStringList> &endpointEfforts)
{
  if (engine == QStringLiteral("local") && endpointEfforts.contains(model)) {
    return endpointEfforts.value(model);
  }
  QString lookupModel = model;
  if (engine == QStringLiteral("website")) {
    const QString upstream = houseUpstreamForDisplay(model);
    if (!upstream.isEmpty()) lookupModel = upstream;
  }
  if (providerEfforts.contains(lookupModel)) return providerEfforts.value(lookupModel);
  if (providerEfforts.contains(model)) return providerEfforts.value(model);
  const QString qualified = engine + QLatin1Char('/') + lookupModel;
  if (providerEfforts.contains(qualified)) return providerEfforts.value(qualified);
  const QString tail = lookupModel.section(QLatin1Char('/'), -1);
  if (providerEfforts.contains(tail)) return providerEfforts.value(tail);
  if (endpointEfforts.contains(lookupModel)) return endpointEfforts.value(lookupModel);
  if (endpointEfforts.contains(tail)) return endpointEfforts.value(tail);
  if (endpointEfforts.contains(model)) return endpointEfforts.value(model);
  return {};
}

// ------------------------------------------------------------------ catalog

ModelCatalog::ModelCatalog(QObject *parent) : QObject(parent)
{
  nam_ = new QNetworkAccessManager(this);
}

void ModelCatalog::loadLimitsCache()
{
  QFile file(paths::userDataDir() + QStringLiteral("/model-limits.json"));
  if (!file.open(QIODevice::ReadOnly)) return;
  const QJsonObject limits =
      QJsonDocument::fromJson(file.readAll()).object().value(QStringLiteral("limits")).toObject();
  for (auto it = limits.constBegin(); it != limits.constEnd(); ++it) {
    const int value = int(it.value().toDouble());
    if (value > 0) limits_.insert(it.key(), value);
  }
}

void ModelCatalog::saveLimitsCache() const
{
  if (limits_.isEmpty()) return;
  QJsonObject limits;
  for (auto it = limits_.constBegin(); it != limits_.constEnd(); ++it) limits[it.key()] = double(it.value());
  writeJsonFile(paths::userDataDir() + QStringLiteral("/model-limits.json"),
                QJsonObject{{QStringLiteral("limits"), limits}});
}

void ModelCatalog::refresh(const QString &baseUrl, const QString &apiKey,
                           const QString &opencodePath, const QString &antigravityPath)
{
  fetchProviderEfforts();
  fetchEndpoint(baseUrl, apiKey);
  refreshDetected(opencodePath, antigravityPath);
}

void ModelCatalog::refreshDetected(const QString &opencodePath, const QString &antigravityPath)
{
  const QString opencodeExe = ExternalAgent::resolveExecutable(ExternalAgent::OpenCode, opencodePath);
  if (!opencodeExe.isEmpty()) fetchDetectedCli(QStringLiteral("opencode"), opencodeExe, 15000, 60000);
  const QString agyExe =
      ExternalAgent::resolveExecutable(ExternalAgent::Antigravity, antigravityPath);
  if (!agyExe.isEmpty()) fetchDetectedCli(QStringLiteral("antigravity"), agyExe, 30000, 600000);
}

void ModelCatalog::fetchEndpoint(const QString &baseUrl, const QString &apiKey)
{
  if (nowMs() - endpointFetchedMs_ < 60000) return;
  endpointFetchedMs_ = nowMs();
  QString base = baseUrl;
  while (base.endsWith(QLatin1Char('/'))) base.chop(1);
  if (base.isEmpty()) return;
  QNetworkRequest request{QUrl(base + QStringLiteral("/models"))};
  if (!apiKey.isEmpty()) {
    request.setRawHeader(QStringLiteral("Authorization").toLatin1(),
                         (QStringLiteral("Bearer ") + apiKey).toLatin1());
  }
  request.setTransferTimeout(15000);
  QNetworkReply *reply = nam_->get(request);
  const QPointer<ModelCatalog> alive(this);
  connect(reply, &QNetworkReply::finished, this, [alive, reply] {
    reply->deleteLater();
    if (!alive) return;
    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    if (reply->error() != QNetworkReply::NoError) {
      alive->lastError_ = QStringLiteral("Could not reach endpoint: ") + reply->errorString();
      return;
    }
    if (status == 401 || status == 403) {
      alive->lastError_ = QStringLiteral("Authentication failed (%1)").arg(status);
      return;
    }
    if (status >= 400 && status != 404) {
      alive->lastError_ = QStringLiteral("Endpoint returned HTTP %1").arg(status);
      return;
    }
    if (status == 404) return; // reachable, /models not exposed
    const QJsonObject body = QJsonDocument::fromJson(reply->readAll()).object();
    parseEndpointModelsCli(body, &alive->endpointModels_, &alive->endpointEfforts_, &alive->limits_);
    alive->saveLimitsCache();
    emit alive->catalogChanged();
  });
}

void ModelCatalog::fetchProviderEfforts()
{
  if (effortsFetchStarted_) return;
  effortsFetchStarted_ = true;
  QNetworkRequest request{QUrl(QStringLiteral("https://models.dev/api.json"))};
  request.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("LazyCoder/0.7"));
  request.setTransferTimeout(20000);
  QNetworkReply *reply = nam_->get(request);
  const QPointer<ModelCatalog> alive(this);
  connect(reply, &QNetworkReply::finished, this, [alive, reply] {
    reply->deleteLater();
    if (!alive) return;
    if (reply->error() != QNetworkReply::NoError) return;
    QJsonParseError error;
    const QJsonDocument doc = QJsonDocument::fromJson(reply->readAll(), &error);
    if (error.error != QJsonParseError::NoError || !doc.isObject()) return;
    alive->providerEfforts_ = parseProviderEffortCatalogCli(doc.object());
    const QHash<QString, int> parsedLimits = parseModelContextLimits(doc.object());
    for (auto it = parsedLimits.constBegin(); it != parsedLimits.constEnd(); ++it) {
      alive->limits_.insert(it.key(), it.value());
    }
    alive->saveLimitsCache();
    alive->effortsLoaded_ = true;
    emit alive->catalogChanged();
  });
}

ModelCatalog::~ModelCatalog()
{
  // Stop detection children deterministically: disconnect their handlers
  // first (they capture `this`), then kill and reap.
  for (QProcess *process : findChildren<QProcess *>()) {
    process->disconnect();
    if (process->state() != QProcess::NotRunning) {
      process->kill();
      process->waitForFinished(1000);
    }
  }
}

void ModelCatalog::fetchDetectedCli(const QString &providerId, const QString &executable,
                                    int timeoutMs, qint64 ttlMs)
{
  if (inFlightCli_.contains(providerId)) return; // avoid duplicate concurrent spawns
  const auto cached = detectedAtMs_.constFind(providerId);
  if (cached != detectedAtMs_.constEnd()) {
    const qint64 ttl = detected_.value(providerId).isEmpty() ? 10000 : ttlMs;
    if (nowMs() - cached.value() < ttl) return;
  }
  inFlightCli_.insert(providerId);
  // Owned by the catalog (not qApp): the catalog destructor below reaps the
  // child, so a QProcess can never be destroyed while its process is still
  // running (valgrind flagged waitid on freed memory at teardown).
  auto *process = new QProcess(this);
  process->setProgram(executable);
  process->setArguments({QStringLiteral("models")});
  const QPointer<ModelCatalog> alive(this);
  auto settled = std::make_shared<bool>(false);
  connect(process, &QProcess::finished, this,
          [alive, process, providerId, settled](int, QProcess::ExitStatus status) {
    if (*settled) return;
    *settled = true;
    QStringList models;
    if (status == QProcess::NormalExit) {
      models = parseDetectedModelsCli(providerId, QString::fromUtf8(process->readAllStandardOutput()));
    }
    process->deleteLater();
    if (!alive) return;
    alive->inFlightCli_.remove(providerId);
    alive->detected_.insert(providerId, models);
    alive->detectedAtMs_.insert(providerId, nowMs());
    emit alive->catalogChanged();
  });
  connect(process, &QProcess::errorOccurred, this,
          [alive, process, providerId, settled](QProcess::ProcessError error) {
    if (error != QProcess::FailedToStart || *settled) return;
    *settled = true;
    process->deleteLater();
    if (!alive) return;
    alive->inFlightCli_.remove(providerId);
    alive->detected_.insert(providerId, {});
    alive->detectedAtMs_.insert(providerId, nowMs());
    emit alive->catalogChanged();
  });
  connect(qApp, &QCoreApplication::aboutToQuit, process, [process] {
    if (process->state() != QProcess::NotRunning) process->kill();
  });
  process->start();
  QTimer::singleShot(timeoutMs, process, [process] {
    if (process->state() != QProcess::NotRunning) process->kill();
  });
}

} // namespace lazycoder
