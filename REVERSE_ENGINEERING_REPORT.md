# Reverse-engineering report — Qoder 0.6.2 for Linux

**Target:** `Qoder-linux-amd64.deb`
**Product:** Qoder — "Agent workbench for human and AI software teams"
**Package version:** `1:0.6.2`, amd64
**Artifact size:** 318,451,792 bytes
**SHA-256:** `29fb6bebafd9a0688ef8867e49184a8cd5118844e02dbd1020824310e61d6812`
**Result:** an independent, buildable reconstruction in this folder.

---

## 1. Executive summary

The shipped package is an Electron desktop application. Its payload contains a
264 MB Electron runtime under `/opt/Qoder` and a 190 MB `app.asar`. The asar
holds 6,258 files: a minified main process, a preload bridge, a React renderer
split into hundreds of chunks, localization data and 11 bundled extensions. No
original TypeScript, source maps for application code, comments or symbol names
are shipped.

Reverse engineering proceeded in three passes:

1. **Byte-exact extraction** — package metadata, payload, asar contents and
   extension manifests, with hashes preserved.
2. **Code recovery** — 622 script bundles were decompiled with Wakaru under REA
   (`rea-agents` 7.0.0), producing 6,263 modules with provenance and source maps,
   then laid out as a readable tree (`src/` outside this folder).
3. **Surface mapping and reconstruction** — IPC channels, preload methods,
   endpoints, windows, stores and UI states were mapped; the observable product
   surface was then reimplemented from scratch in this folder.

The reconstruction reproduces the product's shape and core local workflows —
workspace opening, file browsing, persistent chat with streaming, settings,
command palette, themes, frameless window — against any OpenAI-compatible
endpoint. It does not reproduce the vendor cloud agent, accounts, extensions,
marketplace or auto-update, and says so rather than faking them.

## 2. Artifact and package facts

| Field | Value |
| --- | --- |
| Package | `qoder` |
| Version | `1:0.6.2` |
| Architecture | amd64 |
| Installed size (control) | 853,674 KB |
| Maintainer / vendor | Qoder `<support@qoder.com>` |
| Homepage | `https://qoder.com` |
| Runtime | Electron (frameless Chromium window) |
| App entry | `./out/main/index.js`, `"type": "module"` |
| Icons | `hicolor/512x512/apps/qoder.png` |
| Desktop entry | `/usr/share/applications/qoder.desktop` |
| Payload root | `/opt/Qoder` |
| `app.asar` | 190 MB, 6,258 files |
| Extensions | 11 app plugins under `resources/extensions` |

The original `.deb` was never modified. All work used copies extracted with
`dpkg-deb -x` / `dpkg-deb -e`. Package integrity was verified before and after
the investigation.

## 3. Method

### 3.1 Package extraction

```bash
sha256sum Qoder-linux-amd64.deb
dpkg-deb -e Qoder-linux-amd64.deb decompiled/control
dpkg-deb -x Qoder-linux-amd64.deb decompiled/deb
```

The control metadata, maintainer scripts, desktop entry, icon and payload were
retained separately. `app.asar` was unpacked with the Electron asar format;
`app.asar.unpacked` was preserved for native resources.

### 3.2 JavaScript recovery

REA (`rea-agents` 7.0.0) drove Wakaru (1.14.0) over the application and extension
bundles. The pipeline produced, per bundle, a module directory, `manifest.json`,
source maps and `provenance.json` recording byte ranges in the input. The
recovered corpus was then normalized into a reading tree with stable file names
and rewritten relative imports.

Recovered volume:

| Metric | Count |
| --- | --- |
| Script bundles | 622 |
| Recovered modules | 6,263 |
| Recovered JavaScript | ~172.6 MB |
| IPC channel constants | 953 |
| Preload bridge methods | 449 |
| Referenced endpoints | 140 |
| Bundled extensions | 11 |

