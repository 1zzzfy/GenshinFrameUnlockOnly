// Mock game process used only to verify the hook lifecycle without touching
// the real game. The object exports are resolved by the test build of the DLL.

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include <windows.h>

#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <cwchar>

namespace
{
    std::atomic<int> g_frameCount{60};
    std::atomic<int> g_syncCount{1};
    std::atomic<int> g_fovCalls{0};
    std::atomic<float> g_lastFov{0.0f};

    bool WriteResult(const wchar_t* path)
    {
        char text[512] = {};
        const float lastFov = g_lastFov.load();
        const int length = std::snprintf(
            text, sizeof(text),
            "target_fps=%d\r\nvsync=%d\r\nfov_calls=%d\r\nlast_fov=%.2f\r\n",
            g_frameCount.load(), g_syncCount.load(), g_fovCalls.load(),
            static_cast<double>(lastFov));
        if (length <= 0)
            return false;

        HANDLE file = CreateFileW(path, GENERIC_WRITE, FILE_SHARE_READ, nullptr,
                                  CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file == INVALID_HANDLE_VALUE)
            return false;
        DWORD written = 0;
        const BOOL ok = WriteFile(file, text, static_cast<DWORD>(length), &written, nullptr);
        CloseHandle(file);
        return ok && written == static_cast<DWORD>(length);
    }
}

extern "C" __declspec(dllexport) void WINAPI TestSetFrameCount(int value)
{
    g_frameCount.store(value, std::memory_order_relaxed);
}

extern "C" __declspec(dllexport) void WINAPI TestSetSyncCount(int value)
{
    g_syncCount.store(value, std::memory_order_relaxed);
}

extern "C" __declspec(dllexport) void WINAPI TestChangeFOV(void*, float fov)
{
    g_lastFov.store(fov, std::memory_order_relaxed);
    g_fovCalls.fetch_add(1, std::memory_order_relaxed);
}

int wmain(int argc, wchar_t** argv)
{
    const wchar_t* resultPath = argc >= 2 ? argv[1] : L"TestTargetResult.txt";
    constexpr int kFrames = 150;

    // Resolve the export at run time so the optimizer cannot inline the call
    // and bypass the hook that is installed on the function entry point.
    using tChangeFov = void (WINAPI*)(void*, float);
    const auto changeFov = reinterpret_cast<tChangeFov>(
        GetProcAddress(GetModuleHandleW(nullptr), "TestChangeFOV"));
    using tSetValue = void (WINAPI*)(int);
    const auto setFrame = reinterpret_cast<tSetValue>(
        GetProcAddress(GetModuleHandleW(nullptr), "TestSetFrameCount"));
    const auto setSync = reinterpret_cast<tSetValue>(
        GetProcAddress(GetModuleHandleW(nullptr), "TestSetSyncCount"));
    if (changeFov == nullptr || setFrame == nullptr || setSync == nullptr)
        return 3;

    for (int i = 0; i < kFrames; ++i)
    {
        changeFov(nullptr, 50.0f + static_cast<float>(i % 20));
        Sleep(10);

        // Simulate the game resetting its own frame and VSync settings while
        // the session is running. These calls enter the hooked setter entry
        // points. The final reset happens after the last ChangeFOV callback,
        // so only live setter interception can keep the final result at 144/0.
        if (i % 25 == 24)
        {
            setFrame(60);
            setSync(1);
        }
    }

    return WriteResult(resultPath) ? 0 : 2;
}
