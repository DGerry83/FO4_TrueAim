#include "PoseProbe.h"

#include "BaselineRecorder.h"
#include "CameraProbe.h"
#include "Engine.h"
#include "Log.h"
#include "PluginServices.h"
#include "Settings.h"
#include "TaskScheduler.h"

#include <Windows.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <new>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>

namespace TrueAim::PoseProbe
{
    namespace
    {
        constexpr std::uintptr_t kParentOffset = 0x28;
        constexpr std::uintptr_t kChildrenOffset = 0x128;
        constexpr std::uintptr_t kChildCountOffset = 0x132;
        constexpr std::uint64_t kStartupDelayMs = 1000;
        constexpr std::uint32_t kMaxDepth = 64;
        constexpr std::uint32_t kMaxTreeDepth = 32;
        constexpr std::uint32_t kMaxChildren = 64;
        constexpr std::size_t kMaxVisitedNodes = 1024;
        constexpr std::size_t kMaxFeet = 8;
        constexpr std::uint32_t kCameraLogInterval = 6;
        constexpr std::uint32_t kMotionLogInterval = 30;
        constexpr std::uint32_t kAimPasses = 8;
        constexpr float kPassBlend = 0.5F;
        constexpr float kPassConvergenceDegrees = 0.1F;
        constexpr float kMaxFocusDistance = 69991.25F;
        constexpr float kMaxCorrectionDegrees = 15.0F;
        constexpr float kHipMaxCorrectionDegrees = 15.0F;
        constexpr float kSmoothingRate = 12.0F;
        constexpr float kEntryRampSeconds = 0.075F;
        constexpr float kPi = 3.14159265358979323846F;

        struct Matrix3
        {
            float values[3][3]{};
        };

        struct Quaternion
        {
            float w{ 1.0F }, x{}, y{}, z{};
        };

        struct ActorAimSample
        {
            bool anglesValid{};
            float heading{};
            float looking{};
            bool vectorValid{};
            Vec3Snapshot origin{};
            Vec3Snapshot direction{};
        };

        struct CorrectionVtable
        {
            void* rttiLocator{};
            std::array<void*, 0x43> functions{};
        };

        std::uint32_t sampleIndex{};
        std::uint64_t nextSampleTick{};
        std::atomic_bool stopped{};
        std::atomic_bool started{};
        bool hierarchyLogged{};
        bool cameraErrorLogged{};
        bool targetErrorLogged{};
        bool updateExceptionLogged{};
        std::size_t nonNodeLeafCount{};
        std::size_t pointerReadExceptions{};
        bool correctionActive{};
        bool correctionInitialized{};
        const void* rootNode{};
        const void* leftHand{};
        const void* rightHand{};
        const void* weaponNode{};
        const void* correctionNode{};
        const void* correctionParent{};
        const void* targetNode{};
        std::array<void*, 0x43> correctionSourceVtable{};
        CorrectionVtable correctionVtable{};
        void* originalUpdateControllersFn{};
        void* originalUpdateTransformsFn{};
        void* originalUpdateWorldDataFn{};
        bool correctionVtableInitialized{};
        const void* installedCorrectionNode{};
        void* const* installedOriginalVtable{};
        std::recursive_mutex correctionMutex;
        std::thread::id lastEngineUpdateThreadId{};
        std::atomic<std::uint32_t> taskGeneration{ 1 };
        std::uint32_t internalUpdateDepth{};
        std::uint64_t engineControllerCalls{};
        std::uint64_t engineTransformCalls{};
        std::uint64_t engineWorldCalls{};
        std::uint64_t engineReapplyChanges{};
        std::uint64_t lastEngineUpdateTick{};
        bool lastEngineLocalMatches{};
        NodeTransformSnapshot originalLocal{};
        NodeTransformSnapshot lastWrittenLocal{};
        Quaternion smoothedCorrection{};
        Quaternion entryFromCorrection{};
        Quaternion lastDisplayedCorrection{};
        Quaternion exitFromCorrection{};
        Quaternion exitCorrection{};
        std::uint64_t lastCorrectionTick{};
        std::uint64_t correctionStartTick{};
        std::uint64_t exitStartTick{};
        bool exitRamping{};
        std::array<const void*, kMaxFeet> footNodes{};
        std::size_t footCount{};
        std::array<const void*, kMaxVisitedNodes> visitedNodes{};
        std::size_t visitedCount{};

        const void* ReadPointer(std::uintptr_t address) noexcept
        {
            __try {
                return *reinterpret_cast<const void* const*>(address);
            } __except (EXCEPTION_EXECUTE_HANDLER) {
                ++pointerReadExceptions;
                return nullptr;
            }
        }

        std::uint16_t ReadU16(std::uintptr_t address) noexcept
        {
            __try {
                return *reinterpret_cast<const std::uint16_t*>(address);
            } __except (EXCEPTION_EXECUTE_HANDLER) {
                ++pointerReadExceptions;
                return 0;
            }
        }

        const void* Parent(const void* node) noexcept
        {
            return node ? ReadPointer(reinterpret_cast<std::uintptr_t>(node) + kParentOffset) : nullptr;
        }

        const void* GetFireNode(const void* player) noexcept
        {
            __try {
                using GetFireNodeFn = const void* (*)(const void* actor, std::uint32_t equipIndex);
                const auto getFireNode = reinterpret_cast<GetFireNodeFn>(
                    Engine::ModuleBase() + Engine::Addresses().fireNode);
                return getFireNode(player, 0);
            } __except (EXCEPTION_EXECUTE_HANDLER) {
                return nullptr;
            }
        }

        struct UpdateData
        {
            float time;
            void* camera;
            std::uint32_t flags;
            std::uint32_t renderObjects;
            std::uint32_t fadeNodeDepth;
            std::uint32_t pad1C;
        };
        static_assert(sizeof(UpdateData) == 0x20);

        using UpdateTransformsFn = void (*)(const void* node, UpdateData* data);

        void UpdateTransforms(const void* node) noexcept
        {
            __try {
                auto** vtable = *reinterpret_cast<void***>(const_cast<void*>(node));
                if (!vtable) {
                    return;
                }

                const auto update = reinterpret_cast<UpdateTransformsFn>(vtable[0x36]);
                if (update) {
                    UpdateData data{};
                    ++internalUpdateDepth;
                    __try {
                        update(node, &data);
                    } __finally {
                        --internalUpdateDepth;
                    }
                }
            } __except (EXCEPTION_EXECUTE_HANDLER) {
            }
        }

