// Operacoes do VU0 em modo macro que o lifter fixado traduz errado. Conferidas por
// tests/differential/test_ee_vu0.py. Incluida no fim de ps2_runtime_macros.h por tools/patch_lifter.py.
#pragma once
#include <cmath>
#include <cstdint>

namespace ghost_vu0
{
    inline float lane(const R5900Context *ctx, unsigned reg, unsigned index)
    {
        alignas(16) float values[4];
        _mm_store_ps(values, ctx->vu0_vf[reg]);
        return values[index];
    }

    // Q = fs.fsf / ft.ftf, com as regras de divisao do PS2 (x/0 = +-maximo).
    inline void vdiv(R5900Context *ctx, unsigned fs, unsigned fsf, unsigned ft, unsigned ftf)
    {
        ctx->vu0_q = ps2_fdiv(lane(ctx, fs, fsf), lane(ctx, ft, ftf));
    }
    inline void vsqrt(R5900Context *ctx, unsigned ft, unsigned ftf) // sqrt(|ft|)
    {
        ctx->vu0_q = ps2_fsqrt(lane(ctx, ft, ftf));
    }
    inline void vrsqrt(R5900Context *ctx, unsigned fs, unsigned fsf, unsigned ft, unsigned ftf) // fs / sqrt(|ft|)
    {
        ctx->vu0_q = ps2_frsqrt(lane(ctx, fs, fsf), lane(ctx, ft, ftf));
    }
    // CLIPw.xyz: para cada eixo, bit par = acima de +|w|, bit impar = abaixo de -|w|; historico de 4 pontos.
    inline void vclip(R5900Context *ctx, unsigned fs, unsigned ft)
    {
        const float limit = std::fabs(lane(ctx, ft, 3));
        uint32_t flags = 0;
        for (unsigned axis = 0; axis < 3; ++axis)
        {
            const float value = lane(ctx, fs, axis);
            flags |= static_cast<uint32_t>(value > limit) << (axis * 2);
            flags |= static_cast<uint32_t>(value < -limit) << (axis * 2 + 1);
        }
        ctx->vu0_clip_flags = ((ctx->vu0_clip_flags << 6) | flags) & 0xFFFFFFu;
    }
}
