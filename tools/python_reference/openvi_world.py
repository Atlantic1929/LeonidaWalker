"""World streaming support for the LeonidaWalker bridge: map area index and single-drawable meshes.

Map data found on game data (names of hashed fields follow GTA V's CMapData / CEntityDef, matched by
their values):
  pres.v73  map data: 'name', '0x75d16adf' parent map names, '0x1c75bcf1' / '0x6d074437' entities extents
            min / max. '0xccab9307' entity list. Entity: position, Rotation (x, y, z, w; stored inverted like
            GTA V ymaps), '0xc8a7b90a' archetype id (u64), '0xa023a02c' archetype name (joaat),
            '0x9ca32637' / '0x10fb7c42' scale XY / Z, '0xbf74dfa7' lodDist (-1 = archetype's),
            '0xca974bcd' childLodDist, '0xa687ac89' numChildren, '0x6c8f1715' lodLevel (enum hash),
            '0xd89231bd' parentIndex (into the entity list of the parent map).
            '0x9920dc29' -> '0xd3af3360' instanced entities (rocks, plants): archetype as above, lodDist, and
            '0x1c080bb9' a list of instances, each '0x7ee6cc43' a 3x4 matrix (rows, translation in column 4)
  pres.v74  archetypes: 'Archetypes' list. Archetype: '0x8bfb6095' id (u64), name (joaat),
            '0xd9ef8236' / '0xe78aa618' bbMin / bbMax, '0xbf74dfa7' lodDist
  Models: a named v2/v3 member is the archetype joaat(member name); a v4 drawable dictionary holds
  several drawables keyed by their joaat names.

An area index is built from a terrain tile folder plus the map/environment districts whose maps overlap the
tile: the districts' extents are sampled once (cached), then their maps are read in parallel worker processes
and only maps overlapping the area are kept.
"""
import math
import glob
import json
import multiprocessing
import os
import random
import re
import struct
import sys
import time

import numpy as np

import explorer_preview as preview
import openvi_interiors
import openvi_lights
import openvi_signs
import openvi_vehicles
import rpf9_fs
import rpf9_model
import rpf9_namehash
import rpf9_texture

CACHE_DIR = os.path.join(os.path.expanduser('~'), '.cache', 'openvi', 'world')
TEXTS_ONLY = -73             # _read: only the sign texts of a map
TEXTS_VERSION = 1
MAIN_VIEW = 1                # drawable model +0x34, render mask: drawn in the main view. Without it: a shadow, reflection or
                             # rain stand-in wrapped around the real model (fences, trees, traffic lights, headstones)
CACHE_VERSION = 10          # 8: hashed-name models matched by box; 9: grass batches (.grass); 10: parent map 0x84799847
MODEL_VERSIONS = (2, 3, 4)
LOD_LEVELS = {0xC2485BBC: 0, 0x7D934F41: 0, 0x8E22C856: 1, 0x983C176C: 2, 0x12CD0C94: 3, 0x81046901: 4, 0x6F5D45B3: 5}
# lodDist when an entity says -1 and its archetype is nowhere (merged city LODs have no archetype record):
# the parent's childLodDist when there is a parent, else a default per lod level
DEFAULT_LOD_DIST = {0: 150.0, 1: 500.0, 2: 1500.0, 3: 3000.0, 4: 6000.0, 5: 150.0}
# shader texture parameters (joaat of names not known yet), found by looking at the textures:
# terrain / road blend shaders (standard_uber_4lyr_*): joaat of diffusetexture_layer0 .. _layer3
TERRAIN_LAYERS = (0xCE7B968E, 0xD883AA9E, 0x32B9DF09, 0x3D10F3B7)
# building / prop material shaders: base paint layer (also: 0x7D4F12E2 weathered, 0x7485DAFB grime, 0x38EBCDB3 mask)
PAINT_BASE = 0x346394EA
PAINT_LAYERS = (PAINT_BASE, 0x7D4F12E2, 0x38EBCDB3)     # clean paint, weathered paint, weathering mask
# standard_vehicle_2lyr_prop, reflector_prop, wheel_2lyr: the same parameter names hold masks and material maps
# there (0xC8E8C282 too: a flat olive default). Their colour comes from each vertex's material number (colour0.a x 255)
# and the prop's kit: see openvi_vehicles
VEHICLE_SHADERS = (0xF25D4644, 0x4F1964CC, 0x570FCACE)
# their maps: green picks the place in the colour ramp; metalness, roughness, shade; the two tiling wear masks
VEHICLE_MAPS = (0x346394EA, 0x4D56D7FE, 0xD37026CB, 0xB9F4BDAC)
PAINT_GRIME = 0x7485DAFB          # paint shaders: the material under / over the paint (concrete, grime), by colour1.r
# a texture hash that stands for "no texture": it is in no atlas and fills unused slots of every kind of shader
NO_TEXTURE = 0x1E2C9340E14A7D07
SIGN_MASK = 0xC19F6B45              # sign shaders (e.g. 8e0475a1): their only texture
PALETTE = 0x2C8D7182               # every shader: the drawable's own colour palette (embedded, 256 x 1 RGBA8)
SDF_MASK = 0xCDAB98A0              # sign lettering (9eedd8db, 6161fc0c ...): a signed distance field atlas of glyphs and
                                   # pictograms on texcoord2 that cuts the letters out of the part (inside > 0.5)
OVERLAY = 0x0DF47048               # prop shaders (512937b5 ...): a second colour layer on texcoord1 over the diffuse,
                                   # by its alpha times colour0.a: grime / rust patches, and billboard adverts (the
                                   # diffuse there is the blank board, the advert is this layer with alpha 1)
# the palette colour is held back by the alpha of the part's mask texture (0x739e3d0d), as far as PALETTE_MASKED says
MATERIAL_MASK, PALETTE_MASKED, PALETTE_SHARPEN = 0x739E3D0D, 0x381999F3, 0x73511514
# one-texture materials, read from the game's pixel shaders: q = 1 - (1 - mask alpha) x PALETTE_MASKED is how far the
# palette colour multiplies the texture; PALETTE_SHARPEN makes q's lower half that ramp and its upper half a second one,
# from the palette colour to SECOND_COLOUR. Decals blend by texture alpha x colour0.a x COLOUR_OPACITY
SECOND_COLOUR, COLOUR_OPACITY, DECAL_MARK = 0xB1B16AAF, 0x0BC0CD58, 0xC6313E07
# terrain_decal(_ground): opacity = colour0.a against the material map's height (blue, remapped lo..hi), sharpened; the
# texture's alpha only counts where IGNORE_ALPHA is 0. The palette replaces the colour by amount: brightness x palette
# x gain, or the colour itself x that where KEEPS_COLOUR is 1; x the map's alpha where BY_ALPHA is set
TERRAIN_DECALS = (0xA36CF645, 0x6A36EB0A)
TD_LOW, TD_HIGH, TD_SHARP, TD_IGNORE_ALPHA = 0x1BCEEA11, 0xAED6191D, 0xCBC6C5B3, 0x8F8E1D68
TD_AMOUNT, TD_GAIN, TD_KEEPS_COLOUR, TD_BY_ALPHA = 0x1CAEF69A, 0xDB26E4DE, 0x40D6CCD6, 0x236B91CA
RELIEF_OPACITY = 0x9DB47191         # how far a decal's normal map replaces the ground's (x the same alpha as its colours)
# trees and grass (PS_PropFoliageDeferred*): the alpha, times this constant (always 1), is the coverage. Trees also drop
# cards seen edge on: where alpha < min(1st + 1 - |cos| ^ 2nd, 3rd), cos: between the view and the triangle's own normal
FOLIAGE = (0x376B767A, 0x6887A21A)
FOLIAGE_EDGE = (0x99E1491E, 0x115C0C4D, 0x3D5582BC)
ONE_LAYER = (0x381999F3, 0x73511514, SECOND_COLOUR, COLOUR_OPACITY, DECAL_MARK, 0xF6712B81, TD_LOW, TD_HIGH, TD_SHARP,
             TD_IGNORE_ALPHA, TD_AMOUNT, TD_GAIN, TD_KEEPS_COLOUR, TD_BY_ALPHA, RELIEF_OPACITY) + FOLIAGE + FOLIAGE_EDGE
# cards the game fills with pictures it takes of the plants while running (ip_slod_imposter): no textures of their own
RUNTIME_IMPOSTER = 0x6E5234A1
IMPOSTER_TABLE = 'data/data/metadata/impostertiledtextureinfo'
# standard_*cutout*: cut out by the texture's alpha, dithered (so its average coverage is the alpha)
CUTOUTS = (0xC18881F1, 0xF83635FB, 0xF489E365, 0x05E643CB, 0x5D3B9BFA, 0xB7349A95, 0x33970045, 0x4CE53879, 0xCBE2712D,
           0x6F58E927)
# close-up detail (PS 6031 / 7818): a layer of the game's 32-layer texture 682239aa6044d0fa (relief, brightness), laid over
# the part. Per colour layer: (parallax, relief, tiles u, v), mask and layer number (-1: red and green of the part's
# material map), two shifted samples to hide the tiling, rotation in degrees, how strongly the brightness counts
DETAIL_LAYERS = ((0x6022028B, 0x8FA99D25, 0x24FFD0A6, 0xA0C4E2D4, 0x5698FF22, 0xC21F39D4),
                 (0xEFFF27FF, 0x34EF3FBB, 0x0DDDCE62, 0xB4AC6C6F, 0xDC4FEEE2, 0x6133483C),
                 (0x5E3DB9F8, 0x888447B7, 0x406C08C5, 0x91C6E7F0, 0x8A3961A2, 0xC35E27AF),
                 (0xB98BFBCC, 0xF467DC35, 0x3E26E044, 0x7508245E, 0xD3D4D6AB, 0x30BF5BED))
# the material map's 16 steps of green -> layer number: bits 0-1, 2-3, 4-5 of it in three words, two bits per step
DETAIL_TABLES = (0xA6B9E97A, 0x62083ADC, 0xAA5B8B4F, 0x51E4F291)
# ... and per layer of a terrain blend, without masks; faded out between 10 and 15 m
TERRAIN_DETAIL, TERRAIN_DETAIL_LAYER = (0x26CC8F94, 0x18827300, 0x0750D09D, 0xF92D3456), 0xF3EC7EC9
TERRAIN_DETAIL_COLOUR = (0xC21F39D4, 0x6133483C, 0xC35E27AF, 0x30BF5BED)
OVERLAY_SCALE, OVERLAY_OFFSET = 0xDC50E20B, 0x90F20D1D
# the overlay's material constants, as the game's pixel shader uses them (standard_retroreflection_dirt):
# weight = texture alpha x colour0.a x level x opacity; where OVERLAY_MODE is set the layer is an "overlay" blend
# over the desaturated base instead of a plain mix
OVERLAY_LEVEL, OVERLAY_OPACITY, OVERLAY_MODE = 0x3EECFE54, 0x3BB5EB4C, 0x458013DC
LAYERED_DECAL = 0x0B3CA885         # layered decals (road arrows): the base layer's alpha cuts them out
# every two-layer decal shader, blended by its layers' alpha: standard_2lyr_ + retroreflection_decal_blend,
# decal_blend_ground, decal_ground, decal_blend, decal, pxm_decal
TWO_LAYER_DECALS = (LAYERED_DECAL, 0x42C64B5E, 0xB637D50D, 0x4431C5C3, 0x274D56CE, 0x3A6B37E3)
WET_PATCH = 0x617B869F            # ground stains / wet patches: a flat white base tinted by the palette (black),
                                   # laid over the ground by colour0.a (a grid mesh: drawn opaque it shows as blocks)
BLEND_NOISE = 0xC075F9B6           # terrain blends: lookuptexture, the weights of layers 0..2 (rgb; layer 3: the rest), often a
                                   # map of the whole tile (paths, fields); used where colour1.a is low
EDGE_BLEND = 0x4F0B809B            # shader of the transition strips between two surfaces (grass / kerb edges)
# one-texture ground decals (terrain_decal_ground, standard_pxm_decal_ground). Where their colour texture is the "none"
# one they only add relief (wheel ruts, puddles)
RELIEF_DECALS = (0xA36CF645, 0x70746DF0)
# water_micro_geom: every water surface but the sea. Its scattering and extinction are in 1/1000 per metre; zero: the
# world's own water map holds them (World.water). Floating scum is the same shader with a colour texture and tints.
# The *_waterveg tiles (64 m) are marsh water with plants. Their far versions are one flat square of up to 1024 m at the
# highest level of the area, up to 11 m above most of it: World.marsh_water() draws the near tiles' squares instead.
WATER = 0x7F3A6AA9
MARSH_VERSION, MARSH_HALF = 1, 32.0
# Every marsh tile holds three sheets: the water's square at height 0, and two squares turned by 45 degrees below and above it
# (-1 / 1 m, some tiles down to -8 m); rivers and pools have one small triangle some 3 m down. The game's patch generator reads only
# the box they make (README, "Marsh water"). They are left out; TTPF_WATER_TRIM=0 (testing aid) draws them.
WATER_TRIM = os.environ.get('TTPF_WATER_TRIM') != '0'
WATER_SCATTER, WATER_EXTINCT, WATER_TINTS, WATER_COLOUR = 0x2C64469D, 0x701C8911, (0xA479A1ED, 0xCFF4E67E), 0x27DBEFE1
# power lines, phone wires ("cable"): a strip without width, both edges on the same line (texcoord0.x says which); the
# vertex shader gives it its width towards the camera. The constants in the order the viewer's shader reads them.
CABLE = 0x01605013
CABLE_CONSTANTS = ((0x5DF8ECDE, 3), (0x6B1C4332, 1), (0xF46B1C9C, 3), (0x42C685DD, 1), (0x25990C39, 1), (0x7CBF8479, 1),
                   (0x81AFCC17, 1))      # cablediffuse, radiusscale, cablediffuse2, windamount, fadeexponent, tiling, cableemissive
# flowing water (small falls, fountains, streams): standard_alpha_water and standard_alpha_waterfall. Their constants go to
# the viewer in the order its shader reads them (cbuffer F), (name, length) each.
FLOW_WATER, FLOW_FALL = 0x97596162, 0x735D2DE6
FLOW_CONSTANTS = {FLOW_WATER: (
    (0x3A701E21, 2), (0x1733966A, 2), (0x582AE1CF, 1), (0x9F6F75A5, 1), (0x6E9D8829, 1), (0xFCBFCA0C, 1),
    (0x8BCBEFA3, 1), (0xF4780C34, 1), (0x6E6B548F, 1), (0x6EA01E5D, 1), (0x49C93352, 1), (0x157802BE, 1),
    (0x47B9EAEC, 1), (0x7E1C8E32, 1), (0x3A7C52E8, 2), (0x387F4098, 2), (0x27C0730D, 2), (0x847DCFE1, 2),
    (0x887274F3, 2), (0x5D87DD32, 2), (0xD968ECD3, 3), (0xBF72104A, 1), (0xA5ED2E0C, 2), (0xDCF86FA4, 2),
    (0x811C4A07, 1), (0x8F94725A, 1), (0x9305E61C, 1), (0x13CD5C98, 1), (0x6B8AAD37, 2), (0x1F4F11B9, 1),
    (0xF6712B81, 1), (0x2054B735, 4), (0x1C250A16, 4), (0x0F2E7960, 1), (0xFDB5D5A7, 1), (0x368CC2A5, 1),
    (0xB35AB437, 1), (0xB1B16AAF, 3)), FLOW_FALL: (
    (0x084F0C1B, 2), (0x67BA80E5, 2), (0x7C109C0E, 2), (0x7B737C76, 2), (0x9939B037, 1), (0x6B39026B, 1),
    (0x9AE6D0E8, 1), (0x8B4556F3, 1), (0xC392ACF6, 1), (0xEB0B70E3, 1), (0x3BED30D8, 1), (0x2585BBCF, 1),
    (0x46E27CB4, 1), (0xDD4DD7A9, 1), (0x41232705, 1), (0x1D318C0F, 1), (0x1933D8C0, 1), (0x9305E61C, 1),
    (0x13CD5C98, 1), (0x74A9A014, 1), (0xE1EF07ED, 1), (0x0A4A61FF, 1), (0xBE4BFDD8, 1), (0x610A8D92, 1),
    (0xE8586284, 1), (0x775B9030, 1), (0xF6BF0AC4, 1), (0x6BE51F18, 1), (0xB1B16AAF, 3), (0xB35AB437, 1),
    (0x7B7C23C8, 2))}
