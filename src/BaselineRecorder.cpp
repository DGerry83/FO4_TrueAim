#include "BaselineRecorder.h"

#include "CameraProbe.h"
#include "Engine.h"
#include "LaunchProbe.h"
#include "Log.h"
#include "PluginServices.h"
#include "ProjectileProbe.h"
#include "TaskScheduler.h"
#include "WeaponPoseProbe.h"

#include <Windows.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <iomanip>
#include <locale>
#include <mutex>
#include <new>
#include <string_view>

namespace TrueAim
{
    namespace
    {
        constexpr std::size_t kTableSize = 16;
        constexpr float kUnitsPerMeter = 69.99125F;
        constexpr float kDiagnosticRange = 1000.0F * kUnitsPerMeter;
        constexpr std::uint32_t kMaxCaptureAttempts = 120;
        constexpr std::uint32_t kDeferredRetryDelayMs = 1;
        std::atomic_bool baselineEnabled{ false };

        struct FillRecord
        {
            FillId id{ kNoFill };
            LaunchDataSnapshot data{};
            bool fillSucceeded{};
            bool active{};
        };

        struct PendingRecord
        {
            ShotId shotId{};
            FillId fillId{ kNoFill };
            std::uint32_t launchIndex{};
            std::uint64_t tickMs{};
            LaunchDataSnapshot launch{};
            LaunchDataSnapshot fill{};
            bool hasFill{};
            bool fillSucceeded{};
            CameraFocusSample camera{};
            WeaponPoseSample weapon{};
            ProbeStatus recorderStatus{ ProbeStatus::ok };
            std::uint32_t captureAttempts{};
            std::uint64_t captureTickMs{};
            bool active{};
        };

        std::string_view StatusName(ProbeStatus status)
        {
            switch (status) {
            case ProbeStatus::ok: return "ok";
            case ProbeStatus::unsupported_camera: return "unsupported_camera";
            case ProbeStatus::power_armor: return "power_armor";
            case ProbeStatus::player_unavailable: return "player_unavailable";
            case ProbeStatus::camera_unavailable: return "camera_unavailable";
            case ProbeStatus::physics_world_unavailable: return "physics_world_unavailable";
            case ProbeStatus::trace_failed: return "trace_failed";
            case ProbeStatus::invalid_vector: return "invalid_vector";
            case ProbeStatus::weapon_unavailable: return "weapon_unavailable";
            case ProbeStatus::projectile_unavailable: return "projectile_unavailable";
            case ProbeStatus::fire_node_unavailable: return "fire_node_unavailable";
            case ProbeStatus::invalid_transform: return "invalid_transform";
            case ProbeStatus::invalid_handle: return "invalid_handle";
            case ProbeStatus::non_projectile_shot: return "non_projectile_shot";
            case ProbeStatus::not_captured: return "not_captured";
            case ProbeStatus::correlation_unavailable: return "correlation_unavailable";
            case ProbeStatus::recorder_overflow: return "recorder_overflow";
            case ProbeStatus::io_error: return "io_error";
            default: return "unknown";
            }
        }

        class BaselineRecorder final : public ILaunchSink
        {
        public:
            bool Initialize() noexcept
            {
                try {
                    const std::lock_guard lock(mutex_);
                    csv_.open(Log::Directory() / "TrueAim_baseline.csv",
                        std::ios::out | std::ios::trunc);
                    if (!csv_.is_open()) {
                        Log::Write("Baseline CSV open failed");
                        return false;
                    }

                    csv_.imbue(std::locale::classic());
                    csv_ << std::setprecision(9);
                    WriteHeader();
                    csv_.flush();
                    if (!csv_.good()) {
                        Log::Write("Baseline CSV header write failed");
                        return false;
                    }
                    if (!LaunchProbe::InstallLaunchObserver(*this)) {
                        Log::Write("Baseline launch observer initialization failed");
                        return false;
                    }
                    Log::Write("Baseline recorder initialized: schema=3 columns=83 maxCaptureAttempts=120");
                    SetBaselineEnabled(true);
                    return true;
                } catch (...) {
                    Log::Write("Baseline recorder initialization exception");
                    return false;
                }
            }

