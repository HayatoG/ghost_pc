// Executa o C++ levantado sobre vetores: entrada "caso rs rt hi lo" (hex), saida "rd hi lo".
// Registradores fixos: rs = $4, rt = $5, destino = $6.
#include "ps2_runtime_macros.h"
#include <cstdio>
#include <memory>
#include "cases.inc"

// ADD/SUB/ADDI chamam isto em estouro. Os vetores sem estouro nunca deveriam chegar aqui: se chegarem,
// a marca em LO aparece como divergencia no oraculo.
void PS2Runtime::SignalException(R5900Context* ctx, PS2Exception)
{
    ctx->lo = 0xBADBADBADULL;
}

int main()
{
    auto ctx = std::make_unique<R5900Context>();
    unsigned index = 0;
    unsigned long long rs = 0, rt = 0, hi = 0, lo = 0, rd = 0;
    while (std::scanf("%u %llx %llx %llx %llx %llx", &index, &rs, &rt, &rd, &hi, &lo) == 6)
    {
        ctx->r[4] = _mm_set_epi64x(0, static_cast<long long>(rs));
        ctx->r[5] = _mm_set_epi64x(0, static_cast<long long>(rt));
        ctx->r[6] = _mm_set_epi64x(0, static_cast<long long>(rd));
        ctx->hi = hi;
        ctx->lo = lo;
        kOps[index](nullptr, ctx.get(), nullptr);
        std::printf("%llx %llx %llx\n",
                    static_cast<unsigned long long>(_mm_extract_epi64(ctx->r[6], 0)),
                    static_cast<unsigned long long>(ctx->hi),
                    static_cast<unsigned long long>(ctx->lo));
    }
}
