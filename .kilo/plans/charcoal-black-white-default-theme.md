# Plan: Charcoal black & white theme as default for lazycoder

**Plan file:** `.kilo/plans/charcoal-black-white-default-theme.md`
**Target project:** `/home/sanjaim/Desktop/Projects/lazycoder`
**Goal:** Add a charcoal black & white theme pair (dark + light) as the default theme, available in the settings theme picker, replacing `quantum-dark` as the factory default. Appearance modeled on ZCode's Zai dark/light themes (monochrome: charcoal backgrounds, white/black text, subtle mono borders).

## Current state

Theme system lives in `src/core/theme.cpp` / `src/core/theme.h`. Each theme is a static function returning a fully-populated `Theme` struct (bg, text, border, primary, accent, danger, etc.). `Theme::byName()` resolves names; `Theme::names()` lists them for the picker and validation.

- Default theme: `quantum-dark` (`settings.h:24`)
- Fallback on invalid/saved theme: `quantum-dark` (`settings.cpp:214`, `settings.cpp:169-182` migration block, `settings.cpp:246` sanitize)
- Settings ThemePicker shows only `quantum-light` + `quantum-dark` (`settingsdialog.cpp:670-696`)
- All 16 existing themes use colored primaries (sage, acid green, ember, blue, forest, etc.) — none are monochrome charcoal/black-white

+### New issues (post-planning)
+
+1. **Image model error**: "Cannot read 'image.png' (this model does not support image input)" — appears in the input bar when attempting to process an image. The multimodal model configuration or vision-capable model selection may need updating.
+2. **White border on focused input**: A 1px white border appears around the input bar when clicked/focused, and also persists in the menubar (File/Edit/View/Help). This is likely a focus/palette styling issue in the custom-painted widgets or an unresolved QSS/stylesheet rule.
+
+Both issues were observed after the charcoal theme changes and the app launch.

## Target appearance (modeled on ZCode Zai themes)

Charcoal dark: near-black charcoal surfaces (`#161616` bg layout / `#1a1a1a` container), white foreground (`#ffffff`), subtle white borders (`rgba(255,255,255,0.1)`), white brand/primary.
Charcoal light: near-white surfaces (`#f8f8f8` bg), black foreground (`#000000`), subtle black borders (`rgba(13,13,13,0.1)`), black brand/primary.

Both are monochrome — no sage/green/violet/blue accents. Semantic colors (danger/success/warning/info) keep their hues but use softer mono-adjacent tones so they don't clash with the charcoal shell.

## Decisions (proposed)

1. **Theme names:** `charcoal-dark` and `charcoal-light` (lazycoder-specific names).
2. **Default:** `charcoal-dark` replaces `quantum-dark` as `AppSettings::theme` default and sanitize fallback.
3. **Migration:** Existing saved `quantum-dark`/`quantum-light` values are left as-is.
4. **Settings picker:** Add `charcoal-light` + `charcoal-dark` cards to `ThemePicker` alongside the existing two quantum entries.
5. **No stylesheet changes:** All colors come from `Theme` tokens; the existing custom-painted widgets automatically follow the new theme.
6. **No backend/schema changes:** Theme is just a string in settings.json; adding new names is additive.

+### New issue fixes (proposed)
+
+**1. Image model error** — The multimodal model's vision capability must be enabled or the correct vision-model id selected in Settings → Models & provider. Check that `model_` / `apiKey_` are properly wired for the chosen provider, and that the selected model supports vision (image input). If using a local model (Ollama), verify it has vision support. If using an API provider (OpenAI/OpenRouter), confirm the model id includes vision capability.
+
+**2. White border on focused input + menubar** — The focus border is painted via the custom widget palette. Fix options:
+- In `Theme` struct, ensure `border` / `borderStrong` for the active theme match the intended charcoal/mono values (not white).
+- In `settingsdialog.cpp`, the `styleField()` function sets `QPalette::Base` / `WindowText` colors; verify the focus palette for `QLineEdit` / `QTextEdit` uses `theme.border` / `theme.borderStrong` instead of hardcoded white.
+- In the menubar (File/Edit/View/Help), the white border likely comes from the window frame or `QMenu` palette. Ensure `theme.border` / `theme.borderStrong` are applied consistently across all painted widgets, and check that no stylesheet overrides `border` to white.
+
+Validation: after the fixes, focus an input field — the focus border should match the theme's `border` color (charcoal-white for dark, black-white for light), not solid white. The menubar should have no visible 1px white border.
+
+Rollback: revert `settings.h` default to `quantum-dark`, sanitize fallback to `quantum-dark`, remove `charcoal-*` entries from `byName()`/`names()`/`ThemePicker`, delete the two theme functions. The image model and white border issues are independent of the theme name; reverting the theme will not undo the underlying palette/stylesheet changes unless those are also reverted.

## Files to change

| File | Change |
|------|--------|
| `src/core/theme.h` | Declare `static Theme charcoalLight();` and `static Theme charcoalDark();` |
| `src/core/theme.cpp` | Implement `charcoalLight()` and `charcoalDark()` (full Theme structs); register both in `byName()` and `names()` |
| `src/core/settings.h` | Change default `theme = QStringLiteral("quantum-dark")` → `QStringLiteral("charcoal-dark")`; update comment |
| `src/core/settings.cpp` | Update sanitize fallback line 214 from `quantum-dark` → `charcoal-dark` |
| `src/ui/settingsdialog.cpp` | Add `charcoal-light` + `charcoal-dark` entries to `ThemePicker::entries` with monochrome swatch colors |

+### New issue: Image model error fix
+
+- Settings → Models & provider: select a vision-capable model or enable the local model's vision mode.
+- Verify `model_` and `apiKey_` are populated for the chosen provider.
+- If using Ollama, ensure the model name includes vision support (e.g., `llama3.2-vision`).
+- If using OpenAI, select a model id that supports vision (e.g., `gpt-4o` or `gpt-4o-mini`).
+
+### New issue: White border fix
+
+- In `theme.cpp`, verify `border` and `borderStrong` QColor values for charcoal-dark/light are correct (not white).
+- In `settingsdialog.cpp:styleField()`, ensure focus palette uses `theme.border` / `theme.borderStrong` rather than `Qt::white`.
+- Check menubar/palette rendering: ensure no stylesheet or native theme override paints a 1px white border around the File/Edit/View/Help menus.
+
+## Rollback
+
+Revert `settings.h` default to `quantum-dark`, sanitize fallback to `quantum-dark`, remove `charcoal-*` entries from `byName()`/`names()`/`ThemePicker`, delete the two theme functions. No data migration needed since theme is just a string.
+
+## Open question (confirm before implementing)
+
+Use `charcoal-dark`/`charcoal-light` names (lazycoder-branded) vs `zai-dark`/`zai-light` (exact ZCode match)? I recommend `charcoal-dark`/`charcoal-light` to keep lazycoder's theme namespace independent of ZCode.

