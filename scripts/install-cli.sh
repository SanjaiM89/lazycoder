#!/usr/bin/env bash
# Install the LazyCode CLI (lazycode) on Linux.
#
#   curl -fsSL https://lazycode.lazyconverter.space/install-cli.sh | bash
#
# Downloads the latest release package, extracts the CLI together with the
# bundled Qt runtime it links against, and drops a wrapper on PATH.
# Detects the distribution/package manager and installs missing download
# tools, Qt packages and runtime libraries automatically.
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

# ---- OS / distribution detection -------------------------------------------

DISTRO_NAME="Linux"
DISTRO_ID=""
DISTRO_LIKE=""
PM=""

detect_os() {
  local os
  os="$(uname -s 2>/dev/null || echo unknown)"
  case "$os" in
    Linux) ;;
    Darwin) die "macOS is not supported by this Linux installer." ;;
    *) die "Unsupported operating system: $os (Linux is required)." ;;
  esac

  # The release packages are glibc binaries; musl distros cannot run them.
  if ls /lib/ld-musl-*.so.1 >/dev/null 2>&1 \
    || (ldd --version 2>&1 | grep -qi musl); then
    die "musl-based Linux (e.g. Alpine) is not supported; a glibc distribution is required."
  fi

  if [ -r /etc/os-release ]; then
    # shellcheck disable=SC1091
    . /etc/os-release
    DISTRO_ID="${ID:-}"
    DISTRO_LIKE="${ID_LIKE:-}"
    DISTRO_NAME="${PRETTY_NAME:-${NAME:-Linux}}"
  fi

  local ids=" ${DISTRO_ID} ${DISTRO_LIKE} "
  case "$ids" in
    *" debian "*|*" ubuntu "*|*" linuxmint "*|*" pop "*|*" elementary "*|*" kali "*|*" raspbian "*)
      command -v apt-get >/dev/null 2>&1 && PM="apt-get" ;;
    *" fedora "*)
      command -v dnf >/dev/null 2>&1 && PM="dnf" || { command -v yum >/dev/null 2>&1 && PM="yum"; } ;;
    *" rhel "*|*" centos "*|*" rocky "*|*" almalinux "*|*" ol "*)
      command -v dnf >/dev/null 2>&1 && PM="dnf" || { command -v yum >/dev/null 2>&1 && PM="yum"; } ;;
    *" arch "*|*" archlinux "*|*" manjaro "*|*" endeavouros "*)
      command -v pacman >/dev/null 2>&1 && PM="pacman" ;;
    *" opensuse "*|*" suse "*|*" sles "*|*" sled "*)
      command -v zypper >/dev/null 2>&1 && PM="zypper" ;;
  esac

  # Fallback: trust whichever supported package manager is actually present.
  if [ -z "$PM" ]; then
    local candidate
    for candidate in apt-get dnf yum pacman zypper; do
      if command -v "$candidate" >/dev/null 2>&1; then
        PM="$candidate"
        break
      fi
    done
  fi
}

SUDO=""
detect_privilege_tool() {
  if [ "$(id -u)" -eq 0 ]; then
    SUDO=""
  elif command -v sudo >/dev/null 2>&1; then
    SUDO="sudo"
  elif command -v doas >/dev/null 2>&1; then
    SUDO="doas"
  fi
}

run_root() {
  if [ "$(id -u)" -eq 0 ]; then
    "$@"
  elif [ -n "$SUDO" ]; then
    "$SUDO" "$@"
  else
    die "Administrator privileges are required to install missing packages (install sudo or run as root)."
  fi
}

# ---- Package manager helpers ------------------------------------------------

