# Plan: Make project-tree file clicks open in the inbuilt editor (all file types)

## Prerequisite (do this first, before any other work)
0. **Push the current code to GitHub before starting.**
   - Run `git status --short` and `git diff --stat` to confirm the working tree state.
   - Stage all intended changes: `git add -A` (exclude generated logs `agy-stderr.txt`, `stderr.txt`).
   - Commit with a descriptive message covering the current state (file-tree UI integration + open-inbuilt-editor fixes).
   - Push: `git push origin developement`.
   - Verify with `git status -sb` (should show `## developement...origin/developement` with no modified files) and `git rev-list --left-right --count origin/developement...HEAD` (should be `0 0`).
   - Do not begin implementation tasks until the push succeeds and the tree is clean.

## Goal
- Clicking any file in the Project Tree opens it in the inbuilt editor/preview on the right-hand context panel.
- Clicking a folder only expands/collapses; it never launches the external file manager.
- Every file type the app classifies (text incl. markdown, image, pdf, media, csv, spreadsheet, document, binary) produces a visible tab.
- Reuse the proven editor from the user's Qt VS Code clone at `/home/sanjaim/Desktop/Projects/viginity` (`viginity-qt`), which has robust `openFilePath`/`load` with large-file streaming, encoding handling, and language detection.

## viginity findings (inspected locally)
- `viginity-qt/src/MainWindow.cpp::openFilePath(path)`:
  - Guards `QFileInfo(path).isFile()`.
  - Normalizes to absolute path.
  - Dedupes: if the file is already open in a pane, activates it (or opens a second view in another group).
  - Creates `new CodeEditor(path, pane)`, calls `ed->load(path)`; on failure `delete ed; return;`.
  - Adds tab, sets current, tracks LSP (skips large files), wires save/auto-save.
- `viginity-qt/src/ui/CodeEditor.h/.cpp`:
  - `load(path)` handles large files (>8MB) by materializing only the head (4MB) and streaming the rest on scroll; strips BOM; preserves EOL; detects language via `LanguageRegistry`; supports language overrides via QSettings.
  - `filePath()`, `isDirty()`, `isLargeFile()`, `save()`.
- lazycoder's `CodeEditor::loadFile` (src/ui/codeeditor.cpp) already loads text up to 5MB and rejects null bytes; `editorLanguageLabel` already maps `.md -> "markdown"`.
- lazycoder opens files via `ContextPanel::showFile` (tabbed, text->editor, else preview) rather than direct pane tabs. This indirection is where "files not opening" can silently fail.

## Current state (verified by reading code)
- `Sidebar::populateFiles` (new FileTree integration) relies on `FileTree::onFileActivated` to emit `fileOpenRequested`. Manual `clicked` connect was removed, so if `onFileActivated` does not fire (e.g. row not wired, or folder toggle swallowing), nothing opens.
- `MainWindow::openFile` -> `context_->showFile(absolute)` -> `ContextPanel::showFile` -> `activateTab` (calls `show()`). Text -> `ensureEditor`/`loadFile`; else preview.
- `fileOpenFolderRequested` -> `QDesktopServices::openUrl(folder)` (external file manager) — this is the "opens in file manager" path.
- `ContextPanel::isOpen()` == `isVisible()`; `applyPanelWidths` sizes only when open.

## Affected files
- `src/ui/filetree.h/.cpp` — `FileTree`, `FileTreeRow`, `onFileActivated`.
- `src/ui/sidebar.cpp/.h` — `populateFiles`, `setFlatEntries`, `refreshFiles`, `setActiveFile`, creation wiring.
- `src/ui/mainwindow.cpp/.h` — `openFile`, `fileOpenFolderRequested` handler, `context_`.
- `src/ui/contextpanel.cpp/.h` — `showFile`, `buildFileBody`, `ensureEditor`, `activateTab`.
- `src/ui/filepreview.cpp/.h` — `makeFilePreview` (non-null for all kinds).
- `src/ui/codeeditor.cpp/.h` — `loadFile`, `editorLanguageLabel`; candidate for porting viginity's `load` large-file handling.
- `src/ui/filetree.cpp` — context menu wiring.

