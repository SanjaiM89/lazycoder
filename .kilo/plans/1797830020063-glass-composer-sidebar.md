# Glass surfaces for the main window (hybrid)

## Goal
Bring the settings-dialog glass treatment to the main window: a translucent,
blurred-glass composer, a glass-chrome sidebar, and true backdrop blur on
floating overlays. Keep the chat thread canvas opaque and readable.

## Confirmed decisions
- Scope: composer, sidebar, and floating overlays (context menus, popovers,
  dialogs). Thread message surfaces stay opaque.
- Approach: true backdrop blur where a real backdrop exists (floating composer,
  overlays); sidebar stays in place with glass chrome (blur over the solid
  app background is subtle — accepted hybrid).
- Composer floats over the conversation bottom so the blur is visible; sidebar
  remains a static column.

## Key constraints discovered
- The app runs on Wayland (`cutefish-0`). `QPlatformSurface::grabWindow` /
  screen grabs are blocked; the existing context menu already skips them and
  falls back to a tinted panel. Use **in-process widget grabs**
  (`QWidget::grab`/`render`) instead — `GlassDialog` already does this
  (`host_->grab(region)`).
- Composer and sidebar are static layout children on a solid background, so
  blurring "behind" them would show nothing. The composer must be re-parented
  as an overlay over the thread to have a real backdrop.
- Composer contains children that paint their own backgrounds (notably the
  `ComposerInput` QPlainTextEdit); those must become transparent for the glass
  and backdrop to show through.

## Implementation tasks

1. Add a reusable backdrop helper (`src/ui/glassbackdrop.h/.cpp` or similar)
   - `QPixmap captureBlurred(const QWidget *behind, const QRect &targetInBehind,
     qreal radius, qreal dpr)`:
     - `behind->grab(targetInBehind)` (in-process, Wayland-safe), optionally
       downscaled before `glass::blurPixmap`.
     - Cache keyed by widget identity + geometry + DPR + theme signature +
       content/scroll version; invalidate on scroll/resize/theme/DPR change.
     - Return a null pixmap on failure so callers fall back to tinted glass.
   - Reuse `glass::blurPixmap` and `glass::paintGlass` (already theme-aware via
     `themeGlassRim`).

2. Composer: floating glass bar
   - Remove `composerHost` from `shellLayout`; keep equivalent reserved space
     (dynamic spacer/inset) so the thread/shell do not collapse.
   - Reparent the composer as an overlay child of `mainPane` (or `shell`),
     positioned centered with the same 941px cap, 26px side / 14px bottom
     margins, above the thread. Raise on show/resize/focus.
   - Add a dynamic bottom inset/spacer to `ThreadView` (or its content host)
     equal to composer height + margin so the last message stays reachable when
     scrolled to the bottom. Update on `Composer::grow`/resize.
   - In `Composer::paintEvent`, paint with `glass::paintGlass` using the cached,
     blurred `thread_` backdrop mapped into composer coords; fill alpha ~165.
   - Make the text input and non-interactive areas transparent (palette Base
     transparent / `autoFillBackground(false)`) so the backdrop shows; keep
     chips/buttons as subtle translucent pills. Preserve caret/selection/focus
     colors and the charcoal-safe focus ring (`themeFocusRing`).
   - Update geometry/backdrop on: window/splitter resize, sidebar collapse,
     composer grow/resize, theme change, DPR change, thread scroll/resize.
   - Re-attach after `rebuildUi()` (widgets are deleted/recreated there).

3. Sidebar: glass chrome in place
   - `Sidebar::paintEvent`: translucent fill (`bgSubtle`/`bgContainer` with
     alpha), soft shadow, rim via `themeGlassRim`, keep the separator subtle.
   - Audit child panes (session list/tree, panels): make the main list/container
     transparent where it currently paints solid `bgContainer`/`bgSubtle`, so
     the glass shows; preserve row hover/selection/focus and readability.
     If a child cannot be made transparent safely, keep that pane solid and
     limit glass to the sidebar frame/header/dock — record the decision.
   - Update on theme change/resize; no screen capture (in-place column).

4. Floating overlays: true blur, Wayland-safe
   - Context menus (`glasscontextmenu.cpp`): replace the `grabWindow` path with
     an in-process grab of the owner/host window before the popup is shown
     (mirror `GlassDialog::prepare`), crop with `kBlurMargin`, blur, cache per
     open; keep the tinted fallback on capture failure.
   - Popovers (`mainwindow.cpp` glass popover, model/usage popovers): capture
     the host window behind before show and pass the backdrop to
     `glass::paintGlass`; keep fallback.
   - Dialogs already use `host_->grab`; route through the new helper for
     consistency/cache if cheap, otherwise leave behavior unchanged.
   - Ensure popovers/dialogs still position/flip correctly and animate.

5. Theming/quality
   - Use theme tokens only (`bgElevated`/`bgContainer` with alpha,
     `themeGlassRim`, `themeFocusRing`, text colors). No hardcoded white/stark
     borders. Verify charcoal-dark, charcoal-light, quantum-dark, quantum-light.
   - Ensure light themes keep text/contrast readable over the blurred backdrop;
     tune fill alpha per theme if needed.

6. Performance/robustness
   - Blur at reduced resolution and cache; never blur per paint. Invalidate on
     the events above. Crop to the composited rect (not the whole thread).
   - Fall back to translucent glass (no backdrop) whenever capture fails, the
     widget is not visible, or during layout/teardown.
   - Guard against zero-size/invalid rects, DPR != 1, multi-monitor positions,
     and repeated `rebuildUi`.

## Validation
- Build: `cd build-dbg && ninja lazycoder`.
- Run under the current Wayland session; verify:
  - Composer floats, blurs the conversation behind it, grows with text, and the
    last message remains reachable at the bottom; send/attach/focus still work.
  - Sidebar glass reads correctly; list rows/hover/selection work; collapse
    and resize work.
  - Context menus, model/usage popovers, and dialogs show blurred backdrops on
    Wayland (not the old tinted fallback where a backdrop is possible).
  - All four themes: contrast, focus ring (no stark white), rim, no clipping.
  - Window resize, DPR change, sidebar collapse, layout rebuilds.
  - No per-frame blur/perf regression; fallback works when capture fails.
- Regression: message send, attachments, permission/question/plan panels,
  keyboard shortcuts, `/btw` pane.

## Out of scope
- Selection colors, logo assets, adding a "Glass" theme entry, a settings
  toggle, and changing opaque thread message surfaces.