REFRESHED=0
pm_refresh() {
  [ "$REFRESHED" -eq 1 ] && return 0
  REFRESHED=1
  [ -n "$PM" ] || return 0
  note "Refreshing package metadata ($PM)"
  case "$PM" in
    apt-get)
      run_root env DEBIAN_FRONTEND=noninteractive apt-get update -qq \
        || warn "apt-get update failed; trying cached package lists" ;;
    dnf)
      run_root dnf -q makecache || warn "dnf makecache failed; trying cached metadata" ;;
    yum)
      run_root yum -q makecache || warn "yum makecache failed; trying cached metadata" ;;
    pacman)
      run_root pacman -Sy --noconfirm >/dev/null \
        || warn "pacman -Sy failed; trying cached metadata" ;;
    zypper)
      run_root zypper --non-interactive --quiet refresh \
        || warn "zypper refresh failed; trying cached metadata" ;;
  esac
}

pkg_installed() {
  local p="$1"
  case "$PM" in
    apt-get) dpkg-query -W -f='${Status}' "$p" 2>/dev/null | grep -q "install ok installed" ;;
    dnf|yum|zypper) rpm -q "$p" >/dev/null 2>&1 ;;
    pacman) pacman -Q "$p" >/dev/null 2>&1 ;;
    *) return 1 ;;
  esac
}

pkg_available() {
  local p="$1"
  case "$PM" in
    apt-get) apt-cache show "$p" >/dev/null 2>&1 ;;
    dnf) dnf -q list --available "$p" >/dev/null 2>&1 ;;
    yum) yum -q list available "$p" >/dev/null 2>&1 ;;
    pacman) pacman -Si "$p" >/dev/null 2>&1 ;;
    zypper) zypper --non-interactive --quiet info "$p" >/dev/null 2>&1 ;;
    *) return 1 ;;
  esac
}

install_packages() {
  [ "$#" -gt 0 ] || return 0
  [ -n "$PM" ] || die "Missing packages ($*) but no supported package manager was found on $DISTRO_NAME."

  local requested=("$@") unique=() avail=() p seen=" "
  for p in "${requested[@]}"; do
    [ -n "$p" ] || continue
    case "$seen" in *" $p "*) continue ;; esac
    seen="$seen$p "
    pkg_installed "$p" && continue
    unique+=("$p")
  done
  [ "${#unique[@]}" -gt 0 ] || return 0

  pm_refresh
  for p in "${unique[@]}"; do
    pkg_available "$p" && avail+=("$p")
  done
  if [ "${#avail[@]}" -eq 0 ]; then
    warn "No installable package found for: ${unique[*]}"
    return 1
  fi

  note "Installing packages: ${avail[*]}"
  case "$PM" in
    apt-get) run_root env DEBIAN_FRONTEND=noninteractive apt-get install -y --no-install-recommends "${avail[@]}" ;;
    dnf) run_root dnf install -y "${avail[@]}" ;;
    yum) run_root yum install -y "${avail[@]}" ;;
    pacman) run_root pacman -S --noconfirm --needed "${avail[@]}" ;;
    zypper) run_root zypper --non-interactive install -y --no-recommends "${avail[@]}" ;;
  esac
  if command -v ldconfig >/dev/null 2>&1; then
    run_root ldconfig 2>/dev/null || true
  elif [ -x /sbin/ldconfig ]; then
    run_root /sbin/ldconfig 2>/dev/null || true
  fi
}

# Print package-name candidates (one per line) for the active package manager:
#   pick "<Debian/Ubuntu>" "<Fedora/RHEL>" "<Arch>" "<openSUSE>"
# Non-matching candidates are filtered against the manager's repository.
pick() {
  local apt="$1" dnf="$2" arch="$3" suse="$4"
  case "$PM" in
    apt-get) printf '%s\n' $apt ;;
    dnf|yum) printf '%s\n' $dnf ;;
    pacman) printf '%s\n' $arch ;;
    zypper) printf '%s\n' $suse ;;
  esac
}

