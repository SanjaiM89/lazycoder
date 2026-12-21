# Fix HOME suggestion-card description clipping

## Goal
Make the four HOME / NEW TASK suggestion cards height-fit their icon, title and full
wrapped description (including bottom padding), keep all four equal to the tallest, and
avoid overlapping the footer below. Works at wide and narrow window sizes, with font
scaling / UI zoom, and in compact mode.

## Scope
- Primary file: `src/ui/homeview.cpp` (`SuggestionCard`, grid setup, measurement helpers).
- No settings-dialog or other-screen changes; no data/model changes.
- This plan covers the clipping fix only (not the earlier "explain / add feature / review" items).
- Commit/push only if the user explicitly asks later.

## Current code / root cause
- `src/ui/homeview.cpp:96-183` `SuggestionCard`:
  - `setMinimumHeight(79)` (line 104) and `sizeHint()` = `QSize(180, 79)` (line 112) cap the card.
  - Paint puts the title at y=42 and the description at y=57 in a fixed-height rect:
    normal `height 40`, compact `height 32` (lines 148-152). Description bottom is
    97 (normal) or 89 (compact), beyond the 79px card.
  - The 40/32px rect is also fixed, so raising the card alone would still clip longer text.
  - Compact mode truncates the description at the first sentence (line 152).
- Cards are added to a 4-column `QGridLayout` (lines 268-298) with 8px spacing; the row
  height comes from the cards' size/minimum hints.
- `setCompact(true)` is driven by the context panel (`mainwindow.cpp:7310`) and caps the
  home column at 592px (`homeview.cpp:351`); normal cap is 941px (`homeview.cpp:239`).
- App minimum window is 980x620 (`mainwindow.cpp:3076`).
- Fonts go through `uiFont()` (`core/theme.cpp:1188`), which applies UI zoom
  (`g_uiFontScale`) and DPI; heights must use live metrics, not constants.

## Decisions (confirmed)
- Compact mode shows the full description too; remove first-sentence truncation. Cards grow.
- Titles wrap (not elide) when narrow; height includes wrapped title lines.
- Height is derived from font metrics and the actual card width; no hardcoded "+N" height.
- All four cards share the grid row height (tallest). If the grid does not equalize them,
  fall back to a HomeView-managed common height.
- Re-layout on resize, theme/zoom changes, and compact toggle.

## Implementation tasks
1. Add file-local helpers in `homeview.cpp` (anonymous namespace):
   - `wrapText(text, font, maxWidth) -> QStringList`: word wrap with long-word breaking
     (same behavior as the private `ToastHost::wrapText` in `widgets.cpp:847`); always >=1 line.
   - `lineHeight(font)`: `qCeil(QFontMetricsF(font).height())`.
   - `measureCard(width, title, subtitle) -> CardLayout`:
     - top 11, icon 25, gap 6 => titleY = 42.
     - title font `uiFont(11.5, QFont::DemiBold)`, width `max(1, width - 30)`;
       titleHeight = titleLines * titleLineHeight.
     - subtitleY = titleY + titleHeight + 2.
     - body font `uiFont(10)`, width `max(1, width - 34)`; full subtitle (no compact cut);
       bodyHeight = bodyLines * bodyLineHeight.
     - bottom padding 11; total = subtitleY + bodyHeight + 11.
     - Use named constants for the fixed paddings/gaps; do not add a magic total height.
2. `SuggestionCard`:
   - Remove `setMinimumHeight(79)`.
   - `sizeHint()`: keep width 180 for equal columns; height from `heightForWidth(180)`
     (or 0 if the layout uses `heightForWidth`; do not keep a fixed 79).
   - Add `hasHeightForWidth() -> true` and `heightForWidth(w) -> w > 0 ? measureCard(w, ...).totalHeight : 0`.
   - Keep vertical size policy capable of growing (Preferred/Expanding); the grid row supplies
     the tallest height.
   - Rewrite `paintEvent` to use `measureCard(width(), title_, subtitle_)`: draw icon,
     title lines, description lines, and arrow using the same wrap/line-height helpers;
     remove fixed title/description rects, elision, and compact truncation.
   - `setCompact` should only invalidate geometry/repaint (no text truncation).
3. Equal-height behavior:
   - Prefer `heightForWidth`; `QGridLayout` should set the row to the max and give all cards
     that height. Validate all four `height()` values are equal.
   - If they are not equal, add `HomeView::refreshSuggestionHeights()`: compute each card's
     required height at `grid->columnWidth(0)`, take the max, and apply that common height to
     all cards; connect to `gridHost` resize, compact toggle, and theme/zoom changes.
4. Invalidation:
   - In `HomeView`, connect `ThemeManager::instance().changed` to refresh card geometry/layout
     (e.g., `updateGeometry()` on cards + `gridHost->layout()->activate()`). This covers
     Ctrl+/- zoom (`applyZoom` -> `ThemeManager::refresh`) and theme changes.
   - Ensure resize and `setCompact` trigger re-layout; do not rely on fixed heights.

## Validation
- Build: `ninja -C build-dbg lazycoder` (project build command) — no errors.
- Run on the existing Wayland session, open HOME / NEW TASK.
- Check at ~1440x900, ~1100x750, and minimum 980x620, in normal and compact modes
  (Ctrl+J context panel open), with sidebar collapsed/expanded.
- For every case: all four card heights equal; each description's last line bottom is within
  the card (bottom padding preserved); no elided titles; footer/metarow starts below the grid;
  all descriptions fully readable.
- Use temporary debug output or a vision-capable screenshot review (card width/height,
  `heightForWidth`, measured total, line counts); remove debug output before finishing.
- Test Ctrl+= / Ctrl+- (UI zoom) and OS display scaling; confirm heights recompute and no
  clipping/overlap.
- Regression: clicking a card fills the composer with its prompt; composer/hint/footer still
  work; no crashes/layout warnings; settings unaffected.

## Risks / failure modes
- Height calculation and paint must share one wrap/line-height helper, or text and height drift.
- A lingering fixed minimum/sizeHint height can override `heightForWidth`; remove all 79px height constraints.
- If `QGridLayout` does not equalize row heights, use the common-height fallback.
- If zoom changes fonts without invalidating layout, cards keep old heights; the ThemeManager
  connection must be verified (not just assumed).
- Compact full text makes cards taller; validate at minimum height. If content overflows the
  viewport, do not clip or hide text; stop and report measurements for a spacing/scroll decision.
- Title wrapping intentionally changes narrow layouts; wide layouts should remain one line.

## Out of scope
- Settings dialog and other screens; visual redesign; changing the composer/hint/footer design;
  committing/pushing unless requested.