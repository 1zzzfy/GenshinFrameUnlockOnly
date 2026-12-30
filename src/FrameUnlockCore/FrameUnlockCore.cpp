// FrameUnlockCore: a deliberately small game-process plugin that requests the
// game's native target frame rate and VSync setting and can suppress distant
// terrain fog by clearing the first byte of a copy of the game's fog buffer.
// It has no networking, UI, account checks, or anti-detection logic.

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>

#include "../common/AdaptiveResolver.h"
#include "../common/FramePolicy.h"
#include "../common/GameProfile.h"
#include "../common/RuntimePaths.h"
#include "MinHook.h"

#include <atomic>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <string>

namespace
{
    using tChangeFov = void (WINAPI*)(void*, float);
    using tDisplayFog = void (WINAPI*)(void*, void*);
    using tSetFrameCount = void (WINAPI*)(int32_t);
    using tSetSyncCount = void (WINAPI*)(int32_t);

    constexpr size_t kMaxPath = 32768;
    constexpr size_t kFogPayloadSize = 404;
    constexpr size_t kFogBufferSize = 420;

    HMODULE g_self = nullptr;
    std::atomic<bool> g_workerStarted{false};
    std::atomic<int> g_targetFps{frameunlock::kDefaultTargetFps};
    std::atomic<bool> g_disableVsync{true};
    std::atomic<bool> g_disableFog{true};
    std::atomic<tChangeFov> g_originalChangeFov{nullptr};
    std::atomic<tDisplayFog> g_originalDisplayFog{nullptr};
    // Trampolines used by the ChangeFOV callback. They call the unhooked game
    // functions directly; calls from the game's own code enter our detours.
    std::atomic<tSetFrameCount> g_callSetFrameCount{nullptr};
    std::atomic<tSetSyncCount> g_callSetSyncCount{nullptr};

    wchar_t g_dllPath[kMaxPath] = {};
    wchar_t g_iniPath[kMaxPath] = {};
    wchar_t g_logPath[kMaxPath] = {};

#ifdef FRAMEUNLOCK_TESTING
    bool BuildSiblingPath(const wchar_t* name, wchar_t* destination)
    {
        const wchar_t* slash = std::wcsrchr(g_dllPath, L'\\');
        if (slash == nullptr)
            return false;

        const size_t directoryLength = static_cast<size_t>(slash - g_dllPath + 1);
        const size_t nameLength = std::wcslen(name);
        if (directoryLength + nameLength + 1 > kMaxPath)
            return false;

        std::memcpy(destination, g_dllPath, directoryLength * sizeof(wchar_t));
        std::memcpy(destination + directoryLength, name, (nameLength + 1) * sizeof(wchar_t));
        return true;
    }
#endif

    bool InitializePaths()
    {
        const DWORD length = GetModuleFileNameW(g_self, g_dllPath, kMaxPath);
        if (length == 0 || length >= kMaxPath)
            return false;

#ifdef FRAMEUNLOCK_TESTING
        // Test builds always use files beside the test DLL, so the regression
        // suite never reads or writes the user's real LocalAppData directory.
        return BuildSiblingPath(L"FrameUnlock.ini", g_iniPath) &&
               BuildSiblingPath(L"FrameUnlock.log", g_logPath);
#else
        std::wstring dataDirectory;
        if (!frameunlock::GetOrCreateRuntimeDataDirectory(dataDirectory))
        {
            // Extremely defensive fallback for environments without a usable
            // profile directory. The GUI makes the same choice.
            const wchar_t* slash = std::wcsrchr(g_dllPath, L'\\');
            if (slash == nullptr)
                return false;
            dataDirectory.assign(g_dllPath, static_cast<size_t>(slash - g_dllPath));
        }

        std::wstring iniPath;
        std::wstring logPath;
        return frameunlock::BuildRuntimeFilePath(dataDirectory, frameunlock::kRuntimeIniName,
                                                 iniPath) &&
               frameunlock::BuildRuntimeFilePath(dataDirectory, frameunlock::kRuntimeLogName,
                                                 logPath) &&
               frameunlock::CopyToFixedBuffer(iniPath, g_iniPath, kMaxPath) &&
               frameunlock::CopyToFixedBuffer(logPath, g_logPath, kMaxPath);
#endif
    }

