// Q8: captura o estado de entrada e saida de funcoes reais do jogo para reexecuta-las no PCSX2
// (tools/verify_functions.py). Desligada sem GHOST_VERIFY_DIR. So' a thread executora do guest chama.
//
// Uma amostra e' descartada se a funcao (ou algo que ela chame) fizer syscall, entrar num stub do HLE, tocar
// registrador de hardware, rodar microprograma de VU0 ou nao voltar ao ponto de chamada.
//
// Formato do arquivo (little-endian), um por amostra: "GVF1", alvo, retorno, estado de entrada, estado de
// saida (kStateBytes cada), n paginas de entrada, n paginas de saida, e entao (indice, 4096 bytes) por
// pagina. Entrada: paginas que mudaram desde a amostra anterior (a primeira traz todas). Saida: paginas que
// a funcao alterou. Indices >= kRamPages sao o scratchpad.
#pragma once
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace ghost_verify
{
    constexpr uint32_t kPage = 4096;
    constexpr uint32_t kRamPages = 0x02000000u / kPage;
    constexpr uint32_t kSprPages = 0x4000u / kPage;
    constexpr uint32_t kStateBytes = 1312;
    constexpr int kAttempts = 3; // tentativas por funcao antes de desistir dela

    struct State
    {
        std::string folder;
        std::unordered_set<uint32_t> forbidden, done;
        std::unordered_map<uint32_t, int> failures;
        std::unordered_map<std::string, uint32_t> discarded;
        std::vector<uint8_t> previous, entry; // RAM + scratchpad
        uint8_t entryState[kStateBytes]{};
        uint32_t wanted = 0, saved = 0, target = 0, back = 0;
        uint64_t from = 0; // tick de vsync a partir do qual amostrar (GHOST_VERIFY_FROM)
        const char *reason = nullptr;
        bool active = false;
    };

    inline State *state()
    {
        static const std::unique_ptr<State> instance = []() -> std::unique_ptr<State>
        {
            const char *folder = std::getenv("GHOST_VERIFY_DIR");
            const char *wanted = std::getenv("GHOST_VERIFY_N");
            const char *forbidden = std::getenv("GHOST_VERIFY_FORBID");
            if (!folder || !wanted || !forbidden)
                return nullptr;
            auto s = std::make_unique<State>();
            s->folder = folder;
            s->wanted = static_cast<uint32_t>(std::strtoul(wanted, nullptr, 10));
            if (const char *from = std::getenv("GHOST_VERIFY_FROM"))
                s->from = std::strtoull(from, nullptr, 10);
            std::ifstream list(forbidden);
            for (std::string line; std::getline(list, line);)
                if (!line.empty())
                    s->forbidden.insert(static_cast<uint32_t>(std::strtoul(line.c_str(), nullptr, 16)));
            if (s->forbidden.empty())
            {
                std::fprintf(stderr, "[ghost_verify] lista de stubs vazia: captura desligada\n");
                return nullptr;
            }
            return s;
        }();
        return instance.get();
    }

    inline void taint(const char *reason)
    {
        if (State *s = state(); s && s->active && !s->reason)
            s->reason = reason;
    }

    inline void io(uint32_t vaddr)
    {
        const uint32_t physical = vaddr & 0x1FFFFFFFu;
        if ((vaddr >> 28) != 0x7u && physical >= 0x10000000u && physical < 0x14000000u)
            taint("hardware");
    }

    template <class Context>
    void pack(const Context &ctx, uint8_t *out)
    {
        std::memset(out, 0, kStateBytes);
        auto put = [out](uint32_t offset, const void *data, size_t size) { std::memcpy(out + offset, data, size); };
        put(0, ctx.r, 512);
        put(512, ctx.vu0_vf, 512);
        put(1024, &ctx.vu0_acc, 16);
        put(1040, ctx.f, 128);
        put(1168, &ctx.hi, 8);
        put(1176, &ctx.lo, 8);
        put(1184, &ctx.hi1, 8);
        put(1192, &ctx.lo1, 8);
        const uint32_t status = ctx.vu0_status;
        const uint32_t words[7] = {ctx.sa, ctx.fcr31, 0, 0, 0, 0, status};
        put(1200, words, 8);
        put(1208, &ctx.f_acc, 4);
        put(1212, &ctx.vu0_q, 4);
        put(1216, &ctx.vu0_i, 4);
        put(1220, &ctx.vu0_mac_flags, 4);
        put(1224, &status, 4);
        put(1228, &ctx.vu0_clip_flags, 4);
        for (uint32_t index = 0; index < 16; ++index)
        {
            const uint32_t value = ctx.vi[index];
            put(1232 + index * 4, &value, 4);
        }
        const uint32_t random = static_cast<uint32_t>(_mm_cvtsi128_si32(_mm_castps_si128(ctx.vu0_r)));
        put(1296, &random, 4);
        // vi0 e' sempre zero: a posicao dele leva o bit EIE do Status (rotinas DI/EI o leem).
        const uint32_t eie = ctx.cop0_status & 0x10000u;
        put(1232, &eie, 4);
    }

    // Um por chamada interceptada; o destrutor cancela se a funcao sair por excecao.
    template <class Context>
    class Scope
    {
    public:
        Scope(const uint8_t *rdram, const uint8_t *scratchpad, const Context &ctx, uint32_t target, uint32_t back,
              uint64_t tick)
            : m_rdram(rdram), m_scratchpad(scratchpad)
        {
            State *s = state();
            if (!s)
                return;
            if (s->forbidden.count(target))
            {
                taint("stub");
                return;
            }
            if (s->active || tick < s->from || s->saved >= s->wanted || s->done.count(target) || s->failures[target] >= kAttempts)
                return;
            m_owner = true;
            s->active = true;
            s->reason = nullptr;
            s->target = target;
            s->back = back;
            snapshot(s->entry);
            pack(ctx, s->entryState);
        }

        ~Scope()
        {
            if (m_owner)
                drop("excecao ou troca de thread");
        }

        void finish(const Context &ctx)
        {
            if (!m_owner)
                return;
            State *s = state();
            if (s->reason)
                return drop(s->reason);
            if (ctx.pc != s->back)
                return drop("nao voltou ao chamador");
            write(*s, ctx);
            m_owner = false;
            s->active = false;
        }

    private:
        void snapshot(std::vector<uint8_t> &into) const
        {
            into.resize((kRamPages + kSprPages) * static_cast<size_t>(kPage));
            std::memcpy(into.data(), m_rdram, kRamPages * static_cast<size_t>(kPage));
            std::memcpy(into.data() + kRamPages * static_cast<size_t>(kPage), m_scratchpad, kSprPages * kPage);
        }

        void drop(const char *reason)
        {
            State *s = state();
            ++s->failures[s->target];
            ++s->discarded[reason];
            m_owner = false;
            s->active = false;
        }

        void write(State &s, const Context &ctx)
        {
            std::vector<uint8_t> after;
            snapshot(after);
            std::vector<uint32_t> in, out;
            for (uint32_t page = 0; page < kRamPages + kSprPages; ++page)
            {
                const size_t offset = page * static_cast<size_t>(kPage);
                if (s.previous.empty() || std::memcmp(s.previous.data() + offset, s.entry.data() + offset, kPage))
                    in.push_back(page);
                if (std::memcmp(s.entry.data() + offset, after.data() + offset, kPage))
                    out.push_back(page);
            }
            uint8_t exitState[kStateBytes];
            pack(ctx, exitState);
            char name[32];
            std::snprintf(name, sizeof(name), "/%05u.gvf", s.saved);
            std::ofstream file(s.folder + name, std::ios::binary);
            auto word = [&file](uint32_t value) { file.write(reinterpret_cast<const char *>(&value), 4); };
            auto pages = [&](const std::vector<uint32_t> &list, const std::vector<uint8_t> &from)
            {
                for (const uint32_t page : list)
                {
                    word(page);
                    file.write(reinterpret_cast<const char *>(from.data() + page * static_cast<size_t>(kPage)), kPage);
                }
            };
            file.write("GVF1", 4);
            word(s.target);
            word(s.back);
            file.write(reinterpret_cast<const char *>(s.entryState), kStateBytes);
            file.write(reinterpret_cast<const char *>(exitState), kStateBytes);
            word(static_cast<uint32_t>(in.size()));
            word(static_cast<uint32_t>(out.size()));
            pages(in, s.entry);
            pages(out, after);
            if (!file)
            {
                std::fprintf(stderr, "[ghost_verify] falha ao gravar %s%s\n", s.folder.c_str(), name);
                return;
            }
            s.previous.swap(s.entry);
            s.done.insert(s.target);
            ++s.saved;
            std::ofstream summary(s.folder + "/discarded.txt", std::ios::trunc);
            for (const auto &[reason, count] : s.discarded)
                summary << count << ' ' << reason << '\n';
        }

        const uint8_t *m_rdram;
        const uint8_t *m_scratchpad;
        bool m_owner = false;
    };
}
