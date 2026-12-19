#pragma once

#include <algorithm>
#include <array>
#include <cctype>
#include <string>
#include <string_view>

/** @brief Tells what kind of water a record describes, so that the water of any mod gets the ice of its kind. */
struct WaterKind
{
    /** @brief What a water record says about itself. */
    struct Record
    {
        std::string_view editorId;
        float speed = 0.0f;  // of its waves over the ground, as the record stores it
        bool hasFlowmap = false;
        bool harmful = false;
    };

    bool freezes = true;
    bool puddle = false;   // a puddle or a trough, without a shore of its own
    float current = 0.0f;  // 0 still, 1 a river
    float marsh = 0.0f;    // 1 = shallow water over peat and mud

    bool operator==(const WaterKind&) const = default;

    /** @brief Cells round a water that its width is judged by: 2 to each side. */
    static constexpr int kWidthReach = 2;

    static std::string Lower(std::string_view a_text)
    {
        std::string lower(a_text);
        std::ranges::transform(lower, lower.begin(), [](unsigned char a_c) { return static_cast<char>(std::tolower(a_c)); });
        return lower;
    }

    /**
     * @brief The current left where a river's water spreads out: mods give a lake that a river runs through the river's record.
     * @param level Cells of the 5 by 5 round it, its own included, with water at the same height.
     */
    static float CurrentOver(float current, int level)
    {
        constexpr float river = 11.0f;  // a river's bends count this many
        constexpr float lake = 14.0f;
        return current * (1.0f - std::clamp((static_cast<float>(level) - river) / (lake - river), 0.0f, 1.0f));
    }

    /** @brief Skyrim's lakes store speeds up to 0.7 and its creeks and rivers 1 to 3; mods that replace the speed keep the names. */
    static WaterKind Of(const Record& record)
    {
        constexpr std::array<std::string_view, 12> neverFreezes{ "volcanic", "lava", "magma", "hotspring", "hot_spring", "geyser", "blood", "ichor", "toxic", "poison", "shadowmere", "apocrypha" };
        constexpr std::array<std::string_view, 4> rivers{ "river", "creek", "stream", "rapids" };
        constexpr std::array<std::string_view, 5> marshes{ "marsh", "swamp", "bog", "murk", "morthal" };
        constexpr std::array<std::string_view, 4> smallWaters{ "puddle", "trough", "barrel", "bucket" };
        constexpr float stillSpeed = 0.75f;
        constexpr float riverSpeed = 1.0f;
        constexpr float flowmapCurrent = 0.5f;  // lakes have one too, where a river runs through them
        constexpr float marshCurrent = 0.4f;

        const std::string name = Lower(record.editorId);
        const auto has = [&](std::string_view word) { return name.find(word) != std::string::npos; };
        WaterKind kind;
        kind.freezes = !record.harmful && std::ranges::none_of(neverFreezes, has);
        kind.puddle = std::ranges::any_of(smallWaters, has);
        kind.marsh = std::ranges::any_of(marshes, has) ? 1.0f : 0.0f;
        const bool still = has("noflow");
        kind.current = still ? 0.0f : std::clamp((record.speed - stillSpeed) / (riverSpeed - stillSpeed), 0.0f, 1.0f);
        if (record.hasFlowmap || (has("flow") && !still))
            kind.current = std::max(kind.current, flowmapCurrent);
        if (std::ranges::any_of(rivers, has))
            kind.current = 1.0f;
        if (kind.marsh > 0.0f)
            kind.current *= marshCurrent;
        return kind;
    }
};
