#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>

#include <string>

namespace frameunlock
{
    inline std::wstring FormatWin32Error(DWORD code)
    {
        if (code == ERROR_SUCCESS)
            return L"未知错误";

        LPWSTR message = nullptr;
        const DWORD length = FormatMessageW(
            FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM |
                FORMAT_MESSAGE_IGNORE_INSERTS,
            nullptr, code, 0, reinterpret_cast<LPWSTR>(&message), 0, nullptr);

        std::wstring result;
        if (length != 0 && message != nullptr)
        {
            result.assign(message, length);
            while (!result.empty() &&
                   (result.back() == L'\r' || result.back() == L'\n' ||
                    result.back() == L' ' || result.back() == L'\t'))
                result.pop_back();
            LocalFree(message);
        }
        if (result.empty())
            result = L"Win32 错误码 " + std::to_wstring(code);
        else
            result += L" (错误码 " + std::to_wstring(code) + L")";
        return result;
    }

    // Inject a DLL by making the target process call LoadLibraryW. The caller
    // owns processHandle. This contains no hooking or game-specific logic.
    inline bool InjectDll(HANDLE processHandle, const std::wstring& dllPath, DWORD& errorOut)
    {
        errorOut = ERROR_SUCCESS;
        if (processHandle == nullptr || processHandle == INVALID_HANDLE_VALUE)
        {
            errorOut = ERROR_INVALID_HANDLE;
            return false;
        }
        if (dllPath.empty())
        {
            errorOut = ERROR_INVALID_PARAMETER;
            return false;
        }

        const SIZE_T byteCount = (dllPath.size() + 1) * sizeof(wchar_t);
        void* remotePath = VirtualAllocEx(processHandle, nullptr, byteCount,
                                          MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        if (remotePath == nullptr)
        {
            errorOut = GetLastError();
            return false;
        }

        bool ok = false;
        // A timed-out remote thread may still be reading the path. In that
        // case leave the allocation in the target rather than freeing memory
        // that could still be in use.
        bool releaseRemotePath = true;
        HMODULE kernel32 = GetModuleHandleW(L"kernel32.dll");
        FARPROC loadLibraryAddress = kernel32 != nullptr
            ? GetProcAddress(kernel32, "LoadLibraryW")
            : nullptr;
        if (loadLibraryAddress == nullptr)
        {
            errorOut = GetLastError();
            goto cleanup;
        }

        if (!WriteProcessMemory(processHandle, remotePath, dllPath.c_str(), byteCount, nullptr))
        {
            errorOut = GetLastError();
            goto cleanup;
        }

        {
            HANDLE thread = CreateRemoteThread(
                processHandle, nullptr, 0,
                reinterpret_cast<LPTHREAD_START_ROUTINE>(loadLibraryAddress),
                remotePath, 0, nullptr);
            if (thread == nullptr)
            {
                errorOut = GetLastError();
                goto cleanup;
            }

            const DWORD waitResult = WaitForSingleObject(thread, 15000);
            if (waitResult == WAIT_TIMEOUT)
            {
                errorOut = ERROR_TIMEOUT;
                releaseRemotePath = false;
                CloseHandle(thread);
                goto cleanup;
            }
            if (waitResult != WAIT_OBJECT_0)
            {
                errorOut = GetLastError();
                releaseRemotePath = false;
                CloseHandle(thread);
                goto cleanup;
            }

            DWORD moduleHandle = 0;
            if (!GetExitCodeThread(thread, &moduleHandle))
            {
                errorOut = GetLastError();
                CloseHandle(thread);
                goto cleanup;
            }
            CloseHandle(thread);

            if (moduleHandle == 0)
            {
                errorOut = ERROR_DLL_INIT_FAILED;
                goto cleanup;
            }
            ok = true;
        }

    cleanup:
        if (releaseRemotePath)
            VirtualFreeEx(processHandle, remotePath, 0, MEM_RELEASE);
        return ok;
    }
}
