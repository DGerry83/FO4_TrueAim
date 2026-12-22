#include "Engine.h"

#include "F4SE.h"

#include <Windows.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>

namespace TrueAim::Engine
{
    namespace
    {
        constexpr std::uintptr_t kActorProcessOffset = 0x300;
        constexpr std::uintptr_t kWeaponTypeOffset = 0x2CF;
        constexpr std::uintptr_t kFormIdOffset = 0x14;
        constexpr std::uintptr_t kActorStateOffset = 0x134;
        constexpr std::uintptr_t kNodeNameOffset = 0x10;
        constexpr std::uintptr_t kNodeLocalTransformOffset = 0x30;
        constexpr std::uintptr_t kNodeWorldTransformOffset = 0x70;
        constexpr std::uintptr_t kTransformPositionOffset = 0x30;
        constexpr std::uintptr_t kTransformScaleOffset = 0x3C;
        constexpr float kNormalizationEpsilon = 1.0e-6F;

        const EngineAddressProfile kOgAddresses{
            "1.10.163.0",
            0x05AA4388, 0x058CEB28, 0x003B49A0, 0x00822D90, 0x009CC980,
            0x00713BF0, 0x00E00A20, 0x00D979B0, 0x0000AB60,
            0x02936C62, 0x036D89F0, 0x036D8A40,
            { 0x0034D656, 0x0034D97E, 0x00FCADA0, 0x00FCA260,
                { 0x84, 0xC0, 0x75, 0x21, 0x00 }, { 0x48, 0x8D, 0x54, 0x24, 0x50 }, 4, 5 }
        };
        const EngineAddressProfile kAeAddresses{
            "1.11.240.0",
            0x031EDE50, 0x030E6E58, 0x004CAA60, 0x0081CDE0, 0x009893F0,
            0x00CC1300, 0x00CD1FD0, 0x00C82B60, 0x0022D060,
            0x022C46AE, 0x02FA4840, 0x02FA4890,
            { 0x00479C35, 0x0047A096, 0x00E42EA0, 0x00E421E0,
                { 0x84, 0xC0, 0x75, 0x25, 0x00 }, { 0x48, 0x8B, 0xDE, 0x00, 0x00 }, 4, 3 }
        };
        const EngineAddressProfile* g_addresses{};

        Vec3Snapshot ReadVec3(std::uintptr_t address)
        {
            const auto* values = reinterpret_cast<const float*>(address);
            return { values[0], values[1], values[2] };
        }

        struct Equipped
        {
            void* weapon{};
            void* instance{};
            void* slot{};
            std::uint32_t index{ 0xFFFFFFFFu }, pad{};
            void* data{};
        };
        static_assert(sizeof(Equipped) == 0x28);

        void ReleaseEquipped(void* instance, void* data) noexcept
        {
            if (data && InterlockedDecrement(reinterpret_cast<long*>(static_cast<char*>(data) + 8)) == 0) {
                const auto vtable = *reinterpret_cast<const std::uintptr_t*>(data);
                const auto release = reinterpret_cast<void(*)(void*)>(
                    *reinterpret_cast<const std::uintptr_t*>(vtable + 8));
                release(data);
            }
            if (instance && InterlockedDecrement(reinterpret_cast<long*>(static_cast<char*>(instance) + 8)) == 0) {
                const auto vtable = *reinterpret_cast<const std::uintptr_t*>(instance);
                const auto release = reinterpret_cast<void(*)(void*, int)>(vtable);
                release(instance, 1);
            }
        }

        struct StringEntry
        {
            const StringEntry* next;
            std::uint32_t state;
            std::uint32_t length;
            const StringEntry* externData;
            char data[1];
        };
        static_assert(offsetof(StringEntry, externData) == 0x10);
        static_assert(offsetof(StringEntry, data) == 0x18);

        void ReadNodeName(std::uintptr_t node, NodeTransformSnapshot& out) noexcept
        {
            const StringEntry* entry{};
            __try {
                entry = *reinterpret_cast<const StringEntry* const*>(node + kNodeNameOffset);
                while (entry && (entry->state & 0x4000u) != 0) {
                    entry = entry->externData;
                }
            } __except (EXCEPTION_EXECUTE_HANDLER) {
                entry = nullptr;
            }
            if (!entry) {
                return;
            }

            __try {
                const auto looksWide = entry->data[0] != '\0' && entry->data[1] == '\0';
                if (looksWide) {
                    const auto converted = WideCharToMultiByte(CP_UTF8, 0,
                        reinterpret_cast<const wchar_t*>(entry->data), -1,
                        out.nodeName, static_cast<int>(sizeof(out.nodeName)), nullptr, nullptr);
                    if (converted == 0) {
                        out.nodeName[0] = '\0';
                    }
                } else {
                    strncpy_s(out.nodeName, sizeof(out.nodeName), entry->data, _TRUNCATE);
                }
            } __except (EXCEPTION_EXECUTE_HANDLER) {
                out.nodeName[0] = '\0';
            }
        }
    }

