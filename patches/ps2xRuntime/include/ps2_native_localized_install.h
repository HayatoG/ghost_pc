#ifndef PS2_NATIVE_LOCALIZED_INSTALL_H
#define PS2_NATIVE_LOCALIZED_INSTALL_H

// Installs localized copies (ps2_native_localized.h) in the function table, or verifies them against the original
// generated code. Hand-written sources only: needs the full PS2Runtime (not the runner's light view).
//
// Native mode: every table slot that points to the original generated function (its entry and the resume labels
// the scheduler dispatches to) points to the localized copy instead. The copy has the same entry switch, exits and
// runtime calls, so the scheduler sees exactly the same sequence of events.
//
// Verify mode: the same slots point to a trampoline that, for each host invocation ("segment"), first runs the
// localized copy in a Ps2NativeShadowEnv on a copy of the context (no effect on the game), then the ORIGINAL on
// the real state (the game always continues with the original's result), and compares registers, the RDRAM
// pages the copy wrote (or all of RDRAM in "full" mode) and the scratchpad. Segments in which the original left
// at a checkpoint or dispatch that was due (preemption) are counted as inconclusive: the shadow never preempts.
// Known blind spot of the default mode: a page the original wrote and the copy never touched; "full" covers it.

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <string>
#include <utility>
#include <vector>

#include "ps2_native_localized.h"
#include "ps2_runtime.h"

namespace ps2_native_localized
{
    enum class Mode
    {
        Off,
        Native,
        Verify,
    };

    struct Options
    {
        Mode mode = Mode::Native;
        bool fullMemory = false; // verify: compare all of RDRAM, not only the pages the copy wrote
        uint32_t every = 1;      // verify one segment in N (the others run the original)
        uint32_t maxReports = 10;
    };

    // nativeVar=0|off disables the copies; verifyVar=1|on|full turns on verification (wins over nativeVar);
    // everyVar=N verifies one segment in N.
    inline Options optionsFromEnvironment(const char *nativeVar, const char *verifyVar, const char *everyVar)
    {
        Options options;
        const char *native = std::getenv(nativeVar);
        if (native != nullptr && (std::strcmp(native, "0") == 0 || std::strcmp(native, "off") == 0))
        {
            options.mode = Mode::Off;
        }
        const char *verify = std::getenv(verifyVar);
        if (verify != nullptr && verify[0] != '\0' && std::strcmp(verify, "0") != 0 && std::strcmp(verify, "off") != 0)
        {
            options.mode = Mode::Verify;
            options.fullMemory = std::strcmp(verify, "full") == 0;
        }
        const char *every = std::getenv(everyVar);
        if (every != nullptr)
        {
            const long value = std::strtol(every, nullptr, 10);
            options.every = value > 1 ? static_cast<uint32_t>(value) : 1u;
        }
        return options;
    }

    namespace detail
    {
        constexpr size_t kMaxVerified = 64;

        struct VerifyState
        {
            const Ps2LocalizedFunctionInfo *functions = nullptr;
            size_t count = 0;
            std::vector<PS2Runtime::RecompiledFunction> originals;
            std::vector<int32_t> slotIndex;
            uint32_t slotBase = 0;
            std::vector<uint32_t> preemptPcs;
            Options options;
            std::string tag;
            Ps2NativeShadowEnv shadow;
            R5900Context shadowCtx;
            std::vector<uint8_t> snapshot;
            bool active = false;
            uint64_t calls = 0;
            uint64_t verified = 0;
            uint64_t sampledOut = 0;
            uint64_t preempted = 0;
            uint64_t unsupported = 0;
            uint64_t divergences = 0;
        };

        inline VerifyState &state()
        {
            static VerifyState s;
            return s;
        }

        inline std::string hex128(const void *data)
        {
            uint64_t parts[2];
            std::memcpy(parts, data, sizeof(parts));
            char text[48];
            std::snprintf(text, sizeof(text), "%016llx_%016llx", static_cast<unsigned long long>(parts[1]),
                          static_cast<unsigned long long>(parts[0]));
            return text;
        }

        inline std::string hex32(uint32_t value)
        {
            char text[16];
            std::snprintf(text, sizeof(text), "0x%08x", value);
            return text;
        }

