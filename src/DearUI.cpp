#include "DearUI.h"

#include "Log.h"
#include "Settings.h"

#include <DearModdingUI/CUIAPI.h>

#include <Windows.h>

#include <cstring>
#include <sstream>

namespace TrueAim::DearUI
{
    namespace
    {
        const DMUI_HostAPI* g_api{};
        const DMUI_UIAPI* g_ui{};
        DMUI_ClientHandle g_client{ DMUI_INVALID_CLIENT_HANDLE };
        bool attempted{};

        using Getter = bool (*)() noexcept;
        using Setter = void (*)(bool) noexcept;

        void DMUI_CALL OnHostReady(const DMUI_HostReadyInfo*, void*) noexcept
        {
            Log::Write("DearModdingUI host ready");
        }

        void DMUI_CALL OnHostUnavailable(DMUI_UnavailableReason reason, void*) noexcept
        {
            std::ostringstream out;
            out << "DearModdingUI host unavailable reason=" << reason;
            Log::Write(out.str());
        }

        DMUI_Result DrawCheckbox(const char* label, Getter getter, Setter setter) noexcept
        {
            if (!g_ui || !g_ui->checkbox) {
                return DMUI_RESULT_HOST_NOT_READY;
            }
            auto value = static_cast<std::uint32_t>(getter());
            std::uint32_t changed{};
            const auto result = g_ui->checkbox(g_client, label, &value, &changed);
            if (result == DMUI_RESULT_OK && changed) {
                setter(value != 0);
            }
            return result;
        }

        DMUI_Result DrawText(const char* text) noexcept
        {
            return g_ui->text(g_client, text, std::strlen(text));
        }

        DMUI_Result DMUI_CALL DrawPage(void*) noexcept
        {
            if (!g_ui || !g_ui->text) {
                return DMUI_RESULT_HOST_NOT_READY;
            }
            auto result = DrawText("Third-person weapon aiming");
            if (result != DMUI_RESULT_OK) {
                return result;
            }
            result = DrawCheckbox("Enable TrueAim (global)", &Settings::GlobalEnabled, &Settings::SetGlobalEnabled);
            if (result != DMUI_RESULT_OK) {
                return result;
            }
            result = DrawCheckbox("Enable ADS correction", &Settings::AdsEnabled, &Settings::SetAdsEnabled);
            if (result != DMUI_RESULT_OK) {
                return result;
            }
            result = DrawCheckbox("Enable hip-ready correction",
                &Settings::HipFireEnabled, &Settings::SetHipFireEnabled);
            if (result != DMUI_RESULT_OK) {
                return result;
            }
            result = DrawCheckbox("Enable diagnostic logging", &Settings::DebugLogging, &Settings::SetDebugLogging);
            if (result != DMUI_RESULT_OK) {
                return result;
            }
            result = DrawText("Hip-ready correction activates only during the forward weapon-ready pose.");
            if (result != DMUI_RESULT_OK) {
                return result;
            }
            result = DrawText("Diagnostics are written to Documents/My Games/Fallout4/F4SE.");
            return result;
        }

        bool Register() noexcept
        {
            const auto host = GetModuleHandleW(L"DearModdingUI.dll");
            if (!host) {
                Log::Write("DearModdingUI not present; using code defaults");
                return false;
            }
            using GetApiFn = const DMUI_HostAPI* (__cdecl*)(std::uint32_t);
            const auto getApi = reinterpret_cast<GetApiFn>(GetProcAddress(host, "DMUI_GetAPI"));
            if (!getApi) {
                Log::Write("DearModdingUI API export not found; using code defaults");
                return false;
            }

            for (auto minor = DMUI_ABI_MINOR;; --minor) {
                g_api = getApi(DMUI_MAKE_ABI_VERSION(DMUI_ABI_MAJOR, minor));
                if (g_api) {
                    break;
                }
                if (minor == 0) {
                    Log::Write("DearModdingUI ABI unavailable; using code defaults");
                    return false;
                }
            }
            if (g_api->abiMajor != DMUI_ABI_MAJOR || !g_api->registerClient || !g_api->registerPage) {
                Log::Write("DearModdingUI ABI mismatch; using code defaults");
                g_api = nullptr;
                return false;
            }
            g_ui = g_api->ui;
            if (!g_ui) {
                Log::Write("DearModdingUI drawing API unavailable; using code defaults");
                g_api = nullptr;
                return false;
            }

            DMUI_ClientDescriptor client{};
            client.id = "trueaim";
            client.displayName = "TrueAim";
            client.version = DMUI_MAKE_VERSION(1, 0);
            client.onHostReady = &OnHostReady;
            client.onHostUnavailable = &OnHostUnavailable;
            client.capabilities = DMUI_CLIENT_CAPABILITY_NONE;
            client.iconName = "crosshair";
            client.origin = DMUI_CLIENT_ORIGIN_NATIVE;
            const auto clientResult = g_api->registerClient(&client, &g_client);
            if (clientResult != DMUI_RESULT_OK) {
                std::ostringstream out;
                out << "DearModdingUI client registration failed: " << DMUI_ResultToString(clientResult);
                Log::Write(out.str());
                g_api = nullptr;
                g_ui = nullptr;
                g_client = DMUI_INVALID_CLIENT_HANDLE;
                return false;
            }

            DMUI_PageDescriptor page{};
            page.id = "general";
            page.displayName = "TrueAim";
            page.summary = "Third-person weapon aiming";
            page.kind = DMUI_PAGE_KIND_SETTINGS;
            page.draw = &DrawPage;
            page.iconName = "sliders-horizontal";
            DMUI_PageHandle pageHandle{};
            const auto pageResult = g_api->registerPage(g_client, &page, &pageHandle);
            if (pageResult != DMUI_RESULT_OK) {
                std::ostringstream out;
                out << "DearModdingUI page registration failed: " << DMUI_ResultToString(pageResult);
                Log::Write(out.str());
                g_api = nullptr;
                g_ui = nullptr;
                g_client = DMUI_INVALID_CLIENT_HANDLE;
                return false;
            }

            Log::Write("DearModdingUI settings page registered");
            return true;
        }
    }

    void Initialize() noexcept
    {
        if (attempted) {
            return;
        }
        attempted = true;
        try {
            Register();
        } catch (...) {
            Log::Write("DearModdingUI initialization exception; using code defaults");
            g_api = nullptr;
            g_ui = nullptr;
            g_client = DMUI_INVALID_CLIENT_HANDLE;
        }
    }
}
