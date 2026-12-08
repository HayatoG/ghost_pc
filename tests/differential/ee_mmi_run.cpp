// Executa o C++ levantado de MMI: entrada "caso" + 10 palavras de 64 bits (rs rt rd hi lo, baixa e alta),
// saida rd hi lo. HI/LO de 128 bits sao hi/hi1 e lo/lo1. Registradores fixos: rs = $4, rt = $5, rd = $6.
#include "ps2_runtime_macros.h"
#include <cstdio>
#include <memory>
#include "cases.inc"

static __m128i make(const unsigned long long* v)
{
    return _mm_set_epi64x(static_cast<long long>(v[1]), static_cast<long long>(v[0]));
}

int main()
{
    auto ctx = std::make_unique<R5900Context>();
    unsigned index = 0;
    unsigned long long v[10];
    while (std::scanf("%u", &index) == 1)
    {
        for (auto& value : v)
            if (std::scanf("%llx", &value) != 1)
                return 4;
        ctx->r[4] = make(v);
        ctx->r[5] = make(v + 2);
        ctx->r[6] = make(v + 4);
        ctx->hi = v[6];
        ctx->hi1 = v[7];
        ctx->lo = v[8];
        ctx->lo1 = v[9];
        ctx->sa = 0;
        kOps[index](nullptr, ctx.get(), nullptr);
        std::printf("%llx %llx %llx %llx %llx %llx\n",
                    static_cast<unsigned long long>(_mm_extract_epi64(ctx->r[6], 0)),
                    static_cast<unsigned long long>(_mm_extract_epi64(ctx->r[6], 1)),
                    static_cast<unsigned long long>(ctx->hi), static_cast<unsigned long long>(ctx->hi1),
                    static_cast<unsigned long long>(ctx->lo), static_cast<unsigned long long>(ctx->lo1));
    }
}
