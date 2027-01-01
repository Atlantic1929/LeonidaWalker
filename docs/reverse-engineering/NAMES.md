# Reverse engineering: names of the numbers

The game's files and shaders do not hold the names of most fields, only a number made from each name: `joaat` of it in lower case
(Jenkins' one-at-a-time, as in GTA V). A name cannot be worked out from its number, only guessed and checked. This table gives the numbers
I have met so far a name that can be read, and says what each of them does.

- **game**: `joaat` of this name gives exactly this number, and the meaning fits what the shaders or the data do with it. Most likely the
  game's own name. (Found by trying some hundred million combinations of words. A few of those fit by chance: the ones that made no sense
  were left out, but a long name can still be such a chance.)
- **mine**: I read the meaning from the shaders or the data and made the name up, after the game's way of naming (small letters, no
  spaces, `_layer0`, `tex`, `uvset`). Do not take it for the real one.

236 names are the game's, 177 are made up. There are names only, nothing of the game's files. Found a real one? Open a pull request.
How the formats and materials work is in the [technical notes](../TECHNICAL.md).

## Pictures a material names

| Number | Name | | What it is |
|---|---|---|---|
| `c8e8c282` | `diffusetex` | game | The colour picture. On vehicles and some special materials it holds masks or a plain default instead |
| `1e77bf4c` | `bumptex` | game | Relief (normal map) |
| `c6f46e79` | `speculartex` | game | Red metalness, green roughness, blue height or shade |
| `0df47048` | `diffusetex2` | game | A second colour picture over the first (lettering, logos, overlays) |
| `739e3d0d` | `speculartex2` | game | Material map of cloth and glass: which material, how worn |
| `2c8d7182` | `tintpalettetex` | game | Palette: a column per colour, chosen by the vertex or the placement |
| `7485dafb` | `dirtdiffusetex` | game | Dirt; on banners and billboards the picture itself |
| `8e0d63ee` | `emissivetex` | game | What glows |
| `e5b043d3` | `emissiveanimatedtexture` | game | What a screen of bulbs shows, over the whole screen |
| `5737dcca` | `emissiveoverlaytexture` | mine | Another picture sliding over that screen |
| `cdab98a0` | `fontdiffusemap` | game | Letters as a distance field |
| `c19f6b45` | `signmasktexture` | mine | Mask of a sign whose text is drawn from a distance field |
| `3fb7964f` | `tinttexture` | game | Tint laid over the ground, on its own coordinates |
| `1a016c7e` | `tintbumptexture` | game | Relief that goes with the tint |
| `c075f9b6` | `lookuptexture` | game | Noise that roughens the edge between layers |
| `decba2cd` | `retroreflectiontexture` | game | Red: how much shines back to where the light comes from |
| `ffb38cd5` | `materialbtexture` | game | Far models: green wetness of grass, blue holds the palette back |
| `8eb4938d` | `materialbtexture2` | game | The same of the second layer |
| `d7c38241` | `bumptexture` | game | Far models: relief (on far ground a direction in the world) |
| `5462abc0` | `bumptexture2` | game | The same of the second layer |
| `9e3722e4` | `speculartexture` | game | Far models: green gloss, blue roughness at a glancing look |
| `c7f84d36` | `speculartexture2` | game | The same of the second layer |
| `27dbefe1` | `watersurfacedetailtexture` | game | Where plants, oil and dirt float on the water |
| `d3f807ca` | `bakedcolourtexture` | mine | The colour of a whole map tile, seen from above |
| `150ee289` | `refractionbumptexture` | game | Relief of running water |
| `ad2ab117` | `refractionbumptexture2` | mine | Its second layer |
| `ed5f5957` | `foamtexture` | mine | Foam of running water |
| `8fc59620` | `flowtexture` | game | Which way a river or canal runs, by map tile |
| `e0548ad3` | `watersurfacemaptexture` | game | How rough and how foamy it is there |
| `8adb8480` | `materialid` | game | Cloth: which fabric each thread belongs to |
| `0cd27763` | `vehicledetailbumparray` | mine | Relief and shade of the small pictures on vehicles, 64 layers; set by the engine |
| `7c0055b9` | `vehicledetailarray` | mine | Relief and shade of the small pictures on vehicles, 64 layers; set by the engine |

## Pictures of ground and two-layer materials

