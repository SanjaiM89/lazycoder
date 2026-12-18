#!/usr/bin/env bash
# Install the LazyCoder CLI (lazycode) on Linux.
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

# Colours only on a terminal; piping to a file (or NO_COLOR) stays plain.
violet=""
lilac=""
green=""
yellow=""
red=""
dim=""
bold=""
reset=""
if [ -t 1 ] && [ -z "${NO_COLOR:-}" ] && [ "${TERM:-dumb}" != "dumb" ]; then
  esc=$'\033['
  violet="${esc}38;5;99m"
  lilac="${esc}38;5;141m"
  green="${esc}38;5;78m"
  yellow="${esc}38;5;214m"
  red="${esc}38;5;203m"
  dim="${esc}2m"
  bold="${esc}1m"
  reset="${esc}0m"
fi

banner() {
  printf '\n%s%s' "$violet" "$bold"
  cat <<'LOGO'
          .-~~~~-.
        .'        '.
       /   o    O   \
      |       *      |
       \   O    o   /
        '.        .'
          '-....-'
LOGO
  printf '%s\n' "$reset"
  printf '  %s%sL a z y C o d e r%s  %s- terminal client%s\n\n' \
    "$bold" "$violet" "$reset" "$dim" "$reset"
}

note() { printf '%s%s%s %s\n' "$bold$lilac" "::" "$reset" "$1"; }
ok() { printf '%s%s%s %s\n' "$green" "ok" "$reset" "$1"; }
warn() { printf '%s%s%s %s\n' "$yellow" "!!" "$reset" "$1"; }
die() {
  printf '%s%s%s %s\n' "$red" "error:" "$reset" "$1" >&2
  exit 1
}

banner
note "Manifest: $MANIFEST_URL"

command -v curl >/dev/null 2>&1 || die "curl is required."
command -v dpkg-deb >/dev/null 2>&1 \
  || die "dpkg-deb is required (Debian/Ubuntu: sudo apt install dpkg)."

tmp="$(mktemp -d)"
trap 'rm -rf "$tmp"' EXIT

note "Fetching the release manifest"
curl -fsSL --retry 3 -o "$tmp/manifest.json" "$MANIFEST_URL"

# The manifest is small, stable JSON; avoid a jq/python dependency.
url="$(grep -o 'https://[^"]*\.deb' "$tmp/manifest.json" | head -n 1 || true)"
version="$(grep -o '"version": *"[^"]*"' "$tmp/manifest.json" | head -n 1 | cut -d '"' -f 4 || true)"
version="${version:-latest}"
[ -n "$url" ] || die "No Linux package found in the update manifest."

dest="$PREFIX/opt/lazycoder/$version"
note "Installing LazyCoder CLI $version"
mkdir -p "$dest"
if [ -t 2 ]; then
  curl -fL --retry 3 --progress-bar -o "$tmp/app.deb" "$url"
else
  curl -fsSL --retry 3 -o "$tmp/app.deb" "$url"
fi
dpkg-deb -x "$tmp/app.deb" "$dest"

mkdir -p "$PREFIX/bin"
ln -sfn "$dest" "$PREFIX/opt/lazycoder/current"
# The CLI is launched as `lazycode`; drop the old duplicate name if present.
rm -f "$PREFIX/bin/lazycoder-cli"
wrapper="$PREFIX/bin/lazycode"
wrapper_tmp="$wrapper.new.$$"
cat > "$wrapper_tmp" <<'EOF'
#!/usr/bin/env bash
# LazyCoder CLI launcher (installed by install-cli.sh)
root="$(dirname "$(readlink -f "$0")")/../opt/lazycoder/current"
lib="$root/usr/lib/x86_64-linux-gnu"
export LD_LIBRARY_PATH="$lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
export QT_PLUGIN_PATH="$lib/qt6/plugins${QT_PLUGIN_PATH:+:$QT_PLUGIN_PATH}"
exec "$root/usr/bin/lazycoder-cli" "$@"
EOF
chmod +x "$wrapper_tmp"
mv -f "$wrapper_tmp" "$wrapper"

printf '\n'
ok "Installed $wrapper"
printf '  %sversion%s  %s\n' "$bold" "$reset" "$version"
case ":$PATH:" in
  *":$PREFIX/bin:"*) ;;
  *)
    warn "$PREFIX/bin is not on PATH"
    printf '    %sexport PATH="%s/bin:$PATH"%s\n' "$bold" "$PREFIX" "$reset"
    printf '    %s# append that line to ~/.bashrc%s\n' "$dim" "$reset"
    ;;
esac

printf '\n%s%sLaunch it%s\n' "$bold" "$lilac" "$reset"
printf '    %s$%s %scd ~/your/project%s\n' "$dim" "$reset" "$reset" "$reset"
printf '    %s$%s %slazycode%s\n' "$dim" "$reset" "$bold" "$reset"
printf '    %s$%s %slazycode -c%s          %s# resume the last task%s\n' "$dim" "$reset" "$bold" "$reset" "$dim" "$reset"
printf '    %s$%s %slazycode --help%s     %s# all options%s\n' "$dim" "$reset" "$bold" "$reset" "$dim" "$reset"
printf '    %s$%s %slazycode --doctor%s   %s# engine/endpoint/vault check%s\n' "$dim" "$reset" "$bold" "$reset" "$dim" "$reset"
printf '\n  %sTip:%s run it inside a project; the launch directory becomes the workspace.\n\n' \
  "$bold" "$reset"

"$wrapper" --version || true
