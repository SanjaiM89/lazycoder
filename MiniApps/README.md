# LazyCoder MiniApps

Native C++/Qt6 mini applications that ship inside the LazyCoder desktop app.
Each mini app lives in its own folder and is picked up automatically by the
`MiniApps/*/*.cpp` glob in the root `CMakeLists.txt`; headers are available as
`<miniapp>/<Header>.h` through the public `MiniApps` include directory.

| MiniApp | Folder | What it does |
| --- | --- | --- |
| **LazyCoder Studio — 3D Architecture & Planning** | [`pascal/`](pascal/README.md) | Native Qt6 rewrite of the Pascal Editor: procedural architectural plan generation, 3D/orthographic/2D floor plan editing, first-person Walk and free-roam Fly cameras, marked-spot AI edits, levels, materials, site elements, OBJ/SVG/PNG export and OpenStreetMap location context (choose a place on the map and visualize the building there). |

## Adding a MiniApp

1. Create `MiniApps/<name>/` with a `README.md` and native Qt/C++ sources.
2. Put the application's `QWidget` page in the folder and expose an entry point
   from `MainWindow` (menu, command or automatic intent routing).
3. Re-run CMake or let Ninja's `CONFIGURE_DEPENDS` glob pick up new `.cpp` files;
   add a `tests/test_<name>.cpp` suite for logic, UI interactions and exports.
