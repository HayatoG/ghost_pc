// Semantica das instrucoes MMI que o lifter fixado traduz errado. Escrita a partir da definicao das
// instrucoes do R5900; conferida por tests/differential/test_ee_mmi.py. Incluida no fim de
// ps2_runtime_macros.h pela etapa tools/patch_lifter.py.
#pragma once
#include <climits>
#include <cstdint>

namespace ghost_mmi
{
    union alignas(16) Reg
    {
        __m128i v;
        uint64_t d[2];
        uint32_t w[4];
        int32_t sw[4];
        uint16_t h[8];
        int16_t sh[8];
    };

    inline Reg gpr(const R5900Context *ctx, unsigned index) { return Reg{ctx->r[index]}; }
    inline void set(R5900Context *ctx, unsigned rd, const Reg &value)
    {
        if (rd != 0)
            ctx->r[rd] = value.v;
    }
    inline Reg zero() { return Reg{_mm_setzero_si128()}; }
    inline Reg hi_of(const R5900Context *ctx)
    {
        Reg r = zero();
        r.d[0] = ctx->hi;
        r.d[1] = ctx->hi1;
        return r;
    }
    inline Reg lo_of(const R5900Context *ctx)
    {
        Reg r = zero();
        r.d[0] = ctx->lo;
        r.d[1] = ctx->lo1;
        return r;
    }
    inline void set_hi_lo(R5900Context *ctx, const Reg &hi, const Reg &lo)
    {
        ctx->hi = hi.d[0];
        ctx->hi1 = hi.d[1];
        ctx->lo = lo.d[0];
        ctx->lo1 = lo.d[1];
    }
    inline uint64_t sext32(uint32_t value) { return static_cast<uint64_t>(static_cast<int64_t>(static_cast<int32_t>(value))); }

    // ---- valor absoluto e soma/subtracao com saturacao
    inline void pabsw(R5900Context *ctx, unsigned rd, unsigned, unsigned rt)
    {
        Reg a = gpr(ctx, rt);
        for (int i = 0; i < 4; ++i)
            if (a.sw[i] < 0)
                a.w[i] = a.sw[i] == INT32_MIN ? 0x7FFFFFFFu : static_cast<uint32_t>(-a.sw[i]);
        set(ctx, rd, a);
    }
    inline void pabsh(R5900Context *ctx, unsigned rd, unsigned, unsigned rt)
    {
        Reg a = gpr(ctx, rt);
        for (int i = 0; i < 8; ++i)
            if (a.sh[i] < 0)
                a.h[i] = a.sh[i] == INT16_MIN ? 0x7FFFu : static_cast<uint16_t>(-a.sh[i]);
        set(ctx, rd, a);
    }
    inline void padduh(R5900Context *ctx, unsigned rd, unsigned rs, unsigned rt)
    {
        set(ctx, rd, Reg{_mm_adds_epu16(ctx->r[rs], ctx->r[rt])});
    }
    inline void psubuh(R5900Context *ctx, unsigned rd, unsigned rs, unsigned rt)
    {
        set(ctx, rd, Reg{_mm_subs_epu16(ctx->r[rs], ctx->r[rt])});
    }

    // ---- deslocamentos
    inline void psllh(R5900Context *ctx, unsigned rd, unsigned rt, unsigned sa)
    {
        set(ctx, rd, Reg{_mm_sll_epi16(ctx->r[rt], _mm_cvtsi32_si128(static_cast<int>(sa & 15u)))});
    }
    inline void psrlh(R5900Context *ctx, unsigned rd, unsigned rt, unsigned sa)
    {
        set(ctx, rd, Reg{_mm_srl_epi16(ctx->r[rt], _mm_cvtsi32_si128(static_cast<int>(sa & 15u)))});
    }
    // Variaveis: palavras 0 e 2 de rt, deslocadas pelos 5 bits baixos de rs, estendidas para 64 bits.
    template <class Shift>
    inline void variable_shift(R5900Context *ctx, unsigned rd, unsigned rs, unsigned rt, Shift shift)
    {
        const Reg s = gpr(ctx, rs), t = gpr(ctx, rt);
        Reg r = zero();
        for (int i = 0; i < 2; ++i)
            r.d[i] = sext32(shift(t.w[i * 2], s.w[i * 2] & 31u));
        set(ctx, rd, r);
    }
    inline void psllvw(R5900Context *ctx, unsigned rd, unsigned rs, unsigned rt)
    {
        variable_shift(ctx, rd, rs, rt, [](uint32_t v, uint32_t n) { return v << n; });
    }
    inline void psrlvw(R5900Context *ctx, unsigned rd, unsigned rs, unsigned rt)
    {
        variable_shift(ctx, rd, rs, rt, [](uint32_t v, uint32_t n) { return v >> n; });
    }
    inline void psravw(R5900Context *ctx, unsigned rd, unsigned rs, unsigned rt)
    {
        variable_shift(ctx, rd, rs, rt, [](uint32_t v, uint32_t n) { return static_cast<uint32_t>(static_cast<int32_t>(v) >> n); });
    }

