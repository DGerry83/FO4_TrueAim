#include "Settings.h"

#include "Log.h"

#include <atomic>
#include <fstream>
#include <mutex>
#include <string>
#include <string_view>
#include <system_error>

namespace TrueAim::Settings
{
    namespace
    {
        std::atomic_bool globalEnabled{ true };
        std::atomic_bool adsEnabled{ true };
        std::atomic_bool hipFireEnabled{ false };
        std::atomic_bool debugLogging{ false };
        std::mutex saveMutex;

        std::filesystem::path Path()
        {
            return Log::Directory() / "TrueAim_settings.ini";
        }

        void Save() noexcept
        {
            try {
                const std::lock_guard lock(saveMutex);
                const auto path = Path();
                auto temporary = path;
                temporary += ".tmp";
                {
                    std::ofstream output(temporary, std::ios::out | std::ios::trunc);
                    if (!output.is_open()) {
                        Log::Write("Settings save failed: temporary file open");
                        return;
                    }
                    output << "[TrueAim]\n";
                    output << "globalEnabled=" << GlobalEnabled() << '\n';
                    output << "adsEnabled=" << AdsEnabled() << '\n';
                    output << "hipFireEnabled=" << HipFireEnabled() << '\n';
                    output << "debugLogging=" << DebugLogging() << '\n';
                }

                std::error_code error;
                std::filesystem::rename(temporary, path, error);
                if (error) {
                    std::error_code ignored;
                    std::filesystem::remove(path, ignored);
                    error.clear();
                    std::filesystem::rename(temporary, path, error);
                }
                if (error) {
                    Log::Write("Settings save failed: rename");
                }
            } catch (...) {
                Log::Write("Settings save exception");
            }
        }

        void Assign(std::string_view key, bool value) noexcept
        {
            if (key == "globalEnabled") {
                globalEnabled.store(value, std::memory_order_relaxed);
            } else if (key == "adsEnabled") {
                adsEnabled.store(value, std::memory_order_relaxed);
            } else if (key == "hipFireEnabled") {
                hipFireEnabled.store(value, std::memory_order_relaxed);
            } else if (key == "debugLogging") {
                debugLogging.store(value, std::memory_order_relaxed);
            }
        }
    }

    void Initialize() noexcept
    {
        try {
            std::ifstream input(Path());
            if (!input.is_open()) {
                return;
            }
            std::string line;
            while (std::getline(input, line)) {
                if (!line.empty() && line.back() == '\r') {
                    line.pop_back();
                }
                const auto separator = line.find('=');
                if (separator == std::string::npos || separator + 2 != line.size()) {
                    continue;
                }
                const auto value = line.back();
                if (value != '0' && value != '1') {
                    continue;
                }
                Assign(std::string_view(line).substr(0, separator), value == '1');
            }
            Log::Write("Settings loaded");
        } catch (...) {
            Log::Write("Settings load exception");
        }
    }

    bool GlobalEnabled() noexcept { return globalEnabled.load(std::memory_order_relaxed); }
    void SetGlobalEnabled(bool enabled) noexcept { globalEnabled.store(enabled, std::memory_order_relaxed); Save(); }
    bool AdsEnabled() noexcept { return adsEnabled.load(std::memory_order_relaxed); }
    void SetAdsEnabled(bool enabled) noexcept { adsEnabled.store(enabled, std::memory_order_relaxed); Save(); }
    bool HipFireEnabled() noexcept { return hipFireEnabled.load(std::memory_order_relaxed); }
    void SetHipFireEnabled(bool enabled) noexcept { hipFireEnabled.store(enabled, std::memory_order_relaxed); Save(); }
    bool DebugLogging() noexcept { return debugLogging.load(std::memory_order_relaxed); }
    void SetDebugLogging(bool enabled) noexcept { debugLogging.store(enabled, std::memory_order_relaxed); Save(); }
}
