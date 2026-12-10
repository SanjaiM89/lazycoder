# Migration from the Electron build

The native app deliberately uses the same profile layout as the Electron app,
so an existing installation can be opened without losing work.

## What is shared

| File | Written by | Compatibility |
| --- | --- | --- |
| `settings.json` | both | Same keys; unknown keys are preserved on save |
| `conversations.json` | both | Same session/message schema; unknown fields preserved |
| `automations.json` | Electron | Not read yet by the native app |
| `window-state.json` | both | Same geometry keys |
| `secrets.json` | native only | Electron secrets are encrypted with `safeStorage` and cannot be decrypted by the native app |

Profile location: `~/.config/LazyCoder` (or the directory in
`LAZYCODER_USER_DATA`, which both builds honour).

## Recommended steps

1. **Back up the profile** before the first native run:
   ```bash
   cp -a ~/.config/LazyCoder ~/.config/LazyCoder.backup-$(date +%Y%m%d)
   ```
2. Close the Electron app.
3. Build and start the native app:
   ```bash
   ./build/lazycoder --workspace=/path/to/project
   ```
   Existing tasks and settings appear in the sidebar immediately.
4. Re-enter the model API key once in Settings → Models. The Electron key was
   encrypted with Chromium's `safeStorage`; a native app cannot read it. The
   key is then stored in `secrets.json` with mode 0600.
5. If anything looks wrong, restore the backup:
   ```bash
   rm -rf ~/.config/LazyCoder && mv ~/.config/LazyCoder.backup-... ~/.config/LazyCoder
   ```

## What carries over

- All tasks, titles, messages, reasoning, tool calls and their outputs.
- Goals and their phase/round counters.
- File-change records and pinned/archived flags.
- Settings: theme, model endpoint, permissions, sidebar width, profile.
- Workspace paths and per-task workspaces.

## What does not carry over yet

- The API key (re-enter once; see above).
- Engine session ids (`opencodeSessionId`, `claudeSessionId`, …) - kept in the
  JSON but unused, because the native build only ships the local and Anthropic
  engines for now.
- Automations, the usage history and the terminal history (not read yet).

## Rollback

The native app only adds keys; it never removes fields it does not know. The
Electron build can reopen the same profile after a native run. Keep the backup
until you are satisfied with the migration.