## Tasks
1. Diagnose the click path (temporary `qDebug`, remove before finish):
   - Add logging in `FileTree::addNode` (file branch click), `Sidebar` `onFileActivated` lambda, `MainWindow::openFile`, `ContextPanel::showFile`, `activateTab`.
   - Run app, click a file, capture which step fires. This distinguishes "row click swallowed" from "openFile not called" from "showFile fails".
2. Fix click wiring (likely root cause):
   - Do not rely solely on `onFileActivated`. In `Sidebar::populateFiles`, wire `child->clicked` directly to `emit fileOpenRequested(path)` for files (single emission). For folders, wire nothing on click (toggle handled by checkable state).
   - In `setFlatEntries` (search results), wire file entries to `fileOpenRequested`; folder entries to no-op.
   - Guard against double emission: remove the `onFileActivated` lambda or make it a no-op fallback. Keep exactly one emission per click.
3. Folder clicks must never open the file manager:
   - Remove `fileOpenFolderRequested` emission from folder clicks (keep it only in the right-click context menu "Open folder").
4. Context panel must become visible and sized on open:
   - Verify `activateTab` -> `show()` + `becameVisible` -> `applyPanelWidths()`. If `context_` stays zero-width, call `applyPanelWidths()` explicitly in `openFile` after `showFile`.
   - If the panel is collapsed, call the existing toggle/show path.
5. Adopt viginity's robust open-file flow (port, don't rewrite):
   - Port `viginity-qt/src/MainWindow.cpp::openFilePath` pattern into `MainWindow::openFile`: guard `isFile()`, normalize absolute path, dedupe already-open tabs, create editor, `load()`, on failure delete and return (no crash/dead tab).
   - Reuse lazycoder's `ContextPanel` tab model, but route text files through a single `openFile` path with the viginity dedupe/load guards.
6. Port large-file handling from viginity's `CodeEditor::load` into lazycoder's `CodeEditor::loadFile` (or add a `load(path)` overload): head-only materialization above 8MB, BOM strip, EOL preserve, language detection via `LanguageRegistry` (or keep `editorLanguageLabel`). Guard LSP/auto-save for large files.
   - Scope: text files only; non-text still use `makeFilePreview`.
7. All file types supported (no dead tabs):
   - `buildFileBody` routes Text->editor, others->preview. On `ensureEditor` failure, fall back to `makeFilePreview` (already done) — verify non-null for every kind.
   - `makeFilePreview`: Text kind returns `makeExternalCard` (done); Csv/Spreadsheet/Document fall through to final `makeExternalCard`.
   - Files >5MB or containing `\0`: show generic card, not "Could not open".
8. Markdown in the inbuilt editor:
   - `editorLanguageLabel` already maps `.md -> "markdown"`. Ensure highlighter handles unknown modes without error (it does). Optional: add markdown highlighting mode (out of scope for minimal fix).

## Edge cases
- Clicking a folder: expands/collapses only, no external app.
- Clicking a file twice: `showFile` activates existing tab (no duplicate).
- Empty / huge / binary files: preview card, no crash, no dead tab.
- Files in search results: clicking a file opens it; clicking a folder is a no-op.
- Context panel hidden/collapsed: opening a file shows it and applies widths.
- Large files (>5MB): load head, stream rest (from viginity).

## Validation
- Build: `cd build-dbg && ninja lazycoder` (no errors).
- Run app; open a workspace; click a folder -> expands/collapses, no file manager. Click `.md`, `.cpp`, `.json`, image, pdf -> opens in right-hand panel.
- `test_sidebar` passes (7/7).
- Offscreen smoke: exit 124.
- Remove temporary `qDebug` lines before finalizing.

## Open questions
- Should the context panel auto-open on file click even when the user has explicitly closed it, or respect the closed state?
- Should folder clicks in search results expand the folder in the tree, or be a no-op?
- How much of viginity's editor (LSP, autocomplete, minimap, multi-pane splits) should be ported vs. just the robust open/load flow? Recommend: open/load flow + large-file handling only; LSP/autocomplete stays lazycoder's existing (or none) to limit risk.
EOF
echo written