    void ResetLog()
    {
        if (g_logPath[0] == L'\0')
            return;
        HANDLE file = CreateFileW(g_logPath, GENERIC_WRITE,
                                  FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                                  CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file != INVALID_HANDLE_VALUE)
            CloseHandle(file);
    }

    // Diagnostic log. It contains only version/settings/init results and never
    // opens a network connection.
    void LogLine(const wchar_t* format, ...)
    {
        if (g_logPath[0] == L'\0')
            return;

        wchar_t message[1024] = {};
        va_list arguments;
        va_start(arguments, format);
        _vsnwprintf_s(message, _countof(message), _TRUNCATE, format, arguments);
        va_end(arguments);

        SYSTEMTIME time = {};
        GetLocalTime(&time);
        wchar_t line[1280] = {};
        _snwprintf_s(line, _countof(line), _TRUNCATE,
                     L"%04u-%02u-%02u %02u:%02u:%02u.%03u [FrameUnlock] %ls\r\n",
                     time.wYear, time.wMonth, time.wDay, time.wHour, time.wMinute,
                     time.wSecond, time.wMilliseconds, message);

        const int utf8Length = WideCharToMultiByte(CP_UTF8, 0, line, -1,
                                                   nullptr, 0, nullptr, nullptr);
        if (utf8Length <= 1)
            return;
        std::string utf8(static_cast<size_t>(utf8Length), '\0');
        const int converted = WideCharToMultiByte(CP_UTF8, 0, line, -1, utf8.data(),
                                                  utf8Length, nullptr, nullptr);
        if (converted <= 1)
            return;
        utf8.resize(static_cast<size_t>(converted - 1));

        HANDLE file = CreateFileW(g_logPath, FILE_APPEND_DATA,
                                  FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                                  OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file == INVALID_HANDLE_VALUE)
            return;
        DWORD bytesWritten = 0;
        WriteFile(file, utf8.data(), static_cast<DWORD>(utf8.size()),
                  &bytesWritten, nullptr);
        CloseHandle(file);
    }

    void ReadSettings()
    {
        const int fps = GetPrivateProfileIntW(L"Frame", L"Fps",
                                              frameunlock::kDefaultTargetFps, g_iniPath);
        const bool disableVsync = GetPrivateProfileIntW(L"Frame", L"DisableVSync", 1,
                                                        g_iniPath) != 0;
        const bool disableFog = GetPrivateProfileIntW(L"Visual", L"DisableFog", 1,
                                                      g_iniPath) != 0;
        g_targetFps.store(frameunlock::ClampTargetFps(fps), std::memory_order_relaxed);
        g_disableVsync.store(disableVsync, std::memory_order_relaxed);
        g_disableFog.store(disableFog, std::memory_order_relaxed);
    }

    bool SignatureMatches(const uint8_t* imageBase, const frameunlock::GameProfile& profile,
                          uint32_t rva, const uint8_t* signature, size_t signatureLength)
    {
        if (imageBase == nullptr || signature == nullptr)
            return false;
        if (rva >= profile.imageSize || signatureLength > profile.imageSize - rva)
            return false;
        return std::memcmp(imageBase + rva, signature, signatureLength) == 0;
    }

    bool FollowJumpThunk(const uint8_t* imageBase, uint32_t rva, uint32_t imageSize,
                         uint32_t& targetRva)
    {
        if (imageBase == nullptr || rva >= imageSize || imageSize - rva < 5)
            return false;
        if (imageBase[rva] != 0xE9)
            return false;

        int32_t displacement = 0;
        std::memcpy(&displacement, imageBase + rva + 1, sizeof(displacement));
        const int64_t target = static_cast<int64_t>(rva) + 5 +
                               static_cast<int32_t>(displacement);
        if (target < 0 || static_cast<uint64_t>(target) >= imageSize ||
            static_cast<uint64_t>(target) == rva)
            return false;
        targetRva = static_cast<uint32_t>(target);
        return true;
    }

