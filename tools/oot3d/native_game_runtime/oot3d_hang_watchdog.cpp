#include "oot3d_hang_watchdog.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <thread>
#include <utility>
#include <vector>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <tlhelp32.h>
#endif

namespace Oot3dNativeGame {
namespace {

std::atomic<uint64_t> gProgress{0};

#if defined(_WIN32)

constexpr int kMaxFrames = 64;

struct ThreadStack {
    DWORD Tid = 0;
    int Count = 0;
    DWORD64 Pc[kMaxFrames] = {};
};

bool ReadOwnMemory(DWORD64 address, DWORD64 *out) {
    SIZE_T read = 0;
    return ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<LPCVOID>(address), out,
                             sizeof(*out), &read) != 0 &&
           read == sizeof(*out);
}

// Suspends the thread, unwinds it with the x64 unwind tables and resumes it. Nothing here
// allocates or prints while the thread is suspended (it may hold the heap or stream locks).
void WalkThread(DWORD tid, ThreadStack *out) {
    out->Tid = tid;
    out->Count = 0;
    HANDLE thread = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT |
                                   THREAD_QUERY_INFORMATION,
                               FALSE, tid);
    if (thread == nullptr) {
        return;
    }
    if (SuspendThread(thread) == static_cast<DWORD>(-1)) {
        CloseHandle(thread);
        return;
    }
    CONTEXT context{};
    context.ContextFlags = CONTEXT_FULL;
    if (GetThreadContext(thread, &context) != 0) {
        while (out->Count < kMaxFrames && context.Rip != 0) {
            out->Pc[out->Count++] = context.Rip;
            DWORD64 imageBase = 0;
            PRUNTIME_FUNCTION function = RtlLookupFunctionEntry(context.Rip, &imageBase, nullptr);
            if (function == nullptr) {
                DWORD64 returnAddress = 0;
                if (context.Rsp == 0 || !ReadOwnMemory(context.Rsp, &returnAddress)) {
                    break;
                }
                context.Rip = returnAddress;
                context.Rsp += 8;
            } else {
                PVOID handlerData = nullptr;
                DWORD64 establisher = 0;
                RtlVirtualUnwind(UNW_FLAG_NHANDLER, imageBase, context.Rip, function, &context,
                                 &handlerData, &establisher, nullptr);
            }
        }
    }
    ResumeThread(thread);
    CloseHandle(thread);
}

void PrintFrame(int index, DWORD64 pc) {
    HMODULE module = nullptr;
    char path[MAX_PATH] = "?";
    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                               GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<LPCSTR>(pc), &module) != 0 &&
        module != nullptr) {
        GetModuleFileNameA(module, path, MAX_PATH);
    }
    const char *name = path;
    for (const char *at = path; *at != '\0'; ++at) {
        if (*at == '\\' || *at == '/') {
            name = at + 1;
        }
    }
    const DWORD64 base = reinterpret_cast<DWORD64>(module);
    std::fprintf(stderr, "TRIAEVUM_HANG   #%02d %s+0x%llx\n", index, name,
                 static_cast<unsigned long long>(module != nullptr ? pc - base : pc));
}

void PrintThreadName(DWORD tid) {
    using GetDescription = HRESULT(WINAPI *)(HANDLE, PWSTR *);
    static const auto getDescription = reinterpret_cast<GetDescription>(reinterpret_cast<void *>(
        GetProcAddress(GetModuleHandleA("kernel32.dll"), "GetThreadDescription")));
    char name[128] = "";
    if (getDescription != nullptr) {
        HANDLE thread = OpenThread(THREAD_QUERY_LIMITED_INFORMATION, FALSE, tid);
        if (thread != nullptr) {
            PWSTR description = nullptr;
            if (SUCCEEDED(getDescription(thread, &description)) && description != nullptr) {
                WideCharToMultiByte(CP_UTF8, 0, description, -1, name, sizeof(name), nullptr,
                                    nullptr);
                LocalFree(description);
            }
            CloseHandle(thread);
        }
    }
    std::fprintf(stderr, "TRIAEVUM_HANG thread %lu \"%s\"\n", static_cast<unsigned long>(tid),
                 name);
}

