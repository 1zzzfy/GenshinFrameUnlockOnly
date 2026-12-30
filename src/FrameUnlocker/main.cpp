// FrameUnlocker: native Win32 + Direct2D front end. It validates the selected
// game build, launches it (or attaches to it), and injects FrameUnlockCore.dll.
// Runtime settings/logs live under %LOCALAPPDATA%\GenshinFrameUnlockOnly.
// The program has no network code and no features other than frame unlock.

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>
#include <commdlg.h>
#include <tlhelp32.h>
#include <d2d1.h>
#include <d2d1helper.h>
#include <dwrite.h>
#include <dwmapi.h>
#include <wincodec.h>

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cwchar>
#include <cwctype>
#include <initializer_list>
#include <string>
#include <vector>

#include "../common/AdaptiveResolver.h"
#include "../common/FramePolicy.h"
#include "../common/GameProfile.h"
#include "../common/Inject.h"
#include "../common/RuntimePaths.h"
#include "resource.h"

#pragma comment(lib, "comdlg32.lib")
#pragma comment(lib, "d2d1.lib")
#pragma comment(lib, "dwrite.lib")
#pragma comment(lib, "dwmapi.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "windowscodecs.lib")

namespace
{
    enum ControlId : int
    {
        kIdFps = 101,
        kIdPath = 103,
    };

    constexpr UINT_PTR kAnimationTimer = 1;
    constexpr UINT kAnimationIntervalMs = 16;
    constexpr wchar_t kWindowClass[] = L"GenshinFrameUnlockOnlyWindow";
    constexpr wchar_t kWindowTitle[] = L"原神解帧工具 v1.7.1";
    constexpr wchar_t kAppTitle[] = L"原神解帧工具（纯净版）";
    constexpr wchar_t kAppVersion[] = L"v1.7.1";

    namespace layout
    {
        constexpr float kWindowWidth = 1180.0f;
        constexpr float kWindowHeight = 720.0f;
        constexpr float kTitleHeight = 56.0f;

        // HoYoPlay-inspired full-bleed composition: scenic artwork fills the
        // canvas, a single frosted settings panel floats on the right, and the
        // launch action is anchored to the lower-right edge like an official
        // game launcher.
        constexpr float kPanelX = 684.0f;
        constexpr float kPanelY = 84.0f;
        constexpr float kPanelWidth = 456.0f;
        constexpr float kPanelHeight = 520.0f;

        constexpr float kFpsFieldX = 708.0f;
        constexpr float kFpsFieldY = 202.0f;
        constexpr float kFpsFieldWidth = 148.0f;
        constexpr float kFpsFieldHeight = 62.0f;

        constexpr float kChipStartX = 708.0f;
        constexpr float kChipY = 274.0f;
        constexpr float kChipWidth = 74.0f;
        constexpr float kChipHeight = 34.0f;
        constexpr float kChipGap = 9.0f;

        constexpr float kPathFieldX = 708.0f;
        constexpr float kPathFieldY = 508.0f;
        constexpr float kPathFieldWidth = 320.0f;
        constexpr float kPathFieldHeight = 46.0f;

        constexpr float kBrowseX = 1040.0f;
        constexpr float kBrowseY = 508.0f;
        constexpr float kBrowseWidth = 76.0f;
        constexpr float kBrowseHeight = 46.0f;

        constexpr float kLaunchX = 868.0f;
        constexpr float kLaunchY = 624.0f;
        constexpr float kLaunchWidth = 272.0f;
        constexpr float kLaunchHeight = 64.0f;

        constexpr float kInjectX = 622.0f;
        constexpr float kInjectY = 634.0f;
        constexpr float kInjectWidth = 234.0f;
        constexpr float kInjectHeight = 46.0f;

        constexpr float kStatusX = 56.0f;
        constexpr float kStatusY = 628.0f;
        constexpr float kStatusWidth = 540.0f;
        constexpr float kStatusHeight = 28.0f;

        constexpr float kSunX = 520.0f;
        constexpr float kSunY = 342.0f;
        constexpr float kHorizonY = 462.0f;

        constexpr float kToggleLeft = 708.0f;
        constexpr float kVsyncRowTop = 326.0f;
        constexpr float kVsyncRowBottom = 394.0f;
        constexpr float kFogRowTop = 398.0f;
        constexpr float kFogRowBottom = 466.0f;
    }

    enum class StatusKind
    {
        Idle,
        Busy,
        Success,
        Error,
    };

    enum class HitTarget
    {
        None,
        Minimize,
        Close,
        Preset60,
        Preset120,
        Preset144,
        Preset240,
        Preset300,
        Vsync,
        Fog,
        Browse,
        Launch,
        Inject,
    };

    constexpr int kPresetValues[] = {60, 120, 144, 240, 300};
    constexpr HitTarget kPresetTargets[] = {
        HitTarget::Preset60, HitTarget::Preset120, HitTarget::Preset144,
        HitTarget::Preset240, HitTarget::Preset300};

    enum class Ink : size_t
    {
        Text,
        Soft,
        Muted,
        Faint,
        Accent,
        Blue,
        Gold,
        Green,
        Red,
        Amber,
        OnAccent,
        OnAccentSoft,
        OnAccentMuted,
        WindowBtnHover,
        CloseHover,
        Card,
        CardBorder,
        Divider,
        Field,
        Chip,
        ChipHover,
        ChipSelected,
        ChipBorder,
        ChipBorderActive,
        ButtonSecondary,
        ButtonSecondaryHover,
        ButtonSecondaryBorder,
        StatusBg,
        StatusBorder,
        ToggleOff,
        ToggleKnobOff,
        SoftBorder,
        SoftFill,
        AccentWash,
        AccentWashBorder,
        Disabled,
        DisabledText,
        GoldWash,
        GoldWashBorder,
        Shadow,
        Count,
    };

    struct InkSpec
    {
        UINT32 rgb;
        float alpha;
    };

    constexpr InkSpec kInkSpecs[] = {
        {0xFFF8EC, 1.00f},  // Text — warm ivory
        {0xD8E7EC, 1.00f},  // Soft
        {0x9AB3C1, 1.00f},  // Muted
        {0x7892A1, 1.00f},  // Faint
        {0x7FE7D9, 1.00f},  // Accent
        {0x82C7FF, 1.00f},  // Blue
        {0xF8D48C, 1.00f},  // Gold
        {0x86E8B9, 1.00f},  // Green
        {0xFF7B86, 1.00f},  // Red
        {0xFFD166, 1.00f},  // Amber
        {0x152333, 1.00f},  // OnAccent
        {0x152333, 0.14f},  // OnAccentSoft
        {0x152333, 0.66f},  // OnAccentMuted
        {0xFFFFFF, 0.10f},  // WindowBtnHover
        {0xE34B5C, 1.00f},  // CloseHover
        {0x0B1F2E, 1.00f},  // Card
        {0xFFFFFF, 0.16f},  // CardBorder
        {0xF4EBD7, 0.13f},  // Divider
        {0x081B2A, 1.00f},  // Field
        {0xFFFFFF, 0.065f}, // Chip
        {0xFFFFFF, 0.12f},  // ChipHover
        {0xFFFFFF, 0.06f},  // ChipSelected
        {0xFFFFFF, 0.15f},  // ChipBorder
        {0xF8D48C, 0.84f},  // ChipBorderActive
        {0xFFFFFF, 0.075f}, // ButtonSecondary
        {0xFFFFFF, 0.14f},  // ButtonSecondaryHover
        {0xFFFFFF, 0.20f},  // ButtonSecondaryBorder
        {0x06111E, 0.58f},  // StatusBg
        {0xFFFFFF, 0.08f},  // StatusBorder
        {0xFFFFFF, 0.18f},  // ToggleOff
        {0xF2E8D8, 1.00f},  // ToggleKnobOff
        {0xFFFFFF, 0.17f},  // SoftBorder
        {0xFFFFFF, 0.07f},  // SoftFill
        {0x7FE7D9, 0.15f},  // AccentWash
        {0x7FE7D9, 0.40f},  // AccentWashBorder
        {0x26374A, 1.00f},  // Disabled
        {0x8398A8, 1.00f},  // DisabledText
        {0xF8D48C, 0.15f},  // GoldWash
        {0xF8D48C, 0.34f},  // GoldWashBorder
        {0x000000, 0.45f},  // Shadow
    };

    enum class Face : size_t
    {
        Brand,
        Version,
        Eyebrow,
        HeroTitle,
        Subtitle,
        Section,
        Label,
        Small,
        SmallRight,
        Tiny,
        TinyRight,
        Button,
        ButtonSmall,
        Keycap,
        Chip,
        Tag,
        TagLeft,
        TagSemi,
        GaugeNumber,
        GaugeLabel,
        GaugeScale,
        Status,
        Risk,
        Count,
    };

    struct FontSpec
    {
        const wchar_t* family;
        float size;
        DWRITE_FONT_WEIGHT weight;
        DWRITE_TEXT_ALIGNMENT align;
        DWRITE_PARAGRAPH_ALIGNMENT paragraph;
    };

    constexpr FontSpec kFontSpecs[] = {
        {L"Microsoft YaHei UI", 16.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER},
        {L"Segoe UI", 10.2f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER},
        {L"Segoe UI", 10.2f, DWRITE_FONT_WEIGHT_BOLD, DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER},
        {L"Microsoft YaHei UI", 45.0f, DWRITE_FONT_WEIGHT_BOLD, DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_NEAR},
        {L"Microsoft YaHei UI", 13.2f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER},
        {L"Microsoft YaHei UI", 16.5f, DWRITE_FONT_WEIGHT_BOLD, DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER},
        {L"Microsoft YaHei UI", 13.6f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER},
        {L"Microsoft YaHei UI", 10.6f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER},
        {L"Microsoft YaHei UI", 10.6f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_TRAILING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER},
        {L"Microsoft YaHei UI", 9.6f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_NEAR},
        {L"Microsoft YaHei UI", 9.6f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_TRAILING, DWRITE_PARAGRAPH_ALIGNMENT_NEAR},
        {L"Microsoft YaHei UI", 16.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER},
        {L"Microsoft YaHei UI", 12.6f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER},
        {L"Segoe UI", 9.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER},
        {L"Microsoft YaHei UI", 12.4f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER},
        {L"Microsoft YaHei UI", 9.8f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER},
        {L"Microsoft YaHei UI", 10.6f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER},
        {L"Microsoft YaHei UI", 9.9f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER},
        {L"Bahnschrift", 48.0f, DWRITE_FONT_WEIGHT_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_NEAR},
        {L"Microsoft YaHei UI", 9.2f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER},
        {L"Segoe UI", 8.2f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_NEAR},
        {L"Microsoft YaHei UI", 11.8f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER},
        {L"Microsoft YaHei UI", 9.4f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_NEAR},
    };

    static_assert(_countof(kInkSpecs) == static_cast<size_t>(Ink::Count));
    static_assert(_countof(kFontSpecs) == static_cast<size_t>(Face::Count));

    // Curated, deterministic star positions. They give the hero card a quiet
    // night-sky atmosphere without competing with the copy or the gauge.
    struct HeroStar
    {
        float x;
        float y;
        float radius;
        float alpha;
        float phase;
        bool warm;
        bool sparkle;
    };

    constexpr HeroStar kHeroStars[] = {
        {56.0f, 75.0f, 0.90f, 0.42f, 0.3f, false, false},
        {152.0f, 263.0f, 0.70f, 0.26f, 1.8f, false, false},
        {242.0f, 77.0f, 0.80f, 0.32f, 2.1f, false, false},
        {284.0f, 253.0f, 0.70f, 0.28f, 3.2f, true, false},
        {356.0f, 72.0f, 1.00f, 0.40f, 4.0f, false, true},
        {408.0f, 248.0f, 0.65f, 0.24f, 5.1f, false, false},
        {510.0f, 78.0f, 0.75f, 0.30f, 1.4f, false, false},
        {548.0f, 231.0f, 0.80f, 0.30f, 2.9f, false, false},
        {590.0f, 115.0f, 1.05f, 0.38f, 0.9f, true, true},
        {607.0f, 205.0f, 0.70f, 0.30f, 1.1f, false, false},
        {631.0f, 110.0f, 0.90f, 0.36f, 2.7f, false, false},
        {646.0f, 94.0f, 1.10f, 0.46f, 5.0f, false, false},
        {676.0f, 122.0f, 0.95f, 0.36f, 1.3f, true, false},
        {682.0f, 239.0f, 0.95f, 0.36f, 3.9f, false, false},
        {704.0f, 259.0f, 0.60f, 0.25f, 2.4f, false, false},
        {802.0f, 86.0f, 1.20f, 0.46f, 0.6f, false, false},
        {827.0f, 258.0f, 0.80f, 0.32f, 4.8f, false, false},
        {846.0f, 241.0f, 0.70f, 0.28f, 2.0f, true, false},
        {855.0f, 132.0f, 1.00f, 0.40f, 3.4f, false, false},
        {866.0f, 83.0f, 1.35f, 0.58f, 1.7f, true, true},
        {872.0f, 208.0f, 1.05f, 0.38f, 0.2f, false, false},
        {878.0f, 158.0f, 0.65f, 0.26f, 5.4f, false, false},
    };

    struct BackgroundStar
    {
        float x;
        float y;
        float radius;
        float alpha;
        float phase;
    };

    constexpr BackgroundStar kBackgroundStars[] = {
        {342.0f, 19.0f, 0.75f, 0.24f, 0.2f}, {398.0f, 39.0f, 0.55f, 0.18f, 1.7f},
        {472.0f, 15.0f, 0.65f, 0.20f, 3.1f}, {548.0f, 31.0f, 0.80f, 0.24f, 4.4f},
        {618.0f, 18.0f, 0.55f, 0.17f, 2.2f}, {707.0f, 36.0f, 0.70f, 0.21f, 5.2f},
        {766.0f, 19.0f, 0.55f, 0.17f, 0.8f}, {16.0f, 142.0f, 0.65f, 0.20f, 1.3f},
        {903.0f, 176.0f, 0.70f, 0.19f, 2.9f}, {13.0f, 342.0f, 0.55f, 0.16f, 4.1f},
        {908.0f, 367.0f, 0.60f, 0.17f, 0.5f}, {17.0f, 526.0f, 0.65f, 0.16f, 3.5f},
        {904.0f, 548.0f, 0.55f, 0.15f, 1.9f}, {113.0f, 286.0f, 0.55f, 0.12f, 2.7f},
        {508.0f, 286.0f, 0.60f, 0.13f, 5.5f}, {812.0f, 286.0f, 0.55f, 0.12f, 0.9f},
        {74.0f, 757.0f, 0.55f, 0.14f, 2.2f}, {266.0f, 765.0f, 0.50f, 0.13f, 0.7f},
        {423.0f, 768.0f, 0.55f, 0.14f, 3.8f}, {696.0f, 763.0f, 0.50f, 0.12f, 1.6f},
        {901.0f, 667.0f, 0.60f, 0.15f, 4.6f}, {18.0f, 704.0f, 0.55f, 0.15f, 2.4f},
    };

    struct AppState
    {
        HINSTANCE instance = nullptr;
        HWND window = nullptr;
        HWND fpsEdit = nullptr;
        HWND pathEdit = nullptr;
        WNDPROC fpsEditOldProc = nullptr;
        WNDPROC pathEditOldProc = nullptr;
        UINT dpi = 96;

        HFONT fpsFont = nullptr;
        HFONT pathFont = nullptr;
        HBRUSH editBackBrush = nullptr;

        ID2D1Factory* d2dFactory = nullptr;
        ID2D1HwndRenderTarget* renderTarget = nullptr;
        IDWriteFactory* writeFactory = nullptr;
        IWICImagingFactory* wicFactory = nullptr;
        ID2D1StrokeStyle* roundStroke = nullptr;
        ID2D1SolidColorBrush* brushes[static_cast<size_t>(Ink::Count)] = {};
        IDWriteTextFormat* formats[static_cast<size_t>(Face::Count)] = {};
        ID2D1Bitmap* backdropBitmap = nullptr;
        ID2D1Bitmap* iconBitmap = nullptr;
        bool brushesReady = false;

        std::wstring exeDirectory;
        std::wstring dataDirectory;
        std::wstring runtimeIniPath;
        std::wstring runtimeLogPath;

        bool disableVsync = true;
        bool disableFog = true;
        int targetFps = frameunlock::kDefaultTargetFps;
        float displayedFps = static_cast<float>(frameunlock::kDefaultTargetFps);
        float toggleT = 1.0f;
        float fogToggleT = 1.0f;

        bool busy = false;
        StatusKind statusKind = StatusKind::Idle;
        std::wstring statusText = L"就绪 · 选择游戏程序后即可启动";

        HitTarget hovered = HitTarget::None;
        HitTarget pressed = HitTarget::None;
        bool mouseTracking = false;
        bool animating = false;
        bool useClassicRegion = false;

        bool pointerActive = false;
        float pointerX = 0.0f;
        float pointerY = 0.0f;
        float launchHoverT = 0.0f;
        ULONGLONG ambientStartMs = 0;
    };

    AppState g_app;

    float Scale() { return static_cast<float>(g_app.dpi) / 96.0f; }
    int Px(float dip) { return static_cast<int>(std::lround(dip * Scale())); }

    D2D1_RECT_F RectF(float left, float top, float right, float bottom)
    {
        return D2D1::RectF(left, top, right, bottom);
    }

    D2D1_ROUNDED_RECT RoundRect(const D2D1_RECT_F& rect, float radius)
    {
        return D2D1::RoundedRect(rect, radius, radius);
    }

    ID2D1SolidColorBrush* Brush(Ink ink)
    {
        return g_app.brushes[static_cast<size_t>(ink)];
    }

    D2D1_COLOR_F MixRgb(UINT32 from, UINT32 to, float amount)
    {
        const float t = std::clamp(amount, 0.0f, 1.0f);
        auto channel = [t](UINT32 a, UINT32 b, int shift) {
            const float x = static_cast<float>((a >> shift) & 0xFFu);
            const float y = static_cast<float>((b >> shift) & 0xFFu);
            return (x + (y - x) * t) / 255.0f;
        };
        return D2D1::ColorF(channel(from, to, 16), channel(from, to, 8),
                            channel(from, to, 0), 1.0f);
    }

    void RequestRepaint()
    {
        if (g_app.window != nullptr)
            InvalidateRect(g_app.window, nullptr, FALSE);
    }

    // ---------- Paths and small value helpers ----------

    std::wstring GetModuleDirectory()
    {
        wchar_t path[32768] = {};
        const DWORD length = GetModuleFileNameW(nullptr, path, _countof(path));
        if (length == 0 || length >= _countof(path))
            return L".";
        std::wstring text(path, length);
        const size_t slash = text.find_last_of(L"\\/");
        return slash == std::wstring::npos ? L"." : text.substr(0, slash);
    }

    std::wstring TemplateIniPath() { return g_app.exeDirectory + L"\\FrameUnlock.ini"; }
    std::wstring CoreDllPath() { return g_app.exeDirectory + L"\\FrameUnlockCore.dll"; }

    void InitializeRuntimePaths()
    {
        std::wstring directory;
        if (!frameunlock::GetOrCreateRuntimeDataDirectory(directory))
            directory = g_app.exeDirectory;  // Same defensive fallback as the core DLL.

        std::wstring iniPath;
        std::wstring logPath;
        if (!frameunlock::BuildRuntimeFilePath(directory, frameunlock::kRuntimeIniName, iniPath) ||
            !frameunlock::BuildRuntimeFilePath(directory, frameunlock::kRuntimeLogName, logPath))
        {
            directory = g_app.exeDirectory;
            iniPath = TemplateIniPath();
            logPath = directory + L"\\FrameUnlock.log";
        }
        g_app.dataDirectory = directory;
        g_app.runtimeIniPath = iniPath;
        g_app.runtimeLogPath = logPath;
    }

    std::wstring Trim(const std::wstring& input)
    {
        size_t first = 0;
        while (first < input.size() && std::iswspace(input[first]))
            ++first;
        size_t last = input.size();
        while (last > first && std::iswspace(input[last - 1]))
            --last;
        std::wstring result = input.substr(first, last - first);
        if (result.size() >= 2 && result.front() == L'"' && result.back() == L'"')
            result = Trim(result.substr(1, result.size() - 2));
        return result;
    }

    std::wstring GetText(HWND control)
    {
        if (control == nullptr)
            return {};
        const int length = GetWindowTextLengthW(control);
        if (length <= 0)
            return {};
        std::wstring text(static_cast<size_t>(length) + 1, L'\0');
        const int copied = GetWindowTextW(control, text.data(), length + 1);
        text.resize(copied > 0 ? static_cast<size_t>(copied) : 0);
        return text;
    }

    bool ParseFps(const std::wstring& raw, int& fps)
    {
        const std::wstring text = Trim(raw);
        if (text.empty() || text.size() > 10)
            return false;
        wchar_t* end = nullptr;
        errno = 0;
        const long value = std::wcstol(text.c_str(), &end, 10);
        if (errno != 0 || end == text.c_str() || end == nullptr || *end != L'\0')
            return false;
        if (!frameunlock::IsValidTargetFps(static_cast<int>(value)))
            return false;
        fps = static_cast<int>(value);
        return true;
    }

    std::wstring DirectoryOf(const std::wstring& filePath)
    {
        const size_t slash = filePath.find_last_of(L"\\/");
        return slash == std::wstring::npos ? L"." : filePath.substr(0, slash);
    }

    bool FileExists(const std::wstring& path)
    {
        const DWORD attributes = GetFileAttributesW(path.c_str());
        return attributes != INVALID_FILE_ATTRIBUTES &&
               (attributes & FILE_ATTRIBUTE_DIRECTORY) == 0;
    }

    // ---------- Message boxes and state updates ----------

    void ShowError(const std::wstring& text)
    {
        MessageBoxW(g_app.window, text.c_str(), kAppTitle, MB_OK | MB_ICONERROR);
    }

    struct WaitCursor
    {
        HCURSOR previous;
        WaitCursor() : previous(SetCursor(LoadCursorW(nullptr, IDC_WAIT))) {}
        ~WaitCursor() { SetCursor(previous); }
    };

    void StartAnimationTimer()
    {
        if (g_app.window == nullptr || g_app.animating)
            return;
        if (SetTimer(g_app.window, kAnimationTimer, kAnimationIntervalMs, nullptr) != 0)
            g_app.animating = true;
    }

    void SetStatus(const std::wstring& text, StatusKind kind)
    {
        g_app.statusText = text;
        g_app.statusKind = kind;
        RequestRepaint();
    }

