# 09 - Test environment and browser
Per project file `.lazycode/env.yaml` (read it from the user's branch, not from an agent's worktree):
```yaml
image: <Playwright image, pinned to an exact version tag>
network: false
setup: npm ci
start: npm run dev
ready_url: http://localhost:3000
test: npm test
smoke: [ { open: "/" }, { expect_text: "Welcome" } ]
```
Setup needs packages: run `setup` in a separate preparation container with network on, then commit it as a cached image keyed by the lock file hash. Agents then run offline.

Order: setup, test, start, wait for ready_url (60 s), smoke, screenshot, stop.
The browser runs INSIDE the same container (Playwright script `smoke.py` or `smoke.js` that you write, reading the smoke list). Save screenshots under the app data folder and link them to the ticket.
Give agents tools `browser_open(path)`, `browser_click(selector)`, `browser_text()`, `browser_screenshot()`, limited to localhost.
Desktop (Qt) apps: later, with Xvfb. Web apps first.

**Test:** a tiny sample web app: passing smoke, failing smoke, app that never starts.