        void WriteLocalTransform(const void* node, const NodeTransformSnapshot& transform) noexcept
        {
            __try {
                const auto local = reinterpret_cast<std::uintptr_t>(node) + 0x30;
                for (std::size_t row = 0; row < 3; ++row) {
                    for (std::size_t column = 0; column < 3; ++column) {
                        *reinterpret_cast<float*>(local + (column * 4 + row) * sizeof(float)) =
                            transform.rotation[row][column];
                    }
                }
                *reinterpret_cast<float*>(local + 0x30) = transform.position.x;
                *reinterpret_cast<float*>(local + 0x34) = transform.position.y;
                *reinterpret_cast<float*>(local + 0x38) = transform.position.z;
                *reinterpret_cast<float*>(local + 0x3C) = transform.scale;
            } __except (EXCEPTION_EXECUTE_HANDLER) {
            }
        }

        bool SameTransform(const NodeTransformSnapshot& a, const NodeTransformSnapshot& b) noexcept
        {
            return std::memcmp(a.rotation, b.rotation, sizeof(a.rotation)) == 0 &&
                a.position.x == b.position.x && a.position.y == b.position.y &&
                a.position.z == b.position.z && a.scale == b.scale;
        }

        Matrix3 ToMatrix(const float source[3][3]) noexcept
        {
            Matrix3 result{};
            for (std::size_t row = 0; row < 3; ++row) {
                for (std::size_t column = 0; column < 3; ++column) {
                    result.values[row][column] = source[row][column];
                }
            }
            return result;
        }

        void CopyMatrix(const Matrix3& source, float destination[3][3]) noexcept
        {
            for (std::size_t row = 0; row < 3; ++row) {
                for (std::size_t column = 0; column < 3; ++column) {
                    destination[row][column] = source.values[row][column];
                }
            }
        }

        Matrix3 Multiply(const Matrix3& a, const Matrix3& b) noexcept
        {
            Matrix3 result{};
            for (std::size_t row = 0; row < 3; ++row) {
                for (std::size_t column = 0; column < 3; ++column) {
                    for (std::size_t index = 0; index < 3; ++index) {
                        result.values[row][column] += a.values[row][index] * b.values[index][column];
                    }
                }
            }
            return result;
        }

        Matrix3 Inverse(const Matrix3& a, bool& valid) noexcept
        {
            const auto& m = a.values;
            const auto determinant =
                m[0][0] * (m[1][1] * m[2][2] - m[1][2] * m[2][1]) -
                m[0][1] * (m[1][0] * m[2][2] - m[1][2] * m[2][0]) +
                m[0][2] * (m[1][0] * m[2][1] - m[1][1] * m[2][0]);
            if (!std::isfinite(determinant) || std::fabs(determinant) <= 1.0e-8F) {
                valid = false;
                return {};
            }

            const auto inverseDeterminant = 1.0F / determinant;
            Matrix3 result{};
            result.values[0][0] = (m[1][1] * m[2][2] - m[1][2] * m[2][1]) * inverseDeterminant;
            result.values[0][1] = (m[0][2] * m[2][1] - m[0][1] * m[2][2]) * inverseDeterminant;
            result.values[0][2] = (m[0][1] * m[1][2] - m[0][2] * m[1][1]) * inverseDeterminant;
            result.values[1][0] = (m[1][2] * m[2][0] - m[1][0] * m[2][2]) * inverseDeterminant;
            result.values[1][1] = (m[0][0] * m[2][2] - m[0][2] * m[2][0]) * inverseDeterminant;
            result.values[1][2] = (m[0][2] * m[1][0] - m[0][0] * m[1][2]) * inverseDeterminant;
            result.values[2][0] = (m[1][0] * m[2][1] - m[1][1] * m[2][0]) * inverseDeterminant;
            result.values[2][1] = (m[0][1] * m[2][0] - m[0][0] * m[2][1]) * inverseDeterminant;
            result.values[2][2] = (m[0][0] * m[1][1] - m[0][1] * m[1][0]) * inverseDeterminant;
            valid = true;
            return result;
        }

        Vec3Snapshot Cross(Vec3Snapshot a, Vec3Snapshot b) noexcept
        {
            return {
                a.y * b.z - a.z * b.y,
                a.z * b.x - a.x * b.z,
                a.x * b.y - a.y * b.x
            };
        }

        Quaternion Negate(Quaternion value) noexcept
        {
            return { -value.w, -value.x, -value.y, -value.z };
        }

        Quaternion Normalize(Quaternion value) noexcept
        {
            const auto length = std::sqrt(value.w * value.w + value.x * value.x +
                value.y * value.y + value.z * value.z);
            if (!std::isfinite(length) || length <= 1.0e-8F) {
                return {};
            }
            return { value.w / length, value.x / length, value.y / length, value.z / length };
        }

        Quaternion FromMatrix(const Matrix3& matrix) noexcept
        {
            const auto& m = matrix.values;
            Quaternion result{};
            const auto trace = m[0][0] + m[1][1] + m[2][2];
            if (trace > 0.0F) {
                const auto scale = std::sqrt(trace + 1.0F) * 2.0F;
                result = { 0.25F * scale, (m[2][1] - m[1][2]) / scale,
                    (m[0][2] - m[2][0]) / scale, (m[1][0] - m[0][1]) / scale };
            } else if (m[0][0] > m[1][1] && m[0][0] > m[2][2]) {
                const auto scale = std::sqrt(1.0F + m[0][0] - m[1][1] - m[2][2]) * 2.0F;
                result = { (m[2][1] - m[1][2]) / scale, 0.25F * scale,
                    (m[0][1] + m[1][0]) / scale, (m[0][2] + m[2][0]) / scale };
            } else if (m[1][1] > m[2][2]) {
                const auto scale = std::sqrt(1.0F + m[1][1] - m[0][0] - m[2][2]) * 2.0F;
                result = { (m[0][2] - m[2][0]) / scale, (m[0][1] + m[1][0]) / scale,
                    0.25F * scale, (m[1][2] + m[2][1]) / scale };
            } else {
                const auto scale = std::sqrt(1.0F + m[2][2] - m[0][0] - m[1][1]) * 2.0F;
                result = { (m[1][0] - m[0][1]) / scale, (m[0][2] + m[2][0]) / scale,
                    (m[1][2] + m[2][1]) / scale, 0.25F * scale };
            }
            return Normalize(result);
        }

        Matrix3 ToMatrix(Quaternion value) noexcept
        {
            const auto q = Normalize(value);
            Matrix3 result{};
            result.values[0][0] = 1.0F - 2.0F * (q.y * q.y + q.z * q.z);
            result.values[0][1] = 2.0F * (q.x * q.y - q.z * q.w);
            result.values[0][2] = 2.0F * (q.x * q.z + q.y * q.w);
            result.values[1][0] = 2.0F * (q.x * q.y + q.z * q.w);
            result.values[1][1] = 1.0F - 2.0F * (q.x * q.x + q.z * q.z);
            result.values[1][2] = 2.0F * (q.y * q.z - q.x * q.w);
            result.values[2][0] = 2.0F * (q.x * q.z - q.y * q.w);
            result.values[2][1] = 2.0F * (q.y * q.z + q.x * q.w);
            result.values[2][2] = 1.0F - 2.0F * (q.x * q.x + q.y * q.y);
            return result;
        }

