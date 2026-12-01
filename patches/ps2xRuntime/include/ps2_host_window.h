#pragma once

// Which native window shows the game, so that the player only ever sees one.
//
// The host loop owns a raylib window. A GS backend may present on a window of its own instead
// (PS2X_GS=hw: D3D11 swapchain on the GS thread). It declares that here; the host loop then hides its
// window, and the keyboard and the close request come from the backend's window. Header-only and
// lock-free: the writers run on the GS thread, the readers on the host and guest threads.
//
// PS2X_HOST_WINDOW=1 keeps the host window visible next to the backend's one (debug UI, comparisons).

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdlib>
#include <cstring>

namespace ps2_host_window
{
    // Key codes are raylib's KeyboardKey values (letters and digits equal their ASCII code).
    namespace key
    {
        constexpr int Space = 32;
        constexpr int Escape = 256;
        constexpr int Enter = 257;
        constexpr int Tab = 258;
        constexpr int Right = 262;
        constexpr int Left = 263;
        constexpr int Down = 264;
        constexpr int Up = 265;
        constexpr int Keypad0 = 320;
        constexpr int Keypad1 = 321;
        constexpr int LeftShift = 340;
        constexpr int LeftControl = 341;
        constexpr int RightShift = 344;
        constexpr int RightControl = 345;
        constexpr int Count = 512;
    }

    namespace detail
    {
        inline std::atomic<bool> g_backendOwnsOutput{false};
        inline std::atomic<bool> g_closeRequested{false};
        inline std::array<std::atomic<bool>, key::Count> g_keys{};
    }

    inline bool keepHostWindow()
    {
        const char *value = std::getenv("PS2X_HOST_WINDOW");
        return value != nullptr && std::strcmp(value, "1") == 0;
    }

    inline void setBackendOwnsOutput(bool owns) { detail::g_backendOwnsOutput.store(owns, std::memory_order_release); }
    inline bool backendOwnsOutput() { return detail::g_backendOwnsOutput.load(std::memory_order_acquire); }

    inline void setBackendKey(int code, bool down)
    {
        if (code >= 0 && code < key::Count)
            detail::g_keys[static_cast<std::size_t>(code)].store(down, std::memory_order_relaxed);
    }

    inline bool isBackendKeyDown(int code)
    {
        return code >= 0 && code < key::Count && detail::g_keys[static_cast<std::size_t>(code)].load(std::memory_order_relaxed);
    }

    // On focus loss: the window will not receive the key-up messages.
    inline void releaseBackendKeys()
    {
        for (std::atomic<bool> &state : detail::g_keys)
            state.store(false, std::memory_order_relaxed);
    }

    inline void requestClose() { detail::g_closeRequested.store(true, std::memory_order_release); }
    inline bool closeRequested() { return detail::g_closeRequested.load(std::memory_order_acquire); }
}
