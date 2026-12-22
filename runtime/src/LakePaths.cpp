// Walking paths over frozen water. The engine never edits a loaded navmesh in
// place: for every obstacle and door it builds a new NavMesh, copies the old one
// into it, changes the copy and swaps it in under the old form ID (1.6.1170
// ObstacleTaskData 30612 and its swap 30613; 1.5.97 29795 / 29796). This file
// makes the same calls, in the same order, under the same lock, with the bed
// of a frozen lake raised to the ice top. The rules are in LakePathsModel.h.
#include "LakePaths.h"
#include "LakePathsModel.h"
#include "LakeBuild.h"
#include <SKSE/SKSE.h>
#ifndef FROZEN_LAKES_VR_ONLY
#include <RE/C/CombatBehaviorController.h>
#include <RE/C/CombatBehaviorAdvance.h>
#include <RE/C/CombatBehaviorThread.h>
#include <RE/C/CombatBehaviorTreeNode.h>
#include <RE/C/CombatController.h>
#include <RE/C/CombatInventory.h>
#endif
#include <spdlog/spdlog.h>
#include <Windows.h>
#include <algorithm>
#include <atomic>
#include <bit>
#include <chrono>
#include <cstring>
#include <mutex>
#include <set>
#include <tuple>
#include <unordered_map>
#include <unordered_set>

namespace lake_paths {
namespace {
#ifndef FROZEN_LAKES_VR_ONLY
    // The engine's calls (Address Library IDs, SE 1.5.97 / AE). VR has no rows
    // for them, so the VR build makes no paths.
    RE::NavMesh* construct(void* memory) {
        using func_t=RE::NavMesh*(void*);
        static REL::Relocation<func_t> func{RELOCATION_ID(29369,30217)};
        return func(memory);
    }
    // The engine passes navmeshes as smart pointers: one pointer, the count in
    // the BSNavmesh part. A pointer-sized holder stands in for them here.
    struct Holder { RE::NavMesh* mesh{}; };
    // A count of ours on a navmesh; the last count frees it as the engine's
    // own smart pointer does.
    using Count=RE::BSTSmartPointer<RE::BSNavmesh>;
    // The destination is still private. Retain the argument across the
    // call and balance it if the engine left the reference with the caller.
    // This matters on 1.6.1170, where the count still includes the argument
    // after 30245 returns. A leaked count would pin every retired copy.
    void copyInto(RE::NavMesh* from,RE::NavMesh* to) {
        using func_t=void(RE::NavMesh*,Holder*);
        static REL::Relocation<func_t> func{RELOCATION_ID(29394,30245)};
        auto* destination=static_cast<RE::BSNavmesh*>(to);
        const auto held=destination->IncRef();
        Holder byValue{to};
        func(from,&byValue);
        destination->IncRef();
        const auto after=destination->DecRef();
        if(byValue.mesh==to && after==held) destination->DecRef();
    }
    // Replaces one navmesh of the cell by another (both by reference): under
    // the cell's own lock it adds `in` to the cell's array and then removes
    // `out` (1.6.1170: 19314, then 30348). False = the cell has no array or
    // refused, and nothing changed.
    bool replaceInCell(RE::TESObjectCELL* cell,RE::NavMesh* out,RE::NavMesh* in) {
        using func_t=bool(RE::TESObjectCELL*,const Holder*,const Holder*);
        static REL::Relocation<func_t> func{RELOCATION_ID(18517,18975)};
        const Holder a{out},b{in};
        return func(cell,&a,&b);
    }
    // A newly constructed mesh can already own a temporary form entry.
    // Remove only that private entry with the engine's own ID setter.
    bool clearTemporaryID(RE::NavMesh* copy) {
        const auto temporary=copy->GetFormID();
        if(!temporary) return true;
        if(RE::TESForm::LookupByID(temporary)!=copy) return false;
        using func_t=void(RE::TESForm*,RE::FormID);
        static REL::Relocation<func_t> set{RELOCATION_ID(29491,30339)};
        set(copy,0);
        return !copy->GetFormID() && RE::TESForm::LookupByID(temporary)!=copy;
    }
    // The obstacle lock serializes writers, but an already issued path
    // request holds a counted snapshot of the old mesh. It can use that
    // object's ID to find its BSNavmeshInfo after the swap. Clearing the ID
    // under it leaves a null info on a close-point search.
    // Detached snapshots are never registered as additional game forms.
    RE::BSNavmeshInfo* infoOf(RE::FormID id);
    RE::BSReadWriteLock* obstacleLock();
    // Game-owned references must not be released from CRT destructors
    // after the game allocator has shut down.
    auto& retired=*new std::vector<Count>;
    bool detached(RE::NavMesh* mesh) {
        const auto id=mesh->GetFormID();
        if(!id) return true;
        const auto* info=infoOf(id);
        return (!info || info->navMesh!=mesh) && RE::TESForm::LookupByID(id)!=mesh;
    }
    void reapSnapshots() {
        if(retired.empty()) return;
        std::vector<Count> releaseAfterUnlock;
        static unsigned scans=0;
        unsigned smallest=~0u,biggest=0,single=0;
        bool trace=(scans++%65)==0;
        {
            RE::BSReadLockGuard guard{*obstacleLock()};
            std::erase_if(retired,[&](Count& hold){
                auto* mesh=static_cast<RE::NavMesh*>(hold.get());
                hold->IncRef();
                const auto refs=hold->DecRef();
                smallest=std::min(smallest,refs);biggest=std::max(biggest,refs);single+=refs==1;
                if(!mayForgetIdentity(refs) || !detached(mesh)) return false;
                if(mesh->unk110==infoOf(mesh->GetFormID())) mesh->unk110=nullptr;
                mesh->formID=0;
                releaseAfterUnlock.push_back(std::move(hold));
                return true;
            });
        }
        if(trace) spdlog::info("Paths: snapshot count {} refs {}..{} sole {} cleared {}",retired.size(),smallest,biggest,single,releaseAfterUnlock.size());
    }
    // The global form index, if it contains this navmesh, and the info
    // record are non-owning. Keep the same key throughout the handover.
    bool publishMesh(RE::FormID id, RE::BSNavmeshInfo* info, RE::NavMesh* old, RE::NavMesh* next) {
        auto [forms,lock]=RE::TESForm::GetAllForms();
        RE::BSWriteLockGuard guard{lock.get()};
        bool indexed=false;
        if(forms) {
            const auto it=forms->find(id);
            if(it!=forms->end() && it->second==old) {
                it->second=next;
                indexed=true;
            }
        }
        info->navMesh=next;
        return indexed;
    }
    // The obstacle manager's lock, held by the engine around its own swaps.
    RE::BSReadWriteLock* obstacleLock() {
        static REL::Relocation<RE::BSReadWriteLock*> lock{RELOCATION_ID(515948,402045)};
        return lock.get();
    }
    // Whether the obstacle manager has a batch of navmesh copies out on its
    // task threads. Its update (SE 29618 / AE 30450, under the lock above)
    // sets +0x240 to 1 when it hands a batch out and back to 0 once it has
    // swapped the finished copies in (SE 29634 / AE 30467 -> 29796 / 30613).
    // Those copies were made from the navmesh that was live when the batch
    // went out, and the swap does not look again: a swap of ours in between
    // would be overwritten by a copy of the old navmesh. Read under the lock.
    bool obstacleBatchOut() {
        static REL::Relocation<std::uintptr_t*> manager{RELOCATION_ID(514282,400442)};
        const auto at=*manager.get();
        return at && *reinterpret_cast<const std::uint32_t*>(at+0x240)!=0;
    }
    bool batchOutNow() {
        RE::BSReadLockGuard obstacles{*obstacleLock()};
        return obstacleBatchOut();
    }
    // The lock of every cell's navmesh array: the engine's add (13752 / 19314)
    // and its removal by index (29499 / 30350) take it to write, the removal by
    // value (29497 / 30348) searches under it to read. The array's pointer in
    // the cell is read under the cell's own spin lock, as the replace does
    // (18975 +0x2B, +0x30).
    RE::BSReadWriteLock* arrayLock() {
        static REL::Relocation<RE::BSReadWriteLock*> lock{RELOCATION_ID(515945,402042)};
        return lock.get();
    }
    // The two halves of the cell's replace, for taking back a replace that
    // left the cell with something other than the copy alone. Called under
    // the cell's own lock, as the replace calls them (18975 +0x2B..+0xAD).
    // Both take the navmesh by value and give that count back before they
    // return (19314 +0x93..+0xB2, 30348 +0x9A..+0xB1), so it is counted up
    // first, as the replace does (18975 +0x78, +0x9D).
    void arrayAdd(RE::NavMeshArray* array,RE::NavMesh* mesh) {
        using func_t=std::int32_t(RE::NavMeshArray*,Holder*,bool);
        static REL::Relocation<func_t> func{RELOCATION_ID(13752,19314)};
        static_cast<RE::BSNavmesh*>(mesh)->IncRef();
        Holder byValue{mesh};
        func(array,&byValue,true);
    }
    void arrayRemove(RE::NavMeshArray* array,RE::NavMesh* mesh) {
        using func_t=void(RE::NavMeshArray*,Holder*);
        static REL::Relocation<func_t> func{RELOCATION_ID(29497,30348)};
        static_cast<RE::BSNavmesh*>(mesh)->IncRef();
        Holder byValue{mesh};
        func(array,&byValue);
    }

