// End-to-end offline test: launch TestTarget.exe suspended, inject the
// test-only DLL build, resume it, and verify the hook's observable results.

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include "../common/Inject.h"

#include <windows.h>

#include <cmath>
#include <cstdio>
#include <cwchar>
#include <string>
#include <vector>

namespace
{
    bool ReadAllText(const wchar_t* path, std::string& out)
    {
        HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                  nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file == INVALID_HANDLE_VALUE)
            return false;
        LARGE_INTEGER size = {};
        if (!GetFileSizeEx(file, &size) || size.QuadPart <= 0 || size.QuadPart > 65536)
        {
            CloseHandle(file);
            return false;
        }
        out.resize(static_cast<size_t>(size.QuadPart));
        DWORD read = 0;
        const BOOL ok = ReadFile(file, out.data(), static_cast<DWORD>(out.size()), &read, nullptr);
        CloseHandle(file);
        out.resize(read);
        return ok != FALSE;
    }

    bool ReadIntField(const std::string& text, const char* key, int& value)
    {
        const std::string prefix = std::string(key) + "=";
        const size_t position = text.find(prefix);
        if (position == std::string::npos)
            return false;
        return std::sscanf(text.c_str() + position + prefix.size(), "%d", &value) == 1;
    }

    bool ReadFloatField(const std::string& text, const char* key, double& value)
    {
        const std::string prefix = std::string(key) + "=";
        const size_t position = text.find(prefix);
        if (position == std::string::npos)
            return false;
        return std::sscanf(text.c_str() + position + prefix.size(), "%lf", &value) == 1;
    }
}

int wmain(int argc, wchar_t** argv)
{
    if (argc < 5)
    {
        std::printf("usage: InjectSmokeTest.exe <TestTarget.exe> <test-dll> <workdir> <result> "
                    "[--fog-off]\n");
        return 64;
    }

    const std::wstring targetPath = argv[1];
    const std::wstring dllPath = argv[2];
    const std::wstring workDirectory = argv[3];
    const std::wstring resultPath = argv[4];
    const bool expectFogSuppressed = argc < 6 || std::wcscmp(argv[5], L"--fog-off") != 0;
    DeleteFileW(resultPath.c_str());

    std::wstring commandLine = L"\"" + targetPath + L"\" \"" + resultPath + L"\"";
    std::vector<wchar_t> commandLineBuffer(commandLine.begin(), commandLine.end());
    commandLineBuffer.push_back(L'\0');

    STARTUPINFOW startup = {};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process = {};
    if (!CreateProcessW(targetPath.c_str(), commandLineBuffer.data(), nullptr, nullptr,
                        FALSE, CREATE_SUSPENDED, nullptr, workDirectory.c_str(),
                        &startup, &process))
    {
        std::printf("FAIL: CreateProcessW error=%lu\n", GetLastError());
        return 1;
    }

    DWORD injectError = ERROR_SUCCESS;
    if (!frameunlock::InjectDll(process.hProcess, dllPath, injectError))
    {
        std::printf("FAIL: InjectDll error=%lu\n", injectError);
        TerminateProcess(process.hProcess, 1);
        CloseHandle(process.hThread);
        CloseHandle(process.hProcess);
        return 1;
    }

    if (ResumeThread(process.hThread) == static_cast<DWORD>(-1))
    {
        std::printf("FAIL: ResumeThread error=%lu\n", GetLastError());
        TerminateProcess(process.hProcess, 1);
        CloseHandle(process.hThread);
        CloseHandle(process.hProcess);
        return 1;
    }
    CloseHandle(process.hThread);

    const DWORD wait = WaitForSingleObject(process.hProcess, 15000);
    if (wait != WAIT_OBJECT_0)
    {
        std::printf("FAIL: TestTarget did not exit in time\n");
        TerminateProcess(process.hProcess, 1);
        CloseHandle(process.hProcess);
        return 1;
    }

    DWORD exitCode = 1;
    GetExitCodeProcess(process.hProcess, &exitCode);
    CloseHandle(process.hProcess);
    if (exitCode != 0)
    {
        std::printf("FAIL: TestTarget exit code=%lu\n", exitCode);
        return 1;
    }

    std::string result;
    if (!ReadAllText(resultPath.c_str(), result))
    {
        std::printf("FAIL: result file was not written\n");
        return 1;
    }

    int targetFps = -1;
    int vsync = -1;
    int fovCalls = -1;
    int fogCalls = -1;
    int fogSuppressed = -1;
    int fogInputMutated = -1;
    double lastFov = -1.0;
    const bool parsed =
        ReadIntField(result, "target_fps", targetFps) &&
        ReadIntField(result, "vsync", vsync) &&
        ReadIntField(result, "fov_calls", fovCalls) &&
        ReadFloatField(result, "last_fov", lastFov) &&
        ReadIntField(result, "fog_calls", fogCalls) &&
        ReadIntField(result, "fog_suppressed", fogSuppressed) &&
        ReadIntField(result, "fog_input_mutated", fogInputMutated);

    std::printf("result: target_fps=%d vsync=%d fov_calls=%d last_fov=%.2f "
                "fog_calls=%d fog_suppressed=%d fog_input_mutated=%d\n",
                targetFps, vsync, fovCalls, lastFov, fogCalls, fogSuppressed,
                fogInputMutated);
    const int expectedFogSuppressed = expectFogSuppressed ? 150 : 0;
    const bool passed = parsed && targetFps == 144 && vsync == 0 &&
                        fovCalls == 150 && std::fabs(lastFov - 59.0) < 0.01 &&
                        fogCalls == 150 && fogSuppressed == expectedFogSuppressed &&
                        fogInputMutated == 0;
    if (passed)
    {
        std::printf(expectFogSuppressed
                        ? "PASS: hook applied 144 FPS / VSync off, survived simulated resets, "
                          "preserved ChangeFOV, and suppressed fog without mutating its input\n"
                        : "PASS: fog-left-alone mode preserved all 150 DisplayFog calls without "
                          "mutating the caller buffer\n");
    }
    else
    {
        std::printf("FAIL: unexpected hook result\n");
    }
    return passed ? 0 : 1;
}
