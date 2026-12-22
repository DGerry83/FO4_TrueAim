#include "LaunchProbe.h"

#include "Engine.h"
#include "Log.h"
#include "PluginServices.h"

#include <Windows.h>

#include <atomic>
#include <cstdint>
#include <cstring>
#include <iomanip>
#include <limits>
#include <sstream>

namespace TrueAim::LaunchProbe
{
    namespace
    {
        constexpr std::size_t kCallSize = 5;
        constexpr std::size_t kRelaySize = 14;

        struct CallSite
        {
            std::uintptr_t rva;
            std::uintptr_t targetRva;
            const std::uint8_t* trailing;
            std::size_t trailingSize;
        };

        struct FillContext
        {
            FillId id{ kNoFill };
            LaunchDataSnapshot data{};
            std::uint32_t launchIndex{};
            bool fillSucceeded{};
            bool active{};
        };

        ILaunchSink* g_sink{};
        bool g_installed{};
        std::uintptr_t g_fillOriginalTarget{};
        std::uintptr_t g_launchOriginalTarget{};
        std::atomic<FillId> g_nextFill{ 1 };
        std::atomic<ShotId> g_nextShot{ 1 };
        thread_local FillContext g_fill;

        std::uintptr_t ReadCallTarget(std::uintptr_t base, const CallSite& site) noexcept
        {
            const auto address = base + site.rva;
            std::int32_t displacement{};
            std::memcpy(&displacement, reinterpret_cast<const void*>(address + 1), sizeof(displacement));
            return address + kCallSize + static_cast<std::int64_t>(displacement);
        }

        bool ValidCall(std::uintptr_t base, const CallSite& site, bool allowPreviousHook) noexcept
        {
            const auto address = base + site.rva;
            if (*reinterpret_cast<const std::uint8_t*>(address) != 0xE8) {
                return false;
            }
            const auto target = ReadCallTarget(base, site);
            return (allowPreviousHook || target == base + site.targetRva) &&
                std::memcmp(reinterpret_cast<const void*>(address + kCallSize),
                    site.trailing, site.trailingSize) == 0;
        }

