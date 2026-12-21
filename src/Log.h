#pragma once

#include <filesystem>
#include <string_view>

namespace TrueAim::Log
{
    bool Initialize() noexcept;
    const std::filesystem::path& Directory() noexcept;
    void Write(std::string_view message) noexcept;
}
