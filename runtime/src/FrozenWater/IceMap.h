#pragma once

#include "Base.h"

#include "CellWaters.h"
#include "IceClimate.h"
#include "WaterKind.h"


/** @brief The kind of every water record in the load order. */
using WaterKinds = std::unordered_map<const RE::TESWaterForm*, WaterKind>;

/** @brief The ice of every water in a worldspace, one texel a cell, worked out from the water's height, the date and the weather. */
class IceMap
{
public:
    /** @brief One cell's water: thickness, white and snow of its ice and how far it has closed, then floes, the kind of water and its current. */
    struct Texel
    {
        IceClimate::Ice ice;
        float floes = 0.0f;
        WaterKind kind;
        float current = 0.0f;  // what its width leaves of the kind's
    };

    /**
     * @brief Brings the map to the current worldspace, date and weather. Main thread.
     * @param warmth Degrees C added everywhere.
     * @return True when the texels changed.
     */
    bool Update(float warmth, const WaterKinds& kinds);

    /** @brief Texels of the square map, south-west first; empty where the worldspace has no climate. */
    const std::vector<Texel>& Texels() const { return texels; }
    std::uint32_t Size() const { return size; }
    /** @brief World position of the map's middle. */
    RE::NiPoint2 Center() const { return center; }
    /** @brief The height of a cell's water, or no value where the cell has none above its land. */
    std::optional<float> WaterHeight(std::int32_t a_x, std::int32_t a_y) const;

private:
    struct Place
    {
        float temperature = 0.0f;
        float openSea = 0.0f;
        WaterKind kind{ .freezes = false, .puddle = false, .current = 0.0f, .marsh = 0.0f };
        float current = 0.0f;
        bool known = false;
    };

    void Clear();
    void MapPlaces(const RE::TESWorldSpace& worldSpace, const std::vector<CellWaters::Cell>& waters, const WaterKinds& kinds);
    void SpreadPlaces();
    void UpdateFreshSnow(float hours);
    void Freeze(float month, float warmth);

    std::vector<Place> places;
    std::vector<Texel> texels;
    std::unordered_map<std::int64_t, float> heights;  // by cell, x in the high half
    IceClimate::Table table;
    RE::NiPoint2 center{};
    std::uint32_t size = 0;
    const RE::TESWorldSpace* mapped = nullptr;
    bool waiting = false;  // for the mapped worldspace's cells, still being read
    float lastHours = -1.0f;
    float lastWarmth = 0.0f;
    float lastMonth = -1.0f;
    float freshSnow = 0.0f;
};
