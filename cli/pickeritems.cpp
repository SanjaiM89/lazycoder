#include "pickeritems.h"

#include "agent/externalagent.h"
#include "catalog.h"
#include "cliapp.h"
#include "core/tokens.h"

#include <QDateTime>

namespace lazycoder {
namespace {

bool houseCurrent(const CliApp &app, const QString &displayName)
{
  return app.settings().agentEngine == QStringLiteral("opencode")
      && houseDisplayForModel(app.settings().opencodeModel) == displayName;
}

} // namespace

QVector<CliPickerGroup> cliModelGroups(const CliApp &app)
{
  const AppSettings &settings = app.settings();
  QVector<CliPickerGroup> groups;

  CliPickerGroup website;
  website.label = QStringLiteral("LazyCode Models");
  website.note = QStringLiteral("Unlimited");
  for (const HouseModel &house : houseModels()) {
    CliPickerItem item;
    item.label = house.displayName;
    item.note = QStringLiteral("unlimited");
    item.current = houseCurrent(app, house.displayName);
    item.provider = QStringLiteral("website");
    item.model = house.displayName;
    website.items.append(item);
  }
  groups.append(website);

  CliPickerGroup endpoint;
  endpoint.label = QStringLiteral("Custom Endpoint");
  QStringList endpointModels;
  const auto addUnique = [&endpointModels](const QString &model) {
    if (!model.isEmpty() && !endpointModels.contains(model)) endpointModels.append(model);
  };
  addUnique(settings.model);
  for (const QString &model : settings.recentModels) addUnique(model);
  if (const ModelCatalog *catalog = app.catalog()) {
    for (const QString &model : catalog->endpointModels()) addUnique(model);
  }
  for (const QString &model : endpointModels) {
    CliPickerItem item;
    item.label = model;
    item.current = (settings.agentEngine == QStringLiteral("local")
                    || settings.agentEngine == QStringLiteral("langchain"))
        && settings.model == model;
    item.provider = QStringLiteral("local");
    item.model = model;
    endpoint.items.append(item);
  }
  groups.append(endpoint);

  CliPickerGroup claude;
  claude.label = QStringLiteral("Claude Agent");
  claude.note = settings.claudeApiKey.isEmpty() ? QStringLiteral("key required") : QString();
  for (const QString &model : claudePresetModels()) {
    CliPickerItem item;
    item.label = model;
    item.current = settings.agentEngine == QStringLiteral("claude") && settings.claudeModel == model;
    item.provider = QStringLiteral("claude");
    item.model = model;
    claude.items.append(item);
  }
  groups.append(claude);

  CliPickerGroup opencode;
  opencode.label = QStringLiteral("OpenCode");
  const QStringList opencodeModels =
      app.catalog() ? app.catalog()->detectedModels(QStringLiteral("opencode")) : QStringList();
  for (const QString &model : opencodeModels) {
    CliPickerItem item;
    item.label = model;
    item.current = settings.agentEngine == QStringLiteral("opencode")
        && settings.opencodeModel == model;
    item.provider = QStringLiteral("opencode");
    item.model = model;
    opencode.items.append(item);
  }
  groups.append(opencode);

  CliPickerGroup antigravity;
  antigravity.label = QStringLiteral("Antigravity");
  antigravity.note = ExternalAgent::resolveExecutable(ExternalAgent::Antigravity,
                                                      settings.antigravityPath)
                           .isEmpty()
                       ? QStringLiteral("Antigravity CLI not detected on this machine")
                       : QString();
  const QStringList antigravityModels =
      app.catalog() ? app.catalog()->detectedModels(QStringLiteral("antigravity")) : QStringList();
  for (const QString &model : antigravityModels) {
    CliPickerItem item;
    item.label = model;
    item.current = settings.agentEngine == QStringLiteral("antigravity")
        && settings.antigravityModel == model;
    item.provider = QStringLiteral("antigravity");
    item.model = model;
    antigravity.items.append(item);
  }
  groups.append(antigravity);

  return groups;
}

QVector<CliPickerGroup> cliEffortGroups(const CliApp &app)
{
  CliPickerGroup group;
  group.label = QStringLiteral("Reasoning effort");
  const QString current = app.settings().reasoningEffort.isEmpty()
                              ? QStringLiteral("auto")
                              : app.settings().reasoningEffort;
  CliPickerItem autoItem;
  autoItem.label = QStringLiteral("Auto");
  autoItem.note = QStringLiteral("provider default");
  autoItem.current = current == QStringLiteral("auto");
  autoItem.value = QStringLiteral("auto");
  group.items.append(autoItem);

  QStringList levels = app.effortsForCurrent();
  if (levels.isEmpty()) {
    // Catalog not loaded yet (or the model reports none): offer the standard
    // ladder; picking one persists it (the GUI guards the same race).
    levels = {QStringLiteral("minimal"), QStringLiteral("low"), QStringLiteral("medium"),
              QStringLiteral("high"), QStringLiteral("xhigh"), QStringLiteral("max")};
    group.note = app.catalog() && app.catalog()->effortsLoaded()
                     ? QStringLiteral("standard levels")
                     : QStringLiteral("catalog loading…");
  }
  for (const QString &level : levels) {
    if (level == QStringLiteral("auto")) continue;
    CliPickerItem item;
    item.label = level.left(1).toUpper() + level.mid(1);
    item.current = current == level;
    item.value = level;
    group.items.append(item);
  }
  return {group};
}

QVector<CliPickerGroup> cliSessionGroups(const CliApp &app)
{
  CliPickerGroup group;
  group.label = QStringLiteral("Sessions in this workspace");
  for (const Session *session : app.workspaceSessions()) {
    CliPickerItem item;
    item.label = session->title.isEmpty() ? QStringLiteral("(untitled)") : session->title;
    // What is happening in each session right now: a live turn, or a turn
    // left hanging by a dead process (the crash-resume marker).
    QStringList state;
    if (app.agentLoop() && app.agentLoop()->isRunning(session->id))
      state.append(QStringLiteral("● running"));
    if (session->extra.contains(QStringLiteral("resumePending")))
      state.append(QStringLiteral("⏸ interrupted"));
    if (session->id == app.activeSessionId()) state.append(QStringLiteral("active"));
    const QDateTime updated = QDateTime::fromMSecsSinceEpoch(session->updatedAt);
    item.note = (state.isEmpty() ? QString() : state.join(QStringLiteral(" · ")) + QStringLiteral(" · "))
        + QStringLiteral("%1 · %2 · %3 msg")
              .arg(app.sessionModelDisplay(*session),
                   updated.toString(QStringLiteral("yyyy-MM-dd HH:mm")))
              .arg(session->messages.size());
    item.current = session->id == app.activeSessionId();
    item.value = session->id;
    group.items.append(item);
  }
  if (group.items.isEmpty()) {
    CliPickerItem item;
    item.label = QStringLiteral("(no sessions yet — type a message to start one)");
    group.items.append(item);
  }
  return {group};
}

QVector<CliPickerGroup> cliPermissionGroups(const CliApp &app)
{
  const AppSettings &settings = app.settings();
  CliPickerGroup group;
  group.label = QStringLiteral("Permissions — Enter toggles");
  const bool fullAccess = settings.permissionRead && settings.permissionWrite
      && settings.permissionCommands;
  const struct {
    QString value;
    QString label;
    QString note;
    bool on;
  } rows[] = {
      {QStringLiteral("read"), QStringLiteral("Read"),
       QStringLiteral("read/list/search/glob, docker list/logs"), settings.permissionRead},
      {QStringLiteral("write"), QStringLiteral("Write"),
       QStringLiteral("write_file/edit_file (asks when off)"), settings.permissionWrite},
      {QStringLiteral("commands"), QStringLiteral("Run commands"),
       QStringLiteral("run_command/docker actions (asks when off)"), settings.permissionCommands},
      {QStringLiteral("full"), QStringLiteral("Full access"),
       QStringLiteral("everything allowed, no prompts (Shift+Tab cycles)"), fullAccess},
  };
  for (const auto &row : rows) {
    CliPickerItem item;
    item.label = row.label;
    item.note = row.note;
    item.current = row.on;
    item.value = row.value;
    group.items.append(item);
  }
  return {group};
}

} // namespace lazycoder
