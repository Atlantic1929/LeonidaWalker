<div align="center">

# LeonidaWalker

**Fly through the whole map of Grand Theft Auto VI, look at every model, browse every archive.**

![Windows](https://img.shields.io/badge/Windows-10%20%7C%2011-0078D6)
![C++17](https://img.shields.io/badge/C%2B%2B-17-00599C)
![Direct3D](https://img.shields.io/badge/Direct3D-12%20%2B%20DXR%201.1-5C2D91)
[![Licence: MIT](https://img.shields.io/badge/licence-MIT-green)](LICENSE)

[What it does](#what-it-does) · [Requirements](#requirements) · [Build](#build) · [Run](#run) · [Technical notes](docs/TECHNICAL.md)

<img src="docs/film/day.gif" alt="A whole day over downtown in eight seconds: dawn, moving light and shadows, sunset, street lamps at night" width="100%">

<sub>A day downtown in eight seconds</sub>

</div>

LeonidaWalker is a GTA 6 map viewer and model viewer for Windows: like CodeWalker, but for GTA VI. It reads the files of the game (Xbox Series build). The map streams in around you as you fly. It is written in C++
with Direct3D and [Dear ImGui](https://github.com/ocornut/imgui).

The name is a nod to [CodeWalker](https://github.com/dexyfex/CodeWalker), which showed how good such a tool can be. This is a separate project:
it is not connected to CodeWalker and uses none of its code.

> **Unofficial.** Not affiliated with, endorsed by or supported by Rockstar Games or Take-Two Interactive. This repository contains no game files,
> texture files, models or keys, and it does not run, unlock or modify the game. You need your own copy of the game. For learning and
> interoperability.

## Gallery

<table>
<tr>
<td width="50%"><img src="docs/film/city.gif" alt="Camera circling round the towers on the bay under big clouds"><br><sub>Round the towers on the bay</sub></td>
<td width="50%"><img src="docs/film/sky.gif" alt="Above a sea of clouds, the city in a gap between them"><br><sub>Above the game's volumetric clouds</sub></td>
</tr>
<tr>
<td><img src="docs/film/beach.gif" alt="Along the beach, seen from the sea, with hotels and clouds behind it"><br><sub>Along the beach</sub></td>
<td><img src="docs/film/sunset.gif" alt="The sun going down behind clouds over winding rivers"><br><sub>Sunset over the wetlands</sub></td>
</tr>
</table>

<img src="docs/img/harbour.jpg" alt="The harbour in the morning, seen from the air, with a cruise ship and the city behind it" width="100%">

<table>
<tr>
<td width="50%"><img src="docs/img/sunset.jpg" alt="City streets at sunset with long shadows"><br><sub>Sunset downtown, ray traced shadows</sub></td>
<td width="50%"><img src="docs/img/night.jpg" alt="The same streets at night under orange and white street lamps"><br><sub>The same place at night, lit by the map's own lamps</sub></td>
</tr>
<tr>
<td><img src="docs/img/golf.jpg" alt="Mini golf course with a giant alligator and waterfalls"><br><sub>Mini golf: rock, foliage, flowing water</sub></td>
<td><img src="docs/img/beach.jpg" alt="Beach with sunshades in front of hotels"><br><sub>The beach</sub></td>
</tr>
<tr>
<td><img src="docs/img/marina.jpg" alt="Boats on storage racks at a marina"><br><sub>Marina: vehicle paint and wear</sub></td>
<td><img src="docs/img/kitchen.jpg" alt="Modern kitchen inside an apartment"><br><sub>Inside an apartment</sub></td>
</tr>
</table>

### Clothes

<img src="docs/img/clothes.jpg" alt="The Clothes mode: pictures of jackets at the left, a character wearing one in the middle, its colours at the right" width="100%">

<table>
<tr>
<td width="50%"><img src="docs/img/outfits.jpg" alt="Three outfits side by side: hoodie and leggings, blazer, polo shirt with cap"><br><sub>Outfits the game puts together, or your own</sub></td>
<td width="50%"><img src="docs/img/cut.jpg" alt="Side of a head with lines shaved into short hair"><br><sub>Hair grown strand by strand, with patterns shaved into it</sub></td>
</tr>
<tr>
<td><img src="docs/img/hair.jpg" alt="Portrait with long dark hair and lighter highlights"><br><sub>Highlights, under the game's own light on hair</sub></td>
<td><img src="docs/img/watch.jpg" alt="Digital watch on a wrist"><br><sub>Watches, jewellery, glasses, hats</sub></td>
</tr>
</table>

### Vehicles

<img src="docs/img/vehicles.jpg" alt="The Vehicles mode: the list at the left, a fifties coupe with painted flames in the middle, looks, paint, dirt, lamps and parts at the right" width="100%">

<table>
<tr>
<td width="50%"><img src="docs/img/truck.jpg" alt="Old pickup with white stripes and a blower through the bonnet"><br><sub>Parts bolted on, lettering on the doors</sub></td>
<td width="50%"><img src="docs/img/racer.jpg" alt="Racing car in purple and green with sponsors' stickers"><br><sub>Liveries and stickers</sub></td>
</tr>
<tr>
<td><img src="docs/img/chopper.jpg" alt="Golden chopper with a long fork and a tall backrest"><br><sub>Motorbikes, down to the engine</sub></td>
<td><img src="docs/img/airboat.jpg" alt="Airboat in camouflage paint"><br><sub>Boats, aircraft, trucks, trailers and trains too</sub></td>
</tr>
</table>

<sub>Films and pictures of LeonidaWalker itself, not of the game. What they show is the property of its owners.</sub>

## What it does

- **World:** the whole map (about 2.5 million objects and 25 million instances), loaded nearest first, with levels of detail that fade into each other,
  grass, far-away plant pictures, water, power lines, sign texts and building interiors.
- **Light:** time of day, weather, volumetric clouds with their shadows and the light of the city on them, cirrus, rain with wet ground and puddles, haze and exposure from the game's own data, street and room lamps, the city's lights from miles away and mirrored in the water, windows that are lit and go dark by the game's own timetable, ray traced sun shadows (DXR 1.1).
- **Wind and water:** trees bend branch by branch, flags, tarpaulins and ropes swing, waves rise with the wind and break on the shore, rivers flow and carry foam and algae.
- **States of places:** the map starts as a new game does. The tab **Places** puts some 500 places into any state the game's scripts have for them: a tower standing or fallen, a shop open
  or with its shutters down, a building site at another stage.
- **Materials:** drawn by the rules of the game's materials: terrain and road blends, relief, ground raised by its height maps, depth in paving and brick (parallax), layered paint, decals, metal and gloss, light through grass, leaves and cloth, signs and road paint that shine back, vehicle paint and wear.
- **Model:** one model on its own, by name or by right-clicking it in the world. OBJ export.
- **Clothes:** the game's characters and everything there is to wear, in pictures beside them. Put it on, choose the colour from pictures, shave or dye the hair, and save a
  piece or the whole outfit as a GLB model with its textures and the game's skeleton.
- **Vehicles:** all 327 with every look the game has for them: paint, liveries, stickers, number plates, the name on a boat, lamps that light up, tinted glass, dirt, mud and wear, and the parts that can be bolted on. Saved as GLB.
- **Archives:** a tree of the game's archives with search, hex and decoded views, textures and 3D.
- **Textures:** `.ttpf` texture packs: preview, channels, mips, PNG export.

<img src="docs/img/window.jpg" alt="The program's window at dusk: the map in the middle, at the right the tab Places with a light show switched on" width="100%">

It is a viewer. It cannot edit or write game files. It shows the map, without traffic or people. Some effects are stand-ins; the
[technical notes](docs/TECHNICAL.md) say which.

## Download

Ready-made for Windows on the [releases page](https://github.com/Atlantic1929/LeonidaWalker/releases): unpack the zip into a folder you can write to and start
`LeonidaWalker.exe`. GitHub builds it from the source here
([log](https://github.com/Atlantic1929/LeonidaWalker/actions)). It is not signed, so Windows may warn before the first start. What it needs besides is listed next.

## Requirements

- Windows 10 or 11 (64-bit) and a Direct3D 12 graphics card (without one it draws with Direct3D 11, but no ray traced shadows). 8 GB of video memory is what it was made on (RTX 4070 Laptop, 32 GB of RAM); the program itself uses 3 to 4 GB of RAM. Ray traced
  shadows need DXR 1.1 and can be switched off.
- Your own copy of the game (build 1.0.2.1). The program asks once for its folder; nothing else has to be set up. Texture packs open without it.

What comes along in `data`: lists of names from [OpenVI](https://github.com/PhialsBasement/OpenVI), `plants.bin`, which says which pictures plants far away show, `hair.bin`, the colours and shaved patterns of the characters' hair, `weathermaps.bin`, which says where over the map the air is dirty or lit at night, and `places.bin`, which says where in the archives each
file lies (a hash of its name, place, size and type). The archives' own tables of contents are encrypted; this repository has nothing that decrypts, no keys
and no game files. After an update of the game the `.bin` files have to be made again: look for a newer release, or have OpenVI, set up as its README says, make the
tables with `python make_tables.py OPENVI_FOLDER GAME_FOLDER` (`tools`); the **Set up** window tells when that is needed. The few files that are encrypted themselves stay closed.

## Build

Visual Studio 2022 (desktop development with C++), CMake, and Rust (`cargo`) for the BCPack and BC6H decoders. Then:

```
build.bat
```

This makes `LeonidaWalker.exe`, which needs no further DLLs. Without `cargo` it is built without those two decoders.

## Run

- `LeonidaWalker.exe` opens texture packs: **Open file**, **Open folder**, or drop them on the window.
- **RPF9 archives**, **World**, **Model**, **Clothes** and **Vehicles** are in the top-right corner. At the first start a window asks for the folders and
  says what is missing; later it is under **RPF9 > Settings**.
- `LeonidaWorld.cmd` opens the world directly.

The first start of the whole map builds an index with its interiors and lamps (under a minute, some 6 GB on the disk). It is kept in
`~/.cache/openvi/world/`.

| World controls | |
|---|---|
| Drag | look around |
| W A S D / arrows, E or Space, Q | move, up, down |
| Shift / Ctrl, wheel | faster / slower, speed |
| Right click | what is this object (tab **Info**) |
| Tabs at the right | **Options**, **Places**, **Info** |
| H | back to the start |

If it stutters, switch off **RT shadows** and close other programs that use video memory.

## More

[docs/TECHNICAL.md](docs/TECHNICAL.md) has the file formats, material rules, what is still a stand-in, and the testing options;
[docs/CODE_MAP.md](docs/CODE_MAP.md) says where in the source what is.

## Reverse engineering

The game keeps numbers instead of names for most of what its materials and records hold. [Names of the numbers](docs/reverse-engineering/NAMES.md)
is my table of what they are: the name, where it could be found, and in a few words what each one does.

## Contributing

Found a bug, or something that does not look right? **Pull requests are welcome.** If you cannot fix it yourself,
[open an issue](https://github.com/Atlantic1929/LeonidaWalker/issues/new/choose). [CONTRIBUTING.md](CONTRIBUTING.md) says what helps, and what must stay out
(game files, keys).

## Thanks

Much of what reads the archives here (tables of contents, models, textures, PSO files and other formats) is a C++ port of
**[OpenVI](https://github.com/PhialsBasement/OpenVI)** by Phial, published with the author's kind permission. The world view and its materials
were built on top of it.

## Licence

[MIT](LICENSE). Included third-party code keeps its own licence: Dear ImGui (MIT, `third_party/imgui/LICENSE.txt`) and bcpack-rs (MIT or
Apache-2.0, with further notices in `third_party/bcpack-rs`). Parts derived from OpenVI and from AMD's addrlib: [NOTICES.md](NOTICES.md).

Grand Theft Auto and all related names are trademarks of their owners.
