# Evidence

Small, human-readable extracts retained for auditability. No original
application code or binary is stored here.

| File | Source |
| --- | --- |
| `original-control.txt` | `dpkg-deb -e Qoder-linux-amd64.deb` → `control` |
| `original-desktop-entry.txt` | Payload `/usr/share/applications/qoder.desktop` |
| `original-artifact.sha256` | SHA-256 of the untouched input `.deb` |

The full extraction, recovered module trees and analysis maps live outside this
reconstruction folder (see `REVERSE_ENGINEERING_REPORT.md`). The only original
asset bundled with the app is the product icon (`assets/icon.png`), used to
identify the reconstruction.