qt_packages() {
  pick \
    "libqt6core6t64 libqt6core6 libqt6dbus6 libqt6gui6 libqt6network6 libqt6sql6 libqt6widgets6 libqt6concurrent6 libqt6svg6 libqt6opengl6 libqt6printsupport6 libqt6waylandclient6 libqt6wlshellintegration6 qt6-qpa-plugins qt6-wayland" \
    "qt6-qtbase qt6-qtbase-gui qt6-qtsvg qt6-qtwayland" \
    "qt6-base qt6-svg qt6-wayland" \
    "libQt6Core6 libQt6DBus6 libQt6Gui6 libQt6Network6 libQt6Sql6 libQt6Widgets6 libQt6Concurrent6 libQt6Svg6 libQt6OpenGL6 libQt6PrintSupport6 libQt6WaylandClient6 libQt6WlShellIntegration6 libQt6XcbQpa6"
}

xcb_packages() {
  pick \
    "libxcb1 libxcb-cursor0 libxcb-icccm4 libxcb-image0 libxcb-keysyms1 libxcb-render-util0 libxcb-util1 libxcb-glx0 libxcb-randr0 libxcb-render0 libxcb-shape0 libxcb-shm0 libxcb-sync1 libxcb-xfixes0 libxcb-xkb1 libxcb-xinput0 libxcb-xinerama0" \
    "libxcb xcb-util-cursor xcb-util-wm xcb-util-image xcb-util-keysyms xcb-util-renderutil xcb-util" \
    "libxcb xcb-util-cursor xcb-util-wm xcb-util-image xcb-util-keysyms xcb-util-renderutil xcb-util" \
    "libxcb1 libxcb-cursor0 libxcb-icccm4 libxcb-image0 libxcb-keysyms1 libxcb-render-util0 libxcb-util1"
}