            void OnFilled(FillId fillId, const LaunchDataSnapshot& data,
                bool fillSucceeded) noexcept override
            {
                if (!BaselineEnabled()) {
                    return;
                }
                try {
                    const std::lock_guard lock(mutex_);
                    if (!fillSucceeded) {
                        Log::Write("Launch fill returned false");
                    }

                    auto* slot = FindFill(fillId);
                    if (!slot) {
                        for (auto& candidate : fills_) {
                            if (!candidate.active) {
                                slot = &candidate;
                                break;
                            }
                        }
                    }
                    if (!slot) {
                        slot = &fills_[fillCursor_];
                        fillCursor_ = (fillCursor_ + 1) % kTableSize;
                    }

                    slot->id = fillId;
                    slot->data = data;
                    slot->fillSucceeded = fillSucceeded;
                    slot->active = true;
                } catch (...) {
                    Log::Write("Baseline recorder io_error: OnFilled");
                }
            }

            void OnLaunching(ShotId shotId, FillId fillId, std::uint32_t launchIndex,
                const LaunchDataSnapshot& data) noexcept override
            {
                if (!BaselineEnabled()) {
                    return;
                }
                try {
                    const std::lock_guard lock(mutex_);
                    RecordLaunching(shotId, fillId, launchIndex, data);
                } catch (...) {
                    try {
                        const std::lock_guard lock(mutex_);
                        CommitError(shotId, fillId, launchIndex, &data);
                    } catch (...) {
                        Log::Write("Baseline recorder io_error: OnLaunching");
                    }
                }
            }

            void OnLaunched(ShotId shotId, const LaunchOutcome& outcome) noexcept override
            {
                if (!BaselineEnabled()) {
                    return;
                }
                try {
                    const std::lock_guard lock(mutex_);
                    if (overflowShotId_ == shotId) {
                        overflowShotId_ = 0;
                        return;
                    }

                    auto* slot = FindPending(shotId);
                    if (!slot) {
                        Log::Write("Baseline launch outcome without pending shot");
                        return;
                    }

                    slot->captureTickMs = GetTickCount64();
                    InitialProjectileSample projectile{};
                    projectile.projectileHandle = outcome.projectileHandle;
                    const auto projectileType = slot->weapon.projectileFlags & 0x7F0000u;
                    const auto hitscan = (slot->weapon.projectileFlags & 1u) != 0 ||
                        projectileType == 0x40000u;
                    if (hitscan || !outcome.hasHandle) {
                        projectile.status = ProbeStatus::non_projectile_shot;
                        Commit(*slot, projectile);
                        slot->active = false;
                        return;
                    }

                    projectile = ProjectileProbe::Capture(outcome.projectileHandle);
                    slot->captureAttempts = 1;
                    if (projectile.status == ProbeStatus::ok) {
                        Commit(*slot, projectile);
                        slot->active = false;
                    } else {
                        ScheduleDeferred(*slot, outcome.projectileHandle, 2);
                    }
                } catch (...) {
                    try {
                        const std::lock_guard lock(mutex_);
                        CommitError(shotId, kNoFill, 0, nullptr);
                    } catch (...) {
                        Log::Write("Baseline recorder io_error: OnLaunched");
                    }
                }
            }

        private:
            class DeferredCapture final : public ITaskDelegate
            {
            public:
                DeferredCapture(BaselineRecorder* owner, ShotId shotId,
                    std::uint32_t handle, std::uint32_t attempt) noexcept
                    : owner_(owner), shotId_(shotId), handle_(handle), attempt_(attempt)
                {
                }