    // What a raised navmesh was before the first raise: its own triangles and
    // corners, kept apart from whatever the engine cuts into it meanwhile. Only
    // navmeshes that carry a raise, or a cut made while they did, are kept;
    // every other loaded navmesh is its own original.
    struct Raised {
        RE::FormID cell{};
        Base base;
        LinkWatch links;
    };
    std::unordered_map<RE::FormID,Raised> raised;

    // Combat runs on its own jobs. Publish only handles and movement samples
    // here. Never inspect a live ice reference or hold a world lock from
    // the behavior tree, and never retain a pointer into that tree.
    struct Pursuit {
        using Node=RE::CombatBehaviorTreeNode;
        using Thread=RE::CombatBehaviorThread;
        using Update=void(Node*,Thread*);
        static inline REL::Relocation<Update*> previousCircle,previousAdvance;
        struct Sample {
            std::uint32_t actor{},target{};
            float distance{};
            bool pathing{};
            PursuitProgress progress;
        };
        static inline std::mutex gate;
        static inline std::vector<Sample> ready;
        static inline std::uint64_t sampled{};
        static void clear() {
            std::scoped_lock hold{gate};
            ready.clear();
            sampled=0;
        }
        static void observe(RE::PlayerCharacter* pc,RE::TESWorldSpace* world,const Ice& ice) {
            auto* actors=RE::ProcessLists::GetSingleton();
            if(!actors || raised.empty() || !ice.hasSheets || !pc->IsInCombat() ||
               pc->IsDead() || pc->IsSwimming() || pc->IsInMidair()) return clear();
            const auto end=pc->GetPosition();
            const auto top=ice.surface(end.x,end.y);
            if(!top || std::abs(*top-end.z)>16.f) return clear();
            const auto target=pc->GetHandle().native_handle();
            std::vector<RE::ActorHandle> candidates;
            actors->ForEachHighActor([&](RE::Actor* a) {
                if(a && a!=pc && a->GetActorRuntimeData().currentCombatTarget.native_handle()==target)
                    candidates.push_back(a->GetHandle());
                return RE::BSContainer::ForEachResult::kContinue;
            });
            std::vector<Sample> next;
            for(const auto& handle:candidates) {
                auto a=handle.get();
                if(!a || a->GetWorldspace()!=world || a->IsDisabled() || a->IsDeleted() ||
                   !a->IsHumanoid() || !a->IsInCombat() || a->IsDead() || a->IsSwimming() ||
                   a->IsFlying() || a->IsInMidair() || a->IsInKillMove() || a->IsOnMount() ||
                   a->IsInRagdollState() || a->IsPlayerTeammate()) continue;
                const auto* item=a->GetEquippedObject(false);
                const auto* weapon=item ? item->As<RE::TESObjectWEAP>() : nullptr;
                if(!weapon || weapon->IsBow() || weapon->IsCrossbow() || weapon->IsStaff()) continue;
                const auto pos=a->GetPosition();
                const float gap=std::hypot(end.x-pos.x,end.y-pos.y);
                const Corner from{pos.x,pos.y,pos.z}, to{end.x,end.y,end.z};
                if(!pursuitSpan(from,to,gap,ice.surface)) continue;
                // Catch a sliver of an opening between surface samples too.
                if(ice.hasOpenings && ice.outlines && std::ranges::any_of(ice.outlines(std::min(pos.x,end.x),std::min(pos.y,end.y),
                    std::max(pos.x,end.x),std::max(pos.y,end.y)),[&](const auto& hole){
                        return overlaps(from,to,to,hole);
                    })) continue;
                next.push_back({handle.native_handle(),target,gap,a->IsPathing(),{}});
            }
            const auto now=GetTickCount64();
            std::scoped_lock hold{gate};
            if(now-sampled<=450) for(auto& n:next) for(const auto& s:ready)
                if(n.actor==s.actor && n.target==s.target) n.progress=s.progress;
            for(auto& n:next) n.progress.observe(now,{end.x,end.y,end.z},n.distance);
            ready.swap(next);
            sampled=now;
        }
        static bool stalled(const RE::CombatController& cc,Thread& thread,bool advance) {
            const auto now=GetTickCount64();
            std::unique_lock hold{gate,std::try_to_lock};
            if(!hold || ready.empty() || now-sampled>360) return false;
            const auto pair=std::ranges::find_if(ready,[&](const Sample& s){
                return s.actor==cc.attackerHandle.native_handle() && s.target==cc.targetHandle.native_handle();
            });
            if(pair==ready.end()) return false;
            const auto* state=cc.state;
            if(!state || !state->isDetected || state->targetLost || state->isFleeing ||
               !state->unreachableLocations.empty() || !cc.inventory ||
               !(cc.inventory->maximumRange>0 && cc.inventory->maximumRange<350.f) ||
               cc.inactive || cc.ignoringCombat || cc.stoppedCombat) {
                pair->progress={};
                return false;
            }
            if(!advance) return pair->progress.reconsiderCircle(now,pair->distance,thread.threadID);

            // Only this node's own Update owns its Advance frame. Leave
            // running, pending first searches and unrelated paths alone.
            using Advance=RE::CombatBehaviorAdvance;
            const auto& stack=thread.stack;
            if(!stack.buffer || stack.size>stack.bufferSize ||
               stack.size<sizeof(Advance) || thread.stackPos>stack.size-sizeof(Advance)) return false;
            const auto* path=thread.GetCurrentStackObject<Advance>().path.get();
            if(!path || path->actorhandle.native_handle()!=pair->actor) return false;
            if(path->state==RE::CombatPath::STATE::kMoving) pair->progress.moving();
            if(pair->pathing || path->state!=RE::CombatPath::STATE::kWaitingRepath) return false;
            return pair->progress.waiting(now,path->PathRetryTimer.aiTimer);
        }
        template<bool advance>
        static void update(Node* node,Thread* thread) {
            const auto* tree=thread ? thread->controller : nullptr;
            const auto* cc=tree ? tree->combatController : nullptr;
            if(cc && thread->currentNode==node && thread->failState.get()==Thread::FailState::kOk &&
               stalled(*cc,*thread,advance)) {
                // Returning a failed search to the selector lets it consider
                // another approach. Do not restart a path or move the actor.
                static std::atomic<unsigned> reports{};
                if(reports.fetch_add(1)<8)
                    spdlog::info("Paths: {} over ice, actor handle {:08X}",advance ? "repeated path search" : "reconsider distant circle",cc->attackerHandle.native_handle());
                if constexpr(advance) thread->SetFailed(true);
                thread->Ascend();
                return;
            }
            if constexpr(advance) previousAdvance(node,thread);
            else previousCircle(node,thread);
        }
        static void install() {
            REL::Relocation<std::uintptr_t> table{RE::VTABLE_CombatBehaviorTreeNodeObject_CombatBehaviorCircleDistant_[0]};
            REL::Relocation<std::uintptr_t> approach{RE::VTABLE_CombatBehaviorTreeNodeObject_CombatBehaviorAdvance_[0]};
            previousCircle=table.write_vfunc(0x04,update<false>);
            previousAdvance=approach.write_vfunc(0x04,update<true>);
        }
    };
    // A navmesh object as it was seen: its address and a digest of its
    // triangles' flags and its corners' heights. A later copy that reuses a
    // freed one's address differs in what a swap changes (a cut, a raise), so
    // it is not taken for it. Nothing here holds a count: a navmesh kept
    // alive past its cell would be freed later under a form ID a new one
    // loaded from the file already carries.
    struct Seen {
        const RE::NavMesh* mesh{};
        std::uint64_t digest{};
        bool operator==(const Seen&) const=default;
    };
    Seen seenAs(const RE::NavMesh* mesh) {
        std::uint64_t h=1469598103934665603ull;
        const auto mix=[&](std::uint64_t v){ h=(h^v)*1099511628211ull; };
        mix(mesh->triangles.size());
        mix(mesh->vertices.size());
        mix(mesh->extraEdgeInfo.size());
        // What a plan and a link read. Every triangle's flags, corners and
        // neighbours and every corner's height: all a raise, a flood, a
        // put-back or a cut changes. Where corners lie and the traversal
        // flags from every fourth, and every portal's far side; that keeps
        // the 2 s watch over every loaded navmesh well under the update's
        // budget.
        constexpr std::uint32_t every=4;
        for(std::uint32_t i=0;i<mesh->triangles.size();++i) {
            const auto& t=mesh->triangles[i];
            mix(t.triangleFlags.underlying());
            for(const auto c:t.vertices) mix(c);
            for(const auto n:t.triangles) mix(n);
            if(i%every==0) mix(t.traversalFlags.underlying());
        }
        for(std::uint32_t i=0;i<mesh->vertices.size();++i) {
            const auto& v=mesh->vertices[i].location;
            mix(std::bit_cast<std::uint32_t>(v.z));
            if(i%every) continue;
            mix(std::bit_cast<std::uint32_t>(v.x));
            mix(std::bit_cast<std::uint32_t>(v.y));
        }
        for(const auto& e:mesh->extraEdgeInfo) {
            mix(static_cast<std::uint64_t>(e.type.underlying()));
            mix(e.portal.otherMeshID);
            mix(e.portal.triangle);
            mix(static_cast<std::uint8_t>(e.portal.edgeIndex));
        }
        return {mesh,h};
    }
    // The navmesh object each was last brought in line as, with the ice it was
    // planned for (0 for a put-back) and whether it was in the ring: a sync
    // skips one where all three are the same, so a cell crossing or a retry
    // plans only what changed.
    struct Planned { Seen mesh; std::uint64_t generation{}; bool inside{}; };
    std::unordered_map<RE::FormID,Planned> planned;
    std::uint64_t planning{};
    // One round brings every loaded navmesh in line once; a round cut short by
    // the time budget goes on in the next update from where it stopped (the
    // navmeshes already visited this round are passed over), and its retries
    // are counted when the round ends.
    struct Round { bool open{},fresh{},again{},restoreFailed{},batch{}; std::unordered_set<RE::FormID> visited; };
    Round round;
    // The round each navmesh was last visited in: a new round starts with
    // the navmeshes the last ones did not reach, so none is left behind when
    // the ice keeps changing.
    std::unordered_map<RE::FormID,std::uint64_t> visitedIn;
    std::uint64_t rounds{};
    // Each navmesh and reason logged once, until the next load, new game or
    // loading screen (the cells are loaded again after one).
    std::set<std::pair<RE::FormID,const char*>> warned;
    // Navmeshes the game refuses to raise here (the replace's master and
    // temporary-data test), skipped while that same object is loaded: a cell
    // that loads again, or a load, gets another try.
    std::unordered_map<RE::FormID,Seen> refused;
    // Navmeshes whose cell lost them in a swap the array could not take back;
    // left as they are until the cells load again.
    std::unordered_set<RE::FormID> stuck;
    // Navmeshes whose cell once kept both them and a copy that still carried a
    // raise: the copy took the form ID and is planned again; a second time, the
    // navmesh is stuck.
    std::unordered_set<RE::FormID> handedOver;
    // An original the cell let go of while the info map still names it: held
    // here, as the info map's pointer is not counted, until the info map
    // names another navmesh.
    auto& stranded=*new std::vector<Count>;
    RE::FormID lastWorld{};
    int lastX{},lastY{},lastReach{-2};
    std::uint64_t lastGeneration{~0ull};
    bool retry{};
    // A swap the engine is itself in the middle of is tried again on the next
    // updates; past this many in a row a raise waits for the ice or the cell
    // to change, so a navmesh that cannot be swapped never costs every update,
    // while a put-back (a raise that must come off) is tried every backoff.
    constexpr unsigned maxRetries=20;
    constexpr auto backoff=std::chrono::seconds(5);
    unsigned retries{};
    std::chrono::steady_clock::time_point retryAt{};
    // Ice streams in a few sheets per update; the navmesh is brought in line
    // once the sheets have settled, not once per sheet.
    constexpr auto settle=std::chrono::seconds(1);
    // ...but never later than this after the first change not yet brought in
    // line, so a hole opened during streaming or a fight is put back without
    // waiting for calm.
    constexpr auto longest=std::chrono::seconds(3);
    // With nothing raised there is no stale route to close. Avoid publishing
    // partial shores repeatedly during a cold load. Once any route exists
    // the short limit on hole updates applies again.
    constexpr auto initialStream=std::chrono::seconds(15);
    std::chrono::steady_clock::time_point localUntil{};
    // How long one update may spend planning once its first navmesh is done;
    // what is left goes on in the next update. One navmesh is always planned
    // whole, so the largest of a lake sets the most one update can cost.
    constexpr auto budget=std::chrono::milliseconds(2);
    std::uint64_t seenGeneration{~0ull};
    std::chrono::steady_clock::time_point generationMoved{},firstPending{};
    // Closed from a load or a new game until the next playable world.
    bool closed{};
    // The object each loaded navmesh was at the last listing: one the engine
    // swapped since (an obstacle, a door) may no longer meet its neighbours'
    // links, and while anything is raised the listing is looked at this often.
    std::unordered_map<RE::FormID,Seen> seenObject;
    constexpr auto watchEvery=std::chrono::seconds(2);
    std::chrono::steady_clock::time_point watchAt{};

