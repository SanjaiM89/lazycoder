#include "core/permissions.h"

namespace lazycoder {

PermissionPreset presetForAccess(bool read, bool write, bool commands)
{
  if (!read && !write && !commands) return PermissionPreset::Custom;
  if (read && !write && !commands) return PermissionPreset::ReadOnly;
  if (read && write && !commands) return PermissionPreset::WorkspaceWrite;
  if (read && write && commands) return PermissionPreset::FullAccess;
  // e.g. write without read, or commands without write: no named preset.
  return PermissionPreset::Custom;
}

PermissionPreset presetForAccess(const PermissionAccess &access)
{
  return presetForAccess(access.read, access.write, access.commands);
}

PermissionAccess accessForPreset(PermissionPreset preset)
{
  switch (preset) {
  case PermissionPreset::ReadOnly:
    return PermissionAccess{true, false, false};
  case PermissionPreset::WorkspaceWrite:
    return PermissionAccess{true, true, false};
  case PermissionPreset::FullAccess:
    return PermissionAccess{true, true, true};
  case PermissionPreset::Custom:
    break;
  }
  return PermissionAccess{};
}

QString presetId(PermissionPreset preset)
{
  switch (preset) {
  case PermissionPreset::ReadOnly: return QStringLiteral("read-only");
  case PermissionPreset::WorkspaceWrite: return QStringLiteral("workspace-write");
  case PermissionPreset::FullAccess: return QStringLiteral("danger-full-access");
  case PermissionPreset::Custom: break;
  }
  return QStringLiteral("custom");
}

QString presetLabel(PermissionPreset preset)
{
  switch (preset) {
  case PermissionPreset::ReadOnly: return QStringLiteral("Read only");
  case PermissionPreset::WorkspaceWrite: return QStringLiteral("Workspace write");
  case PermissionPreset::FullAccess: return QStringLiteral("Full access");
  case PermissionPreset::Custom: break;
  }
  return QStringLiteral("Custom");
}

QString presetDescription(PermissionPreset preset)
{
  switch (preset) {
  case PermissionPreset::ReadOnly:
    return QStringLiteral("The agent can list, read and search files but cannot change "
                          "anything or run commands.");
  case PermissionPreset::WorkspaceWrite:
    return QStringLiteral("The agent can read files and create or edit files inside the "
                          "workspace. Shell commands still need a separate grant.");
  case PermissionPreset::FullAccess:
    return QStringLiteral("The agent can read, edit and run commands without stopping for "
                          "confirmation. Only use this when you trust the task.");
  case PermissionPreset::Custom:
    break;
  }
  return QStringLiteral("A custom mix of the individual tool gates below.");
}

QVector<PermissionPreset> selectablePresets()
{
  return {PermissionPreset::ReadOnly, PermissionPreset::WorkspaceWrite,
          PermissionPreset::FullAccess};
}

bool presetNeedsConfirmation(PermissionPreset preset)
{
  return preset == PermissionPreset::FullAccess;
}

} // namespace lazycoder