    bool ResolveTargets(void*& changeFovTarget, void*& displayFogTarget,
                        void*& setFrameTarget, void*& setSyncTarget)
    {
        changeFovTarget = nullptr;
        displayFogTarget = nullptr;
        setFrameTarget = nullptr;
        setSyncTarget = nullptr;

#ifdef FRAMEUNLOCK_TESTING
        // The test build is never shipped in dist/bin. It hooks these mock
        // exports inside the dedicated TestTarget.exe instead of the game.
        HMODULE target = GetModuleHandleW(nullptr);
        changeFovTarget = reinterpret_cast<void*>(GetProcAddress(target, "TestChangeFOV"));
        displayFogTarget = reinterpret_cast<void*>(GetProcAddress(target, "TestDisplayFog"));
        setFrameTarget = reinterpret_cast<void*>(GetProcAddress(target, "TestSetFrameCount"));
        setSyncTarget = reinterpret_cast<void*>(GetProcAddress(target, "TestSetSyncCount"));
        if (changeFovTarget == nullptr || setFrameTarget == nullptr || setSyncTarget == nullptr)
        {
            LogLine(L"[ERROR] Test target exports are missing.");
            return false;
        }
        LogLine(L"[TEST] Resolved mock exports in TestTarget.exe (DisplayFog=%ls).",
                displayFogTarget != nullptr ? L"yes" : L"no");
        return true;
#else
        const HMODULE module = GetModuleHandleW(nullptr);
        const auto* imageBase = reinterpret_cast<const uint8_t*>(module);
        if (imageBase == nullptr ||
            reinterpret_cast<const IMAGE_DOS_HEADER*>(imageBase)->e_magic != IMAGE_DOS_SIGNATURE)
        {
            LogLine(L"[ERROR] Main module image is not readable.");
            return false;
        }

        const auto* dosHeader = reinterpret_cast<const IMAGE_DOS_HEADER*>(imageBase);
        const auto* ntHeaders = reinterpret_cast<const IMAGE_NT_HEADERS64*>(
            imageBase + dosHeader->e_lfanew);
        if (ntHeaders->Signature != IMAGE_NT_SIGNATURE ||
            ntHeaders->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC)
        {
            LogLine(L"[ERROR] Main module is not a valid x64 PE image.");
            return false;
        }

        wchar_t exePath[kMaxPath] = {};
        const DWORD pathLength = GetModuleFileNameW(nullptr, exePath, kMaxPath);
        if (pathLength == 0 || pathLength >= kMaxPath)
        {
            LogLine(L"[ERROR] Could not determine the game executable name.");
            return false;
        }
        const wchar_t* baseName = std::wcsrchr(exePath, L'\\');
        baseName = baseName != nullptr ? baseName + 1 : exePath;

        const bool knownExecutableName =
            _wcsicmp(baseName, L"YuanShen.exe") == 0 ||
            _wcsicmp(baseName, L"GenshinImpact.exe") == 0;
        const frameunlock::GameProfile* profile = knownExecutableName
            ? frameunlock::FindProfileByHeaders(baseName,
                                                ntHeaders->OptionalHeader.SizeOfImage,
                                                ntHeaders->FileHeader.TimeDateStamp)
            : nullptr;
        if (profile != nullptr)
        {
            const bool exactSignatures =
                SignatureMatches(imageBase, *profile, profile->changeFovRva,
                                 profile->changeFovSignature,
                                 profile->changeFovSignatureLength) &&
                SignatureMatches(imageBase, *profile, profile->setFrameCountRva,
                                 profile->setFrameCountSignature,
                                 profile->setFrameCountSignatureLength) &&
                SignatureMatches(imageBase, *profile, profile->setSyncCountRva,
                                 profile->setSyncCountSignature,
                                 profile->setSyncCountSignatureLength);
            if (exactSignatures)
            {
                // The public SetFrameCount entry is a jump thunk. Hook the real
                // setter so direct writes from the game are intercepted too.
                uint32_t realSetterRva = 0;
                if (FollowJumpThunk(imageBase, profile->setFrameCountRva,
                                    ntHeaders->OptionalHeader.SizeOfImage,
                                    realSetterRva))
                {
                    changeFovTarget = reinterpret_cast<void*>(const_cast<uint8_t*>(
                        imageBase + profile->changeFovRva));
                    setFrameTarget = reinterpret_cast<void*>(const_cast<uint8_t*>(
                        imageBase + realSetterRva));
                    setSyncTarget = reinterpret_cast<void*>(const_cast<uint8_t*>(
                        imageBase + profile->setSyncCountRva));
                    if (profile->displayFogRva != 0 &&
                        SignatureMatches(imageBase, *profile, profile->displayFogRva,
                                         profile->displayFogSignature,
                                         profile->displayFogSignatureLength))
                    {
                        displayFogTarget = reinterpret_cast<void*>(const_cast<uint8_t*>(
                            imageBase + profile->displayFogRva));
                    }
                    LogLine(L"[INFO] Exact match: %ls (%ls), ChangeFOV=0x%08X, "
                            L"SetFrameCount=0x%08X, SetSyncCount=0x%08X, DisplayFog=0x%08X.",
                            profile->exeName, profile->edition, profile->changeFovRva,
                            realSetterRva, profile->setSyncCountRva, profile->displayFogRva);
                    if (displayFogTarget == nullptr)
                    {
                        LogLine(L"[WARN] Exact DisplayFog signature did not match; "
                                L"fog suppression is unavailable for this build.");
                    }
                    return true;
                }
                LogLine(L"[WARN] Exact setter thunk could not be followed; "
                        L"trying adaptive resolution.");
            }
            else
            {
                LogLine(L"[WARN] PE headers matched %ls but exact function bytes "
                        L"did not; trying adaptive resolution.", profile->edition);
            }
        }

        if (!knownExecutableName)
        {
            LogLine(L"[ERROR] Unsupported executable name: %ls.", baseName);
            return false;
        }

        frameunlock::AdaptiveTargets adaptive;
        if (!frameunlock::ResolveAdaptiveFromMemory(imageBase, adaptive))
        {
            LogLine(L"[ERROR] Adaptive resolution failed for %ls: %ls", baseName,
                    adaptive.diagnostic.c_str());
            return false;
        }

        if (adaptive.changeFovRva != 0)
        {
            changeFovTarget = reinterpret_cast<void*>(const_cast<uint8_t*>(
                imageBase + adaptive.changeFovRva));
        }
        setFrameTarget = reinterpret_cast<void*>(const_cast<uint8_t*>(
            imageBase + adaptive.setFrameRva));
        if (changeFovTarget == nullptr)
        {
            LogLine(L"[WARN] Adaptive scheduler resolution unavailable (%ls); "
                    L"setter hooks remain active and the initial override will be applied once.",
                    adaptive.schedulerDiagnostic.c_str());
        }
        if (adaptive.supportsVsync)
        {
            setSyncTarget = reinterpret_cast<void*>(const_cast<uint8_t*>(
                imageBase + adaptive.syncWrapperRva));
        }
        if (adaptive.supportsFog)
        {
            displayFogTarget = reinterpret_cast<void*>(const_cast<uint8_t*>(
                imageBase + adaptive.displayFogRva));
        }

        LogLine(L"[INFO] Adaptive match for %ls: GetFrameCount=0x%08X, "
                L"SetFrameCount=0x%08X, ChangeFOV=0x%08X, FrameState=0x%08X, DisplayFog=0x%08X.",
                baseName, adaptive.getFrameRva, adaptive.setFrameRva,
                adaptive.changeFovRva, adaptive.frameStateRva, adaptive.displayFogRva);
        if (adaptive.supportsVsync)
        {
            LogLine(L"[INFO] Adaptive VSync entry: wrapper=0x%08X, implementation=0x%08X.",
                    adaptive.syncWrapperRva, adaptive.syncImplRva);
        }
        else
        {
            LogLine(L"[WARN] Adaptive VSync resolution unavailable (%ls); "
                    L"FPS override remains active.", adaptive.vsyncDiagnostic.c_str());
        }
        if (!adaptive.supportsFog)
        {
            LogLine(L"[WARN] Adaptive fog resolution unavailable (%ls); "
                    L"FPS and VSync remain active without fog suppression.",
                    adaptive.fogDiagnostic.c_str());
        }
        return true;
#endif
    }

