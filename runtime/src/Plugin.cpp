// Native lake streaming and owned-surface interaction, adapted from Ice NG.
#include <RE/Skyrim.h>
#include <SKSE/SKSE.h>
#include <spdlog/sinks/basic_file_sink.h>
#include <spdlog/spdlog.h>
#include <Windows.h>
#include "LakeWater.h"
#include "LakeMills.h"
#include "LakeShore.h"
#include "LakeStreaming.h"
#include "LakeDraws.h"
#include "LakeBuild.h"
#include "AmmoImpact.h"
#include "MeleeSweep.h"
#include "MeleeMesh.h"
#include "LakeEdges.h"
#include "LakeHoles.h"
#include "DistantIce.h"
#include "StandaloneLakeLighting.h"
#include "LakeAppearance.h"
#include "LakeSeason.h"
#include "SeasonalProviders.h"
#include "LakeGear.h"
#include "LakePressure.h"
#include "LakeShock.h"
#include "LakeRuntime.h"
#ifdef FROZEN_LAKES_ICE_SHADER
#include "FrozenWater/Ice.h"
#endif
#include "LakePaths.h"
#include <atomic>
#include <chrono>
#include <deque>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <sstream>
#include <unordered_set>
#include <utility>

namespace
{
    using namespace Lake;
    using Clock=std::chrono::steady_clock;
    using RE::BSContainer::ForEachResult;
    constexpr std::uint32_t saveID=0x534b4c46, record=0x4543494c;  // FLKS
    constexpr std::uint32_t seasonalRecord=0x53414553; // SEAS
    struct Basin {
        RE::FormID world{};
        lake_season::Climate climate{};
        lake_season::Bounds bounds;
        std::vector<lake_season::Cell> tiles;
        lake_season::Thermal thermal;
        std::optional<lake_season::Mask> visible;
        bool applied{};
    };
    struct SavedSeason {
        double shore,center,hour;
        std::uint32_t basin;
        std::uint16_t visibleShore,visibleCenter; // 257 = no exterior visit
    };
    static_assert(sizeof(SavedSeason)==32);
    std::unordered_map<std::uint32_t,Basin> basins;
    double sampledHour=-1;
    bool seasonalEnabled=true, legacyExterior=false,frontTemplatesReady=false;
    struct World {
        Heights heights;
        Heights frozen;
        std::unordered_map<Tile,std::uint32_t,TileHash> basinAt;
        lake_season::BankCorners banks;
        std::unordered_set<Tile,TileHash> dryBanks;
        std::unordered_set<Tile,TileHash> lakeCells;
        DamageMap damage;
        Origins waterRefs;
        RefrozenMap refrozen;
    };
    // Temporary references may share a form ID. Use the engine's
    // generation-bearing handle for a single placement, never for saves.
    using RefKey=RE::ObjectRefHandle::native_handle_type;
    struct Active {
        RE::ObjectRefHandle handle;
        RefKey id;
        bool cracked;
        float surface;
        const lake_holes::Rim* rim{};
        const lake_edges::Edge* edge{};
        lake_draws::Leaves leaves;
        lake_streaming::QuietPeriod missing;
        // The walking paths last asked this sheet without its collision.
        bool withoutCollision{};
    };
    struct Underfoot {
        RefKey support;
        std::uint8_t bin;
        lake_pressure::Result event;
        float weight;
        // Who stood there: the player or any other actor on the ice.
        RE::ActorHandle actor;
    };
    struct Pending {
        Active ref;
        Clock::time_point started;
        std::optional<Underfoot> underfoot;
        std::uint32_t requestedFrame;
    };
    struct Retiring {
        RE::NiPointer<RE::TESObjectREFR> owner;
        RE::FormID cell;
        lake_streaming::Retirement state;
        // The cell owns attachment. Hold the outgoing root, not its parent,
        // while Skyrim drains detach work and deferred hit effects.
        RE::NiPointer<RE::NiAVObject> root;
        bool replacement{};
    };
    lake_streaming::Budget cleanup;
    std::unordered_map<const RE::TESObjectREFR*,Retiring> retiring;
    struct StreamStats {
        unsigned queued{}, mounted{}, disabled{}, deleted{}, cancelled{}, failed{}, resized{}, recovered{};
        Clock::time_point nextReport{};
    };
    StreamStats streamStats;
    std::unordered_map<RE::FormID,World> worlds;
    std::mutex damageMutex;
    std::unordered_map<Patch,Active,PatchHash> live;
    std::unordered_map<Patch,Pending,PatchHash> pending;
    std::unordered_map<Patch,Clock::time_point,PatchHash> retry;
    std::unordered_set<Patch,PatchHash> desired;
    std::unordered_map<RefKey,Patch> byRef;
    std::unordered_set<RE::FormID> inspected;
    struct Hit { RefKey id{}; RE::NiPoint3 point{}; Patch patch{}; Tile tile{}; };
    std::array<FlameFootprint<Hit>,4> flameHeat;
    lake_ammo::Shots<RE::ObjectRefHandle> arrowHits;
    struct RecentImpact { Clock::time_point at; float strength; };
    std::unordered_map<Tile,RecentImpact,TileHash> recent;
    RE::TESObjectSTAT* tileBase{};
    RE::TESObjectSTAT* crackedBase{};
    RE::FormID currentWorld{};
    std::vector<Patch> wanted, visualHandoff;
    std::size_t nextPatch{};
    std::deque<Patch> waitingForCell;
    Splits splitPatches,frontSplits;
    BorrowedSplits crowdSplits;
    // New sheets started in one update. The streaming loop and the breaks under
    // the crowd share it.
    struct StreamBudget {
        unsigned created{},attempted{};
        bool room() const { return created<10 && attempted<60 && pending.size()<48 && retiring.size()<384; }
    };
    StreamBudget streamed;
    Tile previous{};
    bool dirty=true, rescueOnEntry=true, loggedCollision=false;
    // One walker's crossing: its pressure tracker and the height of a jump or
    // fall it is in. The player has one; every other actor standing on the ice
    // gets its own while it stays near (walkers, by form ID).
    struct Walker {
        lake_pressure::Tracker pressure;
        lake_pressure::Owed owed;
        bool airborne{};
        float highZ{};
        RE::NiPoint3 lastAirPosition{};
        Clock::time_point lastAirSample{};
        void reset() { pressure.reset(); owed.clear(); airborne=false; }
    };
    Walker you;
    std::unordered_map<RE::FormID,Walker> walkers;
    Clock::time_point refresh{};
    std::atomic_bool running=false, queued=false;
    std::atomic_uint generation{};
    PTP_TIMER timer{};
    bool priming{};
    Clock::time_point primeUntil{},nextUpdate{};
    lake_streaming::StartupBudget primeBudget;
    void primeTimer(bool enable) {
        if(priming==enable || !timer) return;
        priming=enable;
        const DWORD period=enable ? 40 : 160;
        LARGE_INTEGER due{};
        due.QuadPart=-10000LL*period;
        FILETIME delay{due.LowPart,static_cast<DWORD>(due.HighPart)};
        SetThreadpoolTimer(timer,&delay,period,enable ? 0 : 30);
    }
    const SKSE::LoadInterface* loader{};
    bool ownsSurfaces=false;
    std::uint32_t lastLocalBasin=0;
    RE::FormID lastScannedCell=0;
    std::optional<Tile> swimmerPocket;
    Clock::time_point shoreUpdate{},shoreScan{};
    lake_shore::BirdHandles<RE::ActorHandle> shoreBirds;
    std::unordered_map<RefKey,Clock::time_point> recentlyLifted;
    // Moves whenever a sheet of walkable ice appears or goes, so the walking
    // paths are brought in line only when the ice under them changed.
    std::uint64_t iceGeneration{};

    RE::FormID resolveMapID(RE::TESDataHandler* data,const std::string& key) {
        auto bar=key.find('|');
        if(bar==std::string::npos || key.size()>256) return 0;
        try {
            auto local=std::stoul(key.substr(bar+1),nullptr,16);
            return data->LookupFormID(static_cast<RE::FormID>(local),key.substr(0,bar));
        } catch(const std::exception&) { return 0; }
    }
    bool loadBasins(RE::TESDataHandler* data) {
        std::ifstream file("Data/SKSE/Plugins/FrozenLakeBasins.tsv");
        if(!file) return false;
        std::string line;
        while(std::getline(file,line)) {
            if(line.empty() || line[0]=='#') continue;
            std::istringstream row(line);
            std::string key,climate;
            Tile tile;
            std::uint32_t number{};
            int rank{};
            if(!(row>>key>>tile.x>>tile.y>>number>>climate>>rank) || !number || rank<0 || rank>255) return false;
            auto id=resolveMapID(data,key);
            if(!id) continue;  // World provider absent from this load order.
            const auto wi=worlds.find(id);
            if(wi==worlds.end() || !wi->second.heights.contains(tile)) return false;
            auto& w=wi->second;
            if(!w.basinAt.emplace(tile,number).second) return false;
            lake_season::Climate band;
            if(climate=="arctic") band=lake_season::Climate::arctic;
            else if(climate=="cold") band=lake_season::Climate::cold;
            else if(climate=="mild") band=lake_season::Climate::mild;
            else return false;
            auto& b=basins[number];
            if(b.world && (b.world!=id || b.climate!=band)) return false;
            b.world=id; b.climate=band;
            b.bounds.include(tile);
            b.tiles.push_back({tile,static_cast<std::uint8_t>(rank)});
        }
        for(auto& [id,b]:basins)
            lake_season::buildCornerRanks(b.tiles,[&](Tile t){ return lake_edges::outlet(b.world,t)!=nullptr; });
        return !basins.empty() && std::ranges::all_of(worlds,[](const auto& item){
            return item.second.basinAt.size()==item.second.heights.size();
        });
    }
    void loadMap() {
        std::ifstream file{std::filesystem::path("Data/SKSE/Plugins/FrozenLakes.tsv")};
        if (!file) { spdlog::error("Missing FrozenLakes.tsv"); return; }
        auto* data=RE::TESDataHandler::GetSingleton();
        spdlog::info("Loaded {} shaped river-edge tiles",lake_edges::load(data));
        frontTemplatesReady=lake_edges::loadFronts(data);
        if(frontTemplatesReady) spdlog::info("Loaded 28 seasonal ice front templates");
        else spdlog::warn("Incomplete FrozenLakeFronts.tsv or seasonal ice forms; using tile-based seasonal coverage");
        spdlog::info("Loaded {} lake opening profiles",lake_holes::load(data));
        tileBase=data->LookupForm<RE::TESObjectSTAT>(0x800,"FrozenLakes.esp");
        crackedBase=data->LookupForm<RE::TESObjectSTAT>(0x801,"FrozenLakes.esp");
        if (!tileBase) { spdlog::error("Missing FrozenLakes.esp ice static 0x800"); return; }
        std::string line;
        unsigned entries=0, bad=0;
        while (std::getline(file,line)) {
            if(line.empty() || line.front()=='#') continue;
            std::istringstream in(line);
            Tile t; float z;
            if (!(in>>t.x>>t.y>>z) || !std::isfinite(z) || std::abs(z)>300000 || std::abs(double(t.x))>20000 || std::abs(double(t.y))>20000) { ++bad; continue; }
            RE::FormID id=0x3c;
            std::string key;
            if(in>>key) id=resolveMapID(data,key);
            if(!id) continue;
            if(in>>key) {
                auto placed=resolveMapID(data,key);
                if(!placed) { ++bad; continue; }
                worlds[id].waterRefs[t]=placed;
            }
            if (id && worlds[id].heights.try_emplace(t,z).second) {
                lake_shore::shoreCells(t,[&](Tile cell){worlds[id].lakeCells.insert(cell);});
                ++entries;
            }
        }
        spdlog::info("Loaded {} lake tiles in {} worldspaces, skipped {} invalid rows",entries,worlds.size(),bad);
        if(!loadBasins(data)) {
            spdlog::error("Invalid or missing FrozenLakeBasins.tsv; using fixed year-round surfaces.");
            basins.clear();
            for(auto& [id,w]:worlds) { w.basinAt.clear(); w.frozen=w.heights; }
        } else {
            spdlog::info("Loaded {} seasonal lake basins",basins.size());
            // Ilinalta is the only surveyed lake with this shelf. Keep the
            // saved basin size, thermal inertia and authored outlet unchanged.
            const auto lake=basins.find(1);
            if(frontTemplatesReady && lake!=basins.end() && lake->second.world==0x3C) {
                const auto& cells=lake->second.tiles;
                auto& w=worlds.at(0x3C);
                w.banks=lake_season::bankCorners(cells,[&](Tile t) {
                    if(w.heights.contains(t) || lake->second.bounds.distance(t)>0) return true;
                    for(int y=-1;y<=1;++y) for(int x=-1;x<=1;++x)
                        if(lake_edges::outlet(0x3C,{t.x+x,t.y+y})) return true;
                    return false;
                });
                const float z=w.heights.at(cells.front().tile);
                for(const auto& [t,bank]:w.banks) w.heights.emplace(t,z);
                spdlog::info("Ilinalta: {} mapped tiles, {} bank corners to check against loaded terrain",
                             cells.size(),w.banks.size());
            }
        }
    }

    double hour() {
        const auto* c=RE::Calendar::GetSingleton();
        const double elapsed=c ? c->GetHoursPassed() : 0.0;
        return std::isfinite(elapsed) ? std::max(0.0,elapsed) : 0.0;
    }
    void sampleSeasons(RE::FormID world, Tile player,double when,bool entered) {
        if(basins.empty() || (!entered && std::floor(when)==sampledHour)) return;
        const auto input=lake_providers::sample(world!=0,when);
        const auto tuning=lake_settings::snapshot();
        seasonalEnabled=input.seasonal;
        std::uint32_t local=0;
        if(const auto w=worlds.find(world); w!=worlds.end()) {
            // Weather at a shore or lakeside building applies to the nearest
            // mapped water within 12 tiles (just under one exterior cell).
            int nearest=145;
            for(int y=-12;y<=12;++y) for(int x=-12;x<=12;++x) {
                const int d=x*x+y*y;
                if(d>144 || d>nearest) continue;
                const auto tile=w->second.basinAt.find({player.x+x,player.y+y});
                if(tile!=w->second.basinAt.end() && (d<nearest || tile->second<local)) {
                    local=tile->second;
                    nearest=d;
                }
            }
        }
        std::scoped_lock guard(damageMutex);
        for(auto& [number,b]:basins) {
            const double bias=(local==number && lastLocalBasin==number && !entered) ? input.localBias : 0.;
            lake_season::advance(b.thermal,b.climate,b.tiles.size(),input.season,when,bias,tuning.freezeRate,tuning.thawRate);
        }
        lastLocalBasin=local;
        sampledHour=std::floor(when);
    }
    bool basinHidden(const Basin& b) {
        if(!distant_ice::hidden(b.bounds)) return false;
        const auto overlaps=[&](const auto& item){return b.bounds.overlaps(item.first);};
        return std::ranges::none_of(live,overlaps) && std::ranges::none_of(pending,overlaps);
    }
    void publishSeasons(World& w,RE::TESWorldSpace* space,Tile player) {
        const auto world=space->GetFormID();
        std::scoped_lock guard(damageMutex);
        bool changed=false;
        auto& fronts=lake_edges::seasonal[world];
        for(auto& [number,b]:basins) {
            if(b.world!=world) continue;
            const auto target=seasonalEnabled ? lake_season::mask(b.thermal.front) : lake_season::Mask{0,256};
            const int distance=b.bounds.distance(player);
            const auto display=lake_season::visitMask(b.visible,target,legacyExterior,distance,[&]{return basinHidden(b);});
            if(!b.visible || *b.visible!=display) {
                b.visible=display;
                b.applied=false;
            }
            if(b.applied) continue;
            if(number==1) {
                w.dryBanks.clear();
                for(const auto& [tile,bank]:w.banks) {
                    w.frozen.erase(tile);
                    fronts.erase(tile);
                }
            }
            std::size_t partial=0;
            for(const auto& cell:b.tiles) {
                const auto tile=cell.tile;
                const unsigned mask=frontTemplatesReady ? cell.footprint(display) : (display.contains(cell.rank)?15u:0u);
                if(mask) w.frozen.insert_or_assign(tile,w.heights.at(tile));
                else w.frozen.erase(tile);
                ++iceGeneration;
                if(mask && mask!=15) {
                    fronts.insert_or_assign(tile,lake_season::frontKey(tile,mask));
                    ++partial;
                } else fronts.erase(tile);
            }
            b.applied=true;
            changed=true;
            dirty=true;
            spdlog::info("Season visit basin {} ice ranks [{}, {}), thermal {:.3f}, engine hour {:.2f}, {} contour tiles",
                number,b.visible->shore,b.visible->center,b.thermal.front.amount(),b.thermal.lastHour,partial);
        }
        // Probe only attached, same-level lake water. The shore can differ
        // from the terrain that was used to generate the distributed map.
        if(!w.banks.empty()) {
            const auto display=basins.at(1).visible;
            auto* game=RE::TES::GetSingleton();
            for(const auto& [tile,bank]:w.banks) {
                if(!display || w.frozen.contains(tile) || w.dryBanks.contains(tile) || swimmerPocket==tile ||
                   distance_to({tile,1},player)>radius) continue;
                const auto mask=bank.footprint(*display);
                if(!mask) continue;
                const RE::NiPoint3 pos{tile.x*spacing,tile.y*spacing,w.heights.at(tile)};
                auto* cell=game->GetCell(pos);
                const auto water=liveWater(game,cell,space,pos,tile,w.waterRefs);
                if(!water) continue;
                bool complete=true;
                if(!lakeTerrain(*water,1,false,[&](float dx,float dy,float& z) {
                    if(game->GetLandHeight(pos+RE::NiPoint3{dx,dy,0},z) && std::isfinite(z)) return true;
                    complete=false;
                    return false;
                })) {
                    if(complete) w.dryBanks.insert(tile);
                    continue;
                }
                // Match the basin height for shared hole masks. Both renderers
                // resolve the current water height when placing the surface.
                w.frozen.emplace(tile,pos.z);
                if(mask!=15) fronts.insert_or_assign(tile,lake_season::frontKey(tile,mask));
                changed=true;
                dirty=true;
            }
        }
        if(changed) {
            frontSplits.clear();
            lake_edges::isolateTiles(fronts,frontSplits);
        }
        legacyExterior=false;
    }
    // Only temporarily created refs matching our own base are ever removed.
    bool owned(const RE::TESObjectREFR* ref) {
        if(!ref || !ref->IsDynamicForm()) return false;
        const auto* base=ref->GetBaseObject();
        return base && (base==tileBase || base==crackedBase || lake_edges::bases.contains(base) || lake_holes::bases.contains(base));
    }
    using Owner=RE::NiPointer<RE::TESObjectREFR>;
    bool usableIce(RE::TESObjectREFR* ref) {
        return ref && !ref->GetReferenceRuntimeData().preDestroyed && !ref->IsDeleted() && owned(ref);
    }
    RefKey keyOf(RE::TESObjectREFR* ref) {
        return usableIce(ref) ? ref->GetHandle().native_handle() : 0;
    }
    bool attached(RE::TESObjectCELL* cell) {
        return cell && cell->IsAttached() && cell->GetRuntimeData().loadedData;
    }
    bool queueIdle(RE::TESObjectCELL* cell) {
        const auto* data=cell ? cell->GetRuntimeData().loadedData : nullptr;
        return data && lake_streaming::quietCell(data->refsFullyLoaded,data->criticalQueuedRefCount,
                                                 data->queuedRefCount,data->queuedDistantRefCount);
    }
    Owner placed(const Active& a) {
        auto ref=a.handle.get();
        if(!usableIce(ref.get()) || ref->IsDisabled() || !attached(ref->GetParentCell()) ||
           retiring.contains(ref.get())) return {};
        return ref;
    }