        Quaternion RotationBetween(Vec3Snapshot from, Vec3Snapshot to) noexcept
        {
            const auto cosine = std::clamp(Engine::Dot(from, to), -1.0F, 1.0F);
            if (cosine < -0.999999F) {
                const Vec3Snapshot basis = std::fabs(from.x) < 0.9F
                    ? Vec3Snapshot{ 1.0F, 0.0F, 0.0F }
                    : Vec3Snapshot{ 0.0F, 1.0F, 0.0F };
                Vec3Snapshot axis{};
                if (!Engine::TryNormalize(Cross(basis, from), axis)) {
                    return {};
                }
                return { 0.0F, axis.x, axis.y, axis.z };
            }
            const auto axis = Cross(from, to);
            return Normalize({ 1.0F + cosine, axis.x, axis.y, axis.z });
        }

        float CorrectionDegrees(Quaternion value) noexcept
        {
            const auto q = Normalize(value);
            return 2.0F * std::acos(std::clamp(std::fabs(q.w), 0.0F, 1.0F)) * 180.0F / kPi;
        }

        Quaternion LimitCorrection(Quaternion value, float maxDegrees) noexcept
        {
            auto q = Normalize(value);
            if (q.w < 0.0F) {
                q = Negate(q);
            }
            const auto angle = CorrectionDegrees(q);
            if (angle <= maxDegrees) {
                return q;
            }

            const auto axisLength = std::sqrt((std::max)(0.0F, 1.0F - q.w * q.w));
            if (axisLength <= 1.0e-8F) {
                return {};
            }
            const auto halfAngle = maxDegrees * kPi / 360.0F;
            const auto scale = std::sin(halfAngle) / axisLength;
            return { std::cos(halfAngle), q.x * scale, q.y * scale, q.z * scale };
        }

        Quaternion Blend(Quaternion current, Quaternion target, float amount) noexcept
        {
            current = Normalize(current);
            target = Normalize(target);
            auto cosine = current.w * target.w + current.x * target.x +
                current.y * target.y + current.z * target.z;
            if (cosine < 0.0F) {
                target = Negate(target);
                cosine = -cosine;
            }
            if (cosine > 0.9995F) {
                return Normalize({
                    current.w + amount * (target.w - current.w),
                    current.x + amount * (target.x - current.x),
                    current.y + amount * (target.y - current.y),
                    current.z + amount * (target.z - current.z)
                });
            }

            const auto angle = std::acos(std::clamp(cosine, -1.0F, 1.0F));
            const auto sine = std::sin(angle);
            if (std::fabs(sine) <= 1.0e-8F) {
                return current;
            }
            const auto currentWeight = std::sin((1.0F - amount) * angle) / sine;
            const auto targetWeight = std::sin(amount * angle) / sine;
            return Normalize({
                currentWeight * current.w + targetWeight * target.w,
                currentWeight * current.x + targetWeight * target.x,
                currentWeight * current.y + targetWeight * target.y,
                currentWeight * current.z + targetWeight * target.z
            });
        }

        Vec3Snapshot Transform(const Matrix3& matrix, Vec3Snapshot value) noexcept
        {
            return {
                matrix.values[0][0] * value.x + matrix.values[0][1] * value.y + matrix.values[0][2] * value.z,
                matrix.values[1][0] * value.x + matrix.values[1][1] * value.y + matrix.values[1][2] * value.z,
                matrix.values[2][0] * value.x + matrix.values[2][1] * value.y + matrix.values[2][2] * value.z
            };
        }

        void LogTransform(std::string_view label, const NodeTransformSnapshot& transform)
        {
            if (!Settings::DebugLogging()) {
                return;
            }
            std::ostringstream out;
            out << "M3B " << label << " name=\"" << transform.nodeName
                << "\" pos=(" << transform.position.x << ',' << transform.position.y << ',' << transform.position.z
                << ") rows=((" << transform.rotation[0][0] << ',' << transform.rotation[0][1] << ',' << transform.rotation[0][2]
                << ")(" << transform.rotation[1][0] << ',' << transform.rotation[1][1] << ',' << transform.rotation[1][2]
                << ")(" << transform.rotation[2][0] << ',' << transform.rotation[2][1] << ',' << transform.rotation[2][2]
                << ")) scale=" << transform.scale;
            Log::Write(out.str());
        }

        void LogNode(std::string_view label, const void* node)
        {
            NodeTransformSnapshot local{}, world{};
            if (!Engine::ReadLocalTransform(node, local) || !Engine::ReadNodeTransform(node, world)) {
                std::ostringstream out;
                out << "M3B " << label << " transform read failed";
                Log::Write(out.str());
                return;
            }

            LogTransform(std::string(label) + " local", local);
            LogTransform(std::string(label) + " world", world);
        }

        void LogChildren(const void* node)
        {
            if (!Settings::DebugLogging() || !Engine::IsNiNode(node)) {
                return;
            }
            const auto nodeAddress = reinterpret_cast<std::uintptr_t>(node);
            const auto* children = static_cast<const void* const*>(ReadPointer(nodeAddress + kChildrenOffset));
            const auto count = (std::min)(ReadU16(nodeAddress + kChildCountOffset),
                static_cast<std::uint16_t>(kMaxChildren));
            for (std::uint16_t index = 0; index < count; ++index) {
                const auto* child = ReadPointer(reinterpret_cast<std::uintptr_t>(children) + index * sizeof(void*));
                if (!child) {
                    continue;
                }

                NodeTransformSnapshot childInfo{};
                if (Engine::ReadNodeTransform(child, childInfo)) {
                    std::ostringstream out;
                    out << "M3B child index=" << index << " name=\"" << childInfo.nodeName << '"';
                    Log::Write(out.str());
                }
            }
        }

        void LogPath(const void* node, std::string_view label, bool includeChildren)
        {
            if (!Settings::DebugLogging()) {
                return;
            }
            const auto* current = node;
            for (std::uint32_t depth = 0; current && depth < kMaxDepth; ++depth) {
                std::ostringstream nodeLabel;
                nodeLabel << label << " depth=" << depth;
                LogNode(nodeLabel.str(), current);
                if (includeChildren) {
                    LogChildren(current);
                }
                current = Parent(current);
            }
        }

        bool ContainsInsensitive(std::string_view value, std::string_view needle) noexcept
        {
            if (needle.empty() || value.size() < needle.size()) {
                return false;
            }
            for (std::size_t offset = 0; offset + needle.size() <= value.size(); ++offset) {
                bool matches = true;
                for (std::size_t index = 0; index < needle.size(); ++index) {
                    const auto a = static_cast<unsigned char>(value[offset + index]);
                    const auto b = static_cast<unsigned char>(needle[index]);
                    if (std::tolower(a) != std::tolower(b)) {
                        matches = false;
                        break;
                    }
                }
                if (matches) {
                    return true;
                }
            }
            return false;
        }

