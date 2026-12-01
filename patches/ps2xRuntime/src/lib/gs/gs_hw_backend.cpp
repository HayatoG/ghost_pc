#include "runtime/gs/gs_hw_backend.h"

#include "runtime/gs/gs_sprite_uv.h"
#include "runtime/gs/ps2_gs_common.h"
#include "runtime/gs/ps2_gs_memory.h"
#include "ps2_host_window.h"
#include "gs_hw_shaders.h"
#if defined(PS2X_HW_POSTFX)
#include "ps2_postfx_crt.h"
#include "ps2_postfx_crt_shaders.h"
#endif

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <functional>
#include <mutex>
#include <thread>
#include <vector>
#include <cstdlib>
#include <cstring>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <string>
#include <utility>

namespace
{
    constexpr uint32_t kVramBytes = 4u * 1024u * 1024u;
    // Layout of a PresentationFrame handed to the host: rows of kHostFrameWidth RGBA8 pixels.
    constexpr uint32_t kHostFrameWidth = 640u;
    constexpr uint32_t kHostFrameHeight = 512u;
    constexpr uint32_t kPlaceholderSize = 64u; // GPU-only presents hand the host a small black frame
    constexpr uint32_t kSurfaceRows = 1024u;      // 1x rows allocated per render target
    constexpr uint32_t kClutSlots = 4096u;        // 512 x u16 each
    constexpr uint32_t kClutSlotWords = 256u;
    // In-page address tables of the 8 families (45056 entries), then the inverse tables (in-page
    // address -> x | y << 8) of PSMCT32 (2048), PSMCT16 (4096) and PSMCT16S (4096): kInvOffset in gs_hw_shaders.h.
    constexpr uint32_t kForwardSwizzleEntries = 45056u;
    constexpr uint32_t kSwizzleEntries = kForwardSwizzleEntries + 2048u + 4096u + 4096u;
    constexpr size_t kMaxBatchVertices = 6u * 65536u;

    // Draw flags (F_* in gs_hw_shaders.h)
    constexpr uint32_t F_TME = 0x001u, F_STQ = 0x002u, F_UVROUND = 0x004u, F_UVTRUNC = 0x008u, F_LINEAR = 0x010u,
                       F_FGE = 0x020u, F_SRCSURF = 0x040u, F_BLEND = 0x080u, F_FBA = 0x100u, F_DSTMASK = 0x400u,
                       F_SHBLEND = 0x800u, F_SRCREINT = 0x1000u, F_SPRITE = 0x2000u;

    // Constants of the CRT presentation filter for a source rectangle inside a texture; empty = no filter.
    gs_rhi::GfxDevice::FilterConstantsFn PresentFilter([[maybe_unused]] uint32_t srcWidth, [[maybe_unused]] uint32_t srcHeight,
                                                       [[maybe_unused]] uint32_t texWidth, [[maybe_unused]] uint32_t texHeight)
    {
#if defined(PS2X_HW_POSTFX)
        static const ps2_postfx::CrtConfig crt = ps2_postfx::crtConfigFromEnv();
        static const auto start = std::chrono::steady_clock::now();
        if (crt.enabled)
        {
            const float seconds = std::chrono::duration<float>(std::chrono::steady_clock::now() - start).count();
            return [=](uint32_t outWidth, uint32_t outHeight, std::vector<uint8_t> &out)
            {
                const ps2_postfx::CrtShaderParams p = ps2_postfx::computeCrtParams(
                    crt, static_cast<float>(srcWidth), static_cast<float>(srcHeight), static_cast<float>(texWidth),
                    static_cast<float>(texHeight), static_cast<float>(outWidth), static_cast<float>(outHeight), seconds);
                out.resize(sizeof(p));
                std::memcpy(out.data(), &p, sizeof(p));
            };
        }
#endif
        return {};
    }

    // Pipeline key: blend enable 1 | src 3 | dst 3 | op 2 | mask 4 | depth test 1 | cmp 2 | depth write 1 | has depth 1 | has color 1
    // | scaled program 1 (kPipelineScaled, added by the caller)
    constexpr uint32_t kPipelineScaled = 1u << 19;

    uint32_t PipelineKey(const gs_rhi::BlendDesc &b, const gs_rhi::DepthDesc &d, bool hasDepth, bool hasColor)
    {
        return (b.enable ? 1u : 0u) | (static_cast<uint32_t>(b.src) << 1) | (static_cast<uint32_t>(b.dst) << 4) |
               (static_cast<uint32_t>(b.op) << 7) | (static_cast<uint32_t>(b.writeMask & 15u) << 9) | ((d.test ? 1u : 0u) << 13) |
               (static_cast<uint32_t>(d.compare) << 14) | ((d.write ? 1u : 0u) << 16) | ((hasDepth ? 1u : 0u) << 17) |
               ((hasColor ? 1u : 0u) << 18) | (1u << 31);
    }

    void DecodePipelineKey(uint32_t k, gs_rhi::PipelineDesc &pd)
    {
        pd.blend.enable = (k & 1u) != 0u;
        pd.blend.src = static_cast<gs_rhi::BlendFactor>((k >> 1) & 7u);
        pd.blend.dst = static_cast<gs_rhi::BlendFactor>((k >> 4) & 7u);
        pd.blend.op = static_cast<gs_rhi::BlendOp>((k >> 7) & 3u);
        pd.blend.writeMask = static_cast<uint8_t>((k >> 9) & 15u);
        pd.depth.test = ((k >> 13) & 1u) != 0u;
        pd.depth.compare = static_cast<gs_rhi::CompareOp>((k >> 14) & 3u);
        pd.depth.write = ((k >> 16) & 1u) != 0u;
        pd.hasDepth = ((k >> 17) & 1u) != 0u;
        pd.hasColor = ((k >> 18) & 1u) != 0u;
    }

    using ReadFunc = uint32_t (*)(uint8_t *, uint32_t, uint32_t, uint32_t, uint32_t);

    ReadFunc ReadFuncFor(uint32_t psm)
    {
        switch (psm)
        {
        case GS_PSM_CT32: return GSMem::ReadCT32;
        case GS_PSM_CT24: return GSMem::ReadCT24;
        case GS_PSM_CT16: return GSMem::ReadCT16;
        case GS_PSM_CT16S: return GSMem::ReadCT16S;
        case GS_PSM_T8: return GSMem::ReadP8;
        case GS_PSM_T8H: return GSMem::ReadP8H;
        case GS_PSM_T4: return GSMem::ReadP4;
        case GS_PSM_T4HL: return GSMem::ReadP4HL;
        case GS_PSM_T4HH: return GSMem::ReadP4HH;
        case GS_PSM_Z32: return GSMem::ReadZ32;
        case GS_PSM_Z24: return GSMem::ReadZ24;
        case GS_PSM_Z16: return GSMem::ReadZ16;
        case GS_PSM_Z16S: return GSMem::ReadZ16S;
        default: return nullptr;
        }
    }

    bool IsFramePsm(uint32_t psm) { return psm == GS_PSM_CT32 || psm == GS_PSM_CT24 || psm == GS_PSM_CT16 || psm == GS_PSM_CT16S; }
    bool IsDepthPsm(uint32_t psm) { return psm == GS_PSM_Z32 || psm == GS_PSM_Z24 || psm == GS_PSM_Z16 || psm == GS_PSM_Z16S; }
    bool IsClutPsm(uint32_t psm)
    {
        return psm == GS_PSM_T8 || psm == GS_PSM_T8H || psm == GS_PSM_T4 || psm == GS_PSM_T4HL || psm == GS_PSM_T4HH;
    }
    bool IsFourBit(uint32_t psm) { return psm == GS_PSM_T4 || psm == GS_PSM_T4HL || psm == GS_PSM_T4HH; }

    bool PageShift(uint32_t psm, uint32_t &pwShift, uint32_t &phShift)
    {
        switch (psm)
        {
        case GS_PSM_CT32: case GS_PSM_CT24: case GS_PSM_Z32: case GS_PSM_Z24:
        case GS_PSM_T8H: case GS_PSM_T4HL: case GS_PSM_T4HH:
            pwShift = 6; phShift = 5; return true;
        case GS_PSM_CT16: case GS_PSM_CT16S: case GS_PSM_Z16: case GS_PSM_Z16S:
            pwShift = 6; phShift = 6; return true;
        case GS_PSM_T8:
            pwShift = 7; phShift = 6; return true;
        case GS_PSM_T4:
            pwShift = 7; phShift = 7; return true;
        default:
            return false;
        }
    }

    // Pages touched by the pixel rectangle [x0,x1]x[y0,y1] of buffer (psm, block, bw); `full` gets the
    // pages covered completely (same arithmetic as gs_gpu_backend.cpp / GSMem).
    void AddPages(GSHwBackend::PageSet &set, uint32_t psm, uint32_t block, uint32_t bw, int x0, int y0, int x1, int y1,
                  GSHwBackend::PageSet *full = nullptr)
    {
        uint32_t pws = 0, phs = 0;
        if (!PageShift(psm, pws, phs))
        {
            set.setAll();
            return;
        }
        x0 = std::max(x0, 0);
        y0 = std::max(y0, 0);
        if (x1 < x0 || y1 < y0)
            return;
        bw = std::max<uint32_t>(bw, 1u);
        const uint32_t pagesPerRow = std::max<uint32_t>((bw * 64u) >> pws, 1u);
        const uint32_t base = block >> 5;
        const bool spill = (block & 31u) != 0u;
        const uint32_t px0 = static_cast<uint32_t>(x0) >> pws, px1 = static_cast<uint32_t>(x1) >> pws;
        const uint32_t py0 = static_cast<uint32_t>(y0) >> phs, py1 = static_cast<uint32_t>(y1) >> phs;
        if (static_cast<uint64_t>(px1 - px0 + 1u) * (py1 - py0 + 1u) > 2u * GSHwBackend::kPageCount)
        {
            set.setAll();
            return;
        }
        const uint32_t pw = 1u << pws, ph = 1u << phs;
        for (uint32_t py = py0; py <= py1; ++py)
            for (uint32_t px = px0; px <= px1; ++px)
            {
                const uint32_t p = base + py * pagesPerRow + px;
                set.set(p);
                if (spill)
                    set.set(p + 1u);
                else if (full && px * pw >= static_cast<uint32_t>(x0) && (px + 1u) * pw - 1u <= static_cast<uint32_t>(x1) &&
                         py * ph >= static_cast<uint32_t>(y0) && (py + 1u) * ph - 1u <= static_cast<uint32_t>(y1) &&
                         pagesPerRow * pw == bw * 64u)
                    full->set(p);
            }
    }

    uint32_t PageRows(uint32_t psm)
    {
        uint32_t pws = 0, phs = 0;
        PageShift(psm, pws, phs);
        return 1u << phs;
    }

    // In-page address tables probed from GSMem (same as gs_gpu_backend.cpp; validated there by a self-test).
    bool BuildSwizzleTables(std::vector<uint16_t> &out)
    {
        out.assign(kSwizzleEntries, 0u);
        std::vector<uint8_t> scratch(kVramBytes, 0u);
        uint8_t *s = scratch.data();
        struct Family { ReadFunc read; uint32_t pw, ph, bw, bits, offset; };
        const Family fams[8] = {
            {GSMem::ReadCT32, 64, 32, 1, 32, 0},     {GSMem::ReadZ32, 64, 32, 1, 32, 2048},
            {GSMem::ReadCT16, 64, 64, 1, 16, 4096},  {GSMem::ReadCT16S, 64, 64, 1, 16, 8192},
            {GSMem::ReadZ16, 64, 64, 1, 16, 12288},  {GSMem::ReadZ16S, 64, 64, 1, 16, 16384},
            {GSMem::ReadP8, 128, 64, 2, 8, 20480},   {GSMem::ReadP4, 128, 128, 2, 4, 28672},
        };
        for (const Family &f : fams)
        {
            const uint32_t ppp = f.pw * f.ph;
            std::vector<uint32_t> addr(ppp, 0u);
            const uint32_t passes = f.bits == 8u ? 2u : (f.bits == 4u ? 4u : 1u);
            for (uint32_t pass = 0; pass < passes; ++pass)
            {
                std::fill(scratch.begin(), scratch.begin() + 8192, uint8_t{0});
                for (uint32_t i = 0; i < 8192u; ++i)
                {
                    if (f.bits == 32u && (i & 3u) == 0u)
                    {
                        const uint32_t v = i >> 2;
                        std::memcpy(s + i, &v, 4);
                    }
                    else if (f.bits == 16u && (i & 1u) == 0u)
                    {
                        const uint16_t v = static_cast<uint16_t>(i >> 1);
                        std::memcpy(s + i, &v, 2);
                    }
                    else if (f.bits == 8u)
                        s[i] = static_cast<uint8_t>(pass == 0u ? (i & 0xFFu) : (i >> 8));
                    else if (f.bits == 4u)
                        s[i] = static_cast<uint8_t>((((2u * i) >> (4u * pass)) & 0xFu) | ((((2u * i + 1u) >> (4u * pass)) & 0xFu) << 4));
                }
                for (uint32_t y = 0; y < f.ph; ++y)
                    for (uint32_t x = 0; x < f.pw; ++x)
                    {
                        const uint32_t v = f.read(s, 0u, f.bw, x, y);
                        const uint32_t shift = f.bits == 8u ? 8u * pass : (f.bits == 4u ? 4u * pass : 0u);
                        addr[y * f.pw + x] |= v << shift;
                    }
            }
            for (uint32_t i = 0; i < ppp; ++i)
            {
                if (addr[i] >= ppp)
                    return false;
                out[f.offset + i] = static_cast<uint16_t>(addr[i]);
            }
        }
        // Inverse tables of the frame formats a texture of another layout can be read from (scale > 1).
        struct Inverse { uint32_t forwardOffset, pw, ph, offset; };
        const Inverse inv[3] = {{0u, 64u, 32u, kForwardSwizzleEntries},
                                {4096u, 64u, 64u, kForwardSwizzleEntries + 2048u},
                                {8192u, 64u, 64u, kForwardSwizzleEntries + 2048u + 4096u}};
        for (const Inverse &v : inv)
        {
            std::vector<uint8_t> seen(v.pw * v.ph, 0u);
            for (uint32_t y = 0; y < v.ph; ++y)
                for (uint32_t x = 0; x < v.pw; ++x)
                {
                    const uint32_t a = out[v.forwardOffset + y * v.pw + x];
                    if (a >= v.pw * v.ph || seen[a]++)
                        return false; // not a permutation
                    out[v.offset + a] = static_cast<uint16_t>(x | (y << 8));
                }
        }
        return true;
    }

    // Rows [y0, y1) (1x) holding `pages` of a frame buffer (base, bw, psm), clipped to `rows`.
    bool PageRowRange(uint32_t base, uint32_t bw, uint32_t psm, uint32_t rows, const GSHwBackend::PageSet &pages, uint32_t &y0, uint32_t &y1)
    {
        uint32_t pws = 0, phs = 0;
        if (!PageShift(psm, pws, phs))
            return false;
        const uint32_t perRow = std::max<uint32_t>((std::max<uint32_t>(bw, 1u) * 64u) >> pws, 1u);
        const uint32_t first = base >> 5;
        uint32_t lo = ~0u, hi = 0u;
        pages.forEach([&](uint32_t p)
                      {
                          const uint32_t rel = (p - first) & (GSHwBackend::kPageCount - 1u);
                          // a base inside a page spills into the next one: count the previous page row too
                          const uint32_t r0 = ((base & 31u) != 0u && rel != 0u) ? (rel - 1u) / perRow : rel / perRow;
                          lo = std::min(lo, r0 << phs);
                          hi = std::max(hi, ((rel / perRow) + 1u) << phs);
                      });
        y0 = lo;
        y1 = std::min(hi, rows);
        return lo != ~0u && y1 > y0;
    }

    uint32_t PackRgba(const GSVertex &v)
    {
        return static_cast<uint32_t>(v.r) | (static_cast<uint32_t>(v.g) << 8) | (static_cast<uint32_t>(v.b) << 16) |
               (static_cast<uint32_t>(v.a) << 24);
    }

    float ZScale(uint32_t zpsm) { return zpsm == GS_PSM_Z32 ? 1.0f / 4294967296.0f : 1.0f / 16777216.0f; }
    float ZMax(uint32_t zpsm)
    {
        switch (zpsm)
        {
        case GS_PSM_Z32: return 4294967295.0f;
        case GS_PSM_Z24: return 16777215.0f;
        default: return 65535.0f;
        }
    }

    struct TransferConstants
    {
        uint32_t a[4];   // base, bw, psm, scale
        uint32_t r[4];   // rect
        float z[4];      // zscale, 1/zscale, viewport w, h (1x)
        uint32_t m[16];  // page mask
        uint32_t mm[16]; // load: pages merged with the target's previous texels (GSHwBackend::Surface::detail)
    };

    void FillMask(const GSHwBackend::PageSet &pages, uint32_t *m)
    {
        for (uint32_t i = 0; i < 8; ++i)
        {
            m[i * 2] = static_cast<uint32_t>(pages.w[i]);
            m[i * 2 + 1] = static_cast<uint32_t>(pages.w[i] >> 32);
        }
    }

