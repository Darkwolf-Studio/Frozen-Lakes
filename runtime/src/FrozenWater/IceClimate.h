#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <numbers>

/** @brief How much ice a water carries, from the temperature of its place over the past year; any date is one evaluation. */
namespace IceClimate
{
    inline constexpr float kUnitsPerDegree = 2000.0f;
    inline constexpr float kMonthsPerYear = 12.0f;
    /// Degrees C between the year's mean and its warmest month; Morning Star (month 0) is the coldest.
    inline constexpr float kSeasonSwing = 8.0f;
    /// Keeps water beside land that is snowy all year frozen all year.
    inline constexpr float kColdBias = -4.0f;
    inline constexpr float kSeaFreezingPoint = -1.9f;

    inline float Smoothstep(float a_from, float a_to, float a_value)
    {
        const float t = std::clamp((a_value - a_from) / (a_to - a_from), 0.0f, 1.0f);
        return t * t * (3.0f - 2.0f * t);
    }

    /** @brief The state of one water's ice; lengths in metres, the rest 0 to 1. */
    struct Ice
    {
        float thickness = 0.0f;
        float white = 0.0f;
        float snow = 0.0f;
        float wet = 0.0f;
        float cover = 0.0f;
    };

    /** @brief Degrees C at a water's height, halfway between the seasons. */
    inline float PlaceTemperature(float a_height)
    {
        return -a_height / kUnitsPerDegree + kColdBias;
    }

    /** @brief Degrees C the season adds; month is fractional and may lie outside the year. */
    inline float SeasonTemperature(float a_month)
    {
        return -kSeasonSwing * std::cos(2.0f * std::numbers::pi_v<float> * a_month / kMonthsPerYear);
    }

    /**
     * @brief Thickens a sheet by freezing degree-days under its snow.
     * @details Solves h^2 / (2 k) + h (snow / kSnow + 1 / H) = energy / (rho L), US Army EM 1110-2-1612.
     */
    inline float Thicken(float thickness, float snow, float degreeDays)
    {
        constexpr float iceConductivity = 2.21f;
        constexpr float snowConductivity = 0.23f;
        constexpr float airTransfer = 20.0f;
        constexpr float degreeDaysToDepth = 86400.0f / (917.0f * 333400.0f);
        const float resistance = std::max(snow, 0.0f) / snowConductivity + 1.0f / airTransfer;
        const float lag = iceConductivity * resistance;
        const float energy = thickness * thickness / (2.0f * iceConductivity) + thickness * resistance + std::max(degreeDays, 0.0f) * degreeDaysToDepth;
        return std::sqrt(lag * lag + 2.0f * iceConductivity * energy) - lag;
    }

    /** @brief The ice at a fractional month on a water whose place has the given temperature between the seasons. */
    inline Ice IceAt(float placeTemperature, float month)
    {
        constexpr float monthsPerStep = 5.0f * kMonthsPerYear / 365.0f;
        constexpr float daysPerStep = 5.0f;
        constexpr int steps = 85;  // 14 months: the last thaw is always inside
        constexpr float meltPerDegreeDay = 0.006f;
        constexpr float snowMeltPerDegreeDay = 0.012f;
        constexpr float snowfallPerDay = 0.0022f;
        constexpr float thinnestForSnow = 0.03f;
        constexpr float spareBuoyancy = 83.0f;  // kg/m2 for each metre of ice
        constexpr float snowDensity = 250.0f;

        // Wind sweeps a lake; only the coldest places keep a closed blanket
        const float mostSnow = std::lerp(0.25f, 0.03f, Smoothstep(-12.0f, -2.0f, placeTemperature));
        Ice ice;
        float temperature = 0.0f;
        for (int step = steps - 1; step >= 0; --step) {
            temperature = placeTemperature + SeasonTemperature(month - static_cast<float>(step) * monthsPerStep);
            if (temperature < 0.0f) {
                ice.thickness = Thicken(ice.thickness, ice.snow, -temperature * daysPerStep);
                ice.snow = std::min(ice.snow + snowfallPerDay * daysPerStep, mostSnow);
            } else {
                ice.thickness = std::max(ice.thickness - meltPerDegreeDay * temperature * daysPerStep, 0.0f);
                ice.snow = std::max(ice.snow - snowMeltPerDegreeDay * temperature * daysPerStep, 0.0f);
            }
            if (ice.thickness < thinnestForSnow)
                ice.snow = 0.0f;
        }

        // Snow heavier than the sheet can float floods it, and the flooded snow freezes white
        const float load = ice.snow * snowDensity / (spareBuoyancy * std::max(ice.thickness, thinnestForSnow));
        ice.white = 0.08f + 0.70f * Smoothstep(0.4f, 1.4f, load);
        ice.wet = ice.thickness > 0.0f ? std::clamp(temperature / 5.0f, 0.0f, 1.0f) : 0.0f;
        ice.cover = std::clamp((ice.thickness - 0.01f) / 0.09f, 0.0f, 1.0f);
        return ice;
    }

    /** @brief IceAt for one date over every place temperature that matters, so a whole worldspace is a lookup a cell. */
    class Table
    {
    public:
        void Build(float month)
        {
            for (std::size_t i = 0; i < ices.size(); ++i)
                ices[i] = IceAt(kColdest + static_cast<float>(i) * kStep, month);
        }

        Ice At(float placeTemperature) const
        {
            const float position = std::clamp((placeTemperature - kColdest) / kStep, 0.0f, static_cast<float>(ices.size() - 1));
            const auto index = std::min(static_cast<std::size_t>(position), ices.size() - 2);
            const float t = position - static_cast<float>(index);
            const Ice& a = ices[index];
            const Ice& b = ices[index + 1];
            return { std::lerp(a.thickness, b.thickness, t), std::lerp(a.white, b.white, t), std::lerp(a.snow, b.snow, t), std::lerp(a.wet, b.wet, t), std::lerp(a.cover, b.cover, t) };
        }

    private:
        static constexpr float kColdest = -30.0f;
        static constexpr float kStep = 0.25f;
        std::array<Ice, 201> ices{};  // up to 20 degrees
    };
}
