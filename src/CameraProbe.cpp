#include "CameraProbe.h"

#include "Engine.h"

#include <Windows.h>

#include <cmath>

namespace TrueAim::CameraProbe
{
    namespace
    {
        constexpr std::uintptr_t kPlayerCameraRva = 0x058CEB28;
        constexpr std::uintptr_t kCellWorldRva = 0x003B49A0;
        constexpr std::uintptr_t kRayCastWorldRva = 0x00822D90;
        constexpr std::uintptr_t kCameraNodeOffset = 0x20;
        constexpr std::uintptr_t kCurrentCameraStateOffset = 0x28;
        constexpr std::uintptr_t kCameraStatesOffset = 0xE0;
        constexpr std::uintptr_t kParentCellOffset = 0xB8;
        constexpr std::uintptr_t kWorldTransformOffset = 0x70;
        constexpr std::uintptr_t kForwardEntryOffset = 0x10;
        constexpr std::uintptr_t kPositionOffset = 0x30;
        constexpr std::size_t kCameraStateCount = 13;
        constexpr std::int32_t kThirdPersonState1 = 7;
        constexpr std::int32_t kThirdPersonState2 = 8;

        Vec3Snapshot ReadVec3(std::uintptr_t address)
        {
            const auto* values = reinterpret_cast<const float*>(address);
            return { values[0], values[1], values[2] };
        }

        std::int32_t CameraStateIndex() noexcept
        {
            __try {
                const auto camera = *reinterpret_cast<const std::uintptr_t*>(
                    Engine::ModuleBase() + kPlayerCameraRva);
                if (!camera) {
                    return -1;
                }

                const auto current = *reinterpret_cast<const std::uintptr_t*>(camera + kCurrentCameraStateOffset);
                if (!current) {
                    return -1;
                }

                const auto* states = reinterpret_cast<const std::uintptr_t*>(camera + kCameraStatesOffset);
                for (std::size_t index = 0; index < kCameraStateCount; ++index) {
                    if (states[index] == current) {
                        return static_cast<std::int32_t>(index);
                    }
                }
            } __except (EXCEPTION_EXECUTE_HANDLER) {
            }
            return -1;
        }

        bool ReadSightLine(Vec3Snapshot& eye, Vec3Snapshot& forward) noexcept
        {
            __try {
                const auto camera = *reinterpret_cast<const std::uintptr_t*>(
                    Engine::ModuleBase() + kPlayerCameraRva);
                if (!camera) {
                    return false;
                }

                const auto node = *reinterpret_cast<const std::uintptr_t*>(camera + kCameraNodeOffset);
                if (!node) {
                    return false;
                }

                const auto world = node + kWorldTransformOffset;
                eye = ReadVec3(world + kPositionOffset);
                return Engine::TryNormalize(ReadVec3(world + kForwardEntryOffset), forward) &&
                    Engine::IsFinite(eye);
            } __except (EXCEPTION_EXECUTE_HANDLER) {
                return false;
            }
        }

        void* PlayerWorld(const void* player) noexcept
        {
            __try {
                if (!player) {
                    return nullptr;
                }

                const auto cell = *reinterpret_cast<const std::uintptr_t*>(
                    reinterpret_cast<std::uintptr_t>(player) + kParentCellOffset);
                if (!cell) {
                    return nullptr;
                }

                using GetWorldFn = void* (*)(const void* cell);
                const auto getWorld = reinterpret_cast<GetWorldFn>(Engine::ModuleBase() + kCellWorldRva);
                return getWorld(reinterpret_cast<const void*>(cell));
            } __except (EXCEPTION_EXECUTE_HANDLER) {
                return nullptr;
            }
        }

        bool TraceFocus(const void* world, Vec3Snapshot from, Vec3Snapshot to,
            Vec3Snapshot& focus, bool& hit) noexcept
        {
            __try {
                if (!world) {
                    return false;
                }

                using RayCastWorldFn = bool (*)(const void* world,
                    const Vec3Snapshot* from, Vec3Snapshot* inOutTo);
                const auto rayCast = reinterpret_cast<RayCastWorldFn>(
                    Engine::ModuleBase() + kRayCastWorldRva);
                hit = rayCast(world, &from, &to);
                focus = to;
                return Engine::IsFinite(focus);
            } __except (EXCEPTION_EXECUTE_HANDLER) {
                return false;
            }
        }
    }

    std::int32_t CameraState() noexcept
    {
        return CameraStateIndex();
    }

    CameraFocusSample Capture(float maxDistance) noexcept
    {
        CameraFocusSample result{};
        result.maxDistance = maxDistance;
        result.cameraState = CameraStateIndex();

        if (result.cameraState != kThirdPersonState1 && result.cameraState != kThirdPersonState2) {
            result.status = ProbeStatus::unsupported_camera;
            return result;
        }
        const auto* player = Engine::Player();
        if (!player) {
            result.status = ProbeStatus::player_unavailable;
            return result;
        }
        if (Engine::IsInPowerArmor(player)) {
            result.status = ProbeStatus::power_armor;
            return result;
        }
        if (!std::isfinite(maxDistance) || maxDistance <= 0.0F) {
            result.status = ProbeStatus::invalid_vector;
            return result;
        }
        if (!ReadSightLine(result.eye, result.forward)) {
            result.status = ProbeStatus::camera_unavailable;
            return result;
        }

        const auto* world = PlayerWorld(player);
        if (!world) {
            result.status = ProbeStatus::physics_world_unavailable;
            return result;
        }

        const Vec3Snapshot endpoint{
            result.eye.x + result.forward.x * maxDistance,
            result.eye.y + result.forward.y * maxDistance,
            result.eye.z + result.forward.z * maxDistance
        };
        if (!TraceFocus(world, result.eye, endpoint, result.focus, result.focusHit)) {
            result.status = ProbeStatus::trace_failed;
            return result;
        }

        result.status = ProbeStatus::ok;
        return result;
    }
}
