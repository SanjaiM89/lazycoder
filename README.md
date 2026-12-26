# LazyCoder — Native C++/Qt Rewrite

![LazyCoder home screen](docs/images/home.jpg)

LazyCoder is a native rewrite of the original Electron desktop workspace client, built from the ground up using **C++20 and Qt 6 Widgets**.

The project aims to deliver a fully native desktop experience without relying on Electron, Node.js, Chromium, WebEngine, or embedded web views.

## 🚧 Development Status

**LazyCoder is currently under active development and has NOT reached the beta stage yet.**

The application is currently usable, and its core functionality is already implemented. However, it is still a work in progress, and there is plenty of room for improvement.

Since this is a relatively new native C++ implementation, you may encounter:

- Unexpected bugs and unexpected behaviour.
- Application crashes or stability issues.
- Incomplete features or functionality that may change.
- UI glitches and performance inconsistencies.

Please keep in mind that the current build is intended for experimentation, testing, and development rather than production use.

**Use it, explore it, break it, and report any issues you encounter!**

## Project Structure

```text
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
  tests/        Qt Test suites for non-UI logic and rendering
  resources/    app icon and artwork reused from the original build
  docs/         architecture notes