        bool OwnedByTPSAimFix(std::uintptr_t relay) noexcept
        {
            __try {
                if (*reinterpret_cast<const std::uint32_t*>(relay) != 0x000025FF ||
                    *reinterpret_cast<const std::uint16_t*>(relay + 4) != 0) {
                    return false;
                }
                const auto destination = *reinterpret_cast<const std::uintptr_t*>(relay + 6);
                HMODULE owner{};
                if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                        GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                    reinterpret_cast<LPCWSTR>(destination), &owner)) {
                    return false;
                }
                return owner == GetModuleHandleW(L"TPSAimFix.dll");
            } __except (EXCEPTION_EXECUTE_HANDLER) {
                return false;
            }
        }

        bool IsTPSAimFixRelayPair(std::uintptr_t base, const CallSite& fill, const CallSite& launch) noexcept
        {
            if (!GetModuleHandleW(L"TPSAimFix.dll")) {
                return false;
            }
            const auto fillTarget = ReadCallTarget(base, fill);
            const auto launchTarget = ReadCallTarget(base, launch);
            if (fillTarget == base + fill.targetRva && launchTarget == base + launch.targetRva) {
                return false;
            }
            return launchTarget == fillTarget + 14 &&
                OwnedByTPSAimFix(fillTarget) && OwnedByTPSAimFix(launchTarget);
        }

        bool ValidSites(std::uintptr_t base, const CallSite& fill, const CallSite& launch) noexcept
        {
            if (!ValidCall(base, fill, true)) {
                return false;
            }
            return ValidCall(base, launch, false) || IsTPSAimFixRelayPair(base, fill, launch);
        }

        bool ReadCallSiteMismatch(std::uintptr_t base, const CallSite& site,
            std::uint8_t& opcode, std::int32_t& displacement, std::uint8_t trailing[5]) noexcept
        {
            __try {
                const auto address = base + site.rva;
                opcode = *reinterpret_cast<const std::uint8_t*>(address);
                std::memcpy(&displacement, reinterpret_cast<const void*>(address + 1), sizeof(displacement));
                std::memcpy(trailing, reinterpret_cast<const void*>(address + kCallSize), sizeof(trailing));
                return true;
            } __except (EXCEPTION_EXECUTE_HANDLER) {
                return false;
            }
        }

        void LogCallSiteMismatch(std::uintptr_t base, const CallSite& site) noexcept
        {
            std::uint8_t opcode{};
            std::int32_t displacement{};
            std::uint8_t trailing[5]{};
            if (!ReadCallSiteMismatch(base, site, opcode, displacement, trailing)) {
                Log::Write("Launch observer call-site diagnostic failed");
                return;
            }
            const auto address = base + site.rva;
            const auto target = address + kCallSize + static_cast<std::int64_t>(displacement);
            std::ostringstream out;
            out << std::hex << std::showbase
                << "Launch observer call-site mismatch rva=" << site.rva
                << " opcode=" << static_cast<std::uint32_t>(opcode)
                << " target=" << target << " expected=" << base + site.targetRva
                << " trailing=";
            for (const auto value : trailing) {
                out << ' ' << static_cast<std::uint32_t>(value);
            }
            Log::Write(out.str());
        }

        bool CanReach(std::uintptr_t site, std::uintptr_t relay) noexcept
        {
            const auto displacement = static_cast<std::int64_t>(relay) -
                static_cast<std::int64_t>(site + kCallSize);
            return displacement >= (std::numeric_limits<std::int32_t>::min)() &&
                displacement <= (std::numeric_limits<std::int32_t>::max)();
        }

        void WriteCall(std::uintptr_t site, std::uintptr_t relay) noexcept
        {
            const auto displacement = static_cast<std::int32_t>(
                static_cast<std::int64_t>(relay) - static_cast<std::int64_t>(site + kCallSize));
            *reinterpret_cast<std::uint8_t*>(site) = 0xE8;
            std::memcpy(reinterpret_cast<void*>(site + 1), &displacement, sizeof(displacement));
        }

        void WriteRelay(void* relay, const void* observer) noexcept
        {
            std::uint8_t jump[kRelaySize] = { 0xFF, 0x25, 0, 0, 0, 0 };
            const auto address = reinterpret_cast<std::uintptr_t>(observer);
            std::memcpy(jump + 6, &address, sizeof(address));
            std::memcpy(relay, jump, sizeof(jump));
        }

        FillId NextFillId() noexcept
        {
            auto id = g_nextFill.fetch_add(1, std::memory_order_relaxed);
            if (id == kNoFill) {
                id = g_nextFill.fetch_add(1, std::memory_order_relaxed);
            }
            return id;
        }

        ShotId NextShotId() noexcept
        {
            return g_nextShot.fetch_add(1, std::memory_order_relaxed);
        }

        bool Eligible(const LaunchDataView* data) noexcept
        {
            return g_sink && data && Engine::IsPlayer(data->shooter) &&
                !Engine::IsInPowerArmor(data->shooter);
        }

        bool FillObserver(LaunchDataView* data) noexcept
        {
            using FillFn = bool (*)(LaunchDataView*);
            const auto original = reinterpret_cast<FillFn>(g_fillOriginalTarget
                ? g_fillOriginalTarget : Engine::ModuleBase() + Engine::Addresses().launch.fillTarget);
            const auto result = original(data);

            if (Eligible(data)) {
                auto& context = g_fill;
                if (context.active && context.launchIndex == 0 && context.fillSucceeded) {
                    Log::Write("Launch correlation reset: successful fill had no launch");
                }

                context.id = NextFillId();
                context.data = Engine::CopyLaunchData(*data);
                context.launchIndex = 0;
                context.fillSucceeded = result;
                context.active = true;
                g_sink->OnFilled(context.id, context.data, result);
            }
            return result;
        }

        void* LaunchObserver(std::uint32_t* outputHandle, LaunchDataView* data,
            void* a3, void* a4) noexcept
        {
            const auto eligible = Eligible(data);
            auto shotId = ShotId{};
            auto fillId = kNoFill;
            auto launchIndex = std::uint32_t{};

            if (eligible) {
                shotId = NextShotId();
                auto& context = g_fill;
                if (context.active && context.data.shooter == data->shooter) {
                    fillId = context.id;
                    launchIndex = context.launchIndex++;
                }
                g_sink->OnLaunching(shotId, fillId, launchIndex, Engine::CopyLaunchData(*data));
            }

            using LaunchFn = void* (*)(std::uint32_t*, LaunchDataView*, void*, void*);
            const auto original = reinterpret_cast<LaunchFn>(g_launchOriginalTarget
                ? g_launchOriginalTarget : Engine::ModuleBase() + Engine::Addresses().launch.launchTarget);
            const auto result = original(outputHandle, data, a3, a4);

            if (eligible) {
                LaunchOutcome outcome{};
                outcome.result = result;
                if (outputHandle) {
                    outcome.projectileHandle = *outputHandle;
                    outcome.hasHandle = *outputHandle != 0 && *outputHandle != 0xFFFFFFFFu;
                }
                g_sink->OnLaunched(shotId, outcome);
            }
            return result;
        }
    }

    bool InstallLaunchObserver(ILaunchSink& sink) noexcept
    {
        if (g_installed) {
            return g_sink == &sink;
        }

        const auto base = Engine::ModuleBase();
        auto* trampoline = Plugin::Trampoline();
        if (!base || !trampoline || Plugin::Handle() == static_cast<PluginHandle>(kPluginHandle_Invalid)) {
            Log::Write("Launch observer install failed: plugin services unavailable");
            return false;
        }

        const auto& addresses = Engine::Addresses().launch;
        const CallSite fill{ addresses.fillCall, addresses.fillTarget,
            addresses.fillTrailing.data(), addresses.fillTrailingSize };
        const CallSite launch{ addresses.launchCall, addresses.launchTarget,
            addresses.launchTrailing.data(), addresses.launchTrailingSize };
        if (!ValidSites(base, fill, launch)) {
            LogCallSiteMismatch(base, fill);
            LogCallSiteMismatch(base, launch);
            Log::Write("Launch observer install failed: call-site validation");
            return false;
        }

        const auto fillSite = base + fill.rva;
        const auto launchSite = base + launch.rva;
        g_fillOriginalTarget = ReadCallTarget(base, fill);
        g_launchOriginalTarget = ReadCallTarget(base, launch);
        if (IsTPSAimFixRelayPair(base, fill, launch)) {
            std::ostringstream out;
            out << std::hex << std::showbase
                << "Launch observer chaining TPSAimFix fill target=" << g_fillOriginalTarget
                << " launch target=" << g_launchOriginalTarget;
            Log::Write(out.str());
        } else if (g_fillOriginalTarget != base + addresses.fillTarget) {
            std::ostringstream out;
            out << std::hex << std::showbase
                << "Launch observer chaining previous fill target=" << g_fillOriginalTarget;
            Log::Write(out.str());
        }
        auto* fillRelay = trampoline->AllocateFromBranchPool(Plugin::Handle(), kRelaySize);
        auto* launchRelay = trampoline->AllocateFromBranchPool(Plugin::Handle(), kRelaySize);
        if (!fillRelay || !launchRelay) {
            Log::Write("Launch observer install failed: relay allocation");
            return false;
        }

        const auto fillRelayAddress = reinterpret_cast<std::uintptr_t>(fillRelay);
        const auto launchRelayAddress = reinterpret_cast<std::uintptr_t>(launchRelay);
        if (!CanReach(fillSite, fillRelayAddress) || !CanReach(launchSite, launchRelayAddress)) {
            Log::Write("Launch observer install failed: relay range");
            return false;
        }

        WriteRelay(fillRelay, &FillObserver);
        WriteRelay(launchRelay, &LaunchObserver);

        const auto patchStart = fillSite;
        const auto patchSize = launchSite + kCallSize - patchStart;
        DWORD oldProtection{};
        if (!VirtualProtect(reinterpret_cast<void*>(patchStart), patchSize,
                PAGE_EXECUTE_READWRITE, &oldProtection)) {
            Log::Write("Launch observer install failed: page protection");
            return false;
        }

        if (!ValidSites(base, fill, launch)) {
            DWORD ignored{};
            VirtualProtect(reinterpret_cast<void*>(patchStart), patchSize, oldProtection, &ignored);
            LogCallSiteMismatch(base, fill);
            LogCallSiteMismatch(base, launch);
            Log::Write("Launch observer install failed: sites changed during install");
            return false;
        }

        g_sink = &sink;
        WriteCall(fillSite, fillRelayAddress);
        WriteCall(launchSite, launchRelayAddress);

        DWORD ignored{};
        if (!VirtualProtect(reinterpret_cast<void*>(patchStart), patchSize, oldProtection, &ignored)) {
            Log::Write("Launch observer warning: page protection restore failed");
        }
        if (!FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<const void*>(patchStart), patchSize)) {
            Log::Write("Launch observer warning: instruction-cache flush failed");
        }

        g_installed = true;
        std::ostringstream installed;
        installed << std::hex << std::showbase
            << "Launch observer installed: fill=" << addresses.fillCall
            << " launch=" << addresses.launchCall;
        Log::Write(installed.str());
        return true;
    }
}
