#pragma once
#include <cstdint>
#include <unordered_set>
namespace RE { class Actor; class PlayerCharacter; }
namespace lake_gear {
    float equippedWeight(RE::PlayerCharacter* player);
    // The same weighing for any other actor, cached per actor and refreshed on
    // its own equip events and every 10 s.
    float equippedWeight(RE::Actor* actor);
    // Lets go of the cached weights of actors no longer near the ice: all of
    // them, or every actor but those still standing on it.
    void forgetActors();
    void keepOnly(const std::unordered_set<std::uint32_t>& standing);
    float random01();
    void reset();
}