    // The loaded navmeshes, held for one sync: where the far side of a link
    // is read. A swap puts the copy in its original's place.
    std::unordered_map<RE::FormID,Count> loaded;
    // The border edges of each loaded navmesh, gathered when first asked for in
    // a sync and again for one that was swapped.
    struct Border { std::array<Corner,2> edge; bool linked{}; RE::FormID to{}; };
    struct MeshBorders {
        RE::FormID id{};
        BorderBounds bounds;
        std::vector<Border> edges;
    };
    std::vector<MeshBorders> borders;
    // Navmeshes linked to one whose heights just changed: each is looked at
    // again, as a link closed for a step may open now, or the other way round.
    std::unordered_set<RE::FormID> relink;

    // Every state of this file, for whichever thread calls in. The engine's
    // locks are only ever taken inside it, never the other way round.
    std::mutex state;
    RE::BSNavmeshInfo* infoOf(RE::FormID id) {
        auto* tes=RE::TES::GetSingleton();
        auto* map=tes ? tes->GetRuntimeData2().unk2A8 : nullptr;
        return map ? map->GetNavmeshInfo(id) : nullptr;
    }
    bool inCell(RE::TESObjectCELL* cell,const RE::NavMesh* mesh) {
        if(!cell) return false;
        RE::BSSpinLockGuard cellGuard{cell->GetRuntimeData().spinLock};
        auto* array=cell->GetRuntimeData().navMeshes;
        if(!array) return false;
        RE::BSReadLockGuard guard{*arrayLock()};
        return std::ranges::any_of(array->navMeshes,[&](const auto& entry){ return entry.get()==mesh; });
    }
    void warnOnce(RE::FormID id,const char* what) {
        if(warned.insert({id,what}).second) spdlog::warn("Paths: navmesh {:08X} left as it is: {}",id,what);
    }
    void errorOnce(RE::FormID id,const char* what) {
        if(warned.insert({id,what}).second) spdlog::error("Paths: navmesh {:08X}: {}",id,what);
    }
    struct Original {
        std::vector<Triangle> triangles;
        std::vector<Corner> corners;
        bool water{};
        bool whole{true};   // no cut of the engine's in it
    };
    // The navmesh as its plugin made it: the object as it is now, with what a
    // raise of ours changed taken back out. The record is read whether or not
    // the object still carries the raise (the engine may have swapped in its own
    // copy for an obstacle, or loaded the navmesh again from its file).
    bool original(const RE::NavMesh* mesh,const Raised* r,Original& o) {
        o.corners.reserve(mesh->vertices.size());
        for(const auto& v:mesh->vertices) o.corners.push_back({v.location.x,v.location.y,v.location.z});
        o.triangles.reserve(mesh->triangles.size());
        for(const auto& t:mesh->triangles)
            o.triangles.push_back({{t.vertices[0],t.vertices[1],t.vertices[2]},t.triangleFlags.underlying()});
        if(r) o.whole=restore(o.triangles,o.corners,r->base);
        for(const auto& t:o.triangles) {
            if(std::ranges::any_of(t.corners,[&](auto c){ return c>=o.corners.size(); })) return false;
            if(!(t.flags & deletedFlag) && (t.flags & waterFlag)) o.water=true;
        }
        return true;
    }
    bool matches(const RE::NavMesh* mesh,const Original& o,const Plan& p) {
        for(std::size_t i=0;i<o.triangles.size();++i) {
            const bool nowWater=(mesh->triangles[static_cast<std::uint32_t>(i)].triangleFlags.underlying() & waterFlag)!=0;
            const bool wantWater=(o.triangles[i].flags & waterFlag) ? !p.walks(i) : p.flooded[i]!=0;
            if(nowWater!=wantWater) return false;
        }
        for(std::size_t i=0;i<o.corners.size();++i)
            if(mesh->vertices[static_cast<std::uint32_t>(i)].location.z!=p.height[i]) return false;
        return true;
    }
    // The record is let go only once the navmesh is its own original again:
    // nothing raised, nothing flooded, and no cut left that was made in a raised
    // one, as undoing it can bring raised triangles back.
    void remember(RE::FormID id,RE::FormID cell,const Original& o,const Plan& p,LinkWatch links) {
        const bool changed=p.count || std::ranges::any_of(p.flooded,[](auto f){ return f!=0; }) || !moved(o.corners,p).empty();
        const auto known=raised.find(id);
        if(known!=raised.end()) {
            if(!changed && o.whole) raised.erase(known);
            else {
                known->second.cell=cell;
                known->second.links=std::move(links);
            }
        } else if(changed) raised.emplace(id,Raised{cell,Base{o.triangles,o.corners},std::move(links)});
    }
    // Calls `each` with the triangle, the edge, whether the game has a link
    // there and the navmesh that link leads to, for every edge no other
    // triangle of the navmesh shares.
    void forEachBorder(const RE::NavMesh* mesh,const auto& each) {
        for(std::uint32_t i=0;i<mesh->triangles.size();++i) {
            const auto& t=mesh->triangles[i];
            for(std::uint8_t e=0;e<3;++e) {
                constexpr std::uint16_t none=0xFFFF;
                const bool linked=(t.triangleFlags.underlying() & (1u<<e)) && t.triangles[e]<mesh->extraEdgeInfo.size() &&
                    mesh->extraEdgeInfo[t.triangles[e]].type.get()==RE::EDGE_EXTRA_INFO_TYPE::kPortal;
                if(!linked && t.triangles[e]!=none) continue;
                const auto a=t.vertices[e], b=t.vertices[(e+1)%3];
                if(a>=mesh->vertices.size() || b>=mesh->vertices.size()) continue;
                const auto& u=mesh->vertices[a].location;
                const auto& v=mesh->vertices[b].location;
                const RE::FormID to=linked ? mesh->extraEdgeInfo[t.triangles[e]].portal.otherMeshID : 0;
                each(static_cast<std::uint16_t>(i),e,linked,to,std::array<Corner,2>{Corner{u.x,u.y,u.z},Corner{v.x,v.y,v.z}});
            }
        }
    }
    void addBorders(RE::FormID id,const RE::NavMesh* mesh) {
        auto& group=borders.emplace_back();
        group.id=id;
        forEachBorder(mesh,[&](auto,auto,bool linked,RE::FormID to,const std::array<Corner,2>& edge){
            group.bounds.add(edge);
            group.edges.push_back({edge,linked,to});
        });
    }
    // The border of a navmesh with the edges of others beside it, as they stand
    // now; `neighbours` gets the navmeshes they are of. A neighbour is any
    // navmesh with an edge beside one of these, whichever way its own link
    // leads: where three meet, the game names one far navmesh per link, so a
    // navmesh may link here while this one's link there leads to the third.
    std::vector<Link> linksOf(RE::FormID id,const RE::NavMesh* mesh,std::unordered_set<RE::FormID>* neighbours=nullptr,LinkWatch* watch=nullptr) {
        if(borders.empty()) for(const auto& [other,held]:loaded) addBorders(other,static_cast<const RE::NavMesh*>(held.get()));
        std::vector<Link> out;
        forEachBorder(mesh,[&](std::uint16_t triangle,std::uint8_t e,bool linked,RE::FormID to,const std::array<Corner,2>& edge) {
            Link link{triangle,e,linked,{}};
            if(watch) watch->track(linked,to,edge);
            const auto [lowX,highX]=std::minmax(edge[0].x,edge[1].x);
            const auto [lowY,highY]=std::minmax(edge[0].y,edge[1].y);
            for(const auto& group:borders) {
                if(group.id==id || (linked && !neighbours && group.id!=to) ||
                   !group.bounds.nearEdge(lowX,lowY,highX,highY)) continue;
                for(const auto& behind:group.edges) {
                    const auto& [c,d]=behind.edge;
                    if(std::max(c.x,d.x)<lowX-besideReach || std::min(c.x,d.x)>highX+besideReach ||
                       std::max(c.y,d.y)<lowY-besideReach || std::min(c.y,d.y)>highY+besideReach) continue;
                    if(!stepBetween(edge[0],edge[1],c,d)) continue;
                    if(neighbours && (!linked || group.id==to || !behind.linked || behind.to==id))
                        neighbours->insert(group.id);
                    // Neighbour discovery also needs inbound links. A height
                    // check only needs the border of the actual destination.
                    if(linked && group.id!=to) continue;
                    if(watch && !linked) watch->targets.insert(group.id);
                    if(!neighbours) link.others.push_back(behind.edge);
                }
            }
            if(!neighbours && (linked || !link.others.empty())) out.push_back(std::move(link));
        });
        return out;
    }
    // restoreFailed: a navmesh carrying a raise of ours could not be changed
    // now (a put-back, or a raise taken back over a new hole). batch: a swap
    // waited for the engine's obstacle batch.
    struct Tally { unsigned raisedMeshes{},restoredMeshes{},triangles{}; bool restoreFailed{},batch{}; };

