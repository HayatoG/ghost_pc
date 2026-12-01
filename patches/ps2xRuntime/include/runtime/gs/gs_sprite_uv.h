#pragma once
// Texture coordinates of a GS sprite, as the GS computes them (and PCSX2's software rasterizer,
// GSRasterizer::DrawSprite): the pixel at integer coordinate X samples
//     t(X) = tA + (X - xA) * (tB - tA) / (xB - xA)
// with the exact (sub-pixel) vertex positions and the exact UV of each vertex (U/V in 1/16 texel,
// or S/Q * size). Each coordinate follows the vertex it belongs to, so a sprite given right-to-left
// is mirrored. Point sampling then takes floor(t); bilinear takes t - 0.5.
//
// Truncating UV to whole texels and sampling at pixel centres (X + 0.5) gives the same result only
// for 1:1 mappings. Ghost in the Shell's color-matrix pass reads its 32-bit frame as PSMT8 with
// 3 texel rows per pixel (V 0.5..18.5 over 6 lines): the GS reads rows 0, 3, 6...; the old rule read
// 1, 4, 7..., i.e. another byte of the pixel, which showed as green/magenta fringes on bright edges.
#include "runtime/gs/gs_types.h"

#include <cmath>

struct GSSpriteAxisMap
{
    float t0 = 0.0f; // coordinate at pixel 0 of the axis (window space, offset removed)
    float dt = 0.0f; // per pixel

    float At(int pixel) const { return t0 + dt * static_cast<float>(pixel); }
};

struct GSSpriteTexMap
{
    GSSpriteAxisMap u;
    GSSpriteAxisMap v;
};

inline GSSpriteAxisMap gsSpriteAxisMap(float pA, float pB, float tA, float tB)
{
    GSSpriteAxisMap m;
    const float dp = pB - pA;
    m.dt = (std::fabs(dp) > 1.0e-6f) ? (tB - tA) / dp : 0.0f;
    m.t0 = tA - m.dt * pA;
    return m;
}

// Window-space positions use the same integer XYOFFSET as the sprite coverage (ceil(x) - (ofx >> 4)).
inline GSSpriteTexMap gsSpriteTexMap(const GSPrimitiveBatch &batch, int texW, int texH)
{
    const GSVertex &a = batch.vertices[0];
    const GSVertex &b = batch.vertices[1];
    const auto &ctx = batch.state.context;
    const float ofx = static_cast<float>(ctx.xyoffset.ofx >> 4);
    const float ofy = static_cast<float>(ctx.xyoffset.ofy >> 4);
    float ua, va, ub, vb;
    if (batch.state.prim.fst)
    {
        ua = static_cast<float>(a.u) / 16.0f;
        va = static_cast<float>(a.v) / 16.0f;
        ub = static_cast<float>(b.u) / 16.0f;
        vb = static_cast<float>(b.v) / 16.0f;
    }
    else
    {
        const float qa = std::fabs(a.q) > 1.0e-8f ? std::fabs(a.q) : 1.0f;
        const float qb = std::fabs(b.q) > 1.0e-8f ? std::fabs(b.q) : 1.0f;
        ua = (a.s / qa) * static_cast<float>(texW);
        va = (a.t / qa) * static_cast<float>(texH);
        ub = (b.s / qb) * static_cast<float>(texW);
        vb = (b.t / qb) * static_cast<float>(texH);
    }
    GSSpriteTexMap m;
    m.u = gsSpriteAxisMap(a.x - ofx, b.x - ofx, ua, ub);
    m.v = gsSpriteAxisMap(a.y - ofy, b.y - ofy, va, vb);
    return m;
}
