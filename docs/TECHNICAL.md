# Technical notes

What is known about the files and how LeonidaWalker draws them. Hexadecimal names are hashes whose text is not known.
Start with the [README](../README.md) for what the program is and how to run it.

## TTPF texture packs

- **List:** search and sort by number, size, format code or BC type; the arrow keys step through textures.
- **Preview:** mip level and decoder (BC1/BC3/BC4/BC5/BC7), single channels (Shift+click shows one in grey), zoom (wheel), pan (drag),
  rotate, flip, the value of the pixel under the cursor, save as PNG.
- **Swizzle:** automatic, linear or a bit pattern of your own. "Find pattern" searches the block layout by looking at the picture; what it
  finds is kept in `ttpf_patterns.txt`.
- **Grid:** small previews, decoded in the background. **Hex:** the ETPF record, an unpacked chunk or the packed bytes.
  **File structure:** header, directory, ETPF and statistics of the format codes.

### File format

Part of this was found while working on the files. The mip / tail layout, the codec ids and the meaning of the ETPF fields were learned from
[bcpack-rs](https://github.com/Ahmet-Dedeler/bcpack-rs) (MIT / Apache-2.0, Ahmet Dedeler) and written again in C++; bcpack-rs adapted that
layout from paryzius' ttpf-viewer.

| Where | What |
|---|---|
| `0x00` | `"RDS5"`, number of directory records, `+0x08/+0x0C`: virtual size, `+0x10`: place of the ETPF / 256 |
| `0x18` | Directory of 64-bit records. Bits 0-25: offset / 256. Codec = (bits 24-29) & 0x3C: 0x00 raw, 0x20 zlib, 0x04-0x1C BCPack. Bits 30-51: virtual address (4 KB). Bits 52-63: zero padding at the end. A record reaches to the next one; the last is an end mark |
| ETPF | 16-byte texture records, then one 64-bit hash per texture, ascending. The ETPF size field is too small for this list in some atlases (terrain, graphics), so it is always read by the number of records |
| Data | A range of virtual addresses per texture, split into chunks |

ETPF record:
- **A:** width-1 (14 bits), height-1 (14), number of mips in the tail (4)
- **B:** number of mips outside the tail (3), DXGI format (7), array size-1 (11), kind of size (2), tile mode (4). The "format code" is DXGI << 3 |
  mips outside the tail: 0x243 = 72 (BC1_UNORM_SRGB) and 3.
- **P:** virtual page (21 bits). **Q:** unknown.

Mip layout (Gfx10): one tail tile shared by the small mips comes first, then the others from small to large, each rounded up to whole tiles. A mip in the
tail stands at a corner given by Morton order. Patterns (tiles in rows): tile modes 1-3 (4 KB) `xyyxxyxyx` for 8-byte blocks, `yyxxyxyx` for 16-byte
blocks; tile mode 0 (64 KB) `xyxxyyxyxyxyx` and `xyxyyxyxyxyx`. This gives the exact virtual size of all 10,909 compressed textures of the sample file.

### Known gaps

BC6H (HDR) textures are shown as a tone-mapped 8-bit preview.

### Test options

`--check-chunks file.ttpf result.txt` (tries to unpack every chunk), `--select N`, `--mip N`, `--tab grid|hex|struct`, `--size 1500x900`, `--find`,
`--capture picture.png` (draws some frames, saves the picture and quits).

## RPF9 archives

Switch to **RPF9 archives** in the top-right corner (or start with `--rpf9`). The program reads the archives itself (`src/formats/rpf9.cpp`, `src/ui/service.cpp`).
Its readers are ports of [OpenVI](https://github.com/PhialsBasement/OpenVI)'s; the Python scripts it once ran as child processes are in `tools/python_reference`.
Needed from outside: OpenVI's lists of names (`data` folder) and, for encrypted files, the key files.
Paths are set in **RPF9 > Settings** and stored in `rpf9_settings.ini` next to the exe.

- **Tree:** every archive, folder and nested archive, loaded as rows are expanded (arrow keys work).
- **Search:** searches the names of every cached table; the first search builds the index (~10-30 s). To cache all
  nested tables, run `tools/make_tables.py`.
- **Tabs:** Info, Hex (first 256 KB), Decoded (PSO / parsed resources / resource readers as a tree), Textures
  (texture dictionaries, v5), 3D, Text.
- **3D:** models (v2/v3/v4) per LOD with the fragment's collision, bounds (v6), navmeshes (v79), stream vertices
  (v18). Orbit/pan/zoom, part colors, normals, UV checker, wireframe, bounding boxes, per-part visibility,
  OBJ export.
- **Textured shading:** each geometry's shader is read for its `diffusetex` parameter (joaat `c8e8c282`).
  Its 64-bit texture hash is looked up in the ETPF hash lists of `<game>/data/ttdb/*.ttpf` (indexed in the
  background, ~350k textures), decoded up to 1024 px and drawn with GPU mips. Parts whose texture is not in
  the atlases (vehicle paint, character textures from v5 dictionaries) are drawn gray; the part tooltip shows
  the hash and the atlas file. "Alpha test" drops pixels with alpha < 0.3.
- **Export:** raw extract, OBJ, PNG.

## World (map streaming)

Pick **World** in the top-right corner (or run `LeonidaWorld.cmd` / `LeonidaWalker.exe --world`). It streams
the whole map (`all`) and starts over the city. **Tiles...** opens a map of all terrain tiles to choose a smaller area.

- `pres.v73` map data (GTA V's ymap): entities with position, rotation, scale, lodDist, childLodDist, numChildren,
  lodLevel and parentIndex (`0xd89231bd`, into the first map named by `0x75d16adf`); instanced rocks/plants with
  3x4 matrices. `pres.v74` (ytyp): archetype boxes and lodDist. A model is the member whose joaat(name) is the
  entity's archetype name, or a drawable of that name in a v4 dictionary (city LODs live in `*_merged` folders).
- City maps list up to ten parent maps and their parentIndex often fits none of them, so only certain links are
  kept (the index entity has children and lies within its childLodDist); the rest are drawn by their own distance
  band (lodDist / childLodDist). A parent whose lodDist is shorter than its childLodDist (SLOD4 roots) gets twice
  its childLodDist.
- The index of the whole map is built once and cached in `~/.cache/openvi/world/`; chosen tiles are cut out of it: what stands in them, and its far models.
- **Load all tiles** (in the tile picker, or `--world-tile all`): every terrain tile and every environment district,
  162,893 maps -> 1.68 M entities, 24.8 M instances, 242 k models, a 2.1 GB `all.bin`. It is built by a streaming
  pass (each map packed into its records as it arrives, instances written straight to the file, parents linked
  afterwards over the packed arrays): ~7 minutes once, with ~6 GB peak (6 index workers of ~800 MB each).
- Map reading skips the generic decoder's per-field dicts for the two big record arrays: instance matrices
  (`0x7ee6cc43` at offset 0 of a 64-byte record) come back as one float array, and grass batch records
  (`ed86f522`, 16 bytes: u16[3] position, normal, colour, scale, AO - GTA V's grassInstanceList; not drawn yet)
  as raw bytes, now drawn (see Grass below). That made the whole-map build 4x faster. The raw tree is used, not `decoded_object`'s
  JSON-safe copy, which cut every list at 2000 items (maps lost entities and instances: +10 k entities).
- Some models are stored under a hashed member name (`#e0ecec8c5f77ca2f` is the whole `sn_42_structure_apt2b`
  building), so the archetype name finds nothing. The ~580 such members under `/map/` are matched by box: an
  unresolved archetype takes the member whose finest-LOD vertex box equals its bbMin / bbMax within 5 cm
  (`~/.cache/openvi/world/hashed_boxes.json`).
- **Memory:** the viewer then uses 3 to 4 GB of RAM (2.3 GB at most while the map opens); with what the driver sets aside for the
  graphics card's own memory it has 6 to 7 GB reserved. Placed entities are kept at 92 bytes (matrix, bounds sphere, distances,
  links), with rotation, scale and box in a side array (for "Invert rotations"). The 26.6 M instances are kept at 32 bytes (place,
  radius, distances, model): the matrix of one is read from `all.bin`, which stays mapped, once it is drawn. Fades are kept in
  blocks, made only where something is drawn. Unpacked chunks of the texture atlases share one store of 256 MB.
- LOD tree as in the game: roots within lodDist are drawn; a parent hands over to its children within its
  childLodDist once all their models are loaded (no holes while streaming). "LOD distance" scales every distance,
  "Finest" stops at a coarser level. Roots are bucketed on 2D grids per lodDist band, so only nearby cells are
  visited each frame.
- Models are requested nearest first, drawn instanced, textured from the ttdb atlases (terrain included), and
  evicted over a GPU budget. Water: see "Water, relief, foliage, detail".
- Controls: drag to look, WASD/arrows, E/Space and Q up/down, Shift/Ctrl speed, wheel speed, H home.
- Materials without a diffuse texture: terrain / road blend shaders draw their four colour layers (params
  `0xCE7B968E`, `0xD883AA9E`, `0x32B9DF09`, `0x3D10F3B7`) mixed by `colour1.g`, `colour1.b`, `colour2.a`; building / prop shaders mix
  clean paint (`0x346394EA`) into weathered paint (`0x7D4F12E2`) by their weathering mask (`0x38EBCDB3`).
  Parameter names are not known; the roles come from looking at the textures.
- Textures are classified when decoded: opaque, cut-out (alpha test), soft (decals: blended in a second pass with
  depth bias, "Decals"), and tiny solid-black placeholders (imposters, LOD signs), which are not drawn.
- Normal maps ("Normal maps"): `0x1E77BF4C` on standard shaders, `0x84C69350` on paint shaders, and one per
  terrain layer (`0xDE84C011`, `0x7E1F7F44`, `0x4C759BF1`, `0x27DBD2BE`, mixed with the colour weights), with
  the mesh tangents (SNORM8 in the vertex).
- GPU memory: models 1.5 GB (plus 0.75 GB for ray tracing structures); textures keep up to 4 GB, and above 4.75 GB
  textures unused for two frames are dropped and new ones are uploaded at half resolution, so the viewer stays under
  about 7.5 GB.
- Paint shaders also have a fourth layer (`0x7485DAFB`: grime, or the concrete / wood under the paint), mixed in by
  the vertex colour `colour1.r`; without it walls stay the white of the clean paint. `0x1E2C9340E14A7D07` is the
  game's "no texture" (in no atlas, used in unused slots of every kind of shader) and is treated as an empty slot;
  `0x2C8D7182` is the drawable's own colour palette: an RGBA8 strip (13, 37, 256 ... texels wide) embedded in the model (not in any
  atlas; the shader group's texture list at + 0x30 has a record with hash 0 whose header links to it). Paint shaders
  multiply the paint by palette entry `colour0.b` (0..126; 127 and up = white), which is what makes walls cream,
  green etc. instead of white close up.
- Paint layers tile on `texcoord1` (a steady ~3 m repeat on every face); `texcoord0` collapses to a line on some
  large faces and stretched the textures into streaks. The program keeps `texcoord0` only for parts where `texcoord1`
  collapses on more of the surface.
- Plain diffuse shaders take the palette colour too (their textures are grey). The palette's real colours end with
  white; an index into the magenta (ffbbff) filler after them means untinted.
- Instance matrices (`0x7ee6cc43`) store their 3x3 transposed, like the inverted entity rotations; batch LODs
  (`*_batchlod`, `*_batch_slod` instances) carry only an outer lodDist, so the viewer gives them a near limit: a
  batchlod starts where its prop's lodDist ends, a batch_slod where the batchlods it covers end. Without both, fence
  batch LODs stood across the fences they replace. Batch LODs with no such match (generic `prop_box_regiontint_batch_slod`-style
  stand-ins, ~250k instances) start at 0.3 of their own lodDist, the median ratio of the matched ones. A batch LOD
  model not drawn for 300 frames is unloaded straight away, without waiting for the model budget to fill.
- Uncompressed textures (A8, R8, R16F, RGBA8/BGRA8, RGBA16 and RGBA16F) are decoded. They use the same tile
  layout as the BC formats, with one texel per element: the 4 KB patterns are AMD's standard ones (8 bpp
  `xxxxyyyyyxyx`, 16 bpp `xxxyyyxyxyx`, 32 bpp `xxyyyxyxyx`; 64/128 bpp share BC1/BC7's), and the 64 KB ones were
  found the same way (`xxxyyyxyyxyxyxyx`, `xxxyyyxyxyxyxyx`, `xxyyxyyxyxyxyx`). The mip tail's 256-byte micro
  blocks take their shape from the first bits of the pattern. A8 masks (fence screens) carry no colour and are
  drawn metal grey. Sign shaders keep their only texture in `0xC19F6B45`.
- colour0.a of decals is their opacity; other plain-diffuse parts use it for dirt. See "One-texture materials and decals".
- Transition strips between two surfaces (grass verges, kerb edges: shader `0x4F0B809B`) are two-layer decals like the others, see "Two-layer materials".
- Layered parts other than terrain use texcoord1 unless it is stretched into streaks (more than 6:1 in one direction) over much of the
  part while texcoord0 tiles cleanly at a similar scale (kerb paint, trim sheets).
- Testing aids: an 8th `--world-cam` value of 0 turns decals off; `TTPF_SKIP_SHADER=<hex>[,<hex>]` leaves out the
  parts of those shaders.
- Overlay layer (texture parameter `0df47048`, prop shaders such as `512937b5`): a second colour layer on texcoord1
  over the diffuse, mixed in by its own alpha times colour0.a. On most props it holds grime / rust patches; on
  billboards (e.g. `dn_27b_bbd_01a`) the diffuse is the blank board and this layer is the advert (alpha 1).
- Layered decals (shader `0b3ca885`, painted road arrows on freeway decks) are paint materials whose layers carry
  the marking's alpha; they are drawn in the blended pass with alpha = the layers' alpha mixed by the weathering
  mask. Drawn opaque they showed as dark grey boards under each arrow.
- The grime layer is mixed by colour1.r times the grime texture's alpha: materials without grime point it at a 4x4
  stand-in (`2acfdd44be10c24c`) that is white with alpha 0, which painted soil and mulch white.
- The palette colour multiplies every texture, coloured or not (the shaders have no "grey textures only" test).
- A texture with a single mip level has no mip tail: its data starts at offset 0. Reading it from a tail slot
  turned thousands of 4x4 helper textures (flat normal maps, white masks) black, which darkened every part that
  used them (black windows).
- `x_imposter` instances (645 plant models, 382k instances) are cards standing in for plant x far away ("Imposters"),
  placed where x's instances are, with only an outer lodDist (275 against x's 80). Their near limit is their lodDist
  scaled by x's / their own, so they no longer stand as grey boards at the foot of every tree and bush.
- A loaded model is drawn only once its colour textures are on the GPU (or failed / not in the index), so nothing
  pops in grey; after 5 s it is drawn anyway. A parent LOD keeps drawing until its children are both loaded and
  textured.
- What goes stays whole for the 0.5 s that what replaces it needs to come in, and only then fades: with both fading at once, groups that
  changed their mind halfway (a child coming into view that was not loaded) could be seen through. Our own rule, not read from the game.
  `TTPF_FADE_LOG=<file>` counts the places seen through.
- Levels of detail within a model: a drawable lists up to four (`+0x50 .. +0x68`) and up to how many metres each is drawn (floats at
  `+0x70`, 9998: no end), as in GTA V. All are read into one buffer; each instance picks its own by distance, and in the last tenth of a level's reach
  the next one comes in over it (that overlap is ours). Shadows use the first. The coarse trees have fewer leaves in the files,
  and the game makes up for it: the `trees_*` pixel programs multiply the alpha by `377ec8ce` before the dither (slash pine: 0.85 in
  levels 0 and 1, 1.5 in 2 and 3; mangroves up to 3). Then follows a factor set while the game runs, not found: 1 here. The grass and flower
  shaders have another constant in that place, `88f469a0` (0 to 10), which cannot be a plain factor (0 would hide the plant): not used.
  "Model LODs" switches it off.
- Models' buffers and block-compressed textures are made on the loading threads. `TTPF_COUNT=<file>`: triangles, vertices and shaded pixels.
- LOD cross-fade: an entity chosen to draw fades in over 0.5 s and one no longer chosen fades out,
  through a 4x4 ordered dither (after the wait described above, so a parent and its
  children never leave a hole between them). Entities out of view keep fading, so turning the camera shows no
  fades. Testing aid: `TTPF_FADE_SECONDS=<s>` slows it down (`screenshots/world_lod_dither.png`, 60 s).
- When a parent hands over to its children, only the children inside the view frustum are loaded and waited for;
  the rest load when the camera turns to them (the parent covers them meanwhile).
- Occlusion data: the districts' `*_occl` / `*_occl_metadata` folders hold power-line cable drawables and map
  headers (pres.v73, extents only), not occluder geometry; no baked visibility data was found to use.
- How the game leaves out what is hidden (read 2026-12-30, **not in the program yet**): a pyramid of depths, `CS_InitDepthPyramidWithCpuOcclusion*` and `CS_DepthPyramidWithCpuOcclusion*`. Each texel
  keeps the farthest depth under it, once from the scene's depth and once from a coarse picture of occluders the processor draws; the nearer of the two counts. Every next level is the farthest of 2 x 2.
  `CS_{Prop,Tree,Grass,Slod,Simple}_BatchCull` put the bounds of each instance on the screen, take the level ceil(log2(longer side in texels)), read the four corners there, and leave the instance out when its
  nearest point is behind the farthest of the four. Meshlets go through the same test (`CS_BatchCullMeshlets`; its `_Prev` twin is the same code on other inputs, by its name the pyramid of the frame before).
  What the processor's occluders are made of was not found in the map files.
  Tried on one still picture each: hidden were 90 % of the placed things in a city street, 95 % beside a house, 74 % at the race track's net, 77 % at the cliff; without them a frame takes 1 to 2.6 ms less.
- `--screen 2` (3, ..), or `screen=2` in `rpf9_settings.ini`, opens the window on another screen than the main one.
- The window opens maximized; with `--size` it opens centred, or maximized if the screen cannot hold that size.
- Not drawn yet: masks of the blend shaders (cracks, AO).
- Testing aid: hashes listed in `%TEMP%\ttpf_dump_hashes.txt` are decoded at start and written to `%TEMP%` as PNG.

### Reading models

- `src/formats/rpf9.cpp` (tables, zlib chunks, resources) and `src/materials` with `src/formats/geometry.cpp` (geometry, material rules) run on
  "Load threads" threads of the program. Of what the map needs only one model is encrypted (`generic_grass/ip_slod_imposter`, plants far away); the tables of contents are read in the
  clear from `~/.cache/openvi/toc`; what is encrypted is the next section's.
- `data/places.bin` (`tools/make_places.py`, read by `src/world/places.cpp`) stands in for the tables of contents: for each of the 1,255,039 files the hash of its name, place,
  sizes, type and whether it is encrypted, 16.8 MB. An archive is known by a checksum of its first 64 bytes. At the first start it is unpacked into
  `~/.cache/leonidawalker/toc` (51 MB), as small tables that `src/formats/rpf9.cpp` reads like the game's. The map's index made from it is the same, byte for byte, as the one made from the real tables.
- Sign texts, vehicle paint, far marsh water and plant pictures: `src/materials/special.cpp`.
- `src/core/hashes.h` holds the parameter names of the game's shaders.
- Check: `--native-check <game folder> <list> <folder> [threads]` writes the replies for a list of models (`path TAB drawable`). 13,035 random models
  gave the same as Python, and so did 9,483 with signs, vehicle paint, plant pictures and marsh water (4,243 the same bytes, the rest within 1e-4).
- City view: 6 s to load against 9 s with Python, whose 3 to 4 processes took 3.2-3.9 GB more; all models of 8,000 drawn at random can be read.
- A model without an archetype box counts as "maybe in view" only until it has been loaded once, and what a group of details needs is not unloaded.
  Before, some 10 models a second were unloaded and loaded again with the camera at rest, and their groups flickered to the coarse model.

### Encrypted tables and files

- `third_party/rpf9crypt` (a separate C++ version of OpenVI's decryption, **not in this repository**; the program builds without it) opens the tables of contents and
  the 1,398 encrypted files: it runs the cipher function of the game's own program file in Unicorn. It holds no key and no address; those are read from the
  files named in the settings (program file, key folder, `crypt.cfg`). `src/formats/crypt.cpp` is the only place that calls it.
- A table that is missing, or whose first 64 bytes are not the archive's any more, is made again before the index: all 4,373 in 25 s.
- `src/formats/timecycle_files.cpp` reads weathers and timecycle modifiers (XML, not encrypted), kept in `native_timecycle.json` / `native_modifiers.json`.
- `unicorn.dll` lies beside the program and is loaded when first needed. Without it, or built without the folder, encrypted files stay closed and missing tables cannot be made.
- Without it the tables come from OpenVI, called by `tools/make_tables.py` (its `rpf9_nested.py` makes the nested ones, not the archive's own), and the world lacks one model, `ip_slod_imposter`. Tried with an empty cache and only the tables there: the map is up in 45 s, the picture is the same.
- Checked: 4,373 tables, 1,395 files, 24 weathers and 1,322 modifiers the same as Python's. From an empty cache the whole map is ready in 51 s.
- Check: `--native-files <game folder> <rpf9_names.tsv> <file>` lists every encrypted member with a checksum.

### Answers for the windows

- `src/ui/service.cpp` answers the archive tree, previews, search, the model viewer, the water map and the shared textures on two threads (quick and slow questions).
  `src/formats/readers.cpp`, `src/formats/pso.cpp` turn some 35 kinds of files into trees for the **Decoded** tab, `src/core/tree.h` writes them, `src/formats/texdict.cpp` reads texture dictionaries.
- Checked with `--service-check <game folder> <list> <folder> [threads]` against `tools/python_reference`: 1,349 random members of 39 resource types and plain files:
  trees, texts, meshes, types and sizes the same; textures too, but BC6H (HDR), which is shown tone mapped here and was cut at white there. Also the same: search,
  model search, 60 models of the model viewer, water map, shared textures, tile list.
- The archives are open in a second (Python: some 10 s); the first search reads all 1,255,039 names in 1.6 s (10-30 s before).
- Testing aids: `TTPF_FIND=<text>` searches and opens the first member found, `TTPF_EXPAND=<path>` opens the tree down to it.

### Making the map's index

- `src/world/world_index.cpp` makes the whole map's index (tile "all"), the interiors, their rooms and the lamps from one pass over the map files; `src/formats/pres.h`
  reads the game's typed files in place. About 37 s and 1 GB of memory on 14 threads, against some 13 minutes for the three searches in
  Python. Kept in `~/.cache/openvi/world` (`all.*`, `native_all.*`), made again when an archive of the game changes. `native_build.log` there tells how it went.
- The files have the format of the Python scripts, to compare the two.
- The interiors and bulbs are in files of the program's own (`native_all.*`): the Python scripts write `all.bin.interiors` / `.bulbs` with other model numbers.
  The kept index remembers the size and time of its files and is made again when one was changed.
- Compared with the Python index: 1,692,007 entities, the interiors' 605,020 entities, 5,802 rooms, 363,981 lamps, 172,233 bulbs and 3,649 texts are the
  same. New: 637 map files with 76,543 instances and 277 grass batches, and boxes for 120,642 entities. Two members of a folder can have the
  same name and different types; Python opened them by path and got the other one (collision data) without a word.
- The map is spread over the packs: besides the 53 terrain tiles of `levels.rpf` four are in `story000.rpf` (the south-west corner with the airfield island) and one in
  `shared_minigame000.rpf` (a mountain in the sea, scenery of a minigame: the game may show it only then). City districts are taken from every pack as well.
- Every plant imposter (9.0 million, all but 39) and 84 % of the batchlods stand at the very place of the model they stand in for: each starts where that one ends
  (`OwnReach`); the others start where the farthest-reaching one within 1-2 km ends. The largest of the whole map, used before, left gaps with no tree at all.
- Models known only by a hash are matched by their box: the nearest within 5 cm (Python: the first one found; 15 entities differ).
- Grass turns and picks its plants by the batch's number. Batches are now in the order of their paths, so they look the same after every build.
- Check: `--native-world <game folder> <rpf9_names.tsv> <folder> [round]` makes the index in another folder; `round` cuts numbers to four decimals as Python does.

### Direct3D 12 and ray traced shadows

- The program draws with Direct3D 12 on the fast GPU of a laptop (the export `NvOptimusEnablement` and
  `EnumAdapterByGpuPreference`). `src/render/d3d12_layer.cpp` stands between: it offers the calls of Direct3D 11 the program is written with and
  does the work of a driver itself (memory rooms, uploads, barriers, pipeline states, descriptors). Ray traced shadows use the same device and queue. `TTPF_DX12_DEBUG=1` writes
  a log to `%TEMP%/leonidawalker_dx12.txt`; `TTPF_DX12_DRED=1` adds to it, when the card gives up, what it was at and which memory it asked for. Constant buffers
  are bound by address, without a limit: 64 KB behind each memory block are kept for shaders that declare more than is bound. If Direct3D 12 does not start, or with `--dx11`, the system's Direct3D 11 draws, without ray traced shadows.
- "RT shadows" (DXR 1.1): each loaded model gets a bottom-level structure built from its positions (cut-out, decal and
  placeholder parts left out, decided from their decoded textures); the entities chosen by the LOD rule within 1.5 km
  (off screen too, small far ones left out) form the top level, rebuilt only when that set changes. A compute shader
  (`src/shaders/rt/rt_shadow.hlsl`, compiled by `dxc` from the Windows SDK at build time) traces one ray per pixel towards the sun
  from the depth buffer and removes the direct sunlight the raster pass wrote to a second target.
- The depth a ray starts from is the first sample's, so its place in the pixel is used (`GetSamplePosition`): taken for the pixel's middle,
  flat ground far away lay 0.1 m under itself and turned black.
- **Shadows of what is cut out** (leaves, fences, nets, grilles; after `CS_TraceShadowRays_Full_457a0336`, where the ray tests the texture's alpha): the ray reads the alpha from masks of 256 x 256 (up to 640, 56 MB) and the
  triangles' coordinates (96 MB). Stand-ins: the game sends rays to changing points of the sun and evens them out over its frames, here one ray takes the mean alpha over the sun's width (0.0093 rad, the real sun's; the game's cone
  was not read) and lets the rest through; the game's threshold per part is not known. `TTPF_RT_CUTS=0`: none.
- **Shadows of plants far away** (after `PS_OctaOrtho`, which draws them for the sun): one box per plant in the top level; a ray that enters it looks at the three pictures nearest to
  the sun's direction, first for the depth, then shifted by it for coverage and depth, and is dimmed by the coverage. 512 x 512 per plant, room for 200 kinds (140 MB; the one
  unused for longest makes way). Ours: what lies less than 8 % of the plant's radius ahead does not count (its own near side); the game's factor on the coverage
  (perhaps `imposter.trees.shadowAlphaScale`) is left out. About 0.8 ms in a view over a wood.
- The first sample's normal goes to the rays with its depth: they start along it where light comes through a surface (see "Leaves" in MATERIAL_GAPS.md).
- Blended strips and decals cast no shadow.
  Testing aid: `TTPF_RT_WHO=<file>` paints what blocks the sun: number (red + 256 green) of the line in the file, blue = metres x 10.
- The game's own ray tracing structures (`core_bvh4/<archive>/<model>`, one per drawable) are not used: they are in the
  console's compressed form, which `XboxBvhBuilder.dll` expands on the console only. Building from the meshes gives
  the same triangles.
- Costs on an RTX 4070 Laptop GPU in a dense street: structures 230-280 MB, rays under 1 ms, the top level 0.2-0.3 ms;
  (figures from when all drawing went through D3D11On12, which cost 11 ms a frame; see "Speed" for today's).
- "Load threads": world models are read by this many threads of the program. Saved as `load_threads` in `rpf9_settings.ini`;
  `--load-threads N` sets it for one run. `--world-cam x,y,z,yaw,pitch,boxes,rt` takes 0 as 7th value to start
  without ray traced shadows.

Test options: `--world-tile "PATH[;PATH...]"`, `--world-cam x,y,z,yawDeg,pitchDeg[,1 = boxes for missing models]`
(with `--capture`). Environment variable `TTPF_OPEN_TILES=1` opens the tile picker at start.

Test options: `--rpf9-open PATH`, `--rpf9-tab info|hex|decoded|textures|3d`, `--rpf9-lod N` (with `--capture`).

### Sky, sun, haze and time of day

`tools/python_reference/openvi_timecycle.py` reads the game's timecycle, `src/render/sky.cpp` turns it into light, the shaders in `src/shaders/world` use it (cbuffer A,
texture t28). The toolbar has a time slider and the weathers; the other settings are in the right panel's Options tab, numbers and the clicked object in its Info tab.

- **Data:** `common/data/timecycle/w_*.xml` (region GLOBAL, 13 hours a day), hours and easing from `levels/americas/time.xml`.
- **Sky:** the game's model is Hillaire 2020 (`CS_Transmittance`, `CS_MultipleScattering`, `CS_SkyView`), computed on the CPU (about 20 ms) when the
  hour, weather or room changes. Light from the sky and ground is taken from that picture; sunlight is its colour after the air.
- **Haze:** `local_atmosphere_fog_*` with height, plus the blue of the air; scattered forward as the game does (`haze_phase_anisotropy`).
- **Picture:** the game's tone curve (Hable, `visualsettings.dat`), once, when everything is in the picture (see The finished picture).
- **Rooms:** `interior_rooms.npz` (built once, 40 s) has 5,802 rooms with their timecycle modifiers. The one the camera is in is shown under LIGHT; its sky,
  sun, haze and water settings are used. Rooms' `light_interior_tint_*`, `light_intensity_mult` and `postfx_exposure_min` are used (see Lamps).
- **Stand-ins:** the date (21 June) and the full moon opposite the sun; the overall brightness (the game's curve gives the change between day and night, the
  unit of its luminance is unknown); how `multiscattering_angle_offset` is applied; how the haze thins with height; stars (the game has textures); leaves lit from behind.
- **Places:** the modules of `tc_mods_weather_modules.xml` that always hold (group `base` or `weather low`, bit 8 of `userFlags`) are laid over the weather in that order
  (`Sky::Settle`). A module has a row of keys along its first axis and one or two more axes that choose between its 2 or 4 rows; the game mixes them linearly, and all
  settings used here simply go over into the module's by its alpha (checked in the game's program). Axes: the hour (`season_adjusted_time`: sunrise at 0.25, sunset at 0.75), the
  weather's own numbers (`High_Level_Vars`), the camera's height / 5000 m, and masks over the map (`skyPollution.g`: the city's air, `nightLighting.g`: its lamps).
  Where a mask lies is said by `data/data/weathermaps`, which is encrypted: `data/weathermaps.bin` (`tools/make_weathermaps.py`) has its numbers. While the camera moves
  the sky is computed again on two threads whenever a setting changed by 2 %.
- **Not done:** box modifiers of map areas, the weathers' second region (URBAN: where the game uses it is
  not known). Missions' and cutscenes' are left out on purpose.
- The Model tab keeps the plain studio light (rooms too while their lamps are not loaded or switched off). Testing: `TTPF_HOUR`, `TTPF_WEATHER`; `--shots` takes hour and weather number as 10th and 11th value;
  `tools/shots/shots.sh` renders the eight test cameras.

### Clouds
`src/render/clouds.cpp`, after the game's compute shaders `CS_CloudDensityField`, `CS_CloudMultiScatteringCache`, `CS_DensityShadowMap` and `CS_Gather`; numbers from its
`sts_config.xml` (`common/#62dea639e835bf6a`), textures from `textures/textures/graphics/graphics`. None of it is encrypted.

- **Shape:** each weather names two 256 x 256 maps (`weather.xml`, `CloudMapA/B`) that say over 32 km, repeated, how much nimbus, cumulus, stratus and alto there is. A profile
  texture turns amount and height into a density (3D, 256 x 256 x 64); noise of 4000, 1000 and 200 m eats into it, by each kind's own weights.
- **Light:** a march of 4 to 8 steps towards the sun, the phase function of 5 micrometre droplets (Jendersie and d'Eon 2023), and light scattered often from a 3D cache filled in
  8 directions, a few slices a frame. The sky's light on the ground, reflections and exposure follow the clouds (a small panorama, read back).
- **Shadow:** 1024 x 1024 over the same 32 km; strength `local_atmosphere_cloud_shadow_alpha`. Thin clouds shade little: that is the game's `LightingDensityScale`.
- **Picture:** half resolution, joined with the frames before. About 4 ms on an RTX 4070 Laptop at 2560 x 1440. Drift by the weather's wind, stopped with `TTPF_TIME` (`TTPF_CLOUD_AGE`: seconds it has blown already);
  steps grow in thin veils and after the first 160 of 400, so that a ray never ends before it is through (with 220 fixed ones, a veil near the camera hid the clouds behind it); `TTPF_CLOUDS=0` leaves them out.
- **Thin things in front of clouds** (after `CS_ApplyCombinedDeferred_1e5750b4`): of the four half-resolution neighbours only those count whose distance fits the surface's (|z low - z| / z low < 0.25); if none does, up to four
  of nine points around it. The game then falls back on its haze volume; here a cloud that lies behind is left out. Pixels whose samples differ by more than 10 % in distance are done sample by sample (`PsEdge`).
  Before, a fence's wires vanished in front of a cloud.
- **Films:** `TTPF_FILM=12` with `--shots` takes each camera of the list as the next picture of a film of 12 a second, without text; time stands still while something loads.
- **Stand-ins:** the size of the cache (128 x 128 x 32), step lengths, the wind's speed (the middle of the weather's range) and that the planet curves away under the camera.
- **Cirrus** (`Cirrus`, after `ps_sky_paraboloid_reflection`): one picture (`0x9c2b9948`) seen on a sphere 8 km up: red and green are two kinds of shapes, blue says which of them is
  where, `local_atmosphere_cloud_cirrus_density_x/y` how much of each. A thin veil lies towards the horizon (`cirrostratus_*`). Tiles: `misc.fog.cirrus_*scale` x 0.00002 per metre. Drawn
  behind the other clouds, also in mirrors and in the sky's light. `TTPF_CIRRUS=0`: none.
- **The city's light** (`City`, after `CS_Gather`): picture `0x3884dde1` has the map's lamps from above, its place is in `visualsettings.dat` (`misc.fog.light_pollution.bounds_*`). A cloud
  takes its light from a circle on the ground as wide as it is high (`cone`), less with height (`height_top`). `MODULE_lightPollution` sets the strength. The light scattered often
  gets it from below too (`CS_CloudMultiScatteringCache`). `TTPF_CITY=0`: none. Both together: 0.3 ms on a 4070 Laptop.
- **Stand-ins there:** the cirrus goes with the wind near the ground (the game has the wind at its height); which picture the light from below is read from (taken for the same one, level 5).
- **Not done:** the city's light in the haze under the clouds, rain seen far off, the change from one weather to another.

### Lamps
`tools/python_reference/openvi_lights.py` finds every lamp once (about 6 minutes, 10 to 12 processes; kept in `~/.cache/openvi/world/lights.npz`): 363,981 lights, 101,526
of them in rooms, and 172,233 bulbs. Without that file the map opens first and the lamps come when the search is done; their bulbs at the next start.

- **Where they are**: an archetype (pres.v74) lists its lights in extension `0x27922c43` and named variants in `0x7af058f7`; a placed entity picks a
  variant (`0x11867b6f`) or brings its own lights. A light (`0xf54b227b`): position, direction, colour, candela, falloff, cone, tube length, hours,
  and up to 8 planes that keep its light in its room. Field names are in the script.
- **Bulbs**: a light names its bulb model (`le_streetlight_led_corn_01` ...) with offset, turn and scale; z runs along the light's direction, x along its tangent.
- **Lighting** (`src/render/lamps.cpp`, `LampLight` in `src/shaders/world/lamps.hlsl`): the formula of `CS_lightAtlas_Sprite`: (1 - (d/r)^4)^2 / d^2, the spot's edge t (t - t^2 + t^4 (3 - 2 t^2)),
  tubes as the nearest point of their line. Up to 2,048 lamps a frame, sorted into 32 x 18 x 24 cells of the view.
- **Shining surfaces** (`standard_emissive*`, `signs_emissive`; a shader's hash is joaat of its name): (map x colour x second vertex colour)^power x cd/m2,
  a second strength by day. The vertex colour (`COLOR1`) lights only the tubes of a neon sign, or tells the rooms behind a shop window apart; about a third of the materials use it.
- **Screens of bulbs** (`standard_emissive_animated*`): the glow map holds the bulbs (texcoord0), `0xe5b043d3` is the picture they show (texcoord1). The `_3lyr` kind lays `0x5737dcca` over it by its alpha
  (texcoord2 + `0xade5f713` x seconds; `0xb62a61fc`: 0 over, 1 darker, 2 multiply, 3 screen, 4 overlay). **Missing:** the first picture can also move by a clip (track `0x98c98378`); the clip
  dictionaries (`*_clip`, member `0x19471791` of a model's definition) are not read, so it stands still: the dome of the Eris shop is white at night. A map file with a group (member `0x4c0acb96`) is
  switched by the game's scripts (see "What scripts load"): with all of them drawn two states can lie in one place (`ds_01b_stunt_party_led_net_01`, `_02`). `TTPF_SKIP=name` leaves one model out.
- **Exposure**: `PS_CalculateExposure`: 2^(-3.1 - 1.15 ln L), L = cd/m2 of the picture without its darkest 30 % and brightest 20 %. Used after sunset and in
  rooms; by day outside the sun still sets it (sky.cpp), so that look is unchanged.

Cost (4070 Laptop, 22:00): 22 -> 17 fps over a street, 24 -> 20 in a room; no difference in a fast flight.

Stand-ins and gaps: sign strengths are held to 2,000 cd/m2; light off a room's walls (the game has probes) and daylight in rooms are rough shares; lamps cast no shadows; their thrown pictures, animated and
flickering lamps, a few lightmapped rooms (`standard_emissive_lightmap*`) are not drawn; big street lamps light the ground up to
600 m instead; water, wires and far plant pictures take no lamp light; `EXP_*` exposure curves only count in the game's key-value mode, which its settings leave off.
Testing: `TTPF_HOUR=22`, `TTPF_LAMPS=0`.

**Lamps seen from far** (`WorldView::DrawFarLamps`, after `VS_DistantLights3d` / `PS_DistantLights`): the maps hold a table of them (`pres.v73`, member `0xb0199551`: place, colour, strength,
class, blinking), 294,754 in all, kept in `native_all.far`. The colour's fourth byte numbers one of 255 directions (heights evenly from top to bottom, around by the number's bits turned about; 255: all round).
- Every lamp is a dot of the same size on screen (`distantlights.lightScreenCoverage`; texture `0xb660425c`, squared). Strength x 20 x its projected size (`lightWorldArea`) x exp(-0.0007 x depth);
  it twinkles with noise `0xdfe89cd3`. Small, medium and large ones fade in over 30 - 37, 37 - 100 and 70 - 150 m and are seen up to 3, 6.5 and 10 km (`lodlight.distant.*`).
- **Blinking**: `0x9c2fad0e` (colour) and `0x3a1fbda0` (strength), twelve rows a pattern, 30 columns a second x speed. Patterns 0 to 7 are steady.
- As in the game, tubes, type 32 and those with the first flag set are left out. They are lit into a picture of their own, then added to the scene before the clouds. 0.9 ms. `TTPF_FAR=0`: none.
- **Stand-ins:** the table has no hours, they come from the lamp at the same place (202,130 found, the rest burn all night); the last 5 % of the range fade out; the haze is the viewer's own.
  The groups that switch lamps are taken as on. The water mirrors them.

**Lit windows** (`WorldView::DrawWindows`, after `VS_DistantWindowEmissives` / `PS_DistantWindowEmissives`): the maps list them (`pres.v73`, member `0xccc6411f`), 526,152 in
22,451 groups, kept in `native_all.windows`. A window is a middle, two edges (halves), a cell of the atlas `0x275af488` (16 x 16 pictures of curtains, blinds, rooms) and flags: colour (0 - 5, one of 64
written into the program), random group (6 - 11), kind of glass (12 - 14), colour of the light instead of its own (31), always lit (29), black (28).
- **When they are lit**: `levels/#da3a430302e91b6a/#ca695997ad375416` (blocks, not a resource) names the kind of each of the map's 92,262 groups of lights (`residential_..`, `commercial_offices`, `hotel_lobby` ..). A kind has states:
  minute of the day, spread, strength, colour. After that minute every window changes over at its own time within the spread: hash(random group + light group) mod spread. 20,477 groups are known. The others
  (nearly all of them carry the number 0, no group) are always lit, in the game too: a number that is not in the table gets strength 1 and the window's own colour (`0x1df0b0`, `0x4da33f0`).
- Light: picture^1.3 x colour x strength x 5 (`windowemissives.additiveQuadIntensityMultiplier`) x what the glass lets through. Lifted off the wall by 0.004 to 1 m, by the level of detail. 0.24 ms. Drawn from 100 m before `reach[2]` of its group on
  (about 1,000 m). A very far one grows by clamp(depth of its middle / (picture height x cot(fov / 2)), 1, 4). `TTPF_WINDOWS=0`: no lit windows, `1`: flat ones everywhere and no rooms.
- **Rooms behind the glass** (`RoomBehind` in `src/shaders/world/rooms.hlsl`, after `standard_interior`, `standard_2lyr_interior`, `.._pxm_interior`, `.._curved_interior`): nearer than that a window
  shows a room with depth that is not modelled. The view ray goes on into a box whose width, height, depth and place come with the vertices (`colour2`, `texcoord2`, `texcoord3`, tangent; `mode` 0:
  from the constants) and is split into rooms side by side. What it meets is looked up in two cubes, colours (BC1) and light (BC6H), turned by quarter turns; between glass and back wall
  stands a sheet of furniture (one of four pictures and their mirrors). Then: glass that swallows light, curtains (alpha of the base picture), light x 5 x the group's light at this hour. The window
  of a point is found through a grid of 4 m cells (`winHeads`, `winItems`).
- **Cubes in `.ttpf`**: tile mode 8 + number of versions; each chunk is one version, whole: six faces, each with all its levels, the smallest first.
- They are drawn before the water, which so mirrors them, as it does the lamps seen from far.
- **Stand-ins:** how much daylight falls into a room (0.25; the game's number was not found, by night it does not matter); a room that no listed window covers is always lit; with refracting glass the ray
  is not bent; the five samples that smear what the water mirrors up and down, so that single ripples do not flash.

### The finished picture

`src/shaders/grade.hlsl` and the last pass of `src/render/bloom.cpp`, from `PS_Composite` and the code that fills its constants. Up to there the picture is light, exposed, in 16 bit
numbers; then come, in this order: the samples of a pixel become one, ray traced shadows, bloom, gradient, the exposure of each place, tone curve, a noise of one step of 256.
How the game's frames join samples was not found: here a sample counts less the brighter it is (a stand-in), so that a lamp in a corner of a pixel is not all of it.

- **Gradient**: the picture is multiplied by one colour at its top, one in the middle (`postfx_grad_midpoint`) and one at the bottom
  (`postfx_grad_*_col_*` x `_mult`): lerp(lerp(top, middle, y / m), lerp(middle, bottom, (y - m) / (1 - m)), y). On a sunny noon the sky gets about half
  and the ground 1.5 times, at dawn it is the other way round, at night the sky is held down. Its left / centre / right colours are 1 in every weather.
- **Tone curve**: `Tonemapping.*`; its E goes from 0.01 to 0 between 2^-5 and 2^-2.5 of exposure, that is at night.
- **Night sight**: up to 15 % of a grey-blue picture (`postfx_scotopic_*`) where it is darker than about 0.04 cd/m2.
- **Does nothing in the game's files**: white balance (6500 K, off), colour grading, ACES, contrast. The colour temperature of a weather
  (`color_temperature_target`) only feeds the white balance with share 0, and the tables `Weather_LUT_T._H.` are named in the program but not in
  `lutpostfx_hdr`. The vignette is white in every weather (the default is black); how white is laid over the picture was not followed to the end, it is left out.
- The sky is a little green about 6:30 to 7:30: the game colours the sun of the sky yellow then (`sky_scattering_sun_col` 1, 0.89, 0.57).
- **Bloom** (`src/render/bloom.cpp`; `PS_DownSampleBloomFilter`, `PS_UpSampleBloomFilterBlend`): the picture is halved eight times (13 taps), then blended back up
  (9 taps), so that the half size picture is the mean of all eight, weighted by `bloom.airy.weight2` .. `weight256` in `visualsettings.dat`. `postfx_intensity_bloom`
  (0.15) of it is added after the gradient, before the tone curve. The luminance filter is 0 in every weather and left out; so is the noise the game moves its lookup by.
  About 0.4 ms of GPU time at 2184 x 1392.
- **Sun's disc**: the sun's lux x `sky_scattering_sun_disk_intensity_multiplier` (256, 32 in the evening) x the air. The unit is read from the name; the step that
  draws the disc was not found. The moon's disc is a stand-in.
- Decals, wires and falling water hold their opacity to 0 .. 1: their vertex colours run past it at the rim of a triangle, and in this picture of open range that made
  single pixels negative or thousands of times too bright, which the bloom spread into blazes that came and went in flight.
- The game's first step down can weigh bright pixels less (`..Karis..`), but its settings for that are 0 in every weather.
- **Exposure of each place**: `PS_Composite` works out the exposure curve again for the light around a pixel (the third bloom picture after the way back up, an eighth of the
  size) and goes `postfx_exposure_perpixel_amount` (0.2 in every weather) of the way from the picture's exposure to that one, in stops: 6.9 - 10 - 1.15 ln(cd/m2),
  `Exposure.curve.perPixel.*`, not below `postfx_exposure_min`. The share is a plain constant: the program copies it next to the curve's four numbers; the second share, for the pixel by
  itself, is 0, and the `postfx_exposure_localized_*` and `_perpixel_start/_end/_max` values are not used on this way. Ten times as bright as the rest is so held back by half a stop:
  signs, windows and stage lamps keep their drawing at night. By day the light there is measured against the picture's mean, as our sunlight is not in the
  game's unit. `TTPF_LOCAL=0` leaves it out. The bilateral grid of the game (`postfx_local_exposure_enabled`) is off in every weather.

### Rain
`src/render/rain.cpp` (drops), `Soak` / `Rings` / `PastMirror` in `src/shaders/world/wet_ground.hlsl` (wet ground), `DrawRoofs` in `src/render/weather_draw.cpp` (what the drops land on).
- **Which weathers:** those with a `Rain` value in `weather.xml`, and those the game never uses without a rain modifier (the tropical storm: heavy rain). How heavy:
  `gpu_fx_heaviness`, set by the weather's own `Rain_Heaviness` (shower 0.2, rain 0.4, thunderstorm 0.6, hurricane 1). Drizzle has 0: wet ground, no drops.
- **Drops:** numbers of `data/data/weatherparticles` (item `e947723d`), written into `rain.cpp` because the file is encrypted. Up to 30 drops a millisecond, 16384 at once, strewn
  over a box 20 m deep before the camera; 3 to 7.5 m/s; about 2 x 3 mm, drawn out up to 90 times by their speed; carried by the weather's wind x 0.75 x `Wind_Strength`. Textures: atlas
  ids `ade7e1c978ebcb5a` (drops), `da9849e185cd8c46`, `48e7e507e940239e` (crowns), `91a5fccc90dc6ea2` (spray).
- **Roofs:** everything solid within 32 m is drawn from above into a 1024 x 1024 picture of heights, again after 30 frames or 6 m. A drop ends there and splashes, so rooms stay dry.
- **Wet ground** (`PS_TiledWeathering`, WET): water darkens what is porous (rough and not metallic) to between 0.35 and 0.65 of its colour and lies on it as a second, smooth surface.
  Steep faces stay dry. **Puddles** (`PS_PuddleDetect`): on level ground, where the map `puddle_control` and `perlinnoise` say. Their rings follow `PS_Ripple`.
- **Stand-ins:** the scale of the noise in puddles, the relief under the water, when and where a ring starts, how see-through a drop is. Puddles mirror the last picture; what is
  not on it is mirrored as sky. The ground counts as soaked as soon as such a weather is chosen, and as dry when it is left.
- **Not done:** hail stones, rain seen far off as fog, drops running down things near by (`droplet`), puddles painted on the vertices.

`TTPF_RAIN=0`: none (also "Rain" in the tool bar); another number: rain that heavy in any weather.

### Ambient occlusion

`src/render/ao.cpp`, after `CS_ScreenSpaceBentCones` and the part of `CS_FinalGather` that uses it. The numbers are `gi.bent_cones.*` in `visualsettings.dat`.

- For every pixel the depth is searched along two lines at right angles, two samples to each side. The reach is a part of the screen's height (`falloff` 0.03), at most
  64 pixels near by. What is much nearer or farther than the pixel counts less (`thin_occluder_compensation`). What stays open is a cone: its middle direction times its width.
- The width, averaged with the four pixels around, is raised to the power of 3 outdoors, 3 to 2 in rooms (`length_curve_*`), and counts for 0.97 (`contribution`). The light of the
  sky and the ground is gathered in that cone only, around a normal bent towards the open side. Lamps, the sun and mirrors are not touched.
- Drawn after decals and before water. The shaders write the sky's part of the light and the normal to two more targets for it; the picture is multiplied by what is left.
- **Different from the game**: it takes two lines a frame and lets the frames average out; here sixteen lines are taken at once. 3 to 4 ms of GPU time at 2184 x 1392
  (RTX 4070 laptop), about 100 MB. Its blue noise is replaced by interleaved gradient noise.
- **Not done**: the radius for hair, the length curves for vegetation, occlusion of reflections (`specular_occlusion_*`; where it is applied was not found). The game's rays
  also darken by what is off the screen; that part (its irradiance cache) does not exist here. Rooms seen from outside use the outdoor curve.

`TTPF_AO=0`: no occlusion (also "Occlusion" in the tool bar). `TTPF_BLOOM=0`: no bloom. `TTPF_GRADE=0` leaves the gradient and the night sight out.

### Hanging cloth

Materials named `*secmo*` ("secondary motion"): curtains, tarps, flags, bunting, ropes, clothes on a rail. The game moves them on the processor; no shader does it.
What it works on is in files, read by `src/world/cloth.cpp`:

- **Which model:** `packs/packs/base/secondary_motion/environments_secondary_motion_asset_map`, 6,569 models. Entries of 32 bytes (model's name hash, 0, next, list);
  a list begins with *sheets + 8 x bodies*, then the 64 bit names of files in `environments_secondary_motion`. More lists may follow; corners name the sheets of the first.
- **A sheet** (description at 0x20, a coarser level at 0x2C0):

  | At | What |
  |---|---|
  | 0x28, count 0x30 | points: x, y, z, 1 / kg |
  | 0x38, count 0x40 | links, 16 bytes: two points, length, how soft, how much longer it may get (half a float, a share), the least share of its length (16 bits) |
  | 0x140 | kg of the whole sheet; its area times 0.4 .. 10 |
  | 0x160 | 22 bytes a point: how far it may go from where it rests, the fixed point it hangs on and how far it may be from that (4095: a metre, 65535: any) |
  | 0x258, count 0x250 | masks by name, a byte a point; `default` is how free the point is, 0: fixed |
  | 0x268, count 0x260 | faces, four points each |

- **A rope** the sheet hangs on (at 0x580, laid out the same): its masks at 0x738, and at 0x728 (count 0x720) which point of the sheet sits between which two of the rope, with weights.
- **Bodies** the cloth lies against: boxes of 0x90 bytes (centre, turn, half size).
- **Corners of the model** (`BLENDINDICES`, 4 x 32 bits): three points, each *number from 1 << 20, weight << 12*, then `0xB2` << 24 with the sheet's number << 20; 0x80000: on the rope, whose
  points are counted on from the sheet's, rounded up to eight.

**Drawing:** the vertex shader (`cloth.hlsl`) puts a corner between its three points and turns what stands off the sheet, and the normal, with them. Up to 64 pieces within 70 m move, over the last 15 m less and less.

**Stand-ins:** the solver itself is part of the game's program. Ours is position based with each link's softness and limits, 240 steps a second. Not from the game: how the air pushes (a flat plate's
drag), how soon a swing dies down, how gusts cross a place (the plants' noise picture), the unit of a link's softness (taken as metres a newton), a mask between 0 and 255 (taken as a share of 1 / kg).
In rooms cloth stands as it was made. Ray traced shadows are those of cloth at rest. A handful of pieces whose numbers pull them apart stay still.

`--cloth-check <game> <file> [wind]` blows every model's cloth about for eight seconds and writes down how far it went; `TTPF_CLOTH_LOG=<file>` lists where cloth hangs outdoors and what it costs.

### Grass

Instance-placement maps carry grass batches (`0x9920dc29` -> `0xf3773dd`, GTA V's CGrassInstanceListDef): an
archetype (short grass, weeds, litter, small rocks), a box, a scale range, fade start / end distances, an
orient-to-ground flag and 16-byte records (u16[3] position in the box, normal x / y, colour rgb, scale). The index
build writes them to `<index>.grass` (whole map: ~200 k batches, ~220 M records, 3.5 GB); the viewer maps the file
and decodes a batch into matrices only when it comes within its fade end, tilted to the record's normal, turned
at random about it, tinted by its colour, and dithered out between fade start and end. Toggle: **Grass**. Grass
models are alpha-tested (never in the blended decal pass). Near a park it adds ~200 k instances (~15 ms CPU).

### Imposters
Distant plants (`x_imposter`) are one card each that always faces the camera. The model files only hold blank cards.
- Table `data/data/metadata/impostertiledtextureinfo`: u16 count at 0x38 (801), 64-byte records from 0x40 (`<QQ4fQ3Q`): hash of
  the plant's name (MurmurHash3 h1, without `_imposter`), 0, centre, radius, up axis (0/1/2), three textures of
  `props/octa_imposters.ttpf`. The table is encrypted: `data/plants.bin` (`tools/make_plants.py`) holds the same rows for builds that do not decrypt; a plant in neither is
  drawn as its own coarsest model. `TTPF_CLOSED=<file>` lists the encrypted files that were asked for. 796 of the map's 797 imposters are in it.
- Textures: 8 x 8 pictures of the plant from directions over the upper half sphere (hemi-octahedron). First: r depth, g coverage,
  b brightness; second: normal in the plant's axes; third (half size): two colour differences, gloss, what comes through. Colour is
  linear light. A texture narrower than high means a narrower card.
- Which picture (`VS_Octa`): the direction to the camera in the plant's axes, folded onto the 8 x 8 square, falls between three
  pictures; all three are mixed, the nearest one strongest (stronger still towards the rim and from 300 to 2000 m:
  `imposter.trees.weightScale*` in `visualsettings.dat`). So nothing flips over as the camera moves. There are no pictures
  from below: the direction is held at a slope of at most 1 : 7 up.
- `PS_Octa`: a blurred first look gives the plant's depth at the pixel; the three pictures are then read shifted by it, so branches
  line up, and that depth is written. Each picture is turned into RGB (and cut to 0..1) before they are mixed: the weights may add
  up to more than 1. Coverage is dithered.
- The files' own small versions of these textures are used (`atlas::KeepMips`): they are padded with colour around the plant.
- Left out: the plant's tint, the gain of the coverage and an offset of the depth (set while the game runs, not found), wind.
  Their light is that of the other plants, see "Leaves" in MATERIAL_GAPS.md.
  Ray tracing does not see them (no shadows). `ip_slod_imposter` cards are made at run time by the game: still not drawn.
- Testing aids: `TTPF_LOD=<x>` sets the detail distance (2.6 shows the real plants where the imposters stand),
  `TTPF_OWN_MIPS=0`, `TTPF_MIP=<n>` for `--export-png`.

### Parent links

An entity's parentIndex (`0xd89231bd`) indexes the entities of `parents[0x84799847]`, the map's parent list
(`0x75d16adf`) picked by the entity's own parent-map field, not always the first map. Linking through the first
map tied ~93 k city entities to an unrelated LOD that never handed over, so whole buildings (e.g.
`dn_27_structure_02`) only showed as their LOD or not at all. Parent maps that keep their LODs as instances (batch
LODs) leave their children as roots (distance band).

### Missing textures

`%TEMP%\ttpf_missing_textures.txt` lists, when the viewer closes, the texture hashes asked for that are in no atlas.
The ones seen downtown (94, almost all prop `diffusetex`) are in none of the 57 `.ttpf` atlases (raw 8-byte scan of
all 62 GB, not only the ETPF lists), not in the RPF texture dictionaries (resource v5) and not embedded in the
drawables: these textures are not in this copy of the game. Such parts are drawn untextured.

Far models (`*_batchlod`, shader 32036843: a plain one-texture material whose shine and normal slots hold shared defaults) each have a
baked texture of their own. For 16 of 10,583 the game does not ship it, 14 of them wall art (`mint_art_canvas_04a_batchlod` ...). Where the
near model has its textures, it is drawn instead (`far_model_without_texture`). Left: `prop_am_boat_dinghy_01a`, where both lack it.

### Stand-in boxes

- Merged LODs (blocks, terrain, beaches: every LOD..SLOD4 with children) have the box -1..1 in the map data, whatever their size (50-1500 m).
  `BoundParents` replaces it with the sphere around their children. Without it a tower whose centre was just off screen was never loaded and
  left a hole, until a visit from another side had taught the viewer the model's real size.

### Interiors
Same design as GTA V's MLOs (`tools/python_reference/openvi_interiors.py`, "Interiors" checkbox in the World tab's Options):
- `levels/.../interiors/*_metadata` (pres.v74): an archetype of type `10506455` is an interior (1358). It lists its entities
  (`ccab9307`, relative to the interior), rooms (`cd20d7a8`), portals (`89f7e992`) and entity sets (`45bcb930`).
- A map entity of type `09cc28be` places one (2242). `53df8649` names the entity sets that are on from the start.
- The placement's rotation is used as stored, all other entities' rotations are inverted. Checked: portals to the outside against
  the map's doors and windows (2740 of 10,362 within 10 cm, 14 if inverted); props sticking out of their interior (380 of 41,913,
  2711 if not inverted).
- 605,027 entities, kept in `interiors.npz` (built once, about 5.5 minutes) and written next to the index as `*.bin.interiors`. 59 have
  no model. Drawn up to their own LOD distance, at most the interior's own plus half its size.
- Left out: `prop_am_mattress_queen_megarig_01a`, a sheet the game drapes by animation; it is stored flat, on top of a finished bed.
- Entity sets that scripts switch on: see "What scripts load". Not done: hiding by rooms and portals, the rooms' own lights (they get the outdoor light).

### What scripts load
There is no folder of its own for it. A map file (type 73) that only a script loads has bit 0 of its flags (`0x67d26872`) and the name of its group (`0x4c0acb96`, joaat), like the IPL groups of GTA V.
1,616 groups in 8,240 of the 166,070 map files, 1,590 of them with something to draw; 88 names are known. They hold ships, races, events and the states of a place (`ds_08_druglab_intact` / `_burnt`).
- Rooms have the same in small: sets of entities, of which each placed interior names those that are on (`0x53df8649`); the rest, 1.47 million entities, waits for a script.
- `native_all.groups` tells which entities, instances, grass batches, lamps, far lamps, windows, effects, bulbs and rooms belong to which group (spans), `native_all.sets` holds the sets that are off.
- **What a new game starts with** (`ReadStates` in `src/world/world_index.cpp`): the 64 bit name of a map file's group is `0x65876a4d`. The game's layers ("gameshapes") are listed in 69 `layermanifest` files:
  name, file, and `0xb012deba`, whether the layer loads by itself (250 of 1,561). In a layer's files (PSO) lie places with states: `0x957aa8ce` is the default one, `0x4fbf409b` all of them, and a state's
  parts load and drop groups: `0x3984b82e` (`0x26995cf4` / `0xc8bd754a`), `0x568d1e9f` (`0x8105b9f3` / `0x67f6a736`), and with sets the place names in `0x3bb67467`: `0x27070e82` (`0x2072e786` / `0xdd22aea5`),
  `0x5d2e40e0` (loads one), `0xc653ed59` (only those in its list). A shop (`0x2c8f8f2`) has two: open (`0x35640cab`) and its shutters down (`0xaf91674e`). The names agree: `.._notburned`, `.._unvandalised`
  and `.._not_exploded` are on, their opposites off. 570 places tell of 1,255 groups; 302 are there from the start. The other 335 are asked for by scripts themselves (their names stand in the 746 script programs, all but 14).
- Scripts change a place with native `0x03c18770` (owner, place, state) and ask for layers with `0x03c1a050`.
- Options tab, "Loaded by scripts": only what is always there, as in a new game (the start), or every state at once, some over each other; a LOD whose children all are missing stays. "Other furniture in rooms" (off) reads the
  sets and loads the map again. A right click tells an object's group and layer. `TTPF_SCRIPTS=0`, `1`, `2` and `TTPF_ROOM_SETS=1`: the same for tests.
- Places tab: the places within 1 km (or found by name, model or state), each with its states. A choice goes into `Groups::start` (`InStates`: the default states, then what the chosen states drop, then what they load) and
  marks everything again (`ApplyPlaces`, some 25 ms); nothing is loaded again. The index keeps the places in `native_all.places`. The files only hold hashes of the names: some 130 were found by hashing words
  (`kStateNames`), 7 of 512 places have none at all; a place without one is called after its models. `TTPF_PLACE=place:state,..` sets states after 120 frames, `TTPF_PLACES=1` opens the tab.
- **Missing:** states that depend on conditions (`0x1b50b2d`: distance, time) stay in the default one; states also switch sets of rooms and other things that are not followed;
  the lamps of room sets that are off are not lit.

### Metal and gloss
`speculartex` (`c6f46e79`): r = metalness, g = roughness. Read from the `standard` pixel shader (PS 6084): painted colour = colour x
(1 - metalness), reflectance = lerp(dielectric, colour, metalness). Without it rose gold handles look like pink paint. The rest mirrors 4 %, sharper or duller by its roughness, which drops by up to 0.3 at a glancing view (`8f296ec1`). The maps
are loaded at 128 texels (r and g only); lit by the vehicle props' reflection code.
- Two-layer materials (PS 5171): `2bb2ede8` and `4d56d7fe` are layer 0's and layer 1's map, blended by the layers' weight. Not `3c4af3d4`
  / `fa0446c7`: those vary the colour and hold the height, and their red (1 on thatch, wood, asphalt) turned a thatched roof into foil.
- Cloth of beds (`ped_standard_muv`, `d5ed50f4`): colour from `data/data/pedgarmentpresets_v2`, by the archetype's preset (`CLOTHS`). Its
  gloss map means something else and is not used. The pillow's cloth map is not in the game's files: one cloth all over. A few apartments
  give the pillow another preset (`461c3a6a`); not done.
- Not from the game: what the metal mirrors. Outdoors a sky over grey ground, in interiors a light ceiling, walls and a dark floor.
  Without the game's probes and its shading of corners, matt dark surfaces come out a little paler than they should.
- What dirt does to the gloss: `dirtHow`, see MATERIAL_GAPS.md. Left out: the dimming of near-black colours, roughness from fine normal detail.
- Terrain layers and decals have their gloss too: "Gloss of the ground and of decals" in MATERIAL_GAPS.md.
- Texture budget at most 3712 / 4480 MB; in practice less, see "Speed".

### Packed normals
Vertex format `29` holds two encodings, told apart by bit 31. Set: octahedral normal with 10 + 10 bits. Clear: 8 + 8 bits. Reading all of
them as 10 + 10 left single vertices with a wrong normal, seen as small dark or bright rings. Measured on 27 million vertices of 25,612
meshes: 0.4 % have bit 31 clear; of those, 8 % agreed with the surface before and 58 % do now (90 % for the others; most of the gap is in
meshes whose other normals do not follow the surface either). `packed_normals` in `tools/python_reference/openvi_world.py`.

### Start-up
What only depends on the game's files (map index, rooms, lamps, timecycle) is kept in `~/.cache/openvi/world` until an archive changes.
The map is asked for first. It is there 3.3 s after the start instead of 15.6 s. Testing aid: `TTPF_START_LOG=<file>`.

### Load order

How the game does it, read from its files:

- **Map files (v73)** carry a streaming box and an entities box, as GTA V's do. The streaming box reaches past the contents by
  71-75 m for HD maps, 150 m for HD without a parent, 355-475 m for LOD, about 1,200 m for SLOD1 (medians, 77 files). Coarse
  maps are therefore there first and stay while the detailed ones come and go. Entities carry no priorities of their own (one
  value in all 5,159 sampled).
- **Textures (.ttpf)**: one small chunk with all the small mips together, then up to three large mips, each a chunk of its own,
  stored from small to large. The layout lets a texture be there blurred at once and sharpen mip by mip.
- **Terrain** is mixed into cached pages at the detail the screen needs (page feedback shaders). Not done here.

That the game reads small mips and coarse maps first follows from this layout; its streaming code itself was not read.

The viewer:

- A LOD model that is all there is to draw is requested before details; within each class, rings out from the camera (distance
  to the near side of the bounds, at most 15 m of the radius counted). A parent that has handed over to its children stays
  loaded, with small textures, within 600 m.
- A texture comes at 128 px first, all of those before any large one, then at the size its entity has on the screen
  (`atlas::SetPriority(distance, pixels)`, four times its pixels, at most 1024). One with an alpha channel in use starts at
  512 px, as small mips blur cut-outs into half transparency. Up to 8 decode threads; uploads stop after 5 ms or 12 MB a frame.
- A model is drawn once all its colour textures are there in some size (fail-safe: after 30 s anyway).
- The texture budget follows what Windows grants (`Room()` in `src/render/atlas.cpp`), the whole card staying under 7.4 GB. Over it the
  longest unused textures go first, and those now farther away are taken again smaller.
- Start-up: the map is put together on threads, loader processes start on threads, compiled shaders are kept in `shader_cache/`
  (named by a hash of their source; safe to delete).

Testing aids: `TTPF_LAPSE=<prefix>` writes pictures and a log of the first 45 s (grey parts, holes = LOD models that should stand
in and are missing + waiting for textures, memory), `TTPF_FLY=<m/s>` flies ahead from second 12, `TTPF_FRAMES=<file>` lists
frames over 300 ms, `TTPF_LOAD_LOG=<file>` each model request's frame and order.

### Speed
City camera `-436,-323,40,240,-15`, everything loaded, 4070 Laptop, ms a frame: 36.5 -> 13.1 (with ray traced shadows 36.5 -> 15.3).
Flight over the city at 100 m/s: 5-10 -> about 30 fps, no frame over 100 ms (with shadows 21-28 fps).

- Drawing on Direct3D 11 directly; whole-map work (cells, grass batches, grass) on threads that stay (`FramePool`); leaf entities
  settled there without the tree; textures looked up through a small table without a lock; radix sort of the draw list.
- Opaque models are drawn near first in coarse steps of distance; what is blended keeps the models' order. The common materials have
  their own versions of the pixel shader (`KIND`, `SOLID`; compiled on the first start, kept in `shader_cache`). Same formulas.
- Textures go to the card as the file's own BC1/2/3/7 blocks with the file's own small versions, a third to an eighth of the memory.
  The small versions used to be averages made on the card, so far surfaces differ slightly (thin lines in paving stay visible).
  Unpacked as before: other formats, and textures whose small versions end early.
- **Card memory**: Windows' budget does not count what other programs have set aside but not on the card at the moment (Discord and
  the desktop: 2.9 GB). Past some 6.7 GB set aside in all, frames took up to a second with the card idle. The texture budget now
  follows the counter `GPU Adapter Memory / Total Committed` (card size - 1.8 GB for everyone), never under 1 GB.
- **Turning the camera with shadows on** froze for up to 2.2 s: the limit above was not kept, as models out of view stayed (1.1 GB)
  and shadow structures were built at their largest size (0.6 GB). Now: structures share 32 MB blocks and are compacted (a third to a
  half of the size); while the card is short of room, meshes not drawn for 120 frames go (their shadow structure stays while they
  are near) and textures get 2 texels a pixel instead of 4. Models that arrive are taken in for some 8 ms a frame, and the look
  through all 277k models happens once every 32 frames, not once per arriving model. Worst frame while turning: 2187 -> 100 ms.
- Loading runs at a lower priority than the drawing. This was not what caused the stalls.

Testing aids: `TTPF_PERF=<file>` ms per stage (CPU/GPU) every 60 frames, `TTPF_QUIET=<n>` frames drawn after loading before a capture,
`TTPF_FRAMES_ALL=1` with `TTPF_FRAMES` lists every frame (with who holds the card's memory), `TTPF_WIGGLE=<degrees>` with
`TTPF_LAPSE` turns and rests, `tools/shots/drag.ps1` (env `DCAM`, `DOUT`, `DROUNDS`, `DFULL`) drags the mouse in a normal start, `TTPF_TEX_MB`, `TTPF_UNPACKED=1`, `TTPF_ONE_SHADER=1`, `TTPF_MODEL_ORDER=1`.

### Draw class (what is see-through)

Byte 0x39 of a material's record says how the game draws it: 0 solid, 1 see-through, 2 decal, 3 cut out, 6 water; + 0x80 for plants (0x3C: 1 << class, 0x3D: 0xFF). In 377,000 parts it agrees with
what the shaders' own switches say of decals and cut-outs. It is per part: the same shader comes solid and cut out. Class 0 is drawn solid and casts a shadow whatever its texture's alpha, and class 3 is
never blended. Before, the texture's alpha alone decided (below): the panes of `sb_15_structure1` were blended, and as the tower is hollow the sky showed through the openings of its far side.
The rule below is left for classes 1 and 6 and for parts without a class. Parts of class 3 are dithered by their alpha ("Edges of what is cut out" in MATERIAL_GAPS.md).

### Soft alpha

A texture counts as soft (blended in the decal pass, no depth writes) only when more than 2 % of it has real
partial transparency, alpha 9..199. Window textures keep a glass / reflection mask at ~235 in alpha, and many cut-outs
have anti-aliased edges in 200..247: counted as soft (the old 9..246 band), whole facades were blended and showed the
building behind and inside them. In a sample of 825 diffuse textures from four districts, 37 of the 208 soft ones
(18 %: windows, building details, props, ivy) are now opaque or cut-out; real decals (tyre marks, stains, graffiti)
stay soft.

### Palettes and sign lettering

- The embedded palette header holds the texel count padded to 64 at + 0x08 and the width in texels at + 0x38. Reading
  the first as bytes accepted 1024-texel palettes only: in a 3000-model sample 879 of the 1197 models with a palette
  (73 %) were drawn untinted. Now over 99 % of the parts find a real colour.
- Road sign letters (shaders 9eedd8db, 6161fc0c, 3e933acd) are quads cut out by a signed distance field atlas of glyphs
  and pictograms, texture `0xCDAB98A0` on texcoord2 (inside > 0.5). They are drawn opaque with alpha to coverage and
  hidden from behind.

### Helper shells, vertex tint, 0x10 textures

- Models named gi_proxy, gi_occ_proxy, rainfall_proxy, vfx_proxy, shadow_proxy, _col_proxy, fire_proxy are invisible
  helpers (global illumination, rain, effects, shadows, collision). They are left out; other "proxy" models are drawn.
- Shader parameter names are plain joaat; shaders.rpf (SGD5 database) holds the shader names and parameter layouts. The
  terrain / road blends are `standard_uber_4lyr_*`. Layers: diffusetexture_layer0 = CE7B968E, 1 = D883AA9E, 2 = 32B9DF09,
  3 = 3D10F3B7 (they used to be taken in another order). Weights of layers 0..3: colour1.r, g, b and colour2.a, divided by
  their sum. Where colour1.a is 0 they come from lookuptexture (C075F9B6) instead: r, g, b, and 1 - r - g - b.
- uvset (724BED95, per layer), lookupuvset (F354F896), tinttextureuvset (39E5683C): 1 = texcoord0, 2 = texcoord1,
  3 = texcoord2. uv0scalebias (4344D2CC) scales texcoord0 for the layers only; the lookup and tint maps span a whole
  pavement or tile (test: the mosaic pavement at -372,-225).
- The blend itself, the paints and the normals follow the game's shader: see "Terrain and road blends".
- ETPF B bit 28 (0x10 of the tile mode byte) is a flag, not a tile mode: 0x12 is laid out like 0x02. 133 of 357115
  textures have it, among them the freeway surfaces. Real arrays / cube maps (697) are still not decoded. BC2 is.
- Testing aids: TTPF_TINT=off, TTPF_FINEST=0..4 (0 HD, 1 LOD ...).

### Terrain and road blends (from the shaders)

`standard_uber_4lyr*` (PS 7818; the 36 variants agree). `terrain_constants()` / `LayerPaint()`:

- w = saturate(max(.01, (height - `03754af2`) x `b2339a6c`) x base weight), height = blue of the layer's material map
  (3022de38, 42110214, 0cd6179f, 3ea37b39); divided by the largest, raised to 20 - 19 x saturate((blendsoftness - 0.2) x
  1.75439), minus 0.001, normalised.
- Vertex paint amount x the map's alpha, then the tint texture, then back to the vertex paint by colour0.a; linear colours.
- Normals: xy x `f6712b81`, z rebuilt from xy (never read from the texture).
- Not done: parallax, the rare switch `834fb13b`.

### One-texture materials and decals (from the shaders)

- Palette (PS 6084, 6463): q = 1 - (1 - mask alpha) x `381999f3`; colour = lerp(1, palette, q). With sharpening
  `73511514` = 1: white -> palette over q's lower half, palette -> second colour `b1b16aaf` (sRGB) over its upper half.
- Decals (constant `c6313e07` or `0bc0cd58` present) are always blended: texture alpha x colour0.a x `0bc0cd58`. That
  last one (0.4-0.6 on tyre marks) was missing, which made them too strong; at 0 the decal only adds relief.
- `terrain_decal(_ground)` (PS 9363): opacity = a h / (a h + (1-a)(1-h)), both raised to 1 + 19 x `cbc6c5b3`, a = colour0.a,
  h = material map blue remapped `1bceea11`..`aed6191d`; texture alpha ignored while `8f8e1d68` is 1. Paint: `1caef69a`,
  `db26e4de`, `40d6ccd6`, `236b91ca`.
- Dirt overlay: as before, plus its UV scale / offset. Cut-outs: dithered by alpha.
- The roughness of decals: "Gloss of the ground and of decals" in MATERIAL_GAPS.md.
- Finding a shader's code: match it by the constant offsets it reads. The record lists (`rec()`) point at wrong shaders for several families.

### Model viewer

"Model" in the menu bar shows one model with exactly the World view's materials, without loading the map index
(7-9 s from start to picture; the World view takes about 35 s). Left: find a model by name (models placed on the map, or every archive).
Right: its parts with shader hash, textures and render mask; click one to see it alone. Top: LOD, drawable,
stand-ins, and for signs the texts the map puts on the model or your own text. The archive tab's 3D view has an
"Open in Model viewer" button.

- `--model <name|path> [--model-lod N] [--model-cam yaw,pitch,dist[,x,y,z]] [--sign "A|B"] [--model-standins]`,
  with `--capture` as usual. Testing aid: `TTPF_TO_MODEL=1` with `--rpf9-open ... --rpf9-tab 3d` presses the button.

### Vehicles

`src/vehicles/garage_data.cpp` reads and assembles, `src/ui/vehicle_tab.cpp` draws and saves. Command line: `--vehicle <name>[,<look>]`,
`--vehicle-parts <part>,...`, `--vehicle-cam yaw,pitch,distance,x,y,z`, `--vehicle-lamps <kind>,...|all`,
`--vehicle-dirt dirt,rain,mud`, `--vehicle-turning`, `--vehicle-save <file.glb>`, `--vehicle-check <game folder> <file>` (assembles all 327).

- **Records** (`packs/packs/base/data/vehicles/vehicle_metadata`): vehicle `e59aa857`, look `51019114` (a list of parts), part `0caef606` (slot, components,
  effects), component `77f2b89e` (model, bone, bones it hides), what a vehicle can wear `78814510`: own parts `381baf1b`, groups `ab8e6e7d` (`63368d27`: rims,
  tyres, engines ...) and sets of groups `aeb6536d` (`02ebc22c`). A part can bring others along (`f5e9d7df`, taken where the slot is free) and hide bones (`165ed3cd`).
- **Wheels.** Size: that of the far model's wheel on the same bone, changed by `9a172293` (axle `a12d16c3`, set or added `0341ff8f`, rim's share of the radius
  `3d37e0df`, radius `50a76e0e`, width `96beeca0`, spacing `161b797e`). Rim and tyre are skinned: the rim's bones scale with the rim, the tread's with the wheel, the
  sidewall follows by its weights. How they sit: `cffa35bd` (bone, axis and angle `aec34eac`, mirror `54603423`).
  Inferred: the right side gets half a turn on top of that record (only then are truck rims alike on both sides); across, a wheel is as wide as the far model's.
- **Paint**: 256 rows a vehicle (`f14244fd`), a vertex carries its row. Regions `6225734f` name rows, links `501ff112` give them a finish; the deeper region wins, then the later link.
- **Looks of a name no vehicle has** (32 names, 156 looks: trains, trailers, variants): given to the vehicle whose own parts they are made of.
- **Hidden bones.** A part that only takes something away (a door, the grille, the wheels of a car taken apart) names one bone; what hangs on that bone goes too.
  Inferred: parts that bring something in its place name every bone that goes.
- **Rotors and propellers** are in the model twice, `.._slow` and `.._fast`; still ones show the first. The blurred ones (`standard_vehicle_2lyr_alpha`) are
  body paint, as see-through as the alpha of `346394ea` (read from the shader's alpha pass).
- **Wear**: `08b2439a` gives a group of materials one of six states, which picks one of the six kinds of wear of their surface; a link with bit 16 carries it.
  The slider "Within it" is the share the game draws by lot. Not read: `47909786` of it (bit 32).
- **Dirt** (`world/dirt.hlsl`): `52cb3c20` gives dirt, rain, wetness and mud a range. Amounts per corner in the second vertex colour; masks `7bace7bd` (light, medium,
  heavy) and `84d22f74` (streaks of rain); grain from the vehicles' own array of 64 layers, laid by the second texture coordinates x `98b8dbe2`. The rest of the numbers:
  DEFAULT_VEH_DIRT_DEFINITION in `graphics_definitions.meta`. Inferred: how a level becomes strengths. Left out: hand prints, splashes, what the wipers left.
- **Tyres**: blue of the third vertex colour below 100 is tread, above it wall; each has its own pictures, which a look can swap (`41f487cd`).
- **Lenses and glass** (`lens.hlsl`): the game's see-through rule, colour and roughness by the material, glass tinted by `ec982b65`. Lamps: `da592d57`.
  Stand-ins: an even studio light of 2,500 lux around the vehicle, the same with the lamps on or off, Not drawn: coronas (see below).
  A sticker's turn goes the other way round than first taken: seen only at 90 degrees (writing on boots and bonnets stood on its head). **Adverts on taxis** (`standard_vehicle_adverts`): the model holds a grey
  stand-in in its colour and glow slots; the look names one picture ("Taxi Static Ads") or three ("Taxi Animated Ads"), effect `2dcc9acc`: pictures `bf99f5ba`, `090181d7` and `ecffda51` seconds (3 and 5, taken
  as least and most; drawn with 4). How bright the screen is at night the game's own code sets: here it only reflects.
  **Coronas, as far as read** (`VS_corona`, `PS_corona`, `misc.coronas.*` in `visualsettings.dat`): a sprite facing the camera, texture^2 x colour; 24 depth tests spread over a disc give how much of it is free, to the
  4th power; fades at the edge of the screen; haze. A light holds size `38e6c28a` (half of them 0.01), strength `88a2b1fb` (0: none), pull towards the camera `9639a173` (0.1). Open: whether
  `constantSizeScaleGlobal` 0.0085 is multiplied by that size or replaces it; the processor works that out, no shader does.
- **What a lamp lights** (`CS_lightAtlas_Sprite`): its cone, times the picture it throws (`3593c602`, 56 of them in `lighting.ttpf`; u = 1/2 + cot(outer) / 2 x side / ahead, v the same downwards,
  the tangent `8e6f0ba9` is up; that the cone's edge is the picture's is inferred), times the square of what each of its planes `5d5b85c4` lets through. A low beam is a narrow band just under the horizon: none
  of it falls on the car's own paint. HDR pictures are turned back from the decoder's 8-bit tone curve. Not drawn: shadows of these lamps; how a plane of negative softness (`6e9c2bb6`) is meant is not known.
  A spot's light comes from a disc across its axis (the light loop of `standard_vehicle_glass`): radius `4855cde5` (half float, mostly 0 to 5 cm), `0f2b5a97` metres before its place, while cone, picture and
  planes are those of the place itself (which field is which is inferred: only spots have the second one). A mirroring surface shows the point of the disc nearest to the mirrored look, with that point's own
  1 / d^2. Left out: the picture on the disc (`ce7e06a1`, 208 of 2,235 lamps), the narrowing near the lamp, discs of point lamps and tubes. `9c23d4e9` / `3f4c1bb0` are not the size of the source.
  `--vehicle-studio 0.02..1` ("Studio light") is the light around the vehicle. The map's lamps square their planes too now; their pictures are still missing.
- **Stickers and liveries** (`stickers.cpp`): `86cdf3df` a picture on a place of `sticker_layout_presets`, `44cc9d8c` a paint job of two masks with three colours each.
- **Number plates**: `27118382` kind of plate; `7e0936de` its text, or characters by lot after the pattern `085e175b` (one fixed draw).
- **Writing on the body** (`6c7b873d`: a boat's name and number, the numbers of police cars and taxis): text, or digits by lot between two strings; font, size, distance from
  the top edge, colour (or `476dd145`), and on which board of the sign mesh (`edaa0f86` of `standard_vehicle_2lyr_signs`). Drawn by the code of the map's signs. The field taken
  for the letter spacing (`71ae6bf6`) is too small to tell its unit.
- **Left out because the files do not say it**: the size of brake discs and calipers of cars, and the lights that go with them (looked for in the vehicle records, `vehiclehandling` and the models; on
  the map's parked cars it differs by vehicle and axle). Motorbikes have theirs in the model.

### Clothes

`src/characters/clothes_data.cpp` reads, `src/characters/clothes.cpp` dresses, draws and saves. Command line: `--clothes [lucia|jason|<kit file>]`,
`--clothes-outfit <n>`, `--clothes-wear <model>[#colour],...` (for hair the colour's name, e.g. `#Blonde_Golden_000`), `--clothes-cam yaw,pitch,distance,x,y,z`, `--clothes-save <file.glb>`.

- **Kits** (`character_kits_streamed`, version 113, 2,715 files): a garment, head or hair with its category, cloth, palette and
  "states" (hood up, tucked in, open ...). A state names a model, a colour map and a normal map; each that is missing comes from the
  parent kit on its own. Outfits are lists of kits (or of other outfits) with a state. The list of all kits is kept in `clothes.bin`
  beside the world's index and made again when the game's files change.
- **Models** (`metapeds_*`, version 4) share one body space and line up without a skeleton. Watches do not: they are kept about
  the bone `Watch_Root` at (0, 0, -1), and their own bone `Watch_L_Wrist` says where on the wrist that bone goes. The generic head stands for the person's own.
- **Tints:** a colour map can be coded: green is the place in a row of 256 colours, red and blue blend between three such rows (the kit's bytes, 255:
  none): `lerp(lerp(P(g, t0), P(g, t1), r), P(g, t2), b)`, from `PS_DeferredPedTextured_*_Tint`. The tables (64 x 256, sRGB) are in the
  dictionary `textures/textures/graphics/graphics` under the kit's palette hash; a kit without one has its parent's.
- **Bones** (`src/characters/rig.cpp`): the skeleton of grown people is in `metaped_fragments/ambient_malebody` and `ambient_femalebody` (560 and 596 bones). A garment has
  more of its own: one skeleton at drawable +0x18, others in the list at +0xA0 (count: u16 at +0x9C). A bone's record (80 bytes) has its
  hash at +0x1C, the bone of the main skeleton it hangs on at +0x2C, its name at +0x30. The vertices point into the model's list of
  bone hashes (model +0x28, count +0x14): slots 20 and 21 (lowest 12 bits), weights in 16 and 17.
- **Cloth** (`pedgarmentpresets_v2`, a plain PSIN file): an id map (`trunc(r * 63)`, at most 7) picks one of eight slots. Each has a
  weave (height in green), yarn colours and four patterns or one print, on UV1. Values are applied in the order defaults, weave, fabric,
  garment. The defaults are the game's, written into the code (their file is encrypted). A yarn colour becomes three tones:
  (H, S, 0.1 V), itself, (H, 0.55 S, 0.55 V + 0.45), chosen by the weave's height. The mask map's red times the *first* value of
  `8dffd2cd` blends in the second yarn, green darkens, blue wears. Dirt, sweat and water are left out.
- **Saving:** the same shader draws into the UV0 square (2048 x 2048, all repeats of the map), the edges are spread by 12 texels, and
  positions turn to Y up. All that is saved shares one skeleton (what is used, its parents and every `SKEL_` bone), at rest, with up to eight
  weights a vertex. Strands take the weights of the nearest vertex of the head. About 2 % of the garments name a few bones no file here
  has: their weight goes to the vertex' other bones, or to the nearest `SKEL_` bone.

- **Hair** (`src/characters/hair.cpp`; hair, beards, brows, lashes) is strands. `characters_secondary_motion_asset_map` (version 110) lists the strand
  files of a model (`characters_secondary_motion/#<hash>`, version 88). A file has a small mesh of the scalp, a guide line per vertex
  (up to 64 points) and what the shaders need to grow the rest; its layout was read from the game's compute shaders. Strands stand
  alone (evenly in a triangle, their guide mixed from its three) or in locks (a disc around the lock's line, narrowing to the tip). Then
  come random lengths, frizz, curl, and a curl path turned about the strand. All of it is done once, at rest, on the loading threads.
  They are drawn as ribbons that face the camera, at least a pixel wide and thinned by the samples they cover.
- **Hair colours**: sixteen steps from root to tip for each of four kinds of strand, named by the outfit (tag `b28c2b3f`: category, colour) or
  the hair (`f7b14eb8`). These tables are encrypted: `data/hair.bin` (`tools/make_hair.py`) has their numbers. Make it again after a game update.
- **Shaved patterns and highlights:** a kit can name a map of lengths (tag `81e331b5`) and one of kinds of strand (`2cd31b46`), and the colours that go with it
  (`3938f375`). A strand is cut at `lo + (hi - lo) x green` at its root's place on the map (`CS_InterpolateStrands`; places at block +0x08, lo and hi at
  header +0xEC and +0xEE of the strand file); the four channels of the other map are the chances of the four kinds. The lists of preset to texture are encrypted too and are in `data/hair.bin`.
- **Pictures in the list** are drawn by the program from the pieces themselves, in their first colour (576 x 576, averaged down to 192), those
  in sight first, then the rows next to them, then the rest of the list a few at a time (hair only when looked at). They are kept in the
  cache folder as `clothes_pictures.bin` (a stamp of 256 bytes, then mark, size, key and a JPEG of each) and made again when the game's
  files change; raise the number in the stamp when the drawing changes. The chosen piece's colours, at the right, are pictures too; for hair each cut
  and each dye (the strands are grown once for all dyes), on the head of the person. About 1,200 take 11 MB and 45 seconds, once.
- **Light on hair** is the game's (`TL_PS_PBR_MATERIAL_HAIR`): Chiang's model with four ways of the light (off the strand, through it, with one
  turn inside, with more), a second and a third, wider round for light that met other strands before, and a factor from the root's normal.
  Its tables are read from the player's `data/ttdb/graphics/ttdb_graphics.ttpf` (not encrypted): `a08990fd0ae2b38e` (32 x 32 x 32: light's and
  eye's angle to the strand, roughness; four ways), `325a463e5738bef9` (32 x 64 x 32: around the strand; lower half for the first round,
  upper half for the later ones), `e928838e4c2cb253` (what is reflected and how long the way inside is), `fd954c597b21d41c` (colour,
  scattering, roughness: how much of it is seen). Check: a nearly white strand sends back 1.02 of the light it gets, whatever its roughness.
- **Hair in a GLB** is thin ribbons, at most 25,000 a piece and wider to make up for it, coloured by a small picture.

Not as in the game: hair shades hair by how much of it lies around (the game has shadow maps), the light from all around is the studio's, and its
mirrored part uses a common approximation instead of the game's table. The hair's material goes by its length where no file names one. The second
map of kinds some strands blend to towards the tip is not used. Hair under a hat is
pressed to the hat's inside; how the game does that was not read. The body and what is worn lower down is drawn a little further back instead of hidden by the game's masks. The light is a plain
studio light. The body always has plain underwear on; animals, children's sizes and lingerie are not listed.

### Picking in the World view

A right click without dragging selects the object under the cursor: yellow box, and its name, path, placement, LOD
distances, mesh and clicked part's texture in the right panel. Everything else the cursor ray meets up to 1 m behind it is
listed too (grass and soft decals count as see-through and are chosen only when nothing solid is there; holes of
cut-out textures are not tested). The Model tab, or "Open in Model viewer", then shows that model alone, with the
entity's own sign texts. The meshes near the ray are read back from the GPU on the click, so nothing extra stays in RAM.

- Testing aids: `TTPF_PICK=x,y` (0..1 of the view) clicks once everything is loaded; with `TTPF_TO_MODEL=1` it goes on
  to the Model tab.

### Sign texts and render mask

- Street names, headstones, tee markers ... are entity extension 0xf41297be: a list of texts with font, size, spacing,
  offsets, box, colour. The n-th text goes on the n-th geometry with shader `signs` (0x8e0475a1), once per connected
  piece. `tools/python_reference/openvi_signs.py` lays them out; `<index>.texts.json` caches them (3649 entities).
- The byte at drawable model +0x34 is a render mask: without bit 0 the model is not drawn in the main view (simplified
  shapes for shadows, reflections, rain).
- Batch LOD names have several spellings (`_batchlod`, `_batch_lod`, `_batch_slod`, `_batchslod`, `_bathchslod` ...);
  those not recognised stood in front of the real props (grey plates on traffic lights).
- Read from the game's compiled pixel shaders (`#0e70c62e949f6042`, RDNA2 code inside the XDAT chunk):
  `signs`: glyph colour is the albedo, cut-out threshold = max(0.02, 0.5 - min(0.95, d * smoothstep(1, 15, d) / 100)).
  Prop shaders (`standard_retroreflection_dirt` and relatives): palette factor = 1 - (1 - a) * 0x381999f3 with a = alpha
  of texture 0x739e3d0d (sharpened by 0x73511514); overlay weight = its alpha x colour0.a x 0x3eecfe54 x 0x3bb5eb4c;
  0x458013dc set: "overlay" blend over the desaturated base. All in linear colour.
- The text colour (street names 0x808080) is linear light. The letters sit 8 font pixels to the right of and below the text's place. Both measured on a picture
  of the real game (the board "Catalan Blvd"; every letter then falls within 0.004 of the board's size), not found in the code.
- Not confirmed: font 0x2b6619ff (headstones), drawn with a similar one; the overlay level the game can set per entity (the material's value is used).
### Two-layer materials (standard_2lyr*)

Building, prop, kerb and road-decal materials, read from the compiled shaders (`two_layer_constants()` in
`openvi_world.py`, `tl*` names in the HLSL). All constants go by hash name; the offsets differ between shader variants.

- Each layer, the mask and the dirt have their own UV set: `3f4b6d62` layer 0, `7346b832` layer 1, `f50070cc` mask
  (1 = texcoord0, 2 = texcoord1); dirt is always texcoord1 with its own scale and offset.
- Weight of layer 1: `x = sat(colour1.r * (1 + m))`, `m = dot(mask, 59eb15c5)`; sharpened by `cbc6c5b3` squared, times the
  alpha of the layer 1 texture while `d6de9e14` is 0 (see MATERIAL_GAPS.md, "Edges of what is cut out").
- Palette: entry colour0.b or colour1.a per layer, amount `52d8a564` / `6f07eed1`, held back by the material maps' alpha.
- Dirt by colour0.a. Colours are mixed in linear space.
- **Decals use the vertex colours in another way** (PS 4997, 5005, 5011, 5024, 5143, 5149, 5178, 5185, all of `PS_DeferredTextured_0c91b99b`): opacity = colour0.a x (layer 0 alpha -> layer 1 alpha by the same weight),
  and the **dirt goes by colour1.g**, not by colour0.a; the layers' normals are mixed without taking colour1.g off. Until 2026-12-30 colour0.a was read as dirt here too: fully opaque patches of asphalt
  were covered with sand-coloured dirt, road paint looked worn. 13 shaders, `TWO_LAYER_DECALS` in `src/core/hashes.h`.
- Every `standard_2lyr*decal*` shader is blended. Drawn opaque,
  asphalt seams and cracks look like white stripes on the road.
- `terrain_decal_ground` / `standard_pxm_decal_ground` parts without a colour texture only add relief.

### Three and four layers (PS 5293 / 3460, 5355 / 5334)

- x = colour1.r picks a pair of neighbouring layers. 3 layers: x < 0.5 mixes 0/1 by sat(2x), else 1/2 by
  sat((x - 0.51) x 2.0408). 4 layers: sat(3x), sat((x - 0.34) x 3), sat((x - 0.67333) x 3.0612).
- Each step has its own mask, channels, invert and softness, with the two-layer formula. Normals use the level minus colour1.g.
- `MORE_LAYERS`, `MORE_TEXTURES` in `openvi_world.py`; `LayerWeight()` in the HLSL. `TTPF_LAYERS=2` shows the old two-layer picture.

### Blank layers (banners, billboards)

- `1e2c9340e14a7d07` as the colour of a layer (`346394ea`, `7d4f12e2`, `7d072b80`, `694d88e2`) is plain opaque white, not a missing texture. Opaque: metro station decals have two such layers and take their
  alpha from them. Banners, billboards and curtains use it: white layers, and the picture in the dirt slot `7485dafb` with colour0.a = 1, which covers them. About 130 such parts were drawn plain grey before.
- A blank mask (`38ebcdb3` and those of the third and fourth layer; some 17,400 parts) is white too: the second layer then lies where colour1.r says. Read as 0 before, which hid it wherever the
  vertices only half ask for it. Checked against the game's own far models, whose textures have the material baked in: of 16 close views that change, 12 come nearer to them with white and 4 with black
  (mean difference 7.8 against 10.3); roof tiles and the dark patches on roofs appear only with white. The texture's name says the same (below).
- **Its name is `blank_white`.** A texture reference in a model holds, 8 bytes before its link, the joaat of the texture's name: here `0x82079169`. Found by trying some 500,000 combinations of likely
  words (chance hit: about 1 in 10,000). The shaders have no branch for an empty slot: they read whatever lies there. The picture itself is in no atlas; that its alpha is 1 follows from the station decals.
- Blank dirt (some 1,140 parts) is white as well, where the material's dirt strength is not 0 (325 parts; 57 of them with colour0.a above 0.3): the blinds behind the door of `id_09b_bld4` and the
  windows of `id_16_bld2` are white in the game's far models too. Layered decals too: their
  dirt goes by colour1.g, which is 0 on the road patches of `n10_w16_046_hd`. (With colour0.a, their opacity, they turned plain white, and had been left out.)

### Vehicle materials (props)

- `standard_vehicle_2lyr_prop`, `reflector_prop`, `wheel_2lyr` have no colour texture: each vertex carries a material number (colour0.a x 255).
  Their texture parameters share names with the paint shaders but hold masks, `c8e8c282` too (a flat olive default): none is drawn as colour.
- `tools/python_reference/openvi_vehicles.py` follows the game's data (PRES files in `packs/packs/base/data/vehicles/vehicle_metadata/`): record `f9749148`
  lists props (`8856f65a`, murmur3 names) and names their kit (`cff74a31`); the kit, record `f14244fd`, has colour sets (`78476477`), each one
  material name per number (`2efff0ae` / `4f9f7603`, joaat: "midnight blue", "black plastic1", "leather cream2"). Kept in
  `vehicle_props.json` in the world cache (12 s to build). A few props with these shaders have no kit and stay grey.
- Colour `f1379639`: a fixed ABGR `5bdc13e3`, or where that is black a row and layer of the ramp texture `fbc2b8d31c2f4684`; map `346394ea`.g
  is the place along the ramp.
- Metal, plastic, leather, rubber and cloth are one shader with different numbers. Shine `307f162c` holds a range of metalness and one of
  roughness; map `4d56d7fe` picks between them (r metalness, g roughness, b shade). Clear coat `2b84f07e`: how much, how rough.
- Surface `9e4de959` (`8576d517` in the kit) names shine, coat and wear. The kit's own `2cc72f7c` / `174770cc` are stale where a surface is
  named: "black plastic" says chrome there. Read the surface's.
- Wear `cc518af0`: colour0.rgb is painted wear, weighed per channel (bytes 27.. of the record) by age (`fe5d32e7`, a from..to range), times the
  masks `d37026cb` / `b9f4bdac` (`3539c333`: weights, tiling). Worn = the same colour's variant ramp row, read along by how deep the wear is
  (bytes 44/45), shown from byte 42 to 43. Game function 14173f430 packs these bytes, 1437769f5 fills the table.
- "Vehicle wear" slides through the game's own age range. The ranges are narrow, so 0 to 1 changes little (1-3 % of the pixels).
  `TTPF_WEAR=<n>` sets it for captures.
- Not from the game: the reflected surroundings (a sky and ground gradient, the game uses probes); the kind of wear and the place in each
  range (the game rolls them, here the model name picks the kind and ranges stand at the middle); the colour set of an entity (spread by
  position). Not shown: the third layer (rust or primer under the worn colour). Not proven: which of the two masks a record means.
  Worn spots keep the top layer's metalness and roughness, only colour and coat change.

- A colour slot holding `1e2c9340e14a7d07` (blank white) together with a palette is a plain palette colour, not a missing texture: far models
  (`*_batchlod`, shader 32036843) and some small props, about 0.5 % of all parts (`plain`). `TTPF_NO_BLANK=1` turns it off for comparison.

### Water, relief, foliage, detail (from the shaders)

- Water (`water_micro_geom`, 7f3a6aa9): scattering `2c64469d`, extinction `701c8911` (1/1000 per metre); where they are 0, the world
  atlas `textures/textures/waterfogatlas` (512 m tiles). Transmittance exp(-extinction x depth), Fresnel 0.02 + 0.98 (1-c)^5.
  The waves: MATERIAL_GAPS.md, "The sea's waves"; what flows: "Rivers and canals" there; what floats on it: "What floats on the water"; what breaks on the shore: "Waves on the shore". Pools with a `ripplescale` of their own and the model viewer keep two noise layers.
- Water in basins (`water_bucket`, 27a48605: rock pools, fountain bowls): no textures; the game sends it through the same water resolve,
  so it is drawn as water with its own scattering, extinction, `ripplebumpiness` (b9470b30) and `ripplescale` (d3cd3e65). In the rock
  waterfall downtown (`ds_07b_vfx_water_01`) the sheet lies only 2 to 7 cm above much of the rock, so it is nearly clear there. Stand-in:
  the ripples are our two noise layers scaled by those two values (scale relative to the pools' 0.04).
  Marsh water (`*_waterveg`, 64 m tiles): a tile holds three sheets, the water's square at height 0 and two squares turned by 45
  degrees, one at +1 m and one at -1 m (27 of 2848 tiles: down to -8 m); rivers and pools have one triangle 3 m down (its own flag,
  83c0c9e3 = 1). `CS_GenerateWaterPatches` reads no triangles: a record of 84 bytes per tile holds the box, a mask and a height texture,
  and the level is minZ + texture x (maxZ - minZ), or the middle of the box without one. So the turned squares most likely only make the
  box (which level the 27 uneven tiles get is not known). They and the triangles are left out; `TTPF_WATER_TRIM=0` (testing aid) draws them.
  The game's height map (`watersystemheightmap`, 737 tiles of 512 m, R16, 1 m texels, (v / 65535 - 0.5) x 1600 m) is the ground, not
  the water: cut at 1.48 m it gives the outline of the plants mask of the tiles (27dbefe1) at -3264,832.
  Water writes its depth (it reads a copy of the scene's): where a river lies above the marsh, the upper surface is seen.
  Far versions draw the near tiles' squares (`marsh_water`, by the map's links). How the game uses the far square is not known.
  Plants on it: mask `27dbefe1` (`watersurfacedetailtexture`), colour from the tile's baked map `d3f807ca`; the mesh's own coordinates pick
  the tile's piece (checked across the edges of 684 pairs of tiles), far tiles have pictures of their own. A stand-in: the game lays three
  tiling plant textures there (`surfacedetailtexture0`-`2`), and those are not in its files. `TTPF_NO_PLANTS=1` leaves them out.
- Textures under several names: a model may ask for an id that is in no atlas. `textures/#fab49ff13d01e721` (`EDUP`, u32 count, then sorted
  u64 pairs) gives the id under which the atlases keep the same picture; `Service::Shared`, `atlas::SetSame`. Ids are the murmur3 name
  hash (`rpf9_namehash`). About half of all texture references that looked missing are such copies; most of the rest are embedded palettes.
- Power lines (`cable`, 01605013; 7,650 models in the `*_occl` folders): strips without width. `texcoord0.x` = +-1 edge, `.y` = slack in
  metres (how far the wind moves it), normal = direction of the line, `colour0.rg` = wind phase, `.a` = mix of `cablediffuse` and
  `cablediffuse2`. From `MSNC_VS_Cable` / `PS_Cable_Deferred`: widened across the view by `radiusscale`; opacity = radius / pixel size, near
  by at least `fadeexponent`. Stand-ins: wind strength and speed, the reach of the least opacity (260 m), a width of at least 1.2 pixels
  (the game dithers and averages over frames); their normal map and shadows are not used.
- Flowing water (`FLOW_CONSTANTS`, pixel shader `fps`): `standard_alpha_water` (97596162) and `standard_alpha_waterfall` (735d2de6),
  352 parts on the map. Texture positions run with time (uv - speed x t; a speed below 0 means "use the main one"). Water: two
  scrolling normal layers, opacity cut raggedly by noise at the start and end of the flow, a thicker rim, foam by `colour2.r`, clear and
  refracting otherwise. Waterfall: two streak textures, each averaged with a scrolled copy of itself, the second taking over down the
  fall. The sheets sway (`fvs`): perlinnoise moves the
  points along the normal and tangent (`084b2443`, `6908ccdd`, `dfb14632`, weights `colour2.g/.b`). Noise images are the game's own, from
  `textures/textures/graphics/graphics`: `83c6939e` (three channels, cell-shuffled for the ragged edges) and `17a0d013`, "perlinnoise".
  Testing aids: `TTPF_TIME=<s>` holds the water still, `TTPF_NO_SWAY=1`. The normals follow the game: the two layers are averaged, set to
  unit length, then scaled by `f6712b81`. The opacity says how much of the water is there;
  foam (squared, colour `d968ecd3`) and the fade near the camera do not pass through it. Thickness follows the viewing angle only by the share
  `4c844830`, at most `5775351a`. The surface colour `c8e8c282` of the waterfall downtown is not in the atlases and is taken as white.
  Approximations left: blurred refraction; what a sheet mirrors below the horizon is the ambient
  light from there, not the scene.
  Shaders were matched by where their constant
  loads start (vertex and mesh shaders start at `0xBFA0....`).
- **Particles** (`src/render/effects.cpp`, `src/shaders/particle.hlsl`; checkbox Particles): so far `ent_amb_fountain_shower` and `ent_amb_fountain_splash`
  (545 in the map); another effect is drawn once its name is in `kKnown` (and `kVersion` of the index raised), as long as it uses the behaviours below.
  - Where: archetypes and entities have extension `89ae90e2`, list `69dfc05e`: `d8950703` place, `52d24328` turn, `727cee59` name, `6bbceb55` the surface it comes from
    (drawable + 0xD0: triangles and the running share of their area), `6f8c8277` parameters. In `native_all.effects`.
  - What: `effects/vfxentityinfo` gives asset, rule and default parameters; `effects/ptfx/fxlists/ent_core_amb` the rule: effect -> events -> emitter + particle. A parameter (Count, LifeTime,
    psize ...) is an evolution 0..1: value = base + sum of (evolved - base) x weight. `LOD` follows the distance (effect + 0xAC, 0xB0); drawn to + 0xA8, fading from + 0xA4.
  - How: birth, movement, size (random between min and max, x the emitter's percent, + stretch x speed), orientation (mode 2 flat, 4 along its way, 10 the emitter's up, 11 facing with its way up) and the 2 x 2
    frames are read from `GpuParticleEmit`, `GpuParticleUpdate`, `PreRenderSprite`, `DrawBatch`. On the processor here (4300 particles: 0.6 ms). Flat ones are projected on what is under them.
  - Not the game's, or not settled: roughness 0.3 and 2 % reflection for drops (which constant of the rule is which is not known); light is ambient + sun without shadows; lamps as in `ptfx_CS_lightAtlas_Sprite`, but how much goes through a drop is a stand-in;
    wind and the pull of the emitter's matrix (MatrixWeight) are left out; the blurred refraction through drops is left out; the bending of images (UvDistortion) is approximate;
    drops do not collide (Collision), they end at ZCull or with their life; whether the turn of an effect is stored inverted could not be told from the five cases measured (under 2 cm apart).
  - Testing aids: `TTPF_TIME` holds them at one moment, `TTPF_NO_PARTICLES=1`.
- Decal relief: normals are added with opacity `9db47191` x the decal's alpha, also where the colour opacity is 0.
- Foliage: a pixel is dropped where the game's interleaved gradient noise exceeds alpha; edge-on tree cards fade by
  `99e1491e`, `115c0c4d`, `3d5582bc`. The grass edge constants were not identified. `ip_slod_imposter` cards are made at
  run time by the game: not drawn.
- Close-up detail: array `682239aa6044d0fa` (32 layers), chosen by the material map's green x 16 through a table in the
  material; strength x mask, without a clamp. Terrain fades it out by sat(1 - 0.2 (distance - 10)).
- Texture memory: ray tracing structures are taken off the texture budget (`atlas.cpp`).
- Testing aids: `TTPF_NO_RELIEF`, `TTPF_NO_DETAIL`; `--shots <file>` captures more cameras in the same run, one
  `<png>|x,y,z,yaw,pitch,boxes,rt[,decals[,detail]]` per line.