| Number | Name | | What it is |
|---|---|---|---|
| `ce7b968e` | `diffusetexture_layer0` | game | Colour of ground layer 0 |
| `d883aa9e` | `diffusetexture_layer1` | game | Colour of ground layer 1 |
| `32b9df09` | `diffusetexture_layer2` | game | Colour of ground layer 2 |
| `3d10f3b7` | `diffusetexture_layer3` | game | Colour of ground layer 3 |
| `27dbd2be` | `bumptexture_layer0` | game | Relief of ground layer 0 |
| `7e1f7f44` | `bumptexture_layer1` | game | Relief of ground layer 1 |
| `4c759bf1` | `bumptexture_layer2` | game | Relief of ground layer 2 |
| `de84c011` | `bumptexture_layer3` | game | Relief of ground layer 3 |
| `3022de38` | `speculartexture_layer0` | mine | Material map of ground layer 0; blue is the height the layers blend by |
| `42110214` | `speculartexture_layer1` | mine | Material map of ground layer 1; blue is the height the layers blend by |
| `0cd6179f` | `speculartexture_layer2` | mine | Material map of ground layer 2; blue is the height the layers blend by |
| `3ea37b39` | `speculartexture_layer3` | mine | Material map of ground layer 3; blue is the height the layers blend by |
| `346394ea` | `layer0diffusetex` | mine | Two-layer materials: colour of the first layer. Vehicles: place on the colour ramp, green: where dirt holds on a wheel |
| `7d4f12e2` | `layer1diffusetex` | mine | Colour of the second layer |
| `7d072b80` | `layer2diffusetex` | mine | Colour of the third, fourth layer |
| `694d88e2` | `layer3diffusetex` | mine | Colour of the third, fourth layer |
| `84c69350` | `layer0bumptex` | mine | Relief of layer 0 |
| `58b6e707` | `layer1bumptex` | mine | Relief of layer 1 |
| `2bb2ede8` | `layer0speculartex` | mine | Metalness, roughness, shade of layer 0. Vehicles use the second |
| `4d56d7fe` | `layer1speculartex` | mine | Metalness, roughness, shade of layer 1. Vehicles use the second |
| `3c4af3d4` | `layer0materialtex` | mine | Colour variation and height of layer 0 |
| `fa0446c7` | `layer1materialtex` | mine | Colour variation and height of layer 1 |
| `38ebcdb3` | `layerblendmasktex` | mine | Where the second layer covers the first |
| `d37026cb` | `weartex0` | mine | Vehicles: where paint is worn |
| `b9f4bdac` | `weartex1` | mine | Vehicles: where paint is worn |
| `7bace7bd` | `vehicledirttex` | mine | Vehicles: red light, green medium, blue heavy dirt and mud |
| `84d22f74` | `vehicledirtraintex` | mine | Vehicles: what rain drew into the dirt: red down the sides, green over the top, blue in spots |
| `f151c063` | `vehiclesmudgetex` | mine | Vehicles: hand prints and splashes |
| `cc155f4b` | `dirtnoisetex` | game | Vehicles: noise (the name may be a coincidence) |
| `2f4646cf` | `glasstintpalettetex` | mine | Lamp lenses and windows: the colours glass can have |
| `17d3b5c2` | `interiordiffusemap` | game | Room behind a window: its walls, floor and ceiling |
| `633aef4d` | `interiordiffusemaskmap` | game | The same room's light |
| `6994ef3f` | `interiorlayerdiffusemap` | game | Furniture, as a flat layer inside the room |
| `ed176ba9` | `surfacedetailtexture0` | game | Floating algae, oil, dirt: picture 0 |
| `dee5cf46` | `surfacedetailtexture1` | game | Floating algae, oil, dirt: picture 1 |
| `1f7b506c` | `surfacedetailtexture2` | game | Floating algae, oil, dirt: picture 2 |
| `4983edef` | `surfacedetailnormal0` | game | Its relief 0 |
| `5bcb1279` | `surfacedetailnormal1` | game | Its relief 1 |
| `6df1b6c6` | `surfacedetailnormal2` | game | Its relief 2 |

## Numbers of a material

