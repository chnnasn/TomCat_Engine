#pragma once
#include <cstdint>
#include <algorithm>
#ifdef TC_PLATFORM_WINDOWS
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include <psapi.h>
#include <dxgi1_4.h>
#include <wrl/client.h>
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "psapi.lib")
#elif defined(TC_PLATFORM_LINUX)
#include <cstdio>
#include <unistd.h>
#include <sys/sysinfo.h>
#endif

namespace TomCat {
// Periodic process samples. Negative means unavailable. DXGI's local segment
// includes this process's other graphics allocations on the same adapter.
struct PlayerMemory {
    int64_t Working = -1, Private = -1, Free = -1, Local = -1, Budget = -1;
    static constexpr int64_t GiB = 1LL << 30;

    const char* StopReason() const {
        if (Free >= 0 && Free < GiB) return "Less than 1 GiB physical memory available";
        if (Private >= 4*GiB || Working >= 4*GiB) return "Player memory reached 4 GiB";
#ifdef TC_PLATFORM_WINDOWS
        if (Budget <= 0 || Local < 0 || Private < 0) return "Windows memory budget unavailable";
#endif
        if (Budget > 0 && double(Local)/Budget >= .85) return "GPU local usage reached 85% of DXGI budget";
        if (Working < 0 || Free < 0) return "Process or system memory sample unavailable";
        return nullptr;
    }

    void Sample([[maybe_unused]] bool includeGraphics = true) {
        Working = Private = Free = Local = Budget = -1;
#ifdef TC_PLATFORM_WINDOWS
        PROCESS_MEMORY_COUNTERS_EX process{};
        if (GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&process), sizeof(process))) {
            Working = process.WorkingSetSize;
            Private = process.PrivateUsage;
        }
        MEMORYSTATUSEX status{};
        status.dwLength = sizeof(status);
        if (GlobalMemoryStatusEx(&status)) Free = status.ullAvailPhys;
        if (!includeGraphics) return;
        using Microsoft::WRL::ComPtr;
        if (Factory && !Factory->IsCurrent()) {
            Factory.Reset();
            return; // Stop a guarded run if the adapter topology changed.
        }
        if (!Factory && FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&Factory)))) return;
        for (UINT i=0; i<32; ++i) {
            ComPtr<IDXGIAdapter1> adapter;
            if (FAILED(Factory->EnumAdapters1(i, &adapter))) break;
            ComPtr<IDXGIAdapter3> query;
            DXGI_QUERY_VIDEO_MEMORY_INFO info{};
            if (FAILED(adapter.As(&query)) || FAILED(query->QueryVideoMemoryInfo(
                0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &info)) || !info.Budget) continue;
            // Guard the most pressured adapter, including hybrid notebooks.
            if (Budget < 0 || double(info.CurrentUsage)/info.Budget > double(Local)/Budget) {
                Local = info.CurrentUsage;
                Budget = info.Budget;
            }
        }
#elif defined(TC_PLATFORM_LINUX)
        if (auto* f = std::fopen("/proc/self/statm","r")) {
            long pages = 0;
            if (std::fscanf(f,"%*s %ld",&pages)==1) Working = pages * sysconf(_SC_PAGESIZE);
            std::fclose(f);
        }
        if (auto* f = std::fopen("/proc/meminfo","r")) {
            char line[256];
            long available;
            while (std::fgets(line,sizeof(line),f))
                if (std::sscanf(line,"MemAvailable: %ld",&available)==1) { Free = available*1024LL; break; }
            std::fclose(f);
        }
#endif
    }
#ifdef TC_PLATFORM_WINDOWS
    Microsoft::WRL::ComPtr<IDXGIFactory1> Factory;
#endif
};
}
