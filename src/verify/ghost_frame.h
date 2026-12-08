// Q9: grava o quadro apresentado e a VRAM do port para comparar com a referencia (tools/compare_frame.py).
// Desligada sem GHOST_FRAME_DUMP. Regrava o mesmo arquivo a cada ~2 s de jogo; vale o ultimo.
// Com GHOST_FRAME_KEEP guarda um arquivo por captura (<destino>.<tick>), para ver a sequencia de telas.
//
// Formato (little-endian): "GFD1", pmode, smode2, dispfb1, display1, dispfb2, display2, tick (u64 cada),
// largura, altura, bytes de VRAM (u32 cada), quadro RGBA (largura x altura), VRAM crua.
#pragma once
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>
#include <vector>

namespace ghost_frame
{
    constexpr uint64_t kTicksBetweenDumps = 100;
    constexpr uint32_t kHostStride = 640u * 4u; // passo das linhas do quadro apresentado pelo runtime

    template <class Request, class Frame, class Backend>
    inline void dump(const Request &request, const Frame &frame, Backend &backend)
    {
        static const char *target = std::getenv("GHOST_FRAME_DUMP");
        static uint64_t next = kTicksBetweenDumps;
        if (!target || request.vsyncTick < next || frame.pixels.empty())
            return;
        const size_t row = static_cast<size_t>(frame.width) * 4u;
        if (!row || row > kHostStride || frame.pixels.size() < static_cast<size_t>(frame.height) * kHostStride)
            return;
        next = request.vsyncTick + kTicksBetweenDumps;

        std::vector<uint8_t> vram;
        backend.SnapshotVram(vram);

        const std::string temporary = std::string(target) + ".tmp";
        {
            std::ofstream out(temporary, std::ios::binary);
            const uint64_t registers[7] = {request.pmode, request.smode2, request.dispfb1, request.display1,
                                           request.dispfb2, request.display2, request.vsyncTick};
            const uint32_t sizes[3] = {frame.width, frame.height, static_cast<uint32_t>(vram.size())};
            out.write("GFD1", 4);
            out.write(reinterpret_cast<const char *>(registers), sizeof(registers));
            out.write(reinterpret_cast<const char *>(sizes), sizeof(sizes));
            for (uint32_t y = 0; y < frame.height; ++y)
                out.write(reinterpret_cast<const char *>(frame.pixels.data() + y * static_cast<size_t>(kHostStride)), row);
            out.write(reinterpret_cast<const char *>(vram.data()), vram.size());
        }
        std::error_code ignored;
        static const bool keep = std::getenv("GHOST_FRAME_KEEP") != nullptr;
        const std::string final = keep ? std::string(target) + "." + std::to_string(request.vsyncTick) : std::string(target);
        std::filesystem::rename(temporary, final, ignored);
    }
}