    // Maps the GS blend (A-B)*C>>7 + D onto Cs*fs + Cd*fd with the fixed-function blender. The pixel
    // shader premultiplies the Cs term (see PSMain); the Cd factor uses dual-source alpha (C = As),
    // the blend constant (C = FIX) or destination alpha (C = Ad, approximate: stored alpha is a/255).
    bool MapBlend(uint64_t alpha, bool ct24, gs_rhi::BlendDesc &bd, uint32_t &bits)
    {
        using gs_rhi::BlendFactor;
        using gs_rhi::BlendOp;
        const uint32_t A = alpha & 3u, B = (alpha >> 2) & 3u, D = (alpha >> 6) & 3u;
        uint32_t C = (alpha >> 4) & 3u;
        uint32_t fix = static_cast<uint32_t>((alpha >> 32) & 0xFFu);
        if (C == 1u && ct24)
        {
            // 24-bit frame: destination alpha reads as 0x80
            C = 2u;
            fix = 0x80u;
        }
        const int kS = (A == 0u ? 1 : 0) - (B == 0u ? 1 : 0);
        const int kD = (A == 1u ? 1 : 0) - (B == 1u ? 1 : 0);
        const bool dS = D == 0u, dD = D == 1u;
        bool exact = C != 1u || kD == 0;
        // Cs*Ad: the source factor is the stored destination alpha (a/255); the shader scales Cs by
        // 255/128 so that Cs*2*(a/255) ~= Cs*Ad/128 (clamps when Cs > 0x80).
        const bool srcUsesAd = C == 1u && kS != 0;
        const BlendFactor cf = C == 0u ? BlendFactor::Src1Alpha : (C == 1u ? BlendFactor::DstAlpha : BlendFactor::Constant);
        const BlendFactor icf = C == 0u ? BlendFactor::InvSrc1Alpha : (C == 1u ? BlendFactor::InvDstAlpha : BlendFactor::InvConstant);
        BlendFactor fd = BlendFactor::Zero;
        bool negD = false;
        if (kD == 0)
            fd = dD ? BlendFactor::One : BlendFactor::Zero;
        else if (kD == 1)
        {
            fd = dD ? BlendFactor::One : cf;
            if (dD)
                exact = false; // Cd*(1+C)
        }
        else
        {
            if (dD)
                fd = icf;
            else
            {
                fd = cf;
                negD = true;
            }
        }
        const bool negS = kS == -1 && !dS;
        bd.enable = true;
        bd.src = BlendFactor::One;
        if (srcUsesAd)
        {
            if (kS == 1 && !dS)
                bd.src = BlendFactor::DstAlpha;
            else if (kS == -1 && !dS)
                bd.src = BlendFactor::DstAlpha;
            else
                exact = false;
        }
        bd.dst = fd;
        if (!negS && !negD)
            bd.op = BlendOp::Add;
        else if (!negS && negD)
            bd.op = BlendOp::Subtract;
        else if (negS && !negD)
            bd.op = BlendOp::RevSubtract;
        else
        {
            bd.src = BlendFactor::Zero;
            bd.dst = BlendFactor::Zero;
            bd.op = BlendOp::Add;
        }
        bits = static_cast<uint32_t>(kS + 1) | ((dS ? 1u : 0u) << 2) | (C << 4) | (fix << 8);
        return exact;
    }

    // 256-byte blocks (bit per block, per page) covered by the w x h pixel rectangle at (x0, y0).
    template <GSMem::PixelStorageMode M, typename Table>
    void RectBlocks(const Table &table, uint32_t bp, uint32_t bw, uint32_t x0, uint32_t y0, uint32_t w, uint32_t h, uint32_t *out)
    {
        using Traits = GSMem::PixelStorageTraits<M>;
        for (uint32_t y = y0; y < y0 + h; ++y)
            for (uint32_t x = x0; x < x0 + w; ++x)
            {
                const uint32_t byte = ((Traits::Address(table, bp, bw, x, y) * GSMem::UnpackedBitWidth(M)) >> 3) & (4u * 1024u * 1024u - 1u);
                out[byte >> 13] |= 1u << ((byte >> 8) & 31u);
            }
    }

    // Host->local transfer of `size` bytes, pixel order of GSCpuBackend::UploadImage (row-major over
    // rrw pixels from (dsax, dsay); a trailing partial pixel of a chunk is dropped like the reference).
    // The GSMem traits are inlined: no per-pixel virtual call, division or lock.
    template <GSMem::PixelStorageMode M, typename Table>
    void UploadPixels(const Table &table, uint8_t *vram, uint32_t dbp, uint32_t dbw, uint32_t dsax, uint32_t rrw, uint32_t &x,
                      uint32_t &y, uint32_t &copied, uint32_t total, const uint8_t *data, uint32_t size, uint32_t *blocks)
    {
        using Traits = GSMem::PixelStorageTraits<M>;
        using Packed = typename Traits::PackedT;
        // Address = page * pixelsPerPage + table[block][y % ph][x % pw] (GSMem::PixelStorageTraits::Address),
        // with the row part cached while y does not change. Stores replicate PixelStorageTraits::Write.
        constexpr uint32_t pw = static_cast<uint32_t>(Traits::PageExtent().x), ph = static_cast<uint32_t>(Traits::PageExtent().y);
        constexpr uint32_t ppp = static_cast<uint32_t>(Traits::PixelsPerPage());
        constexpr uint32_t kBits = static_cast<uint32_t>(GSMem::UnpackedBitWidth(M));
        constexpr uint32_t kOff = static_cast<uint32_t>(Traits::BitOffset());
        constexpr uint32_t kMem = 4u * 1024u * 1024u;
        const uint32_t blk = dbp % 32u, basePage = dbp / 32u, ppr = (dbw * 64u) / pw;
        uint32_t cachedY = ~0u, rowBase = 0;
        const uint16_t *rowTab = nullptr;
        auto store = [&](uint32_t value)
        {
            if (y != cachedY)
            {
                cachedY = y;
                rowTab = &table[blk][y % ph][0];
                rowBase = (basePage + (y / ph) * ppr) * ppp;
            }
            const uint32_t bits = (rowBase + (x / pw) * ppp + rowTab[x % pw]) * kBits + kOff;
            const uint32_t byte = (bits >> 3) & (kMem - static_cast<uint32_t>(sizeof(Packed)));
            uint8_t *ptr = vram + byte;
            if (blocks) // record the 256-byte blocks written (bit per block, 32 per 8 KiB page)
                blocks[byte >> 13] |= 1u << ((byte >> 8) & 31u);
            if constexpr (M == GSMem::C24 || M == GSMem::Z24)
            {
                uint32_t old;
                std::memcpy(&old, ptr, 4);
                old = (old & 0xFF000000u) | (value & 0x00FFFFFFu);
                std::memcpy(ptr, &old, 4);
            }
            else if constexpr (M == GSMem::P4 || M == GSMem::P4HL || M == GSMem::P4HH)
            {
                const uint32_t sh = bits & 7u;
                *ptr = static_cast<uint8_t>((*ptr & ~(0x0Fu << sh)) | ((value & 0x0Fu) << sh));
            }
            else
            {
                const Packed pv = static_cast<Packed>(value);
                std::memcpy(ptr, &pv, sizeof(Packed));
            }
        };
        constexpr uint32_t bytesPerPixel = (M == GSMem::C32 || M == GSMem::Z32) ? 4u
                                         : (M == GSMem::C24 || M == GSMem::Z24) ? 3u
                                         : (M == GSMem::C16 || M == GSMem::C16S || M == GSMem::Z16 || M == GSMem::Z16S) ? 2u
                                         : (M == GSMem::P8 || M == GSMem::P8H) ? 1u : 0u; // 0: two 4-bit pixels per byte
        const uint32_t xEnd = dsax + rrw;
        auto advance = [&]()
        {
            ++copied;
            if (++x == xEnd)
            {
                x = dsax;
                ++y;
            }
        };
        uint32_t off = 0;
        if constexpr (bytesPerPixel == 0u)
        {
            while (off < size && copied < total)
            {
                const uint8_t packed = data[off++];
                store(packed & 0x0Fu);
                advance();
                if (copied < total)
                {
                    store(packed >> 4);
                    advance();
                }
            }
        }
        else
        {
            while (size - off >= bytesPerPixel && copied < total)
            {
                uint32_t v = 0;
                std::memcpy(&v, data + off, bytesPerPixel);
                off += bytesPerPixel;
                store(v);
                advance();
            }
        }
    }

    // Small pool for CPU-only work of the backend (upload swizzle). Workers sleep on a condition
    // variable when idle (no spinning); the caller also runs items, so Run() with 0 workers is serial.
    // PS2X_GS_HW_WORKERS=N|auto (auto = min(4, cores/4); absent or 0 = off). Never destroyed (no join at exit).
    class HwWorkerPool
    {
    public:
        static HwWorkerPool &Get()
        {
            static HwWorkerPool *pool = new HwWorkerPool();
            return *pool;
        }
        uint32_t workers() const { return static_cast<uint32_t>(m_threads.size()); }
        uint32_t minBytes() const { return m_minBytes; }

        // Runs fn(0..count-1) on the workers and the calling thread; returns when all are done.
        void Run(uint32_t count, const std::function<void(uint32_t)> &fn)
        {
            std::lock_guard<std::mutex> runLock(m_runMutex);
            {
                std::lock_guard<std::mutex> lock(m_mutex);
                m_fn = &fn;
                m_count = count;
                m_next.store(0u);
                m_done = 0u;
                ++m_generation;
            }
            m_wake.notify_all();
            Work(fn, count);
            std::unique_lock<std::mutex> lock(m_mutex);
            m_finished.wait(lock, [&] { return m_done >= m_count && m_active == 0u; });
            m_fn = nullptr;
        }

    private:
        HwWorkerPool()
        {
            const uint32_t cores = std::max(1u, std::thread::hardware_concurrency());
            // Default off: in game the GS thread is not the limit yet (docs/gs-hw-backend.md 5.5).
            uint32_t n = 0;
            if (const char *env = std::getenv("PS2X_GS_HW_WORKERS"); env && *env)
                n = std::string(env) == "auto" ? std::min(4u, cores / 4u) : static_cast<uint32_t>(std::clamp(std::atoi(env), 0, 16));
            m_minBytes = 8u * 1024u;
            if (const char *env = std::getenv("PS2X_GS_HW_PAR_MIN_KB"); env && *env)
                m_minBytes = static_cast<uint32_t>(std::max(1, std::atoi(env))) * 1024u;
            for (uint32_t i = 0; i < n; ++i)
                m_threads.emplace_back([this] { Loop(); }).detach();
            std::cout << "[gs-hw] cpu workers=" << n << " (upload swizzle >= " << (m_minBytes / 1024u) << " KiB)" << std::endl;
        }

        void Work(const std::function<void(uint32_t)> &fn, uint32_t count)
        {
            for (;;)
            {
                const uint32_t i = m_next.fetch_add(1u);
                if (i >= count)
                    return;
                fn(i);
                std::lock_guard<std::mutex> lock(m_mutex);
                if (++m_done >= m_count)
                    m_finished.notify_all();
            }
        }

        void Loop()
        {
            uint64_t seen = 0;
            for (;;)
            {
                const std::function<void(uint32_t)> *fn = nullptr;
                uint32_t count = 0;
                {
                    std::unique_lock<std::mutex> lock(m_mutex);
                    m_wake.wait(lock, [&] { return m_generation != seen; });
                    seen = m_generation;
                    if (!m_fn)
                        continue;
                    fn = m_fn;
                    count = m_count;
                    ++m_active;
                }
                Work(*fn, count);
                std::lock_guard<std::mutex> lock(m_mutex);
                --m_active;
                m_finished.notify_all();
            }
        }

        std::vector<std::thread> m_threads;
        std::mutex m_runMutex, m_mutex;
        std::condition_variable m_wake, m_finished;
        const std::function<void(uint32_t)> *m_fn = nullptr;
        uint32_t m_count = 0, m_done = 0, m_active = 0;
        uint64_t m_generation = 0;
        std::atomic<uint32_t> m_next{0};
        uint32_t m_minBytes = 8u * 1024u;
    };

    // UploadPixels split by bands of page rows across the pool. Same bytes as the serial call: the
    // split is used only when the destination rectangle neither wraps horizontally (dsax + rrw within
    // the buffer width) nor wraps the 4 MiB memory, so distinct pixels hit distinct 32-bit words and
    // distinct page rows hit distinct bytes (P4 nibble pairs stay inside one band). Block bits are
    // collected per chunk and merged afterwards.
    template <GSMem::PixelStorageMode M, typename Table>
    void UploadPixelsParallel(const Table &table, uint8_t *vram, uint32_t dbp, uint32_t dbw, uint32_t dsax, uint32_t rrw, uint32_t &x,
                              uint32_t &y, uint32_t &copied, uint32_t total, const uint8_t *data, uint32_t size, uint32_t *blocks)
    {
        using Traits = GSMem::PixelStorageTraits<M>;
        HwWorkerPool &pool = HwWorkerPool::Get();
        constexpr uint32_t pw = static_cast<uint32_t>(Traits::PageExtent().x), ph = static_cast<uint32_t>(Traits::PageExtent().y);
        constexpr uint32_t bpp = (M == GSMem::C32 || M == GSMem::Z32) ? 4u
                               : (M == GSMem::C24 || M == GSMem::Z24) ? 3u
                               : (M == GSMem::C16 || M == GSMem::C16S || M == GSMem::Z16 || M == GSMem::Z16S) ? 2u
                               : (M == GSMem::P8 || M == GSMem::P8H) ? 1u : 0u;
        const uint32_t ppr = (dbw * 64u) / pw;
        const auto serial = [&] { UploadPixels<M>(table, vram, dbp, dbw, dsax, rrw, x, y, copied, total, data, size, blocks); };
        if (pool.workers() == 0u || size < pool.minBytes() || copied >= total || rrw == 0u || ppr == 0u || dsax + rrw > ppr * pw ||
            x < dsax || x >= dsax + rrw)
            return serial();
        const uint64_t avail = bpp ? size / bpp : uint64_t(size) * 2u;
        const uint32_t n = static_cast<uint32_t>(std::min<uint64_t>(total - copied, avail));
        if (n == 0u)
            return serial();
        const uint32_t x0 = x - dsax, c0 = copied, y0 = y;
        const uint32_t lastRow = y0 + static_cast<uint32_t>((uint64_t(x0) + n - 1u) / rrw);
        if (uint64_t(dbp / 32u) + (uint64_t(lastRow / ph) + 1u) * ppr + 1u > 512u)
            return serial();
        const uint32_t firstBand = y0 / ph, nb = lastRow / ph - firstBand + 1u;
        if (nb < 2u)
            return serial();
        const uint32_t chunks = std::min(nb, (pool.workers() + 1u) * 2u);
        auto bandStart = [&](uint32_t b) -> uint32_t // relative pixel index of the first pixel of band b
        {
            if (b <= firstBand)
                return 0u;
            const uint64_t s = (uint64_t(b) * ph - y0) * rrw - x0;
            return static_cast<uint32_t>(std::min<uint64_t>(s, n));
        };
        std::vector<std::array<uint32_t, 512>> local(blocks ? chunks : 0u);
        pool.Run(chunks, [&](uint32_t j)
                 {
                     uint32_t s = bandStart(firstBand + static_cast<uint32_t>(uint64_t(nb) * j / chunks));
                     const uint32_t e = bandStart(firstBand + static_cast<uint32_t>(uint64_t(nb) * (j + 1u) / chunks));
                     uint32_t *blk = nullptr;
                     if (blocks)
                     {
                         local[j].fill(0u);
                         blk = local[j].data();
                     }
                     auto at = [&](uint32_t k, uint32_t &lx, uint32_t &ly, uint32_t &lc)
                     {
                         const uint64_t a = uint64_t(x0) + k;
                         ly = y0 + static_cast<uint32_t>(a / rrw);
                         lx = dsax + static_cast<uint32_t>(a % rrw);
                         lc = c0 + k;
                     };
                     uint32_t lx, ly, lc;
                     if (bpp == 0u && (s & 1u) && s < e) // band starts on the high nibble of a source byte
                     {
                         const uint8_t hi = static_cast<uint8_t>(data[s >> 1] >> 4);
                         at(s, lx, ly, lc);
                         UploadPixels<M>(table, vram, dbp, dbw, dsax, rrw, lx, ly, lc, c0 + s + 1u, &hi, 1u, blk);
                         ++s;
                     }
                     if (s >= e)
                         return;
                     at(s, lx, ly, lc);
                     const uint32_t off = bpp ? s * bpp : s >> 1;
                     const uint32_t len = bpp ? (e - s) * bpp : (e - s + 1u) >> 1;
                     UploadPixels<M>(table, vram, dbp, dbw, dsax, rrw, lx, ly, lc, c0 + e, data + off, len, blk);
                 });
        if (blocks)
            for (const auto &l : local)
                for (uint32_t p = 0; p < 512u; ++p)
                    blocks[p] |= l[p];
        const uint64_t a = uint64_t(x0) + n;
        y = y0 + static_cast<uint32_t>(a / rrw);
        x = dsax + static_cast<uint32_t>(a % rrw);
        copied = c0 + n;
    }
}

bool GSHwBackend::DrawConstants::operator==(const DrawConstants &o) const { return std::memcmp(this, &o, sizeof(*this)) == 0; }

bool GSHwBackend::BatchKey::operator==(const BatchKey &o) const
{
    return color == o.color && depth == o.depth && source == o.source && pipeline == o.pipeline && pipeline2 == o.pipeline2 &&
           std::memcmp(scissor, o.scissor, sizeof(scissor)) == 0 && blendFix == o.blendFix && constants == o.constants;
}

GSHwBackend::GSHwBackend(Options options) : m_options(options)
{
    m_options.scale = std::clamp<uint32_t>(m_options.scale, 1u, 8u);
    m_fastUpload = std::getenv("PS2X_GS_RECORD") == nullptr && std::getenv("PS2X_GS_HW_SLOWUPLOAD") == nullptr;
    m_cpuNewer.setAll();
    m_vertices.reserve(65536);
    m_presentSnapshot.assign(kVramBytes, 0u);
    m_presenter.Initialize(m_presentSnapshot.data(), kVramBytes);
}

GSHwBackend::~GSHwBackend()
{
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    if (m_device)
        ps2_host_window::setBackendOwnsOutput(false);
    std::cout << "[gs-hw] summary " << StatsLine() << std::endl;
    m_vertices.clear();
}

