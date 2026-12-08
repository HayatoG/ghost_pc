// Executa o C++ levantado de COP1: entrada "caso fs ft fd acc fcr31" (hex), saida "fd acc fcr31".
// Registradores fixos: fs = $f1, ft = $f2, fd = $f3.
// Roda no modo de ponto flutuante do runtime (src/ee/ghost_fp_mode.h); com o argumento "host" usa o
// padrao do compilador, para medir o efeito.
#include "ps2_runtime_macros.h"
#include "../../src/ee/ghost_fp_mode.h"
#include <bit>
#include <cstdio>
#include <memory>
#include "cases.inc"

int main(int argc, char**)
{
    if (argc == 1)
        ghost_set_guest_fp_mode();
    auto ctx = std::make_unique<R5900Context>();
    unsigned index = 0, fs = 0, ft = 0, fd = 0, acc = 0, fcr = 0;
    while (std::scanf("%u %x %x %x %x %x", &index, &fs, &ft, &fd, &acc, &fcr) == 6)
    {
        ctx->f[1] = std::bit_cast<float>(fs);
        ctx->f[2] = std::bit_cast<float>(ft);
        ctx->f[3] = std::bit_cast<float>(fd);
        ctx->f_acc = std::bit_cast<float>(acc);
        ctx->fcr31 = fcr;
        kOps[index](nullptr, ctx.get(), nullptr);
        std::printf("%x %x %x\n", std::bit_cast<unsigned>(ctx->f[3]), std::bit_cast<unsigned>(ctx->f_acc), ctx->fcr31);
    }
}
