# Plan: Charcoal theme — glass hover = subtle tint (not full white)

**Plan file:** `.kilo/plans/charcoal-black-white-default-theme.md`
**Scope:** charcoal-dark / charcoal-light (default theme). Other themes unchanged.

## Current state (already done)
- Charcoal is the default theme (`charcoal-dark`); selection is blue; borders/focus/glass rim are charcoal (not white). Other themes untouched.

## Issue
Hovering glass components (menu items including **Settings**, and glass buttons) shows a **full/whitish** fill instead of the subtle tint in the reference.

## Root cause (verified in code)
1. `ui/glasscontextmenu.cpp:507` — hover pill color = `items_[i].destructive ? t.danger : t.accent`. In charcoal `accent == #ffffff`, and the pill is drawn at `hoverOpacity` → 1.0, so a hovered menu item is a **solid white bar**. (This is the "hover Settings → full white".)
2. `ui/glassbutton.cpp:123-125` — non-destructive dark fill base = white with alpha up to ~0.30 → a whitish hover lift on glass buttons.
3. Already correct: glass body tint (`bgElevated`) and rim/sheen use charcoal (previous fix); menu body/rows are charcoal.

## Decisions (recommended)
- Add one optional Theme token `hoverTint` (QColor) + helper `themeHoverTint(t)` (returns override when valid, else a default so other themes are untouched).
- charcoal-dark: `hoverTint = #2c2c2c` (subtle charcoal lift, works with white text).
- charcoal-light: `hoverTint = #dcdcdc` (subtle light lift, needs dark text).
- Glass menu hover pill: use `themeHoverTint` when valid, else `t.accent` (preserves other themes). Destructive items keep `t.danger`.
- Hot-item text in the menu: when `hoverTint` is valid use dark theme → white, light theme → `textPrimary`; otherwise keep existing white (no regression for other themes).
- Glass button dark non-destructive fill base: use `themeHoverTint` when valid, else keep white (preserves other themes); keep the existing alpha ramp.

## Files / tasks (ordered)
1. `src/core/theme.h` — add `QColor hoverTint;` (optional override) to `Theme`.
2. `src/core/theme.cpp` — set `hoverTint` on charcoal-dark (`#2c2c2c`) and charcoal-light (`#dcdcdc`); add `themeHoverTint()` helper (declare in theme.h next to `themeFocusRing`/`themeGlassRim`).
3. `src/ui/glasscontextmenu.cpp` — `setHover()`: `pillColor_ = items_[i].destructive ? t.danger : themeHoverTint(t)` (fallback `t.accent` when invalid); adjust hot text color per above.
4. `src/ui/glassbutton.cpp` — dark non-destructive fill base = `themeHoverTint(t)` when valid else white; keep alpha ramp.
5. Build `ninja lazycoder` (build-dbg), relaunch.

## Validation
- Hover File/Edit/View/Help menu items incl **Settings** → subtle charcoal pill, text readable (not solid white).
- Hover glass buttons → subtle charcoal lift (not white).
- Switch to charcoal-light → subtle light lift, dark text; other themes (quantum etc.) unchanged.
- Confirm no regression in context menus/glass buttons on a non-charcoal theme.

## Out of scope
- Changing `accent` semantics or other themes' hover colors.
- Redesign of menu/button layout.

## Open note
The attached reference image can't be viewed by this model (no image input). The recommended hover is a **low-contrast charcoal/lift tint**; if the reference shows a specific tint or a colored accent, adjust `hoverTint` / the fallback per theme.