    void RefreshIdleStatus()
    {
        const std::wstring path = Trim(GetText(g_app.pathEdit));
        wchar_t prefix[192] = {};
        swprintf_s(prefix, _countof(prefix), L"就绪 · 目标 %d FPS · %s · %s · ",
                   g_app.targetFps,
                   g_app.disableVsync ? L"垂直同步已关闭" : L"垂直同步保持开启",
                   g_app.disableFog ? L"雾气已禁用" : L"雾气保持原样");
        g_app.statusKind = StatusKind::Idle;
        if (!path.empty() && FileExists(path))
            g_app.statusText = std::wstring(prefix) + L"已定位到游戏程序，点击下方按钮开始";
        else if (path.empty())
            g_app.statusText = std::wstring(prefix) + L"选择游戏程序后即可启动";
        else
            g_app.statusText = std::wstring(prefix) + L"请确认游戏程序路径";
        RequestRepaint();
    }

    void SetControlsEnabled(bool enabled)
    {
        g_app.busy = !enabled;
        if (g_app.busy)
        {
            g_app.hovered = HitTarget::None;
            g_app.pressed = HitTarget::None;
        }
        if (g_app.busy)
            StartAnimationTimer();
        RequestRepaint();
    }

    void SyncTargetFromEdit()
    {
        int fps = 0;
        if (ParseFps(GetText(g_app.fpsEdit), fps))
        {
            g_app.targetFps = fps;
            StartAnimationTimer();
            if (!g_app.busy)
                RefreshIdleStatus();
        }
    }

    void SetFpsValue(int value)
    {
        value = frameunlock::ClampTargetFps(value);
        g_app.targetFps = value;
        const std::wstring text = std::to_wstring(value);
        SetWindowTextW(g_app.fpsEdit, text.c_str());
        StartAnimationTimer();
        if (!g_app.busy)
            RefreshIdleStatus();
        else
            RequestRepaint();
    }

    void StepFps(int delta)
    {
        int current = g_app.targetFps;
        ParseFps(GetText(g_app.fpsEdit), current);
        int step = delta;
        if ((GetKeyState(VK_CONTROL) & 0x8000) != 0 || (GetKeyState(VK_SHIFT) & 0x8000) != 0)
            step *= 10;
        SetFpsValue(current + step);
    }

    // ---------- Theme, brushes, and text ----------

    bool CreateTextFormats()
    {
        for (size_t i = 0; i < static_cast<size_t>(Face::Count); ++i)
        {
            const FontSpec& spec = kFontSpecs[i];
            IDWriteTextFormat* format = nullptr;
            const HRESULT hr = g_app.writeFactory->CreateTextFormat(
                spec.family, nullptr, spec.weight, DWRITE_FONT_STYLE_NORMAL,
                DWRITE_FONT_STRETCH_NORMAL, spec.size, L"zh-CN", &format);
            if (FAILED(hr) || format == nullptr)
                return false;
            format->SetTextAlignment(spec.align);
            format->SetParagraphAlignment(spec.paragraph);
            format->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
            g_app.formats[i] = format;
        }
        return true;
    }

    bool InitializeGraphics()
    {
        HRESULT hr = D2D1CreateFactory(
            D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory), nullptr,
            reinterpret_cast<void**>(&g_app.d2dFactory));
        if (FAILED(hr) || g_app.d2dFactory == nullptr)
            return false;

        hr = DWriteCreateFactory(
            DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
            reinterpret_cast<IUnknown**>(&g_app.writeFactory));
        if (FAILED(hr) || g_app.writeFactory == nullptr)
            return false;

        hr = CoCreateInstance(
            CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
            __uuidof(IWICImagingFactory), reinterpret_cast<void**>(&g_app.wicFactory));
        if (FAILED(hr) || g_app.wicFactory == nullptr)
            return false;

        if (!CreateTextFormats())
            return false;

        D2D1_STROKE_STYLE_PROPERTIES stroke = {};
        stroke.startCap = D2D1_CAP_STYLE_ROUND;
        stroke.endCap = D2D1_CAP_STYLE_ROUND;
        stroke.lineJoin = D2D1_LINE_JOIN_ROUND;
        if (FAILED(g_app.d2dFactory->CreateStrokeStyle(stroke, nullptr, 0, &g_app.roundStroke)))
            return false;

