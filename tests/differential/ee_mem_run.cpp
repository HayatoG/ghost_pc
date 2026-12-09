// Executa loads/stores levantados. Entrada: "caso rs rt rd bytes(32 hex)"; saida: "rd bytes".
// Registradores fixos: base = $4, fonte de store = $5, destino de load = $6. Janela em kWindow.
#include "ps2_runtime_macros.h"
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <vector>
#include "cases.inc"

// So' para enderecos especiais (scratchpad/MMIO), fora deste teste: chegar aqui encerra com erro.
uint8_t PS2Runtime::Load8(uint8_t*, R5900Context*, uint32_t) { std::exit(3); }
uint16_t PS2Runtime::Load16(uint8_t*, R5900Context*, uint32_t) { std::exit(3); }
uint32_t PS2Runtime::Load32(uint8_t*, R5900Context*, uint32_t) { std::exit(3); }
uint64_t PS2Runtime::Load64(uint8_t*, R5900Context*, uint32_t) { std::exit(3); }
__m128i PS2Runtime::Load128(uint8_t*, R5900Context*, uint32_t) { std::exit(3); }
void PS2Runtime::Store128(uint8_t*, R5900Context*, uint32_t, __m128i) { std::exit(3); }
void PS2Runtime::Store64(uint8_t*, R5900Context*, uint32_t, uint64_t) { std::exit(3); }
void PS2Runtime::Store8(uint8_t*, R5900Context*, uint32_t, uint8_t) { std::exit(3); }
void PS2Runtime::Store16(uint8_t*, R5900Context*, uint32_t, uint16_t) { std::exit(3); }
void PS2Runtime::Store32(uint8_t*, R5900Context*, uint32_t, uint32_t) { std::exit(3); }

constexpr uint32_t kWindow = 0x2000u;
constexpr int kSize = 16;

int main()
{
    std::vector<uint8_t> ram(PS2_RAM_SIZE);
    auto ctx = std::make_unique<R5900Context>();
    unsigned index = 0;
    unsigned long long rs = 0, rt = 0, rd = 0;
    char hex[2 * kSize + 1] = {};
    while (std::scanf("%u %llx %llx %llx %32s", &index, &rs, &rt, &rd, hex) == 5)
    {
        for (int i = 0; i < kSize; ++i)
        {
            unsigned byte = 0;
            std::sscanf(hex + 2 * i, "%2x", &byte);
            ram[kWindow + i] = static_cast<uint8_t>(byte);
        }
        ctx->r[4] = _mm_set_epi64x(0, static_cast<long long>(rs));
        ctx->r[5] = _mm_set_epi64x(0, static_cast<long long>(rt));
        ctx->r[6] = _mm_set_epi64x(0, static_cast<long long>(rd));
        kOps[index](ram.data(), ctx.get(), nullptr);
        std::printf("%llx ", static_cast<unsigned long long>(_mm_extract_epi64(ctx->r[6], 0)));
        for (int i = 0; i < kSize; ++i)
            std::printf("%02x", ram[kWindow + i]);
        std::printf("\n");
    }
}