    // ---- HI/LO de 128 bits
    inline void pmfhi(R5900Context *ctx, unsigned rd, unsigned, unsigned) { set(ctx, rd, hi_of(ctx)); }
    inline void pmflo(R5900Context *ctx, unsigned rd, unsigned, unsigned) { set(ctx, rd, lo_of(ctx)); }
    inline void pmthi(R5900Context *ctx, unsigned, unsigned rs, unsigned)
    {
        const Reg s = gpr(ctx, rs);
        ctx->hi = s.d[0];
        ctx->hi1 = s.d[1];
    }
    inline void pmtlo(R5900Context *ctx, unsigned, unsigned rs, unsigned)
    {
        const Reg s = gpr(ctx, rs);
        ctx->lo = s.d[0];
        ctx->lo1 = s.d[1];
    }

    // ---- permutacoes
    inline void pinth(R5900Context *ctx, unsigned rd, unsigned rs, unsigned rt)
    {
        const Reg s = gpr(ctx, rs), t = gpr(ctx, rt);
        Reg r = zero();
        for (int i = 0; i < 4; ++i)
        {
            r.h[i * 2] = t.h[i];
            r.h[i * 2 + 1] = s.h[i + 4];
        }
        set(ctx, rd, r);
    }
    inline void pinteh(R5900Context *ctx, unsigned rd, unsigned rs, unsigned rt)
    {
        const Reg s = gpr(ctx, rs), t = gpr(ctx, rt);
        Reg r = zero();
        for (int i = 0; i < 4; ++i)
        {
            r.h[i * 2] = t.h[i * 2];
            r.h[i * 2 + 1] = s.h[i * 2];
        }
        set(ctx, rd, r);
    }
    // Mesma permutacao de 4 meias palavras em cada metade de 64 bits.
    inline void halves(R5900Context *ctx, unsigned rd, unsigned rt, int a, int b, int c, int d)
    {
        const Reg t = gpr(ctx, rt);
        const int order[4] = {a, b, c, d};
        Reg r = zero();
        for (int i = 0; i < 8; ++i)
            r.h[i] = t.h[(i & 4) + order[i & 3]];
        set(ctx, rd, r);
    }
    inline void words(R5900Context *ctx, unsigned rd, unsigned rt, int a, int b, int c, int d)
    {
        const Reg t = gpr(ctx, rt);
        Reg r = zero();
        r.w[0] = t.w[a];
        r.w[1] = t.w[b];
        r.w[2] = t.w[c];
        r.w[3] = t.w[d];
        set(ctx, rd, r);
    }
    inline void pexeh(R5900Context *ctx, unsigned rd, unsigned, unsigned rt) { halves(ctx, rd, rt, 2, 1, 0, 3); }
    inline void prevh(R5900Context *ctx, unsigned rd, unsigned, unsigned rt) { halves(ctx, rd, rt, 3, 2, 1, 0); }
    inline void pexch(R5900Context *ctx, unsigned rd, unsigned, unsigned rt) { halves(ctx, rd, rt, 0, 2, 1, 3); }
    inline void pexew(R5900Context *ctx, unsigned rd, unsigned, unsigned rt) { words(ctx, rd, rt, 2, 1, 0, 3); }
    inline void pexcw(R5900Context *ctx, unsigned rd, unsigned, unsigned rt) { words(ctx, rd, rt, 0, 2, 1, 3); }
    inline void prot3w(R5900Context *ctx, unsigned rd, unsigned, unsigned rt) { words(ctx, rd, rt, 1, 2, 0, 3); }