    // The game writes its own frame cap during initialization, resolution
    // changes, menus and FOV changes. Intercepting the real setter prevents
    // those requests from replacing the user's chosen cap.
    void WINAPI HookSetFrameCount(int32_t)
    {
        const tSetFrameCount original =
            g_callSetFrameCount.load(std::memory_order_acquire);
        if (original == nullptr)
            return;
        original(g_targetFps.load(std::memory_order_relaxed));
    }

    // Only override VSync when the user opted in. Otherwise preserve the
    // game's requested value.
    void WINAPI HookSetSyncCount(int32_t requested)
    {
        const tSetSyncCount original =
            g_callSetSyncCount.load(std::memory_order_acquire);
        if (original == nullptr)
            return;
        original(g_disableVsync.load(std::memory_order_relaxed) ? 0 : requested);
    }

    // ChangeFOV is called continuously by the game. We reuse it as a safe
    // per-frame callback, then always pass the original call through.
    void WINAPI HookChangeFov(void* self, float fov)
    {
        const tChangeFov original = g_originalChangeFov.load(std::memory_order_acquire);
        if (original == nullptr)
            return;

        frameunlock::ApplyFrameOverride(
            g_targetFps.load(std::memory_order_relaxed),
            g_disableVsync.load(std::memory_order_relaxed),
            g_callSetFrameCount.load(std::memory_order_relaxed),
            g_callSetSyncCount.load(std::memory_order_relaxed));

        original(self, fov);
    }

