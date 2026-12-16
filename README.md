# LazyCoder - native C++/Qt rewrite

This directory contains the native rewrite of the original Electron desktop workspace
client in **C++20 and Qt 6 Widgets**. It does
not load the Electron app, Node.js, Chromium, WebEngine or any web view: every
window, widget, icon and animation is implemented in C++ with Qt.

```
c_rewrite/
  CMakeLists.txt
  src/
    main.cpp
    core/       theme, paths, settings, conversation store, logging
    agent/      SSE parser, chat client, tools, context, goals, agent loop
    platform/   docker, workspace
    ui/         icons, widgets, titlebar, sidebar, composer, home,
                auth window, thinking panel, thread, context panel,
                settings, main window
  tests/        Qt Test suites for the non-UI logic and rendering
  resources/    app icon and artwork reused from the original build
  docs/         architecture notes
```

## Build

Requirements: CMake 3.21+, a C++20 compiler, Qt 6.5+ (Core, Gui, Widgets,
Network, Concurrent, Test).

```bash
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
```

Run:

```bash
./build/lazycoder --workspace=/path/to/project
```

Terminal client (same loop, engines, vault and sessions; see `CLI.md`):

```bash
./build/lazycoder-cli --workspace=/path/to/project   # full-screen TUI
./build/lazycoder-cli -p "summarize this repo"       # one-shot print mode
```

Tests:

```bash
cd build && ctest --output-on-failure
```

See `BUILD.md` for packaging, `ARCHITECTURE.md` for the module design,
`MIGRATION.md` for moving an existing profile over, `FEATURE_PARITY.md` for the
honest status of each original feature and `TESTING.md` for the test strategy.

## Status

The reference build is `qoder-rebuild` (LazyCoder 0.6.3), the Electron app in
this repository, not the vendor package. Its `forest-dark` theme is the default
(`#191b1a` page, `#222523` container, `#4d9c61` primary, `#73cd94` accent). The
shell follows its stylesheet: a 40px title bar, a 40px dock rail, a 244px
sidebar, a plain main area and a 24px status bar. The welcome card is 690x446
on `bg-container` with no border, a 28px primary pill, a language pill and a
352px art column (`TESTING.md` has the measurements).

The home screen, task thread, streaming agent loop, tool execution,
project-scoped Docker panel, settings and JSON-compatible session store are
implemented and tested. `FEATURE_PARITY.md` lists what is still missing (for
example the vendor cloud agent, accounts and the extension host) - nothing is
claimed as done unless it exists in the build.

The post-login pages inside the card were never captured from the shipped
client because that needs a vendor account. Their content is reconstructed from
the recovered renderer code, so only the shell around them is proven against
the original.
