#pragma once
// Counts the guest's displayed-frame flips: at every VBlank the EE scheduler compares the display framebuffer
// register (DISPFB1) with the previous VBlank. A game that draws one image every two VBlanks flips 30 times per
// second at 60 Hz; this is the "game FPS" (new images per second), as opposed to guest VBlanks per second.
// Header-only so the scheduler and the frame statistics can share it without a new translation unit.
#include <atomic>
#include <cstdint>

namespace ps2_frame_flips
{
    inline std::atomic<uint64_t> g_flips{0};
    inline uint64_t g_lastDispfb = ~0ull;        // EE thread only
    inline std::atomic<bool> g_gameCounts{false}; // a per-title override reports frames itself

    // Per-title override: the game finished one frame (e.g. its own end-of-frame wait). Many games draw into a
    // back buffer and copy it to a fixed display buffer, so DISPFB never changes; a game override that knows the
    // frame loop calls this instead, and the DISPFB heuristic is turned off.
    inline void onGameFrame()
    {
        g_gameCounts.store(true, std::memory_order_relaxed);
        g_flips.fetch_add(1, std::memory_order_relaxed);
    }

    // EE thread, once per VBlank.
    inline void onVblank(uint64_t dispfb1)
    {
        if (g_gameCounts.load(std::memory_order_relaxed))
            return;
        // FBP (bits 0..8) selects the buffer; FBW/PSM/DBX/DBY rarely change, but a change is a new image too.
        if (dispfb1 != g_lastDispfb)
        {
            if (g_lastDispfb != ~0ull)
                g_flips.fetch_add(1, std::memory_order_relaxed);
            g_lastDispfb = dispfb1;
        }
    }

    inline uint64_t count()
    {
        return g_flips.load(std::memory_order_relaxed);
    }
}