        g_app.editBackBrush = CreateSolidBrush(RGB(0x08, 0x1B, 0x2A));
        return g_app.editBackBrush != nullptr;
    }

    void ReleaseBrushes()
    {
        for (auto*& brush : g_app.brushes)
        {
            if (brush != nullptr)
            {
                brush->Release();
                brush = nullptr;
            }
        }
        g_app.brushesReady = false;
    }

    void DiscardDeviceResources()
    {
        if (g_app.backdropBitmap != nullptr)
        {
            g_app.backdropBitmap->Release();
            g_app.backdropBitmap = nullptr;
        }
        if (g_app.iconBitmap != nullptr)
        {
            g_app.iconBitmap->Release();
            g_app.iconBitmap = nullptr;
        }
        ReleaseBrushes();
        if (g_app.renderTarget != nullptr)
        {
            g_app.renderTarget->Release();
            g_app.renderTarget = nullptr;
        }
    }

    HRESULT CreateBrushes()
    {
        for (size_t i = 0; i < static_cast<size_t>(Ink::Count); ++i)
        {
            const InkSpec& spec = kInkSpecs[i];
            const HRESULT hr = g_app.renderTarget->CreateSolidColorBrush(
                D2D1::ColorF(spec.rgb, spec.alpha), &g_app.brushes[i]);
            if (FAILED(hr))
                return hr;
        }
        g_app.brushesReady = true;
        return S_OK;
    }

    void ShutdownGraphics()
    {
        DiscardDeviceResources();
        for (auto*& format : g_app.formats)
        {
            if (format != nullptr)
            {
                format->Release();
                format = nullptr;
            }
        }
        if (g_app.roundStroke != nullptr)
        {
            g_app.roundStroke->Release();
            g_app.roundStroke = nullptr;
        }
        if (g_app.wicFactory != nullptr)
        {
            g_app.wicFactory->Release();
            g_app.wicFactory = nullptr;
        }
        if (g_app.d2dFactory != nullptr)
        {
            g_app.d2dFactory->Release();
            g_app.d2dFactory = nullptr;
        }
        if (g_app.writeFactory != nullptr)
        {
            g_app.writeFactory->Release();
            g_app.writeFactory = nullptr;
        }
        if (g_app.editBackBrush != nullptr)
        {
            DeleteObject(g_app.editBackBrush);
            g_app.editBackBrush = nullptr;
        }
    }

    // Decode embedded PNG artwork with WIC. Both the full-bleed Ganyu
    // illustration and the title-bar portrait stay inside the executable, so
    // the launcher remains a self-contained, offline program.
    HRESULT CreateEmbeddedBitmap(UINT resourceId, ID2D1Bitmap** bitmap)
    {
        if (bitmap == nullptr)
            return E_POINTER;
        if (*bitmap != nullptr)
            return S_OK;
        if (g_app.wicFactory == nullptr || g_app.renderTarget == nullptr)
            return E_UNEXPECTED;

        HRSRC resource = FindResourceW(g_app.instance, MAKEINTRESOURCEW(resourceId), RT_RCDATA);
        if (resource == nullptr)
            return HRESULT_FROM_WIN32(GetLastError());
        const DWORD size = SizeofResource(g_app.instance, resource);
        HGLOBAL loaded = LoadResource(g_app.instance, resource);
        const void* bytes = loaded != nullptr ? LockResource(loaded) : nullptr;
        if (size == 0 || bytes == nullptr)
            return E_FAIL;

        IWICStream* stream = nullptr;
        IWICBitmapDecoder* decoder = nullptr;
        IWICBitmapFrameDecode* frame = nullptr;
        IWICFormatConverter* converter = nullptr;
        HRESULT hr = g_app.wicFactory->CreateStream(&stream);
        if (SUCCEEDED(hr))
            hr = stream->InitializeFromMemory(const_cast<BYTE*>(static_cast<const BYTE*>(bytes)), size);
        if (SUCCEEDED(hr))
            hr = g_app.wicFactory->CreateDecoderFromStream(
                stream, nullptr, WICDecodeMetadataCacheOnDemand, &decoder);
        if (SUCCEEDED(hr))
            hr = decoder->GetFrame(0, &frame);
        if (SUCCEEDED(hr))
            hr = g_app.wicFactory->CreateFormatConverter(&converter);
        if (SUCCEEDED(hr))
            hr = converter->Initialize(frame, GUID_WICPixelFormat32bppPBGRA,
                                       WICBitmapDitherTypeNone, nullptr, 0.0f,
                                       WICBitmapPaletteTypeCustom);
        if (SUCCEEDED(hr))
            hr = g_app.renderTarget->CreateBitmapFromWicBitmap(converter, nullptr, bitmap);

        if (converter != nullptr)
            converter->Release();
        if (frame != nullptr)
            frame->Release();
        if (decoder != nullptr)
            decoder->Release();
        if (stream != nullptr)
            stream->Release();
        if (FAILED(hr) || *bitmap == nullptr)
        {
            if (*bitmap != nullptr)
            {
                (*bitmap)->Release();
                *bitmap = nullptr;
            }
            return FAILED(hr) ? hr : E_FAIL;
        }
        return S_OK;
    }

    void CreateArtworkBitmaps()
    {
        CreateEmbeddedBitmap(IDR_BACKDROP_IMAGE, &g_app.backdropBitmap);
        CreateEmbeddedBitmap(IDR_ICON_IMAGE, &g_app.iconBitmap);
    }

    bool EnsureRenderTarget()
    {
        if (g_app.renderTarget != nullptr && g_app.brushesReady)
            return true;
        if (g_app.d2dFactory == nullptr || g_app.window == nullptr)
            return false;

        RECT client = {};
        GetClientRect(g_app.window, &client);
        const UINT width = static_cast<UINT>(std::max<LONG>(0, client.right - client.left));
        const UINT height = static_cast<UINT>(std::max<LONG>(0, client.bottom - client.top));
        if (width == 0 || height == 0)
            return false;

        D2D1_RENDER_TARGET_PROPERTIES properties = D2D1::RenderTargetProperties();
        properties.dpiX = static_cast<float>(g_app.dpi);
        properties.dpiY = static_cast<float>(g_app.dpi);
        const D2D1_HWND_RENDER_TARGET_PROPERTIES windowProperties =
            D2D1::HwndRenderTargetProperties(g_app.window, D2D1::SizeU(width, height),
                                             D2D1_PRESENT_OPTIONS_NONE);
        HRESULT hr = g_app.d2dFactory->CreateHwndRenderTarget(
            properties, windowProperties, &g_app.renderTarget);
        if (FAILED(hr) || g_app.renderTarget == nullptr)
        {
            g_app.renderTarget = nullptr;
            return false;
        }
        g_app.renderTarget->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_CLEARTYPE);
        g_app.renderTarget->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
        hr = CreateBrushes();
        if (FAILED(hr))
        {
            DiscardDeviceResources();
            return false;
        }
        // If decoding ever fails, the renderer falls back to its procedural
        // backdrop instead of leaving an empty window.
        CreateArtworkBitmaps();
        return true;
    }

    ID2D1LinearGradientBrush* LinearBrush(
        D2D1_POINT_2F start, D2D1_POINT_2F end,
        std::initializer_list<D2D1_GRADIENT_STOP> stops)
    {
        ID2D1GradientStopCollection* collection = nullptr;
        HRESULT hr = g_app.renderTarget->CreateGradientStopCollection(
            stops.begin(), static_cast<UINT32>(stops.size()), D2D1_GAMMA_2_2,
            D2D1_EXTEND_MODE_CLAMP, &collection);
        if (FAILED(hr) || collection == nullptr)
            return nullptr;
        ID2D1LinearGradientBrush* brush = nullptr;
        hr = g_app.renderTarget->CreateLinearGradientBrush(
            D2D1::LinearGradientBrushProperties(start, end), collection, &brush);
        collection->Release();
        return SUCCEEDED(hr) ? brush : nullptr;
    }

    ID2D1RadialGradientBrush* RadialBrush(
        D2D1_POINT_2F center, D2D1_POINT_2F originOffset, float radiusX, float radiusY,
        std::initializer_list<D2D1_GRADIENT_STOP> stops)
    {
        ID2D1GradientStopCollection* collection = nullptr;
        HRESULT hr = g_app.renderTarget->CreateGradientStopCollection(
            stops.begin(), static_cast<UINT32>(stops.size()), D2D1_GAMMA_2_2,
            D2D1_EXTEND_MODE_CLAMP, &collection);
        if (FAILED(hr) || collection == nullptr)
            return nullptr;
        ID2D1RadialGradientBrush* brush = nullptr;
        hr = g_app.renderTarget->CreateRadialGradientBrush(
            D2D1::RadialGradientBrushProperties(center, originOffset, radiusX, radiusY),
            collection, &brush);
        collection->Release();
        return SUCCEEDED(hr) ? brush : nullptr;
    }

    void FillRounded(const D2D1_RECT_F& rect, float radius, ID2D1Brush* brush)
    {
        if (brush != nullptr)
            g_app.renderTarget->FillRoundedRectangle(RoundRect(rect, radius), brush);
    }

    void StrokeRounded(const D2D1_RECT_F& rect, float radius, ID2D1Brush* brush,
                       float width = 1.0f)
    {
        if (brush != nullptr)
            g_app.renderTarget->DrawRoundedRectangle(RoundRect(rect, radius), brush, width);
    }

    void DrawFace(const wchar_t* text, Face face, const D2D1_RECT_F& rect, ID2D1Brush* brush)
    {
        if (brush == nullptr || text == nullptr || *text == L'\0')
            return;
        g_app.renderTarget->DrawText(
            text, static_cast<UINT32>(wcslen(text)), g_app.formats[static_cast<size_t>(face)],
            rect, brush, D2D1_DRAW_TEXT_OPTIONS_CLIP);
    }

    void FillPolygon(const D2D1_POINT_2F* points, UINT32 count, ID2D1Brush* brush)
    {
        if (brush == nullptr || count < 3)
            return;
        ID2D1PathGeometry* geometry = nullptr;
        if (FAILED(g_app.d2dFactory->CreatePathGeometry(&geometry)) || geometry == nullptr)
            return;
        ID2D1GeometrySink* sink = nullptr;
        if (SUCCEEDED(geometry->Open(&sink)) && sink != nullptr)
        {
            sink->BeginFigure(points[0], D2D1_FIGURE_BEGIN_FILLED);
            sink->AddLines(points + 1, count - 1);
            sink->EndFigure(D2D1_FIGURE_END_CLOSED);
            sink->Close();
            sink->Release();
            g_app.renderTarget->FillGeometry(geometry, brush, nullptr);
        }
        geometry->Release();
    }

    void StrokeArc(float centerX, float centerY, float radius, float startDegrees,
                   float sweepDegrees, ID2D1Brush* brush, float width)
    {
        if (brush == nullptr || sweepDegrees <= 0.01f)
            return;
        constexpr float kPi = 3.14159265358979323846f;
        const float start = startDegrees * kPi / 180.0f;
        const float end = (startDegrees + sweepDegrees) * kPi / 180.0f;
        const D2D1_POINT_2F startPoint =
            D2D1::Point2F(centerX + radius * std::cos(start), centerY + radius * std::sin(start));
        const D2D1_POINT_2F endPoint =
            D2D1::Point2F(centerX + radius * std::cos(end), centerY + radius * std::sin(end));

        ID2D1PathGeometry* geometry = nullptr;
        if (FAILED(g_app.d2dFactory->CreatePathGeometry(&geometry)) || geometry == nullptr)
            return;
        ID2D1GeometrySink* sink = nullptr;
        if (SUCCEEDED(geometry->Open(&sink)) && sink != nullptr)
        {
            sink->BeginFigure(startPoint, D2D1_FIGURE_BEGIN_HOLLOW);
            D2D1_ARC_SEGMENT arc = {};
            arc.point = endPoint;
            arc.size = D2D1::SizeF(radius, radius);
            arc.rotationAngle = 0.0f;
            arc.sweepDirection = D2D1_SWEEP_DIRECTION_CLOCKWISE;
            arc.arcSize = sweepDegrees > 180.0f ? D2D1_ARC_SIZE_LARGE : D2D1_ARC_SIZE_SMALL;
            sink->AddArc(arc);
            sink->EndFigure(D2D1_FIGURE_END_OPEN);
            sink->Close();
            sink->Release();
            g_app.renderTarget->DrawGeometry(geometry, brush, width, g_app.roundStroke);
        }
        geometry->Release();
    }

    float AmbientTwinkle(float phase)
    {
        if (g_app.ambientStartMs == 0)
            return 1.0f;
        const ULONGLONG now = GetTickCount64();
        const ULONGLONG elapsed = now > g_app.ambientStartMs ? now - g_app.ambientStartMs : 0;
        const float settle = std::clamp(1.0f - static_cast<float>(elapsed) / 2200.0f,
                                        0.0f, 1.0f);
        if (settle <= 0.0f)
            return 1.0f;
        const float seconds = static_cast<float>(now % 1000000ULL) / 1000.0f;
        return 1.0f + 0.32f * settle * std::sin(seconds * 2.4f + phase);
    }

    void FillTintedEllipse(float centerX, float centerY, float radiusX, float radiusY,
                           Ink ink, float opacity)
    {
        ID2D1SolidColorBrush* brush = Brush(ink);
        if (brush == nullptr)
            return;
        brush->SetOpacity(std::clamp(opacity, 0.0f, 1.0f));
        g_app.renderTarget->FillEllipse(
            D2D1::Ellipse(D2D1::Point2F(centerX, centerY), radiusX, radiusY), brush);
        brush->SetOpacity(1.0f);
    }

    void StrokeTintedLine(float x1, float y1, float x2, float y2, Ink ink,
                          float opacity, float width = 1.0f)
    {
        ID2D1SolidColorBrush* brush = Brush(ink);
        if (brush == nullptr)
            return;
        brush->SetOpacity(std::clamp(opacity, 0.0f, 1.0f));
        g_app.renderTarget->DrawLine(D2D1::Point2F(x1, y1), D2D1::Point2F(x2, y2),
                                     brush, width, g_app.roundStroke);
        brush->SetOpacity(1.0f);
    }

    void DrawEdgeHighlight(float left, float right, float y, UINT32 rgb, float alpha)
    {
        ID2D1LinearGradientBrush* brush = LinearBrush(
            D2D1::Point2F(left, y), D2D1::Point2F(right, y),
            {{0.0f, D2D1::ColorF(rgb, 0.0f)},
             {0.18f, D2D1::ColorF(rgb, alpha * 0.55f)},
             {0.5f, D2D1::ColorF(rgb, alpha)},
             {0.82f, D2D1::ColorF(rgb, alpha * 0.55f)},
             {1.0f, D2D1::ColorF(rgb, 0.0f)}});
        if (brush == nullptr)
            return;
        g_app.renderTarget->DrawLine(
            D2D1::Point2F(left, y), D2D1::Point2F(right, y), brush, 1.0f);
        brush->Release();
    }

    // ---------- Vector artwork drawn in the client area ----------

    void DrawBolt(float left, float top, float size, ID2D1Brush* brush)
    {
        static constexpr float kBolt[] = {
            622.0f, 118.0f, 248.0f, 574.0f, 468.0f, 574.0f,
            370.0f, 910.0f, 780.0f, 398.0f, 552.0f, 398.0f};
        D2D1_POINT_2F points[6] = {};
        for (size_t i = 0; i < 6; ++i)
        {
            points[i] = D2D1::Point2F(left + kBolt[i * 2] / 1024.0f * size,
                                      top + kBolt[i * 2 + 1] / 1024.0f * size);
        }
        FillPolygon(points, 6, brush);
    }

    void DrawLogo(float left, float top, float size)
    {
        const D2D1_RECT_F rect = RectF(left, top, left + size, top + size);
        if (g_app.iconBitmap != nullptr)
        {
            g_app.renderTarget->DrawBitmap(g_app.iconBitmap, rect, 1.0f,
                                           D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
            return;
        }
        ID2D1LinearGradientBrush* fill = LinearBrush(
            D2D1::Point2F(left, top), D2D1::Point2F(left + size, top + size),
            {{0.0f, D2D1::ColorF(0x68EFE2)},
             {0.55f, D2D1::ColorF(0x56BDE8)},
             {1.0f, D2D1::ColorF(0x5288F5)}});
        FillRounded(rect, size * 0.29f, fill);
        if (fill != nullptr)
            fill->Release();
        StrokeRounded(RectF(left + 0.5f, top + 0.5f, left + size - 0.5f, top + size - 0.5f),
                      size * 0.29f, Brush(Ink::SoftBorder), 1.0f);
        DrawBolt(left + size * 0.08f, top + size * 0.06f, size * 0.88f, Brush(Ink::Text));
    }

    void DrawPlayGlyph(float centerX, float centerY, ID2D1Brush* circleBrush,
                       ID2D1Brush* glyphBrush)
    {
        if (circleBrush != nullptr)
            g_app.renderTarget->FillEllipse(
                D2D1::Ellipse(D2D1::Point2F(centerX, centerY), 13.0f, 13.0f), circleBrush);
        const D2D1_POINT_2F triangle[] = {
            D2D1::Point2F(centerX - 4.0f, centerY - 6.0f),
            D2D1::Point2F(centerX - 4.0f, centerY + 6.0f),
            D2D1::Point2F(centerX + 7.0f, centerY),
        };
        FillPolygon(triangle, 3, glyphBrush);
    }

    void DrawInjectGlyph(float centerX, float centerY, ID2D1Brush* brush)
    {
        if (brush == nullptr)
            return;
        g_app.renderTarget->DrawEllipse(
            D2D1::Ellipse(D2D1::Point2F(centerX, centerY), 12.0f, 12.0f), brush, 1.5f,
            g_app.roundStroke);
        g_app.renderTarget->DrawLine(
            D2D1::Point2F(centerX, centerY - 6.0f), D2D1::Point2F(centerX, centerY + 5.0f),
            brush, 1.7f, g_app.roundStroke);
        g_app.renderTarget->DrawLine(
            D2D1::Point2F(centerX - 4.0f, centerY + 1.0f), D2D1::Point2F(centerX, centerY + 5.0f),
            brush, 1.7f, g_app.roundStroke);
        g_app.renderTarget->DrawLine(
            D2D1::Point2F(centerX + 4.0f, centerY + 1.0f), D2D1::Point2F(centerX, centerY + 5.0f),
            brush, 1.7f, g_app.roundStroke);
    }

#if 0
    // Legacy v1.4 "dashboard" presentation, kept temporarily as a visual
    // reference while the v1.5 launcher canvas is iterated.
    // ---------- Hit-testing ----------

    HitTarget HitTest(float x, float y)
    {
        using namespace layout;
        if (y >= 4.0f && y <= 48.0f)
        {
            if (x >= kWindowWidth - 94.0f && x < kWindowWidth - 48.0f)
                return HitTarget::Minimize;
            if (x >= kWindowWidth - 48.0f && x < kWindowWidth - 4.0f)
                return HitTarget::Close;
        }

        for (size_t i = 0; i < _countof(kPresetValues); ++i)
        {
            const float left = kChipStartX + static_cast<float>(i) * (kChipWidth + kChipGap);
            if (x >= left && x <= left + kChipWidth && y >= kChipY &&
                y <= kChipY + kChipHeight)
                return kPresetTargets[i];
        }

        if (x >= 60.0f && x <= 860.0f && y >= 410.0f && y <= 456.0f)
            return HitTarget::Vsync;
        if (x >= 60.0f && x <= 860.0f && y >= 472.0f && y <= 520.0f)
            return HitTarget::Fog;
        if (x >= kBrowseX && x <= kBrowseX + kBrowseWidth && y >= kBrowseY &&
            y <= kBrowseY + kBrowseHeight)
            return HitTarget::Browse;
        if (x >= kLaunchX && x <= kLaunchX + kLaunchWidth && y >= kLaunchY &&
            y <= kLaunchY + kLaunchHeight)
            return HitTarget::Launch;
        if (x >= kInjectX && x <= kInjectX + kInjectWidth && y >= kInjectY &&
            y <= kInjectY + kInjectHeight)
            return HitTarget::Inject;
        return HitTarget::None;
    }

    // ---------- Painting ----------

    void DrawBackground()
    {
        using namespace layout;
        ID2D1LinearGradientBrush* base = LinearBrush(
            D2D1::Point2F(0.0f, 0.0f), D2D1::Point2F(kWindowWidth, kWindowHeight),
            {{0.0f, D2D1::ColorF(0x09111D)},
             {0.52f, D2D1::ColorF(0x0C1626)},
             {1.0f, D2D1::ColorF(0x111F34)}});
        if (base != nullptr)
        {
            g_app.renderTarget->FillRectangle(
                RectF(0.0f, 0.0f, kWindowWidth, kWindowHeight), base);
            base->Release();
        }

        ID2D1RadialGradientBrush* topGlow = RadialBrush(
            D2D1::Point2F(kWindowWidth - 120.0f, -110.0f), D2D1::Point2F(0.0f, 0.0f),
            560.0f, 560.0f,
            {{0.0f, D2D1::ColorF(0x31B7D6, 0.19f)},
             {0.45f, D2D1::ColorF(0x2693C4, 0.065f)},
             {1.0f, D2D1::ColorF(0x1B6FA8, 0.0f)}});
        if (topGlow != nullptr)
        {
            g_app.renderTarget->FillEllipse(
                D2D1::Ellipse(D2D1::Point2F(kWindowWidth - 120.0f, -110.0f), 560.0f, 560.0f),
                topGlow);
            topGlow->Release();
        }

        ID2D1RadialGradientBrush* bottomGlow = RadialBrush(
            D2D1::Point2F(50.0f, kWindowHeight + 50.0f), D2D1::Point2F(0.0f, 0.0f),
            480.0f, 480.0f,
            {{0.0f, D2D1::ColorF(0x5B5BE4, 0.13f)},
             {0.5f, D2D1::ColorF(0x434AC9, 0.045f)},
             {1.0f, D2D1::ColorF(0x2B2F8C, 0.0f)}});
        if (bottomGlow != nullptr)
        {
            g_app.renderTarget->FillEllipse(
                D2D1::Ellipse(D2D1::Point2F(50.0f, kWindowHeight + 50.0f), 480.0f, 480.0f),
                bottomGlow);
            bottomGlow->Release();
        }

        for (size_t i = 0; i < _countof(kBackgroundStars); ++i)
        {
            const BackgroundStar& star = kBackgroundStars[i];
            FillTintedEllipse(star.x, star.y, star.radius, star.radius,
                              (i % 4) == 0 ? Ink::Accent : Ink::Text,
                              star.alpha * AmbientTwinkle(star.phase));
        }
    }

    void DrawTitleBar()
    {
        using namespace layout;
        ID2D1RadialGradientBrush* logoGlow = RadialBrush(
            D2D1::Point2F(44.0f, 28.0f), D2D1::Point2F(0.0f, 0.0f), 42.0f, 36.0f,
            {{0.0f, D2D1::ColorF(0x63E6DB, 0.21f)},
             {0.55f, D2D1::ColorF(0x55BDE7, 0.075f)},
             {1.0f, D2D1::ColorF(0x4E8FE0, 0.0f)}});
        if (logoGlow != nullptr)
        {
            g_app.renderTarget->FillEllipse(
                D2D1::Ellipse(D2D1::Point2F(44.0f, 28.0f), 42.0f, 36.0f), logoGlow);
            logoGlow->Release();
        }
        DrawLogo(30.0f, 14.0f, 28.0f);
        DrawFace(L"原神解帧工具", Face::Brand, RectF(68.0f, 14.0f, 168.0f, 42.0f),
                 Brush(Ink::Text));

        FillRounded(RectF(168.0f, 17.0f, 222.0f, 39.0f), 11.0f, Brush(Ink::AccentWash));
        StrokeRounded(RectF(168.0f, 17.0f, 222.0f, 39.0f), 11.0f,
                      Brush(Ink::AccentWashBorder), 1.0f);
        DrawFace(L"纯净版", Face::Tag, RectF(168.0f, 17.0f, 222.0f, 39.0f),
                 Brush(Ink::Accent));
        DrawFace(kAppVersion, Face::Version, RectF(232.0f, 14.0f, 304.0f, 42.0f),
                 Brush(Ink::Muted));

        const D2D1_RECT_F minRect = RectF(kWindowWidth - 87.0f, 10.0f,
                                           kWindowWidth - 55.0f, 42.0f);
        const D2D1_RECT_F closeRect = RectF(kWindowWidth - 42.0f, 10.0f,
                                             kWindowWidth - 10.0f, 42.0f);
        if (g_app.hovered == HitTarget::Minimize || g_app.pressed == HitTarget::Minimize)
            FillRounded(minRect, 9.0f, Brush(Ink::WindowBtnHover));
        if (g_app.hovered == HitTarget::Close || g_app.pressed == HitTarget::Close)
            FillRounded(closeRect, 9.0f, Brush(Ink::CloseHover));

        const float minCenterX = (minRect.left + minRect.right) * 0.5f;
        const float minCenterY = (minRect.top + minRect.bottom) * 0.5f;
        g_app.renderTarget->DrawLine(
            D2D1::Point2F(minCenterX - 6.0f, minCenterY + 0.5f),
            D2D1::Point2F(minCenterX + 6.0f, minCenterY + 0.5f), Brush(Ink::Soft), 1.6f,
            g_app.roundStroke);

        const float closeCenterX = (closeRect.left + closeRect.right) * 0.5f;
        const float closeCenterY = (closeRect.top + closeRect.bottom) * 0.5f;
        ID2D1Brush* closeGlyph =
            (g_app.hovered == HitTarget::Close || g_app.pressed == HitTarget::Close)
                ? Brush(Ink::Text)
                : Brush(Ink::Soft);
        g_app.renderTarget->DrawLine(
            D2D1::Point2F(closeCenterX - 5.5f, closeCenterY - 5.5f),
            D2D1::Point2F(closeCenterX + 5.5f, closeCenterY + 5.5f), closeGlyph, 1.6f,
            g_app.roundStroke);
        g_app.renderTarget->DrawLine(
            D2D1::Point2F(closeCenterX + 5.5f, closeCenterY - 5.5f),
            D2D1::Point2F(closeCenterX - 5.5f, closeCenterY + 5.5f), closeGlyph, 1.6f,
            g_app.roundStroke);

        g_app.renderTarget->DrawLine(
            D2D1::Point2F(30.0f, kTitleHeight), D2D1::Point2F(890.0f, kTitleHeight),
            Brush(Ink::Divider), 1.0f);
    }

    void DrawHero()
    {
        using namespace layout;
        ID2D1HwndRenderTarget* rt = g_app.renderTarget;
        const D2D1_RECT_F card = RectF(kHeroX, kHeroY, kHeroX + kHeroWidth,
                                       kHeroY + kHeroHeight);
        ID2D1LinearGradientBrush* background = LinearBrush(
            D2D1::Point2F(kHeroX, kHeroY), D2D1::Point2F(kHeroX + kHeroWidth, kHeroY + kHeroHeight),
            {{0.0f, D2D1::ColorF(0x172B43)},
             {0.5f, D2D1::ColorF(0x102138)},
             {1.0f, D2D1::ColorF(0x0D182A)}});
        FillRounded(card, 26.0f, background);
        if (background != nullptr)
            background->Release();
        StrokeRounded(card, 26.0f, Brush(Ink::CardBorder), 1.0f);

        rt->PushAxisAlignedClip(card, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);

        for (const HeroStar& star : kHeroStars)
        {
            const float opacity =
                std::clamp(star.alpha * AmbientTwinkle(star.phase), 0.0f, 1.0f);
            FillTintedEllipse(star.x, star.y, star.radius, star.radius, Ink::Text, opacity);
            if (star.sparkle)
            {
                const Ink glint = star.warm ? Ink::Gold : Ink::Accent;
                const float reach = star.radius * 4.2f;
                StrokeTintedLine(star.x - reach, star.y, star.x + reach, star.y,
                                 glint, opacity * 0.72f, 0.8f);
                StrokeTintedLine(star.x, star.y - reach, star.x, star.y + reach,
                                 glint, opacity * 0.72f, 0.8f);
            }
        }

        struct ConstellationPoint
        {
            float x;
            float y;
        };
        static constexpr ConstellationPoint kConstellation[] = {
            {646.0f, 94.0f},  {676.0f, 122.0f}, {802.0f, 86.0f},
            {855.0f, 132.0f}, {872.0f, 208.0f}, {827.0f, 258.0f},
            {682.0f, 239.0f}, {607.0f, 205.0f},
        };
        for (size_t i = 0; i < _countof(kConstellation); ++i)
        {
            const ConstellationPoint& from = kConstellation[i];
            const ConstellationPoint& to =
                kConstellation[(i + 1) % _countof(kConstellation)];
            StrokeTintedLine(from.x, from.y, to.x, to.y, Ink::Accent, 0.16f, 0.8f);
        }

        if (g_app.pointerActive)
        {
            ID2D1RadialGradientBrush* pointerGlow = RadialBrush(
                D2D1::Point2F(g_app.pointerX, g_app.pointerY), D2D1::Point2F(0.0f, 0.0f),
                185.0f, 150.0f,
                {{0.0f, D2D1::ColorF(0x9BEEFF, 0.065f)},
                 {0.5f, D2D1::ColorF(0x6CB9EE, 0.022f)},
                 {1.0f, D2D1::ColorF(0x4D8DD6, 0.0f)}});
            if (pointerGlow != nullptr)
            {
                rt->FillEllipse(
                    D2D1::Ellipse(D2D1::Point2F(g_app.pointerX, g_app.pointerY),
                                  185.0f, 150.0f),
                    pointerGlow);
                pointerGlow->Release();
            }
        }

        constexpr float kPi = 3.14159265358979323846f;
        ID2D1RadialGradientBrush* glow = RadialBrush(
            D2D1::Point2F(kGaugeCenterX, kGaugeCenterY), D2D1::Point2F(0.0f, 0.0f), 126.0f, 126.0f,
            {{0.0f, D2D1::ColorF(0x4FDCD7, 0.19f)},
             {0.55f, D2D1::ColorF(0x3BA6D6, 0.065f)},
             {1.0f, D2D1::ColorF(0x337EC2, 0.0f)}});
        if (glow != nullptr)
        {
            rt->FillEllipse(
                D2D1::Ellipse(D2D1::Point2F(kGaugeCenterX, kGaugeCenterY), 126.0f, 126.0f),
                glow);
            glow->Release();
        }
        if (ID2D1SolidColorBrush* accentTick = Brush(Ink::Accent))
        {
            accentTick->SetOpacity(0.24f);
            StrokeArc(kGaugeCenterX, kGaugeCenterY, 99.0f, 188.0f, 55.0f,
                      accentTick, 1.05f);
            accentTick->SetOpacity(1.0f);
        }
        if (ID2D1SolidColorBrush* blueTick = Brush(Ink::Blue))
        {
            blueTick->SetOpacity(0.28f);
            StrokeArc(kGaugeCenterX, kGaugeCenterY, 103.0f, 303.0f, 42.0f,
                      blueTick, 1.05f);
            blueTick->SetOpacity(1.0f);
        }
        {
            const float angle = 243.0f * kPi / 180.0f;
            FillTintedEllipse(kGaugeCenterX + 99.0f * std::cos(angle),
                              kGaugeCenterY + 99.0f * std::sin(angle),
                              2.2f, 2.2f, Ink::Accent, 0.86f);
            const float warmAngle = 303.0f * kPi / 180.0f;
            FillTintedEllipse(kGaugeCenterX + 103.0f * std::cos(warmAngle),
                              kGaugeCenterY + 103.0f * std::sin(warmAngle),
                              2.3f, 2.3f, Ink::Gold, 0.82f);
        }
        rt->DrawEllipse(
            D2D1::Ellipse(D2D1::Point2F(kGaugeCenterX, kGaugeCenterY), 91.0f, 91.0f),
            Brush(Ink::SoftBorder), 1.0f);
        rt->PopAxisAlignedClip();
        DrawEdgeHighlight(card.left + 46.0f, card.right - 46.0f, card.top + 0.75f,
                          0x9BF6F1, 0.42f);

        FillTintedEllipse(52.0f, 89.0f, 2.3f, 2.3f, Ink::Accent, 0.90f);
        DrawFace(L"FRAME UNLOCK  /  ADAPTIVE ENGINE", Face::Eyebrow,
                 RectF(64.0f, 82.0f, 520.0f, 98.0f), Brush(Ink::Accent));
        ID2D1LinearGradientBrush* titleBrush = LinearBrush(
            D2D1::Point2F(62.0f, 124.0f), D2D1::Point2F(376.0f, 124.0f),
            {{0.0f, D2D1::ColorF(0xFBFDFF)},
             {0.58f, D2D1::ColorF(0xE7FAFF)},
             {1.0f, D2D1::ColorF(0xA9EAF3)}});
        ID2D1Brush* titlePaint =
            titleBrush != nullptr ? static_cast<ID2D1Brush*>(titleBrush) : Brush(Ink::Text);
        DrawFace(L"帧率，由你定义。", Face::HeroTitle,
                 RectF(62.0f, 100.0f, 590.0f, 152.0f), titlePaint);
        if (titleBrush != nullptr)
            titleBrush->Release();
        DrawFace(L"帧率、垂直同步与雾气控制，干净、专注。", Face::Subtitle,
                 RectF(62.0f, 154.0f, 610.0f, 178.0f), Brush(Ink::Soft));

        struct HeroTag
        {
            const wchar_t* text;
            float x;
            float width;
            Ink dot;
        };
        static constexpr HeroTag kTags[] = {
            {L"本地运行", 62.0f, 92.0f, Ink::Green},
            {L"无联网", 164.0f, 84.0f, Ink::Accent},
            {L"雾气控制", 258.0f, 96.0f, Ink::Gold},
        };
        const float tagTop = 207.0f;
        const float tagBottom = 235.0f;
        for (const HeroTag& tag : kTags)
        {
            const D2D1_RECT_F pill = RectF(tag.x, tagTop, tag.x + tag.width, tagBottom);
            FillRounded(pill, 14.0f, Brush(Ink::SoftFill));
            StrokeRounded(pill, 14.0f, Brush(Ink::SoftBorder), 1.0f);
            rt->FillEllipse(
                D2D1::Ellipse(D2D1::Point2F(tag.x + 16.0f, 221.0f), 2.7f, 2.7f),
                Brush(tag.dot));
            DrawFace(tag.text, Face::TagLeft,
                     RectF(tag.x + 26.0f, tagTop, tag.x + tag.width - 8.0f, tagBottom),
                     Brush(Ink::Soft));
        }

        const float centerX = kGaugeCenterX;
        const float centerY = kGaugeCenterY;
        const float radius = kGaugeRadius;
        const float fps = std::clamp(g_app.displayedFps, 30.0f, 1000.0f);
        const float fraction = std::clamp(
            std::log(fps / 30.0f) / std::log(1000.0f / 30.0f), 0.0f, 1.0f);

        rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(centerX, centerY), radius, radius),
                        Brush(Ink::ChipBorder), 7.0f);
        ID2D1LinearGradientBrush* arcBrush = LinearBrush(
            D2D1::Point2F(centerX - 68.0f, centerY + 68.0f),
            D2D1::Point2F(centerX + 68.0f, centerY - 68.0f),
            {{0.0f, D2D1::ColorF(0x63E6DB)}, {1.0f, D2D1::ColorF(0x6B9CFF)}});
        StrokeArc(centerX, centerY, radius, 135.0f, 270.0f * fraction, arcBrush, 7.0f);
        if (arcBrush != nullptr)
            arcBrush->Release();

        constexpr int kTickCount = 36;
        for (int i = 0; i < kTickCount; ++i)
        {
            const float angle = (135.0f + 270.0f * static_cast<float>(i) /
                                               static_cast<float>(kTickCount)) *
                                kPi / 180.0f;
            const bool major = (i % 3) == 0;
            const float inner = major ? 68.0f : 70.0f;
            const float outer = major ? 76.0f : 73.5f;
            const float cosValue = std::cos(angle);
            const float sinValue = std::sin(angle);
            const bool active =
                static_cast<float>(i) / static_cast<float>(kTickCount) <= fraction + 0.0001f;
            ID2D1Brush* tickBrush = active ? Brush(Ink::Accent) : Brush(Ink::ChipBorder);
            rt->DrawLine(
                D2D1::Point2F(centerX + inner * cosValue, centerY + inner * sinValue),
                D2D1::Point2F(centerX + outer * cosValue, centerY + outer * sinValue),
                tickBrush, major ? 2.0f : 1.4f, g_app.roundStroke);
        }

        wchar_t fpsBuffer[16] = {};
        swprintf_s(fpsBuffer, _countof(fpsBuffer), L"%d",
                   static_cast<int>(std::lround(g_app.displayedFps)));
        DrawFace(fpsBuffer, Face::GaugeNumber,
                 RectF(centerX - 100.0f, centerY - 45.0f, centerX + 100.0f, centerY + 19.0f),
                 Brush(Ink::Text));
        DrawFace(L"目标帧率 / FPS", Face::GaugeLabel,
                 RectF(centerX - 90.0f, centerY + 23.0f, centerX + 90.0f, centerY + 41.0f),
                 Brush(Ink::Muted));
        DrawFace(L"30", Face::GaugeScale, RectF(centerX - 76.0f, 242.0f, centerX - 28.0f, 256.0f),
                 Brush(Ink::Faint));
        DrawFace(L"1000", Face::GaugeScale, RectF(centerX + 34.0f, 242.0f, centerX + 94.0f, 256.0f),
                 Brush(Ink::Faint));
    }

    void DrawInputField(const D2D1_RECT_F& rect, bool focused, bool invalid)
    {
        FillRounded(rect, 13.0f, Brush(Ink::Field));
        ID2D1Brush* border = Brush(Ink::ChipBorder);
        float width = 1.0f;
        if (focused)
        {
            border = invalid ? Brush(Ink::Red) : Brush(Ink::Accent);
            width = 1.35f;
        }
        StrokeRounded(rect, 13.0f, border, width);
    }

    void DrawToggle(float centerY, float amount)
    {
        const float t = amount < 0.0f ? 0.0f : (amount > 1.0f ? 1.0f : amount);
        const D2D1_RECT_F track = RectF(60.0f, centerY - 13.5f, 108.0f, centerY + 13.5f);
        if (t > 0.01f)
        {
            if (ID2D1SolidColorBrush* halo = Brush(Ink::Accent))
            {
                halo->SetOpacity(0.12f * t);
                g_app.renderTarget->FillRoundedRectangle(
                    RoundRect(RectF(57.5f, centerY - 16.0f, 110.5f, centerY + 16.0f),
                              15.0f), halo);
                halo->SetOpacity(1.0f);
            }
        }
        FillRounded(track, 13.5f, Brush(Ink::ToggleOff));
        if (t > 0.001f)
        {
            ID2D1LinearGradientBrush* onTrack = LinearBrush(
                D2D1::Point2F(60.0f, centerY), D2D1::Point2F(108.0f, centerY),
                {{0.0f, D2D1::ColorF(0x63E6DB, 0.96f * t)},
                 {1.0f, D2D1::ColorF(0x6B9CFF, 0.96f * t)}});
            FillRounded(track, 13.5f, onTrack);
            if (onTrack != nullptr)
                onTrack->Release();
        }
        const float knobX = 60.0f + 13.5f + 21.0f * t;
        if (t > 0.01f)
            FillTintedEllipse(knobX, centerY, 13.0f, 13.0f, Ink::Accent, 0.13f * t);
        g_app.renderTarget->FillEllipse(
            D2D1::Ellipse(D2D1::Point2F(knobX, centerY + 0.8f), 10.2f, 10.2f),
            Brush(Ink::Shadow));
        g_app.renderTarget->FillEllipse(
            D2D1::Ellipse(D2D1::Point2F(knobX, centerY), 9.8f, 9.8f),
            t > 0.5f ? Brush(Ink::Text) : Brush(Ink::ToggleKnobOff));
    }

    void DrawSettingsCard()
    {
        using namespace layout;
        ID2D1HwndRenderTarget* rt = g_app.renderTarget;
        const D2D1_RECT_F card = RectF(kCardX, kCardY, kCardX + kCardWidth,
                                       kCardY + kCardHeight);
        FillRounded(card, 22.0f, Brush(Ink::Card));
        StrokeRounded(card, 22.0f, Brush(Ink::CardBorder), 1.0f);
        DrawEdgeHighlight(card.left + 38.0f, card.right - 38.0f, card.top + 0.75f,
                          0x9EDFF5, 0.26f);

        DrawFace(L"功能设置", Face::Section, RectF(60.0f, 309.0f, 260.0f, 333.0f),
                 Brush(Ink::Text));
        DrawFace(L"修改后需完全重启游戏", Face::SmallRight,
                 RectF(500.0f, 310.0f, 860.0f, 331.0f), Brush(Ink::Muted));

        DrawFace(L"目标帧率", Face::Label, RectF(60.0f, 344.0f, 168.0f, 368.0f),
                 Brush(Ink::Text));
        DrawFace(L"30 – 1000 FPS", Face::Small, RectF(60.0f, 369.0f, 168.0f, 387.0f),
                 Brush(Ink::Muted));

        int parsedFps = 0;
        const bool fpsValid = ParseFps(GetText(g_app.fpsEdit), parsedFps);
        DrawInputField(RectF(kFpsFieldX, kFpsFieldY, kFpsFieldX + kFpsFieldWidth,
                             kFpsFieldY + kFpsFieldHeight),
                       GetFocus() == g_app.fpsEdit, !fpsValid);

        DrawFace(L"常用档位", Face::SmallRight, RectF(306.0f, 357.0f, 410.0f, 377.0f),
                 Brush(Ink::Muted));
        for (size_t i = 0; i < _countof(kPresetValues); ++i)
        {
            const float left = kChipStartX + static_cast<float>(i) * (kChipWidth + kChipGap);
            const D2D1_RECT_F chip = RectF(left, kChipY, left + kChipWidth,
                                           kChipY + kChipHeight);
            const bool selected = g_app.targetFps == kPresetValues[i] && fpsValid;
            const bool hovered = g_app.hovered == kPresetTargets[i] ||
                                 g_app.pressed == kPresetTargets[i];
            ID2D1Brush* fill = selected ? Brush(Ink::ChipSelected)
                                        : (hovered ? Brush(Ink::ChipHover) : Brush(Ink::Chip));
            ID2D1Brush* border = selected ? Brush(Ink::ChipBorderActive)
                                          : Brush(Ink::ChipBorder);
            ID2D1Brush* text = selected ? Brush(Ink::Accent)
                                        : (hovered ? Brush(Ink::Text) : Brush(Ink::Soft));
            if (selected)
            {
                FillRounded(RectF(chip.left - 2.0f, chip.top - 2.0f,
                                  chip.right + 2.0f, chip.bottom + 2.0f),
                            13.0f, Brush(Ink::AccentWash));
            }
            FillRounded(chip, 11.0f, fill);
            StrokeRounded(chip, 11.0f, border, selected ? 1.25f : 1.0f);
            wchar_t label[16] = {};
            swprintf_s(label, _countof(label), L"%d", kPresetValues[i]);
            DrawFace(label, Face::Chip, chip, text);
        }

        rt->DrawLine(D2D1::Point2F(60.0f, 406.0f), D2D1::Point2F(860.0f, 406.0f),
                     Brush(Ink::Divider), 1.0f);

        DrawToggle(434.5f, g_app.toggleT);

        DrawFace(L"关闭垂直同步", Face::Label, RectF(124.0f, 415.0f, 420.0f, 439.0f),
                 Brush(Ink::Text));
        DrawFace(L"避免高帧率被显示器刷新率限制，推荐开启", Face::Small,
                 RectF(124.0f, 439.0f, 650.0f, 457.0f), Brush(Ink::Muted));
        const D2D1_RECT_F recommend = RectF(806.0f, 421.0f, 860.0f, 445.0f);
        const bool vsyncOff = g_app.disableVsync;
        FillRounded(recommend, 12.0f,
                    Brush(vsyncOff ? Ink::AccentWash : Ink::Chip));
        StrokeRounded(recommend, 12.0f,
                      Brush(vsyncOff ? Ink::AccentWashBorder : Ink::ChipBorder), 1.0f);
        DrawFace(vsyncOff ? L"推荐" : L"已关闭", Face::TagSemi, recommend,
                 Brush(vsyncOff ? Ink::Accent : Ink::Muted));

        rt->DrawLine(D2D1::Point2F(60.0f, 468.0f), D2D1::Point2F(860.0f, 468.0f),
                     Brush(Ink::Divider), 1.0f);

        DrawToggle(500.0f, g_app.fogToggleT);
        DrawFace(L"禁用雾气效果", Face::Label, RectF(124.0f, 481.0f, 480.0f, 505.0f),
                 Brush(Ink::Text));
        DrawFace(L"跳过常规场景的雾气绘制，减少视觉遮挡与渲染开销", Face::Small,
                 RectF(124.0f, 505.0f, 730.0f, 525.0f), Brush(Ink::Muted));
        const D2D1_RECT_F fogTag = RectF(788.0f, 488.0f, 860.0f, 512.0f);
        const bool fogDisabled = g_app.disableFog;
        FillRounded(fogTag, 12.0f,
                    Brush(fogDisabled ? Ink::AccentWash : Ink::Chip));
        StrokeRounded(fogTag, 12.0f,
                      Brush(fogDisabled ? Ink::AccentWashBorder : Ink::ChipBorder), 1.0f);
        DrawFace(fogDisabled ? L"默认开启" : L"已恢复", Face::TagSemi, fogTag,
                 Brush(fogDisabled ? Ink::Accent : Ink::Muted));

        rt->DrawLine(D2D1::Point2F(60.0f, 524.0f), D2D1::Point2F(860.0f, 524.0f),
                     Brush(Ink::Divider), 1.0f);

        DrawFace(L"游戏程序", Face::Label, RectF(60.0f, 534.0f, 190.0f, 558.0f),
                 Brush(Ink::Text));
        DrawFace(L"自动适配 · 国服 / 国际服", Face::Small, RectF(60.0f, 559.0f, 196.0f, 577.0f),
                 Brush(Ink::Muted));
        DrawInputField(RectF(kPathFieldX, kPathFieldY, kPathFieldX + kPathFieldWidth,
                             kPathFieldY + kPathFieldHeight),
                       GetFocus() == g_app.pathEdit, false);

        const D2D1_RECT_F browse = RectF(kBrowseX, kBrowseY, kBrowseX + kBrowseWidth,
                                         kBrowseY + kBrowseHeight);
        const bool browseHover = g_app.hovered == HitTarget::Browse ||
                                 g_app.pressed == HitTarget::Browse;
        FillRounded(browse, 13.0f, browseHover ? Brush(Ink::ButtonSecondaryHover)
                                               : Brush(Ink::ButtonSecondary));
        StrokeRounded(browse, 13.0f, browseHover ? Brush(Ink::ChipBorderActive)
                                                : Brush(Ink::ButtonSecondaryBorder), 1.0f);
        DrawFace(L"浏览", Face::ButtonSmall, browse,
                 browseHover ? Brush(Ink::Text) : Brush(Ink::Soft));

        DrawFace(L"支持国服 / 国际服 · 启动前自动定位并校验功能入口 · 雾气禁用仅作用于常规场景",
                 Face::Tiny, RectF(60.0f, 608.0f, 860.0f, 626.0f), Brush(Ink::Muted));
    }

    void DrawPrimaryButton()
    {
        using namespace layout;
        const D2D1_RECT_F rect = RectF(kLaunchX, kLaunchY, kLaunchX + kLaunchWidth,
                                       kLaunchY + kLaunchHeight);
        const bool hovered = g_app.hovered == HitTarget::Launch;
        const bool pressed = g_app.pressed == HitTarget::Launch;
        const bool disabled = g_app.busy;
        const float hoverT =
            disabled ? 0.0f : std::clamp(g_app.launchHoverT, 0.0f, 1.0f);

        if (!disabled && hoverT > 0.01f)
        {
            const float centerX = (rect.left + rect.right) * 0.5f;
            const float centerY = (rect.top + rect.bottom) * 0.5f;
            ID2D1RadialGradientBrush* halo = RadialBrush(
                D2D1::Point2F(centerX, centerY), D2D1::Point2F(0.0f, 0.0f),
                208.0f, 62.0f,
                {{0.0f, D2D1::ColorF(0x59E9DE, 0.17f * hoverT)},
                 {0.52f, D2D1::ColorF(0x5BC3FF, 0.075f * hoverT)},
                 {1.0f, D2D1::ColorF(0x5B9DFF, 0.0f)}});
            if (halo != nullptr)
            {
                g_app.renderTarget->FillEllipse(
                    D2D1::Ellipse(D2D1::Point2F(centerX, centerY), 208.0f, 62.0f),
                    halo);
                halo->Release();
            }
        }

        ID2D1Brush* textBrush = disabled ? Brush(Ink::DisabledText) : Brush(Ink::OnAccent);
        if (disabled)
        {
            ID2D1LinearGradientBrush* fill = LinearBrush(
                D2D1::Point2F(rect.left, rect.top), D2D1::Point2F(rect.right, rect.bottom),
                {{0.0f, D2D1::ColorF(0x33465F)}, {1.0f, D2D1::ColorF(0x3C516D)}});
            FillRounded(rect, 16.0f, fill);
            if (fill != nullptr)
                fill->Release();
        }
        else
        {
            D2D1_COLOR_F colorA = MixRgb(0x63E6DB, 0x7EF1E8, hoverT);
            D2D1_COLOR_F colorB = MixRgb(0x6B9CFF, 0x8BB6FF, hoverT);
            if (pressed)
            {
                colorA = D2D1::ColorF(0x51C9C2);
                colorB = D2D1::ColorF(0x5D8BE8);
            }
            ID2D1LinearGradientBrush* fill = LinearBrush(
                D2D1::Point2F(rect.left, rect.top), D2D1::Point2F(rect.right, rect.bottom),
                {{0.0f, colorA}, {1.0f, colorB}});
            FillRounded(rect, 16.0f, fill);
            if (fill != nullptr)
                fill->Release();

            if (hovered && !pressed && hoverT > 0.015f && hoverT < 0.985f)
            {
                ID2D1RoundedRectangleGeometry* clipGeometry = nullptr;
                if (SUCCEEDED(g_app.d2dFactory->CreateRoundedRectangleGeometry(
                        RoundRect(rect, 16.0f), &clipGeometry)) &&
                    clipGeometry != nullptr)
                {
                    ID2D1HwndRenderTarget* rt = g_app.renderTarget;
                    rt->PushLayer(D2D1::LayerParameters(
                                      D2D1::InfiniteRect(), clipGeometry,
                                      D2D1_ANTIALIAS_MODE_PER_PRIMITIVE),
                                  nullptr);
                    const float sweepX =
                        rect.left - 64.0f + (kLaunchWidth + 128.0f) * hoverT;
                    const D2D1_POINT_2F sheen[] = {
                        D2D1::Point2F(sweepX - 10.0f, rect.top),
                        D2D1::Point2F(sweepX + 22.0f, rect.top),
                        D2D1::Point2F(sweepX, rect.bottom),
                        D2D1::Point2F(sweepX - 32.0f, rect.bottom),
                    };
                    ID2D1LinearGradientBrush* sheenBrush = LinearBrush(
                        D2D1::Point2F(sweepX - 34.0f, rect.top),
                        D2D1::Point2F(sweepX + 34.0f, rect.bottom),
                        {{0.0f, D2D1::ColorF(0xFFFFFF, 0.0f)},
                         {0.5f, D2D1::ColorF(0xFFFFFF, 0.23f)},
                         {1.0f, D2D1::ColorF(0xFFFFFF, 0.0f)}});
                    if (sheenBrush != nullptr)
                    {
                        FillPolygon(sheen, 4, sheenBrush);
                        sheenBrush->Release();
                    }
                    rt->PopLayer();
                    clipGeometry->Release();
                }
            }

            StrokeRounded(RectF(rect.left + 0.5f, rect.top + 0.5f, rect.right - 0.5f,
                                rect.bottom - 0.5f),
                          16.0f, Brush(Ink::SoftBorder), 1.0f);
        }
        DrawPlayGlyph(kLaunchX + 30.0f, kLaunchY + 26.0f, Brush(Ink::OnAccentSoft), textBrush);
        DrawFace(L"启动游戏并应用", Face::Button,
                 RectF(kLaunchX + 54.0f, kLaunchY, kLaunchX + kLaunchWidth - 64.0f,
                       kLaunchY + kLaunchHeight),
                 textBrush);
        if (!disabled)
        {
            const D2D1_RECT_F keycap = RectF(rect.right - 58.0f, rect.top + 15.0f,
                                              rect.right - 16.0f, rect.top + 37.0f);
            FillRounded(keycap, 7.0f, Brush(Ink::OnAccentSoft));
            DrawFace(L"Enter", Face::Keycap, keycap, Brush(Ink::OnAccentMuted));
        }
    }

    void DrawSecondaryButton()
    {
        using namespace layout;
        const D2D1_RECT_F rect = RectF(kInjectX, kInjectY, kInjectX + kInjectWidth,
                                       kInjectY + kInjectHeight);
        const bool hovered = g_app.hovered == HitTarget::Inject;
        const bool pressed = g_app.pressed == HitTarget::Inject;
        const bool disabled = g_app.busy;

        ID2D1Brush* fill = disabled ? Brush(Ink::Chip)
                                    : (pressed ? Brush(Ink::ChipSelected)
                                               : (hovered ? Brush(Ink::ButtonSecondaryHover)
                                                          : Brush(Ink::ButtonSecondary)));
        ID2D1Brush* border = disabled ? Brush(Ink::ChipBorder)
                                      : (hovered || pressed ? Brush(Ink::ChipBorderActive)
                                                           : Brush(Ink::ButtonSecondaryBorder));
        ID2D1Brush* textBrush = disabled ? Brush(Ink::DisabledText) : Brush(Ink::Text);
        FillRounded(rect, 16.0f, fill);
        StrokeRounded(rect, 16.0f, border, 1.0f);
        DrawInjectGlyph(kInjectX + 30.0f, kInjectY + 26.0f,
                        disabled ? Brush(Ink::DisabledText) : Brush(Ink::Accent));
        DrawFace(L"注入已运行的游戏", Face::Button,
                 RectF(kInjectX + 54.0f, kInjectY, kInjectX + kInjectWidth - 10.0f,
                       kInjectY + kInjectHeight),
                 textBrush);
    }

    void DrawStatusAndFooter()
    {
        using namespace layout;
        const D2D1_RECT_F status = RectF(kStatusX, kStatusY, kStatusX + kStatusWidth,
                                         kStatusY + kStatusHeight);
        FillRounded(status, 13.0f, Brush(Ink::StatusBg));
        StrokeRounded(status, 13.0f, Brush(Ink::StatusBorder), 1.0f);

        Ink dotInk = Ink::Muted;
        switch (g_app.statusKind)
        {
        case StatusKind::Busy: dotInk = Ink::Amber; break;
        case StatusKind::Success: dotInk = Ink::Green; break;
        case StatusKind::Error: dotInk = Ink::Red; break;
        case StatusKind::Idle: default: break;
        }
        g_app.renderTarget->FillEllipse(
            D2D1::Ellipse(D2D1::Point2F(54.0f, kStatusY + 20.0f), 4.2f, 4.2f), Brush(dotInk));
        DrawFace(g_app.statusText.c_str(), Face::Status,
                 RectF(68.0f, kStatusY + 2.0f, 846.0f, kStatusY + 38.0f),
                 Brush(g_app.statusKind == StatusKind::Idle ? Ink::Soft : Ink::Text));
        if (g_app.statusKind == StatusKind::Busy)
        {
            const float start = static_cast<float>(GetTickCount64() % 3600ULL) / 10.0f;
            StrokeArc(864.0f, kStatusY + 20.0f, 7.0f, start, 240.0f, Brush(Ink::Amber), 2.2f);
        }

        g_app.renderTarget->FillEllipse(
            D2D1::Ellipse(D2D1::Point2F(35.0f, 799.5f), 2.4f, 2.4f), Brush(Ink::Accent));
        DrawFace(L"支持原神国服 / 国际服 · 随游戏版本自适应", Face::Tiny,
                 RectF(44.0f, 791.0f, 330.0f, 808.0f), Brush(Ink::Muted));
        const std::wstring configLine = L"配置与日志：" + g_app.dataDirectory;
        DrawFace(configLine.c_str(), Face::TinyRight, RectF(340.0f, 791.0f, 890.0f, 808.0f),
                 Brush(Ink::Faint));
        DrawFace(L"第三方 DLL 注入存在账号与稳定性风险，请自行评估并遵守游戏条款。", Face::Risk,
                 RectF(30.0f, 813.0f, 890.0f, 830.0f), Brush(Ink::Faint));
    }

    void Render()
    {
        if (!EnsureRenderTarget())
            return;
        ID2D1HwndRenderTarget* rt = g_app.renderTarget;
        rt->BeginDraw();
        rt->SetTransform(D2D1::Matrix3x2F::Identity());
        rt->Clear(D2D1::ColorF(0x09111D));
        DrawBackground();
        DrawTitleBar();
        DrawHero();
        DrawSettingsCard();
        DrawPrimaryButton();
        DrawSecondaryButton();
        DrawStatusAndFooter();
        StrokeRounded(RectF(0.5f, 0.5f, layout::kWindowWidth - 0.5f,
                            layout::kWindowHeight - 0.5f),
                      20.0f, Brush(Ink::CardBorder), 1.0f);
        const HRESULT hr = rt->EndDraw();
        if (hr == D2DERR_RECREATE_TARGET)
        {
            DiscardDeviceResources();
            InvalidateRect(g_app.window, nullptr, FALSE);
        }
    }

