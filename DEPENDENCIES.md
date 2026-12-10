# Dependencies

## Build time

| Dependency | Version used | Purpose |
| --- | --- | --- |
| CMake | 3.31.6 | Build system (`cmake_minimum_required 3.21`) |
| Ninja | any | Generator used in the examples |
| g++ / clang++ | C++20 | Compiler |
| Qt6 Core | 6.8.2 | Base, JSON, strings, file I/O |
| Qt6 Gui | 6.8.2 | Fonts, painting, images |
| Qt6 Widgets | 6.8.2 | Every window and control |
| Qt6 Network | 6.8.2 | Streaming HTTP to model endpoints |
| Qt6 Concurrent | 6.8.2 | Tool execution off the UI thread |
| Qt6 Test | 6.8.2 | Unit test executables |

Debian/Ubuntu package: `qt6-base-dev qt6-base-dev-tools cmake ninja-build g++`.

## Runtime (optional, feature dependent)

| Program | Used for |
| --- | --- |
| `bash` | `run_command` tool |
| `git` | Repository branch/status in the status bar and Environment panel |
| `docker` | Docker panel and `docker_*` tools |

## Deliberately absent

No Electron, Node.js, Chromium, WebEngine, WebView or JavaScript runtime is
linked or executed. The only network protocol is HTTP(S) through Qt Network;
the only storage formats are JSON through Qt Core.

## Fonts

Inter is used when installed (the original design font), with fallbacks to
SF Pro Text, Segoe UI, Ubuntu, Cantarell, Noto Sans and finally the platform
sans-serif. Code uses JetBrains Mono, Fira Code, DejaVu Sans Mono and similar.
