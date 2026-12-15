#pragma once
#include "LakeModel.h"
#include <RE/Skyrim.h>
#include <optional>

namespace Lake {
// Both renderers consult the same winning water data. Baked elevations only
// identify the intended basin when another plugin replaces a water record.
inline std::optional<float> liveWater(RE::TES* game,RE::TESObjectCELL* cell,
    RE::TESWorldSpace* world,const RE::NiPoint3& pos,Tile tile,const Origins& origins) {
    if(!cell || !cell->IsAttached() || cell->IsInteriorCell() || cell->GetRuntimeData().worldSpace!=world) return {};
    auto usable=[](float value){return std::isfinite(value) && std::abs(value)<500000.f;};
    float water{};
    if(const auto placed=origins.find(tile);placed!=origins.end()) {
        auto* ref=RE::TESForm::LookupByID<RE::TESObjectREFR>(placed->second);
        if(!ref || ref->IsDisabled() || ref->IsDeleted() || ref->GetWorldspace()!=world) return {};
        const auto delta=pos-ref->GetPosition();
        if(!within_placed_water(delta.x,delta.y,ref->GetAngleZ(),ref->GetScale())) return {};
        water=ref->GetPositionZ();
    } else {
        if(!cell->cellFlags.any(RE::TESObjectCELL::Flag::kHasWater)) return {};
        if(!cell->GetWaterHeight(pos,water) || !usable(water)) {
            water=cell->GetRuntimeData().waterHeight;
            if(!usable(water)) water=game->GetWaterHeight(pos,cell);
            if(!usable(water)) water=world->defaultWaterHeight;
        }
    }
    if(!usable(water) || std::abs(water-pos.z)>96.f) return {};
    return water;
}

inline bool submergedTerrain(RE::TES* game,const RE::NiPoint3& pos,float water,int span) {
    return lakeTerrain(water,span,false,[&](float dx,float dy,float& ground) {
        return game->GetLandHeight(pos+RE::NiPoint3{dx,dy,0},ground);
    });
}
}
