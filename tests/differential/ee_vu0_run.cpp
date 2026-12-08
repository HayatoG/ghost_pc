// Executa o C++ levantado de COP2 (VU0 macro): entrada "caso" + 18 palavras de 32 bits (vf1 vf2 vf3 ACC,
// q, i), saida vf3, ACC, q, MAC, clip, status, vf0. Roda no modo de ponto flutuante do runtime.
#include "ps2_runtime_macros.h"
#include "../../src/ee/ghost_fp_mode.h"
#include <bit>
#include <cstdio>
#include <memory>
#include "cases.inc"

static __m128 make(const unsigned* v)
{
    return _mm_castsi128_ps(_mm_set_epi32(static_cast<int>(v[3]), static_cast<int>(v[2]), static_cast<int>(v[1]),
                                          static_cast<int>(v[0])));
}

static void print(__m128 value)
{
    alignas(16) unsigned v[4];
    _mm_store_si128(reinterpret_cast<__m128i*>(v), _mm_castps_si128(value));
    std::printf("%x %x %x %x ", v[0], v[1], v[2], v[3]);
}

int main()
{
    ghost_set_guest_fp_mode();
    auto ctx = std::make_unique<R5900Context>();
    unsigned index = 0, v[18];
    while (std::scanf("%u", &index) == 1)
    {
        for (auto& value : v)
            if (std::scanf("%x", &value) != 1)
                return 4;
        ctx->vu0_vf[0] = _mm_set_ps(1.0f, 0.0f, 0.0f, 0.0f);
        ctx->vu0_vf[1] = make(v);
        ctx->vu0_vf[2] = make(v + 4);
        ctx->vu0_vf[3] = make(v + 8);
        ctx->vu0_acc = make(v + 12);
        ctx->vu0_q = std::bit_cast<float>(v[16]);
        ctx->vu0_i = std::bit_cast<float>(v[17]);
        ctx->vu0_mac_flags = 0;
        ctx->vu0_clip_flags = 0;
        ctx->vu0_status = 0;
        // O programa de referencia carrega o ACC com um VMULA, que deixa as flags do ACC na MAC.
        ghost_vu0::flags(ctx.get(), ctx->vu0_acc, 0xF);
        ctx->vu0_status = 0;
        kOps[index](nullptr, ctx.get(), nullptr);
        print(ctx->vu0_vf[3]);
        print(ctx->vu0_acc);
        std::printf("%x %x %x %x ", std::bit_cast<unsigned>(ctx->vu0_q), ctx->vu0_mac_flags & 0xFFFFu,
                    ctx->vu0_clip_flags & 0xFFFFFFu, static_cast<unsigned>(ctx->vu0_status));
        print(ctx->vu0_vf[0]);
        std::putchar('\n');
    }
}
