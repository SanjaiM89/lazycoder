# Reconstruction map

This document links observations from the shipped Qoder 0.6.2 package to the
modules in this repository. It is the traceability layer between the recovered
artifacts (outside this folder) and the new implementation.

## Evidence used

| Evidence | Observation | Where it influenced the rebuild |
| --- | --- | --- |
| `decompiled/control/control` | Package `qoder`, version `1:0.6.2`, Electron app in `/opt/Qoder`, vendor Qoder | Product identity, version string in `package.json` and status bar |
| `decompiled/app/package.json` | `name: qoder`, `version: 0.6.2`, `main: ./out/main/index.js`, `type: module` | ESM main process, version metadata |
| `decompiled/deb/usr/share/applications/qoder.desktop` | Frameless IDE entry point, `StartupWMClass=qoder`, editor MIME list | Desktop entry for the rebuilt package, categories, window class |
| Original window shell | Custom title bar, activity rail, sidebar, editor/chat area, status bar | Same layout regions and dark, low-contrast palette |
| Runtime inspection (CDP) | The shipped binary was launched read-only to its signed-out welcome screen with a temporary profile; DOM, computed styles, hover/focus states, geometry and design tokens were captured over the Chrome DevTools Protocol | Exact welcome composition, palette tokens, typography, radii, transitions and window controls |
| Recovered IPC channel list (953 channel constants) | Namespaces for settings, workspace, chat, sessions, menus, window controls | Typed subset in `src/shared/channels.cjs` |
| Recovered preload bridge (449 methods) | `contextBridge` API grouped by domain | Seven namespaces on `window.qoder` |
| Recovered renderer bundles | React UI, chat view, file tree, settings forms, command palette | Reimplemented as small vanilla ES modules; no React |
| Recovered main bundles | Session store, settings store, local workspace access, SSE client | Service boundaries and validation rules |
| Endpoint list (140 URLs) | OpenAI-style `/chat/completions` and `/models` usage among provider endpoints | `ChatService` wire format |
| Extension manifests (11 plugins) | Extension host and marketplace ship with the vendor app | Explicit non-goal; not emulated |

The original JavaScript was treated as evidence, not as a code base to copy.
No file from `decompiled/`, `rea_source/`, `src/` (the recovered reading tree),
`ts-src/` or `qoder-app/` is imported or bundled by this project.

## Mapping by concern

| Concern | Evidence pattern | Rebuild implementation |
| --- | --- | --- |
| Process split | Electron main + preload + sandboxed renderer | `src/main`, `src/preload/preload.cjs`, `src/renderer` |
| Frameless chrome | Custom minimize/maximize/close controls and draggable title bar | `index.html` title bar, `window:*` channels, `-webkit-app-region` CSS |
| Chat stream | Server-sent events, incremental deltas, abort support | `services/sse.js`, `services/chat.js`, `chat:chunk/done/error/abort` |
| Session history | Locally persisted conversations with generated titles | `services/conversations.js`, sidebar session list |
| Settings | API base URL, key, model, appearance controls | `services/settings.js`, settings modal, `safeStorage` adapter |
| Workspace | Folder open, tree listing, file read, filename search | `services/workspace.js`, `explorer.js`, file viewer |
| File context | Send selected file content with a prompt | "Ask about this file" chip and `context` payload in `chat:send` |
| Command palette | Filterable action list with keyboard navigation | `palette.js`, Ctrl+K |
| Themes | Dark and light variants | CSS custom properties, `theme` setting, theme toggle |

## Deliberate differences

| Area | Original (recovered evidence) | This rebuild | Reason |
| --- | --- | --- | --- |
| UI framework | React + large chunk graph | Vanilla ES modules | Keeps the reconstruction readable, buildless and independent |
| Code volume | 6,263 modules / 172.6 MB JS | ~3,700 lines including tests | New implementation of the observable surface, not a port |
| Agent backend | Vendor cloud agent, account/license, remote indexing | Any OpenAI-compatible endpoint; no vendor account | Vendor services are unavailable and out of scope |
| Extensions | Extension host + 11 bundled extensions + marketplace | None | Would require the original host and vendor APIs |
| Native helper | `qoder` native binary for system integration | Not included | Avoids shipping or invoking untrusted native code |
| Language | No TypeScript source shipped | Plain JavaScript (ESM/CJS) | TypeScript would imply original types that do not exist |
| Markdown | Rich renderer from the bundle | Safe subset (headings, lists, quotes, code, links) | Auditable and sufficient for chat |
| Persistence | Vendor-specific stores | JSON files with caps and atomic writes | Simple, inspectable, testable |
| Auto-update | `app-update.yml` present in the package | None | No update service; avoids network trust requirements |
| Vendor sign-in | OAuth-style browser confirmation against qoder.com | Explicit notice: connect a model or continue offline | Account service, licence checks and browser callback are out of scope and were not bypassed |