        inline std::string hexBytes(const uint8_t *data, size_t size)
        {
            std::string text;
            char byte[4];
            for (size_t i = 0; i < size; ++i)
            {
                std::snprintf(byte, sizeof(byte), "%02x", data[i]);
                text += byte;
            }
            return text;
        }

        // First difference between the original's context and the copy's, or "".
        inline std::string compareContext(const R5900Context &original, const R5900Context &copy)
        {
            for (int i = 0; i < 32; ++i)
            {
                if (std::memcmp(&original.r[i], &copy.r[i], 16) != 0)
                {
                    return "r[" + std::to_string(i) + "] original=" + hex128(&original.r[i]) + " nativo=" + hex128(&copy.r[i]);
                }
            }
            for (int i = 0; i < 32; ++i)
            {
                if (std::memcmp(&original.vu0_vf[i], &copy.vu0_vf[i], 16) != 0)
                {
                    return "vf[" + std::to_string(i) + "] original=" + hex128(&original.vu0_vf[i]) + " nativo=" + hex128(&copy.vu0_vf[i]);
                }
            }
            if (std::memcmp(&original.vu0_acc, &copy.vu0_acc, 16) != 0)
            {
                return "acc original=" + hex128(&original.vu0_acc) + " nativo=" + hex128(&copy.vu0_acc);
            }
            uint32_t a = 0;
            uint32_t b = 0;
            std::memcpy(&a, &original.vu0_q, 4);
            std::memcpy(&b, &copy.vu0_q, 4);
            if (a != b)
            {
                return "q original=" + hex32(a) + " nativo=" + hex32(b);
            }
            if (original.vu0_mac_flags != copy.vu0_mac_flags)
            {
                return "mac original=" + hex32(original.vu0_mac_flags) + " nativo=" + hex32(copy.vu0_mac_flags);
            }
            for (int i = 0; i < 32; ++i)
            {
                std::memcpy(&a, &original.f[i], 4);
                std::memcpy(&b, &copy.f[i], 4);
                if (a != b)
                {
                    return "f[" + std::to_string(i) + "] original=" + hex32(a) + " nativo=" + hex32(b);
                }
            }
            if (original.fcr31 != copy.fcr31)
            {
                return "fcr31 original=" + hex32(original.fcr31) + " nativo=" + hex32(copy.fcr31);
            }
            if (original.pc != copy.pc)
            {
                return "pc original=" + hex32(original.pc) + " nativo=" + hex32(copy.pc);
            }
            if (original.branch_pc != copy.branch_pc || original.in_delay_slot != copy.in_delay_slot)
            {
                return "branch_pc/in_delay_slot original=" + hex32(original.branch_pc) + "/" +
                       std::to_string(original.in_delay_slot) + " nativo=" + hex32(copy.branch_pc) + "/" +
                       std::to_string(copy.in_delay_slot);
            }
            const auto *x = reinterpret_cast<const uint8_t *>(&original);
            const auto *y = reinterpret_cast<const uint8_t *>(&copy);
            for (size_t i = 0; i < sizeof(R5900Context); ++i)
            {
                if (x[i] != y[i])
                {
                    return "outro campo do contexto, offset " + std::to_string(i);
                }
            }
            return {};
        }

        inline std::string compareBlock(uint32_t guestBase, const uint8_t *original, const uint8_t *copy, size_t size,
                                        const char *space)
        {
            if (std::memcmp(original, copy, size) == 0)
            {
                return {};
            }
            size_t first = 0;
            while (original[first] == copy[first])
            {
                ++first;
            }
            const size_t start = first & ~static_cast<size_t>(15);
            const size_t length = std::min<size_t>(16, size - start);
            return std::string(space) + " " + hex32(guestBase + static_cast<uint32_t>(first)) + " original=" +
                   hexBytes(original + start, length) + " nativo=" + hexBytes(copy + start, length) +
                   " (bloco de " + hex32(guestBase + static_cast<uint32_t>(start)) + ")";
        }

