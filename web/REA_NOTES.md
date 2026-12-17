# claude.ai reverse-engineering notes (REA)

Method: the `reverse-engineer-anything` skill (REA, https://github.com/morluto/rea).
The registered REA MCP server in this environment is stale (its entry point
`~/Desktop/Projects/quoder_rev/tools/node_modules/.bin/rea` no longer exists),
so the same operations were run through the REA CLI fallback the skill
prescribes: `npx -y rea-agents@7.0.0 capture-browser-scenario`.

## What was actually observed

1. **Headless capture (clean profile)** — evidence `ev_cd63885e…`:
   `https://claude.ai/` served a Cloudflare "Performing security
   verification" page (Ray ID `a6b48859cf46fe6e`). No app UI is reachable
   headless from a fresh profile. 17 network transactions; origins were
   `claude.ai`, `challenges.cloudflare.com`, `hagen.challenges.cloudflare.com`.

2. **Headed capture (visible Chromium)** — `https://claude.ai/login`:
   passed the bot check and rendered the public login/marketing page.
   Accessibility tree (verbatim facts used):
   - Cookie consent region with Customize / Reject all / Accept all.
   - "Continue with Google", "Continue with Apple", email textbox +
     "Continue with email", "Download desktop app".
   - Plan section: Free ($0: chat on web/desktop/mobile, search the web,
     create files and run code, memory across conversations, connect apps
     and tools) and Pro ($17/mo annual: more usage, hand off tasks for
     finished docs/slides/sheets/designs, plus data/code features).
   - 137 asset transactions from `assets-proxy.anthropic.com`, captcha
     origins (hCaptcha) present.

## What was NOT observed (unknowns)

- The signed-in app shell (sidebar, composer, artifacts pane, settings
  pages) requires a Claude account; no credentials were available or used,
  and none should be entered into a capture. Everything below that line in
  this implementation is reconstructed from the layout the user described
  (their settings screenshot + "same like claude.ai layout"), the public
  plan/feature list above, and LazyCoder's own desktop UI — it is an
  original implementation in LazyCoder's charcoal+violet theme, not a copy
  of Claude's assets, text or code.
- Voice features were explicitly excluded by the request.

## Layout decisions taken from the evidence + request

- Left sidebar: brand, **New chat**, chat search, **Projects**, grouped
  recents (Starred / Today / Previous 7 days / Older), account footer menu
  (Account, Models & keys, Connectors, Skills, sign out) — mirrors the
  described Claude shell; behaviour is ours (Postgres-backed sessions).
- Centred chat column: greeting + suggestion chips on the empty state,
  user messages as right-aligned bubbles, assistant answers full-width
  plain text with hover actions (Copy / Edit / Retry), collapsible
  "Thinking" for reasoning deltas, tool-activity rows for MCP calls.
- Bottom composer: rounded box, attach (＋) menu with files/skills/
  document shortcuts, slash menu (`/skill:name`, commands), model chip
  opening the **LazyCoder desktop model picker** (provider rail, search,
  grouped list with `current`/`∞`/`Ctrl+N`, REASONING pane, Access from
  the composer / Model settings footer — see `src/ui/composer.cpp`).
- Right **artifacts pane** with Preview/Edit tabs, version history and
  real downloads — the mechanism behind "create/edit PDF, Excel, documents".
- Full-page **Settings** with searchable left nav: Account, General,
  Models & keys (BYOK endpoints; keys stay in the browser), Connectors
  (MCP stdio/HTTP servers + tools), Skills (add/edit/import SKILL.md),
  Memory (Neo4j facts), Data controls (export/delete), About (storage
  health: Postgres `lazycoderweb` + Neo4j).

Re-capture instructions (with a signed-in browser the user controls):
`rea capture-browser-scenario` in connect mode against that browser's CDP
endpoint, or `list-browser-targets` + `inspect-web-page` passively.