std::string GSHwBackend::StatsLine() const
{
    std::ostringstream o;
    const Stats &s = m_stats;
    o << "presents=" << m_presents << " gpu_prims=" << s.gpuPrims << " cpu_prims=" << s.cpuPrims << " skipped=" << s.skipped << " (ztst0=" << s.skipWhy[0] << " spr_out=" << s.skipWhy[1] << " degen=" << s.skipWhy[2] << " tri_out=" << s.skipWhy[3] << " never=" << s.skipWhy[4] << " nowrite=" << s.skipWhy[5] << " clamp=" << s.skipWhy[6] << ")"
      << " batches=" << s.batches << " two_pass=" << s.twoPass << " surfaces=" << m_surfaces.size() << " created=" << s.surfacesCreated
      << " writebacks=" << s.writebacks << " loads=" << s.loads << " upload_pages=" << s.uploadPages << " readbacks=" << s.readbacks
      << " readback_pages=" << s.readbackPages << " tex_rt=" << s.rtSampled << " tex_vram=" << s.vramSampled
      << " feedback=" << s.feedbackCopies << " approx_blend=" << s.unsupportedBlend << " shader_blend=" << s.shaderBlend << " color_wrap=" << s.colorWrap << " partial_mask=" << s.partialMask
      << " date=" << s.date << " pabe=" << s.pabe << " flush_key=" << s.flushKey << " (target=" << s.whyTarget << " src=" << s.whySource << " pso=" << s.whyPipeline
      << " tex=" << s.whyTex << " tex1=" << s.whyClut << " other=" << s.whyOther << ")" << " flush_coh=" << s.flushCoherence
      << " cpu_why=(prim=" << s.cpuWhy[0] << " fpsm=" << s.cpuWhy[1] << " zpsm=" << s.cpuWhy[2] << " tpsm=" << s.cpuWhy[3]
      << " bitmask=" << s.cpuWhy[4] << ") upload_mb=" << (s.uploadBytes >> 20) << " patch_uploads=" << s.patchUploads << " clut_no_readback=" << s.clutNoReadback << " clut_loads=" << s.clutLoads << " clut_skipped=" << s.clutSkipped
      << " tex_rt_reinterp=" << s.rtReinterp << " detail_loads=" << s.detailLoads;
    if (m_device)
    {
        const gs_rhi::GfxStats &g = m_device->Stats();
        o << " api_draws=" << g.draws << " passes=" << g.passes << " dispatches=" << g.dispatches << " copies=" << g.copies
          << " pso_switches=" << g.pipelineSwitches << " vtx_mb=" << (g.vertexBytes >> 20) << " gpu_readback_ms=" << std::fixed
          << std::setprecision(1) << g.readbackMs;
    }
    return o.str();
}

// ---------------------------------------------------------------------------------------------
// Setup
// ---------------------------------------------------------------------------------------------

void GSHwBackend::Initialize(uint8_t *vram, uint32_t vramSize)
{
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    m_vram = vram;
    m_vramSize = vramSize;
    m_reference.Initialize(vram, vramSize);
    m_cpuNewer.setAll();
    m_gpuNewer.clear();
}

void GSHwBackend::Reset()
{
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    FlushBatchLocked();
    EndPassLocked();
    m_surfaces.clear();
    m_feedback.clear();
    ++m_srcGen;
    m_owner.fill(nullptr);
    m_gpuNewer.clear();
    m_cpuNewer.setAll();
    m_clut.fill(0);
    m_clutCbp.fill(0);
    m_clutChanged = true;
    m_lastClutLoad.valid = false;
    m_upload.active = false;
    m_reference.Reset();
}

bool GSHwBackend::RestoreRecordedState(std::FILE *file)
{
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    // The recording starts with the reference state; read it through the CPU backend (same layout),
    // then copy its CLUT buffer state into the mirror by replaying nothing: the CLUT is re-read below.
    const long start = std::ftell(file);
    if (!m_reference.RestoreRecordedState(file))
        return false;
    // CLUT buffer: header (16 bytes) + memory, then 512 x u16 and 2 x u32 (see GSCpuBackend::RestoreRecordedState).
    const long end = std::ftell(file);
    std::fseek(file, start + 16 + static_cast<long>(GSMem::MEMORY_SIZE), SEEK_SET);
    bool ok = std::fread(m_clut.data(), sizeof(m_clut), 1, file) == 1 && std::fread(m_clutCbp.data(), sizeof(m_clutCbp), 1, file) == 1;
    std::fseek(file, end, SEEK_SET);
    m_clutChanged = true;
    m_lastClutLoad.valid = false;
    m_upload.active = false;
    m_cpuNewer.setAll();
    m_gpuNewer.clear();
    m_surfaces.clear();
    ++m_srcGen;
    m_owner.fill(nullptr);
    m_transfer = {};
    return ok;
}

void GSHwBackend::DisableGpuLocked(const std::string &reason)
{
    if (!m_gpuDisabled)
        std::cerr << "[gs-hw] GPU path disabled: " << reason << " (everything stays on the CPU rasterizer)" << std::endl;
    m_gpuDisabled = true;
    ps2_host_window::setBackendOwnsOutput(false); // the host window shows the CPU frames again
}

bool GSHwBackend::EnsureDeviceLocked()
{
    if (m_deviceAttempted)
        return gpuActive();
    m_deviceAttempted = true;
    gs_rhi::GfxDeviceConfig cfg{};
    cfg.headless = m_options.headless;
    cfg.showWindow = m_options.showWindow;
    cfg.primaryWindow = !m_options.headless && m_options.showWindow;
    cfg.vsync = m_options.vsync;
    cfg.debugLayer = m_options.debugLayer;
    cfg.linearPresent = m_options.linearPresent;
    cfg.windowTitle = "PS2 GS - hardware renderer x" + std::to_string(m_options.scale);
    std::string error;
    m_device = gs_rhi::CreateD3D11GfxDevice(cfg, error);
    if (!m_device)
    {
        DisableGpuLocked("device: " + error);
        return false;
    }
    // Render-target budget from the dedicated VRAM (DXGI): ~24 targets of 640x1024 RGBA8/D32 per
    // frame in the measured scenes, x scale^2. Use at most half of the dedicated memory.
    const gs_rhi::AdapterInfo &info = m_device->Info();
    if (info.dedicatedVideoMemory != 0)
    {
        const uint64_t perScale = 24ull * 640ull * 1024ull * 4ull;
        const uint64_t budget = info.dedicatedVideoMemory / 2ull;
        const uint32_t wanted = m_options.scale;
        while (m_options.scale > 1u && perScale * m_options.scale * m_options.scale > budget)
            --m_options.scale;
        if (m_options.scale != wanted)
            std::cout << "[gs-hw] PS2X_GS_SCALE=" << wanted << " does not fit the VRAM budget (" << (budget >> 20)
                      << " MiB of " << (info.dedicatedVideoMemory >> 20) << " MiB dedicated); using " << m_options.scale << std::endl;
    }
    if (!InitGpuLocked(error))
    {
        DisableGpuLocked(error);
        return false;
    }
#if defined(PS2X_HW_POSTFX)
    if (!m_options.headless && ps2_postfx::crtConfigFromEnv().enabled)
    {
        const std::string src = std::string(ps2_postfx::kCrtHlsl) +
                                "\nTexture2D<float4> gFrame : register(t0);\nSamplerState gSamp : register(s0);\n"
                                "float4 PresentFilterMain(PresentFilterIn i) : SV_Target { return float4(CrtFilter(gFrame, gSamp, i.uv01), 1.0); }\n";
        std::string ferr;
        if (m_device->SetPresentFilter(src.c_str(), ferr))
            std::cout << "[gs-hw] CRT present filter active (presentation only)" << std::endl;
        else
            std::cerr << "[gs-hw] CRT present filter failed: " << ferr << std::endl;
    }
#endif
    std::cout << "[gs-hw] api=" << info.api << " adapter=\"" << info.description << "\" feature_level=" << info.featureLevel
              << " scale=" << m_options.scale << " headless=" << (m_options.headless ? 1 : 0) << std::endl;
    ps2_host_window::setBackendOwnsOutput(cfg.primaryWindow);
    return true;
}

bool GSHwBackend::InitGpuLocked(std::string &error)
{
    using namespace gs_rhi;
    // The scaled paths (GS_SCALED in gs_hw_shaders.h) are compiled only at scale > 1: the transfer
    // program gets them, the draw program has a second variant (m_drawProgramScaled). Scale 1 keeps
    // the plain programs.
    const bool scaled = m_options.scale > 1u;
    const std::string plain = "#define GS_SCALED 0\n", withScaled = "#define GS_SCALED 1\n";
    const std::string drawSource = plain + gs_hw_shaders::kCommonHlsl + gs_hw_shaders::kDrawHlsl;
    const std::string drawScaledSource = withScaled + gs_hw_shaders::kCommonHlsl + gs_hw_shaders::kDrawHlsl;
    const std::string xferSource = (scaled ? withScaled : plain) + gs_hw_shaders::kCommonHlsl + gs_hw_shaders::kTransferHlsl;
    ProgramDesc pd{};
    pd.source = drawSource.c_str();
    pd.name = "gs_hw_draw.hlsl";
    pd.vsEntry = "VSMain";
    pd.psEntry = "PSMain";
    const std::vector<VertexAttribute> layout = {
        {"POSITION", 0, VertexFormat::Float2, 0},
        {"ZVALUE", 0, VertexFormat::UInt1, 8},
        {"COLOR", 0, VertexFormat::UInt1, 12},
        {"TEXCOORD", 0, VertexFormat::Float4, 16}, // s, t, q, fog
        {"TEXBASE", 0, VertexFormat::UInt1, 32},
        {"STATEA", 0, VertexFormat::UInt4, 36},
    };
    m_drawProgram = m_device->CreateProgram(pd, layout, sizeof(HwVertex), error);
    if (!m_drawProgram)
        return false;
    if (scaled)
    {
        pd.source = drawScaledSource.c_str();
        pd.name = "gs_hw_draw_scaled.hlsl";
        m_drawProgramScaled = m_device->CreateProgram(pd, layout, sizeof(HwVertex), error);
        if (!m_drawProgramScaled)
            return false;
    }

    ProgramDesc xd{};
    xd.source = xferSource.c_str();
    xd.name = "gs_hw_transfer.hlsl";
    xd.csEntry = "CSWriteback";
    m_writebackProgram = m_device->CreateProgram(xd, {}, 0, error);
    xd.csEntry = "CSLoadColor";
    m_loadColorProgram = m_writebackProgram ? m_device->CreateProgram(xd, {}, 0, error) : nullptr;
    xd.csEntry.clear();
    xd.vsEntry = "VSRect";
    xd.psEntry = "PSLoadDepth";
    m_loadDepthProgram = m_loadColorProgram ? m_device->CreateProgram(xd, {}, 4, error) : nullptr;
    if (!m_writebackProgram || !m_loadColorProgram || !m_loadDepthProgram)
        return false;
    PipelineDesc ld{};
    ld.program = m_loadDepthProgram.get();
    ld.hasColor = false;
    ld.hasDepth = true;
    ld.depth.test = true;
    ld.depth.compare = CompareOp::Always;
    ld.depth.write = true;
    m_loadDepthPipeline = m_device->CreatePipeline(ld);

    std::vector<uint16_t> swizzle;
    if (!BuildSwizzleTables(swizzle))
    {
        error = "swizzle table probe failed";
        return false;
    }
    m_vramBuffer = m_device->CreateBuffer({kVramBytes, 0, BufferShaderRaw | BufferUnorderedRaw}, nullptr);
    m_clutBuffer = m_device->CreateBuffer({kClutSlots * kClutSlotWords * 4u, 0, BufferShaderRaw}, nullptr);
    m_swizzleBuffer = m_device->CreateBuffer({kSwizzleEntries * 2u, 0, BufferShaderRaw}, swizzle.data());
    if (!m_vramBuffer || !m_clutBuffer || !m_swizzleBuffer || !m_loadDepthPipeline)
    {
        error = "GPU resource creation failed";
        return false;
    }
    m_cpuNewer.setAll();
    m_gpuNewer.clear();
    m_clutChanged = true;
    return true;
}

gs_rhi::Pipeline *GSHwBackend::PipelineLocked(uint32_t key)
{
    auto it = m_pipelines.find(key);
    if (it != m_pipelines.end())
        return it->second.get();
    gs_rhi::PipelineDesc pd{};
    pd.program = (key & kPipelineScaled) != 0u && m_drawProgramScaled ? m_drawProgramScaled.get() : m_drawProgram.get();
    DecodePipelineKey(key, pd);
    auto p = m_device->CreatePipeline(pd);
    gs_rhi::Pipeline *raw = p.get();
    m_pipelines.emplace(key, std::move(p));
    return raw;
}

// ---------------------------------------------------------------------------------------------
// Surfaces and coherence
// ---------------------------------------------------------------------------------------------

GSHwBackend::Surface *GSHwBackend::FindSurfaceLocked(uint32_t base, uint32_t bw, uint8_t psm, bool depth)
{
    for (auto &s : m_surfaces)
        if (s->base == base && s->bw == bw && s->psm == psm && s->depth == depth)
            return s.get();
    return nullptr;
}

GSHwBackend::Surface *GSHwBackend::GetSurfaceLocked(uint32_t base, uint32_t bw, uint8_t psm, bool depth, int rowsNeeded)
{
    bw = std::max<uint32_t>(bw, 1u);
    Surface *s = FindSurfaceLocked(base, bw, psm, depth);
    if (!s)
    {
        auto ns = std::make_unique<Surface>();
        ns->base = base;
        ns->bw = bw;
        ns->psm = psm;
        ns->depth = depth;
        ns->width = std::min<uint32_t>(bw * 64u, 2048u);
        ns->height = kSurfaceRows;
        gs_rhi::SurfaceDesc d{};
        d.width = ns->width * m_options.scale;
        d.height = ns->height * m_options.scale;
        if (depth)
        {
            d.format = gs_rhi::SurfaceFormat::Depth32F;
            d.usage = gs_rhi::SurfaceDepth | gs_rhi::SurfaceSampled;
        }
        else
        {
            d.format = gs_rhi::SurfaceFormat::RGBA8;
            d.usage = gs_rhi::SurfaceRenderTarget | gs_rhi::SurfaceSampled | gs_rhi::SurfaceStorage;
        }
        ns->tex = m_device->CreateSurface(d);
        if (!ns->tex)
            return nullptr;
        ++m_stats.surfacesCreated;
        m_surfaces.push_back(std::move(ns));
        ++m_srcGen;
        s = m_surfaces.back().get();
    }
    s->lastUse = ++m_useCounter;
    GrowSurfaceLocked(*s, rowsNeeded);
    return s;
}

void GSHwBackend::GrowSurfaceLocked(Surface &s, int rowsNeeded)
{
    if (rowsNeeded <= static_cast<int>(s.usedRows))
        return;
    const uint32_t ph = PageRows(s.psm);
    const uint32_t rows = std::min<uint32_t>((static_cast<uint32_t>(rowsNeeded) + ph - 1u) / ph * ph, s.height);
    PageSet span;
    AddPages(span, s.psm, s.base, s.bw, 0, 0, static_cast<int>(s.width) - 1, static_cast<int>(rows) - 1);
    const PageSet added = span - s.span;
    s.stale |= added; // no data yet for the new rows: load them from local memory before use
    s.span = span;
    s.usedRows = rows;
    ++m_srcGen;
}

void GSHwBackend::EndPassLocked()
{
    if (m_passOpen)
    {
        m_device->EndPass();
        m_passOpen = false;
        m_passColor = m_passDepth = nullptr;
    }
}

void GSHwBackend::UploadPagesLocked(const PageSet &pages)
{
    const PageSet todo = pages & m_cpuNewer;
    if (!todo.any())
        return;
    // The pending batch may sample the old contents of these pages: draw it first (the update is
    // ordered after it; no need to end the pass, see gs_rhi_hw.h).
    FlushBatchLocked();
    todo.forEachRun([&](uint32_t first, uint32_t count)
                    { m_device->UpdateBuffer(*m_vramBuffer, first * kPageBytes, m_vram + first * kPageBytes, count * kPageBytes); });
    uint32_t n = 0;
    todo.forEach([&](uint32_t) { ++n; });
    m_stats.uploadPages += n;
    m_cpuNewer.remove(todo);
}

void GSHwBackend::WritebackLocked(Surface &s)
{
    if (!s.dirty.any())
        return;
    // The write-back changes the GPU copy of local memory, which the pending batch may sample.
    FlushBatchLocked();
    EndPassLocked();
    TransferConstants c{};
    c.a[0] = s.base;
    c.a[1] = s.bw;
    c.a[2] = s.psm;
    c.a[3] = m_options.scale;
    const int x0 = std::max(s.dx0, 0), y0 = std::max(s.dy0, 0);
    const int x1 = std::min(s.dx1, static_cast<int>(s.width) - 1), y1 = std::min(s.dy1, static_cast<int>(s.usedRows) - 1);
    if (x1 >= x0 && y1 >= y0)
    {
        c.r[0] = static_cast<uint32_t>(x0);
        c.r[1] = static_cast<uint32_t>(y0);
        c.r[2] = static_cast<uint32_t>(x1 - x0 + 1);
        c.r[3] = static_cast<uint32_t>(y1 - y0 + 1);
        c.z[0] = ZScale(s.psm);
        c.z[1] = 1.0f / c.z[0];
        FillMask(s.dirty, c.m);
        gs_rhi::ComputeBindings b{};
        if (s.depth)
            b.resources[1].surface = s.tex.get();
        else
            b.resources[0].surface = s.tex.get();
        b.resources[3].buffer = m_swizzleBuffer.get();
        b.storageBuffers[0] = m_vramBuffer.get();
        m_device->Dispatch(*m_writebackProgram, b, &c, sizeof(c), (c.r[2] + 7u) / 8u, (c.r[3] + 7u) / 8u, 1u);
        ++m_stats.writebacks;
    }
    const PageSet pages = s.dirty;
    pages.forEach([&](uint32_t p)
                  {
                      if (m_owner[p] == &s) m_owner[p] = nullptr;
                      m_cpuValid[p] = 0u;
                  });
    m_gpuNewer |= pages;
    for (auto &t : m_surfaces)
        if (t.get() != &s && t->span.intersects(pages))
            t->stale |= pages & t->span;
    s.dirty.clear();
    s.maskedDirty.clear();
    ++m_srcGen;
    s.dx0 = s.dy0 = 0;
    s.dx1 = s.dy1 = -1;
}

