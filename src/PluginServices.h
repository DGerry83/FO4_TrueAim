#pragma once

#include <Windows.h>

#include "F4SE.h"
#include "f4se/GameThreads.h"

namespace TrueAim::Plugin
{
    PluginHandle Handle() noexcept;
    F4SETrampolineInterface* Trampoline() noexcept;
    F4SETaskInterface* Tasks() noexcept;
    bool EnsureBaseline() noexcept;
}
