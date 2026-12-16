// Distant ice is scene geometry only. Walkable surfaces and real water remain
// owned by the near streamer and Skyrim respectively. All entry points run on
// the game thread; no reference, collision body, or save record is created here.
#include "DistantIce.h"
#include "DistantHandoff.h"
#include "LakeDraws.h"
#include "LakeWater.h"
#include "LakeUV.h"
#include "LakeAppearance.h"
#include "LakeEdges.h"
#include "LakeHoles.h"
#include <RE/Skyrim.h>
#include <RE/B/BSModelDB.h>
#include <RE/N/NiCloningProcess.h>
#include <cctype>
#include <format>
#include <map>
#include <spdlog/spdlog.h>

namespace distant_ice {
namespace {
using namespace Lake;
constexpr int span = 16;
constexpr int farLimit = 300;
constexpr int interactiveRange = 6;
struct Draw {
    Patch patch;
    bool baked;
    const lake_holes::Rim* rim{};
    const lake_edges::Edge* edge{};
    auto operator<=>(const Draw&) const = default;
};
struct Command { Draw draw; float height; };
using Layer=ChunkHandoff<Draw,RE::NiPointer<RE::NiAVObject>>;
std::map<Tile, std::vector<Tile>> chunks;
std::map<Tile,Layer> layers;
std::unordered_set<Tile,TileHash> missing;
std::vector<Command> work;
size_t cursor = 0;
RE::TESWorldSpace* current = nullptr;
RE::NiPointer<RE::NiNode> group;
RE::NiPointer<RE::BSTriShape> square;
std::string folder;
bool reportedHandoff=false;

RE::BSTriShape* firstGeometry(RE::NiAVObject* object) {
    if (!object) return nullptr;
    if (auto* shape = object->AsTriShape()) return shape;
    if (auto* node = object->AsNode())
        for (auto const& child : node->GetChildren())
            if (auto* result = firstGeometry(child.get())) return result;
    return nullptr;
}

RE::NiPointer<RE::BSTriShape> templateMesh(const std::string& path) {
    RE::BSModelDB::DBTraits::ArgsType args{};
    args.postProcess = false;
    RE::NiPointer<RE::NiNode> root;
    if (RE::BSModelDB::Demand(path.c_str(), root, args) != RE::BSResource::ErrorCode::kNone)
        return {};
    auto* shape = firstGeometry(root.get());
    // The walkable asset's collision belongs to its root. Clone only the
    // renderable leaf and explicitly reject a mesh with collision on that leaf.
    return shape && !shape->GetCollisionObject() ? RE::NiPointer<RE::BSTriShape>(shape) : nullptr;
}

void align(RE::NiNode* parent) {
    group->local = parent->world.Invert();
    RE::NiUpdateData data{};
    group->Update(data);
}

void split(const Heights& visible, Patch p, std::map<Draw,float>& next) {
    const auto base = visible.find(p.first);
    bool solid = base != visible.end();
    for (int y=0; solid && y<p.size; ++y) {
        for (int x=0; x<p.size; ++x) {
            const auto entry = visible.find({p.first.x+x,p.first.y+y});
            if (entry == visible.end() || std::abs(entry->second-base->second) > .1f) {
                solid = false;
                break;
            }
        }
    }
    if (solid) {
        next.emplace(Draw{p,false},base->second);
    } else if (p.size > 1) {
        const int half=p.size/2;
        for (int y=0; y<2; ++y)
            for (int x=0; x<2; ++x)
                split(visible,{{p.first.x+x*half,p.first.y+y*half},half},next);
    }
}
}  // namespace

namespace {
bool submitted(const RE::BSLightingShaderProperty& prop) {
    return prop.renderPassList.head || prop.debugRenderPassList.head || prop.depthPass ||
           prop.shadowMapOrMaskPasses.head || prop.occlusionPasses.head ||
           prop.volumetricShadowUtilityPasses.head ||
           std::ranges::any_of(prop.arrayQueue,[](const auto& passes){return passes.head!=nullptr;});
}
void map_uv(RE::BSTriShape* shape,RE::NiPoint2 offset,RE::NiPoint2 scale,bool clampEdges,bool placed) {
    auto& data=shape->GetGeometryRuntimeData();
    auto* original=shape->lightingShaderProp_cast();
    if(!original || !original->material) return;
    // A placed shape may already own queued lighting and shadow passes.
    // Keep the registered property alive, and never edit a shared property.
    if(placed && (original->GetRefCount()!=1 || submitted(*original))) {
        static const bool logged=(spdlog::info("Shared or submitted ice material retained with its existing UVs"),true);
        (void)logged;
        return;
    }
    std::unique_ptr<RE::BSShaderMaterial> material(original->material->Create());
    if(!material) return;
    material->CopyMembers(original->material);
    for(int i=0;i<2;++i) {
        material->texCoordScale[i]=scale;
        material->texCoordOffset[i]=offset;
    }
    // Clamp S and T on the transparent border: a scar near one tile edge
    // must not wrap over to the opposite side of that same sheet.
    if(clampEdges) static_cast<RE::BSLightingShaderMaterialBase*>(material.get())->textureClampMode=0;
    if(placed) {
        original->SetMaterial(material.get(),true);
        static const bool logged=(spdlog::info("Applied lake UVs without replacing the placed shader property"),true);
        (void)logged;
        return;
    }
    // Distant clones have not been attached or submitted to the renderer.
    RE::NiPointer<RE::BSLightingShaderProperty> mapped(RE::BSLightingShaderProperty::Create());
    if(!mapped) return;
    mapped->CopyMembers(original);
    mapped->SetMaterial(material.get(),true);
    data.shaderProperty=mapped;
    mapped->SetupGeometry(shape);
    mapped->FinishSetupGeometry(shape);
}
}

static void project(RE::NiAVObject* root,Lake::Patch patch,std::optional<Lake::CrackPoint> crack,bool placed) {
    if(!root) return;
    const int x=patch.first.x, y=-patch.first.y-patch.size;
    const double u=lake_uv::coordinate(x,lake_uv::uSeed);
    const double v=lake_uv::coordinate(y,lake_uv::vSeed);
    const RE::NiPoint2 offset{float(u-std::floor(u)),float(v-std::floor(v))};
    const RE::NiPoint2 scale{float(lake_uv::coordinate(x+patch.size,lake_uv::uSeed)-u),
                             float(lake_uv::coordinate(y+patch.size,lake_uv::vSeed)-v)};
    const auto mapShapes=[&](auto&& visit,RE::NiAVObject* object)->void {
        if(!object) return;
        if(auto* shape=object->AsTriShape()) {
            // Only the fracture decal in our templates has an alpha property.
            // Skyrim can wrap both leaves inside one node on a placed reference.
            if(shape->GetGeometryRuntimeData().alphaProperty) {
                if(crack && patch.size==1) {
                    const RE::NiPoint2 at{.5f-crack->u/255.f,.5f-crack->v/255.f};
                    map_uv(shape,at,{1.f,1.f},true,placed);
                }
            } else {
                lake_appearance::observe(shape);
                map_uv(shape,offset,scale,false,placed);
            }
        } else if(auto* node=object->AsNode()) {
            for(const auto& child:node->GetChildren()) visit(visit,child.get());
        }
    };
    mapShapes(mapShapes,root);
}

void map_surface(RE::NiAVObject* root,Lake::Patch patch,std::optional<Lake::CrackPoint> crack) {
    project(root,patch,crack,true);
}

void reset() {
    // A worldspace change can detach the group before our next tick.
    lake_draws::retain(group.get());
    if (group && group->parent) group->parent->DetachChild(group.get());
    layers.clear();
    work.clear();
    chunks.clear();
    missing.clear();
    group.reset();
    square.reset();
    current=nullptr;
    reportedHandoff=false;
    cursor=0;
}

namespace {

Tile chunkOf(Patch p) { return {floor_multiple(p.first.x,span),floor_multiple(p.first.y,span)}; }

void commit(Layer& layer) {
    const auto before=layer.visible.size(), replacements=layer.staged.size();
    if(layer.commit([](const auto& shape){group->AttachChild(shape.get(),true);},
                 [](const auto& shape){
                     lake_draws::retain(shape.get());
                     group->DetachChild(shape.get());
                 }) &&
       before && replacements>6 && !reportedHandoff) {
        spdlog::info("Distant lake handoff completed with {} old draws retained while {} replacements were prepared",before,replacements);
        reportedHandoff=true;
    }
}
RE::NiPointer<RE::NiAVObject> makeShape(const Command& command) {
    const auto& [draw,h]=command;
    const auto p=draw.patch;
    RE::NiPointer<RE::BSTriShape> model;
    if (draw.baked) {
        const auto path=std::format("meshes\\Snowrim\\Lakes\\Distant\\{}\\{}_{}.nif",
                                    folder,p.first.x/span,p.first.y/span);
        model=templateMesh(path);
        if (!model) return {};
    } else if (draw.rim) {
        model=templateMesh(draw.rim->path);
    } else if (draw.edge) {
        model=templateMesh(draw.edge->path);
    } else {
        if (!square) square=templateMesh("meshes\\Snowrim\\Lakes\\lake_clear.nif");
        model=square;
    }
    if (!model) return {};
    RE::NiCloningProcess context;
    RE::NiPointer<RE::NiObject> object(model->CreateClone(context));
    auto* shape=object ? object->AsTriShape() : nullptr;
    if (!shape || shape->GetCollisionObject()) return {};
    if (draw.baked) {
        lake_appearance::observe(shape);
        shape->local.translate={p.first.x*spacing,p.first.y*spacing,0.0f};
        shape->local.scale=1.0f;
    } else {
        shape->local.translate={center(p.first.x,p.size),center(p.first.y,p.size),origin_z(h,p.size)};
        shape->local.scale=.5f*p.size;
        project(shape,p,{},false);
    }
    return RE::NiPointer<RE::NiAVObject>(shape);
}
void prepare(Layer& layer,const Command& command) {
    if(auto shape=makeShape(command)) {
        layer.stage(command.draw,Layer::Mesh{std::move(shape),command.height});
    } else if(command.draw.baked) {
        missing.insert(command.draw.patch.first);
    } else {
        // A missing optional rim or bank leaves water here. The next refresh
        // retries it; no solid substitute should cover an opening.
        layer.skip(command.draw);
    }
    // Missing baked assets switch to clipped geometry on the next refresh.
}
}  // namespace

void update(RE::TESWorldSpace* world, const Lake::Heights& heights,const Lake::Heights& frozen,
            const Lake::DamageMap& damage, Lake::Tile player, double hour,
            const std::unordered_set<Lake::Tile,Lake::TileHash>& ready,
            const std::unordered_map<Lake::Tile,std::uint32_t,Lake::TileHash>& placedWater,
            const lake_season::BankCorners& banks) {
    if(frozen.empty()) { if(current) reset(); return; }
    auto* tes=RE::TES::GetSingleton();
    if (!world || !tes || !tes->objRoot) { reset(); return; }
    if (world!=current || !group || group->parent!=tes->objRoot) {
        reset();
        const auto* file=world->GetFile(0);
        if (!file) return;
        folder=std::format("{}_{:x}",file->GetFilename(),world->GetLocalFormID());
        std::ranges::transform(folder,folder.begin(),[](unsigned char c){ return static_cast<char>(std::tolower(c)); });
        current=world;
        for (const auto& [t,z] : heights)
            if(!banks.contains(t))
                chunks[{Lake::floor_multiple(t.x,span),Lake::floor_multiple(t.y,span)}].push_back(t);
        group=RE::NiPointer<RE::NiNode>(RE::NiNode::Create());
        if (!group) return;
        group->name="Frozen Lakes distant ice";
        tes->objRoot->AttachChild(group.get(),true);
    }
    std::map<Draw,float> next;
    std::map<std::pair<int,int>, RE::TESObjectCELL*> cells;
    const auto waterAt=[&](Tile t,int distance)->std::optional<float> {
        const float original=heights.at(t);
        if(distance>Lake::radius+12) return original;
        const RE::NiPoint3 pos{t.x*spacing,t.y*spacing,original};
        const auto key=std::pair{int(std::floor(pos.x/4096.f)),int(std::floor(pos.y/4096.f))};
        auto [it,inserted]=cells.try_emplace(key,nullptr);
        if(inserted) it->second=tes->GetCell(pos);
        auto* cell=it->second;
        if(!cell || !cell->IsAttached()) return original;
        auto live=liveWater(tes,cell,world,pos,t,placedWater);
        if(!live || !visibleLakeTerrain(*live,[&](float dx,float dy,float& z) {
            return tes->GetLandHeight(pos+RE::NiPoint3{dx,dy,0},z);
        })) return {};
        return live;
    };
    // Supplemental bank pieces are absent from the baked NIF. Keep them
    // separate so they cannot replace or change the baked chunk footprint.
    for(const auto& [tile,bank]:banks) {
        const auto distance=distance_to({tile,1},player);
        if(distance<interactiveRange || distance>farLimit || ready.contains(tile) || !frozen.contains(tile)) continue;
        const auto water=waterAt(tile,distance);
        if(!water) continue;
        const auto* rim=lake_holes::select(world->GetFormID(),frozen,damage,tile,hour);
        const auto* edge=rim?nullptr:lake_edges::front(world->GetFormID(),tile);
        next.emplace(Draw{{tile,1},false,rim,edge},*water);
    }
    for (const auto& [origin,tiles] : chunks) {
        const Patch chunk{origin,span};
        if (distance_to(chunk,player)>farLimit) continue;
        Heights visible;
        bool adjusted=false;
        for (const auto t : tiles) {
            const int distance=distance_to({t,1},player);
            if (ready.contains(t) || distance<interactiveRange || !frozen.contains(t)) continue;
            const auto level=waterAt(t,distance);
            if(!level) continue;
            const float water=*level;
            adjusted |= std::abs(water-heights.at(t))>.1f;
            if(const auto* rim=lake_holes::select(world->GetFormID(),frozen,damage,t,hour)) {
                next.emplace(Draw{{t,1},false,rim},water);
            } else if(const auto* edge=lake_edges::front(world->GetFormID(),t)) {
                // A partially covered cell is never part of the baked full-lake
                // chunk, even when every cell in that chunk still contains ice.
                next.emplace(Draw{{t,1},false,nullptr,edge},water);
            } else visible.emplace(t,water);
        }
        if (visible.empty()) continue;
        if (visible.size()==tiles.size() && !adjusted && !missing.contains(origin))
            next.emplace(Draw{chunk,true},0.0f);
        else {
            for(auto it=visible.begin();it!=visible.end();) {
                if(const auto* edge=lake_edges::outlet(world->GetFormID(),it->first)) {
                    next.emplace(Draw{{it->first,1},false,nullptr,edge},it->second);
                    it=visible.erase(it);
                } else ++it;
            }
            split(visible,chunk,next);
        }
    }
    std::map<Tile,Layer::Plan> plans;
    for(const auto& [draw,z]:next) plans[chunkOf(draw.patch)].emplace(draw,z);
    for(const auto& [origin,plan]:plans) layers.try_emplace(origin);
    work.clear();
    cursor=0;
    for(auto it=layers.begin();it!=layers.end();) {
        const auto origin=it->first;
        auto& layer=it->second;
        auto found=plans.find(origin);
        layer.plan(found==plans.end() ? Layer::Plan{} : std::move(found->second));
        if(!layer.settled) {
            // If a newly opened hole intersects an old solid mesh, swap the
            // affected chunk now so neither old geometry nor a frame of water
            // over the rest of the chunk outlives the actual break.
            bool urgent=false;
            for(const auto& [tile,state]:damage) {
                if(state.until<=hour || chunkOf({tile,1})!=origin) continue;
                const auto* rim=lake_holes::select(world->GetFormID(),frozen,damage,tile,hour);
                for(const auto& [draw,mesh]:layer.visible)
                    if(covers(draw.patch,tile) && (!rim || draw.rim!=rim)) { urgent=true; break; }
                if(urgent) break;
            }
            std::vector<Command> additions;
            for(const auto& [draw,z]:layer.wanted)
                if(layer.needs(draw,z)) additions.push_back({draw,z});
            if(urgent) {
                for(const auto& command:additions) prepare(layer,command);
            } else work.insert(work.end(), additions.begin(),additions.end());
            commit(layer);
        }
        if(layer.settled && layer.visible.empty()) it=layers.erase(it);
        else ++it;
    }
    align(tes->objRoot);
    std::stable_sort(work.begin(),work.end(),[player](const Command& a,const Command& b) {
        const auto da=distance_to({chunkOf(a.draw.patch),span},player);
        const auto db=distance_to({chunkOf(b.draw.patch),span},player);
        return da!=db ? da<db : chunkOf(a.draw.patch)<chunkOf(b.draw.patch);
    });
}

bool settled(Lake::Patch p) {
    const auto it=layers.find(chunkOf(p));
    return it==layers.end() || it->second.settled;
}

bool hidden(const lake_season::Bounds& bounds) {
    return std::ranges::none_of(layers,[&](const auto& entry) {
        return bounds.overlaps({entry.first,span});
    });
}

void pump() {
    if(!group || !group->parent || cursor>=work.size()) return;
    const size_t end=std::min(work.size(),cursor+6);
    for(;cursor<end;++cursor) {
        const auto& command=work[cursor];
        auto& layer=layers.at(chunkOf(command.draw.patch));
        prepare(layer,command);
        commit(layer);
    }
    RE::NiUpdateData data{};
    group->Update(data);
}
}  // namespace distant_ice
