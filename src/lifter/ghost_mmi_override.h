// Desvia para src/ee/ghost_mmi.h as MMI que o lifter fixado traduz errado. Devolve "" nas demais.
#pragma once
#include "ps2recomp/types.h"
#include <string>

namespace ps2recomp
{
    inline std::string ghostMmiOverride(const Instruction &inst)
    {
        const uint32_t funct = inst.raw & 0x3F, sa = (inst.raw >> 6) & 0x1F;
        const uint32_t rs = (inst.raw >> 21) & 0x1F, rt = (inst.raw >> 16) & 0x1F, rd = (inst.raw >> 11) & 0x1F;
        if (funct == 0x34 || funct == 0x36) // PSLLH, PSRLH: o terceiro argumento e' o deslocamento
            return std::string("ghost_mmi::") + (funct == 0x34 ? "psllh" : "psrlh") + "(ctx, " +
                   std::to_string(rd) + ", " + std::to_string(rt) + ", " + std::to_string(sa) + ");";
        const char *name = nullptr;
        const uint32_t key = (funct << 8) | sa;
        switch (key)
        {
        case 0x2801: name = "pabsw"; break;
        case 0x2805: name = "pabsh"; break;
        case 0x2814: name = "padduh"; break;
        case 0x2815: name = "psubuh"; break;
        case 0x0900: name = "pmaddw"; break;
        case 0x0902: name = "psllvw"; break;
        case 0x0903: name = "psrlvw"; break;
        case 0x0904: name = "pmsubw"; break;
        case 0x0908: name = "pmfhi"; break;
        case 0x0909: name = "pmflo"; break;
        case 0x090A: name = "pinth"; break;
        case 0x090C: name = "pmultw"; break;
        case 0x090D: name = "pdivw"; break;
        case 0x0910: name = "pmaddh"; break;
        case 0x0911: name = "phmadh"; break;
        case 0x0914: name = "pmsubh"; break;
        case 0x0915: name = "phmsbh"; break;
        case 0x091A: name = "pexeh"; break;
        case 0x091B: name = "prevh"; break;
        case 0x091C: name = "pmulth"; break;
        case 0x091D: name = "pdivbw"; break;
        case 0x091E: name = "pexew"; break;
        case 0x091F: name = "prot3w"; break;
        case 0x2900: name = "pmadduw"; break;
        case 0x2903: name = "psravw"; break;
        case 0x2908: name = "pmthi"; break;
        case 0x2909: name = "pmtlo"; break;
        case 0x290A: name = "pinteh"; break;
        case 0x290C: name = "pmultuw"; break;
        case 0x290D: name = "pdivuw"; break;
        case 0x291A: name = "pexch"; break;
        case 0x291E: name = "pexcw"; break;
        default: return {};
        }
        return std::string("ghost_mmi::") + name + "(ctx, " + std::to_string(rd) + ", " + std::to_string(rs) +
               ", " + std::to_string(rt) + ");";
    }
}