    bool ConfigureRuntime(std::uint32_t runtimeVersion) noexcept
    {
        if (runtimeVersion == RUNTIME_VERSION_1_10_163) {
            g_addresses = &kOgAddresses;
            return true;
        }
        if (runtimeVersion == MAKE_EXE_VERSION(1, 11, 240)) {
            g_addresses = &kAeAddresses;
            return true;
        }
        g_addresses = nullptr;
        return false;
    }

    const EngineAddressProfile& Addresses() noexcept
    {
        return *g_addresses;
    }

    const char* RuntimeName() noexcept
    {
        return g_addresses ? g_addresses->name : "unsupported";
    }

    std::uintptr_t ModuleBase() noexcept
    {
        static const auto base = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
        return base;
    }

    const void* Player() noexcept
    {
        __try {
            return *reinterpret_cast<const void* const*>(ModuleBase() + Addresses().player);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            return nullptr;
        }
    }

    bool IsPlayer(const void* candidate) noexcept
    {
        return candidate && candidate == Player();
    }

    bool IsInPowerArmor(const void* actor) noexcept
    {
        if (!actor) {
            return true;
        }

        __try {
            using ActorInPowerArmorFn = bool (*)(const void* actor);
            const auto actorInPowerArmor = reinterpret_cast<ActorInPowerArmorFn>(
                ModuleBase() + Addresses().actorInPowerArmor);
            return actorInPowerArmor(actor);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            return true;
        }
    }

    std::uint32_t RawActorState(const void* actor) noexcept
    {
        if (!actor) {
            return 0;
        }
        __try {
            return *reinterpret_cast<const std::uint32_t*>(
                reinterpret_cast<std::uintptr_t>(actor) + kActorStateOffset);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            return 0;
        }
    }

    std::uint32_t WeaponState(const void* actor) noexcept
    {
        return (RawActorState(actor) >> 1) & 0x7;
    }

    std::uint32_t GunState(const void* actor) noexcept
    {
        return (RawActorState(actor) >> 14) & 0xF;
    }

    std::int32_t EquippedWeaponType(const void* actor, std::uint32_t equipIndex) noexcept
    {
        if (!actor) {
            return -1;
        }
        Equipped item{};
        __try {
            const auto process = *reinterpret_cast<const std::uintptr_t*>(
                reinterpret_cast<std::uintptr_t>(actor) + kActorProcessOffset);
            if (!process) {
                return -1;
            }
            using GetEquippedWeaponFn = bool (*)(const void* process, std::uint32_t equipIndex, Equipped* out);
            const auto getEquippedWeapon = reinterpret_cast<GetEquippedWeaponFn>(
                Engine::ModuleBase() + Addresses().getEquippedWeapon);
            if (!getEquippedWeapon(reinterpret_cast<const void*>(process), equipIndex, &item) || !item.weapon) {
                ReleaseEquipped(item.instance, item.data);
                return -1;
            }
            const auto type = *reinterpret_cast<const std::uint8_t*>(
                reinterpret_cast<std::uintptr_t>(item.weapon) + kWeaponTypeOffset);
            ReleaseEquipped(item.instance, item.data);
            return type;
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            ReleaseEquipped(item.instance, item.data);
            return -1;
        }
    }

    bool IsGrenadeThrowActive(const void* actor) noexcept
    {
        if (EquippedWeaponType(actor, 2) != 0xA) {
            return false;
        }
        __try {
            using IsAttackingFn = bool (*)(const void* actor, std::uint32_t equipIndex);
            const auto isAttacking = reinterpret_cast<IsAttackingFn>(ModuleBase() + Addresses().isAttacking);
            return isAttacking(actor, 2);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            return true;
        }
    }

    bool IsAimingDownSights(const void* actor) noexcept
    {
        const auto gunState = GunState(actor);
        return gunState == 6 || gunState == 8;
    }

    std::uint32_t FormId(const void* form) noexcept
    {
        if (!form) {
            return 0;
        }

        __try {
            return *reinterpret_cast<const std::uint32_t*>(
                reinterpret_cast<std::uintptr_t>(form) + kFormIdOffset);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            return 0;
        }
    }

