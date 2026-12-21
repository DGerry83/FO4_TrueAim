#pragma once

namespace TrueAim::Settings
{
    void Initialize() noexcept;
    bool GlobalEnabled() noexcept;
    void SetGlobalEnabled(bool enabled) noexcept;
    bool AdsEnabled() noexcept;
    void SetAdsEnabled(bool enabled) noexcept;
    bool HipFireEnabled() noexcept;
    void SetHipFireEnabled(bool enabled) noexcept;
    bool DebugLogging() noexcept;
    void SetDebugLogging(bool enabled) noexcept;
}