void GSHwBackend::LoadLocked(Surface &s, const PageSet &pages)
{
    const PageSet todo = pages & s.stale;
    if (!todo.any())
        return;
    // Newest data of those pages must be in the GPU copy of local memory.
    todo.forEach([&](uint32_t p)
                 {
                     Surface *o = m_owner[p];
                     if (o && o != &s)
                         WritebackLocked(*o);
                 });
    UploadPagesLocked(todo);
    if (m_key.color == &s || m_key.depth == &s)
        FlushBatchLocked();
    EndPassLocked();
    TransferConstants c{};
    c.a[0] = s.base;
    c.a[1] = s.bw;
    c.a[2] = s.psm;
    c.a[3] = m_options.scale;
    // only the rows of the pages being loaded (the dispatch used to cover the whole target: at
    // scale 4 that is ~4.6M threads for one stale 8 KiB page)
    uint32_t ly0 = 0, ly1 = s.usedRows;
    if (!PageRowRange(s.base, s.bw, s.psm, s.usedRows, todo, ly0, ly1))
    {
        ly0 = 0;
        ly1 = s.usedRows;
    }
    c.r[0] = 0;
    c.r[1] = ly0;
    c.r[2] = s.width;
    c.r[3] = ly1 - ly0;
    c.z[0] = ZScale(s.psm);
    c.z[1] = 1.0f / c.z[0];
    c.z[2] = static_cast<float>(s.width);
    c.z[3] = static_cast<float>(s.height);
    FillMask(todo, c.m);
    if (s.depth)
    {
        m_device->BeginPass(nullptr, s.tex.get());
        m_device->SetPipeline(*m_loadDepthPipeline);
        m_device->SetConstants(&c, sizeof(c));
        gs_rhi::ShaderResource res[4]{};
        res[2].buffer = m_vramBuffer.get();
        res[3].buffer = m_swizzleBuffer.get();
        m_device->SetTextures(res, 4);
        const uint32_t dummy[6] = {};
        m_device->Draw(dummy, 6);
        m_device->EndPass();
    }
    else
    {
        gs_rhi::ComputeBindings b{};
        b.resources[2].buffer = m_vramBuffer.get();
        b.resources[3].buffer = m_swizzleBuffer.get();
        b.storageSurfaces[1] = s.tex.get();
        const uint32_t sc = m_options.scale;
        // Scale > 1: pages whose texels are an older version of this memory keep their sub-pixel
        // detail in the channels the 1x data left unchanged (CSLoadColor); the shader reads the old
        // texels from a copy (a texture cannot be read and written as a typed UAV in D3D11).
        const PageSet merge = sc > 1u ? (todo & s.detail) : PageSet{};
        uint32_t y0 = 0, y1 = 0;
        if (merge.any() && PageRowRange(s.base, s.bw, s.psm, s.usedRows, merge, y0, y1))
        {
            Surface *fb = FeedbackLocked(s);
            if (fb && fb->tex)
            {
                if (m_key.source == fb)
                    FlushBatchLocked();
                const gs_rhi::Rect r{0u, y0 * sc, s.width * sc, (y1 - y0) * sc};
                m_device->CopySurface(*fb->tex, r.x, r.y, *s.tex, r);
                b.resources[0].surface = fb->tex.get();
                FillMask(merge, c.mm);
                ++m_stats.detailLoads;
            }
        }
        m_device->Dispatch(*m_loadColorProgram, b, &c, sizeof(c), (c.r[2] * sc + 7u) / 8u, (c.r[3] * sc + 7u) / 8u, 1u);
    }
    ++m_stats.loads;
    static const bool traceLoads = std::getenv("PS2X_GS_HW_TRACE_LOADS") != nullptr; // tools: one line per load
    if (traceLoads)
    {
        uint32_t n = 0;
        todo.forEach([&](uint32_t) { ++n; });
        std::printf("[load] base=0x%x bw=%u psm=%u depth=%d pages=%u rows=%u\n", s.base, s.bw, s.psm, s.depth ? 1 : 0, n, s.usedRows);
    }
    // (merged pages stay in `detail`; the others now hold the 1x data replicated, nothing to keep)
    s.stale.remove(todo);
}

GSHwBackend::Surface *GSHwBackend::FeedbackLocked(Surface &rt)
{
    const uint64_t fk = (static_cast<uint64_t>(rt.base) << 32) | (static_cast<uint64_t>(rt.bw) << 8) | rt.psm;
    auto &fb = m_feedback[fk];
    if (!fb)
    {
        fb = std::make_unique<Surface>();
        fb->base = rt.base; fb->bw = rt.bw; fb->psm = rt.psm; fb->width = rt.width; fb->height = rt.height;
        gs_rhi::SurfaceDesc d = rt.tex->Desc();
        d.usage = gs_rhi::SurfaceSampled;
        fb->tex = m_device->CreateSurface(d);
    }
    return fb.get();
}

GSHwBackend::Surface *GSHwBackend::FindReinterpretSourceLocked(uint32_t tpsm, const PageSet &texPages)
{
    // Texel bits must sit inside one element of the target: 4/8-bit textures over 16/32-bit targets,
    // 16-bit textures over 16/32-bit targets, 32/24-bit textures over 32-bit targets. Z formats and
    // PSMCT24 targets (memory alpha not held by the target) keep the write-back path.
    const bool small = IsClutPsm(tpsm);
    const bool sixteen = tpsm == GS_PSM_CT16 || tpsm == GS_PSM_CT16S;
    const bool wide = tpsm == GS_PSM_CT32 || tpsm == GS_PSM_CT24;
    if (!small && !sixteen && !wide)
        return nullptr;
    if (m_srcAnyGen != m_srcGen)
    {
        m_srcAny.clear();
        for (auto &t : m_surfaces)
            if (!t->depth)
            {
                m_srcAny |= t->dirty;
                m_srcAny |= t->detail;
            }
        m_srcAnyGen = m_srcGen;
    }
    if (!texPages.intersects(m_srcAny))
        return nullptr;
    ReinterpCache &cache = m_reinterpCache;
    if (cache.gen == m_srcGen && cache.tpsm == tpsm && cache.pages == texPages)
        return cache.result;
    Surface *best = nullptr;
    int bestScore = 0;
    uint32_t bestRows = 0;
    uint32_t atScore[3] = {}; // candidates per score: with more than one the choice follows lastUse (not cached)
    for (auto &up : m_surfaces)
    {
        Surface &s = *up;
        if (s.depth || (s.base & 31u) != 0u)
            continue;
        const bool s32 = s.psm == GS_PSM_CT32, s16 = s.psm == GS_PSM_CT16 || s.psm == GS_PSM_CT16S;
        if (!(s32 || (s16 && !wide)))
            continue;
        // only worth it when the target holds something the GPU copy of memory lacks (newer data or detail)
        const int score = texPages.intersects(s.dirty) ? 2 : (texPages.intersects(s.detail) ? 1 : 0);
        ++atScore[score];
        if (score == 0 || score < bestScore || (score == bestScore && best && s.lastUse <= best->lastUse))
            continue;
        uint32_t rows = s.usedRows;
        if ((texPages - s.span).any())
        {
            // pages below the rows drawn so far: the target can grow (loaded from memory) if it covers them
            uint32_t y0 = 0, y1 = 0;
            if (!PageRowRange(s.base, s.bw, s.psm, s.height, texPages, y0, y1) || y1 > s.usedRows + PageRows(s.psm))
                continue; // (at most one page row more, as in the same-layout path)
            PageSet grown;
            AddPages(grown, s.psm, s.base, s.bw, 0, 0, static_cast<int>(s.width) - 1, static_cast<int>(y1) - 1);
            if ((texPages - grown).any())
                continue; // the texture reads memory outside this target
            rows = y1;
        }
        best = &s;
        bestScore = score;
        bestRows = rows;
    }
    if (best)
        GrowSurfaceLocked(*best, static_cast<int>(bestRows));
    if (!best || atScore[bestScore] == 1u)
    {
        cache.gen = m_srcGen; // (after the growth above)
        cache.tpsm = tpsm;
        cache.pages = texPages;
        cache.result = best;
    }
    return best;
}

void GSHwBackend::MakeCurrentLocked(Surface &s, const PageSet &pages)
{
    // Another target owning these pages has the newest data: write it back first, then reload.
    bool foreign = false;
    pages.forEach([&](uint32_t p)
                  {
                      if (m_owner[p] && m_owner[p] != &s)
                          foreign = true;
                  });
    if (foreign)
    {
        pages.forEach([&](uint32_t p)
                      {
                          Surface *o = m_owner[p];
                          if (o && o != &s)
                              WritebackLocked(*o);
                      });
    }
    if (pages.intersects(s.stale))
    {
        ++m_stats.flushCoherence;
        LoadLocked(s, pages);
    }
}

void GSHwBackend::MarkWrittenLocked(Surface &s, const PageSet &pages, int x0, int y0, int x1, int y1, bool fullWrite)
{
    BumpPages(pages);
    const bool scaled = m_options.scale > 1u;
    if (scaled)
    {
        if ((pages - s.detail).any())
        {
            s.detail |= pages;
            ++m_srcGen;
        }
        // a full write over pages this target had changed only with bit masks: the other targets'
        // texels there are no longer a mergeable older version
        if (fullWrite && pages.intersects(s.maskedDirty))
        {
            const PageSet up = pages & s.maskedDirty;
            for (auto &t : m_surfaces)
                if (t.get() != &s)
                    t->detail.remove(up);
            s.maskedDirty.remove(up);
            ++m_srcGen;
        }
    }
    if (s.dx1 < s.dx0)
    {
        s.dx0 = x0; s.dy0 = y0; s.dx1 = x1; s.dy1 = y1;
    }
    else
    {
        s.dx0 = std::min(s.dx0, x0); s.dy0 = std::min(s.dy0, y0);
        s.dx1 = std::max(s.dx1, x1); s.dy1 = std::max(s.dy1, y1);
    }
    const PageSet fresh = pages - s.dirty;
    if (!fresh.any())
        return;
    s.dirty |= fresh;
    ++m_srcGen;
    if (scaled && !fullWrite)
        s.maskedDirty |= fresh;
    fresh.forEach([&](uint32_t p) { m_owner[p] = &s; m_cpuValid[p] = 0u; });
    m_gpuNewer.remove(fresh); // the target is the only up-to-date copy now
    m_cpuNewer.remove(fresh);
    // (while this target owns a page no other target can load or draw it, so the detail of the
    // others only has to be dropped when the page becomes fresh here, or above for masked pages)
    for (auto &t : m_surfaces)
        if (t.get() != &s && t->span.intersects(fresh))
        {
            t->stale |= fresh & t->span;
            if (scaled && fullWrite)
                t->detail.remove(fresh);
        }
}

void GSHwBackend::PrepareGpuReadLocked(const PageSet &pages)
{
    bool owned = false;
    pages.forEach([&](uint32_t p) { if (m_owner[p]) owned = true; });
    if (owned)
        pages.forEach([&](uint32_t p)
                      {
                          if (m_owner[p])
                              WritebackLocked(*m_owner[p]);
                      });
    UploadPagesLocked(pages);
}

void GSHwBackend::PrepareCpuReadLocked(const PageSet &pages) const
{
    auto *self = const_cast<GSHwBackend *>(this);
    if (!gpuActive())
        return;
    bool owned = false;
    pages.forEach([&](uint32_t p) { if (m_owner[p]) owned = true; });
    if (owned)
        pages.forEach([&](uint32_t p)
                      {
                          if (m_owner[p])
                              self->WritebackLocked(*m_owner[p]);
                      });
    const PageSet todo = pages & m_gpuNewer;
    if (!todo.any())
        return;
    self->FlushBatchLocked();
    self->EndPassLocked();
    std::vector<gs_rhi::ByteRange> ranges;
    uint32_t n = 0;
    todo.forEachRun([&](uint32_t first, uint32_t count)
                    {
                        ranges.push_back({first * kPageBytes, count * kPageBytes});
                        n += count;
                    });
    m_device->ReadBuffer(*m_vramBuffer, ranges.data(), ranges.size(), m_vram);
    ++m_stats.readbacks;
    m_stats.readbackPages += n;
    m_gpuNewer.remove(todo);
    self->m_reference.TextureFlush(); // its page cache may hold old bytes
}

void GSHwBackend::PrepareCpuWriteLocked(const PageSet &pages, const PageSet *fully)
{
    if (!gpuActive())
        return;
    if (fully && fully->any())
    {
        // Pages overwritten completely: no need to bring their GPU data back.
        const PageSet partial = pages - *fully;
        fully->forEach([&](uint32_t p)
                       {
                           Surface *o = m_owner[p];
                           if (!o)
                               return;
                           // other dirty pages of the owner stay; this one is dropped
                           if (m_key.color == o || m_key.depth == o)
                               FlushBatchLocked();
                           PageSet one;
                           one.set(p);
                           o->dirty.remove(one);
                           ++m_srcGen;
                           m_owner[p] = nullptr;
                       });
        m_gpuNewer.remove(*fully);
        PrepareCpuReadLocked(partial);
        return;
    }
    PrepareCpuReadLocked(pages);
}

void GSHwBackend::FinishCpuWriteLocked(const PageSet &pages)
{
    if (!gpuActive() || !pages.any())
        return;
    BumpPages(pages);
    m_cpuNewer |= pages;
    for (auto &t : m_surfaces)
        if (t->span.intersects(pages))
        {
            t->stale |= pages & t->span;
            if (t->detail.intersects(pages))
            {
                t->detail.remove(pages); // CPU data: a reload must not keep old texels
                ++m_srcGen;
            }
        }
}

void GSHwBackend::SyncAllToCpuLocked() const
{
    if (!gpuActive())
        return;
    PageSet all;
    all.setAll();
    PrepareCpuReadLocked(all);
}

// ---------------------------------------------------------------------------------------------
// CLUT
// ---------------------------------------------------------------------------------------------

void GSHwBackend::LoadClutMirrorLocked(const GSTex0Reg &tex0, const GSTexClutReg &texclut)
{
    const bool fourBit = IsFourBit(tex0.psm);
    const bool sixteenBit = tex0.cpsm == GS_PSM_CT16 || tex0.cpsm == GS_PSM_CT16S;
    const bool thirtyTwoBit = tex0.cpsm == GS_PSM_CT32 || tex0.cpsm == GS_PSM_CT24;
    if (!sixteenBit && !thirtyTwoBit)
        return;
    // inlined GSMem reads (this runs ~750 times per frame in the 3D scene)
    const auto &t32 = GSMem::GetPageTableC32();
    const auto &t16 = GSMem::GetPageTableC16();
    const auto &t16s = GSMem::GetPageTableC16S();
    const uint32_t cpsm = tex0.cpsm;
    auto read = [&](uint8_t *mem, uint32_t bp, uint32_t bw, uint32_t x, uint32_t y) -> uint32_t
    {
        switch (cpsm)
        {
        case GS_PSM_CT32: return GSMem::PixelStorageTraits<GSMem::C32>::Read(t32, mem, bp, bw, x, y);
        case GS_PSM_CT24: return GSMem::PixelStorageTraits<GSMem::C24>::Read(t32, mem, bp, bw, x, y);
        case GS_PSM_CT16: return GSMem::PixelStorageTraits<GSMem::C16>::Read(t16, mem, bp, bw, x, y);
        default: return GSMem::PixelStorageTraits<GSMem::C16S>::Read(t16s, mem, bp, bw, x, y);
        }
    };
    const uint32_t entryCount = fourBit ? 16u : 256u;
    const uint32_t csaMask = sixteenBit ? 0x1Fu : 0x0Fu;
    const uint32_t destinationBase = (static_cast<uint32_t>(tex0.csa) & csaMask) << 4u;
    const bool loadCsm1Suffix = tex0.csm == 0u && thirtyTwoBit && !fourBit;
    const uint32_t firstEntry = loadCsm1Suffix ? destinationBase : 0u;
    for (uint32_t entry = firstEntry; entry < entryCount; ++entry)
    {
        uint32_t sx = 0u, sy = 0u, sw = 1u;
        if (tex0.csm == 0u)
        {
            const uint32_t si = (entry & ~0x18u) | ((entry & 0x08u) << 1u) | ((entry & 0x10u) >> 1u);
            sx = si & 0x0Fu;
            sy = si >> 4u;
        }
        else
        {
            sw = texclut.cbw != 0u ? static_cast<uint32_t>(texclut.cbw) : 1u;
            sx = (static_cast<uint32_t>(texclut.cou) << 4u) + entry;
            sy = static_cast<uint32_t>(texclut.cov);
        }
        const uint32_t raw = read(m_vram, tex0.cbp, sw, sx, sy);
        const uint32_t dst = (loadCsm1Suffix ? entry : destinationBase + entry) & (sixteenBit ? 0x1FFu : 0x0FFu);
        if (sixteenBit)
            m_clut[dst] = static_cast<uint16_t>(raw);
        else
        {
            m_clut[dst] = static_cast<uint16_t>(raw & 0xFFFFu);
            m_clut[dst + 256u] = static_cast<uint16_t>(raw >> 16u);
        }
    }
    m_clutChanged = true;
}

uint32_t GSHwBackend::ClutSlotLocked()
{
    if (!m_clutChanged)
        return m_clutSlot;
    if (m_clutCursor >= kClutSlots)
    {
        FlushBatchLocked(); // the ring wraps: nothing pending may still use an old slot
        m_clutCursor = 0;
    }
    // No EndPass: UpdateBuffer is legal inside a pass (gs_rhi_hw.h); a fresh slot is not read by
    // anything already submitted. Ending the pass here cost one BeginPass per CLUT change.
    m_clutSlot = m_clutCursor++;
    m_device->UpdateBuffer(*m_clutBuffer, m_clutSlot * kClutSlotWords * 4u, m_clut.data(), kClutSlotWords * 4u);
    m_clutChanged = false;
    return m_clutSlot;
}