        inline std::string compareMemory(VerifyState &s, const uint8_t *rdram, const uint8_t *scratchpad)
        {
            const Ps2NativeShadowEnv &shadow = s.shadow;
            if (s.options.fullMemory)
            {
                for (uint32_t page = 0; page < Ps2NativeShadowEnv::kPageCount; ++page)
                {
                    const size_t offset = static_cast<size_t>(page) << Ps2NativeShadowEnv::kPageShift;
                    const uint8_t *expected = shadow.page(page) != nullptr ? shadow.page(page) : shadow.base() + offset;
                    std::string diff = compareBlock(static_cast<uint32_t>(offset), rdram + offset, expected,
                                                    Ps2NativeShadowEnv::kPageSize, "mem");
                    if (!diff.empty())
                    {
                        return diff;
                    }
                }
            }
            else
            {
                std::vector<uint32_t> pages = shadow.touchedPages();
                std::sort(pages.begin(), pages.end());
                for (uint32_t page : pages)
                {
                    const size_t offset = static_cast<size_t>(page) << Ps2NativeShadowEnv::kPageShift;
                    std::string diff = compareBlock(static_cast<uint32_t>(offset), rdram + offset, shadow.page(page),
                                                    Ps2NativeShadowEnv::kPageSize, "mem");
                    if (!diff.empty())
                    {
                        return diff;
                    }
                }
            }
            if (scratchpad != nullptr)
            {
                return compareBlock(PS2_SCRATCHPAD_BASE, scratchpad, shadow.scratch(), PS2_SCRATCHPAD_SIZE, "scratchpad");
            }
            return {};
        }

        inline void printSummary(const VerifyState &s)
        {
            std::cout << "[" << s.tag << "] verify: " << s.verified << " segments compared, " << s.divergences
                      << " divergences, " << s.preempted << " preempted (skipped), " << s.unsupported
                      << " unsupported (skipped), " << s.sampledOut << " not sampled" << std::endl;
        }

        inline bool shouldPrintSummary(uint64_t verified)
        {
            return verified == 1 || verified == 1000 || verified == 10000 || (verified % 100000u) == 0;
        }

        inline void runVerified(size_t index, uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            VerifyState &s = state();
            const PS2Runtime::RecompiledFunction original = s.originals[index];
            if (s.active)
            {
                original(rdram, ctx, runtime); // nested call inside a segment under verification
                return;
            }
            ++s.calls;
            if (s.options.every > 1 && (s.calls % s.options.every) != 0)
            {
                ++s.sampledOut;
                original(rdram, ctx, runtime);
                return;
            }

            struct ActiveGuard
            {
                bool &flag;
                ~ActiveGuard() { flag = false; }
            } guard{s.active};
            s.active = true;

            const uint32_t entryPc = ctx->pc;
            std::memcpy(static_cast<void *>(&s.shadowCtx), ctx, sizeof(R5900Context));
            const uint8_t *base = rdram;
            if (s.options.fullMemory)
            {
                s.snapshot.resize(PS2_RAM_SIZE);
                std::memcpy(s.snapshot.data(), rdram, PS2_RAM_SIZE);
                base = s.snapshot.data();
            }
            uint8_t *scratchpad = runtime->memory().getScratchpad();
            s.shadow.begin(base, scratchpad, s.functions, s.slotIndex.data(), s.slotBase,
                           static_cast<uint32_t>(s.slotIndex.size()));
            s.functions[index].shadow(&s.shadowCtx, s.shadow);

            original(rdram, ctx, runtime);

            if (s.shadow.unsupported() != nullptr)
            {
                ++s.unsupported;
                return;
            }
            if (std::binary_search(s.preemptPcs.begin(), s.preemptPcs.end(), ctx->pc))
            {
                ++s.preempted;
                return;
            }
            ++s.verified;
            std::string diff = compareContext(*ctx, s.shadowCtx);
            if (diff.empty())
            {
                diff = compareMemory(s, rdram, scratchpad);
            }
            if (!diff.empty())
            {
                ++s.divergences;
                if (s.divergences <= s.options.maxReports)
                {
                    std::cerr << "[" << s.tag << "] VERIFY DIVERGENCE #" << s.divergences << " in "
                              << s.functions[index].name << " (segment entered at pc=" << hex32(entryPc)
                              << ", exit pc=" << hex32(ctx->pc) << "): " << diff << std::endl;
                }
                if (s.divergences == 1)
                {
                    printSummary(s);
                }
            }
            if (shouldPrintSummary(s.verified))
            {
                printSummary(s);
            }
        }