    // Makes the navmesh of `cell` match the ice (`surface` null = put back).
    // Returns false when it could not be done now and is to be tried again.
    // `mesh` is held by the caller from the moment it was read off the cell,
    // `id` was read with it under the obstacle lock: an engine swap since then
    // has given the ID to another navmesh, and that one is looked at next.
    bool reconcile(RE::TESObjectCELL* cell,RE::NavMesh* mesh,RE::FormID id,const Ice* ice,Tally& tally) {
        {
            RE::BSReadLockGuard obstacles{*obstacleLock()};
            if(mesh->GetFormID()!=id) { planned.erase(id); return false; }
        }
        const Surface* surface=ice ? &ice->surface : nullptr;
        // A copy of the engine's that has not yet taken its form ID is never
        // taken for a navmesh to raise.
        if(!id) return true;
        const auto known=raised.find(id);
        const Raised* record=known==raised.end() ? nullptr : &known->second;
        if(stuck.contains(id)) {
            if(record) errorOnce(id,"lost from its cell in a swap while it carried a raise; it stays so until the cells load again");
            return true;
        }
        const Seen as=seenAs(mesh);
        if(const auto no=refused.find(id); surface && !record && no!=refused.end() && no->second==as) return true;
        const std::uint64_t generation=surface ? planning : std::uint64_t{};
        const bool inside=surface!=nullptr;
        if(const auto last=planned.find(id); last!=planned.end() && last->second.mesh==as &&
           last->second.generation==generation && last->second.inside==inside) return true;
        // Whatever stops the change below, a navmesh that carries a raise of
        // ours is tried again until it is in line with the ice.
        const auto again=[&]{ planned.erase(id); if(record) tally.restoreFailed=true; return false; };
        const auto done=[&](const RE::NavMesh* live){
            const auto current=seenAs(live);
            planned.insert_or_assign(id,Planned{current,generation,inside});
            // Our own swaps already relink their neighbours below.
            if(auto last=seenObject.find(id); last!=seenObject.end()) last->second=current;
            return true;
        };
        Original o;
        if(!original(mesh,record,o)) { warnOnce(id,"a triangle of it names a corner it does not have"); return record ? again() : done(mesh); }
        // A raised navmesh whose Water triangles are all cut away for now is
        // still brought in line: undoing the cut brings them back.
        if(!o.water && !record) return done(mesh);
        const auto none=[](float,float){ return std::optional<float>{}; };
        // Both opening callbacks only read live rim pieces. With none
        // present the intact-sheet overload keeps all support checks but
        // avoids one hash lookup per interior and edge sample.
        Plan p;
        if(!surface || !*surface) p=plan(o.triangles,o.corners,none);
        else if(!ice->hasOpenings) p=plan(o.triangles,o.corners,*surface);
        else p=plan(o.triangles,o.corners,*surface,ice->opening,ice->outlines ? ice->outlines : noOutlines);
        LinkWatch watch;
        if(p.valid && surface && p.count) {
            const auto links=linksOf(id,mesh,nullptr,&watch);
            closeLinks(o.triangles,o.corners,p,links);
        }
        if(!p.valid) { warnOnce(id,"its corners are not finite"); return done(mesh); }
        if(matches(mesh,o,p)) { remember(id,cell->GetFormID(),o,p,std::move(watch)); return done(mesh); }
        auto* info=infoOf(id);
        if(!info || info->navMesh!=static_cast<RE::BSNavmesh*>(mesh) || !inCell(cell,mesh)) {
            warnOnce(id,"the path index and the cell disagree on the live mesh");
            return again();
        }
        void* memory=RE::malloc(sizeof(RE::NavMesh));
        if(!memory) return again();
        std::memset(memory,0,sizeof(RE::NavMesh));
        RE::NavMesh* copy=construct(memory);
        if(!copy) { RE::free(memory); return again(); }
        Count made{copy};
        copyInto(mesh,copy);
        // A close-point search can reach the new mesh from the cell array
        // as soon as it is inserted, before it has acquired the old FormID.
        // Preserve the counted cell and the original's confirmed info link.
        if (!info->pathingCell || !mesh->parentCell || info->navMeshID!=id || !clearTemporaryID(copy)) {
            warnOnce(id,"the copy already has a form ID or its source has no pathing cell");
            return again();
        }
        if(!copy->parentCell) copy->parentCell=mesh->parentCell;
        if(mesh->unk110==info && !copy->unk110) copy->unk110=info;
        if(copy->parentCell.get()!=mesh->parentCell.get() ||
            (mesh->unk110==info && copy->unk110!=info)) {
            warnOnce(id,"the copy references another cell or path record");
            return again();
        }
        if(copy->triangles.size()!=o.triangles.size() || copy->vertices.size()!=o.corners.size()) {
            warnOnce(id,"the engine's copy came out a different size");
            return record ? again() : done(mesh);
        }
        float highest=-std::numeric_limits<float>::infinity();
        for(std::size_t i=0;i<o.triangles.size();++i) {
            auto& t=copy->triangles[static_cast<std::uint32_t>(i)];
            const auto flags=flagsFor(t.triangleFlags.underlying(),(o.triangles[i].flags & waterFlag)!=0,p.walks(i),p.flooded[i]!=0);
            t.triangleFlags=static_cast<RE::BSNavmeshTriangle::TriangleFlag>(flags);
        }
        bool heights=false;
        for(std::size_t i=0;i<o.corners.size();++i) heights|=mesh->vertices[static_cast<std::uint32_t>(i)].location.z!=p.height[i];
        // Every corner gets its planned height: a moved one its new height,
        // every other one the height its original has.
        for(std::size_t i=0;i<o.corners.size();++i) copy->vertices[static_cast<std::uint32_t>(i)].location.z=p.height[i];
        for(const auto& [i,z]:moved(o.corners,p)) highest=std::max(highest,z);
        // The lookup grid's bounds were made from the bed. A place on the
        // raised sheet must still fall inside them.
        auto& grid=copy->meshGrid;
        if(std::isfinite(highest) && grid.gridBoundsMax.z<highest) grid.gridBoundsMax.z=highest;
        auto* lock=obstacleLock();
        lock->LockForWrite();
        // The engine's own swaps run under this lock: the navmesh read above
        // must still be the live one when the copy goes in, and no batch of
        // the engine's may be out (its copies would undo this swap).
        const bool batch=obstacleBatchOut();
        const bool current=!batch && infoOf(id)==info && info->navMesh==static_cast<RE::BSNavmesh*>(mesh)
            && mesh->GetFormID()==id && info->pathingCell && mesh->parentCell.get()==copy->parentCell.get()
            && inCell(cell,mesh);
        // The form ID and the info map follow only a copy the cell really
        // holds: the info map's pointer is not counted, so a copy left
        // outside the cell would be freed under it.
        // A cell reader may acquire the new copy as soon as it enters
        // the array. Give it its full identity before that point.
        if(current) {
            copy->SetFile(mesh->GetFile(-1));
            copy->formID=id;
        }
        const bool replaced=current && replaceInCell(cell,mesh,copy);
        bool meshIn=replaced && inCell(cell,mesh);
        bool copyIn=replaced && inCell(cell,copy);
        const bool placed=copyIn && !meshIn;
        bool handOver=placed;
        if(replaced && !placed) {
            // The replace adds the copy, then removes the original (18975
            // +0x8B, +0xAD). Whichever half did not land is taken back, so the
            // cell holds the original alone, as before.
            RE::BSSpinLockGuard guard{cell->GetRuntimeData().spinLock};
            auto* array=cell->GetRuntimeData().navMeshes;
            if(array && copyIn) arrayRemove(array,copy);
            if(array && !meshIn) arrayAdd(array,mesh);
            meshIn=inCell(cell,mesh);
            copyIn=inCell(cell,copy);
            // Both are left in the cell and the copy cannot be taken out. A
            // navmesh carrying a raise then gives the form ID and the info map
            // to the copy, which is made for the ice as it is now, so no path
            // is found over a hole the raise did not know.
            handOver=meshIn && copyIn && record;
            // A cell that could not take its original back has lost it, while
            // the info map still names it: it is held here so it is not freed
            // under the info map.
            if(!meshIn) stranded.push_back(Count{mesh});
        }
        bool indexed=false;
        if(handOver) indexed=publishMesh(id,info,mesh,copy);
        lock->UnlockForWrite();
        if(handOver) {
            retired.emplace_back(mesh);
            if(!indexed) warnOnce(id,"the outgoing mesh was absent from the global form index");
        } else if(current) {
            // A rolled-back copy could also have been observed briefly.
            if(replaced) retired.emplace_back(copy);
            else copy->formID=0;
        }
        if(batch) tally.batch=true;
        if(!current) return again();
        if(!replaced) {
            // The replace refuses a navmesh whose file is not a master in a cell
            // without temporary data (18975 +0x42..+0x69). A first raise is not
            // tried again while this object stays loaded; a navmesh carrying a raise
            // of ours keeps being tried, as it must never stay over open water.
            if(surface && !record) {
                refused.insert_or_assign(id,as);
                warnOnce(id,"the game does not swap it here (its file is not a master and its cell holds no temporary data)");
                return true;
            }
            errorOnce(id,"the game refused to swap it back; it is tried again");
            return again();
        }
        if(!placed) {
            if(meshIn && !copyIn) {
                errorOnce(id,"its cell did not take the copy alone; the swap was taken back and is tried again");
                return again();
            }
            if(!meshIn) {
                stuck.insert(id);
                errorOnce(id,"its cell lost it in a swap and could not take it back; it is left until the cells load again");
                return true;
            }
            if(!handOver) {
                // Another try would only add another copy to the cell.
                stuck.insert(id);
                errorOnce(id,"its cell kept both it and the copy, and the copy could not be taken out; it is left until the cells load again");
                return true;
            }
            // A put-back is done with the hand-over. A copy that still carries a
            // raise must follow the ice as it changes, so it is planned again
            // like any other; only a second time the cell keeps both is it left,
            // as each try leaves one more navmesh in the cell.
            if(!p.count || !handedOver.insert(id).second) {
                remember(id,cell->GetFormID(),o,p,std::move(watch));
                stuck.insert(id);
                errorOnce(id,p.count ? "its cell kept both the raised navmesh and the copy a second time; the copy carries its form ID and the ice as it was then, and both stay until the cells load again"
                                     : "its cell kept both the raised navmesh and the put-back copy; the copy now carries its form ID, and both stay until the cells load again");
                return true;
            }
            errorOnce(id,"its cell kept both the raised navmesh and the copy; the copy now carries its form ID and the ice as it is now");
        }
        remember(id,cell->GetFormID(),o,p,std::move(watch));
        if(surface || !loaded.empty()) loaded.insert_or_assign(id,made);
        if(heights && !loaded.empty()) {
            if(!borders.empty()) {
                std::erase_if(borders,[&](const MeshBorders& group){ return group.id==id; });
                addBorders(id,copy);
            }
            std::unordered_set<RE::FormID> neighbours;
            linksOf(id,copy,&neighbours);
            for(const auto other:neighbours) { planned.erase(other); relink.insert(other); }
        }
        if(p.count) { ++tally.raisedMeshes; tally.triangles+=static_cast<unsigned>(p.count); }
        else ++tally.restoredMeshes;
        return done(copy);
    }
    // The navmesh with form `id` in its cell, wherever that cell is now, held.
    // Read under the obstacle lock (an engine swap gives the copy its form ID
    // only after the replace, 30613 +0xDB..+0x157, all under that lock) and
    // the navmesh array lock.
    std::pair<RE::TESObjectCELL*,Count> find(RE::FormID id,RE::FormID cellID) {
        auto* cell=RE::TESForm::LookupByID<RE::TESObjectCELL>(cellID);
        if(!cell) return {};
        RE::BSReadLockGuard obstacles{*obstacleLock()};
        RE::BSSpinLockGuard cellGuard{cell->GetRuntimeData().spinLock};
        auto* array=cell->GetRuntimeData().navMeshes;
        if(!array) return {};
        RE::BSReadLockGuard guard{*arrayLock()};
        for(const auto& entry:array->navMeshes)
            if(auto* mesh=entry.get(); mesh && mesh->GetFormID()==id) {
                const auto* owner=infoOf(id);
                if(owner && owner->navMesh==mesh) return {cell,Count{mesh}};
            }
        return {};
    }
    // Lets go of a held original once the info map names another navmesh.
    void release() {
        if(stranded.empty()) return;
        RE::BSReadLockGuard obstacles{*obstacleLock()};
        std::erase_if(stranded,[](const Count& held) {
            if(!detached(static_cast<RE::NavMesh*>(held.get()))) return false;
            retired.push_back(held);
            return true;
        });
    }
    // Puts back every raised navmesh that can be reached. A record whose
    // navmesh is in no loaded cell is dropped: the cell let go of its copy,
    // and the navmesh is read again from its file when the cell loads.
    // Returns how many could not be put back now.
    unsigned putBack(Tally& tally) {
        std::vector<std::pair<RE::FormID,RE::FormID>> all;
        for(const auto& [id,r]:raised) all.emplace_back(id,r.cell);
        unsigned left=0;
        for(const auto& [id,cellID]:all) {
            const auto [cell,mesh]=find(id,cellID);
            if(!cell || !mesh) { raised.erase(id); planned.erase(id); continue; }
            if(!reconcile(cell,static_cast<RE::NavMesh*>(mesh.get()),id,nullptr,tally)) ++left;
        }
        relink.clear();
        release();
        return left;
    }
    int reachNow() {
        static RE::Setting* const setting=[] {
            auto* ini=RE::INISettingCollection::GetSingleton();
            return ini ? ini->GetSetting("uGridsToLoad:General") : nullptr;
        }();
        return ring(setting ? setting->GetUnsignedInteger() : 5u);
    }
    struct Loading final : RE::BSTEventSink<RE::MenuOpenCloseEvent> {
        RE::BSEventNotifyControl ProcessEvent(const RE::MenuOpenCloseEvent* e,RE::BSTEventSource<RE::MenuOpenCloseEvent>*) override {
            if(e && e->opening && e->menuName==RE::LoadingMenu::MENU_NAME) restoreAll("a loading screen");
            return RE::BSEventNotifyControl::kContinue;
        }
    } loading;
#endif
}

void sync([[maybe_unused]] RE::TESWorldSpace* world,[[maybe_unused]] const Ice& ice,[[maybe_unused]] std::uint64_t iceGeneration) {
#ifndef FROZEN_LAKES_VR_ONLY
    if(!world) return;
    const std::scoped_lock guard{state};
    if(closed) return;
    reapSnapshots();
    auto* pc=RE::PlayerCharacter::GetSingleton();
    auto* here=pc ? pc->GetParentCell() : nullptr;
    const auto* at=here && !here->IsInteriorCell() ? here->GetCoordinates() : nullptr;
    if(!at) return;
    const int reach=reachNow();
    const auto started=std::chrono::steady_clock::now();
    Pursuit::observe(pc,world,ice);
    if(iceGeneration!=seenGeneration) {
        // The first change since the ice was last brought in line starts the
        // longest wait.
        if(seenGeneration==lastGeneration) firstPending=started;
        seenGeneration=iceGeneration;
        generationMoved=started;
    }
    const bool moved=world->GetFormID()!=lastWorld || at->cellX!=lastX || at->cellY!=lastY || reach!=lastReach;
    const bool cold=raised.empty() && lastReach==-2;
    const bool quiet=started-generationMoved>=settle;
    const bool finishLocal=localUntil!=decltype(localUntil){} && (quiet || started>=localUntil);
    const bool early=cold && ice.hasSheets && !quiet && started-firstPending<initialStream &&
        ((ice.nearbyReady && ice.nearbyReady()) ||
            (started-firstPending>=longest && ice.surface(pc->GetPosition().x,pc->GetPosition().y)));
    const bool iceSettled=finishLocal || (iceGeneration!=lastGeneration &&
        (quiet || early || started-firstPending>=(cold ? initialStream : longest)));
    if(deferFirstRaise(!raised.empty(),moved,iceGeneration!=lastGeneration,iceSettled)) return;
    const bool due=retry && started>=retryAt;
    const bool watch=(ice.hasSheets || !raised.empty()) && started>=watchAt;
    if(!due && !moved && !iceSettled && !watch) return;
    // While the engine's obstacle batch is out no swap can go in; the work
    // waits, uncounted, for the next update.
    if(batchOutNow()) return;
    // Give the player a crossing while distant sheets stream. Avoid swapping
    // every half-built mesh in the grid. Finish even if the last local plan
    // happened to see the final ice generation before the stream went quiet.
    if(early) localUntil=firstPending+initialStream;
    if(finishLocal) localUntil={};
    watchAt=started+watchEvery;
    // A swap adds to and removes from the cell's array, so the navmeshes are
    // listed first, each held from the moment it is read, and reconciled from
    // the list.
    // The form IDs are read here too: a swap of the engine's can take one away
    // from its navmesh at any time after the lock is let go.
    struct Entry { RE::TESObjectCELL* cell; Count mesh; RE::FormID id; bool inside; };
    const auto listAll=[&] {
        std::vector<Entry> list;
        // Each array is read under the obstacle lock (a form ID is given only
        // after the replace, under it), the cell's spin lock (its pointer) and
        // the navmesh array lock (its entries).
        RE::BSReadLockGuard obstacles{*obstacleLock()};
        RE::TES::GetSingleton()->ForEachCell([&](RE::TESObjectCELL* cell) {
            if(!cell || !cell->IsAttached() || cell->IsInteriorCell() || cell->GetRuntimeData().worldSpace!=world) return;
            const auto* c=cell->GetCoordinates();
            if(!c) return;
            const bool inside=inRing(at->cellX,at->cellY,c->cellX,c->cellY,reach);
            RE::BSSpinLockGuard cellGuard{cell->GetRuntimeData().spinLock};
            auto* array=cell->GetRuntimeData().navMeshes;
            if(!array) return;
            RE::BSReadLockGuard arrays{*arrayLock()};
            for(const auto& entry:array->navMeshes)
                if(auto* mesh=entry.get()) {
                    const auto form=mesh->GetFormID();
                    if(stuck.contains(form)) {
                        const auto* owner=infoOf(form);
                        if(!owner || owner->navMesh!=mesh) continue;
                    }
                    list.push_back({cell,Count{mesh},form,inside});
                }
        });
        return list;
    };
    // Both the old and new sides of a changed border matter. Only raised
    // meshes use links in their plans. Check their saved targets first and
    // gather new edges only for borders without an explicit target.
    const auto noteChanges=[&](const std::vector<Entry>& list) {
        loaded.clear();
        borders.clear();
        for(const auto& e:list) if(e.id) loaded.insert_or_assign(e.id,e.mesh);
        const auto changed=changedMeshes(seenObject,loaded,[](const Count& held){
            return seenAs(static_cast<const RE::NavMesh*>(held.get()));
        });
        if(changed.empty()) return false;
        for(const auto id:changed) {
            planned.erase(id);
            round.visited.erase(id);
        }
        // In a planning round the regular loop already handles new meshes.
        // On a watch tick there may be no raised neighbour to request that round.
        bool any=ice.hasSheets && !due && !moved && !iceSettled &&
            std::ranges::any_of(list,[&](const Entry& e) {
                return arrivedOverIce(e.inside,changed.contains(e.id),e.mesh->triangles,
                    [](const auto& t){ return t.triangleFlags.underlying(); });
            });
        std::vector<std::array<Corner,2>> edges;
        bool gathered=false;
        for(const auto& [id,r]:raised) {
            if(!changed.contains(id) && !r.links.affected(changed)) {
                if(r.links.unlinked.empty()) continue;
                if(!gathered) {
                    for(const auto other:changed)
                        if(const auto found=loaded.find(other); found!=loaded.end())
                            forEachBorder(static_cast<const RE::NavMesh*>(found->second.get()),
                                [&](auto,auto,auto,auto,const auto& edge){ edges.push_back(edge); });
                    gathered=true;
                }
                if(!std::ranges::any_of(edges,[&](const auto& edge){ return r.links.meets(edge); })) continue;
            }
            planned.erase(id);
            round.visited.erase(id);
            any=true;
        }
        return any;
    };
    // Retry only for incoming water or changes affecting a raised mesh.
    // The tries already counted and their
    // backoff stand: swaps elsewhere in the loaded grid come every few seconds
    // in a town, and must not make a navmesh that cannot be swapped cost every
    // update again.
    if(!due && !moved && !iceSettled) {
        const bool changed=noteChanges(listAll());
        loaded.clear();
        borders.clear();
        if(changed) { retry=true; retryAt=std::max(retryAt,started); }
        return;
    }
    if(iceSettled) lastGeneration=iceGeneration;
    planning=lastGeneration;
    // A new place or new ice starts a new round; otherwise an unfinished one
    // goes on where it stopped.
    if(moved || iceSettled || !round.open) {
        round=Round{true,moved || iceSettled};
        ++rounds;
    }
    Tally tally;
    bool unfinished=false;
    // At least one navmesh not yet visited this round is brought in line in
    // every update, however long the listing took, so the round always ends.
    unsigned handled=0;
    const auto step=[&](RE::TESObjectCELL* cell,RE::NavMesh* mesh,RE::FormID id,const Ice* on) {
        if(unfinished || round.visited.contains(id)) return;
        if(handled && std::chrono::steady_clock::now()-started>=budget) { unfinished=true; return; }
        ++handled;
        round.visited.insert(id);
        visitedIn.insert_or_assign(id,rounds);
        round.again|=!reconcile(cell,mesh,id,on,tally);
    };
    std::unordered_set<RE::FormID> seen;
    auto list=listAll();
    noteChanges(list);
    // Restore existing paths before opening new ones. For equal ages, start
    // at the player instead of depending on the engine's cell listing order.
    const auto order=[&](const Entry& e) {
        const auto last=visitedIn.find(e.id);
        return std::tuple{!raised.contains(e.id),last==visitedIn.end() ? 0ull : last->second,e.cell!=here};
    };
    std::ranges::stable_sort(list,[&](const Entry& a,const Entry& b){ return order(a)<order(b); });
    for(const auto& e:list) {
        seen.insert(e.id);
        if(localUntil!=decltype(localUntil){} && e.cell!=here && !raised.contains(e.id)) continue;
        step(e.cell,static_cast<RE::NavMesh*>(e.mesh.get()),e.id,e.inside ? &ice : nullptr);
    }
    // A raised navmesh whose cell is no longer loaded here is put back too.
    std::vector<std::pair<RE::FormID,RE::FormID>> away;
    for(const auto& [id,r]:raised) if(!seen.contains(id)) away.emplace_back(id,r.cell);
    for(const auto& [id,cellID]:away) {
        if(unfinished) break;
        const auto [cell,mesh]=find(id,cellID);
        if(!cell || !mesh) { raised.erase(id); planned.erase(id); continue; }
        step(cell,static_cast<RE::NavMesh*>(mesh.get()),id,nullptr);
    }
    loaded.clear();
    borders.clear();
    // The neighbours of what changed height are visited once more this round.
    for(const auto id:relink) if(seen.contains(id) && round.visited.erase(id)) unfinished=true;
    relink.clear();
    release();
    lastWorld=world->GetFormID(); lastX=at->cellX; lastY=at->cellY; lastReach=reach;
    round.restoreFailed|=tally.restoreFailed;
    round.batch|=tally.batch;
    if(unfinished) {
        retry=true;
        retryAt=started;
    } else {
        // The round is over: what could not be done counts as one try, a
        // navmesh nobody listed any more is forgotten.
        const bool again=round.again;
        if(!round.batch) retries=again ? (round.fresh ? 1u : retries+1) : 0u;
        if(again && retries==maxRetries && !round.batch)
            spdlog::warn("Paths: a navmesh could not be swapped after {} tries; {}",maxRetries,
                round.restoreFailed ? "a raised one is tried again every few seconds" : "waiting for the ice or the cell to change");
        retry=again && (round.batch || retries<maxRetries || round.restoreFailed);
        retryAt=round.batch || retries<maxRetries ? started : started+backoff;
        const auto gone=[&](const auto& item){ return !seen.contains(item.first) && !raised.contains(item.first); };
        std::erase_if(planned,gone);
        std::erase_if(visitedIn,gone);
        std::erase_if(refused,gone);
        round.open=false;
    }
    if(tally.raisedMeshes || tally.restoredMeshes) {
        const auto us=std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-started).count();
        spdlog::info("Paths: {} navmeshes raised ({} triangles), {} put back, {} left raised, in {} us{}",
            tally.raisedMeshes,tally.triangles,tally.restoredMeshes,raised.size(),us,unfinished ? " (more next update)" : "");
    }
#endif
}