| Number | Name | | What it is |
|---|---|---|---|
| `f6712b81` | `bumpiness` | game | Strength of the relief |
| `b5fe3acb` | `fresnel` | game | What is no metal mirrors 4 % x (1 + it) |
| `8f296ec1` | `glancingroughness` | mine | Roughness at a glancing look, x (1 + it) |
| `8b8582ac` | `translucency` | game | Light that comes through: leaves, cloth, nets, layers of ground |
| `e9437406` | `hardalphablend` | game | How hard the edge of a cut-out gets close up |
| `377ec8ce` | `alphascale` | game | Leaves: their alpha x it is how much they cover |
| `99e1491e` | `alphaoffset` | game | Leaves: shape of the edge of their alpha |
| `115c0c4d` | `alphapower` | game | Leaves: shape of the edge of their alpha |
| `3d5582bc` | `alphamin` | game | Leaves: shape of the edge of their alpha |
| `be729063` | `decalblendmode` | game | 2: a decal hides no light that shines through what is under it |
| `c6313e07` | `decaltranslucencyamount` | mine | Only decals have it: how much of that light they hide |
| `0bc0cd58` | `decaldiffuseopacity` | mine | Opacity of a decal's colour |
| `9db47191` | `decalbumpopacity` | mine | Opacity of its relief |
| `2be58df5` | `decalspecularopacity` | mine | How far its gloss hides the ground's |
| `724bed95` | `uvset` | game | Which texture coordinates are used |
| `f354f896` | `lookupuvset` | game | Which texture coordinates are used |
| `39e5683c` | `tinttextureuvset` | game | Which texture coordinates are used |
| `227a4928` | `tintbumptextureuvset` | game | Which texture coordinates are used |
| `4344d2cc` | `uv0scalebias` | game | Scale and offset of the coordinates |
| `9ecaaa1e` | `uv1scalebias` | game | Scale and offset of the coordinates |
| `eb2d8045` | `clamplookuptexture` | game | 1: the picture does not repeat |
| `9ede7c13` | `clamptinttexture` | game | 1: the picture does not repeat |
| `531d35e9` | `clamptintbumptexture` | game | 1: the picture does not repeat |
| `1caef69a` | `tintblendamount` | game | Tint: how much, how bright |
| `db26e4de` | `tintintensity` | game | Tint: how much, how bright |
| `896d1e47` | `verttintblendamount` | game | Tint by the colour of the corners |
| `81bc5bca` | `verttintintensity` | game | Tint by the colour of the corners |
| `b2eb6d95` | `tintbump` | game | The tint's relief: strength per layer, scale and offset |
| `a411dd0c` | `tintbumpuvscalebias` | game | The tint's relief: strength per layer, scale and offset |
| `381999f3` | `tintpaletteamount` | mine | How much of the palette shows |
| `73511514` | `tintpalettesecondamount` | mine | From white over the palette to a second colour |
| `b1b16aaf` | `tintpalettesecondcolour` | mine | From white over the palette to a second colour |
| `cbc6c5b3` | `blendsoftness` | game | How sharp one layer ends at the other |
| `ba3b95db` | `blendintensity` | game | Gain and shift of that blend |
| `29265d05` | `blendoffset` | game | Gain and shift of that blend |
| `59eb15c5` | `blendmaskchannels` | mine | Which channels of the mask count; turned round |
| `f208e5ee` | `blendmaskinvert` | mine | Which channels of the mask count; turned round |
| `1bceea11` | `heightblendmin` | game | Which heights take part in the blend |
| `aed6191d` | `heightblendmax` | game | Which heights take part in the blend |
| `8f8e1d68` | `ignorediffusetexturealpha` | game | 1: the picture's alpha does not count |
| `3f4b6d62` | `layer0uvset` | mine | Coordinates of the two layers and of their mask |
| `7346b832` | `layer1uvset` | mine | Coordinates of the two layers and of their mask |
| `f50070cc` | `layerblendmaskuvset` | mine | Coordinates of the two layers and of their mask |
| `7e2ad953` | `dirtintensity` | game | How much dirt |
| `3eecfe54` | `dirtfactor` | game | How much dirt |
| `3bb5eb4c` | `dirtdiffuseintensity` | game | How far dirt covers the colour |
| `458013dc` | `dirtblend` | game | How dirt is mixed in |
| `3ba282d1` | `usealphathresholddirt` | game | Dirt by a threshold of its alpha |
| `dc50e20b` | `dirtuvscale` | game | Where its picture lies |
| `90f20d1d` | `dirtuvbias` | game | Where its picture lies |
| `67b37bf1` | `dirtroughness` | game | Roughness dirt adds |
| `e10fe286` | `dirtmetalness` | mine | Metalness it takes away |
| `91c7f229` | `pxmdirtmask` | game | Dirt by height in surfaces with depth |
| `38757622` | `heightscale` | game | Depth in a flat surface: how deep, where the surface lies |
| `13ba4503` | `heightbias` | game | Depth in a flat surface: how deep, where the surface lies |
| `b2339a6c` | `layerheightscale` | mine | The same for the blend of ground layers |
| `03754af2` | `layerheightoffset` | mine | The same for the blend of ground layers |
| `4620a35d` | `usetessellation` | game | Ground that is really raised; into how many pieces it is cut |
| `73529a7c` | `tessellationmultiplier` | game | Ground that is really raised; into how many pieces it is cut |
| `26cc8f94` | `smoothstart_1` | game | Ground: detail of layer 1 |
| `18827300` | `smoothstart_2` | game | Ground: detail of layer 2 |
| `0750d09d` | `smoothstart_3` | game | Ground: detail of layer 3 |
| `f92d3456` | `smoothstart_4` | game | Ground: detail of layer 4 |
| `b5376a44` | `retroreflectionamount` | mine | Shining back: of a decal, of each layer |
| `186594e6` | `retroreflectionamount_layer0` | mine | Shining back: of a decal, of each layer |
| `bdb7f5a9` | `retroreflectionamount_layer1` | mine | Shining back: of a decal, of each layer |
| `02649ca6` | `retroreflectionprismatic` | mine | 1: prismatic sheet, 0: glass beads |

