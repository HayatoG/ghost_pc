#ifndef PS2_NATIVE_LOCALIZED_H
#define PS2_NATIVE_LOCALIZED_H

// "Localized" copies of generated guest functions (tools/localize_guest_functions.py).
//
// The generator writes every guest register through R5900Context (ctx->r[], ctx->vu0_vf[], ctx->pc per
// instruction, ...). In the hot functions that memory traffic, not the arithmetic, is the cost: each value goes
// through a store and a reload, and the huge functions exceed MSVC's inline budget, so even the small GPR helpers
// (Ps2SetGprLow64, Ps2ExtractEpi64) are called out of line. The localizer rewrites a generated function so that
// the guest state it touches lives in C++ locals: loaded from ctx on entry, never read back from ctx (except after
// a call into the runtime), and every register write is also stored to ctx at once ("write-through"; only pc,
// branch_pc and in_delay_slot are written back at the exits). The expressions themselves are the generated ones,
// unchanged, so the result is bit for bit the same: same registers, same memory, same MAC flags, same calls to
// eeCheckpointDue/dispatchGuestBranch in the same order (cycle accounting and preemption points unchanged), same
// exits to the scheduler, same resume labels. Caveat shared with the generated code: everything is compiled with
// /fp:fast, so a comparison with a NaN operand has no fixed answer (PS2 floats have no NaN; it only shows up if
// guest data holds such bit patterns).
//
// Memory, checkpoints and calls go through an "environment" object, so the same body compiles twice:
//  * Ps2NativeLiveEnv: the real runtime (READ*/WRITE* macros, eeCheckpointDue, dispatchGuestBranch);
//  * Ps2NativeShadowEnv: a copy-on-write overlay of RDRAM and a private scratchpad, no cycle accounting, used by
//    the verification mode to run the native code next to the original without touching the game state.
//
// Generic: nothing here is specific to one game. The generated .inc (not versioned: it is derived from the
// game's code) defines the functions and a Ps2LocalizedFunctionInfo table; the game override module installs it.

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <vector>

#include "ps2_runtime_macros.h"
#include "ps2_runner_prelude.h"
#include "runtime/ps2_memory_map.h"

#if defined(_MSC_VER)
#define PS2N_INLINE __forceinline
#else
#define PS2N_INLINE inline __attribute__((always_inline))
#endif

// ---- GPR access on locals ------------------------------------------------------------------------------------
// A guest GPR N lives in two locals, n_rN_lo and n_rN_hi (the two 64-bit halves of ctx->r[N]). Each macro is the
// exact equivalent of the generator's GPR_* / SET_GPR_* (ps2_runtime_macros.h) on that pair: 32-bit writes
// sign/zero-extend into the low half and keep the high half, VEC reads/writes move all 128 bits.
// Writes are written through to ctx at once (reads never come back from ctx): the locals then only need to live
// as long as the guest value is used, instead of until the next exit, which keeps them in host registers.
#define NGPR_U32(n) ((uint32_t)n_r##n##_lo)
#define NGPR_S32(n) ((int32_t)(uint32_t)n_r##n##_lo)
#define NGPR_U64(n) ((uint64_t)n_r##n##_lo)
#define NGPR_S64(n) ((int64_t)n_r##n##_lo)
#define NGPR_VEC(n) _mm_set_epi64x((int64_t)n_r##n##_hi, (int64_t)n_r##n##_lo)

#define NGPR_SYNC_LO(n) std::memcpy(reinterpret_cast<uint8_t *>(&ctx->r[n]), &n_r##n##_lo, sizeof(uint64_t))
#define NSET_GPR_U32(n, val) do { n_r##n##_lo = (uint64_t)(int64_t)(int32_t)(val); NGPR_SYNC_LO(n); } while (0)
#define NSET_GPR_S32(n, val) do { n_r##n##_lo = (uint64_t)(int64_t)(int32_t)(val); NGPR_SYNC_LO(n); } while (0)
#define NSET_GPR_ZE32(n, val) do { n_r##n##_lo = (uint64_t)(int64_t)(uint32_t)(val); NGPR_SYNC_LO(n); } while (0)
#define NSET_GPR_U64(n, val) do { n_r##n##_lo = (uint64_t)(int64_t)(val); NGPR_SYNC_LO(n); } while (0)
#define NSET_GPR_S64(n, val) NSET_GPR_U64(n, val)
#define NSET_GPR_VEC(n, val)                                     \
    do                                                           \
    {                                                            \
        const __m128i ps2n_vec = (val);                          \
        n_r##n##_lo = (uint64_t)_mm_cvtsi128_si64(ps2n_vec);     \
        n_r##n##_hi = (uint64_t)_mm_extract_epi64(ps2n_vec, 1);  \
        ctx->r[n] = ps2n_vec;                                    \
    } while (0)

