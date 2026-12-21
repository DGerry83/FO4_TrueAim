#pragma once

#include "BaselineTypes.h"

namespace TrueAim::Engine
{
    std::uintptr_t ModuleBase() noexcept;
    const void* Player() noexcept;
    bool IsPlayer(const void* candidate) noexcept;
    bool IsInPowerArmor(const void* actor) noexcept;
    std::uint32_t RawActorState(const void* actor) noexcept;
    std::uint32_t WeaponState(const void* actor) noexcept;
    std::uint32_t GunState(const void* actor) noexcept;
    std::int32_t EquippedWeaponType(const void* actor, std::uint32_t equipIndex = 0) noexcept;
    bool IsGrenadeThrowActive(const void* actor) noexcept;
    bool IsAimingDownSights(const void* actor) noexcept;
    std::uint32_t FormId(const void* form) noexcept;
    LaunchDataSnapshot CopyLaunchData(const LaunchDataView& data) noexcept;
    bool ReadNodeTransform(const void* node, NodeTransformSnapshot& out) noexcept;
    bool ReadLocalTransform(const void* node, NodeTransformSnapshot& out) noexcept;

    bool IsFinite(Vec3Snapshot value) noexcept;
    float Dot(Vec3Snapshot a, Vec3Snapshot b) noexcept;
    Vec3Snapshot Subtract(Vec3Snapshot a, Vec3Snapshot b) noexcept;
    float Length(Vec3Snapshot value) noexcept;
    bool TryNormalize(Vec3Snapshot value, Vec3Snapshot& out) noexcept;
    Vec3Snapshot DirectionFromAngles(float zAngle, float xAngle) noexcept;
    float AngleDegrees(Vec3Snapshot a, Vec3Snapshot b) noexcept;
}
