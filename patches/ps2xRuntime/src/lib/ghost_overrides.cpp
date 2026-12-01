// Ghost in the Shell: Stand Alone Complex (PS2, PAL, SLES_530.20) - per-title runtime overrides.
//
// The runtime emulates the Sony SDK BY NAME (see ps2_call_list.h). Functions of this game that sit below that
// public API (SDK internals with no HLE counterpart) are recompiled as real code and then wait forever for
// IOP/hardware services that the host does not provide. Each entry below binds such a function, by address,
// to an existing generic handler. Doing it here instead of in the recompiler TOML keeps the generated code (and
// the ps2_recompiled_stubs.h header every translation unit includes) unchanged, so adding an entry rebuilds a
// single file instead of the whole project.
//
// Addresses are specific to this exact ELF (sha256 9ddec626...); the match below also checks the entry point.

#include "game_overrides.h"
#include "ps2_frame_flips.h"
#include "ps2_log.h"
#include "ps2_native_localized_install.h"
#include "ps2_runtime.h"
#include "ps2_runtime_macros.h"
#include "ps2_video_clock.h"

#include <cstdlib>
#include <cstring>
#include <iostream>

// Localized copies of the collision routines (ghost_pc/recomp/localize.txt, ghost_pc/docs/native-collision.md).
// Generated from this build's own runner sources by tools/localize_guest_functions.py; derived from the game's
// code, so it lives in the (git-ignored) generated tree and may be absent: then the generated code simply runs.
#if __has_include("../runner/ghost_native_collision.inc")
#include "../runner/ghost_native_collision.inc"
#define GHOST_HAS_NATIVE_COLLISION 1
#endif

namespace
{
    constexpr uint32_t kGhostSlesEntry = 0x00100008u;

    struct AddressOverride
    {
        uint32_t address;
        const char *handler; // generic runtime handler: ret0, ret1, reta0, or any name in ps2_call_list.h
        const char *why;
    };

    constexpr AddressOverride kOverrides[] = {
        // File I/O: the fio* wrappers are HLE by name; these two are not.
        {0x002D2CA8u, "ret0", "fioInit: loops on sceSifBindRpc(0x80000001) waiting for the IOP fileio server"},
        {0x002D3AD8u, "ret0", "fioIoctl: no HLE handler; the wrapper calls fioInit and would loop"},
        // CD/DVD: sceCdMmode & co. are HLE by name, but the internal command senders are not.
        {0x002ADD70u, "ret1", "_sceCdSCmd: loops on sceSifBindRpc(0x80000593) waiting for the CDVD S-command server"},
        {0x002ADA58u, "ret1", "_sceCdNCmd: same pattern for the CDVD N-command server"},
    };

    // Video timing. The game sets its time step through one function: mode 1 (PAL) stores 50 Hz, any other mode
    // stores 60 Hz (its own NTSC and 480p setups use 0 and 2). The PAL boot asks for mode 1. When the port runs the
    // guest vblank at 60 Hz the game would then play 20% too fast, so let it take its NTSC path instead: the time
    // step, the frame-counted durations and the text timings all follow (see ghost_pc/docs/frame-pacing.md).
    constexpr uint32_t kSetVideoTimingAddress = 0x001BE010u;
    constexpr uint32_t kVideoModeNtsc = 0u;
    constexpr uint32_t kVideoModePal = 1u;
    constexpr int kArgumentRegister = 4; // $a0

    PS2Runtime::RecompiledFunction g_setVideoTiming = nullptr;

    void setVideoTiming60Hz(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        if (getRegU32(ctx, kArgumentRegister) == kVideoModePal)
        {
            SET_GPR_U32(ctx, kArgumentRegister, kVideoModeNtsc);
        }
        g_setVideoTiming(rdram, ctx, runtime);
    }

    void matchGameTimingToHost(PS2Runtime &runtime)
    {
        if (ps2_clock::configuredVideoHz() != 60)
        {
            return;
        }
        if (!runtime.hasFunction(kSetVideoTimingAddress))
        {
            std::cerr << "[ghost_overrides] video timing function not found; the game will run 20% fast at 60 Hz"
                      << std::endl;
            return;
        }
        g_setVideoTiming = runtime.lookupFunction(kSetVideoTimingAddress);
        runtime.replaceFunction(kSetVideoTimingAddress, setVideoTiming60Hz);
        std::cout << "[ghost_overrides] 60 Hz video: game timing follows the game's own 60 Hz path" << std::endl;
    }

