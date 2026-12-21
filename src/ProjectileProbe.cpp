#include "ProjectileProbe.h"

#include "Engine.h"

#include <Windows.h>

namespace TrueAim::ProjectileProbe
{
    namespace
    {
        constexpr std::uintptr_t kLookupRefByHandleRva = 0x0000AB60;
        constexpr std::uintptr_t kMovementDirectionOffset = 0x180;
        constexpr std::uintptr_t kVelocityOffset = 0x18C;
        constexpr std::uintptr_t kShooterHandleOffset = 0x1A8;
        constexpr std::uintptr_t kImpactResultOffset = 0x2B8;
        constexpr std::uintptr_t kWaitingToInitialize3DOffset = 0x2BC;
        constexpr float kDirectionEpsilon = 1.0e-6F;

        using LookupRefFn = bool (*)(const std::uint32_t* handle, void** reference);

        bool Lookup(const std::uint32_t& handle, void*& reference) noexcept
        {
            __try {
                const auto lookup = reinterpret_cast<LookupRefFn>(
                    Engine::ModuleBase() + kLookupRefByHandleRva);
                return lookup(&handle, &reference);
            } __except (EXCEPTION_EXECUTE_HANDLER) {
                return false;
            }
        }

        void Release(void*& reference) noexcept
        {
            __try {
                std::uint32_t zero{};
                const auto lookup = reinterpret_cast<LookupRefFn>(
                    Engine::ModuleBase() + kLookupRefByHandleRva);
                lookup(&zero, &reference);
            } __except (EXCEPTION_EXECUTE_HANDLER) {
            }
        }

        Vec3Snapshot ReadVec3(std::uintptr_t address)
        {
            const auto* values = reinterpret_cast<const float*>(address);
            return { values[0], values[1], values[2] };
        }
    }

    InitialProjectileSample Capture(std::uint32_t handle) noexcept
    {
        InitialProjectileSample result{};
        result.projectileHandle = handle;

        if (handle == 0 || handle == 0xFFFFFFFFu) {
            result.status = ProbeStatus::invalid_handle;
            return result;
        }

        void* reference{};
        const auto found = Lookup(handle, reference);
        if (!found || !reference) {
            if (reference) {
                Release(reference);
            }
            result.status = ProbeStatus::invalid_handle;
            return result;
        }

        auto copied = false;
        __try {
            const auto projectile = reinterpret_cast<std::uintptr_t>(reference);
            result.projectileFormId = Engine::FormId(reference);
            result.shooterHandle = *reinterpret_cast<const std::uint32_t*>(projectile + kShooterHandleOffset);
            result.impactResult = *reinterpret_cast<const std::uint32_t*>(projectile + kImpactResultOffset);
            result.waitingToInitialize3D = *reinterpret_cast<const bool*>(projectile + kWaitingToInitialize3DOffset);
            result.movementDirection = ReadVec3(projectile + kMovementDirectionOffset);
            result.velocity = ReadVec3(projectile + kVelocityOffset);
            copied = true;
        } __except (EXCEPTION_EXECUTE_HANDLER) {
        }
        Release(reference);

        if (!copied || !result.projectileFormId) {
            result.status = ProbeStatus::projectile_unavailable;
        } else if (!Engine::IsFinite(result.movementDirection) ||
            !Engine::IsFinite(result.velocity) ||
            Engine::Length(result.movementDirection) <= kDirectionEpsilon) {
            result.status = ProbeStatus::invalid_vector;
        } else {
            result.status = ProbeStatus::ok;
        }
        return result;
    }
}
