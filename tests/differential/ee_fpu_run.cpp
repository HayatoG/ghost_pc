// Executa o C++ levantado de COP1: entrada "caso fs ft fd acc fcr31" (hex), saida "fd acc fcr31".
// Registradores fixos: fs = $f1, ft = $f2, fd = $f3.
// Com o argumento "trunc" o host arredonda para zero; sem ele usa o padrao, como o runtime faz.
#include "ps2_runtime_macros.h"
#include <bit>
#include <cstdio>
#include <memory>
#include "cases.inc"

int main(int argc, char**)
{
    if (argc > 1)
        _MM_SET_ROUNDING_MODE(_MM_ROUND_TOWARD_ZERO);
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
