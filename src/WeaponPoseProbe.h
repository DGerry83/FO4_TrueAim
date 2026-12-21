#pragma once

#include "BaselineTypes.h"

namespace TrueAim
{
    struct WeaponPoseSample
    {
        ProbeStatus status{ ProbeStatus::not_captured };
        ProbeStatus muzzleAxisStatus{ ProbeStatus::not_captured };
        std::uint32_t weaponFormId{}, projectileFormId{}, projectileFlags{};
        std::uint32_t rawPlayerState{}, equipIndex{};
        float projectileRange{}, projectileGravity{}, projectileSpeed{}, projectileLifetime{};
        NodeTransformSnapshot fireNode{};
        Vec3Snapshot muzzleAxis{};
    };
}

namespace TrueAim::WeaponPoseProbe
{
    WeaponPoseSample Capture(const LaunchDataSnapshot& launch) noexcept;
}
