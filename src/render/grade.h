// The last steps of the game's picture (PS_Composite): the screen's gradient, the tone curve and what the eye sees in the dark.
// They come once, when everything is in the picture (bloom.cpp); Grade is filled by WorldView from the timecycle (postfx_*).
#pragma once
struct Grade { float top[4], mid[4], low[4], night[4], eye[4]; };      // top.w: E of the tone curve, mid.w: where the middle is; night: colour, strength; eye: scale, bias, cd/m2 per exposed unit, 1 / height
