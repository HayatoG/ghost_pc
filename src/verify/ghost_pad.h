// Q10: roteiro de botoes do controle 1, indexado pelo tick de vsync do guest (ver tools/pad_script.py).
// Desligado sem GHOST_PAD_SCRIPT. Ligado, teclado e gamepad do host sao ignorados.
#pragma once
#include "runtime/ee_scheduler.h"
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <vector>

namespace ghost_pad
{
    struct Press
    {
        uint64_t start, end;
        uint32_t mask;
    };

    inline const char *path()
    {
        static const char *value = std::getenv("GHOST_PAD_SCRIPT");
        return value;
    }

    inline bool scripted() { return path() != nullptr; }

    // Botoes no formato do guest (0 = apertado).
    inline uint16_t buttons(uint64_t tick)
    {
        static const std::vector<Press> presses = [] {
            std::vector<Press> loaded;
            std::ifstream in(path());
            for (Press press{}; in >> press.start >> press.end >> press.mask;)
                loaded.push_back(press);
            std::printf("[ghost_pad] %zu toques no roteiro\n", loaded.size());
            return loaded;
        }();
        for (const Press &press : presses)
            if (tick >= press.start && tick < press.end)
                return static_cast<uint16_t>(~press.mask);
        return 0xFFFFu;
    }
}