## Welcome screen parity

The signed-out screen is the one original surface that could be captured from
the shipped binary, so it was matched by measurement rather than by eye. The
reference was taken by launching the real app with a temporary profile (no
account involved) and reading the DOM and computed styles over CDP at a
691x447 CSS-px viewport. `tests/e2e/probe-auth.mjs` drives the rebuild at
1360x864 and reports the same properties; positions below are relative to the
card origin so the two viewports compare directly.

| Element | Original (runtime, CDP) | Rebuild (probe) |
| --- | --- | --- |
| Card | 690x446, 12 px radius, `#222523`, no border, no shadow | 690x446, 12 px radius, `#222523`, no border |
| Left column | 338x446, padding 40/24/24/36, gap 16 | 338x446, same padding and gap |
| Logo | 38x38 at (36,40), 16 px below | 38x38, same |
| Title | 278x32 at (36,102), 20/32, weight 500, `#d9dcd9` | 278x32, 20/32, weight 500 |
| Description | 218x40 at (36,142), 13/20, max 270, `#949d96` | 218x40, 13/20, max 270 |
| Sign-in button | 216x28 at (36,358), radius 16, `#4d9c61`, text `#080807`, hover `#62ad78` | 216x28, radius 16, `#4d9c61` |
| Language pill | 54x28, radius 16, border `#363c37`, weight 500 | 54x28, radius 16 |
| Footer links | 278x28 at y394, 12/16, `#b3bab4`, `space-between` | one row, 12 px, space-between |
| Art column | 352x446, padding 16 right-only | 352x446, same |
| Artwork frame | 336x414, 8 px radius, `#2d332e`, poster fills | 336x414, 8 px radius |
| Video overlay | 336x382, bottom-right, 8 px radius | 336x382, bottom-right |
| Window controls | minimize + close only, 28x28, gap 2, inset 4 | minimize + close, 28x28, gap 2, inset 4 |
| Palette | bg `#191b1a`, card `#222523`, border `#363c37`, text `#d9dcd9` / `#b3bab4` / `#949d96`, primary `#4d9c61`, accent `#73cd94` | same tokens in the default dark theme |

The art is the video shipped inside the original package
(`Login_video_0810-DZgVZdsL.mp4`, 672x896) with its poster frame
(`Login_poster_0810-Cp9ti7I7.webp`), played on a loop: the poster fills the
336x414 frame while the video overlays its bottom 336x382, exactly as in the
shipped DOM. The later CDN banner used by a newer vendor build was rejected
because it is not what this package renders.

## Fidelity matrix

| Capability | Status | Verification |
| --- | --- | --- |
| Launch, workspace argument, single instance | Implemented | E2E: app launches with `--workspace`; packaged and .deb smoke tests |
| Frameless window + controls | Implemented | Manual screenshot review; window IPC exercised by the UI |
| Chat streaming, abort, persistence | Implemented | 4 chat/SSE unit suites + E2E stream and restart |
| Settings + live endpoint test | Implemented | Unit validation; E2E "Connected · 2 models available" |
| API key protection | Implemented with platform caveat | Unit encryption/fallback tests; `safeStorage` used when available |
| Workspace listing, search, viewer | Implemented | Unit traversal/symlink/binary tests; E2E file open |
| File context attachment | Implemented | E2E asserts request body contains file text |
| Themes, palette, toasts | Implemented | E2E theme toggle + palette filter |
| Signed-out welcome screen | Implemented, measured 1:1 | `probe-auth.mjs` geometry and computed styles against the running shipped app (table above) |
| Vendor sign-in, account, licence | Not implemented | Notice + local-model path; documented non-goal |
| Vendor agent, marketplace, extensions | Not implemented | Documented non-goals |
| Auto-update, telemetry | Not implemented | Deliberate |

## Known unknowns

- No original TypeScript, source maps or comments exist in the artifact, so no
  reconstructed file can be claimed to match original source text.
- The vendor backend contract beyond the OpenAI-compatible surface was not
  exercised; login/license gating was not bypassed.
- The original app was launched only as far as the signed-out welcome screen
  to capture reference pixels. Signing in would require a vendor account, so no
  post-login original state was captured and no licence or auth check was
  bypassed; later screens are reconstructed from recovered code and CSS.
- Some original UI states (extension views, agent task views, marketplace) have
  no counterpart here and are intentionally absent rather than stubbed.
