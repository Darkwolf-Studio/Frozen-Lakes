#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <optional>

namespace lake_providers::climate
{
    inline int calendarSeason(float month, int winterMonth=11, int springMonth=2)
    {
        if (!std::isfinite(month) || month < 0.0f || month >= 12.0f) return 2;
        const auto index = static_cast<int>(month);
        const int sinceWinter=(index-winterMonth+12)%12;
        if (sinceWinter < (springMonth-winterMonth+12)%12) return 4;
        if (index>=springMonth && index<5) return 1;
        if (index>=5 && index<8) return 2;
        return 3;
    }

    constexpr int fromSeasonsAPI(std::uint32_t value)
    {
        // powerofthree's SEASON_TYPE: none, winter, spring, summer, autumn.
        switch (value) {
        case 1: return 4;
        case 2: return 1;
        case 3: return 2;
        case 4: return 3;
        default: return 0;
        }
    }

    inline float frostfallBias(float temperature)
    {
        // A narrow band around the freezing point of water. Frostfall's personal-exposure neutral is +10.
        if (temperature < -1.0f) return std::min((-1.0f - temperature) / 24.0f, 1.0f);
        if (temperature > 1.0f) return -std::min((temperature - 1.0f) / 19.0f, 1.0f);
        return 0.0f;
    }

    inline std::optional<float> survivalBias(int level, float freezingWaterLevel, float updatedHour, double now)
    {
        // Survival's outdoor scale is 0 (warm), 3 (cool), 6 (freezing), up to 20 in a night blizzard.
        // A swim can leave a different value in the quest until its next update.
        if (level < 0 || level > 20 || !std::isfinite(freezingWaterLevel) ||
            level == std::trunc(freezingWaterLevel) || !std::isfinite(updatedHour) ||
            !std::isfinite(now) || updatedHour < 0 || updatedHour > now || now - updatedHour > 1.0)
            return std::nullopt;
        return std::clamp((level - 3) / 6.0f, -1.0f, 1.0f);
    }
}
