// VF00 do VU0 e' constante (0,0,0,1): uma instrucao pode te-lo como destino (o jogo usa VSUB vf0 so' pelas
// flags), mas o valor nao muda. O lifter fixado grava no registrador; aqui o codigo emitido e' envolvido para
// preserva-lo, mantendo os demais efeitos da instrucao.
#pragma once
#include <string>

namespace ps2recomp
{
    inline std::string ghostKeepVf0(std::string code)
    {
        if (code.find("ctx->vu0_vf[0] = ") == std::string::npos)
            return code;
        return "{ const __m128 ghost_vf0 = ctx->vu0_vf[0]; " + code + " ctx->vu0_vf[0] = ghost_vf0; }";
    }
}