void GSHwBackend::LoadClut(const GSTex0Reg &tex0, const GSTexClutReg &texclut)
{
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    if (!m_vram || !IsClutPsm(tex0.psm))
        return;
    bool load = false;
    switch (tex0.cld)
    {
    case 1u: load = true; break;
    case 2u: m_clutCbp[0] = tex0.cbp; load = true; break;
    case 3u: m_clutCbp[1] = tex0.cbp; load = true; break;
    case 4u: load = m_clutCbp[0] != tex0.cbp; m_clutCbp[0] = tex0.cbp; break;
    case 5u: load = m_clutCbp[1] != tex0.cbp; m_clutCbp[1] = tex0.cbp; break;
    default: break;
    }
    if (!load)
    {
        m_reference.LoadClut(tex0, texclut);
        return;
    }
    ++m_stats.clutLoads;
    PageSet pages;
    if (tex0.csm == 0u)
        AddPages(pages, tex0.cpsm, tex0.cbp, 1u, 0, 0, 15, 15);
    else
        AddPages(pages, tex0.cpsm, tex0.cbp, texclut.cbw != 0u ? texclut.cbw : 1u, texclut.cou * 16, texclut.cov,
                 texclut.cou * 16 + 255, texclut.cov);
    // Same load as the previous one (same registers and CLD) from unchanged pages: the mirror and the
    // reference CLUT already hold exactly this result (versions only grow, so equal sums = equal versions).
    ClutLoadKey key{};
    key.a = static_cast<uint64_t>(tex0.cbp) | (static_cast<uint64_t>(tex0.cpsm) << 16) | (static_cast<uint64_t>(tex0.csm) << 24) |
            (static_cast<uint64_t>(tex0.csa) << 32) | (static_cast<uint64_t>(tex0.cld) << 40) | (static_cast<uint64_t>(tex0.psm) << 48);
    key.b = static_cast<uint64_t>(texclut.cbw) | (static_cast<uint64_t>(texclut.cou) << 16) | (static_cast<uint64_t>(texclut.cov) << 32);
    pages.forEach([&](uint32_t p) { key.ver += m_pageVer[p]; });
    key.valid = true;
    if (gpuActive() && m_lastClutLoad.valid && m_lastClutLoad.a == key.a && m_lastClutLoad.b == key.b && m_lastClutLoad.ver == key.ver)
    {
        ++m_stats.clutSkipped;
        return;
    }
    m_lastClutLoad = key;
    if (gpuActive())
    {
        // Skip the readback of GPU-newer pages whose CLUT blocks were written by a patched upload
        // (the CPU copy of those blocks is current; typical: CLUT uploaded next to rendered data).
        bool anyGpu = false;
        pages.forEach([&](uint32_t p) { anyGpu = anyGpu || m_gpuNewer.test(p); });
        if (anyGpu)
        {
            std::array<uint32_t, kPageCount> need{};
            const bool fourBit = IsFourBit(tex0.psm);
            const uint32_t bw = tex0.csm == 0u ? 1u : (texclut.cbw != 0u ? texclut.cbw : 1u);
            const uint32_t x0 = tex0.csm == 0u ? 0u : texclut.cou * 16u, y0 = tex0.csm == 0u ? 0u : texclut.cov;
            const uint32_t w = tex0.csm == 0u ? (fourBit ? 8u : 16u) : (fourBit ? 16u : 256u);
            const uint32_t h = tex0.csm == 0u ? (fourBit ? 2u : 16u) : 1u;
            bool known = true;
            switch (tex0.cpsm)
            {
            case GS_PSM_CT32: case GS_PSM_CT24: RectBlocks<GSMem::C32>(GSMem::GetPageTableC32(), tex0.cbp, bw, x0, y0, w, h, need.data()); break;
            case GS_PSM_CT16: RectBlocks<GSMem::C16>(GSMem::GetPageTableC16(), tex0.cbp, bw, x0, y0, w, h, need.data()); break;
            case GS_PSM_CT16S: RectBlocks<GSMem::C16S>(GSMem::GetPageTableC16S(), tex0.cbp, bw, x0, y0, w, h, need.data()); break;
            default: known = false; break;
            }
            if (known)
            {
                PageSet filtered;
                pages.forEach([&](uint32_t p)
                              {
                                  if (m_owner[p] || (m_gpuNewer.test(p) && (need[p] & ~m_cpuValid[p]) != 0u))
                                      filtered.set(p);
                              });
                if (!(filtered == pages))
                    ++m_stats.clutNoReadback;
                pages = filtered;
            }
        }
        PrepareCpuReadLocked(pages);
    }
    LoadClutMirrorLocked(tex0, texclut);
    m_reference.LoadClut(tex0, texclut);
}

// ---------------------------------------------------------------------------------------------
// Drawing
// ---------------------------------------------------------------------------------------------

static void PrimitivePages(const GSPrimitiveBatch &batch, GSHwBackend::PageSet &write, GSHwBackend::PageSet &read)
{
    const GSDrawState &st = batch.state;
    const GSContext &ctx = st.context;
    const uint32_t fbw = std::max<uint32_t>(ctx.frame.fbw, 1u);
    int sx0 = ctx.scissor.x0, sy0 = ctx.scissor.y0, sx1 = ctx.scissor.x1, sy1 = ctx.scissor.y1;
    // Only the primitive's bounding box (with a 1-pixel margin), not the whole scissor: the CPU
    // fallback then synchronises (readback) only the pages it can touch.
    const uint32_t n = std::min<uint32_t>(batch.vertexCount, 3u);
    if (n != 0u)
    {
        const float ofx = static_cast<float>(ctx.xyoffset.ofx >> 4), ofy = static_cast<float>(ctx.xyoffset.ofy >> 4);
        float x0 = 1e30f, y0 = 1e30f, x1 = -1e30f, y1 = -1e30f;
        for (uint32_t i = 0; i < n; ++i)
        {
            x0 = std::min(x0, batch.vertices[i].x - ofx); x1 = std::max(x1, batch.vertices[i].x - ofx);
            y0 = std::min(y0, batch.vertices[i].y - ofy); y1 = std::max(y1, batch.vertices[i].y - ofy);
        }
        if (std::isfinite(x0) && std::isfinite(x1) && std::isfinite(y0) && std::isfinite(y1) && x1 - x0 < 4096.0f && y1 - y0 < 4096.0f)
        {
            sx0 = std::max(sx0, static_cast<int>(std::floor(x0)) - 1);
            sy0 = std::max(sy0, static_cast<int>(std::floor(y0)) - 1);
            sx1 = std::min(sx1, static_cast<int>(std::ceil(x1)) + 1);
            sy1 = std::min(sy1, static_cast<int>(std::ceil(y1)) + 1);
        }
    }
    if (sx1 >= sx0 && sy1 >= sy0)
    {
        AddPages(write, ctx.frame.psm, GSInternal::framePageBaseToBlock(ctx.frame.fbp), fbw, sx0, sy0, sx1, sy1);
        AddPages(write, ctx.zbuf.psm, GSInternal::framePageBaseToBlock(ctx.zbuf.zbp), fbw, sx0, sy0, sx1, sy1);
    }
    if (st.prim.tme)
    {
        // whole texture as the wrap modes can address it (same bound as the GPU path when unbounded)
        const int texW = std::max<int>(st.textureWidth, 1), texH = std::max<int>(st.textureHeight, 1);
        const uint64_t clamp = ctx.clamp;
        const uint32_t wrapU = static_cast<uint32_t>(clamp & 3u), wrapV = static_cast<uint32_t>((clamp >> 2) & 3u);
        const uint32_t minU = static_cast<uint32_t>((clamp >> 4) & 0x3FFu), maxU = static_cast<uint32_t>((clamp >> 14) & 0x3FFu);
        const uint32_t minV = static_cast<uint32_t>((clamp >> 24) & 0x3FFu), maxV = static_cast<uint32_t>((clamp >> 34) & 0x3FFu);
        const int u1 = (wrapU >= 2u) ? std::max(texW - 1, static_cast<int>(wrapU == 2u ? maxU : (minU | maxU))) : texW - 1;
        const int v1 = (wrapV >= 2u) ? std::max(texH - 1, static_cast<int>(wrapV == 2u ? maxV : (minV | maxV))) : texH - 1;
        AddPages(read, ctx.tex0.psm, ctx.tex0.tbp0, ctx.tex0.tbw, 0, 0, u1, v1);
    }
}

void GSHwBackend::SubmitCpuLocked(const GSPrimitiveBatch &batch)
{
    if (m_refCacheStale)
    {
        m_reference.TextureFlush(); // fast uploads wrote m_vram behind its texture page cache
        m_refCacheStale = false;
    }
    if (gpuActive())
    {
        PageSet write, read;
        PrimitivePages(batch, write, read);
        PrepareCpuReadLocked(read);
        PrepareCpuWriteLocked(write, nullptr);
        m_reference.Submit(batch);
        FinishCpuWriteLocked(write);
    }
    else
        m_reference.Submit(batch);
    ++m_stats.cpuPrims;
}

void GSHwBackend::Submit(const GSPrimitiveBatch &batch)
{
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    if (!m_deviceAttempted && m_options.headless)
        EnsureDeviceLocked();
    if (!m_vram || batch.vertexCount == 0u)
        return;
    if (!gpuActive() || !SubmitGpuLocked(batch))
        SubmitCpuLocked(batch);
}

