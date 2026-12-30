#pragma once

// Runtime structural resolver for the native frame-rate and VSync entry
// points. It deliberately matches instruction shapes rather than whole-file
// hashes or fixed build RVAs, so an unknown game build can be checked without
// modifying it and without downloading anything.

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <limits>
#include <string>
#include <vector>

namespace frameunlock
{
    struct AdaptiveTargets
    {
        bool ok = false;
        bool supportsVsync = false;
        bool supportsFog = false;

        uint32_t getFrameRva = 0;
        uint32_t setFrameRva = 0;
        uint32_t frameStateRva = 0;

        uint32_t syncImplRva = 0;
        uint32_t syncWrapperRva = 0;

        uint32_t changeFovRva = 0;
        uint32_t displayFogRva = 0;

        std::wstring diagnostic;
        std::wstring schedulerDiagnostic;
        std::wstring vsyncDiagnostic;
        std::wstring fogDiagnostic;
    };

    namespace adaptive_detail
    {
        struct SectionSpan
        {
            const uint8_t* data = nullptr;
            size_t size = 0;
            uint32_t rva = 0;
        };

        struct ImageSpans
        {
            std::vector<SectionSpan> executableSections;
            uint64_t imageSize = 0;
        };

        inline bool FitsWindowsRange(uint64_t offset, uint64_t length, size_t viewSize,
                                     bool loadedImage) noexcept
        {
            if (loadedImage)
                return true;
            return offset <= static_cast<uint64_t>(viewSize) &&
                   length <= static_cast<uint64_t>(viewSize) - offset;
        }

        inline bool ParseImageHeaders(const uint8_t* view, size_t viewSize, bool loadedImage,
                                      ImageSpans& image, std::wstring& diagnostic)
        {
            image = ImageSpans{};
            diagnostic.clear();
            if (view == nullptr)
            {
                diagnostic = L"PE 映像为空";
                return false;
            }
            if (!FitsWindowsRange(0, sizeof(IMAGE_DOS_HEADER), viewSize, loadedImage))
            {
                diagnostic = L"PE 文件过小，缺少 DOS 文件头";
                return false;
            }

            const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(view);
            if (dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew <
                                                        static_cast<LONG>(sizeof(IMAGE_DOS_HEADER)))
            {
                diagnostic = L"PE DOS 文件头无效";
                return false;
            }

            const uint64_t ntOffset = static_cast<uint32_t>(dos->e_lfanew);
            if (!FitsWindowsRange(ntOffset, sizeof(IMAGE_NT_HEADERS64), viewSize, loadedImage))
            {
                diagnostic = L"PE NT 文件头超出文件范围";
                return false;
            }

            const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(view + ntOffset);
            if (nt->Signature != IMAGE_NT_SIGNATURE ||
                nt->FileHeader.Machine != IMAGE_FILE_MACHINE_AMD64 ||
                nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC)
            {
                diagnostic = L"仅支持 x64 Windows PE 映像";
                return false;
            }
            if (nt->FileHeader.NumberOfSections == 0 || nt->FileHeader.NumberOfSections > 96 ||
                nt->FileHeader.SizeOfOptionalHeader < sizeof(IMAGE_OPTIONAL_HEADER64))
            {
                diagnostic = L"PE 节表信息无效";
                return false;
            }

            image.imageSize = nt->OptionalHeader.SizeOfImage;
            if (image.imageSize == 0)
            {
                diagnostic = L"PE SizeOfImage 为 0";
                return false;
            }

            const uint64_t sectionTableOffset =
                ntOffset + sizeof(DWORD) + sizeof(IMAGE_FILE_HEADER) +
                nt->FileHeader.SizeOfOptionalHeader;
            const uint64_t sectionTableSize =
                static_cast<uint64_t>(nt->FileHeader.NumberOfSections) *
                sizeof(IMAGE_SECTION_HEADER);
            if (!FitsWindowsRange(sectionTableOffset, sectionTableSize, viewSize, loadedImage))
            {
                diagnostic = L"PE 节表超出文件范围";
                return false;
            }

            const auto* sections =
                reinterpret_cast<const IMAGE_SECTION_HEADER*>(view + sectionTableOffset);
            image.executableSections.reserve(nt->FileHeader.NumberOfSections);
            for (WORD i = 0; i < nt->FileHeader.NumberOfSections; ++i)
            {
                const IMAGE_SECTION_HEADER& section = sections[i];
                if ((section.Characteristics & IMAGE_SCN_MEM_EXECUTE) == 0)
                    continue;
                if (section.VirtualAddress >= image.imageSize)
                    continue;

                const uint64_t remaining = image.imageSize - section.VirtualAddress;
                uint64_t dataSize = 0;
                const uint8_t* data = nullptr;
                if (loadedImage)
                {
                    dataSize = std::min<uint64_t>(section.Misc.VirtualSize, remaining);
                    data = view + section.VirtualAddress;
                }
                else
                {
                    dataSize = section.SizeOfRawData;
                    if (section.Misc.VirtualSize != 0)
                        dataSize = std::min<uint64_t>(dataSize, section.Misc.VirtualSize);
                    const uint64_t rawOffset = section.PointerToRawData;
                    if (rawOffset >= viewSize)
                        continue;
                    dataSize = std::min<uint64_t>(dataSize, viewSize - rawOffset);
                    data = view + rawOffset;
                }
                dataSize = std::min<uint64_t>(dataSize, remaining);

                if (dataSize == 0 || dataSize > static_cast<uint64_t>(
                                                     std::numeric_limits<size_t>::max()))
                    continue;
                image.executableSections.push_back(
                    {data, static_cast<size_t>(dataSize), section.VirtualAddress});
            }

            if (image.executableSections.empty())
            {
                diagnostic = L"PE 中没有可扫描的代码节";
                return false;
            }
            return true;
        }

