#include "WeaponPoseProbe.h"

#include "Engine.h"

#include <Windows.h>

#include <cmath>

namespace TrueAim::WeaponPoseProbe
{
    namespace
    {
        constexpr std::uintptr_t kGetFireNodeRva = 0x00D979B0;
        constexpr std::uintptr_t kProjectileFlagsOffset = 0xC0;
        constexpr std::uintptr_t kProjectileGravityOffset = 0xC4;
        constexpr std::uintptr_t kProjectileSpeedOffset = 0xC8;
        constexpr std::uintptr_t kProjectileRangeOffset = 0xCC;
        constexpr std::uintptr_t kProjectileLifetimeOffset = 0x128;
        constexpr std::uintptr_t kPlayerStateOffset = 0x134;

        bool ReadProjectileData(const LaunchDataSnapshot& launch, WeaponPoseSample& out) noexcept
        {
            __try {
                const auto projectile = reinterpret_cast<std::uintptr_t>(launch.projectileBase);
                out.projectileFlags = *reinterpret_cast<const std::uint32_t*>(projectile + kProjectileFlagsOffset);
                out.projectileGravity = *reinterpret_cast<const float*>(projectile + kProjectileGravityOffset);
                out.projectileSpeed = *reinterpret_cast<const float*>(projectile + kProjectileSpeedOffset);
                out.projectileRange = *reinterpret_cast<const float*>(projectile + kProjectileRangeOffset);
                out.projectileLifetime = *reinterpret_cast<const float*>(projectile + kProjectileLifetimeOffset);
                out.rawPlayerState = *reinterpret_cast<const std::uint32_t*>(
                    reinterpret_cast<std::uintptr_t>(launch.shooter) + kPlayerStateOffset);
                return true;
            } __except (EXCEPTION_EXECUTE_HANDLER) {
                return false;
            }
        }

        const void* GetFireNode(const LaunchDataSnapshot& launch) noexcept
        {
            __try {
                using GetFireNodeFn = const void* (*)(const void* actor, std::uint32_t equipIndex);
                const auto getFireNode = reinterpret_cast<GetFireNodeFn>(
                    Engine::ModuleBase() + kGetFireNodeRva);
                return getFireNode(launch.shooter, launch.equipIndex);
            } __except (EXCEPTION_EXECUTE_HANDLER) {
                return nullptr;
            }
        }
    }

    WeaponPoseSample Capture(const LaunchDataSnapshot& launch) noexcept
    {
        WeaponPoseSample result{};
        result.equipIndex = launch.equipIndex;

        if (!Engine::IsPlayer(launch.shooter)) {
            result.status = ProbeStatus::player_unavailable;
            return result;
        }
        if (Engine::IsInPowerArmor(launch.shooter)) {
            result.status = ProbeStatus::power_armor;
            return result;
        }
        if (!launch.weapon[0]) {
            result.status = ProbeStatus::weapon_unavailable;
            return result;
        }
        if (!launch.projectileBase) {
            result.status = ProbeStatus::projectile_unavailable;
            return result;
        }

        result.weaponFormId = Engine::FormId(launch.weapon[0]);
        result.projectileFormId = Engine::FormId(launch.projectileBase);
        if (!result.weaponFormId) {
            result.status = ProbeStatus::weapon_unavailable;
            return result;
        }
        if (!result.projectileFormId) {
            result.status = ProbeStatus::projectile_unavailable;
            return result;
        }
        if (!ReadProjectileData(launch, result)) {
            result.status = ProbeStatus::projectile_unavailable;
            return result;
        }

        const auto* node = GetFireNode(launch);
        if (!node) {
            result.status = ProbeStatus::fire_node_unavailable;
            return result;
        }
        if (!Engine::ReadNodeTransform(node, result.fireNode)) {
            result.status = ProbeStatus::invalid_transform;
            return result;
        }

        result.muzzleAxis = {
            result.fireNode.rotation[0][1],
            result.fireNode.rotation[1][1],
            result.fireNode.rotation[2][1]
        };
        Vec3Snapshot normalized{};
        if (Engine::TryNormalize(result.muzzleAxis, normalized)) {
            result.muzzleAxis = normalized;
            result.muzzleAxisStatus = ProbeStatus::ok;
        } else {
            result.muzzleAxisStatus = ProbeStatus::invalid_vector;
        }

        result.status = std::isfinite(result.projectileRange) && result.projectileRange >= 0.0F
            ? ProbeStatus::ok
            : ProbeStatus::invalid_vector;
        return result;
    }
}