#define NGPR_LOAD(n)                                             \
    do                                                           \
    {                                                            \
        n_r##n##_lo = (uint64_t)_mm_cvtsi128_si64(ctx->r[n]);    \
        n_r##n##_hi = (uint64_t)_mm_extract_epi64(ctx->r[n], 1); \
    } while (0)
#define NGPR_STORE(n) (ctx->r[n] = _mm_set_epi64x((int64_t)n_r##n##_hi, (int64_t)n_r##n##_lo))

// ps2_vu0_update_mac (ps2_runtime_macros.h) writing a local instead of ctx->vu0_mac_flags. Same two variants,
// selected by the same macro, so the result is the one the generated code computes.
#if !defined(PS2X_VU0_MAC_SCALAR)
static PS2N_INLINE void ps2n_update_mac(uint32_t &macFlags, __m128 result, uint8_t dest)
{
    const __m128i v = _mm_shuffle_epi32(_mm_castps_si128(result), _MM_SHUFFLE(0, 1, 2, 3));
    const __m128i expMask = _mm_set1_epi32(0x7F800000);
    const __m128i e = _mm_and_si128(v, expMask);
    const __m128i zero = _mm_setzero_si128();
    const uint32_t s = (uint32_t)_mm_movemask_ps(_mm_castsi128_ps(v));
    const uint32_t z = (uint32_t)_mm_movemask_ps(_mm_castsi128_ps(_mm_cmpeq_epi32(e, zero)));
    const uint32_t m0 = (uint32_t)_mm_movemask_ps(_mm_castsi128_ps(
        _mm_cmpeq_epi32(_mm_and_si128(v, _mm_set1_epi32(0x7FFFFFFF)), zero)));
    const uint32_t o = (uint32_t)_mm_movemask_ps(_mm_castsi128_ps(_mm_cmpeq_epi32(e, expMask)));
    const uint32_t mac = z | (s << 4) | ((z & ~m0) << 8) | (o << 12);
    macFlags = mac & ((uint32_t)(dest & 0xFu) * 0x1111u);
}
#else
// Same loop as ps2_vu0_update_mac_ref.
static inline void ps2n_update_mac(uint32_t &macFlags, __m128 result, uint8_t dest)
{
    uint32_t lanes[4];
    std::memcpy(lanes, &result, sizeof(lanes));
    uint32_t mac = 0;
    for (unsigned lane = 0; lane < 4; ++lane)
    {
        const uint32_t component = 1u << (3 - lane);
        if ((dest & component) == 0)
            continue;
        const uint32_t bits = lanes[lane];
        const uint32_t magnitude = bits & 0x7FFFFFFFu;
        const uint32_t exponent = (bits >> 23) & 0xFFu;
        if (bits & 0x80000000u)
            mac |= component << 4;
        if (magnitude == 0)
            mac |= component;
        else if (exponent == 0)
            mac |= component | (component << 8);
        else if (exponent == 255)
            mac |= component << 12;
    }
    macFlags = mac;
}
#endif

class Ps2NativeShadowEnv;

// One localized function, as listed by the generated .inc.
struct Ps2LocalizedFunctionInfo
{
    const char *name;   // generated function name (FUN_xxx_0xaddr)
    uint32_t start;     // guest range of the generated function ("// Address:" line)
    uint32_t end;
    void (*live)(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime);
    void (*shadow)(R5900Context *ctx, Ps2NativeShadowEnv &env);
    const uint32_t *preemptPcs; // ctx->pc values that mean "left at a checkpoint/dispatch that was due"
    size_t preemptCount;
    const char *sourceHash; // sha256 of the generated source the copy was made from
};

#if defined(_MSC_VER)
#define PS2N_NOINLINE __declspec(noinline)
#else
#define PS2N_NOINLINE __attribute__((noinline))
#endif

// ---- live environment: the real runtime --------------------------------------------------------------------
// The fast path (plain RDRAM below PS2_RAM_SIZE) is the first branch of the generator's READn/WRITEn, written
// out so it is inlined even in a huge function (MSVC left the macro's lambda out of line there). Every other
// address goes through the generator's own macro, so slow paths, traces and argument conversions are identical.
// The macros' fast write path also calls ps2TraceGuestWrite, which is an empty function today
// (ps2_r5900_context.h); if it ever gets a body again, call it in the fast stores below too.
// ctx is the real context: the slow paths receive it exactly like the generated code passes it.
struct Ps2NativeLiveEnv
{
    uint8_t *rdram;
    R5900Context *ctx;
    PS2Runtime *runtime;

