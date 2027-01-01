// The pixel shader of nearly everything in the world
PO ps(VO i) {
    GradeAt(i.p.y * grEye.w);
    PO o; o.a = o.n = o.s = 0; o.d = 0; UnderClouds(i.w);
    if (!SOLID && i.fd != 0) {          // LOD cross-fade: a 4x4 ordered dither; the incoming and outgoing models use
        uint2 q = uint2(i.p.xy) & 3;                              // complementary pixels, so nothing shows through
        const float bayer[16] = {0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5};
        float d = (bayer[q.y * 4 + q.x] + 0.5) / 16;
        clip(i.fd > 0 ? (1 - i.fd) - d : d + i.fd);
    }
    if (params.z > 0.5) { o.c = float4(Paint(float3(0.9, 0.75, 0.3)), 1); return o; }
    if (params.w > 0.5) {                          // sea: flat colour, brighter towards the horizon
        float3 v = normalize(cam.xyz - i.w);
        float fr = pow(1 - saturate(v.z), 4);
        float3 c = lerp(float3(0.10, 0.30, 0.36), float3(0.42, 0.56, 0.64), fr);
        o.c = float4(Bright(Haze(Lin(c) * Amb(float3(0, 0, 1)) * 2, i.w)), 1); return o;
    }
    float3 base = float3(0.62, 0.63, 0.62);
    float alpha = 1;
    const bool vehicle = params.x > 0.5 && params.y < -1.5;
    Shine shine = (Shine)0;
    const float op = params.w < -0.5 ? 1 : opacity;       // params.w: -1 only what a decal's relief does to the light below it (-2: it has no colour map)
    float4 tw = 0;                                // terrain: weights of the four layers
    float4 ma = 1;                                // ... and the alpha of their material maps
    float4 mr = -1; float glancing = shineHow.y;      // terrain: roughness of each layer (-1: not known)
    int tf = 0;                                   // sky.w: 1 + 1/16 with material maps, + 1/8 tint, + 1/4 lookup texture
    float4 cutT = 0; bool cutBy = false;
    if (!TERRAIN && !TWOLAYER && !PAINT && !vehicle && params.x > 0.5) { [branch] if (deep.x > 0) { if (params.y > 0.5 && params.y < 1.5 && cutout > 0 && cutout < 1.5) { i.uv += DeepCut(i, cutT); cutBy = true; } else i.uv += DeepOne(i); } }
    if (TERRAIN) {
        tf = (int)(frac(sky.w) * 16 + 0.5);
        tw = float4(i.wt.rgb, saturate(1 - i.wt.r - i.wt.g - i.wt.b));
        if (tf & 4) {
            float2 lu = MapUV(i, lookupSet);
            float3 l = bnoise.Sample(smp, lookupClamp == 1 ? saturate(lu) : lu).rgb;
            tw = saturate(lerp(float4(l, saturate(1 - l.r - l.g - l.b)), tw, i.vt.a));
        }
        float4 h = 1;
        if (tf & 1) {
            float3 a = mat0.Sample(smp, SetUV(i, uvSet.x)).gba, b = mat1.Sample(smp, SetUV(i, uvSet.y)).gba;
            float3 c = mat2.Sample(smp, SetUV(i, uvSet.z)).gba, e = mat3.Sample(smp, SetUV(i, uvSet.w)).gba;
            mr = float4(a.x, b.x, c.x, e.x); h = float4(a.y, b.y, c.y, e.y); ma = float4(a.z, b.z, c.z, e.z);
        }
        tw = saturate(max((h - hOffset) * hScale, 0.01) * tw);     // the higher layer wins
        tw = pow(tw / max(max(max(tw.x, tw.y), max(tw.z, tw.w)), 1e-5), power) - 0.001;
        tw = saturate(tw / dot(tw, 1));
        [branch] if (deep.x > 0 && (tf & 1) && sun.w > 0.5) deepBy = DeepGround(i, tw);
    }
    float3 d0 = 0, d1 = 0, d2 = 0, d3 = 0;         // close-up detail of each colour layer
    float tdn = saturate(1 - 0.2 * (length(i.w - cam.xyz) - 10));     // terrain: only near the camera
    float2 tl2 = i.uv, tl3 = i.uv; bool more = false;    // ... of a third and fourth layer
    float dirty = 0, dull = 0, finer = 0;      // how much dirt lies there, how much rougher it makes the surface; the same of the close-up detail
    float2 tl0 = i.uv, tl1 = i.uv; float tlw = -1;      // two-layer material: UVs of its layers, weight of layer 1
    if (TWOLAYER) {  // sky.w: 2 + 1/16, + 1/8 and + 1/4 with a material map of layer 1 / 0
        int f16 = (int)(frac(sky.w) * 16 + 0.5);
        tl0 = tlSet0 < 1.5 ? i.uv : i.uv1;
        tl1 = ScaledUV(tlSet1 < 1.5 ? i.uv : i.uv1, tlScale1);
        float2 maskAt = tlSetMask < 1.5 ? i.uv : i.uv1;
        [branch] if (max(deep.x, deep.z) > 0 && sun.w > 0.5) {      // the mask moves as far as the layer that would be there without it
            float2 by0, by1; DeepTwo(i, tl0, tl1, float2(tlSet0, tlSet1), float2(f16 & 4, f16 & 2), by0, by1); tl0 += by0; tl1 += by1;
            const float y = saturate(i.wt.r * (tlInvert != 0 ? 2 : 1)); maskAt += lerp(by0, by1, saturate(saturate(y / max(0.01, 1 / tlSoft + (1 - 1 / tlSoft) * y)) * tlGain + tlBias));
        }
        float4 p0 = tex.Sample(smp, tl0), p1 = tex1.Sample(smp, tl1);
        float m = dot(tex2.Sample(smp, maskAt), tlChannels);
        if (tlInvert != 0) m = 1 - m;
        float x = saturate(i.wt.r * (1 + m));
        tlw = saturate(saturate(x / max(0.01, 1 / tlSoft + (1 - 1 / tlSoft) * x)) * tlGain + tlBias);
        if (tlCut == 0) tlw *= p1.a; else if (tlCut > 2.5 && p1.a == 0) tlw = 0;      // layer 1 is only there where its texture is
        if (tlCut == 1) p1.a = p0.a;
        more = mlCount > 2.5;
        float4 p2 = 0, p3 = 0;
        if (more) {                                // colour1.r runs through the layers; tlw: 1.4 = 40 % of layer 2 over layer 1
            float4 k2 = tex2.Sample(smp, tlSetMask < 1.5 ? i.uv : i.uv1), k3 = mat1.Sample(smp, mlSet2.y < 1.5 ? i.uv : i.uv1);
            tl2 = ScaledUV(mlSet2.x < 1.5 ? i.uv : i.uv1, mlSet2.zw);
            p2 = mat0.Sample(smp, tl2);
            if (mlCount < 3.5) {
                if (i.wt.r < 0.5) tlw = LayerWeight(saturate(i.wt.r * 2), k2, tlChannels, tlInvert, tlSoft, p1.a);
                else tlw = 1 + LayerWeight(saturate((i.wt.r - 0.51) * 2.0408), k3, mlChannels2, mlHow2.x, mlHow2.y, p2.a);
            } else {
                float4 k4 = mat3.Sample(smp, mlSet3.y < 1.5 ? i.uv : i.uv1);
                tl3 = ScaledUV(mlSet3.x < 1.5 ? i.uv : i.uv1, mlSet3.zw);
                p3 = mat2.Sample(smp, tl3);
                float z = i.wt.r * 3;
                if (z < 1) tlw = LayerWeight(saturate(z), k2, tlChannels, tlInvert, tlSoft, p1.a);
                else if (z < 2) tlw = 1 + LayerWeight(saturate((i.wt.r - 0.34) * 3), k3, mlChannels2, mlHow2.x, mlHow2.y, p2.a);
                else tlw = 2 + LayerWeight(saturate((i.wt.r - 0.67333) * 3.0612), k4, mlChannels3, mlHow3.x, mlHow3.y, p3.a);
            }
        }
        if (mat.z > 0) {
            d0 = Detail(0, tl0, (f16 & 4) ? bnoise.Sample(smp, tl0) : 0, i.sc, ddx(tl0), ddy(tl0));
            d1 = Detail(1, tl1, (f16 & 2) ? ttex.Sample(smp, tl1) : 0, i.sc, ddx(tl1), ddy(tl1));
            if (more) {
                d2 = Detail(2, tl2, matmap2.Sample(smp, tl2), i.sc, ddx(tl2), ddy(tl2));
                if (mlCount > 3.5) d3 = Detail(3, tl3, matmap3.Sample(smp, tl3), i.sc, ddx(tl3), ddy(tl3));
            }
        }
        float h0 = (f16 & 4) ? 1 - tlHeld * (1 - bnoise.Sample(smp, tl0).a) : 1;     // the palette, held back by the
        float h1 = (f16 & 2) ? 1 - tlHeld * (1 - ttex.Sample(smp, tl1).a) : 1;       // material maps' alpha
        float3 t0 = Lin(i.wt.gba), t1 = Lin(i.vt.rgb);
        float3 c0 = Lin(p0.rgb) * max(1 + tlPalette.x * h0 * ((more && mlFirst.x == 0 ? t1 : t0) - 1), 0);
        float3 c1 = Lin(p1.rgb) * max(1 + tlPalette.y * h1 * ((more && mlFirst.y != 0 ? t0 : t1) - 1), 0);
        if (mat.z > 0) { c0 *= DetailLight(0, d0); c1 *= DetailLight(1, d1); }
        if (mat.z > 0) finer = lerp(DetailDull(0, d0), DetailDull(1, d1), saturate(tlw));
        float3 c = lerp(c0, c1, saturate(tlw));
        if (more) {
            float h2 = 1 - tlHeld * (1 - matmap2.Sample(smp, tl2).a);
            float3 c2 = Lin(p2.rgb) * max(1 + mlHow2.z * h2 * ((mlHow2.w != 0 ? t0 : t1) - 1), 0);
            if (mat.z > 0) { c2 *= DetailLight(2, d2); finer = lerp(finer, DetailDull(2, d2), saturate(tlw - 1)); }
            c = lerp(c, c2, saturate(tlw - 1));
            if (mlCount > 3.5) {
                float h3 = 1 - tlHeld * (1 - matmap3.Sample(smp, tl3).a);
                float3 c3 = Lin(p3.rgb) * max(1 + mlHow3.z * h3 * ((mlHow3.w != 0 ? t0 : t1) - 1), 0);
                if (mat.z > 0) { c3 *= DetailLight(3, d3); finer = lerp(finer, DetailDull(3, d3), saturate(tlw - 2)); }
                c = lerp(c, c3, saturate(tlw - 2));
            }
        }
        if (tlHasDirt > 0.5) {
            float4 g = tex3.Sample(smp, ScaledUV(i.uv1, tlDirtScale) + tlDirtOffset);
            float a = g.a * (params.y > 3.5 ? i.vx.x : i.vt.a);      // a decal's colour0.a is its opacity, its dirt goes by colour1.g
            [branch] if (dirtHow.z != 0 && (f16 & 6) == 6) {
                const float high = lerp(bnoise.Sample(smp, tl0).b, ttex.Sample(smp, tl1).b, saturate(tlw)); a *= smoothstep(0, 1, saturate((high - (dirtHow.z < 0 ? 1 : 0)) / dirtHow.z));
            }
            a = tlDirtMode != 0 ? saturate((a - 1 + tlDirt) * tlDirtGain) : a * tlDirt;
            float k = tlDirtMix * a; dirty = saturate(a);
            float3 d = Lin(g.rgb);
            if (tlDirtOverlay != 0) {              // "overlay" blend over the base, desaturated by the weight
                float3 s = lerp(c, dot(c, float3(0.2125, 0.7154, 0.0721)), k);
                d = d < 0.5 ? 2 * d * s : 1 - 2 * (1 - d) * (1 - s);
            }
            c = lerp(c, d, k);
        }
        base = pow(max(c, 0), 1 / 2.2);
        if (params.y > 3.5) { alpha = lerp(p0.a, p1.a, saturate(tlw)) * i.vt.a * op; clip(alpha - 0.01 * op); }        // layered decal
#if !SOLID
        else if (cutout > 0 && params.y > 0.5 && params.y < 1.5) {      // cut out: as with one texture, but as hard far away as close up
            alpha = lerp(p0.a, p1.a, saturate(tlw)); float w = max(1 - shineHow.z, 1e-4), lo = saturate(0.5 - w), hi = saturate(0.5 + w);
            alpha = lerp(alpha, saturate((alpha - lo) / (hi - lo)), shineHow.z); clip(alpha - 0.05);
        }
#endif
        else if (params.y > 2.5) { alpha = i.vt.a * op; clip(alpha - 0.01 * op); }                  // transition strip
    } else if (PAINT) {   // paint: clean -> weathered by the weathering mask
        float m = tex2.Sample(smp, i.uv1).r;                       // (uv1: the part's tiling layout, texcoord1
        float4 p0 = tex.Sample(smp, i.uv1), p1 = tex1.Sample(smp, i.uv1);                   //  or texcoord0)
        base = lerp(p0.rgb, p1.rgb, saturate(m));
        if (params.y > 3.5) { alpha = lerp(p0.a, p1.a, saturate(m)); clip(alpha - 0.01); }  // layered decal
        base *= i.wt.gba;                  // paint colour: the drawable's palette entry
        if (params.y > 3.5) { }                                      // layered decal: alpha from its layers
        else if (params.y > 2.5) { alpha = i.wt.r; clip(alpha - 0.01); }  // transition strip: r = its opacity
        else {                                                       // grime / base material, by colour1.r and
            float4 g = tex3.Sample(smp, i.uv1);                      // its alpha (the "no grime" stand-in is
            base = lerp(base, g.rgb, i.wt.r * g.a);                  // white with alpha 0)
        }
    } else if (params.x > 0.5 && TERRAIN) {   // terrain blend: layer 0, then layers 1..3 by weight
        float2 tu = MapUV(i, tintSet);
        if (tintInset > 0) tu = saturate(tintInset > 1 ? tu * 0.992188 + 0.00390625 : tu);
        float3 tt = (tf & 2) ? Lin(ttex.Sample(smp, tu).rgb) : 0, vc = Lin(i.vt.rgb);
        float4 ta = (tf & 2) ? ttAmount : 0;
        float3 l0 = tex.Sample(smp, SetUV(i, uvSet.x)).rgb, l1 = tex1.Sample(smp, SetUV(i, uvSet.y)).rgb;
        float3 l2 = tex2.Sample(smp, SetUV(i, uvSet.z)).rgb, l3 = tex3.Sample(smp, SetUV(i, uvSet.w)).rgb;
        l0 = LayerPaint(Lin(l0), vc * vtGain.x, tt * ttGain.x, ma.x, i.vx.x, vtAmount.x, vtKeep.x, ta.x, ttKeep.x);
        l1 = LayerPaint(Lin(l1), vc * vtGain.y, tt * ttGain.y, ma.y, i.vx.x, vtAmount.y, vtKeep.y, ta.y, ttKeep.y);
        l2 = LayerPaint(Lin(l2), vc * vtGain.z, tt * ttGain.z, ma.z, i.vx.x, vtAmount.z, vtKeep.z, ta.z, ttKeep.z);
        l3 = LayerPaint(Lin(l3), vc * vtGain.w, tt * ttGain.w, ma.w, i.vx.x, vtAmount.w, vtKeep.w, ta.w, ttKeep.w);
        if (mat.z > 0) {
            float2 u0 = SetUV(i, uvSet.x), u1 = SetUV(i, uvSet.y), u2 = SetUV(i, uvSet.z), u3 = SetUV(i, uvSet.w);
            float4 gx01 = float4(ddx(u0), ddx(u1)), gy01 = float4(ddy(u0), ddy(u1)), gx23 = float4(ddx(u2), ddx(u3)), gy23 = float4(ddy(u2), ddy(u3));
            [branch] if (tdn > 0) {
                float e = saturate(tdn * 5);       // its brightness goes over the last metre instead of at once
                d0 = Detail(0, u0, 1, i.sc, gx01.xy, gy01.xy) * tw.x; d1 = Detail(1, u1, 1, i.sc, gx01.zw, gy01.zw) * tw.y;
                d2 = Detail(2, u2, 1, i.sc, gx23.xy, gy23.xy) * tw.z; d3 = Detail(3, u3, 1, i.sc, gx23.zw, gy23.zw) * tw.w;
                l0 *= lerp(1, DetailLight(0, d0), e); l1 *= lerp(1, DetailLight(1, d1), e);
                l2 *= lerp(1, DetailLight(2, d2), e); l3 *= lerp(1, DetailLight(3, d3), e);
                finer = dot(float4(DetailDull(0, d0), DetailDull(1, d1), DetailDull(2, d2), DetailDull(3, d3)), tw) * e;
                // the relief's strength is capped at 1 after the distance fade
                float4 q = float4(dtShape[0].x, dtShape[1].x, dtShape[2].x, dtShape[3].x), r = saturate(q * tdn) / max(q, 1e-4);
                d0.xy *= r.x; d1.xy *= r.y; d2.xy *= r.z; d3.xy *= r.w;
            }
        }
        base = pow(max(l0 * tw.x + l1 * tw.y + l2 * tw.z + l3 * tw.w, 0), 1 / 2.2);
        if (params.y > 2.5) { alpha = i.wt.a; clip(alpha - 0.01); }  // patch over the ground: a = its opacity
    } else if (vehicle) {
        shine = Vehicle(i);
        [branch] if (params.y < -2.05 && params.y > -2.15) { alpha = saturate(tex.Sample(smp, i.uv).a); clip(alpha - 0.004); }      // blades at speed
        [branch] if (params.y < -2.5) {            // a sticker on it (its constants stand in cbuffer T: three colours, how)
            clip(min(min(i.uv1.x, i.uv1.y), min(1 - i.uv1.x, 1 - i.uv1.y)));
            const float4 st = StickerColour(nrm1.Sample(smp, i.uv1), params.y < -3.5, uvSet.x, vtAmount, vtGain, vtKeep); alpha = uvSet.x > 2.5 ? 1 : st.a; clip(alpha - 0.004); shine.colour = st.rgb;
            [branch] if (uvSet.x > 2.5) { shine.colour = Lettering(i.uv, params.y < -3.5 ? nrm1.Sample(smp, i.uv).rgb : Lin(nrm1.Sample(smp, i.uv).rgb)); alpha = 1; }
            else            if (uvSet.y > 0.5) { const float2 mr = nrm2.Sample(smp, i.uv1).rg; shine.metal = mr.r; shine.rough = mr.g; }
        }
        [branch] if (i.vt.b > 0.2 && vk[2562].w > 0.5) shine = Dirty(i, shine);
        base = pow(max(shine.colour * (1 - shine.metal), 0), 1 / 2.2);
    } else if (params.x > 0.5) {
        float4 t = tex.Sample(smp, i.uv), m1 = 0; if (cutBy) t = cutT;
        if (params.y > 5.5 || params.y < -0.5 || params.w < -1.5) t = 1;   // a text placed by the map, a vehicle prop: plain colour
        if (params.y > 4.5) {                      // sign lettering: the glyph's distance field cuts it out
            float g = bnoise.Sample(smp, i.uv).r, w = max(fwidth(g), 1e-3);
            clip(dot(i.n, cam.xyz - i.w));         // seen from behind it would show through the thin sheet
            float cut = 0.5;
            if (params.y > 5.5) {                  // the game's "signs" shader: the cut-out threshold falls with the
                float far = length(i.w - cam.xyz), k = smoothstep(1, 15, far);      // distance, so far text gets fatter
                cut = max(0.02, 0.5 - min(0.95, far * k / 100));
            }
            alpha = saturate((g - cut) / w + 0.5);
            clip(alpha - 0.05);
        } else {
            if (tdOn > 0) {                        // terrain decal: vertex alpha against the material map's height
                m1 = mat.x > 0 ? tex1.Sample(smp, i.uv) : float4(0.5, 0.5, 0.5, 1);
                float h = clamp((m1.b - tdLow) / (abs(tdHigh - tdLow) < 1e-4 ? 1e-4 : tdHigh - tdLow), 1e-4, 0.9999);
                float2 ab = float2(i.wt.r * h, (1 - i.wt.r) * (1 - h));
                ab = pow(ab / max(max(ab.x, ab.y), 1e-6), tdPower);
                alpha = saturate(ab.x / (ab.x + ab.y)) * (tdOn > 1.5 ? t.a : 1) * op;
                clip(alpha - 0.01 * op);
            } else if (params.y > 1.5) { clip(t.a - 0.02); alpha = t.a * op; }
            else if (cutout > 1.5 && params.y > 0.5) { // trees, grass: the alpha is the coverage (the game dithers by it); cards
                alpha = t.a;                           // seen edge on go. (tdLow, tdHigh, tdPower: see FOLIAGE_EDGE)
                if (tdLow != 0 || tdHigh != 0) {
                    float c = abs(dot(normalize(cross(ddx(i.w), ddy(i.w)) + 1e-12), normalize(cam.xyz - i.w)));
                    clip(alpha - min(tdLow + 1 - pow(max(c, 1e-4), tdHigh), tdPower));
                }
                alpha = saturate(alpha * tdGain);      // FOLIAGE_GAIN: the coarse models of a tree have fewer, fuller leaves
                clip(alpha - 0.05);
            } else if (cutout > 0 && params.y > 0.5) {   // the game dithers by the alpha, sharper up close by the material's "hardalphablend": the same
                alpha = cutBy ? t.a : Hard(t.a, shineHow.z * saturate(1 - tex.CalculateLevelOfDetail(smp, i.uv)));   // coverage
                clip(alpha - 0.05);
            } else if (!SOLID && !ROOM && cutout > -0.5 && params.y > 0.5) clip(t.a - 0.3);      // (cutout -1: solid in the game, whatever its alpha)
        }
        if (params.y > 2.5 && params.y < 3.5 && tdOn == 0) { alpha *= i.wt.r; clip(alpha - 0.01 * op); }   // overlay faded by vertex alpha
        if (mat.z > 0) {
            d0 = Detail(0, i.uv, mat.z > 1.5 ? tex1.Sample(smp, i.uv) : 0, i.sc, ddx(i.uv), ddy(i.uv));
            t.rgb *= pow(DetailLight(0, d0), 1 / 2.2); finer = DetailDull(0, d0);
        }
        float3 pal = Lin(i.wt.gba);                // the drawable's palette colour (white if none), in linear colour
        if (tdOn > 0) {
            float3 c = Lin(t.rgb), v = pal * tdGain;
            v = tdKeep == 1 ? saturate(c * v) : v * dot(c, float3(0.2125, 0.7154, 0.0721));
            base = pow(max(lerp(c, v, tdAmount * (tdByAlpha != 0 ? m1.a : 1)), 0), 1 / 2.2);
        } else {                                   // held back by the mask; sharpened: white - palette - second colour
            float q = 1;
            if (mat.x > 0) { const float4 held = tex1.Sample(smp, i.uv); q = 1 - (shineHow.w > 2.5 ? held.b : 1 - held.a) * mat.x; }
            float3 c = lerp(1, pal, q + mat.y * (smoothstep(0, 1, 2 * q) - q));
            c = lerp(c, colour2, mat.y * smoothstep(0, 1, 2 * q - 1));
            base = t.rgb * pow(max(c, 0), 1 / 2.2);
        }
        if (LAYW > 2.5) {                         // overlay layer on uv1 (grime, adverts): its alpha x colour0.a
            float4 g = tex3.Sample(smp, i.uv1);
            float a = saturate(i.wt.r * (relief < -1.5 ? 1 : g.a)); dirty = a;      // blended in linear colour, as the game does
            float3 b = pow(max(base, 0), 2.2), o1 = pow(max(g.rgb, 0), 2.2);
            if (LAYW > 3.5) {                     // "overlay" blend over the base, desaturated by the weight
                float3 s = lerp(b, dot(b, float3(0.2125, 0.7154, 0.0721)), a);
                o1 = o1 < 0.5 ? 2 * o1 * s : 1 - 2 * (1 - o1) * (1 - s);
            }
            base = pow(max(lerp(b, o1, a), 0), 1 / 2.2);
        }
    }
    const bool bulb = gCol.w > 0 && i.tn.a > 0 && i.tn.a < 0.012;
    if (i.tn.a > 0) base *= lerp(1, saturate(i.tn.rgb * 2), i.tn.a);   // grass: the batch record's colour
    float mirrors = vehicle ? 1 : 0;
    const float inside = (i.tn.a == 0 && i.tn.r > 0) || (bulb && i.tn.a > 0.006) ? 1 : 0;       // in a building's interior
#if ROOM
    float3 behind = Lin(base), roomShine = RoomBehind(i, saturate(tex.Sample(smp, tl0).a), behind); base = pow(max(behind, 0), 1 / 2.2);
#endif
    if (onePad > 0.5 && params.x > 0.5) {          // metal has no colour of its own, it tints what it mirrors; the rest mirrors 4 %
        float3 g = gloss.Sample(smp, tlw >= 0 ? tl0 : i.uv).rgb;
        if (tlw >= 0) {
            g = lerp(g, gloss1.Sample(smp, tl1).rgb, saturate(tlw));
            if (more) g = lerp(g, matmap2.Sample(smp, tl2).rgb, saturate(tlw - 1));
            if (more && mlCount > 3.5) g = lerp(g, matmap3.Sample(smp, tl3).rgb, saturate(tlw - 2));
        }
        [branch] if (shineHow.w > 0.5 && shineHow.w < 2.5) {      // far ground: its gloss is stored, not its roughness; no metal
            if (shineHow.w > 1.5) g = lerp(g, gloss1.Sample(smp, i.uv1).rgb, saturate(i.wt.r));
            glancing = 2 * g.b - 1; g = float3(0, 1 - g.g, 0);
        }
        if (leaf) { leafThin = 1 - g.r; g.r = 0; }
        g.r = saturate(g.r - dirtHow.y * dirty); dull = dirtHow.x * dirty;
        shine.colour = Lin(base); shine.metal = g.r; shine.rough = saturate(g.g + finer); shine.shade = 1; shine.coatRough = 0.5;
        base = pow(max(shine.colour * (1 - g.r), 0), 1 / 2.2);
        mirrors = params.y > 1.5 && params.y < 4.5 ? shineHow.x / max(opacity, 1e-3) : 1;      // (the blend multiplies by the colour's opacity)
    }
    if (TERRAIN && mr.x >= 0) { shine.rough = saturate(dot(mr, tw) + finer); glancing = dot(glance, tw); shine.shade = 1; shine.coatRough = 0.5; mirrors = 1; }
    room = inside > 0.5;
    float3 n = normalize(i.n);
    [branch] if (params.x > 0.5 && sun.w > 0.5 && relief < -1.5) {      // far ground: its pictures hold directions in the world (two channels: the third reads 0, and is 1)
        float3 m = nrm0.Sample(smp, i.uv).rgb; if (m.b < 0.002) m.b = 1;
        if (sun.w > 1.5 && LAYW > 2.5) { float3 m1 = nrm1.Sample(smp, i.uv1).rgb; if (m1.b < 0.002) m1.b = 1; m = lerp(m, m1, saturate(i.wt.r)); }
        n = normalize(m * 2 - 1);
    } else if (params.x > 0.5 && sun.w > 0.5 && dot(i.tg.xyz, i.tg.xyz) > 1e-4) {   // normal map (tangent space)
        const float3 n0 = n, t = normalize(i.tg.xyz - n * dot(i.tg.xyz, n)); const float hand = i.tg.w < 0 ? -1 : 1;
        const float3 b = cross(t, n) * hand;       // the way the picture's v grows
        float2x2 turn = float2x2(1, 0, 0, 1);      // relief lying by uv0, into t and b: these belong to uv1 where there is one
        if (i.vx.w > 0.25) { const float2 a = normalize(i.vx.yz * 2 - 1 + 1e-5); const float h = i.vx.w < 0.75 ? -1 : 1; turn = float2x2(a.x, a.y * hand, -a.y * h, a.x * h * hand); }
        float3 m;
        if (tlw >= 0) {                            // two-layer material: blended like its colours, less colour1.g
            float k = params.y > 3.5 ? tlw : max(0, tlw - i.vx.x);
            m = Lying(nrm0.Sample(smp, tl0).rgb, tlSet0, turn);
            float3 dk = lerp(LyingDetail(d0, tlSet0, turn), LyingDetail(d1, tlSet1, turn), saturate(k));
            if (sun.w > 1.5) m = lerp(m, Lying(nrm1.Sample(smp, tl1).rgb, tlSet1, turn), saturate(k));
            if (more && sun.w > 1.5) {
                m = lerp(m, Lying(nrm2.Sample(smp, tl2).rgb, mlSet2.x, turn), saturate(k - 1)); dk = lerp(dk, LyingDetail(d2, mlSet2.x, turn), saturate(k - 1));
                if (mlCount > 3.5) { m = lerp(m, Lying(nrm3.Sample(smp, tl3).rgb, mlSet3.x, turn), saturate(k - 2)); dk = lerp(dk, LyingDetail(d3, mlSet3.x, turn), saturate(k - 2)); }
            }
            m = Fine(m, dk, 1);
        } else if (sun.w > 1.5) {                  // terrain: one normal map per layer, same weights as the colours
            float3 l0 = Bump(nrm0.Sample(smp, SetUV(i, uvSet.x)).rgb, nStrength.x), l1 = Bump(nrm1.Sample(smp, SetUV(i, uvSet.y)).rgb, nStrength.y);
            float3 l2 = Bump(nrm2.Sample(smp, SetUV(i, uvSet.z)).rgb, nStrength.z), l3 = Bump(nrm3.Sample(smp, SetUV(i, uvSet.w)).rgb, nStrength.w);
            l0.xy += d0.xy; l1.xy += d1.xy; l2.xy += d2.xy; l3.xy += d3.xy;
            m = LyingDetail(l0, uvSet.x, turn) * tw.x + LyingDetail(l1, uvSet.y, turn) * tw.y + LyingDetail(l2, uvSet.z, turn) * tw.z + LyingDetail(l3, uvSet.w, turn) * tw.w;
            const float much = dot(tbStrength, tw);
            if (sun.w > 2.5 && much > 1e-3) {      // the relief that goes with the tint texture, laid over it ("reoriented normal mapping")
                float2 u = MapUV(i, tbSet) * tbPlace.xy + tbPlace.zw;
                if (tbClamp > 0) u = saturate(tbClamp > 1 ? u * 0.99609375 + 0.001953125 : u);
                float2 x = (tbump.Sample(smp, u).rg * 2 - 1) * much; if (tbSet < 1.5 || tbSet > 2.5) x = mul(x, turn);
                const float3 up = float3(x, 1 + sqrt(max(1 - dot(x, x), 1e-4))), on = normalize(m) * float3(-1, -1, 1);
                m = up * dot(up, on) / up.z - on;
            }
        } else {
            const bool painted = LAYW > 1.5 && LAYW < 2.5;      // (paint: same layout as its colours)
            m = Fine(Lying(nrm0.Sample(smp, painted ? i.uv1 : i.uv).rgb, painted ? 2 : 1, turn), LyingDetail(d0, painted ? 2 : 1, turn), nrmScale); if (vehicle) { m.xy += 2 * pressed; m.xy = lerp(m.xy, grain, dirtAll) + mudGrain; }
        }
        if (params.y > 1.5 && params.y < 4.5) {    // decal: laid over the ground's normal (taken as its own surface's)
            float k = saturate(alpha / max(op, 1e-3)) * relief;
            m = lerp(float3(0, 0, 1), m, k);
        }
        n = normalize(t * m.x + b * m.y + (leafAway ? -n : n) * m.z);
        if (params.w < -0.5) {                     // the light with and without it, halved: multiplied in as 2 x source x picture
            float3 S = SunDir(); float3 n1 = n0; if (!Studio() && dot(n1, cam.xyz - i.w) < 0) { n = -n; n1 = -n1; }
            float a = Studio() ? abs(dot(n, S)) : saturate(dot(n, S)), b0 = Studio() ? abs(dot(n1, S)) : saturate(dot(n1, S)), h = Hemi(n), h0 = Hemi(n1);
            float q = (h + 0.8 * a) / (h0 + 0.8 * b0);
            if (!Studio()) {
                const float3 lw = float3(0.2125, 0.7154, 0.0721);
                q = pow(dot(Amb(n) + SunL() * a, lw) / max(dot(Amb(n1) + SunL() * b0, lw), 1e-6), Shown() ? 1 / 2.2 : 1);
                if (room) q = 1;
            }
            float fg = Studio() ? 1 : exp(-length(i.w - cam.xyz) * aFog.x);
            o.c = float4(clamp(lerp(1, q, fg) * 0.5, 0, 2).xxx, 1);
            o.d = float4(saturate(a / max(b0, 0.05) * 0.5).xxx, 1); o.a = o.n = float4(0.5, 0.5, 0.5, 1);
            return o;
        }
    }
    else if (leafAway) n = -n;
    if (params.w < -0.5) { o.c = o.d = o.a = o.n = 0.5; return o; }
    const float3 S = SunDir(), v = normalize(cam.xyz - i.w);
    bool fromBehind = false; float d, hemi = Hemi(n); float3 amb, dir;      // light of the sky and of the sun
    if (Studio()) { d = abs(dot(n, S)); amb = pow(hemi, 2.2); dir = pow(hemi + 0.8 * d, 2.2) - amb; amb *= Dim(); dir *= Dim(); }
    else {
        if (!leaf && dot(i.n, v) < 0) n = -n;      // seen from behind
        d = saturate(dot(n, S));
        float farThin = 0; [branch] if (relief < -1.5) { farThin = thinTex.Sample(smp, i.uv).g; if (shineHow.w > 1.5) farThin = lerp(farThin, matmap2.Sample(smp, i.uv1).g, saturate(i.wt.r)); }
        const float thin = leaf ? leafThin : (TERRAIN ? dot(through, tw) : relief < -1.5 ? farThin : saturate(-relief)) * (1 - shine.metal);
        const bool ground = TERRAIN || relief < -1.5; if (!ground && thin > 0.001 || leaf) thinLit = thin;
        [branch] if (thin > 0.001) {
            const float back = Through(thin, n, v, S);
            // the ground has no other side: a slope away from the sun lies in its own shadow, only its relief is lit from behind
            const float open = ground ? saturate(dot(normalize(i.n), S) * 10) : 1;
            d = d * front * (1 - 0.5 * pow(1 - d, 5)) + back * open; fromBehind = !ground && back > 0.001;
        }
        amb = Amb(n); dir = SunL() * d;
    }
    float3 lin = Lin(base);
    const float mirrored = onePad > 0.5 ? onePad - 1 : 0.04;
    const bool own = mirrors > 0, blended = params.y > 1.5 && params.y < 4.5;
    if (own && !leaf && dot(n, v) < 0) n = -n;
    if (own && !vehicle) shine.rough *= 1 + glancing * pow(1 - saturate(dot(n, v)), 5);      // mostly smoother at a glance
    if (own) shine.rough = saturate(shine.rough + dull);
    Film film = (Film)0; const float2 wx = ddx(i.w.xy), wy = ddy(i.w.xy); const float3 nx = ddx(n), ny = ddy(n);
    [branch] if (aWet.x > 0 && inside < 0.5 && !Studio()) {
        const bool plant = leaf || i.tn.a > 0;
        film = Soak(i.w, normalize(i.n), n, own ? lerp(mirrored, shine.colour, shine.metal) : 0.04, own ? shine.rough : 0.7, plant ? 0.5 : 1, wx, wy, lin);
        // relief finer than a pixel: the film mirrors as much rougher (the game evens it out over its frames)
        const float fine2 = min(0.5 * (dot(nx, nx) + dot(ny, ny)), 0.25) * (1 - film.pool); film.rough = pow(film.rough * film.rough * film.rough * film.rough + fine2, 0.25);
        if (plant) { film.much *= 0.35; film.rough = 0.3; film.pool = 0; film.n = n; }
    }
    // A decal is mixed into what lies under it before anything is mirrored, as in the game: reflectance and roughness by its gloss' own strength. The blend that
    // follows only knows the colour's: the decal gives what the mix mirrors, less what the blend leaves of what the ground mirrored
    float3 f0 = own ? lerp(mirrored, shine.colour, shine.metal) : 0.04; float rough = own ? shine.rough : 1, share = 1, gain = 1; float4 low = 0;
    const bool laid = own && blended;
    if (laid) {
        low = beneath.Load(int2(i.p.xy), 0); if (low.r > 0 && low.b == 0) low.gb = low.r; low.rgb *= low.rgb; share = clamp(alpha, 1e-4, 1); const float k = saturate(share * mirrors); gain = 1 / share;
        if (low.a > 0) { f0 = lerp(low.rgb, f0, k); rough = lerp(low.a, rough, k); } else gain *= k;
    }
    [branch] if (backHow.z > 0 && params.x > 0.5) {
        backA = backHow.z; backMuch = lerp(backHow.x, backHow.y, saturate(tlw)); if (backHow.w == 1) backMuch *= thinTex.Sample(smp, i.uv).r;
        if (backHow.w > 1.5) { const float far = 100, k = lerp(0.9999, 0.5, saturate(dot(n, v))); backMuch *= saturate((far - length(i.w - cam.xyz)) / (far * (1 - k))); }      // globalRRFadeDistance, globalRRFadeSoftness
    } else if ((blended || params.y > 4.5) && params.x > 0.5 && params.w > -0.5) {      // a decal or a text leaves the surface its way of sending light back and gives it another colour: white letters shine white
        const float4 on = beneath.Load(int2(i.p.xy), 0);
        if (on.r > 0 && on.b == 0) { backMuch = saturate(on.g > 0.5 ? on.g * 2 - 1 : on.g * 2); backA = on.g > 0.5 ? 0.0225 : 0.5625; }
    }
    float3 wide = 0;                               // the part of it that comes from all around
    Lit lamp = LampLight(i.w, i.p.xy, n, v, f0, rough, mirrors);
    [branch] if (laid && low.a > 0) lamp.mirror -= (1 - share) * LampLight(i.w, i.p.xy, n, v, low.rgb, low.a, 1).mirror;
    if (!Studio()) { if (room) { amb += lamp.bounce * pow(Hemi(n), 2.2) * 12.5; roomLight = amb * 10; } wide = amb; amb += lamp.diffuse; } else if (aSun.w > 0.5) amb += lamp.diffuse;
    if (mirrors > 0) {                             // light in linear colour: the base like everything else, then what it mirrors
        float3 h = normalize(v + S), r = reflect(-v, n);
        float nv = max(leaf ? abs(dot(n, v)) : dot(n, v), 1e-3), nl = saturate(dot(n, S)), nh = saturate(dot(n, h)), vh = saturate(dot(v, h));
        float3 fr = f0 + (1 - f0) * pow(1 - vh, 5);
        float cf = 0.04 + 0.96 * pow(1 - vh, 5);
        float3 lit = fr * Glint(rough, nh, nl, nv, vh) * nl, all = Around(r, rough, inside) * Fresnel(f0, rough, nv) * shine.shade;
        [branch] if (laid) {
            if (low.a > 0) {
                lit -= (1 - share) * (low.rgb + (1 - low.rgb) * pow(1 - vh, 5)) * Glint(low.a, nh, nl, nv, vh) * nl;
                all -= (1 - share) * Around(r, low.a, inside) * Fresnel(low.rgb, low.a, nv);
            }
            lit *= gain; all *= gain;
        }
        float ce = Fresnel(0.04, shine.coatRough, nv).x * shine.coat;
        lit = lit * (1 - cf * shine.coat) + cf * shine.coat * Glint(shine.coatRough, nh, nl, nv, vh) * nl;
        all = all * (1 - ce) + ce * Around(r, shine.coatRough, inside) * shine.shade;
        amb = lin * amb * lerp(1, shine.shade, 0.6) * (1 - ce) + all + lamp.mirror * gain;
        dir = lin * dir * (1 - ce) + SunL() * lit; wide *= lin * lerp(1, shine.shade, 0.6) * (1 - ce);
    } else { amb *= lin; dir *= lin; wide *= lin; }
    [branch] if (backMuch > 0) {
        const float nl = Studio() ? 0 : saturate(dot(n, S));
        amb += lin * backMuch * lamp.back; if (nl > 0) dir += lin * backMuch * SunL() * front * Back(nl, max(dot(n, v), 1e-3), saturate(dot(S, v)), saturate(dot(v, normalize(v + S))), f0, 0.0047);
    }
    [branch] if (film.much > 0.01) {               // the water on it, a second surface
        float3 fn = film.n, r = reflect(-v, fn), h = normalize(v + S); float nv = max(dot(fn, v), 1e-3), nl = saturate(dot(fn, S)), vh = saturate(dot(v, h));
        float e = Fresnel(0.02, film.rough, nv).x * film.much, f = (0.02 + 0.98 * pow(1 - vh, 5)) * film.much, dist = length(i.w - cam.xyz);
        if (film.pool > 0) r.z = max(r.z, 0.01); float3 m = Around(r, film.rough, 0);
        [branch] if (e > 0.02 && dist < 200) { float3 even = reflect(-v, normalize(lerp(normalize(i.n), fn, film.pool))); even.z = max(even.z, 0.01); float4 q = PastMirror(i.w, even, dist, film.pool > 0.3 ? 24 : 16, 0.03 * (1 - film.pool)); m = lerp(m, q.rgb, q.a * lerp(0.7, 1, film.pool)); }
        amb = amb * (1 - e) + m * e + LampLight(i.w, i.p.xy, fn, v, 0.02, max(film.rough, 0.1), 1).mirror * film.much;
        dir = dir * (1 - f) + SunL() * f * Glint(film.rough, saturate(dot(fn, h)), nl, nv, vh) * nl; wide *= 1 - e;
    }
    float3 glow = 0; if (gCol.w > 0 && aMore.z > 0) { glow = Glow(i, abs(dot(n, v))); amb += glow; }
#if ROOM
    amb += roomShine;
#endif
    alpha = saturate(alpha);      // read outside a triangle's edge it passes 1, and in 16 bits the blend then gives less than nothing or a blaze for the bloom
    o.c = float4(Bright(Haze(amb + dir, i.w)), alpha);
    if (mirrors > 0 && !blended) {
        o.s = float4(sqrt(saturate(f0)), clamp(rough, 0.006, 1));
        if (backMuch > 0.01 && shine.metal < 0.5) o.s.gb = float2(backA < 0.1 ? 0.502 + 0.498 * backMuch : 0.49 * backMuch, 0);      // sends light back: blue 0, green how much, from 0.5 on by prisms
    }
    if (gCol.w > 0 && params.y < 1.5) {            // for the decals on it: how much of this is its own light
        const float3 lw = float3(0.2125, 0.7154, 0.0721); o.c.a = 1 + saturate(1 - dot(Bright(Haze(amb + dir - glow, i.w)), lw) / max(dot(o.c.rgb, lw), 1e-6));
    }
    o.d = float4(room ? 0 : max(o.c.rgb - Bright(Haze(amb, i.w)), 0), fromBehind && (leaf || alpha > 0.999) ? 2 : KIND == 3 && i.tn.a == 0 && i.tn.g > 0 ? 4 + i.tn.g : alpha);      // 2, 4 + metres: where its shadow ray starts (rt_shadow.hlsl)
    if (laid && !Studio()) {                       // it may take light away: a dull patch on a shining floor
        o.c.rgb = clamp(Haze(amb + dir, i.w), -60000, 60000); if (!room) o.d.rgb = o.c.rgb - Haze(amb, i.w);
    }
    [branch] if (dirtHow.w > 0 && params.y > 1.5 && params.y < 4.5) {      // light under a decal that leaves it: what the blend takes away is given back
        const float4 u = under.Load(int3(i.p.xy, 0)); o.c.rgb += u.rgb * saturate(u.a - 1) * saturate(1 - (1 - dirtHow.w) / max(opacity, 1e-3));
    }
    o.a = float4(Thinned(wide, i.w), alpha); o.n = float4(n * 0.5 + 0.5, alpha);
    return o;
}