        bool AlreadyVisited(const void* node) noexcept
        {
            for (std::size_t index = 0; index < visitedCount; ++index) {
                if (visitedNodes[index] == node) {
                    return true;
                }
            }
            return false;
        }

        void ScanTree(const void* node, std::uint32_t depth)
        {
            if (!node || depth > kMaxTreeDepth || visitedCount >= kMaxVisitedNodes || AlreadyVisited(node)) {
                return;
            }
            visitedNodes[visitedCount++] = node;

            NodeTransformSnapshot info{};
            if (!Engine::ReadNodeTransform(node, info)) {
                return;
            }
            const std::string_view name(info.nodeName);
            if (std::strcmp(info.nodeName, "WEAPON_Offset") == 0 || std::strcmp(info.nodeName, "Weapon") == 0) {
                return;
            }
            if (Settings::DebugLogging()) {
                std::ostringstream out;
                out << "M3B tree node depth=" << depth << " name=\"" << info.nodeName << '"';
                Log::Write(out.str());
            }

            if (!Engine::IsNiNode(node)) {
                ++nonNodeLeafCount;
                return;
            }

            if (std::strcmp(info.nodeName, "LArm_Hand") == 0) {
                leftHand = node;
            } else if (!leftHand && ContainsInsensitive(name, "larm") && ContainsInsensitive(name, "hand")) {
                leftHand = node;
            }
            if (ContainsInsensitive(name, "foot") && footCount < kMaxFeet) {
                footNodes[footCount++] = node;
            }

            const auto address = reinterpret_cast<std::uintptr_t>(node);
            const auto* children = static_cast<const void* const*>(ReadPointer(address + kChildrenOffset));
            if (!children) {
                return;
            }
            const auto count = (std::min)(ReadU16(address + kChildCountOffset),
                static_cast<std::uint16_t>(kMaxChildren));
            for (std::uint16_t index = 0; index < count; ++index) {
                ScanTree(ReadPointer(reinterpret_cast<std::uintptr_t>(children) + index * sizeof(void*)), depth + 1);
            }
        }

        void BuildHierarchy(const void* fireNode)
        {
            rootNode = fireNode;
            const void* skeletonRoot = nullptr;
            const auto* current = fireNode;
            for (std::uint32_t depth = 0; current && depth < kMaxDepth; ++depth) {
                NodeTransformSnapshot info{};
                if (Engine::ReadNodeTransform(current, info)) {
                    if (!rightHand && std::strcmp(info.nodeName, "RArm_Hand") == 0) {
                        rightHand = current;
                    }
                    if (!weaponNode && std::strcmp(info.nodeName, "Weapon") == 0) {
                        weaponNode = current;
                    }
                    if (std::strcmp(info.nodeName, "skeleton.nif") == 0) {
                        skeletonRoot = current;
                    }
                }
                rootNode = current;
                current = Parent(current);
            }
            if (skeletonRoot) {
                rootNode = skeletonRoot;
            }
            LogPath(fireNode, "right_ancestor", true);
            ScanTree(rootNode, 0);
            if (leftHand) {
                LogPath(leftHand, "left_ancestor", true);
            } else if (Settings::DebugLogging()) {
                Log::Write("M3B left hand not found");
            }

            if (Settings::DebugLogging()) {
                std::ostringstream out;
                out << "M3B capture summary visited=" << visitedCount << " feet=" << footCount
                    << " non_node_leaves=" << nonNodeLeafCount
                    << " pointer_read_exceptions=" << pointerReadExceptions
                    << " transform_read_exceptions=" << Engine::TransformReadExceptionCount()
                    << " root=" << rootNode << " leftHand=" << leftHand
                    << " rightHand=" << rightHand << " weapon=" << weaponNode;
                Log::Write(out.str());
            }
        }

        void LogGrip(std::string_view side, const void* hand)
        {
            if (!Settings::DebugLogging() || !hand || !weaponNode) {
                return;
            }
            NodeTransformSnapshot handWorld{}, weaponWorld{};
            if (!Engine::ReadNodeTransform(hand, handWorld) ||
                !Engine::ReadNodeTransform(weaponNode, weaponWorld)) {
                return;
            }
            bool invertible = false;
            const auto inverse = Inverse(ToMatrix(weaponWorld.rotation), invertible);
            if (!invertible) {
                return;
            }

            const auto relativePosition = Transform(inverse,
                Engine::Subtract(handWorld.position, weaponWorld.position));
            const auto relativeRotation = Multiply(inverse, ToMatrix(handWorld.rotation));
            std::ostringstream out;
            out << "M3B grip side=" << side
                << " relative_pos=(" << relativePosition.x << ',' << relativePosition.y << ',' << relativePosition.z << ')'
                << " relative_rows=((" << relativeRotation.values[0][0] << ',' << relativeRotation.values[0][1] << ',' << relativeRotation.values[0][2]
                << ")(" << relativeRotation.values[1][0] << ',' << relativeRotation.values[1][1] << ',' << relativeRotation.values[1][2]
                << ")(" << relativeRotation.values[2][0] << ',' << relativeRotation.values[2][1] << ',' << relativeRotation.values[2][2]
                << ")) scale_ratio=" << handWorld.scale / weaponWorld.scale;
            Log::Write(out.str());
        }

        ActorAimSample ReadActorAim(const void* player) noexcept
        {
            ActorAimSample result{};
            __try {
                auto** vtable = *reinterpret_cast<void***>(const_cast<void*>(player));
                if (!vtable) {
                    return result;
                }
                using GetEyeAnglesFn = void (*)(const void* actor, float& heading, float& looking);
                const auto getEyeAngles = reinterpret_cast<GetEyeAnglesFn>(vtable[0xE6]);
                if (getEyeAngles) {
                    getEyeAngles(player, result.heading, result.looking);
                    result.anglesValid = std::isfinite(result.heading) && std::isfinite(result.looking);
                }
                using GetEyeVectorFn = void (*)(const void* actor, Vec3Snapshot& origin,
                    Vec3Snapshot& direction, bool includeCameraOffset);
                const auto getEyeVector = reinterpret_cast<GetEyeVectorFn>(vtable[0xE7]);
                if (getEyeVector) {
                    getEyeVector(player, result.origin, result.direction, false);
                    Vec3Snapshot normalized{};
                    result.vectorValid = Engine::IsFinite(result.origin) &&
                        Engine::TryNormalize(result.direction, normalized);
                    if (result.vectorValid) {
                        result.direction = normalized;
                    }
                }
            } __except (EXCEPTION_EXECUTE_HANDLER) {
                result = ActorAimSample{};
            }
            return result;
        }

