# Team Mode model picker: one data source, clean popup

## Goal
Make the Team role model picker use the same model data and popup behavior as
chat, without changing chat selection or chat picker behavior. Add one
MainWindow-owned model source and one picker setup function used by both
screens. Fix the Team popup size/position, compact footer/help, divider color,
and shortcut scope.

## Confirmed current findings (Step 1, static)
- Picker class: `lazycoder::ModelPicker` (`src/ui/composer.h:244-293`), implemented
  in `src/ui/composer.cpp:2316-2907`. Chat owns it as `picker_`
  (`composer.h:222`, created in `Composer::showModelPopover`). Team creates a
  second instance in `makeModelField` (`src/team/TeamModelField.cpp:36`).
- Chat creation (`composer.cpp:2289-2315`): `new ModelPicker(window()?window():this)`
  (2293), `setDataSource([this]{return pickerData();})` (2294), callbacks
  `onModelSelected` (2295-2299), `onReasoningChanged` (2300-2304),
  `onModelSettingsRequested` (2305-2308), `onPickerOpened` (2309), then
  `open(modelChip_)` (2314). `ModelPicker::open` calls `syncData()` (2320,
  2798-2821) and builds the card (2316-2793).
- Direct calls/connects on the chat picker after creation: only `setDataSource`,
  the four callbacks, and `open`. There are **no** direct calls on the picker
  for model lists, account, endpoints, Claude, OpenCode, Antigravity, current
  model, or refresh signals. That data lives in the `Composer` and arrives via
  `Composer::pickerData()` (`composer.cpp:1822-1846`), fed by MainWindow:
  - `setEngineState` (1729) from `pushModelData` (`mainwindow.cpp:5894-5905`)
    with settings engine/model/recent/claude/opencode/antigravity/hasClaudeKey/
    reasoning.
  - `setDetectedModels` (1803) from `fetchPickerModels` detected push
    (`mainwindow.cpp:6163-6166`) for opencode/antigravity.
  - `addEndpointModels` (1880) and `setEndpointEfforts` (1815) from the endpoint
    fetch (`mainwindow.cpp:6241-6248`).
  - `setProviderEfforts` (1808) from the models.dev fetch
    (`mainwindow.cpp:6154-6155`).
  - Current model is derived in `currentKey` (2513-2530) from
    engineId_/endpointModel_/claudeModel_/opencodeModel_/antigravityModel_;
    endpoint models are recent + fetched (1835-1838).
  - The picker has no refresh-signal connection; it pulls on every `open`.
- Team does: create picker (36, parent is `parent->window()` = MainWindow,
  not TeamPage), set data source from `main->modelComposer()->pickerData()`
  with the role's current provider/model/effort override (53-64), set
  `onModelSelected`/`onReasoningChanged` (66-75), and connect the button
  (77-82). It does not: connect refresh/change signals, set placement/compact/
  shortcut options, call `placePopup`, or guarantee the role's current model is
  present/marked. The data path is present in the current tree, so the
  "counts are 0 / setter never called" row is not assumed; Step 2 must confirm
  on the user's build.
- `pickerData()` currently hardcodes the website/claude lists
  (`composer.cpp:1832-1834`); `websiteModels_`/`claudeModels_` are never
  assigned elsewhere. The shared `houseModels()`/`claudePresetModels()` in
  `cli/catalog.cpp:54-64` are not linked into the GUI core
  (`CMakeLists.txt:49-65` globs only src/core, src/agent, src/platform,
  src/ui). This is the one source today but is hard-coded and duplicated by
  concept with the CLI.
- Popup placement (`composer.cpp:2782-2792`): above the anchor whenever
  `y >= 4`, no height cap, full footer/help. This is the likely cause of the
  popup covering Name/Type and being squashed. Divider frames use
  `theme().borderTertiary` (2407, 2458, 2476); its light values are near-white
  (`src/core/theme.cpp:39` etc.). The shared Ctrl handler accepts 1-9
  (2874-2890); it must be chat-only.
- Current parent is MainWindow for both, so the `#teamPage` stylesheet leak is
  not reproduced statically; verify at runtime and keep the popup parented to
  the top-level window, not the Team page.

## Decisions
1. One source: MainWindow-owned `ModelCatalog` (plain value + change listeners,
   no Q_OBJECT, per existing constraint) holding a `ModelPickerData` snapshot.
   `createModelPicker(QWidget*, ModelCatalog*, const Options&)` creates/fills/
   keeps it current; callers set chosen/reasoning callbacks outside it.
