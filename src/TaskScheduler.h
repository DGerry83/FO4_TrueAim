#pragma once

#include <Windows.h>

#include "F4SE.h"
#include "f4se/GameThreads.h"

namespace TrueAim::TaskScheduler
{
    bool AddDelayedTask(F4SETaskInterface* tasks, ITaskDelegate* task, std::uint32_t delayMs) noexcept;
}