    bool supported(const Owner& ref,Patch p,lake_shore::Use use=lake_shore::Use::footing) {
        if(!ref)return false;
        return lake_shore::acceptsLiveIce(use,queueIdle(ref->GetParentCell()),[&] {
            auto* model=ref->Get3D();
            return model && model->parent && model->GetCollisionObject() &&
                   lake_streaming::fits(p.size,model->world.scale);
        });
    }

    // Disable and final deletion must not run back to back. Skyrim can
    // still have a queued job with the reference and its old ice root.
    // Keep a strong owner until the model is gone and the cell is quiet.
    bool advanceRetirement(Retiring& old) {
        using namespace lake_streaming;
        const auto frame=lake_draws::frame();
        if(old.state.phase==Phase::deleted) return old.state.releasable(frame);
        auto* ref=old.owner.get();
        if(!usableIce(ref)) return true;
        auto* cell=ref->GetParentCell();
        if(!attached(cell) || cell->GetFormID()!=old.cell) {
            inspected.erase(old.cell);
            return true;
        }
        const bool idle=queueIdle(cell);
        auto* root=idle && old.state.requestedFrame!=frame ? ref->Get3D() : nullptr;
        switch(old.state.advance(ref->IsDisabled(),root!=nullptr,idle,frame,cleanup,old.replacement)) {
        case Cleanup::disable:
            ++streamStats.disabled;
            old.root.reset(root);
            lake_draws::retain(root);
            ref->SetCollision(false);
            ref->Disable();
            break;
        case Cleanup::erase:
            ++streamStats.deleted;
            // Hit-effect cleanup can still visit the root during deletion.
            // The root and owner are released together after the draw grace.
            ref->SetDelete(true);
            break;
        case Cleanup::release: return true;
        case Cleanup::wait: break;
        }
        return false;
    }
    void retireOwner(Owner owner,bool replacement=false,std::optional<std::uint32_t> requestedFrame={}) {
        // Key the hold by the pinned owner itself so that a reused form
        // number cannot suppress another pending retirement.
        auto* key=owner.get();
        if(!usableIce(key) || retiring.contains(key)) return;
        auto* cell=owner->GetParentCell();
        if(!attached(cell)) {
            if(cell) inspected.erase(cell->GetFormID());
            return;
        }
        auto [it,inserted]=retiring.try_emplace(key,Retiring{std::move(owner),cell->GetFormID(),{requestedFrame},{},replacement});
        // A broken sheet must stop supporting the player as soon as its
        // replacement is ready. Final deletion runs on a later update.
        if(inserted && advanceRetirement(it->second)) retiring.erase(it);
    }
    void destroy(const Active& a,bool replacement=false,std::optional<std::uint32_t> requestedFrame={}) {
        auto ref=a.handle.get();
        // A cell unload can clear Get3D and invalidate the handle between
        // streaming ticks. The promoted leaves still own their properties.
        if(!a.leaves.empty()) {
            const auto now=lake_draws::frame();
            for(const auto& leaf:a.leaves) lake_draws::outgoing.hold(leaf,now);
        }
        retireOwner(std::move(ref),replacement,requestedFrame);
    }
    void cancel(const Pending& candidate) {
        destroy(candidate.ref,false,candidate.requestedFrame);
    }
    void drainRetired() {
        const auto now=Clock::now();
        if(now>=streamStats.nextReport && streamStats.queued) {
            spdlog::info("Lake stream: {} requested, {} mounted, {} pending, {} cancelled, {} failed, {} disabled, {} deleted, {} retiring, {} scale retries, {} live, {} indexed, {} waiting for cell, {} recovered",
                streamStats.queued,streamStats.mounted,pending.size(),streamStats.cancelled,streamStats.failed,
                streamStats.disabled,streamStats.deleted,retiring.size(),streamStats.resized,live.size(),byRef.size(),waitingForCell.size(),streamStats.recovered);
            streamStats.nextReport=now+std::chrono::seconds(30);
        }
        for(auto it=retiring.begin();it!=retiring.end();) {
            if(advanceRetirement(it->second)) it=retiring.erase(it);
            else ++it;
        }
    }
    void clearLive(bool retire) {
        primeTimer(false);
        primeUntil={};
        if(swimmerPocket && worlds.contains(currentWorld)) {
            auto& w=worlds.at(currentWorld);
            w.frozen[*swimmerPocket]=w.heights.at(*swimmerPocket);
        }
        swimmerPocket.reset();
        arrowHits={};
        you.reset();
        walkers.clear();
        lake_gear::reset();
        lake_gear::forgetActors();
        lake_mills::reset();
        shoreUpdate=shoreScan={};
        shoreBirds.clear();
        recentlyLifted.clear();
        distant_ice::reset();
        if(retire) {
            for(auto& [p,a]:live) destroy(a);
            for(auto& [p,a]:pending) cancel(a);
        } else {
            // Never carry a reference or an outstanding deletion into a save.
            retiring.clear();
            lake_draws::outgoing.clear();
            streamStats={};
            cleanup={};
        }
        pending.clear(); retry.clear(); waitingForCell.clear(); desired.clear();
        live.clear(); byRef.clear(); inspected.clear(); wanted.clear(); visualHandoff.clear(); recent.clear(); flameHeat={}; splitPatches.clear(); frontSplits.clear(); crowdSplits.clear();
        currentWorld=0; lastScannedCell=0; dirty=true; rescueOnEntry=true; loggedCollision=false;
    }
    void removePatch(Patch p,bool replacement=false) {
        auto a=live.find(p);
        if(a==live.end()) return;
        if(auto entry=byRef.find(a->second.id); entry!=byRef.end() && entry->second==p) byRef.erase(entry);
        destroy(a->second,replacement);
        live.erase(a);
        ++iceGeneration;
    }
    // A hole that has closed: keep when and where it froze over, from the
    // moment it closes (its damage entry may stay on while its stress fades),
    // never for one that closed two days ago or more; one broken open again
    // is let go (caller holds damageMutex). Returns the records made or let go
    // now: the pieces they reach are marked again.
    std::vector<Refrozen> noteRefrozen(RE::FormID id,World& w,double when) {
        std::vector<Refrozen> made=pruneRefrozen(w.refrozen,when);
        const auto reopened=dropReopened(w.refrozen,w.damage,when);
        made.insert(made.end(),reopened.begin(),reopened.end());
        for(const auto& [tile,d]:w.damage) {
            if(!(d.until>0) || d.until>when || !(when-d.until<refrozenHours)) continue;
            if(const auto known=w.refrozen.find(tile); known!=w.refrozen.end() && known->second.at==d.until) continue;
            const auto* rim=lake_holes::select(id,w.frozen,w.damage,tile,d.until-1e-4);
            if(!rim) continue;
            if(auto disc=refrozenDisc(rim->aperture,tile,d.until)) { w.refrozen[tile]=*disc; made.push_back(*disc); }
        }
        return made;
    }
    // A piece the young ice of a refrozen hole reaches carries it for a
    // renderer: NiFloatsExtraData "FrozenLakesNewIce" on the piece's root,
    // four floats a hole, {game hour it closed, centre x, centre y, radius},
    // up to maxNewIce holes (a renderer draws the first few still young): its
    // own tiles' first, then the ones that closed
    // last. A coarse sheet carries them too.
    void markNewIce(Patch p,const Active& a,RE::NiAVObject* root) {
        static const RE::BSFixedString name{"FrozenLakesNewIce"};
        if(!root) return;
        if(root->HasExtraData(name)) root->RemoveExtraData(name);
        if(a.rim || !worlds.contains(currentWorld)) return;
        std::vector<Refrozen> young;
        {
            std::scoped_lock guard(damageMutex);
            young=youngIce(worlds.at(currentWorld).refrozen,p,hour());
        }
        if(young.empty()) return;
        std::vector<float> floats;
        floats.reserve(young.size()*4);
        for(const auto& r:young) floats.insert(floats.end(),{float(r.at),r.x,r.y,r.radius});
        if(auto* extra=RE::NiFloatsExtraData::Create(name,floats))
            root->AddExtraData(extra);
    }
    // A record made or let go while pieces it reaches are live marks them now.
    void markLive(const std::vector<Refrozen>& made) {
        if(made.empty()) return;
        for(auto& [p,a]:live) {
            if(std::ranges::none_of(made,[&](const Refrozen& r){ return reaches(p,r); })) continue;
            if(auto ref=placed(a)) markNewIce(p,a,ref->Get3D());
        }
    }
    void promote(Patch p,const Active& a,const Owner& ref) {
        if(live.contains(p)) removePatch(p,true);
        ++streamStats.mounted;
        live[p]=a;
        auto& leaves=live.at(p).leaves;
        lake_draws::forEachLeaf(ref->Get3D(),[&](auto* shape){leaves.emplace_back(shape);});
        byRef[a.id]=p;
        ++iceGeneration;
        if(a.rim) {
            // Do not leave the collision of an old coarse sheet across the
            // opening after its replacement rim has actually loaded.
            std::vector<Patch> old;
            for(const auto& [other,ref]:live) if(other.size>1 && covers(other,p.first)) old.push_back(other);
            for(auto patch:old) removePatch(patch,true);
        }
        {
            std::optional<CrackPoint> mark;
            if(a.cracked) {
                std::scoped_lock guard(damageMutex);
                mark=crackMark(worlds.at(currentWorld).damage,p.first);
            }
            distant_ice::map_surface(ref->Get3D(),p,mark);
        }
        markNewIce(p,a,ref->Get3D());
        if (!loggedCollision) {
            loggedCollision=true;
            spdlog::info("Walkable ice active in world {:08X}, tile ({}, {}), reference {:08X}, with loaded 3D and collision",
                         currentWorld,p.first.x,p.first.y,ref->GetFormID());
        }
    }
    bool commitPressure(Patch p,const Underfoot& hit);
    void checkPending() {
        using lake_streaming::Load;
        const auto now=Clock::now();
        for(auto it=pending.begin();it!=pending.end();) {
            auto p=it->first;
            auto& candidate=it->second;
            if(candidate.underfoot && !lake_pressure::mayBreak(lake_settings::snapshot().danger)) {
                // The danger was set to 0 while the broken tile loaded.
                ++streamStats.cancelled;
                cancel(candidate);
                it=pending.erase(it);
                continue;
            }
            auto ref=placed(candidate.ref);
            const bool idle=ref && candidate.requestedFrame!=lake_draws::frame() && queueIdle(ref->GetParentCell());
            auto* model=idle ? ref->Get3D() : nullptr;
            const auto state=lake_streaming::pending(candidate.underfoot.has_value() || desired.contains(p),
                ref!=nullptr,model && model->parent,model && model->GetCollisionObject(),
                idle,now-candidate.started>std::chrono::seconds(5));
            if(state==Load::wait) { ++it; continue; }
            if(state==Load::promote && !lake_streaming::fits(p.size,model->world.scale)) {
                // Never resize a live Havok body in place. Keep the previous
                // support, then retry through the ordinary placement path.
                ++streamStats.resized;
                cancel(candidate);
                dirty=true;
            } else if(state==Load::promote && (!candidate.underfoot || commitPressure(p,*candidate.underfoot))) {
                promote(p,candidate.ref,ref);
            } else {
                if(state==Load::discard && ref && desired.contains(p)) ++streamStats.failed;
                else ++streamStats.cancelled;
                cancel(candidate);
                if(!candidate.underfoot && desired.contains(p)) retry[p]=now+std::chrono::seconds(3);
            }
            it=pending.erase(it);
        }
    }
    bool waterfowlCandidate(RE::Actor* actor) {
        using Flag=RE::RACE_DATA::Flag;
        if(actor->GetReferenceRuntimeData().preDestroyed || actor->IsDeleted() ||
           actor->IsDisabled() || actor->IsPlayerRef())return false;
        auto* race=actor->GetRace();
        auto* base=actor->GetActorBase();
        if(!race || !base || !race->data.flags.any(Flag::kWalks) ||
           race->data.flags.any(Flag::kPlayable,Flag::kImmobile,Flag::kFaceGenHead) ||
           base->IsUnique() || base->IsEssential() || base->IsProtected())return false;
        return lake_shore::waterfowl({race->GetFormEditorID(),race->GetName(),
            race->skeletonModels[0].GetModel(),race->skeletonModels[1].GetModel()},
            base->GetFormEditorID(),base->GetName());
    }
    void checkPreviousRefs(RE::TESObjectCELL* cell,bool scanShore=false) {
        if(!attached(cell) || !queueIdle(cell)) return;
        const bool first=inspected.insert(cell->GetFormID()).second;
        if(!first && !scanShore) return;
        std::vector<Owner> old;
        cell->ForEachReference([&](RE::TESObjectREFR* ref){
            if(ref && !ref->IsDeleted()) {
                const auto* base=ref->GetBaseObject();
                if(base && (base->Is(RE::FormType::MovableStatic) || base->Is(RE::FormType::Static)))
                    lake_mills::observe(ref);
                else if(ref->GetFormType()==RE::FormType::ActorCharacter && ref->GetParentCell()==cell)
                    shoreBirds.observe(ref->As<RE::Actor>(),waterfowlCandidate);
            }
            if(first && usableIce(ref) && !retiring.contains(ref)) {
                const auto key=keyOf(ref);
                if(key && !byRef.contains(key) && std::ranges::none_of(pending,[&](const auto& item) {
                    return item.second.ref.id==key;
                })) old.emplace_back(ref);
            }
            return ForEachResult::kContinue;
        });
        for(const auto& ref:old) retireOwner(ref);
    }
    enum class Placement { queued, busy, failed };
    Placement spawn(Patch p, const World& w, RE::TESWorldSpace* space, bool scar,const lake_holes::Rim* rim,
               std::optional<Underfoot> pressureHit={}) {
        auto* game=RE::TES::GetSingleton();
        RE::NiPoint3 pos{center(p.first.x,p.size),center(p.first.y,p.size),w.heights.at(p.first)};
        auto* cell=game->GetCell(pos);
        if(!attached(cell) || cell->IsInteriorCell() || cell->GetRuntimeData().worldSpace!=space) return Placement::failed;
        // Avoid adding a second set of surfaces while Skyrim is still
        // bringing in saved references for this cell.
        if(!inspected.contains(cell->GetFormID())) checkPreviousRefs(cell);
        if(!inspected.contains(cell->GetFormID()) || !queueIdle(cell)) return Placement::busy;
        auto water=liveWater(game,cell,space,pos,p.first,w.waterRefs);
        if(!water || !submergedTerrain(game,pos,*water,p.size)) {
            if(p.size>1 && splitPatches.insert(p).second) dirty=true;
            return Placement::failed;
        }
        pos.z=origin_z(*water,p.size);
        auto* base=scar?crackedBase:tileBase;
        const auto* edge=lake_edges::find(space->GetFormID(),p.first);
        if(rim) {
            base=rim->base;
        } else if(edge) {
            if(p.size!=1 || !edge->bases[scar]) return Placement::failed;
            base=edge->bases[scar];
        }
        auto handle=RE::TESDataHandler::GetSingleton()->CreateReferenceAtLocation(base,pos,{},cell,space,nullptr,nullptr,{},false,true);
        auto ref=handle.get();
        if(!ref) return Placement::failed;
        ++streamStats.queued;
        ref->SetTemporary();
        ref->SetScale(.5f*p.size);
        ref->SetCollision(true);
        Active a{handle,handle.native_handle(),scar,surface_z(*water),rim,edge};
        // Even a synchronously visible model can be in the attach queue.
        // Use the same promotion path for initial loads and replacements.
        pending.emplace(p,Pending{a,Clock::now(),pressureHit,lake_draws::frame()});
        return Placement::queued;
    }

