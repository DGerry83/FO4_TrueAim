#include "Log.h"

#include <Windows.h>
#include <shlobj.h>

#include <fstream>
#include <mutex>

namespace TrueAim::Log
{
    namespace
    {
        std::mutex g_mutex;
        std::ofstream g_stream;
        std::filesystem::path g_directory;
    }

    bool Initialize() noexcept
    {
        try {
            char documents[MAX_PATH]{};
            const auto result = SHGetFolderPathA(nullptr, CSIDL_MYDOCUMENTS, nullptr, SHGFP_TYPE_CURRENT, documents);
            if (FAILED(result)) {
                return false;
            }

            g_directory = std::filesystem::path(documents) / "My Games" / "Fallout4" / "F4SE";
            std::filesystem::create_directories(g_directory);
            g_stream.open(g_directory / "TrueAim.log", std::ios::out | std::ios::trunc);
            return g_stream.is_open();
        } catch (...) {
            return false;
        }
    }

    const std::filesystem::path& Directory() noexcept
    {
        return g_directory;
    }

    void Write(std::string_view message) noexcept
    {
        try {
            const std::lock_guard lock(g_mutex);
            if (g_stream.is_open()) {
                g_stream << "[TrueAim " << GetTickCount64() << "] " << message << '\n';
                g_stream.flush();
            }
        } catch (...) {
        }
    }
}
