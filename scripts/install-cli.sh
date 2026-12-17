#!/usr/bin/env bash
# Install the LazyCoder CLI (lazycoder-cli) on Linux.
#
#   curl -fsSL https://lazycoder.lazyconverter.space/install-cli.sh | bash
#
# Downloads the latest release package, extracts the CLI together with the
# bundled Qt runtime it links against, and drops a wrapper on PATH.
# Environment overrides: LAZYCODER_PREFIX (default ~/.local),
# LAZYCODER_MANIFEST_URL (default: the public update manifest).
set -euo pipefail

MANIFEST_URL="${LAZYCODER_MANIFEST_URL:-https://lazychatapp.lazyconverter.space/updates/manifest.json}"
PREFIX="${LAZYCODER_PREFIX:-$HOME/.local}"

command -v curl >/dev/null 2>&1 || { echo "error: curl is required" >&2; exit 1; }
command -v dpkg-deb >/dev/null 2>&1 || {
  echo "error: dpkg-deb is required (Debian/Ubuntu: sudo apt install dpkg)" >&2
  exit 1
}

tmp="$(mktemp -d)"
trap 'rm -rf "$tmp"' EXIT

echo "Fetching $MANIFEST_URL"
curl -fsSL --retry 3 -o "$tmp/manifest.json" "$MANIFEST_URL"

# The manifest is small, stable JSON; avoid a jq/python dependency.
url="$(grep -o 'https://[^"]*\.deb' "$tmp/manifest.json" | head -n 1 || true)"
version="$(grep -o '"version": *"[^"]*"' "$tmp/manifest.json" | head -n 1 | cut -d '"' -f 4 || true)"
version="${version:-latest}"
if [ -z "$url" ]; then
  echo "error: no Linux package found in the update manifest" >&2
  exit 1
fi

dest="$PREFIX/opt/lazycoder/$version"
echo "Installing LazyCoder CLI $version into $dest"
mkdir -p "$dest"
curl -fL --retry 3 -o "$tmp/app.deb" "$url"
dpkg-deb -x "$tmp/app.deb" "$dest"

mkdir -p "$PREFIX/bin"
ln -sfn "$dest" "$PREFIX/opt/lazycoder/current"
wrapper="$PREFIX/bin/lazycoder-cli"
cat > "$wrapper" <<'EOF'
#!/usr/bin/env bash
# LazyCoder CLI launcher (installed by install-cli.sh)
root="$(dirname "$(readlink -f "$0")")/../opt/lazycoder/current"
lib="$root/usr/lib/x86_64-linux-gnu"
export LD_LIBRARY_PATH="$lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
export QT_PLUGIN_PATH="$lib/qt6/plugins${QT_PLUGIN_PATH:+:$QT_PLUGIN_PATH}"
exec "$root/usr/bin/lazycoder-cli" "$@"
EOF
chmod +x "$wrapper"

echo
echo "Installed: $wrapper"
case ":$PATH:" in
  *":$PREFIX/bin:"*) ;;
  *) echo "Add it to PATH:  export PATH=\"$PREFIX/bin:\$PATH\"  (append to ~/.bashrc)" ;;
esac
"$wrapper" --version || true
