// Everything the surface shaders are given: constants, textures, buffers. WorldView and sky.h fill them
cbuffer C : register(b0) { row_major float4x4 viewProj; float4 cam; float4 sun; float4 params; float4 sky; float4 mat;
    float3 colour2; float nrmScale;                 // one-texture material: second colour (linear), normal strength
    float tdLow; float tdHigh; float tdPower; float tdOn;           // terrain decal: height blend (2: x texture alpha)
    float tdAmount; float tdGain; float tdKeep; float tdByAlpha;    // ... and its palette paint
    float opacity; float cutout; float relief; float onePad;       // 1 + what it mirrors that is no metal, 0 without a gloss map; relief: how far a decal's normal map replaces the ground's; below 0: light that comes through (cloth), -2: thinTex has it
    float4 deep;             // depth (deep.hlsl): how much and where the surface lies in it, of one texture or layer 0; of layer 1. 0: flat
    float4 dirtHow;          // dirt: roughness it adds, metal it takes; z: only on low heights (below 0) or high ones (two layers); w: how much of a light under this decal stays
    float4 shineHow;         // x: how far a decal's gloss hides the ground's; y: roughness at a glancing look, x (1 + it); z: how hard the edge of a cut-out gets close up; w: 1 far ground, 2 with a second layer (gloss: g gloss, b at a glance), 3 the palette's mask is blue
    float4 backHow;          // light that goes back where it came from: how much, of layer 0 and 1; roughness squared (0: none); 1 by the texture, 2 fades away far off
};
// The commonest kinds of part have a version of the shader of their own (WorldView::Kind), with what is fixed for them written in:
// the same sums, without the other kinds' branches. SOLID: nothing is cut out or fading, so hidden pixels need not be shaded
#ifndef KIND
#define KIND 0
#define SOLID 0
#endif
#ifndef ROOM
#define ROOM 0
#endif
#if KIND == 0
#define LAYW sky.w
#define TERRAIN (sky.w > 0.5 && sky.w < 1.5)
#define TWOLAYER (params.x > 0.5 && sky.w > 2.03 && sky.w < 2.5)
#define PAINT (params.x > 0.5 && sky.w > 1.5 && sky.w < 2.5)
#else
#define TERRAIN (KIND == 3)
#define TWOLAYER (KIND == 2)
#define PAINT (KIND == 2)
#if KIND == 1 || KIND == 4
#define LAYW 0.0
#else
#define LAYW sky.w
#endif
#if KIND == 4
#define params float4(1, -1, 0, 0)
#else
#define params float4(1, 1, 0, 0)
#endif
#endif
#if SOLID
#define cutout 0.0
#define tdOn 0.0
#endif
cbuffer T : register(b1) {                          // terrain material, one component per layer
    float4 vtAmount; float4 vtGain; float4 vtKeep;  // colour painted on the vertices
    float4 uvSet;                                   // 1: uv0 x uv0Scale, 2: uv1, 3: uv2
    float4 ttAmount; float4 ttGain;                 // tint texture
    float4 power;                                   // sharpness of the blend
    float2 uv0Scale; float lookupSet; float tintSet;
    float4 ttKeep; float4 hOffset; float4 hScale; float4 nStrength;
    float2 uv0Offset; float2 uv1Scale;
    float2 uv1Offset; float paintFirst; float paintByAlpha;
    float tintByAlpha; float lookupClamp; float tintInset; float pad0; float4 glance;      // roughness at a glancing look, x (1 + it)
    float4 tbStrength; float4 tbPlace; float tbSet; float tbClamp; float2 pad2;     // relief of the tint texture: per layer; scale, offset
    float4 through;                                 // light that comes through each layer
    float4 raiseBy; float4 raiseFrom; float4 raiseOwn; float4 raise;    // raised.hlsl: metres, their middle, by the weights as seen; x used, y with lookup texture, z how fine
};
cbuffer D : register(b2) { float4 dtShape[4]; float4 dtHow[4]; uint4 dtTable[4]; };   // close-up detail per colour layer: relief, tiles u, v,
                                                                  // brightness / mask, layer (-1: from the map), two samples, turn / w: roughness it adds
