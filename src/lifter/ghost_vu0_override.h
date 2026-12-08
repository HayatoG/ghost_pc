// Desvia para src/ee/ghost_vu0.h as operacoes VU0 que o lifter fixado traduz errado. Devolve "" nas demais.
#pragma once
#include "ps2recomp/types.h"
#include <string>

namespace ps2recomp
{
    inline std::string ghostVu0Override(const Instruction &inst)
    {
        const uint32_t raw = inst.raw;
        // COP2 com CO=1 e funct 0x3C-0x3F: grupo estendido, indice repartido entre os bits 6-10 e 0-1
        if ((raw >> 26) != 0x12 || ((raw >> 25) & 1) == 0 || (raw & 0x3C) != 0x3C)
            return {};
        const uint32_t index = (((raw >> 6) & 0x1F) << 2) | (raw & 3);
        const std::string ft = std::to_string((raw >> 16) & 0x1F), fs = std::to_string((raw >> 11) & 0x1F);
        const std::string fsf = std::to_string((raw >> 21) & 3), ftf = std::to_string((raw >> 23) & 3);
        switch (index)
        {
        case 0x1F: return "ghost_vu0::vclip(ctx, " + fs + ", " + ft + ");";
        case 0x38: return "ghost_vu0::vdiv(ctx, " + fs + ", " + fsf + ", " + ft + ", " + ftf + ");";
        case 0x39: return "ghost_vu0::vsqrt(ctx, " + ft + ", " + ftf + ");";
        case 0x3A: return "ghost_vu0::vrsqrt(ctx, " + fs + ", " + fsf + ", " + ft + ", " + ftf + ");";
        default: return {};
        }
    }
}