        struct PatternToken
        {
            uint8_t value = 0;
            bool fixed = false;
        };

        struct Pattern
        {
            std::vector<PatternToken> tokens;
            size_t anchor = 0;
            uint8_t anchorValue = 0;
        };

        inline bool IsPatternSpace(char c) noexcept
        {
            return c == ' ' || c == '\t' || c == '\r' || c == '\n';
        }

        inline int HexNibble(char c) noexcept
        {
            if (c >= '0' && c <= '9') return c - '0';
            if (c >= 'a' && c <= 'f') return c - 'a' + 10;
            if (c >= 'A' && c <= 'F') return c - 'A' + 10;
            return -1;
        }

        inline bool ParsePattern(const char* text, Pattern& pattern)
        {
            pattern = Pattern{};
            if (text == nullptr)
                return false;

            const char* cursor = text;
            while (*cursor != '\0')
            {
                while (IsPatternSpace(*cursor))
                    ++cursor;
                if (*cursor == '\0')
                    break;

                PatternToken token;
                if (cursor[0] == '?')
                {
                    if (cursor[1] != '?')
                        return false;
                    token.fixed = false;
                    cursor += 2;
                }
                else
                {
                    const int high = HexNibble(cursor[0]);
                    const int low = HexNibble(cursor[1]);
                    if (high < 0 || low < 0)
                        return false;
                    token.fixed = true;
                    token.value = static_cast<uint8_t>((high << 4) | low);
                    cursor += 2;
                }
                if (*cursor != '\0' && !IsPatternSpace(*cursor))
                    return false;
                pattern.tokens.push_back(token);
            }

            if (pattern.tokens.empty())
                return false;
            for (size_t i = 0; i < pattern.tokens.size(); ++i)
            {
                if (pattern.tokens[i].fixed)
                {
                    pattern.anchor = i;
                    pattern.anchorValue = pattern.tokens[i].value;
                    return true;
                }
            }
            return false;
        }

