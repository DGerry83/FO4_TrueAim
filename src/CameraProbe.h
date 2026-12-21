#pragma once

#include "BaselineTypes.h"

namespace TrueAim
{
    struct CameraFocusSample
    {
        ProbeStatus status{ ProbeStatus::not_captured };
        std::int32_t cameraState{ -1 };
        Vec3Snapshot eye{}, forward{}, focus{};
        bool focusHit{};
        float maxDistance{};
    };
}

namespace TrueAim::CameraProbe
{
    std::int32_t CameraState() noexcept;
    CameraFocusSample Capture(float maxDistance) noexcept;
}
