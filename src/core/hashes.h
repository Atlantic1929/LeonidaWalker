// Hashes of shader parameters and shaders, made from tools/python_reference/openvi_world.py (their meaning is explained there).
#pragma once
#include <cstdint>
namespace hash {
constexpr uint32_t TERRAIN_LAYERS[] = {0xCE7B968E, 0xD883AA9E, 0x32B9DF09, 0x3D10F3B7};
constexpr uint32_t PAINT_BASE = 0x346394EA;
constexpr uint32_t PAINT_LAYERS[] = {0x346394EA, 0x7D4F12E2, 0x38EBCDB3};
constexpr uint32_t VEHICLE_SHADERS[] = {0xF25D4644, 0x4F1964CC, 0x570FCACE};
// the same rule on whole vehicles (Vehicles tab): body, reflector, rim, tyre, decal, cut out, number plate, far body, swinging cloth, brake disc
constexpr uint32_t VEHICLE_BODIES[] = {0x4AA38282, 0x03B27476, 0xC5CDBDD2, 0x99AD6FC9, 0x469EBE36, 0x4D2B05E7, 0x0B11A70E, 0x476AC73A, 0xE0166A30, 0xF3AD0561, 0x4DC0AC6A}, VEHICLE_FAINT = 0x4DC0AC6A;      // the last, blades at speed: as see-through as the alpha of its paint picture says
constexpr uint32_t PAINT_GRIME = 0x7485DAFB;
constexpr uint64_t NO_TEXTURE = 0x1E2C9340E14A7D07ULL;
constexpr uint32_t SIGN_MASK = 0xC19F6B45;
constexpr uint32_t PALETTE = 0x2C8D7182;
constexpr uint32_t SDF_MASK = 0xCDAB98A0;
constexpr uint32_t OVERLAY = 0x0DF47048;
constexpr uint32_t MATERIAL_MASK = 0x739E3D0D;
constexpr uint32_t PALETTE_MASKED = 0x381999F3;
constexpr uint32_t PALETTE_SHARPEN = 0x73511514;
constexpr uint32_t SECOND_COLOUR = 0xB1B16AAF;
constexpr uint32_t COLOUR_OPACITY = 0x0BC0CD58;
constexpr uint32_t DECAL_MARK = 0xC6313E07;      // only decals have it: how much one hides light that shines under it
constexpr uint32_t DECAL_BLEND_MODE = 0xBE729063;      // "decalblendmode"; 2: it hides none of that light
constexpr uint32_t TERRAIN_DECALS[] = {0xA36CF645, 0x6A36EB0A};
constexpr uint32_t TD_LOW = 0x1BCEEA11;
constexpr uint32_t TD_HIGH = 0xAED6191D;
constexpr uint32_t TD_SHARP = 0xCBC6C5B3;
constexpr uint32_t TD_IGNORE_ALPHA = 0x8F8E1D68;
constexpr uint32_t TD_AMOUNT = 0x1CAEF69A;
constexpr uint32_t TD_GAIN = 0xDB26E4DE;
constexpr uint32_t TD_KEEPS_COLOUR = 0x40D6CCD6;
constexpr uint32_t TD_BY_ALPHA = 0x236B91CA;
constexpr uint32_t RELIEF_OPACITY = 0x9DB47191;
constexpr uint32_t FOLIAGE[] = {0x376B767A, 0x6887A21A};
constexpr uint32_t FOLIAGE_GAIN = 0x377EC8CE;       // trees_*: their coverage is alpha x this, more in the coarse levels
constexpr uint32_t FOLIAGE_EDGE[] = {0x99E1491E, 0x115C0C4D, 0x3D5582BC};
constexpr uint32_t RUNTIME_IMPOSTER = 0x6E5234A1;
constexpr uint32_t CUTOUTS[] = {0xC18881F1, 0xF83635FB, 0xF489E365, 0x05E643CB, 0x5D3B9BFA, 0xB7349A95, 0x33970045, 0x4CE53879, 0xCBE2712D, 0x6F58E927};
constexpr uint32_t DETAIL_LAYERS[][6] = {{0x6022028B, 0x8FA99D25, 0x24FFD0A6, 0xA0C4E2D4, 0x5698FF22, 0xC21F39D4}, {0xEFFF27FF, 0x34EF3FBB, 0x0DDDCE62, 0xB4AC6C6F,
    0xDC4FEEE2, 0x6133483C}, {0x5E3DB9F8, 0x888447B7, 0x406C08C5, 0x91C6E7F0, 0x8A3961A2, 0xC35E27AF}, {0xB98BFBCC, 0xF467DC35, 0x3E26E044, 0x7508245E, 0xD3D4D6AB,
    0x30BF5BED}};
constexpr uint32_t DETAIL_TABLES[] = {0xA6B9E97A, 0x62083ADC, 0xAA5B8B4F, 0x51E4F291};
constexpr uint32_t TERRAIN_DETAIL[] = {0x26CC8F94, 0x18827300, 0x0750D09D, 0xF92D3456};
constexpr uint32_t TERRAIN_DETAIL_LAYER = 0xF3EC7EC9;
constexpr uint32_t TERRAIN_DETAIL_COLOUR[] = {0xC21F39D4, 0x6133483C, 0xC35E27AF, 0x30BF5BED};
// roughness the detail adds where its blue is dark, and where it is bright (halved), one pair per layer
constexpr uint32_t DETAIL_ROUGH[][2] = {{0xC5101D8D, 0x7068D742}, {0x8DBB3797, 0x587DB4AD}, {0x00615C64, 0x88A7E8B6}, {0x9A4A3781, 0x19635FAA}};
constexpr uint32_t REFLECTANCE = 0xB5FE3ACB;      // what is no metal mirrors 4 % x (1 + it)
constexpr uint32_t OVERLAY_SCALE = 0xDC50E20B;
constexpr uint32_t OVERLAY_OFFSET = 0x90F20D1D;
constexpr uint32_t OVERLAY_LEVEL = 0x3EECFE54;
constexpr uint32_t OVERLAY_OPACITY = 0x3BB5EB4C;
constexpr uint32_t OVERLAY_MODE = 0x458013DC;
constexpr uint32_t LAYERED_DECAL = 0x0B3CA885;
// every standard_2lyr*decal* but the lettering: plain, _blend, _ground, _hbb, pxm, road paint. Their opacity is colour0.a, their dirt goes by colour1.g
constexpr uint32_t TWO_LAYER_DECALS[] = {0x0B3CA885, 0x42C64B5E, 0xB637D50D, 0x4431C5C3, 0x274D56CE, 0x3A6B37E3, 0x4F0B809B, 0x617B869F, 0xCB3EA093, 0x1D2B3396, 0xDE6B843D, 0xCAAE2E10, 0x1FE85521};
constexpr uint32_t WET_PATCH = 0x617B869F;
constexpr uint32_t BLEND_NOISE = 0xC075F9B6;
constexpr uint32_t EDGE_BLEND = 0x4F0B809B;
constexpr uint32_t RELIEF_DECALS[] = {0xA36CF645, 0x70746DF0};
constexpr uint32_t WATER = 0x7F3A6AA9;
constexpr uint32_t WATER_BUCKET = 0x27A48605;          // "water_bucket": water in basins and fountains
constexpr uint32_t RIPPLE_BUMPINESS = 0xB9470B30, RIPPLE_SCALE = 0xD3CD3E65;       // "ripplebumpiness", "ripplescale" (open water: 1, 0.04)
constexpr uint32_t WATER_SCATTER = 0x2C64469D;
constexpr uint32_t WATER_EXTINCT = 0x701C8911;
constexpr uint32_t WATER_TINTS[] = {0xA479A1ED, 0xCFF4E67E};
constexpr uint32_t WATER_COLOUR = 0x27DBEFE1;
// algae, oil and dirt that float: "surfacedetailtexture0" to 2, "surfacedetailnormal0" to 2; how opaque each is and how much the mask tints; scale and turn of each; where it fades
constexpr uint32_t SCUM_COLOURS[] = {0xED176BA9, 0xDEE5CF46, 0x1F7B506C}, SCUM_NORMALS[] = {0x4983EDEF, 0x5BCB1279, 0x6DF1B6C6}, SCUM_OPAQUE = 0x222E38DB, SCUM_PLACE[] = {0xB0EAB593, 0xACB63435, 0xF82B61CE}, SCUM_NEAR = 0x75D66C81, SCUM_FAR = 0xF359FB2D;
constexpr uint64_t NO_SCUM = 0x21001FD7F5160D3D;      // the mask of water without any
constexpr uint32_t RIVER_FLOW = 0x8FC59620, RIVER_SURFACE = 0xE0548AD3;            // "flowtexture", "watersurfacemaptexture": of a tile of a river or canal
constexpr uint64_t NO_FLOW[] = {0x4EB7CDF3A0150432, 0x425031C07D5E4EA8, 0x3FB347DACE547EF9};      // the empty pictures of tiles that do not flow
constexpr uint32_t CABLE = 0x01605013;
struct Sized { uint32_t name; int size; };
constexpr Sized CABLE_CONSTANTS[] = {{0x5DF8ECDE, 3}, {0x6B1C4332, 1}, {0xF46B1C9C, 3}, {0x42C685DD, 1}, {0x25990C39, 1}, {0x7CBF8479, 1}, {0x81AFCC17, 1}};
constexpr uint32_t FLOW_WATER = 0x97596162;
constexpr uint32_t FLOW_FALL = 0x735D2DE6;
constexpr Sized FLOW_CONSTANTS_WATER[] = {{0x3A701E21, 2}, {0x1733966A, 2}, {0x582AE1CF, 1}, {0x9F6F75A5, 1}, {0x6E9D8829, 1}, {0xFCBFCA0C, 1}, {0x8BCBEFA3, 1},
    {0xF4780C34, 1}, {0x6E6B548F, 1}, {0x6EA01E5D, 1}, {0x49C93352, 1}, {0x157802BE, 1}, {0x47B9EAEC, 1}, {0x7E1C8E32, 1}, {0x3A7C52E8, 2}, {0x387F4098, 2},
    {0x27C0730D, 2}, {0x847DCFE1, 2}, {0x887274F3, 2}, {0x5D87DD32, 2}, {0xD968ECD3, 3}, {0xBF72104A, 1}, {0xA5ED2E0C, 2}, {0xDCF86FA4, 2}, {0x811C4A07, 1},
    {0x8F94725A, 1}, {0x9305E61C, 1}, {0x13CD5C98, 1}, {0x6B8AAD37, 2}, {0x1F4F11B9, 1}, {0xF6712B81, 1}, {0x2054B735, 4}, {0x1C250A16, 4}, {0x0F2E7960, 1},
    {0xFDB5D5A7, 1}, {0x368CC2A5, 1}, {0xB35AB437, 1}, {0xB1B16AAF, 3}};
constexpr Sized FLOW_CONSTANTS_FALL[] = {{0x084F0C1B, 2}, {0x67BA80E5, 2}, {0x7C109C0E, 2}, {0x7B737C76, 2}, {0x9939B037, 1}, {0x6B39026B, 1}, {0x9AE6D0E8, 1},
    {0x8B4556F3, 1}, {0xC392ACF6, 1}, {0xEB0B70E3, 1}, {0x3BED30D8, 1}, {0x2585BBCF, 1}, {0x46E27CB4, 1}, {0xDD4DD7A9, 1}, {0x41232705, 1}, {0x1D318C0F, 1},
    {0x1933D8C0, 1}, {0x9305E61C, 1}, {0x13CD5C98, 1}, {0x74A9A014, 1}, {0xE1EF07ED, 1}, {0x0A4A61FF, 1}, {0xBE4BFDD8, 1}, {0x610A8D92, 1}, {0xE8586284, 1},
    {0x775B9030, 1}, {0xF6BF0AC4, 1}, {0x6BE51F18, 1}, {0xB1B16AAF, 3}, {0xB35AB437, 1}, {0x7B7C23C8, 2}};
constexpr uint32_t FLOW_SWAY[] = {0x084B2443, 0x6908CCDD, 0xDFB14632};
constexpr uint32_t FLOW_VIEW_SHARE = 0x4C844830, FLOW_VIEW_MOST = 0x5775351A;       // thickness by viewing angle; in the places of B1B16AAF, whose weight 73511514 is 0 everywhere
// lamp lenses and windows of vehicles (lens.hlsl): their colours; the shader's numbers four by four
constexpr uint32_t LENS_SHADERS[] = {0x389206D1, 0xFA9CC069}, LENS_COLOURS = 0x2F4646CF;
constexpr Sized LENS_CONSTANTS[] = {{0x2054B735, 4}, {0x1C250A16, 4}, {0x0F2E7960, 1}, {0xFF0AF15F, 1}, {0x5775351A, 1}, {0x4C844830, 1}, {0x368CC2A5, 1}, {0x6BE51F18, 1}, {0x4FBC8325, 1}, {0x427F7EC6, 1},
    {0xF6712B81, 1}, {0x381999F3, 1}, {0xBCDFE0E9, 1}, {0xBE83217E, 1}};
constexpr uint32_t VEHICLE_SIGNS = 0x921B19E5, SIGN_BOARD = 0xEDAA0F86;      // boards for a boat's name and number, a police car's, a taxi's: nothing but the writing shows; which board it is
constexpr uint32_t NUMBER_PLATE = 0x0B11A70E, TYRE = 0x99AD6FC9, WHEEL_SHADERS[] = {TYRE, 0xC5CDBDD2};
constexpr uint32_t DIRT_MASK = 0x7BACE7BD, DIRT_RAIN = 0x84D22F74;      // on vehicles: light, medium, heavy dirt; what rain drew into it down the sides, over the top, in spots
constexpr uint32_t MASK_ONLY[] = {0xBD71BDBF, 0xFC34F08B};      // "windshield_wipermask", "vehicle_water_stencil": shapes whose only programs write a mask (where the wipers swept, where no water may be)
constexpr uint32_t LENS_OWN = 0x6ABDEE19;      // its opacity is the vehicle's, not the material's
constexpr uint32_t FLOW_NORMAL = 0x150EE289;
constexpr uint32_t FLOW_NORMAL1 = 0xAD2AB117;
constexpr uint32_t FLOW_TEXTURE1 = 0xED5F5957;
constexpr uint32_t NORMAL_MAP = 0x1E77BF4C;
constexpr uint32_t METAL_MAP = 0xC6F46E79;
// glass with a room behind it: standard_interior, standard_2lyr_interior, .._pxm_interior, .._curved_interior. Its pictures (colours and light
// of the six walls, the furniture), then its constants as the shader wants them (cbuffer R)
constexpr uint32_t ROOM_SHADERS[] = {0xB77D4C90, 0x281E9287, 0x4DBCAECB, 0x6D8B28B2};
constexpr uint32_t ROOM_TEXTURES[] = {0x17D3B5C2, 0x633AEF4D, 0x6994EF3F};
struct RoomConstant { uint32_t name; int size; float def; };
constexpr RoomConstant ROOM_CONSTANTS[] = {{0x818A8599, 1, -1}, {0xA51FCCCB, 1, 1}, {0x423C65A2, 1, 1}, {0x2881A0FF, 1, 2.5f}, {0x6E910098, 1, 1}, {0xEB3BE113, 1, 0.5f}, {0xC09632A5, 1, 0.5f}, {0xA1C8E7E6, 1, 7},
    {0x1C250A16, 4, 0}, {0x0F2E7960, 1, 0.02f}, {0x5775351A, 1, 1}, {0x4C844830, 1, 0.5f}, {0x39FE9222, 1, 0}, {0x6AD714D8, 1, 1}, {0x5EEBED48, 1, 5}, {0xE71DFB5F, 1, 1}, {0xFCB8B63C, 1, 0}, {0x4C9A8B79, 1, 0.75f}};
constexpr uint32_t PAINT_NORMAL = 0x84C69350;
constexpr uint32_t GLOW_strength = 0x5EEBED48, GLOW_day = 0x823D5749, GLOW_colour = 0x7AB0FD74, GLOW_power = 0x5FCB8723, GLOW_view = 0x7FBC292C, GLOW_uv = 0x4126AC02,
    GLOW_turn = 0xAEE83FA0;
constexpr uint32_t GLOW_MAP = 0x8E0D63EE, VEHICLE_ADVERTS = 0x17F62112;      // the screen on a taxi's roof: the game puts one advert after the other into it
// a screen of light bulbs: the glow map is the bulbs, a second picture over the whole of it (texcoord1) says what they show
constexpr uint32_t GLOW_SCREEN_SHADERS[] = {0x416806DB, 0x0CAA248E, 0x9A410D39, 0x89DD12F7, 0x59C1D684, 0x98B45D86};      // standard_emissive_animated, .._inst, _3lyr, _3lyr_inst, _bones, _bones_alpha
constexpr uint32_t GLOW_SCREEN = 0xE5B043D3, GLOW_OVER = 0x5737DCCA, GLOW_OVER_SPEED = 0xADE5F713, GLOW_OVER_MODE = 0xB62A61FC;      // .._3lyr: another one over it (texcoord2), that slides
constexpr uint32_t GLOW_PLAIN[] = {0xEFCD993D, 0x3FDCA6D4};
constexpr uint32_t GLOW_SIGN = 0x15320F7B;
// 0x00B1ECAC plain, 0xFAEC4FC8 sign, 0x60643F2E sign
constexpr uint32_t GLOW_IS_PLAIN[] = {0x00B1ECAC};
constexpr uint32_t GLOW_IS_SIGN[] = {0xFAEC4FC8, 0x60643F2E};
constexpr uint32_t PAINT_NORMAL1 = 0x58B6E707;
constexpr uint32_t PLANT_COLOUR = 0xD3F807CA;
constexpr uint32_t CLOTH = 0xD5ED50F4;
struct Cloth { const char* model; uint8_t rgb[3]; };
constexpr Cloth CLOTHS[] = {{"prop_am_pillow_queen_megarig_01a", {220, 220, 230}}, {"prop_am_mattress_queen_megarig_01a", {220, 220, 225}}};
constexpr uint32_t PAINT_MATERIAL0 = 0x3C4AF3D4;
constexpr uint32_t PAINT_MATERIAL1 = 0xFA0446C7;
constexpr uint32_t PAINT_GLOSS0 = 0x2BB2EDE8;
constexpr uint32_t PAINT_GLOSS1 = 0x4D56D7FE;
constexpr uint32_t TWO_LAYER_set0 = 0x3F4B6D62, TWO_LAYER_set1 = 0x7346B832, TWO_LAYER_setmask = 0xF50070CC, TWO_LAYER_scale1 = 0xA88F9B63, TWO_LAYER_invert =
    0xF208E5EE, TWO_LAYER_channels = 0x59EB15C5, TWO_LAYER_softness = 0xCBC6C5B3, TWO_LAYER_gain = 0xBA3B95DB, TWO_LAYER_bias = 0x29265D05, TWO_LAYER_palette0 =
    0x52D8A564, TWO_LAYER_palette1 = 0x6F07EED1, TWO_LAYER_first0 = 0x89820FD3, TWO_LAYER_first1 = 0x645C507B, TWO_LAYER_held = 0x381999F3, TWO_LAYER_whole = 0xD6DE9E14, TWO_LAYER_alpha = 0xD2E79DDA,
    TWO_LAYER_dirt = 0x7E2AD953, TWO_LAYER_dirtmode = 0x3BA282D1, TWO_LAYER_dirtgain = 0x2A814C6C, TWO_LAYER_dirtmix = 0x3BB5EB4C, TWO_LAYER_dirtoverlay = 0x3D3EDE5F,
    TWO_LAYER_dirtscale = 0xDC50E20B, TWO_LAYER_dirtoffset = 0x90F20D1D;
struct MoreLayer { uint32_t set, setmask, scale, channels, invert, softness, palette, first; };
constexpr MoreLayer MORE_LAYERS[] = {{0xB5B71F42, 0x1D2CD2AF, 0x9ECA9FFD, 0x871AEBFA, 0x2C112950, 0x26582E08, 0x0CD00DB2, 0xFFBC31A8}, {0x1D80242D, 0xF8D433A9,
    0xD13B4579, 0x1C6F2647, 0xEDDFAA55, 0x884F538B, 0x773C0208, 0xD0F0C575}};
constexpr uint32_t MORE_TEXTURES[][4] = {{0x7D072B80, 0xA1E61449, 0x3E25F727, 0x1BFEA9D3}, {0x694D88E2, 0x1AA56708, 0xDF7BE80E, 0xE1020E99}};
constexpr uint32_t TERRAIN_NORMALS[] = {0x27DBD2BE, 0x7E1F7F44, 0x4C759BF1, 0xDE84C011};
constexpr uint32_t VERT_TINT_AMOUNT = 0x896D1E47;
constexpr uint32_t VERT_TINT_INTENSITY = 0x81BC5BCA;
constexpr uint32_t VERT_TINT_KEEPS_COLOUR = 0xB1C84936;
constexpr uint32_t TINT_TEXTURE = 0x3FB7964F;
constexpr uint32_t TINT_AMOUNT = 0x1CAEF69A;
constexpr uint32_t TINT_INTENSITY = 0xDB26E4DE;
constexpr uint32_t TINT_KEEPS_COLOUR = 0x8E3FB0AA;
constexpr uint32_t UV_SET = 0x724BED95;
constexpr uint32_t LOOKUP_UV_SET = 0xF354F896;
constexpr uint32_t TINT_UV_SET = 0x39E5683C;
constexpr uint32_t UV0_SCALE = 0x4344D2CC;
constexpr uint32_t BLEND_SOFTNESS = 0xCBC6C5B3;
constexpr uint32_t TERRAIN_MATERIALS[] = {0x3022DE38, 0x42110214, 0x0CD6179F, 0x3EA37B39};
constexpr uint32_t HEIGHT_OFFSET = 0x03754AF2;
constexpr uint32_t HEIGHT_SCALE = 0xB2339A6C;
constexpr uint32_t NORMAL_STRENGTH = 0xF6712B81;
constexpr uint32_t UV1_SCALE = 0x9ECAAA1E;
constexpr uint32_t PAINT_FIRST = 0x3FB2B8F7;
constexpr uint32_t PAINT_BY_ALPHA = 0x7A090C2A;
constexpr uint32_t TINT_BY_ALPHA = 0xABE2C64D;
constexpr uint32_t LOOKUP_CLAMP = 0xEB2D8045;
constexpr uint32_t TINT_INSET = 0x9EDE7C13;
// ... and the relief that goes with the tint texture ("tintbumptexture", "tintbump": a strength per layer)
constexpr uint32_t TINT_BUMP_TEXTURE = 0x1A016C7E;
constexpr uint32_t TINT_BUMP = 0xB2EB6D95;
constexpr uint32_t TINT_BUMP_UV_SET = 0x227A4928;
constexpr uint32_t TINT_BUMP_PLACE = 0xA411DD0C;      // scale, offset
constexpr uint32_t TINT_BUMP_CLAMP = 0x531D35E9;
constexpr uint32_t RAISE = 0x4620A35D, RAISE_FINE = 0x73529A7C, RAISE_BY = 0xA7F79E8F, RAISE_FROM = 0x552311CB, RAISE_OWN = 0xF24B51F2;      // "usetessellation", "tessellationmultiplier"; how far each layer's heights raise the ground
// depth in flat surfaces ("parallax"): how deep, and where in it the surface lies; of one texture, of each of two layers. The four layers of
// DEEP_GROUND take RAISE_BY and RAISE_FROM
// plants in the wind (shaders/wind.hlsl): what only parts that bend have; how leaves flutter: the wind from, to; how often; how far along the tangent, across, along the normal; time by strength
constexpr uint32_t WIND_BENDS = 0xBFF2F478, WIND_LEAF[] = {0xE42ABC99, 0xFD5FFAF7, 0xD341467C, 0x4CE99E6A, 0xC24E93D4}, WIND_LEAF_TIME = 0x4C366411;
constexpr uint32_t HARD_ALPHA = 0xE9437406;      // "hardalphablend": how hard the edge of a cut-out gets close up, 0 .. 1
// what shines back to where the light comes from: how much by a texture (red), or a number (a decal; each of two layers); 1: a prismatic sheet, 0: glass beads
constexpr uint32_t BACK_MAP = 0xDECBA2CD, BACK_PRISMS = 0x02649CA6, BACK_DECAL = 0xB5376A44, BACK_LAYER0 = 0x186594E6, BACK_LAYER1 = 0xBDB7F5A9, ROAD_SIGN = 0x7F04A63A;
constexpr uint32_t GLANCE = 0x8F296EC1, DECAL_ROUGH = 0x2BE58DF5;      // roughness at a glancing look (x 1 + it); how far a decal's gloss hides the ground's
// what dirt does to the gloss: "dirtroughness" is added, the other taken from the metal; and which heights it lies on (two names)
constexpr uint32_t DIRT_ROUGH = 0x67B37BF1, DIRT_METAL = 0xE10FE286, DIRT_HEIGHT[] = {0x91C7F229, 0xB4B0B563};
constexpr uint32_t DEEP = 0x38757622, DEEP_FROM = 0x13BA4503, DEEP0 = 0x03B9E07F, DEEP0_FROM = 0x9C6679DA, DEEP1 = 0x0377C339, DEEP1_FROM = 0xFFDD3584;
constexpr uint32_t DEEP_GROUND[] = {0xB21F1BA5, 0x27E5C49D, 0x4A579BBF, 0x5A71E7E1};        // standard_uber_4lyr_pxm_hbb_fixuv1, .._uv3, .._hbb, standard_uber_4lyr_pxm
constexpr uint32_t TRANSLUCENCY = 0x8B8582AC;         // light that comes through: a value per layer of the ground, one for cloth and nets
constexpr uint32_t FAR_GROUND[] = {0xD76AD078, 0x31873A26};      // terrain_lod_grass_wetness, terrain_lod_2lyr_grass_wetness: far ground has it ...
constexpr uint32_t FAR_MATERIAL_B = 0xFFB38CD5;       // ... in the green of "materialbtexture"; far buildings: its blue holds the palette colour back
// far ground: "bumptexture" (a direction in the world), "speculartexture" (g: gloss, b: roughness at a glancing look), and the same of a second layer
constexpr uint32_t FAR_BUMP = 0xD7C38241, FAR_GLOSS = 0x9E3722E4, FAR_BUMP2 = 0x5462ABC0, FAR_GLOSS2 = 0xC7F84D36, FAR_MATERIAL_B2 = 0x8EB4938D;
constexpr uint32_t FAR_BUILDING = 0x5E1DCC16;         // structure_lod_wetness: "bumptexture" by its tangents, "speculartexture" r metalness, g roughness
}