Texture2D tex : register(t0);
Texture2D tex1 : register(t1);
Texture2D tex2 : register(t2);
Texture2D tex3 : register(t3);
Texture2D nrm0 : register(t4);
Texture2D nrm1 : register(t5);
Texture2D nrm2 : register(t6);
Texture2D nrm3 : register(t7);
Texture2D bnoise : register(t8);                    // terrain: lookup texture; signs: glyph atlas
Texture2D ttex : register(t9);                      // terrain: tint texture
Texture2D mat0 : register(t10);                     // terrain: material maps (blue: height, alpha: how far paints take)
Texture2D mat1 : register(t11);
Texture2D mat2 : register(t12);
Texture2D mat3 : register(t13);
Texture2DArray fine : register(t14);                // the game's 32 detail layers: relief in rg, brightness in b
Texture2D fineNoise : register(t15);
Texture2D matmap2 : register(t22);                  // material maps of a third and fourth layer
Texture2D matmap3 : register(t23);
Texture2DArray ramps : register(t26);               // the vehicles' colour ramps: a row each, eight layers
cbuffer V : register(b3) { float4 vk[3342]; };      // vehicles: 10 rows a material (openvi_vehicles.py lays them out) for 256, then 4 a colour for the 2 x 32 x 3 of liveries
Texture2D dirtMask : register(t62);                  // vehicles: light, medium, heavy dirt; what rain drew into it
Texture2D dirtRain : register(t63);
Texture2D<float4> wrap[6] : register(t56);          // liveries: lower mask, upper mask, picture of each
Texture2D gloss : register(t27);                     // r metalness, g roughness (there where onePad is set)
Texture2D gloss1 : register(t33);                    // ... of a two-layer material's layer 1
Texture2D noiseA : register(t24);                    // the game's noise images: three independent channels ...
Texture2D noiseB : register(t25);                    // ... and "perlinnoise"
cbuffer G : register(b5) { float4 gCol; float4 gPow; float4 gHow; float4 gOver; };      // a surface that shines (WorldPart::glow)
Texture2D glowTex : register(t32);
Texture2D screenTex : register(t48);        // what a screen of bulbs shows ...
Texture2D overTex : register(t49);          // ... and what slides over it
Texture2D thinTex : register(t51);          // far ground: how much light comes through, in green
Texture2D under : register(t53);            // the picture without decals; alpha - 1: the share of light of its own
Texture2DMS<float4> beneath : register(t54);  // under the decals: PO.s of the surface
Texture2D heights : register(t52);          // one texture with depth: its heights, in blue
Texture2D tbump : register(t50);            // terrain: the relief that goes with the tint texture
SamplerState smp : register(s0);
// Sun, sky and haze (sky.h). Light is exposed; a room and the model viewer keep a plain studio light.
cbuffer A : register(b4) { float4 aSun; float4 aAmb[4]; float4 aFog; float4 aRay; float4 aFwd; float4 aRight; float4 aUp;
    float4 aSunDir; float4 aMoonDir; float4 aSunDisc; float4 aMoonDisc; float4 aLampGrid; float4 aMore; float4 aCloud; float4 aWet; float4 aRoof; float4 aWet2; row_major float4x4 aPast; };
Texture2D cloudShade : register(t34);           // clouds.cpp
Texture2D skyTex : register(t28);
Texture2D puddleMap : register(t35);             // rain: where puddles form ("puddle_control") ...
Texture2D<float> roofs : register(t36);          // ... the heights the drops land on ...
Texture2DMS<float> pastDepth : register(t37);    // ... and the last picture, which puddles mirror
Texture2D past : register(t38);
Buffer<float4> lampT : register(t29);                // lamps.cpp: 4 texels a lamp, then the planes that stop their light
Buffer<uint> lampAt : register(t30);                 // per cell of the view: first << 8 | how many of ...
Buffer<uint> lampList : register(t31);
Texture2DArray<float4> beams : register(t39);        // the pictures vehicles' lamps throw (atlas::Beams)
