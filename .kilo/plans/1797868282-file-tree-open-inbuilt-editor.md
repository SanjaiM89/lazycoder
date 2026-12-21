# Plan: Make project-tree file clicks open in the inbuilt editor (all file types)

## Prerequisite (do this first, before any other work)
0. **Push the current code to GitHub before starting.**
   - `git status --short` / `git diff --stat` to confirm state.
   - `git add -A` (exclude `agy-stderr.txt`, `stderr.txt`), commit, `git push origin developement`.
   - Verify `git status -sb` shows `## developement...origin/developement` and `git rev-list --left-right --count origin/developement...HEAD` is `0 0`.
   - Do not begin implementation until the push succeeds and the tree is clean.

## Diagnostic findings (verified in a harness)
- The click path works end-to-end: `FileTreeRow::clicked` -> `FileTree::onFileActivated` -> `Sidebar::fileOpenRequested` -> `MainWindow::openFile` -> `ContextPanel::showFile` -> `activateTab` (panel becomes visible, `activeFilePath()` set). A test harness confirmed `spy count=1` and `ctx visible=1, activeFile=...`.
- Therefore "files are not opening" is NOT a broken signal path. Likely causes:
  1. Stale running build (user running an older binary).
  2. UX mismatch: files open in the **right-hand context panel**, but the user expects a **center editor tab** like VS Code.
  3. Folder clicks no longer open the file manager (by design), which can look like "nothing happens".
- The user's reference is `/home/sanjaim/Desktop/Projects/viginity` (`viginity-qt`), a Qt/C++ VS Code clone with a robust tabbed editor (`openFilePath`, large-file streaming, language detection). Plan: port that editor into lazycoder as the primary file viewer.

## Goal
- Clicking a file opens it in an inbuilt editor (center or right pane, tabbed, like VS Code).
- Clicking a folder only expands/collapses; never opens the file manager.
- All file types supported (text incl. markdown in editor; image/pdf/media/csv/spreadsheet/document/binary as preview).
- Reuse viginity's editor implementation where it is better than lazycoder's.

## viginity findings (inspected locally)
- `viginity-qt/src/MainWindow.cpp::openFilePath(path)`:
  - Guards `QFileInfo(path).isFile()`, normalizes to absolute path.
  - Dedupes: if already open in a pane, activates it (or opens a second view in another group).
  - Creates `new CodeEditor(path, pane)`, calls `ed->load(path)`; on failure `delete ed; return;`.
  - Adds tab, sets current, tracks LSP (skips large files), wires save/auto-save.
- `viginity-qt/src/ui/CodeEditor.h/.cpp`:
  - `load(path)` handles large files (>8MB) by materializing only the head (4MB) and streaming the rest on scroll; strips BOM; preserves EOL; detects language via `LanguageRegistry`; supports language overrides via QSettings.
  - `filePath()`, `isDirty()`, `isLargeFile()`, `save()`, `saveAs()`, large-file streaming.
- lazycoder's `CodeEditor::loadFile` already loads text up to 5MB and rejects null bytes; `editorLanguageLabel` already maps `.md -> "markdown"`.
- lazycoder opens files via `ContextPanel::showFile` (tabbed, text->editor, else preview). This works but is right-side only.

## Affected files
- `src/ui/filetree.h/.cpp` — `FileTree`, `FileTreeRow`, `onFileActivated`.
- `src/ui/sidebar.cpp/.h` — `populateFiles`, `setFlatEntries`, `refreshFiles`, `setActiveFile`, creation wiring.
- `src/ui/mainwindow.cpp/.h` — `openFile`, `fileOpenFolderRequested` handler, `context_`, editor panes.
- `src/ui/contextpanel.cpp/.h` — `showFile`, `buildFileBody`, `ensureEditor`, `activateTab`.
- `src/ui/filepreview.cpp/.h` — `makeFilePreview` (non-null for all kinds).
- `src/ui/codeeditor.cpp/.h` — `loadFile`/`load`, `editorLanguageLabel`; candidate for porting viginity's `load`.
- `src/ui/filetree.cpp` — context menu wiring.
- New: `src/ui/editorpane.h/.cpp` (optional) — viginity-style tabbed editor pane if center placement is desired.

## Tasks
1. Push current code (Prerequisite step 0) — already done in this session; re-verify before each implementation run.
2. Restart the app with the latest build and have the user test clicking a file (right-side panel). Confirm whether the issue is staleness or UX. (Diagnostic: already verified in harness.)
3. Keep folder clicks from opening the file manager:
   - Ensure `Sidebar::populateFiles` does not emit `fileOpenFolderRequested` on folder click (already done); folders toggle only.
   - Keep "Open folder" in the right-click context menu.
4. Port viginity's robust open-file flow into `MainWindow::openFile`:
   - Guard `QFileInfo(path).isFile()`, normalize absolute path.
   - Dedupe: if the file is already open in the context panel, activate its tab instead of creating a duplicate.
   - On `ensureEditor`/`load` failure, delete the tab and return (no crash/dead tab), mirroring viginity's `if (!ed->load(path)) { delete ed; return; }`.
5. Port large-file handling from viginity's `CodeEditor::load` into lazycoder's `CodeEditor` (or add a `load(path)` overload):
   - Head-only materialization above 8MB, stream rest on scroll.
   - Strip BOM, preserve EOL.
   - Language detection via `LanguageRegistry` or keep `editorLanguageLabel`.
   - Skip LSP/auto-save for large files.
   - Scope: text files only; non-text still use `makeFilePreview`.
6. All file types supported (no dead tabs):
   - `buildFileBody` routes Text->editor, others->preview. On `ensureEditor` failure, fall back to `makeFilePreview` (done) — verify non-null for every kind.
   - `makeFilePreview`: Text kind returns `makeExternalCard` (done); Csv/Spreadsheet/Document fall through to final `makeExternalCard`.
   - Files >5MB or containing `\0`: show generic card, not "Could not open".
7. (Optional, if user wants center-pane tabs like VS Code) Introduce a tabbed editor pane in the center using viginity's `openFilePath` pattern, reusing lazycoder's `CodeEditor`. This is a larger change; do only if the right-side panel is insufficient. Keep the context panel for previews/diffs.
8. Markdown in the inbuilt editor:
   - `editorLanguageLabel` already maps `.md -> "markdown"`. Ensure highlighter handles unknown modes without error (it does). Optional: add markdown highlighting mode.

## Edge cases
- Clicking a folder: expands/collapses only, no external app.
- Clicking a file twice: activates existing tab (no duplicate).
- Empty / huge / binary files: preview card, no crash, no dead tab.
- Files in search results: clicking a file opens it; clicking a folder is a no-op.
- Context panel hidden/collapsed: opening a file shows it and applies widths.
- Large files (>5MB): load head, stream rest (from viginity).

## Validation
- Build: `cd build-dbg && ninja lazycoder` (no errors).
- Run app; open a workspace; click a folder -> expands/collapses, no file manager. Click `.md`, `.cpp`, `.json`, image, pdf -> opens in panel.
- `test_sidebar` passes (7/7).
- Offscreen smoke: exit 124.
- Remove temporary `qDebug` lines before finalizing.

## Open questions
- Should the context panel auto-open on file click even when the user has explicitly closed it, or respect the closed state?
- Should folder clicks in search results expand the folder in the tree, or be a no-op?
- How much of viginity's editor (LSP, autocomplete, minimap, multi-pane splits) should be ported vs. just the robust open/load flow? Recommend: open/load flow + large-file handling only.
- Does the user want files in the center pane (VS Code style) or the right context panel? Current: right panel. If center, task 7 becomes required.
EOF
echo written