# both sway: how often the noise repeats, how fast it runs, how far (m) along the normal and along the tangent
FLOW_SWAY = 0x084B2443, 0x6908CCDD, 0xDFB14632
# what the whole game shares: its table of textures that are copies of others (the ids a model asks for that are in no
# atlas), and two noise images; the executable binds 83c6939e and 17a0d013 ("perlinnoise") for the water shaders
SAME_TEXTURES = 'textures/#fab49ff13d01e721'
GRAPHICS, NOISES = 'textures/textures/graphics/graphics', (0x83C6939E, 0x17A0D013)
FLOW_NORMAL, FLOW_NORMAL1, FLOW_TEXTURE1 = 0x150EE289, 0xAD2AB117, 0xED5F5957
WATER_TILES = 'textures/textures/waterfogatlas/waterfogatlas/'     # 32 x 66 tiles of 512 m from the north-west corner
WATER_ROWS = (25, 66)                                              # ... those with land
# normal maps: standard shaders, the paint shaders, and bumptexture_layer0 .. _layer3 of the terrain blends
NORMAL_MAP = 0x1E77BF4C
BATCH_LOD = '_batchlod'
METAL_MAP = 0xC6F46E79              # speculartex: r metalness, g roughness
PAINT_NORMAL = 0x84C69350
# Surfaces that shine (shaders standard_emissive*, signs_emissive; a shader's hash is joaat of its name). Their pixel shader:
# (map x colour) ^ power x strength in cd/m2, the strength going to a second one by day, x (normal . view) ^ exponent
GLOW_MAP = 0x8E0D63EE
GLOW = dict(strength=0x5EEBED48, day=0x823D5749, colour=0x7AB0FD74, power=0x5FCB8723, view=0x7FBC292C, uv=0x4126AC02, turn=0xAEE83FA0)
GLOW_PLAIN, GLOW_SIGN = (0xEFCD993D, 0x3FDCA6D4), 0x15320F7B      # standard_emissive: its own two; signs_emissive: its strength
GLOW_SHADERS = {0x00B1ECAC: 'plain', 0xFAEC4FC8: 'sign', 0x60643F2E: 'sign'}
PAINT_NORMAL1 = 0x58B6E707
# plants floating on marsh water: watersurfacedetailtexture (27dbefe1) says where; each tile's coordinates pick its piece of a
# baked colour map. The game lays three tiling plant textures there (surfacedetailtexture0-2) whose pictures are not in its files
PLANT_COLOUR = 0xD3F807CA
# The two bed models with the clothes' shader (ped_standard_muv): no colour texture. A preset (data/data/pedgarmentpresets_v2,
# named by the archetype's extension 0xdfe21aad) holds up to eight cloths; a map (_id, red x 63) says which lies where. The
# pillow's map is not in the game's files, so one cloth all over. The cloths' main colours (0xf574261b, ABGR) differ by 5 of 255
CLOTH = 0xD5ED50F4
CLOTHS = {'prop_am_pillow_queen_megarig_01a': (0xDC, 0xDC, 0xE6), 'prop_am_mattress_queen_megarig_01a': (0xDC, 0xDC, 0xE1)}
# the two-layer material family (standard_2lyr*, "paint" here), read from the game's compiled shaders. Material maps:
# their alpha holds the palette colour back. The constants are listed in the order two_layer_constants() uses them
PAINT_MATERIAL0, PAINT_MATERIAL1 = 0x3C4AF3D4, 0xFA0446C7
PAINT_GLOSS0, PAINT_GLOSS1 = 0x2BB2EDE8, 0x4D56D7FE     # what speculartex is to one layer: r metalness, g roughness (the maps above
                                                        # vary the colour and hold the height: their red is no metal)
TWO_LAYER = {'set0': 0x3F4B6D62, 'set1': 0x7346B832, 'setmask': 0xF50070CC, 'scale1': 0xA88F9B63, 'invert': 0xF208E5EE,
             'channels': 0x59EB15C5, 'softness': 0xCBC6C5B3, 'gain': 0xBA3B95DB, 'bias': 0x29265D05,
             'palette0': 0x52D8A564, 'palette1': 0x6F07EED1, 'first0': 0x89820FD3, 'first1': 0x645C507B,
             'held': 0x381999F3, 'cut': 0xD2E79DDA, 'dirt': 0x7E2AD953, 'dirtmode': 0x3BA282D1, 'dirtgain': 0x2A814C6C,
             'dirtmix': 0x3BB5EB4C, 'dirtoverlay': 0x3D3EDE5F, 'dirtscale': 0xDC50E20B, 'dirtoffset': 0x90F20D1D}
# materials of three and four layers (standard_3lyr*, _4lyr*): what layer 2 and layer 3 add to the constants above, in the
# order layered_constants() uses them, and their textures: colour, mask, normal map, material map
MORE_LAYERS = ({'set': 0xB5B71F42, 'setmask': 0x1D2CD2AF, 'scale': 0x9ECA9FFD, 'channels': 0x871AEBFA, 'invert': 0x2C112950,
                'softness': 0x26582E08, 'palette': 0x0CD00DB2, 'first': 0xFFBC31A8},
               {'set': 0x1D80242D, 'setmask': 0xF8D433A9, 'scale': 0xD13B4579, 'channels': 0x1C6F2647, 'invert': 0xEDDFAA55,
                'softness': 0x884F538B, 'palette': 0x773C0208, 'first': 0xD0F0C575})
MORE_TEXTURES = ((0x7D072B80, 0xA1E61449, 0x3E25F727, 0x1BFEA9D3), (0x694D88E2, 0x1AA56708, 0xDF7BE80E, 0xE1020E99))
TERRAIN_NORMALS = (0x27DBD2BE, 0x7E1F7F44, 0x4C759BF1, 0xDE84C011)
# terrain blends: colour0.rgb (sRGB) x VERT_TINT_INTENSITY paints each layer by its VERT_TINT_AMOUNT (0: keeps its own
# colour), both one float per layer: joaat of verttintblendamount, verttintintensity. The third (name unknown) is 1 where
# the paint multiplies the texture's colour, 0 where it takes only the texture's brightness (the intensity is then
# 1 / the texture's average luminance)
VERT_TINT_AMOUNT, VERT_TINT_INTENSITY, VERT_TINT_KEEPS_COLOUR = 0x896D1E47, 0x81BC5BCA, 0xB1C84936
# tinttexture, tintblendamount, tintintensity and a switch like the one above (name unknown): a second paint, by 1 - colour0.a
TINT_TEXTURE = 0x3FB7964F
TINT_AMOUNT, TINT_INTENSITY, TINT_KEEPS_COLOUR = 0x1CAEF69A, 0xDB26E4DE, 0x8E3FB0AA
# uvset (per layer), lookupuvset, tinttextureuvset: 1 = texcoord0 (x uv0scalebias.xy for the layers
# only: the lookup and tint maps span a whole pavement or tile), 2 = texcoord1, 3 = texcoord2
UV_SET, LOOKUP_UV_SET, TINT_UV_SET, UV0_SCALE = 0x724BED95, 0xF354F896, 0x39E5683C, 0x4344D2CC
BLEND_SOFTNESS = 0xCBC6C5B3
# read from the game's pixel shaders (standard_uber_4lyr_*): per layer a material map (blue: height, which decides where
# a layer wins; alpha: how far the paints take), height offset and scale, normal strength. Offsets of the UV sets.
# Switches: paint before the tint texture, paint / tint amounts x the map's alpha, lookup clamped, tint map inset
TERRAIN_MATERIALS = (0x3022DE38, 0x42110214, 0x0CD6179F, 0x3EA37B39)
HEIGHT_OFFSET, HEIGHT_SCALE, NORMAL_STRENGTH, UV1_SCALE = 0x03754AF2, 0xB2339A6C, 0xF6712B81, 0x9ECAAA1E
PAINT_FIRST, PAINT_BY_ALPHA, TINT_BY_ALPHA, LOOKUP_CLAMP, TINT_INSET = 0x3FB2B8F7, 0x7A090C2A, 0xABE2C64D, 0xEB2D8045, 0x9EDE7C13
TERRAIN_CONSTANTS = (VERT_TINT_AMOUNT, VERT_TINT_INTENSITY, VERT_TINT_KEEPS_COLOUR, TINT_AMOUNT, TINT_INTENSITY,
                     TINT_KEEPS_COLOUR, UV_SET, LOOKUP_UV_SET, TINT_UV_SET, UV0_SCALE, BLEND_SOFTNESS, HEIGHT_OFFSET,
                     HEIGHT_SCALE, NORMAL_STRENGTH, UV1_SCALE, PAINT_FIRST, PAINT_BY_ALPHA, TINT_BY_ALPHA, LOOKUP_CLAMP,
                     TINT_INSET)
TINT_OFF = os.environ.get('TTPF_TINT') == 'off'      # testing aid
NO_ARCH = ([-1.0, -1.0, -1.0], [1.0, 1.0, 1.0], -1.0)
# entity record: pos 3f, rot 4f, scaleXY f, scaleZ f, lodDist f, childLodDist f, bbMin 3f, bbMax 3f,
#                model i, numChildren i, lodLevel i, parent i (global entity index or -1)
ENTITY = struct.Struct('<3f4f4f3f3f4i')
# instance record: matrix 12f (3 rows), lodDist f, bbMin 3f, bbMax 3f, model i
INSTANCE = struct.Struct('<12ff3f3fi')
ENV_PREFIX = '/map/environment/'
DISTRICT_DEPTH = 8              # levels/levels/americas/map/environment/<island>/<area>/<district>
DISTRICT_SAMPLES = 24
AREA_MARGIN = 400.0
WORKERS = max(2, min(12, (os.cpu_count() or 4) - 2))
ALL_WORKERS = max(2, min(6, WORKERS))   # whole-map index: fewer workers (~800 MB each), memory before speed


def _collapsed_area(positions, triangles, uv):
    """Fraction of a mesh's large faces (> 0.5 m2) whose UV area is under 1 % of the typical texel density there:
    such faces show a texture stretched into streaks."""
    try:
        p = np.asarray(positions, np.float32)[:, :3]
        t = np.asarray(triangles).reshape(-1, 3)
        u = np.asarray(uv, np.float32)[:, :2]
        wa = 0.5 * np.linalg.norm(np.cross(p[t[:, 1]] - p[t[:, 0]], p[t[:, 2]] - p[t[:, 0]]), axis=1)
        big = wa > 0.5
        if not big.any():
            return 0.0
        e1, e2 = u[t[big, 1]] - u[t[big, 0]], u[t[big, 2]] - u[t[big, 0]]
        r = 0.5 * np.abs(e1[:, 0] * e2[:, 1] - e1[:, 1] * e2[:, 0]) / wa[big]
        bad = r < 0.01 * np.median(r)
        return float(wa[big][bad].sum() / wa[big].sum())
    except Exception:
        return 0.0


def _stretched(positions, triangles, uv):
    """(fraction of the surface where the UV mapping is stretched more than 6:1 in one direction or collapsed,
    median texels per m2): a texture there shows as streaks."""
    try:
        p = np.asarray(positions, np.float64)[:, :3]
        t = np.asarray(triangles).reshape(-1, 3)
        u = np.asarray(uv, np.float64)[:, :2]
        a, b = p[t[:, 1]] - p[t[:, 0]], p[t[:, 2]] - p[t[:, 0]]
        n = np.cross(a, b)
        area = 0.5 * np.linalg.norm(n, axis=1)
        ok = area > 1e-4
        if not ok.any():
            return 0.0, 0.0
        a, b, n, area = a[ok], b[ok], n[ok], area[ok]
        ex = a / np.linalg.norm(a, axis=1, keepdims=True)
        ey = np.cross(n, ex)
        ey /= np.linalg.norm(ey, axis=1, keepdims=True)
        P = np.stack([np.stack([(a * ex).sum(1), (a * ey).sum(1)], 1), np.stack([(b * ex).sum(1), (b * ey).sum(1)], 1)], 1)
        U = np.stack([u[t[ok, 1]] - u[t[ok, 0]], u[t[ok, 2]] - u[t[ok, 0]]], 1)
        J = np.linalg.solve(P, U)                      # d(uv) / d(surface), per triangle
        sv = np.linalg.svd(J, compute_uv=False)
        bad = sv[:, 1] < sv[:, 0] / 6
        return float(area[bad].sum() / area.sum()), float(np.median(sv[:, 0] * sv[:, 1]))
    except Exception:
        return 0.0, 0.0


def shader_hash(res, drawable, model, geometry):
    """First u32 of a geometry's shader (the same for every use of one shader), or 0."""
    try:
        group = res.deref(drawable + 0x10)
        index = res.u16(res.deref(model + 0x20) + 2 * geometry)
        if index >= res.u16(group + 0x18):
            return 0
        return struct.unpack_from('<I', res.data, res.deref(res.deref(group + 0x10) + 8 * index))[0]
    except Exception:
        return 0


def shader_constants(res, drawable, model, geometry, names, kind='f'):
    """{joaat parameter name: tuple of floats} of a geometry's shader, for the wanted names it has. The parameter
    table lists the textures first, then the constants: name, then bits 0-1 = 3, 2-3 buffer, 10-21 offset in
    dwords, 22+ length in dwords."""
    out = {}
    try:
        group = res.deref(drawable + 0x10)
        index = res.u16(res.deref(model + 0x20) + 2 * geometry)
        if index >= res.u16(group + 0x18):
            return out
        shader = res.deref(res.deref(group + 0x10) + 8 * index)
        buffers, params = res.deref(shader + 8), res.deref(shader + 0x20)
        for i in range(res.data[params + 1], 256):
            name, code = struct.unpack_from('<II', res.data, params + 8 + 8 * i)
            size, buffer = code >> 22, code >> 2 & 3
            if code & 3 != 3 or not 1 <= size <= 16 or buffer > 1:
                break
            if name in names:
                start = res.deref(buffers + 8 * buffer) + 4 * (code >> 10 & 0xFFF)
                out[name] = struct.unpack_from('<%d%s' % (size, kind), res.data, start)
    except Exception:
        pass
    return out


def terrain_constants(k):
    """The 64 floats the viewer's terrain shader takes (cbuffer T in src/shaders/world/inputs.hlsl) from shader_constants()."""
    def four(name, default):
        v = k.get(name, ())
        return [float(x) if np.isfinite(x) else default for x in v] if len(v) == 4 else [default] * 4
    def uv_set(v):
        return float(min(max(int(v), 1), 3))
    one = lambda name, default: (k.get(name) or (default,))[0]
    off = 0.0 if TINT_OFF else 1.0
    paint = [min(max(a, 0.0), 1.0) * off for a in four(VERT_TINT_AMOUNT, 0.0)]
    tint = [min(max(a, 0.0), 1.0) * off for a in four(TINT_AMOUNT, 0.0)]
    lookup = uv_set(one(LOOKUP_UV_SET, 2))
    # blendsoftness: how soft a layer's edges are, as a power of its weight x height
    power = [20 - 19 * min(max((s - 0.2) * 1.75439, 0.0), 1.0) for s in four(BLEND_SOFTNESS, 1.0)]
    uv0, uv1 = ([float(x) for x in (k.get(n) or (1.0, 1.0, 0.0, 0.0))] for n in (UV0_SCALE, UV1_SCALE))
    return paint + [max(g, 0.0) for g in four(VERT_TINT_INTENSITY, 1.0)] + four(VERT_TINT_KEEPS_COLOUR, 1.0) + \
        [uv_set(v) for v in four(UV_SET, 2.0)] + tint + [max(g, 0.0) for g in four(TINT_INTENSITY, 0.0)] + power + \
        uv0[:2] + [lookup, uv_set(one(TINT_UV_SET, 2))] + four(TINT_KEEPS_COLOUR, 0.0) + four(HEIGHT_OFFSET, 0.0) + \
        four(HEIGHT_SCALE, 1.0) + four(NORMAL_STRENGTH, 1.0) + uv0[2:4] + uv1[:4] + \
        [float(one(n, d)) for n, d in ((PAINT_FIRST, 1.0), (PAINT_BY_ALPHA, 1.0), (TINT_BY_ALPHA, 1.0),
                                       (LOOKUP_CLAMP, 0.0), (TINT_INSET, 0.0))] + [0.0] * 5