The recovered trees are evidence. They are not included in this reconstruction
and are not imported by it.

### 3.3 Surface mapping

Static analysis of the recovered modules and the preload bridge produced:

- `analysis/ipc-channels.tsv` — 953 channel constants and their strings
- `analysis/preload-bridge.tsv` — 449 `window.qoderDesktop` methods mapped to
  channels
- `analysis/endpoints.tsv` — 140 HTTPS endpoints
- `analysis/plugins.tsv` — 11 extensions with entry points and permissions
- `analysis/bundles.tsv` — 622 bundles by size

These maps defined the functional vocabulary of the product: settings, model
providers, workspace/file operations, chat sessions, window controls, menus,
extension host and account/license calls.

### 3.4 Runtime inspection of the shipped app

The extracted Electron binary was launched read-only on the test display with a
temporary profile (`XDG_CONFIG_HOME` under `/tmp`), so no user data or account
was involved, and exposed through `--remote-debugging-port`. The signed-out
welcome screen was then inspected over CDP with Playwright: DOM tree, bounding
boxes, computed styles, design-token custom properties, hover and focus states.
No sign-in, network request, account or licence flow was performed.

The captured reference (691x447 CSS px viewport, card 690x446 at the centre)
gives exact values for the one screen the shipped app exposes without an
account: card radius 12 and background `#222523`, a 338 px copy column with
40/24/24/36 padding, 38 px logo, 20/32 title, 13/20 tertiary description, a
216x28 pill sign-in button in `#4d9c61` (hover `#62ad78`), a 54x28 language pill
with a `#363c37` border, a 352 px artwork column whose 336x414 poster frame
carries a 336x382 looping video, and a `#191b1a` page background. These values
are now the default dark palette and welcome layout of the reconstruction; the
parity table lives in [docs/RECONSTRUCTION_MAP.md](docs/RECONSTRUCTION_MAP.md).

## 4. What the recovered code showed

### 4.1 Runtime shape

- Electron main process created a single frameless, resizable window with a
  custom title bar and persisted bounds.
- A preload script exposed a large, domain-grouped bridge; the renderer had no
  direct Node access.
- The renderer was a React application with a chat surface, file explorer,
  editor/viewer shell, settings, command palette and extension views.
- Chat used streamed provider responses with cancellation; conversations were
  stored locally.
- Account, license, model routing, remote indexing, extension host and update
  services were reachable from the main/preload surface.

### 4.2 Behavior selected for reconstruction

The reconstruction targets behavior that is local, observable and testable
without vendor infrastructure:

1. Launch with an optional workspace argument; remember window geometry.
2. Open a folder and browse it lazily; preview text files; search file names.
3. Hold chat sessions locally with generated titles and bounded history.
4. Stream answers from an OpenAI-compatible endpoint, with stop and partial
   persistence.
5. Attach the open file as context to the next message.
6. Configure endpoint, model, key, temperature, font size and theme; test the
   endpoint.
7. Provide a command palette and keyboard shortcuts for the same actions.

### 4.3 Deliberately excluded

Vendor login and licensing, the cloud agent protocol, model marketplace, remote
indexing, MCP tools, extension host, native helper and auto-update. Each depends
on vendor services or binaries that cannot be reproduced honestly from the
artifact. They are documented as non-goals, not stubbed with fake success.

## 5. Reconstruction design

The new codebase is organized around four boundaries:

- **Main process** (`src/main`) — Electron lifecycle and privileged services.
- **Preload** (`src/preload/preload.cjs`) — a small frozen bridge.
- **Renderer** (`src/renderer`) — buildless ES modules and CSS.
- **Shared** (`src/shared/channels.cjs`) — the IPC contract.

Services are independently unit-tested: SSE parsing, settings validation and
encryption adapter, conversation persistence, workspace confinement and the
chat client. The UI is exercised end-to-end in a real Electron window with a
mock OpenAI-compatible server. Details are in
[docs/RECONSTRUCTION_MAP.md](docs/RECONSTRUCTION_MAP.md) and
[docs/ARCHITECTURE.md](docs/ARCHITECTURE.md).

