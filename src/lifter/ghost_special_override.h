// MOVZ/MOVN no R5900 copiam so' os 64 bits baixos; o lifter fixado copia os 128. Devolve "" nas demais.
// Conferido por tests/differential/test_ee_upper.py.
#pragma once
#include "ps2recomp/types.h"
#include <string>

namespace ps2recomp
{
    inline std::string ghostSpecialOverride(const Instruction &inst)
    {
        const uint32_t raw = inst.raw, funct = raw & 0x3F;
        if ((raw >> 26) != 0 || (funct != 0x0A && funct != 0x0B))
            return {};
        const std::string rs = std::to_string((raw >> 21) & 0x1F), rt = std::to_string((raw >> 16) & 0x1F),
                          rd = std::to_string((raw >> 11) & 0x1F);
        return "if (GPR_U64(ctx, " + rt + (funct == 0x0A ? ") == 0) " : ") != 0) ") + "SET_GPR_U64(ctx, " + rd +
               ", GPR_U64(ctx, " + rs + "));";
    }
}
