#pragma once

#include "BaselineTypes.h"

namespace TrueAim
{
    struct LaunchOutcome
    {
        const void* result{};
        std::uint32_t projectileHandle{ 0xFFFFFFFFu };
        bool hasHandle{};
    };

    class ILaunchSink
    {
    public:
        virtual ~ILaunchSink() = default;
        virtual void OnFilled(FillId fillId, const LaunchDataSnapshot& data,
            bool fillSucceeded) noexcept = 0;
        virtual void OnLaunching(ShotId shotId, FillId fillId, std::uint32_t launchIndex,
            const LaunchDataSnapshot& data) noexcept = 0;
        virtual void OnLaunched(ShotId shotId, const LaunchOutcome& outcome) noexcept = 0;
    };
}

namespace TrueAim::LaunchProbe
{
    bool InstallLaunchObserver(ILaunchSink& sink) noexcept;
}
