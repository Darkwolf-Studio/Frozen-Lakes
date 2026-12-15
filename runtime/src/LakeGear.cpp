#include "LakeGear.h"
#include "LakePressure.h"
#include <RE/Skyrim.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <random>
#include <vector>

namespace lake_gear {
namespace {
    using Clock=std::chrono::steady_clock;
    std::atomic_bool dirty{true};
    Clock::time_point refreshAfter{};
    float cached{};

    class EquipEvents final : public RE::BSTEventSink<RE::TESEquipEvent> {
    public:
        RE::BSEventNotifyControl ProcessEvent(const RE::TESEquipEvent* event,
            RE::BSTEventSource<RE::TESEquipEvent>*) override {
            if (event && event->actor && event->actor->IsPlayerRef()) dirty.store(true);
            return RE::BSEventNotifyControl::kContinue;
        }
    } events;
    bool listening{};

    float weight(const RE::TESForm* form) {
        const float w=form->GetWeight();
        return std::isfinite(w) && w>0 ? w : 0.0f;
    }
    bool bothHands(const RE::TESObjectWEAP* weapon) {
        // Skyrim.esm EQUP BothHands also covers modded weapons with a one-hand animation.
        const auto* slot=weapon->GetEquipSlot();
        return weapon->IsTwoHandedSword() || weapon->IsTwoHandedAxe() || weapon->IsBow() ||
            weapon->IsCrossbow() || (slot && slot->GetFormID()==0x00013F45);
    }
    struct Loadout {
        float armorWeight{};
        std::vector<RE::FormID> armorSeen;
        void addArmor(RE::TESObjectARMO* armor) {
            if (!armor || (armor->IsClothing() && !armor->IsShield())) return;
            if (armor->HasKeywordString("ArmorBackpack") || armor->HasKeywordString("ClothingBackpack")) return;
            const auto id=armor->GetFormID();
            if (std::ranges::find(armorSeen,id)!=armorSeen.end()) return;
            armorSeen.push_back(id);
            armorWeight+=weight(armor);
        }
    };
    RE::TESObjectWEAP* equippedHand(RE::PlayerCharacter* player,bool left,Loadout& loadout) {
        auto* object=player->GetEquippedObject(left);
        if (!object) return nullptr;
        if (auto* armor=object->As<RE::TESObjectARMO>(); armor && armor->IsShield()) {
            loadout.addArmor(armor);
            return nullptr;
        }
        auto* weapon=object->As<RE::TESObjectWEAP>();
        return weapon && !weapon->IsBound() && !weapon->IsHandToHandMelee() ? weapon : nullptr;
    }
    float measure(RE::PlayerCharacter* player) {
        Loadout gear;
        if (auto* changes=player->GetInventoryChanges(true); changes && changes->entryList) {
            // These are per-base-form entries. An armor covering several body slots contributes once.
            for (auto* entry : *changes->entryList) {
                if (!entry || !entry->object) continue;
                auto* armor=entry->object->As<RE::TESObjectARMO>();
                if (armor && entry->IsWorn()) gear.addArmor(armor);
            }
        }
        auto* right=equippedHand(player,false,gear);
        auto* left=equippedHand(player,true,gear);
        return gear.armorWeight+lake_pressure::weaponWeight(
            right ? right->GetFormID() : 0,right ? weight(right) : 0.0f,
            left ? left->GetFormID() : 0,left ? weight(left) : 0.0f,
            right && right==left && bothHands(right));
    }
}

float equippedWeight(RE::PlayerCharacter* player) {
    if (!player) return 0.0f;
    if (!listening) {
        if (auto* eventsSource=RE::ScriptEventSourceHolder::GetSingleton()) {
            eventsSource->AddEventSink<RE::TESEquipEvent>(&events);
            listening=true;
        }
    }
    const auto now=Clock::now();
    // Some scripted equipment swaps bypass equip events. Validate periodically
    // while on lake ice; normal ticks only read the cached sum.
    if (dirty.exchange(false) || now>=refreshAfter) {
        cached=measure(player);
        refreshAfter=now+std::chrono::seconds(10);
    }
    return cached;
}
float random01() {
    static std::mt19937 rng{std::random_device{}()};
    return std::generate_canonical<float,24>(rng);
}
void reset() { dirty.store(true); }
}
