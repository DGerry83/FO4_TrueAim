#pragma once

#include <cstddef>
#include <cstdint>

namespace TrueAim
{
    using ShotId = std::uint64_t;
    using FillId = std::uint64_t;
    inline constexpr FillId kNoFill = 0;

    enum class ProbeStatus : std::uint32_t
    {
        ok,
        unsupported_camera,
        power_armor,
        player_unavailable,
        camera_unavailable,
        physics_world_unavailable,
        trace_failed,
        invalid_vector,
        weapon_unavailable,
        projectile_unavailable,
        fire_node_unavailable,
        invalid_transform,
        invalid_handle,
        non_projectile_shot,
        not_captured,
        correlation_unavailable,
        recorder_overflow,
        io_error
    };

    struct Vec3Snapshot
    {
        float x{}, y{}, z{};
    };

    struct NodeTransformSnapshot
    {
        float rotation[3][3]{};
        Vec3Snapshot position{};
        float scale{};
        char nodeName[64]{};
    };

    struct LaunchDataView
    {
        Vec3Snapshot origin;
        Vec3Snapshot contactNormal;
        const void* projectileBase;
        const void* shooter;
        const void* combatController;
        const void* weapon[2];
        const void* ammo;
        std::uint32_t equipIndex;
        float zAngle;
        float xAngle;
        float yAngle;
        std::uint8_t unused58[0x40];
        bool deferInitialization;
        std::uint8_t unused99[7];
    };

    static_assert(offsetof(LaunchDataView, origin) == 0x00);
    static_assert(offsetof(LaunchDataView, contactNormal) == 0x0C);
    static_assert(offsetof(LaunchDataView, projectileBase) == 0x18);
    static_assert(offsetof(LaunchDataView, shooter) == 0x20);
    static_assert(offsetof(LaunchDataView, combatController) == 0x28);
    static_assert(offsetof(LaunchDataView, weapon) == 0x30);
    static_assert(offsetof(LaunchDataView, ammo) == 0x40);
    static_assert(offsetof(LaunchDataView, equipIndex) == 0x48);
    static_assert(offsetof(LaunchDataView, zAngle) == 0x4C);
    static_assert(offsetof(LaunchDataView, xAngle) == 0x50);
    static_assert(offsetof(LaunchDataView, yAngle) == 0x54);
    static_assert(offsetof(LaunchDataView, deferInitialization) == 0x98);
    static_assert(sizeof(LaunchDataView) == 0xA0);

    struct LaunchDataSnapshot
    {
        Vec3Snapshot origin{};
        const void* projectileBase{};
        const void* shooter{};
        const void* weapon[2]{};
        std::uint32_t equipIndex{};
        float zAngle{}, xAngle{}, yAngle{};
        bool deferInitialization{};
    };
}