                void Run() noexcept override
                {
                    try {
                        if (BaselineEnabled()) {
                            owner_->CaptureDeferred(shotId_, handle_, attempt_);
                        }
                    } catch (...) {
                        try {
                            const std::lock_guard lock(owner_->mutex_);
                            if (owner_->FindPending(shotId_)) {
                                owner_->CommitError(shotId_, kNoFill, 0, nullptr);
                            }
                        } catch (...) {
                            Log::Write("Baseline recorder io_error: DeferredCapture");
                        }
                    }
                }

            private:
                BaselineRecorder* owner_;
                ShotId shotId_;
                std::uint32_t handle_;
                std::uint32_t attempt_;
            };

            void ScheduleDeferred(PendingRecord& shot, std::uint32_t handle,
                std::uint32_t attempt)
            {
                auto* tasks = Plugin::Tasks();
                auto* task = tasks
                    ? new (std::nothrow) DeferredCapture(this, shot.shotId, handle, attempt)
                    : nullptr;
                if (!task) {
                    shot.recorderStatus = ProbeStatus::io_error;
                    shot.captureTickMs = GetTickCount64();
                    InitialProjectileSample projectile{};
                    projectile.projectileHandle = handle;
                    projectile.status = ProbeStatus::io_error;
                    Commit(shot, projectile);
                    shot.active = false;
                    return;
                }
                if (!TaskScheduler::AddDelayedTask(tasks, task, kDeferredRetryDelayMs)) {
                    delete task;
                    shot.recorderStatus = ProbeStatus::io_error;
                    shot.captureTickMs = GetTickCount64();
                    InitialProjectileSample projectile{};
                    projectile.projectileHandle = handle;
                    projectile.status = ProbeStatus::io_error;
                    Commit(shot, projectile);
                    shot.active = false;
                }
            }

            void CaptureDeferred(ShotId shotId, std::uint32_t handle,
                std::uint32_t attempt)
            {
                const std::lock_guard lock(mutex_);
                auto* slot = FindPending(shotId);
                if (!slot) {
                    return;
                }

                InitialProjectileSample projectile{};
                if (Engine::IsInPowerArmor(Engine::Player())) {
                    projectile.status = ProbeStatus::power_armor;
                } else {
                    projectile = ProjectileProbe::Capture(handle);
                }
                slot->captureAttempts = attempt;
                slot->captureTickMs = GetTickCount64();

                if (projectile.status == ProbeStatus::ok ||
                    projectile.status == ProbeStatus::power_armor ||
                    attempt >= kMaxCaptureAttempts) {
                    projectile.projectileHandle = handle;
                    Commit(*slot, projectile);
                    slot->active = false;
                } else {
                    ScheduleDeferred(*slot, handle, attempt + 1);
                }
            }

            FillRecord* FindFill(FillId id)
            {
                if (id == kNoFill) {
                    return nullptr;
                }
                for (auto& candidate : fills_) {
                    if (candidate.active && candidate.id == id) {
                        return &candidate;
                    }
                }
                return nullptr;
            }

            PendingRecord* FindPending(ShotId id)
            {
                for (auto& candidate : pending_) {
                    if (candidate.active && candidate.shotId == id) {
                        return &candidate;
                    }
                }
                return nullptr;
            }

            static float DiagnosticRange(const WeaponPoseSample& weapon)
            {
                return std::isfinite(weapon.projectileRange) && weapon.projectileRange > 0.0F
                    ? (std::max)(weapon.projectileRange, kDiagnosticRange)
                    : kDiagnosticRange;
            }

