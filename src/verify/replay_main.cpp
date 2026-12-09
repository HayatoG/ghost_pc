// Reexecucao avulsa de uma amostra do `verify` (tools/localize.py), com um traco do estado antes de cada
// instrucao. Le mem.bin (RAM + scratchpad), entry.bin e a tabela functions.inc geradas pelo script.
// Uso: replay.exe <alvo hex> <retorno hex> [parar_na_entrada_N_do_traco]
// Saida 3: falta levantar a funcao do endereco impresso em "falta <hex>".
#include "ps2_runtime_macros.h"
#include "ps2_runtime.h"
#include <ps2_recompiled_functions.h>
#include "ghost_fp_mode.h"
#include "ghost_verify.h"
#include <cstdio>
#include <cstdlib>
#include <vector>

struct Function
{
    uint32_t start, end;
    void (*call)(uint8_t *, R5900Context *, PS2Runtime *);
};
#include "functions.inc"

static std::vector<uint8_t> mem; // RAM + scratchpad
static FILE *trace;
static long long count = 0, stopAt = -1;

static uint8_t *at(uint32_t address)
{
    if ((address >> 28) == 7)
        return mem.data() + 0x02000000 + (address & 0x3FFF);
    return mem.data() + (address & 0x01FFFFFF);
}

static void save(const char *name, const void *data, size_t size)
{
    FILE *file = fopen(name, "wb");
    fwrite(data, 1, size, file);
    fclose(file);
}

void TRACE(const R5900Context *ctx, uint32_t pc)
{
    uint8_t state[ghost_verify::kStateBytes];
    ghost_verify::pack(*ctx, state);
    if (count++ == stopAt)
    {
        save("mem_stop.bin", mem.data(), mem.size());
        std::exit(0);
    }
    if (stopAt < 0)
    {
        fwrite(&pc, 4, 1, trace);
        fwrite(state, sizeof(state), 1, trace);
        if (count > 200000)
        {
            fprintf(stderr, "traco longo demais\n");
            std::exit(4);
        }
    }
}

#define ACCESS(bits, type)                                                                \
    type PS2Runtime::Load##bits(uint8_t *, R5900Context *, uint32_t a)                    \
    {                                                                                     \
        type value;                                                                       \
        std::memcpy(&value, at(bits == 128 ? a & ~15u : a), sizeof(value));               \
        return value;                                                                     \
    }                                                                                     \
    void PS2Runtime::Store##bits(uint8_t *, R5900Context *, uint32_t a, type value)       \
    {                                                                                     \
        std::memcpy(at(bits == 128 ? a & ~15u : a), &value, sizeof(value));               \
    }
ACCESS(8, uint8_t)
ACCESS(16, uint16_t)
ACCESS(32, uint32_t)
ACCESS(64, uint64_t)
ACCESS(128, __m128i)

void PS2Runtime::SignalException(R5900Context *, PS2Exception) { fprintf(stderr, "excecao\n"); }
bool PS2Runtime::eeCheckpointDue(uint32_t) noexcept { return false; }
void PS2Runtime::handleSyscall(uint8_t *, R5900Context *, uint32_t)
{
    fprintf(stderr, "syscall na reexecucao\n");
    std::exit(4);
}

static void execute(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime, uint32_t back)
{
    while (ctx->pc != back)
    {
        const Function *found = nullptr;
        for (const Function &function : kFunctions)
            if (ctx->pc >= function.start && ctx->pc < function.end)
                found = &function;
        if (!found)
        {
            printf("falta %x\n", ctx->pc);
            std::exit(3);
        }
        found->call(rdram, ctx, runtime);
    }
}

bool PS2Runtime::dispatchGuestBranch(uint8_t *rdram, R5900Context *ctx, uint32_t target, uint32_t, uint32_t back,
                                     GuestBranchKind kind, const char *)
{
    ctx->pc = target;
    if (kind != GuestBranchKind::DirectCall && kind != GuestBranchKind::IndirectCall)
        return false; // salto: o laco de quem chamou segue em ctx->pc
    execute(rdram, ctx, this, back);
    return true;
}

static std::vector<uint8_t> load(const char *name)
{
    FILE *file = fopen(name, "rb");
    fseek(file, 0, SEEK_END);
    std::vector<uint8_t> data(ftell(file));
    fseek(file, 0, SEEK_SET);
    if (fread(data.data(), 1, data.size(), file) != data.size())
        std::exit(5);
    fclose(file);
    return data;
}

int main(int argc, char **argv)
{
    if (argc < 3)
        return 2;
    const uint32_t target = static_cast<uint32_t>(strtoul(argv[1], nullptr, 16));
    const uint32_t back = static_cast<uint32_t>(strtoul(argv[2], nullptr, 16));
    if (argc > 3)
        stopAt = strtoll(argv[3], nullptr, 10);
    ghost_set_guest_fp_mode();
    mem = load("mem.bin");
    const auto in = load("entry.bin");
    static R5900Context ctx;
    auto get = [&in](uint32_t offset, void *into, size_t size) { std::memcpy(into, in.data() + offset, size); };
    get(0, ctx.r, 512);
    get(512, ctx.vu0_vf, 512);
    get(1024, &ctx.vu0_acc, 16);
    get(1040, ctx.f, 128);
    get(1168, &ctx.hi, 8);
    get(1176, &ctx.lo, 8);
    get(1184, &ctx.hi1, 8);
    get(1192, &ctx.lo1, 8);
    get(1200, &ctx.sa, 4);
    get(1204, &ctx.fcr31, 4);
    get(1208, &ctx.f_acc, 4);
    get(1212, &ctx.vu0_q, 4);
    get(1216, &ctx.vu0_i, 4);
    get(1220, &ctx.vu0_mac_flags, 4);
    get(1224, &ctx.vu0_status, 2);
    get(1228, &ctx.vu0_clip_flags, 4);
    for (int index = 1; index < 16; ++index)
        get(1232 + index * 4, &ctx.vi[index], 2);
    uint32_t random;
    get(1296, &random, 4);
    ctx.vu0_r = _mm_castsi128_ps(_mm_set1_epi32(static_cast<int>(random)));
    uint32_t eie;
    get(1232, &eie, 4);
    ctx.cop0_status = eie | 1;
    ctx.pc = target;
    if (stopAt < 0)
        trace = fopen("trace.bin", "wb");
    static uint8_t unused[64]; // os metodos acima nao usam o objeto
    execute(mem.data(), &ctx, reinterpret_cast<PS2Runtime *>(unused), back);
    if (trace)
        fclose(trace);
    uint8_t state[ghost_verify::kStateBytes];
    ghost_verify::pack(ctx, state);
    save("state_out.bin", state, sizeof(state));
    save("mem_out.bin", mem.data(), mem.size());
    return 0;
}