bool GSHwBackend::SubmitGpuLocked(const GSPrimitiveBatch &batch)
{
    const GSDrawState &st = batch.state;
    const GSContext &ctx = st.context;
    const GSPrimType type = st.prim.type;
    const bool sprite = type == GS_PRIM_SPRITE;
    const bool lineOrPoint = type == GS_PRIM_POINT || type == GS_PRIM_LINE || type == GS_PRIM_LINESTRIP;
    if (!sprite && !lineOrPoint && type != GS_PRIM_TRIANGLE && type != GS_PRIM_TRISTRIP && type != GS_PRIM_TRIFAN)
        return ++m_stats.cpuWhy[0], false;
    if (lineOrPoint && st.prim.tme)
    {
        // the reference rasterizer draws lines and points untextured (WritePixel with the vertex color)
        GSPrimitiveBatch flat = batch;
        flat.state.prim.tme = 0;
        return SubmitGpuLocked(flat);
    }
    const uint64_t test = ctx.test;
    const uint32_t ztst = static_cast<uint32_t>((test >> 17) & 3u);
    if (ztst == 0u)
    {
        ++m_stats.skipped; ++m_stats.skipWhy[0];
        return true;
    }
    const uint32_t fpsm = ctx.frame.psm, zpsm = ctx.zbuf.psm;
    if (!IsFramePsm(fpsm))
        return ++m_stats.cpuWhy[1], false;
    if ((test >> 14) & 1u)
        ++m_stats.date; // destination alpha test: not emulated
    const bool zUsed = ztst >= 2u || !ctx.zbuf.zmask;
    if (zUsed && !IsDepthPsm(zpsm))
        return ++m_stats.cpuWhy[2], false;
    if (st.prim.tme && !ReadFuncFor(ctx.tex0.psm))
        return ++m_stats.cpuWhy[3], false;

    const int ofx = ctx.xyoffset.ofx >> 4, ofy = ctx.xyoffset.ofy >> 4;
    const int texW = std::max<int>(st.textureWidth, 1), texH = std::max<int>(st.textureHeight, 1);
    HwVertex v[6]{};
    uint32_t vcount = 0;
    int bx0, by0, bx1, by1; // pixel bbox clipped to the scissor (inclusive)
    float su[2] = {}, sv[2] = {}; // sprite texel range
    float tightU[2] = {}, tightV[2] = {}; // sprite UV at the first/last covered pixel (GS value)
    float tightDt[2] = {};                // texels per pixel along u, v
    bool haveTight = false;
    if (sprite)
    {
        const GSVertex &a = batch.vertices[0];
        const GSVertex &b = batch.vertices[1];
        int x0 = static_cast<int>(std::ceil(a.x)) - ofx, y0 = static_cast<int>(std::ceil(a.y)) - ofy;
        int x1 = static_cast<int>(std::ceil(b.x)) - ofx, y1 = static_cast<int>(std::ceil(b.y)) - ofy;
        if (x0 > x1) { std::swap(x0, x1); }
        if (y0 > y1) { std::swap(y0, y1); }
        const int spanX = std::max(1, x1 - x0), spanY = std::max(1, y1 - y0);
        bx0 = std::max<int>(x0, ctx.scissor.x0);
        by0 = std::max<int>(y0, ctx.scissor.y0);
        bx1 = std::min<int>(x0 + spanX - 1, ctx.scissor.x1);
        by1 = std::min<int>(y0 + spanY - 1, ctx.scissor.y1);
        if (bx1 < bx0 || by1 < by0)
        {
            ++m_stats.skipped; ++m_stats.skipWhy[1];
            return true;
        }
        const uint32_t rgba = PackRgba(b);
        const uint32_t z = static_cast<uint32_t>(b.z);
        const float fog = static_cast<float>(b.fog);
        const float X0 = static_cast<float>(x0), Y0 = static_cast<float>(y0);
        const float X1 = static_cast<float>(x0 + spanX), Y1 = static_cast<float>(y0 + spanY);
        // The quad edges sit on integer pixel boundaries and D3D interpolates at pixel centres (X + 0.5),
        // while the GS evaluates the sprite UV at the integer pixel coordinate (gs_sprite_uv.h): give each
        // corner the GS value half a pixel earlier so the centre of pixel X gets t(X).
        float u0f = 0, v0f = 0, u1f = 0, v1f = 0;
        if (st.prim.tme)
        {
            const GSSpriteTexMap map = gsSpriteTexMap(batch, texW, texH);
            u0f = map.u.t0 + map.u.dt * (X0 - 0.5f);
            u1f = map.u.t0 + map.u.dt * (X1 - 0.5f);
            v0f = map.v.t0 + map.v.dt * (Y0 - 0.5f);
            v1f = map.v.t0 + map.v.dt * (Y1 - 0.5f);
            tightU[0] = map.u.At(bx0);
            tightU[1] = map.u.At(bx1);
            tightV[0] = map.v.At(by0);
            tightV[1] = map.v.At(by1);
            tightDt[0] = map.u.dt;
            tightDt[1] = map.v.dt;
            haveTight = true;
        }
        auto corner = [&](HwVertex &o, float x, float y, float s, float t)
        {
            o.x = x; o.y = y; o.z = z; o.rgba = rgba; o.s = s; o.t = t; o.q = 1.0f; o.fog = fog;
        };
        corner(v[0], X0, Y0, u0f, v0f);
        corner(v[1], X1, Y0, u1f, v0f);
        corner(v[2], X0, Y1, u0f, v1f);
        corner(v[3], X1, Y0, u1f, v0f);
        corner(v[4], X1, Y1, u1f, v1f);
        corner(v[5], X0, Y1, u0f, v1f);
        vcount = 6;
        su[0] = std::min(u0f, u1f); su[1] = std::max(u0f, u1f);
        sv[0] = std::min(v0f, v1f); sv[1] = std::max(v0f, v1f);
    }
    else if (lineOrPoint)
    {
        // Lines/points as 1-pixel-wide quads over the integer pixels the reference touches
        // (Bresenham with both endpoints included; coordinates truncated like GSCpuBackend::DrawLine).
        const uint32_t n = type == GS_PRIM_POINT ? 1u : 2u;
        int ix[2], iy[2];
        HwVertex src[2]{};
        const uint32_t flat = PackRgba(batch.vertices[n - 1u]);
        for (uint32_t i = 0; i < n; ++i)
        {
            const GSVertex &s = batch.vertices[i];
            ix[i] = static_cast<int>(s.x) - ofx;
            iy[i] = static_cast<int>(s.y) - ofy;
            src[i].z = s.z >= 4294967295.0 ? 0xFFFFFFFFu : static_cast<uint32_t>(std::max(s.z, 0.0));
            src[i].rgba = st.prim.iip ? PackRgba(s) : flat;
            src[i].q = 1.0f;
            src[i].fog = static_cast<float>(s.fog);
        }
        if (n == 1u)
        {
            ix[1] = ix[0]; iy[1] = iy[0];
            src[1] = src[0];
        }
        bx0 = std::max<int>(std::min(ix[0], ix[1]), ctx.scissor.x0);
        bx1 = std::min<int>(std::max(ix[0], ix[1]), ctx.scissor.x1);
        by0 = std::max<int>(std::min(iy[0], iy[1]), ctx.scissor.y0);
        by1 = std::min<int>(std::max(iy[0], iy[1]), ctx.scissor.y1);
        if (bx1 < bx0 || by1 < by0)
        {
            ++m_stats.skipped; ++m_stats.skipWhy[3];
            return true;
        }
        const bool xMajor = std::abs(ix[1] - ix[0]) >= std::abs(iy[1] - iy[0]);
        const int a = xMajor ? (ix[0] <= ix[1] ? 0 : 1) : (iy[0] <= iy[1] ? 0 : 1);
        const int b = 1 - a;
        auto put = [&](HwVertex &o, const HwVertex &from, float x, float y)
        {
            o = from;
            o.x = x;
            o.y = y;
        };
        const float ax = static_cast<float>(ix[a]), ay = static_cast<float>(iy[a]);
        const float bx = static_cast<float>(ix[b]), by = static_cast<float>(iy[b]);
        if (xMajor)
        {
            // pixel rows centred on the line: [y, y+1) at each end, x from a to b inclusive
            put(v[0], src[a], ax, ay);
            put(v[1], src[b], bx + 1.0f, by);
            put(v[2], src[a], ax, ay + 1.0f);
            put(v[3], src[b], bx + 1.0f, by);
            put(v[4], src[b], bx + 1.0f, by + 1.0f);
            put(v[5], src[a], ax, ay + 1.0f);
        }
        else
        {
            put(v[0], src[a], ax, ay);
            put(v[1], src[a], ax + 1.0f, ay);
            put(v[2], src[b], bx, by + 1.0f);
            put(v[3], src[a], ax + 1.0f, ay);
            put(v[4], src[b], bx + 1.0f, by + 1.0f);
            put(v[5], src[b], bx, by + 1.0f);
        }
        vcount = 6;
    }
    else
    {
        float fx[3], fy[3];
        for (int i = 0; i < 3; ++i)
        {
            fx[i] = batch.vertices[i].x - static_cast<float>(ofx);
            fy[i] = batch.vertices[i].y - static_cast<float>(ofy);
        }
        const float denom = (fx[0] - fx[2]) * (fy[1] - fy[2]) + (fy[0] - fy[2]) * (fx[2] - fx[1]);
        if (std::fabs(denom) < 0.001f)
        {
            ++m_stats.skipped; ++m_stats.skipWhy[2];
            return true;
        }
        bx0 = std::max<int>(static_cast<int>(std::floor(std::min({fx[0], fx[1], fx[2]}))), ctx.scissor.x0);
        bx1 = std::min<int>(static_cast<int>(std::ceil(std::max({fx[0], fx[1], fx[2]}))), ctx.scissor.x1);
        by0 = std::max<int>(static_cast<int>(std::floor(std::min({fy[0], fy[1], fy[2]}))), ctx.scissor.y0);
        by1 = std::min<int>(static_cast<int>(std::ceil(std::max({fy[0], fy[1], fy[2]}))), ctx.scissor.y1);
        if (bx1 < bx0 || by1 < by0)
        {
            ++m_stats.skipped; ++m_stats.skipWhy[3];
            return true;
        }
        const uint32_t flat = PackRgba(batch.vertices[2]);
        for (int i = 0; i < 3; ++i)
        {
            const GSVertex &s = batch.vertices[i];
            HwVertex &o = v[i];
            o.x = fx[i];
            o.y = fy[i];
            o.z = s.z >= 4294967295.0 ? 0xFFFFFFFFu : static_cast<uint32_t>(std::max(s.z, 0.0));
            o.rgba = st.prim.iip ? PackRgba(s) : flat;
            if (st.prim.fst)
            {
                o.s = static_cast<float>(s.u) / 16.0f;
                o.t = static_cast<float>(s.v) / 16.0f;
                o.q = 1.0f;
            }
            else
            {
                o.s = s.s;
                o.t = s.t;
                o.q = s.q;
            }
            o.fog = static_cast<float>(s.fog);
        }
        vcount = 3;
    }

    // ---- state ----
    BatchKey key{};
    DrawConstants &dc = key.constants;
    uint32_t flags = 0;

    // frame write mask
    uint8_t mask = gs_rhi::MaskRGBA;
    uint32_t bitMask = 0; // FBMSK bits of partially masked channels (done in the shader against a copy of the target)
    {
        const uint32_t fbmsk = ctx.frame.fbmsk;
        for (int ch = 0; ch < 4; ++ch)
        {
            const uint32_t m = (fbmsk >> (ch * 8)) & 0xFFu;
            if (m == 0xFFu)
                mask &= static_cast<uint8_t>(~(1u << ch));
            else if (m != 0u)
            {
                // bit-level mask (texture shuffles): the blender cannot do it. Without alpha blending
                // the shader merges (src & ~m) | (dst & m) with a pre-primitive copy of the target;
                // with blending it stays exact on the CPU.
                ++m_stats.partialMask;
                if (st.prim.abe)
                    return ++m_stats.cpuWhy[4], false;
                bitMask |= m << (ch * 8);
            }
        }
        if (fpsm == GS_PSM_CT24)
            mask &= static_cast<uint8_t>(~gs_rhi::MaskA);
    }
    // alpha test → pass modes
    const bool ate = (test & 1u) != 0u;
    const uint32_t atst = static_cast<uint32_t>((test >> 1) & 7u), aref = static_cast<uint32_t>((test >> 4) & 0xFFu);
    const uint32_t afail = static_cast<uint32_t>((test >> 12) & 3u);
    gs_rhi::DepthDesc depth{};
    depth.test = ztst >= 2u;
    depth.compare = ztst == 2u ? gs_rhi::CompareOp::GreaterEqual : (ztst == 3u ? gs_rhi::CompareOp::Greater : gs_rhi::CompareOp::Always);
    depth.write = !ctx.zbuf.zmask;
    uint32_t amode = 0;
    bool second = false;
    uint8_t mask2 = mask;
    bool zwrite2 = depth.write;
    if (ate && atst != 1u)
    {
        if (atst == 0u)
        {
            // never passes: the fail branch is the whole primitive
            switch (afail)
            {
            case 0u: ++m_stats.skipped; ++m_stats.skipWhy[4]; return true;
            case 1u: depth.write = false; break;
            case 2u: mask = 0; break;
            default: depth.write = false; mask &= gs_rhi::MaskR | gs_rhi::MaskG | gs_rhi::MaskB; break;
            }
        }
        else
        {
            amode = 1u; // discard failing pixels
            switch (afail)
            {
            case 0u: break;
            case 1u: second = true; zwrite2 = false; break;
            case 2u: second = true; mask2 = 0; break;
            default: second = true; zwrite2 = false; mask2 = mask & (gs_rhi::MaskR | gs_rhi::MaskG | gs_rhi::MaskB); break;
            }
            if (second && ((mask2 == 0 && !zwrite2) || (afail == 1u && !depth.write) ||
                           (afail == 3u && !depth.write && mask2 == mask)))
            {
                // the fail branch writes the same as the pass branch: no alpha test at all
                if (afail == 1u || afail == 3u)
                {
                    second = false;
                    amode = 0u;
                }
            }
        }
    }
    if (mask == 0 && !(zUsed && depth.write) && !second)
    {
        ++m_stats.skipped; ++m_stats.skipWhy[5];
        return true;
    }

    gs_rhi::BlendDesc blend{};
    blend.writeMask = mask;
    uint32_t blendBits = 0;
    bool inexactBlend = false;
    if (st.prim.abe)
    {
        if (st.pabe)
            ++m_stats.pabe;
        if (!MapBlend(ctx.alpha, fpsm == GS_PSM_CT24, blend, blendBits))
            inexactBlend = true; // exact in the shader below when t0 is free, else approximated
        if ((st.colclamp & 1u) == 0u)
        {
            inexactBlend = true; // COLCLAMP = 0 wraps: only the shader blend can keep the low 8 bits
            ++m_stats.colorWrap;
        }

        blend.writeMask = mask;
        flags |= F_BLEND;
        key.blendFix = static_cast<uint32_t>((ctx.alpha >> 32) & 0xFFu);
    }
    if (st.prim.fge)
        flags |= F_FGE;
    if ((ctx.fba & 1u) && fpsm != GS_PSM_CT24)
        flags |= F_FBA;

    // ---- targets ----
    const uint32_t fbw = std::max<uint32_t>(ctx.frame.fbw, 1u);
    const uint32_t fbBlock = GSInternal::framePageBaseToBlock(ctx.frame.fbp);
    const uint32_t zBlock = GSInternal::framePageBaseToBlock(ctx.zbuf.zbp);
    if (bx1 >= static_cast<int>(std::min<uint32_t>(fbw * 64u, 2048u)) || by1 >= static_cast<int>(kSurfaceRows))
    {
        // outside what the targets hold: clamp (the GS wraps; rare)
        bx1 = std::min<int>(bx1, static_cast<int>(std::min<uint32_t>(fbw * 64u, 2048u)) - 1);
        by1 = std::min<int>(by1, static_cast<int>(kSurfaceRows) - 1);
        if (bx1 < bx0 || by1 < by0)
        {
            ++m_stats.skipped; ++m_stats.skipWhy[6];
            return true;
        }
    }
    Surface *color = GetSurfaceLocked(fbBlock, fbw, static_cast<uint8_t>(fpsm), false, by1 + 1);
    Surface *zs = zUsed ? GetSurfaceLocked(zBlock, fbw, static_cast<uint8_t>(zpsm), true, by1 + 1) : nullptr;
    if (!color || (zUsed && !zs))
        return false;

    PageSet framePages, zPages;
    AddPages(framePages, fpsm, fbBlock, fbw, bx0, by0, bx1, by1);
    if (zs)
        AddPages(zPages, zpsm, zBlock, fbw, bx0, by0, bx1, by1);

    auto feedbackOf = [&](Surface *rt) -> Surface * { return FeedbackLocked(*rt); };

    // ---- texture source ----
    Surface *source = nullptr;
    if (st.prim.tme)
    {
        const GSTex0Reg &t = ctx.tex0;
        flags |= F_TME;
        if (st.linearFilter)
            flags |= F_LINEAR;
        if (sprite)
            flags |= (m_options.scale > 1u ? F_SPRITE : 0u) | (st.prim.fst ? F_UVROUND : 0u);
        else
            flags |= st.prim.fst ? F_UVTRUNC : F_STQ;
        const uint64_t clamp = ctx.clamp;
        const uint32_t wrapU = static_cast<uint32_t>(clamp & 3u), wrapV = static_cast<uint32_t>((clamp >> 2) & 3u);
        const uint32_t minU = static_cast<uint32_t>((clamp >> 4) & 0x3FFu), maxU = static_cast<uint32_t>((clamp >> 14) & 0x3FFu);
        const uint32_t minV = static_cast<uint32_t>((clamp >> 24) & 0x3FFu), maxV = static_cast<uint32_t>((clamp >> 34) & 0x3FFu);
        dc.tex0[0] = t.tbp0;
        dc.tex0[1] = static_cast<uint32_t>(t.tbw) | (static_cast<uint32_t>(t.psm) << 8) | (static_cast<uint32_t>(t.cpsm) << 16) |
                     (static_cast<uint32_t>(t.csm) << 24);
        dc.tex0[2] = static_cast<uint32_t>(texW & 0xFFFF) | (static_cast<uint32_t>(texH & 0xFFFF) << 16);
        dc.tex0[3] = wrapU | (wrapV << 2) | (minU << 4) | (maxU << 14);
        dc.tex1[0] = minV | (maxV << 10);
        dc.tex1[1] = static_cast<uint32_t>(t.tcc) | (static_cast<uint32_t>(t.tfx) << 8) | (static_cast<uint32_t>(t.csa) << 16);
        dc.tex1[2] = static_cast<uint32_t>(st.texa.ta0) | (static_cast<uint32_t>(st.texa.ta1) << 8) | (st.texa.aem ? (1u << 16) : 0u);

        // texel range (same reasoning as gs_gpu_backend.cpp)
        int u0r = 0, v0r = 0;
        int u1r = (wrapU >= 2u) ? std::max(texW - 1, static_cast<int>(wrapU == 2u ? maxU : (minU | maxU))) : texW - 1;
        int v1r = (wrapV >= 2u) ? std::max(texH - 1, static_cast<int>(wrapV == 2u ? maxV : (minV | maxV))) : texH - 1;
        float lo[2] = {1e30f, 1e30f}, hi[2] = {-1e30f, -1e30f};
        bool bounded = true;
        auto extend = [&](float u, float vv)
        {
            if (!std::isfinite(u) || !std::isfinite(vv))
                bounded = false;
            lo[0] = std::min(lo[0], u); hi[0] = std::max(hi[0], u);
            lo[1] = std::min(lo[1], vv); hi[1] = std::max(hi[1], vv);
        };
        if (sprite)
        {
            extend(su[0], sv[0]);
            extend(su[1], sv[1]);
        }
        else
            for (int i = 0; i < 3; ++i)
            {
                const GSVertex &s = batch.vertices[i];
                if (st.prim.fst)
                    extend(static_cast<float>(s.u) / 16.0f, static_cast<float>(s.v) / 16.0f);
                else if (s.q > 1.0e-8f)
                    extend(s.s / s.q * static_cast<float>(texW), s.t / s.q * static_cast<float>(texH));
                else
                    bounded = false;
            }
        auto wrappedRange = [](int c0, int c1, int size, uint32_t mode, uint32_t rmin, uint32_t rmax, int &out0, int &out1)
        {
            switch (mode)
            {
            case 0u:
                if (c0 < 0 || c1 >= size)
                    return false;
                out0 = c0; out1 = c1;
                return true;
            case 1u:
                out0 = std::clamp(c0, 0, size - 1); out1 = std::clamp(c1, 0, size - 1);
                return true;
            case 2u:
                out0 = std::min(std::max(c0, static_cast<int>(rmin)), static_cast<int>(rmax));
                out1 = std::min(std::max(c1, static_cast<int>(rmin)), static_cast<int>(rmax));
                if (out0 > out1)
                    std::swap(out0, out1);
                return true;
            default:
            {
                if (c0 < 0)
                    return false;
                uint32_t span = 1u;
                while (span <= static_cast<uint32_t>(c1))
                    span <<= 1;
                out0 = static_cast<int>(rmax);
                out1 = static_cast<int>(std::min((span - 1u) | rmax, rmin | rmax));
                return true;
            }
            }
        };
        if (bounded)
        {
            const int bu0 = static_cast<int>(std::floor(lo[0])) - 1, bu1 = static_cast<int>(std::ceil(hi[0])) + 1;
            const int bv0 = static_cast<int>(std::floor(lo[1])) - 1, bv1 = static_cast<int>(std::ceil(hi[1])) + 1;
            int a = 0, b = 0;
            if (wrappedRange(bu0, bu1, texW, wrapU, minU, maxU, a, b)) { u0r = a; u1r = b; }
            if (wrappedRange(bv0, bv1, texH, wrapV, minV, maxV, a, b)) { v0r = a; v1r = b; }
        }
        PageSet texPages;
        AddPages(texPages, t.psm, t.tbp0, t.tbw, u0r, v0r, u1r, v1r);

        // Render target with the same layout: sample it directly.
        uint8_t surfPsm = 0xFF;
        if (t.psm == GS_PSM_CT32 || t.psm == GS_PSM_CT24)
            surfPsm = GS_PSM_CT32;
        else if (t.psm == GS_PSM_CT16 || t.psm == GS_PSM_CT16S)
            surfPsm = t.psm;
        // Scale > 1: prefer render-target texels over the 1x write-back, except when t0 is needed by
        // the bit-mask merge or the shader blend (a target source would send those to the CPU / the
        // approximate blend).
        const bool scaled = m_options.scale > 1u && bitMask == 0u && !inexactBlend;
        // Texels that decide whether a render target can serve the texture. Scale > 1, sprite: the
        // texels read between the first and last covered pixel (GS values, rounded like F_UVROUND,
        // wrap applied) without the 1-texel margin of the range above:
        //  - point sampling reads floor(uv) (the shader takes the UV at the 1x pixel centre,
        //    F_SPRITE); a same-layout target (SnappedTap) also reads sub-texels of the neighbours a
        //    minified pixel covers: ceil(|dt|) - 1 more texels, one when magnified;
        //  - bilinear reads two taps around each fragment, up to (1 - 1/scale)/2 pixel from the 1x
        //    centre: on the scaled grid for a same-layout target (SampleTextureScaled), on the 1x grid
        //    otherwise.
        // The margin would push PSMT8 reads of the last page row into the next one (target growth into
        // the Z buffer and a reload per page) and, with REPEAT, wrap to the whole texture (the display
        // copy 0xA0 -> 0x000 then missed the target and read memory at 1x). Otherwise the conservative range.
        PageSet selPages = texPages, rePages = texPages;
        int selU1 = u1r, selV1 = v1r;
        if (scaled && haveTight)
        {
            auto snap = [&](float c) { return st.prim.fst ? std::floor(c * 16.0f + 0.5f) / 16.0f : c; };
            const float a0 = snap(std::min(tightU[0], tightU[1])), a1 = snap(std::max(tightU[0], tightU[1]));
            const float b0 = snap(std::min(tightV[0], tightV[1])), b1 = snap(std::max(tightV[0], tightV[1]));
            constexpr float kEps = 1.0f / 32.0f; // float error of the shader's UV
            const bool lin = st.linearFilter;
            const int sc = static_cast<int>(m_options.scale);
            const float spread = 0.5f - 0.5f / static_cast<float>(sc);
            auto floorDiv = [](int a, int b) { return a >= 0 ? a / b : -((-a + b - 1) / b); };
            auto toInt = [](float f) { return static_cast<int>(std::floor(f)); };
            // texel range [lo, hi] along one axis for GS values c0 <= c1 and dt texels per pixel
            auto axis = [&](float c0, float c1, float dt, bool onGrid, int ext, int &lo, int &hi)
            {
                if (!lin)
                {
                    lo = toInt(c0 - kEps) - ext;
                    hi = toInt(c1 + kEps) + ext;
                    return;
                }
                const float h = std::fabs(dt) * spread;
                if (onGrid)
                {
                    lo = floorDiv(toInt((c0 - h - kEps) * static_cast<float>(sc) - 0.5f), sc);
                    hi = floorDiv(toInt((c1 + h + kEps) * static_cast<float>(sc) - 0.5f) + 1, sc);
                }
                else
                {
                    lo = toInt(c0 - h - 0.5f - kEps);
                    hi = toInt(c1 + h - 0.5f + kEps) + 1;
                }
            };
            auto range = [&](bool onGrid, int extU, int extV, PageSet &out, int &u1, int &v1) -> bool
            {
                if (!std::isfinite(a0) || !std::isfinite(a1) || !std::isfinite(b0) || !std::isfinite(b1) ||
                    !std::isfinite(tightDt[0]) || !std::isfinite(tightDt[1]))
                    return false;
                int ulo = 0, uhi = 0, vlo = 0, vhi = 0, ta = 0, tb = 0, tc = 0, td = 0;
                axis(a0, a1, tightDt[0], onGrid, extU, ulo, uhi);
                axis(b0, b1, tightDt[1], onGrid, extV, vlo, vhi);
                if (!wrappedRange(ulo, uhi, texW, wrapU, minU, maxU, ta, tb) || !wrappedRange(vlo, vhi, texH, wrapV, minV, maxV, tc, td))
                    return false;
                out.clear();
                AddPages(out, t.psm, t.tbp0, t.tbw, ta, tc, tb, td);
                u1 = tb;
                v1 = td;
                return true;
            };
            auto ext = [&](float dt) { return lin ? 0 : (std::fabs(dt) < 1.0f ? 1 : static_cast<int>(std::ceil(std::fabs(dt))) - 1); };
            int ru1 = 0, rv1 = 0;
            if (!range(false, 0, 0, rePages, ru1, rv1))
                rePages = texPages;
            if (!range(true, ext(tightDt[0]), ext(tightDt[1]), selPages, selU1, selV1))
            {
                selPages = texPages;
                selU1 = u1r;
                selV1 = v1r;
            }
        }
        Surface *rt = nullptr;
        if (surfPsm != 0xFF && (t.tbp0 & 31u) == 0u)
        {
            rt = FindSurfaceLocked(t.tbp0, std::max<uint32_t>(t.tbw, 1u), surfPsm, false);
            if (!rt && surfPsm == GS_PSM_CT32)
                rt = FindSurfaceLocked(t.tbp0, std::max<uint32_t>(t.tbw, 1u), GS_PSM_CT24, false);
            // only worth it when the target has data the GPU copy lacks: newer pages, or (scale > 1)
            // texels at the internal resolution that the 1x write-back would drop
            const bool better = selPages.intersects(rt ? rt->dirty : PageSet{}) ||
                                (scaled && rt && rt->psm != GS_PSM_CT24 && selPages.intersects(rt->detail));
            // scale > 1: texel rows just past the rows drawn so far (one page row: e.g. the bilinear
            // margin of the copy to the display buffer) are loaded into the target instead of reading
            // it all at 1x; a range far past them (wrap modes) keeps the memory path
            if (rt && better && scaled && selV1 >= static_cast<int>(rt->usedRows) &&
                selV1 < static_cast<int>(std::min<uint32_t>(rt->usedRows + PageRows(rt->psm), rt->height)) &&
                selU1 < static_cast<int>(rt->width))
                GrowSurfaceLocked(*rt, selV1 + 1);
            if (rt && (!better || selU1 >= static_cast<int>(rt->width) || selV1 >= static_cast<int>(rt->usedRows)))
                rt = nullptr;
        }
        // Scale > 1, texture with another layout over a target (PSMT8 channel reads of the frame,
        // PSMCT16 views of a PSMCT32 target): read the target's texels instead of the 1x write-back.
        Surface *reinterp = (!rt && scaled && t.tbw != 0u) ? FindReinterpretSourceLocked(t.psm, rePages) : nullptr;
        if (reinterp)
        {
            MakeCurrentLocked(*reinterp, rePages);
            source = reinterp;
            if (reinterp == color)
            {
                // the GS reads the memory as it was before this primitive
                Surface *fb = feedbackOf(reinterp);
                uint32_t y0 = 0, y1 = 0;
                FlushBatchLocked();
                EndPassLocked();
                if (fb && fb->tex && PageRowRange(reinterp->base, reinterp->bw, reinterp->psm, reinterp->usedRows, rePages, y0, y1))
                {
                    const uint32_t sc = m_options.scale;
                    const gs_rhi::Rect r{0u, y0 * sc, reinterp->width * sc, (y1 - y0) * sc};
                    m_device->CopySurface(*fb->tex, r.x, r.y, *reinterp->tex, r);
                    ++m_stats.feedbackCopies;
                }
                source = fb;
            }
            flags |= F_SRCREINT;
            dc.src[0] = m_options.scale;
            dc.src[2] = reinterp->base | (reinterp->bw << 16);
            dc.src[3] = reinterp->psm;
            ++m_stats.rtReinterp;
        }
        else if (rt)
        {
            MakeCurrentLocked(*rt, selPages);
            if (rt == color)
            {
                // feedback: the GS reads the memory as it was before this primitive
                Surface *fb = feedbackOf(rt);
                FlushBatchLocked();
                EndPassLocked();
                const uint32_t sc = m_options.scale;
                gs_rhi::Rect r{static_cast<uint32_t>(u0r) * sc, static_cast<uint32_t>(v0r) * sc,
                               static_cast<uint32_t>(std::min<int>(u1r, rt->width - 1) - u0r + 1) * sc,
                               static_cast<uint32_t>(std::min<int>(v1r, rt->usedRows - 1) - v0r + 1) * sc};
                m_device->CopySurface(*fb->tex, r.x, r.y, *rt->tex, r);
                ++m_stats.feedbackCopies;
                source = fb;
            }
            else
                source = rt;
            flags |= F_SRCSURF;
            dc.src[0] = m_options.scale;
            dc.src[3] = rt->psm;
            ++m_stats.rtSampled;
        }
        else
        {
            PrepareGpuReadLocked(texPages);
            ++m_stats.vramSampled;
        }
        uint32_t texWord = t.tbp0 & 0x3FFFu;
        if (IsClutPsm(t.psm))
            texWord |= ClutSlotLocked() << 14;
        for (uint32_t i = 0; i < vcount; ++i)
            v[i].tex = texWord;
        // per-primitive texture base / CLUT slot travel in the vertices; render-target sources keep
        // the base in the key (they are bound by surface; reinterpreted ones address by the vertex base)
        dc.tex0[0] = (source && !reinterp) ? t.tbp0 : 0u;
    }

    if (bitMask && source)
        return ++m_stats.cpuWhy[4], false; // t0 is taken by the texture surface: keep the exact CPU path

    // ---- targets current ----
    MakeCurrentLocked(*color, framePages);
    if (zs)
        MakeCurrentLocked(*zs, zPages);

    if (inexactBlend && (bitMask || source))
    {
        // t0 is taken: keep the fixed-function approximation
        if (m_options.verbose && m_stats.unsupportedBlend < 8)
            std::cout << "[gs-hw] approximate blend alpha=0x" << std::hex << (ctx.alpha & 0xFFu) << std::dec << std::endl;
        ++m_stats.unsupportedBlend;
    }
    else if (inexactBlend)
    {
        // Blends the fixed-function unit cannot express (e.g. Cd*Ad: the GS scales by Ad/128, so 0x80 = 1.0
        // and up to ~2.0, while D3D's destination alpha is a/255): the shader reads Cd/Ad from a
        // pre-primitive copy of the covered pixels and evaluates ((A-B)*C>>7)+D itself, blending off.
        Surface *fb = feedbackOf(color);
        FlushBatchLocked();
        EndPassLocked();
        const uint32_t sc = m_options.scale;
        const gs_rhi::Rect r{static_cast<uint32_t>(bx0) * sc, static_cast<uint32_t>(by0) * sc, static_cast<uint32_t>(bx1 - bx0 + 1) * sc,
                             static_cast<uint32_t>(by1 - by0 + 1) * sc};
        m_device->CopySurface(*fb->tex, r.x, r.y, *color->tex, r);
        ++m_stats.feedbackCopies;
        if (m_options.verbose && m_stats.shaderBlend < 8)
            std::cout << "[gs-hw] shader blend alpha=0x" << std::hex << (ctx.alpha & 0xFFu) << " fix=0x" << ((ctx.alpha >> 32) & 0xFFu)
                      << " fbp=0x" << ctx.frame.fbp << std::dec << std::endl;
        ++m_stats.shaderBlend;
        source = fb;
        flags = (flags & ~F_BLEND) | F_SHBLEND;
        blend.enable = false;
        blendBits = static_cast<uint32_t>(ctx.alpha & 0xFFu) | (static_cast<uint32_t>((ctx.alpha >> 32) & 0xFFu) << 8) |
                    ((fpsm == GS_PSM_CT24 ? 1u : 0u) << 16) | (((st.colclamp & 1u) == 0u ? 1u : 0u) << 17);
    }

    if (bitMask)
    {
        // pre-primitive copy of the covered pixels, read by the shader at SV_Position (bound on t0)
        Surface *fb = feedbackOf(color);
        FlushBatchLocked();
        EndPassLocked();
        const uint32_t sc = m_options.scale;
        const gs_rhi::Rect r{static_cast<uint32_t>(bx0) * sc, static_cast<uint32_t>(by0) * sc, static_cast<uint32_t>(bx1 - bx0 + 1) * sc,
                             static_cast<uint32_t>(by1 - by0 + 1) * sc};
        m_device->CopySurface(*fb->tex, r.x, r.y, *color->tex, r);
        ++m_stats.feedbackCopies;
        source = fb;
        flags |= F_DSTMASK;
        dc.src[1] = bitMask;
    }

    dc.xform[0] = 2.0f / static_cast<float>(color->width);
    dc.xform[1] = 2.0f / static_cast<float>(color->height);
    dc.xform[2] = zs ? ZScale(zpsm) : 0.0f;
    dc.xform[3] = zs ? ZMax(zpsm) : 0.0f;
    dc.misc[0] = flags;
    dc.misc[1] = static_cast<uint32_t>(st.fogR) | (static_cast<uint32_t>(st.fogG) << 8) | (static_cast<uint32_t>(st.fogB) << 16);
    dc.misc[3] = blendBits;
    // texture/TFX/alpha-test state travels per primitive in the vertices (no batch break on change)
    {
        const uint32_t w = dc.tex0[2] & 0xFFFFu, h = dc.tex0[2] >> 16; // powers of two (frontend: 1 << min(tw, 10))
        const uint32_t lw = w ? static_cast<uint32_t>(std::countr_zero(w)) : 0u, lh = h ? static_cast<uint32_t>(std::countr_zero(h)) : 0u;
        const uint32_t st[4] = {
            (dc.tex0[1] & 0x3Fu) | (((dc.tex0[1] >> 8) & 0x3Fu) << 6) | (((dc.tex0[1] >> 16) & 0x3Fu) << 12) |
                (((dc.tex0[1] >> 24) & 1u) << 18) | ((lw & 15u) << 19) | ((lh & 15u) << 23) | ((dc.tex1[1] & 1u) << 27) |
                (((dc.tex1[1] >> 8) & 3u) << 28),
            (dc.tex0[3] & 0xFFFFFFu) | (((dc.tex1[1] >> 16) & 0x1Fu) << 24) | (((dc.tex1[2] >> 16) & 1u) << 29) | ((amode & 3u) << 30),
            (dc.tex1[0] & 0xFFFFFu) | ((atst & 7u) << 20) | ((aref & 0xFFu) << 23),
            (dc.tex1[2] & 0xFFFFu) | ((flags & 0xFFFFu) << 16)};
        for (uint32_t i = 0; i < vcount; ++i)
            std::memcpy(v[i].st, st, sizeof(st));
        dc.tex0[1] = dc.tex0[2] = dc.tex0[3] = 0u;
        dc.tex1[0] = dc.tex1[1] = dc.tex1[2] = 0u;
        dc.misc[0] = 0u;
        dc.misc[2] = 0u; // 1 = second pass of the alpha test (fail branch), see FlushBatchLocked
        dc.tex1[3] = m_options.scale; // internal scale (point-sampled sprites, gs_hw_shaders.h)
    }

    key.color = color;
    key.depth = zs;
    key.source = source;
    const bool hasDepth = zs != nullptr;
    if (!hasDepth)
    {
        depth.test = false;
        depth.write = false;
        zwrite2 = false;
    }
    // scale > 1: the scaled draw program only where its paths run (see m_drawProgramScaled)
    const uint32_t program = (flags & F_SRCREINT) != 0u || (flags & (F_TME | F_SPRITE | F_LINEAR)) == (F_TME | F_SPRITE) ? kPipelineScaled : 0u;
    key.pipeline = PipelineKey(blend, depth, hasDepth, true) | program;
    if (second)
    {
        gs_rhi::BlendDesc b2 = blend;
        b2.writeMask = mask2;
        gs_rhi::DepthDesc d2 = depth;
        d2.write = zwrite2;
        key.pipeline2 = PipelineKey(b2, d2, hasDepth, true) | program;
        ++m_stats.twoPass;
    }
    const uint32_t sc = m_options.scale;
    key.scissor[0] = static_cast<uint32_t>(ctx.scissor.x0) * sc;
    key.scissor[1] = static_cast<uint32_t>(ctx.scissor.y0) * sc;
    key.scissor[2] = (static_cast<uint32_t>(std::min<int>(ctx.scissor.x1, color->width - 1)) + 1u) * sc;
    key.scissor[3] = (static_cast<uint32_t>(std::min<int>(ctx.scissor.y1, color->height - 1)) + 1u) * sc;

    if (!(key == m_key) || m_vertices.size() + vcount > kMaxBatchVertices)
    {
        if (!m_vertices.empty())
        {
            ++m_stats.flushKey;
            const BatchKey &o = m_key;
            if (o.color != key.color || o.depth != key.depth) ++m_stats.whyTarget;
            else if (o.source != key.source) ++m_stats.whySource;
            else if (o.pipeline != key.pipeline || o.pipeline2 != key.pipeline2) ++m_stats.whyPipeline;
            else if (std::memcmp(o.constants.tex0, key.constants.tex0, sizeof(key.constants.tex0)) != 0) ++m_stats.whyTex;
            else if (std::memcmp(o.constants.tex1, key.constants.tex1, sizeof(key.constants.tex1)) != 0) ++m_stats.whyClut;
            else ++m_stats.whyOther;
        }
        FlushBatchLocked();
        m_key = key;
    }
    m_vertices.insert(m_vertices.end(), v, v + vcount);
    MarkWrittenLocked(*color, framePages, bx0, by0, bx1, by1, bitMask == 0u);
    if (zs && (depth.write || zwrite2))
        MarkWrittenLocked(*zs, zPages, bx0, by0, bx1, by1, true);
    ++m_stats.gpuPrims;
    return true;
}