soname_packages() {
  local s="$1"
  case "$s" in
    libGL.so.*|libGLX.so.*|libGLdispatch.so.*|libOpenGL.so.*)
      pick "libgl1 libglx0 libopengl0" "mesa-libGL libglvnd-glx" "libglvnd mesa" "libglvnd libGL1 libGLX0 libOpenGL0 Mesa-libGL1" ;;
    libEGL.so.*|libGLESv2.so.*)
      pick "libegl1" "mesa-libEGL libglvnd-egl" "libglvnd mesa" "libglvnd libEGL1 Mesa-libEGL1" ;;
    libxkbcommon.so.*)
      pick "libxkbcommon0" "libxkbcommon" "libxkbcommon" "libxkbcommon0" ;;
    libxkbcommon-x11.so.*)
      pick "libxkbcommon-x11-0" "libxkbcommon-x11" "libxkbcommon-x11" "libxkbcommon-x11-0" ;;
    libxcb-cursor.so.*)
      pick "libxcb-cursor0" "xcb-util-cursor" "xcb-util-cursor" "libxcb-cursor0 xcb-util-cursor" ;;
    libxcb-icccm.so.*)
      pick "libxcb-icccm4" "xcb-util-wm" "xcb-util-wm" "libxcb-icccm4" ;;
    libxcb-image.so.*)
      pick "libxcb-image0" "xcb-util-image" "xcb-util-image" "libxcb-image0" ;;
    libxcb-keysyms.so.*)
      pick "libxcb-keysyms1" "xcb-util-keysyms" "xcb-util-keysyms" "libxcb-keysyms1" ;;
    libxcb-render-util.so.*)
      pick "libxcb-render-util0" "xcb-util-renderutil" "xcb-util-renderutil" "libxcb-render-util0" ;;
    libxcb-util.so.*)
      pick "libxcb-util1" "xcb-util" "xcb-util" "libxcb-util1" ;;
    libxcb*.so.*)
      xcb_packages ;;
    libX11-xcb.so.*)
      pick "libx11-xcb1" "libX11-xcb" "libx11" "libX11-xcb1" ;;
    libX11.so.*)
      pick "libx11-6" "libX11" "libx11" "libX11-6" ;;
    libXext.so.*)
      pick "libxext6" "libXext" "libxext" "libXext6" ;;
    libXrender.so.*)
      pick "libxrender1" "libXrender" "libxrender" "libXrender1" ;;
    libXi.so.*)
      pick "libxi6" "libXi" "libxi" "libXi6" ;;
    libXfixes.so.*)
      pick "libxfixes3" "libXfixes" "libxfixes" "libXfixes3" ;;
    libXrandr.so.*)
      pick "libxrandr2" "libXrandr" "libxrandr" "libXrandr2" ;;
    libXcursor.so.*)
      pick "libxcursor1" "libXcursor" "libxcursor" "libXcursor1" ;;
    libXdamage.so.*)
      pick "libxdamage1" "libXdamage" "libxdamage" "libXdamage1" ;;
    libXcomposite.so.*)
      pick "libxcomposite1" "libXcomposite" "libxcomposite" "libXcomposite1" ;;
    libXtst.so.*)
      pick "libxtst6" "libXtst" "libxtst" "libXtst6" ;;
    libXau.so.*)
      pick "libxau6" "libXau" "libxau" "libXau6" ;;
    libXdmcp.so.*)
      pick "libxdmcp6" "libXdmcp" "libxdmcp" "libXdmcp6" ;;
    libSM.so.*)
      pick "libsm6" "libSM" "libsm" "libSM6" ;;
    libICE.so.*)
      pick "libice6" "libICE" "libice" "libICE6" ;;
    libfontconfig.so.*)
      pick "libfontconfig1" "fontconfig" "fontconfig" "libfontconfig1" ;;
    libfreetype.so.*)
      pick "libfreetype6" "freetype" "freetype2" "libfreetype6" ;;
    libexpat.so.*)
      pick "libexpat1" "expat" "expat" "libexpat1" ;;
    libpng16.so.*|libpng*.so.*)
      pick "libpng16-16t64 libpng16-16" "libpng" "libpng" "libpng16-16" ;;
    libharfbuzz.so.*)
      pick "libharfbuzz0b" "harfbuzz" "harfbuzz" "libharfbuzz0" ;;
    libgraphite2.so.*)
      pick "libgraphite2-3" "graphite2" "graphite2" "libgraphite2-3" ;;
    libbrotli*.so.*)
      pick "libbrotli1" "brotli" "brotli" "libbrotlidec1 libbrotlicommon1 libbrotli1" ;;
    libbz2.so.*)
      pick "libbz2-1.0" "bzip2-libs" "bzip2" "libbz2-1" ;;
    libz.so.*)
      pick "zlib1g" "zlib-ng-compat zlib" "zlib" "libz1" ;;
    libzstd.so.*)
      pick "libzstd1" "libzstd" "zstd" "libzstd1" ;;
    libpcre2-*.so.*)
      pick "libpcre2-8-0" "pcre2" "pcre2" "libpcre2-8-0" ;;
    libglib-2.0.so.*|libgio-2.0.so.*|libgobject-2.0.so.*|libgmodule-2.0.so.*|libgthread-2.0.so.*)
      pick "libglib2.0-0t64 libglib2.0-0" "glib2" "glib2" "libglib-2_0-0" ;;
    libffi.so.*)
      pick "libffi8 libffi7" "libffi" "libffi" "libffi8" ;;
    libdbus-1.so.*)
      pick "libdbus-1-3" "dbus-libs" "dbus" "libdbus-1-3" ;;
    libblkid.so.*)
      pick "libblkid1" "libblkid" "util-linux-libs" "libblkid1" ;;
    libmount.so.*)
      pick "libmount1" "libmount" "util-linux-libs" "libmount1" ;;
    libcap.so.*)
      pick "libcap2" "libcap" "libcap" "libcap2" ;;
    libselinux.so.*)
      pick "libselinux1" "libselinux" "libselinux" "libselinux1" ;;
    libsystemd.so.*)
      pick "libsystemd0" "systemd-libs" "systemd-libs" "libsystemd0" ;;
    libudev.so.*)
      pick "libudev1" "systemd-libs" "systemd-libs" "libudev1" ;;
    libatomic.so.*)
      pick "libatomic1" "libatomic" "gcc-libs" "libatomic1" ;;
    libgcc_s.so.*)
      pick "libgcc-s1" "libgcc" "gcc-libs" "libgcc_s1" ;;
    libstdc++.so.*)
      pick "libstdc++6" "libstdc++" "gcc-libs" "libstdc++6" ;;
    libcom_err.so.*)
      pick "libcom-err2" "libcom_err" "e2fsprogs" "libcom_err2" ;;
    libkrb5.so.*)
      pick "libkrb5-3" "krb5-libs" "krb5" "libkrb5-3" ;;
    libk5crypto.so.*)
      pick "libk5crypto3" "krb5-libs" "krb5" "libk5crypto3" ;;
    libkrb5support.so.*)
      pick "libkrb5support0" "krb5-libs" "krb5" "libkrb5support0" ;;
    libkeyutils.so.*)
      pick "libkeyutils1" "keyutils-libs" "keyutils" "libkeyutils1" ;;
    libgssapi_krb5.so.*)
      pick "libgssapi-krb5-2" "krb5-libs" "krb5" "libgssapi_krb5-2" ;;
    libwayland-client.so.*)
      pick "libwayland-client0" "libwayland-client" "wayland" "libwayland-client0" ;;
    libwayland-cursor.so.*)
      pick "libwayland-cursor0" "libwayland-cursor" "wayland" "libwayland-cursor0" ;;
    libwayland-egl.so.*)
      pick "libwayland-egl1" "libwayland-egl" "wayland" "libwayland-egl1" ;;
    libdrm.so.*)
      pick "libdrm2" "libdrm" "libdrm" "libdrm2" ;;
    libgbm.so.*)
      pick "libgbm1" "mesa-libgbm" "mesa" "libgbm1" ;;
    libxshmfence.so.*)
      pick "libxshmfence1" "libxshmfence" "libxshmfence" "libxshmfence1" ;;
    libvulkan.so.*)
      pick "libvulkan1" "vulkan-loader" "vulkan-icd-loader" "libvulkan1" ;;
    libcups.so.*)
      pick "libcups2t64 libcups2" "cups-libs" "libcups" "libcups2" ;;
    libavahi-client.so.*)
      pick "libavahi-client3t64 libavahi-client3" "avahi-libs" "avahi" "libavahi-client3" ;;
    libavahi-common.so.*)
      pick "libavahi-common3t64 libavahi-common3" "avahi-libs" "avahi" "libavahi-common3" ;;
    libgnutls.so.*)
      pick "libgnutls30t64 libgnutls30" "gnutls" "gnutls" "libgnutls30" ;;
    libhogweed.so.*)
      pick "libhogweed6t64 libhogweed6" "nettle" "nettle" "libhogweed6" ;;
    libnettle.so.*)
      pick "libnettle8t64 libnettle8" "nettle" "nettle" "libnettle8" ;;
    libgmp.so.*)
      pick "libgmp10" "gmp" "gmp" "libgmp10" ;;
    libtasn1.so.*)
      pick "libtasn1-6" "libtasn1" "libtasn1" "libtasn1-6" ;;
    libidn2.so.*)
      pick "libidn2-0" "libidn2" "libidn2" "libidn2-0" ;;
    libunistring.so.*)
      pick "libunistring5 libunistring2" "libunistring" "libunistring" "libunistring5" ;;
    libp11-kit.so.*)
      pick "libp11-kit0" "p11-kit" "p11-kit" "libp11-kit0" ;;
    libssl.so.*|libcrypto.so.*)
      pick "libssl3t64 libssl3" "openssl-libs" "openssl" "libopenssl3" ;;
    libQt6*)
      qt_packages ;;
    *)
      echo "" ;;
  esac
}

