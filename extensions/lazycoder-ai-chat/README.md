# LazyCoder AI Chat (Zed binary extension)

Project-scoped AI chat for the LazyCoder IDE. It uses the desktop app's agent
engine, model picker, tools, permissions, attachments, skills, goals and
Charcoal theme, and it is bound to the folder currently opened in the IDE.

## Install

The IDE seeds this bundled extension on first run. To reinstall or move it to
another profile, open **Extensions** in the IDE activity bar and choose
**Install folder…**, then pick this directory (`extensions/lazycoder-ai-chat`).
You can also install the pair with **Install .wasm…** using `extension.wasm`
and `extension.toml`.

## Package format

- `extension.toml` — Zed schema 1 manifest with the `ai_chat` capability.
- `extension.wasm` — WebAssembly core module compiled from `src/extension.c`
  with a `lazycoder.metadata` custom section carrying the capability metadata.
- `build.sh` — rebuilds `extension.wasm` (requires clang with wasm32 support).

## Behavior

When enabled, the extension adds an **AI Chat** activity-bar item and right-side
chat dock to the IDE. It refuses to create a conversation without an open
project folder, and switching folders switches to that project's own chat
session. The agent runs with the IDE project folder as its workspace and is
hidden from the desktop task list. Disabling or uninstalling the extension
removes the chat UI.
