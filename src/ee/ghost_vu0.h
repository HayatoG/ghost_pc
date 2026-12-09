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
    // Registrador R do gerador aleatorio: 23 bits, sempre lido como 0x3F800000 | R (1.0 <= v < 2.0).
    // Guardado cru na lane 0 de vu0_r (e' o que CTC2/CFC2 $vi20 escrevem e leem).
    inline uint32_t r_value(const R5900Context *ctx)
    {
        const uint32_t raw = static_cast<uint32_t>(_mm_cvtsi128_si32(_mm_castps_si128(ctx->vu0_r)));
        return 0x3F800000u | (raw & 0x7FFFFFu);
    }
    inline void set_r(R5900Context *ctx, uint32_t value)
    {
        ctx->vu0_r = _mm_castsi128_ps(_mm_set1_epi32(static_cast<int>(0x3F800000u | (value & 0x7FFFFFu))));
    }
    // mask: 8=x 4=y 2=z 1=w. vf0 e' constante.
    inline void write_r(R5900Context *ctx, unsigned ft, unsigned mask)
    {
        if (ft == 0)
            return;
        alignas(16) uint32_t bits[4];
        _mm_store_si128(reinterpret_cast<__m128i *>(bits), _mm_castps_si128(ctx->vu0_vf[ft]));
        for (unsigned index = 0; index < 4; ++index)
            if ((mask >> (3 - index)) & 1u)
                bits[index] = r_value(ctx);
        ctx->vu0_vf[ft] = _mm_castsi128_ps(_mm_load_si128(reinterpret_cast<const __m128i *>(bits)));
    }
    inline uint32_t lane_bits(const R5900Context *ctx, unsigned reg, unsigned index)
    {
        alignas(16) uint32_t bits[4];
        _mm_store_si128(reinterpret_cast<__m128i *>(bits), _mm_castps_si128(ctx->vu0_vf[reg]));
        return bits[index];
    }
    inline void vrinit(R5900Context *ctx, unsigned fs, unsigned fsf) { set_r(ctx, lane_bits(ctx, fs, fsf)); }
    inline void vrxor(R5900Context *ctx, unsigned fs, unsigned fsf) { set_r(ctx, r_value(ctx) ^ lane_bits(ctx, fs, fsf)); }
    inline void vrget(R5900Context *ctx, unsigned ft, unsigned mask) { write_r(ctx, ft, mask); }
    // Avanca o registrador de deslocamento realimentado (bits 4 e 22) e grava o novo valor.
    inline void vrnext(R5900Context *ctx, unsigned ft, unsigned mask)
    {
        const uint32_t r = r_value(ctx);
        set_r(ctx, (r << 1) | (((r >> 4) ^ (r >> 22)) & 1u));
        write_r(ctx, ft, mask);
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
    // Flags de uma operacao FMAC, tiradas do resultado. mask: 8=x 4=y 2=z 1=w; componentes fora dela zeram.
    // MAC: Z bits 0-3, S 4-7, U 8-11, O 12-15 (em cada grupo, x e' o bit mais alto).
    // Status: Z S U O (bits 0-3) e as copias "sticky" (bits 6-9); I e D (bits 4, 5, 10, 11) ficam.
    // keep: bits da MAC anterior que ficam (o produto vetorial OPMULA/OPMSUB preserva os de w, 0x1111).
    // Limite: com truncamento um estouro vira o maximo finito, entao O so' aparece com expoente 255.
    inline void flags(R5900Context *ctx, __m128 result, unsigned mask, uint32_t keep = 0)
    {
        alignas(16) uint32_t bits[4];
        _mm_store_si128(reinterpret_cast<__m128i *>(bits), _mm_castps_si128(result));
        uint32_t mac = ctx->vu0_mac_flags & keep;
        for (unsigned index = 0; index < 4; ++index)
        {
            const unsigned position = 3 - index;
            if (((mask >> position) & 1u) == 0)
                continue;
            const uint32_t exponent = (bits[index] >> 23) & 0xFFu, mantissa = bits[index] & 0x7FFFFFu;
            mac |= static_cast<uint32_t>(exponent == 0) << position;
            mac |= (bits[index] >> 31) << (position + 4);
            mac |= static_cast<uint32_t>(exponent == 0 && mantissa != 0) << (position + 8);
            mac |= static_cast<uint32_t>(exponent == 0xFFu) << (position + 12);
        }
        const uint32_t summary = static_cast<uint32_t>((mac & 0x000Fu) != 0) |
                                 static_cast<uint32_t>((mac & 0x00F0u) != 0) << 1 |
                                 static_cast<uint32_t>((mac & 0x0F00u) != 0) << 2 |
                                 static_cast<uint32_t>((mac & 0xF000u) != 0) << 3;
        ctx->vu0_mac_flags = mac;
        ctx->vu0_status = static_cast<uint16_t>((ctx->vu0_status & 0x0FF0u) | summary | (summary << 6));
    }
}
