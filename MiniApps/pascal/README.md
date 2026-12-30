# LazyCoder Studio — native C++ / Qt6 architecture editor

`MiniApps/pascal/` is LazyCoder's native C++ / Qt6 rewrite of the Pascal Editor
(<https://github.com/pascalorg/editor>), branded as **LazyCoder Studio — 3D
Architecture & Planning** and embedded directly in the LazyCoder desktop app.

Everything is drawn with native Qt Widgets / `QPainter` (no WebView, no
JavaScript runtime, no OpenGL requirement). The editor works fully offline and
is available on Linux, macOS and Windows wherever LazyCoder builds.

## Opening LazyCoder Studio

- **Automatically from chat**: ask LazyCoder for architecture, interior, site
  or space-planning work — for example *"Design a modern 3-bedroom house with a
  garden and pool"*, *"plan a boutique cafe layout"* or *"create a floor plan
  for a clinic"*. LazyCoder creates a **new chat**, stores the brief and the
  generated plan summary in it, and opens LazyCoder Studio with the plan loaded.
  Ordinary coding prompts (refactors, API architecture, sprint planning, bug
  fixes) are left untouched.
- **Explicitly**: File → *Open LazyCoder Studio (3D Architecture)*, View → same,
  the `/studio` or `/pascal` chat command, or `MainWindow::showPascal()`.
- **Back to chat**: the **Back** button in Studio returns to the chat you came
  from; the scene stays loaded in Studio for the rest of the app session.

## Features

| Area | What LazyCoder Studio provides |
| --- | --- |
| **3D viewport** | Software-rendered perspective 3D, orthographic 3D and 2D floor plan modes; orbit (right-drag / Orbit tool), pan (middle-drag / Pan tool), wheel zoom, fit view (`F` / `R`), axis gizmo, sky/daylight backdrops, sun lighting and shadows, procedural material patterns, roof/wall/opening detail, room labels, dimensions. |
| **Walk & Roam** | First-person **Walk** mode starts inside the largest room at a clear spot, with WASD/arrow movement, Shift run, drag-to-look, wall/door/furniture collision, floor/stair height tracking and interior ceiling/lighting. **Roam** is a free-fly camera through the house with WASD + Q/E (or Space/Ctrl) vertical movement, drag look and Shift boost. Both show a walkthrough HUD (room/level, mode badge, crosshair, control hints) and return to orbit with `Esc`. |
| **Marked-spot AI edits** | Mark tool / `M` places a pin on the floor, wall, opening or furniture in 3D/2D (or at the Walk/Roam crosshair). The AI Planner shows the marked target/room context, suggestion chips and an **Apply at marked spot** action; prompts are routed to location-aware edits such as *add a plant here*, *add a floor lamp here*, *add a window here*, *paint this wall sage green*, *make it bigger*, *duplicate it* or *make this room brighter*. Marks persist across edits and clear on new/load/generate. |
| **Building shell** | Site terrain, floor slabs, rooms with material floors and area calculation, exterior/interior walls with automatic openings cut out for doors and windows, columns, staircases, gable/hip/flat roofs, porch canopy. |
| **Openings & items** | Doors and windows inserted on walls with wall references; 60+ parametric furniture/fixture catalog items across seating, tables, beds, storage, kitchen, bath, office, lighting, decor and outdoor categories. |
| **Site & landscape** | Grass terrain, boundary fences, trees, planters, entry path, porch, patio decks with outdoor furniture, balconies, swimming pools with decks, detached garages with cars. |
| **Drawing tools** | Select/move, Delete, Measure, Paint, Orbit, Pan, Wall, Room (drag rectangle), Slab, Roof, Door, Window, Column, Stair, Furniture, Tree, Fence. Grid snapping (configurable). |
| **Templates & AI Planner** | Nine procedural templates — family house, city apartment, luxury villa, modern office, boutique cafe, medical clinic, school, retail store, creative studio. Natural-language planner generates a complete furnished plan and applies short follow-up edits such as *add a bedroom*, *add a pool*, *add a garage*, *add a floor*, *remove roof*, *make it bigger*, *brick walls*, *wood floors*, *single storey*, etc. When a spot is marked, follow-ups are applied at that location instead. |
| **Levels** | Multi-storey support with active drawing level, per-level visibility, add/remove level, automatic stair generation and upper-floor duplication. |
| **Materials** | 21 named materials (plaster, beige, sage, slate blue, terracotta, charcoal, concrete, oak, walnut, marble, brick, glass, roof tile, slate, asphalt, grass, water, fabrics, black metal, stainless) applied through the Paint tool or Inspector. |
| **Location & OpenMap** | **Map** tab with OpenStreetMap / OpenMap search (Nominatim geocoding), interactive tile map (click to drop a pin, drag to pan, scroll or +/− to zoom), reverse geocoding of dropped pins, building-footprint preview at true map scale, and **Visualize building here**. The chosen location is stored in the scene and renders real map tiles as the ground in both 3D and Floor Plan views, with site boundary, building and garden placed in that location. Includes tile disk caching, attribution and offline fallback. |
| **Environment** | Sun time/azimuth/altitude, exposure, ambient, sky preset, ground material, grid, snap, show walls below, cutaway, X-Ray, exploded levels, roof/labels/dimensions toggles. |
| **Editing** | Full Inspector (name, level, material, position, rotation, width/depth/height/thickness/sill, visibility, lock, duplicate/delete), Scene tree grouped by level, undo/redo history (80 steps), keyboard Delete/Esc. |
| **Files & export** | Scene save/load as `lazycoder-pascal-scene` JSON, OBJ 3D model export, SVG floor plan export, PNG viewport export. |
| **Branding & theme** | LazyCoder Studio chrome uses the desktop LazyCoder theme tokens (charcoal dark/light, amber accent, Inter typography) and follows live theme changes; the viewport is a graphite canvas with the LazyCoder accent. |

## Architecture

| File | Responsibility |
| --- | --- |
| `PascalTypes.h` | Core value types: `Vec3`, `PascalNode`, `PascalLevel`, `PascalEnvironment`, `PascalSceneData`, `PascalMarkedSpot`, node type enum, material library, room labels. |
| `PascalDocument.h/.cpp` | `QObject` scene model: CRUD, selection, levels, undo/redo snapshots, JSON serialization (`lazycoder-pascal-scene` v1), OBJ/SVG export, statistics and summary text. |
| `PascalPlanGenerator.h/.cpp` | Intent detection (`detectPascalIntent`), item catalog, procedural layout + shell + furnishing generator for all templates, site extras and natural-language prompt edits (`generatePlan`, `applyPromptEdit`, marked-spot `applyPromptEditAt` and suggestion chips). |
| `PascalViewport.h/.cpp` | Native `QWidget` renderer: orbit and first-person Walk/Roam cameras, 3D projection/clipping, painter's-algorithm face sorting, procedural materials/lighting/shadows, wall/opening/roof/furniture geometry, marked-spot raycasting and pins, walkthrough HUD, 2D floor plan symbols, dimensions, labels, hit-testing, all drawing tools and mouse/keyboard interaction. |
| `PascalOpenMap.h/.cpp` | OpenMap / OpenStreetMap client: Web Mercator tile math, asynchronous tile loading with memory + disk cache and concurrency limiting, Nominatim place search and reverse geocoding, configurable endpoints/API key, attribution. |
| `PascalMapWidget.h/.cpp` | Interactive native `QWidget` map: OSM tile rendering, pan/zoom/click-to-pick, selection pin, true-scale building footprint overlay, zoom controls, attribution and offline/loading fallback. |
| `PascalPage.h/.cpp` | The branded Studio application shell: top bar, icon rail, Build/Items/Site/Paint/Levels/Scenes/AI panels, view bar, floating tool dock, status bar, right-hand Inspector/Scene/Environment/Map/Plan tabs, save/load/export dialogs, LazyCoder theme integration. |
| `tests/test_pascal.cpp` | Intent detection, plan generation, document undo/redo/roundtrip/exports, prompt edits, OpenMap math/geocoding parsing/map context, marked-spot AI edits, Walk/Roam movement/collision/HUD, page/UI/tool interaction, and MainWindow auto-open/new-chat integration. |

### Scene format

`PascalDocument::toJson()` writes a versioned, human-readable JSON document:

```json
{
  "format": "lazycoder-pascal-scene",
  "version": 1,
  "app": "LazyCoder Studio",
  "name": "Modern 3-family house",
  "buildingType": "house",
  "location": { "name": "Gateway of India", "latitude": 18.9219661, "longitude": 72.8345657, "zoom": 17, "provider": "OpenStreetMap" },
  "levels": [{ "id": "level-1", "name": "Ground floor", "elevation": 0, "height": 3 }],
  "environment": { "sunTime": 14, "snapSize": 0.25, "showGrid": true, "showMapContext": true },
  "nodes": [
    { "id": "room-1", "type": "room", "name": "Living room", "width": 6, "depth": 4.6, "area": 27.6 }
  ]
}
```

Nodes reference their level via `levelId`; doors and windows reference their
host wall through `extra.wallId`, which lets both 2D and 3D views cut the wall
around openings.

## OpenMap / location setup

LazyCoder Studio uses the open OpenStreetMap stack by default (no API key needed):

- **Tiles**: `https://tile.openstreetmap.org/{z}/{x}/{y}.png` (cached under the app cache directory `openmap-tiles/<z>/<x>/<y>.png`, max 6 concurrent requests, required LazyCoder User-Agent).
- **Search / reverse geocoding**: Nominatim `https://nominatim.openstreetmap.org/search` and `/reverse` with `format=jsonv2`, `addressdetails=1`.
- **Attribution**: “© OpenStreetMap contributors · ODbL” is shown on the map widget and viewport whenever map context is active.

To point at another OpenMap-compatible tile/geocoding provider or an API key, set any of these environment variables before launching LazyCoder:

| Variable | Purpose |
| --- | --- |
| `LAZYCODER_OPENMAP_TILE_URL` | Tile URL template with `{z}`, `{x}`, `{y}` and optional `{s}` / `{key}` placeholders. |
| `LAZYCODER_OPENMAP_SEARCH_URL` | Geocoding search endpoint (Nominatim-compatible JSON response). |
| `LAZYCODER_OPENMAP_REVERSE_URL` | Reverse geocoding endpoint. |
| `LAZYCODER_OPENMAP_API_KEY` | Optional key: replaces `{key}` in the tile URL and adds `apikey=` to search/reverse requests. |
| `LAZYCODER_OPENMAP_CACHE_DIR` | Override the tile cache directory (used by tests and offline bundles). |

When the network is unavailable, cached tiles still render and missing tiles show a clear offline fallback; coordinates can still be applied and stored in the scene.

## Controls

| Action | Input |
| --- | --- |
| Select / move | Select tool, click element, drag |
| Orbit | Right-drag (3D) or Orbit tool |
| Pan | Middle-drag, right-drag in 2D, or Pan tool |
| Zoom | Mouse wheel, view bar + / − |
| Fit view | View bar fit button, `F`, or `R` |
| Cancel drawing / clear measurement | `Esc` |
| Delete selection | `Delete` / `Backspace` |
| Switch views | `1` 3D, `2` Floor plan, `3` Ortho |
| Wall / fence | Click start, click end |
| Room / slab | Press and drag rectangle |
| Door / window | Click on a wall |
| Furniture | Pick in Items panel, click in viewport |
| Measure | Click two points |
| Paint | Pick material in Paint panel, click element |
| Choose location | Right panel **Map** tab: search a place, click the map to drop a pin, or drag/scroll the map; then **Visualize building here** |
| Clear location | **Clear** in the Map tab (or toggle **Show map as ground** off to keep the location but hide the map ground) |
| Walk through house | Dock **Walk** button: WASD/arrows move, Shift run, drag to look, wheel dolly, `M` mark at crosshair, `Esc` exit |
| Free-roam camera | Dock **Roam** button: WASD fly, Q/Space down, E/Ctrl up, Shift boost, drag to look, wheel dolly, `M` mark at crosshair, `Esc` exit |
| Mark a spot for AI | Dock **Mark** button or `M` in 3D/2D: click floor/wall/opening/item (in Walk/Roam, press `M` at the crosshair); then describe the work in **AI Planner** or use a suggestion chip |

## Building and testing

The app lives in `MiniApps/pascal/` and is part of `lazycoder_core`
(`CMakeLists.txt` globs `MiniApps/*/*.cpp` and adds `MiniApps` to the public
include path, so existing `pascal/...` includes keep working). Build with the rest of LazyCoder:

```bash
cmake -S . -B build -G Ninja
ninja -C build lazycoder test_pascal
QT_QPA_PLATFORM=offscreen LAZYCODER_USER_DATA=/tmp/lc-pascal-test ./build/test_pascal
```

Set `PASCAL_SHOT_DIR=/tmp/pascal-shots` when running `test_pascal` to also
capture 3D, floor plan, Items, Paint, Scenes, AI, Map tab, map-context,
marked-spot, Walk and Roam screenshots for visual review. The OpenMap test uses local cached test tiles
under a temporary cache directory and does not depend on external network
access.

## Upstream relationship and licensing

LazyCoder Studio is a clean-room C++/Qt6 implementation inspired by the
workflow, layout and feature set of the open-source Pascal Editor (MIT). It
does not embed or copy Pascal's web application bundle, TypeScript source or
separately licensed assets; all geometry, UI widgets, icons and procedural
templates here are native Qt/C++ generated by LazyCoder.

The upstream TypeScript project is a large React Three Fiber/WebGPU editor with
some web-specific capabilities (GPU rendering, glTF/scan import, MCP server
bridge, collaborative AI agent loop). LazyCoder Studio focuses on the complete
architectural planning workflow — template/LLM-style plan generation, 3D/2D
editing, levels, materials, site and export — in a self-contained native app
that runs offline inside LazyCoder.