## Glow, screens, rooms behind windows

| Number | Name | | What it is |
|---|---|---|---|
| `5eebed48` | `emissivemultiplier` | game | Strength of the glow |
| `7ab0fd74` | `emissivecolormultiplier` | game | Its colour |
| `823d5749` | `emissivedaymultiplier` | mine | What is left of it by day |
| `5fcb8723` | `emissivepower` | mine | Exponent of the picture |
| `39fe9222` | `emissivefresnelexponent` | game | Glow by viewing angle |
| `b62a61fc` | `emissivetextureblendmode` | game | How the sliding picture is laid over |
| `ade5f713` | `emissiveoverlayscrollspeed` | mine | How fast it slides |
| `efcd993d` | `intensity` | game | Strength of a glow or a lamp |
| `3fdca6d4` | `diffusecolormultiplier` | game | Factor on the colour |
| `818a8599` | `interiorroomtilingx` | game | Rooms side by side, above each other |
| `a51fcccb` | `interiorroomtilingy` | game | Rooms side by side, above each other |
| `2881a0ff` | `interiorroomsize` | game | Size of a room, metres |
| `eb3be113` | `interiorlayerdepth` | game | How far in the furniture stands |

## Water, glass and lenses

| Number | Name | | What it is |
|---|---|---|---|
| `2054b735` | `transmission_scattering` | game | What water or glass scatters and swallows (colour, amount) |
| `1c250a16` | `transmission_absorption` | game | What water or glass scatters and swallows (colour, amount) |
| `368cc2a5` | `transmission_alphathreshold` | game | From which alpha on it counts |
| `be83217e` | `transmission_translucencyscale` | game | Light let through |
| `5775351a` | `transmission_viewmax` | mine | Thickness by viewing angle: at most, how much |
| `4c844830` | `transmission_viewshare` | mine | Thickness by viewing angle: at most, how much |
| `2c64469d` | `waterscattering` | mine | Open water |
| `701c8911` | `waterextinction` | mine | Open water |
| `b9470b30` | `ripplebumpiness` | game | Ripples: strength, size |
| `d3cd3e65` | `ripplescale` | game | Ripples: strength, size |
| `8b4556f3` | `layer1opacitythreshold` | game | Falls: from where layer 0 shows |
| `46e27cb4` | `layer2opacitythreshold` | game | Falls: from where layer 1 shows |
| `c392acf6` | `layer1opacitycontrast` | game | How hard its edge is |
| `dd4dd7a9` | `layer2opacitycontrast` | game | How hard its edge is |
| `9939b037` | `layer1intensity` | game | How strong it is |
| `eb0b70e3` | `layer2intensity` | game | How strong it is |
| `084f0c1b` | `layer1tiling` | game | How often it repeats |
| `7c109c0e` | `layer2tiling` | game | How often it repeats |
| `67ba80e5` | `layer1offset` | game | Where it starts |
| `7b737c76` | `layer2offset` | game | Where it starts |
| `6b39026b` | `layer1scrollspeed` | game | How fast it runs |
| `3bed30d8` | `layer2scrollspeed` | game | How fast it runs |
| `9ae6d0e8` | `layer1secondaryscrollspeed` | game | Sideways |
| `2585bbcf` | `layer2secondaryscrollspeed` | game | Sideways |
| `41232705` | `layermaskposition` | game | Where layer two takes over |
| `1933d8c0` | `layermaskgradient` | game | Where layer two takes over |
| `7b7c23c8` | `layermasktiling` | game | Where layer two takes over |
| `e1ef07ed` | `startfadeposition` | game | Fade at the top of a fall |
| `0a4a61ff` | `startfadegradient` | game | Fade at the top of a fall |
| `be4bfdd8` | `startfadecontrast` | game | Fade at the top of a fall |
| `610a8d92` | `endfadeposition` | game | Fade at its foot |
| `e8586284` | `endfadegradient` | game | Fade at its foot |
| `775b9030` | `endfadecontrast` | game | Fade at its foot |
| `9305e61c` | `edgefadestart` | game | Fade at its sides |
| `13cd5c98` | `edgefadegradient` | game | Fade at its sides |
| `74a9a014` | `edgefadecontrast` | game | Fade at its sides |
| `811c4a07` | `edgefadenoisestrength` | game | Noise in that fade |
| `8f94725a` | `edgefadenoisescrollspeed` | game | Noise in that fade |
| `6b8aad37` | `edgefadetiling` | game | Noise in that fade |
| `6e6b548f` | `waterfadestart` | game | Running water: where it thins out |
| `6ea01e5d` | `waterfadegradient` | game | Running water: where it thins out |
| `49c93352` | `waterfadestartrandom` | game | Running water: where it thins out |
| `47b9eaec` | `wateredgerange` | game | Running water: where it thins out |
| `3a7c52e8` | `waterscrollspeed` | game | How fast it, its relief and its foam run |
| `387f4098` | `normalscrollspeed` | game | How fast it, its relief and its foam run |
| `27c0730d` | `normalscrollspeed2` | game | How fast it, its relief and its foam run |
| `847dcfe1` | `foamscrollspeed` | game | How fast it, its relief and its foam run |
| `887274f3` | `normalmaptiling` | game | How often they repeat |
| `5d87dd32` | `normalmaptiling2` | game | How often they repeat |
| `a5ed2e0c` | `foammaptiling` | game | How often they repeat |
| `dcf86fa4` | `foamnoisemaptiling` | game | How often they repeat |
| `d968ecd3` | `foamcolor` | game | Foam |
| `bf72104a` | `foamdensity` | game | Foam |
| `b35ab437` | `scrollspeedmultiplier` | game | Factor on all speeds |
| `cff4e67e` | `surfacedetailtintmultiplier` | game | How much floating dirt takes the tint |
| `75d66c81` | `surfacedetailfadenear` | game | Where it fades |
| `f359fb2d` | `surfacedetailfadefar` | game | Where it fades |