#endif

    // ---------- v1.5 launcher canvas: hit-testing, scene, and controls ----------

    // The layout deliberately follows the grammar of a modern official game
    // launcher rather than a utility dashboard: a full-bleed illustrated
    // backdrop, a single translucent settings sheet, and a large warm primary
    // action anchored to the lower-right corner.

    D2D1_RECT_F TargetRect(HitTarget target)
    {
        using namespace layout;
        switch (target)
        {
        case HitTarget::Minimize: return RectF(kWindowWidth - 98.0f, 10.0f, kWindowWidth - 58.0f, 48.0f);
        case HitTarget::Close: return RectF(kWindowWidth - 58.0f, 10.0f, kWindowWidth - 18.0f, 48.0f);
        case HitTarget::Browse: return RectF(kBrowseX, kBrowseY, kBrowseX + kBrowseWidth, kBrowseY + kBrowseHeight);
        case HitTarget::Launch: return RectF(kLaunchX, kLaunchY, kLaunchX + kLaunchWidth, kLaunchY + kLaunchHeight);
        case HitTarget::Inject: return RectF(kInjectX, kInjectY, kInjectX + kInjectWidth, kInjectY + kInjectHeight);
        case HitTarget::Vsync: return RectF(kPanelX + 10.0f, kVsyncRowTop, kPanelX + kPanelWidth - 10.0f, kVsyncRowBottom);
        case HitTarget::Fog: return RectF(kPanelX + 10.0f, kFogRowTop, kPanelX + kPanelWidth - 10.0f, kFogRowBottom);
        default: return RectF(0.0f, 0.0f, 0.0f, 0.0f);
        }
    }

    HitTarget HitTest(float x, float y)
    {
        using namespace layout;
        if (y >= 8.0f && y <= 50.0f)
        {
            if (x >= kWindowWidth - 98.0f && x < kWindowWidth - 58.0f)
                return HitTarget::Minimize;
            if (x >= kWindowWidth - 58.0f && x < kWindowWidth - 18.0f)
                return HitTarget::Close;
        }
        if (x >= kBrowseX && x <= kBrowseX + kBrowseWidth && y >= kBrowseY && y <= kBrowseY + kBrowseHeight)
            return HitTarget::Browse;
        if (x >= kLaunchX && x <= kLaunchX + kLaunchWidth && y >= kLaunchY && y <= kLaunchY + kLaunchHeight)
            return HitTarget::Launch;
        if (x >= kInjectX && x <= kInjectX + kInjectWidth && y >= kInjectY && y <= kInjectY + kInjectHeight)
            return HitTarget::Inject;
        if (x >= kPanelX + 8.0f && x <= kPanelX + kPanelWidth - 8.0f)
        {
            if (y >= kVsyncRowTop && y <= kVsyncRowBottom)
                return HitTarget::Vsync;
            if (y >= kFogRowTop && y <= kFogRowBottom)
                return HitTarget::Fog;
        }
        for (size_t i = 0; i < _countof(kPresetValues); ++i)
        {
            const float left = kChipStartX + static_cast<float>(i) * (kChipWidth + kChipGap);
            if (x >= left && x <= left + kChipWidth && y >= kChipY && y <= kChipY + kChipHeight)
                return kPresetTargets[i];
        }
        return HitTarget::None;
    }

    struct DawnMote
    {
        float x;
        float y;
        float radius;
        float alpha;
        float phase;
        UINT32 color;
        bool sparkle;
    };

    constexpr DawnMote kDawnMotes[] = {
        {426, 104, 0.9f, 0.38f, 0.2f, 0xFFE8B0, false},
        {482, 78, 0.7f, 0.32f, 1.6f, 0xE8FAFF, true},
        {566, 116, 0.9f, 0.36f, 2.4f, 0xFFE2A0, false},
        {630, 158, 1.3f, 0.45f, 0.7f, 0xFFF0C8, true},
        {602, 212, 0.8f, 0.30f, 3.2f, 0xFFE4AA, false},
        {650, 256, 1.0f, 0.30f, 4.1f, 0xE8FAFF, false},
        {472, 184, 0.8f, 0.24f, 1.1f, 0xFFE8B0, false},
        {410, 228, 0.7f, 0.22f, 2.8f, 0xE8FAFF, false},
        {452, 288, 0.7f, 0.24f, 3.6f, 0xFFE6B0, false},
        {598, 296, 1.0f, 0.35f, 0.4f, 0xFFE7A8, true},
        {634, 332, 0.8f, 0.28f, 1.5f, 0xFFEAC0, false},
        {404, 334, 0.7f, 0.20f, 2.2f, 0xE8FAFF, false},
        {466, 396, 0.7f, 0.26f, 4.6f, 0xFFE2A0, false},
        {594, 372, 0.8f, 0.28f, 5.0f, 0xFFEDC4, false},
        {454, 488, 1.0f, 0.30f, 0.6f, 0xFFE2A0, false},
        {552, 512, 0.8f, 0.25f, 2.0f, 0xFFEDC4, false},
        {608, 554, 1.1f, 0.28f, 3.9f, 0xFFE2A0, false},
        {468, 586, 0.8f, 0.22f, 1.8f, 0xE8FAFF, false},
        {54, 392, 0.8f, 0.22f, 0.5f, 0xFFE7AA, false},
        {138, 304, 0.8f, 0.20f, 2.5f, 0xFFE7AA, false},
        {248, 324, 0.7f, 0.18f, 4.4f, 0xE8FAFF, false},
    };

    // Sparse animated glints layered over the Ganyu artwork. They orbit the
    // frost-moon halo and snow crystals, never crossing her face or the copy.
    constexpr DawnMote kGanyuMotes[] = {
        {344, 134, 0.8f, 0.40f, 0.3f, 0xFFE8B0, false},
        {362, 82, 0.7f, 0.36f, 1.6f, 0xCFF6FF, true},
        {690, 112, 1.0f, 0.42f, 2.7f, 0xFFE9B8, true},
        {672, 182, 0.8f, 0.32f, 4.1f, 0xCFF6FF, false},
        {666, 312, 0.8f, 0.34f, 0.8f, 0xB9F2FF, true},
        {326, 244, 0.7f, 0.31f, 3.2f, 0xFFE8B0, false},
        {316, 344, 0.7f, 0.27f, 5.0f, 0xCFF6FF, false},
        {668, 430, 0.9f, 0.35f, 1.1f, 0xB9F2FF, true},
        {634, 520, 0.8f, 0.30f, 2.2f, 0xFFE6B0, false},
        {619, 592, 0.7f, 0.26f, 3.8f, 0xB9F2FF, false},
        {300, 474, 0.7f, 0.25f, 4.6f, 0xCFF6FF, false},
        {148, 518, 0.7f, 0.26f, 1.9f, 0xFFE2A0, false},
        {170, 122, 0.6f, 0.24f, 5.5f, 0xCFF6FF, false},
    };

    void DrawMountainSilhouette(const D2D1_POINT_2F* points, UINT32 count,
                                float topY, float bottomY,
                                UINT32 topRgb, float topAlpha,
                                UINT32 bottomRgb, float bottomAlpha)
    {
        ID2D1LinearGradientBrush* fill = LinearBrush(
            D2D1::Point2F(0.0f, topY), D2D1::Point2F(0.0f, bottomY),
            {{0.0f, D2D1::ColorF(topRgb, topAlpha)},
             {1.0f, D2D1::ColorF(bottomRgb, bottomAlpha)}});
        if (fill == nullptr)
            return;
        FillPolygon(points, count, fill);
        fill->Release();
    }

    void DrawReflectedRidge(const D2D1_POINT_2F* points, UINT32 count)
    {
        using namespace layout;
        if (count > 64)
            return;
        D2D1_POINT_2F reflected[64] = {};
        for (UINT32 i = 0; i < count; ++i)
        {
            const float depth = kHorizonY - points[i].y;
            reflected[i] = D2D1::Point2F(points[i].x,
                                         kHorizonY + (depth > 0.0f ? depth * 0.56f : 0.0f));
        }
        ID2D1LinearGradientBrush* fill = LinearBrush(
            D2D1::Point2F(0.0f, kHorizonY), D2D1::Point2F(0.0f, kHorizonY + 96.0f),
            {{0.0f, D2D1::ColorF(0x061B2A, 0.34f)},
             {0.55f, D2D1::ColorF(0x061B2A, 0.14f)},
             {1.0f, D2D1::ColorF(0x061B2A, 0.0f)}});
        if (fill == nullptr)
            return;
        FillPolygon(reflected, count, fill);
        fill->Release();
    }

    void DrawCloudBand(float centerX, float centerY, float radiusX, float radiusY,
                       UINT32 rgb, float alpha)
    {
        ID2D1RadialGradientBrush* glow = RadialBrush(
            D2D1::Point2F(centerX, centerY), D2D1::Point2F(0.0f, 0.0f), radiusX, radiusY,
            {{0.0f, D2D1::ColorF(rgb, alpha)},
             {0.42f, D2D1::ColorF(rgb, alpha * 0.62f)},
             {1.0f, D2D1::ColorF(rgb, 0.0f)}});
        if (glow == nullptr)
            return;
        g_app.renderTarget->FillEllipse(
            D2D1::Ellipse(D2D1::Point2F(centerX, centerY), radiusX, radiusY), glow);
        glow->Release();
    }

    void DrawPineSilhouette(float x, float baseY, float height, float halfWidth)
    {
        ID2D1SolidColorBrush* pine = nullptr;
        if (FAILED(g_app.renderTarget->CreateSolidColorBrush(D2D1::ColorF(0x061A27), &pine)) ||
            pine == nullptr)
            return;
        const D2D1_POINT_2F lower[] = {
            D2D1::Point2F(x, baseY - height),
            D2D1::Point2F(x - halfWidth, baseY - height * 0.17f),
            D2D1::Point2F(x + halfWidth, baseY - height * 0.17f)};
        const D2D1_POINT_2F middle[] = {
            D2D1::Point2F(x, baseY - height * 0.80f),
            D2D1::Point2F(x - halfWidth * 0.82f, baseY - height * 0.04f),
            D2D1::Point2F(x + halfWidth * 0.82f, baseY - height * 0.04f)};
        const D2D1_POINT_2F upper[] = {
            D2D1::Point2F(x + 0.5f, baseY - height * 1.04f),
            D2D1::Point2F(x - halfWidth * 0.54f, baseY - height * 0.42f),
            D2D1::Point2F(x + halfWidth * 0.60f, baseY - height * 0.39f)};
        FillPolygon(lower, 3, pine);
        FillPolygon(middle, 3, pine);
        FillPolygon(upper, 3, pine);
        g_app.renderTarget->FillRectangle(RectF(x - 1.4f, baseY - height * 0.22f,
                                                x + 1.4f, baseY + 1.0f), pine);
        pine->Release();
    }

    // Original procedural valley used when the embedded art is unavailable.
    void DrawDawnValleyBackdrop()
    {
        using namespace layout;
        ID2D1HwndRenderTarget* rt = g_app.renderTarget;

        // Deep twilight sky melting into a warm sunrise at the horizon.
        ID2D1LinearGradientBrush* sky = LinearBrush(
            D2D1::Point2F(0.0f, 0.0f), D2D1::Point2F(0.0f, kHorizonY),
            {{0.00f, D2D1::ColorF(0x050F1D)},
             {0.23f, D2D1::ColorF(0x0A2038)},
             {0.46f, D2D1::ColorF(0x12425E)},
             {0.66f, D2D1::ColorF(0x2A7F92)},
             {0.83f, D2D1::ColorF(0x78B9B6)},
             {0.94f, D2D1::ColorF(0xE6B88F)},
             {1.00f, D2D1::ColorF(0xFFE4B8)}});
        if (sky != nullptr)
        {
            rt->FillRectangle(RectF(0.0f, 0.0f, kWindowWidth, kHorizonY), sky);
            sky->Release();
        }

        // Broad solar halo; the slightly flattened ellipse keeps it painterly.
        ID2D1RadialGradientBrush* halo = RadialBrush(
            D2D1::Point2F(kSunX, kSunY), D2D1::Point2F(0.0f, 0.0f), 270.0f, 196.0f,
            {{0.00f, D2D1::ColorF(0xFFF3CF, 0.82f)},
             {0.12f, D2D1::ColorF(0xFFE7AE, 0.50f)},
             {0.34f, D2D1::ColorF(0xFFC77F, 0.20f)},
             {0.66f, D2D1::ColorF(0xF49A72, 0.055f)},
             {1.00f, D2D1::ColorF(0xF09372, 0.0f)}});
        if (halo != nullptr)
        {
            rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(kSunX, kSunY), 270.0f, 196.0f), halo);
            halo->Release();
        }

        DrawCloudBand(170.0f, 268.0f, 240.0f, 18.0f, 0xFFDDB8, 0.065f);
        DrawCloudBand(356.0f, 300.0f, 195.0f, 13.0f, 0xFDE8CB, 0.080f);
        DrawCloudBand(606.0f, 300.0f, 230.0f, 21.0f, 0xFFF0D2, 0.105f);
        DrawCloudBand(454.0f, 371.0f, 270.0f, 18.0f, 0xFFD29B, 0.080f);
        DrawCloudBand(662.0f, 202.0f, 185.0f, 18.0f, 0xC6E5E6, 0.055f);

        ID2D1RadialGradientBrush* sun = RadialBrush(
            D2D1::Point2F(kSunX, kSunY), D2D1::Point2F(0.0f, 0.0f), 43.0f, 43.0f,
            {{0.00f, D2D1::ColorF(0xFFFFF8, 1.0f)},
             {0.48f, D2D1::ColorF(0xFFF3C8, 1.0f)},
             {0.82f, D2D1::ColorF(0xFFD991, 0.98f)},
             {1.00f, D2D1::ColorF(0xFFCD83, 0.0f)}});
        if (sun != nullptr)
        {
            rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(kSunX, kSunY), 43.0f, 43.0f), sun);
            sun->Release();
        }

        // Calm alpine lake.
        ID2D1LinearGradientBrush* water = LinearBrush(
            D2D1::Point2F(0.0f, kHorizonY), D2D1::Point2F(0.0f, kWindowHeight),
            {{0.00f, D2D1::ColorF(0x2B8089)},
             {0.16f, D2D1::ColorF(0x1A5D70)},
             {0.48f, D2D1::ColorF(0x0E394E)},
             {0.80f, D2D1::ColorF(0x081F31)},
             {1.00f, D2D1::ColorF(0x051321)}});
        if (water != nullptr)
        {
            rt->FillRectangle(RectF(0.0f, kHorizonY, kWindowWidth, kWindowHeight), water);
            water->Release();
        }

        // Long, broken golden reflection under the sun.
        ID2D1RadialGradientBrush* reflection = RadialBrush(
            D2D1::Point2F(kSunX, kHorizonY + 20.0f), D2D1::Point2F(0.0f, 0.0f), 108.0f, 128.0f,
            {{0.00f, D2D1::ColorF(0xFFD99A, 0.34f)},
             {0.45f, D2D1::ColorF(0xFFBD78, 0.14f)},
             {1.00f, D2D1::ColorF(0xFFB870, 0.0f)}});
        if (reflection != nullptr)
        {
            rt->FillEllipse(
                D2D1::Ellipse(D2D1::Point2F(kSunX, kHorizonY + 20.0f), 108.0f, 128.0f),
                reflection);
            reflection->Release();
        }

        // Distant mountain range (backlit by dawn haze).
        static const D2D1_POINT_2F farRidge[] = {
            {0, 416}, {44, 402}, {82, 412}, {122, 365}, {146, 383}, {176, 354},
            {204, 333}, {232, 370}, {266, 388}, {296, 360}, {324, 381}, {358, 369},
            {392, 405}, {424, 394}, {462, 418}, {496, 406}, {532, 421}, {566, 401},
            {600, 413}, {632, 383}, {664, 405}, {706, 368}, {750, 403}, {800, 374},
            {852, 412}, {914, 388}, {970, 420}, {1040, 394}, {1100, 415}, {1160, 390},
            {1180, 402}, {1180, 466}, {0, 466}};
        DrawReflectedRidge(farRidge, 31);
        DrawMountainSilhouette(farRidge, _countof(farRidge), 329.0f, 466.0f,
                               0x438696, 0.86f, 0xE8C59C, 0.68f);
        ID2D1SolidColorBrush* snow = Brush(Ink::Text);
        snow->SetOpacity(0.16f);
        static const D2D1_POINT_2F snowA[] = {
            {204, 333}, {232, 370}, {211, 359}};
        static const D2D1_POINT_2F snowB[] = {
            {204, 333}, {192, 355}, {183, 362}};
        static const D2D1_POINT_2F snowC[] = {
            {632, 383}, {654, 400}, {640, 393}};
        FillPolygon(snowA, 3, snow);
        FillPolygon(snowB, 3, snow);
        FillPolygon(snowC, 3, snow);
        snow->SetOpacity(1.0f);

        // Mid-distance peaks.
        static const D2D1_POINT_2F middleRidge[] = {
            {0, 456}, {32, 440}, {68, 419}, {94, 436}, {118, 426}, {150, 398},
            {176, 419}, {208, 405}, {238, 386}, {268, 416}, {304, 402}, {338, 427},
            {374, 411}, {408, 436}, {448, 417}, {488, 444}, {532, 425}, {570, 447},
            {620, 421}, {666, 443}, {710, 413}, {752, 438}, {802, 415}, {850, 441},
            {905, 422}, {970, 445}, {1040, 419}, {1110, 444}, {1180, 414},
            {1180, 466}, {0, 466}};
        DrawMountainSilhouette(middleRidge, _countof(middleRidge), 386.0f, 466.0f,
                               0x1A5065, 0.96f, 0x0A2638, 0.99f);

        // Soft horizon haze binds the two ridges together.
        ID2D1LinearGradientBrush* mist = LinearBrush(
            D2D1::Point2F(0.0f, kHorizonY - 26.0f), D2D1::Point2F(0.0f, kHorizonY + 30.0f),
            {{0.0f, D2D1::ColorF(0xFFE6C1, 0.0f)},
             {0.45f, D2D1::ColorF(0xFFE6C1, 0.12f)},
             {1.0f, D2D1::ColorF(0xFFE6C1, 0.0f)}});
        if (mist != nullptr)
        {
            rt->FillRectangle(RectF(0.0f, kHorizonY - 26.0f, kWindowWidth, kHorizonY + 30.0f), mist);
            mist->Release();
        }

        // Ripples and warm glints on the lake surface.
        for (int i = 0; i < 20; ++i)
        {
            const float y = kHorizonY + 8.0f + static_cast<float>(i) * 10.5f;
            const float half = 18.0f + static_cast<float>(i) * 2.6f;
            const float offset = std::sin(static_cast<float>(i) * 1.9f) * 14.0f;
            FillTintedEllipse(kSunX + offset, y, half, 1.15f, Ink::Gold,
                              0.28f - static_cast<float>(i) * 0.0105f);
        }
        for (int i = 0; i < 7; ++i)
        {
            const float y = kHorizonY + 24.0f + static_cast<float>(i) * 29.0f;
            StrokeTintedLine(20.0f + static_cast<float>(i) * 37.0f, y,
                             170.0f + static_cast<float>(i) * 61.0f, y,
                             Ink::Text, 0.055f, 1.0f);
            StrokeTintedLine(420.0f + static_cast<float>(i) * 19.0f, y + 11.0f,
                             650.0f + static_cast<float>(i) * 24.0f, y + 11.0f,
                             Ink::Accent, 0.07f, 1.0f);
        }

        // Foreground promontory: dark silhouette ensures legibility of the
        // status area at the lower left.
        static const D2D1_POINT_2F cliff[] = {
            {0, 448}, {32, 442}, {68, 448}, {104, 437}, {142, 442}, {180, 430},
            {218, 441}, {252, 438}, {288, 451}, {320, 468}, {350, 494}, {374, 532},
            {392, 582}, {402, 648}, {412, 720}, {0, 720}};
        DrawMountainSilhouette(cliff, _countof(cliff), 430.0f, 720.0f,
                               0x0D2E3D, 1.0f, 0x04111C, 1.0f);
        DrawPineSilhouette(64.0f, 447.0f, 38.0f, 12.5f);
        DrawPineSilhouette(99.0f, 439.0f, 52.0f, 16.0f);
        DrawPineSilhouette(140.0f, 442.0f, 43.0f, 13.5f);
        DrawPineSilhouette(170.0f, 434.0f, 31.0f, 10.5f);
        static const float rimA[] = {0, 448, 32, 442, 68, 448, 104, 437, 142, 442, 180, 430,
                                     218, 441, 252, 438, 288, 451, 320, 468, 350, 494, 374, 532};
        for (size_t i = 0; i + 3 < _countof(rimA); i += 2)
        {
            StrokeTintedLine(rimA[i], rimA[i + 1], rimA[i + 2], rimA[i + 3],
                             Ink::Gold, 0.15f, 1.15f);
        }

        // Warm motes drifting in the light.
        for (const DawnMote& mote : kDawnMotes)
        {
            const float twinkle = AmbientTwinkle(mote.phase);
            const float alpha = std::clamp(mote.alpha * twinkle, 0.0f, 1.0f);
            ID2D1SolidColorBrush* glow = nullptr;
            if (SUCCEEDED(rt->CreateSolidColorBrush(D2D1::ColorF(mote.color, alpha * 0.16f), &glow)) &&
                glow != nullptr)
            {
                rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(mote.x, mote.y),
                                              mote.radius * 4.2f, mote.radius * 4.2f), glow);
                glow->Release();
            }
            ID2D1SolidColorBrush* core = nullptr;
            if (SUCCEEDED(rt->CreateSolidColorBrush(D2D1::ColorF(mote.color, alpha), &core)) &&
                core != nullptr)
            {
                rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(mote.x, mote.y),
                                              mote.radius, mote.radius), core);
                if (mote.sparkle)
                {
                    rt->DrawLine(D2D1::Point2F(mote.x - mote.radius * 4.2f, mote.y),
                                 D2D1::Point2F(mote.x + mote.radius * 4.2f, mote.y), core, 0.9f);
                    rt->DrawLine(D2D1::Point2F(mote.x, mote.y - mote.radius * 4.2f),
                                 D2D1::Point2F(mote.x, mote.y + mote.radius * 4.2f), core, 0.9f);
                }
                core->Release();
            }
        }

        // Top shade for the floating brand bar.
        ID2D1LinearGradientBrush* topShade = LinearBrush(
            D2D1::Point2F(0.0f, 0.0f), D2D1::Point2F(0.0f, 104.0f),
            {{0.00f, D2D1::ColorF(0x030B15, 0.70f)},
             {0.42f, D2D1::ColorF(0x030B15, 0.30f)},
             {1.00f, D2D1::ColorF(0x030B15, 0.0f)}});
        if (topShade != nullptr)
        {
            rt->FillRectangle(RectF(0.0f, 0.0f, kWindowWidth, 104.0f), topShade);
            topShade->Release();
        }

        // Bottom grounding gradient, tuned to keep the launch console readable.
        ID2D1LinearGradientBrush* bottomShade = LinearBrush(
            D2D1::Point2F(0.0f, 500.0f), D2D1::Point2F(0.0f, kWindowHeight),
            {{0.00f, D2D1::ColorF(0x030B15, 0.0f)},
             {0.30f, D2D1::ColorF(0x030C16, 0.40f)},
             {0.64f, D2D1::ColorF(0x030C16, 0.83f)},
             {0.84f, D2D1::ColorF(0x020A12, 0.96f)},
             {1.00f, D2D1::ColorF(0x02080F, 0.985f)}});
        if (bottomShade != nullptr)
        {
            rt->FillRectangle(RectF(0.0f, 500.0f, kWindowWidth, kWindowHeight), bottomShade);
            bottomShade->Release();
        }

        // Quiet warm bloom behind the frosted sheet.
        ID2D1RadialGradientBrush* bloom = RadialBrush(
            D2D1::Point2F(1010.0f, 110.0f), D2D1::Point2F(0.0f, 0.0f), 300.0f, 210.0f,
            {{0.0f, D2D1::ColorF(0xFFD995, 0.12f)},
             {0.55f, D2D1::ColorF(0xFFD995, 0.035f)},
             {1.0f, D2D1::ColorF(0xFFD995, 0.0f)}});
        if (bloom != nullptr)
        {
            rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(1010.0f, 110.0f), 300.0f, 210.0f), bloom);
            bloom->Release();
        }
    }

    void DrawLauncherBackdrop()
    {
        using namespace layout;
        ID2D1HwndRenderTarget* rt = g_app.renderTarget;
        if (g_app.backdropBitmap == nullptr)
        {
            DrawDawnValleyBackdrop();
            return;
        }

        // Full-bleed Ganyu key art (composited at 2x and embedded as RCDATA).
        rt->DrawBitmap(g_app.backdropBitmap,
                       RectF(0.0f, 0.0f, kWindowWidth, kWindowHeight),
                       1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);

        // Live gilded motes make the otherwise still illustration breathe.
        for (const DawnMote& mote : kGanyuMotes)
        {
            const float twinkle = AmbientTwinkle(mote.phase);
            const float alpha = std::clamp(mote.alpha * twinkle, 0.0f, 1.0f);
            ID2D1SolidColorBrush* glow = nullptr;
            if (SUCCEEDED(rt->CreateSolidColorBrush(D2D1::ColorF(mote.color, alpha * 0.15f), &glow)) &&
                glow != nullptr)
            {
                rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(mote.x, mote.y),
                                              mote.radius * 4.4f, mote.radius * 4.4f), glow);
                glow->Release();
            }
            ID2D1SolidColorBrush* core = nullptr;
            if (SUCCEEDED(rt->CreateSolidColorBrush(D2D1::ColorF(mote.color, alpha), &core)) &&
                core != nullptr)
            {
                rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(mote.x, mote.y),
                                              mote.radius, mote.radius), core);
                if (mote.sparkle)
                {
                    rt->DrawLine(D2D1::Point2F(mote.x - mote.radius * 4.0f, mote.y),
                                 D2D1::Point2F(mote.x + mote.radius * 4.0f, mote.y), core, 0.85f);
                    rt->DrawLine(D2D1::Point2F(mote.x, mote.y - mote.radius * 4.0f),
                                 D2D1::Point2F(mote.x, mote.y + mote.radius * 4.0f), core, 0.85f);
                }
                core->Release();
            }
        }
    }

    void DrawLauncherTitleBar()
    {
        using namespace layout;
        ID2D1HwndRenderTarget* rt = g_app.renderTarget;
        DrawLogo(32.0f, 13.0f, 30.0f);
        DrawFace(L"原神解帧工具", Face::Brand, RectF(74.0f, 10.0f, 188.0f, 46.0f), Brush(Ink::Text));

        const D2D1_RECT_F badge = RectF(190.0f, 16.0f, 250.0f, 40.0f);
        FillRounded(badge, 12.0f, Brush(Ink::GoldWash));
        StrokeRounded(badge, 12.0f, Brush(Ink::GoldWashBorder), 1.0f);
        DrawFace(L"纯净版", Face::Tag, RectF(190.0f, 16.0f, 250.0f, 40.0f), Brush(Ink::Gold));
        DrawFace(kAppVersion, Face::Version, RectF(260.0f, 15.0f, 360.0f, 42.0f), Brush(Ink::Muted));

        // Subtle engine status at the far right of the brand bar.
        const float statusRight = kWindowWidth - 118.0f;
        FillTintedEllipse(statusRight - 130.0f, 28.0f, 2.6f, 2.6f, Ink::Green, 0.88f);
        DrawFace(L"LOCAL ENGINE READY", Face::Eyebrow, RectF(statusRight - 119.0f, 16.0f, statusRight, 40.0f),
                 Brush(Ink::Muted));

        ID2D1SolidColorBrush* hover = Brush(Ink::WindowBtnHover);
        ID2D1SolidColorBrush* hot = Brush(Ink::CloseHover);
        if (g_app.hovered == HitTarget::Minimize)
            FillRounded(RectF(kWindowWidth - 94.0f, 12.0f, kWindowWidth - 62.0f, 44.0f), 16.0f, hover);
        if (g_app.hovered == HitTarget::Close)
            FillRounded(RectF(kWindowWidth - 54.0f, 12.0f, kWindowWidth - 22.0f, 44.0f), 16.0f, hot);
        const D2D1_POINT_2F minA = D2D1::Point2F(kWindowWidth - 86.0f, 28.0f);
        const D2D1_POINT_2F minB = D2D1::Point2F(kWindowWidth - 72.0f, 28.0f);
        rt->DrawLine(minA, minB, Brush(Ink::Soft), 1.4f);
        const float cx = kWindowWidth - 38.0f;
        rt->DrawLine(D2D1::Point2F(cx - 5.5f, 22.5f), D2D1::Point2F(cx + 5.5f, 33.5f),
                     Brush(Ink::Soft), 1.45f, g_app.roundStroke);
        rt->DrawLine(D2D1::Point2F(cx + 5.5f, 22.5f), D2D1::Point2F(cx - 5.5f, 33.5f),
                     Brush(Ink::Soft), 1.45f, g_app.roundStroke);
    }

    void DrawHeroCopy()
    {
        using namespace layout;
        ID2D1HwndRenderTarget* rt = g_app.renderTarget;
        FillRounded(RectF(56.0f, 112.0f, 96.0f, 115.0f), 1.5f, Brush(Ink::Gold));
        DrawFace(L"GENSHIN IMPACT  /  GANYU · CRYO ADEPTUS", Face::Eyebrow,
                 RectF(106.0f, 102.0f, 500.0f, 126.0f), Brush(Ink::Gold));

        ID2D1SolidColorBrush* titleShadow = Brush(Ink::Shadow);
        const float titleShadowBase = titleShadow->GetOpacity();
        titleShadow->SetOpacity(0.55f);
        DrawFace(L"每一帧，", Face::HeroTitle, RectF(57.0f, 143.0f, 300.0f, 211.0f), titleShadow);
        DrawFace(L"皆自由。", Face::HeroTitle, RectF(57.0f, 200.0f, 300.0f, 268.0f), titleShadow);
        titleShadow->SetOpacity(0.32f);
        DrawFace(L"每一帧，", Face::HeroTitle, RectF(55.0f, 140.0f, 298.0f, 208.0f), titleShadow);
        DrawFace(L"皆自由。", Face::HeroTitle, RectF(55.0f, 197.0f, 298.0f, 265.0f), titleShadow);
        titleShadow->SetOpacity(titleShadowBase);
        DrawFace(L"每一帧，", Face::HeroTitle, RectF(54.0f, 138.0f, 297.0f, 206.0f), Brush(Ink::Text));
        DrawFace(L"皆自由。", Face::HeroTitle, RectF(54.0f, 195.0f, 297.0f, 263.0f), Brush(Ink::Gold));

        DrawFace(L"轻量、纯净的原神帧率与画面控制台。", Face::Subtitle,
                 RectF(56.0f, 267.0f, 400.0f, 295.0f), Brush(Ink::Soft));

        struct Pill { const wchar_t* text; float width; Ink dot; };
        const Pill pills[] = {
            {L"自适应引擎", 118.0f, Ink::Accent},
            {L"本地运行", 96.0f, Ink::Green},
            {L"无联网", 84.0f, Ink::Gold},
        };
        float x = 56.0f;
        for (const Pill& pill : pills)
        {
            const D2D1_RECT_F rect = RectF(x, 322.0f, x + pill.width, 354.0f);
            ID2D1SolidColorBrush* glass = nullptr;
            if (SUCCEEDED(rt->CreateSolidColorBrush(D2D1::ColorF(0x071827, 0.50f), &glass)) &&
                glass != nullptr)
            {
                FillRounded(rect, 16.0f, glass);
                glass->Release();
            }
            StrokeRounded(rect, 16.0f, Brush(Ink::SoftBorder), 1.0f);
            FillTintedEllipse(x + 20.0f, 338.0f, 2.5f, 2.5f, pill.dot, 0.98f);
            DrawFace(pill.text, Face::Tag, RectF(x + 29.0f, 322.0f, x + pill.width - 4.0f, 354.0f),
                     Brush(Ink::Soft));
            x += pill.width + 10.0f;
        }
    }

    void DrawFieldChrome(const D2D1_RECT_F& rect, float radius, bool highlighted)
    {
        FillRounded(rect, radius, Brush(Ink::Field));
        ID2D1LinearGradientBrush* sheen = LinearBrush(
            D2D1::Point2F(0.0f, rect.top), D2D1::Point2F(0.0f, rect.bottom),
            {{0.0f, D2D1::ColorF(0x000000, 0.16f)},
             {0.38f, D2D1::ColorF(0xFFFFFF, 0.0f)},
             {1.0f, D2D1::ColorF(0xFFFFFF, 0.028f)}});
        if (sheen != nullptr)
        {
            FillRounded(rect, radius, sheen);
            sheen->Release();
        }
        StrokeRounded(rect, radius, Brush(highlighted ? Ink::ChipBorderActive : Ink::SoftBorder),
                      1.0f);
    }

    void DrawSwitch(float left, float centerY, float amount, float opacity = 1.0f)
    {
        const float width = 46.0f;
        const float height = 26.0f;
        const float top = centerY - height * 0.5f;
        const D2D1_RECT_F track = RectF(left, top, left + width, top + height);
        ID2D1SolidColorBrush* off = Brush(Ink::ToggleOff);
        const float offBase = off->GetOpacity();
        off->SetOpacity(offBase * opacity);
        FillRounded(track, height * 0.5f, off);
        off->SetOpacity(offBase);
        if (amount > 0.001f)
        {
            ID2D1LinearGradientBrush* on = LinearBrush(
                D2D1::Point2F(left, top), D2D1::Point2F(left + width, top + 4.0f),
                {{0.0f, D2D1::ColorF(0x45DED0, amount * opacity)},
                 {1.0f, D2D1::ColorF(0x58B6F2, amount * opacity)}});
            if (on != nullptr)
            {
                FillRounded(track, height * 0.5f, on);
                on->Release();
            }
            ID2D1RadialGradientBrush* halo = RadialBrush(
                D2D1::Point2F(left + width - 13.0f, centerY), D2D1::Point2F(0.0f, 0.0f), 18.0f, 18.0f,
                {{0.0f, D2D1::ColorF(0x7FE7D9, 0.40f * amount * opacity)},
                 {1.0f, D2D1::ColorF(0x7FE7D9, 0.0f)}});
            if (halo != nullptr)
            {
                g_app.renderTarget->FillEllipse(
                    D2D1::Ellipse(D2D1::Point2F(left + width - 13.0f, centerY), 18.0f, 18.0f), halo);
                halo->Release();
            }
        }
        const float knobX = left + 13.0f + amount * 20.0f;
        ID2D1SolidColorBrush* knob = Brush(amount > 0.5f ? Ink::Text : Ink::ToggleKnobOff);
        const float knobBase = knob->GetOpacity();
        knob->SetOpacity(opacity);
        g_app.renderTarget->FillEllipse(
            D2D1::Ellipse(D2D1::Point2F(knobX, centerY), 9.0f, 9.0f), knob);
        knob->SetOpacity(knobBase);
    }

    void DrawStatusPill(const D2D1_RECT_F& rect, const wchar_t* text, bool active)
    {
        FillRounded(rect, 12.0f, Brush(active ? Ink::AccentWash : Ink::SoftFill));
        StrokeRounded(rect, 12.0f, Brush(active ? Ink::AccentWashBorder : Ink::SoftBorder), 1.0f);
        DrawFace(text, Face::TagSemi, rect, Brush(active ? Ink::Accent : Ink::Muted));
    }

    void DrawFeatureRow(HitTarget target, float rowTop, float /*rowBottom*/, float switchCenterY,
                        float amount, const wchar_t* title, const wchar_t* description,
                        const wchar_t* activeTag, const wchar_t* inactiveTag, bool enabled)
    {
        using namespace layout;
        const float alpha = enabled ? 1.0f : 0.42f;
        if (g_app.hovered == target && enabled)
        {
            ID2D1SolidColorBrush* wash = Brush(Ink::SoftFill);
            wash->SetOpacity(0.55f);
            FillRounded(TargetRect(target), 15.0f, wash);
            wash->SetOpacity(1.0f);
        }
        DrawSwitch(kToggleLeft, switchCenterY, amount, alpha);
        ID2D1SolidColorBrush* text = Brush(enabled ? Ink::Text : Ink::DisabledText);
        text->SetOpacity(enabled ? 1.0f : 0.85f);
        DrawFace(title, Face::Label, RectF(776.0f, rowTop + 7.0f, 1015.0f, rowTop + 30.0f), text);
        ID2D1SolidColorBrush* sub = Brush(enabled ? Ink::Muted : Ink::DisabledText);
        sub->SetOpacity(enabled ? 0.94f : 0.62f);
        DrawFace(description, Face::TagLeft, RectF(776.0f, rowTop + 29.0f, 1038.0f, rowTop + 51.0f), sub);
        sub->SetOpacity(1.0f);
        text->SetOpacity(1.0f);
        DrawStatusPill(RectF(1050.0f, rowTop + 8.0f, 1116.0f, rowTop + 32.0f),
                       amount > 0.5f ? activeTag : inactiveTag, enabled && amount > 0.5f);
    }

    void DrawSettingsSheet()
    {
        using namespace layout;
        ID2D1HwndRenderTarget* rt = g_app.renderTarget;
        const D2D1_RECT_F panel = RectF(kPanelX, kPanelY, kPanelX + kPanelWidth, kPanelY + kPanelHeight);

        // Deep, soft drop shadow makes the sheet float above the lake.
        ID2D1SolidColorBrush* shadow = Brush(Ink::Shadow);
        const float shadowBase = shadow->GetOpacity();
        shadow->SetOpacity(0.54f);
        FillRounded(RectF(kPanelX + 5.0f, kPanelY + 16.0f, kPanelX + kPanelWidth + 5.0f,
                          kPanelY + kPanelHeight + 16.0f), 30.0f, shadow);
        shadow->SetOpacity(shadowBase);

        ID2D1LinearGradientBrush* glass = LinearBrush(
            D2D1::Point2F(kPanelX, kPanelY), D2D1::Point2F(kPanelX + kPanelWidth * 0.7f, kPanelY + kPanelHeight),
            {{0.00f, D2D1::ColorF(0x0B2537, 0.93f)},
             {0.35f, D2D1::ColorF(0x0A1F30, 0.91f)},
             {0.72f, D2D1::ColorF(0x081927, 0.93f)},
             {1.00f, D2D1::ColorF(0x061521, 0.95f)}});
        if (glass != nullptr)
        {
            FillRounded(panel, 26.0f, glass);
            glass->Release();
        }
        ID2D1LinearGradientBrush* sheen = LinearBrush(
            D2D1::Point2F(kPanelX, kPanelY), D2D1::Point2F(kPanelX + 80.0f, kPanelY + kPanelHeight),
            {{0.00f, D2D1::ColorF(0xFFFFFF, 0.085f)},
             {0.22f, D2D1::ColorF(0xFFFFFF, 0.025f)},
             {0.60f, D2D1::ColorF(0xFFFFFF, 0.0f)},
             {1.00f, D2D1::ColorF(0xB9DEFF, 0.025f)}});
        if (sheen != nullptr)
        {
            FillRounded(panel, 26.0f, sheen);
            sheen->Release();
        }
        StrokeRounded(RectF(kPanelX + 0.5f, kPanelY + 0.5f, kPanelX + kPanelWidth - 0.5f,
                            kPanelY + kPanelHeight - 0.5f), 26.0f, Brush(Ink::CardBorder), 1.0f);
        DrawEdgeHighlight(kPanelX + 46.0f, kPanelX + kPanelWidth - 46.0f, kPanelY + 1.0f, 0xFFF0D2, 0.50f);

        // Header.
        FillRounded(RectF(708.0f, 109.0f, 711.5f, 128.0f), 1.75f, Brush(Ink::Gold));
        DrawFace(L"启动设置", Face::Section, RectF(720.0f, 99.0f, 900.0f, 132.0f), Brush(Ink::Text));
        DrawFace(L"修改后需重启游戏", Face::SmallRight, RectF(904.0f, 99.0f, 1116.0f, 132.0f), Brush(Ink::Muted));
        StrokeTintedLine(708.0f, 142.0f, 1116.0f, 142.0f, Ink::Text, 0.10f, 1.0f);

        // Target frame-rate field and presets.
        DrawFace(L"目标帧率", Face::Label, RectF(708.0f, 154.0f, 840.0f, 178.0f), Brush(Ink::Text));
        DrawFace(L"30 – 1000 FPS · 可选择档位或直接输入", Face::Small,
                 RectF(708.0f, 176.0f, 1000.0f, 195.0f), Brush(Ink::Muted));
        DrawFieldChrome(RectF(kFpsFieldX, kFpsFieldY, kFpsFieldX + kFpsFieldWidth,
                              kFpsFieldY + kFpsFieldHeight), 16.0f, false);
        DrawFace(L"FPS", Face::Section, RectF(872.0f, 208.0f, 960.0f, 238.0f), Brush(Ink::Gold));
        DrawFace(L"TARGET FRAME RATE", Face::Eyebrow, RectF(873.0f, 235.0f, 1065.0f, 255.0f),
                 Brush(Ink::Faint));

        for (size_t i = 0; i < _countof(kPresetValues); ++i)
        {
            const float left = kChipStartX + static_cast<float>(i) * (kChipWidth + kChipGap);
            const D2D1_RECT_F rect = RectF(left, kChipY, left + kChipWidth, kChipY + kChipHeight);
            const bool selected = g_app.targetFps == kPresetValues[i];
            const bool hovered = !g_app.busy && g_app.hovered == kPresetTargets[i];
            ID2D1Brush* fill = Brush(selected ? Ink::GoldWash : (hovered ? Ink::ChipHover : Ink::Chip));
            if (!g_app.busy || selected)
                FillRounded(rect, 11.0f, fill);
            StrokeRounded(rect, 11.0f, Brush(selected ? Ink::ChipBorderActive : Ink::ChipBorder), 1.0f);
            DrawFace(std::to_wstring(kPresetValues[i]).c_str(), Face::Chip,
                     RectF(left, kChipY - 1.0f, left + kChipWidth, kChipY + kChipHeight),
                     Brush(g_app.busy ? Ink::DisabledText : (selected ? Ink::Gold : Ink::Soft)));
        }
        StrokeTintedLine(708.0f, 319.0f, 1116.0f, 319.0f, Ink::Text, 0.085f, 1.0f);

        DrawFeatureRow(HitTarget::Vsync, kVsyncRowTop, kVsyncRowBottom, 354.0f,
                       g_app.toggleT, L"关闭垂直同步",
                       L"解除显示器刷新率对帧率的封顶限制",
                       L"推荐", g_app.disableVsync ? L"已关闭" : L"保持开启", !g_app.busy);
        StrokeTintedLine(708.0f, 394.0f, 1116.0f, 394.0f, Ink::Text, 0.075f, 1.0f);
        DrawFeatureRow(HitTarget::Fog, kFogRowTop, kFogRowBottom, 426.0f,
                       g_app.fogToggleT, L"禁用雾气效果",
                       L"跳过常规场景雾气，减少遮挡与渲染开销",
                       L"默认开启", g_app.disableFog ? L"已恢复" : L"保持原样", !g_app.busy);
        StrokeTintedLine(708.0f, 466.0f, 1116.0f, 466.0f, Ink::Text, 0.10f, 1.0f);

        // Executable path.
        DrawFace(L"游戏程序", Face::Label, RectF(708.0f, 480.0f, 840.0f, 503.0f), Brush(Ink::Text));
        DrawFace(L"自动适配 · 国服 / 国际服", Face::SmallRight, RectF(860.0f, 480.0f, 1116.0f, 503.0f),
                 Brush(Ink::Muted));
        DrawFieldChrome(RectF(kPathFieldX, kPathFieldY, kPathFieldX + kPathFieldWidth,
                              kPathFieldY + kPathFieldHeight), 14.0f, false);
        const D2D1_RECT_F browse = RectF(kBrowseX, kBrowseY, kBrowseX + kBrowseWidth, kBrowseY + kBrowseHeight);
        const bool browseHover = !g_app.busy && g_app.hovered == HitTarget::Browse;
        FillRounded(browse, 14.0f, Brush(g_app.busy ? Ink::SoftFill : (browseHover ? Ink::AccentWash : Ink::ButtonSecondary)));
        StrokeRounded(browse, 14.0f, Brush(browseHover ? Ink::AccentWashBorder : Ink::SoftBorder), 1.0f);
        DrawFace(L"浏览", Face::ButtonSmall, RectF(kBrowseX, kBrowseY - 1.0f, kBrowseX + kBrowseWidth,
                                                  kBrowseY + kBrowseHeight),
                 Brush(g_app.busy ? Ink::DisabledText : Ink::Text));
        DrawFace(L"启动前自动定位功能入口 · 兼容原神 7.3 及后续版本", Face::Tiny,
                 RectF(708.0f, 565.0f, 1116.0f, 585.0f), Brush(Ink::Muted));
        (void)rt;
    }

    void DrawLaunchConsole()
    {
        using namespace layout;
        ID2D1HwndRenderTarget* rt = g_app.renderTarget;

        // ---- Secondary: inject into an already running instance ----
        const D2D1_RECT_F inject = RectF(kInjectX, kInjectY, kInjectX + kInjectWidth, kInjectY + kInjectHeight);
        const bool injectHover = !g_app.busy && g_app.hovered == HitTarget::Inject;
        const bool injectDown = !g_app.busy && g_app.pressed == HitTarget::Inject;
        ID2D1LinearGradientBrush* injectFill = injectDown
            ? LinearBrush(D2D1::Point2F(0.0f, inject.top), D2D1::Point2F(0.0f, inject.bottom),
                          {{0.0f, D2D1::ColorF(0x0B1D2C, 0.86f)}, {1.0f, D2D1::ColorF(0x0E2838, 0.78f)}})
            : LinearBrush(D2D1::Point2F(0.0f, inject.top), D2D1::Point2F(0.0f, inject.bottom),
                          {{0.0f, D2D1::ColorF(0xFFFFFF, g_app.busy ? 0.035f : (injectHover ? 0.145f : 0.085f))},
                           {1.0f, D2D1::ColorF(0xFFFFFF, g_app.busy ? 0.02f : (injectHover ? 0.075f : 0.045f))}});
        if (injectFill != nullptr)
        {
            FillRounded(inject, 17.0f, injectFill);
            injectFill->Release();
        }
        StrokeRounded(inject, 17.0f, Brush(injectHover ? Ink::AccentWashBorder : Ink::ButtonSecondaryBorder), 1.0f);
        DrawInjectGlyph(kInjectX + 31.0f, kInjectY + kInjectHeight * 0.5f,
                        Brush(g_app.busy ? Ink::DisabledText : Ink::Gold));
        DrawFace(L"注入已运行的游戏", Face::Button,
                 RectF(kInjectX + 54.0f, kInjectY - 1.0f, kInjectX + kInjectWidth - 14.0f, kInjectY + kInjectHeight),
                 Brush(g_app.busy ? Ink::DisabledText : Ink::Soft));

        // ---- Primary: official-launcher-style golden action ----
        const D2D1_RECT_F launch = RectF(kLaunchX, kLaunchY, kLaunchX + kLaunchWidth, kLaunchY + kLaunchHeight);
        const float hoverT = std::clamp(g_app.launchHoverT, 0.0f, 1.0f);
        const bool down = !g_app.busy && g_app.pressed == HitTarget::Launch;
        if (!g_app.busy && hoverT > 0.01f)
        {
            ID2D1RadialGradientBrush* glow = RadialBrush(
                D2D1::Point2F(kLaunchX + kLaunchWidth * 0.5f, kLaunchY + kLaunchHeight * 0.65f),
                D2D1::Point2F(0.0f, 0.0f), kLaunchWidth * 0.65f, kLaunchHeight * 1.45f,
                {{0.0f, D2D1::ColorF(0xFFD982, 0.38f * hoverT)},
                 {0.50f, D2D1::ColorF(0xF6B75E, 0.16f * hoverT)},
                 {1.0f, D2D1::ColorF(0xEBA553, 0.0f)}});
            if (glow != nullptr)
            {
                rt->FillEllipse(D2D1::Ellipse(
                    D2D1::Point2F(kLaunchX + kLaunchWidth * 0.5f, kLaunchY + kLaunchHeight * 0.65f),
                    kLaunchWidth * 0.65f, kLaunchHeight * 1.45f), glow);
                glow->Release();
            }
        }
        ID2D1SolidColorBrush* launchShadow = Brush(Ink::Shadow);
        const float launchShadowBase = launchShadow->GetOpacity();
        launchShadow->SetOpacity(0.50f);
        FillRounded(RectF(kLaunchX + 1.0f, kLaunchY + 7.0f, kLaunchX + kLaunchWidth + 1.0f,
                          kLaunchY + kLaunchHeight + 7.0f), 21.0f, launchShadow);
        launchShadow->SetOpacity(launchShadowBase);

        D2D1_COLOR_F topColor;
        D2D1_COLOR_F bottomColor;
        if (g_app.busy)
        {
            topColor = D2D1::ColorF(0x34485A, 1.0f);
            bottomColor = D2D1::ColorF(0x253545, 1.0f);
        }
        else if (down)
        {
            topColor = MixRgb(0xF2CF80, 0xE8B657, hoverT);
            bottomColor = MixRgb(0xE0AE4D, 0xCF9A3F, hoverT);
        }
        else
        {
            topColor = MixRgb(0xFFE8A6, 0xFFF1BE, hoverT);
            bottomColor = MixRgb(0xF2C15D, 0xFFD77B, hoverT);
        }
        ID2D1LinearGradientBrush* launchFill = LinearBrush(
            D2D1::Point2F(0.0f, launch.top), D2D1::Point2F(0.0f, launch.bottom),
            {{0.00f, topColor}, {0.50f, topColor}, {1.00f, bottomColor}});
        if (launchFill != nullptr)
        {
            FillRounded(launch, 21.0f, launchFill);
            launchFill->Release();
        }
        if (!g_app.busy)
        {
            DrawEdgeHighlight(kLaunchX + 28.0f, kLaunchX + kLaunchWidth - 28.0f, kLaunchY + 1.2f,
                              0xFFFFF5, 0.70f);
            StrokeRounded(RectF(kLaunchX + 0.8f, kLaunchY + 0.8f, kLaunchX + kLaunchWidth - 0.8f,
                                kLaunchY + kLaunchHeight - 0.8f), 21.0f,
                          Brush(Ink::GoldWashBorder), 0.9f);
        }
        else
        {
            StrokeRounded(RectF(kLaunchX + 0.8f, kLaunchY + 0.8f, kLaunchX + kLaunchWidth - 0.8f,
                                kLaunchY + kLaunchHeight - 0.8f), 21.0f, Brush(Ink::ButtonSecondaryBorder), 1.0f);
        }

        DrawPlayGlyph(kLaunchX + 37.0f, kLaunchY + kLaunchHeight * 0.5f,
                      Brush(g_app.busy ? Ink::DisabledText : Ink::OnAccentSoft),
                      Brush(g_app.busy ? Ink::DisabledText : Ink::OnAccent));
        DrawFace(L"开始游戏", Face::Button,
                 RectF(kLaunchX + 68.0f, kLaunchY + 7.0f, kLaunchX + kLaunchWidth - 16.0f, kLaunchY + 36.0f),
                 Brush(g_app.busy ? Ink::DisabledText : Ink::OnAccent));
        DrawFace(L"自动注入并应用当前设置", Face::TagLeft,
                 RectF(kLaunchX + 69.0f, kLaunchY + 34.0f, kLaunchX + kLaunchWidth - 16.0f, kLaunchY + 54.0f),
                 Brush(g_app.busy ? Ink::DisabledText : Ink::OnAccentMuted));
    }

    void DrawFooterConsole()
    {
        using namespace layout;
        ID2D1HwndRenderTarget* rt = g_app.renderTarget;
        Ink statusInk = Ink::Accent;
        switch (g_app.statusKind)
        {
        case StatusKind::Busy: statusInk = Ink::Accent; break;
        case StatusKind::Success: statusInk = Ink::Green; break;
        case StatusKind::Error: statusInk = Ink::Red; break;
        default: statusInk = Ink::Accent; break;
        }
        const float dotX = 61.0f;
        const float dotY = 640.0f;
        if (g_app.busy)
        {
            StrokeArc(dotX, dotY, 5.4f, 0.0f, 360.0f, Brush(Ink::Accent), 1.5f);
            const float spin = static_cast<float>((GetTickCount64() / 2ULL) % 360ULL);
            StrokeArc(dotX, dotY, 5.4f, spin, 108.0f, Brush(Ink::Gold), 1.8f);
        }
        else
        {
            FillTintedEllipse(dotX, dotY, 5.0f, 5.0f, statusInk, 0.16f);
            FillTintedEllipse(dotX, dotY, 2.5f, 2.5f, statusInk, 0.98f);
        }
        ID2D1SolidColorBrush* status = Brush(Ink::Text);
        status->SetOpacity(0.94f);
        DrawFace(g_app.statusText.c_str(), Face::Status,
                 RectF(76.0f, kStatusY, kStatusX + kStatusWidth, kStatusY + 28.0f), status);
        status->SetOpacity(1.0f);

        const std::wstring configLine = L"配置与日志：" + g_app.dataDirectory;
        DrawFace(configLine.c_str(), Face::Tiny, RectF(56.0f, 653.0f, 600.0f, 671.0f), Brush(Ink::Faint));
        DrawFace(L"支持原神 7.3 国服 / 国际服 · 第三方 DLL 注入存在账号与稳定性风险，请自行评估并遵守游戏条款。",
                 Face::Risk, RectF(56.0f, 675.0f, 600.0f, 694.0f), Brush(Ink::Faint));
        (void)rt;
    }

    void Render()
    {
        if (!EnsureRenderTarget())
            return;
        ID2D1HwndRenderTarget* rt = g_app.renderTarget;
        rt->BeginDraw();
        rt->SetTransform(D2D1::Matrix3x2F::Identity());
        rt->Clear(D2D1::ColorF(0x06111D));
        DrawLauncherBackdrop();
        DrawLauncherTitleBar();
        DrawHeroCopy();
        DrawSettingsSheet();
        DrawLaunchConsole();
        DrawFooterConsole();
        StrokeRounded(RectF(0.5f, 0.5f, layout::kWindowWidth - 0.5f, layout::kWindowHeight - 0.5f),
                      22.0f, Brush(Ink::CardBorder), 1.0f);
        DrawEdgeHighlight(40.0f, layout::kWindowWidth - 40.0f, 0.9f, 0xFFE8C3, 0.34f);
        const HRESULT hr = rt->EndDraw();
        if (hr == D2DERR_RECREATE_TARGET)
        {
            DiscardDeviceResources();
            InvalidateRect(g_app.window, nullptr, FALSE);
        }
    }

    // ---------- Native edit controls and DPI layout ----------

    void ApplyDpiResources()
    {
        if (g_app.fpsFont != nullptr)
        {
            DeleteObject(g_app.fpsFont);
            g_app.fpsFont = nullptr;
        }
        if (g_app.pathFont != nullptr)
        {
            DeleteObject(g_app.pathFont);
            g_app.pathFont = nullptr;
        }
        g_app.fpsFont = CreateFontW(
            -Px(38.0f), 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
            DEFAULT_PITCH | FF_SWISS, L"Bahnschrift");
        g_app.pathFont = CreateFontW(
            -Px(13.0f), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
            DEFAULT_PITCH | FF_SWISS, L"Microsoft YaHei UI");

        if (g_app.fpsEdit != nullptr)
            SendMessageW(g_app.fpsEdit, WM_SETFONT, reinterpret_cast<WPARAM>(g_app.fpsFont), TRUE);
        if (g_app.pathEdit != nullptr)
            SendMessageW(g_app.pathEdit, WM_SETFONT, reinterpret_cast<WPARAM>(g_app.pathFont), TRUE);

        if (g_app.fpsEdit != nullptr)
        {
            SetWindowPos(g_app.fpsEdit, nullptr, Px(layout::kFpsFieldX + 8.0f),
                         Px(layout::kFpsFieldY + 5.0f), Px(layout::kFpsFieldWidth - 16.0f),
                         Px(layout::kFpsFieldHeight - 10.0f),
                         SWP_NOZORDER | SWP_NOACTIVATE);
        }
        if (g_app.pathEdit != nullptr)
        {
            SetWindowPos(g_app.pathEdit, nullptr, Px(layout::kPathFieldX + 14.0f),
                         Px(layout::kPathFieldY + 8.0f), Px(layout::kPathFieldWidth - 28.0f),
                         Px(layout::kPathFieldHeight - 14.0f),
                         SWP_NOZORDER | SWP_NOACTIVATE);
        }

        if (g_app.renderTarget != nullptr)
        {
            g_app.renderTarget->SetDpi(static_cast<float>(g_app.dpi),
                                       static_cast<float>(g_app.dpi));
        }
    }

    void ApplyClassicWindowRegion()
    {
        if (g_app.window == nullptr || !g_app.useClassicRegion)
            return;
        RECT rect = {};
        GetWindowRect(g_app.window, &rect);
        const int width = rect.right - rect.left;
        const int height = rect.bottom - rect.top;
        if (width <= 0 || height <= 0)
            return;
        const int radius = Px(20.0f);
        HRGN region = CreateRoundRectRgn(0, 0, width + 1, height + 1, radius * 2, radius * 2);
        if (region != nullptr && SetWindowRgn(g_app.window, region, TRUE) == 0)
            DeleteObject(region);
    }

    LRESULT CALLBACK FpsEditProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam);

    LRESULT CALLBACK PathEditProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam);

    void CreateNativeControls()
    {
        g_app.fpsEdit = CreateWindowExW(
            0, L"EDIT", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_NUMBER | ES_CENTER |
                                 ES_AUTOHSCROLL,
            0, 0, 10, 10, g_app.window, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdFps)),
            g_app.instance, nullptr);
        g_app.pathEdit = CreateWindowExW(
            0, L"EDIT", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
            0, 0, 10, 10, g_app.window, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdPath)),
            g_app.instance, nullptr);

        if (g_app.fpsEdit != nullptr)
        {
            SendMessageW(g_app.fpsEdit, EM_SETLIMITTEXT, 4, 0);
            g_app.fpsEditOldProc = reinterpret_cast<WNDPROC>(SetWindowLongPtrW(
                g_app.fpsEdit, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(FpsEditProc)));
        }
        if (g_app.pathEdit != nullptr)
        {
            g_app.pathEditOldProc = reinterpret_cast<WNDPROC>(SetWindowLongPtrW(
                g_app.pathEdit, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(PathEditProc)));
        }
    }

    // ---------- Persistent settings and game path discovery ----------

    bool LoadSettingsFromDisk()
    {
        // The packaged INI is a first-run template. Once the user saves a
        // choice, the durable copy in LocalAppData takes precedence.
        const std::wstring templateIni = TemplateIniPath();
        const std::wstring& ini =
            FileExists(g_app.runtimeIniPath) ? g_app.runtimeIniPath : templateIni;
        wchar_t path[32768] = {};
        GetPrivateProfileStringW(L"Game", L"Path", L"", path, _countof(path), ini.c_str());
        std::wstring trimmedPath = Trim(path);
        if (!trimmedPath.empty() && FileExists(trimmedPath))
            SetWindowTextW(g_app.pathEdit, trimmedPath.c_str());

        const int fps = frameunlock::ClampTargetFps(GetPrivateProfileIntW(
            L"Frame", L"Fps", frameunlock::kDefaultTargetFps, ini.c_str()));
        SetWindowTextW(g_app.fpsEdit, std::to_wstring(fps).c_str());

        const bool disableVsync = GetPrivateProfileIntW(L"Frame", L"DisableVSync", 1,
                                                        ini.c_str()) != 0;
        const bool disableFog = GetPrivateProfileIntW(L"Visual", L"DisableFog", 1,
                                                      ini.c_str()) != 0;
        g_app.disableVsync = disableVsync;
        g_app.disableFog = disableFog;
        g_app.targetFps = fps;
        g_app.displayedFps = static_cast<float>(fps);
        g_app.toggleT = disableVsync ? 1.0f : 0.0f;
        g_app.fogToggleT = disableFog ? 1.0f : 0.0f;
        return true;
    }

    void TryKnownGamePaths()
    {
        if (!GetText(g_app.pathEdit).empty())
            return;

        std::vector<std::wstring> candidates;
        auto addFrom = [&](const wchar_t* root) {
            if (root == nullptr || *root == L'\0')
                return;
            const std::wstring base(root);
            candidates.push_back(base + L"\\Genshin Impact\\Genshin Impact Game\\YuanShen.exe");
            candidates.push_back(base + L"\\Genshin Impact\\Genshin Impact Game\\GenshinImpact.exe");
            candidates.push_back(base + L"\\miHoYo Launcher\\games\\Genshin Impact Game\\YuanShen.exe");
        };

        wchar_t programFiles[MAX_PATH] = {};
        wchar_t programFilesX86[MAX_PATH] = {};
        GetEnvironmentVariableW(L"ProgramFiles", programFiles, _countof(programFiles));
        GetEnvironmentVariableW(L"ProgramFiles(x86)", programFilesX86,
                                _countof(programFilesX86));
        addFrom(programFiles);
        addFrom(programFilesX86);
        candidates.push_back(L"D:\\Bin\\miHoYo Launcher\\games\\Genshin Impact Game\\YuanShen.exe");
        candidates.push_back(L"C:\\Program Files\\Genshin Impact\\Genshin Impact Game\\YuanShen.exe");
        candidates.push_back(L"D:\\Genshin Impact\\Genshin Impact Game\\YuanShen.exe");
        candidates.push_back(L"D:\\Genshin Impact\\Genshin Impact Game\\GenshinImpact.exe");

        for (const auto& candidate : candidates)
        {
            if (FileExists(candidate))
            {
                SetWindowTextW(g_app.pathEdit, candidate.c_str());
                return;
            }
        }
    }

    bool SaveSettings()
    {
        const std::wstring& ini = g_app.runtimeIniPath;
        int fps = 0;
        if (!ParseFps(GetText(g_app.fpsEdit), fps))
        {
            ShowError(L"目标帧率必须是 30 到 1000 之间的整数。");
            SetFocus(g_app.fpsEdit);
            return false;
        }
        const std::wstring path = Trim(GetText(g_app.pathEdit));
        const bool disableVsync = g_app.disableVsync;
        const bool disableFog = g_app.disableFog;

        const std::wstring fpsText = std::to_wstring(fps);
        const wchar_t* vsyncText = disableVsync ? L"1" : L"0";
        const wchar_t* fogText = disableFog ? L"1" : L"0";
        if (!frameunlock::EnsureDirectoryTree(g_app.dataDirectory))
        {
            ShowError(L"无法创建配置目录：\n" + g_app.dataDirectory + L"\n\n" +
                      frameunlock::FormatWin32Error(GetLastError()));
            return false;
        }

        // Profile-string writes are durable without the unreliable explicit
        // nullptr flush call that caused the v1.0.1 error-code-2 regression.
        const BOOL ok =
            WritePrivateProfileStringW(L"Frame", L"Fps", fpsText.c_str(), ini.c_str()) &&
            WritePrivateProfileStringW(L"Frame", L"DisableVSync", vsyncText, ini.c_str()) &&
            WritePrivateProfileStringW(L"Visual", L"DisableFog", fogText, ini.c_str()) &&
            WritePrivateProfileStringW(L"Game", L"Path", path.c_str(), ini.c_str());
        if (!ok)
        {
            ShowError(L"无法写入配置文件：\n" + ini + L"\n\n" +
                      frameunlock::FormatWin32Error(GetLastError()) +
                      L"\n请检查当前用户对配置目录的写入权限。");
            return false;
        }
        return true;
    }

    bool ReadInputs(int& fps, std::wstring& gamePath, bool& disableVsync)
    {
        if (!ParseFps(GetText(g_app.fpsEdit), fps))
        {
            ShowError(L"目标帧率必须是 30 到 1000 之间的整数。");
            SetFocus(g_app.fpsEdit);
            return false;
        }
        gamePath = Trim(GetText(g_app.pathEdit));
        if (gamePath.empty())
        {
            ShowError(L"请先选择 YuanShen.exe 或 GenshinImpact.exe。");
            SetFocus(g_app.pathEdit);
            return false;
        }
        if (!FileExists(gamePath))
        {
            ShowError(L"找不到游戏程序：\n" + gamePath);
            SetFocus(g_app.pathEdit);
            return false;
        }
        disableVsync = g_app.disableVsync;
        return true;
    }

    struct GameValidationInfo
    {
        bool supportsVsync = false;
        bool supportsFog = false;
        std::wstring edition;
        std::wstring matchLabel;

        std::wstring Summary() const
        {
            return edition + L" · " + matchLabel;
        }
    };

    bool ValidateGameFile(const std::wstring& path, GameValidationInfo& validation,
                          std::wstring& error)
    {
        const size_t separator = path.find_last_of(L"\\/");
        const std::wstring fileName =
            separator == std::wstring::npos ? path : path.substr(separator + 1);
        if (_wcsicmp(fileName.c_str(), L"YuanShen.exe") == 0)
            validation.edition = L"国服";
        else if (_wcsicmp(fileName.c_str(), L"GenshinImpact.exe") == 0)
            validation.edition = L"国际服";
        else
        {
            error = L"请选择原神游戏主程序：\n\n"
                    L"  - 国服：YuanShen.exe\n"
                    L"  - 国际服：GenshinImpact.exe";
            return false;
        }

        std::string sha256;
        DWORD hashError = ERROR_SUCCESS;
        if (!frameunlock::ComputeFileSha256(path.c_str(), sha256, hashError))
        {
            error = L"无法读取游戏程序进行版本校验：\n" + path + L"\n\n" +
                    frameunlock::FormatWin32Error(hashError);
            return false;
        }

        // Known builds keep their byte-exact fast path. Any other build is
        // fingerprinted structurally at launch time, so a game update does not
        // require the tool to whitelist its new hash or version number.
        const frameunlock::GameProfile* profile = frameunlock::FindProfileByHash(sha256);
        if (profile != nullptr && _wcsicmp(profile->exeName, fileName.c_str()) == 0)
        {
            validation.supportsVsync = true;
            validation.supportsFog = true;
            validation.matchLabel = L"精确匹配 7.3";
            return true;
        }

        frameunlock::AdaptiveTargets targets;
        if (!frameunlock::ResolveAdaptiveFromFile(path.c_str(), targets))
        {
            error = L"这个版本暂时无法自动适配。\n\n" + targets.diagnostic +
                    L"\n\n请确认选择的是完整的游戏主程序，而不是启动器或更新程序。"
                    L"如果游戏刚进行了大规模引擎升级，需要等工具更新特征规则。";
            return false;
        }

        validation.supportsVsync = targets.supportsVsync;
        validation.supportsFog = targets.supportsFog;
        validation.matchLabel = targets.supportsFog
                                    ? L"自适应结构匹配"
                                    : L"自适应结构匹配 · 雾气规则未匹配，将保持原样";
        return true;
    }

    // ---------- Game process actions ----------

    DWORD FindRunningGameProcess()
    {
        const HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
        if (snapshot == INVALID_HANDLE_VALUE)
            return 0;
        DWORD pid = 0;
        PROCESSENTRY32W entry = {};
        entry.dwSize = sizeof(entry);
        if (Process32FirstW(snapshot, &entry))
        {
            do
            {
                if (_wcsicmp(entry.szExeFile, L"YuanShen.exe") == 0 ||
                    _wcsicmp(entry.szExeFile, L"GenshinImpact.exe") == 0)
                {
                    pid = entry.th32ProcessID;
                    break;
                }
            } while (Process32NextW(snapshot, &entry));
        }
        CloseHandle(snapshot);
        return pid;
    }

    bool IsCoreModuleLoaded(DWORD pid)
    {
        const HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE, pid);
        if (snapshot == INVALID_HANDLE_VALUE)
            return false;

        MODULEENTRY32W entry = {};
        entry.dwSize = sizeof(entry);
        bool loaded = false;
        if (Module32FirstW(snapshot, &entry))
        {
            do
            {
                if (_wcsicmp(entry.szModule, L"FrameUnlockCore.dll") == 0)
                {
                    loaded = true;
                    break;
                }
            } while (Module32NextW(snapshot, &entry));
        }
        CloseHandle(snapshot);
        return loaded;
    }

    bool LaunchAndInject()
    {
        if (g_app.busy)
            return false;
        int fps = 0;
        bool disableVsync = true;
        std::wstring gamePath;
        if (!ReadInputs(fps, gamePath, disableVsync))
            return false;

        const std::wstring dllPath = CoreDllPath();
        if (!FileExists(dllPath))
        {
            ShowError(L"缺少核心文件：\n" + dllPath);
            return false;
        }

        GameValidationInfo validation;
        std::wstring validationError;
        SetStatus(L"正在定位并校验功能入口...", StatusKind::Busy);
        if (!ValidateGameFile(gamePath, validation, validationError))
        {
            SetStatus(L"校验未通过：无法定位功能入口", StatusKind::Error);
            ShowError(validationError);
            return false;
        }
        if (!SaveSettings())
        {
            SetStatus(L"无法保存配置", StatusKind::Error);
            return false;
        }

        SetControlsEnabled(false);
        WaitCursor wait;
        SetStatus(L"正在启动并注入，请稍候...", StatusKind::Busy);

        STARTUPINFOW startup = {};
        startup.cb = sizeof(startup);
        PROCESS_INFORMATION process = {};
        std::wstring commandLine = L"\"" + gamePath + L"\"";
        std::vector<wchar_t> commandLineBuffer(commandLine.begin(), commandLine.end());
        commandLineBuffer.push_back(L'\0');
        const std::wstring workingDirectory = DirectoryOf(gamePath);

        if (!CreateProcessW(gamePath.c_str(), commandLineBuffer.data(), nullptr, nullptr,
                            FALSE, CREATE_SUSPENDED, nullptr, workingDirectory.c_str(),
                            &startup, &process))
        {
            const std::wstring error = L"无法启动游戏：\n" +
                                       frameunlock::FormatWin32Error(GetLastError());
            SetStatus(L"启动失败", StatusKind::Error);
            SetControlsEnabled(true);
            ShowError(error);
            return false;
        }

        DWORD injectError = ERROR_SUCCESS;
        const bool injected = frameunlock::InjectDll(process.hProcess, dllPath, injectError);
        if (!injected)
        {
            TerminateProcess(process.hProcess, 1);
            WaitForSingleObject(process.hProcess, 3000);
            CloseHandle(process.hThread);
            CloseHandle(process.hProcess);
            SetStatus(L"注入失败", StatusKind::Error);
            SetControlsEnabled(true);
            ShowError(L"已启动游戏进程，但 DLL 注入失败：\n" +
                      frameunlock::FormatWin32Error(injectError));
            return false;
        }

        if (ResumeThread(process.hThread) == static_cast<DWORD>(-1))
        {
            const DWORD resumeError = GetLastError();
            TerminateProcess(process.hProcess, 1);
            WaitForSingleObject(process.hProcess, 3000);
            CloseHandle(process.hThread);
            CloseHandle(process.hProcess);
            SetStatus(L"启动失败", StatusKind::Error);
            SetControlsEnabled(true);
            ShowError(L"DLL 已注入，但恢复游戏主线程失败：\n" +
                      frameunlock::FormatWin32Error(resumeError));
            return false;
        }

        CloseHandle(process.hThread);
        CloseHandle(process.hProcess);
        SetControlsEnabled(true);
        SetStatus(L"完成：已启动并注入（" + validation.Summary() + L"，目标 " +
                      std::to_wstring(fps) + L" FPS）。初始化日志已写入配置目录。",
                  StatusKind::Success);
        return true;
    }

    bool InjectRunningGame()
    {
        if (g_app.busy)
            return false;
        int fps = 0;
        bool disableVsync = true;
        std::wstring selectedPath;
        if (!ReadInputs(fps, selectedPath, disableVsync))
            return false;

        const std::wstring dllPath = CoreDllPath();
        if (!FileExists(dllPath))
        {
            ShowError(L"缺少核心文件：\n" + dllPath);
            return false;
        }

        SetControlsEnabled(false);
        WaitCursor wait;
        SetStatus(L"正在查找正在运行的游戏...", StatusKind::Busy);

        const DWORD pid = FindRunningGameProcess();
        if (pid == 0)
        {
            SetControlsEnabled(true);
            SetStatus(L"没有发现正在运行的游戏", StatusKind::Error);
            ShowError(L"没有发现正在运行的原神进程（YuanShen.exe / GenshinImpact.exe）。\n\n"
                      L"请先点击“启动游戏并应用”，或手动打开游戏后再点击此按钮。");
            return false;
        }

        const HANDLE process = OpenProcess(
            PROCESS_CREATE_THREAD | PROCESS_QUERY_INFORMATION | PROCESS_VM_OPERATION |
                PROCESS_VM_WRITE | PROCESS_VM_READ,
            FALSE, pid);
        if (process == nullptr)
        {
            const DWORD openError = GetLastError();
            SetControlsEnabled(true);
            SetStatus(L"无法打开游戏进程", StatusKind::Error);
            ShowError(L"无法打开正在运行的游戏进程：\n" +
                      frameunlock::FormatWin32Error(openError));
            return false;
        }

        if (IsCoreModuleLoaded(pid))
        {
            CloseHandle(process);
            SetControlsEnabled(true);
            SetStatus(L"该游戏进程已经注入过，需重启游戏才能应用新设置", StatusKind::Error);
            ShowError(L"检测到该游戏进程已经加载过 FrameUnlockCore.dll。\n\n"
                      L"每个游戏进程只需注入一次；更改帧率、垂直同步或雾气设置后，"
                      L"请完全退出并重新启动游戏。");
            return false;
        }

        wchar_t imagePath[32768] = {};
        DWORD imagePathLength = _countof(imagePath);
        if (!QueryFullProcessImageNameW(process, 0, imagePath, &imagePathLength))
        {
            const DWORD queryError = GetLastError();
            CloseHandle(process);
            SetControlsEnabled(true);
            SetStatus(L"无法读取游戏路径", StatusKind::Error);
            ShowError(L"无法读取运行中游戏的路径：\n" +
                      frameunlock::FormatWin32Error(queryError));
            return false;
        }

        GameValidationInfo validation;
        std::wstring validationError;
        SetStatus(L"正在定位运行中游戏的功能入口...", StatusKind::Busy);
        if (!ValidateGameFile(imagePath, validation, validationError))
        {
            CloseHandle(process);
            SetControlsEnabled(true);
            SetStatus(L"校验未通过：无法定位功能入口", StatusKind::Error);
            ShowError(validationError);
            return false;
        }
        if (!SaveSettings())
        {
            CloseHandle(process);
            SetControlsEnabled(true);
            SetStatus(L"无法保存配置", StatusKind::Error);
            return false;
        }

        SetStatus(L"正在向已运行的游戏注入...", StatusKind::Busy);
        DWORD injectError = ERROR_SUCCESS;
        const bool injected = frameunlock::InjectDll(process, dllPath, injectError);
        CloseHandle(process);
        SetControlsEnabled(true);

        if (!injected)
        {
            SetStatus(L"注入失败", StatusKind::Error);
            ShowError(L"向已运行的游戏注入 DLL 失败：\n" +
                      frameunlock::FormatWin32Error(injectError));
            return false;
        }

        SetStatus(L"完成：已注入正在运行的游戏（" + validation.Summary() + L"，目标 " +
                      std::to_wstring(fps) +
                      L" FPS）。初始化日志已写入配置目录。",
                  StatusKind::Success);
        return true;
    }

    void BrowseForGame()
    {
        wchar_t file[32768] = {};
        const std::wstring current = Trim(GetText(g_app.pathEdit));
        if (!current.empty())
            wcsncpy_s(file, current.c_str(), _TRUNCATE);

        OPENFILENAMEW dialog = {};
        dialog.lStructSize = sizeof(dialog);
        dialog.hwndOwner = g_app.window;
        dialog.lpstrFilter = L"游戏程序 (*.exe)\0*.exe\0所有文件 (*.*)\0*.*\0";
        dialog.lpstrFile = file;
        dialog.nMaxFile = _countof(file);
        dialog.lpstrTitle = L"选择 YuanShen.exe 或 GenshinImpact.exe";
        dialog.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_HIDEREADONLY;
        if (GetOpenFileNameW(&dialog))
            SetWindowTextW(g_app.pathEdit, file);
    }

    // ---------- Interaction ----------

    LRESULT CALLBACK FpsEditProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam)
    {
        switch (message)
        {
        case WM_KEYDOWN:
            if (wParam == VK_RETURN)
            {
                LaunchAndInject();
                return 0;
            }
            if (wParam == VK_UP)
            {
                StepFps(+1);
                return 0;
            }
            if (wParam == VK_DOWN)
            {
                StepFps(-1);
                return 0;
            }
            if (wParam == VK_TAB)
            {
                SetFocus(g_app.pathEdit);
                return 0;
            }
            break;
        case WM_CHAR:
            if (wParam == L'\r' || wParam == L'\n' || wParam == L'\t')
                return 0;
            break;
        case WM_SETFOCUS:
        case WM_KILLFOCUS:
            RequestRepaint();
            break;
        default:
            break;
        }
        return CallWindowProcW(g_app.fpsEditOldProc, window, message, wParam, lParam);
    }

    LRESULT CALLBACK PathEditProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam)
    {
        switch (message)
        {
        case WM_KEYDOWN:
            if (wParam == VK_RETURN)
            {
                LaunchAndInject();
                return 0;
            }
            if (wParam == VK_TAB)
            {
                SetFocus(g_app.fpsEdit);
                return 0;
            }
            break;
        case WM_CHAR:
            if (wParam == L'\r' || wParam == L'\n' || wParam == L'\t')
                return 0;
            break;
        case WM_SETFOCUS:
        case WM_KILLFOCUS:
            RequestRepaint();
            break;
        default:
            break;
        }
        return CallWindowProcW(g_app.pathEditOldProc, window, message, wParam, lParam);
    }

    int PresetIndexForTarget(HitTarget target)
    {
        for (size_t i = 0; i < _countof(kPresetTargets); ++i)
        {
            if (kPresetTargets[i] == target)
                return static_cast<int>(i);
        }
        return -1;
    }

    void HandleClick(HitTarget target)
    {
        if (target == HitTarget::Minimize)
        {
            ShowWindow(g_app.window, SW_MINIMIZE);
            return;
        }
        if (target == HitTarget::Close)
        {
            PostMessageW(g_app.window, WM_CLOSE, 0, 0);
            return;
        }
        const int presetIndex = PresetIndexForTarget(target);
        if (presetIndex >= 0)
        {
            if (!g_app.busy)
                SetFpsValue(kPresetValues[presetIndex]);
            return;
        }
        if (target == HitTarget::Vsync)
        {
            if (!g_app.busy)
            {
                g_app.disableVsync = !g_app.disableVsync;
                StartAnimationTimer();
                RefreshIdleStatus();
            }
            return;
        }
        if (target == HitTarget::Fog)
        {
            if (!g_app.busy)
            {
                g_app.disableFog = !g_app.disableFog;
                StartAnimationTimer();
                RefreshIdleStatus();
            }
            return;
        }
        if (target == HitTarget::Browse)
        {
            if (!g_app.busy)
                BrowseForGame();
            return;
        }
        if (target == HitTarget::Launch)
        {
            LaunchAndInject();
            return;
        }
        if (target == HitTarget::Inject)
        {
            InjectRunningGame();
            return;
        }
    }

    LRESULT CALLBACK WindowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam)
    {
        switch (message)
        {
        case WM_NCCALCSIZE:
            if (wParam != FALSE)
                return 0;
            break;

        case WM_NCHITTEST:
        {
            POINT point = {};
            if (!GetCursorPos(&point))
                return HTCLIENT;
            ScreenToClient(window, &point);
            const float x = static_cast<float>(point.x) / Scale();
            const float y = static_cast<float>(point.y) / Scale();
            if (y < layout::kTitleHeight && y >= 0.0f && x >= 0.0f &&
                x <= layout::kWindowWidth)
            {
                const HitTarget target = HitTest(x, y);
                if (target == HitTarget::None)
                    return HTCAPTION;
            }
            return HTCLIENT;
        }

        case WM_NCLBUTTONDBLCLK:
            if (wParam == HTCAPTION)
                return 0;
            break;

        case WM_CREATE:
            g_app.window = window;
            g_app.dpi = GetDpiForWindow(window);
            if (g_app.dpi == 0)
                g_app.dpi = 96;
            CreateNativeControls();
            ApplyDpiResources();
            LoadSettingsFromDisk();
            TryKnownGamePaths();
            RefreshIdleStatus();
            g_app.displayedFps = 30.0f;
            g_app.toggleT = 0.0f;
            g_app.fogToggleT = 0.0f;
            g_app.launchHoverT = 0.0f;
            g_app.ambientStartMs = GetTickCount64();
            StartAnimationTimer();
            return 0;

        case WM_SIZE:
            if (wParam != SIZE_MINIMIZED && g_app.renderTarget != nullptr)
            {
                const UINT width = static_cast<UINT>(LOWORD(lParam));
                const UINT height = static_cast<UINT>(HIWORD(lParam));
                if (width > 0 && height > 0)
                    g_app.renderTarget->Resize(D2D1::SizeU(width, height));
            }
            ApplyClassicWindowRegion();
            RequestRepaint();
            return 0;

        case WM_DPICHANGED:
        {
            const UINT newDpi = HIWORD(wParam);
            g_app.dpi = newDpi == 0 ? 96 : newDpi;
            const RECT* suggested = reinterpret_cast<const RECT*>(lParam);
            if (suggested != nullptr)
            {
                SetWindowPos(window, nullptr, suggested->left, suggested->top,
                             suggested->right - suggested->left,
                             suggested->bottom - suggested->top,
                             SWP_NOZORDER | SWP_NOACTIVATE);
            }
            ApplyDpiResources();
            RequestRepaint();
            return 0;
        }

        case WM_GETMINMAXINFO:
        {
            MINMAXINFO* info = reinterpret_cast<MINMAXINFO*>(lParam);
            info->ptMinTrackSize.x = Px(layout::kWindowWidth);
            info->ptMinTrackSize.y = Px(layout::kWindowHeight);
            info->ptMaxTrackSize.x = info->ptMinTrackSize.x;
            info->ptMaxTrackSize.y = info->ptMinTrackSize.y;
            return 0;
        }

        case WM_ERASEBKGND:
            return 1;

        case WM_PAINT:
        {
            PAINTSTRUCT paint = {};
            BeginPaint(window, &paint);
            Render();
            EndPaint(window, &paint);
            return 0;
        }

        case WM_CTLCOLOREDIT:
        {
            HDC dc = reinterpret_cast<HDC>(wParam);
            SetTextColor(dc, RGB(0xFF, 0xF8, 0xEC));
            SetBkColor(dc, RGB(0x08, 0x1B, 0x2A));
            SetBkMode(dc, OPAQUE);
            return reinterpret_cast<LRESULT>(g_app.editBackBrush);
        }

        case WM_COMMAND:
            if (LOWORD(wParam) == kIdFps && HIWORD(wParam) == EN_CHANGE)
            {
                SyncTargetFromEdit();
                RequestRepaint();
                return 0;
            }
            if (LOWORD(wParam) == kIdPath && HIWORD(wParam) == EN_CHANGE && !g_app.busy)
            {
                RefreshIdleStatus();
                return 0;
            }
            break;

        case WM_KEYDOWN:
            if (wParam == VK_ESCAPE)
            {
                SetFocus(window);
                return 0;
            }
            if (wParam == VK_TAB)
            {
                SetFocus(g_app.fpsEdit);
                return 0;
            }
            if (wParam == VK_SPACE && !g_app.busy)
            {
                g_app.disableVsync = !g_app.disableVsync;
                StartAnimationTimer();
                RefreshIdleStatus();
                return 0;
            }
            if (wParam == VK_RETURN && !g_app.busy)
            {
                LaunchAndInject();
                return 0;
            }
            break;

        case WM_MOUSEMOVE:
        {
            if (!g_app.mouseTracking)
            {
                TRACKMOUSEEVENT tracking = {};
                tracking.cbSize = sizeof(tracking);
                tracking.dwFlags = TME_LEAVE;
                tracking.hwndTrack = window;
                if (TrackMouseEvent(&tracking))
                    g_app.mouseTracking = true;
            }
            const float x = static_cast<float>(static_cast<short>(LOWORD(lParam))) / Scale();
            const float y = static_cast<float>(static_cast<short>(HIWORD(lParam))) / Scale();
            const float deltaX = x - g_app.pointerX;
            const float deltaY = y - g_app.pointerY;
            g_app.pointerActive = true;
            g_app.pointerX = x;
            g_app.pointerY = y;
            const HitTarget target = HitTest(x, y);
            if (target != g_app.hovered)
            {
                const bool wasLaunch = g_app.hovered == HitTarget::Launch;
                g_app.hovered = target;
                if (target == HitTarget::Launch || wasLaunch)
                    StartAnimationTimer();
                RequestRepaint();
            }
            else if (std::fabs(deltaX) > 0.25f || std::fabs(deltaY) > 0.25f)
            {
                RequestRepaint();
            }
            return 0;
        }

        case WM_MOUSELEAVE:
            g_app.mouseTracking = false;
            g_app.pointerActive = false;
            g_app.hovered = HitTarget::None;
            if (g_app.launchHoverT > 0.0f || g_app.pressed == HitTarget::Launch)
                StartAnimationTimer();
            RequestRepaint();
            return 0;

        case WM_LBUTTONDOWN:
        {
            const float x = static_cast<float>(static_cast<short>(LOWORD(lParam))) / Scale();
            const float y = static_cast<float>(static_cast<short>(HIWORD(lParam))) / Scale();
            g_app.pointerActive = true;
            g_app.pointerX = x;
            g_app.pointerY = y;
            const HitTarget target = HitTest(x, y);
            if (target != HitTarget::None)
            {
                SetFocus(window);
                g_app.pressed = target;
                g_app.hovered = target;
                SetCapture(window);
                if (target == HitTarget::Launch)
                    StartAnimationTimer();
                RequestRepaint();
            }
            else
            {
                SetFocus(window);
            }
            return 0;
        }

        case WM_LBUTTONUP:
        {
            if (g_app.pressed == HitTarget::None)
                return 0;
            const HitTarget pressed = g_app.pressed;
            g_app.pressed = HitTarget::None;
            if (GetCapture() == window)
                ReleaseCapture();
            const float x = static_cast<float>(static_cast<short>(LOWORD(lParam))) / Scale();
            const float y = static_cast<float>(static_cast<short>(HIWORD(lParam))) / Scale();
            const HitTarget target = HitTest(x, y);
            g_app.hovered = target;
            if (target == HitTarget::Launch || g_app.launchHoverT > 0.0f)
                StartAnimationTimer();
            RequestRepaint();
            if (target == pressed)
                HandleClick(target);
            return 0;
        }

        case WM_CAPTURECHANGED:
            if (g_app.pressed != HitTarget::None)
            {
                g_app.pressed = HitTarget::None;
                RequestRepaint();
            }
            return 0;

        case WM_SETCURSOR:
            if (LOWORD(lParam) == HTCLIENT)
            {
                POINT point = {};
                GetCursorPos(&point);
                ScreenToClient(window, &point);
                const HitTarget target =
                    HitTest(static_cast<float>(point.x) / Scale(),
                            static_cast<float>(point.y) / Scale());
                const bool disabledAction =
                    g_app.busy && (target == HitTarget::Launch || target == HitTarget::Inject);
                HCURSOR cursor = LoadCursorW(
                    nullptr, target != HitTarget::None && !disabledAction ? IDC_HAND : IDC_ARROW);
                SetCursor(cursor);
                return TRUE;
            }
            break;

        case WM_TIMER:
            if (wParam == kAnimationTimer)
            {
                bool active = g_app.busy;
                const float fpsError =
                    static_cast<float>(g_app.targetFps) - g_app.displayedFps;
                if (std::fabs(fpsError) > 0.2f)
                {
                    g_app.displayedFps += fpsError * 0.22f;
                    if (std::fabs(static_cast<float>(g_app.targetFps) - g_app.displayedFps) < 0.2f)
                        g_app.displayedFps = static_cast<float>(g_app.targetFps);
                    active = true;
                }
                else
                {
                    g_app.displayedFps = static_cast<float>(g_app.targetFps);
                }

                const float toggleTarget = g_app.disableVsync ? 1.0f : 0.0f;
                const float toggleError = toggleTarget - g_app.toggleT;
                if (std::fabs(toggleError) > 0.004f)
                {
                    g_app.toggleT += toggleError * 0.28f;
                    if (std::fabs(toggleTarget - g_app.toggleT) < 0.004f)
                        g_app.toggleT = toggleTarget;
                    active = true;
                }
                else
                {
                    g_app.toggleT = toggleTarget;
                }

                const float fogToggleTarget = g_app.disableFog ? 1.0f : 0.0f;
                const float fogToggleError = fogToggleTarget - g_app.fogToggleT;
                if (std::fabs(fogToggleError) > 0.004f)
                {
                    g_app.fogToggleT += fogToggleError * 0.28f;
                    if (std::fabs(fogToggleTarget - g_app.fogToggleT) < 0.004f)
                        g_app.fogToggleT = fogToggleTarget;
                    active = true;
                }
                else
                {
                    g_app.fogToggleT = fogToggleTarget;
                }

                if (GetTickCount64() - g_app.ambientStartMs < 2400)
                    active = true;

                const float hoverTarget =
                    (!g_app.busy && g_app.hovered == HitTarget::Launch) ? 1.0f : 0.0f;
                const float hoverError = hoverTarget - g_app.launchHoverT;
                if (std::fabs(hoverError) > 0.008f)
                {
                    g_app.launchHoverT += hoverError * 0.22f;
                    if (std::fabs(hoverTarget - g_app.launchHoverT) < 0.008f)
                        g_app.launchHoverT = hoverTarget;
                    active = true;
                }
                else
                {
                    g_app.launchHoverT = hoverTarget;
                }

                RequestRepaint();
                if (!active)
                {
                    KillTimer(window, kAnimationTimer);
                    g_app.animating = false;
                }
                return 0;
            }
            break;

        case WM_ACTIVATE:
            if (LOWORD(wParam) == WA_INACTIVE)
            {
                g_app.pointerActive = false;
                g_app.hovered = HitTarget::None;
                if (g_app.launchHoverT > 0.0f)
                    StartAnimationTimer();
            }
            RequestRepaint();
            break;

        case WM_CLOSE:
            DestroyWindow(window);
            return 0;

        case WM_DESTROY:
            if (g_app.animating)
            {
                KillTimer(window, kAnimationTimer);
                g_app.animating = false;
            }
            if (g_app.fpsFont != nullptr)
            {
                DeleteObject(g_app.fpsFont);
                g_app.fpsFont = nullptr;
            }
            if (g_app.pathFont != nullptr)
            {
                DeleteObject(g_app.pathFont);
                g_app.pathFont = nullptr;
            }
            ShutdownGraphics();
            PostQuitMessage(0);
            return 0;

        default:
            break;
        }
        return DefWindowProcW(window, message, wParam, lParam);
    }
}

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int showCommand)
{
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    const HRESULT comResult = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    const bool comInitialized = SUCCEEDED(comResult);

    g_app.instance = instance;
    g_app.exeDirectory = GetModuleDirectory();
    InitializeRuntimePaths();

    if (!InitializeGraphics())
    {
        MessageBoxW(nullptr, L"无法初始化 Direct2D 图形组件。请确认系统为 Windows 10/11。",
                    kAppTitle, MB_OK | MB_ICONERROR);
        ShutdownGraphics();
        if (comInitialized)
            CoUninitialize();
        return 1;
    }

    WNDCLASSEXW windowClass = {};
    windowClass.cbSize = sizeof(windowClass);
    windowClass.style = CS_HREDRAW | CS_VREDRAW;
    windowClass.lpfnWndProc = WindowProc;
    windowClass.hInstance = instance;
    windowClass.hIcon = static_cast<HICON>(LoadImageW(
        instance, MAKEINTRESOURCEW(IDI_APP_ICON), IMAGE_ICON, GetSystemMetrics(SM_CXICON),
        GetSystemMetrics(SM_CYICON), LR_DEFAULTCOLOR));
    windowClass.hIconSm = static_cast<HICON>(LoadImageW(
        instance, MAKEINTRESOURCEW(IDI_APP_ICON), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON),
        GetSystemMetrics(SM_CYSMICON), LR_DEFAULTCOLOR));
    if (windowClass.hIcon == nullptr)
        windowClass.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
    if (windowClass.hIconSm == nullptr)
        windowClass.hIconSm = LoadIconW(nullptr, IDI_APPLICATION);
    windowClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    windowClass.hbrBackground = nullptr;
    windowClass.lpszClassName = kWindowClass;
    if (!RegisterClassExW(&windowClass))
    {
        ShutdownGraphics();
        if (comInitialized)
            CoUninitialize();
        return 1;
    }

    const UINT dpi = GetDpiForSystem();
    const float scale = static_cast<float>(dpi == 0 ? 96 : dpi) / 96.0f;
    const int windowWidth = static_cast<int>(std::lround(layout::kWindowWidth * scale));
    const int windowHeight = static_cast<int>(std::lround(layout::kWindowHeight * scale));
    RECT workArea = {};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &workArea, 0);
    const int workWidth = workArea.right - workArea.left;
    const int workHeight = workArea.bottom - workArea.top;
    const int x = workArea.left + std::max(0, (workWidth - windowWidth) / 2);
    const int y = workArea.top + std::max(0, (workHeight - windowHeight) / 2);

    // The FPS and game-path fields are native EDIT children painted with GDI,
    // while the surrounding UI is rendered continuously with Direct2D. Exclude
    // those child rectangles from the parent's paint/present region; otherwise
    // the parent overpaints their text on every animation or mouse-move repaint.
    const DWORD style =
        WS_POPUP | WS_THICKFRAME | WS_MINIMIZEBOX | WS_SYSMENU | WS_CLIPCHILDREN;
    g_app.dpi = dpi == 0 ? 96 : dpi;
    HWND window = CreateWindowExW(WS_EX_APPWINDOW, kWindowClass, kWindowTitle, style, x, y,
                                  windowWidth, windowHeight, nullptr, nullptr, instance, nullptr);
    if (window == nullptr)
    {
        ShutdownGraphics();
        if (comInitialized)
            CoUninitialize();
        return 1;
    }

    const BOOL darkMode = TRUE;
    DwmSetWindowAttribute(window, 20, &darkMode, sizeof(darkMode));
    int cornerPreference = 2;  // DWMWCP_ROUND
    const HRESULT cornerResult =
        DwmSetWindowAttribute(window, 33, &cornerPreference, sizeof(cornerPreference));
    if (FAILED(cornerResult))
    {
        g_app.useClassicRegion = true;
        ApplyClassicWindowRegion();
    }

    ShowWindow(window, showCommand);
    UpdateWindow(window);

    MSG message = {};
    while (GetMessageW(&message, nullptr, 0, 0) > 0)
    {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    if (comInitialized)
        CoUninitialize();
    return static_cast<int>(message.wParam);
}