    LaunchDataSnapshot CopyLaunchData(const LaunchDataView& data) noexcept
    {
        LaunchDataSnapshot result{};
        result.origin = data.origin;
        result.projectileBase = data.projectileBase;
        result.shooter = data.shooter;
        result.weapon[0] = data.weapon[0];
        result.weapon[1] = data.weapon[1];
        result.equipIndex = data.equipIndex;
        result.zAngle = data.zAngle;
        result.xAngle = data.xAngle;
        result.yAngle = data.yAngle;
        result.deferInitialization = data.deferInitialization;
        return result;
    }

    namespace
    {
        bool ReadTransform(const void* node, std::uintptr_t transformOffset,
            NodeTransformSnapshot& out) noexcept
        {
            if (!node) {
                return false;
            }

            NodeTransformSnapshot result{};
            __try {
                const auto base = reinterpret_cast<std::uintptr_t>(node);
                ReadNodeName(base, result);

                const auto transform = base + transformOffset;
                for (std::size_t row = 0; row < 3; ++row) {
                    for (std::size_t column = 0; column < 3; ++column) {
                        result.rotation[row][column] = *reinterpret_cast<const float*>(
                            transform + (column * 4 + row) * sizeof(float));
                    }
                }
                result.position = ReadVec3(transform + kTransformPositionOffset);
                result.scale = *reinterpret_cast<const float*>(transform + kTransformScaleOffset);
            } __except (EXCEPTION_EXECUTE_HANDLER) {
                return false;
            }

            for (const auto& row : result.rotation) {
                for (const float value : row) {
                    if (!std::isfinite(value)) {
                        return false;
                    }
                }
            }
            if (!IsFinite(result.position) || !std::isfinite(result.scale)) {
                return false;
            }

            out = result;
            return true;
        }
    }

    bool ReadNodeTransform(const void* node, NodeTransformSnapshot& out) noexcept
    {
        return ReadTransform(node, kNodeWorldTransformOffset, out);
    }

    bool ReadLocalTransform(const void* node, NodeTransformSnapshot& out) noexcept
    {
        return ReadTransform(node, kNodeLocalTransformOffset, out);
    }

    bool IsNiNode(const void* object) noexcept
    {
        if (!object) {
            return false;
        }
        try {
            using DynamicCastFn = void* (*)(void*, std::int32_t, void*, void*, std::int32_t);
            const auto dynamicCast = reinterpret_cast<DynamicCastFn>(
                ModuleBase() + Addresses().rtDynamicCast);
            return dynamicCast(
                const_cast<void*>(object),
                0,
                reinterpret_cast<void*>(ModuleBase() + Addresses().niAVObjectTypeInfo),
                reinterpret_cast<void*>(ModuleBase() + Addresses().niNodeTypeInfo),
                0) != nullptr;
        } catch (...) {
            return false;
        }
    }

    bool IsFinite(Vec3Snapshot value) noexcept
    {
        return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
    }

    float Dot(Vec3Snapshot a, Vec3Snapshot b) noexcept
    {
        return a.x * b.x + a.y * b.y + a.z * b.z;
    }

    Vec3Snapshot Subtract(Vec3Snapshot a, Vec3Snapshot b) noexcept
    {
        return { a.x - b.x, a.y - b.y, a.z - b.z };
    }

    float Length(Vec3Snapshot value) noexcept
    {
        const auto squared = Dot(value, value);
        return std::isfinite(squared) && squared >= 0.0F ? std::sqrt(squared) : 0.0F;
    }

    bool TryNormalize(Vec3Snapshot value, Vec3Snapshot& out) noexcept
    {
        const auto length = Length(value);
        if (!IsFinite(value) || length <= kNormalizationEpsilon) {
            return false;
        }

        out = { value.x / length, value.y / length, value.z / length };
        return IsFinite(out);
    }

    Vec3Snapshot DirectionFromAngles(float zAngle, float xAngle) noexcept
    {
        if (!std::isfinite(zAngle) || !std::isfinite(xAngle)) {
            const auto invalid = std::numeric_limits<float>::quiet_NaN();
            return { invalid, invalid, invalid };
        }

        const auto pitch = std::cos(xAngle);
        return {
            std::sin(zAngle) * pitch,
            std::cos(zAngle) * pitch,
            -std::sin(xAngle)
        };
    }

    float AngleDegrees(Vec3Snapshot a, Vec3Snapshot b) noexcept
    {
        Vec3Snapshot normalizedA{}, normalizedB{};
        if (!TryNormalize(a, normalizedA) || !TryNormalize(b, normalizedB)) {
            return -1.0F;
        }

        const auto cosine = std::clamp(Dot(normalizedA, normalizedB), -1.0F, 1.0F);
        return std::acos(cosine) * 57.29577951308232F;
    }
}
