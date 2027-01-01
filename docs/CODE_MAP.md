# Code map

Where to look for what. Every file starts with a line that says what it holds.

## By question

| Something about ... | is in |
|---|---|
| one picture from beginning to end | `src/render/draw.cpp`, `WorldView::Draw`: a list of steps, each a function of its own |
| what the steps hand on to each other | `src/render/shot.h` (`Shot`), `src/render/parts.h` (`Parts`, `Part`) |
| which objects are drawn, level of detail, fading, holes, loading order | `src/world/choose.cpp` |
| grass | `src/world/grass.cpp` |
| models on the graphics card, memory, throwing out | `src/world/models.cpp`; textures: `src/render/atlas.cpp` |
| the click on an object | `src/world/pick.cpp`; what is shown about it: `src/ui/world_panel.cpp` |
| how a kind of material looks | read from the file: `src/materials` (table below); drawn: `src/render/solid.cpp`; shaded: `src/shaders/world` |
| decals, tyre marks, dirt on roads | `src/render/decals.cpp`, `src/shaders/world/surface.hlsl` |
| ground raised by its height maps | `src/shaders/raised.hlsl`, `Raise` in `src/render/bind.cpp` |
| depth in flat surfaces (parallax) | `src/shaders/world/deep.hlsl`, `Depth` in `src/materials/part_maker.cpp` |
| the sea's waves | `src/render/ocean.cpp` (spectrum, transform, maps), `Sea` in `src/shaders/water.hlsl` |
| rivers and canals that flow | `PartMaker::Water` in `src/materials/water_parts.cpp` (pictures of a tile), `River` in `src/shaders/water.hlsl` |
| waves that break on the shore | `src/render/shore.cpp` (files, maps, the raised grid), `src/shaders/shore.hlsl`; which map tile lies where: `src/render/shore_tiles.h` |
| algae and dirt on the water | `PartMaker::Scum` in `src/materials/water_parts.cpp`, `src/shaders/scum.hlsl` |
| water | `src/render/water.cpp`, `src/shaders/water.hlsl` (still), `flow.hlsl` (running); from the file: `src/materials/water_parts.cpp` |
| sun, sky, exposure, colours of the hour | `src/render/light.cpp`, `sky.cpp`; the game's settings: `src/formats/timecycle_files.cpp` |
| clouds | `src/render/clouds.cpp`, `src/shaders/clouds.hlsl` |
| wind in trees | `src/render/wind.cpp` (its speed, the plants' files), `src/shaders/wind.hlsl` (how they bend) |
| hanging cloth, ropes | `src/world/cloth.cpp` (the game's sheets and our solver), `src/render/cloths.cpp` (who moves), `src/shaders/cloth.hlsl` |
| rain, puddles | `src/render/rain.cpp` (drops), `weather_draw.cpp`, `src/shaders/world/wet_ground.hlsl` |
| lamps near, city lights and lit windows far | `src/render/lamps.cpp`, `src/shaders/world/lamps.hlsl`; `src/render/far_lamps.cpp`, `src/shaders/far_lights.hlsl` |
| glowing signs, screens | `src/materials/glow.cpp`, `src/shaders/world/glow.hlsl` |
| rooms behind windows | `src/materials/special_parts.cpp` (`Room`), `src/shaders/world/rooms.hlsl` |
| bloom, tone curve | `src/render/bloom.cpp`, `src/shaders/bloom.hlsl`, `grade.hlsl` |
| ray traced shadows | `src/render/shadows.cpp`, `rt_shadow.cpp`, `src/shaders/rt/rt_shadow.hlsl` |
| falling and splashing water | `src/render/effects.cpp`, `src/shaders/particle.hlsl` |
| where things stand on the map, interiors, lamps, what scripts load | `src/world/world_index.cpp` (makes the index), `src/ui/world_load.cpp` (loads it) |
| batch LODs | `src/ui/batch_lods.cpp` |
| clothes, hair, bones, the GLB file | `src/characters` |
| vehicles: looks, parts, paint, where wheels go, what is written on them | `src/vehicles/garage_data.cpp`; stickers and liveries `stickers.cpp`; the tab `src/ui/vehicle_tab.cpp`, its GLB `src/ui/garage_glb.cpp` |
| reading the game's archives | `src/formats/rpf9.cpp`; `.ttpf`: `src/formats/ttpf.cpp` |
| a tab, a panel, a setting | `src/ui` (table below) |
| what the program is started with | `src/ui/command_line.cpp` |
| Direct3D 12 | `src/render/d3d12_layer.cpp`; the window's device: `src/ui/device.cpp` |

## Modules

`core` uses nothing else, `formats` only `core`. `world` and `render` belong together: the class `WorldView` chooses in the one and draws in the other.
`ui` uses all of them. (`src/ui/app_common.h`, the device and a few helpers, is also included by `atlas.cpp`, `clothes.cpp` and `hair.cpp`.)

- **`core`**: json, threads (`parallel.h`), timing (`perf.h`), hashes of shader parameters (`hashes.h`), version
- **`formats`**: files of the game. `geometry` (vertices, meshlets), `raw_models` (geometry alone), `rpf9`, `crypt`, `ttpf`, `texdict`, `pso` / `readers` / `decode.h` (trees for the Decoded tab), `pres.h` (map files), `timecycle_files`
- **`world`**: `world_index`, `places` (what lies where in the archives), `world_view.h` (the class `WorldView`: options at the top, the steps of a picture in the middle, what it holds at the end) with `world_view.cpp`, `choose`, `grass`, `models`, `pick`
- **`materials`**: `native_mesh` opens a model, `part_maker` makes each of its parts
- **`render`**: everything drawn
- **`shaders`**: `world.hlsl` puts the files of `shaders/world` together; the build puts all of it into the program (`tools/embed_shaders.cpp`)
- **`vehicles`**: `garage_data` (the game's records: which models make a vehicle, where they go, its 256 paint rows), `stickers`; drawn by `shaders/world/vehicle.hlsl`, `dirt.hlsl` and `shaders/lens.hlsl` (lamps, glass)
- **`characters`**: `clothes` (the tab), `clothes_data`, `hair`, `rig`
- **`ui`**: windows and tabs

What the numbers in the code stand for: `docs/reverse-engineering/NAMES.md`.

### Materials: `PartMaker::Make` in `src/materials/part_maker.cpp` is the list of steps

| File | Kinds |
|---|---|
| `layers.cpp` | one texture with an overlay, terrain (four layers), walls of two to four layers, weathered paint |
| `water_parts.cpp` | still, running and falling water, marsh |
| `special_parts.cpp` | power lines, sign lettering, vehicle props, cloth, rooms behind windows |
| `glow.cpp` | lamps, neon, lit signs, screens |
| `part_maker.cpp` | what all share: palette, colours, relief, close-up detail, normal maps, second texture coordinates |
| `shader_params` | textures and constants of a material, and the blocks of numbers our shaders read |
| `special` | what a model needs beyond its file: texts of signs, vehicle colours, plant pictures |

A new material parameter: its hash in `core/hashes.h`; read in the family's file and `part.set(...)`; taken over in `src/ui/model_loader.cpp` (`ParseParts`)
and `src/world/models.cpp` (`OnMesh`) into `WorldSubmesh`; bound in `src/render/bind.cpp`; used in `src/shaders/world`. What is still missing: [MATERIAL_GAPS.md](MATERIAL_GAPS.md).

### Windows

| File | Holds |
|---|---|
| `main.cpp` | the window, its loop, the menu |
| `app.cpp`, `app_state.h` | the modes that read the game's archives, and their common state `S` |
| `archive_tree.cpp`, `archive_preview.cpp`, `service.cpp` | RPF9 archives: tree and search; previews; the threads that answer |
| `world_tab.cpp`, `world_panel.cpp`, `world_load.cpp`, `model_loader.cpp` | World: the picture and its texts; options, info, places; loading the map; the threads that read models |
| `model_tab.cpp` | Model |
| `textures_tab.cpp`, `textures_files.cpp`, `textures_state.h` | TTPF textures |
| `settings.cpp`, `game_files.cpp` | settings and the first start; opening the game's files |

## To come

- `export` (OBJ, GLB, PNG; today `src/ui/archive_tree.cpp` and `src/characters/clothes.cpp` write them) and, after it, `project`: beside `ui`, without touching `render`.
- Long files that are one subject each and were left whole: `world_index.cpp`, `d3d12_layer.cpp`, `ttpf.cpp`, `atlas.cpp`, `clothes.cpp`.
