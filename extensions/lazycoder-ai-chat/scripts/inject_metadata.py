#!/usr/bin/env python3
"""Append the lazycoder.metadata custom section to an extension WASM module."""
import json
import sys
from pathlib import Path

METADATA = {
    "id": "lazycoder-ai-chat",
    "name": "LazyCoder AI Chat",
    "capabilities": [
        {
            "kind": "ai_chat",
            "placement": "right-dock",
            "scope": "workspace",
            "theme": "desktop",
        }
    ],
    "contributes": {
        "ai_chat": {
            "placement": "right-dock",
            "scope": "workspace",
            "theme": "desktop",
        }
    },
}


def uleb(value: int) -> bytes:
    out = bytearray()
    while True:
        byte = value & 0x7F
        value >>= 7
        if value:
            byte |= 0x80
        out.append(byte)
        if not value:
            return bytes(out)


def main() -> int:
    if len(sys.argv) != 2:
        print("usage: inject_metadata.py extension.wasm", file=sys.stderr)
        return 2
    path = Path(sys.argv[1])
    data = path.read_bytes()
    name = b"lazycoder.metadata"
    payload = uleb(len(name)) + name + json.dumps(METADATA, separators=(",", ":")).encode()
    section = b"\x00" + uleb(len(payload)) + payload
    # Keep rebuilds idempotent if the section was already appended.
    if b"lazycoder.metadata" in data:
        print("metadata section already present")
        return 0
    path.write_bytes(data + section)
    print(f"appended lazycoder.metadata ({len(payload)} bytes) to {path}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
