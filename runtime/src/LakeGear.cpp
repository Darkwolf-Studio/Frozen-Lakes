#include "LakeGear.h"
#include "LakePressure.h"
#include <RE/Skyrim.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <mutex>
#include <random>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace lake_gear {
namespace {
    using Clock=std::chrono::steady_clock;
    std::atomic_bool dirty{true};
    Clock::time_point refreshAfter{};
    float cached{};
    // Other actors: their weight and when it is read again, by form ID; an
    // equip event of theirs marks them for a fresh read (events may arrive off
    // the main thread, so the marks are kept under a lock).
    struct Weighed { float weight{}; Clock::time_point refreshAfter{}; };
    std::unordered_map<RE::FormID,Weighed> actors;
    std::mutex marksMutex;
    std::unordered_set<RE::FormID> marked,weighed;

    class EquipEvents final : public RE::BSTEventSink<RE::TESEquipEvent> {
    public:
        RE::BSEventNotifyControl ProcessEvent(const RE::TESEquipEvent* event,
            RE::BSTEventSource<RE::TESEquipEvent>*) override {
            if (event && event->actor) {
                if (event->actor->IsPlayerRef()) dirty.store(true);
                else {
                    // Only actors already weighed on the ice are marked.
                    std::scoped_lock lock(marksMutex);
                    if (weighed.contains(event->actor->GetFormID())) marked.insert(event->actor->GetFormID());
                }
            }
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
    RE::TESObjectWEAP* equippedHand(RE::Actor* player,bool left,Loadout& loadout) {
        auto* object=player->GetEquippedObject(left);
        if (!object) return nullptr;
        if (auto* armor=object->As<RE::TESObjectARMO>(); armor && armor->IsShield()) {
            loadout.addArmor(armor);
            return nullptr;
        }
        auto* weapon=object->As<RE::TESObjectWEAP>();
        return weapon && !weapon->IsBound() && !weapon->IsHandToHandMelee() ? weapon : nullptr;
    }
    float measure(RE::Actor* player) {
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

namespace {
    void listen() {
        if (listening) return;
        if (auto* eventsSource=RE::ScriptEventSourceHolder::GetSingleton()) {
            eventsSource->AddEventSink<RE::TESEquipEvent>(&events);
            listening=true;
        }
    }
}
float equippedWeight(RE::Actor* actor) {
    if (!actor) return 0.0f;
    if (actor->IsPlayerRef()) return equippedWeight(static_cast<RE::PlayerCharacter*>(actor));
    listen();
    const auto id=actor->GetFormID();
    bool fresh;
    {
        std::scoped_lock lock(marksMutex);
        fresh=marked.erase(id)>0;
    }
    const auto now=Clock::now();
    auto [entry,added]=actors.try_emplace(id);
    if (added) { std::scoped_lock lock(marksMutex); weighed.insert(id); }
    if (added || fresh || now>=entry->second.refreshAfter) entry->second={measure(actor),now+std::chrono::seconds(10)};
    return entry->second.weight;
}
void forgetActors() {
    actors.clear();
    std::scoped_lock lock(marksMutex);
    marked.clear();
    weighed.clear();
}
void keepOnly(const std::unordered_set<std::uint32_t>& standing) {
    std::erase_if(actors,[&](const auto& item){ return !standing.contains(item.first); });
    std::scoped_lock lock(marksMutex);
    std::erase_if(marked,[&](RE::FormID id){ return !standing.contains(id); });
    std::erase_if(weighed,[&](RE::FormID id){ return !standing.contains(id); });
}
float equippedWeight(RE::PlayerCharacter* player) {
    if (!player) return 0.0f;
    listen();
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