    // ---- multiplicacao e acumulacao de palavras (palavras 0 e 2)
    // mode: 0 = produto, +1 = acumula, -1 = subtrai do acumulador {HI, LO}.
    inline void multiply_words(R5900Context *ctx, unsigned rd, unsigned rs, unsigned rt, bool isSigned, int mode)
    {
        const Reg s = gpr(ctx, rs), t = gpr(ctx, rt);
        Reg hi = hi_of(ctx), lo = lo_of(ctx), r = zero();
        for (int i = 0; i < 2; ++i)
        {
            const int w = i * 2;
            const uint64_t product = isSigned
                                         ? static_cast<uint64_t>(static_cast<int64_t>(s.sw[w]) * t.sw[w])
                                         : static_cast<uint64_t>(s.w[w]) * t.w[w];
            const uint64_t acc = (static_cast<uint64_t>(hi.w[w]) << 32) | lo.w[w];
            const uint64_t result = mode == 0 ? product : (mode > 0 ? acc + product : acc - product);
            lo.d[i] = sext32(static_cast<uint32_t>(result));
            hi.d[i] = sext32(static_cast<uint32_t>(result >> 32));
            r.d[i] = result;
        }
        set_hi_lo(ctx, hi, lo);
        set(ctx, rd, r);
    }
    inline void pmultw(R5900Context *ctx, unsigned rd, unsigned rs, unsigned rt) { multiply_words(ctx, rd, rs, rt, true, 0); }
    inline void pmultuw(R5900Context *ctx, unsigned rd, unsigned rs, unsigned rt) { multiply_words(ctx, rd, rs, rt, false, 0); }
    inline void pmaddw(R5900Context *ctx, unsigned rd, unsigned rs, unsigned rt) { multiply_words(ctx, rd, rs, rt, true, 1); }
    inline void pmadduw(R5900Context *ctx, unsigned rd, unsigned rs, unsigned rt) { multiply_words(ctx, rd, rs, rt, false, 1); }
    inline void pmsubw(R5900Context *ctx, unsigned rd, unsigned rs, unsigned rt) { multiply_words(ctx, rd, rs, rt, true, -1); }

    // ---- multiplicacao de meias palavras: os 8 produtos vao para LO0 LO1 HI0 HI1 LO2 LO3 HI2 HI3
    inline uint32_t *slot(Reg &hi, Reg &lo, int i)
    {
        Reg &target = (i & 2) ? hi : lo;
        return &target.w[((i & 4) >> 1) + (i & 1)];
    }
    inline uint32_t half_product(const Reg &s, const Reg &t, int i)
    {
        return static_cast<uint32_t>(static_cast<int32_t>(s.sh[i]) * t.sh[i]);
    }
    inline void even_words(R5900Context *ctx, unsigned rd, const Reg &hi, const Reg &lo)
    {
        Reg r = zero();
        r.w[0] = lo.w[0];
        r.w[1] = hi.w[0];
        r.w[2] = lo.w[2];
        r.w[3] = hi.w[2];
        set_hi_lo(ctx, hi, lo);
        set(ctx, rd, r);
    }
    inline void multiply_halves(R5900Context *ctx, unsigned rd, unsigned rs, unsigned rt, int mode)
    {
        const Reg s = gpr(ctx, rs), t = gpr(ctx, rt);
        Reg hi = hi_of(ctx), lo = lo_of(ctx);
        for (int i = 0; i < 8; ++i)
        {
            const uint32_t p = half_product(s, t, i);
            uint32_t *out = slot(hi, lo, i);
            *out = mode == 0 ? p : (mode > 0 ? *out + p : *out - p);
        }
        even_words(ctx, rd, hi, lo);
    }
    inline void pmulth(R5900Context *ctx, unsigned rd, unsigned rs, unsigned rt) { multiply_halves(ctx, rd, rs, rt, 0); }
    inline void pmaddh(R5900Context *ctx, unsigned rd, unsigned rs, unsigned rt) { multiply_halves(ctx, rd, rs, rt, 1); }
    inline void pmsubh(R5900Context *ctx, unsigned rd, unsigned rs, unsigned rt) { multiply_halves(ctx, rd, rs, rt, -1); }

