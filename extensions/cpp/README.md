# C/C++

C and C++ language support with clangd IntelliSense, clang-format, g++ runner, CMake builds and snippets.

## Features

- Syntax highlighting
- Snippets
- clangd IntelliSense
- clang-format formatting
- C/C++ runner (g++/clang++)
- CMake build task

## Languages

- **C/C++** (`cpp`) — `.c, .cc, .cpp, .cxx, .h, .hh, .hpp, .hxx, .ixx, .inl`

## Snippets

- `cpp.json`

## Language servers

- **clangd** — `clangd --background-index`

## Formatter, run & build tools

- clang-format (formatter)
- g++ -std=c++20 -Wall {file} (run)
- cmake --build build (build)

## Sources & inspiration

- Zed C/C++ language support (clangd) — https://zed.dev/docs/languages/cpp
- Zed extension registry — https://github.com/zed-industries/extensions

## Install

Open the Extensions panel in LazyCoder IDE (Ctrl+Shift+X), find this extension in the
Marketplace, and click Install. LazyCoder downloads the release package from GitHub
Releases and installs it on demand; extensions are not installed by default.