void GSHwBackend::FlushBatchLocked()
{
    if (m_vertices.empty() || !gpuActive())
    {
        m_vertices.clear();
        return;
    }
    const BatchKey &k = m_key;
    if (!m_passOpen || m_passColor != k.color || m_passDepth != k.depth)
    {
        EndPassLocked();
        m_device->BeginPass(k.color->tex.get(), k.depth ? k.depth->tex.get() : nullptr);
        m_passOpen = true;
        m_passColor = k.color;
        m_passDepth = k.depth;
    }
    gs_rhi::ShaderResource res[4]{};
    if (k.source)
        res[0].surface = k.source->tex.get();
    res[1].buffer = m_vramBuffer.get();
    res[2].buffer = m_clutBuffer.get();
    res[3].buffer = m_swizzleBuffer.get();
    m_device->SetTextures(res, 4);
    m_device->SetScissor({k.scissor[0], k.scissor[1], k.scissor[2] - k.scissor[0], k.scissor[3] - k.scissor[1]});
    m_device->SetBlendConstant(static_cast<float>(std::min<uint32_t>(k.blendFix, 128u)) / 128.0f);
    gs_rhi::Pipeline *p = PipelineLocked(k.pipeline);
    m_device->SetPipeline(*p);
    m_device->SetConstants(&k.constants, sizeof(k.constants));
    m_device->Draw(m_vertices.data(), static_cast<uint32_t>(m_vertices.size()));
    if (k.pipeline2)
    {
        DrawConstants c2 = k.constants;
        c2.misc[2] = 1u; // the shader keeps only the pixels that fail the alpha test
        m_device->SetPipeline(*PipelineLocked(k.pipeline2));
        m_device->SetConstants(&c2, sizeof(c2));
        m_device->Draw(m_vertices.data(), static_cast<uint32_t>(m_vertices.size()));
    }
    ++m_stats.batches;
    m_vertices.clear();
}

// ---------------------------------------------------------------------------------------------
// Transfers and CPU access
// ---------------------------------------------------------------------------------------------

static void TransferPages(const GSTransferCommand &c, bool source, GSHwBackend::PageSet &pages, GSHwBackend::PageSet *full)
{
    const int w = c.trxreg.rrw, h = c.trxreg.rrh;
    if (w == 0 || h == 0)
        return;
    if (source)
        AddPages(pages, c.bitbltbuf.spsm, c.bitbltbuf.sbp, std::max<uint32_t>(c.bitbltbuf.sbw, 1u), c.trxpos.ssax, c.trxpos.ssay,
                 c.trxpos.ssax + w - 1, c.trxpos.ssay + h - 1);
    else
        AddPages(pages, c.bitbltbuf.dpsm, c.bitbltbuf.dbp, std::max<uint32_t>(c.bitbltbuf.dbw, 1u), c.trxpos.dsax, c.trxpos.dsay,
                 c.trxpos.dsax + w - 1, c.trxpos.dsay + h - 1, full);
}

void GSHwBackend::FastUploadLocked(const uint8_t *data, uint32_t sizeBytes, uint32_t *blocks)
{
    UploadState &u = m_upload;
    m_stats.uploadBytes += sizeBytes;
    switch (u.dpsm)
    {
#define PS2X_HW_UPLOAD(M, TABLE)                                                                                          \
    case static_cast<uint32_t>(GSMem::M):                                                                                 \
        UploadPixelsParallel<GSMem::M>(GSMem::TABLE(), m_vram, u.dbp, u.dbw, u.dsax, u.rrw, u.x, u.y, u.copied, u.total, data, sizeBytes, blocks); \
        break;
        PS2X_HW_UPLOAD(C32, GetPageTableC32)
        PS2X_HW_UPLOAD(C24, GetPageTableC32)
        PS2X_HW_UPLOAD(C16, GetPageTableC16)
        PS2X_HW_UPLOAD(C16S, GetPageTableC16S)
        PS2X_HW_UPLOAD(P8, GetPageTableP8)
        PS2X_HW_UPLOAD(P4, GetPageTableP4)
        PS2X_HW_UPLOAD(P8H, GetPageTableC32)
        PS2X_HW_UPLOAD(P4HL, GetPageTableC32)
        PS2X_HW_UPLOAD(P4HH, GetPageTableC32)
        PS2X_HW_UPLOAD(Z32, GetPageTableZ32)
        PS2X_HW_UPLOAD(Z24, GetPageTableZ32)
        PS2X_HW_UPLOAD(Z16, GetPageTableZ16)
        PS2X_HW_UPLOAD(Z16S, GetPageTableZ16S)
#undef PS2X_HW_UPLOAD
    default:
        u.copied = u.total; // the reference ignores unknown formats too
        break;
    }
    if (u.copied >= u.total)
        u.active = false;
    m_refCacheStale = true;
}

