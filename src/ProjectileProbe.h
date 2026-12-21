#pragma once

#include "BaselineTypes.h"

namespace TrueAim
{
    struct InitialProjectileSample
    {
        ProbeStatus status{ ProbeStatus::not_captured };
        std::uint32_t projectileHandle{ 0xFFFFFFFFu };
        std::uint32_t projectileFormId{}, shooterHandle{};
        std::uint32_t impactResult{ 0xFFFFFFFFu };
        bool waitingToInitialize3D{};
        Vec3Snapshot movementDirection{}, velocity{};
    };
}

namespace TrueAim::ProjectileProbe
{
    InitialProjectileSample Capture(std::uint32_t handle) noexcept;
}