    void impact(Hit h,float amount,const char* cause,bool heat=false,std::optional<std::uint8_t> chosenBin={}) {
        // A delayed physics callback and a cracked-model swap can both outlive an
        // FF reference. Damage belongs to the world point hit by this attack.
        if(!running || !h.id || !worlds.contains(currentWorld)) return;
        const auto t=h.tile;
        if(!covers(h.patch,t) || !worlds.at(currentWorld).frozen.contains(t)) return;
        if(auto* edge=lake_edges::find(currentWorld,t); edge && !edge->covers(t,h.point.x,h.point.y)) return;
        auto now=Clock::now();
        auto earlier=recent.find(t);
        if(earlier!=recent.end() && now-earlier->second.at<std::chrono::milliseconds(240)) {
            const auto extra=extra_force(earlier->second.strength,amount);
            if(extra<=0) return;
            earlier->second.strength=amount;
            amount=extra;
        } else recent[t]={now,amount};
        bool broke,wasCracked;
        std::uint8_t bin;
        float before,after;
        const auto when=hour();
        {
            std::scoped_lock guard(damageMutex);
            auto& damage=worlds.at(currentWorld).damage;
            if(open(damage,t,when)) return;
            const auto prior=damage.find(t);
            before=prior==damage.end() ? 0.f : residual(prior->second,when);
            wasCracked=cracked(damage,t,when);
            const auto* edge=lake_edges::find(currentWorld,t);
            bin=chosenBin ? *chosenBin : lake_holes::impactBin(edge,heat,t,h.point.x,h.point.y);
            if(!lake_holes::get(edge?edge->variant:-1,heat,bin,0)) return;
            broke=strike(damage,t,amount,when,bin,heat);
            after=broke ? 1.f : residual(damage.at(t),when);
        }
        static unsigned logged=0;
        static Clock::time_point next{};
        if(logged<24 || now>=next) {
            const auto actor=RE::PlayerCharacter::GetSingleton()->GetPosition();
            spdlog::info("Ice damage {} actor ({}, {}), point ({:.0f}, {:.0f}, {:.0f}), tile ({}, {}), patch ({}, {}) x{}, handle {:08X}, hour {:.3f}, stress {:.2f} -> {:.2f}",
                cause,axis(actor.x),axis(actor.y),h.point.x,h.point.y,h.point.z,t.x,t.y,h.patch.first.x,h.patch.first.y,
                h.patch.size,h.id,when,before,after);
            ++logged; next=now+std::chrono::seconds(3);
        }
        if(broke) {
            spdlog::info("Lake ice opened by {} at ({}, {}), contact bin {}",cause,t.x,t.y,bin);
        } else if(!wasCracked) {
            spdlog::info("Lake ice struck by {} at ({}, {}), strength {:.2f}",cause,t.x,t.y,amount);
        }
        dirty=true;
    }
    bool solidContact(const Hit& h) {
        const auto patch=live.find(h.patch);
        if(!running || !h.id || patch==live.end() || patch->second.id!=h.id ||
           projectileTile(h.patch,h.point)!=h.tile) return false;
        const auto w=worlds.find(currentWorld);
        if(w==worlds.end() || !w->second.frozen.contains(h.tile)) return false;
        const auto* bank=lake_edges::find(currentWorld,h.tile);
        return (!bank || bank->covers(h.tile,h.point.x,h.point.y)) &&
               (!patch->second.rim || !patch->second.rim->inside(h.tile,h.point.x,h.point.y));
    }
    template<lake_shore::Use use>
    std::optional<float> shoreSurface(float x,float y) {
        return lake_shore::surfaceAt(x,y,[&](Tile t,Patch p)->lake_shore::SampleResult {
            const auto it=live.find(p);
            if(it==live.end())return {};
            auto& a=it->second;
            // A smaller broken sheet takes precedence over any larger patch
            // being phased out. Never fill a hole from the outgoing patch.
            if(!solidContact({a.id,{x,y,a.surface},p,t}))return {true,{}};
            const bool bears=supported(placed(a),p,use);
            // A change of collision the paths see first is a change of the ice
            // too, so the paths are planned again once it is back.
            if constexpr(use==lake_shore::Use::path) if(bears==a.withoutCollision) { a.withoutCollision=!bears; ++iceGeneration; }
            if(!bears)return {true,{}};
            return {true,a.surface};
        });
    }
    bool canSettleWaterfowl(RE::Actor* actor) {
        return actor->Get3D() && actor->GetProcessLevel()==RE::PROCESS_TYPE::kHigh &&
               actor->GetHighProcess() && actor->GetCharController() &&
               !actor->IsEssential() && !actor->IsProtected() && !actor->IsSummoned() &&
               !actor->extraList.HasType(RE::ExtraDataType::kAliasInstanceArray) &&
               !actor->extraList.HasType(RE::ExtraDataType::kFromAlias) &&
               actor->IsAnimal() && !actor->IsHumanoid() && !actor->IsDead() &&
               !actor->IsInCombat() && !actor->IsPlayerTeammate() && !actor->IsFlying() &&
               !actor->IsInRagdollState() && !actor->IsInKillMove() && !actor->IsOnMount();
    }
    void updateShore(RE::TESWorldSpace* world,Clock::time_point now) {
        if(now<shoreUpdate)return;
        shoreUpdate=now+std::chrono::milliseconds(500);
        lake_mills::update(world,shoreSurface<lake_shore::Use::wheel>);
        std::erase_if(recentlyLifted,[&](const auto& item){return now>=item.second;});
        const auto& cells=worlds.at(currentWorld).lakeCells;
        shoreBirds.visit([&](RE::Actor* bird) {
            if(!waterfowlCandidate(bird))return false;
            auto* cell=bird->GetParentCell();
            if(!attached(cell) || cell->IsInteriorCell() || cell->GetRuntimeData().worldSpace!=world)return false;
            const auto* coords=cell->GetCoordinates();
            return coords && cells.contains({coords->cellX,coords->cellY});
        },[&](RE::Actor* bird,RefKey key) {
            // Keep birds that are still loading or moving along the shore.
            // Leave AI and controller state alone until solid ice is present.
            auto* cell=bird->GetParentCell();
            if(live.empty() || recentlyLifted.contains(key) || !cell || !queueIdle(cell))return;
            auto pos=bird->GetPosition();
            const auto ice=lake_shore::birdFooting(pos.x,pos.y,shoreSurface<lake_shore::Use::footing>);
            if(!ice || !canSettleWaterfowl(bird))return;
            if(auto z=lake_shore::footing(bird->IsSwimming(),true,pos.z,ice)) {
                recentlyLifted[key]=now+std::chrono::seconds(10);
                pos.z=*z;
                bird->SetPosition(pos,true);
                spdlog::info("Waterfowl {:08X} moved from swim depth to ice at ({:.1f}, {:.1f}, {:.1f})",bird->GetFormID(),pos.x,pos.y,pos.z);
            }
        });
    }
    void meleeHit(Hit h,bool power,const char* source=nullptr,bool melts=false) {
        if(!solidContact(h)) return;
        const auto* bank=lake_edges::find(currentWorld,h.tile);
        const auto bin=lake_holes::impactBin(bank,melts,h.tile,h.point.x,h.point.y);
        const auto* rim=lake_holes::get(bank?bank->variant:-1,melts,bin,0);
        if(!rim || (bank && rim->base==bank->bases[0])) return;
        const auto when=hour();
        std::scoped_lock guard(damageMutex);
        auto& damage=worlds.at(currentWorld).damage;
        const bool alreadyCracked=cracked(damage,h.tile,when);
        const auto roll=!power && alreadyCracked ? lake_gear::random01() : 0.f;
        const auto result=weaponStrike(damage,h.tile,power,when,bin,{h.point.x,h.point.y},roll,melts);
        if(result==WeaponResult::ignored) return;
        dirty=true;
        const char* cause=source ? source : (power?"power strike":"normal strike");
        if(result==WeaponResult::opened)
            spdlog::info("Lake ice opened by {} at ({:.0f}, {:.0f})",cause,h.point.x,h.point.y);
        else if(!alreadyCracked)
            spdlog::info("Lake ice cracked by {} at ({:.0f}, {:.0f}), tile ({}, {})",
                         cause,h.point.x,h.point.y,h.tile.x,h.tile.y);
    }
    Hit supportingIce(RE::Actor* pc,const RE::NiPoint3& feet) {
        const Tile tile{axis(feet.x),axis(feet.y)};
        if(!worlds.at(currentWorld).frozen.contains(tile)) return {};
        auto* ctl=pc->GetCharController();
        if(!ctl) return {};
        auto contact=[&](RE::TESObjectREFR* ref) -> Hit {
            const auto it=byRef.find(keyOf(ref));
            if(it==byRef.end()) return {};
            const Hit hit{it->first,feet,it->second,tile};
            return solidContact(hit) && std::abs(feet.z-live.at(hit.patch).surface)<=24.f ? hit : Hit{};
        };
        // Havok can retain the previous sheet's support body across a seam.
        // Check the actual sole when the cached reference no longer covers it.
        if(ctl->supportCount>0 && ctl->supportBody) {
            if(auto hit=contact(ctl->supportBody->GetUserData()); hit.id) return hit;
        }
        auto* world=RE::TES::GetSingleton();
        if(!world) return {};
        const float scale=RE::bhkWorld::GetWorldScale();
        RE::bhkPickData pick{};
        pick.rayInput.from=(feet+RE::NiPoint3{0,0,12})*scale;
        pick.rayInput.to=(feet-RE::NiPoint3{0,0,32})*scale;
        RE::CFilter actor{};
        ctl->GetCollisionFilterInfo(actor);
        pick.rayInput.filterInfo.SetCollisionLayer(RE::COL_LAYER::kLOS);
        pick.rayInput.filterInfo.SetSystemGroup(actor.GetSystemGroup());
        world->Pick(pick);
        if(pick.pickFailed || !pick.rayOutput.HasHit() || !pick.rayOutput.rootCollidable) return {};
        return contact(RE::TESHavokUtilities::FindCollidableRef(*pick.rayOutput.rootCollidable));
    }
    // How wide an opening the actor's body needs to drop through. The
    // player keeps her own numbers: her capsule, or 24 units. Every other
    // actor is measured by its character controller's shapes (most are
    // lists, a horse's 105 by 232 units, a mammoth's a MOPP tree). A long
    // body stands on legs at both ends and bridges any hole shorter than
    // itself (a horse and a sabre cat that broke the ice stood over the
    // hole), so the hole must reach its far corner; an upright one drops
    // through by its narrow side (a giant, 100 by 149, fell into holes far
    // shorter).
    float soleClearance(RE::Actor* pc) {
        const auto worldScale=RE::bhkWorld::GetWorldScale();
        float radius=24.f * pc->GetScale();
        auto* controller=pc->GetCharController();
        if(!controller) return radius+3.f;
        const bool player=pc->IsPlayerRef();
        RE::hkTransform identity{};
        identity.rotation.col0=RE::hkVector4(1.f,0.f,0.f,0.f);
        identity.rotation.col1=RE::hkVector4(0.f,1.f,0.f,0.f);
        identity.rotation.col2=RE::hkVector4(0.f,0.f,1.f,0.f);
        // One box round all the controller's shapes, in its own frame.
        float low[2]{std::numeric_limits<float>::infinity(),std::numeric_limits<float>::infinity()};
        float high[2]{-std::numeric_limits<float>::infinity(),-std::numeric_limits<float>::infinity()};
        for(const auto& shell:controller->shapes) {
            if(!shell || !shell->referencedObject || !(worldScale>0.f)) continue;
            auto* shape=static_cast<const RE::hkpShape*>(shell->referencedObject.get());
            if(player) {
                if(shape->type==RE::hkpShapeType::kCapsule) {
                    const float physical=static_cast<const RE::hkpCapsuleShape*>(shape)->radius/worldScale;
                    if(std::isfinite(physical)) radius=std::max(radius,physical);
                }
                continue;
            }
            RE::hkAabb box{};
            shape->GetAabbImpl(identity,0.f,box);
            alignas(16) float lo[4], hi[4];
            _mm_store_ps(lo,box.min.quad);
            _mm_store_ps(hi,box.max.quad);
            for(int axis=0;axis<2;++axis) {
                if(!std::isfinite(lo[axis]) || !std::isfinite(hi[axis])) continue;
                low[axis]=std::min(low[axis],lo[axis]/worldScale);
                high[axis]=std::max(high[axis],hi[axis]/worldScale);
            }
        }
        if(!player && low[0]<=high[0] && low[1]<=high[1]) {
            // Every four-legged body read is at least twice as long as it is
            // wide (a bear 2.0, a horse 2.2, a mammoth 2.4); an upright one at
            // most 1.5 (a giant 1.49, a person 1.4).
            constexpr float longBody=1.75f;
            const float sizeX=high[0]-low[0], sizeY=high[1]-low[1];
            // Reaches from the actor's own position, as the hole's clearance is
            // measured from it: a box can sit off-centre.
            const float reachX=std::max(std::abs(low[0]),std::abs(high[0]));
            const float reachY=std::max(std::abs(low[1]),std::abs(high[1]));
            // A long body bridges unless the hole takes all of it, to its far
            // corner; an upright one drops through by its narrow side.
            const bool longBodied=std::max(sizeX,sizeY)>=std::min(sizeX,sizeY)*longBody;
            const float physical=longBodied ? std::hypot(reachX,reachY) : (sizeX<=sizeY ? reachX : reachY);
            if(std::isfinite(physical)) radius=std::max(radius,physical);
        }
        return radius+3.f;
    }
    bool readySupport(Patch p) {
        const auto it=live.find(p);
        return it!=live.end() && supported(placed(it->second),p);
    }
    bool canOpen(Tile tile) {
        const auto& w=worlds.at(currentWorld);
        return pressureHandoffReady(tile,[](Patch p){return live.contains(p);},
            [](Patch p){return pending.contains(p);},[&](Tile neighbor){
                return !w.frozen.contains(neighbor) || readySupport({neighbor,1});
            });
    }
    // The walker of an actor: the player's own, or the one an actor on the ice
    // was given (none once it has left).
    Walker* walkerOf(const RE::Actor* actor) {
        if(!actor) return nullptr;
        if(actor->IsPlayerRef()) return &you;
        const auto it=walkers.find(actor->GetFormID());
        return it==walkers.end() ? nullptr : &it->second;
    }
    // A rim may finish streaming after the walker has stepped off the
    // original sheet. Recheck support and boot clearance before opening it.
    bool commitPressure(Patch p,const Underfoot& hit) {
        if(!lake_pressure::mayBreak(lake_settings::snapshot().danger)) return false;
        const auto actor=hit.actor.get();
        auto* pc=actor.get();
        if(!pc || pc->IsInMidair() || pc->IsSwimming() || pc->IsOnMount()) return false;
        // An actor that died, went or was thrown since it rolled the break
        // opens nothing; the player's walker always exists, another actor's
        // may have been let go by a pause, and only a deferral needs it.
        if(!pc->IsPlayerRef() && (pc->IsDead() || pc->IsDisabled() || pc->IsDeleted() || pc->IsInRagdollState() ||
           pc->IsFlying() || pc->IsGhost() || pc->IsSummoned() || pc->IsCommandedActor() ||
           !pc->GetWorldspace() || pc->GetWorldspace()->GetFormID()!=currentWorld)) return false;
        Walker spare;
        auto* walker=walkerOf(pc);
        if(!walker) walker=&spare;
        const auto pos=pc->GetPosition();
        const auto support=supportingIce(pc,pos);
        if(support.id!=hit.support || support.tile!=p.first || !readySupport(support.patch)) return false;
        if(!canOpen(p.first)) {
            walker->pressure.deferBreak();
            return false;
        }
        const auto* bank=lake_edges::find(currentWorld,p.first);
        const auto site=lake_holes::siteAt(bank,0,p.first,pos.x,pos.y);
        if(site.bin!=hit.bin || site.clearance<soleClearance(pc)) {
            walker->pressure.deferBreak();
            return false;
        }
        {
            std::scoped_lock guard(damageMutex);
            if(!strike(worlds.at(currentWorld).damage,p.first,1.f,hour(),hit.bin,0)) return false;
        }
        dirty=true;
        if(pc->IsPlayerRef())
            spdlog::info("Lake ice gave way {} at ({:.0f}, {:.0f}), equipped weight {:.1f}",
                hit.event==lake_pressure::Result::landing?"on landing":"underfoot",pos.x,pos.y,hit.weight);
        else
            spdlog::info("Lake ice gave way {} {:08X} at ({:.0f}, {:.0f}), load {:.2f}",
                hit.event==lake_pressure::Result::landing?"on the landing of":"under",pc->GetFormID(),pos.x,pos.y,hit.weight);
        return true;
    }
    // One step of a walker on the ice. `weigh` answers {load, weight}: the
    // curve's load (1 = the player's top of 110 weight) and what the log
    // names; it is asked only once the walker stands on supporting ice.
    template<class Weigh>
    void updatePressure(RE::Actor* pc,Walker& walker,const RE::NiPoint3& pos,Clock::time_point now,Weigh&& weigh) {
        auto& pressure=walker.pressure;
        if(pc->IsSwimming() || pc->IsOnMount()) {
            walker.reset();
            return;
        }
        if(walker.airborne) {
            const auto dt=std::chrono::duration<double>(now-walker.lastAirSample).count();
            const double lateral=std::hypot(double(pos.x)-walker.lastAirPosition.x,double(pos.y)-walker.lastAirPosition.y);
            if(dt<=0 || dt>2 || lateral>96+1500*dt || std::abs(pos.z-walker.lastAirPosition.z)>250+4000*dt)
                walker.airborne=false;
        }
        if(pc->IsInMidair()) {
            walker.highZ=walker.airborne?std::max(walker.highZ,pos.z):pos.z;
            walker.lastAirPosition=pos;
            walker.lastAirSample=now;
            walker.airborne=true;
            pressure.reset();
            return;
        }
        const float drop=walker.airborne ? std::max(0.f,walker.highZ-pos.z) : 0.f;
        walker.airborne=false;
        const auto h=supportingIce(pc,pos);
        if(!h.id) { pressure.reset(); walker.owed.clear(); return; }
        const double seconds=std::chrono::duration<double>(now.time_since_epoch()).count();
        const auto [load,weight]=weigh();
        const auto when=hour();
        auto& w=worlds.at(currentWorld);
        bool weakened;
        {
            std::scoped_lock guard(damageMutex);
            weakened=weakAtFoot(w.damage,h.tile,when,pos.x,pos.y);
        }
        const float danger=lake_settings::snapshot().danger;
        auto event=pressure.stepLoad(pos.x,pos.y,seconds,load,drop,lake_gear::random01,weakened,danger);
        if(event!=lake_pressure::Result::none) walker.owed.clear();
        else event=walker.owed.due(h.tile.x,h.tile.y,seconds,danger);
        if(event==lake_pressure::Result::none) return;
        const bool crowd=!pc->IsPlayerRef();
        const auto* bank=lake_edges::find(currentWorld,h.tile);
        const auto site=lake_holes::siteAt(bank,0,h.tile,pos.x,pos.y);
        const Patch fine{h.tile,1};
        const auto incoming=pending.find(fine);
        const bool fits=site.clearance>=soleClearance(pc);
        if(fits && incoming!=pending.end() && walker.owed.waitForSheet(event,
            !incoming->second.underfoot && !incoming->second.ref.rim,h.tile.x,h.tile.y,seconds)) return;
        if(!fits || incoming!=pending.end()) {
            walker.owed.clear();
            pressure.deferBreak();
            return;
        }
        if(!canOpen(h.tile)) {
            // The player's break splits a coarse sheet for good: the splits last
            // until the world changes. The crowd would leave them wherever it
            // walked, so another actor's earned break only borrows fine tiles.
            if(crowd) {
                if(h.patch.size>1 && crowdSplits.request(h.tile,seconds,6.)) dirty=true;
                walker.owed.owe(event,h.tile.x,h.tile.y,seconds,5.);
                return;
            }
            if(h.patch.size>1 && splitPatches.insert(h.patch).second) dirty=true;
            pressure.deferBreak();
            return;
        }
        {
            std::scoped_lock guard(damageMutex);
            if(open(w.damage,h.tile,when)) {
                walker.owed.clear();
                pressure.deferBreak();
                return;
            }
        }
        // The crowd's breaks take their place in this update's share of new
        // sheets; one that finds it spent waits for the next update.
        if(crowd && !streamed.room()) {
            walker.owed.owe(event,h.tile.x,h.tile.y,seconds,5.);
            return;
        }
        walker.owed.clear();
        ++streamed.attempted;
        const auto* rim=lake_holes::get(bank?bank->variant:-1,0,site.bin,0);
        if(!rim || spawn(fine,w,pc->GetWorldspace(),false,rim,Underfoot{h.id,site.bin,event,weight,pc->GetHandle()})!=Placement::queued)
            pressure.deferBreak();
        else ++streamed.created;
    }
    // An actor in the water of a hole keeps it open, as the player does, so the
    // ice never closes over it. Asked before expired damage is erased: after a
    // wait or a fast travel the hole's time can be over with someone still in it.
    // An NPC that falls through can be under water without ever swimming (Ckw25's
    // test on 1.6.1170: a bandit through the ice read in water, fully submerged,
    // never swimming), so the in-water bit counts as well as swimming.
    void keepOccupiedOpen(RE::TESWorldSpace* world,World& w) {
        auto* processes=RE::ProcessLists::GetSingleton();
        if(!processes) return;
        // How far under the water line a swimmer's feet hang at most: a giant
        // in a hole swims 190 under it (game of 2026-12-16).
        constexpr float surfaceReach=280.f;
        struct InWater { Tile tile; RE::NiPoint3 at; };
        std::vector<InWater> occupied;
        processes->ForEachHighActor([&](RE::Actor* actor) {
            if(!actor || actor->IsPlayerRef() || actor->GetWorldspace()!=world || actor->IsDisabled() || actor->IsDeleted() ||
               actor->IsDead() || !actor->Get3D()) return ForEachResult::kContinue;
            if(!actor->IsSwimming() && !actor->GetActorRuntimeData().boolBits.all(RE::Actor::BOOL_BITS::kInWater))
                return ForEachResult::kContinue;
            // A creature living under water (it swims and cannot walk) passes
            // under the ice whether a hole is there or not.
            using Flag=RE::RACE_DATA::Flag;
            const auto* race=actor->GetRace();
            if(race && race->data.flags.any(Flag::kSwims) && !race->data.flags.any(Flag::kWalks)) return ForEachResult::kContinue;
            const auto pos=actor->GetPosition();
            const Tile tile{axis(pos.x),axis(pos.y)};
            if(w.frozen.contains(tile)) occupied.push_back({tile,pos});
            return ForEachResult::kContinue;
        });
        if(occupied.empty()) return;
        const auto id=world->GetFormID();
        std::scoped_lock guard(damageMutex);
        const auto when=hour();
        for(const auto& [tile,at]:occupied) {
            // Only someone up in the hole holds it, as the player does: on the
            // lake side of the bank, inside the rim the hole last had (its time
            // can be over after a wait), and at the surface, not on the bed.
            const auto d=w.damage.find(tile);
            if(d==w.damage.end() || !(d->second.until>0)) continue;
            const auto* bank=lake_edges::find(id,tile);
            const auto* rim=lake_holes::select(id,w.frozen,w.damage,tile,std::min(when,d->second.until-1e-4));
            if((bank && !bank->covers(tile,at.x,at.y)) || !rim || !rim->inside(tile,at.x,at.y) ||
               at.z<w.frozen.at(tile)-surfaceReach) continue;
            if(holdOpen(w.damage,tile,when)) dirty=true;
        }
    }
    // Every other actor on the ice bears down on it as the player does: its
    // worn and held gear, its race's own weight, and a mount its rider's gear
    // (lake_pressure::actorLoad). Walked with the player on every update; an
    // actor that leaves the ice, the world or the high process is forgotten.
    // Ghosts and summoned or commanded creatures weigh nothing on the ice.
    void updateCrowd(RE::TESWorldSpace* world,Clock::time_point now) {
        auto* processes=RE::ProcessLists::GetSingleton();
        if(!processes || live.empty()) { walkers.clear(); lake_gear::keepOnly({}); return; }
        const auto& frozen=worlds.at(currentWorld).frozen;
        // The actors are listed first and stepped after the walk: a step can
        // place or remove ice, which must not happen inside the engine's list.
        // Those over a frozen tile, and those in the air who were already being
        // walked (a jump or fall that crosses the shore keeps its height).
        std::vector<RE::ActorHandle> standing;
        processes->ForEachHighActor([&](RE::Actor* actor) {
            if(!actor || actor->IsPlayerRef() || actor->GetWorldspace()!=world) return ForEachResult::kContinue;
            const auto pos=actor->GetPosition();
            if(frozen.contains({axis(pos.x),axis(pos.y)}) || (actor->IsInMidair() && walkers.contains(actor->GetFormID())))
                standing.push_back(actor->GetHandle());
            return ForEachResult::kContinue;
        });
        std::unordered_set<RE::FormID> onIce;
        for(const auto& handle:standing) {
            const auto held=handle.get();
            auto* actor=held.get();
            if(!actor || actor->IsDisabled() || actor->IsDeleted() || actor->IsDead() || !actor->Get3D() ||
               !actor->GetCharController() || actor->IsFlying() || actor->IsInRagdollState() || actor->IsGhost() ||
               actor->IsSummoned() || actor->IsCommandedActor()) continue;
            // A creature wider than any hole the ice can open (a mammoth)
            // could never fall through, so the ice bears it.
            if(soleClearance(actor)>lake_holes::widestClearance()) continue;
            const auto id=actor->GetFormID();
            onIce.insert(id);
            const auto pos=actor->GetPosition();
            updatePressure(actor,walkers[id],pos,now,[&] {
                const auto* race=actor->GetRace();
                float rider=0.f;
                if(RE::NiPointer<RE::Actor> mountedBy; actor->GetMountedBy(mountedBy) && mountedBy) {
                    rider=lake_gear::equippedWeight(mountedBy.get());
                    onIce.insert(mountedBy->GetFormID());
                }
                const auto low=actor->GetBoundMin(), high=actor->GetBoundMax();
                const float scale=actor->GetScale();
                const float volume=(high.x-low.x)*(high.y-low.y)*(high.z-low.z)*scale*scale*scale;
                const float load=lake_pressure::actorLoad(lake_gear::equippedWeight(actor),race ? race->data.baseMass : 1.f,
                    race ? static_cast<lake_pressure::Size>(race->data.raceSize.underlying()) : lake_pressure::Size::kMedium,rider,volume);
                return std::pair{load,load};
            });
        }
        std::erase_if(walkers,[&](const auto& item){ return !onIce.contains(item.first); });
        lake_gear::keepOnly(onIce);
    }
    enum class Element { none,fire,shock };
    Element elementalEffect(const RE::EffectSetting* effect) {
        if(!effect || effect->HasKeywordString("MagicRune") || effect->GetArchetype()==RE::EffectSetting::Archetype::kCloak ||
           effect->GetArchetype()==RE::EffectSetting::Archetype::kSpawnHazard) return Element::none;
        if(effect->HasKeywordString("MagicDamageShock") || effect->data.resistVariable==RE::ActorValue::kResistShock)
            return Element::shock;
        if(effect->HasKeywordString("MagicDamageFire") || effect->data.resistVariable==RE::ActorValue::kResistFire)
            return Element::fire;
        return Element::none;
    }
    bool hasShockEffect(const RE::MagicItem* magic) {
        return magic && std::ranges::any_of(magic->effects,[](const auto* item) {
            return item && elementalEffect(item->baseEffect)==Element::shock;
        });
    }
    bool hasFireEffect(const RE::MagicItem* magic) {
        return magic && std::ranges::any_of(magic->effects,[](const auto* item) {
            return item && elementalEffect(item->baseEffect)==Element::fire;
        });
    }
    bool fireSpell(const RE::MagicItem* magic) {
        if(!hasFireEffect(magic)) return false;
        auto delivery=magic->GetDelivery();
        return delivery==RE::MagicSystem::Delivery::kAimed || delivery==RE::MagicSystem::Delivery::kTargetLocation ||
               delivery==RE::MagicSystem::Delivery::kTouch;
    }
    Element projectileElement(const RE::Projectile& projectile,const RE::MagicItem* source) {
        const auto* base=projectile.GetProjectileBase();
        if(base && base->data.flags.any(RE::BGSProjectileData::BGSProjectileFlags::kExplosionAltTrigger))
            return Element::none; // A rune landing is placement, not detonation.
        const auto& data=projectile.GetProjectileRuntimeData();
        if(auto element=elementalEffect(data.avEffect); element!=Element::none) return element;
        if(!source) return Element::none;
        Element matched=Element::none,any=Element::none;
        bool mixedMatch=false,mixedAny=false;
        for(const auto* item:source->effects) {
            if(!item || !item->baseEffect) continue;
            const auto element=elementalEffect(item->baseEffect);
            if(element==Element::none) continue;
            if(any!=Element::none && any!=element) mixedAny=true;
            any=element;
            if(!base || item->baseEffect->data.projectileBase!=base) continue;
            if(matched!=Element::none && matched!=element) mixedMatch=true;
            matched=element;
        }
        if(matched!=Element::none) return mixedMatch ? Element::none : matched;
        return mixedAny ? Element::none : any;
    }
    void shockContact(Hit hit) {
        if(!solidContact(hit)) return;
        const auto* bank=lake_edges::find(currentWorld,hit.tile);
        const auto bin=lake_holes::impactBin(bank,0,hit.tile,hit.point.x,hit.point.y);
        const auto* rim=lake_holes::get(bank?bank->variant:-1,0,bin,0);
        if(!rim || (bank && rim->base==bank->bases[0])) return;
        std::scoped_lock guard(damageMutex);
        if(shockFracture(worlds.at(currentWorld).damage,hit.tile,hour(),bin,{hit.point.x,hit.point.y})) {
            dirty=true;
            spdlog::info("Shock fractured lake ice at ({:.0f}, {:.0f}), tile ({}, {})",hit.point.x,hit.point.y,hit.tile.x,hit.tile.y);
        }
    }
    Hit refContact(RE::TESObjectREFR* ref,const RE::NiPoint3* actorPoint=nullptr) {
        if(!owned(ref)) return {};
        const auto centerPos=ref->GetPosition();
        const int span=std::clamp(int(std::lround(ref->GetScale()*2.f)),1,16);
        const float offset=(span-1)*spacing*.5f;
        Patch patch{{axis(centerPos.x-offset),axis(centerPos.y-offset)},span};
        RE::NiPoint3 point=actorPoint ? *actorPoint : centerPos;
        const auto tile=projectileTile(patch,point);
        if(!tile) return {};
        return {keyOf(ref),point,patch,*tile};
    }
    template <class F> void defer(F callback) {
        auto epoch=generation.load();
        if(auto* tasks=SKSE::GetTaskInterface(); running && tasks)
            tasks->AddTask([epoch,callback]{ if(running && generation==epoch) callback(); });
    }
    void warmSpot(Hit hit,unsigned source,double seconds) {
        auto* edge=lake_edges::find(currentWorld,hit.tile);
        if(edge && !edge->covers(hit.tile,hit.point.x,hit.point.y)) return;
        auto w=worlds.find(currentWorld);
        if(w==worlds.end() || !w->second.frozen.contains(hit.tile)) return;
        const auto when=hour();
        {
            std::scoped_lock guard(damageMutex);
            if(open(w->second.damage,hit.tile,when)) return;
        }
        auto& focus=flameHeat[std::min<std::size_t>(source,flameHeat.size()-1)];
        const auto count=focus.sample(hit,seconds);
        if(!count) return;
        static unsigned samplesLogged{};
        if(samplesLogged<24) {
            ++samplesLogged;
            spdlog::info("Flame projectile contact ({:.0f}, {:.0f}, {:.0f}), tile ({}, {}), local heat {}/{}",
                hit.point.x,hit.point.y,hit.point.z,hit.tile.x,hit.tile.y,count,focus.samples.size());
        }
        if(count!=focus.samples.size()) return;
        // Prefer the latest observed contact with a little solid clearance inside
        // the authored hole. Near a tile edge an earlier sample in the same
        // heated footprint may fit better. Never slide or clamp a world point.
        const Hit* best=nullptr;
        lake_holes::MeltSite site;
        for(auto it=focus.samples.rbegin();it!=focus.samples.rend();++it) {
            {
                std::scoped_lock guard(damageMutex);
                if(open(w->second.damage,it->tile,when)) continue;
            }
            const auto match=lake_holes::meltSite(lake_edges::find(currentWorld,it->tile),it->tile,it->point.x,it->point.y);
            if(match.clearance>site.clearance) {site=match; best=&*it;}
            if(site.clearance>=6.f) break;
        }
        if(best) impact(*best,1.f,"flame projectile contact",true,site.bin);
    }

