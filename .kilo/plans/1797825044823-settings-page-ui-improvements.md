# Plan: Settings page UI improvements

**Plan file:** `.kilo/plans/1797825044823-settings-page-ui-improvements.md`
**Target file:** `src/ui/settingsdialog.cpp` (+ `settingsdialog.h` as needed)
**Approved container:** Keep the existing modal overlay (scrim + rounded card + left nav + stacked pages). No main-window layout changes.

## Current state

`SettingsDialog` is a single 3007-line C++/Qt widget. It paints its own chrome from `Theme` tokens (no stylesheets). Structure:

- Header: title + subtitle + close icon button
- Left nav column (174 px): search field + `QListWidget` section list (8 tabs)
- Right: `QStackedWidget` of 8 scrollable pages — General, Models & provider, Permissions, Secrets, MCP servers, Agents, Account, About
- Footer: "Unsaved changes" label + Cancel + Save changes
- Custom widgets: `SwitchButton`, `ThemePicker`/`ThemeCard`, `EngineCardButton`, `PermissionPresetCard`, `ChipButton`, `FlowLayout`
- Dirty tracking via `snapshotValues()`/`specialState()`; changes applied on `saved()` through `applyTo()`

The pages use `pageShell()` (24 px margins), `sectionHead()`, and `QFormLayout`. They are functional but visually flat: long form lists, no section grouping cards, minimal empty states, inline validation only on MCP JSON.

## Goals

Make the settings page easier to scan and faster to use while staying inside the existing modal-overlay architecture and the app's design-token conventions (no new widget library, no stylesheet strings).

1. Group related settings into visually distinct section cards within each page.
2. Improve form-field hierarchy (label/caption/hint alignment, focus states).
3. Add empty states for Secrets, Agents (roles), MCP.
4. Strengthen inline validation feedback (MCP JSON, secret name, test connection).
5. Widen the card cap and give pages more breathing room.
6. Keep all existing behavior (dirty tracking, search, shortcuts, theme apply) intact.

## Decisions (resolved)

- **Container:** modal overlay kept (per user answer).
- **Theme/font:** reuse `Theme` tokens, `uiFont`/`codeFont`, `styleField()`; no hard-coded palette values.
- **Layout pattern:** keep nav list + stacked pages; add per-page "section card" containers painted with `bgContainer` + `border` + radius.
- **Dirty tracking:** unchanged — new widgets wired into the existing `watch()`/`snapshotValues()` where they hold settings.
- **No new dependencies:** only Qt classes already used in this file.

## Page-by-page improvements

### Shared (all pages)
- Increase card max size from `830x620` to `1000x760` (clamped to window minus padding) so long pages breathe.
- Add a `sectionCard()` helper returning a `QWidget` painted with `bgContainer`/`border` radius 10, wrapping a `QVBoxLayout` with inner spacing; each page's `sectionHead` + fields go inside a card.
- Rename/keep `sectionHead` as the card eyebrow (title + subtitle); fields live inside the card below it.
- Consistent bottom padding via `layout->addStretch(1)` already present; keep.

### General (Profile / Appearance / Workspace / Notifications)
- Profile: avatar + name/email row, sign-in CTA when not signed in (link to Account tab).
- Appearance: theme picker cards stay; font size slider + UI scale + density + send key grouped; animations switch.
- Workspace: sidebar width slider + language + (existing) update-url note.
- Notifications: single switch row.

### Models & provider (Provider / Agent engine / Generation)
- Provider: preset chips (OpenAI / OpenRouter / Ollama / LM Studio / Custom) replace the preset combo; base URL + model + API key as a two-column row with eye toggle; key-state line; "Test connection" + result badge + model chips.
- Agent engine: engine cards stay; extras host revealed conditionally (already works).
- Generation: temperature/max tokens as a two-column row; rounds/budget/timeouts as numbered value rows; agent tools switch + custom instructions text area.

### Permissions (Permission mode / Fine-grained access)
- Preset cards stay (Read Only / Workspace Write / Full Access with risk confirmation).
- Fine-grained access: three toggle rows with icon chips; "Local by design" notice stays.
- Add inline "Custom mix · N of 3 gates granted" summary (already present via `permissionPresetSummary_`).

### Secrets (Secrets & links)
- Empty state: "No secrets stored yet" illustration + hint when list is empty (already hint-based; make it a card).
- Rows: name tag (STORED/UNSAVED), masked value, Remove; keep add form + vault/change/forgot password actions.

### MCP servers
- Keep JSON editor + live validation; add a "Paste example" / format hint and a copy button.

### Agents (Swarm roles and delegation workers)
- Empty state: "No role files yet" when list empty.
- Role list + markdown editor stay; New/Save/Delete/Open folder buttons stay.

### Account (Your LazyCode account / LazyCode usage)
- Hero: avatar + name/email + sign in / sign out button.
- Usage card: tokens used / hosted models (Coming soon) stay.
- Keep sign-in flow (`promptForWebsiteToken`).

### About (Environment / Legal / Reset)
- Hero: logo + version + description.
- Environment rows: copyable data path button stays.
- Links: website, GitHub.
- Legal: Terms / Privacy links.
- Reset: "Reset all settings" danger card stays.

## Shared/infra changes

- Add `sectionCard(QWidget* parent)` helper in the anonymous namespace.
- Add `valueRow(label, valueWidget, hint)` helper for read-only/copyable rows.
- Wire all new inputs into `watch()` (in constructor) so dirty tracking covers them; add new member pointers to `settingsdialog.h` only where state must survive across calls (e.g. validation labels).
- Keep `applyTo()` mapping unchanged except reading any new widget pointers added.
- Keep `indexPageKeywords()`/`filterNav()` working: new labels/placeholders are picked up automatically via `findChildren`.

## Validation plan

- Build the project (`cmake --build build-dbg` or existing build dir) and confirm no compile errors/warnings in `settingsdialog.cpp`.
- Run the existing settings test: `tests/test_settingsdialog.cpp` (if buildable) and any UI test suite.
- Manually open Settings, switch all 8 tabs, toggle switches, edit text, confirm dirty state shows, Save/Cancel behave, theme applies, search filters nav, Escape closes.
- Confirm MCP invalid-JSON inline error still appears and clears on valid input.
- Confirm secret add/remove and vault buttons still work.

## Out of scope (explicit)

- New widget library or QSS stylesheets.
- Changing the nav/stacked-page container or making settings a docked panel.
- Backend behavior changes (settings schema, SecretStore, proxy apply).
- Hosted usage real data (still "Coming soon" placeholder).

## Open questions (none blocking)

None — scope and architecture are agreed. Implementation can proceed page by page; General and Models & provider are the highest-visibility pages to start.
