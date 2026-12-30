# What the materials say and the viewer does not read

Counted on 2026-12-29 over 250,156 of the map's 250,953 models: 3,716,275 parts, 263 shaders. For each part every setting and texture of its
material was listed, and which of them `src/materials` looks up. The other 797 models are plant pictures the counting tool could not open.
"Not read" means the program never asks for it. It does not say how much one would see: that needs the game's shader, and a comparison.
Names were found by hashing words; they fit the game's naming, but only what is marked "seen in the shader" has been checked there.

| | Setting or texture | Parts where it is set | What it does | State |
|---|---|---|---|---|
| 1 | `tintbumptexture`, `tintbump`, uv set `227a4928`, scale `a411dd0c` | 2,203,000 | relief that goes with the ground's tint picture, strength for each of the four layers | done 2026-12-29 as in the shader (PS 7818); see below for what was left out |
| 2 | `translucency` | 682,000 | light that comes through (grass layers) | done 2026-12-29, see "Light that comes through" below; plants keep their stand-in |
| 3 | `usetessellation`, `tessellationmultiplier` | 2,081,000 | ground raised by its height map | done 2026-12-30, see "Raised ground" below |
| 4 | `heightscale`, `heightbias`, `parallaxscalebias` | 258,600, and about 200,000 with two or four layers | parallax: depth in bricks, paving, road patches | done 2026-12-30, see "Depth in flat surfaces" below |
| 5 | `dirtroughness` | 160,100 | how rough dirt is | done 2026-12-30, see "Dirt and gloss" below |
| 6 | `decalblendmode` | 101,700 | what a decal does to light that shines under it | done 2026-12-30, see "What a decal covers" below |
| 7 | `hardalphablend` | 69,900 | how hard the edges of fences, nets, tarpaulins get close up | done 2026-12-30, see "Edges of what is cut out" below |
| 8 | `bumptexture`, `speculartexture`, `materialbtexture` of `terrain_lod_*`, `structure_lod_*` | 74,400 | relief and gloss of far ground and buildings | done 2026-12-30, see "Far ground and buildings" below |
| 9 | `usepaintedwetness`, `puddleheightbias` | 132,000 / 54,100 | puddles painted on the vertices; only when it rains | known gap |
| 10 | `roughnessmap` of cables | 22,400 | gloss of power lines | small on screen |
| 11 | `anisotex` | 4,500 | brushed metal | not looked at |
| 12 | `retroreflectiontexture` | 2,600 | traffic signs and barriers that shine back; many copies of few models | not looked at |
| 13 | `iridescencetex`, `clearcoattex`, `clothsheen*` | under 1,500 each | rare materials | later |

Large settings without a name yet: `8f296ec1` (nearly every part), `30f8392c`, `083360ef` (ground). The pairs `d1dd1f3c`/`8dbb3797`,
`b4830056`/`c5101d8d`, `04d6b5c8`/`9a4a3781`, `965eadd9`/`00615c64` (ground, one pair a layer) belong to the close-up detail.

Not gaps: decals that are not drawn because their opacity or texture is empty, and water settings replaced by our own water (see TECHNICAL.md).

## By shader: what has no rule of its own

Counted on 2026-12-30: the map's models (263 shaders; "placed" counts every copy) and 79,284 other models (rooms, vehicles, weapons, loose props;
48 more shaders). Not counted: characters and clothes, 3D grass, particles. "No rule" means the part is drawn by the general way for one, two or
more textures, and the shader's own part is missing. Most of these shaders have not been read yet, so what they do is taken from their names.