    template <class T>
    PS2N_INLINE T fastLoad(uint32_t addr) const
    {
        T value;
        std::memcpy(&value, rdram + addr, sizeof(T));
        return value;
    }
    template <class T>
    PS2N_INLINE void fastStore(uint32_t addr, T value)
    {
        std::memcpy(rdram + addr, &value, sizeof(T));
    }

    PS2N_INLINE uint8_t read8(uint32_t addr) { return PS2_IN_RDRAM(addr, 1u) ? fastLoad<uint8_t>(addr) : read8Slow(addr); }
    PS2N_INLINE uint16_t read16(uint32_t addr) { return PS2_IN_RDRAM(addr, 2u) ? fastLoad<uint16_t>(addr) : read16Slow(addr); }
    PS2N_INLINE uint32_t read32(uint32_t addr) { return PS2_IN_RDRAM(addr, 4u) ? fastLoad<uint32_t>(addr) : read32Slow(addr); }
    PS2N_INLINE uint64_t read64(uint32_t addr) { return PS2_IN_RDRAM(addr, 8u) ? fastLoad<uint64_t>(addr) : read64Slow(addr); }
    PS2N_INLINE __m128i read128(uint32_t addr)
    {
        const uint32_t aligned = addr & ~0xFu; // as READ128: LQ ignores the low 4 bits
        return PS2_IN_RDRAM(aligned, 16u) ? _mm_loadu_si128(reinterpret_cast<const __m128i *>(rdram + aligned))
                                          : read128Slow(addr);
    }

    PS2N_INLINE void write8(uint32_t addr, uint8_t val)
    {
        if (PS2_IN_RDRAM(addr, 1u)) fastStore(addr, val);
        else write8Slow(addr, val);
    }
    PS2N_INLINE void write16(uint32_t addr, uint16_t val)
    {
        if (PS2_IN_RDRAM(addr, 2u)) fastStore(addr, val);
        else write16Slow(addr, val);
    }
    PS2N_INLINE void write32(uint32_t addr, uint32_t val)
    {
        if (PS2_IN_RDRAM(addr, 4u)) fastStore(addr, val);
        else write32Slow(addr, val);
    }
    PS2N_INLINE void write64(uint32_t addr, uint64_t val)
    {
        if (PS2_IN_RDRAM(addr, 8u)) fastStore(addr, val);
        else write64Slow(addr, val);
    }
    PS2N_INLINE void write128(uint32_t addr, __m128i val)
    {
        const uint32_t aligned = addr & ~0xFu; // as WRITE128
        if (PS2_IN_RDRAM(aligned, 16u)) _mm_storeu_si128(reinterpret_cast<__m128i *>(rdram + aligned), val);
        else write128Slow(addr, val);
    }

    PS2N_NOINLINE uint8_t read8Slow(uint32_t addr) { return READ8(addr); }
    PS2N_NOINLINE uint16_t read16Slow(uint32_t addr) { return READ16(addr); }
    PS2N_NOINLINE uint32_t read32Slow(uint32_t addr) { return READ32(addr); }
    PS2N_NOINLINE uint64_t read64Slow(uint32_t addr) { return READ64(addr); }
    PS2N_NOINLINE __m128i read128Slow(uint32_t addr) { return READ128(addr); }
    PS2N_NOINLINE void write8Slow(uint32_t addr, uint8_t val) { WRITE8(addr, val); }
    PS2N_NOINLINE void write16Slow(uint32_t addr, uint16_t val) { WRITE16(addr, val); }
    PS2N_NOINLINE void write32Slow(uint32_t addr, uint32_t val) { WRITE32(addr, val); }
    PS2N_NOINLINE void write64Slow(uint32_t addr, uint64_t val) { WRITE64(addr, val); }
    PS2N_NOINLINE void write128Slow(uint32_t addr, __m128i val) { WRITE128(addr, val); }

    template <class... Args>
    PS2N_INLINE bool checkpoint(Args... args) { return runtime->eeCheckpointDue(args...); }

    PS2N_INLINE bool dispatch(R5900Context *c, uint32_t target, uint32_t source, uint32_t fallthrough,
                              PS2Runtime::GuestBranchKind kind, const char *name)
    {
        return runtime->dispatchGuestBranch(rdram, c, target, source, fallthrough, kind, name);
    }

