#include "ps2_sampling_profiler.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <mmsystem.h> // timeBeginPeriod/timeEndPeriod (excluded by WIN32_LEAN_AND_MEAN)
#pragma comment(lib, "winmm.lib")
#endif

namespace ps2_perf
{
    SamplingProfiler::~SamplingProfiler()
    {
        stop();
    }

    void SamplingProfiler::stop()
    {
        m_stop.store(true, std::memory_order_release);
        if (m_worker.joinable())
        {
            m_worker.join();
        }
    }

#if defined(_WIN32)
    namespace
    {
        std::atomic<HANDLE> g_vuThread{nullptr};

#if defined(_M_X64)
        // Walks the stack of a suspended thread up to the first frame inside [base, base + imageSize) and returns
        // its RVA (0 = none). Allocates nothing. Used when the sample landed in the kernel or in a system DLL, to
        // tell which of our functions is waiting there.
        uint64_t firstCallerInModule(CONTEXT context, uint64_t base, uint64_t imageSize)
        {
            constexpr int kMaxDepth = 48;
            __try
            {
                for (int depth = 0; depth < kMaxDepth && context.Rip != 0; ++depth)
                {
                    if (context.Rip >= base && context.Rip < base + imageSize)
                        return context.Rip - base;
                    DWORD64 imageBase = 0;
                    PRUNTIME_FUNCTION function = RtlLookupFunctionEntry(context.Rip, &imageBase, nullptr);
                    if (function == nullptr)
                    {
                        // leaf function: the return address is on the top of the stack
                        context.Rip = *reinterpret_cast<const DWORD64 *>(context.Rsp);
                        context.Rsp += sizeof(DWORD64);
                        continue;
                    }
                    PVOID handlerData = nullptr;
                    DWORD64 establisher = 0;
                    RtlVirtualUnwind(UNW_FLAG_NHANDLER, imageBase, context.Rip, function, &context, &handlerData,
                                     &establisher, nullptr);
                }
            }
            __except (EXCEPTION_EXECUTE_HANDLER)
            {
            }
            return 0;
        }
#else
        uint64_t firstCallerInModule(const CONTEXT &, uint64_t, uint64_t) { return 0; }
#endif

        void writeHistogram(const std::string &path, const std::string &header, const std::vector<uint64_t> &samples)
        {
            std::unordered_map<uint64_t, uint32_t> histogram;
            for (const uint64_t rva : samples)
                ++histogram[rva];
            std::vector<std::pair<uint64_t, uint32_t>> sorted(histogram.begin(), histogram.end());
            std::sort(sorted.begin(), sorted.end(),
                      [](const auto &left, const auto &right)
                      { return left.second > right.second; });
            std::ofstream out(path, std::ios::out | std::ios::trunc);
            out << header << '\n';
            for (const auto &[rva, count] : sorted)
                out << "0x" << std::hex << rva << std::dec << ' ' << count << '\n';
        }
    }

