#!/usr/bin/env python3
"""Prepare the bundled LangChain runtime (standalone CPython + packages).

Downloads a pinned python-build-standalone CPython, verifies its checksum,
extracts it and installs the pinned LangChain packages into it. The result is
a self-contained directory that CMake installs to share/lazycoder and the app
runs instead of the system Python.

Run it on the platform you are packaging for (the interpreter must be
executable to install packages into it):

    python3 scripts/prepare-langchain-runtime.py --output build/langchain-runtime

The archive is cached between runs; pass --archive to reuse a local file.
"""
import argparse
import hashlib
import json
import os
import platform
import shutil
import subprocess
import sys
import tarfile
import tempfile
import urllib.request
from pathlib import Path

SCRIPT_DIR = Path(__file__).resolve().parent


def detect_platform() -> str:
    machine = platform.machine().lower()
    arch = {"amd64": "x86_64", "x86_64": "x86_64", "arm64": "arm64", "aarch64": "arm64"}.get(
        machine, machine
    )
    if sys.platform.startswith("linux"):
        return "linux-%s" % arch
    if sys.platform in ("win32", "cygwin"):
        return "windows-%s" % arch
    if sys.platform == "darwin":
        return "macos-%s" % arch
    return "%s-%s" % (sys.platform, arch)


def host_matches(target: str) -> bool:
    host = detect_platform()
    return host.split("-")[0] == target.split("-")[0]


def sha256_of(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as handle:
        for block in iter(lambda: handle.read(1024 * 1024), b""):
            digest.update(block)
    return digest.hexdigest()


def download(url: str, destination: Path) -> None:
    print("downloading %s" % url, flush=True)
    destination.parent.mkdir(parents=True, exist_ok=True)
    with urllib.request.urlopen(url) as response, destination.open("wb") as out:
        shutil.copyfileobj(response, out)


def extract(archive: Path, destination: Path) -> None:
    destination.mkdir(parents=True, exist_ok=True)
    with tarfile.open(archive, "r:gz") as tar:
        try:
            tar.extractall(destination, filter="data")  # Python 3.12+
        except TypeError:
            tar.extractall(destination)


def run(command, **kwargs) -> subprocess.CompletedProcess:
    print("+ %s" % " ".join(str(part) for part in command), flush=True)
    return subprocess.run(command, check=True, **kwargs)


def directory_size(path: Path) -> int:
    total = 0
    for entry in path.rglob("*"):
        try:
            if entry.is_file() and not entry.is_symlink():
                total += entry.stat().st_size
        except OSError:
            pass
    return total


def prune(output: Path, packages_installed: bool) -> None:
    """Drop docs, headers and build tooling that are never used at runtime."""
    python_root = output / "python"
    for relative in ("include", "share/man", "lib/python*/idlelib", "lib/python*/turtledemo",
                     "lib/python*/tkinter"):
        for path in python_root.glob(relative):
            shutil.rmtree(path, ignore_errors=True)
    for path in (python_root / "lib").glob("python*/lib-dynload/_tkinter*"):
        path.unlink(missing_ok=True)
    if not packages_installed:
        return
    site_packages = next((python_root / "lib").glob("python*/site-packages"), None)
    if not site_packages:
        return
    for pattern in ("pip", "pip-*", "setuptools", "setuptools-*", "wheel", "wheel-*",
                    "pkg_resources", "_distutils_hack", "distutils-precedence.pth"):
        for entry in site_packages.glob(pattern):
            if entry.is_dir():
                shutil.rmtree(entry, ignore_errors=True)
            else:
                entry.unlink(missing_ok=True)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", default="build/langchain-runtime",
                        help="destination directory (default: build/langchain-runtime)")
    parser.add_argument("--platform", default=None,
                        help="target platform key from the manifest (default: this host)")
    parser.add_argument("--manifest", default=str(SCRIPT_DIR / "langchain-runtime.json"))
    parser.add_argument("--requirements", default=str(SCRIPT_DIR / "langchain-requirements.txt"))
    parser.add_argument("--archive", default=None,
                        help="reuse an already downloaded python-build-standalone tarball")
    parser.add_argument("--cache-dir", default=None,
                        help="where downloaded archives are kept between runs")
    parser.add_argument("--skip-packages", action="store_true",
                        help="only unpack the interpreter, do not pip install")
    parser.add_argument("--force", action="store_true",
                        help="delete an existing output directory first")
    args = parser.parse_args()

    target = args.platform or detect_platform()
    manifest = json.loads(Path(args.manifest).read_text(encoding="utf-8"))
    entry = manifest.get("platforms", {}).get(target)
    if not entry:
        print("error: no pinned runtime for %r. Supported: %s"
              % (target, ", ".join(sorted(manifest.get("platforms", {})))),
              file=sys.stderr)
        return 1

    output = Path(args.output).resolve()
    if output.exists() and args.force:
        shutil.rmtree(output)

    if args.archive:
        archive = Path(args.archive).resolve()
    else:
        cache = Path(args.cache_dir or (Path(tempfile.gettempdir()) / "lazycoder-langchain-runtime"))
        archive = cache / entry["url"].rsplit("/", 1)[-1].replace("%2B", "+")
        if not archive.exists():
            download(entry["url"], archive)
    if not archive.is_file():
        print("error: archive not found: %s" % archive, file=sys.stderr)
        return 1

    print("verifying %s" % archive.name, flush=True)
    actual = sha256_of(archive)
    if actual != entry["sha256"]:
        print("error: checksum mismatch for %s\n  expected %s\n  got      %s"
              % (archive, entry["sha256"], actual), file=sys.stderr)
        return 1

    interpreter = output / entry["interpreter"]
    if not interpreter.is_file():
        print("extracting CPython %s into %s" % (manifest.get("pythonVersion"), output), flush=True)
        extract(archive, output)
    if not interpreter.is_file():
        print("error: interpreter missing after extraction: %s" % interpreter, file=sys.stderr)
        return 1

    if not args.skip_packages:
        if not host_matches(target):
            print("error: cannot install packages for %r from this host (%r). Run this "
                  "step on the target OS." % (target, detect_platform()), file=sys.stderr)
            return 1
        env = dict(os.environ)
        env["PYTHONNOUSERSITE"] = "1"
        env["PIP_NO_INPUT"] = "1"
        probe = subprocess.run([str(interpreter), "-m", "pip", "--version"],
                               stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, env=env)
        if probe.returncode != 0:
            run([str(interpreter), "-m", "ensurepip", "--upgrade"], env=env)
        run([str(interpreter), "-m", "pip", "install", "--no-cache-dir",
             "--disable-pip-version-check", "-r", str(Path(args.requirements).resolve())],
            env=env)

    prune(output, packages_installed=not args.skip_packages)
    size = directory_size(output)
    print("runtime ready: %s (%d files, %.1f MiB)"
          % (output, sum(1 for _ in output.rglob("*")), size / (1024 * 1024)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
