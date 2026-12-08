// Modo de ponto flutuante da thread que executa o guest: a FPU e as VUs do PS2 truncam (arredondam para
// zero). Usado pelo runtime (GameThread, via tools/patch_lifter.py) e pelo oraculo da FPU.
// Vale para tudo que roda nessa thread, inclusive o HLE chamado pelo jogo.
#pragma once
#include <xmmintrin.h>

inline void ghost_set_guest_fp_mode()
{
    _MM_SET_ROUNDING_MODE(_MM_ROUND_TOWARD_ZERO);
}