        inline void FindPatternHits(const ImageSpans& image, const Pattern& pattern,
                                    std::vector<uint32_t>& hits,
                                    size_t maximumHits = 256)
        {
            hits.clear();
            const size_t length = pattern.tokens.size();
            if (length == 0)
                return;

            for (const SectionSpan& section : image.executableSections)
            {
                if (section.size < length)
                    continue;

                const size_t maximumStart = section.size - length;
                size_t searchStart = 0;
                while (searchStart <= maximumStart)
                {
                    const size_t anchorOffset = searchStart + pattern.anchor;
                    const size_t candidateCount = maximumStart - searchStart + 1;
                    const uint8_t* range = section.data + anchorOffset;
                    const auto* found = static_cast<const uint8_t*>(
                        std::memchr(range, pattern.anchorValue, candidateCount));
                    if (found == nullptr)
                        break;

                    const size_t start = static_cast<size_t>(found - section.data) -
                                         pattern.anchor;
                    bool match = true;
                    for (size_t i = 0; i < length; ++i)
                    {
                        const PatternToken& token = pattern.tokens[i];
                        if (token.fixed && section.data[start + i] != token.value)
                        {
                            match = false;
                            break;
                        }
                    }
                    if (match)
                    {
                        hits.push_back(static_cast<uint32_t>(
                            static_cast<uint64_t>(section.rva) + start));
                        if (hits.size() >= maximumHits)
                            return;
                    }
                    searchStart = start + 1;
                }
            }
        }

        inline bool ReadImageU32(const ImageSpans& image, uint64_t rva, uint32_t& value) noexcept
        {
            for (const SectionSpan& section : image.executableSections)
            {
                const uint64_t sectionStart = section.rva;
                const uint64_t sectionEnd = sectionStart + section.size;
                if (rva >= sectionStart && rva + sizeof(uint32_t) <= sectionEnd)
                {
                    std::memcpy(&value,
                                section.data + static_cast<size_t>(rva - sectionStart),
                                sizeof(value));
                    return true;
                }
            }
            return false;
        }

        // Resolve a RIP-relative disp32 in an instruction whose end is
        // `instructionEndOffset` bytes after `baseRva`.
        inline bool ResolveRelativeTarget(const ImageSpans& image, uint32_t baseRva,
                                          uint32_t displacementOffset,
                                          uint32_t instructionEndOffset,
                                          uint32_t& targetRva) noexcept
        {
            uint32_t displacement = 0;
            if (!ReadImageU32(image, static_cast<uint64_t>(baseRva) + displacementOffset,
                              displacement))
                return false;
            const int64_t target = static_cast<int64_t>(baseRva) + instructionEndOffset +
                                   static_cast<int32_t>(displacement);
            if (target < 0 || static_cast<uint64_t>(target) >= image.imageSize)
                return false;
            targetRva = static_cast<uint32_t>(target);
            return true;
        }