void DumpAllThreads() {
    const DWORD self = GetCurrentThreadId();
    const DWORD process = GetCurrentProcessId();
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (snapshot == INVALID_HANDLE_VALUE) {
        return;
    }
    THREADENTRY32 entry{};
    entry.dwSize = sizeof(entry);
    for (BOOL more = Thread32First(snapshot, &entry); more != 0;
         more = Thread32Next(snapshot, &entry)) {
        if (entry.th32OwnerProcessID != process || entry.th32ThreadID == self) {
            continue;
        }
        ThreadStack stack;
        WalkThread(entry.th32ThreadID, &stack);
        PrintThreadName(stack.Tid);
        for (int index = 0; index < stack.Count; ++index) {
            PrintFrame(index, stack.Pc[index]);
        }
    }
    CloseHandle(snapshot);
    std::fflush(stderr);
}

void Watch(unsigned thresholdMs) {
    using Clock = std::chrono::steady_clock;
    uint64_t last = 0;
    auto lastChange = Clock::now();
    int dumps = 0;
    while (dumps < 2) {
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
        const uint64_t now = gProgress.load(std::memory_order_relaxed);
        if (now != last || now == 0) {
            last = now;
            lastChange = Clock::now();
            continue;
        }
        const auto stalled =
            std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - lastChange);
        if (stalled.count() >= static_cast<long long>(thresholdMs)) {
            std::fprintf(stderr, "TRIAEVUM_HANG no frame progress for %lld ms after %llu frames\n",
                         static_cast<long long>(stalled.count()),
                         static_cast<unsigned long long>(now));
            DumpAllThreads();
            ++dumps;
            lastChange = Clock::now();
        }
    }
}

// A sampling profiler (TRIAEVUM_PROFILE_SAMPLE="<start s>:<seconds>[:<period ms>]"): every
// period each thread of the process is suspended and unwound as the watchdog does; at the end
// the hottest functions per thread are printed, by own time (the sampled PC's function) and by
// total time (any frame's function), as module+RVA of the function's start
// (TRIAEVUM_PROFILE <tid> "<name>" self|total <count> <module>+0x<rva>).
// Use the matching symbol files to resolve the recorded offsets.
struct ProfileSample {
    DWORD Tid = 0;
    int Count = 0;
    DWORD64 Function[24] = {};
};

// Like WalkThread, but each frame's function start (the PC itself where there is no unwind
// entry, a leaf)
void SampleThread(HANDLE thread, ProfileSample *out) {
    out->Count = 0;
    if (SuspendThread(thread) == static_cast<DWORD>(-1)) return;
    CONTEXT context{};
    context.ContextFlags = CONTEXT_FULL;
    if (GetThreadContext(thread, &context) != 0) {
        while (out->Count < 24 && context.Rip != 0) {
            DWORD64 imageBase = 0;
            PRUNTIME_FUNCTION function = RtlLookupFunctionEntry(context.Rip, &imageBase, nullptr);
            if (function == nullptr) {
                out->Function[out->Count++] = context.Rip;
                DWORD64 returnAddress = 0;
                if (context.Rsp == 0 || !ReadOwnMemory(context.Rsp, &returnAddress)) break;
                context.Rip = returnAddress;
                context.Rsp += 8;
            } else {
                out->Function[out->Count++] = imageBase + function->BeginAddress;
                PVOID handlerData = nullptr;
                DWORD64 establisher = 0;
                RtlVirtualUnwind(UNW_FLAG_NHANDLER, imageBase, context.Rip, function, &context,
                                 &handlerData, &establisher, nullptr);
            }
        }
    }
    ResumeThread(thread);
}