    // Frame interval. The main loop init stores 2 (VBlanks per frame) at 0x39117c; the VBlank handler copies it
    // to the interval in force every frame, and the end of frame computes the time step as VBlanks of the last
    // frame / the 60 Hz divisor. PS2X_GAME_FPS=60 (experimental, needs PS2X_VIDEO_HZ=60) asks for 1 VBlank per
    // frame before each frame wait, so the game draws 60 new images per second if the host keeps up; the time
    // step follows by itself (ghost_pc/docs/frame-pacing.md).
    constexpr uint32_t kFrameWaitAddress = 0x0019C0C8u;
    constexpr uint32_t kRequestedIntervalAddress = 0x0039117Cu;
    constexpr uint32_t kOriginalInterval = 2u;
    constexpr uint32_t kFastInterval = 1u;

    PS2Runtime::RecompiledFunction g_frameWait = nullptr;

    bool g_oneVblankPerFrame = false;

    // Wraps the frame wait: counts game frames for the FPS meter/overlay and, with PS2X_GAME_FPS=60, asks for
    // one VBlank per frame.
    void frameWaitWrapper(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        if (g_oneVblankPerFrame)
        {
            uint32_t interval = 0;
            std::memcpy(&interval, rdram + kRequestedIntervalAddress, sizeof(interval));
            if (interval == kOriginalInterval)
            {
                std::memcpy(rdram + kRequestedIntervalAddress, &kFastInterval, sizeof(kFastInterval));
            }
        }
        ps2_frame_flips::onGameFrame();
        g_frameWait(rdram, ctx, runtime);
    }

    void applyFrameRate(PS2Runtime &runtime)
    {
        if (!runtime.hasFunction(kFrameWaitAddress))
        {
            std::cerr << "[ghost_overrides] frame wait not found: no game FPS counter, PS2X_GAME_FPS ignored" << std::endl;
            return;
        }
        const char *fps = std::getenv("PS2X_GAME_FPS");
        if (fps != nullptr && std::strcmp(fps, "60") == 0)
        {
            if (ps2_clock::configuredVideoHz() == 60)
            {
                g_oneVblankPerFrame = true;
                std::cout << "[ghost_overrides] PS2X_GAME_FPS=60: 1 VBlank per frame (experimental)" << std::endl;
            }
            else
            {
                std::cerr << "[ghost_overrides] PS2X_GAME_FPS=60 needs PS2X_VIDEO_HZ=60; ignored" << std::endl;
            }
        }
        g_frameWait = runtime.lookupFunction(kFrameWaitAddress);
        runtime.replaceFunction(kFrameWaitAddress, frameWaitWrapper);
    }

    // Collision (FUN_001bf940 segment/sphere vs. triangles, FUN_001bf590 sphere tree walk; ~25% of the game thread
    // at 60 frames/s) as localized copies: same code, guest registers in host locals. PS2X_GHOST_NATIVE=0 turns
    // them off; PS2X_GHOST_NATIVE_VERIFY=1 (or =full) runs the original and compares the copy in a shadow;
    // PS2X_GHOST_NATIVE_VERIFY_EVERY=N checks one segment in N.
    void applyNativeCollision(PS2Runtime &runtime)
    {
#if defined(GHOST_HAS_NATIVE_COLLISION)
        const ps2_native_localized::Options options = ps2_native_localized::optionsFromEnvironment(
            "PS2X_GHOST_NATIVE", "PS2X_GHOST_NATIVE_VERIFY", "PS2X_GHOST_NATIVE_VERIFY_EVERY");
        ps2_native_localized::install(runtime, ghost_native::kFunctions, std::size(ghost_native::kFunctions), options,
                                      "ghost_native");
#else
        (void)runtime;
        std::cout << "[ghost_native] ghost_native_collision.inc not generated (tools/localize_guest_functions.py); "
                     "the generated collision code runs"
                  << std::endl;
#endif
    }

    void applyGhostOverrides(PS2Runtime &runtime)
    {
        matchGameTimingToHost(runtime);
        applyFrameRate(runtime);
        applyNativeCollision(runtime);

        size_t bound = 0;
        for (const AddressOverride &entry : kOverrides)
        {
            if (ps2_game_overrides::bindAddressHandler(runtime, entry.address, entry.handler))
            {
                ++bound;
            }
            else
            {
                std::cerr << "[ghost_overrides] could not bind 0x" << std::hex << entry.address << std::dec
                          << " (" << entry.why << ")" << std::endl;
            }
        }
        std::cout << "[ghost_overrides] bound " << bound << "/" << std::size(kOverrides) << " address overrides"
                  << std::endl;
    }
}

PS2_REGISTER_GAME_OVERRIDE("ghost_in_the_shell_sac_pal", "SLES_530.20", kGhostSlesEntry, 0u, applyGhostOverrides);
