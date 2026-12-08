#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT"

VERSION="$(node -p "require('./package.json').version")"
BUILD="$ROOT/build/LazyCoder"
STAGE="$ROOT/dist/deb-root"
OUT="$ROOT/dist/lazycoder_${VERSION}_amd64.deb"

if [[ ! -x "$BUILD/lazycoder" ]]; then
  echo "No packaged build found; running npm run build"
  npm run build
fi

rm -rf "$STAGE" "$OUT"
mkdir -p "$STAGE/DEBIAN" "$STAGE/opt" "$STAGE/usr/bin" "$STAGE/usr/share/applications" "$STAGE/usr/share/icons/hicolor/512x512/apps" "$STAGE/usr/share/doc/lazycoder"

cp -a "$BUILD" "$STAGE/opt/lazycoder"
ln -s /opt/lazycoder/lazycoder "$STAGE/usr/bin/lazycoder"
cp "$ROOT/assets/icon.png" "$STAGE/usr/share/icons/hicolor/512x512/apps/lazycoder.png"
cp "$ROOT/LICENSE" "$STAGE/usr/share/doc/lazycoder/copyright"

cat > "$STAGE/usr/share/applications/lazycoder.desktop" <<'DESKTOP'
[Desktop Entry]
Type=Application
Name=LazyCoder
GenericName=AI Code Workspace
Comment=Local-first agentic coding workspace
Exec=/opt/lazycoder/lazycoder %U
Icon=lazycoder
Terminal=false
Categories=Development;IDE;
StartupWMClass=lazycoder
Keywords=lazycoder;ai;code;chat;editor;
DESKTOP

INSTALLED_SIZE="$(du -sk "$STAGE" | cut -f1)"
cat > "$STAGE/DEBIAN/control" <<CONTROL
Package: lazycoder
Version: ${VERSION}
Section: devel
Priority: optional
Architecture: amd64
Installed-Size: ${INSTALLED_SIZE}
Depends: libgtk-3-0t64 | libgtk-3-0, libnss3, libasound2t64 | libasound2, libx11-xcb1, libxcb-dri3-0, libdrm2, libgbm1, libxkbcommon0, libatk-bridge2.0-0t64 | libatk-bridge2.0-0, libcups2t64 | libcups2
Maintainer: LazyCoder contributors <noreply@example.invalid>
Description: LazyCoder - local-first agentic coding workspace
 A local-first Electron workspace client reconstructed from the shipped
 Qoder 0.6.2 Linux package. It provides a chat panel for any
 OpenAI-compatible endpoint, a workspace explorer and file viewer,
 persistent conversations, theme switching and a command palette.
 .
 This package is not affiliated with the original Qoder vendor.

CONTROL

( cd "$STAGE" && find . -type f ! -path './DEBIAN/*' -print0 | sort -z | xargs -0 md5sum > DEBIAN/md5sums )

mkdir -p "$ROOT/dist"
dpkg-deb --build --root-owner-group "$STAGE" "$OUT"
echo
dpkg-deb --info "$OUT"
echo
echo "Artifact: $OUT"