2. Move `ModelPickerData` to a neutral header (`src/ui/modelpickerdata.h`);
   `Composer`/catalog share it. Move the house/Claude lists into shared core
   (`src/core/modelpresets.*`) and use them in the catalog and CLI so there is
   one definition; remove literals from `composer.cpp:1832-1834`.
3. MainWindow owns the catalog and routes `pushModelData`, detected models,
   endpoint models/efforts, and provider efforts to it; composers prefer the
   catalog when attached. Team gets the catalog via `TeamPage`/
   `RoleEditorPage`/`makeModelField`. No chat settings writes from Team.
4. Options: `compact`, `shortcuts`, `autoPosition`, `wantedHeight`,
   `showComposerFooterText`, `showReasoningHelp`, and a placement callback.
   Chat: shortcuts on (keep 1-9; the required 1-6 are chat-only), compact off,
   current placement. Team: shortcuts off, compact on, `autoPosition=false`
   with `placePopup`, wanted height 440.
5. `ModelPicker::open` always resets filter to "all", clears search, and marks
   current from data/overrides. If the role's current model is absent from the
   data, synthesize/insert a row so it can be marked and saved. Add
   `ModelPicker::refresh()` and a public card/prepared-show path for Team's
   placement callback.
6. `placePopup` (the task helper) is used by the Team popup only; chat keeps
   its current placement to avoid regression. Dividers in the shared picker
   become `#2e2e2e` in both screens. Compact hides the access footer text and
   the two reasoning help paragraphs, keeps the Manage button, and gives that
   button a minimum size so text is not clipped. Parent stays the top-level
   window; verify no TeamPage stylesheet inheritance.

## Implementation tasks
1. Step 2 gate (temporary, remove before finish): add `qDebug()` in
   `ModelPicker::syncData` (print `this`, every provider/count, filter, search,
   current key) and in the render/list path; run the app, open chat then Team,
   compare. Record which row of the task's table matched. Do not change
   behavior until this is recorded. Remove all temporary prints before finish.
2. Add `modelpickerdata.h`, `modelcatalog.h/.cpp` (snapshot + setters + change
   listeners + `refresh` hook), `popoverplacement.h/.cpp` (`placePopup`).
3. Move house/Claude model lists to shared core; use them in the catalog;
   remove the literals from `pickerData()`. Route MainWindow updates to the
   catalog; attach it to composers and pass it to Team. Ensure saved endpoints
   are loaded into the catalog and new endpoints update it without restart.
4. Add `createModelPicker` and `ModelPickerOptions`; wire chat and Team call
   sites. Chat keeps its callbacks and picker lifetime; Team keeps role
   callbacks. Add `refresh()`, reset search/all/current on open, current-model
   insertion, options, shortcuts gating, compact footer/help, footer button
   sizing, and `#2e2e2e` dividers.
5. Team placement: build with `autoPosition=false`, call `placePopup(card,
   button, 440)` immediately before show, then show; verify below when room,
   capped height on small windows, and no overlap with Name/Type.
6. Cleanup/build/tests: remove temporary prints, run full build and harnesses,
   manual checklist, `git status`/`git diff --stat`.

## Validation
- Build: `cd build-dbg && ninja lazycoder`; run existing harnesses
  (`/tmp/kilo/test_roles`, `test_modelpicker`, `test_team_page`,
  `test_model_field`) plus a new shared-picker harness.
- New harness assertions: Team picker shows LazyCode/endpoint/Claude/OpenCode/
  Antigravity sections with the same models as chat on every tab; current role
  model marked; pick updates the role button and persists after reload; chat
  model/chip/settings unchanged; adding an endpoint appears in both without
  restart; Ctrl+1-6 works in chat and does nothing in Team; compact hides the
  access text/reasoning help and keeps the Manage button visible with full
  text; dividers are `#2e2e2e`; popup within screen, below when room, capped
  height, no Name/Type overlap; chat picker sections/current/shortcuts unchanged.
- Manual: chat and Team popups side by side; small window; Save/restart;
  custom endpoint; no temporary qDebug left.
- Check `git status`/`git diff --stat`; no new dependencies.

## Out of scope
- Agents, ticket execution, chat model semantics, global theme border colors,
  and changing chat placement/shortcuts beyond the Team isolation required.

## Risks / open points
- Catalog migration is the main risk; keep a temporary non-catalog fallback for
  existing Composer tests only, and ensure MainWindow always wires the catalog.
- If the runtime Step 2 shows Team counts are 0, fix the data path first
  (`modelComposer()` null/wrong window/stale build) before layout work.
- Current role model missing from data: insert/synthesize the row; do not drop
  the saved model.
- Chat Ctrl range: keep 1-9 so chat is a superset of the required 1-6; Team
  handles none.