void restoreAll([[maybe_unused]] const char* why,[[maybe_unused]] bool close) {
#ifndef FROZEN_LAKES_VR_ONLY
    const std::scoped_lock guard{state};
    reapSnapshots();
    if(close) closed=true;
    Pursuit::clear();
    seenObject.clear();
    warned.clear();
    refused.clear();
    stuck.clear();
    handedOver.clear();
    planned.clear();
    visitedIn.clear();
    round=Round{};
    // The next sync raises again wherever the player is, even in the same
    // cell with the same ice.
    lastReach=-2;
    localUntil={};
    seenGeneration=lastGeneration=~0ull;
    if(raised.empty()) { release(); return; }
    const auto started=std::chrono::steady_clock::now();
    // With the engine's obstacle batch out no swap can go in: the put-back is
    // left to the next update (sync, or putBackPending away from the lakes).
    if(batchOutNow()) {
        retry=true;
        retries=0;
        retryAt=started;
        spdlog::info("Paths: put back for {} waits for the engine's obstacle batch",why);
        return;
    }
    Tally tally;
    const unsigned left=putBack(tally);
    spdlog::info("Paths: {} outgoing snapshots still held at {}",retired.size(),why);
    retry=left>0;
    retries=0;
    retryAt=started;
    const auto us=std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-started).count();
    spdlog::info("Paths: {} navmeshes put back for {}, {} to try again, in {} us",tally.restoredMeshes,why,left,us);
#endif
}

void reopen() {
#ifndef FROZEN_LAKES_VR_ONLY
    const std::scoped_lock guard{state};
    closed=false;
#endif
}

void putBackPending() {
#ifndef FROZEN_LAKES_VR_ONLY
    const std::scoped_lock guard{state};
    reapSnapshots();
    if(raised.empty() || !retry) return;
    const auto started=std::chrono::steady_clock::now();
    if(started<retryAt || batchOutNow()) return;
    Tally tally;
    const unsigned left=putBack(tally);
    if(!tally.batch) retries=left ? retries+1 : 0u;
    retry=left>0;
    retryAt=tally.batch || retries<maxRetries ? started : started+backoff;
    if(tally.restoredMeshes) spdlog::info("Paths: {} navmeshes put back away from the lakes, {} to try again",tally.restoredMeshes,left);
#endif
}

void install() {
#ifndef FROZEN_LAKES_VR_ONLY
    Pursuit::install();
    if(auto* ui=RE::UI::GetSingleton()) ui->AddEventSink<RE::MenuOpenCloseEvent>(&loading);
#endif
}
}
