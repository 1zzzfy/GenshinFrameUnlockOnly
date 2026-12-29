#pragma once

// Runtime settings and diagnostics live outside the program directory so the
// tool also works when it is placed in a read-only/restricted folder.

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>

#include <cwchar>
#include <string>

namespace frameunlock
{
    inline constexpr wchar_t kRuntimeDirectoryName[] = L"GenshinFrameUnlockOnly";
    inline constexpr wchar_t kRuntimeIniName[] = L"FrameUnlock.ini";
    inline constexpr wchar_t kRuntimeLogName[] = L"FrameUnlock.log";

    inline std::wstring TrimTrailingSeparators(std::wstring path)
    {
        while (path.size() > 1 && (path.back() == L'\\' || path.back() == L'/'))
        {
            if (path.size() == 3 && path[1] == L':')
                break;
            path.pop_back();
        }
        return path;
    }

    inline bool ReadEnvironmentString(const wchar_t* name, std::wstring& value)
    {
        wchar_t buffer[32768] = {};
        const DWORD length = GetEnvironmentVariableW(name, buffer, _countof(buffer));
        if (length == 0 || length >= _countof(buffer))
            return false;
        value.assign(buffer, length);
        return true;
    }

    inline bool IsDirectory(const std::wstring& path)
    {
        const DWORD attributes = GetFileAttributesW(path.c_str());
        return attributes != INVALID_FILE_ATTRIBUTES &&
               (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
    }

    // Creates every missing component below an absolute drive path. Accepts
    // forward or back slashes and leaves an existing directory untouched.
    inline bool EnsureDirectoryTree(const std::wstring& path)
    {
        if (path.empty())
            return false;

        wchar_t buffer[32768] = {};
        const DWORD length = GetFullPathNameW(path.c_str(), _countof(buffer), buffer, nullptr);
        if (length == 0 || length >= _countof(buffer))
            return false;
        std::wstring absolute = TrimTrailingSeparators(std::wstring(buffer, length));
        if (IsDirectory(absolute))
            return true;

        size_t start = 0;
        if (absolute.size() >= 2 && absolute[1] == L':')
        {
            start = 2;
        }
        else if (absolute.size() >= 2 && absolute[0] == L'\\' && absolute[1] == L'\\')
        {
            // Skip the UNC server and share components.
            const size_t serverEnd = absolute.find_first_of(L"\\/", 2);
            if (serverEnd == std::wstring::npos)
                return false;
            const size_t shareEnd = absolute.find_first_of(L"\\/", serverEnd + 1);
            if (shareEnd == std::wstring::npos)
                return IsDirectory(absolute);
            start = shareEnd;
        }
        else
        {
            return false;
        }

        for (size_t index = start; index < absolute.size(); ++index)
        {
            if (absolute[index] != L'\\' && absolute[index] != L'/')
                continue;
            const std::wstring prefix = absolute.substr(0, index);
            if (prefix.empty() || (prefix.size() == 2 && prefix[1] == L':'))
                continue;
            if (CreateDirectoryW(prefix.c_str(), nullptr))
                continue;
            const DWORD error = GetLastError();
            if (error != ERROR_ALREADY_EXISTS || !IsDirectory(prefix))
                return false;
        }

        if (!CreateDirectoryW(absolute.c_str(), nullptr) && GetLastError() != ERROR_ALREADY_EXISTS)
            return false;
        return IsDirectory(absolute);
    }

    // Production default: %LOCALAPPDATA%\GenshinFrameUnlockOnly.
    // FRAMEUNLOCK_DATA_DIR is an explicit override used by tests and portable
    // deployments; it is inherited by the game launched from the GUI.
    inline bool GetRuntimeDataDirectory(std::wstring& directory)
    {
        std::wstring overridePath;
        if (ReadEnvironmentString(L"FRAMEUNLOCK_DATA_DIR", overridePath) &&
            !TrimTrailingSeparators(overridePath).empty())
        {
            directory = TrimTrailingSeparators(overridePath);
            return true;
        }

        std::wstring localAppData;
        if (!ReadEnvironmentString(L"LOCALAPPDATA", localAppData) ||
            TrimTrailingSeparators(localAppData).empty())
            return false;
        localAppData = TrimTrailingSeparators(localAppData);
        directory = localAppData;
        if (directory.back() != L'\\' && directory.back() != L'/')
            directory.push_back(L'\\');
        directory += kRuntimeDirectoryName;
        return true;
    }

    inline bool GetOrCreateRuntimeDataDirectory(std::wstring& directory)
    {
        std::wstring candidate;
        if (!GetRuntimeDataDirectory(candidate) || !EnsureDirectoryTree(candidate))
            return false;
        directory = candidate;
        return true;
    }

    inline bool BuildRuntimeFilePath(const std::wstring& directory, const wchar_t* name,
                                     std::wstring& path)
    {
        if (directory.empty() || name == nullptr || *name == L'\0')
            return false;
        path = directory;
        if (path.back() != L'\\' && path.back() != L'/')
            path.push_back(L'\\');
        path += name;
        return true;
    }

    inline bool CopyToFixedBuffer(const std::wstring& text, wchar_t* destination,
                                  size_t capacity)
    {
        if (destination == nullptr || capacity == 0 || text.size() + 1 > capacity)
            return false;
        std::wmemcpy(destination, text.c_str(), text.size() + 1);
        return true;
    }
}
