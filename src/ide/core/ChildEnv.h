#pragma once

#include <QProcessEnvironment>

// Environment for processes the IDE spawns (shells, git, clangd, node, MCP
// servers, debug adapters...). When the IDE runs inside an AppImage, AppRun
// prepends the image's private /tmp/.mount_*/usr/lib to LD_LIBRARY_PATH.
// Every child inherits that, which makes system binaries resolve THEIR
// libraries from the bundle first: a bundled libcrypto.so.3 (OpenSSL 3.0)
// shadowing the system's newer one breaks e.g. Node with
// "version `OPENSSL_3.4.0' not found". Children are system binaries, so they
// get the IDE's environment minus the AppImage-private library paths; the
// IDE's own process keeps them (its bundled Qt needs them).
namespace ChildEnv {

// systemEnvironment() with AppImage-private entries removed from
// LD_LIBRARY_PATH and LD_PRELOAD. Identical to systemEnvironment() when not
// running from an AppImage mount, so it is always safe to apply.
QProcessEnvironment sanitized();

} // namespace ChildEnv
