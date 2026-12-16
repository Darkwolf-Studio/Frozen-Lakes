#pragma once
#include "LakeModel.h"
#include "LakeSeason.h"

namespace RE { class TESWorldSpace; class NiAVObject; }

namespace distant_ice {
    void map_surface(RE::NiAVObject* root, Lake::Patch patch, std::optional<Lake::CrackPoint> crack = {});
    void reset();
    void pump();
    bool settled(Lake::Patch patch);
    bool hidden(const lake_season::Bounds& bounds);
    void update(RE::TESWorldSpace* world, const Lake::Heights& heights, const Lake::Heights& frozen,
                const Lake::DamageMap& damage, Lake::Tile player, double hour,
                const std::unordered_set<Lake::Tile, Lake::TileHash>& ready,
                const std::unordered_map<Lake::Tile, std::uint32_t, Lake::TileHash>& placedWater,
                const lake_season::BankCorners& banks);
}