### Fidelity

| Dimension | Fidelity |
| --- | --- |
| Product identity and version | Same name, version `0.6.2`, same icon, same window role |
| Layout and chrome | Same regions: custom titlebar, activity rail, sidebar, main view, status bar |
| Core local workflows | Reimplemented and tested |
| Wire protocol | OpenAI-compatible SSE; verified with a local mock |
| IPC design | Same namespace vocabulary, reduced to the implemented surface |
| Storage format | New, documented JSON; not the vendor schema |
| Visual design | Default dark palette, typography, radii and the signed-out welcome composition measured from the shipped app; post-login surfaces are an independent interpretation |
| Extensions / vendor services | Absent by design |

## 6. Limitations and honesty notes

- **No original source.** The package contains minified JavaScript without
  application source maps, TypeScript or comments. Recovered names are synthetic
  where the bundle did not preserve one. No reconstructed file is a copy of
  original source.
- **Runtime execution was read-only and account-free.** The shipped binary was
  launched only to its signed-out welcome screen with a temporary profile for
  style capture (section 3.4). No sign-in, account, licence, model or network
  flow was used. Post-login behavior was inferred from recovered code, package
  metadata and the visible UI contract.
- **No vendor backend testing.** Endpoints were inventoried statically; no
  account, license or cloud-agent request was made.
- **Scope reduction is intentional.** Extension views, agent task views and
  marketplace states do not exist in the rebuild.
- **The rebuild is not a drop-in replacement.** It is a local workspace chat
  client with the same product shape, not a binary-compatible Qoder.
- **The vendor's public repositories do not contain the desktop app.** On
  2026-12-07 the QoderAI GitHub organization was checked: 51 public
  repositories, mostly Agent SDKs and samples (`qoder-agent-sdk-samples`,
  cloud-agents SDKs for TypeScript/Java/Go), the Qoder CLI GitHub Action,
  benchmarks, editor integrations (`Qoderian` for Obsidian), `better-harness`
  and changelog/homebrew tooling. None contains the Qoder desktop/IDE source or
  its design system, so the GitHub tree adds no shortcut to the 1:1 UI
  reconstruction. The MIT-licensed SDK samples were read only as behavioral
  reference for agent tool lifecycles; no code was copied from them.
- **Encryption caveat.** Electron `safeStorage` depends on a platform secret
  store. When unavailable, the app stores the key as plain JSON and the settings
  UI reflects the reduced guarantee.

## 7. Reproducibility

From this folder:

```bash
npm install
npm test
npm run test:e2e
npm run build
npm run test:packaged
npm run package:deb
npm run test:deb
```

The build is deterministic in structure: the app asar is assembled from `src`,
`assets` and a minimal `package.json`; the Electron 33.0.0 runtime is copied
from `node_modules`; no artifact from the original package is bundled.

Generated artifact hashes are recorded in `build/BUILD_INFO.json` and repeated
in [TEST_REPORT.md](TEST_REPORT.md).

## 8. Evidence locations (outside this folder)

| Path | Contents |
| --- | --- |
| `decompiled/control/` | Original control file, maintainer scripts and md5sums |
| `decompiled/deb/` | Byte-exact package payload |
| `decompiled/app/` | Unpacked `app.asar` |
| `decompiled/extensions/` | 11 bundled extensions |
| `rea_source/` | REA/Wakaru modules with provenance and source maps |
| `src/` (repository root) | Recovered reading tree, 6,263 modules |
| `source/` | 1:1 beautified bundles |
| `analysis/` | IPC, bridge, endpoint, plugin and bundle maps |
| `REVERSING_REPORT.md` | Original recovery report |

This reconstruction folder is self-contained and can be built without those
trees; they are needed only to audit the evidence trail.
