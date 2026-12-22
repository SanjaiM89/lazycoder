// OS-level confinement for agent commands with bubblewrap, modelled on
// DeepSeek Harness's runner (sandbox.js): the host is read-only, the
// workspace and engine state dirs are writable, every other known project
// root is masked with an empty tmpfs.
#pragma once

#include <QProcessEnvironment>
#include <QString>
#include <QStringList>

namespace lazycoder {

struct SandboxOptions {
  QString workspaceRoot;
  QStringList maskPaths;     // other known project roots to hide
  QStringList writableRoots; // extra writable state dirs (engine config/cache)
  bool allowNetwork = true;
  bool privateTmp = false;
};

struct SandboxPlan {
  QString root;
  QStringList hide;
  QStringList writable;
};

class Sandbox {
public:
  static bool available();
  static QString bwrapPath();

  // sandbox.js sandboxPlan: decide mounts (ancestor/descendant suppression).
  static SandboxPlan plan(const QString &root, const QStringList &otherRoots,
                          const QStringList &writableRoots);
  // sandbox.js bwrapArgs: argv prefix before the sandboxed command.
  static QStringList bwrapArgs(const SandboxPlan &plan, bool privateTmp);

  // Historical helper: `/bin/bash -lc <command>` inside the sandbox.
  static QStringList wrapArguments(const QString &command, const SandboxOptions &options);

  // Generic wrap: rewrites program/args in place (bwrap prefix). Returns
  // false and leaves them untouched when bubblewrap is unavailable.
  static bool wrap(QString &program, QStringList &args, const SandboxOptions &options,
                   QProcessEnvironment *envExtra = nullptr);

  // Home-relative state directories an engine needs to keep writing.
  static QStringList engineWritableRoots(const QString &engine);
};

} // namespace lazycoder
