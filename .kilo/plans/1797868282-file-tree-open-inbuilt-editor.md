# Plan: Fix project tree clicks and open files in the inbuilt editor

## Goal
- Clicking a folder in the Project Tree must only expand/collapse it; it must not launch the external file manager.
- Clicking a file must open it in the inbuilt editor/preview on the right-hand context panel.
- Every file type the app classifies (text, markdown, image, pdf, media, csv, spreadsheet, document, binary) must result in a visible, usable tab — no silent failures or "Could not open" dead ends.

## Current state (verified)
- `Sidebar::populateFiles` wires `child->clicked` for both files and folders:
  - files -> `fileOpenRequested`
  - folders -> `fileOpenFolderRequested` -> `MainWindow` calls `QDesktopServices::openUrl(folder)` (external file manager). This is the "opens in file manager" bug.
- `MainWindow::openFile` -> `context_->showFile(absolute)` already routes to the inbuilt context panel (text -> `CodeEditor`, else preview). Markdown is classified as `FileKind::Text` and `editorLanguageLabel` returns `"markdown"`, so it already targets the editor.
- `ContextPanel::showFile` removes the tab and toasts "Could not open" when `ensureEditor` fails (huge/binary-null files), and may leave an empty body when `makeFilePreview` returns null for a kind.

## Affected files
- `src/ui/sidebar.cpp` — `populateFiles`, `setFlatEntries`/search entries, `onFileActivated` wiring.
- `src/ui/sidebar.h` — (no new members needed; possibly a helper).
- `src/ui/mainwindow.cpp` — `openFile`, `fileOpenFolderRequested` handler (keep folder opening available via context menu only).
- `src/ui/contextpanel.cpp` — `showFile`, `ensureEditor`, `buildFileBody`.
- `src/ui/filepreview.cpp` — `makeFilePreview` (ensure non-null for every `FileKind`).

## Tasks
1. In `Sidebar::populateFiles`, remove the `fileOpenFolderRequested` emission from folder clicks. Folders are toggled by `FileTreeRow`'s checkable state; only files emit `fileOpenRequested`.
   - Keep the context menu's "Open folder" action (right-click) emitting `fileOpenFolderRequested` so users can still open a folder externally if wanted.
2. In search results (`setFlatEntries`/flat entries), do not emit `fileOpenFolderRequested` on click; for a folder entry, either no-op or expand. For a file entry, emit `fileOpenRequested`. Ensure `onFileActivated` (sidebar lambda) fires exactly once (avoid double emission from both `FileTree` and the manual `clicked` connect).
3. `ContextPanel::showFile`: when `ensureEditor` fails for a text file, fall back to the generic preview (`makeFilePreview`) instead of removing the tab and toasting, so the file still opens in the panel. Only remove the tab if no preview can be built.
4. `makeFilePreview`: guarantee a non-null widget for every `FileKind` (Text-without-editor, Image, Pdf, Media, Csv, Spreadsheet, Document, Binary) — return a generic "cannot preview" card for truly unsupported cases instead of nullptr, so `showFile` never leaves an empty tab.
5. Ensure the context panel becomes visible on open: `activateTab` already calls `show()`; verify `MainWindow::openFile` does not hide it. If the panel is collapsed, call the existing show/toggle path.
6. (Optional) Add markdown-aware highlighting mode in `CodeEditor`/`SyntaxHighlighter` for the `"markdown"` language label; not required for "supported" but improves the inbuilt editor experience. Out of scope for the minimal fix if time-boxed.

## Edge cases
- Empty/whitespace files: `loadFile` succeeds (no null bytes), opens as empty editor.
- Files > 5 MB or containing `\0`: currently rejected by `loadFile`; with task 3 they fall back to a preview card rather than failing.
- Folders in search results: must not trigger the external file manager.
- Re-clicking an already-open file: `showFile` activates the existing tab (no duplicate).
- Binary files: classified as `Binary`, previewed, never sent to the editor.

## Validation
- Build: `cd build-dbg && ninja lazycoder`.
- Run app; open a workspace; click a folder in Project Tree -> expands/collapses, no file manager opens.
- Click a `.md`, `.cpp`, `.json`, image, pdf -> opens in the right-hand context panel (editor for text, preview for others).
- `test_sidebar` still passes (7/7).
- Offscreen smoke: exit 124.

## Out of scope
- Changing the file manager reveal action itself (keep it in the right-click context menu).
- Syntax highlighting quality beyond ensuring the file opens.
EOF
echo written