## Wind, plants, cables

| Number | Name | | What it is |
|---|---|---|---|
| `bff2f478` | `windbendamount` | mine | Only parts that bend have it |
| `4c366411` | `leaffluttertimescale` | mine | How time runs by wind strength |
| `5df8ecde` | `cablediffuse` | game | Cables: two colours along them |
| `f46b1c9c` | `cablediffuse2` | game | Cables: two colours along them |
| `6b1c4332` | `radiusscale` | game | Cables: thickness, sway, how they fade far off, picture, glow |
| `42c685dd` | `windamount` | game | Cables: thickness, sway, how they fade far off, picture, glow |
| `25990c39` | `fadeexponent` | game | Cables: thickness, sway, how they fade far off, picture, glow |
| `7cbf8479` | `cableuvscale` | game | Cables: thickness, sway, how they fade far off, picture, glow |
| `81afcc17` | `cableemissive` | game | Cables: thickness, sway, how they fade far off, picture, glow |

## Files of the map

| Number | Name | | What it is |
|---|---|---|---|
| `e4df46d5` | `default` | game | Hanging cloth: the mask that says how free each point is, 0 where it is fixed |
| `e6e17f14` | `name` | game | Name of a record |
| `01166164` | `position` | game | Where something is, how it is turned |
| `77dd4010` | `rotation` | game | Where something is, how it is turned |
| `fe30e6f3` | `min` | game | Corners of a box |
| `606068c4` | `max` | game | Corners of a box |
| `10506455` | `interiorarchetype` | mine | A building's inside: rooms, objects, sets that can be switched |
| `cd20d7a8` | `rooms` | game | Its rooms |
| `45bcb930` | `entitysets` | mine | Sets of objects; those on from the start |
| `53df8649` | `defaultentitysets` | mine | Sets of objects; those on from the start |
| `ccab9307` | `entities` | game | The objects |
| `c8a7b90a` | `archetypename` | mine | Which kind of object |
| `bf74dfa7` | `loddist` | mine | How far off it is drawn; when its finer parts take over |
| `ca974bcd` | `childloddist` | mine | How far off it is drawn; when its finer parts take over |
| `75d16adf` | `parents` | game | Files it stands for in the distance |
| `2fbe6388` | `lod` | game | Level of detail |
| `9ca32637` | `scalexy` | mine | Size |
| `10fb7c42` | `scalez` | mine | Size |
| `27922c43` | `lights` | mine | Lamps of a model |
| `10579df2` | `instances` | game | Lamps of a model |
| `5bdc13e3` | `colour` | game | Red in the lowest byte |
| `e953fd29` | `color` | game | Red in the lowest byte |
| `34df9828` | `direction` | game | Which way a lamp shines |
| `8e6f0ba9` | `tangent` | game | Which way a lamp shines |
| `455c3938` | `innerconeangle` | mine | Its cone |
| `f8d9e344` | `outerconeangle` | mine | Its cone |
| `67d26872` | `flags` | game | Switches, a bit each |
| `89ae90e2` | `particleeffectextension` | mine | Smoke, steam, falling water fixed to an object |
| `69dfc05e` | `particleeffects` | mine | Smoke, steam, falling water fixed to an object |
| `b0199551` | `distantlights` | mine | Lamps of the far city |
| `4855cde5` | `sourceradius` | mine | Radius of the disc a lamp shines from, a half float |
| `0f2b5a97` | `sourceoffset` | mine | How far before its place that disc lies, metres |
| `ce7e06a1` | `sourcetexture` | mine | Picture on that disc, seen in mirrors |
| `3593c602` | `projectedtexture` | mine | Picture a lamp throws |
| `2dcc9acc` | `vehicleadverts` | mine | What a taxi shows on its roof, one advert or several |
| `bf99f5ba` | `advertpictures` | mine | Pictures of those adverts |
| `38e6c28a` | `coronasize` | mine | Size of the halo around a lamp |
| `88a2b1fb` | `coronaintensity` | mine | Strength of that halo, 0: none |
| `9639a173` | `coronazbias` | mine | How far the halo is pulled towards the camera, metres |