| Shaders | On the map: parts / placed | Elsewhere: parts | What is missing |
|---|---|---|---|
| `trees_*`, `trunk*` | 3,639 / 25.7 million | 174 | light on and through leaves done 2026-12-30, see "Leaves"; open: the wind, the trunks' own shader |
| `standard_*retroreflection*`, `standard_2lyr_roadsign` | 25,200 / 209,000 | 76 | shining back at lamps (2,594 parts have the picture for it) |
| `water_micro_geom` | 16,833 / 18,000 | - | 12 pictures not read (flow, foam, detail); drawn as our own water |
| `*secmo*` | 8,018 / 30,600 | 3,078 | hanging things that swing; they stand still |
| `standard_*decal_hbb*` with `heighttexture` | 15,083 parts | 1,300 | blending by height with what lies under them |
| `standard_vehicle*` other than the three props' | 118 / 8,350 | 108,500 | paint, lamps, glass, tyres, number plates, far models |
| `standard_*fabric*` | 1,167 / 14,600 | 3,818 | the sheen of cloth |
| `standard_*anisotropy*` | 4,501 / 7,300 | 2,404 | brushed metal |
| `standard_glass_breakable*` | 341 / 7,000 | 193 | own settings; drawn as plain glass |
| `standard_*interior` | 52,474 / 55,100 | 40 | drawn by the game's rule, but picture `9c362b2c` (6,268 parts) is not read |
| `standard_blur_transmission` | 50 / 2,700 | 34 | glass that blurs |
| `weapon*` | 22 / 2,400 | 2,700 | all of it |
| `*iridescence*`, `*diffraction*`, `*clearcoat*` | 440 / 1,200 | 413 | colours that change with the view, lacquer |
| `standard_*terrain_decal*` with two layers | 451 / 455 | - | opacity and blend of their own, not read |
| `*fur*`, `*alpha_liquid*`, `*emissive_lightmap*`, `standard_haze`, `*looking_glass*`, `*distortion*`, `standard_wrinkle` | 281 / 975 | 372 | all of it |

Sharing the general way does not prove that a variant is drawn right: the two-layer decals did, and were wrong until 2026-12-30.

## Light that comes through (`translucency`)

680,000 parts of the ground (0.5 in layers of grass, 0 in the others) and about 1,000 parts of cloth, nets, tarpaulins and awnings (0.03 to 1).
- PS 7818 blends the four values by the layers' weights, writes the sum to the G-buffer and marks the pixel as material 5 (translucency) or
  27 (the same with glints). The light is that of `PS_MIRROR_` / `PS_STUDIOSHOT_PBR_MATERIAL_TRANSLUCENCY`. With t = value x (1 - metalness):
  the light on the front is multiplied by 1 - 0.6 sat(2t), so grass keeps 0.4 of it; the light behind gives
  E (E^2 + 3) / 4 with E = 2^((0.0914 sat(2t)^2 - 0.0962) / 0.2t), times a Henyey-Greenstein lobe (+ 2) that gathers around the sun when t > 0.5
  (`Through` in `src/shaders/world/layers.hlsl`).
- Far ground (`terrain_lod_*grass_wetness`) has no such setting. The green of its `materialbtexture` is up to 0.48 where grass grows and 0
  elsewhere, and is taken for it; seen in the shader since, see "Far ground and buildings".