        void LogCameraAndActor(const void* player, bool ads, std::uint64_t now,
            const CameraFocusSample& camera, std::int32_t weaponType, bool grenadeActive)
        {
            if (!Settings::DebugLogging()) {
                return;
            }
            const auto actor = ReadActorAim(player);
            std::ostringstream out;
            out << "M3B motion sample index=" << sampleIndex << " tick=" << now
                << " ads=" << ads << " camera_state=" << camera.cameraState
                << " weapon_state=" << Engine::WeaponState(player)
                << " gun_state=" << Engine::GunState(player)
                << " equipped_type=" << weaponType
                << " grenade_active=" << grenadeActive
                << " focus_hit=" << camera.focusHit
                << " focus_distance=" << Engine::Length(Engine::Subtract(camera.focus, camera.eye))
                << " eye=(" << camera.eye.x << ',' << camera.eye.y << ',' << camera.eye.z << ')'
                << " forward=(" << camera.forward.x << ',' << camera.forward.y << ',' << camera.forward.z << ')'
                << " focus=(" << camera.focus.x << ',' << camera.focus.y << ',' << camera.focus.z << ')'
                << " actor_angles_valid=" << actor.anglesValid
                << " actor_heading=" << actor.heading << " actor_looking=" << actor.looking
                << " actor_vector_valid=" << actor.vectorValid
                << " actor_eye_origin=(" << actor.origin.x << ',' << actor.origin.y << ',' << actor.origin.z << ')'
                << " actor_eye_direction=(" << actor.direction.x << ',' << actor.direction.y << ',' << actor.direction.z << ')';
            Log::Write(out.str());
        }

        void LogMotion(const void* fireNode)
        {
            if (!Settings::DebugLogging()) {
                return;
            }
            LogPath(fireNode, "right_motion", false);
            if (leftHand) {
                LogPath(leftHand, "left_motion", false);
            }
            for (std::size_t index = 0; index < footCount; ++index) {
                std::ostringstream label;
                label << "foot_motion index=" << index;
                LogNode(label.str(), footNodes[index]);
            }
            LogGrip("R", rightHand);
            LogGrip("L", leftHand);
        }

        void ClearCorrectionState() noexcept
        {
            correctionActive = false;
            correctionInitialized = false;
            targetNode = nullptr;
            originalLocal = NodeTransformSnapshot{};
            lastWrittenLocal = NodeTransformSnapshot{};
            smoothedCorrection = Quaternion{};
            entryFromCorrection = Quaternion{};
            lastDisplayedCorrection = Quaternion{};
            exitFromCorrection = Quaternion{};
            exitCorrection = Quaternion{};
            lastCorrectionTick = 0;
            correctionStartTick = 0;
            exitStartTick = 0;
            exitRamping = false;
        }

        bool ReadTargetLocal(NodeTransformSnapshot& out) noexcept
        {
            if (!targetNode || !Engine::ReadLocalTransform(targetNode, out)) {
                return false;
            }
            const auto* expectedName = installedCorrectionNode == targetNode ? "Chest" : "Chest_Offset";
            return std::strcmp(out.nodeName, expectedName) == 0;
        }

        void Restore() noexcept
        {
            const auto wasActive = correctionActive;
            NodeTransformSnapshot current{};
            if (wasActive && ReadTargetLocal(current)) {
                WriteLocalTransform(targetNode, originalLocal);
                UpdateTransforms(targetNode);
            }
            ClearCorrectionState();
            if (wasActive && Settings::DebugLogging()) {
                Log::Write("M3B correction restored");
            }
        }

        void UpdateExitAim(std::uint64_t now) noexcept
        {
            if (!exitRamping) {
                if (!correctionActive) {
                    return;
                }
                exitRamping = true;
                exitStartTick = now;
                exitFromCorrection = lastDisplayedCorrection;
                exitCorrection = lastDisplayedCorrection;
            }

            const auto progress = std::clamp(
                (now - exitStartTick) / (1000.0F * kEntryRampSeconds), 0.0F, 1.0F);
            const auto eased = progress * progress * (3.0F - 2.0F * progress);
            exitCorrection = Blend(exitFromCorrection, Quaternion{}, eased);
            if (progress >= 1.0F) {
                exitRamping = false;
                Restore();
                return;
            }

            NodeTransformSnapshot current{};
            if (!ReadTargetLocal(current)) {
                Restore();
                return;
            }
            if (!SameTransform(current, lastWrittenLocal)) {
                originalLocal = current;
            }
            auto corrected = originalLocal;
            CopyMatrix(Multiply(ToMatrix(exitCorrection), ToMatrix(originalLocal.rotation)), corrected.rotation);
            WriteLocalTransform(correctionNode, corrected);
            UpdateTransforms(correctionNode);
            lastWrittenLocal = corrected;
            lastDisplayedCorrection = exitCorrection;

            if (Settings::DebugLogging() && sampleIndex % kMotionLogInterval == 0) {
                std::ostringstream out;
                out << "M3B exit sample index=" << sampleIndex << " tick=" << now
                    << " exit_blend=" << eased
                    << " applied_correction_deg=" << CorrectionDegrees(exitCorrection);
                Log::Write(out.str());
            }
        }

        void LogTargetFailure(std::string_view reason) noexcept
        {
            if (!Settings::DebugLogging() || targetErrorLogged) {
                return;
            }
            targetErrorLogged = true;
            std::ostringstream out;
            out << "M3B correction failure reason=" << reason;
            Log::Write(out.str());
        }

        bool ComputeAimRotation(const void* fireNode, const Matrix3& parentInverse,
            Vec3Snapshot focus, Matrix3& rotation, float& errorDegrees) noexcept
        {
            NodeTransformSnapshot muzzle{};
            if (!Engine::ReadNodeTransform(fireNode, muzzle)) {
                return false;
            }

            Vec3Snapshot currentWorld{}, desiredWorld{};
            if (!Engine::TryNormalize({ muzzle.rotation[0][1], muzzle.rotation[1][1], muzzle.rotation[2][1] },
                currentWorld) ||
                !Engine::TryNormalize(Engine::Subtract(focus, muzzle.position), desiredWorld)) {
                return false;
            }
            Vec3Snapshot currentParent{}, desiredParent{};
            if (!Engine::TryNormalize(Transform(parentInverse, currentWorld), currentParent) ||
                !Engine::TryNormalize(Transform(parentInverse, desiredWorld), desiredParent)) {
                return false;
            }

            rotation = ToMatrix(RotationBetween(currentParent, desiredParent));
            errorDegrees = Engine::AngleDegrees(currentWorld, desiredWorld);
            return errorDegrees >= 0.0F;
        }

        void ReapplyCorrection(const void* node) noexcept
        {
            if (!correctionActive || targetNode != node || internalUpdateDepth != 0) {
                return;
            }
            NodeTransformSnapshot current{};
            if (!Engine::ReadLocalTransform(node, current)) {
                return;
            }
            lastEngineUpdateTick = GetTickCount64();
            lastEngineUpdateThreadId = std::this_thread::get_id();
            lastEngineLocalMatches = SameTransform(current, lastWrittenLocal);
            if (lastEngineLocalMatches) {
                return;
            }

            originalLocal = current;
            auto corrected = current;
            CopyMatrix(Multiply(ToMatrix(lastDisplayedCorrection), ToMatrix(current.rotation)), corrected.rotation);
            WriteLocalTransform(node, corrected);
            lastWrittenLocal = corrected;
            ++engineReapplyChanges;
        }