## Vehicles: records (packs/packs/base/data/vehicles/vehicle_metadata)

| Number | Name | | What it is |
|---|---|---|---|
| `e59aa857` | `vehicle` | mine | A vehicle: name, rims, steering, gears |
| `51019114` | `vehiclepreset` | mine | A look: list of parts |
| `0caef606` | `vehiclepart` | mine | A part for a slot: models and effects |
| `77f2b89e` | `vehiclecomponent` | mine | A model, the bone it hangs on, the bones it hides |
| `78814510` | `vehiclemodkit` | mine | All a vehicle can wear |
| `63368d27` | `partgroup` | mine | Rims, tyres, engines ... that many vehicles share |
| `6191ddc2` | `conditionalcomponents` | mine | A model that depends on another part |
| `f5e9d7df` | `effect_addparts` | mine | Brings other parts along |
| `165ed3cd` | `effect_hidebones` | mine | Hides bones of the body |
| `9a172293` | `effect_wheelsize` | mine | Radius, width and spacing of an axle |
| `cffa35bd` | `effect_wheelmount` | mine | How a wheel sits on its bone |
| `6225734f` | `materialregion` | mine | Gives material numbers a name ("main paint") |
| `501ff112` | `effect_regionfinish` | mine | Gives a region a finish |
| `b94308f5` | `finish` | mine | Colour, coat and surface for a region |
| `84f5099b` | `paintfinish` | mine | Colour, coat and surface for a region |
| `1f6c6730` | `paintgloss` | mine | Colour, coat and surface for a region |
| `c328e66e` | `trimfinish` | mine | Colour, coat and surface for a region |
| `f14244fd` | `vehiclematerialkit` | mine | The 256 materials of a vehicle |
| `f1379639` | `paintcolour` | mine | A colour of it, a plain one |
| `e50efcde` | `plaincolour` | mine | A colour of it, a plain one |
| `307f162c` | `shinerange` | mine | Gloss, clear coat, leather or plastic or metal |
| `2b84f07e` | `clearcoat` | mine | Gloss, clear coat, leather or plastic or metal |
| `9e4de959` | `surface` | mine | Gloss, clear coat, leather or plastic or metal |
| `cc518af0` | `wear` | mine | How it wears |
| `fe5d32e7` | `wearage` | mine | How it wears |
| `3539c333` | `wearmask` | mine | How it wears |
| `da592d57` | `effect_lights` | mine | The lamps a part brings |
| `865400aa` | `effect_lamps` | mine | The lamps a part brings |
| `ec982b65` | `effect_glasstint` | mine | Tint of the windows |
| `40f4fa58` | `glasstint` | mine | Tint of the windows |
| `86cdf3df` | `effect_sticker` | mine | A sticker on the body, its picture |
| `ed9cf5df` | `stickerart` | mine | A sticker on the body, its picture |
| `44cc9d8c` | `effect_livery` | mine | A paint job from a picture |
| `b07176ab` | `livery` | mine | A paint job from a picture |
| `d62c0436` | `liveryshort` | mine | A paint job from a picture |
| `27118382` | `effect_plate` | mine | Number plate, its text |
| `7e0936de` | `effect_platetext` | mine | Number plate, its text |
| `af8b78f0` | `plate` | mine | A kind of plate; its letters; which characters are drawn by lot |
| `47cb0e95` | `platestyle` | mine | A kind of plate; its letters; which characters are drawn by lot |
| `085e175b` | `platepattern` | mine | A kind of plate; its letters; which characters are drawn by lot |
| `52cb3c20` | `effect_dirt` | mine | How dirty a look is |
| `41f487cd` | `effect_tyretextures` | mine | Swaps the pictures of a tyre |
| `08b2439a` | `effect_wearstate` | mine | How worn a group of materials is: one of six states |
| `6c7b873d` | `effect_signtext` | mine | Writes a name or a number on a board of the body |
| `476dd145` | `effect_signcolour` | mine | Another colour for that writing |
| `51aab7c1` | `effect_requires` | mine | Names a slot; seen on parts that take something away. What for is not known |

