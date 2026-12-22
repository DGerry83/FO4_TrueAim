#pragma once

#include "BaselineTypes.h"

#include <array>

namespace TrueAim::Engine
{
    struct LaunchAddressProfile
    {
        std::uintptr_t fillCall;
        std::uintptr_t launchCall;
        std::uintptr_t fillTarget;
        std::uintptr_t launchTarget;
        std::array<std::uint8_t, 5> fillTrailing;
        std::array<std::uint8_t, 5> launchTrailing;
        std::size_t fillTrailingSize;
        std::size_t launchTrailingSize;
    };

    struct EngineAddressProfile
    {
        const char* name;
        std::uintptr_t player;
        std::uintptr_t playerCamera;
        std::uintptr_t cellWorld;
        std::uintptr_t rayCastWorld;
        std::uintptr_t actorInPowerArmor;
        std::uintptr_t getEquippedWeapon;
        std::uintptr_t isAttacking;
        std::uintptr_t fireNode;
        std::uintptr_t lookupRefByHandle;
        std::uintptr_t rtDynamicCast;
        std::uintptr_t niAVObjectTypeInfo;
        std::uintptr_t niNodeTypeInfo;
        LaunchAddressProfile launch;
    };

    bool ConfigureRuntime(std::uint32_t runtimeVersion) noexcept;
    const EngineAddressProfile& Addresses() noexcept;
    const char* RuntimeName() noexcept;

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
    bool IsNiNode(const void* object) noexcept;
    std::uint64_t TransformReadExceptionCount() noexcept;

    bool IsFinite(Vec3Snapshot value) noexcept;
    float Dot(Vec3Snapshot a, Vec3Snapshot b) noexcept;
    Vec3Snapshot Subtract(Vec3Snapshot a, Vec3Snapshot b) noexcept;
    float Length(Vec3Snapshot value) noexcept;
    bool TryNormalize(Vec3Snapshot value, Vec3Snapshot& out) noexcept;
    Vec3Snapshot DirectionFromAngles(float zAngle, float xAngle) noexcept;
    float AngleDegrees(Vec3Snapshot a, Vec3Snapshot b) noexcept;
}