    // The game passes a temporary 404-byte fog state followed by padding.
    // Clear byte zero on a private, zero-padded copy and pass that copy to the
    // original function. The caller's memory is never modified.
    void WINAPI HookDisplayFog(void* self, void* fogBuffer)
    {
        const tDisplayFog original =
            g_originalDisplayFog.load(std::memory_order_acquire);
        if (original == nullptr)
            return;

        if (g_disableFog.load(std::memory_order_relaxed) && fogBuffer != nullptr)
        {
            alignas(16) std::uint8_t safeBuffer[kFogBufferSize] = {};
            std::memcpy(safeBuffer, fogBuffer, kFogPayloadSize);
            safeBuffer[0] = 0;
            original(self, safeBuffer);
            return;
        }
        original(self, fogBuffer);
    }

    DWORD WINAPI Worker(LPVOID)
    {
        if (!InitializePaths())
            return 1;
        ResetLog();
        LogLine(L"[INFO] Worker started.");
        LogLine(L"[INFO] Config: %ls", g_iniPath);

        ReadSettings();
        const int targetFps = g_targetFps.load(std::memory_order_relaxed);
        const bool disableVsync = g_disableVsync.load(std::memory_order_relaxed);
        const bool disableFog = g_disableFog.load(std::memory_order_relaxed);
        LogLine(L"[INFO] Settings: TargetFps=%d, DisableVSync=%d, DisableFog=%d.",
                targetFps, disableVsync ? 1 : 0, disableFog ? 1 : 0);

        void* changeFovTarget = nullptr;
        void* displayFogTarget = nullptr;
        void* setFrameTarget = nullptr;
        void* setSyncTarget = nullptr;
        if (!ResolveTargets(changeFovTarget, displayFogTarget, setFrameTarget,
                            setSyncTarget))
            return 1;

        const MH_STATUS initStatus = MH_Initialize();
        if (initStatus != MH_OK)
        {
            LogLine(L"[ERROR] MH_Initialize failed: %d.", static_cast<int>(initStatus));
            return 1;
        }

        void* changeFovTrampoline = nullptr;
        if (changeFovTarget != nullptr)
        {
            const MH_STATUS changeCreateStatus = MH_CreateHook(
                changeFovTarget, reinterpret_cast<LPVOID>(&HookChangeFov),
                &changeFovTrampoline);
            if (changeCreateStatus != MH_OK || changeFovTrampoline == nullptr)
            {
                LogLine(L"[ERROR] MH_CreateHook(ChangeFOV) failed: %d.",
                        static_cast<int>(changeCreateStatus));
                MH_Uninitialize();
                return 1;
            }
        }

        void* setFrameTrampoline = nullptr;
        const MH_STATUS frameCreateStatus = MH_CreateHook(
            setFrameTarget, reinterpret_cast<LPVOID>(&HookSetFrameCount),
            &setFrameTrampoline);
        if (frameCreateStatus != MH_OK || setFrameTrampoline == nullptr)
        {
            LogLine(L"[ERROR] MH_CreateHook(SetFrameCount) failed: %d.",
                    static_cast<int>(frameCreateStatus));
            if (changeFovTarget != nullptr)
                MH_RemoveHook(changeFovTarget);
            MH_Uninitialize();
            return 1;
        }

        void* setSyncTrampoline = nullptr;
        if (setSyncTarget != nullptr)
        {
            const MH_STATUS syncCreateStatus = MH_CreateHook(
                setSyncTarget, reinterpret_cast<LPVOID>(&HookSetSyncCount),
                &setSyncTrampoline);
            if (syncCreateStatus != MH_OK || setSyncTrampoline == nullptr)
            {
                LogLine(L"[ERROR] MH_CreateHook(SetSyncCount) failed: %d.",
                        static_cast<int>(syncCreateStatus));
                MH_RemoveHook(setFrameTarget);
                if (changeFovTarget != nullptr)
                    MH_RemoveHook(changeFovTarget);
                MH_Uninitialize();
                return 1;
            }
        }

        // Fog suppression is optional. A failed hook creation must never take
        // down the already-working FPS/VSync hooks.
        void* fogTrampoline = nullptr;
        if (displayFogTarget != nullptr)
        {
            const MH_STATUS fogCreateStatus = MH_CreateHook(
                displayFogTarget, reinterpret_cast<LPVOID>(&HookDisplayFog),
                &fogTrampoline);
            if (fogCreateStatus == MH_OK && fogTrampoline != nullptr)
            {
                g_originalDisplayFog.store(reinterpret_cast<tDisplayFog>(fogTrampoline),
                                           std::memory_order_release);
            }
            else
            {
                if (fogCreateStatus == MH_OK)
                    MH_RemoveHook(displayFogTarget);
                displayFogTarget = nullptr;
                fogTrampoline = nullptr;
                LogLine(L"[WARN] MH_CreateHook(DisplayFog) failed: %d; "
                        L"continuing without fog suppression.",
                        static_cast<int>(fogCreateStatus));
            }
        }
        else if (disableFog)
        {
            LogLine(L"[WARN] DisableFog=1 was requested, but no compatible "
                    L"DisplayFog entry was resolved. Fog remains unchanged.");
        }

        // Publish the targets only after every piece is ready.
        g_callSetFrameCount.store(reinterpret_cast<tSetFrameCount>(setFrameTrampoline),
                                  std::memory_order_release);
        g_callSetSyncCount.store(reinterpret_cast<tSetSyncCount>(setSyncTrampoline),
                                 std::memory_order_release);
        g_originalChangeFov.store(reinterpret_cast<tChangeFov>(changeFovTrampoline),
                                  std::memory_order_release);

        const MH_STATUS enableStatus = MH_EnableHook(MH_ALL_HOOKS);
        if (enableStatus != MH_OK)
        {
            LogLine(L"[ERROR] MH_EnableHook(all) failed: %d.",
                    static_cast<int>(enableStatus));
            return 1;
        }

        if (changeFovTarget == nullptr)
        {
            // Without the optional scheduler callback, ask the original
            // setter once now; every later game-side reset is still caught by
            // HookSetFrameCount / HookSetSyncCount.
            frameunlock::ApplyFrameOverride(
                targetFps, disableVsync,
                g_callSetFrameCount.load(std::memory_order_relaxed),
                g_callSetSyncCount.load(std::memory_order_relaxed));
            LogLine(L"[INFO] Initial override applied directly through setter trampolines.");
        }

        LogLine(L"[OK] Ready. TargetFps=%d, DisableVSync=%d, DisableFog=%d, "
                L"setter hooks=%ls, scheduler hook=%ls, fog hook=%ls.",
                targetFps, disableVsync ? 1 : 0, disableFog ? 1 : 0,
                setSyncTarget != nullptr ? L"FPS+VSync" : L"FPS only",
                changeFovTarget != nullptr ? L"yes" : L"no",
                fogTrampoline != nullptr ? L"yes" : L"no");
        return 0;
    }
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH)
    {
        g_self = instance;
        DisableThreadLibraryCalls(instance);

        bool expected = false;
        if (g_workerStarted.compare_exchange_strong(expected, true))
        {
            HANDLE thread = CreateThread(nullptr, 0, Worker, nullptr, 0, nullptr);
            if (thread != nullptr)
            {
                CloseHandle(thread);
            }
            else
            {
                g_workerStarted.store(false);
                return FALSE;
            }
        }
    }
    return TRUE;
}
