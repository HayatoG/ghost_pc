// Executa instrucoes que escrevem um registrador de uso geral, com os 128 bits: entrada "caso" + rs, rt, rd
// (cada um baixo e alto), saida rd baixo e alto. Registradores fixos: rs = $4, rt = $5, destino = $6.
#include "ps2_runtime_macros.h"
#include <cstdio>
#include <memory>
#include "cases.inc"

void PS2Runtime::SignalException(R5900Context*, PS2Exception)
{
}

int main()
{
    auto ctx = std::make_unique<R5900Context>();
    unsigned index = 0;
    unsigned long long v[6];
    while (std::scanf("%u %llx %llx %llx %llx %llx %llx", &index, &v[0], &v[1], &v[2], &v[3], &v[4], &v[5]) == 7)
    {
        for (int reg = 0; reg < 3; ++reg)
            ctx->r[4 + reg] = _mm_set_epi64x(static_cast<long long>(v[reg * 2 + 1]), static_cast<long long>(v[reg * 2]));
        ctx->hi = ctx->lo = ctx->hi1 = ctx->lo1 = 0;
        ctx->sa = 0;
        ctx->f[0] = 0.0f;
        ctx->fcr31 = 0;
        ctx->vi[1] = 0;
        kOps[index](nullptr, ctx.get(), nullptr);
        std::printf("%llx %llx\n", static_cast<unsigned long long>(_mm_extract_epi64(ctx->r[6], 0)),
                    static_cast<unsigned long long>(_mm_extract_epi64(ctx->r[6], 1)));
    }
}
