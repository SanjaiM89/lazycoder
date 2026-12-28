// Picker item builders shared by the TUI and plain front-ends. Groups mirror
// the desktop composer's model popover (deepseek-v4.1-flash Free Models / Custom Endpoint /
// Claude Agent / OpenCode / Antigravity) so both LazyCode front-ends present
// engines and models identically.
#pragma once

#include <QString>
#include <QVector>

namespace lazycoder {

class CliApp;

struct CliPickerItem {
  QString label;
  QString note;
  bool current = false;
  QString provider; // model items: website|local|claude|opencode|antigravity
  QString model; // model items: model id or house display name
  QString value; // effort/session/permission items: underlying value
};

struct CliPickerGroup {
  QString label;
  QString note;
  QVector<CliPickerItem> items;
};

QVector<CliPickerGroup> cliModelGroups(const CliApp &app);
QVector<CliPickerGroup> cliEffortGroups(const CliApp &app);
QVector<CliPickerGroup> cliSessionGroups(const CliApp &app);
QVector<CliPickerGroup> cliPermissionGroups(const CliApp &app);

} // namespace lazycoder
