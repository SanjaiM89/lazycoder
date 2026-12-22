// Permission presets shared by Settings and the composer: the three named
// access levels of the DeepSeek Harness permission model, folded from (and
// expanded back into) LazyCoder's three independent tool gates. A combination
// no preset describes is reported as Custom instead of being rounded to the
// nearest one, so the UI never claims a level the gates do not grant.
#pragma once

#include <QString>
#include <QVector>

namespace lazycoder {

enum class PermissionPreset { ReadOnly, WorkspaceWrite, FullAccess, Custom };

struct PermissionAccess {
  bool read = true;
  bool write = false;
  bool commands = false;
};

// Fold the three tool gates into the preset they describe, or Custom.
PermissionPreset presetForAccess(bool read, bool write, bool commands);
PermissionPreset presetForAccess(const PermissionAccess &access);
// Expand a named preset back into gates. Custom returns the default gates.
PermissionAccess accessForPreset(PermissionPreset preset);

// Stable machine id ("read-only", "workspace-write", "danger-full-access",
// "custom") - the same vocabulary DSH persists and tests against.
QString presetId(PermissionPreset preset);
QString presetLabel(PermissionPreset preset);
QString presetDescription(PermissionPreset preset);
// The presets a user may switch to, in DSH's presentation order.
QVector<PermissionPreset> selectablePresets();
// Full access removes the confirmation gate, so the UI asks before enabling it.
bool presetNeedsConfirmation(PermissionPreset preset);

} // namespace lazycoder