    PS2N_INLINE void signalException(R5900Context *c, PS2Exception exception) { runtime->SignalException(c, exception); }
};

// ---- shadow environment: verification without side effects -------------------------------------------------
// Reads see the RDRAM as it was when the shadow run started (the shadow runs before the original); writes go to
// 4 KiB copy-on-write pages. The scratchpad is a private copy. Checkpoints never fire and charge nothing; direct
// calls to another localized function run its shadow copy with dispatchGuestBranch's return rules. Anything the
// shadow cannot model (I/O, VU or GS addresses, calls to other code, exceptions) marks the run unsupported, and
// the verifier then skips the comparison.
class Ps2NativeShadowEnv
{
public:
    static constexpr uint32_t kPageShift = 12u;
    static constexpr uint32_t kPageSize = 1u << kPageShift;
    static constexpr uint32_t kPageCount = PS2_RAM_SIZE >> kPageShift;

    Ps2NativeShadowEnv() : m_pages(kPageCount, nullptr), m_scratch(PS2_SCRATCHPAD_SIZE, 0u) {}

    // base: RDRAM image the reads start from (the live RDRAM, or a full snapshot in the "full" mode).
    void begin(const uint8_t *base, const uint8_t *scratchpad,
               const Ps2LocalizedFunctionInfo *functions, const int32_t *slotIndex, uint32_t slotBase, uint32_t slotCount)
    {
        for (uint32_t page : m_touched)
        {
            m_pages[page] = nullptr;
        }
        m_touched.clear();
        m_poolUsed = 0;
        m_base = base;
        if (scratchpad != nullptr)
        {
            std::memcpy(m_scratch.data(), scratchpad, PS2_SCRATCHPAD_SIZE);
        }
        else
        {
            std::memset(m_scratch.data(), 0, PS2_SCRATCHPAD_SIZE);
        }
        m_functions = functions;
        m_slotIndex = slotIndex;
        m_slotBase = slotBase;
        m_slotCount = slotCount;
        m_unsupported = nullptr;
        m_checkpoints = 0;
    }

    uint8_t read8(uint32_t addr) { return load<uint8_t>(addr); }
    uint16_t read16(uint32_t addr) { return load<uint16_t>(addr); }
    uint32_t read32(uint32_t addr) { return load<uint32_t>(addr); }
    uint64_t read64(uint32_t addr) { return load<uint64_t>(addr); }
    __m128i read128(uint32_t addr) { return load<__m128i>(addr & ~0xFu); }
    void write8(uint32_t addr, uint8_t val) { store(addr, val); }
    void write16(uint32_t addr, uint16_t val) { store(addr, val); }
    void write32(uint32_t addr, uint32_t val) { store(addr, val); }
    void write64(uint32_t addr, uint64_t val) { store(addr, val); }
    void write128(uint32_t addr, __m128i val) { store(addr & ~0xFu, val); }

    template <class... Args>
    bool checkpoint(Args...)
    {
        ++m_checkpoints;
        return false;
    }

    // dispatchGuestBranch without the checkpoint, the profiler and the missing-function policy.
    bool dispatch(R5900Context *c, uint32_t target, uint32_t, uint32_t fallthrough,
                  PS2Runtime::GuestBranchKind kind, const char *)
    {
        c->pc = target;
        if (kind != PS2Runtime::GuestBranchKind::DirectCall && kind != PS2Runtime::GuestBranchKind::IndirectCall)
        {
            return false;
        }
        const Ps2LocalizedFunctionInfo *callee = functionAt(target);
        if (callee == nullptr)
        {
            markUnsupported("call to code that is not localized");
            return false;
        }
        const uint32_t entryPc = c->pc;
        callee->shadow(c, *this);
        if (m_unsupported != nullptr || c->pc == 0u)
        {
            return false;
        }
        if (c->pc == entryPc)
        {
            c->pc = fallthrough;
        }
        return c->pc == fallthrough;
    }

    void signalException(R5900Context *, PS2Exception) { markUnsupported("guest exception"); }

