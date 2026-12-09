// Desvia para src/ee/ghost_vu0.h as operacoes VU0 que o lifter fixado traduz errado. Devolve "" nas demais.
// ghostVu0Flags completa as flags das operacoes FMAC.
#pragma once
#include "ps2recomp/types.h"
#include <string>

namespace ps2recomp
{
    // Acrescenta o calculo das flags MAC/status as operacoes FMAC do VU0 (soma, subtracao, produto e
    // acumulacao; MAX, MINI, ABS, MOVE, conversoes e CLIP nao as alteram). O lifter fixado nao as calcula.
    inline std::string ghostVu0Flags(const Instruction &inst, std::string code)
    {
        const uint32_t raw = inst.raw;
        if ((raw >> 26) != 0x12 || ((raw >> 25) & 1) == 0)
            return code;
        const uint32_t funct = raw & 0x3F, mask = (raw >> 21) & 0xF;
        std::string target, keep;
        if (funct >= 0x3C) // destino no acumulador
        {
            const uint32_t index = (((raw >> 6) & 0x1F) << 2) | (raw & 3);
            const bool fmac = index <= 0x0F || (index >= 0x18 && index <= 0x1C) || index == 0x1E ||
                              (index >= 0x20 && index <= 0x2A) || (index >= 0x2C && index <= 0x2E);
            if (!fmac)
                return code;
            target = "ctx->vu0_acc";
            if (index == 0x2E) // OPMULA
                keep = ", 0x1111u";
        }
        else // destino em vf[fd]
        {
            const bool fmac = funct <= 0x0F || (funct >= 0x18 && funct <= 0x1C) || funct == 0x1E ||
                              (funct >= 0x20 && funct <= 0x2A) || (funct >= 0x2C && funct <= 0x2E);
            if (!fmac)
                return code;
            target = "ctx->vu0_vf[" + std::to_string((raw >> 6) & 0x1F) + "]";
            if (funct == 0x2E) // OPMSUB
                keep = ", 0x1111u";
        }
        return code + " ghost_vu0::flags(ctx, " + target + ", " + std::to_string(mask) + keep + ");";
    }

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
        // gerador aleatorio: o lifter fixado nao gravava o destino do VRNEXT
        case 0x40: return "ghost_vu0::vrnext(ctx, " + ft + ", " + std::to_string((raw >> 21) & 0xF) + ");";
        case 0x41: return "ghost_vu0::vrget(ctx, " + ft + ", " + std::to_string((raw >> 21) & 0xF) + ");";
        case 0x42: return "ghost_vu0::vrinit(ctx, " + fs + ", " + fsf + ");";
        case 0x43: return "ghost_vu0::vrxor(ctx, " + fs + ", " + fsf + ");";
        default: return {};
        }
    }
}
