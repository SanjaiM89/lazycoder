# Settings Redesign Progress

## Baseline
- [x] Build clean (`cmake --build build -j4`)
- [x] `ctest --output-on-failure`: 68/68 passed (no pre-existing failures)

## Phases
- [x] 1. Baseline recorded
- [x] 2. Theme tokens, SwitchButton, field/button styling
- [x] 3. Shell: nav, groups, footer, row component
- [x] 4. Convert pages one by one, moving controls per section 3
- [x] 5. MCP list, Add server, disabled, save fix
- [x] 6. Tests, full build, ctest, fix everything
- [x] 7. Screenshot every page offscreen at 900x700 and 1200x800, dark and light; fix clipping

## Definition of done
- [x] Nav, pages, rows and footer match section 2 in all four themes
- [x] Every control from section 3 is present and saves as before
- [x] MCP list, toggle, remove, Add server (Form and JSON) work and persist
- [x] Removing the last server survives a restart
- [x] Change bars and counts are correct; Cancel restores everything
- [x] Build clean, all tests pass

## Notes
- Started from clean developement branch (previous fix already pushed).
- Phase 2: violet tokens added to the dark themes; `SwitchButton`, field styling,
  theme picker, and segmented control implemented against `Theme`/`uiFont`.
- Phase 3: 208px nav with search on top and headed groups, 8-item nav, per-page
  change counts, footer status with Cancel/Save changes, centered 700px pages,
  shared `SettingsRow` with underline, violet change bar, and wrapping.
- Phase 4: all eight pages converted; controls kept and moved per the spec
  (temperature slider; subagent/swarm limits and role editor; sandbox switch on
  Permissions; risk acknowledgement for Full access).
- Phase 5: MCP list is a view over the `QTextEdit` JSON; list actions write back
  through `setPlainText`; invalid JSON disables list actions/Add; Add server
  supports Form/JSON with inline validation; disabled servers are skipped by
  `McpServerConfig::fromSettings`; empty `mcpServers` is removed on save.
- Phase 6: added tests for `setTab("mcp")`, Add server form/JSON validation and
  save enabling, duplicate name / empty command rejection, toggle/remove JSON
  updates, invalid JSON disabling, disabled filtering, last-server persistence,
  and Escape closing only the Add server dialog. Full build clean;
  `ctest --output-on-failure`: 68/68 passed.
- Phase 7: captured every page offscreen at 900x700 and 1200x800 in
  quantum-dark, quantum-light, charcoal-dark, and charcoal-light, plus populated
  MCP list and Add server Form/JSON states. Fixed model-page grid overflow,
  theme-picker row wrapping, row width issues, and Add server field sizing.