        void UninstallCorrectionTarget() noexcept;

        void HandleUpdateException(const char* kind) noexcept
        {
            try {
                const std::lock_guard lock(correctionMutex);
                ClearCorrectionState();
                UninstallCorrectionTarget();
                if (!updateExceptionLogged) {
                    updateExceptionLogged = true;
                    Log::Write(std::string("M3B update exception kind=") + kind);
                }
            } catch (...) {
            }
        }

        void CorrectionUpdateControllers(const void* node, UpdateData* data) noexcept
        {
            try {
                const std::lock_guard lock(correctionMutex);
                ++engineControllerCalls;
                reinterpret_cast<UpdateTransformsFn>(originalUpdateControllersFn)(node, data);
                ReapplyCorrection(node);
            } catch (...) {
                HandleUpdateException("controllers");
            }
        }

        void CorrectionUpdateTransforms(const void* node, UpdateData* data) noexcept
        {
            try {
                const std::lock_guard lock(correctionMutex);
                if (internalUpdateDepth == 0) {
                    ++engineTransformCalls;
                    ReapplyCorrection(node);
                }
                reinterpret_cast<UpdateTransformsFn>(originalUpdateTransformsFn)(node, data);
            } catch (...) {
                HandleUpdateException("transforms");
            }
        }

        void CorrectionUpdateWorldData(const void* node, UpdateData* data) noexcept
        {
            try {
                const std::lock_guard lock(correctionMutex);
                if (internalUpdateDepth == 0) {
                    ++engineWorldCalls;
                    ReapplyCorrection(node);
                }
                reinterpret_cast<UpdateTransformsFn>(originalUpdateWorldDataFn)(node, data);
            } catch (...) {
                HandleUpdateException("world_data");
            }
        }

        const void* InstallCorrectionTarget(const void* chest) noexcept
        {
            if (!chest) {
                return nullptr;
            }
            __try {
                auto* const* vtable = *reinterpret_cast<void* const**>(const_cast<void*>(chest));
                if (!vtable) {
                    return nullptr;
                }
                if (installedCorrectionNode == chest) {
                    return vtable == correctionVtable.functions.data() ? chest : nullptr;
                }
                if (installedCorrectionNode) {
                    return nullptr;
                }
                if (!correctionVtableInitialized) {
                    originalUpdateControllersFn = vtable[0x28];
                    originalUpdateTransformsFn = vtable[0x36];
                    originalUpdateWorldDataFn = vtable[0x34];
                    correctionVtable.rttiLocator = vtable[-1];
                    if (!originalUpdateControllersFn || !originalUpdateTransformsFn || !originalUpdateWorldDataFn ||
                        !correctionVtable.rttiLocator) {
                        return nullptr;
                    }
                    for (std::size_t index = 0; index < correctionVtable.functions.size(); ++index) {
                        correctionSourceVtable[index] = vtable[index];
                        correctionVtable.functions[index] = vtable[index];
                    }
                    correctionVtable.functions[0x28] = &CorrectionUpdateControllers;
                    correctionVtable.functions[0x36] = &CorrectionUpdateTransforms;
                    correctionVtable.functions[0x34] = &CorrectionUpdateWorldData;
                    correctionVtableInitialized = true;
                } else if (vtable != correctionVtable.functions.data() &&
                    (vtable[-1] != correctionVtable.rttiLocator ||
                        std::memcmp(vtable, correctionSourceVtable.data(), sizeof(correctionSourceVtable)) != 0)) {
                    return nullptr;
                }

                installedOriginalVtable = vtable == correctionVtable.functions.data()
                    ? correctionSourceVtable.data() : vtable;
                installedCorrectionNode = chest;
                *reinterpret_cast<void***>(const_cast<void*>(chest)) = correctionVtable.functions.data();
                return chest;
            } __except (EXCEPTION_EXECUTE_HANDLER) {
                return nullptr;
            }
        }

        void UninstallCorrectionTarget() noexcept
        {
            if (!installedCorrectionNode) {
                return;
            }
            __try {
                auto* const* vtable = *reinterpret_cast<void* const**>(const_cast<void*>(installedCorrectionNode));
                if (vtable == correctionVtable.functions.data() && installedOriginalVtable) {
                    *reinterpret_cast<void***>(const_cast<void*>(installedCorrectionNode)) =
                        const_cast<void**>(installedOriginalVtable);
                }
            } __except (EXCEPTION_EXECUTE_HANDLER) {
            }
            installedCorrectionNode = nullptr;
            installedOriginalVtable = nullptr;
            if (Settings::DebugLogging()) {
                Log::Write("M3B correction uninstalled");
            }
        }

        void InvalidateSceneState() noexcept
        {
            hierarchyLogged = false;
            cameraErrorLogged = false;
            targetErrorLogged = false;
            updateExceptionLogged = false;
            nonNodeLeafCount = 0;
            pointerReadExceptions = 0;
            rootNode = nullptr;
            leftHand = nullptr;
            rightHand = nullptr;
            weaponNode = nullptr;
            correctionNode = nullptr;
            correctionParent = nullptr;
            installedCorrectionNode = nullptr;
            installedOriginalVtable = nullptr;
            footNodes = {};
            footCount = 0;
            visitedNodes = {};
            visitedCount = 0;
            ClearCorrectionState();
        }

        bool IsNodeInAncestry(const void* node, const void* fireNode) noexcept
        {
            const auto* current = fireNode;
            for (std::uint32_t depth = 0; current && depth < kMaxDepth; ++depth) {
                if (current == node) {
                    return true;
                }
                current = Parent(current);
            }
            return false;
        }