        template <size_t I>
        void verifyTrampoline(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            runVerified(I, rdram, ctx, runtime);
        }

        template <size_t... I>
        constexpr std::array<PS2Runtime::RecompiledFunction, sizeof...(I)> makeTrampolines(std::index_sequence<I...>)
        {
            return {&verifyTrampoline<I>...};
        }

        inline const std::array<PS2Runtime::RecompiledFunction, kMaxVerified> &trampolines()
        {
            static const auto table = makeTrampolines(std::make_index_sequence<kMaxVerified>{});
            return table;
        }
    }

    // Returns the number of table slots redirected. tag prefixes the log lines.
    inline size_t install(PS2Runtime &runtime, const Ps2LocalizedFunctionInfo *functions, size_t count,
                          const Options &options, const char *tag)
    {
        if (options.mode == Mode::Off)
        {
            std::cout << "[" << tag << "] native copies disabled; the generated code runs" << std::endl;
            return 0;
        }
        if (count > detail::kMaxVerified)
        {
            std::cerr << "[" << tag << "] only the first " << detail::kMaxVerified << " localized functions are used" << std::endl;
            count = detail::kMaxVerified;
        }

        detail::VerifyState &s = detail::state();
        s.functions = functions;
        s.count = count;
        s.options = options;
        s.tag = tag;
        s.originals.assign(count, nullptr);
        s.preemptPcs.clear();

        uint32_t low = UINT32_MAX;
        uint32_t high = 0;
        for (size_t i = 0; i < count; ++i)
        {
            low = std::min(low, functions[i].start);
            high = std::max(high, functions[i].end);
            s.preemptPcs.insert(s.preemptPcs.end(), functions[i].preemptPcs, functions[i].preemptPcs + functions[i].preemptCount);
        }
        std::sort(s.preemptPcs.begin(), s.preemptPcs.end());
        s.slotBase = low & ~3u;
        s.slotIndex.assign(high > low ? (high - s.slotBase + 3u) / 4u : 0u, -1);

        // Collect first: replacing changes what lookupFunction returns for overlapping ranges.
        std::vector<std::pair<uint32_t, size_t>> slots;
        for (size_t i = 0; i < count; ++i)
        {
            const Ps2LocalizedFunctionInfo &info = functions[i];
            if (!runtime.hasFunction(info.start))
            {
                std::cerr << "[" << tag << "] " << info.name << " is not in the function table; skipped" << std::endl;
                continue;
            }
            s.originals[i] = runtime.lookupFunction(info.start);
            for (uint32_t address = info.start; address < info.end; address += 4u)
            {
                if (runtime.hasFunction(address) && runtime.lookupFunction(address) == s.originals[i])
                {
                    slots.emplace_back(address, i);
                }
            }
        }

        std::vector<size_t> perFunction(count, 0);
        for (const auto &[address, i] : slots)
        {
            const PS2Runtime::RecompiledFunction target =
                options.mode == Mode::Verify ? detail::trampolines()[i] : functions[i].live;
            if (runtime.replaceFunction(address, target))
            {
                s.slotIndex[(address - s.slotBase) / 4u] = static_cast<int32_t>(i);
                ++perFunction[i];
            }
        }

        size_t total = 0;
        for (size_t i = 0; i < count; ++i)
        {
            total += perFunction[i];
            std::cout << "[" << tag << "] " << functions[i].name << ": " << perFunction[i] << " slots (source sha256 "
                      << std::string(functions[i].sourceHash).substr(0, 12) << ")" << std::endl;
        }
        if (options.mode == Mode::Verify)
        {
            std::cout << "[" << tag << "] VERIFY mode: the original code runs; the native copies run in a shadow and are compared"
                      << (options.fullMemory ? " (all of RDRAM)" : " (pages written by the copy)")
                      << ", one segment in " << options.every << std::endl;
        }
        else
        {
            std::cout << "[" << tag << "] native copies installed: " << count << " functions, " << total << " slots"
                      << std::endl;
        }
        return total;
    }
}

#endif // PS2_NATIVE_LOCALIZED_INSTALL_H