    // Horizontal: palavra par = p[impar] +/- p[par]; a impar, indefinida no manual, segue o observado no
    // oraculo (o produto impar em PHMADH, o seu complemento em PHMSBH).
    inline void horizontal(R5900Context *ctx, unsigned rd, unsigned rs, unsigned rt, bool subtract)
    {
        const Reg s = gpr(ctx, rs), t = gpr(ctx, rt);
        Reg hi = zero(), lo = zero();
        for (int i = 0; i < 8; i += 2)
        {
            const uint32_t even = half_product(s, t, i), odd = half_product(s, t, i + 1);
            *slot(hi, lo, i) = subtract ? odd - even : odd + even;
            *slot(hi, lo, i + 1) = subtract ? ~odd : odd;
        }
        even_words(ctx, rd, hi, lo);
    }
    inline void phmadh(R5900Context *ctx, unsigned rd, unsigned rs, unsigned rt) { horizontal(ctx, rd, rs, rt, false); }
    inline void phmsbh(R5900Context *ctx, unsigned rd, unsigned rs, unsigned rt) { horizontal(ctx, rd, rs, rt, true); }

    // ---- divisao: o R5900 define o resultado para divisor zero e para INT_MIN / -1
    inline void divide(int32_t a, int32_t b, uint32_t &quotient, uint32_t &remainder)
    {
        if (b == 0)
        {
            quotient = a < 0 ? 1u : 0xFFFFFFFFu;
            remainder = static_cast<uint32_t>(a);
        }
        else if (a == INT32_MIN && b == -1)
        {
            quotient = 0x80000000u;
            remainder = 0;
        }
        else
        {
            quotient = static_cast<uint32_t>(a / b);
            remainder = static_cast<uint32_t>(a % b);
        }
    }
    inline void pdivw(R5900Context *ctx, unsigned, unsigned rs, unsigned rt)
    {
        const Reg s = gpr(ctx, rs), t = gpr(ctx, rt);
        Reg hi = zero(), lo = zero();
        for (int i = 0; i < 2; ++i)
        {
            uint32_t q, r;
            divide(s.sw[i * 2], t.sw[i * 2], q, r);
            lo.d[i] = sext32(q);
            hi.d[i] = sext32(r);
        }
        set_hi_lo(ctx, hi, lo);
    }
    inline void pdivuw(R5900Context *ctx, unsigned, unsigned rs, unsigned rt)
    {
        const Reg s = gpr(ctx, rs), t = gpr(ctx, rt);
        Reg hi = zero(), lo = zero();
        for (int i = 0; i < 2; ++i)
        {
            const uint32_t a = s.w[i * 2], b = t.w[i * 2];
            lo.d[i] = sext32(b == 0 ? 0xFFFFFFFFu : a / b);
            hi.d[i] = sext32(b == 0 ? a : a % b);
        }
        set_hi_lo(ctx, hi, lo);
    }
    // As 4 palavras de rs divididas pela meia palavra baixa de rt. O resto e' de 16 bits; com divisor zero
    // HI recebe a palavra inteira.
    inline void pdivbw(R5900Context *ctx, unsigned, unsigned rs, unsigned rt)
    {
        const Reg s = gpr(ctx, rs), t = gpr(ctx, rt);
        Reg hi = zero(), lo = zero();
        for (int i = 0; i < 4; ++i)
        {
            uint32_t q, r;
            divide(s.sw[i], t.sh[0], q, r);
            lo.w[i] = q;
            hi.w[i] = t.sh[0] == 0 ? r : static_cast<uint32_t>(static_cast<int32_t>(static_cast<int16_t>(r)));
        }
        set_hi_lo(ctx, hi, lo);
    }
}