# ---- OS detection / tools ---------------------------------------------------

banner
detect_os
detect_privilege_tool
note "Manifest: $MANIFEST_URL"
note "Detected: $DISTRO_NAME${PM:+ (package manager: $PM)}"
[ -n "$PM" ] || warn "No supported package manager found; only already-installed libraries can be used."

tmp="$(mktemp -d)"
trap 'rm -rf "$tmp"' EXIT

# Make sure download and .deb extraction tools exist before we need them.
if ! command -v curl >/dev/null 2>&1; then
  note "curl is missing; installing it"
  install_packages curl || die "curl is required and could not be installed automatically."
fi
command -v curl >/dev/null 2>&1 || die "curl is required."

if ! command -v dpkg-deb >/dev/null 2>&1 \
  && { ! command -v ar >/dev/null 2>&1 || ! command -v tar >/dev/null 2>&1; }; then
  case "$PM" in
    apt-get) install_packages dpkg || install_packages binutils tar || true ;;
    dnf|yum|zypper) install_packages dpkg binutils tar || install_packages binutils tar || true ;;
    pacman) install_packages binutils tar || true ;;
    *) install_packages binutils tar || true ;;
  esac
fi
if ! command -v dpkg-deb >/dev/null 2>&1 \
  && { ! command -v ar >/dev/null 2>&1 || ! command -v tar >/dev/null 2>&1; }; then
  die "Need dpkg-deb or both ar and tar to extract the package, and they could not be installed."
