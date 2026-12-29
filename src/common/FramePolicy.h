#pragma once

#include <type_traits>

namespace frameunlock
{
    inline constexpr int kMinTargetFps = 30;
    inline constexpr int kMaxTargetFps = 1000;
    inline constexpr int kDefaultTargetFps = 300;

    inline constexpr bool IsValidTargetFps(int fps) noexcept
    {
        return fps >= kMinTargetFps && fps <= kMaxTargetFps;
    }

    inline constexpr int ClampTargetFps(int fps) noexcept
    {
        if (fps < kMinTargetFps) return kMinTargetFps;
        if (fps > kMaxTargetFps) return kMaxTargetFps;
        return fps;
    }

    template <typename Fn>
    constexpr bool IsCallable(Fn fn) noexcept
    {
        if constexpr (std::is_pointer_v<Fn>)
            return fn != nullptr;
        else
            return true;
    }

    // The only runtime behavior of this project: ask the game's own native
    // accessors to turn off VSync and to use our target frame-rate cap.
    template <typename SetFrameCount, typename SetSyncCount>
    inline void ApplyFrameOverride(int targetFps, bool disableVsync,
                                   SetFrameCount setFrameCount,
                                   SetSyncCount setSyncCount) noexcept
    {
        if (disableVsync && IsCallable(setSyncCount))
            setSyncCount(0);

        if (IsCallable(setFrameCount))
            setFrameCount(ClampTargetFps(targetFps));
    }
}
