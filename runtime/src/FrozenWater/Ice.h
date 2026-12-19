#pragma once

#include "Base.h"

/** @brief The ice drawn over what the game draws: after the game draws one of Frozen Lakes' pieces, a bank near frozen water or (with a
 * standalone host) a water shape, the shape is drawn once more with the game's own vertex shader and our pixel shader. Nothing else of
 * the game's drawing changes. */
namespace Ice
{
    /** @brief With followClimate the place, date and weather decide the ice; without it every water that freezes is drawn at the values below warmth. */
    struct Settings
    {
        bool followClimate = true;
        float warmth = 0.0f;  // degrees C added everywhere
        float cover = 1.0f;
        float thickness = 0.40f;  // metres
        float white = 0.10f;
        float snow = 0.03f;  // metres
        float wet = 0.0f;
        float floes = 0.0f;
    };

    /** @brief One slider: its key in FrozenWater.ini, its field, range and words. */
    struct Slider
    {
        const char* key;
        float Settings::* field;
        float low;
        float high;
        const char* label;
        const char* tip;
    };
    inline constexpr std::array<Slider, 7> kSliders{ {
        { "fWarmth", &Settings::warmth, -15.0f, 15.0f, "Warmer or colder (degrees C)", "Added to every place's temperature: below 0 more ice, above 0 less" },
        { "fCover", &Settings::cover, 0.0f, 1.0f, "Ice cover", "How much of the water the ice closes over" },
        { "fThickness", &Settings::thickness, 0.02f, 1.28f, "Thickness (m)", "Metres of ice" },
        { "fWhite", &Settings::white, 0.0f, 1.0f, "White ice", "Share of white snow ice and frost" },
        { "fSnow", &Settings::snow, 0.0f, 0.5f, "Snow depth (m)", "Metres of snow lying on the ice" },
        { "fWet", &Settings::wet, 0.0f, 1.0f, "Melt water", "Melt water lying on top" },
        { "fFloes", &Settings::floes, 0.0f, 1.0f, "Pancake ice", "Ice broken into pancakes by waves" },
    } };

    /** @brief Who loads the ice: on its own it draws the water's ice too; inside Frozen Lakes only Frozen Lakes' pieces are drawn as ice,
     * as that mod decides where a lake is frozen and can be walked on. */
    enum class Host : std::uint8_t
    {
        kStandalone,
        kFrozenLakes
    };

    /** @brief Reads the settings and the water records, loads the textures and shaders, and hooks the water and Lighting shaders. Main thread,
     * at data load. */
    void Install(Host a_host);

    /** @brief The host's own colour for its ice (1 each: none), laid over the clear and white ice of its pieces. */
    void SetTint(float a_red, float a_green, float a_blue);

}
