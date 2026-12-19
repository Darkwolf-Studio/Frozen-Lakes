#pragma once

#include "WaterKind.h"

#include <algorithm>
#include <cmath>
#include <string>
#include <string_view>

/** @brief Ice a frost spell lays on water: mods such as Frostwalker place the game's drift ice there as a hazard that lives for a while. */
namespace SpellIce
{
    constexpr float kFreezeSeconds = 0.6f;
    constexpr float kMeltSeconds = 2.5f;

    /** @brief True for a hazard drawn with the game's drift ice. The same shapes serve as crust on lava from a folder named after it. */
    inline bool IsIceFloe(std::string_view a_model)
    {
        const std::string model = WaterKind::Lower(a_model);
        return model.contains("icefloe") && !model.contains("lava");
    }

    /** @brief The share of its full width the ice has at an age in seconds: it spreads from the middle, and its area melts away evenly.
     * A hazard with no lifetime never melts. */
    inline float GetWidth(float a_age, float a_lifetime)
    {
        const float frozen = std::clamp(a_age / kFreezeSeconds, 0.0f, 1.0f);
        const float left = a_lifetime > 0.0f ? std::clamp((a_lifetime - a_age) / kMeltSeconds, 0.0f, 1.0f) : 1.0f;
        return std::sqrt(std::min(frozen, left));
    }
}