    void registerProfiledVuThread()
    {
        if (g_vuThread.load(std::memory_order_acquire) != nullptr)
            return;
        HANDLE copy = nullptr;
        if (DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &copy, 0, FALSE,
                            DUPLICATE_SAME_ACCESS))
            g_vuThread.store(copy, std::memory_order_release); // kept open until the process ends
    }

    bool SamplingProfiler::start(void *threadHandle, double delaySeconds, double durationSeconds,
                                 const std::string &outPath)
    {
        if (threadHandle == nullptr || durationSeconds <= 0.0)
        {
            return false;
        }
        m_stop.store(false, std::memory_order_release);
        m_worker = std::thread([this, threadHandle, delaySeconds, durationSeconds, outPath]()
                               { run(threadHandle, delaySeconds, durationSeconds, outPath); });
        return true;
    }

    void SamplingProfiler::run(void *threadHandle, double delaySeconds, double durationSeconds, std::string outPath)
    {
        using Clock = std::chrono::steady_clock;
        HANDLE target = static_cast<HANDLE>(threadHandle);
        const auto base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
        uint64_t imageSize = 0;
        {
            const auto *dos = reinterpret_cast<const IMAGE_DOS_HEADER *>(base);
            const auto *nt = reinterpret_cast<const IMAGE_NT_HEADERS *>(base + dos->e_lfanew);
            imageSize = nt->OptionalHeader.SizeOfImage;
        }

        timeBeginPeriod(1); // 1 ms sleep granularity; the default timer tick is ~15 ms

        // Warm-up (menus, loading) is not interesting; poll the stop flag so shutdown stays responsive.
        const auto warmEnd = Clock::now() + std::chrono::duration<double>(delaySeconds);
        while (!m_stop.load(std::memory_order_acquire) && Clock::now() < warmEnd)
        {
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }

        if (const char *thread = std::getenv("PS2X_PROFILE_THREAD"); thread && std::strcmp(thread, "vu") == 0)
        {
            target = g_vuThread.load(std::memory_order_acquire);
            if (target == nullptr)
            {
                std::cerr << "[profile] PS2X_PROFILE_THREAD=vu: no VU1 thread (is PS2X_THREADS=vu set?)" << std::endl;
                timeEndPeriod(1);
                return;
            }
        }

        // The target is suspended while it is sampled: it may hold the heap lock, so NOTHING may allocate in that
        // window. All storage is reserved up front and the suspended section only reads the context.
        constexpr size_t kMaxSamples = 400000;
        std::vector<uint64_t> samples;
        samples.reserve(kMaxSamples);
        std::vector<uint64_t> callers; // first in-module frame of the samples that landed outside
        callers.reserve(kMaxSamples);
        uint64_t outside = 0;
        uint64_t failed = 0;

        const auto end = Clock::now() + std::chrono::duration<double>(durationSeconds);
        while (!m_stop.load(std::memory_order_acquire) && Clock::now() < end && samples.size() < kMaxSamples)
        {
            CONTEXT context{};
            context.ContextFlags = CONTEXT_FULL;
            uint64_t rip = 0;
            uint64_t caller = 0;
            bool ok = false;
            if (SuspendThread(target) != static_cast<DWORD>(-1))
            {
                ok = GetThreadContext(target, &context) != 0;
                rip = context.Rip;
                if (ok && (rip < base || rip >= base + imageSize))
                    caller = firstCallerInModule(context, base, imageSize);
                ResumeThread(target);
            }
            if (!ok)
            {
                ++failed;
            }
            else if (rip >= base && rip < base + imageSize)
            {
                samples.push_back(rip - base);
            }
            else
            {
                ++outside; // kernel / system DLL (I/O, locks, waits): reported in the header line
                if (caller != 0 && callers.size() < kMaxSamples)
                    callers.push_back(caller);
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        timeEndPeriod(1);

        std::ostringstream header;
        header << "# samples_in_module=" << samples.size() << " samples_outside_module=" << outside
               << " failed=" << failed << " image_size=0x" << std::hex << imageSize;
        writeHistogram(outPath, header.str(), samples);
        // Same format (resolve_profile.py reads it): who called into the system for the outside samples.
        std::ostringstream callersHeader;
        callersHeader << "# callers_of_outside_samples=" << callers.size() << " samples_outside_module=" << outside;
        writeHistogram(outPath + ".callers", callersHeader.str(), callers);
        std::cout << "[profile] wrote " << samples.size() << " samples in module, " << outside << " outside ("
                  << callers.size() << " with a caller) to " << outPath << std::endl;
    }
#else
    void registerProfiledVuThread() {}

    bool SamplingProfiler::start(void *, double, double, const std::string &)
    {
        return false;
    }

    void SamplingProfiler::run(void *, double, double, std::string)
    {
    }
#endif

#if defined(_WIN32)
    // PS2X_MEMWATCH=0xADDR[,0xADDR...]: a thread polls guest RAM words in a tight loop. On a change it suspends
    // the game thread and logs the old and new value, the host RIP (resolve it with the linker .map), the last
    // guest pc and how far the zeroed area around the word extends. Finds who corrupts a variable, including bulk
    // writes that are still running, without rebuilding the generated code.
    void startMemWatch(void *threadHandle, const uint8_t *ram, std::atomic<uint32_t> *guestPc)
    {
        const char *text = std::getenv("PS2X_MEMWATCH");
        if (text == nullptr || ram == nullptr)
        {
            return;
        }
        std::vector<uint32_t> addresses;
        std::istringstream list(text);
        std::string item;
        while (std::getline(list, item, ','))
        {
            addresses.push_back(static_cast<uint32_t>(std::strtoul(item.c_str(), nullptr, 16)) & 0x1FFFFFFCu);
        }
        std::thread(
            [threadHandle, ram, guestPc, addresses]()
            {
                constexpr int kMaxHits = 300;
                constexpr uint32_t kRamSize = 32u * 1024u * 1024u;
                const HANDLE thread = static_cast<HANDLE>(threadHandle);
                const DWORD64 base = reinterpret_cast<DWORD64>(GetModuleHandleW(nullptr));
                const auto readWord = [ram](uint32_t address)
                {
                    uint32_t value = 0u;
                    std::memcpy(&value, ram + address, sizeof(value));
                    return value;
                };
                std::vector<uint32_t> previous;
                for (const uint32_t address : addresses)
                {
                    previous.push_back(readWord(address));
                }
                int hits = 0;
                while (hits < kMaxHits)
                {
                    for (size_t index = 0u; index < addresses.size(); ++index)
                    {
                        const uint32_t current = readWord(addresses[index]);
                        if (current == previous[index])
                        {
                            continue;
                        }
                        CONTEXT context{};
                        context.ContextFlags = CONTEXT_CONTROL;
                        SuspendThread(thread);
                        GetThreadContext(thread, &context);
                        uint32_t zeroStart = addresses[index];
                        uint32_t zeroEnd = addresses[index];
                        if (current == 0u)
                        {
                            while (zeroStart >= 4u && readWord(zeroStart - 4u) == 0u)
                            {
                                zeroStart -= 4u;
                            }
                            while (zeroEnd + 8u <= kRamSize && readWord(zeroEnd + 4u) == 0u)
                            {
                                zeroEnd += 4u;
                            }
                        }
                        ResumeThread(thread);
                        std::fprintf(stderr, "[memwatch] addr=0x%x 0x%x -> 0x%x rva=0x%llx guest_pc=0x%x zero=0x%x..0x%x\n",
                                     addresses[index], previous[index], current,
                                     static_cast<unsigned long long>(context.Rip - base),
                                     guestPc ? guestPc->load(std::memory_order_relaxed) : 0u, zeroStart, zeroEnd);
                        previous[index] = current;
                        ++hits;
                    }
                }
            })
            .detach();
        std::cout << "[memwatch] watching " << addresses.size() << " words" << std::endl;
    }
#else
    void startMemWatch(void *, const uint8_t *, std::atomic<uint32_t> *) {}
#endif
}
