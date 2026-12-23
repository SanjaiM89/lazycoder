# Composer Redesign Progress

## Definition of done (section 9)
- [x] Card, toolbar and status row match section 4
- [x] Violet used everywhere listed in section 3, through `Theme`
- [x] Code / Plan / Ask / Debug work and persist
- [x] Manual / Edits / Auto work, Full access still confirms
- [x] Model picker, effort pills, favourites work; Team Mode picker still works
- [x] Status row and usage panel show real data only
- [x] Every item in section 2's "must keep working" list still works
- [x] No hard-coded colours, no QtSvg, no new warnings
- [x] Build and tests pass

## Phases
- [x] 1. Baseline build + tests, record existing failures (only pre-existing `test_sidebar::chatSearchMatchesTitleAndContent` fails)
- [x] 2. Theme tokens and icons
- [x] 3. Card, toolbar, send and + buttons
- [x] 4. Mode menu and Debug mode end to end
- [x] 5. Approval chip and popover
- [x] 6. Model picker restyle, effort pills, favourites
- [x] 7. Status row and usage panel
- [x] 8. Tests, full build, ctest, fix everything (all 68 tests pass; sidebar placeholder lookup fixed)
- [x] 9. Screenshots at 420/700/1200 dark+light, fix clipping/overlap (all four offered themes checked: charcoal/quantum dark+light; model chip no longer collapses its name, picker opens with the current row/effort selected, popovers fit when the window is tall enough)

## Decisions log
- Model chip takes its own size hint (capped at 210px) instead of sharing the toolbar's stretch factor with the trailing spacer, so the elided model name stays visible at 420px.
- Model picker initialises `pickerSelected_` from `currentKey()` on open, so the selected row and provider-reported effort pills are correct before the async catalog refresh lands.
- Below 560px the status row hides location/branch and token/cost metadata but keeps the speed pill and context ring.
- Side composer hides the whole status row on request (`setStatusRowVisible(false)`).