            void RecordLaunching(ShotId shotId, FillId fillId, std::uint32_t launchIndex,
                const LaunchDataSnapshot& data)
            {
                auto* slot = FindPending(shotId);
                if (!slot) {
                    for (auto& candidate : pending_) {
                        if (!candidate.active) {
                            slot = &candidate;
                            break;
                        }
                    }
                }

                if (!slot) {
                    overflowShotId_ = shotId;
                    PendingRecord overflow{};
                    overflow.shotId = shotId;
                    overflow.fillId = fillId;
                    overflow.launchIndex = launchIndex;
                    overflow.tickMs = GetTickCount64();
                    overflow.launch = data;
                    overflow.recorderStatus = ProbeStatus::recorder_overflow;
                    InitialProjectileSample projectile{};
                    Commit(overflow, projectile);
                    return;
                }

                *slot = PendingRecord{};
                slot->shotId = shotId;
                slot->fillId = fillId;
                slot->launchIndex = launchIndex;
                slot->tickMs = GetTickCount64();
                slot->launch = data;

                if (const auto* fill = FindFill(fillId)) {
                    slot->fill = fill->data;
                    slot->hasFill = true;
                    slot->fillSucceeded = fill->fillSucceeded;
                } else {
                    slot->recorderStatus = ProbeStatus::correlation_unavailable;
                }

                slot->weapon = WeaponPoseProbe::Capture(data);
                slot->camera = CameraProbe::Capture(DiagnosticRange(slot->weapon));
                slot->active = true;
            }

            void CommitError(ShotId shotId, FillId fillId, std::uint32_t launchIndex,
                const LaunchDataSnapshot* data)
            {
                if (auto* existing = FindPending(shotId)) {
                    existing->active = false;
                }

                PendingRecord error{};
                error.shotId = shotId;
                error.fillId = fillId;
                error.launchIndex = launchIndex;
                error.tickMs = GetTickCount64();
                error.captureTickMs = error.tickMs;
                if (data) {
                    error.launch = *data;
                }
                error.recorderStatus = ProbeStatus::io_error;
                InitialProjectileSample projectile{};
                Commit(error, projectile);
            }

            void UInt(std::uint64_t value, bool valid = true)
            {
                if (valid) {
                    csv_ << value;
                }
                csv_ << ',';
            }

            void Int(std::int32_t value, bool valid = true)
            {
                if (valid) {
                    csv_ << value;
                }
                csv_ << ',';
            }

            void Float(float value, bool valid = true)
            {
                if (valid && std::isfinite(value)) {
                    csv_ << value;
                }
                csv_ << ',';
            }

            void Boolean(bool value, bool valid = true)
            {
                if (valid) {
                    csv_ << (value ? 1 : 0);
                }
                csv_ << ',';
            }

            void Hex(std::uint32_t value, bool valid = true)
            {
                if (valid) {
                    char buffer[9]{};
                    std::snprintf(buffer, sizeof(buffer), "%08X", value);
                    csv_ << buffer;
                }
                csv_ << ',';
            }

            void Text(std::string_view value, bool valid = true)
            {
                if (valid) {
                    csv_ << value;
                }
                csv_ << ',';
            }

            void Quoted(std::string_view value, bool valid = true)
            {
                if (valid) {
                    csv_ << '"';
                    for (const auto character : value) {
                        if (character == '"') {
                            csv_ << "\"\"";
                        } else {
                            csv_ << character;
                        }
                    }
                    csv_ << '"';
                }
                csv_ << ',';
            }

            void Vector(Vec3Snapshot value, bool valid = true)
            {
                Float(value.x, valid);
                Float(value.y, valid);
                Float(value.z, valid);
            }

            void Status(ProbeStatus status)
            {
                Text(StatusName(status));
            }

