#include "F4SE.h"

#include "BaselineRecorder.h"
#include "DearUI.h"
#include "Engine.h"
#include "Log.h"
#include "PluginServices.h"
#include "PoseProbe.h"
#include "Settings.h"

#include <string>

namespace
{
    struct PluginVersionData
    {
        std::uint32_t dataVersion{ 1 };
        std::uint32_t pluginVersion{};
        char pluginName[256]{};
        char author[256]{};
        std::uint32_t addressIndependence{};
        std::uint32_t structureIndependence{};
        std::uint32_t compatibleVersions[16]{};
        std::uint32_t xseMinimum{};
        const std::uint32_t reservedNonBreaking{};
        const std::uint32_t reservedBreaking{};
        const std::uint8_t reserved[512]{};
    };
    static_assert(offsetof(PluginVersionData, addressIndependence) == 0x208);
    static_assert(offsetof(PluginVersionData, structureIndependence) == 0x20C);
    static_assert(offsetof(PluginVersionData, compatibleVersions) == 0x210);
    static_assert(sizeof(PluginVersionData) == 0x45C);

    template <std::size_t N>
    constexpr void CopyText(char(&destination)[N], const char* source) noexcept
    {
        for (std::size_t index = 0; index + 1 < N && source[index]; ++index) {
            destination[index] = source[index];
        }
    }

    constexpr PluginVersionData MakePluginVersion() noexcept
    {
        PluginVersionData data{};
        data.pluginVersion = MAKE_EXE_VERSION(1, 0, 7);
        CopyText(data.pluginName, "TrueAim");
        CopyText(data.author, "DGerry83");
        data.compatibleVersions[0] = RUNTIME_VERSION_1_10_163;
        data.compatibleVersions[1] = MAKE_EXE_VERSION(1, 11, 240);
        return data;
    }

    PluginHandle g_pluginHandle = static_cast<PluginHandle>(kPluginHandle_Invalid);
    F4SETrampolineInterface* g_trampoline{};
    F4SETaskInterface* g_tasks{};
    bool baselineAttempted{};
    bool baselineInitialized{};

    void OnF4SEMessage(F4SEMessagingInterface::Message* message) noexcept
    {
        if (!message) {
            return;
        }
        if (message->type == F4SEMessagingInterface::kMessage_PostPostLoad) {
            TrueAim::DearUI::Initialize();
        }
        if (message->type == F4SEMessagingInterface::kMessage_PreLoadGame) {
            TrueAim::PoseProbe::PrepareForGameLoad();
        }
        if (message->type == F4SEMessagingInterface::kMessage_NewGame) {
            TrueAim::PoseProbe::PrepareForGameLoad();
        }
        if (message->type == F4SEMessagingInterface::kMessage_GameLoaded ||
            message->type == F4SEMessagingInterface::kMessage_NewGame ||
            (message->type == F4SEMessagingInterface::kMessage_PostLoadGame && message->data)) {
            if (!TrueAim::PoseProbe::Start()) {
                TrueAim::Log::Write("Probe initialization failed");
            }
        }
    }

    bool Compatible(const F4SEInterface* api) noexcept
    {
        return api && !api->isEditor && TrueAim::Engine::ConfigureRuntime(api->runtimeVersion);
    }
}

extern "C" __declspec(dllexport) constinit PluginVersionData F4SEPlugin_Version = MakePluginVersion();

namespace TrueAim::Plugin
{
    PluginHandle Handle() noexcept
    {
        return g_pluginHandle;
    }

    F4SETrampolineInterface* Trampoline() noexcept
    {
        return g_trampoline;
    }

    F4SETaskInterface* Tasks() noexcept
    {
        return g_tasks;
    }

    bool EnsureBaseline() noexcept
    {
        if (!Settings::DebugLogging()) {
            SetBaselineEnabled(false);
            return true;
        }
        if (!baselineAttempted) {
            baselineAttempted = true;
            baselineInitialized = InitializeBaseline();
            if (!baselineInitialized) {
                TrueAim::Log::Write("Baseline initialization failed; projectile capture disabled");
                SetBaselineEnabled(false);
                return true;
            }
        }
        SetBaselineEnabled(baselineInitialized);
        return true;
    }
}

extern "C" __declspec(dllexport) bool F4SEPlugin_Query(const F4SEInterface* api, PluginInfo* info)
{
    if (info) {
        info->infoVersion = PluginInfo::kInfoVersion;
        info->name = "TrueAim";
        info->version = 1;
    }
    return Compatible(api);
}

extern "C" __declspec(dllexport) bool F4SEPlugin_Load(const F4SEInterface* api)
{
    if (!Compatible(api) || !TrueAim::Log::Initialize()) {
        return false;
    }

    g_pluginHandle = api->GetPluginHandle();
    if (g_pluginHandle == kPluginHandle_Invalid) {
        TrueAim::Log::Write("Load failed: invalid plugin handle");
        return false;
    }

    g_trampoline = static_cast<F4SETrampolineInterface*>(api->QueryInterface(kInterface_Trampoline));
    if (!g_trampoline || g_trampoline->interfaceVersion < F4SETrampolineInterface::kInterfaceVersion) {
        TrueAim::Log::Write("Load failed: trampoline interface unavailable");
        return false;
    }

    g_tasks = static_cast<F4SETaskInterface*>(api->QueryInterface(kInterface_Task));
    if (!g_tasks || g_tasks->interfaceVersion < F4SETaskInterface::kInterfaceVersion) {
        TrueAim::Log::Write("Load failed: task interface unavailable");
        return false;
    }

    auto* messaging = static_cast<F4SEMessagingInterface*>(api->QueryInterface(kInterface_Messaging));
    if (!messaging || messaging->interfaceVersion < F4SEMessagingInterface::kInterfaceVersion ||
        !messaging->RegisterListener(g_pluginHandle, "F4SE", OnF4SEMessage)) {
        TrueAim::Log::Write("Load failed: messaging interface unavailable");
        return false;
    }

    TrueAim::Log::Write(std::string("TrueAim 1.0.7 runtime=") + TrueAim::Engine::RuntimeName());
    TrueAim::Settings::Initialize();
    if (!TrueAim::Plugin::EnsureBaseline()) {
        TrueAim::Log::Write("Load failed: baseline initialization");
        return false;
    }

    TrueAim::Log::Write("Load complete");
    return true;
}