void PrintProfileAddress(DWORD64 pc, char *text, size_t size) {
    HMODULE module = nullptr;
    char path[MAX_PATH] = "?";
    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                               GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<LPCSTR>(pc), &module) != 0 &&
        module != nullptr)
        GetModuleFileNameA(module, path, MAX_PATH);
    const char *name = path;
    for (const char *at = path; *at != '\0'; ++at)
        if (*at == '\\' || *at == '/') name = at + 1;
    std::snprintf(text, size, "%s+0x%llx", name,
                  static_cast<unsigned long long>(module != nullptr ? pc - reinterpret_cast<DWORD64>(module) : pc));
}

void Profile(double startSeconds, double seconds, unsigned periodMs) {
    std::this_thread::sleep_for(std::chrono::duration<double>(startSeconds));
    std::fprintf(stderr, "TRIAEVUM_PROFILE sampling every %u ms for %.0f s\n", periodMs, seconds);
    const DWORD self = GetCurrentThreadId();
    const DWORD process = GetCurrentProcessId();
    std::vector<ProfileSample> samples;
    samples.reserve(static_cast<size_t>(seconds * 1000.0 / periodMs * 8.0) + 1024U);
    std::vector<std::pair<DWORD, HANDLE>> threads;
    const auto end = std::chrono::steady_clock::now() + std::chrono::duration<double>(seconds);
    auto refresh = std::chrono::steady_clock::time_point{};
    while (std::chrono::steady_clock::now() < end) {
        if (std::chrono::steady_clock::now() >= refresh) {
            for (auto &[tid, handle] : threads) CloseHandle(handle);
            threads.clear();
            HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
            THREADENTRY32 entry{};
            entry.dwSize = sizeof(entry);
            for (BOOL more = Thread32First(snapshot, &entry); more != 0; more = Thread32Next(snapshot, &entry)) {
                if (entry.th32OwnerProcessID != process || entry.th32ThreadID == self) continue;
                HANDLE handle = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION,
                                           FALSE, entry.th32ThreadID);
                if (handle != nullptr) threads.emplace_back(entry.th32ThreadID, handle);
            }
            CloseHandle(snapshot);
            refresh = std::chrono::steady_clock::now() + std::chrono::seconds(2);
        }
        for (auto &[tid, handle] : threads) {
            if (samples.size() == samples.capacity()) break;
            // Only threads that are running count (a waiting thread's stack says nothing about cost)
            ULONG64 before = 0;
            (void)QueryThreadCycleTime(handle, &before);
            samples.emplace_back();
            samples.back().Tid = tid;
            SampleThread(handle, &samples.back());
            static thread_local std::vector<std::pair<DWORD, ULONG64>> lastCycles;
            auto found = std::find_if(lastCycles.begin(), lastCycles.end(), [&](auto &p) { return p.first == tid; });
            if (found == lastCycles.end()) {
                lastCycles.emplace_back(tid, before);
                samples.pop_back();
            } else {
                // Fewer than ~0.2 ms of cycles since the last sample: asleep, not a sample
                const bool idle = before - found->second < 500000ULL;
                found->second = before;
                if (idle) samples.pop_back();
            }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(periodMs));
    }
    for (auto &[tid, handle] : threads) CloseHandle(handle);
    // Per thread: own and total counts per function; and time in other modules (the C library's
    // allocator and memcpy, the driver) charged to the first function of the game's own module
    // below it ("outside")
    const auto image = reinterpret_cast<DWORD64>(GetModuleHandleA(nullptr));
    DWORD64 imageEnd = image;
    if (image != 0U) {
        const auto *dos = reinterpret_cast<const IMAGE_DOS_HEADER *>(image);
        const auto *nt = reinterpret_cast<const IMAGE_NT_HEADERS *>(image + static_cast<DWORD64>(dos->e_lfanew));
        imageEnd = image + nt->OptionalHeader.SizeOfImage;
    }
    const auto own = [&](DWORD64 pc) { return pc >= image && pc < imageEnd; };
    std::map<DWORD, std::pair<std::map<DWORD64, uint32_t>, std::map<DWORD64, uint32_t>>> perThread;
    std::map<DWORD, std::map<DWORD64, uint32_t>> outside;
    std::map<DWORD, uint32_t> totals;
    for (const auto &sample : samples) {
        if (sample.Count == 0) continue;
        auto &[self_, total] = perThread[sample.Tid];
        ++totals[sample.Tid];
        ++self_[sample.Function[0]];
        if (!own(sample.Function[0]))
            for (int index = 1; index < sample.Count; ++index)
                if (own(sample.Function[index])) {
                    ++outside[sample.Tid][sample.Function[index]];
                    break;
                }
        for (int index = 0; index < sample.Count; ++index) {
            bool repeated = false;
            for (int earlier = 0; earlier < index; ++earlier) repeated |= sample.Function[earlier] == sample.Function[index];
            if (!repeated) ++total[sample.Function[index]];
        }
    }
    using GetDescription = HRESULT(WINAPI *)(HANDLE, PWSTR *);
    static const auto getDescription = reinterpret_cast<GetDescription>(reinterpret_cast<void *>(
        GetProcAddress(GetModuleHandleA("kernel32.dll"), "GetThreadDescription")));
    for (auto &[tid, maps] : perThread) {
        if (totals[tid] < 50U) continue;
        char name[128] = "";
        if (getDescription != nullptr) {
            HANDLE thread = OpenThread(THREAD_QUERY_LIMITED_INFORMATION, FALSE, tid);
            if (thread != nullptr) {
                PWSTR description = nullptr;
                if (SUCCEEDED(getDescription(thread, &description)) && description != nullptr) {
                    WideCharToMultiByte(CP_UTF8, 0, description, -1, name, sizeof(name), nullptr, nullptr);
                    LocalFree(description);
                }
                CloseHandle(thread);
            }
        }
        std::fprintf(stderr, "TRIAEVUM_PROFILE thread %lu \"%s\" %u samples\n", static_cast<unsigned long>(tid), name,
                     totals[tid]);
        for (int kind = 0; kind < 3; ++kind) {
            std::vector<std::pair<uint32_t, DWORD64>> sorted;
            for (const auto &[function, count] : kind == 0 ? maps.first : kind == 1 ? maps.second : outside[tid])
                sorted.emplace_back(count, function);
            std::sort(sorted.rbegin(), sorted.rend());
            for (size_t index = 0; index < sorted.size() && index < (kind == 1 ? 120U : 40U); ++index) {
                char text[MAX_PATH + 32];
                PrintProfileAddress(sorted[index].second, text, sizeof(text));
                std::fprintf(stderr, "TRIAEVUM_PROFILE %lu %s %u %s\n", static_cast<unsigned long>(tid),
                             kind == 0 ? "self" : kind == 1 ? "total" : "outside", sorted[index].first, text);
            }
        }
    }
    std::fflush(stderr);
}

#endif

} // namespace

void StartHangWatchdogFromEnvironment() {
#if defined(_WIN32)
    if (const char *profile = std::getenv("TRIAEVUM_PROFILE_SAMPLE")) {
        double start = 0.0, seconds = 0.0;
        unsigned period = 1U;
        if (std::sscanf(profile, "%lf:%lf:%u", &start, &seconds, &period) >= 2 && seconds > 0.0)
            std::thread(Profile, start, seconds, std::max(1U, period)).detach();
    }
    const char *value = std::getenv("TRIAEVUM_HANG_WATCHDOG_MS");
    if (value == nullptr || *value == '\0') {
        return;
    }
    const unsigned long thresholdMs = std::strtoul(value, nullptr, 10);
    if (thresholdMs == 0) {
        return;
    }
    std::fprintf(stderr, "TRIAEVUM_HANG watchdog: stacks after %lu ms without frame progress\n",
                 thresholdMs);
    std::thread(Watch, static_cast<unsigned>(thresholdMs)).detach();
#endif
}

void NoteHangWatchdogProgress() { gProgress.fetch_add(1, std::memory_order_relaxed); }

} // namespace Oot3dNativeGame