            void WriteHeader()
            {
                csv_ <<
                    "schema_version,shot_id,fill_id,launch_index,tick_ms,runtime,"
                    "camera_state,raw_player_state,weapon_form_id,projectile_form_id,projectile_flags,equip_index,"
                    "projectile_range,projectile_gravity,projectile_speed,projectile_lifetime,"
                    "camera_status,camera_eye_x,camera_eye_y,camera_eye_z,"
                    "camera_forward_x,camera_forward_y,camera_forward_z,"
                    "focus_x,focus_y,focus_z,focus_hit,focus_distance,max_distance,"
                    "weapon_status,fire_node_name,fire_node_position_x,fire_node_position_y,fire_node_position_z,"
                    "fire_node_rotation_r0c0,fire_node_rotation_r0c1,fire_node_rotation_r0c2,"
                    "fire_node_rotation_r1c0,fire_node_rotation_r1c1,fire_node_rotation_r1c2,"
                    "fire_node_rotation_r2c0,fire_node_rotation_r2c1,fire_node_rotation_r2c2,"
                    "fire_node_scale,muzzle_axis_x,muzzle_axis_y,muzzle_axis_z,muzzle_axis_status,"
                    "fill_succeeded,fill_origin_x,fill_origin_y,fill_origin_z,"
                    "fill_z_angle,fill_x_angle,fill_y_angle,"
                    "launch_origin_x,launch_origin_y,launch_origin_z,"
                    "launch_z_angle,launch_x_angle,launch_y_angle,defer_initialization,"
                    "launch_direction_x,launch_direction_y,launch_direction_z,"
                    "projectile_status,projectile_handle,projectile_capture_attempts,capture_tick_ms,projectile_impact_result,projectile_waiting_3d,projectile_shooter_handle,"
                    "initial_direction_x,initial_direction_y,initial_direction_z,"
                    "initial_velocity_x,initial_velocity_y,initial_velocity_z,"
                    "fill_launch_origin_distance,fill_launch_angle_delta_deg,"
                    "muzzle_launch_angle_delta_deg,launch_projectile_angle_delta_deg,recorder_status\n";
            }