        inline bool ResolveAdaptiveImage(const ImageSpans& image, AdaptiveTargets& targets)
        {
            constexpr const char* kFramePairSignature =
                "8B 05 ?? ?? ?? ?? C3 CC CC CC CC CC CC CC CC CC 89 0D ?? ?? ?? ?? C3";
            constexpr const char* kChangeFovSignature =
                "40 53 48 83 EC 60 0F 29 74 24 50 48 8B D9 0F 28 F1 E8 ?? ?? ?? ?? "
                "48 85 C0 0F 84 ?? ?? ?? ?? E8 ?? ?? ?? ?? 48 8B C8 48 8B 10 FF 92 "
                "F8 00 00 00";
            constexpr const char* kDisplayFogSignature =
                "0F B6 02 88 01 8B 42 04 89 41 04 F3 0F 10 52 14 F3 0F 10 4A 10 "
                "F3 0F 10";
            constexpr const char* kSetSyncImplSignature =
                "48 83 EC 28 48 63 41 5C 4C 69 C0 B0 01 00 00 48 8B 41 40 41 39 54 "
                "00 6C 74 ?? 41 89 54 00 6C 48 8B 01 FF 50 28";
            constexpr const char* kSetSyncWrapperSignature =
                "40 53 48 83 EC 20 8B D9 E8 ?? ?? ?? ?? 8B D3 48 8B C8 48 83 C4 20 "
                "5B E9 ?? ?? ?? ??";

            Pattern framePair;
            Pattern changeFov;
            Pattern displayFog;
            Pattern syncImpl;
            Pattern syncWrapper;
            if (!ParsePattern(kFramePairSignature, framePair) ||
                !ParsePattern(kChangeFovSignature, changeFov) ||
                !ParsePattern(kDisplayFogSignature, displayFog) ||
                !ParsePattern(kSetSyncImplSignature, syncImpl) ||
                !ParsePattern(kSetSyncWrapperSignature, syncWrapper))
            {
                targets.diagnostic = L"内置特征表达式无效";
                return false;
            }

            std::vector<uint32_t> hits;
            FindPatternHits(image, framePair, hits);
            if (hits.empty())
            {
                targets.diagnostic = L"未找到帧率读写函数对";
                return false;
            }
            if (hits.size() != 1)
            {
                targets.diagnostic = L"帧率读写函数对特征不唯一";
                return false;
            }

            const uint32_t pairRva = hits[0];
            uint32_t getterGlobal = 0;
            uint32_t setterGlobal = 0;
            if (!ResolveRelativeTarget(image, pairRva, 2, 6, getterGlobal) ||
                !ResolveRelativeTarget(image, pairRva, 18, 22, setterGlobal))
            {
                targets.diagnostic = L"帧率读写函数的全局变量引用超出映像范围";
                return false;
            }
            if (getterGlobal != setterGlobal)
            {
                targets.diagnostic = L"帧率读写函数未引用同一个全局变量";
                return false;
            }

            targets.getFrameRva = pairRva;
            targets.setFrameRva = pairRva + 16;
            targets.frameStateRva = getterGlobal;

            // ChangeFOV is only an optional extra trigger. The real FPS and
            // VSync setters are hooked directly, and the worker applies the
            // selected values once after hooks are enabled. A future build
            // whose ChangeFOV was recompiled beyond recognition can therefore
            // still receive the frame-rate override.
            FindPatternHits(image, changeFov, hits);
            if (hits.size() == 1)
            {
                targets.changeFovRva = hits[0];
            }
            else
            {
                targets.schedulerDiagnostic =
                    hits.empty() ? L"未找到可选的 ChangeFOV 调度入口"
                                 : L"可选的 ChangeFOV 调度入口不唯一";
            }

            // DisplayFog is independent of the frame limiter. Resolve it
            // separately so a changed fog function never disables FPS/VSync,
            // and a changed VSync function never prevents fog suppression.
            FindPatternHits(image, displayFog, hits);
            if (hits.size() == 1)
            {
                targets.displayFogRva = hits[0];
                targets.supportsFog = true;
            }
            else
            {
                targets.fogDiagnostic =
                    hits.empty() ? L"未找到显示雾气函数特征"
                                 : L"显示雾气函数特征不唯一";
            }

            // VSync is valuable but optional if a future build recompiles its
            // implementation beyond recognition. FPS unlocking still works.
            FindPatternHits(image, syncImpl, hits);
            if (hits.empty())
            {
                targets.vsyncDiagnostic = L"未找到垂直同步实现函数特征";
                return true;
            }
            if (hits.size() != 1)
            {
                targets.vsyncDiagnostic = L"垂直同步实现函数特征不唯一";
                return true;
            }

            const uint32_t implRva = hits[0];
            FindPatternHits(image, syncWrapper, hits);
            uint32_t matchedWrapper = 0;
            size_t wrapperMatches = 0;
            for (uint32_t wrapperRva : hits)
            {
                uint32_t tailTarget = 0;
                if (ResolveRelativeTarget(image, wrapperRva, 24, 28, tailTarget) &&
                    tailTarget == implRva)
                {
                    matchedWrapper = wrapperRva;
                    ++wrapperMatches;
                }
            }
            if (wrapperMatches != 1)
            {
                targets.vsyncDiagnostic =
                    wrapperMatches == 0 ? L"未找到指向垂直同步实现的包装入口"
                                        : L"指向垂直同步实现的包装入口不唯一";
                return true;
            }

            targets.syncImplRva = implRva;
            targets.syncWrapperRva = matchedWrapper;
            targets.supportsVsync = true;
            return true;
        }

