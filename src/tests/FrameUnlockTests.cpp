// Offline unit checks for the frame policy and game-build signatures.

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include "../common/FramePolicy.h"
#include "../common/GameProfile.h"
#include "../common/AdaptiveResolver.h"
#include "../common/RuntimePaths.h"

#include <windows.h>

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace
{
    int g_failures = 0;

    void Check(bool condition, const char* name)
    {
        std::printf("%s: %s\n", condition ? "PASS" : "FAIL", name);
        if (!condition)
            ++g_failures;
    }

    void PrintDiagnostic(const char* label, const std::wstring& text)
    {
        const int needed = WideCharToMultiByte(CP_UTF8, 0, text.c_str(), -1, nullptr, 0,
                                               nullptr, nullptr);
        if (needed <= 1)
            return;
        std::string utf8(static_cast<size_t>(needed), '\0');
        WideCharToMultiByte(CP_UTF8, 0, text.c_str(), -1, utf8.data(), needed, nullptr, nullptr);
        utf8.resize(static_cast<size_t>(needed - 1));
        std::printf("  %s: %s\n", label, utf8.c_str());
    }

    const uint8_t* RvaToFileData(const uint8_t* fileData, size_t fileSize,
                                 const IMAGE_NT_HEADERS64* ntHeaders, DWORD rva,
                                 size_t length)
    {
        const IMAGE_SECTION_HEADER* sections = IMAGE_FIRST_SECTION(ntHeaders);
        for (WORD i = 0; i < ntHeaders->FileHeader.NumberOfSections; ++i)
        {
            const IMAGE_SECTION_HEADER& section = sections[i];
            const DWORD virtualSize = section.Misc.VirtualSize;
            if (rva < section.VirtualAddress ||
                rva >= section.VirtualAddress + virtualSize)
                continue;
            const DWORD delta = rva - section.VirtualAddress;
            if (delta >= section.SizeOfRawData ||
                length > section.SizeOfRawData - delta)
                return nullptr;
            const uint64_t rawOffset = static_cast<uint64_t>(section.PointerToRawData) + delta;
            if (rawOffset > fileSize || length > fileSize - rawOffset)
                return nullptr;
            return fileData + rawOffset;
        }
        return nullptr;
    }

    void CheckInstalledGame()
    {
        const wchar_t* gamePath =
            L"D:\\Bin\\miHoYo Launcher\\games\\Genshin Impact Game\\YuanShen.exe";
        if (GetFileAttributesW(gamePath) == INVALID_FILE_ATTRIBUTES)
        {
            std::printf("SKIP: installed game not at %ls\n", gamePath);
            return;
        }

        std::string sha256;
        DWORD error = ERROR_SUCCESS;
        const bool hashed = frameunlock::ComputeFileSha256(gamePath, sha256, error);
        Check(hashed, "SHA-256 of installed YuanShen.exe");
        const frameunlock::GameProfile* profile = frameunlock::FindProfileByHash(sha256);
        Check(profile != nullptr, "installed game hash selects a supported 7.3 profile");
        if (!hashed || profile == nullptr)
            return;

        HANDLE file = CreateFileW(gamePath, GENERIC_READ,
                                  FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                                  OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        HANDLE mapping = file != INVALID_HANDLE_VALUE
            ? CreateFileMappingW(file, nullptr, PAGE_READONLY, 0, 0, nullptr)
            : nullptr;
        const uint8_t* view = mapping != nullptr
            ? static_cast<const uint8_t*>(MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, 0))
            : nullptr;
        LARGE_INTEGER size = {};
        if (file != INVALID_HANDLE_VALUE)
            GetFileSizeEx(file, &size);
        Check(view != nullptr, "installed game can be mapped read-only");
        if (view == nullptr)
        {
            if (mapping != nullptr) CloseHandle(mapping);
            if (file != INVALID_HANDLE_VALUE) CloseHandle(file);
            return;
        }

        const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(view);
        const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(view + dos->e_lfanew);
        const frameunlock::GameProfile* headerProfile = frameunlock::FindProfileByHeaders(
            L"YuanShen.exe", nt->OptionalHeader.SizeOfImage,
            nt->FileHeader.TimeDateStamp);
        Check(headerProfile == profile, "PE SizeOfImage and TimeDateStamp match CN 7.3 profile");

        const uint8_t* changeFov = RvaToFileData(
            view, static_cast<size_t>(size.QuadPart), nt, profile->changeFovRva,
            profile->changeFovSignatureLength);
        Check(changeFov != nullptr &&
                  std::memcmp(changeFov, profile->changeFovSignature,
                              profile->changeFovSignatureLength) == 0,
              "ChangeFOV RVA and bytes match installed CN 7.3 executable");

        const uint8_t* setFrame = RvaToFileData(
            view, static_cast<size_t>(size.QuadPart), nt, profile->setFrameCountRva,
            profile->setFrameCountSignatureLength);
        Check(setFrame != nullptr &&
                  std::memcmp(setFrame, profile->setFrameCountSignature,
                              profile->setFrameCountSignatureLength) == 0,
              "SetFrameCount RVA and bytes match installed CN 7.3 executable");

        const uint8_t* setSync = RvaToFileData(
            view, static_cast<size_t>(size.QuadPart), nt, profile->setSyncCountRva,
            profile->setSyncCountSignatureLength);
        Check(setSync != nullptr &&
                  std::memcmp(setSync, profile->setSyncCountSignature,
                              profile->setSyncCountSignatureLength) == 0,
              "SetSyncCount RVA and bytes match installed CN 7.3 executable");

        const uint8_t* displayFog = RvaToFileData(
            view, static_cast<size_t>(size.QuadPart), nt, profile->displayFogRva,
            profile->displayFogSignatureLength);
        Check(displayFog != nullptr &&
                  std::memcmp(displayFog, profile->displayFogSignature,
                              profile->displayFogSignatureLength) == 0,
              "DisplayFog RVA and bytes match installed CN 7.3 executable");

        UnmapViewOfFile(view);
        CloseHandle(mapping);
        CloseHandle(file);
    }

    void CheckRuntimePaths()
    {
        wchar_t modulePath[32768] = {};
        const DWORD moduleLength = GetModuleFileNameW(nullptr, modulePath, _countof(modulePath));
        std::wstring testRoot(modulePath, moduleLength);
        const size_t slash = testRoot.find_last_of(L"\\/");
        testRoot = (slash == std::wstring::npos ? L"." : testRoot.substr(0, slash)) +
                   L"\\runtime-path-test";

        // Simulate the normal LocalAppData location without touching the real
        // user profile. GetOrCreateRuntimeDataDirectory should create it.
        SetEnvironmentVariableW(L"FRAMEUNLOCK_DATA_DIR", nullptr);
        SetEnvironmentVariableW(L"LOCALAPPDATA", testRoot.c_str());
        std::wstring directory;
        const std::wstring expectedDefault = testRoot + L"\\GenshinFrameUnlockOnly";
        Check(frameunlock::GetOrCreateRuntimeDataDirectory(directory) &&
                  directory == expectedDefault &&
                  frameunlock::IsDirectory(expectedDefault),
              "runtime data directory is created under LocalAppData");

        // The explicit override must create nested directories and support
        // write/read round-trips through the same Win32 profile APIs as the GUI.
        const std::wstring overrideDirectory = testRoot + L"\\custom\\nested";
        SetEnvironmentVariableW(L"FRAMEUNLOCK_DATA_DIR", overrideDirectory.c_str());
        directory.clear();
        Check(frameunlock::GetOrCreateRuntimeDataDirectory(directory) &&
                  directory == overrideDirectory,
              "FRAMEUNLOCK_DATA_DIR override is honored and created");

        std::wstring iniPath;
        std::wstring logPath;
        Check(frameunlock::BuildRuntimeFilePath(directory, frameunlock::kRuntimeIniName, iniPath) &&
                  iniPath == overrideDirectory + L"\\FrameUnlock.ini" &&
                  frameunlock::BuildRuntimeFilePath(directory, frameunlock::kRuntimeLogName,
                                                    logPath),
              "runtime INI and log paths are built inside the data directory");

        const wchar_t* unicodePath = L"D:\\游戏目录\\原神\\YuanShen.exe";
        const BOOL wroteFps = WritePrivateProfileStringW(L"Frame", L"Fps", L"222", iniPath.c_str());
        const BOOL wroteVsync =
            WritePrivateProfileStringW(L"Frame", L"DisableVSync", L"0", iniPath.c_str());
        const BOOL wroteFog =
            WritePrivateProfileStringW(L"Visual", L"DisableFog", L"1", iniPath.c_str());
        const BOOL wrotePath =
            WritePrivateProfileStringW(L"Game", L"Path", unicodePath, iniPath.c_str());
        const DWORD writeError = GetLastError();
        wchar_t readPath[32768] = {};
        GetPrivateProfileStringW(L"Game", L"Path", L"", readPath, _countof(readPath),
                                 iniPath.c_str());
        const int readFps = GetPrivateProfileIntW(L"Frame", L"Fps", 0, iniPath.c_str());
        const int readVsync =
            GetPrivateProfileIntW(L"Frame", L"DisableVSync", 1, iniPath.c_str());
        const int readFog =
            GetPrivateProfileIntW(L"Visual", L"DisableFog", 0, iniPath.c_str());
        const bool roundTrip =
            wroteFps && wroteVsync && wroteFog && wrotePath && readFps == 222 &&
            readVsync == 0 && readFog == 1 && std::wcscmp(readPath, unicodePath) == 0;
        if (!roundTrip)
        {
            std::printf("  write flags=%d/%d/%d/%d error=%lu fps=%d vsync=%d fog=%d "
                        "pathMatch=%d\n",
                        wroteFps, wroteVsync, wroteFog, wrotePath, writeError, readFps,
                        readVsync, readFog, std::wcscmp(readPath, unicodePath) == 0);
            std::printf("  read path length=%zu expected length=%zu\n",
                        std::wcslen(readPath), std::wcslen(unicodePath));
        }
        Check(roundTrip,
              "runtime INI supports full write/read round-trip including Unicode game paths");
    }

    void CheckAdaptiveResolver()
    {
        const wchar_t* gamePath =
            L"D:\\Bin\\miHoYo Launcher\\games\\Genshin Impact Game\\YuanShen.exe";
        if (GetFileAttributesW(gamePath) == INVALID_FILE_ATTRIBUTES)
        {
            std::printf("SKIP: adaptive resolver has no installed game to inspect\n");
            return;
        }

        frameunlock::AdaptiveTargets fileTargets;
        const bool fileOk = frameunlock::ResolveAdaptiveFromFile(gamePath, fileTargets);
        if (!fileOk)
            PrintDiagnostic("adaptive file diagnostic", fileTargets.diagnostic);
        else
            std::printf("  adaptive targets: get=0x%08X set=0x%08X state=0x%08X "
                        "change=0x%08X fog=0x%08X vsync=%d impl=0x%08X wrapper=0x%08X\n",
                        fileTargets.getFrameRva, fileTargets.setFrameRva,
                        fileTargets.frameStateRva, fileTargets.changeFovRva,
                        fileTargets.displayFogRva,
                        fileTargets.supportsVsync ? 1 : 0, fileTargets.syncImplRva,
                        fileTargets.syncWrapperRva);
        Check(fileOk, "adaptive resolver scans the CN 7.3 PE file");
        Check(fileOk &&
                  fileTargets.getFrameRva == 0x0121B440u &&
                  fileTargets.setFrameRva == 0x0121B450u &&
                  fileTargets.frameStateRva == 0x05428C9Cu,
              "adaptive resolver identifies the frame getter/setter and shared state");
        Check(fileOk &&
                  fileTargets.changeFovRva == 0x01514310u &&
                  fileTargets.supportsFog &&
                  fileTargets.displayFogRva == 0x0152A070u &&
                  fileTargets.supportsVsync &&
                  fileTargets.syncImplRva == 0x0131A9F0u &&
                  fileTargets.syncWrapperRva == 0x004E46C0u,
              "adaptive resolver identifies ChangeFOV, DisplayFog, and the VSync wrapper chain");

        // A loaded game image has section data at VirtualAddress, not at the
        // raw file offset. Build that layout in a private read/write buffer to
        // exercise the same resolver entry point used inside the game process.
        HANDLE file = CreateFileW(gamePath, GENERIC_READ,
                                  FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                                  OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        HANDLE mapping = file != INVALID_HANDLE_VALUE
            ? CreateFileMappingW(file, nullptr, PAGE_READONLY, 0, 0, nullptr)
            : nullptr;
        const uint8_t* view = mapping != nullptr
            ? static_cast<const uint8_t*>(MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, 0))
            : nullptr;
        LARGE_INTEGER fileSize = {};
        bool loadedOk = false;
        frameunlock::AdaptiveTargets memoryTargets;
        uint8_t* loaded = nullptr;
        if (view != nullptr && GetFileSizeEx(file, &fileSize))
        {
            const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(view);
            if (dos->e_magic == IMAGE_DOS_SIGNATURE &&
                static_cast<uint64_t>(dos->e_lfanew) +
                        sizeof(IMAGE_NT_HEADERS64) <=
                    static_cast<uint64_t>(fileSize.QuadPart))
            {
                const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(
                    view + dos->e_lfanew);
                const DWORD imageSize = nt->OptionalHeader.SizeOfImage;
                if (nt->Signature == IMAGE_NT_SIGNATURE &&
                    imageSize >= nt->OptionalHeader.SizeOfHeaders)
                {
                    loaded = static_cast<uint8_t*>(VirtualAlloc(
                        nullptr, imageSize, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
                }
                if (loaded != nullptr)
                {
                    std::memcpy(loaded, view, nt->OptionalHeader.SizeOfHeaders);
                    const IMAGE_SECTION_HEADER* sections = IMAGE_FIRST_SECTION(nt);
                    for (WORD i = 0; i < nt->FileHeader.NumberOfSections; ++i)
                    {
                        const IMAGE_SECTION_HEADER& section = sections[i];
                        const uint64_t destination = section.VirtualAddress;
                        const uint64_t source = section.PointerToRawData;
                        uint64_t length = section.SizeOfRawData;
                        if (section.Misc.VirtualSize != 0)
                            length = std::min<uint64_t>(length, section.Misc.VirtualSize);
                        if (destination > imageSize || length > imageSize - destination ||
                            source > static_cast<uint64_t>(fileSize.QuadPart) ||
                            length > static_cast<uint64_t>(fileSize.QuadPart) - source)
                            continue;
                        std::memcpy(loaded + destination, view + source,
                                    static_cast<size_t>(length));
                    }
                    loadedOk = frameunlock::ResolveAdaptiveFromMemory(loaded, memoryTargets);
                    if (!loadedOk)
                        PrintDiagnostic("adaptive memory diagnostic", memoryTargets.diagnostic);
                }
            }
        }
        Check(loadedOk &&
                  memoryTargets.getFrameRva == fileTargets.getFrameRva &&
                  memoryTargets.setFrameRva == fileTargets.setFrameRva &&
                  memoryTargets.changeFovRva == fileTargets.changeFovRva &&
                  memoryTargets.supportsFog == fileTargets.supportsFog &&
                  memoryTargets.displayFogRva == fileTargets.displayFogRva &&
                  memoryTargets.supportsVsync == fileTargets.supportsVsync &&
                  memoryTargets.syncImplRva == fileTargets.syncImplRva &&
                  memoryTargets.syncWrapperRva == fileTargets.syncWrapperRva,
              "adaptive resolver returns identical targets for loaded-image memory layout");
        if (loaded != nullptr && fileTargets.ok)
        {
            // Simulate a future rebuild that changed the optional scheduler
            // and VSync implementation beyond recognition. The frame setter
            // pair must still be usable on its own.
            if (fileTargets.changeFovRva != 0)
                std::memset(loaded + fileTargets.changeFovRva, 0xCC, 8);
            if (fileTargets.syncImplRva != 0)
                std::memset(loaded + fileTargets.syncImplRva, 0xCC, 8);
            if (fileTargets.displayFogRva != 0)
                std::memset(loaded + fileTargets.displayFogRva, 0xCC, 8);
            frameunlock::AdaptiveTargets optionalTargets;
            const bool optionalOk =
                frameunlock::ResolveAdaptiveFromMemory(loaded, optionalTargets);
            Check(optionalOk &&
                      optionalTargets.setFrameRva == fileTargets.setFrameRva &&
                      optionalTargets.changeFovRva == 0 &&
                      !optionalTargets.supportsFog &&
                      optionalTargets.displayFogRva == 0 &&
                      !optionalTargets.supportsVsync,
                  "adaptive resolver keeps the frame hook when optional scheduler/VSync/fog patterns change");
        }
        if (loaded != nullptr)
            VirtualFree(loaded, 0, MEM_RELEASE);
        if (view != nullptr)
            UnmapViewOfFile(view);
        if (mapping != nullptr)
            CloseHandle(mapping);
        if (file != INVALID_HANDLE_VALUE)
            CloseHandle(file);

        frameunlock::AdaptiveTargets rejected;
        Check(!frameunlock::ResolveAdaptiveFromMemory(GetModuleHandleW(nullptr), rejected),
              "adaptive resolver rejects a module without the target patterns");
    }
}

int main()
{
    std::vector<std::string> calls;
    auto recordFrame = [&](int value) { calls.push_back("fps=" + std::to_string(value)); };
    auto recordSync = [&](int value) { calls.push_back("sync=" + std::to_string(value)); };

    frameunlock::ApplyFrameOverride(144, true, recordFrame, recordSync);
    Check(calls.size() == 2 && calls[0] == "sync=0" && calls[1] == "fps=144",
          "frame override turns VSync off first, then sets target FPS");

    calls.clear();
    frameunlock::ApplyFrameOverride(165, false, recordFrame, recordSync);
    Check(calls.size() == 1 && calls[0] == "fps=165",
          "VSync is left alone when its override is disabled");

    calls.clear();
    frameunlock::ApplyFrameOverride(5, true, recordFrame, recordSync);
    Check(calls.size() == 2 && calls[1] == "fps=30", "low target is clamped to 30");
    calls.clear();
    frameunlock::ApplyFrameOverride(5000, true, recordFrame, recordSync);
    Check(calls.size() == 2 && calls[1] == "fps=1000", "high target is clamped to 1000");

    Check(frameunlock::FindProfileByHash(std::string(64, '0')) == nullptr,
          "unknown game hash is rejected");
    Check(frameunlock::GetGameProfileCount() == 2,
          "only the two supported 7.3 profiles are present");
    Check(frameunlock::FindProfileByHeaders(L"YuanShen.exe", 0x164BE000u, 0x6B0FE040u) != nullptr,
          "CN 7.3 header values are recognized");
    Check(frameunlock::FindProfileByHeaders(L"YuanShen.exe", 0x164BF000u, 0x6B0FE040u) == nullptr,
          "different image size is rejected");

    CheckRuntimePaths();
    CheckInstalledGame();
    CheckAdaptiveResolver();
    std::printf("unit failures: %d\n", g_failures);
    return g_failures == 0 ? 0 : 1;
}