## Vehicles: fields

| Number | Name | | What it is |
|---|---|---|---|
| `37a6f9ef` | `slot` | game | Where a part goes |
| `8605bf0e` | `asset` | game | Its model |
| `7e5d1612` | `components` | mine | What it is made of, what it does |
| `61e1e572` | `effects` | mine | What it is made of, what it does |
| `e89b8540` | `parts` | mine | Parts of a look |
| `fb1f80ff` | `vehiclename` | mine | Whose look it is |
| `bf340aab` | `mods` | game | A list of parts |
| `079baba7` | `bonename` | mine | The bone |
| `ca2065a9` | `group` | game | Which region or finish is meant |
| `c8d27281` | `albedo` | game | The link sets the colour |
| `a1f60489` | `specular` | game | Colour record of a finish |
| `7a84e7bf` | `material` | game | Surface record of a finish |
| `1470edc0` | `priority` | game | The higher one wins |
| `b13f2c2f` | `preset` | game | A sticker: collection of places, place, picture |
| `2f19c989` | `layoutname` | mine | A sticker: collection of places, place, picture |
| `22c10b34` | `sticker` | game | A sticker: collection of places, place, picture |
| `3950a760` | `stickertexture` | mine | Its pictures |
| `aa79df8a` | `stickerglosstexture` | mine | Its pictures |
| `3acbce85` | `string` | game | Text: of a plate, a slot's name |
| `933301be` | `frontrimradius` | mine | Metres |
| `76706238` | `rearrimradius` | mine | Metres |
| `96beeca0` | `width` | game | Measures of a wheel |
| `50a76e0e` | `tyreradius` | mine | Measures of a wheel |
| `3d37e0df` | `rimradiusshare` | mine | Measures of a wheel |
| `161b797e` | `trackoffset` | mine | Measures of a wheel |
| `98b8dbe2` | `textureuvscale` | mine | How often small pictures (dirt, grain) repeat on this vehicle: 1 on a motorbike, 1.8 on a car, 2.5 on an airboat |
| `5d97c6ec` | `platetexture` | mine | Plate and letters: picture, relief |
| `aa94cf1f` | `platebumptexture` | mine | Plate and letters: picture, relief |
| `3c152d7a` | `textbox` | mine | Where the text stands, how many characters |
| `4a624f27` | `textcells` | mine | Where the text stands, how many characters |
| `65c55be6` | `textcolour` | mine | Colours of the letters and their rim |
| `8e393a79` | `textoutlinecolour` | mine | Colours of the letters and their rim |
| `5d003e62` | `dirtmin` | mine | Dirt, 0 to 1 |
| `ef2f8d62` | `dirtmax` | mine | Dirt, 0 to 1 |
| `2a36a56f` | `dirtrainmin` | mine | Streaks of rain |
| `ca2a6e6c` | `dirtrainmax` | mine | Streaks of rain |
| `7cb13123` | `dirtwetnessmin` | mine | How wet it is |
| `970ccaa2` | `dirtwetnessmax` | mine | How wet it is |
| `cca0c3ac` | `dirtwetheightmin` | mine | How high up it is wet (sea planes) |
| `e4d5f535` | `dirtwetheightmax` | mine | How high up it is wet (sea planes) |
| `25aeac08` | `mudmin` | mine | Mud |
| `c43ee072` | `mudmax` | mine | Mud |
| `5f89e0d0` | `wearstate` | mine | One of six, from hardly to badly worn |
| `f3b8348a` | `tyretextures` | mine | The pictures of a tyre |
| `fa5a80cc` | `tyreramptexture` | mine | Colour and material, gloss, relief |
| `73702d04` | `tyreglosstexture` | mine | Colour and material, gloss, relief |
| `ad349a5b` | `tyrebumptexture` | mine | Colour and material, gloss, relief |
| `892f1b11` | `slot_tyretread` | mine | Slots for the pictures of tyres |
| `17937b6a` | `slot_tyrewall` | mine | Slots for the pictures of tyres |
| `fb87b9b9` | `slot_tyretreadrear` | mine | Slots for the pictures of tyres |
| `e8cb93ed` | `slot_tyrewallrear` | mine | Slots for the pictures of tyres |
| `7f3b51ab` | `signtext` | mine | The writing; what stands before and behind a number drawn by lot |
| `964a087f` | `signprefix` | mine | The writing; what stands before and behind a number drawn by lot |
| `100c1a48` | `signsuffix` | mine | The writing; what stands before and behind a number drawn by lot |
| `8a820c77` | `signdigits` | mine | How many digits are drawn by lot |
| `21461ec6` | `signfont` | mine | Font of the writing |
| `7e4aa646` | `signsize` | mine | Size; distance from the top edge |
| `b367e962` | `signtop` | mine | Size; distance from the top edge |
| `f432a338` | `signboard` | mine | Which board: in the record, in the material |
| `edaa0f86` | `signboardindex` | mine | Which board: in the record, in the material |
| `fd6a4671` | `signcolour` | mine | Red in the lowest byte |
| `4796e03f` | `hidesbones` | mine | Set on records that hide |

