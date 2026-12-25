# LeonidaWalker

A map, model and texture explorer for the PC files of Grand Theft Auto VI: fly through the whole map as it streams in, look at single models, and
browse archives and texture packs. Written in C++ with Direct3D and [Dear ImGui](https://github.com/ocornut/imgui).

The name is a nod to [CodeWalker](https://github.com/dexyfex/CodeWalker), which showed how good such a tool can be. This is a separate project:
it is not connected to CodeWalker and uses none of its code.

> **Unofficial.** Not affiliated with, endorsed by or supported by Rockstar Games or Take-Two Interactive. This repository contains no game files,
> textures, models or keys, and it does not run, unlock or modify the game. You need your own copy of the game. For learning and
> interoperability.

## What it does

- **World:** the whole map (about 1.7 million objects and 25 million instances), loaded nearest first, with levels of detail that fade into each other,
  grass, far-away plant pictures, water, power lines, sign texts and building interiors.
- **Light:** time of day, weather, haze and exposure from the game's own data, street and room lamps, ray traced sun shadows (DXR 1.1).
- **Materials:** drawn by the rules of the game's materials: terrain and road blends, layered paint, decals, metal and gloss, vehicle paint and wear, foliage.
- **Model:** one model on its own, by name or by right-clicking it in the world. OBJ export.
- **Archives:** a tree of the game's archives with search, hex and decoded views, textures and 3D.
- **Textures:** `.ttpf` texture packs: preview, channels, mips, PNG export.

It is a viewer. It cannot edit or write game files.

## Requirements

- Windows 10 or 11 (64-bit) and a Direct3D 11 graphics card. 8 GB of video memory is what it was made on (RTX 4070 Laptop, 32 GB of RAM). Ray traced
  shadows need DXR 1.1 and can be switched off.
- Your own copy of the game.
- For everything but texture packs: Python 3 and a checkout of [OpenVI](https://github.com/PhialsBasement/OpenVI), set up as its README says.
  It reads the archives; it is a separate project, not part of this repository. Without it the **TTPF textures** mode still works.

## Build

Visual Studio 2022 (desktop development with C++), CMake, and Rust (`cargo`) for the BCPack and BC6H decoders. Then:

```
build.bat
```

This makes `LeonidaWalker.exe`, which needs no further DLLs. Without `cargo` it is built without those two decoders.

## Run

- `LeonidaWalker.exe` opens texture packs: **Open file**, **Open folder**, or drop them on the window.
- **RPF9 archives (OpenVI)**, **World** and **Model** are in the top-right corner. Set the paths once in **RPF9 > Settings**.
- `LeonidaWorld.cmd` opens the world directly.

The first start of the whole map builds an index (about 7 minutes, some 6 GB of memory); interiors take another 5 to 6 minutes once. Both are kept in
`~/.cache/openvi/world/`.

| World controls | |
|---|---|
| Drag | look around |
| W A S D / arrows, E or Space, Q | move, up, down |
| Shift / Ctrl, wheel | faster / slower, speed |
| Right click | what is this object |
| H | back to the start |

If it stutters, switch off **RT shadows** and close other programs that use video memory.

## More

[docs/TECHNICAL.md](docs/TECHNICAL.md) has the file formats, material rules, what is still a stand-in, and the testing options. Some comments in the source are
in Turkish.

## Licence

[MIT](LICENSE). Included third-party code keeps its own licence: Dear ImGui (MIT, `third_party/imgui/LICENSE.txt`) and bcpack-rs (MIT or
Apache-2.0, with further notices in `third_party/bcpack-rs`).

Grand Theft Auto and all related names are trademarks of their owners.
