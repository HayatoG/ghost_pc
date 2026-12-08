// Executa funcoes levantadas com desvios: entrada "caso v0 a0 a1" (hex), saida "v0 a0 a1 retornou".
#include "ps2_runtime_macros.h"
#include <cstdio>
#include <memory>
#include "flow.inc"

// Os lacos para tras consultam o escalonador; aqui nunca ha' troca de thread.
bool PS2Runtime::eeCheckpointDue(uint32_t) noexcept
{
    return false;
}

void PS2Runtime::SignalException(R5900Context*, PS2Exception)
{
}

int main()
{
    constexpr uint32_t kReturn = 0x00FF0000u;
    auto ctx = std::make_unique<R5900Context>();
    unsigned index = 0;
    unsigned long long v0 = 0, a0 = 0, a1 = 0;
    while (std::scanf("%u %llx %llx %llx", &index, &v0, &a0, &a1) == 4)
    {
        ctx->r[2] = _mm_set_epi64x(0, static_cast<long long>(v0));
        ctx->r[4] = _mm_set_epi64x(0, static_cast<long long>(a0));
        ctx->r[5] = _mm_set_epi64x(0, static_cast<long long>(a1));
        ctx->r[31] = _mm_set_epi64x(0, kReturn);
        ctx->fcr31 = 0;
        ctx->pc = 0x00200000u + index * 0x100u;
        kFlows[index](nullptr, ctx.get(), nullptr);
        std::printf("%llx %llx %llx %d\n",
                    static_cast<unsigned long long>(_mm_extract_epi64(ctx->r[2], 0)),
                    static_cast<unsigned long long>(_mm_extract_epi64(ctx->r[4], 0)),
                    static_cast<unsigned long long>(_mm_extract_epi64(ctx->r[5], 0)),
                    ctx->pc == kReturn ? 1 : 0);
    }
}