## Clothes

| Number | Name | | What it is |
|---|---|---|---|
| `568fd269` | `tintmaskopacity` | game | A print on cloth |
| `5bb20a63` | `tintmaskscale` | game | A print on cloth |
| `b3643800` | `tintmaskoffset` | mine | A print on cloth |
| `3c72fd1c` | `tintmaskrotation` | game | A print on cloth |
| `d2b598e5` | `tintmaskmap` | game | Its picture, its colours |
| `587b7f6d` | `tintmasktint` | game | Its picture, its colours |
| `c380e141` | `tilematerialmap` | game | The weave: picture, size, place, turn, yarn |
| `01ae45d3` | `tilescale` | game | The weave: picture, size, place, turn, yarn |
| `9dfe6abf` | `tileoffset` | game | The weave: picture, size, place, turn, yarn |
| `8bbce09b` | `tilerotation` | game | The weave: picture, size, place, turn, yarn |
| `f574261b` | `tiletint` | game | The weave: picture, size, place, turn, yarn |
| `5fbd8e4d` | `rims` | game | Vehicles: slots |
| `85be39be` | `tyres` | game | Vehicles: slots |
| `7505ef42` | `masks` | game | Names of slots and categories |
| `7c50ad43` | `brows` | game | Names of slots and categories |
| `ea24b45e` | `eyes` | game | Names of slots and categories |
| `a478703e` | `lights` | game | Names of slots and categories |
| `34596ce1` | `basetops` | game | Names of slots and categories |
| `4e347dc1` | `basebottoms` | game | Names of slots and categories |
| `e06d30ce` | `coats` | game | Names of slots and categories |
| `d49a5421` | `shades` | game | Names of slots and categories |
| `aa762282` | `specs` | game | Names of slots and categories |

## Shaders

| Number | Name | | What it is |
|---|---|---|---|
| `4aa38282` | `standard_vehicle_2lyr` | game | Vehicle body |
| `03b27476` | `standard_vehicle_2lyr_reflector` | game | Reflectors |
| `c5cdbdd2` | `standard_vehicle_2lyr_wheel_inst` | game | Rims |
| `99ad6fc9` | `standard_vehicle_2lyr_tyre_inst` | game | Tyres |
| `469ebe36` | `standard_vehicle_2lyr_decal` | game | Lettering on the body |
| `4d2b05e7` | `standard_vehicle_2lyr_cutout` | game | Grilles |
| `0b11a70e` | `standard_vehicle_2lyr_licenseplate` | game | Number plates |
| `476ac73a` | `standard_vehicle_2lyr_lod` | game | Far body |
| `389206d1` | `standard_vehicle_alpha` | game | Lamp lenses |
| `fa9cc069` | `standard_vehicle_glass` | game | Windows |
| `412da645` | `standard_vehicle` | game | Pictures that are no paint |
| `4dc0ac6a` | `standard_vehicle_2lyr_alpha` | game | Clear plastic |
| `f3ad0561` | `standard_vehicle_2lyr_emissive_brakedisc_inst` | game | Brake discs |
| `bd71bdbf` | `windshield_wipermask` | game | Where the wipers swept (mask only) |
| `fc34f08b` | `vehicle_water_stencil` | game | Where no water may be in a boat (mask only) |
| `27a48605` | `water_bucket` | game | Water in basins and fountains |
| `7f3a6aa9` | `water_micro_geom` | game | Small waters |
| `6a36eb0a` | `terrain_decal` | game | Ground laid over ground |
| `a36cf645` | `terrain_decal_ground` | game | Ground laid over ground |
| `5e1dcc16` | `structure_lod_wetness` | game | Far buildings |
| `d76ad078` | `terrain_lod_grass_wetness` | game | Far ground |
| `31873a26` | `terrain_lod_2lyr_grass_wetness` | game | Far ground |
| `b77d4c90` | `standard_interior` | game | Windows with a room behind |
| `281e9287` | `standard_2lyr_interior` | game | Windows with a room behind |
| `416806db` | `standard_emissive_animated` | game | Screens of bulbs |
| `01605013` | `cable` | game | Wires |
| `d5ed50f4` | `ped_standard_muv` | game | Cloth of beds |
