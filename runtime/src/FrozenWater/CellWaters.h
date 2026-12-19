#pragma once

#include "Base.h"

/** @brief The water of every exterior cell of the worldspaces under Skyrim's climate, read off the load order's files once at data load:
 * a cell counts where its water lies above its lowest land. */
namespace CellWaters
{
    struct Cell
    {
        std::int32_t x = 0;
        std::int32_t y = 0;
        float height = 0.0f;
        RE::TESWaterForm* water = nullptr;  // null where the record names water the load order does not hold
    };

    /** @brief The worldspace whose cells and climate a worldspace uses, or null when that climate is not Skyrim's (other realms never freeze). */
    const RE::TESWorldSpace* FrozenRoot(const RE::TESWorldSpace* a_worldSpace);

    /** @brief Starts reading every worldspace FrozenRoot keeps, on one thread beside the game. At data load, once. */
    void Start();

    /** @brief A worldspace's cells, or null while they are still being read. */
    const std::vector<Cell>* Find(const RE::TESWorldSpace* a_root);
}
