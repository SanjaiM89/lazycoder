#!/usr/bin/env python3
"""Publish build artifacts as a GitHub Release and point the update manifest
at the release assets.

Usage (from the app repo root, GH_TOKEN or logged-in gh required):
  python3 scripts/publish-github-release.py --version 0.10.1 \
      --artifacts <dir-with-.deb/.AppImage/.tar.gz/.exe> --notes release-notes/0.10.1.md \
      [--severity normal|critical]

The update host worker serves manifest.json from the latest release's
manifest.json asset, so publishing needs no Cloudflare credentials.
Existing manifest entries for other platforms/formats are preserved.
"""
import argparse
import datetime
import hashlib
import json
import subprocess
import sys
import urllib.request
from pathlib import Path

HOST_MANIFEST_URL = "https://lazychatapp.lazyconverter.space/updates/manifest.json"

FORMATS = [
    (".AppImage", "linux", "appimage"),
    (".tar.gz", "linux", "tar.gz"),
    (".deb", "linux", "deb"),
    (".exe", "windows", "exe"),
]


def run(args, check=True):
    res = subprocess.run(args, capture_output=True, text=True)
    if check and res.returncode != 0:
        sys.exit(f"command failed: {' '.join(args)}\n{res.stdout}\n{res.stderr}")
    return res


def sha256_of(path: Path) -> str:
    h = hashlib.sha256()
    with open(path, "rb") as fh:
        for chunk in iter(lambda: fh.read(1024 * 1024), b""):
            h.update(chunk)
    return h.hexdigest()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--version", required=True)
    ap.add_argument("--artifacts", required=True)
    ap.add_argument("--notes")
    ap.add_argument("--severity", default="normal")
    args = ap.parse_args()

    repo = run(["gh", "repo", "view", "--json", "nameWithOwner", "--jq", ".nameWithOwner"]).stdout.strip()
    tag = f"v{args.version}"
    artifacts_dir = Path(args.artifacts)
    files = []
    for suffix, platform, fmt in FORMATS:
        matches = sorted(artifacts_dir.glob(f"*{suffix}")) if suffix != ".tar.gz" else sorted(artifacts_dir.glob("*.tar.gz"))
        for f in matches:
            files.append((f, platform, fmt))
    if not files:
        sys.exit("no artifacts found")

    notes_text = Path(args.notes).read_text() if args.notes and Path(args.notes).exists() else f"Release {args.version}"
    notes_path = Path(args.notes) if args.notes and Path(args.notes).exists() else None
    if notes_path is None:
        notes_path = artifacts_dir / ".release-notes.md"
        notes_path.write_text(notes_text)

    exists = run(["gh", "release", "view", tag], check=False).returncode == 0
    paths = [str(f) for f, _, _ in files]
    if exists:
        run(["gh", "release", "upload", tag, *paths, "--clobber"])
    else:
        run(["gh", "release", "create", tag, "--title", f"LazyCoder {args.version}",
             "--notes-file", str(notes_path), *paths])

    assets = json.loads(run(["gh", "api", f"repos/{repo}/releases/tags/{tag}",
                             "--jq", ".assets"]).stdout)
    url_by_name = {a["name"]: a["browser_download_url"] for a in assets}

    try:
        with urllib.request.urlopen(HOST_MANIFEST_URL, timeout=20) as r:
            manifest = json.load(r)
    except Exception:
        manifest = {"platforms": {}}
    manifest.setdefault("platforms", {})
    now = datetime.datetime.now(datetime.timezone.utc).isoformat().replace("+00:00", "Z")
    for f, platform, fmt in files:
        url = url_by_name.get(f.name)
        if not url:
            sys.exit(f"asset URL missing for {f.name}")
        entry = {
            "format": fmt,
            "arch": "amd64",
            "size": f.stat().st_size,
            "sha256": sha256_of(f),
            "parts": [url],
            "publishedAt": now,
        }
        kept = [e for e in manifest["platforms"].get(platform, []) if e.get("format") != fmt]
        manifest["platforms"][platform] = [entry, *kept]
        print(f"published {platform}/{fmt}: {f.name} sha256 {entry['sha256'][:12]}…")
    manifest["version"] = args.version
    manifest["severity"] = "critical" if args.severity == "critical" else "normal"
    manifest["publishedAt"] = now
    manifest["notes"] = notes_text
    manifest.pop("tokenUrl", None)  # GitHub release assets are public; no token flow

    out = artifacts_dir / "manifest.json"
    out.write_text(json.dumps(manifest, indent=2) + "\n")
    run(["gh", "release", "upload", tag, str(out), "--clobber"])
    print(f"manifest uploaded to release {tag} (served by the update host worker)")


if __name__ == "__main__":
    main()
