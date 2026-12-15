#include "platform/docker.h"

#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QMutex>
#include <QMutexLocker>
#include <QJsonArray>
#include <QJsonDocument>
#include <QProcess>
#include <QRegularExpression>
#include <QSet>

#include <algorithm>
#include <future>

namespace lazycoder {

namespace {

QString canonical(const QString &path)
{
  if (path.isEmpty()) return {};
  return QDir::cleanPath(QFileInfo(path).absoluteFilePath());
}

bool within(const QString &root, const QString &target)
{
  if (root.isEmpty() || target.isEmpty()) return false;
  const QString base = canonical(root);
  const QString value = canonical(target);
  return value == base || value.startsWith(base + QLatin1Char('/'));
}

// Parse one `docker inspect` container object. *workingDir (when given)
// receives the compose working-dir label for projectDirs bookkeeping.
DockerContainer parseContainerObject(const QJsonObject &container, QString *workingDir)
{
  const QJsonObject labels = container.value(QStringLiteral("Config")).toObject()
                                 .value(QStringLiteral("Labels")).toObject();
  DockerContainer entry;
  entry.id = container.value(QStringLiteral("Id")).toString().left(12);
  entry.name = container.value(QStringLiteral("Name")).toString();
  if (entry.name.startsWith(QLatin1Char('/'))) entry.name.remove(0, 1);
  entry.image = container.value(QStringLiteral("Config")).toObject()
                    .value(QStringLiteral("Image")).toString();
  const QJsonObject state = container.value(QStringLiteral("State")).toObject();
  entry.state = state.value(QStringLiteral("Status")).toString(QStringLiteral("unknown"));
  entry.running = state.value(QStringLiteral("Running")).toBool();
  entry.status = entry.running ? QStringLiteral("Up") : entry.state;
  entry.project = labels.value(QStringLiteral("com.docker.compose.project")).toString();
  entry.service = labels.value(QStringLiteral("com.docker.compose.service")).toString();
  if (workingDir)
    *workingDir = labels.value(QStringLiteral("com.docker.compose.project.working_dir")).toString();
  entry.created = qint64(container.value(QStringLiteral("Created")).toVariant().toLongLong());
  const QJsonObject ports = container.value(QStringLiteral("NetworkSettings")).toObject()
                                .value(QStringLiteral("Ports")).toObject();
  for (auto it = ports.constBegin(); it != ports.constEnd() && entry.ports.size() < 6; ++it) {
    for (const QJsonValue &binding : it.value().toArray()) {
      const QString host = binding.toObject().value(QStringLiteral("HostPort")).toString();
      QString target = it.key();
      target.remove(QStringLiteral("/tcp"));
      entry.ports << host + QStringLiteral("→") + target;
    }
  }
  return entry;
}

} // namespace

DockerService::DockerService(QString workspaceRoot) : root_(std::move(workspaceRoot)) {}

bool DockerService::containerInProject(const QJsonObject &container, const QString &workspaceRoot)
{
  const QJsonObject labels = container.value(QStringLiteral("Config")).toObject()
                                 .value(QStringLiteral("Labels")).toObject();
  if (within(workspaceRoot, labels.value(QStringLiteral("com.docker.compose.project.working_dir")).toString())) {
    return true;
  }
  for (const QJsonValue &value : container.value(QStringLiteral("Mounts")).toArray()) {
    if (within(workspaceRoot, value.toObject().value(QStringLiteral("Source")).toString())) return true;
  }
  return false;
}

bool DockerService::volumeInProject(const QJsonObject &volume, const QString &workspaceRoot,
                                    const QStringList &projects)
{
  const QJsonObject labels = volume.value(QStringLiteral("Labels")).toObject();
  if (within(workspaceRoot, labels.value(QStringLiteral("com.docker.compose.project.working_dir")).toString())) {
    return true;
  }
  const QString project = labels.value(QStringLiteral("com.docker.compose.project")).toString();
  if (!project.isEmpty() && projects.contains(project)) return true;
  const QString name = volume.value(QStringLiteral("Name")).toString();
  for (const QString &entry : projects) {
    if (!entry.isEmpty() && name.startsWith(entry + QLatin1Char('_'))) return true;
  }
  return false;
}

QString DockerService::run(const QStringList &args, int timeoutMs, QString *error) const
{
  return runIn(root_, args, timeoutMs, error);
}

QString DockerService::runIn(const QString &dir, const QStringList &args, int timeoutMs, QString *error) const
{
  QProcess process;
  process.setProgram(QStringLiteral("docker"));
  process.setArguments(args);
  if (!dir.isEmpty() && QFileInfo(dir).isDir()) process.setWorkingDirectory(dir);
  process.setProcessChannelMode(QProcess::SeparateChannels);
  process.start();
  if (!process.waitForStarted(5000)) {
    if (error) *error = QStringLiteral("Docker is not installed or not on PATH");
    return {};
  }
  // Drain with caps instead of wait-then-readAll (unbounded buffering
  // inside QProcess for a spewing `docker logs`).
  QByteArray capturedOut;
  QByteArray capturedErr;
  bool timedOut = false;
  QElapsedTimer elapsed;
  elapsed.start();
  while (process.state() == QProcess::Running) {
    if (elapsed.elapsed() > timeoutMs) {
      timedOut = true;
      process.kill();
      break;
    }
    if (process.waitForReadyRead(100)) {
      capturedOut += process.readAllStandardOutput();
      capturedErr += process.readAllStandardError();
      if (capturedOut.size() > 16 * 1024 * 1024) capturedOut = capturedOut.right(8 * 1024 * 1024);
      if (capturedErr.size() > 1024 * 1024) capturedErr = capturedErr.right(512 * 1024);
    }
  }
  if (timedOut) {
    process.waitForFinished(2000);
    if (error) *error = QStringLiteral("docker %1 timed out").arg(args.join(QLatin1Char(' ')));
    return {};
  }
  process.waitForFinished(2000);
  capturedOut += process.readAllStandardOutput();
  capturedErr += process.readAllStandardError();
  if (process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0) {
    if (error) {
      QString message = QString::fromUtf8(capturedErr).trimmed();
      if (message.isEmpty()) message = QStringLiteral("docker exited with code %1").arg(process.exitCode());
      *error = message.left(300);
    }
    return {};
  }
  return QString::fromUtf8(capturedOut);
}

namespace {
// Shared snapshot cache: the Docker bottom panel and the Context docker
// tab poll independently (3s / 5s); without sharing, each cycle forks the
// full daemon query set twice over. 4s TTL bounds staleness for UI polls;
// the agent tool passes forceRefresh.
struct DockerListCache {
  QMutex mutex;
  QHash<QString, QPair<qint64, DockerSnapshot>> entries;
};
DockerListCache &dockerListCache()
{
  static DockerListCache cache;
  return cache;
}
constexpr qint64 kDockerListTtlMs = 4000;
} // namespace

DockerSnapshot DockerService::list(bool forceRefresh) const
{
  if (root_.isEmpty()) return listUncached();
  DockerListCache &cache = dockerListCache();
  const qint64 now = QDateTime::currentMSecsSinceEpoch();
  if (!forceRefresh) {
    QMutexLocker lock(&cache.mutex);
    if (const auto it = cache.entries.constFind(root_);
        it != cache.entries.constEnd() && now - it.value().first < kDockerListTtlMs) {
      return it.value().second;
    }
  }
  DockerSnapshot snapshot = listUncached();
  {
    QMutexLocker lock(&cache.mutex);
    const qint64 stamp = QDateTime::currentMSecsSinceEpoch();
    cache.entries.insert(root_, {stamp, snapshot});
    // Bound the cache by distinct roots: prune expired entries, then
    // clear-all as a backstop (pattern used for the workspace caches).
    if (cache.entries.size() > 16) {
      for (auto it = cache.entries.begin(); it != cache.entries.end();) {
        if (stamp - it.value().first >= kDockerListTtlMs)
          it = cache.entries.erase(it);
        else
          ++it;
      }
    }
    if (cache.entries.size() > 16) cache.entries.clear();
  }
  return snapshot;
}

DockerSnapshot DockerService::listUncached() const
{
  DockerSnapshot snapshot;
  snapshot.root = root_;
  if (root_.isEmpty()) return snapshot;

  // Wave 1: every independent daemon query runs concurrently. Each docker
  // CLI call is a fork + daemon round-trip (tens to hundreds of ms); running
  // them sequentially made list() take seconds on a cold/busy daemon.
  const DockerService self = *this;
  const auto fetch = [&self](const QStringList &args, int timeoutMs) {
    QString error;
    const QString out = self.run(args, timeoutMs, &error);
    return qMakePair(out, error);
  };
  auto versionFuture = std::async(std::launch::async, fetch,
                                  QStringList{QStringLiteral("version"), QStringLiteral("--format"),
                                              QStringLiteral("{{.Server.Version}}")},
                                  8000);
  auto psFuture = std::async(std::launch::async, fetch,
                             QStringList{QStringLiteral("ps"), QStringLiteral("-aq")}, 20000);
  auto volumeFuture = std::async(std::launch::async, fetch,
                                 QStringList{QStringLiteral("volume"), QStringLiteral("ls"),
                                             QStringLiteral("-q")},
                                 15000);
  auto imageFuture = std::async(std::launch::async, fetch,
                                QStringList{QStringLiteral("image"), QStringLiteral("ls"),
                                            QStringLiteral("--format"), QStringLiteral("{{json .}}")},
                                20000);
  auto networkFuture = std::async(std::launch::async, fetch,
                                  QStringList{QStringLiteral("network"), QStringLiteral("ls"),
                                              QStringLiteral("--format"), QStringLiteral("{{json .}}")},
                                  20000);

  const auto version = versionFuture.get();
  if (!version.second.isEmpty()) {
    snapshot.available = false;
    snapshot.error = version.second;
    return snapshot;
  }

  const auto ps = psFuture.get();
  const auto volumeNamesOut = volumeFuture.get();
  const auto imageLines = imageFuture.get();
  const auto networkLines = networkFuture.get();

  // Wave 2: the two inspects depend on wave-1 id/name lists, but not on each
  // other, so they run concurrently too.
  QStringList idList;
  if (ps.second.isEmpty()) {
    for (const QString &line : ps.first.split(QLatin1Char('\n'))) {
      if (!line.trimmed().isEmpty()) idList << line.trimmed();
    }
  }
  QStringList volumeNames;
  if (volumeNamesOut.second.isEmpty()) {
    for (const QString &line : volumeNamesOut.first.split(QLatin1Char('\n'))) {
      if (!line.trimmed().isEmpty()) volumeNames << line.trimmed();
    }
  }
  auto inspectFuture = std::async(std::launch::async, [&self, idList]() {
    QString error;
    const QString out = idList.isEmpty()
        ? QString()
        : self.run(QStringList{QStringLiteral("inspect")} + idList, 30000, &error);
    return qMakePair(out, error);
  });
  auto volumeInspectFuture = std::async(std::launch::async, [&self, volumeNames]() {
    QString error;
    const QString out = volumeNames.isEmpty()
        ? QString()
        : self.run(QStringList{QStringLiteral("volume"), QStringLiteral("inspect")} + volumeNames,
                   20000, &error);
    return qMakePair(out, error);
  });
  const auto inspected = inspectFuture.get();
  const auto volumesInspected = volumeInspectFuture.get();

  if (ps.second.isEmpty() && inspected.second.isEmpty() && !inspected.first.isEmpty()) {
    const QJsonArray containers = QJsonDocument::fromJson(inspected.first.toUtf8()).array();
    QStringList projects;
    for (const QJsonValue &value : containers) {
      const QJsonObject container = value.toObject();
      if (!containerInProject(container, root_)) continue;
      QString workingDir;
      DockerContainer entry = parseContainerObject(container, &workingDir);
      if (!entry.project.isEmpty() && !workingDir.isEmpty())
        snapshot.projectDirs.insert(entry.project, workingDir);
      if (!entry.project.isEmpty() && !projects.contains(entry.project)) projects << entry.project;
      snapshot.containers.append(entry);
    }
    std::sort(snapshot.containers.begin(), snapshot.containers.end(),
              [](const DockerContainer &a, const DockerContainer &b) {
                if (a.running != b.running) return a.running;
                return QString::localeAwareCompare(a.name, b.name) < 0;
              });
    snapshot.projects = projects;
  }

  // Volumes are optional: a daemon error here must not hide the containers.
  if (volumeNamesOut.second.isEmpty() && volumesInspected.second.isEmpty()
      && !volumesInspected.first.isEmpty()) {
    for (const QJsonValue &value : QJsonDocument::fromJson(volumesInspected.first.toUtf8()).array()) {
      const QJsonObject volume = value.toObject();
      if (!volumeInProject(volume, root_, snapshot.projects)) continue;
      DockerVolume entry;
      entry.name = volume.value(QStringLiteral("Name")).toString();
      entry.driver = volume.value(QStringLiteral("Driver")).toString(QStringLiteral("local"));
      entry.mountpoint = volume.value(QStringLiteral("Mountpoint")).toString();
      entry.project = volume.value(QStringLiteral("Labels")).toObject()
                            .value(QStringLiteral("com.docker.compose.project")).toString();
      snapshot.volumes.append(entry);
    }
  }

  // Images used by this project's containers (or labelled with a project).
  if (imageLines.second.isEmpty()) {
    QSet<QString> used;
    for (const DockerContainer &c : snapshot.containers) used.insert(c.image);
    for (const QString &line : imageLines.first.split(QLatin1Char('\n'))) {
      if (line.trimmed().isEmpty()) continue;
      const QJsonObject obj = QJsonDocument::fromJson(line.toUtf8()).object();
      const QString repo = obj.value(QStringLiteral("Repository")).toString();
      const QString tag = obj.value(QStringLiteral("Tag")).toString();
      const QString full = tag == QStringLiteral("<none>") ? repo : repo + QLatin1Char(':') + tag;
      QString project;
      const QString labels = obj.value(QStringLiteral("Labels")).toString();
      for (const QString &entry : labels.split(QLatin1Char(','))) {
        const QStringList kv = entry.split(QLatin1Char('='));
        if (kv.size() == 2 && kv.at(0) == QStringLiteral("com.docker.compose.project"))
          project = kv.at(1);
      }
      const bool labelled = !project.isEmpty() && snapshot.projects.contains(project);
      const bool inUse = used.contains(full) || used.contains(repo)
          || (tag == QStringLiteral("latest") && used.contains(repo + QStringLiteral(":latest")));
      if (!labelled && !inUse) continue;
      if (project.isEmpty()) {
        for (const DockerContainer &c : snapshot.containers) {
          if (c.image == full || c.image == repo) project = c.project;
        }
      }
      DockerImage image;
      image.id = obj.value(QStringLiteral("ID")).toString().left(12);
      image.repository = repo;
      image.tag = tag;
      image.size = obj.value(QStringLiteral("Size")).toString();
      image.project = project;
      snapshot.images.append(image);
    }
  }

  // Networks belonging to this project's compose projects.
  if (networkLines.second.isEmpty()) {
    for (const QString &line : networkLines.first.split(QLatin1Char('\n'))) {
      if (line.trimmed().isEmpty()) continue;
      const QJsonObject obj = QJsonDocument::fromJson(line.toUtf8()).object();
      const QString name = obj.value(QStringLiteral("Name")).toString();
      QString project;
      const QString labels = obj.value(QStringLiteral("Labels")).toString();
      for (const QString &entry : labels.split(QLatin1Char(','))) {
        const QStringList kv = entry.split(QLatin1Char('='));
        if (kv.size() == 2 && kv.at(0) == QStringLiteral("com.docker.compose.project"))
          project = kv.at(1);
      }
      if (project.isEmpty()) {
        for (const QString &candidate : snapshot.projects) {
          if (name.startsWith(candidate + QLatin1Char('_'))) project = candidate;
        }
      }
      if (project.isEmpty() || !snapshot.projects.contains(project)) continue;
      DockerNetwork network;
      network.id = obj.value(QStringLiteral("ID")).toString().left(12);
      network.name = name;
      network.driver = obj.value(QStringLiteral("Driver")).toString();
      network.project = project;
      snapshot.networks.append(network);
    }
  }
  return snapshot;
}

bool DockerService::inspectContainer(const QString &id, DockerContainer *out, QString *error) const
{
  if (error) error->clear();
  if (!QRegularExpression(QStringLiteral("^[a-fA-F0-9]{6,64}$")).match(id).hasMatch()) {
    if (error) *error = QStringLiteral("Invalid container id");
    return false;
  }
  const QString inspected = run({QStringLiteral("inspect"), id}, 20000, error);
  if (error && !error->isEmpty()) return false;
  const QJsonArray containers = QJsonDocument::fromJson(inspected.toUtf8()).array();
  if (containers.isEmpty()) {
    if (error) *error = QStringLiteral("No such container: %1").arg(id);
    return false;
  }
  const QJsonObject container = containers.first().toObject();
  if (!containerInProject(container, root_)) {
    if (error) *error = QStringLiteral("That container does not belong to this project");
    return false;
  }
  if (out) *out = parseContainerObject(container, nullptr);
  if (error) error->clear();
  return true;
}

bool DockerService::composeAction(const QString &project, const QString &action, QString *error) const
{
  static const QStringList actions{QStringLiteral("up"), QStringLiteral("down"),
                                   QStringLiteral("restart"), QStringLiteral("stop")};
  if (!actions.contains(action)) {
    if (error) *error = QStringLiteral("Unknown compose action");
    return false;
  }
  if (!QRegularExpression(QStringLiteral("^[a-zA-Z0-9][a-zA-Z0-9_.-]*$")).match(project).hasMatch()) {
    if (error) *error = QStringLiteral("Invalid compose project");
    return false;
  }
  const DockerSnapshot snapshot = list();
  if (!snapshot.available) {
    if (error) *error = snapshot.error;
    return false;
  }
  if (!snapshot.projects.contains(project)) {
    if (error) *error = QStringLiteral("That compose project does not belong to this workspace");
    return false;
  }
  QStringList args{QStringLiteral("compose"), QStringLiteral("-p"), project, action};
  if (action == QStringLiteral("up")) args << QStringLiteral("-d");
  const QString dir = snapshot.projectDirs.value(project, root_);
  runIn(dir, args, 120000, error);
  return error->isEmpty();
}

bool DockerService::ownsContainer(const QString &id, const DockerSnapshot &snapshot) const
{
  if (!QRegularExpression(QStringLiteral("^[a-fA-F0-9]{6,64}$")).match(id).hasMatch()) return false;
  for (const DockerContainer &container : snapshot.containers) {
    if (container.id.startsWith(id, Qt::CaseInsensitive) || id.startsWith(container.id, Qt::CaseInsensitive)) {
      return true;
    }
  }
  return false;
}

bool DockerService::action(const QString &id, const QString &action, QString *error) const
{
  static const QStringList actions{QStringLiteral("start"), QStringLiteral("stop"),
                                   QStringLiteral("restart"), QStringLiteral("remove")};
  if (!actions.contains(action)) {
    if (error) *error = QStringLiteral("Unknown docker action");
    return false;
  }
  // One inspect instead of a full list(): ownership is per-container metadata.
  DockerContainer entry;
  if (!inspectContainer(id, &entry, error)) return false;
  const QStringList args = action == QStringLiteral("remove")
      ? QStringList{QStringLiteral("rm"), QStringLiteral("-f"), entry.id}
      : QStringList{action, entry.id};
  run(args, 30000, error);
  return error->isEmpty();
}

QString DockerService::logs(const QString &id, int tail, QString *error) const
{
  // One inspect instead of a full list() (previously every logs() call paid
  // for a complete 7-command snapshot before fetching a single log line).
  DockerContainer entry;
  if (!inspectContainer(id, &entry, error)) return {};
  const int count = qBound(1, tail, 2000);
  return run({QStringLiteral("logs"), QStringLiteral("--tail"), QString::number(count), entry.id},
             20000, error).right(20000);
}

} // namespace lazycoder