        inline std::wstring FileError(const wchar_t* action, DWORD error)
        {
            return std::wstring(action) + L"（系统错误 " + std::to_wstring(error) + L"）";
        }
    }

    inline bool ResolveAdaptiveImageSpans(const void* imageBase, size_t viewSize,
                                          bool loadedImage, AdaptiveTargets& targets)
    {
        using namespace adaptive_detail;
        targets = AdaptiveTargets{};
        ImageSpans image;
        std::wstring parseError;
        if (!ParseImageHeaders(static_cast<const uint8_t*>(imageBase), viewSize,
                               loadedImage, image, parseError))
        {
            targets.diagnostic = parseError;
            return false;
        }
        if (!ResolveAdaptiveImage(image, targets))
            return false;
        targets.ok = true;
        targets.diagnostic.clear();
        return true;
    }

    inline bool ResolveAdaptiveFromMemory(const void* moduleBase, AdaptiveTargets& targets)
    {
        return ResolveAdaptiveImageSpans(moduleBase, 0, true, targets);
    }

    inline bool ResolveAdaptiveFromMappedFile(const void* fileView, size_t fileSize,
                                              AdaptiveTargets& targets)
    {
        return ResolveAdaptiveImageSpans(fileView, fileSize, false, targets);
    }

    inline bool ResolveAdaptiveFromFile(const wchar_t* path, AdaptiveTargets& targets)
    {
        using namespace adaptive_detail;
        targets = AdaptiveTargets{};
        if (path == nullptr || path[0] == L'\0')
        {
            targets.diagnostic = L"游戏路径为空";
            return false;
        }

        HANDLE file = CreateFileW(path, GENERIC_READ,
                                  FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                  nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file == INVALID_HANDLE_VALUE)
        {
            targets.diagnostic = FileError(L"无法打开游戏文件", GetLastError());
            return false;
        }

        LARGE_INTEGER fileSize = {};
        if (!GetFileSizeEx(file, &fileSize) || fileSize.QuadPart <= 0 ||
            static_cast<uint64_t>(fileSize.QuadPart) >
                static_cast<uint64_t>(std::numeric_limits<size_t>::max()))
        {
            const DWORD error = GetLastError();
            CloseHandle(file);
            targets.diagnostic = FileError(L"无法读取游戏文件大小", error);
            return false;
        }

        HANDLE mapping = CreateFileMappingW(file, nullptr, PAGE_READONLY, 0, 0, nullptr);
        if (mapping == nullptr)
        {
            const DWORD error = GetLastError();
            CloseHandle(file);
            targets.diagnostic = FileError(L"无法映射游戏文件", error);
            return false;
        }

        const void* view = MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, 0);
        if (view == nullptr)
        {
            const DWORD error = GetLastError();
            CloseHandle(mapping);
            CloseHandle(file);
            targets.diagnostic = FileError(L"无法读取游戏文件视图", error);
            return false;
        }

        const bool ok = ResolveAdaptiveFromMappedFile(
            view, static_cast<size_t>(fileSize.QuadPart), targets);
        UnmapViewOfFile(view);
        CloseHandle(mapping);
        CloseHandle(file);
        return ok;
    }
}