        bool EnsureCorrectionNode(const void* fireNode) noexcept
        {
            const void* nativeOffset{};
            const void* chest{};
            const auto* current = fireNode;
            for (std::uint32_t depth = 0; current && depth < kMaxDepth; ++depth) {
                NodeTransformSnapshot info{};
                if (Engine::ReadNodeTransform(current, info)) {
                    if (std::strcmp(info.nodeName, "Chest_Offset") == 0) {
                        nativeOffset = current;
                        break;
                    }
                    if (!chest && std::strcmp(info.nodeName, "Chest") == 0) {
                        chest = current;
                    }
                }
                current = Parent(current);
            }

            const auto* resolvedNode = nativeOffset ? nativeOffset : chest;
            if (!resolvedNode) {
                InvalidateSceneState();
                return false;
            }
            const auto targetChanged = resolvedNode != correctionNode;
            if (targetChanged) {
                if (correctionNode && IsNodeInAncestry(correctionNode, fireNode)) {
                    Restore();
                    UninstallCorrectionTarget();
                }
                InvalidateSceneState();
                correctionNode = resolvedNode;
            }
            if (!nativeOffset) {
                correctionNode = InstallCorrectionTarget(chest);
            }
            correctionParent = Parent(correctionNode);
            if (targetChanged && correctionNode && !nativeOffset && Settings::DebugLogging()) {
                std::ostringstream out;
                out << "M3B correction created node=" << correctionNode
                    << " parent=" << correctionParent
                    << " rtti=" << correctionVtable.rttiLocator;
                Log::Write(out.str());
            }
            if ((!correctionNode || !correctionParent) && Settings::DebugLogging()) {
                std::ostringstream out;
                out << "M3B correction discovery node=" << correctionNode
                    << " parent=" << correctionParent;
                Log::Write(out.str());
            }
            return correctionNode && correctionParent;
        }

        void ApplyChestAim(const void* fireNode, const CameraFocusSample& camera, std::uint64_t now,
            float maxCorrectionDegrees)
        {
            if (!EnsureCorrectionNode(fireNode)) {
                InvalidateSceneState();
                LogTargetFailure("Chest_Offset or parent missing");
                return;
            }
            if (exitRamping) {
                entryFromCorrection = exitCorrection;
                correctionStartTick = now;
                lastCorrectionTick = now;
                exitRamping = false;
            }
            if (correctionActive && correctionNode != targetNode) {
                Restore();
            }

            NodeTransformSnapshot current{}, parentWorld{};
            if (!Engine::ReadLocalTransform(correctionNode, current) ||
                !Engine::ReadNodeTransform(correctionParent, parentWorld)) {
                LogTargetFailure("Chest_Offset/parent transform read");
                Restore();
                return;
            }
            const auto entryMatchesLastWrite = correctionActive && SameTransform(current, lastWrittenLocal);
            float entryError = -1.0F;
            NodeTransformSnapshot entryMuzzle{};
            if (Engine::ReadNodeTransform(fireNode, entryMuzzle)) {
                Vec3Snapshot currentDirection{}, desiredDirection{};
                if (Engine::TryNormalize({ entryMuzzle.rotation[0][1], entryMuzzle.rotation[1][1],
                        entryMuzzle.rotation[2][1] }, currentDirection) &&
                    Engine::TryNormalize(Engine::Subtract(camera.focus, entryMuzzle.position), desiredDirection)) {
                    entryError = Engine::AngleDegrees(currentDirection, desiredDirection);
                }
            }
            if (!correctionActive || !SameTransform(current, lastWrittenLocal)) {
                originalLocal = current;
            }

            bool originalInvertible = false;
            const auto originalMatrix = ToMatrix(originalLocal.rotation);
            const auto originalInverse = Inverse(originalMatrix, originalInvertible);
            bool parentInvertible = false;
            const auto parentInverse = Inverse(ToMatrix(parentWorld.rotation), parentInvertible);
            if (!originalInvertible || !parentInvertible) {
                LogTargetFailure("matrix inverse");
                Restore();
                return;
            }

            WriteLocalTransform(correctionNode, originalLocal);
            UpdateTransforms(correctionNode);

            auto exact = originalLocal;
            float initialError = -1.0F;
            std::uint32_t completedPasses = 0;
            std::ostringstream passErrors;
            for (std::uint32_t pass = 0; pass < kAimPasses; ++pass) {
                Matrix3 passRotation{};
                float passError = -1.0F;
                if (!ComputeAimRotation(fireNode, parentInverse, camera.focus, passRotation, passError)) {
                    LogTargetFailure("geometric pass");
                    Restore();
                    return;
                }
                if (pass == 0) {
                    initialError = passError;
                }
                if (completedPasses > 0) {
                    passErrors << ',';
                }
                passErrors << passError;
                if (passError <= kPassConvergenceDegrees) {
                    break;
                }
                const auto dampedRotation = Blend(Quaternion{}, FromMatrix(passRotation), kPassBlend);
                CopyMatrix(Multiply(ToMatrix(dampedRotation), ToMatrix(exact.rotation)), exact.rotation);
                WriteLocalTransform(correctionNode, exact);
                UpdateTransforms(correctionNode);
                ++completedPasses;
            }

            const auto fullCorrection = Multiply(ToMatrix(exact.rotation), originalInverse);
            const auto requestedDegrees = CorrectionDegrees(FromMatrix(fullCorrection));
            const auto limitedCorrection = LimitCorrection(FromMatrix(fullCorrection), maxCorrectionDegrees);
            if (!correctionInitialized) {
                entryFromCorrection = Quaternion{};
                correctionStartTick = now;
            }
            const auto elapsed = correctionInitialized && now > lastCorrectionTick
                ? (std::min)((now - lastCorrectionTick) / 1000.0F, 0.25F)
                : 1.0F / 30.0F;
            const auto blend = 1.0F - std::exp(-kSmoothingRate * elapsed);
            smoothedCorrection = Blend(smoothedCorrection, limitedCorrection, blend);
            correctionInitialized = true;
            lastCorrectionTick = now;
            const auto entryProgress = std::clamp(
                (now - correctionStartTick) / (1000.0F * kEntryRampSeconds), 0.0F, 1.0F);
            const auto entryBlend = entryProgress * entryProgress * (3.0F - 2.0F * entryProgress);
            const auto displayedCorrection = Blend(entryFromCorrection, smoothedCorrection, entryBlend);
            lastDisplayedCorrection = displayedCorrection;

            auto corrected = originalLocal;
            CopyMatrix(Multiply(ToMatrix(displayedCorrection), originalMatrix), corrected.rotation);
            WriteLocalTransform(correctionNode, corrected);
            UpdateTransforms(correctionNode);
            targetNode = correctionNode;
            lastWrittenLocal = corrected;
            correctionActive = true;

            Matrix3 unusedRotation{};
            float finalError = -1.0F;
            if (!ComputeAimRotation(fireNode, parentInverse, camera.focus, unusedRotation, finalError)) {
                LogTargetFailure("final residual");
                Restore();
                return;
            }
            targetErrorLogged = false;

            if (Settings::DebugLogging() && sampleIndex % kMotionLogInterval == 0) {
                std::ostringstream out;
                out << "M3B aim sample index=" << sampleIndex << " tick=" << now
                    << " focus_hit=" << camera.focusHit
                    << " focus_distance=" << Engine::Length(Engine::Subtract(camera.focus, camera.eye))
                    << " entry_matches_last_write=" << entryMatchesLastWrite
                    << " entry_error_deg=" << entryError
                    << " initial_error_deg=" << initialError
                    << " pass_count=" << completedPasses
                    << " pass_errors_deg=(" << passErrors.str() << ')'
                    << " requested_correction_deg=" << requestedDegrees
                    << " entry_blend=" << entryBlend
                    << " applied_correction_deg=" << CorrectionDegrees(displayedCorrection)
                    << " residual_error_deg=" << finalError
                    << " engine_controller_calls=" << engineControllerCalls
                    << " engine_transform_calls=" << engineTransformCalls
                    << " engine_world_calls=" << engineWorldCalls
                    << " engine_reapply_changes=" << engineReapplyChanges
                    << " engine_local_matches=" << lastEngineLocalMatches
                    << " engine_update_age_ms=" << (lastEngineUpdateTick ? now - lastEngineUpdateTick : 0)
                    << " probe_thread=" << std::this_thread::get_id()
                    << " engine_update_thread=" << lastEngineUpdateThreadId;
                Log::Write(out.str());
                LogNode("corrected_Chest_Offset", correctionNode);
            }
        }