def detail_constants(res, drawable, model, geometry, terrain, layers=2):
    """The viewer's detail cbuffer (relief, tiles u, v, brightness for four layers, then mask, layer number,
    anti-tiling, rotation for each, then the two layer tables as integers), or None for a part without detail."""
    if terrain:
        k = shader_constants(res, drawable, model, geometry,
                             TERRAIN_DETAIL + TERRAIN_DETAIL_COLOUR + (TERRAIN_DETAIL_LAYER,))
        number = k.get(TERRAIN_DETAIL_LAYER, ())
        rows = [(k.get(d, ()), 1.0, number[i] if len(number) == 4 else -1.0, 0.0, 0.0, k.get(c, (0.0,))[0])
                for i, (d, c) in enumerate(zip(TERRAIN_DETAIL, TERRAIN_DETAIL_COLOUR))]
    else:
        k = shader_constants(res, drawable, model, geometry, sum(DETAIL_LAYERS[:layers], ()))
        rows = [(k.get(l[0], ()),) + tuple(k.get(n, (d,))[0] for n, d in zip(l[1:], (-1.0, -1.0, 0.0, 0.0, 0.0)))
                for l in DETAIL_LAYERS[:layers]]
    first, second = [0.0] * 16, [0.0] * 16
    for i, (shape, mask, number, two, turn, bright) in enumerate(rows):
        if len(shape) != 4 or tuple(shape[2:]) == (24.0, 24.0) and not terrain or not np.isfinite([*shape, bright]).all():
            continue                          # 24 x 24 tiles is how the game marks "no detail"
        if terrain and (number < 0 or shape[1] <= 0):
            continue
        first[4 * i:4 * i + 4] = [float(shape[1]), float(shape[2]), float(shape[3]), float(bright)]
        second[4 * i:4 * i + 4] = [float(mask), float(number), float(two != 0), math.radians(turn)]
    table = []
    for name in DETAIL_TABLES:
        words = shader_constants(res, drawable, model, geometry, (name,), 'I').get(name, ())
        table += [*words, 0] if len(words) == 3 else [0xE4E4E4E4, 0x0055EAFF, 0, 0]
    return first + second + table if any(first[i] or first[i + 3] for i in range(0, 16, 4)) else None


def two_layer_constants(k, dirt):
    """The 32 floats of a two-layer material (cbuffer T in src/shaders/world/inputs.hlsl, struct names there) from its constants by
    hash, or None when the material lacks the ones that make the rule (vehicle paint, for one)."""
    if any(TWO_LAYER[n] not in k for n in ('set0', 'set1', 'setmask', 'channels', 'softness')):
        return None
    def get(name, *default):
        v = k.get(TWO_LAYER[name], default)
        return [float(x) if np.isfinite(x) else d for x, d in zip(v, default)] if len(v) >= len(default) else list(default)
    return get('set0', 1) + get('set1', 1) + get('setmask', 1) + [float(dirt)] + \
        get('scale1', 1, 1) + get('dirtscale', 1, 1) + get('channels', 0, 0, 1, 0) + \
        get('invert', 0) + [max(1e-3, get('softness', 1)[0] ** 2)] + get('gain', 1) + get('bias', 0) + \
        (get('palette0', 1) + get('palette1', 1) if not TINT_OFF else [0.0, 0.0]) + get('held', 0) + get('cut', 0) + \
        get('dirtoffset', 0, 0) + get('dirt', 1) + get('dirtmix', 1) + \
        get('dirtmode', 0) + get('dirtgain', 1) + get('dirtoverlay', 0) + [0.0] * 5


def layered_constants(k, first, count):
    """32 more floats for a material of `count` (3 or 4) layers: the second half of the same cbuffer (ml* in src/shaders/world/inputs.hlsl)."""
    out = []
    for names in MORE_LAYERS:
        def get(name, *default):
            v = k.get(names[name], default)
            return [float(x) if np.isfinite(x) else d for x, d in zip(v, default)] if len(v) >= len(default) else list(default)
        out += get('set', 1) + get('setmask', 1) + get('scale', 1, 1) + get('channels', 0, 0, 1, 0) + get('invert', 0) + \
            [max(1e-3, get('softness', 1)[0] ** 2)] + (get('palette', 1) if not TINT_OFF else [0.0]) + \
            [float(get('first', 1)[0] == 1)]
    return out + [float(first[0]), float(first[1]), float(count)] + [0.0] * 5


def packed_normals(raw):
    """Unit normals of vertex format 0x29, bits 20-31 appended raw. Bit 31 set: octahedral, 10 bits each in bits 0-9 and 10-19.
    Bit 31 clear (about one vertex in 250): 8 bits each in bits 0-7 and 8-15, the rest goes to the tangent."""
    u = np.frombuffer(raw, dtype='<u4')
    wide = (u >> 31) == 1
    a = np.where(wide, (u & 0x3FF) / 511.5, (u & 0xFF) / 127.5) - 1
    b = np.where(wide, ((u >> 10) & 0x3FF) / 511.5, ((u >> 8) & 0xFF) / 127.5) - 1
    z = 1 - np.abs(a) - np.abs(b)
    v = np.stack([np.where(z < 0, (1 - np.abs(b)) * np.where(a < 0, -1, 1), a),
                  np.where(z < 0, (1 - np.abs(a)) * np.where(b < 0, -1, 1), b), z], axis=1)
    v /= np.linalg.norm(v, axis=1, keepdims=True) + 1e-12
    return np.column_stack([v, u >> 20])


rpf9_model.DECODERS[0x29] = packed_normals


def _palette_tint(pal, colour0, channel=2):
    """Per-vertex RGB from the palette entry colour0.b (or another channel). The palette's real colours end with white; the slots after
    them are filled with magenta (ffbbff), and an index there means untinted (white)."""
    idx = np.clip(np.asarray(colour0, np.float32)[:, channel] * 255 + 0.5, 0, 255).astype(np.int32)
    out = pal[idx].copy()
    filler = (out[:, 0] == 0xFF) & (out[:, 1] == 0xBB) & (out[:, 2] == 0xFF)
    out[filler] = 255
    return out


