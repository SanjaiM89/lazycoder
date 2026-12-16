# Building LazyCoder (native)

## Toolchain

| Requirement | Minimum | Notes |
| --- | --- | --- |
| CMake | 3.21 | `cmake --version` |
| C++ compiler | C++20 | g++ 11+ or clang++ 14+ |
| Qt | 6.5 | 6.8.2 is what this tree is developed against |
| Ninja or Make | any | Ninja is used in the examples |

Qt modules: `Qt6::Core Qt6::Gui Qt6::Widgets Qt6::Network Qt6::Concurrent
Qt6::Test`. On Debian/Ubuntu:

```bash
sudo apt install cmake ninja-build g++ qt6-base-dev qt6-base-dev-tools
```

Runtime helpers used by features, not required to build: `git` (status/branch),
`docker` (Docker panel and docker tools), `bash` (command tool).

## Configure and build

```bash
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build -j"$(nproc)"
```

Debug build with sanitizers:

```bash
cmake -S . -B build-debug -G Ninja -DCMAKE_BUILD_TYPE=Debug \
  -DCMAKE_CXX_FLAGS="-fsanitize=address,undefined -fno-omit-frame-pointer"
cmake --build build-debug -j
```

## Run

```bash
./build/lazycoder --workspace=/home/user/Projects/my-project
```

Without `--workspace` the app opens the last project from `settings.json`, or
the current directory. The user data directory defaults to
`~/.config/LazyCoder` and can be overridden with `LAZYCODER_USER_DATA`
(the same variable the Electron build honours).

Debug self-capture (used by the UI smoke test):

```bash
LAZYCODER_SCREENSHOT=/tmp/ui.png QT_QPA_PLATFORM=offscreen ./build/lazycoder
```

## Tests

```bash
cd build
ctest --output-on-failure
```

Each `tests/test_*.cpp` is a standalone Qt Test executable.

## Terminal CLI

The same build produces `lazycoder-cli` (disable with
`-DLAZYCODER_BUILD_CLI=OFF`). It reuses the core/agent/platform sources on
`QCoreApplication`; see `CLI.md` for usage.

## Install

```bash
cmake --install build --prefix /usr/local
```

This installs `bin/lazycoder`, `bin/lazycoder-cli` and the hicolor icon. A desktop entry is provided
in `packaging/lazycoder.desktop`.
