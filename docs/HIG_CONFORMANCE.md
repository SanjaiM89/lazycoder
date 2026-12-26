# HIG conformance

LazyCoder follows the foundations of Apple's
[Human Interface Guidelines](https://developer.apple.com/design/human-interface-guidelines)
without giving up its own visual identity (the `Theme` palettes). The HIG
guidance is applied **on every platform**, so the app behaves the same on
Linux, Windows and macOS.

The shared scale lives in [`src/core/hig.h`](../src/core/hig.h): the 8-point
grid, corner radii, control sizes, pointer-target floors, the macOS text-style
ramp and motion durations. Colours stay in `Theme`.

Status legend: **Done** = implemented and covered by tests; **Partial** =
foundation in place, some screens still use ad-hoc values; **TODO** = not
started.

## Foundations

| Area | Status | Notes |
| --- | --- | --- |
| Layout | Partial | 8-point grid defined in `hig::spacing`; shared widgets, the titlebar and glass dialogs follow it, while some panel paddings are still bespoke optical values. |
| Typography | Done | `hig::font(TextStyle)` provides the macOS ramp (26/22/17/15/13/12/11/10). The system font is preferred on macOS (San Francisco) and Windows (Segoe UI Variable) in `theme.cpp`. No UI text is below the 10pt floor or between ramp steps for body sizes; a few display headings use custom 14/16/20 sizes above the ramp. |
| Color | Done | Every colour comes from `Theme`; light and dark palettes are first-class and `applyApplicationPalette()` keeps native menus/dialogs in sync. A HIG-native `macos-light`/`macos-dark` pair (Apple system colours) ships alongside the app's own themes. |
| Dark Mode | Done | Themes carry a `dark` flag; both schemes shipped. |
| Materials | Done | Glass surfaces are painted from theme tokens (`glasspaint.h`). |
| Motion | Partial | Durations centralised in `hig::motion`; all animation honours the Settings animations toggle. |
| Accessibility | Partial | Custom controls are keyboard-operable: icon/pill/segmented controls, the model and access chips (now real buttons) and the attachment chip (Tab + Delete) draw HIG focus rings for keyboard focus; accessible names cover shared icon buttons, find bar, key reveal, commit menu, swarm close and the chips. `test_theme` enforces WCAG contrast (4.5:1 body text, 3:1 controls/secondary) for every theme. Many remaining icon-only controls still need names. |
| Privacy | Done | Local profile, vault-backed secrets, no forced sign-in. |

## Components

| Area | Status | Notes |
| --- | --- | --- |
| Buttons | Done | `GlassButton` (keyboard-only focus ring), `IconButton`/`PillButton` (focus ring, accessible names, 24-28pt targets), destructive tint. Preview, copy and attachment buttons were raised to the 24pt floor. |
| Segmented controls | Done | `GlassSegmentedControl` supports mouse drag, arrow keys and a focus ring. |
| Text fields | Partial | Themed via `GlassDialog` and settings rows; per-field HIG sizing still ad-hoc. |
| Sidebars | Partial | Laid out like ZCode's project sidebar: 32pt navigation rows, 28pt section headers, 32pt project rows and single-line 32pt task rows with a leading status slot. The 28pt row height constant exists but is not used everywhere. |
| Menus, context menus | Done | Glass menus follow theme colours; native menus follow the palette. The menu bar follows the HIG order: File, Edit, View, Window (Minimize/Zoom/Close), Help. |
| Windows, sheets, dialogs | Partial | Custom titlebar laid out on the 8pt grid, minimum window size and state restore; glass dialogs. Modal sheets use the app's own chrome rather than native window sheets. |
| Progress, spinners | Done | macOS-style spinner. |
| Tooltips | Partial | Widely used; not on every icon-only control yet. |
| Lists and tables | Partial | Docker/context tables are themed; row heights vary. |

## Patterns

| Area | Status | Notes |
| --- | --- | --- |
| Feedback | Done | Toast host, inline errors, spinner states. |
| Loading | Done | Boot overlay, spinners, streaming updates. |
| Settings | Done | Dedicated settings window with search, sections and per-setting reset. |
| Modality | Done | Destructive actions confirm through glass dialogs; vault prompts are modal. Dialogs render as in-window overlays (the HIG pattern for app-modal UI) with a scrim. |
| Searching | Partial | Settings search, sidebar search and a command palette (Ctrl+K / Ctrl+Shift+P) exist; no global content search. |
| Drag and drop | Done | Project reordering with persisted order and a drop indicator. |
| File management | Done | File tree, in-app editor, preview panel, external-open fallback. |
| Undo and redo | Partial | Editors support it; agent-driven file edits are reviewed through the review panel instead. |
| Onboarding | Partial | Boot overlay and login flow; no guided tour. |
| Going full screen | Done | Window zoom/full-screen handling in the titlebar. |
| Offering help | Done | Help menu links the website and issue tracker, plus About and the keyboard-shortcut sheet; no in-app help book. |

## Input

| Area | Status | Notes |
| --- | --- | --- |
| Keyboards | Partial | Tab focus now reaches icon/pill buttons; shortcuts (zoom, send, stop) exist. Full Keyboard Access parity beyond that is TODO. |
| Pointing devices | Done | Hover, press and drag states for pointer input; target floors respected in shared controls. |
| Touch | N/A | Desktop app; the 44pt touch target does not apply. |

## Known gaps worth doing next

1. Give the remaining icon-only controls accessible names (an ongoing audit).
2. Raise the last compact controls (a few context-panel rows).
3. Use native window sheets for modal dialogs on macOS (in-window overlays are
   used everywhere today).
4. Add an in-app help book/documentation browser and global content search.
5. Qt does not expose the system "Reduce motion" / "Increase contrast"
   settings; the in-app animations toggle is the available fallback.