            void Commit(const PendingRecord& shot, const InitialProjectileSample& projectile)
            {
                if (!BaselineEnabled()) {
                    return;
                }
                const auto& camera = shot.camera;
                const auto& weapon = shot.weapon;
                const auto cameraValid = camera.status == ProbeStatus::ok;
                const auto nodeValid = weapon.status == ProbeStatus::ok ||
                    weapon.status == ProbeStatus::invalid_vector;
                const auto muzzleValid = weapon.muzzleAxisStatus == ProbeStatus::ok;
                const auto launchDirection = Engine::DirectionFromAngles(
                    shot.launch.zAngle, shot.launch.xAngle);
                const auto launchDirectionValid = Engine::IsFinite(launchDirection) &&
                    Engine::Length(launchDirection) > 1.0e-6F;
                const auto fillDirection = shot.hasFill
                    ? Engine::DirectionFromAngles(shot.fill.zAngle, shot.fill.xAngle)
                    : Vec3Snapshot{};
                const auto fillDirectionValid = shot.hasFill && Engine::IsFinite(fillDirection) &&
                    Engine::Length(fillDirection) > 1.0e-6F;

                UInt(3);
                UInt(shot.shotId);
                UInt(shot.fillId);
                UInt(shot.launchIndex);
                UInt(shot.tickMs);
                Text(Engine::RuntimeName());

                Int(camera.cameraState, camera.status != ProbeStatus::not_captured);
                Hex(weapon.rawPlayerState, weapon.status != ProbeStatus::not_captured);
                Hex(weapon.weaponFormId, weapon.weaponFormId != 0);
                Hex(weapon.projectileFormId, weapon.projectileFormId != 0);
                Hex(weapon.projectileFlags, weapon.status != ProbeStatus::not_captured);
                UInt(weapon.equipIndex);
                Float(weapon.projectileRange, weapon.projectileRange >= 0.0F);
                Float(weapon.projectileGravity);
                Float(weapon.projectileSpeed, weapon.projectileSpeed >= 0.0F);
                Float(weapon.projectileLifetime, weapon.projectileLifetime >= 0.0F);

                Status(camera.status);
                Vector(camera.eye, cameraValid);
                Vector(camera.forward, cameraValid);
                Vector(camera.focus, cameraValid);
                Boolean(camera.focusHit, cameraValid);
                Float(Engine::Length(Engine::Subtract(camera.focus, camera.eye)), cameraValid);
                Float(camera.maxDistance, std::isfinite(camera.maxDistance) && camera.maxDistance > 0.0F);

                Status(weapon.status);
                Quoted(weapon.fireNode.nodeName, nodeValid && weapon.fireNode.nodeName[0] != '\0');
                Vector(weapon.fireNode.position, nodeValid);
                for (const auto& row : weapon.fireNode.rotation) {
                    for (const auto value : row) {
                        Float(value, nodeValid);
                    }
                }
                Float(weapon.fireNode.scale, nodeValid);
                Vector(weapon.muzzleAxis, muzzleValid);
                Status(weapon.muzzleAxisStatus);

                Boolean(shot.fillSucceeded, shot.hasFill);
                Vector(shot.fill.origin, shot.hasFill && Engine::IsFinite(shot.fill.origin));
                Float(shot.fill.zAngle, shot.hasFill);
                Float(shot.fill.xAngle, shot.hasFill);
                Float(shot.fill.yAngle, shot.hasFill);

                Vector(shot.launch.origin, Engine::IsFinite(shot.launch.origin));
                Float(shot.launch.zAngle);
                Float(shot.launch.xAngle);
                Float(shot.launch.yAngle);
                Boolean(shot.launch.deferInitialization);
                Vector(launchDirection, launchDirectionValid);

                Status(projectile.status);
                Hex(projectile.projectileHandle, projectile.status != ProbeStatus::not_captured);
                UInt(shot.captureAttempts);
                UInt(shot.captureTickMs, shot.captureTickMs != 0);
                Hex(projectile.impactResult, projectile.impactResult != 0xFFFFFFFFu);
                Boolean(projectile.waitingToInitialize3D, projectile.status != ProbeStatus::not_captured);
                Hex(projectile.shooterHandle,
                    projectile.status == ProbeStatus::ok || projectile.status == ProbeStatus::invalid_vector);
                const auto projectileValues = projectile.status == ProbeStatus::ok ||
                    projectile.status == ProbeStatus::invalid_vector;
                Vector(projectile.movementDirection, projectileValues);
                Vector(projectile.velocity, projectileValues);

                const auto originDistance = shot.hasFill
                    ? Engine::Length(Engine::Subtract(shot.launch.origin, shot.fill.origin))
                    : 0.0F;
                Float(originDistance, shot.hasFill && Engine::IsFinite(shot.launch.origin) &&
                    Engine::IsFinite(shot.fill.origin));

                const auto fillLaunchAngle = fillDirectionValid && launchDirectionValid
                    ? Engine::AngleDegrees(fillDirection, launchDirection)
                    : -1.0F;
                Float(fillLaunchAngle, fillLaunchAngle >= 0.0F);

                const auto muzzleLaunchAngle = muzzleValid && launchDirectionValid
                    ? Engine::AngleDegrees(weapon.muzzleAxis, launchDirection)
                    : -1.0F;
                Float(muzzleLaunchAngle, muzzleLaunchAngle >= 0.0F);

                const auto launchProjectileAngle = projectile.status == ProbeStatus::ok && launchDirectionValid
                    ? Engine::AngleDegrees(launchDirection, projectile.movementDirection)
                    : -1.0F;
                Float(launchProjectileAngle, launchProjectileAngle >= 0.0F);

                csv_ << StatusName(shot.recorderStatus) << '\n';
                csv_.flush();
                if (!csv_.good()) {
                    Log::Write("Baseline CSV io_error");
                }
            }

            std::array<FillRecord, kTableSize> fills_{};
            std::array<PendingRecord, kTableSize> pending_{};
            std::size_t fillCursor_{};
            ShotId overflowShotId_{};
            std::ofstream csv_;
            std::mutex mutex_;
        };
    }

    bool InitializeBaseline() noexcept
    {
        static BaselineRecorder recorder;
        return recorder.Initialize();
    }

    void SetBaselineEnabled(bool enabled) noexcept
    {
        baselineEnabled.store(enabled, std::memory_order_relaxed);
    }

    bool BaselineEnabled() noexcept
    {
        return baselineEnabled.load(std::memory_order_relaxed);
    }
}
