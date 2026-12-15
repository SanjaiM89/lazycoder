// Project-scoped Docker access: only containers, volumes and networks that
// belong to the open workspace are listed - never the whole daemon. Agents
// create containers with ordinary docker commands, so membership is derived
// from Docker's own metadata (compose working dir, bind mounts, labels).
#pragma once

#include <QHash>
#include <QJsonObject>
#include <QString>
#include <QStringList>
#include <QVector>

namespace lazycoder {

struct DockerContainer {
  QString id;
  QString name;
  QString image;
  QString state;
  QString status;
  QString project;
  QString service;
  bool running = false;
  QStringList ports;
  qint64 created = 0;
};

struct DockerVolume {
  QString name;
  QString driver;
  QString mountpoint;
  QString project;
};

struct DockerImage {
  QString id;
  QString repository;
  QString tag;
  QString size;
  QString project;
};

struct DockerNetwork {
  QString id;
  QString name;
  QString driver;
  QString project;
};

struct DockerSnapshot {
  bool available = true;
  QString error;
  QString root;
  QVector<DockerContainer> containers;
  QVector<DockerVolume> volumes;
  QVector<DockerImage> images;
  QVector<DockerNetwork> networks;
  QStringList projects;
  QHash<QString, QString> projectDirs; // compose project -> working dir
};

class DockerService {
public:
  explicit DockerService(QString workspaceRoot = QString());

  // Pure membership rules (unit tested).
  static bool containerInProject(const QJsonObject &container, const QString &workspaceRoot);
  static bool volumeInProject(const QJsonObject &volume, const QString &workspaceRoot,
                              const QStringList &projects);

  // Snapshot of project containers/volumes/images/networks. Results are
  // shared across callers (both Docker panels poll independently) via a
  // short TTL cache; pass forceRefresh for agent-tool freshness.
  DockerSnapshot list(bool forceRefresh = false) const;
  bool action(const QString &id, const QString &action, QString *error) const;
  bool composeAction(const QString &project, const QString &action, QString *error) const;
  QString logs(const QString &id, int tail, QString *error) const;

  QString workspaceRoot() const { return root_; }
  void setWorkspaceRoot(const QString &root) { root_ = root; }

private:
  DockerSnapshot listUncached() const;
  QString run(const QStringList &args, int timeoutMs, QString *error) const;
  QString runIn(const QString &dir, const QStringList &args, int timeoutMs, QString *error) const;
  bool ownsContainer(const QString &id, const DockerSnapshot &snapshot) const;
  // Single-container inspect + project ownership (one daemon call instead of
  // a full list()). On success *out holds the parsed container.
  bool inspectContainer(const QString &id, DockerContainer *out, QString *error) const;

  QString root_;
};

} // namespace lazycoder