        void Tick();

        class ProbeTask final : public ITaskDelegate
        {
        public:
            explicit ProbeTask(std::uint32_t generation) noexcept
                : generation_(generation)
            {
            }

            void Run() noexcept override
            {
                if (generation_ != taskGeneration || stopped) {
                    return;
                }
                try {
                    const std::lock_guard lock(correctionMutex);
                    if (generation_ != taskGeneration || stopped) {
                        return;
                    }
                    try {
                        Tick();
                    } catch (...) {
                        Restore();
                        stopped = true;
                        Log::Write("M3B probe exception");
                    }
                } catch (...) {
                    stopped = true;
                    Log::Write("M3B probe exception");
                }
            }

        private:
            std::uint32_t generation_;
        };

        void Schedule()
        {
            if (stopped) {
                return;
            }
            auto* task = new (std::nothrow) ProbeTask(taskGeneration);
            if (!task) {
                stopped = true;
                Log::Write("M3B task allocation failed");
                return;
            }
            if (!TaskScheduler::AddDelayedTask(Plugin::Tasks(), task, 1)) {
                delete task;
                stopped = true;
                Log::Write("M3B delayed task scheduling failed");
            }
        }

        void Tick()
        {
            if (stopped) {
                return;
            }
            if (Settings::DebugLogging()) {
                Plugin::EnsureBaseline();
            } else {
                SetBaselineEnabled(false);
            }
            if (!Settings::GlobalEnabled()) {
                UpdateExitAim(GetTickCount64());
                Schedule();
                return;
            }

            const auto now = GetTickCount64();
            if (now < nextSampleTick) {
                Schedule();
                return;
            }
            nextSampleTick = now + 16;

            const auto* player = Engine::Player();
            const auto cameraState = CameraProbe::CameraState();
            if (!player || (cameraState != 7 && cameraState != 8) || Engine::IsInPowerArmor(player)) {
                Restore();
                Schedule();
                return;
            }

            const auto* fireNode = GetFireNode(player);
            if (!fireNode) {
                Restore();
                Schedule();
                return;
            }

            if (!hierarchyLogged) {
                BuildHierarchy(fireNode);
                hierarchyLogged = true;
            }

            const auto ads = Engine::IsAimingDownSights(player);
            const auto grenadeActive = Engine::IsGrenadeThrowActive(player);
            const auto weaponType = Engine::EquippedWeaponType(player, grenadeActive ? 2 : 0);
            const auto camera = CameraProbe::Capture(kMaxFocusDistance);
            if (camera.status == ProbeStatus::ok) {
                cameraErrorLogged = false;
                if (sampleIndex % kCameraLogInterval == 0) {
                    LogCameraAndActor(player, ads, now, camera, weaponType, grenadeActive);
                }
                if (grenadeActive) {
                    UpdateExitAim(now);
                } else if (ads) {
                    if (Settings::AdsEnabled()) {
                        ApplyChestAim(fireNode, camera, now, kMaxCorrectionDegrees);
                    } else {
                        UpdateExitAim(now);
                    }
                } else {
                    const auto gunState = Engine::GunState(player);
                    const auto hipReady = Settings::HipFireEnabled() &&
                        Engine::WeaponState(player) == 3 &&
                        (gunState == 5 || (gunState == 7 && correctionActive)) &&
                        weaponType >= 0 && weaponType != 0xA;
                    if (hipReady) {
                        ApplyChestAim(fireNode, camera, now, kHipMaxCorrectionDegrees);
                    } else {
                        UpdateExitAim(now);
                    }
                }
            } else {
                Restore();
                if (Settings::DebugLogging() && !cameraErrorLogged) {
                    std::ostringstream out;
                    out << "M3B camera capture failed status=" << static_cast<std::uint32_t>(camera.status);
                    Log::Write(out.str());
                    cameraErrorLogged = true;
                }
            }
            if (sampleIndex % kMotionLogInterval == 0) {
                LogMotion(fireNode);
            }
            ++sampleIndex;
            Schedule();
        }
        bool StartOnTaskThread(std::uint32_t generation) noexcept
        {
            if (generation != taskGeneration || started) {
                return true;
            }
            if (!Plugin::Tasks()) {
                return false;
            }
            try {
                const std::lock_guard lock(correctionMutex);
                if (generation != taskGeneration || started) {
                    return true;
                }

                InvalidateSceneState();
                sampleIndex = 0;
                nextSampleTick = GetTickCount64() + kStartupDelayMs;
                internalUpdateDepth = 0;
                engineControllerCalls = 0;
                engineTransformCalls = 0;
                engineWorldCalls = 0;
                engineReapplyChanges = 0;
                lastEngineUpdateTick = 0;
                lastEngineLocalMatches = false;
                stopped = false;
                started = true;
                Schedule();
                if (stopped) {
                    started = false;
                    return false;
                }
                if (Settings::DebugLogging()) {
                    std::ostringstream out;
                    out << "M3B game-load state reset; probe started generation=" << generation;
                    Log::Write(out.str());
                }
                return true;
            } catch (...) {
                stopped = true;
                started = false;
                return false;
            }
        }

        class StartTask final : public ITaskDelegate
        {
        public:
            explicit StartTask(std::uint32_t generation) noexcept
                : generation_(generation)
            {
            }

            void Run() noexcept override
            {
                try {
                    if (!StartOnTaskThread(generation_)) {
                        Log::Write("Probe initialization failed");
                    }
                } catch (...) {
                    stopped = true;
                    started = false;
                }
            }

        private:
            std::uint32_t generation_;
        };
    }

    void PrepareForGameLoad() noexcept
    {
        ++taskGeneration;
        stopped = true;
        started = false;
    }

    bool Start() noexcept
    {
        if (started) {
            return true;
        }
        if (!Plugin::Tasks()) {
            return false;
        }
        auto* task = new (std::nothrow) StartTask(taskGeneration);
        if (!task) {
            return false;
        }
        try {
            Plugin::Tasks()->AddTask(task);
            return true;
        } catch (...) {
            delete task;
            stopped = true;
            started = false;
            return false;
        }
    }
}