    const char *unsupported() const { return m_unsupported; }
    uint64_t checkpoints() const { return m_checkpoints; }
    const uint8_t *scratch() const { return m_scratch.data(); }
    const std::vector<uint32_t> &touchedPages() const { return m_touched; }
    const uint8_t *page(uint32_t index) const { return m_pages[index]; }
    const uint8_t *base() const { return m_base; }

private:
    static bool isScratchpad(uint32_t addr, uint32_t &offset)
    {
        uint32_t lower = addr;
        if (!(addr >= PS2_SCRATCHPAD_BASE && addr < PS2_SCRATCHPAD_BASE + PS2_SCRATCHPAD_SIZE))
        {
            if ((addr & 0x80000000u) == 0u)
            {
                return false;
            }
            lower = addr & 0x7FFFFFFFu;
            if (!(lower >= PS2_SCRATCHPAD_BASE && lower < PS2_SCRATCHPAD_BASE + PS2_SCRATCHPAD_SIZE))
            {
                return false;
            }
        }
        offset = lower - PS2_SCRATCHPAD_BASE;
        return true;
    }

    const Ps2LocalizedFunctionInfo *functionAt(uint32_t pc) const
    {
        if (m_slotIndex == nullptr || pc < m_slotBase || ((pc - m_slotBase) >> 2) >= m_slotCount || (pc & 3u) != 0u)
        {
            return nullptr;
        }
        const int32_t index = m_slotIndex[(pc - m_slotBase) >> 2];
        return index < 0 ? nullptr : &m_functions[index];
    }

    void markUnsupported(const char *why)
    {
        if (m_unsupported == nullptr)
        {
            m_unsupported = why;
        }
    }

    uint8_t *writablePage(uint32_t index)
    {
        uint8_t *page = m_pages[index];
        if (page != nullptr)
        {
            return page;
        }
        if (m_poolUsed == m_pool.size())
        {
            m_pool.push_back(std::make_unique<uint8_t[]>(kPageSize));
        }
        page = m_pool[m_poolUsed++].get();
        std::memcpy(page, m_base + (static_cast<size_t>(index) << kPageShift), kPageSize);
        m_pages[index] = page;
        m_touched.push_back(index);
        return page;
    }

    void ramByte(uint32_t offset, uint8_t *data, bool write)
    {
        const uint32_t index = offset >> kPageShift;
        const uint32_t within = offset & (kPageSize - 1u);
        if (write)
        {
            writablePage(index)[within] = *data;
            return;
        }
        const uint8_t *page = m_pages[index];
        *data = page != nullptr ? page[within] : m_base[offset];
    }

    // Same address mapping as READn/WRITEn: plain RDRAM below PS2_RAM_SIZE, the runtime for special addresses
    // (only the scratchpad is modelled), and the masked, wrapping RDRAM view for everything else.
    void access(uint32_t addr, uint8_t *data, uint32_t size, bool write)
    {
        if (PS2_IN_RDRAM(addr, size))
        {
            for (uint32_t i = 0; i < size; ++i)
            {
                ramByte(addr + i, data + i, write);
            }
            return;
        }
        if (PS2Runtime::isSpecialAddress(addr))
        {
            uint32_t offset = 0;
            if (isScratchpad(addr, offset) && offset + size <= PS2_SCRATCHPAD_SIZE)
            {
                if (write)
                {
                    std::memcpy(m_scratch.data() + offset, data, size);
                }
                else
                {
                    std::memcpy(data, m_scratch.data() + offset, size);
                }
                return;
            }
            markUnsupported("special address other than the scratchpad");
            if (!write)
            {
                std::memset(data, 0, size);
            }
            return;
        }
        const uint32_t offset = addr & PS2_RAM_MASK;
        for (uint32_t i = 0; i < size; ++i)
        {
            ramByte((offset + i) & PS2_RAM_MASK, data + i, write);
        }
    }

    template <class T>
    T load(uint32_t addr)
    {
        alignas(16) uint8_t bytes[sizeof(T)];
        access(addr, bytes, sizeof(T), false);
        T value;
        std::memcpy(&value, bytes, sizeof(T));
        return value;
    }

    template <class T>
    void store(uint32_t addr, T value)
    {
        alignas(16) uint8_t bytes[sizeof(T)];
        std::memcpy(bytes, &value, sizeof(T));
        access(addr, bytes, sizeof(T), true);
    }

    const uint8_t *m_base = nullptr;
    std::vector<uint8_t *> m_pages;
    std::vector<uint32_t> m_touched;
    std::vector<std::unique_ptr<uint8_t[]>> m_pool;
    size_t m_poolUsed = 0;
    std::vector<uint8_t> m_scratch;
    const Ps2LocalizedFunctionInfo *m_functions = nullptr;
    const int32_t *m_slotIndex = nullptr;
    uint32_t m_slotBase = 0;
    uint32_t m_slotCount = 0;
    const char *m_unsupported = nullptr;
    uint64_t m_checkpoints = 0;
};

#endif // PS2_NATIVE_LOCALIZED_H