- Our own: the ground is lit from behind only where its shape faces the sun (the game's shadow maps do that; we may run without shadows). The
  shadow ray of cloth lit from behind starts 0.3 m further, or it would hit the cloth itself (alpha 2 in the picture of direct light).
- Taken, not seen: the sun's light in front and behind comes from a table (N.L, 1) in the game, here sat(N.L) and sat(-N.L).
- Left out: lamps behind the ground's thin layers, close-up detail that changes the value (a scene setting),
  the rounding to 15 steps of material 27, and whatever the light from all around does with it.
- `PS_ResolveDeferred_*` holds a second version with other constants; it belongs to water foam.

## Leaves (`trees_*`, `grass_batch*`)

Seen in `PS_PropFoliageDeferred_*` (trees), `PS_DeferredTexturedStd*` (grass, bushes) and `PS_Octa` (plants far away). They write a G-buffer of two pictures: colour and
gloss; normal and 1 - red of the material map. `CS_2GBufFixupAndClearTemp` turns that into the usual one: where 1 - red is above 0 the pixel becomes
material 5, translucency, with that value, otherwise the standard material. So:
- Red of a plant's material map is not metalness. 1 - red is how much light comes through, green the roughness. Until now it was read as metal, which made leaves dark and bluish.
- The light is that of "Light that comes through" above, lamps included (`PS_MIRROR_PBR_MATERIAL_TRANSLUCENCY` has no factor of its own for them); cloth and nets now get it too.
- Seen from its back, a leaf turns only the part of the normal that comes from the model, not the part along the tangents. Its front is counter-clockwise.
- Far plants: the third picture's blue is gloss, its alpha what comes through; from 100 m to 1100 m 0.7 is added to that (`imposter.trees.gbuffTranslucencyOffset`).
- Shadows (`CS_RTShadowTrace32HQ`): where light comes through and the sun is behind the surface, the ray starts 0.1 m through it, against its normal (0.03 m for one
  kind of surface, not told apart here: probably people). Cloth and nets too. Far plants cast shadows, see "Imposters" in TECHNICAL.md.
- Left out: roughness from fine normal detail, lower reflectance of near-black colours, wind.

## Raised ground (`usetessellation`)

About 2.08 million parts (shaders 61e09df7, 0ad54cb9, 61fad45c, 40497278, 388f8fb6, f8e1f225, a89da961) are cut finer near the camera and moved along
their normal by the four layers' height maps (blue of the material maps). `src/shaders/raised.hlsl`, from variant 8373 of `MST_DS_TerrainTransform`:
- Height of a point = sum over the layers of 0.8 x `a7f79e8f` x amount x (height - 1 + `552311cb`), where amount = own + (1 - sum of own) x painted weight and
  own = blended weight x `f24b51f2`. Red of the second vertex colour holds the ground where it is painted; standing water flattens it.
  Mostly 0.1 to 0.3 m on land, up to 0.54 m on the sea floor.
- Pieces an edge = edge / distance x picture height / (tan x 0.7) x `tessellationmultiplier` / 24, from 1 to 15; both fade out from 25 m to 65 m. These
  are the values of the game's quality step 2 (0 to 3).
- Our own: triangles beside the picture are not drawn (`raisedcut`). The ray tracer knows only the flat ground, so the relief casts no ray traced shadow of its
  own, and the rays of points below the flat ground start above it (alpha 4 + metres in the picture of direct light).
- Taken, not seen: that the value the factor divides by is the tangent of half the view angle.
- Left out: the other kind of variant (8331, 8344, 8490), which presses footprints and tyre tracks into the ground from a map around the
  camera (empty in a still world); the factors for ground under water and for small areas.
- Seen: where two rocks or two parts with different heights meet, a gap that was there before can get wider (-5157,5209 and 787,2421). Neighbouring parts
  carry their own heights in the files; how the game hides such gaps, if it does, was not found.
- Cost, second screen at 2560 x 1571: 13.1 to 15.0 ms on a rubbish heap, 14.9 to 18.5 ms on a cliff that fills the picture. `TTPF_RAISE=0` turns it off.

## Depth in flat surfaces (`heightscale`, "pxm")

`src/shaders/world/deep.hlsl`: the look is followed into the blue of the material map until it meets the height there, and the layer's pictures are read at that place.
- One texture (PS 7614): `heightscale` deep (mostly 0.01 to 0.03 of a tile), the surface at `heightbias` in it. Full up to 3 m, gone at 18 m, and gone when looked at head-on.
  texcoord2.x holds it back, 1 - texcoord2.y (at least 0.1) limits how slanted the look may get. 1 to 15 steps.
- Two layers (PS 5185): each layer with its own depth (`03b9e07f`, `0377c339`), place (`9c6679da`, `ffdd3584`) and uv direction; blue of the second vertex colour holds it back. The mask
  between them moves with them.
- Four layers of ground (PS 7857: b21f1ba5, 27e5c49d, 4a579bbf, 5a71e7e1): only the layer there is most of, 0.02 x its weight x `a7f79e8f`, moves all four. Red of the third
  vertex colour holds it back.
- Our own: the game starts each march at a changing point and evens that out over its pictures. We have no such evening out, so the march starts at the top and takes
  three steps for each of the game's; with the game's count, thin bars of grilles broke into dots.
  What is cut out (grilles, nets) gets the mean of eight marches of the game's own count, each with steps of another length, and `hardalphablend` is applied to each before the mean: one
  march left their edges frayed by the unevenness of the heights. How much the game varies the length is a constant of the frame we do not have; one step is taken.
- Taken, not seen: that the two values of the one-texture kind are texcoord2 (it fits by its numbers).
- Left out: the few hundred parts with three or four layers of paint; the puddle factor of the four-layer kind.

## Dirt and gloss (`dirtroughness`)

The same in the shader of one texture (PS 3928) and of two layers (PS 5185). With k = alpha of the dirt x how much the vertices want x the material's strength:
- roughness + `dirtroughness` x k (from -1, polished, to 1, dull), after what a glancing look takes off it; metalness - `e10fe286` x k. That one is 0 in most materials: dirt leaves
  metal a metal. (Before, all metal went where there was dirt: a guess, and wrong.) The colour takes k x `3bb5eb4c`.
- Two layers: `91c7f229` / `b4b0b563` (12,000 parts) let dirt lie only in the hollows (below 0) or on what stands out. The game adds close-up detail to the height it asks; we do not.
- Left out: `67713786` (1 - it x k goes into a value of the G-buffer that was not traced; 5,500 parts), `134d2c5c` (11,000 parts: a table of three colours gives the dirt its colour by its
  brightness), the other way to count k (`3ba282d1`) for one texture (233 parts), a byte of the instance in place of the strength.

## What a decal covers (`decalblendmode`)

Read in PS 9363 (`terrain_decal_ground`); 3610 and 7614 hold the same test. A decal is blended into each picture of the G-buffer with a strength of its own, k = its alpha:
- colour `0bc0cd58` x k^`6a8062b8`, relief `9db47191` x k^`3c43863f`, roughness `2be58df5` x k^`935cb470`, and `39172858` x k^`61144fe0` for a fourth picture. We use the first two.
- The sixth picture holds what only some materials have: light of their own (packed, PS 9294), the direction of brushed metal, colours of cloth. A decal wipes it out with
  `c6313e07` x k. `decalblendmode` 2 sets that to 0, so a lamp under dirt shines on. 0 and 1 are the same here. Nothing else reads the mode in these shaders, and the material's record
  does not change with it (120 models).
- So it only counts where a decal lies on something that shines. In 15,828 models of 271,969, picked at random: 3 of 9,005 decals that leave the light, 25 of 29,877 that wipe it out.
  Built all the same. `PartMaker::Covers` puts how much of the light stays into `dirtHow.w`; a surface that shines writes 1 + the share of its own light into the
  picture's alpha, `PictureSoFar` copies the picture before the decals, and the decal gives back what the blend takes. Checked: 2,253 decals of 140 models carry the file's value, none another.
  Where a decal does wipe light out, ours goes down with the colour opacity; the game's packed light goes faster. `TTPF_DECAL_LIGHT`: 0 off, 2 every decal leaves the light.
- Decals have a gloss of their own since 2026-12-30, see the next section.
- Open, 2: light that comes through the ground is kept in the alpha of the third picture, the kind of material in that of the first. The alpha a decal gives there is its strength, so the
  ground's own value most likely stays (inferred, the blend states are not in the shaders). A decal on grass would then get 0.4 of the sun from the front like the grass; ours gets all of it.

## Gloss of the ground and of decals

Done together 2026-12-30: with only one of them, stains and road paint would stand out against the ground.

- Ground (pixel shaders 7857, 7819): each of the four layers has its roughness in the green of its material map, x (1 + `8f296ec1` x (1 - n.v)^5), one value per layer (`glance` in
  `src/shaders/world/inputs.hlsl`), mixed by the weights of the layers. It mirrors 4 % and has no metal.
- Decals (3610, 9363): metalness and roughness from `c6f46e79` as on solids. The game blends them, and the reflectance, with a strength of their own, `2be58df5`, beside that of the colour, `0bc0cd58`.
- So that a decal can mix the same way, everything solid writes what it mirrors into a picture of its own (`PO.s`: reflectance as a square root, roughness; 0: no gloss known). A decal reads it
  (`beneath`, t54), mixes reflectance and roughness by its gloss' own strength, and gives what the mix mirrors less what the colour's blend leaves of what the ground mirrored. (Before: a mean
  roughness of 0.87 for all ground.) Decals read what is solid, not the decals under them: where several with gloss lie over each other, each is mixed with the ground alone.
- Check: 12,550 decals of 731 models read like the file, 0 different, 2,318 not comparable (several parts with the same number of corners). On the screen: painting the decals by what they read.
  That showed that their maps had been dropped on the way into the scene (`src/world/models.cpp`), so for one commit (75e4418) only the ground had gloss.
- What they mirror is the open sky, under a roof too, as with everything glossy here but puddles.
- Left out: the powers of the blend (`935cb470`, `6a8062b8`: 1 nearly everywhere), `tintroughnessbias`, relief finer than a pixel, the third strength (`39172858`, occlusion);
  decals without a material map hide the ground's gloss as far as their colour does.

## Edges of what is cut out (`hardalphablend`)

Not of decals, as was thought: they do not have the setting. It belongs to parts of draw class 3 (fences, nets, tarpaulins, grilles, plants).

- The game (`PS_DeferredTextured_AlphaClip`, read in PS 3931, 3380, 3992, 6505) drops a pixel where its noise is above the alpha, and frames average out. Close up, where the texture is magnified,
  the alpha is first made steeper: up = h x saturate(1 - level of detail), w = max(1 - up, 1e-4), alpha -> lerp(alpha, saturate((alpha - (0.5 - w)) / 2w), up). h is `hardalphablend`: 1 a hard edge, 0 the alpha
  as it is. Shaders without the setting (PS 4560) do not make it steeper.
- h was 1 for everything here, and only ten shaders took this path; the rest of the class was cut at an alpha of 0.3. Now all of it does (`one[13]` = 0.5 in `models.cpp`), but plants keep their own rule.
- Of 3,400 parts of the class: 1 in 73 %, 0 in 24 %, between in 3 %.
- Check: 1,992 parts of 900 models read like the file, 0 different.
- Two layers (PS 3341, 3409, 4663, 4722; about 2 % of the class): the alpha is lerp(layer 0, layer 1, weight of layer 1), then the same rule, but as hard far away as close up (no level of detail in it).
  `d6de9e14` = 0: the weight of layer 1 is multiplied by its texture's alpha. 1: it is not, and layer 0's alpha counts for both, unless `d2e79dda` is set (then layer 1 keeps its own).
  The same multiplication is in the solid shaders and for each step of three and four layers (PS 5293, 5355). Before, `d2e79dda` was taken for its switch and the weight only fell to 0 where the alpha was 0.
  Against the files: no difference in the two-layer parts. In rays such a part only casts a shadow when layer 0's texture has no holes, as with one texture.

## Far ground and buildings (`terrain_lod_*`, `structure_lod_*`)

After `PS_TexturedDeferred_062b2704` (PS 9393: one layer, 9381: two, 9311: buildings; matched by their constants, textures and count).

- **Ground.** `bumptexture` is a direction in the world, not in the surface: 2 x picture - 1, normalised. Two-channel ones have 1 as the third. Against the vertices' normals: correlation 0.77 and 0.83 for x and y in
  the second layer, 0 with v turned over. `speculartexture`: g is gloss (roughness 1 - g), b the roughness at a glancing look (x lerp(1, 2 b, (1 - n.v)^5)); no metal, mirrors 4 %.
  `materialbtexture`: green is the light that comes through (taken from the pictures before, now seen in the shader).
- **Its second layer** (`diffusetex` 0df47048, `bumptexture2`, `speculartexture2`, `materialbtexture2`; 18,399 parts, slopes for the most part) lies by uv1, weight colour1 (all four channels hold the same). It had not been drawn
  at all: the weight was looked for in colour0. The colour's alpha does not count. About half of 932 parts tried have a weight above 0.
- **Buildings.** `bumptexture` by the tangents, `speculartexture` r metalness, g roughness, `8f296ec1` at a glancing look; the palette's colour is held back by the blue of `materialbtexture`.
  Their tangents are a stream of their own, slot 8 (x, y, z; 0 mirrored, 3 not), which nothing read. Of 2,414 triangles 2,412 agree with it. Of 2,233 models tried only far buildings and `signs` have such a stream.
- Check: 54 ground and 34 building parts have the textures the files name, 0 different; 9,123 models read, none without an answer. No slower (24.8 ms before, 24.3 after); 280 MB more on the card in a wide view.
- Left out: the wind's pattern on far grass (red of `materialbtexture`) and the normal leaning towards the camera by the light that comes through (numbers of the running game, not found), the heights in the red of the gloss picture,
  and how wet a spot gets (blue of the ground's `materialbtexture`, green of the buildings'), which is ours for all surfaces.
- `TTPF_FAR_GLOSS=0`: far ground without gloss.

## Relief: which way it lies

**The tangent of the first texture coordinates is packed into the normal** (found 2026-12-30; until then every part without a tangent stream of its own was drawn without its
normal map: about 60 % of the parts that have one). Vertex format 29: bit 30 mirrored; bit 31 set: normal in 10 + 10 bits, tangent as an angle around it in bits 20 to 29;
clear: normal in 8 + 8 bits, tangent octahedral in 7 + 7. `Geometry::First`, from the game's vertex shaders; compared with the triangles: cosine 0.995.

Found while adding (1), and true of every normal map:

- The tangent's fourth value has two bits, read as 0 .. 1 x 2 - 1: 0 is mirrored, 3 is not. The picture's v grows along tangent x normal times
  that sign (checked on 2.6 million triangles, 99.7 %; the stored green goes that way too, compared with the height maps of 22 ground layers,
  where 17 agree, and in the other 5 the artists turned one or both channels).
- The vertices' tangent belongs to uv1 where there is one, a second one (slot 10) to uv2. A layer lying by uv0 needs uv0's own direction: the
  game's shaders pick a frame per layer (PS 7818, 5171). `FirstFrames` in `src/world/models.cpp` hands uv0's on, against the other tangent.

Left out of (1): a value the vertices bring that weakens the relief (attr8.x of PS 7818; not traced to its vertex shader, taken as 0), and
`tintroughnessbias`. Not checked: the same mirrored bit for the rooms behind windows (`PartMaker::Room`).