fi

note "Fetching the release manifest"
curl -fsSL --retry 3 -o "$tmp/manifest.json" "$MANIFEST_URL"

# The manifest is small, stable JSON; avoid a jq/python dependency.
url="$(grep -o 'https://[^"]*\.deb' "$tmp/manifest.json" | head -n 1 || true)"
version="$(grep -o '"version": *"[^"]*"' "$tmp/manifest.json" | head -n 1 | cut -d '"' -f 4 || true)"
version="${version:-latest}"
[ -n "$url" ] || die "No Linux package found in the update manifest."

dest="$PREFIX/opt/lazycoder/$version"
note "Installing LazyCode CLI $version"
mkdir -p "$dest"
if [ -t 2 ]; then
  curl -fL --retry 3 --progress-bar -o "$tmp/app.deb" "$url"
else
  curl -fsSL --retry 3 -o "$tmp/app.deb" "$url"
fi

extract_deb() {
  local deb="$1" into="$2"
  if command -v dpkg-deb >/dev/null 2>&1; then
    dpkg-deb -x "$deb" "$into"
    return 0
  fi
  local unpack="$tmp/unpack"
  mkdir -p "$unpack"
  (cd "$unpack" && ar x "$deb")
  local member
  member="$(find "$unpack" -maxdepth 1 -name 'data.tar.*' -print -quit)"
  [ -n "$member" ] || die "Could not find the data archive inside the .deb package."
  tar -xf "$member" -C "$into"
}
extract_deb "$tmp/app.deb" "$dest"

# ---- Qt / runtime dependency check -----------------------------------------

# List missing shared libraries (SONAMEs) for the extracted binaries, their
# bundled Qt libraries, and the essential Qt plugins. Optional plugins (help,
# designer, non-sqlite SQL drivers, GTK theme, network-manager) are skipped so
# we do not pull in unrelated desktop stacks.
missing_sonames() {
  local root="$1"
  local lib="$root/usr/lib/x86_64-linux-gnu"
  local plugins="$lib/qt6/plugins"
  local -a files=()
  local f

  for f in "$root/usr/bin/lazycoder-cli" "$root/usr/bin/lazycoder"; do
    [ -f "$f" ] && files+=("$f")
  done
  if [ -d "$plugins" ]; then
    while IFS= read -r -d '' f; do
      files+=("$f")
    done < <(find "$plugins" -type f -name '*.so' \( \
        -path '*/platforms/*' \
        -o -path '*/xcbglintegrations/*' \
        -o -path '*/wayland-shell-integration/*' \
        -o -path '*/wayland-graphics-integration-client/*' \
        -o -path '*/imageformats/*' \
        -o -path '*/iconengines/*' \
        -o -path '*/tls/*' \
        -o -path '*/sqldrivers/libqsqlite.so' \
        -o -path '*/networkinformation/libqglib.so' \
      \) -print0 2>/dev/null)
  fi
  [ "${#files[@]}" -gt 0 ] || return 0

  local missing_file="$tmp/missing-libs.txt"
  : > "$missing_file"
  for f in "${files[@]}"; do
    LD_LIBRARY_PATH="$lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}" \
      ldd "$f" 2>/dev/null \
      | awk '/not found/ {print $1}' >> "$missing_file" || true
  done
  sort -u "$missing_file" | sed '/^$/d'
}

soname_present() {
  local s="$1"
  if command -v ldconfig >/dev/null 2>&1; then
    ldconfig -p 2>/dev/null | grep -qF " $s " && return 0
  elif [ -x /sbin/ldconfig ]; then
    /sbin/ldconfig -p 2>/dev/null | grep -qF " $s " && return 0
  fi
  local d
  for d in /lib /usr/lib /lib64 /usr/lib64 /lib/*-linux-gnu /usr/lib/*-linux-gnu; do
    [ -e "$d/$s" ] && return 0
  done
  return 1
}

ensure_runtime_dependencies() {
  local root="$1"
  local attempt soname p pkg
  local -a missing=() pkgs=()

  # Qt TLS backend loads OpenSSL at runtime, so ldd may not report it.
  local -a extra_sonames=(libssl.so.3 libcrypto.so.3)

  for attempt in 1 2; do
    mapfile -t missing < <(missing_sonames "$root")
    for soname in "${extra_sonames[@]}"; do
      if ! soname_present "$soname"; then
        missing+=("$soname")
      fi
    done

    if [ "${#missing[@]}" -eq 0 ]; then
      ok "Qt and runtime libraries are present"
      return 0
    fi

    if [ "$attempt" -eq 2 ]; then
      break
    fi

    note "Missing libraries: ${missing[*]}"
    pkgs=()
    for soname in "${missing[@]}"; do
      while IFS= read -r pkg; do
        [ -n "$pkg" ] && pkgs+=("$pkg")
      done < <(soname_packages "$soname")
    done

    # No bundled Qt plugins and no system ones: install Qt platform plugins.
    if [ ! -e "$root/usr/lib/x86_64-linux-gnu/qt6/plugins/platforms/libqxcb.so" ] \
      && ! ls /usr/lib/*/qt6/plugins/platforms/libqxcb.so >/dev/null 2>&1; then
      note "Qt platform plugins not found; installing Qt runtime packages"
      while IFS= read -r pkg; do
        [ -n "$pkg" ] && pkgs+=("$pkg")
      done < <(qt_packages)
    fi

    if [ "${#pkgs[@]}" -eq 0 ]; then
      warn "Could not map the missing libraries to distribution packages: ${missing[*]}"
      break
    fi
    install_packages "${pkgs[@]}" || true
  done

  mapfile -t missing < <(missing_sonames "$root")
  if [ "${#missing[@]}" -gt 0 ]; then
    die "Still missing runtime libraries after installation: ${missing[*]}. Install the Qt6/X11 runtime packages manually and rerun."
  fi
  ok "Qt and runtime libraries are present"
}

ensure_runtime_dependencies "$dest"

mkdir -p "$PREFIX/bin"
ln -sfn "$dest" "$PREFIX/opt/lazycoder/current"
# The CLI is launched as `lazycode`; drop the old duplicate name if present.
rm -f "$PREFIX/bin/lazycoder-cli"
wrapper="$PREFIX/bin/lazycode"
wrapper_tmp="$wrapper.new.$$"
cat > "$wrapper_tmp" <<'EOF'
#!/usr/bin/env bash
# LazyCode CLI launcher (installed by install-cli.sh)
root="$(dirname "$(readlink -f "$0")")/../opt/lazycoder/current"
lib="$root/usr/lib/x86_64-linux-gnu"
if [ -d "$lib" ]; then
  export LD_LIBRARY_PATH="$lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
fi
if [ -d "$lib/qt6/plugins" ]; then
  export QT_PLUGIN_PATH="$lib/qt6/plugins${QT_PLUGIN_PATH:+:$QT_PLUGIN_PATH}"
fi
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