void GSHwBackend::BeginTransfer(const GSTransferCommand &command)
{
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    m_transfer = command;
    m_upload.active = false;
    if (m_fastUpload && command.direction == 0u && command.trxreg.rrw != 0u && command.trxreg.rrh != 0u)
    {
        UploadState &u = m_upload;
        u.active = true;
        u.dbp = command.bitbltbuf.dbp;
        u.dbw = std::max<uint32_t>(command.bitbltbuf.dbw, 1u);
        u.dpsm = command.bitbltbuf.dpsm;
        u.dsax = command.trxpos.dsax;
        u.dsay = command.trxpos.dsay;
        u.rrw = command.trxreg.rrw;
        u.x = u.dsax;
        u.y = u.dsay;
        u.copied = 0;
        u.total = static_cast<uint32_t>(command.trxreg.rrw) * static_cast<uint32_t>(command.trxreg.rrh);
    }
    if (gpuActive() && (command.direction == 1u || command.direction == 2u))
    {
        PageSet src, dst;
        TransferPages(command, true, src, nullptr);
        PrepareCpuReadLocked(src);
        if (command.direction == 2u)
        {
            TransferPages(command, false, dst, nullptr);
            PrepareCpuWriteLocked(dst, nullptr);
        }
        m_reference.BeginTransfer(command);
        FinishCpuWriteLocked(dst);
        return;
    }
    m_reference.BeginTransfer(command);
}

void GSHwBackend::UploadImage(const uint8_t *data, uint32_t sizeBytes)
{
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    const bool fast = m_upload.active && data && sizeBytes != 0u && m_vram;
    if (m_fastUpload && !fast && m_transfer.direction == 0u)
        return; // finished or empty transfer: the reference would ignore the data as well
    if (gpuActive() && m_transfer.direction == 0u)
    {
        PageSet dst, full;
        TransferPages(m_transfer, false, dst, &full);
        if (!fast)
        {
            PrepareCpuWriteLocked(dst, &full);
            m_reference.UploadImage(data, sizeBytes);
            FinishCpuWriteLocked(dst);
            return;
        }
        // Pages written only partly whose newest data is on the GPU: no readback (stall). The owner
        // writes back on the GPU, the pixels land in m_vram and only the 256-byte blocks written are
        // patched into the GPU copy; the page stays GPU-newer (a later CPU read reads it back whole).
        const PageSet partial = dst - full;
        bool owned = false;
        partial.forEach([&](uint32_t p) { owned = owned || m_owner[p] != nullptr; });
        if (owned)
            partial.forEach([&](uint32_t p)
                            {
                                if (m_owner[p])
                                    WritebackLocked(*m_owner[p]);
                            });
        const PageSet patch = partial & m_gpuNewer;
        const PageSet normal = dst - patch;
        PrepareCpuWriteLocked(normal, &full);
        if (!patch.any())
        {
            FastUploadLocked(data, sizeBytes, nullptr);
            FinishCpuWriteLocked(normal);
            return;
        }
        m_patchBlocks.fill(0u);
        FastUploadLocked(data, sizeBytes, m_patchBlocks.data());
        FlushBatchLocked(); // the pending batch may sample the old contents
        patch.forEach([&](uint32_t p)
                      {
                          uint32_t m = m_patchBlocks[p];
                          while (m)
                          {
                              const uint32_t first = static_cast<uint32_t>(std::countr_zero(m));
                              uint32_t last = first;
                              while (last < 31u && ((m >> (last + 1u)) & 1u))
                                  ++last;
                              const uint32_t off = p * kPageBytes + first * 256u;
                              m_device->UpdateBuffer(*m_vramBuffer, off, m_vram + off, (last - first + 1u) * 256u);
                              m_cpuValid[p] |= m_patchBlocks[p];
                              m &= ~(((last == 31u) ? 0xFFFFFFFFu : ((1u << (last + 1u)) - 1u)) & ~((1u << first) - 1u));
                          }
                      });
        ++m_stats.patchUploads;
        BumpPages(patch);
        FinishCpuWriteLocked(normal);
        for (auto &t : m_surfaces)
            if (t->span.intersects(patch))
            {
                t->stale |= patch & t->span;
                if (t->detail.intersects(patch))
                {
                    t->detail.remove(patch);
                    ++m_srcGen;
                }
            }
        return;
    }
    if (fast)
        FastUploadLocked(data, sizeBytes, nullptr);
    else
        m_reference.UploadImage(data, sizeBytes);
}

void GSHwBackend::Flush()
{
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    if (!gpuActive())
        return;
    FlushBatchLocked();
    EndPassLocked();
    m_device->Flush();
}

void GSHwBackend::TextureFlush() { m_reference.TextureFlush(); }

void GSHwBackend::Sync(GSSyncReason reason)
{
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    if (reason == GSSyncReason::LocalToHost || reason == GSSyncReason::DebugReadback || reason == GSSyncReason::Reset)
        SyncAllToCpuLocked();
    m_reference.Sync(reason);
}

bool GSHwBackend::ClearFramebuffer(const GSContext &context, uint32_t rgba)
{
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    PageSet pages;
    if (gpuActive())
    {
        AddPages(pages, context.frame.psm, GSInternal::framePageBaseToBlock(context.frame.fbp), std::max<uint32_t>(context.frame.fbw, 1u),
                 context.scissor.x0, context.scissor.y0, std::max(context.scissor.x0, context.scissor.x1),
                 std::max(context.scissor.y0, context.scissor.y1));
        PrepareCpuWriteLocked(pages, nullptr);
    }
    const bool result = m_reference.ClearFramebuffer(context, rgba);
    FinishCpuWriteLocked(pages);
    return result;
}

uint32_t GSHwBackend::ConsumeLocalToHostBytes(uint8_t *dst, uint32_t maxBytes)
{
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    return m_reference.ConsumeLocalToHostBytes(dst, maxBytes);
}

uint32_t GSHwBackend::ReadVram(uint32_t psm, uint32_t base, uint32_t bw, uint32_t x, uint32_t y) const
{
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    PageSet pages;
    AddPages(pages, psm, base, std::max<uint32_t>(bw, 1u), static_cast<int>(x), static_cast<int>(y), static_cast<int>(x), static_cast<int>(y));
    PrepareCpuReadLocked(pages);
    return m_reference.ReadVram(psm, base, bw, x, y);
}

void GSHwBackend::WriteVram(uint32_t psm, uint32_t base, uint32_t bw, uint32_t x, uint32_t y, uint32_t value)
{
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    PageSet pages;
    AddPages(pages, psm, base, std::max<uint32_t>(bw, 1u), static_cast<int>(x), static_cast<int>(y), static_cast<int>(x), static_cast<int>(y));
    PrepareCpuWriteLocked(pages, nullptr);
    m_reference.WriteVram(psm, base, bw, x, y, value);
    FinishCpuWriteLocked(pages);
}

void GSHwBackend::SnapshotVram(std::vector<uint8_t> &out) const
{
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    SyncAllToCpuLocked();
    m_reference.SnapshotVram(out);
}

GSTransferSnapshot GSHwBackend::GetTransferSnapshot() const
{
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    GSTransferSnapshot s = m_reference.GetTransferSnapshot();
    if (m_fastUpload && m_transfer.direction == 0u)
    {
        // host->local uploads bypass the reference: report our own progress
        s.x = m_upload.x;
        s.y = m_upload.y;
        s.copiedPixels = m_upload.copied;
        s.totalPixels = m_upload.active ? m_upload.total : 0u;
        s.direction = m_upload.active ? 0u : 3u;
    }
    return s;
}

bool GSHwBackend::ReadSurfaceScaled(uint32_t fbp, uint32_t fbw, uint32_t psm, std::vector<uint8_t> &rgba, uint32_t &w, uint32_t &h)
{
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    if (!gpuActive())
        return false;
    Surface *s = FindSurfaceLocked(GSInternal::framePageBaseToBlock(fbp), std::max<uint32_t>(fbw, 1u), static_cast<uint8_t>(psm), false);
    if (!s || s->usedRows == 0u)
        return false;
    FlushBatchLocked();
    EndPassLocked();
    MakeCurrentLocked(*s, s->span);
    EndPassLocked();
    const uint32_t sc = m_options.scale;
    w = s->width * sc;
    h = s->usedRows * sc;
    rgba.assign(static_cast<size_t>(w) * h * 4u, 0u);
    return m_device->ReadbackSurface(*s->tex, {0, 0, w, h}, rgba.data(), w * 4u);
}

void GSHwBackend::WaitGpuIdle()
{
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    if (!gpuActive())
        return;
    FlushBatchLocked();
    EndPassLocked();
    m_device->WaitIdle();
}

// ---------------------------------------------------------------------------------------------
// Presentation
// ---------------------------------------------------------------------------------------------

void GSHwBackend::BuildPresentFrameOnCpuLocked(const GSPresentationRequest &request, PresentationFrame &out)
{
    SyncAllToCpuLocked();
    if (m_vram)
        std::memcpy(m_presentSnapshot.data(), m_vram, std::min<uint32_t>(m_vramSize, kVramBytes));
    out = m_presenter.Present(request);
}

void GSHwBackend::PresentCpuFrameLocked(const PresentationFrame &frame)
{
    if (!frame || frame.pixels.size() < static_cast<size_t>(kHostFrameWidth) * kHostFrameHeight * 4u)
        return;
    if (!m_presentSurface)
        m_presentSurface = m_device->CreateSurface(
            {kHostFrameWidth, kHostFrameHeight, gs_rhi::SurfaceFormat::RGBA8, gs_rhi::SurfaceSampled});
    if (!m_presentSurface || !m_device->UploadSurface(*m_presentSurface, {0, 0, kHostFrameWidth, kHostFrameHeight},
                                                      frame.pixels.data(), kHostFrameWidth * 4u))
        return;
    const uint32_t w = std::min(frame.width, kHostFrameWidth), h = std::min(frame.height, kHostFrameHeight);
    m_device->PresentSurface(*m_presentSurface, {0, 0, w, h}, PresentFilter(w, h, kHostFrameWidth, kHostFrameHeight));
}

namespace
{
    // Debug output of PS2X_GS_HW_SHOT_FULLRES: the readback at internal resolution as a 32-bit BMP (no dependencies).
    void SaveBmpOpaque(const std::string &path, const uint8_t *rgba, uint32_t w, uint32_t h)
    {
        std::FILE *f = std::fopen(path.c_str(), "wb");
        if (!f)
            return;
        const uint32_t imageBytes = w * h * 4u, fileBytes = 54u + imageBytes;
        uint8_t hdr[54] = {'B', 'M'};
        auto put32 = [&](int at, uint32_t v) { for (int i = 0; i < 4; ++i) hdr[at + i] = static_cast<uint8_t>(v >> (8 * i)); };
        put32(2, fileBytes);
        put32(10, 54u);
        put32(14, 40u);
        put32(18, w);
        put32(22, static_cast<uint32_t>(-static_cast<int32_t>(h))); // top-down
        hdr[26] = 1;
        hdr[28] = 32;
        put32(34, imageBytes);
        std::fwrite(hdr, 1, sizeof(hdr), f);
        std::vector<uint8_t> row(static_cast<size_t>(w) * 4u);
        for (uint32_t y = 0; y < h; ++y)
        {
            const uint8_t *in = rgba + static_cast<size_t>(y) * w * 4u;
            for (uint32_t x = 0; x < w; ++x)
            {
                row[x * 4u + 0u] = in[x * 4u + 2u];
                row[x * 4u + 1u] = in[x * 4u + 1u];
                row[x * 4u + 2u] = in[x * 4u + 0u];
                row[x * 4u + 3u] = 0xFFu;
            }
            std::fwrite(row.data(), 1, row.size(), f);
        }
        std::fclose(f);
    }
}

bool GSHwBackend::ReadDisplayedSurfaceLocked(Surface &s, const GSFrameReg &src, uint32_t dw, uint32_t dh, PresentationFrame &frame)
{
    // 1x grid: the top-left sample of each scale x scale block (as the write-back does). Alpha forced opaque.
    const uint32_t sc = m_options.scale;
    const uint32_t w = std::min({dw ? dw : 640u, s.width, kHostFrameWidth});
    const uint32_t h = std::min({dh ? dh : 512u, s.usedRows ? s.usedRows : s.height, kHostFrameHeight});
    std::vector<uint8_t> scaled(static_cast<size_t>(w) * sc * h * sc * 4u);
    if (!m_device->ReadbackSurface(*s.tex, {0, 0, w * sc, h * sc}, scaled.data(), w * sc * 4u))
    {
        std::cout << "[gs-hw] shot: readback failed (" << w * sc << "x" << h * sc << ")" << std::endl;
        return false;
    }
    if (const char *dir = std::getenv("PS2X_GS_HW_SHOT_FULLRES"); dir && *dir)
        SaveBmpOpaque(std::string(dir) + "/full_" + std::to_string(m_presents) + ".bmp", scaled.data(), w * sc, h * sc);
    frame.width = w;
    frame.height = h;
    frame.pixels.assign(static_cast<size_t>(kHostFrameWidth) * h * 4u, 0u);
    for (uint32_t y = 0; y < h; ++y)
        for (uint32_t x = 0; x < w; ++x)
        {
            const uint8_t *in = scaled.data() + (static_cast<size_t>(y) * sc * w * sc + static_cast<size_t>(x) * sc) * 4u;
            uint8_t *out = frame.pixels.data() + (static_cast<size_t>(y) * kHostFrameWidth + x) * 4u;
            out[0] = in[0]; out[1] = in[1]; out[2] = in[2]; out[3] = 0xFFu;
        }
    frame.displayFbp = src.fbp;
    frame.sourceFbp = src.fbp;
    return true;
}

PresentationFrame GSHwBackend::Present(const GSPresentationRequest &request)
{
    std::lock_guard<std::recursive_mutex> lock(m_mutex);
    ++m_presents;
    if (!m_deviceAttempted)
        EnsureDeviceLocked();
    PresentationFrame frame{};
    if (!gpuActive())
    {
        BuildPresentFrameOnCpuLocked(request, frame);
        return frame;
    }
    FlushBatchLocked();
    EndPassLocked();

    // Display source (same choice as GSCpuBackend for the common single-circuit case).
    const bool crt1 = (request.pmode & 1u) != 0u, crt2 = (request.pmode & 2u) != 0u;
    const uint64_t dispfb = crt1 ? request.dispfb1 : request.dispfb2;
    const uint64_t display = crt1 ? request.display1 : request.display2;
    GSFrameReg src{};
    src.fbp = static_cast<uint32_t>(dispfb & 0x1FFu);
    src.fbw = static_cast<uint32_t>((dispfb >> 9) & 0x3Fu);
    src.psm = static_cast<uint8_t>((dispfb >> 15) & 0x1Fu);
    if (request.hasPreferredSource && request.preferredDestFbp == src.fbp &&
        (request.preferredSource.fbw != 0u || request.preferredSource.fbp != src.fbp))
        src = request.preferredSource;
    const uint32_t magh = static_cast<uint32_t>((display >> 23) & 0xFu) + 1u;
    const uint32_t dw = (static_cast<uint32_t>((display >> 32) & 0xFFFu) + 1u) / magh;
    const uint32_t dh = static_cast<uint32_t>((display >> 44) & 0x7FFu) + 1u;
    Surface *s = (crt1 || crt2) ? FindSurfaceLocked(GSInternal::framePageBaseToBlock(src.fbp), std::max<uint32_t>(src.fbw, 1u), src.psm, false)
                                : nullptr;
    const bool wantCpu = m_options.cpuFrameEvery != 0u && (m_presents % m_options.cpuFrameEvery) == 0u;
    const bool hasWindow = !m_options.headless;
    const bool shot = request.capture;
    if (s && hasWindow)
    {
        const uint32_t sc = m_options.scale;
        const uint32_t w = std::min(dw ? dw : 640u, s->width), h = std::min(dh ? dh : 512u, s->usedRows ? s->usedRows : s->height);
        // stale pages (CPU uploads into the displayed buffer) must be loaded first
        PageSet pages;
        AddPages(pages, src.psm, s->base, s->bw, 0, 0, static_cast<int>(w) - 1, static_cast<int>(h) - 1);
        MakeCurrentLocked(*s, pages);
        EndPassLocked();
        const gs_rhi::SurfaceDesc &d = s->tex->Desc();
        m_device->PresentSurface(*s->tex, {0, 0, w * sc, h * sc}, PresentFilter(w * sc, h * sc, d.width, d.height));
    }
    if (wantCpu || !s || m_options.headless)
    {
        BuildPresentFrameOnCpuLocked(request, frame);
        if (!s && hasWindow)
            PresentCpuFrameLocked(frame);
    }
    else if (shot && ReadDisplayedSurfaceLocked(*s, src, dw, dh, frame))
    {
        // screenshot without CPUFRAME: the displayed surface as the GPU holds it (frame filled above)
    }
    else
    {
        // GPU-only frame: the host gets a small black frame (its window is normally hidden).
        frame.width = kPlaceholderSize;
        frame.height = kPlaceholderSize;
        frame.pixels.assign(static_cast<size_t>(kHostFrameWidth) * kPlaceholderSize * 4u, 0u);
        frame.displayFbp = src.fbp;
        frame.sourceFbp = src.fbp;
    }
    if (hasWindow)
        m_device->PumpEvents(); // every present: this window takes the keyboard and the close request
    if (m_options.verbose && (m_presents % 300u) == 0u)
        std::cout << "[gs-hw] " << StatsLine() << std::endl;
    return frame;
}