    // Match Projectile::AddImpact. Snow Deformation and other listeners may
    // already observe this slot; each class forwards to its own predecessor.
    Hit beamEndpoint(RE::NiPoint3 start,RE::NiPoint3 end,RE::ObjectRefHandle shooter) {
        if(!lake_melee::finite(start) || !lake_melee::finite(end)) return {};
        auto direction=end-start;
        const float length=direction.Unitize();
        if(!std::isfinite(length) || length<3.f) return {};
        const auto scale=RE::bhkWorld::GetWorldScale();
        RE::bhkPickData pick{};
        pick.rayInput.from=start*scale;
        pick.rayInput.to=(end+direction*3.f)*scale;
        pick.rayInput.filterInfo.SetCollisionLayer(RE::COL_LAYER::kProjectile);
        auto caster=shooter.get();
        auto* actor=caster ? caster->As<RE::Actor>() : nullptr;
        if(auto* controller=actor ? actor->GetCharController() : nullptr) {
            RE::CFilter self{};
            controller->GetCollisionFilterInfo(self);
            pick.rayInput.filterInfo.SetSystemGroup(self.GetSystemGroup());
        }
        RE::TES::GetSingleton()->Pick(pick);
        if(pick.pickFailed || !pick.rayOutput.HasHit() || !pick.rayOutput.rootCollidable) return {};
        if(!lake_shock::endpointMatches(length,pick.rayOutput.hitFraction)) return {};
        const auto point=start+direction*((length+3.f)*pick.rayOutput.hitFraction);
        return refContact(RE::TESHavokUtilities::FindCollidableRef(*pick.rayOutput.rootCollidable),&point);
    }
    bool acceptShockSample(RE::FormID world,Tile tile,double seconds,bool endpointOnly=false) {
        static std::mutex lock;
        static std::array<lake_shock::Contacts,2> arrivals;
        std::scoped_lock guard(lock);
        return arrivals[endpointOnly].admit(world,generation.load(),tile,seconds);
    }
    template<class T> struct SpellContact {
        using Callback=void(RE::Projectile*,RE::TESObjectREFR*,const RE::NiPoint3&,const RE::NiPoint3&,
                            RE::hkpCollidable*,std::int32_t,std::uint32_t);
        static inline REL::Relocation<Callback*> previous;

        static void handle(RE::Projectile* projectile,RE::TESObjectREFR* ref,const RE::NiPoint3& point,
                           const RE::NiPoint3& velocity,RE::hkpCollidable* body,std::int32_t a6,std::uint32_t a7) {
            if(running && projectile) {
                const auto& data=projectile->GetProjectileRuntimeData();
                auto* pc=RE::PlayerCharacter::GetSingleton();
                auto caster=data.shooter.get();
                const auto* magic=data.spell;
                if(!magic && data.weaponSource && data.weaponSource->IsStaff()) magic=data.weaponSource->formEnchanting;
                const auto element=projectileElement(*projectile,magic);
                if(caster && (element==Element::shock || (element==Element::fire && pc && caster.get()==pc))) {
                    auto* bodyRef=body ? RE::TESHavokUtilities::FindCollidableRef(*body) : nullptr;
                    // Unknown scenery or a body/target mismatch obstructs shock.
                    auto* target=element==Element::shock && body ? bodyRef : (ref ? ref : bodyRef);
                    const auto hit=refContact(target,&point);
                    const auto* world=hit.id ? target->GetWorldspace() : projectile->GetWorldspace();
                    const bool stream=magic && magic->GetCastingType()==RE::MagicSystem::CastingType::kConcentration;
                    const double seconds=std::chrono::duration<double>(Clock::now().time_since_epoch()).count();
                    if(world && hit.id && (element==Element::fire || (!ref || ref==target))) {
                        const auto worldID=world->GetFormID();
                        const auto source=static_cast<unsigned>(data.castingSource);
                        if(element==Element::fire) {
                            defer([hit,worldID,stream,source,seconds] {
                                if(currentWorld!=worldID) return;
                                if(stream) warmSpot(hit,source,seconds);
                                else impact(hit,.83f,"fire projectile contact",true);
                            });
                        } else if((stream || data.impacts.empty()) && acceptShockSample(worldID,hit.tile,seconds))
                            defer([hit,worldID] { if(currentWorld==worldID) shockContact(hit); });
                    } else if constexpr(std::is_same_v<T,RE::BeamProjectile>) {
                        // Some beam impacts supply only an endpoint. Trace the actual
                        // discharge segment, never a fresh aim ray or nearby floor.
                        if(element==Element::shock && world && !ref && !body && (stream || data.impacts.empty()) &&
                           lake_melee::finite(point) && acceptShockSample(world->GetFormID(),{axis(point.x),axis(point.y)},seconds,true)) {
                            defer([start=projectile->GetPosition(),point,shooter=data.shooter,worldID=world->GetFormID()] {
                                if(currentWorld==worldID) shockContact(beamEndpoint(start,point,shooter));
                            });
                        }
                    }
                }
            }
            previous(projectile,ref,point,velocity,body,a6,a7);
        }
        static void install() {
            REL::Relocation<std::uintptr_t> table{T::VTABLE[0]};
            previous=table.write_vfunc(FROZEN_LAKES_EDITION(0xBD, lake_build::projectileImpact),handle);
        }
    };
    struct ShockRune {
        static inline std::unordered_set<const RE::BGSExplosion*> detonations;
        using Callback=void(RE::Explosion*);
        static inline REL::Relocation<Callback*> previous;
        static void handle(RE::Explosion* blast) {
            previous(blast);
            if(!running || !blast) return;
            auto* object=blast->GetBaseObject();
            auto* base=object ? object->As<RE::BGSExplosion>() : nullptr;
            if(!detonations.contains(base)) return;
            auto* space=blast->GetWorldspace();
            if(!space) return;
            const auto& data=blast->GetExplosionRuntimeData();
            const float radius=data.radius>0.f ? data.radius : base->data.radius;
            defer([world=space->GetFormID(),origin=blast->GetPosition(),radius]{
                if(currentWorld!=world || live.empty()) return;
                const auto hit=lake_shock::runeSurface(origin,radius,[](auto start,auto end)->Hit{
                    auto* tes=RE::TES::GetSingleton();
                    if(!tes) return {};
                    RE::bhkPickData pick{};
                    const float scale=RE::bhkWorld::GetWorldScale();
                    pick.rayInput.from=start*scale;
                    pick.rayInput.to=end*scale;
                    pick.rayInput.filterInfo.SetCollisionLayer(RE::COL_LAYER::kProjectile);
                    tes->Pick(pick);
                    if(pick.pickFailed || !pick.rayOutput.HasHit() || !pick.rayOutput.rootCollidable) return {};
                    const auto point=start+(end-start)*pick.rayOutput.hitFraction;
                    return refContact(RE::TESHavokUtilities::FindCollidableRef(*pick.rayOutput.rootCollidable),&point);
                });
                shockContact(hit);
            });
        }
        static void install() {
            auto* data=RE::TESDataHandler::GetSingleton();
            if(!data) return;
            for(const auto* effect:data->GetFormArray<RE::EffectSetting>()) {
                if(!effect || !effect->HasKeywordString("MagicRune") ||
                   (!effect->HasKeywordString("MagicDamageShock") && effect->data.resistVariable!=RE::ActorValue::kResistShock)) continue;
                const auto* projectile=effect->data.projectileBase;
                if(projectile && projectile->data.explosionType &&
                   projectile->data.flags.any(RE::BGSProjectileData::BGSProjectileFlags::kExplosionAltTrigger))
                    detonations.insert(projectile->data.explosionType);
            }
            if(!detonations.empty()) {
                REL::Relocation<std::uintptr_t> table{RE::VTABLE_Explosion[0]};
                previous=table.write_vfunc(FROZEN_LAKES_EDITION(0xA2, lake_build::explosionInitialize),handle);
            }
        }
    };
    struct ArrowContact {
        using Callback=void(RE::ArrowProjectile*,RE::TESObjectREFR*,const RE::NiPoint3&,const RE::NiPoint3&,
                            RE::hkpCollidable*,std::int32_t,std::uint32_t);
        static inline REL::Relocation<Callback*> previous;
        static void handle(RE::ArrowProjectile* arrow,RE::TESObjectREFR* ref,const RE::NiPoint3& point,
                           const RE::NiPoint3& velocity,RE::hkpCollidable* body,std::int32_t a,std::uint32_t b) {
            if(running && arrow) {
                const auto& data=arrow->GetProjectileRuntimeData();
                auto* pc=RE::PlayerCharacter::GetSingleton();
                if(pc && data.shooter.get().get()==pc) {
                    auto* target=lake_ammo::target(ref,body ? RE::TESHavokUtilities::FindCollidableRef(*body) : nullptr);
                    const Hit hit=refContact(target,&point);
                    if(const auto* space=hit.id ? target->GetWorldspace() : nullptr) {
                        const auto handle=arrow->GetHandle();
                        const bool bolt=data.ammoSource && data.ammoSource->IsBolt();
                        const auto* enchantment=arrow->GetArrowRuntimeData().enchantItem;
                        const auto* base=arrow->GetProjectileBase();
                        using Flags=RE::BGSProjectileData::BGSProjectileFlags;
                        const auto* explosion=base && base->data.flags.any(Flags::kExplosion) &&
                            !base->data.flags.any(Flags::kExplosionAltTrigger) ? base->data.explosionType : nullptr;
                        const auto* payload=explosion ? explosion->formEnchanting : nullptr;
                        const bool fire=hasFireEffect(enchantment) || hasFireEffect(payload);
                        const bool shock=hasShockEffect(enchantment) || hasShockEffect(payload);
                        defer([hit,world=space->GetFormID(),handle,bolt,fire,shock]{
                            if(currentWorld!=world) return;
                            Hit current=hit;
                            if(!solidContact(current)) {
                                // A cracked or subdivided patch can replace the hit reference
                                // between AddImpact and the game-thread callback.
                                current={};
                                for(const auto& [patch,active]:live) {
                                    if(!covers(patch,hit.tile) || std::abs(active.surface-hit.point.z)>24.f) continue;
                                    const Hit replacement{active.id,hit.point,patch,hit.tile};
                                    if(solidContact(replacement)) { current=replacement; break; }
                                }
                            }
                            if(!current.id) return;
                            const double seconds=std::chrono::duration<double>(Clock::now().time_since_epoch()).count();
                            if(!arrowHits.accept(handle.native_handle(),handle,seconds,[](const auto& h){return bool(h.get());})) return;
                            const char* cause=fire ? (bolt?"fire bolt":"fire arrow") :
                                              shock ? (bolt?"shock bolt":"shock arrow") : (bolt?"crossbow bolt":"arrow");
                            meleeHit(current,false,cause,fire);
                        });
                    }
                }
            }
            previous(arrow,ref,point,velocity,body,a,b);
        }
        static void install() {
            REL::Relocation<std::uintptr_t> table{RE::VTABLE_ArrowProjectile[0]};
            previous=table.write_vfunc(FROZEN_LAKES_EDITION(0xBD, lake_build::projectileImpact),handle);
        }
    };
#ifdef FROZEN_LAKES_VR_ONLY
    Hit aimedContact(RefKey target,float reach,const RE::NiPoint3* strikingHand=nullptr,
                     const RE::NiAVObject* magicNode=nullptr) {
#else
    Hit aimedContact(RefKey target,float reach,const RE::NiPoint3* strikingHand=nullptr) {
#endif
        auto* pc=RE::PlayerCharacter::GetSingleton();
        if(!pc || (!target && !strikingHand) || (target && !byRef.contains(target)) || !std::isfinite(reach) || reach<=0.f) return {};
        RE::NiPoint3 from,dir;
#ifdef FROZEN_LAKES_VR_ONLY
        if constexpr (lake_build::vr) {
            // Only the confirmed spell target may use a controller ray. Melee
            // always uses the physical weapon sweep in the headset.
            if(!magicNode || !target || strikingHand) return {};
            from=magicNode->world.translate;
            dir=magicNode->world.rotate*RE::NiPoint3{0.f,1.f,0.f};
        } else {
#endif
        pc->GetEyeVector(from,dir,false);
        if(auto* cam=RE::Main::WorldRootCamera()) {
            RE::NiPoint3 eye,forward;
            if(cam->WindowPointToRay(1,1,eye,forward,2.f,2.f) && forward.Unitize()>.01f) dir=forward;
#ifdef FROZEN_LAKES_VR_ONLY
        }
#endif
        }
        if(!lake_melee::finite(from) || !lake_melee::finite(dir) || dir.Unitize()<.01f) return {};
        static unsigned attempts{};
        if(strikingHand) {
            if(dir.z>-.60f) return {};
            reach=lake_melee::reticleSearchDistance(reach,(from-*strikingHand).Length());
            if(reach<=0.f) return {};
        }
        const bool trace=strikingHand && attempts++<12;
        if(trace) spdlog::info("Combat contact sample eye ({:.1f},{:.1f},{:.1f}), direction ({:.2f},{:.2f},{:.2f}), reach {:.1f}",from.x,from.y,from.z,dir.x,dir.y,dir.z,reach);
        const float scale=RE::bhkWorld::GetWorldScale();
        RE::bhkPickData pick{};
        pick.rayInput.from=from*scale; pick.rayInput.to=(from+dir*reach)*scale;
        pick.rayInput.filterInfo.SetCollisionLayer(RE::COL_LAYER::kProjectile);
        if(auto* cc=pc->GetCharController()) {
            RE::CFilter self{}; cc->GetCollisionFilterInfo(self);
            pick.rayInput.filterInfo.SetSystemGroup(self.GetSystemGroup());
        }
        RE::TES::GetSingleton()->Pick(pick);
        if(pick.pickFailed || !pick.rayOutput.HasHit() || !pick.rayOutput.rootCollidable) return {};
        auto* ref=RE::TESHavokUtilities::FindCollidableRef(*pick.rayOutput.rootCollidable);
        if(trace) spdlog::info("Combat eye ray first ref {:08X}, distance {:.1f}",ref?ref->GetFormID():0,reach*pick.rayOutput.hitFraction);
        if(!ref || (target && keyOf(ref)!=target)) return {};
        const auto point=from+dir*(reach*pick.rayOutput.hitFraction);
        return refContact(ref,&point);
    }
    void touchFire(RefKey target,RE::FormID source) {
        auto* spell=RE::TESForm::LookupByID<RE::MagicItem>(source);
        if(!fireSpell(spell) ||
           spell->GetCastingType()==RE::MagicSystem::CastingType::kConcentration ||
           std::ranges::any_of(spell->effects,[](const auto* e){return e && e->baseEffect && e->baseEffect->data.projectileBase;})) return;
#ifdef FROZEN_LAKES_VR_ONLY
        const float reach=spell->GetDelivery()==RE::MagicSystem::Delivery::kTouch ? 185.f : 1800.f;
        if constexpr (lake_build::vr) {
            auto* pc=RE::PlayerCharacter::GetSingleton();
            if(!pc) return;
            for(const auto hand:{RE::MagicSystem::CastingSource::kLeftHand,RE::MagicSystem::CastingSource::kRightHand}) {
                auto* caster=pc->GetMagicCaster(hand);
                if(!caster || (caster->currentSpell!=spell && pc->GetEquippedObject(hand==RE::MagicSystem::CastingSource::kLeftHand)!=spell)) continue;
                const auto hit=aimedContact(target,reach,nullptr,caster->GetMagicNode());
                if(solidContact(hit)) { impact(hit,.83f,"direct fire contact",true); break; }
            }
        } else {
            const auto hit=aimedContact(target,reach);
            if(solidContact(hit)) impact(hit,.83f,"direct fire contact",true);
        }
#else
        const auto hit=aimedContact(target,spell->GetDelivery()==RE::MagicSystem::Delivery::kTouch ? 185.f : 1800.f);
        if(solidContact(hit)) impact(hit,.83f,"direct fire contact",true);
#endif
    }
    std::array<std::atomic_uint64_t,4> otherMeleeHits{};
    std::atomic_uint nextMeleeEvent{};
    std::atomic_bool lastSwingLeft{};
    std::array<std::atomic_uint64_t,2> handSwings{};
    std::uint64_t hitClock() {
        return static_cast<std::uint64_t>(Clock::now().time_since_epoch().count());
    }
    struct EngineMeleeHit { RefKey target{}; RE::FormID source{}; unsigned epoch{}; bool power{},bash{}; std::uint64_t at{}; };
    std::mutex engineMeleeMutex;
    EngineMeleeHit engineMelee;
    void queueMeleeSample(std::uint64_t signal);
    struct Inputs final : RE::BSTEventSink<RE::TESHitEvent>,RE::BSTEventSink<SKSE::ActionEvent> {
        RE::BSEventNotifyControl ProcessEvent(const RE::TESHitEvent* e,RE::BSTEventSource<RE::TESHitEvent>*) override {
            auto* pc=RE::PlayerCharacter::GetSingleton();
            if(running && e && pc && e->cause.get()==pc && e->target && !e->projectile) {
                if(owned(e->target.get())) {
                    if(auto* spell=RE::TESForm::LookupByID<RE::MagicItem>(e->source); fireSpell(spell))
                        defer([ref=keyOf(e->target.get()),src=e->source]{touchFire(ref,src);});
                    else {
                        const auto* source=e->source ? RE::TESForm::LookupByID(e->source) : nullptr;
                        const bool bash=e->flags.any(RE::TESHitEvent::Flag::kBashAttack);
                        if((!e->source || source) && lake_melee::physical(lake_melee::heldKind(source),bash)) {
                            std::scoped_lock lock(engineMeleeMutex);
                            engineMelee={keyOf(e->target.get()),e->source,generation.load(),
                                e->flags.any(RE::TESHitEvent::Flag::kPowerAttack),bash,hitClock()};
                        }
                    }
                } else {
                    const auto* weapon=RE::TESForm::LookupByID<RE::TESObjectWEAP>(e->source);
                    if(!e->source || (weapon && weapon->IsMelee()) || e->flags.any(RE::TESHitEvent::Flag::kBashAttack))
                        otherMeleeHits[nextMeleeEvent.fetch_add(1)%otherMeleeHits.size()]=hitClock();
                }
            }
            return RE::BSEventNotifyControl::kContinue;
        }
        RE::BSEventNotifyControl ProcessEvent(const SKSE::ActionEvent* e,RE::BSTEventSource<SKSE::ActionEvent>*) override {
            if(e && e->actor==RE::PlayerCharacter::GetSingleton() && e->type==SKSE::ActionEvent::Type::kWeaponSwing) {
                const bool left=e->slot==SKSE::ActionEvent::Slot::kLeft;
                const auto signal=hitClock();
                lastSwingLeft=left; handSwings[left ? 1 : 0]=signal;
                queueMeleeSample(signal);
                static std::atomic_uint reports{};
                if(reports.fetch_add(1)<8) spdlog::info("Melee swing animation ({})",left?"left":"right");
            }
            return RE::BSEventNotifyControl::kContinue;
        }
    } inputs;
    struct MeleeFrame {
        using State=RE::ATTACK_STATE_ENUM;
        using Fn=void(RE::PlayerCharacter*,float);
        static inline REL::Relocation<Fn*> previous;
        std::array<lake_melee::Hand,2> hands;
        lake_melee::Window window;
        std::optional<Hit> candidate;
        RE::FormID world{};
        unsigned epoch{};
        std::array<std::uint64_t,2> sampled{};
        std::uint64_t began{},lastSignal{},spentSignal{},lastTick{},settleAfter{};
        static constexpr auto poseRetryTime=std::chrono::milliseconds(350);
        State lastState{State::kNone};
        bool power{},firstPerson{};
        bool nearIce(const RE::NiPoint3& feet) const {
            const auto w=worlds.find(currentWorld);
            if(w==worlds.end()) return false;
            const Tile t{axis(feet.x),axis(feet.y)};
            for(int y=-1;y<=1;++y) for(int x=-1;x<=1;++x) {
                const auto h=w->second.frozen.find({t.x+x,t.y+y});
                if(h!=w->second.frozen.end() && std::abs(h->second-feet.z)<420) return true;
            }
            return false;
        }
        void sweep(RE::PlayerCharacter* pc,const lake_melee::Hand& hand,bool continuous) {
            const auto feet=pc->GetPosition();
            RE::CFilter filter{};
            // The projectile collision mask includes actors, static scenery and terrain.
            filter.SetCollisionLayer(RE::COL_LAYER::kProjectile);
            if(auto* cc=pc->GetCharController()) {
                RE::CFilter playerFilter{};
                cc->GetCollisionFilterInfo(playerFilter);
                filter.SetSystemGroup(playerFilter.GetSystemGroup());
            }
            const float scale=RE::bhkWorld::GetWorldScale();
            lake_melee::FirstContact<Hit> first;
            const auto pickSegment=[&](const auto& from,const auto& to,const auto& delta) {
                RE::bhkPickData pick{};
                pick.rayInput.from=from*scale; pick.rayInput.to=to*scale;
                pick.rayInput.filterInfo=filter;
                RE::TES::GetSingleton()->Pick(pick);
                if(pick.pickFailed || !pick.rayOutput.HasHit() || !pick.rayOutput.rootCollidable) return;
                auto* ref=RE::TESHavokUtilities::FindCollidableRef(*pick.rayOutput.rootCollidable);
                const float time=pick.rayOutput.hitFraction;
                const auto point=from+delta*time;
                const auto hit=refContact(ref,&point);
                first.consider(time,solidContact(hit) ? std::optional(hit) : std::nullopt);
            };
            if(continuous) for(std::size_t i=0;i<hand.now.size();++i)
                lake_melee::traceSegment(hand.previous[i],hand.now[i],feet,pickSegment);
            if(first.solid && !first.ice) { window.accept(true); candidate.reset(); return; }
            auto* grip=hand.grip.get();
            if(!grip || !lake_melee::finite(grip->world.translate)) return;
            const auto from=grip->world.translate;
            if(!first.ice) {
                // On the first active sample (or a dropped frame), the striking
                // end may already be inside the slab. Trace the actual posed
                // weapon from its grip only where an extremity reached mapped ice.
                const auto& frozen=worlds.at(currentWorld).frozen;
                for(auto tip:hand.now) {
                    if(!lake_melee::finite(tip)) continue;
                    const auto water=frozen.find({axis(tip.x),axis(tip.y)});
                    if(water==frozen.end()) continue;
                    const float surface=surface_z(water->second);
                    lake_melee::tracePosedExtremity(from,tip,surface,feet,pickSegment);
                }
                if(first.ice && window.accept(true)) candidate=first.ice;
                else if(first.solid && !first.ice) {window.accept(true); candidate.reset();}
                return;
            }
            if(first.ice) {
                // A visible first-person model can clip through nearby scenery.
                // Confirm the actual grip can reach this exact entry point without
                // crossing a rock, actor, shoreline or another intervening body.
                auto span=first.ice->point-from;
                if(!lake_melee::finite(from) || !lake_melee::finite(span) || span.SqrLength()>512.f*512.f) return;
                if(span.SqrLength()>.01f) {
                    RE::bhkPickData obstruction{};
                    obstruction.rayInput.from=from*scale; obstruction.rayInput.to=first.ice->point*scale;
                    obstruction.rayInput.filterInfo=filter;
                    RE::TES::GetSingleton()->Pick(obstruction);
                    if(!obstruction.pickFailed && obstruction.rayOutput.HasHit() && obstruction.rayOutput.rootCollidable) {
                        auto* firstRef=RE::TESHavokUtilities::FindCollidableRef(*obstruction.rayOutput.rootCollidable);
                        if(!firstRef || keyOf(firstRef)!=first.ice->id ||
                           span.SqrLength()*std::pow(1.f-obstruction.rayOutput.hitFraction,2.f)>1.f) return;
                    }
                }
                if(window.accept(true)) candidate=first.ice;
            }
        }
        void nativeContact(RE::PlayerCharacter* pc,const EngineMeleeHit& event,RE::TESForm* held,bool bash) {
            const auto* source=event.source ? RE::TESForm::LookupByID(event.source) : nullptr;
            const auto kind=lake_melee::heldKind(held);
            if((event.source && !source) || !lake_melee::nativeMatches(kind,lake_melee::heldKind(source),
                held && held==source,!event.source,source && source==pc->GetEquippedObject(false),bash,event.bash)) return;
            // TESHitEvent confirms which object the weapon actually struck but
            // carries no contact position. Recover a point only if the nearest
            // physical surface along the aim ray is that same reference in reach.
            auto* settings=RE::GameSettingCollection::GetSingleton();
            auto* distance=settings ? settings->GetSetting("fCombatDistance") : nullptr;
            const float unit=distance ? distance->GetFloat() : 141.f;
            float reach=unit;
            if(kind==lake_melee::Held::fist) {
                if(const auto* race=pc->GetRace();race && race->data.unarmedReach>0.f) {
                    const float arm=race->data.unarmedReach;
                    reach=arm<=3.f ? arm*unit : arm;
                }
            } else if(auto* weapon=held->As<RE::TESObjectWEAP>();weapon && weapon->IsMelee()) reach*=weapon->GetReach();
            const auto h=aimedContact(event.target,std::clamp(reach,16.f,384.f));
            if(solidContact(h) && window.accept(true)) candidate=h;
        }
        void finish(std::uint64_t until) {
            const bool blocked=std::ranges::any_of(otherMeleeHits,[&](const auto& event){
                const auto time=event.load(); return time>=began && time<until;
            });
            if(candidate && !blocked) meleeHit(*candidate,power);
            candidate.reset();
            settleAfter=0;
        }
        void strikeSurface(RE::PlayerCharacter* pc,RE::TESForm* held,const lake_melee::Hand& hand,bool left) {
            auto* weapon=held ? held->As<RE::TESObjectWEAP>() : nullptr;
            if(!weapon || !weapon->IsMelee()) return;
            auto* settings=RE::GameSettingCollection::GetSingleton();
            auto* distance=settings ? settings->GetSetting("fCombatDistance") : nullptr;
            const float reach=std::clamp(weapon->GetReach()*(distance ? distance->GetFloat() : 141.f),16.f,256.f);
            auto* palm=hand.grip.get();
            if(!palm) {
                static const RE::BSFixedString rightPalm("NPC R Hand [RHnd]"), leftPalm("NPC L Hand [LHnd]");
                if(auto* tree=pc->Get3D(firstPerson)) palm=tree->GetObjectByName(left ? leftPalm : rightPalm);
            }
            if(!palm) return;
            const auto from=palm->world.translate;
            if(!lake_melee::finite(from)) return;
            // Find the first body under the reticle; both reach and the
            // second obstruction check are measured from the actual hand.
            const auto hit=aimedContact(0,reach,&from);
            if(!solidContact(hit)) return;
            auto span=hit.point-from;
            static unsigned palmReports{};
            if(palmReports++<12) spdlog::info("Combat hand position ({:.1f},{:.1f},{:.1f}), distance {:.1f}, impact handle {:08X}",from.x,from.y,from.z,span.Length(),hit.id);
            if(!lake_melee::finite(span) || from.z<=hit.point.z || !lake_melee::withinWeaponReach(span.SqrLength(),reach)) return;
            const auto end=hit.point+span*(2.f/span.Length());
            const float scale=RE::bhkWorld::GetWorldScale();
            RE::bhkPickData pick{};
            pick.rayInput.from=from*scale;
            pick.rayInput.to=end*scale;
            pick.rayInput.filterInfo.SetCollisionLayer(RE::COL_LAYER::kProjectile);
            if(auto* cc=pc->GetCharController()) {
                RE::CFilter self{}; cc->GetCollisionFilterInfo(self);
                pick.rayInput.filterInfo.SetSystemGroup(self.GetSystemGroup());
            }
            RE::TES::GetSingleton()->Pick(pick);
            if(pick.pickFailed || !pick.rayOutput.HasHit() || !pick.rayOutput.rootCollidable) return;
            auto* actual=RE::TESHavokUtilities::FindCollidableRef(*pick.rayOutput.rootCollidable);
            if(!actual || keyOf(actual)!=hit.id) return;
            const auto contact=from+(end-from)*pick.rayOutput.hitFraction;
            if(contact.GetSquaredDistance(hit.point)>3.f*3.f || !window.accept(true)) return;
            candidate=hit;
            settleAfter=GetTickCount64()+140; // Let the native actor hit from this swing arrive.
            static unsigned reports{};
            if(reports++<8) spdlog::info("Melee strike reached ice via verified combat contact, weapon {:08X}, reach {:.1f}",weapon->GetFormID(),reach);
        }
        void tick(RE::PlayerCharacter* pc,std::uint64_t frameStart,bool gameTask=false) {
            auto* main=RE::Main::GetSingleton();
            if(!gameTask && (!main || main->threadID!=GetCurrentThreadId())) return;
            auto* ui=RE::UI::GetSingleton();
            auto* camera=RE::PlayerCamera::GetSingleton();
            const auto now=GetTickCount64();
            lastTick=now;
            const auto serial=generation.load();
            EngineMeleeHit native;
            {
                std::scoped_lock lock(engineMeleeMutex);
                native=std::exchange(engineMelee,EngineMeleeHit{});
            }
            auto* ws=pc->GetWorldspace();
            if(!running || live.empty() || !ws || currentWorld!=ws->GetFormID() || !camera || !ui ||
                ui->GameIsPaused() || ui->IsMenuOpen(RE::LoadingMenu::MENU_NAME) ||
                epoch!=serial || world!=currentWorld || firstPerson!=camera->IsInFirstPerson()) {
                if(hands[0].root || hands[1].root || window.active || candidate) *this={};
                epoch=serial; world=currentWorld; firstPerson=camera && camera->IsInFirstPerson();
                return;
            }
            const auto state=pc->AsActorState()->GetAttackState();
            const auto maxEventAge=std::chrono::duration_cast<Clock::duration>(std::chrono::milliseconds(180)).count();
            const auto signal=std::max(handSwings[0].load(),handSwings[1].load());
            const auto stamp=hitClock();
            const bool signaled=signal && stamp>=signal && stamp-signal<=maxEventAge;
            const bool freshSignal=signaled && signal!=lastSignal;
            if(freshSignal) lastSignal=signal;
            const bool newSwing=state==State::kSwing && (lastState==State::kHit || lastState==State::kFollowThrough);
            const bool hasNative=native.target && native.epoch==serial && hitClock()-native.at<=maxEventAge &&
                                 native.at>=(window.active && !newSwing ? began : frameStart);
            const bool active=window.contactPhase(signaled || state==State::kSwing || state==State::kHit || state==State::kBash,
                state==State::kFollowThrough,hasNative);
            // The engine had one full player update to emit its target hit event.
            // Keep the swing spent after dispatch even during a long power follow-through.
            if(candidate && (!settleAfter || now>=settleAfter || newSwing)) {
                if(hasNative && !newSwing && native.target==candidate->id) power|=native.power;
                finish(newSwing ? frameStart : std::numeric_limits<std::uint64_t>::max());
            }
            std::array<RE::TESForm*,2> equipment{pc->GetEquippedObject(false),pc->GetEquippedObject(true)};
            using lake_melee::Held;
            const auto right=lake_melee::heldKind(equipment[0]);
            if(!equipment[1] && right!=Held::twoHand && right!=Held::bow && right!=Held::crossbow) {
                const auto& biped=pc->GetBiped(firstPerson);
                if(biped) {
                    const auto& part=biped->objects[RE::BIPED_OBJECTS::kShield];
                    if(part.partClone && lake_melee::heldKind(part.item)==Held::shield) equipment[1]=part.item;
                }
            }
            const auto offHand=lake_melee::heldKind(equipment[1]);
            const auto sample=[&](lake_melee::Mount mount,bool bash,bool strike) {
                const unsigned slot=mount.slotLeft ? 1 : 0;
                auto& hand=hands[slot];
                const bool fresh=now-sampled[slot]<=250;
                if(!fresh) {hand.previous.clear(); hand.now.clear();}
                const bool continuous=hand.pose(pc,firstPerson,equipment[slot],mount.gripLeft,bash) && fresh;
                sampled[slot]=now;
                // If both weapons swing together, the second physical sweep
                // can still veto a pending ice hit when it struck an obstacle.
                if(strike && (!window.spent || candidate) && !hand.now.empty()) sweep(pc,hand,continuous);
            };
            if(!active && state!=State::kDraw) {
                window.set(false,false);
                if(pc->IsWeaponDrawn() && nearIce(pc->GetPosition())) {
                    sample({false,right==Held::bow || right==Held::crossbow},true,false);
                    sample({true,true},true,false);
                } else hands={};
                lastState=state; return;
            }
            if(!nearIce(pc->GetPosition()) || !FROZEN_LAKES_EDITION(pc->Get3D(firstPerson), lake_melee::playerTree(pc,firstPerson))) {
                if(freshSignal) spdlog::info("Melee swing outside loaded ice or missing player 3D (near {}, root {})",
                    nearIce(pc->GetPosition()),FROZEN_LAKES_EDITION(pc->Get3D(firstPerson), lake_melee::playerTree(pc,firstPerson))!=nullptr);
                hands={}; window={}; candidate.reset(); lastState=state; return;
            }
            const auto* proc=pc->GetActorRuntimeData().currentProcess;
            const auto* attack=proc && proc->high ? proc->high->attackData.get() : nullptr;
            const bool bash=state==State::kBash || (hasNative && native.bash) ||
                (attack && attack->data.flags.any(RE::AttackData::AttackFlag::kBashAttack));
            const auto mount=lake_melee::mount(right,offHand,attack ? attack->IsLeftAttack() : lastSwingLeft.load(),bash);
            if(active && (!window.active || newSwing)) {
                began=freshSignal ? std::min(signal,frameStart) : frameStart;
                power=false;
            }
            window.set(active,newSwing);
            if(active) power|=(attack && attack->data.flags.any(RE::AttackData::AttackFlag::kPowerAttack)) ||
                              pc->IsPowerAttacking() || (hasNative && native.power);
            sample(mount,bash,active);
            if(freshSignal) {
                static unsigned swingReports{};
                if(swingReports++<12) spdlog::info("Melee action state {}, form {:08X}, {} animated points, power {}, spent {}, main task {}",
                   static_cast<int>(state),equipment[mount.slotLeft]?equipment[mount.slotLeft]->GetFormID():0,
                   hands[mount.slotLeft].now.size(),power,window.spent,gameTask);
            }
            const bool paired=(right==Held::oneHand && offHand==Held::oneHand) || (right==Held::fist && offHand==Held::fist);
            const bool otherLeft=!mount.slotLeft;
            bool dual=false;
            if(paired && !bash) {
                const std::string_view event=attack && attack->event.c_str() ? attack->event.c_str() : "";
                dual=event.find("Dual")!=event.npos || event.find("dual")!=event.npos ||
                    (handSwings[0].load()>=began && handSwings[1].load()>=began);
                sample({otherLeft,otherLeft},false,active && dual);
            }
            if(active && !window.spent && hasNative) {
                nativeContact(pc,native,equipment[mount.slotLeft],bash);
                if(dual && !window.spent) nativeContact(pc,native,equipment[otherLeft],false);
            }
            const bool following=state==State::kSwing || state==State::kHit || state==State::kFollowThrough;
            const bool retryPose=following && signal && signal==lastSignal && signal!=spentSignal &&
                stamp>=signal && stamp-signal<=std::chrono::duration_cast<Clock::duration>(poseRetryTime).count();
            if(active && !window.spent && !bash && (freshSignal || retryPose || (state==State::kHit && lastState!=state)))
                strikeSurface(pc,equipment[mount.slotLeft],hands[mount.slotLeft],mount.gripLeft);
            if(window.spent && signal) spentSignal=signal;
            lastState=state;
        }
        static MeleeFrame& instance() {static MeleeFrame tracker; return tracker;}
        static void poll(RE::PlayerCharacter* pc) {
            auto& tracker=instance();
            if(GetTickCount64()-tracker.lastTick<75) return;
            const auto signal=std::max(handSwings[0].load(),handSwings[1].load());
            auto* cam=RE::PlayerCamera::GetSingleton();
            if(tracker.world!=currentWorld || tracker.epoch!=generation.load() || (cam && tracker.firstPerson!=cam->IsInFirstPerson()) ||
               tracker.candidate || (signal && hitClock()-signal<=
                 std::chrono::duration_cast<Clock::duration>(poseRetryTime).count()))
                tracker.tick(pc,hitClock(),true);
        }
        static void handle(RE::PlayerCharacter* pc,float delta) {
            const auto frameStart=hitClock();
            previous(pc,delta);
            if(pc) instance().tick(pc,frameStart);
        }
        static void install() {
            REL::Relocation<std::uintptr_t> table{RE::VTABLE_PlayerCharacter[0]};
            previous=table.write_vfunc(FROZEN_LAKES_EDITION(0xAD, lake_build::actorUpdate),handle);
        }
    };
    void queueMeleeSample(std::uint64_t signal) {
        defer([signal] {
            auto* pc=RE::PlayerCharacter::GetSingleton();
            auto& tracker=MeleeFrame::instance();
            if(!pc || !running || tracker.lastSignal>=signal) return;
            tracker.tick(pc,signal,true);
        });
    }
    // Retry a single missing, unbroken sheet between ordinary updates. Use
    // the same main-thread queue, cell checks and pending promotion as spawn.
    // Never advance combat, weight, decay or navigation on these extra ticks.
    void primeBank() {
        if(dirty || !streamed.room() || !primeBudget.available(streamed.created,streamed.attempted)) return;
        auto* pc=RE::PlayerCharacter::GetSingleton();
        auto* ui=RE::UI::GetSingleton();
        if(!pc || !ui || ui->GameIsPaused() || ui->IsMenuOpen(RE::LoadingMenu::MENU_NAME) ||
           ui->IsMenuOpen(RE::MainMenu::MENU_NAME) || !pc->Get3D() || !tileBase) return;
        auto* here=pc->GetParentCell();
        auto* space=pc->GetWorldspace();
        if(!attached(here) || here->IsInteriorCell() || !space || space->GetFormID()!=currentWorld ||
           !inspected.contains(here->GetFormID()) || !queueIdle(here)) return;
        const auto pos=pc->GetPosition();
        if(Tile{axis(pos.x),axis(pos.y)}!=previous) return;
        auto it=worlds.find(currentWorld);
        auto* game=RE::TES::GetSingleton();
        if(it==worlds.end() || !game) return;
        auto& w=it->second;
        for(const Patch p:wanted) {
            if(distance_to(p,previous)>7) break;
            if(p.size!=1 || pending.contains(p) || retry.contains(p) || live.contains(p) ||
               !w.frozen.contains(p.first)) continue;
            RE::NiPoint3 at{center(p.first.x,1),center(p.first.y,1),w.heights.at(p.first)};
            if(game->GetCell(at)!=here) continue;
            {
                std::scoped_lock guard(damageMutex);
                if(w.damage.contains(p.first) || lake_holes::select(currentWorld,w.frozen,w.damage,p.first,hour())) continue;
            }
            ++primeBudget.used;
            ++streamed.attempted;
            switch(spawn(p,w,space,false,nullptr)) {
            case Placement::queued: ++streamed.created; break;
            case Placement::busy: break; // still in the ordinary queue
            case Placement::failed: retry[p]=Clock::now()+std::chrono::seconds(3); break;
            }
            return;
        }
    }
    void update() {
        const auto tick=Clock::now();
        if(priming && tick<nextUpdate) return primeBank();
        nextUpdate=tick+std::chrono::milliseconds(150);
        primeBudget={};
        if(priming && tick>=primeUntil) primeTimer(false);
        lake_draws::outgoing.drain(lake_draws::frame());
        auto* pc=RE::PlayerCharacter::GetSingleton();
        auto* ui=RE::UI::GetSingleton();
        if(ui && ui->IsMenuOpen(RE::MainMenu::MENU_NAME)) {
            retiring.clear();
            return;
        }
        // The optional settings overlay pauses simulation while the lake can still be drawn.
        if (running && pc && pc->Get3D() && ui && !ui->IsMenuOpen(RE::LoadingMenu::MENU_NAME)) {
            lake_appearance::update();
#ifdef FROZEN_LAKES_ICE_SHADER
            { const auto tuning=lake_settings::snapshot();
              Ice::SetTint(tuning.brightness*tuning.red,tuning.brightness*tuning.green,tuning.brightness*tuning.blue); }
#endif
        }
        if(!running || !tileBase || !pc || !ui || ui->GameIsPaused() ||
           ui->IsMenuOpen(RE::LoadingMenu::MENU_NAME) || !pc->Get3D() || !pc->GetParentCell()) {
            you.reset();
            walkers.clear();
            return;
        }
        auto* space=pc->GetWorldspace();
        auto id=space && !pc->GetParentCell()->IsInteriorCell() ? space->GetFormID() : 0;
        const auto pos=pc->GetPosition();
        const Tile t{axis(pos.x),axis(pos.y)};
        drainRetired();
        const bool entered=id!=currentWorld;
        if(entered) {
            lake_paths::restoreAll("a change of worldspace");
            for(auto& [number,b]:basins) if(b.world==currentWorld) { b.visible.reset(); b.applied=false; }
            clearLive(true);
            currentWorld=id;
            lake_edges::isolate(id,splitPatches);
        }
        sampleSeasons(id,t,hour(),entered);
        auto it=worlds.find(id);
        if(it==worlds.end()) { legacyExterior=false; lake_paths::putBackPending(); return; }
        MeleeFrame::poll(pc);
        auto& w=it->second;
        const auto now=Clock::now();
        if(dirty || t!=previous || now>=refresh) publishSeasons(w,space,t);
        distant_ice::pump();
        // Wheels and birds may arrive after their cell attaches. Rediscover
        // them without repeating cleanup of temporary save references.
        const bool scanShore=now>=shoreScan;
        if(lastScannedCell!=pc->GetParentCell()->GetFormID() || now>=refresh || scanShore) {
            if(scanShore)shoreScan=now+std::chrono::seconds(6);
            // A save may restore old temporary sheets even on a summer visit
            // where no new mesh will be spawned. Inspect only mapped lake cells.
            std::unordered_set<RE::FormID> attached;
            RE::TES::GetSingleton()->ForEachCell([&](RE::TESObjectCELL* cell) {
                if(!cell || !cell->IsAttached() || cell->IsInteriorCell() || cell->GetRuntimeData().worldSpace!=space) return;
                const auto* coords=cell->GetCoordinates();
                if(coords && w.lakeCells.contains({coords->cellX,coords->cellY})) {
                    attached.insert(cell->GetFormID());
                    checkPreviousRefs(cell,scanShore);
                }
            });
            std::erase_if(inspected,[&](RE::FormID cell){return !attached.contains(cell);});
            lastScannedCell=pc->GetParentCell()->GetFormID();
        }
        if(w.heights.contains(t)) checkPreviousRefs(pc->GetParentCell());
        const bool swimming=pc->IsSwimming();
        if(swimmerPocket && (*swimmerPocket!=t || !swimming)) {
            w.frozen[*swimmerPocket]=w.heights.at(*swimmerPocket);
            swimmerPocket.reset();
            dirty=true;
            ++iceGeneration;
        }
        const auto* swimmerBank=swimming?lake_edges::find(id,t):nullptr;
        if(swimming && w.frozen.contains(t) && (!swimmerBank || swimmerBank->covers(t,pos.x,pos.y))) {
            std::scoped_lock guard(damageMutex);
            const auto prior=w.damage.find(t);
            const auto when=hour();
            if(rescueOnEntry || (prior!=w.damage.end() && prior->second.until>0)) {
                auto& d=w.damage[t];
                if(rescueOnEntry) {
                    auto* rim=lake_holes::select(id,w.frozen,w.damage,t,when);
                    if(!rim || !rim->inside(t,pos.x,pos.y)) {
                        const auto* edge=lake_edges::find(id,t);
                        d.bin=lake_holes::impactBin(edge,1,t,pos.x,pos.y); d.style=1; dirty=true;
                    }
                }
                if(d.until < when+.10) { d.until=when+.20; dirty=true; }
                if(rescueOnEntry) {
                    const auto* rim=lake_holes::select(id,w.frozen,w.damage,t,when);
                    if(!rim || !rim->inside(t,pos.x,pos.y)) {
                        swimmerPocket=t;
                        w.frozen.erase(t);
                        dirty=true;
                        ++iceGeneration;
                    }
                }
            }
        }
        rescueOnEntry=false;
        keepOccupiedOpen(space,w);
        if(crowdSplits.release(std::chrono::duration<double>(now.time_since_epoch()).count())) dirty=true;
        if(dirty || t!=previous || now>=refresh) {
            bool restart=dirty || t!=previous || nextPatch>=wanted.size();
            double when=hour();
            DamageMap snapshot;
            std::vector<Refrozen> refrozeNow;
            {
                std::scoped_lock guard(damageMutex);
                refrozeNow=noteRefrozen(id,w,when);
                std::erase_if(w.damage,[&](auto const& item) { const auto d=item.second; return d.until<=when && residual(d,when)<=0.f; });
                snapshot=w.damage;
            }
            markLive(refrozeNow);
            const bool fresh=wanted.empty() && live.empty() && pending.empty();
            if(crowdSplits.empty()) wanted=cover(w.frozen,snapshot,t,when,w.waterRefs,splitPatches,frontSplits,desired);
            else wanted=cover(w.frozen,snapshot,t,when,w.waterRefs,crowdSplits.with(splitPatches),frontSplits,desired);
            if(fresh && !wanted.empty() && distance_to(wanted.front(),t)<=7) {
                primeUntil=now+std::chrono::seconds(8);
                primeTimer(true);
            }
            desired.clear();
            desired.insert(wanted.begin(),wanted.end());
            std::erase_if(pending,[&](const auto& item) {
                const auto& p=item.first;
                const auto& a=item.second.ref;
                const auto* rim=p.size==1?lake_holes::select(id,w.frozen,snapshot,p.first,when):nullptr;
                const bool scar=crackedBase && p.size==1 && cracked(snapshot,p.first,when);
                const auto* edge=p.size==1?lake_edges::find(id,p.first):nullptr;
                if(item.second.underfoot) {
                    // The walker that broke it must still stand on that tile.
                    const auto walkerRef=item.second.underfoot->actor.get();
                    const auto at=walkerRef ? walkerRef->GetPosition() : RE::NiPoint3{};
                    const Tile there=walkerRef ? Tile{axis(at.x),axis(at.y)} : Tile{};
                    if(walkerRef && there==p.first && w.frozen.contains(there) && !open(snapshot,there,when) &&
                       byRef.contains(item.second.underfoot->support)) return false;
                } else if(desired.contains(p) && rim==a.rim && scar==a.cracked && edge==a.edge) return false;
                ++streamStats.cancelled;
                cancel(item.second);
                return true;
            });
            std::vector<Patch> remove;
            visualHandoff.clear();
            // A temporary loss of the parent or collision during streaming
            // must not spawn a duplicate. Keep the placement, but never use
            // it to release a neighbor until its support has returned.
            const auto frame=lake_draws::frame();
            Splits unavailable;
            for(auto& [p,a]:live) {
                auto ref=placed(a);
                if(!ref) { remove.push_back(p); continue; }
                // The paths only ask the ice again when it changes: a sheet
                // losing or getting back its collision is such a change.
                if(const bool bears=supported(ref,p,lake_shore::Use::path); bears==a.withoutCollision) {
                    a.withoutCollision=!bears;
                    ++iceGeneration;
                }
                if(supported(ref,p)) {
                    if(a.missing.watching) ++streamStats.recovered;
                    a.missing={};
                    continue;
                }
                unavailable.insert(p);
                if(a.missing.reached(queueIdle(ref->GetParentCell()),frame)) remove.push_back(p);
            }
            if(!remove.empty()) restart=true;
            for(auto p:remove) removePatch(p);
            for(const auto& [p,a]:live)
                if(!desired.contains(p) && mayRetire(p,wanted,snapshot,when,[&](Patch n){return live.contains(n) && !unavailable.contains(n);}))
                    visualHandoff.push_back(p);
            std::unordered_set<Tile,TileHash> ready;
            const Splits departing(visualHandoff.begin(),visualHandoff.end());
            for(const auto& [p,a]:live) if(!departing.contains(p) && !unavailable.contains(p))
                for(int y=0;y<p.size;++y) for(int x=0;x<p.size;++x) ready.insert({p.first.x+x,p.first.y+y});
            distant_ice::update(space,w.heights,w.frozen,snapshot,t,when,ready,w.waterRefs,w.banks);
            std::erase_if(recent,[&](auto const& entry){return now-entry.second.at>std::chrono::seconds(5);});
            std::erase_if(retry,[&](auto const& row){return row.second<=now;});
            previous=t; dirty=false;
            if(restart) {
                nextPatch=0;
                waitingForCell.clear();
            } else nextPatch=std::min(nextPatch,wanted.size());
            refresh=now+std::chrono::seconds(2);
        }
        std::erase_if(visualHandoff,[&](Patch p){
            if(!distant_ice::settled(p)) return false;
            const auto active=live.find(p);
            if(active==live.end()) return true;
            if(auto ref=placed(active->second); ref && (!queueIdle(ref->GetParentCell()) ||
                !cleanup.canDisable(lake_draws::frame()))) return false;
            // The visual handoff can span updates while the player travels.
            // Verify backing collision once more at the point of removal.
            {
                std::scoped_lock guard(damageMutex);
                if(!mayRetire(p,wanted,w.damage,hour(),readySupport)) return false;
            }
            removePatch(p);
            return true;
        });
        checkPending();
        streamed={};
        double when = hour();
        // Retry blocked cells on the next update, independently of failed
        // placements. Leave room for work in cells that are already loaded.
        auto revisit=std::min<std::size_t>(waitingForCell.size(),20);
        while((revisit || nextPatch<wanted.size()) && streamed.room() &&
              !lake_streaming::StartupBudget::reserve(priming,streamed.created,streamed.attempted)) {
            Patch p;
            if(revisit) {
                --revisit;
                p=waitingForCell.front();
                waitingForCell.pop_front();
                if(!desired.contains(p)) continue;
            } else p=wanted[nextPatch++];
            if(pending.contains(p) || retry.contains(p)) continue;
            bool scar=false;
            const lake_holes::Rim* rim=nullptr;
            if(p.size==1) {
                std::scoped_lock guard(damageMutex);
                rim=lake_holes::select(id,w.frozen,w.damage,p.first,when);
                scar=crackedBase && cracked(w.damage,p.first,when);
            }
            auto active=live.find(p);
            const auto* edge=p.size==1?lake_edges::find(id,p.first):nullptr;
            if(active!=live.end() && active->second.cracked==scar && active->second.rim==rim && active->second.edge==edge) continue;
            ++streamed.attempted;
            switch(spawn(p,w,space,scar,rim)) {
            case Placement::queued: ++streamed.created; break;
            case Placement::busy: waitingForCell.push_back(p); break;
            case Placement::failed: retry[p]=now+std::chrono::seconds(3); break;
            }
        }
        updatePressure(pc,you,pos,now,[pc] {
            const float weight=lake_gear::equippedWeight(pc);
            return std::pair{lake_pressure::normalizedWeight(weight),weight};
        });
        updateCrowd(space,now);
        updateShore(space,now);
        lake_paths::sync(space,{!live.empty(),[t] {
            return lake_paths::localIceReady(wanted,[t](Patch p){ return distance_to(p,t); },[](Patch p){
                const auto sheet=live.find(p);
                return sheet!=live.end() && supported(placed(sheet->second),p,lake_shore::Use::path);
            });
        },[](float x,float y){ return shoreSurface<lake_shore::Use::path>(x,y); },[](float x,float y) {
            const Tile at{axis(x),axis(y)};
            const auto sheet=live.find({at,1});
            return sheet!=live.end() && sheet->second.rim && sheet->second.rim->inside(at,x,y);
        },[](float minX,float minY,float maxX,float maxY) {
            // A broken triangle can span the world; no navmesh triangle of a
            // lake spans more than a few tiles.
            constexpr int most=64;
            std::vector<std::vector<lake_paths::Corner>> out;
            const int x0=axis(minX), y0=axis(minY), x1=std::min(axis(maxX),x0+most), y1=std::min(axis(maxY),y0+most);
            for(int ty=y0;ty<=y1;++ty) for(int tx=x0;tx<=x1;++tx) {
                const auto sheet=live.find({Tile{tx,ty},1});
                if(sheet==live.end() || !sheet->second.rim) continue;
                auto& outline=out.emplace_back();
                for(const auto& at:sheet->second.rim->aperture) outline.push_back({(tx+at.x)*spacing,(ty+at.y)*spacing,0.f});
            }
            return out;
        },std::ranges::any_of(live,[](const auto& entry){return entry.second.rim!=nullptr;})},iceGeneration);
    }
    void CALLBACK queueTick(PTP_CALLBACK_INSTANCE,void*,PTP_TIMER) {
        const auto epoch=generation.load();
        if(!running || queued.exchange(true)) return;
        auto* tasks=SKSE::GetTaskInterface();
        if(!tasks) { queued=false; return; }
        tasks->AddTask([epoch]{
            queued=false;
            if(running && epoch==generation.load())update();
        });
    }
    void save(SKSE::SerializationInterface* s) {
        std::scoped_lock guard(damageMutex);
        if(!s->OpenRecord(record,2)) return;
        for(const auto& [id,w]:worlds) for(const auto& [t,d]:w.damage) {
            SavedV2 row{{id,t.x,t.y,d.stress,d.at,d.until}};
            packDamage(row,d);
            if(!s->WriteRecordData(row)) return;
        }
        if(!basins.empty() && s->OpenRecord(seasonalRecord,1)) {
            for(const auto& [number,b]:basins) {
                if(b.thermal.lastHour<0) continue;
                auto visible=b.world==currentWorld && b.visible ? *b.visible : lake_season::Mask{257,257};
                const auto front=b.thermal.front;
                const SavedSeason row{front.shore,front.center,b.thermal.lastHour,number,visible.shore,visible.center};
                if(!s->WriteRecordData(row)) return;
            }
        }
    }
    void revert(SKSE::SerializationInterface*) {
        std::scoped_lock guard(damageMutex);
        for(auto& [id,w]:worlds) { w.damage.clear(); w.refrozen.clear(); }
        for(auto& [number,b]:basins) { b.thermal={}; b.visible.reset(); b.applied=false; }
        sampledHour=-1; lastLocalBasin=0; legacyExterior=false;
    }
    void load(SKSE::SerializationInterface* s) {
        revert(s);
        std::scoped_lock guard(damageMutex);
        std::uint32_t type,version,len;
        bool previousFormat=false, hasSeasons=false;
        while(s->GetNextRecordInfo(type,version,len)) {
            if(type==seasonalRecord) {
                hasSeasons=true;
                if(version!=1 || len%sizeof(SavedSeason) || len/sizeof(SavedSeason)>100000) continue;
                for(unsigned n=0;n<len/sizeof(SavedSeason);++n) {
                    SavedSeason row;
                    if(s->ReadRecordData(row)!=sizeof(row)) break;
                    const lake_season::Front front{row.shore,row.center};
                    const lake_season::Mask visible{row.visibleShore,row.visibleCenter};
                    auto it=basins.find(row.basin);
                    if(it==basins.end() || !front.valid() || !std::isfinite(row.hour) || row.hour<0) continue;
                    it->second.thermal={front,row.hour};
                    if(visible.valid()) it->second.visible=visible;
                }
                continue;
            }
            if(type!=record || (version!=1 && version!=2)) continue;
            previousFormat=true;
            const auto size=version==1 ? sizeof(Saved) : sizeof(SavedV2);
            if(len%size || len>size*1000000u) continue;
            for(unsigned n=0;n<len/size;++n) {
                // The first record format has no impact coordinate. An open hole
                // becomes a centered fracture with the original expiry.
                SavedV2 restored{};
                if(s->ReadRecordData(&restored,static_cast<std::uint32_t>(size))!=size) break;
                const auto& row=restored.base;
                RE::FormID id{};
                if(!s->ResolveFormID(row.world,id) || !worlds.contains(id) || !valid(row) ||
                   restored.bin>8 || restored.style>1) continue;
                Tile t{row.x,row.y};
                if(worlds.at(id).heights.contains(t)) worlds.at(id).damage[t]=restoreDamage(restored);
            }
        }
        // Saves without basin records displayed fully frozen lakes.
        // Preserve that surface until the lake leaves view.
        legacyExterior=previousFormat && !hasSeasons;
    }
    bool otherLakeRuntime() {
        // GetPluginInfo was appended to the SKSE interface in 2.0.18.
        const bool canQueryPluginInfo=loader->SKSEVersion()>=REL::Version(2,0,18,0).pack();
        return GetModuleHandleW(L"SnowrimLakes.dll") || GetModuleHandleW(L"IceNG.dll") ||
               (canQueryPluginInfo && (loader->GetPluginInfo("Snowrim Lakes") || loader->GetPluginInfo("Ice NG")));
    }
    void message(SKSE::MessagingInterface::Message* m) {
        using MI=SKSE::MessagingInterface;
#ifdef FROZEN_LAKES_ICE_SHADER
        if(m->type==MI::kPostPostLoad) {
            if(!otherLakeRuntime() && !GetModuleHandleW(L"CommunityShaders.dll")) Ice::InstallHooks();
            return;
        }
#endif
        if(m->type!=MI::kDataLoaded && !ownsSurfaces) return;
        switch(m->type) {
        case MI::kDataLoaded: {
            if(otherLakeRuntime()) {
                spdlog::info("Another installed lake runtime owns ice in this session; Frozen Lakes is inactive.");
                return;
            }
#ifdef FROZEN_LAKES_ICE_SHADER
            // Open Shaders draws this ice itself (its Frozen Water feature); it and Community Shaders replace the game shaders the ice is drawn with
            if(!GetModuleHandleW(L"CommunityShaders.dll")) Ice::Install();
            else spdlog::info("Community Shaders or Open Shaders is loaded; the ice shader of Frozen Lakes stands down.");
#endif
            loadMap();
            if(!tileBase || worlds.empty()) return;
            lake_settings::init();
            lake_appearance::update();
#ifdef FROZEN_LAKES_ICE_SHADER
            { const auto tuning=lake_settings::snapshot();
              Ice::SetTint(tuning.brightness*tuning.red,tuning.brightness*tuning.green,tuning.brightness*tuning.blue); }
#endif
            lake_providers::init();
            ownsSurfaces=true;
            auto* s=SKSE::GetSerializationInterface();
            s->SetUniqueID(saveID); s->SetSaveCallback(save); s->SetLoadCallback(load); s->SetRevertCallback(revert);
#ifdef FROZEN_LAKES_VR_ONLY
            // The desktop SSR-mask flag has no established stereo equivalent.
            if constexpr (!lake_build::vr) lake_lighting::install();
#else
            lake_lighting::install();
#endif
            SpellContact<RE::FlameProjectile>::install();
            SpellContact<RE::ConeProjectile>::install();
            SpellContact<RE::BeamProjectile>::install();
            SpellContact<RE::MissileProjectile>::install();
            SpellContact<RE::GrenadeProjectile>::install();
            SpellContact<RE::BarrierProjectile>::install();
            RE::ScriptEventSourceHolder::GetSingleton()->AddEventSink<RE::TESHitEvent>(&inputs);
            MeleeFrame::install();
            ArrowContact::install();
            ShockRune::install();
            if(auto* actions=SKSE::GetActionEventSource()) actions->AddEventSink(&inputs);
            lake_paths::install();
            timer=CreateThreadpoolTimer(queueTick,nullptr,nullptr);
            if(timer) {
                LARGE_INTEGER due{}; due.QuadPart=-2500000;
                FILETIME delay{due.LowPart,static_cast<DWORD>(due.HighPart)};
                // Direct exterior starts can bypass the normal new-game message.
                // update() waits for an actual playable world before streaming.
                running=true;
                SetThreadpoolTimer(timer,&delay,160,30);
            }
            break;
        }
        case MI::kPreLoadGame: lake_paths::restoreAll("a load",true); running=false; ++generation; clearLive(false); break;
        case MI::kNewGame: lake_paths::restoreAll("a new game",true); ++generation; clearLive(false); revert(nullptr); lake_paths::reopen(); running=true; break;
        case MI::kPostLoadGame: lake_paths::reopen(); running=m->data!=nullptr; dirty=true; break;
        }
    }
}
namespace {
#ifdef FROZEN_LAKES_VR_ONLY
    constexpr REL::Version pluginVersion{1,0,6,0};
#else
    constexpr REL::Version pluginVersion{1,0,5,0};
#endif
    bool accepts(const SKSE::QueryInterface* skse) {
#ifdef FROZEN_LAKES_VR_ONLY
        return skse && lake_runtime::supportsVR(lake_runtime::components(skse->RuntimeVersion()),skse->IsEditor());
#else
        return skse && lake_runtime::supports(lake_runtime::components(skse->RuntimeVersion()),skse->IsEditor());
#endif
    }
}
SKSEPluginVersion = [] {
    SKSE::PluginVersionData v{};
    v.PluginVersion(pluginVersion); v.PluginName("Frozen Lakes"); v.AuthorName("Ckw25");
    // Select SKSE's explicit-runtime protocol. 2.1.x rejects the post-629
    // struct bit; 2.2.x rejects the address-independent path without it.
    // CommonLib loads the matching Address Library at SKSE::Init in both cases.
#ifdef FROZEN_LAKES_VR_ONLY
    if constexpr (lake_build::vr) {
        for(std::size_t i=0;i<lake_runtime::vrHosts.size();++i) {
            const auto& h=lake_runtime::vrHosts[i];
            v.compatibleVersions[i]=REL::Version(h[0],h[1],h[2],h[3]).pack();
        }
        return v;
    }
#endif
    static_assert(lake_runtime::aeHosts.size()<std::size(v.compatibleVersions));
    for(std::size_t i=0;i<lake_runtime::aeHosts.size();++i) {
        const auto& h=lake_runtime::aeHosts[i];
        v.compatibleVersions[i]=REL::Version(h[0],h[1],h[2],h[3]).pack();
    }
    return v;
}();
SKSE_EXPORT bool SKSEPlugin_Query(const SKSE::QueryInterface* skse,SKSE::PluginInfo* info) {
    if(!info) return false;
    info->infoVersion=SKSE::PluginInfo::kVersion;
    info->name="Frozen Lakes";
    info->version=pluginVersion.pack();
    return accepts(skse);
}
SKSEPluginLoad(const SKSE::LoadInterface* skse) {
    if(!accepts(skse)) return false;
    const auto host=skse->RuntimeVersion();
    const auto executable=REL::Module::get().version();
#ifdef FROZEN_LAKES_VR_ONLY
    if(!lake_runtime::matchesVRExecutable(lake_runtime::components(host),lake_runtime::components(executable))) return false;
#else
    if(!lake_runtime::matchesExecutable(lake_runtime::components(host),lake_runtime::components(executable))) return false;
#endif
    SKSE::Init(skse);
    loader=skse;
    try {
        if(auto dir=SKSE::log::log_directory()) {
            auto sink=std::make_shared<spdlog::sinks::basic_file_sink_mt>((*dir/"FrozenLakes.log").string(),true);
            auto logger=std::make_shared<spdlog::logger>("FrozenLakes",sink);
            logger->flush_on(spdlog::level::info); spdlog::set_default_logger(logger);
        }
        auto* m=SKSE::GetMessagingInterface();
        spdlog::info("Frozen Lakes {} on SKSE host {}, executable {}",pluginVersion.string("."),host.string("."),executable.string("."));
        if(!m || !SKSE::GetSerializationInterface() || !SKSE::GetTaskInterface()) return false;
        return m->RegisterListener(message);
    } catch(const std::exception& e) {
        spdlog::error("Initialization: {}",e.what()); return false;
    }
}