def drawable_palette(res, drawable, want):
    """(256, 3) uint8 colours of the drawable's embedded texture whose record carries atlas hash `want`, or None.

    The shader group (drawable + 0x10) points at + 0x30 to the embedded textures' header pointers. A header holds the
    texel count padded to 64 at + 0x08, the data pointer at + 0x18, the 0x20-byte record (pointer, u64 atlas hash, 6,
    name) that names it to the shaders at + 0x30 and the width in texels (RGBA8) at + 0x38: 13, 37, 256, 1024 (more
    than 256: colour variants) ... Shaders pick their colour from it by the vertex colour0.b; what lies past the end
    is white (untinted)."""
    try:
        first = res.deref(res.deref(drawable + 0x10) + 0x30)
        if first is None:
            return None
        for i in range(64):
            head = res.deref(first + 8 * i)
            link = None if head is None else res.deref(head + 0x30)
            if link is None:
                return None
            if struct.unpack_from('<Q', res.data, link + 8)[0] == want:
                break
        else:
            return None
        width, height = struct.unpack_from('<2H', res.data, head + 0x38)
        pix = res.deref(head + 0x18)
        if pix is None or not width or height != 1:
            return None
        n = min(width, 256, (len(res.data) - pix) // 4)
        out = np.full((256, 3), 255, np.uint8)
        out[:n] = np.frombuffer(bytes(res.data[pix:pix + n * 4]), np.uint8).reshape(n, 4)[:, :3]
        return out
    except Exception:
        return None


def joaat(text):
    h = 0
    for c in text.lower().encode('utf-8'):
        h = (h + c) & 0xFFFFFFFF
        h = (h + (h << 10)) & 0xFFFFFFFF
        h ^= h >> 6
    h = (h + (h << 3)) & 0xFFFFFFFF
    h ^= h >> 11
    return (h + (h << 15)) & 0xFFFFFFFF


def num(v):
    return int(v, 16) if isinstance(v, str) else int(v)


def log(*args):
    print('[world]', *args, file=sys.stderr, flush=True)


# --- worker processes ---------------------------------------------------------------------------
_W = {}


MATRIX_MEMBER = 0x7EE6CC43        # instanced entity: 3x4 matrix (3 rows of 4 floats) at offset 0 of its record
GRASS_MEMBER = 0x0C928991         # grass batch instance (16 bytes, GTA V's grassInstanceList layout): u16[3]
                                  # position in the batch box, normal x/y, colour rgb, scale, ao; not drawn yet


def _fast_matrices():
    """Instance lists hold up to tens of thousands of 64-byte records; the generic PSO decoder makes a dict of
    every field of each (~0.25 ms an instance, most of a whole-map index build). Arrays of records that start
    with the matrix come back as one (n, 12) float array instead. pres_decode imports the decoder as the
    top-level module pso_decode (next to psolib.pso_decode): every loaded copy is patched."""
    import rpf9_fs  # noqa: F401  (loads the decoders)
    for mod in [m for k, m in list(sys.modules.items()) if k == 'pso_decode' or k.endswith('.pso_decode')]:
        cls = getattr(mod, 'Pso', None)
        if cls is None or getattr(cls, '_fast_matrices', False):
            continue
        cls.elements = _matrix_elements(mod, cls.elements)
        cls._fast_matrices = True


def _matrix_elements(pd, generic):
    def elements(self, start, count, spec):
        if start is not None and spec is not None and count and pd.base_type(spec.member[2]) == pd.T_STRUCT:
            cache = self.__dict__.setdefault('_matrix_structs', {})
            eref = spec.member[4]
            size = cache.get(eref)
            if size is None:
                size = 0
                sdef = self.structs.get(eref)
                if sdef is not None and sdef['size'] % 4 == 0:
                    for m in sdef['members']:
                        name, off, mtype, _, ref = struct.unpack('<IIHHI', m)
                        if name == MATRIX_MEMBER and off == 0 and pd.base_type(mtype) == pd.T_FIXED_ARRAY and ref == 3:
                            size = sdef['size']
                        elif name == GRASS_MEMBER and off == 0 and sdef['size'] == 16:
                            size = -16
                cache[eref] = size
            if size > 0:
                a = np.frombuffer(self.data, np.float32, count * size // 4, start).reshape(count, size // 4)
                return np.ascontiguousarray(a[:, :12])
            if size < 0:                  # grass: the raw records (most of the decode time otherwise)
                return np.frombuffer(self.data, np.uint8, count * -size, start).reshape(count, -size)
        return generic(self, start, count, spec)
    return elements


def _worker_init():
    import rpf9_fs
    _W['browser'] = rpf9_fs.Browser()
    _W['names'] = preview.load_pso_names()
    _W['decode'] = rpf9_fs.decode_json
    _fast_matrices()


def _write_json(path, value):
    """Written beside the target and moved over it, so a failure never leaves half a file."""
    with open(path + '.part', 'w', encoding='utf-8') as f:
        json.dump(value, f)
    os.replace(path + '.part', path)


def _vec(v, n=3):
    v = list(v or [])
    return [float(x) for x in (v + [0.0] * n)[:n]]


def _read(job):
    """One member -> a compact, picklable summary (or None)."""
    path, version = job
    try:
        node = _W['browser'].resolve(path)
        data = node.archive.read(node.entry)
        if version == 4:
            res = rpf9_model.Resource(data, node.entry.system_size)
            return ('dict', path, [(nh, i) for i, (nh, _) in enumerate(rpf9_model.resource_drawables(res, 4))
                                   if nh is not None])
        if version == TEXTS_ONLY and openvi_signs.TEXTS_BYTES not in data:
            return None
        # the raw decoded tree: decoded_object's JSON-safe copy cuts every list at 2000 items (big maps lost
        # entities and instances) and costs a pass over every value
        d = _W['decode'](data, _W['names'], node.entry.system_size)
        if not isinstance(d, dict):
            return None
        if version == 74:
            out = []
            for a in d.get('Archetypes', []):
                try:
                    out.append((num(a['0x8bfb6095']), _vec(a.get('0xd9ef8236')), _vec(a.get('0xe78aa618')),
                                float(a.get('0xbf74dfa7', 100.0))))
                except Exception:
                    pass
            return ('arch', path, out)
        ents, texts = [], []
        for e in d.get('0xccab9307', []) or []:
            if not isinstance(e, dict) or 'position' not in e:
                continue
            t = openvi_signs.entity_texts(e) if e.get('0xf17e7f28') else None
            if t:
                texts.append([num(e.get('0xa023a02c', 0)), _vec(e['position']), t])
            if version == TEXTS_ONLY:
                continue
            ents.append((_vec(e['position']), _vec(e.get('Rotation', [0, 0, 0, 1]), 4),
                         float(e.get('0x9ca32637', 1.0)), float(e.get('0x10fb7c42', 1.0)),
                         float(e.get('0xbf74dfa7', -1)), float(e.get('0xca974bcd', 0.0)),
                         int(e.get('0xa687ac89', 0)), LOD_LEVELS.get(num(e.get('0x6c8f1715', 0)), 0),
                         int(e.get('0xd89231bd', -1)), num(e.get('0xa023a02c', 0)), num(e.get('0xc8a7b90a', 0)),
                         int(e.get('0x3c852527', 0)), int(e.get('0x84799847', -1))))
        if version == TEXTS_ONLY:
            return ('texts', path, texts) if texts else None
        inst = []
        for i in ((d.get('0x9920dc29') or {}).get('0xd3af3360') or []):
            if not isinstance(i, dict):
                continue
            items = i.get('0x1c080bb9')
            if isinstance(items, np.ndarray):          # _fast_matrices
                mats = items
            else:
                mats = []
                for item in items or []:
                    rows = item.get('0x7ee6cc43') if isinstance(item, dict) else None
                    if rows and len(rows) >= 3:
                        mats.append([float(x) for r in rows[:3] for x in (list(r) + [0, 0, 0, 0])[:4]])
            if len(mats):
                inst.append((num(i.get('0xa023a02c', 0)), num(i.get('0xc8a7b90a', 0)), float(i.get('0xbf74dfa7', -1)), mats))
        return ('map', path, {'name': d.get('name'), 'parents': list(d.get('0x75d16adf') or []), 'parent': d.get('0x6c0f9c8c'),
                              'id': d.get('0x8bfb6095'), 'pids': list(d.get('0x86aab4bf') or []),
                              'min': _vec(d.get('0x1c75bcf1')), 'max': _vec(d.get('0x6d074437')),
                              'ents': ents, 'inst': inst, 'texts': texts, 'grass': _grass_batches(d)})
    except Exception as ex:                      # one bad member must not stop the index
        return ('error', path, repr(ex))


def _box(path):
    """(path, bbMin, bbMax) of a model member's finest LOD, from its vertices (or None)."""
    try:
        node = _W['browser'].resolve(path)
        res = rpf9_model.Resource(node.archive.read(node.entry), node.entry.system_size)
        lo, hi = None, None
        for _, draw in rpf9_model.resource_drawables(res, node.entry.resource_version)[:1]:
            for lod, _, _, mesh in rpf9_model.drawable_meshes(res, draw):
                if lod or not len(mesh.positions):
                    continue
                q = np.asarray(mesh.positions, np.float32)
                lo = q.min(0) if lo is None else np.minimum(lo, q.min(0))
                hi = q.max(0) if hi is None else np.maximum(hi, q.max(0))
        return None if lo is None else (path, [float(v) for v in lo], [float(v) for v in hi])
    except Exception:
        return None


def _grass_batches(d):
    """Grass batches of a map (instance_placement maps): [(archetype name, bbMin, bbMax, scale min, scale max,
    lodDist, fade start, fade end, orient to terrain, records)]. A batch ('0x9920dc29' -> '0xf3773dd', GTA V's
    CGrassInstanceListDef) has its box '0x6eceba6e', scale range '0xa0664ee6', lodDist '0xbf74dfa7', fade start /
    end '0x8419a4aa' / '0xc0156d12', orient-to-terrain '0xc72adefa' and 16-byte records '0x1c080bb9'."""
    out = []
    for b in ((d.get('0x9920dc29') or {}).get('0xf3773dd') or []):
        a = b.get('0x1c080bb9') if isinstance(b, dict) else None
        if not isinstance(a, np.ndarray) or not len(a):
            continue
        box = b.get('0x6eceba6e') or {}
        sr = list(b.get('0xa0664ee6') or [1.0, 1.0]) + [1.0, 1.0]
        lod = float(b.get('0xbf74dfa7', 100.0) or 100.0)
        end = float(b.get('0xc0156d12', 0.0) or 0.0) or lod
        start = min(float(b.get('0x8419a4aa', 0.0) or 0.0), end)
        out.append((num(b.get('0xa023a02c', 0)), _vec(box.get('min')), _vec(box.get('max')), float(sr[0]), float(sr[1]),
                    lod, start, end, float(b.get('0xc72adefa', 0.0) or 0.0), a.tobytes()))
    return out


GRASS_MAGIC = 0x31535247              # 'GRS1'
GRASS_HEAD = struct.Struct('<IIIIQQ32x')   # magic, version, batches, 0, records, table offset (64 bytes)
# batch: bbMin 3f, bbMax 3f, scale min / max, fade start / end, lodDist, orient, model i, count I, first record Q
GRASS_BATCH = struct.Struct('<12fiIQ')


class GrassWriter:
    """<index>.grass: a 64-byte head, the batches' 16-byte records, then the batch table (64 bytes each)."""

    def __init__(self, path):
        self.path, self.f = path, open(path + '.part', 'wb')
        self.f.write(b'\0' * GRASS_HEAD.size)
        self.table, self.records = [], 0

    def add(self, batch, model):
        name, lo, hi, s0, s1, lod, start, end, orient, raw = batch
        n = len(raw) // 16
        self.table.append(GRASS_BATCH.pack(*lo, *hi, s0, s1, start, end, lod, orient, model, n, self.records))
        self.f.write(raw)
        self.records += n

    def close(self):
        at = GRASS_HEAD.size + self.records * 16
        self.f.write(b''.join(self.table))
        self.f.seek(0)
        self.f.write(GRASS_HEAD.pack(GRASS_MAGIC, 1, len(self.table), 0, self.records, at))
        self.f.close()
        os.replace(self.path + '.part', self.path)
        return len(self.table), self.records


def _overlaps(mn, mx, area):
    return mn[0] <= area[1][0] and mx[0] >= area[0][0] and mn[1] <= area[1][1] and mx[1] >= area[0][1]


class World:
    def __init__(self, bridge):
        self.bridge = bridge
        self.global_names = None          # joaat -> (path, -1) for named model members everywhere
        self.box_index = None             # hashed-name map models by their box (hashed_boxes)
        self.members = {}                 # path -> (node, bytes) small LRU
        self.imposter_table = None
        self.order = []
        self.pool = None
        self.fonts = None                 # openvi_signs.Fonts
        self.placed = None                # model_names()
        self.kits = None                  # vehicle_kit()
        self.marsh = None                 # marsh_water()
        self.atlas_ids = None             # in_atlases()

    def workers(self):
        if self.pool is None:
            self.pool = multiprocessing.get_context('spawn').Pool(WORKERS, initializer=_worker_init)
        return self.pool

    def read_all(self, jobs, what):
        out, t0, errors = [], time.time(), 0
        for k, r in enumerate(self.workers().imap_unordered(_read, jobs, chunksize=8)):
            if r is not None and r[0] == 'error':
                errors += 1
            elif r is not None:
                out.append(r)
            if k % 2000 == 1999:
                log('%s: %d / %d (%.0fs)' % (what, k + 1, len(jobs), time.time() - t0))
        log('%s: %d read, %d errors, %.1fs' % (what, len(jobs), errors, time.time() - t0))
        return out

    # --- global model names --------------------------------------------------------------------
    def names(self):
        if self.global_names is None:
            index = self.bridge.search_index()
            out = {}
            for path, entry in index.rows:
                if entry.resource_version not in (2, 3):
                    continue
                label = path.rsplit('/', 1)[-1]
                if label.startswith('#'):
                    continue
                key = joaat(label)
                if key not in out or entry.resource_version == 2:
                    out[key] = (path, -1)
            self.global_names = out
        return self.global_names

    # --- models without a name ------------------------------------------------------------------
    def hashed_boxes(self, pool):
        """Map models stored under a hashed file name (#...) can't be found by their archetype's name: some
        whole buildings (sn_42_structure_apt2b) are such a member. Their boxes, to match archetype boxes
        against (cached; ~580 members under /map/)."""
        if self.box_index is not None:
            return self.box_index
        path = os.path.join(CACHE_DIR, 'hashed_boxes.json')
        boxes = None
        if os.path.exists(path):
            with open(path, encoding='utf-8') as f:
                d = json.load(f)
            if d.get('version') == CACHE_VERSION:
                boxes = d['boxes']
        if boxes is None:
            jobs = [p for p, e in self.bridge.search_index().rows
                    if e.resource_version in (2, 3) and '/map/' in p and p.rsplit('/', 1)[-1].startswith('#')]
            t0 = time.time()
            boxes = [b for b in pool.imap_unordered(_box, jobs, chunksize=4) if b]
            log('hashed model boxes: %d of %d members, %.0fs' % (len(boxes), len(jobs), time.time() - t0))
            os.makedirs(CACHE_DIR, exist_ok=True)
            with open(path, 'w', encoding='utf-8') as f:
                json.dump({'version': CACHE_VERSION, 'boxes': boxes}, f)
        index = {}
        for p, lo, hi in boxes:
            index.setdefault(tuple(round(v) for v in lo + hi), []).append((lo + hi, p))
        self.box_index = index
        return index

    def by_box(self, arch):
        """(path, -1) of the hashed-name model whose box is the archetype's (within 5 cm), or None."""
        if arch is NO_ARCH or not self.box_index:
            return None
        want = list(arch[0]) + list(arch[1])
        for b, p in self.box_index.get(tuple(round(v) for v in want), ()):
            if max(abs(x - y) for x, y in zip(b, want)) < 0.05:
                return (p, -1)
        return None

    # --- district extents (sampled once) -------------------------------------------------------
    def districts(self):
        path = os.path.join(CACHE_DIR, 'districts.json')
        if os.path.exists(path):
            with open(path, encoding='utf-8') as f:
                d = json.load(f)
            if d.get('version') == CACHE_VERSION:
                return d['districts']
        groups = {}
        for p, entry in self.bridge.search_index().rows:
            if entry.resource_version == 73 and ENV_PREFIX in p:
                groups.setdefault('/'.join(p.split('/')[:DISTRICT_DEPTH]), []).append(p)
        rng = random.Random(1)
        jobs, owner = [], {}
        for g, paths in groups.items():
            for p in rng.sample(paths, min(DISTRICT_SAMPLES, len(paths))):
                jobs.append((p, 73)); owner[p] = g
        ext = {}
        for kind, p, info in self.read_all(jobs, 'district extents'):
            if kind != 'map' or info['min'] == info['max']:
                continue
            g = ext.setdefault(owner[p], [[1e18, 1e18], [-1e18, -1e18]])
            for a in range(2):
                g[0][a] = min(g[0][a], info['min'][a]); g[1][a] = max(g[1][a], info['max'][a])
        out = {g: {'maps': len(groups[g]), 'min': e[0], 'max': e[1]} for g, e in ext.items()}
        os.makedirs(CACHE_DIR, exist_ok=True)
        with open(path, 'w', encoding='utf-8') as f:
            json.dump({'version': CACHE_VERSION, 'districts': out}, f)
        return out

    # --- area index ----------------------------------------------------------------------------
    def build(self, tile, gpath, with_city=True):
        t0 = time.time()
        rows = self.bridge.search_index().rows
        # several terrain tiles can be joined with ';' (one area, one index)
        tiles = tuple(t.strip().rstrip('/') + '/' for t in tile.split(';') if t.strip())
        jobs = [(p, e.resource_version) for p, e in rows
                if p.startswith(tiles) and e.resource_version in (73, 74, 4)]
        results = self.read_all(jobs, 'tile')
        maps = [(p, info) for kind, p, info in results if kind == 'map']
        lo, hi = [1e18, 1e18], [-1e18, -1e18]
        for _, info in maps:
            for e in info['ents']:
                for a in range(2):
                    lo[a] = min(lo[a], e[0][a]); hi[a] = max(hi[a], e[0][a])
        for _, info in maps:
            for _, _, _, mats in info['inst']:
                for m in mats:
                    for a in range(2):
                        v = float(m[a * 4 + 3])        # numpy float32 is not JSON serializable
                        lo[a] = min(lo[a], v); hi[a] = max(hi[a], v)
        area = ([lo[0], lo[1]], [hi[0], hi[1]])
        wide = ([lo[0] - AREA_MARGIN, lo[1] - AREA_MARGIN], [hi[0] + AREA_MARGIN, hi[1] + AREA_MARGIN])
        used = []
        if with_city and maps:
            picked = [g for g, d in self.districts().items() if _overlaps(d['min'], d['max'], wide)]
            used = sorted(picked)
            log('districts over the area:', ', '.join(g.rsplit('/', 2)[-2] + '/' + g.rsplit('/', 1)[-1] for g in used))
            prefixes = tuple(g + '/' for g in picked)
            jobs = [(p, e.resource_version) for p, e in rows
                    if e.resource_version in (73, 74, 4) and p.startswith(prefixes)]
            extra = self.read_all(jobs, 'districts')
            for kind, p, info in extra:
                if kind == 'map' and not _overlaps(info['min'], info['max'], wide):
                    continue
                results.append((kind, p, info))
            maps = [(p, info) for kind, p, info in results if kind == 'map']
        self.save_texts(self.key(tile), [t for _, info in maps for t in info['texts']])
        return self.assemble(tile, results, maps, area, used, t0, gpath)

    # --- whole map ------------------------------------------------------------------------------
    def build_all(self, bpath, gpath):
        """The index of every terrain tile and every environment district, written straight to bpath.

        build() keeps every map's summary until the end (about 5 GB for four tiles). This one packs each map
        into its 84-byte records as it arrives, writes the instances to the file's tail at once, and links
        parents / fills lodDists over the packed arrays afterwards, so memory stays near the size of the
        entity records (~250 MB) plus the worker processes."""
        t0 = time.time()
        rows = self.bridge.search_index().rows
        terrain = 'levels/levels/americas/map/terrain/'
        wanted = [(p, e.resource_version) for p, e in rows
                  if e.resource_version in (73, 74, 4) and (p.startswith(terrain) or ENV_PREFIX in p)]
        pool = multiprocessing.get_context('spawn').Pool(ALL_WORKERS, initializer=_worker_init)
        try:
            # archetypes and drawable dictionaries first: the maps' model names resolve against them
            archetypes, dict_models = {}, {}
            side = [j for j in wanted if j[1] != 73]
            for k, r in enumerate(pool.imap_unordered(_read, side, chunksize=16)):
                if r and r[0] == 'arch':
                    for aid, bmin, bmax, lod in r[2]:
                        archetypes[aid] = (bmin, bmax, lod)
                elif r and r[0] == 'dict':
                    for nh, i in r[2]:
                        dict_models.setdefault(nh, (r[1], i))
                if (k + 1) % 5000 == 0:
                    log('all: archetypes / dictionaries %d / %d (%.0fs)' % (k + 1, len(side), time.time() - t0))
            glob = self.names()
            self.hashed_boxes(pool)
            models, model_index = [], {}

            def model_of(name, arch=NO_ARCH):
                where = dict_models.get(name) or glob.get(name) or self.by_box(arch)
                if where is None:
                    return -1
                m = model_index.get(where)
                if m is None:
                    m = model_index[where] = len(models)
                    models.append({'path': where[0], 'drawable': where[1], 'name': '%08x' % name})
                return m

            jobs = [j for j in wanted if j[1] == 73]
            texts = []
            packed, n_inst, errors = [], 0, 0      # packed: (path, name, parent names, records f32 (n, 21), parentIndex)
            ipath = bpath + '.inst'
            grass = GrassWriter(gpath)
            with open(ipath, 'wb') as fi:
                for k, r in enumerate(pool.imap_unordered(_read, jobs, chunksize=8)):
                    if not r or r[0] != 'map':
                        errors += r is not None and r[0] == 'error'
                        continue
                    _, path, info = r
                    ents = info['ents']
                    texts += info['texts']
                    rec = np.zeros((len(ents), 21), np.float32)
                    ri = rec.view(np.int32)
                    pidx = np.full(len(ents), -1, np.int32)
                    pmap = np.zeros(len(ents), np.int32)
                    for i, e in enumerate(ents):
                        pos, rot, sxy, sz, lod, child, kids, level, pi, name, aid = e[:11]
                        arch = archetypes.get(aid, NO_ARCH)
                        if lod <= 0:
                            lod = arch[2]
                        rec[i, 0:3] = pos; rec[i, 3:7] = rot; rec[i, 7] = sxy; rec[i, 8] = sz
                        rec[i, 9] = lod; rec[i, 10] = child; rec[i, 11:14] = arch[0]; rec[i, 14:17] = arch[1]
                        ri[i, 17] = model_of(name, arch); ri[i, 18] = kids; ri[i, 19] = level; ri[i, 20] = -1
                        pidx[i] = pi; pmap[i] = max(0, e[12])
                    packed.append((path, info['name'], info['parents'], rec, (pidx, pmap)))
                    buf = []
                    for name, aid, lod, mats in info['inst']:
                        arch = archetypes.get(aid, NO_ARCH)
                        m = model_of(name, arch)
                        if lod <= 0:
                            lod = arch[2] if arch[2] > 0 else 150.0
                        for mat in mats:
                            buf.append(INSTANCE.pack(*mat, lod, *arch[0], *arch[1], m))
                    if buf:
                        fi.write(b''.join(buf)); n_inst += len(buf)
                    for g in info.get('grass') or ():
                        grass.add(g, model_of(g[0]))
                    if (k + 1) % 10000 == 0:
                        log('all: maps %d / %d, %d entities so far (%.0fs)'
                            % (k + 1, len(jobs), sum(len(x[3]) for x in packed), time.time() - t0))
        finally:
            pool.terminate(); pool.join()
        n_grass_batches, n_grass = grass.close()
        self.save_texts('all', texts)
        # global order: maps sorted by path (as build() does), then parents linked over the packed records
        packed.sort(key=lambda x: x[0])
        base, by_name, total = [], {}, 0
        for i, x in enumerate(packed):
            base.append(total); total += len(x[3])
            if x[1] is not None:
                by_name.setdefault(x[1], i)
        with_parent = 0
        pcl_all = []
        # parentIndex indexes the entities of parents[0x84799847] (the parent map list's own order; not always the
        # first map). Where that map keeps its LODs as instances (batch LODs) the index is an instance's: those
        # children stay roots and get the distance band.
        for i, (_, _, parents, rec, (pidx, pmap)) in enumerate(packed):
            ri = rec.view(np.int32)
            pcl = np.zeros(len(rec), np.float32)
            for u in np.unique(pmap[pidx >= 0]) if (pidx >= 0).any() else ():
                pm = by_name.get(parents[u]) if u < len(parents) else None
                if pm is None or not len(packed[pm][3]):
                    continue
                first = packed[pm][3]
                fk = first.view(np.int32)[:, 18]
                ok = (pidx >= 0) & (pmap == u) & (pidx < len(first))
                q = np.where(ok, pidx, 0)
                ok &= fk[q] > 0
                d2 = (first[q, 0] - rec[:, 0]) ** 2 + (first[q, 1] - rec[:, 1]) ** 2
                ok &= d2 < np.maximum(first[q, 10] * 1.5, 150.0) ** 2
                ri[ok, 20] = base[pm] + q[ok]
                pcl[ok] = first[q[ok], 10]
                with_parent += int(ok.sum())
            pcl_all.append(pcl)
        resolved = 0
        lo, hi = np.full(3, 1e18), np.full(3, -1e18)
        default = np.array([DEFAULT_LOD_DIST.get(l, 150.0) for l in range(8)], np.float32)
        with open(bpath, 'wb') as f:
            for (_, _, _, rec, _), pcl in zip(packed, pcl_all):
                if not len(rec):
                    continue
                ri = rec.view(np.int32)
                lod, child = rec[:, 9], rec[:, 10]
                dl = default[np.clip(ri[:, 19], 0, 7)]
                lod[:] = np.where(lod > 0, lod, np.where((ri[:, 20] >= 0) & (pcl > 0), pcl, dl))
                lod[:] = np.where(lod > 0, lod, dl)
                lod[:] = np.where((child > 0) & (lod <= child), np.maximum(child * 2.0, dl), lod)
                resolved += int((ri[:, 17] >= 0).sum())
                lo = np.minimum(lo, rec[:, :3].min(0)); hi = np.maximum(hi, rec[:, :3].max(0))
                f.write(rec.tobytes())
            with open(ipath, 'rb') as fi:
                while True:
                    chunk = fi.read(64 << 20)
                    if not chunk:
                        break
                    f.write(chunk)
        os.remove(ipath)
        if not total:
            lo, hi = np.zeros(3), np.ones(3)
        head = {'tile': 'all', 'version': CACHE_VERSION, 'models': models, 'entities': total,
                'instances': n_inst, 'with_parent': with_parent, 'resolved': resolved, 'maps': len(packed),
                'districts': ['all'], 'area': [[-2048.0, -2048.0], [2048.0, 2048.0]],   # home: the city centre
                'min': [float(v) for v in lo], 'max': [float(v) for v in hi], 'seconds': round(time.time() - t0, 1),
                'grass_batches': n_grass_batches, 'grass_instances': n_grass}
        log('all: %d grass batches, %d grass instances' % (n_grass_batches, n_grass))
        log('all: %d maps (%d errors), %d entities (%d with a parent, %d with a model), %d instances, %d models, %.0fs'
            % (len(packed), errors, total, with_parent, resolved, n_inst, len(models), time.time() - t0))
        return head

    @staticmethod
    def link_parents(i, info, maps, by_name, base):
        """[(global parent index or -1, parent childLodDist)] for the entities of map i.

        parentIndex is only certain when it indexes the first parent map to an entity with children within
        its childLodDist of the child (terrain tiles: all of them; city: about a third). City maps list up
        to ~10 parent maps and the index often falls outside all of them; guessing the nearest parent links
        children to the wrong parent, which leaves holes when that parent hands over. So uncertain children
        stay roots, and the viewer applies the distance band (lodDist / childLodDist) to them instead."""
        ents = info['ents']
        out = [(-1, 0.0)] * len(ents)
        parents = info['parents']
        if not parents or not any(e[8] >= 0 for e in ents):
            return out
        for k, e in enumerate(ents):
            pi, u = e[8], max(0, e[12])         # parentIndex into parents[0x84799847]
            pm = by_name.get(parents[u]) if u < len(parents) else None
            if pm is None or pi < 0:
                continue
            first = maps[pm][1]['ents']
            if pi < len(first) and first[pi][6] > 0:
                dx, dy = first[pi][0][0] - e[0][0], first[pi][0][1] - e[0][1]
                if dx * dx + dy * dy < max(first[pi][5] * 1.5, 150.0) ** 2:
                    out[k] = (base[pm] + pi, first[pi][5])
        return out

    def assemble(self, tile, results, maps, area, districts, t0, gpath):
        archetypes, dict_models = {}, {}
        for kind, p, info in results:
            if kind == 'arch':
                for aid, bmin, bmax, lod in info:
                    archetypes[aid] = (bmin, bmax, lod)
            elif kind == 'dict':
                for nh, i in info:
                    dict_models.setdefault(nh, (p, i))
        glob = self.names()
        self.hashed_boxes(self.workers())
        models, model_index = [], {}

        def model_of(name, arch=NO_ARCH):
            where = dict_models.get(name) or glob.get(name) or self.by_box(arch)
            if where is None:
                return -1
            m = model_index.get(where)
            if m is None:
                m = model_index[where] = len(models)
                models.append({'path': where[0], 'drawable': where[1], 'name': '%08x' % name})
            return m

        maps.sort(key=lambda m: m[0])
        base, by_name, total = [], {}, 0
        for i, (_, info) in enumerate(maps):
            base.append(total); total += len(info['ents'])
            if info['name'] is not None:
                by_name.setdefault(info['name'], i)
        records, instances, with_parent, resolved = [], [], 0, 0
        grass = GrassWriter(gpath)
        lo, hi = [1e18] * 3, [-1e18] * 3
        for i, (_, info) in enumerate(maps):
            parent_of = self.link_parents(i, info, maps, by_name, base)
            for k, e in enumerate(info['ents']):
                pos, rot, sxy, sz, lod, child, kids, level, pi, name, aid = e[:11]
                parent, parent_child_lod = parent_of[k]
                with_parent += parent >= 0
                arch = archetypes.get(aid, NO_ARCH)
                if lod <= 0:
                    lod = arch[2]
                if lod <= 0:
                    lod = parent_child_lod if parent >= 0 else 0
                if lod <= 0:
                    lod = DEFAULT_LOD_DIST.get(level, 150.0)
                if child > 0 and lod <= child:      # a parent must outlast its hand-over distance (SLOD4 roots)
                    lod = max(child * 2.0, DEFAULT_LOD_DIST.get(level, 150.0))
                m = model_of(name, arch)
                resolved += m >= 0
                for a in range(3):
                    lo[a] = min(lo[a], pos[a]); hi[a] = max(hi[a], pos[a])
                records.append(ENTITY.pack(*pos, *rot, sxy, sz, lod, child, *arch[0], *arch[1], m, kids, level, parent))
            for name, aid, lod, mats in info['inst']:
                arch = archetypes.get(aid, NO_ARCH)
                m = model_of(name, arch)
                if lod <= 0:
                    lod = arch[2] if arch[2] > 0 else 150.0
                for mat in mats:
                    instances.append(INSTANCE.pack(*mat, lod, *arch[0], *arch[1], m))
            for g in info.get('grass') or ():
                grass.add(g, model_of(g[0]))
        if not records:
            lo, hi = [0, 0, 0], [1, 1, 1]
        head = {'tile': tile, 'version': CACHE_VERSION, 'models': models, 'entities': len(records),
                'instances': len(instances), 'with_parent': with_parent, 'resolved': resolved, 'maps': len(maps),
                'districts': [g.rsplit('/', 1)[-1] for g in districts],
                'area': [area[0], area[1]], 'min': lo, 'max': hi, 'seconds': round(time.time() - t0, 1)}
        head['grass_batches'], head['grass_instances'] = grass.close()
        log('index: %d maps, %d entities (%d with a parent, %d with a model), %d instances, %d models, %.0fs'
            % (len(maps), len(records), with_parent, resolved, len(instances), len(models), time.time() - t0))
        return head, b''.join(records) + b''.join(instances)

    def tiles(self):
        """Terrain tile folders with their area (from the name: n01_e01_n04_e04 = rows n01..n04, columns
        e01..e04 of 512 m) and how many maps each has."""
        pre = 'levels/levels/americas/map/terrain/'
        count = {}
        for p, e in self.bridge.search_index().rows:
            if p.startswith(pre) and e.resource_version == 73:
                t = p[len(pre):].split('/', 1)[0]
                count[t] = count.get(t, 0) + 1
        out = []
        for t, n in sorted(count.items()):
            m = re.fullmatch(r'([ns])(\d+)_([ew])(\d+)_([ns])(\d+)_([ew])(\d+)', t)
            if not m:
                continue
            def span(side, a, b):
                a, b = int(a), int(b)
                return ((a - 1) * 512.0, b * 512.0) if side in 'ne' else (-b * 512.0, -(a - 1) * 512.0)
            y0, y1 = span(m.group(1), m.group(2), m.group(6))
            x0, x1 = span(m.group(3), m.group(4), m.group(8))
            out.append({'name': pre + t, 'min': [x0, y0], 'max': [x1, y1], 'maps': n})
        return out

    # --- sign texts ------------------------------------------------------------------------------
    @staticmethod
    def key(tile):
        if ';' in tile:                    # several tiles: one cache named after their folders
            return 'tiles__' + '+'.join(t.strip().rstrip('/').rsplit('/', 1)[-1] for t in tile.split(';') if t.strip())
        return tile.strip().strip('/').replace('/', '__')

    @staticmethod
    def save_texts(key, texts):
        """<key>.texts.json: [[archetype name, position, texts]] of the entities with texts (openvi_signs)."""
        os.makedirs(CACHE_DIR, exist_ok=True)
        _write_json(os.path.join(CACHE_DIR, key + '.texts.json'), {'version': TEXTS_VERSION, 'texts': texts})

    def texts(self, key):
        """The sign texts for an index: its own file, the whole map's, or (whole map only) read from the maps now, for
        an index built before the texts were kept."""
        for k in dict.fromkeys((key, 'all')):
            try:
                with open(os.path.join(CACHE_DIR, k + '.texts.json'), encoding='utf-8') as f:
                    d = json.load(f)
                if d.get('version') == TEXTS_VERSION:
                    return d['texts']
            except (OSError, ValueError):
                pass
        if key != 'all':
            return []
        jobs = [(p, TEXTS_ONLY) for p, e in self.bridge.search_index().rows if e.resource_version == 73]
        pool = multiprocessing.get_context('spawn').Pool(ALL_WORKERS, initializer=_worker_init)
        t0 = time.time()
        try:
            texts = [t for r in pool.imap_unordered(_read, jobs, chunksize=64) if r and r[0] == 'texts' for t in r[2]]
        finally:
            pool.terminate(); pool.join()
        log('sign texts: %d entities, %.0fs' % (len(texts), time.time() - t0))
        self.save_texts(key, texts)
        return texts

    def font_paths(self):
        """The sign fonts' files, from a cache file: finding them takes the index of every name (600 MB), which the
        loader processes must not each build."""
        cache = os.path.join(CACHE_DIR, 'fonts.json')
        try:
            with open(cache, encoding='utf-8') as f:
                return json.load(f)
        except (OSError, ValueError):
            pass
        paths = openvi_signs.Fonts.find(self.bridge.search_index().rows)
        os.makedirs(CACHE_DIR, exist_ok=True)
        _write_json(cache, paths)
        return paths

    def vehicle_kit(self, path):
        """The materials and colour sets of a vehicle prop (openvi_vehicles.build), or None."""
        if self.kits is None:
            self.kits = {}
            try:
                self.kits = openvi_vehicles.load(os.path.join(CACHE_DIR, 'vehicle_props.json'), self.bridge.browser,
                                                 lambda: self.bridge.search_index().rows)
            except Exception as ex:       # grey boats are better than no map
                log('vehicle props:', repr(ex))
        name = path.rsplit('/', 1)[-1]
        try:
            code = bytes.fromhex(name[1:]) if name.startswith('#') else rpf9_namehash.name_hash(name)
        except ValueError:
            return None
        return self.kits.get(code[::-1].hex()) or self.kits.get(code.hex())

    def add_colour_sets(self, head, bpath):
        """Spreads the colour sets of vehicle props over their entities, by position: the map does not say which one
        an entity shows. Like the signs, each set is a model of its own (its 'sign' is the set's number)."""
        try:
            models, n = head['models'], head['entities']
            sets = {i: len(k['sets']) for i, m in enumerate(models) if 'sign' not in m for k in [self.vehicle_kit(m['path'])]
                    if k and len(k['sets']) > 1}
            if not sets or not n:
                return
            rec = np.memmap(bpath, np.float32, 'r', shape=(n, ENTITY.size // 4))
            of = np.asarray(rec[:, 17]).view(np.int32)
            taken, made = {e for e, _ in head['signs']}, {}
            for e in np.nonzero(np.isin(of, list(sets)))[0]:
                m, at = int(of[e]), np.round(np.asarray(rec[e, :3]) * 100).astype(np.int64)
                k = int((at[0] * 73856093 ^ at[1] * 19349663 ^ at[2] * 83492791) >> 7) % sets[m]
                if not k or int(e) in taken:
                    continue
                if (m, k) not in made:
                    made[m, k] = len(models)
                    models.append(dict(models[m], sign=str(k)))
                head['signs'].append([int(e), made[m, k]])
            log('vehicle props: %d models with colour sets, %d more models' % (len(sets), len(made)))
        except Exception as ex:
            log('vehicle props:', repr(ex))

    def add_signs(self, key, head, bpath):
        """Gives every entity with texts a model of its own: the same drawable plus its texts ('sign'). head['signs']
        lists (entity, model) for the viewer; the index file keeps the plain models."""
        head['signs'] = []
        try:
            texts = self.texts(key)
            models, n = head['models'], head['entities']
            if not texts or not n:
                return
            self.font_paths()                   # written before the loaders ask for it
            rec = np.memmap(bpath, np.float32, 'r', shape=(n, ENTITY.size // 4))
            names = np.array([int(m['name'], 16) for m in models] + [0], np.uint32)
            pos = np.array([t[1] for t in texts], np.float32)
            # candidates by x first (a hash of the rounded value would miss neighbours)
            order = np.argsort(rec[:, 0], kind='stable')
            xs = np.asarray(rec[:, 0])[order]
            a, b = np.searchsorted(xs, pos[:, 0] - 0.01), np.searchsorted(xs, pos[:, 0] + 0.01, 'right')
            made, used = {}, set()
            for i, (name, _, t) in enumerate(texts):
                for e in order[a[i]:b[i]]:
                    r = rec[e]
                    m = int(r[17:18].view(np.int32)[0])
                    if m < 0 or int(names[m]) != name or int(e) in used or np.abs(r[1:3] - pos[i, 1:3]).max() > 0.01:
                        continue
                    k = (m, json.dumps(t))
                    if k not in made:
                        made[k] = len(models)
                        models.append(dict(models[m], sign=k[1]))
                    head['signs'].append([int(e), made[k]])
                    used.add(int(e))
                    break
            log('signs: %d of %d entities with texts placed, %d models' % (len(head['signs']), len(texts), len(made)))
        except Exception as ex:           # the map without its texts is better than no map
            log('signs:', repr(ex))

    def tile(self, tile, rebuild=False):
        head, blob = self.tile_index(tile, rebuild)
        self.add_signs(self.key(tile), head, head['file'])
        self.add_colour_sets(head, head['file'])
        openvi_interiors.add(self, head, head['file'], CACHE_DIR, ENTITY, log)
        openvi_lights.add(self, head, head['file'], CACHE_DIR, log)
        return head, blob

    def tile_index(self, tile, rebuild):
        os.makedirs(CACHE_DIR, exist_ok=True)
        key = self.key(tile)
        jpath, bpath = os.path.join(CACHE_DIR, key + '.json'), os.path.join(CACHE_DIR, key + '.bin')
        gpath = os.path.join(CACHE_DIR, key + '.grass')
        if not rebuild and os.path.exists(jpath) and os.path.exists(bpath) and os.path.exists(gpath):
            try:
                with open(jpath, encoding='utf-8') as f:
                    head = json.load(f)
            except ValueError:            # cut short by an interrupted build: index again
                head = {}
            if head.get('version') == CACHE_VERSION:
                head['cached'] = True
                head['file'] = bpath          # the viewer maps the file: no copy of it here or in the reply
                head['grass_file'] = gpath
                return head, b''
        if tile.strip() == 'all':          # the whole map: built straight into its file
            head = self.build_all(bpath + '.part', gpath)
            os.replace(bpath + '.part', bpath)
            _write_json(jpath, head)
            head['file'] = bpath; head['grass_file'] = gpath
            return head, b''
        try:
            head, blob = self.build(tile, gpath)
        finally:                          # the workers hold ~200 MB each: let them go once the index is built
            if self.pool is not None:
                self.pool.terminate(); self.pool.join(); self.pool = None
        with open(bpath, 'wb') as f:
            f.write(blob)
        del blob
        _write_json(jpath, head)
        head['file'] = bpath; head['grass_file'] = gpath
        return head, b''

    # --- one drawable --------------------------------------------------------------------------
    def member(self, path):
        if path in self.members:
            self.order.remove(path); self.order.append(path)
            return self.members[path]
        node = self.bridge.browser.resolve(path)
        item = (node, node.archive.read(node.entry))
        self.members[path] = item; self.order.append(path)
        while len(self.order) > 6:
            self.members.pop(self.order.pop(0))
        return item

    def shared(self):
        """The table of textures that are copies of others (pairs of u64: id, the id that is in an atlas) and the images
        NOISES, one after the other, each with its smaller sizes."""
        browser = self.bridge.browser
        node = browser.resolve(SAME_TEXTURES)
        data = bytes(node.archive.read(node.entry))
        count = struct.unpack_from('<I', data, 4)[0]
        if data[:4] != b'EDUP' or len(data) < 8 + 16 * count:
            raise ValueError('unexpected layout of ' + SAME_TEXTURES)
        out, head = [data[8:8 + 16 * count]], []
        node = browser.resolve(GRAPHICS)
        data = node.archive.read(node.entry)
        found = dict(rpf9_texture.parse_dictionary(data, node.entry.system_size))
        for h in NOISES:
            t = found[h]
            levels = [bytes(x) for x in rpf9_texture.read_texture(data, t)[0]]
            head.append({'width': t.width, 'height': t.height, 'dxgi': t.dxgi, 'levels': [len(x) for x in levels]})
            out += levels
        return {'same': count, 'noise': head}, b''.join(out)

    def rooms(self):
        """The rooms of the interiors and what their timecycle modifiers change: head 'mods' [{'name', 'v': {setting: value}}];
        binary 20 floats a room: 3 x 4 matrix world -> interior, its box, two indices into mods (-1: none)."""
        import openvi_timecycle
        rows, names = openvi_interiors.rooms(self, CACHE_DIR, log)
        wanted = sorted(set(names[:, :2].ravel().tolist()) - {0})
        mods = openvi_timecycle.modifiers(self.bridge.browser, [p for p, e in self.bridge.search_index().rows], wanted)
        at = {h: i for i, h in enumerate(mods)}
        out = np.zeros((len(rows), 20), np.float32)
        out[:, :18] = rows
        out[:, 18:] = [[at.get(a, -1), at.get(b, -1)] for a, b in names[:, :2].tolist()]
        return {'rooms': len(out), 'mods': [{'name': n, 'v': v} for n, v in mods.values()]}, out.tobytes()

    def water(self):
        """The world's water map: how much light water scatters and loses per metre (BC6H, rgb). Four images: scattering
        and extinction in 4 m texels (WATER_ROWS, zero where the game has no tile), then both in 32 m texels."""
        browser = self.bridge.browser

        def blocks(name):
            node = browser.resolve(WATER_TILES + name)
            data = node.archive.read(node.entry)
            return {h: rpf9_texture.read_texture(data, t)
                    for h, t in rpf9_texture.parse_dictionary(data, node.entry.system_size)}

        def flat(x):
            while isinstance(x, (list, tuple)):      # slices, then mips
                x = x[0]
            return np.frombuffer(bytes(x), np.uint8)

        first, last = WATER_ROWS
        fine = [np.zeros(((last - first) * 32, 32 * 32, 16), np.uint8) for _ in range(2)]
        names = (joaat('waterfog'), joaat('waterfog2'))
        found = 0
        for n in range(first * 32, last * 32):
            h = rpf9_namehash.name_hash('waterfogatlas-%d' % n)
            try:
                tile = blocks('#' + (h.hex() if isinstance(h, bytes) else '%016x' % h))
            except (LookupError, OSError, ValueError):
                continue
            y, x = (n // 32 - first) * 32, n % 32 * 32
            for image, name in zip(fine, names):
                image[y:y + 32, x:x + 32] = flat(tile[name])[:16384].reshape(32, 32, 16)
            found += 1
        coarse = [flat(next(iter(blocks(name).values())))[:512 * 1056] for name in ('waterfogatlas_gfb', 'waterfogatlas_gfb2')]
        return {'tiles': found, 'width': 32 * 128, 'height': (last - first) * 128, 'top': 24576.0 - first * 512}, \
            b''.join(a.tobytes() for a in fine + coarse)

    def marsh_water(self, path, drawable):
        """Where a far marsh water tile's near tiles lie, relative to it (n x 3), or None: from the whole map's index. Most far
        tiles have no name that tells what they are ('#...' members): the links of the map do. Worked out once, then kept."""
        if self.marsh is None:
            self.marsh = {}
            kept = os.path.join(CACHE_DIR, 'replies', 'marsh.json')
            try:
                stamp = [MARSH_VERSION, os.stat(os.path.join(CACHE_DIR, 'all.json')).st_mtime_ns]
                with open(kept, encoding='utf-8') as f:
                    d = json.load(f)
                if d['stamp'] == stamp:
                    self.marsh = {tuple(k): np.array(v, np.float32) for k, v in d['tiles']}
                    return self.marsh.get((path, drawable))
            except (OSError, ValueError, KeyError):
                pass
            try:
                with open(os.path.join(CACHE_DIR, 'all.json'), encoding='utf-8') as f:
                    head = json.load(f)
                near = np.array([m['path'].endswith('_waterveg') for m in head['models']])
                records = np.memmap(os.path.join(CACHE_DIR, 'all.bin'), '<f4', mode='r', shape=(head['entities'], ENTITY.size // 4))
                pos, ints = np.array(records[:, :3]), records.view('<i4')
                model, parent = np.array(ints[:, 17]), np.array(ints[:, 20])
                del records, ints
                owner = {}                              # one placement speaks for a model
                for i in np.flatnonzero((model >= 0) & near[model]):
                    up = parent[i]
                    while up >= 0:                      # every far tile above it
                        m = head['models'][model[up]] if model[up] >= 0 else None
                        if m and owner.setdefault((m['path'], m['drawable']), up) == up:
                            self.marsh.setdefault((m['path'], m['drawable']), []).append(pos[i] - pos[up])
                        up = parent[up]
                self.marsh = {p: np.array(v, np.float32) for p, v in self.marsh.items()}
                os.makedirs(os.path.dirname(kept), exist_ok=True)
                with open(kept + '.%d' % os.getpid(), 'w', encoding='utf-8') as f:
                    json.dump({'stamp': stamp, 'tiles': [[list(k), v.round(3).tolist()] for k, v in self.marsh.items()]}, f)
                os.replace(kept + '.%d' % os.getpid(), kept)
            except (OSError, ValueError, KeyError) as ex:
                log('marsh water:', repr(ex))
        return self.marsh.get((path, drawable))

    def model_names(self):
        """{name: [(path, drawable)]} of the models placed on the map, from the whole map's index ({} without one)."""
        if self.placed is None:
            self.placed = {}
            try:
                with open(os.path.join(CACHE_DIR, 'all.json'), encoding='utf-8') as f:
                    for m in json.load(f)['models']:
                        name = m['path'].rsplit('/', 1)[-1]
                        if m['drawable'] >= 0:
                            name += ':' + m['name']
                        self.placed.setdefault(name, []).append((m['path'], m['drawable']))
            except (OSError, ValueError, KeyError):
                pass
        return self.placed

    def sign_samples(self, path):
        """The texts the map puts on this model, the different ones first seen (see openvi_signs), up to 200."""
        name = path.rsplit('/', 1)[-1]
        try:
            want = int(name[1:], 16) & 0xFFFFFFFF if name.startswith('#') else joaat(name)
            out = []
            for n, _, t in self.texts('all'):
                if n == want and t not in out:
                    out.append(t)
                    if len(out) >= 200:
                        break
            return out
        except Exception as ex:
            log('sign samples:', repr(ex))
            return []

    def in_atlases(self, texture):
        """Whether a texture id is in the game's data/ttdb/*.ttpf atlases, under itself or the id it is a copy of."""
        if self.atlas_ids is None:
            ids, same = [np.zeros(0, '<u8')], {}
            try:
                for path in glob.glob(os.path.join(glob.escape(rpf9_fs.GAME), 'data', 'ttdb', '**', '*.ttpf'), recursive=True):
                    with open(path, 'rb') as f:
                        head = f.read(32)
                        if head[:4] != b'RDS5':
                            continue
                        f.seek(struct.unpack_from('<I', head, 16)[0] * 256)
                        head = f.read(16)
                        if head[:4] != b'ETPF':
                            continue
                        n = struct.unpack_from('<I', head, 8)[0]
                        f.seek(n * 16, 1)
                        ids.append(np.frombuffer(f.read(n * 8), '<u8'))
                node = self.bridge.browser.resolve(SAME_TEXTURES)
                data = bytes(node.archive.read(node.entry))
                same = dict(np.frombuffer(data, '<u8', offset=8, count=2 * struct.unpack_from('<I', data, 4)[0]).reshape(-1, 2).tolist())
            except (OSError, ValueError, KeyError, struct.error) as ex:
                log('atlas ids:', repr(ex))
                ids = ids[:1]
            self.atlas_ids = np.unique(np.concatenate(ids)), same
        ids, same = self.atlas_ids
        if not len(ids):
            return True                          # unknown: leave everything as it is
        for t in (texture, same.get(texture, texture)):
            i = np.searchsorted(ids, np.uint64(t))
            if i < len(ids) and int(ids[i]) == t:
                return True
        return False

    def far_model_without_texture(self, path, textures_of):
        """The near model of a *_batchlod whose colour texture the game does not ship (16 of 10583, mostly wall art), if
        the near model's own colour textures are there; else None."""
        if not path.endswith(BATCH_LOD):
            return None

        def colours(p):
            node, data = self.member(p)
            res = rpf9_model.Resource(data, node.entry.system_size)
            return [t[k] for _, d in rpf9_model.resource_drawables(res, node.entry.resource_version)[:1]
                    for level, model, geometry, _ in rpf9_model.drawable_meshes(res, d) if level == 0
                    for t in (textures_of(res, d, model, geometry),) for k in (0xC8E8C282, PAINT_BASE) if k in t]
        try:
            if all(self.in_atlases(t) for t in colours(path)):
                return None
            near = colours(path[:-len(BATCH_LOD)])
            return path[:-len(BATCH_LOD)] if near and all(self.in_atlases(t) for t in near) else None
        except (OSError, ValueError, KeyError, struct.error) as ex:      # no near model: the far one stays
            log('far model', path, repr(ex))
            return None

    def imposters(self):
        """Pictures of the far plants: hash of the plant's name (no "_imposter") -> (centre x, y, z, radius, up axis, three textures of 8 x 8
        views: depth / coverage / luma, normal, chroma / roughness / leafiness)."""
        if self.imposter_table is None:
            self.imposter_table = {}
            try:
                node = self.bridge.browser.resolve(IMPOSTER_TABLE)
                data = bytes(node.archive.read(node.entry))
                for i in range(struct.unpack_from('<H', data, 0x38)[0]):
                    k, _, x, y, z, r, axis, a, b, c = struct.unpack_from('<QQ4fQ3Q', data, 0x40 + 64 * i)
                    self.imposter_table[k] = (x, y, z, r, axis, a, b, c)
            except Exception as error:
                print('imposter table: %r' % error, file=sys.stderr)
        return self.imposter_table

    def imposter_mesh(self, path):
        """x_imposter: the file holds blank unit cards; the game draws one card a plant, turned to the camera, with the
        pictures of the table on it. Here: that card, its corners in the texture coordinates."""
        name = path.rsplit('/', 1)[-1]
        found = self.imposters().get(int.from_bytes(rpf9_namehash.name_hash(name[:-len("_imposter")]), "little")) if name.endswith('_imposter') else None
        if not found:
            return None
        x, y, z, r, axis, *tex = found
        corners = [(-1, -1), (1, -1), (1, 1), (-1, 1)]
        blob = np.array([(x + r * a, y, z + r * b) for a, b in corners], '<f4').tobytes() + \
            np.array([(0, -1, 0)] * 4, '<f4').tobytes() + np.array(corners, '<f4').tobytes() + \
            np.array([0, 1, 2, 2, 3, 0], '<u4').tobytes()
        part = {'vertices': 4, 'triangles': 2, 'uv': True, 'imposter': True, 'diffuse': '%016x' % tex[0],
                'normals': ['%016x' % tex[1]], 'mats': ['%016x' % tex[2]], 'material': [x, y, z, r, float(axis)] + [0.0] * 11,
                'bytes': len(blob)}
        return {'parts': [part], 'lod': 0}, blob

    def mesh(self, path, drawable_index, lod, textures_of, smooth_normals, sign=None, detail=False, standins=False):
        """{parts}, blob in the mesh command's format, for one drawable at the nearest available LOD. detail (the
        model viewer) adds what the parts are made of; standins keeps the models the main view does not draw."""
        card = self.imposter_mesh(path)
        if card:
            return card
        path = self.far_model_without_texture(path, textures_of) or path
        node, data = self.member(path)
        sign = json.loads(sign) if sign else None
        colour_set, sign = (sign, None) if isinstance(sign, int) else (0, sign)
        version = node.entry.resource_version
        res = rpf9_model.Resource(data, node.entry.system_size)
        drawables = rpf9_model.resource_drawables(res, version)
        if not drawables:
            return {'parts': [], 'lod': -1}, b''
        _, drawable = drawables[max(0, drawable_index) if drawable_index < len(drawables) else 0]
        by_lod = {}
        for level, model, geometry, mesh in rpf9_model.drawable_meshes(res, drawable):
            by_lod.setdefault(level, []).append((model, geometry, mesh))
        if not by_lod:
            return {'parts': [], 'lod': -1}, b''
        level = min(by_lod, key=lambda l: (abs(l - lod), l))
        palettes = {}
        info, blob = [], bytearray()
        hidden = 0
        boards = 0                              # 'signs' geometries so far: the n-th shows the n-th text
        for model, geometry, mesh in by_lod[level]:
            main_view = bool(res.data[model + 0x34] & MAIN_VIEW)
            if not main_view and not standins:
                hidden += 1
                continue
            if shader_hash(res, drawable, model, geometry) == openvi_signs.SIGNS_SHADER:
                boards += 1                     # nothing but its text shows
                uv = mesh.streams.get('texcoord0')
                if sign and boards <= len(sign) and uv is not None:
                    if self.fonts is None:
                        self.fonts = openvi_signs.Fonts(self.bridge.browser, self.font_paths())
                    normals = mesh.streams.get('normal')
                    if normals is None:
                        normals = smooth_normals(mesh.positions, mesh.triangles)
                    made = openvi_signs.sign_part(sign[boards - 1], self.fonts, mesh.positions,
                                                  np.asarray(normals)[:, :3], uv, mesh.triangles)
                    if made is not None:
                        atlas, colour, pos, nrm, st, tri = made
                        w = np.empty((len(pos), 4), np.uint8)
                        w[:] = (0,) + colour
                        part = {'vertices': len(pos), 'triangles': len(tri), 'uv': True, 'diffuse': '',
                                'sdf': '%016x' % atlas, 'weights': True, 'text': sign[boards - 1][0]}
                        start = len(blob)
                        blob += pos.tobytes() + nrm.tobytes() + st.tobytes() + w.tobytes() + tri.tobytes()
                        part['bytes'] = len(blob) - start
                        if detail:
                            part['shader'] = '%08x' % openvi_signs.SIGNS_SHADER
                        info.append(part)
                continue
            if os.environ.get('TTPF_SKIP_SHADER') and \
                    '%08x' % shader_hash(res, drawable, model, geometry) in os.environ['TTPF_SKIP_SHADER']:
                continue          # testing aid: leave out the parts of the listed shaders
            marsh = None
            if WATER_TRIM and len(mesh.positions) == 3 and len(by_lod[level]) > 1 and mesh.positions[:, 2].max() < -0.05 and \
                    shader_hash(res, drawable, model, geometry) == WATER:
                continue                  # rivers and pools: one small triangle some 3 m down, for the bounds as well
            if (WATER_TRIM or '_waterveg_slod' in path) and len(mesh.positions) == 12 and len(mesh.triangles) == 6 and \
                    shader_hash(res, drawable, model, geometry) == WATER:
                marsh = self.marsh_water(path, drawable_index)
            if marsh is not None:
                corners = np.array([[-1, -1], [1, -1], [1, 1], [-1, 1]], np.float32) * MARSH_HALF
                spots = np.repeat(marsh, 4, axis=0)
                spots[:, :2] += np.tile(corners, (len(marsh), 1))
                flat, lay = np.asarray(mesh.positions, np.float32)[:, :2], mesh.streams.get('texcoord0')
                mesh.positions, mesh.streams = spots, {'normal': np.tile(np.float32([[0, 0, 1]]), (len(spots), 1))}
                if lay is not None and len(lay) == len(flat):       # its picture of the plants lies on it as before
                    fit = np.linalg.lstsq(np.c_[flat, np.ones(len(flat))], np.asarray(lay, np.float32)[:, :2], rcond=None)[0]
                    mesh.streams['texcoord0'] = (np.c_[spots[:, :2], np.ones(len(spots))] @ fit).astype(np.float32)
                mesh.triangles = (np.array([[0, 1, 2], [0, 2, 3]]) + 4 * np.arange(len(marsh))[:, None, None]).reshape(-1, 3)
            positions = np.ascontiguousarray(mesh.positions[:, :3], dtype='<f4')
            triangles = np.ascontiguousarray(mesh.triangles, dtype='<u4').reshape(-1, 3)
            if WATER_TRIM and marsh is None and len(positions) == 12 and len(triangles) == 6 and shader_hash(res, drawable, model, geometry) == WATER:
                height = positions[triangles][:, :, 2]
                flat = np.abs(height).max(axis=1) < 1e-3        # by shape: the far tiles have no name that tells
                if flat.sum() == 2 and (height > 1e-3).all(axis=1).sum() == 2 and (height < -1e-3).all(axis=1).sum() == 2:
                    triangles = np.ascontiguousarray(triangles[flat])
            if len(triangles):
                triangles = triangles[(triangles < len(positions)).all(axis=1)]
            normals = mesh.streams.get('normal')
            normals = smooth_normals(positions, triangles) if normals is None or len(normals) != len(positions) \
                else np.ascontiguousarray(normals[:, :3], dtype='<f4')
            uvs = mesh.streams.get('texcoord0')
            has_uv = uvs is not None and len(uvs) == len(positions)
            part = {'vertices': len(positions), 'triangles': len(triangles), 'uv': has_uv}
            tex = textures_of(res, drawable, model, geometry)
            blank = tex.get(0xC8E8C282) == NO_TEXTURE and not os.environ.get('TTPF_NO_BLANK')      # (testing aid)
            tex = {k: v for k, v in tex.items() if v != NO_TEXTURE}
            weights = tint = tint_off = None
            shader = shader_hash(res, drawable, model, geometry)
            if shader == RUNTIME_IMPOSTER:
                continue
            if shader == CABLE:
                uv1, colour0 = mesh.streams.get('texcoord1'), mesh.streams.get('colour0')
                if has_uv and uv1 is not None and colour0 is not None and len(uv1) == len(colour0) == len(positions):
                    k = shader_constants(res, drawable, model, geometry, [n for n, _ in CABLE_CONSTANTS])
                    material = [x for n, size in CABLE_CONSTANTS for x in (tuple(k.get(n, ())) + (0.0,) * 3)[:size]]
                    colour0 = np.asarray(colour0, np.float32)
                    part.update(cable=True, material=[float(x) for x in material] + [0.0] * (16 - len(material)), weights=False,
                                tint=True, tangent=False, uv1=True, uv2=False, tintoff=False)
                    if 0xC8E8C282 in tex:
                        part['diffuse'] = '%016x' % tex[0xC8E8C282]
                    if detail:
                        part['shader'], part['mask'] = '%08x' % shader, res.data[model + 0x34]
                    data = positions.tobytes() + normals.tobytes() + b''.join(
                        np.ascontiguousarray(a[:, :2], dtype='<f4').tobytes() for a in (uvs, uv1)) + \
                        np.clip(np.round(colour0 * 255), 0, 255).astype(np.uint8).tobytes() + triangles.tobytes()
                    part['bytes'] = len(data)
                    info.append(part)
                    blob += data
                continue
            one = shader_constants(res, drawable, model, geometry, ONE_LAYER)
            value = lambda n, d: float(one.get(n, (d,))[0])
            decal, opacity = DECAL_MARK in one or COLOUR_OPACITY in one, value(COLOUR_OPACITY, 1.0)
            relief = 0.0
            if shader in RELIEF_DECALS or shader in TERRAIN_DECALS:
                decal = True
            if decal or shader in TWO_LAYER_DECALS or shader in (EDGE_BLEND, WET_PATCH):
                relief = min(max(value(RELIEF_OPACITY, 1.0), 0.0), 1.0)
            if decal and max(opacity, relief) <= 0:
                continue                      # only wetness
            colour1 = mesh.streams.get('colour1')
            if shader == WATER:
                k = shader_constants(res, drawable, model, geometry, (WATER_SCATTER, WATER_EXTINCT) + WATER_TINTS)
                tints = [k.get(n, (1.0,) * 4) for n in WATER_TINTS]
                if any(tuple(t) != (1.0,) * 4 for t in tints):         # scum: its texture, blended by its alpha
                    if max(tints[1]) <= 0 or WATER_COLOUR not in tex or not has_uv:
                        continue                                       # an oil film: only reflections
                    tex, decal = {0xC8E8C282: tex[WATER_COLOUR]}, True
                    part['fade'] = True
                else:
                    if (marsh is not None or '_waterveg' in path) and has_uv and WATER_COLOUR in tex and PLANT_COLOUR in tex:
                        part['diffuse'], part['masktex'] = '%016x' % tex[PLANT_COLOUR], '%016x' % tex[WATER_COLOUR]
                    tex, one, part['water'] = {}, {}, True
                    part['material'] = [x / 1000 for x in k.get(WATER_SCATTER, (0.0,) * 3)] + \
                        [x / 1000 for x in k.get(WATER_EXTINCT, (0.0,) * 3)] + [0.0] * 10
            flow_tex = None
            if shader in FLOW_CONSTANTS:
                k = shader_constants(res, drawable, model, geometry, [n for n, _ in FLOW_CONSTANTS[shader]])
                part['flow'] = [x for n, size in FLOW_CONSTANTS[shader] for x in (tuple(k.get(n, ())) + (0.0,) * 4)[:size]]
                part['flow'] += [0.0] * (63 - len(part['flow'])) + [3.0 if shader == FLOW_FALL else 2.0]
                sway = shader_constants(res, drawable, model, geometry, FLOW_SWAY)
                often, fast, far = [(tuple(sway.get(n, ())) + (0.0,) * 2)[:2] for n in FLOW_SWAY]
                if shader == FLOW_WATER:                      # (its speeds share one factor, whose place the sway takes)
                    share = part['flow'][55]
                    part['flow'][16:24] = [v * share for v in part['flow'][16:24]]
                part['flow'][59:63], part['flow'][55] = [*often, fast[0], far[0]], far[1]
                part['water'], flow_tex, tex, one, decal = True, tex, {}, {}, False
            if SDF_MASK in tex:
                glyph_uv = mesh.streams.get('texcoord2')
                if glyph_uv is not None and len(glyph_uv) == len(positions):
                    uvs = glyph_uv            # its diffuse is plain sheeting, which the same layout serves
                    has_uv = part['uv'] = True
                if has_uv:
                    part['sdf'] = '%016x' % tex[SDF_MASK]
                    if 0xC8E8C282 not in tex and PAINT_BASE in tex:      # paint shaders with lettering (3e933acd)
                        tex[0xC8E8C282] = tex[PAINT_BASE]
            if shader in VEHICLE_SHADERS:                   # masks everywhere, the colour slot too
                maps = ['%016x' % tex.get(t, 0) for t in VEHICLE_MAPS]
                tex = {k: v for k, v in tex.items() if k not in PAINT_LAYERS and k != 0xC8E8C282}
                kit, colour0 = self.vehicle_kit(path), mesh.streams.get('colour0')
                if kit and colour0 is not None and len(colour0) == len(positions) and len(triangles):
                    c0 = np.clip(np.asarray(colour0, np.float32) * 255 + 0.5, 0, 255).astype(np.uint8)
                    chosen = np.array(kit['sets'][min(max(colour_set, 0), len(kit['sets']) - 1)], np.int32)
                    used, number = np.unique(chosen[np.minimum(c0[:, 3], len(chosen) - 1)], return_inverse=True)
                    weights, tint = np.full((len(positions), 4), 255, np.uint8), np.zeros((len(positions), 4), np.uint8)
                    weights[:, 1:] = c0[:, :3]                  # where it wears
                    tint[:, 3] = number.reshape(-1)             # which of the part's materials
                    part['vehicle'], part['vehiclemaps'] = [x for u in used for x in kit['mats'][u]], maps
                    if PAINT_NORMAL in tex:
                        tex[NORMAL_MAP] = tex[PAINT_NORMAL]
                    part['plain'] = True
            if 0xC8E8C282 in tex:
                part['diffuse'] = '%016x' % tex[0xC8E8C282]
                tc1 = mesh.streams.get('texcoord1')
                if OVERLAY in tex and has_uv and tc1 is not None and len(tc1) == len(positions):
                    k = shader_constants(res, drawable, model, geometry, (OVERLAY_LEVEL, OVERLAY_OPACITY, OVERLAY_MODE,
                                                                            OVERLAY_SCALE, OVERLAY_OFFSET))
                    overlay_weight = min(max(k.get(OVERLAY_LEVEL, (1,))[0] * k.get(OVERLAY_OPACITY, (1,))[0], 0), 1)
                    if overlay_weight > 0:
                        part['overlay'] = '%016x' % tex[OVERLAY]
                        part['overlaymode'] = int(k.get(OVERLAY_MODE, (0,))[0] != 0)
                        overlay_uv = (k.get(OVERLAY_SCALE, (1.0, 1.0)), k.get(OVERLAY_OFFSET, (0.0, 0.0)))
            elif all(k in tex for k in TERRAIN_LAYERS) and colour1 is not None and len(colour1) == len(positions):
                # terrain / road blend: four colour layers, one weight each (colour1.rgb, colour2.a, not
                # summing to 1), or the lookup texture's weights (rgb, and what is left to 1) where colour1.a is 0
                part['layers'] = ['%016x' % tex[k] for k in TERRAIN_LAYERS]
                part['mats'] = ['%016x' % tex.get(k, 0) for k in TERRAIN_MATERIALS]
                if BLEND_NOISE in tex:
                    part['noise'] = '%016x' % tex[BLEND_NOISE]
                byte = lambda v: np.clip(np.asarray(v, np.float32) * 255 + 0.5, 0, 255).astype(np.uint8)
                weights, tint = np.zeros((len(positions), 4), np.uint8), np.full((len(positions), 4), 255, np.uint8)
                weights[:, :3] = byte(colour1[:, :3])
                tint[:, 3] = byte(colour1[:, 3])           # 1: these weights, 0: the lookup texture's
                colour2, paint0 = mesh.streams.get('colour2'), mesh.streams.get('colour0')
                if colour2 is not None and len(colour2) == len(positions):
                    weights[:, 3] = byte(colour2[:, 3])
                if paint0 is not None and len(paint0) == len(positions):
                    tint[:, :3], tint_off = byte(paint0[:, :3]), byte(paint0[:, 3])
                part['terrain'] = terrain_constants(shader_constants(res, drawable, model, geometry, TERRAIN_CONSTANTS))
                if TINT_TEXTURE in tex and max(part['terrain'][16:20]) > 0:
                    part['tinttex'] = '%016x' % tex[TINT_TEXTURE]
            elif PAINT_BASE in tex and colour1 is not None and len(colour1) == len(positions) and \
                    len(mesh.streams.get('colour0', ())) == len(positions) and \
                    (two := two_layer_constants(shader_constants(res, drawable, model, geometry, TWO_LAYER.values()),
                                                PAINT_GRIME in tex)) is not None:
                # two-layer material (standard_2lyr*), as the game's shader does it. colour1.r times the mask blends
                # layer 1 over layer 0, each on the UV set its constants name; the palette colours each layer by its
                # own amount (entry colour0.b, or colour1.a), and dirt lies over both by colour0.a
                count = 2 + sum(t[0] in tex for t in MORE_TEXTURES) if os.environ.get('TTPF_LAYERS') != '2' else 2    # testing aid
                k = shader_constants(res, drawable, model, geometry, [*TWO_LAYER.values()] + [n for l in MORE_LAYERS for n in l.values()])
                part['layers'] = ['%016x' % tex.get(t, 0) for t in PAINT_LAYERS + (PAINT_GRIME,)]
                part['paint'], part['twolayer'] = True, two
                colour0 = np.asarray(mesh.streams['colour0'], np.float32)
                colour1 = np.asarray(colour1, np.float32)
                byte = lambda v: np.clip(v * 255 + 0.5, 0, 255).astype(np.uint8)
                weights, tint = np.full((len(positions), 4), 255, np.uint8), np.full((len(positions), 4), 255, np.uint8)
                weights[:, 0], tint[:, 3], tint_off = byte(colour1[:, 0]), byte(colour0[:, 3]), byte(colour1[:, 1])
                if PALETTE in tex:
                    if tex[PALETTE] not in palettes:
                        palettes[tex[PALETTE]] = drawable_palette(res, drawable, tex[PALETTE])
                    pal = palettes[tex[PALETTE]]
                    if pal is not None:
                        first = [k.get(TWO_LAYER[n], (1.0,))[0] == 1 for n in ('first0', 'first1')]
                        if count > 2:          # any layer may take either colour: the shader picks
                            first = [True, False]
                        for rgb, own in ((weights[:, 1:], first[0]), (tint[:, :3], first[1])):
                            rgb[:] = _palette_tint(pal, colour0, 2) if own else _palette_tint(pal, colour1, 3)
                        part['palette'] = True
                        if two[18] > 0:        # the material maps are only needed for their hold on the palette
                            if two[16] > 0 and PAINT_MATERIAL0 in tex:
                                part['noise'] = '%016x' % tex[PAINT_MATERIAL0]
                            if two[17] > 0 and PAINT_MATERIAL1 in tex:
                                part['tinttex'] = '%016x' % tex[PAINT_MATERIAL1]
                if count > 2:
                    # colour1.r runs through all the layers: which two meet, and how far; a mask per transition
                    part['mats'] = ['%016x' % tex.get(t, 0) for l in MORE_TEXTURES for t in (l[0], l[1])]
                    part['matmaps'] = ['%016x' % tex.get(l[3], 0) for l in MORE_TEXTURES]
                    own = [k.get(TWO_LAYER[n], (1.0,))[0] == 1 for n in ('first0', 'first1')]
                    two += layered_constants(k, own, count)
                if shader in (EDGE_BLEND, WET_PATCH) and colour0[:, 3].min() < 0.98:
                    part['valpha'] = part['fade'] = True     # transition strip: colour0.a fades it out, not dirt
                    two[3] = 0.0
                if shader in TWO_LAYER_DECALS:
                    part['adecal'] = True
            elif all(k in tex for k in PAINT_LAYERS) or (PAINT_BASE in tex and PAINT_LAYERS[1] in tex):
                # building / prop material: clean paint, weathered paint (by the weathering mask; missing = clean
                # only) and a fourth layer, the grime / base material, mixed in by colour1.r. The paint takes its
                # colour from the drawable's palette, entry colour0.b.
                mask = '%016x' % tex[PAINT_LAYERS[2]] if PAINT_LAYERS[2] in tex else '0'
                weathered = PAINT_LAYERS[1] if mask != '0' else PAINT_BASE
                part['layers'] = ['%016x' % tex[PAINT_BASE], '%016x' % tex[weathered], mask,
                                  '%016x' % tex.get(PAINT_GRIME, 0)]
                part['paint'] = True
                w = np.zeros((len(positions), 4), np.uint8)
                w[:, 1:] = 255
                if PAINT_GRIME in tex and colour1 is not None and len(colour1) == len(positions):
                    w[:, 0] = np.clip(np.asarray(colour1, np.float32)[:, 0] * 255 + 0.5, 0, 255).astype(np.uint8)
                colour0 = mesh.streams.get('colour0')
                if PALETTE in tex and colour0 is not None and len(colour0) == len(positions):
                    if tex[PALETTE] not in palettes:
                        palettes[tex[PALETTE]] = drawable_palette(res, drawable, tex[PALETTE])
                    pal = palettes[tex[PALETTE]]
                    if pal is not None:
                        w[:, 1:] = _palette_tint(pal, colour0)
                        part['palette'] = True
                if shader_hash(res, drawable, model, geometry) in (EDGE_BLEND, WET_PATCH) and colour0 is not None and \
                        len(colour0) == len(positions):
                    # transition strip: colour0.a fades it out towards the surface it blends into; it takes the grime
                    # slot (these strips have no grime)
                    a = np.asarray(colour0, np.float32)[:, 3]
                    if a.min() < 0.98:
                        w[:, 0] = np.clip(a * 255 + 0.5, 0, 255).astype(np.uint8)
                        part['valpha'] = part['fade'] = True
                if shader_hash(res, drawable, model, geometry) == LAYERED_DECAL:
                    part['adecal'] = True
                weights = w
            elif SIGN_MASK in tex:
                # sign shaders keep their only texture here (an alpha-only mask the atlas cannot decode yet: the
                # viewer then leaves the part out instead of drawing a blank grey board)
                part['diffuse'] = '%016x' % tex[SIGN_MASK]
            elif PAINT_BASE in tex:
                # building / prop material without the weathering set: the base paint layer stands in for the diffuse
                part['diffuse'] = '%016x' % tex[PAINT_BASE]
            if weights is None and 'layers' not in part and PALETTE in tex:
                # plain diffuse shaders take the palette colour too (their textures are grey)
                colour0 = mesh.streams.get('colour0')
                if colour0 is not None and len(colour0) == len(positions):
                    if tex[PALETTE] not in palettes:
                        palettes[tex[PALETTE]] = drawable_palette(res, drawable, tex[PALETTE])
                    pal = palettes[tex[PALETTE]]
                    if pal is not None:
                        weights = np.zeros((len(positions), 4), np.uint8)
                        weights[:, 1:] = _palette_tint(pal, colour0)
                        part['palette'] = True
                        if blank and 'diffuse' not in part and 'sdf' not in part and not decal:
                            part['plain'] = True        # plain white times the palette: merged far models (batchlod)
            if shader == CLOTH and weights is None and 'diffuse' not in part and path.rsplit('/', 1)[-1] in CLOTHS:
                weights = np.zeros((len(positions), 4), np.uint8)
                weights[:, 1:] = CLOTHS[path.rsplit('/', 1)[-1]]
                part['palette'] = part['plain'] = True
            second = [float(x) for x in one.get(SECOND_COLOUR, (1.0,) * 3)[:3]]
            if ('diffuse' in part or 'plain' in part) and 'layers' not in part and PALETTE_MASKED in one and \
                    (part.get('palette') or value(PALETTE_SHARPEN, 0) > 0 and min(second) < 1):
                part['tintmask'] = [value(PALETTE_MASKED, 0), value(PALETTE_SHARPEN, 0)]
                if part['tintmask'][0] > 0 and MATERIAL_MASK in tex:
                    part['masktex'] = '%016x' % tex[MATERIAL_MASK]
            # what the viewer's shader takes besides: second colour (linear), normal strength, terrain decal blend (low,
            # high, power, 1 on / 2 on with the texture's alpha), its paint (amount, gain, keeps colour, by alpha),
            # opacity, cut-out
            more = [x / 12.92 if x <= 0.04045 else ((x + 0.055) / 1.055) ** 2.4 for x in second] + \
                [value(NORMAL_STRENGTH, 1.0), 0.0, 1.0, 1.0, 0.0, 0.0, 1.0, 0.0, 0.0, opacity,
                 float(shader in CUTOUTS), relief, 0.0]
            # a decal without colours: relief alone
            bare = decal and relief > 0 and has_uv and NORMAL_MAP in tex and \
                not any(n in part for n in ('diffuse', 'layers', 'sdf', 'water'))
            if any(n in one for n in FOLIAGE):
                more[13] = 2.0
                more[4:7] = [value(n, d) for n, d in zip(FOLIAGE_EDGE, (0.0, 0.0, 0.0))]
            if shader in TERRAIN_DECALS and ('diffuse' in part or bare):
                more[4:12] = [value(TD_LOW, 0.0), value(TD_HIGH, 1.0), 1 + 19 * value(TD_SHARP, 0.0),
                              1.0 if value(TD_IGNORE_ALPHA, 1.0) else 2.0, value(TD_AMOUNT, 0.0),
                              value(TD_GAIN, 1.0), value(TD_KEEPS_COLOUR, 0.0), value(TD_BY_ALPHA, 0.0)]
                if MATERIAL_MASK in tex:
                    part['tintmask'], part['masktex'] = [1.0, 0.0], '%016x' % tex[MATERIAL_MASK]
            if ('diffuse' in part and 'sdf' not in part and 'layers' not in part) or 'twolayer' in part or 'terrain' in part:
                fine = detail_constants(res, drawable, model, geometry, 'terrain' in part, 4 if 'mats' in part and 'twolayer' in part else 2 if 'twolayer' in part else 1)
                if fine is not None and has_uv:
                    part['detail'] = fine
                    if 'twolayer' in part:     # their mask and layer number
                        for i, (slot, name) in enumerate((('noise', PAINT_MATERIAL0), ('tinttex', PAINT_MATERIAL1))):
                            if min(fine[16 + 4 * i], fine[17 + 4 * i]) < 0 and name in tex:
                                part[slot] = '%016x' % tex[name]
                    elif 'terrain' not in part and min(fine[16], fine[17]) < 0:
                        if MATERIAL_MASK in tex:
                            part['masktex'] = '%016x' % tex[MATERIAL_MASK]
                        else:
                            del part['detail']
            if more != [1.0] * 4 + [0.0, 1.0, 1.0, 0.0, 0.0, 1.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0] and \
                    ('diffuse' in part or 'twolayer' in part or 'plain' in part or bare):
                part['material'] = more
            if bare:
                part['fade'] = True
            if ('diffuse' in part or bare) and 'layers' not in part:
                # colour0.a: the opacity of decals (tyre marks, stains, chalk, leaf litter), always drawn blended.
                # Other parts use it for something else (dirt): fading them by it leaves holes.
                colour0 = mesh.streams.get('colour0')
                if colour0 is not None and len(colour0) == len(positions):
                    a = np.asarray(colour0, np.float32)[:, 3]
                    if 'overlay' in part:
                        # the overlay's weight (not an opacity)
                        if weights is None:
                            weights = np.full((len(positions), 4), 255, np.uint8)
                        weights[:, 0] = np.clip(a * overlay_weight * 255 + 0.5, 0, 255).astype(np.uint8)
                    elif OVERLAY not in tex and (decal or a.min() < 0.98):
                        if weights is None:
                            weights = np.full((len(positions), 4), 255, np.uint8)
                        weights[:, 0] = np.clip(a * 255 + 0.5, 0, 255).astype(np.uint8)
                        part['valpha'] = True
                        part['fade'] = decal
            if decal and not bare and not any(n in part for n in ('diffuse', 'layers', 'sdf')):
                continue
            if flow_tex is not None:
                # colour0.a: opacity; colour0.b: palette entry; colour2.r: foam
                colour0, colour2 = mesh.streams.get('colour0'), mesh.streams.get('colour2')
                weights = np.full((len(positions), 4), 255, np.uint8)
                tint = np.zeros((len(positions), 4), np.uint8)
                if colour0 is not None and len(colour0) == len(positions):
                    weights[:, 0] = np.clip(np.asarray(colour0, np.float32)[:, 3] * 255 + 0.5, 0, 255).astype(np.uint8)
                    pal = None
                    if PALETTE in flow_tex:
                        if flow_tex[PALETTE] not in palettes:
                            palettes[flow_tex[PALETTE]] = drawable_palette(res, drawable, flow_tex[PALETTE])
                        pal = palettes[flow_tex[PALETTE]]
                    if pal is not None:
                        weights[:, 1:] = _palette_tint(pal, colour0)
                if colour2 is not None and len(colour2) == len(positions):
                    # .g, .b: how far it sways along the normal and the tangent
                    tint[:, :3] = np.clip(np.asarray(colour2, np.float32)[:, :3] * 255 + 0.5, 0, 255).astype(np.uint8)
                if shader == FLOW_FALL and has_uv:
                    if 0xC8E8C282 in flow_tex:
                        part['diffuse'] = '%016x' % flow_tex[0xC8E8C282]
                    if FLOW_TEXTURE1 in flow_tex:
                        part['overlay'] = '%016x' % flow_tex[FLOW_TEXTURE1]
            if ('diffuse' in part or 'plain' in part) and METAL_MAP in tex and shader != CLOTH and not decal and not any(n in part for n in ('layers', 'sdf', 'water')):
                part['metalmap'] = '%016x' % tex[METAL_MAP]
            if 'twolayer' in part and not part.get('fade') and PAINT_GLOSS0 in tex and PAINT_GLOSS1 in tex:
                part['metalmap'], part['metalmap1'] = '%016x' % tex[PAINT_GLOSS0], '%016x' % tex[PAINT_GLOSS1]
            if 'layers' not in part and 'water' not in part and 'flow' not in part and has_uv and (GLOW_MAP in tex or shader in GLOW_SHADERS):
                how, k = GLOW_SHADERS.get(shader), shader_constants(res, drawable, model, geometry, (*GLOW.values(), *GLOW_PLAIN, GLOW_SIGN))
                one = lambda name, default: k.get(GLOW[name], (default,))[0]
                if how == 'plain' and 0xC8E8C282 in tex:
                    part['glowmap'] = '%016x' % tex[0xC8E8C282]
                    part['glow'] = [*k.get(GLOW_PLAIN[1], (1, 1, 1)), k.get(GLOW_PLAIN[0], (0,))[0], 1, 1, 1, 0, 0, 1, 0, -1]
                elif how == 'sign' and 'diffuse' in part:                  # (some carry 10 million: held to a lit panel's)
                    part['glowmap'] = part['diffuse']
                    part['glow'] = [1, 1, 1, min(k.get(GLOW_SIGN, (0,))[0], 2000), 1, 1, 1, 0, 0, 1, 0, -1]
                elif GLOW['colour'] in k and GLOW_MAP in tex:
                    part['glowmap'] = '%016x' % tex[GLOW_MAP]
                    part['glow'] = [*k[GLOW['colour']][:3], one('strength', 0), *k.get(GLOW['power'], (1, 1, 1))[:3], one('view', 0),
                                    round(one('uv', 0)), *k.get(GLOW['turn'], (1, 0))[:2], one('day', -1)]
                if 'glow' in part and not (np.isfinite(part['glow']).all() and max(part['glow'][3], part['glow'][11]) > 0):
                    del part['glow'], part['glowmap']
            part['weights'] = weights is not None
            part['tint'] = tint is not None
            nmaps = [flow_tex[t] for t in (FLOW_NORMAL, FLOW_NORMAL1) if t in flow_tex] if flow_tex is not None else [] if 'sdf' in part else [tex[k] for k in TERRAIN_NORMALS] if 'layers' in part and not part.get('paint') and \
                all(k in tex for k in TERRAIN_NORMALS) else \
                [tex.get(t, tex[PAINT_NORMAL]) for t in (PAINT_NORMAL, PAINT_NORMAL1, *(l[2] for l in MORE_TEXTURES))] \
                if 'twolayer' in part and 'mats' in part and PAINT_NORMAL in tex else \
                [tex[t] for t in (PAINT_NORMAL, PAINT_NORMAL1) if t in tex] if 'twolayer' in part and PAINT_NORMAL in tex else \
                [tex[PAINT_NORMAL]] if part.get('paint') and PAINT_NORMAL in tex else \
                [tex[NORMAL_MAP]] if NORMAL_MAP in tex and ('diffuse' in part or 'layers' in part or 'plain' in part or bare) else []
            tangents = mesh.streams.get('tangent')
            tangent = None
            if nmaps and has_uv and tangents is not None and len(tangents) == len(positions):
                t = np.asarray(tangents, np.float32)
                tangent = np.zeros((len(positions), 4), np.int8)
                tangent[:, :3] = np.clip(np.round(t[:, :3] * 127), -127, 127).astype(np.int8)
                w = t[:, 3] if t.shape[1] > 3 else np.ones(len(t), np.float32)
                tangent[:, 3] = np.where(w < 0, -127, 127).astype(np.int8)
                part['normals'] = ['%016x' % h for h in nmaps]
            part['tangent'] = tangent is not None
            # terrain / road blends tile their layers on texcoord1; texcoord0 runs along road strips (markings, masks)
            uv1 = mesh.streams.get('texcoord1') if 'layers' in part or 'overlay' in part or 'flow' in part or part.get('glow', [0] * 9)[8] else None
            if uv1 is not None and (not has_uv or len(uv1) != len(positions)):
                uv1 = None
            if uv1 is not None and part.get('paint') and 'twolayer' not in part and \
                    _collapsed_area(positions, triangles, uv1) > _collapsed_area(positions, triangles, uvs):
                uv1 = None        # paint: the tiling layout is usually texcoord1; keep texcoord0 where that is worse
            if uv1 is not None and part.get('fade') and part.get('paint') and 'twolayer' not in part:
                # transition strips: their colour layers are trim sheets (horizontal bands) laid along the strip by
                # texcoord0 (U along the edge, V picking a band); texcoord1 is a flat world projection, which turns
                # the bands into combs across the strip
                uv1 = None
            if uv1 is not None and 'layers' in part and 'terrain' not in part and 'twolayer' not in part:
                # texcoord1 stretched into streaks over much of the part (grass verges, kerbs) while texcoord0 tiles
                # cleanly at a similar scale: texcoord0. (Road strips are the opposite: there texcoord0 runs along
                # the road at a far coarser scale, which the scale test keeps.)
                s1, d1 = _stretched(positions, triangles, uv1)
                if s1 > 0.1:
                    s0, d0 = _stretched(positions, triangles, uvs)
                    if s0 < s1 - 0.1 and d1 > 0 and 0.0625 < d0 / d1 < 16:
                        uv1 = None
            if uv1 is not None and 'overlay' in part and 'flow' not in part and overlay_uv != ((1.0, 1.0), (0.0, 0.0)):
                (sx, sy), (ox, oy) = overlay_uv
                uv1 = np.asarray(uv1, np.float32)[:, :2]
                uv1 = np.stack([uv1[:, 0] * sx + ox, 1 - (1 - uv1[:, 1]) * sy + oy], axis=1)
            part['uv1'] = uv1 is not None
            uv2 = mesh.streams.get('texcoord2') if 'terrain' in part and has_uv else None
            if uv2 is not None and len(uv2) != len(positions):
                uv2 = None
            part['uv2'], part['tintoff'] = uv2 is not None, tint_off is not None
            if detail:
                part['shader'] = '%08x' % shader_hash(res, drawable, model, geometry)
                part['mask'] = res.data[model + 0x34]
            info.append(part)
            start = len(blob)
            blob += positions.tobytes() + normals.tobytes()
            if has_uv:
                blob += np.ascontiguousarray(uvs[:, :2], dtype='<f4').tobytes()
            if uv1 is not None:
                blob += np.ascontiguousarray(uv1[:, :2], dtype='<f4').tobytes()
            if uv2 is not None:
                blob += np.ascontiguousarray(uv2[:, :2], dtype='<f4').tobytes()
            if weights is not None:
                blob += weights.tobytes()
            if tangent is not None:
                blob += tangent.tobytes()
            if tint is not None:
                blob += tint.tobytes()
            if tint_off is not None:
                blob += tint_off.tobytes()
                blob += b'\0' * (-len(tint_off) % 4)
            blob += triangles.tobytes()
            part['bytes'] = len(blob) - start      # lets the viewer check that it read the part as it was written
        head = {'parts': info, 'lod': level, 'lods': sorted(by_lod)}
        if detail:
            head.update(hidden=hidden, boards=boards, drawables=['%08x' % h if h is not None else '' for h, _ in drawables])
        return head, bytes(blob)
