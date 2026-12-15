#pragma once
#include "LakeBuild.h"
#include "MeleeSweep.h"
#include <RE/Skyrim.h>
#include <d3d11.h>
#include <wrl/client.h>
#include <bit>
#include <vector>
#include <array>

namespace lake_melee {
using Point=RE::NiPoint3;
using Microsoft::WRL::ComPtr;
inline bool finite(Point p) { return std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z); }
#ifdef FROZEN_LAKES_VR_ONLY
inline RE::NiAVObject* playerTree(RE::PlayerCharacter* pc,bool first) {
    auto* tree=pc->Get3D(first);
    if(!tree) {
        const auto* tracking=pc->GetVRNodeData();
        if(tracking) tree=tracking->PlayerWorldNode.get();
    }
    return tree;
}
#endif
inline Held heldKind(const RE::TESForm* item) {
    if(!item) return Held::fist;
    if(auto* weapon=item->As<RE::TESObjectWEAP>()) {
        if(weapon->IsHandToHandMelee()) return Held::fist;
        if(weapon->IsTwoHandedAxe() || weapon->IsTwoHandedSword()) return Held::twoHand;
        if(weapon->IsMelee()) return Held::oneHand;
        if(weapon->IsBow()) return Held::bow;
        if(weapon->IsCrossbow()) return Held::crossbow;
        if(weapon->IsStaff()) return Held::staff;
    }
    if(auto* armor=item->As<RE::TESObjectARMO>(); armor && armor->IsShield()) return Held::shield;
    return Held::other;
}
inline bool exclude(const RE::NiAVObject* node) {
    if(!node || node->GetAppCulled()) return true;
    const char* name=node->name.c_str();
    if(!name) return false;
    if(_strnicmp(name,"scb",3)==0 || _strnicmp(name,"scabbard",8)==0 || _strnicmp(name,"sheath",6)==0) return true;
    for(auto* p=name;*p;++p) if(_strnicmp(p,"Blood",5)==0) {
        const auto* suffix=p+5;
        if(!*suffix || (*suffix>='0' && *suffix<='9') || _strnicmp(suffix,"FX",2)==0 ||
           _strnicmp(suffix,"Lighting",8)==0 || _strnicmp(suffix,"Effect",6)==0) return true;
    }
    return false;
}
// Track actual model vertices. They supply the axe head, the hammer's striking
// face or the rim of a shield without assuming a blade direction or reach.
struct Leaf {
    RE::NiPointer<RE::BSTriShape> shape;
    unsigned partitionIndex{};
    std::vector<Point> vertices;
    std::vector<SkinWeights> influences;
    ComPtr<ID3D11Buffer> stage;
    bool done{};
    void select(const std::uint8_t* bytes,unsigned count,unsigned stride,bool full,
                const RE::NiSkinPartition::Partition* part,unsigned skinOffset,unsigned boneCount,const std::uint16_t* vertexMap) {
        std::array<float,26> scores; scores.fill(-INFINITY);
        std::array<Point,26> selected{};
        std::array<unsigned,26> rows{};
        const auto eligible=vertexMap ? part->vertices : count;
        for(unsigned v=0;v<eligible;++v) {
            const auto i=vertexMap ? vertexMap[v] : v;
            if(i>=count) continue;
            Point p;
            if(full) std::memcpy(&p,bytes+i*stride,sizeof(p));
            else {
                std::uint16_t xyz[3];
                std::memcpy(xyz,bytes+i*stride,sizeof(xyz));
                p={halfValue(xyz[0]),halfValue(xyz[1]),halfValue(xyz[2])};
            }
            if(!finite(p)) continue;
            int at=0;
            for(int x=-1;x<=1;++x) for(int y=-1;y<=1;++y) for(int z=-1;z<=1;++z) {
                if(!x && !y && !z) continue;
                const float score=p.x*x+p.y*y+p.z*z;
                if(score>scores[at]) { scores[at]=score; selected[at]=p; rows[at]=i; }
                ++at;
            }
        }
        for(unsigned i=0;i<selected.size();++i) if(std::isfinite(scores[i]) &&
            std::ranges::none_of(vertices,[&](Point v){return v.GetSquaredDistance(selected[i])<.04f;})) {
            if(part) {
                const auto* row=bytes+rows[i]*stride+skinOffset;
                std::array<std::uint16_t,4> packed; std::memcpy(packed.data(),row,8);
                auto influence=weights(packed,row+8,part->bones,part->numBones,boneCount);
                if(!influence) continue;
                influences.push_back(*influence);
            }
            vertices.push_back(selected[i]);
        }
    }
    void prepare() {
        if(done) return;
        auto& geometry=shape->GetGeometryRuntimeData();
        const auto* mesh=geometry.rendererData;
        unsigned count=shape->GetTrishapeRuntimeData().vertexCount,boneCount=0,globalCount=0;
        const RE::NiSkinPartition::Partition* part=nullptr;
        if(auto* skin=geometry.skinInstance.get()) {
            auto* partitions=skin->skinPartition.get();
            if(!partitions || !partitions->numPartitions || !partitions->partitions.data() || !skin->skinData) return;
            if(partitionIndex>=partitions->numPartitions) {done=true;return;}
            part=partitions->partitions.data()+partitionIndex;
            globalCount=partitions->vertexCount;
            if(part->vertices>globalCount || !part->bones) {done=true;return;}
            mesh=part->buffData; count=part->vertices; boneCount=skin->skinData->GetBoneCount();
        }
        if(!mesh) return;
        const auto packed=std::bit_cast<std::uint64_t>(mesh->vertexDesc);
        const unsigned stride=unsigned(packed&15)*4;
        const auto flags=mesh->vertexDesc.GetFlags();
        const bool full=fullPosition(packed);
        const unsigned skinOffset=mesh->vertexDesc.GetAttributeOffset(RE::BSGraphics::Vertex::VA_SKINNING);
        if(!count || !(flags&RE::BSGraphics::Vertex::VF_VERTEX) || stride<(full?12u:6u) ||
           (part && (!(flags&RE::BSGraphics::Vertex::VF_SKINNED) || !skinOffset || skinOffset+12>stride))) { done=true; return; }
        const std::uint16_t* vertexMap=nullptr;
        if(part && count!=globalCount) {
            // A custom part can have its own compact buffer or share a larger
            // buffer with other parts. Index only the rows in this palette.
            auto* buffer=reinterpret_cast<ID3D11Buffer*>(mesh->vertexBuffer);
            if(!buffer) return;
            D3D11_BUFFER_DESC desc{}; buffer->GetDesc(&desc);
            if(desc.ByteWidth==std::size_t(globalCount)*stride && part->vertexMap) {
                count=globalCount; vertexMap=part->vertexMap;
            } else if(desc.ByteWidth!=std::size_t(count)*stride) {done=true;return;}
        }
        if(mesh->rawVertexData) { select(mesh->rawVertexData,count,stride,full,part,skinOffset,boneCount,vertexMap); done=true; return; }
        // Some uploaded SSE meshes discard their CPU copy. Stage the equipped
        // mesh once, then poll on subsequent frames without stalling the GPU.
        auto* renderer=RE::BSGraphics::Renderer::GetSingleton();
        auto* buffer=reinterpret_cast<ID3D11Buffer*>(mesh->vertexBuffer);
        if(!renderer || !buffer) return;
        auto* lock=reinterpret_cast<CRITICAL_SECTION*>(&renderer->GetLock());
        if(!TryEnterCriticalSection(lock)) return;
        struct Unlock { CRITICAL_SECTION* p; ~Unlock(){LeaveCriticalSection(p);} } release{lock};
        ComPtr<ID3D11Device> device; buffer->GetDevice(&device);
        ComPtr<ID3D11DeviceContext> ctx; device->GetImmediateContext(&ctx);
        if(!stage) {
            D3D11_BUFFER_DESC desc{}; buffer->GetDesc(&desc);
            if(desc.ByteWidth<std::size_t(count)*stride || desc.ByteWidth>8u*1024*1024) {done=true;return;}
            desc.Usage=D3D11_USAGE_STAGING; desc.BindFlags=0; desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
            desc.MiscFlags=0; desc.StructureByteStride=0;
            if(FAILED(device->CreateBuffer(&desc,nullptr,&stage))) { done=true; return; }
            ctx->CopyResource(stage.Get(),buffer);
            return;
        }
        D3D11_MAPPED_SUBRESOURCE mapped{};
        const auto result=ctx->Map(stage.Get(),0,D3D11_MAP_READ,D3D11_MAP_FLAG_DO_NOT_WAIT,&mapped);
        if(result==DXGI_ERROR_WAS_STILL_DRAWING) return;
        if(SUCCEEDED(result)) {
            select(static_cast<const std::uint8_t*>(mapped.pData),count,stride,full,part,skinOffset,boneCount,vertexMap);
            ctx->Unmap(stage.Get(),0);
        }
        stage.Reset(); done=true;
    }
    void appendPose(std::vector<Point>& points) const {
        if(influences.empty()) {
            for(const auto& local:vertices) points.push_back(shape->world*local);
            return;
        }
        const auto* skin=shape->GetGeometryRuntimeData().skinInstance.get();
        if(!skin || !skin->skinData || (!skin->bones && !skin->boneWorldTransforms)) return;
        const auto start=points.size();
        for(std::size_t i=0;i<vertices.size();++i) {
            const auto position=skinPoint<Point>(influences[i],[&](unsigned b)->std::optional<Point>{
                if(b>=skin->skinData->GetBoneCount()) return {};
                const auto* pose=skin->boneWorldTransforms ? skin->boneWorldTransforms[b] : nullptr;
                if(!pose && skin->bones && skin->bones[b]) pose=&skin->bones[b]->world;
                if(!pose) return {};
                const auto inBone=skin->skinData->GetBoneDataSkinToBone(b)*vertices[i];
                return *pose*inBone;
            });
            if(!position) {points.resize(start);return;}
            points.push_back(*position);
        }
    }
};
struct Hand {
    RE::NiPointer<RE::NiAVObject> root;
    RE::NiPointer<RE::NiAVObject> grip;
    RE::FormID item{};
    std::vector<Leaf> leaves;
    std::array<RE::NiPointer<RE::NiAVObject>,6> joints;
    std::vector<Point> previous,now;
    std::uintptr_t layout{};
    void collect(RE::NiAVObject* object) {
        if(exclude(object) || leaves.size()>=64) return;
        if(auto* s=object->AsTriShape()) {
            const auto& prop=s->GetGeometryRuntimeData().shaderProperty;
            if(prop && prop->flags.any(RE::BSShaderProperty::EShaderPropertyFlag::kWeaponBlood)) return;
            const auto* skin=s->GetGeometryRuntimeData().skinInstance.get();
            const auto count=skin && skin->skinPartition ? std::max(1u,skin->skinPartition->numPartitions) : 1u;
            for(unsigned i=0;i<count && leaves.size()<64;++i) {
                Leaf leaf; leaf.shape.reset(s); leaf.partitionIndex=i; leaves.push_back(std::move(leaf));
            }
        }
        else if(auto* n=object->AsNode()) for(auto const& child:n->GetChildren()) if(child) collect(child.get());
    }
    bool pose(RE::PlayerCharacter* pc,bool first,RE::TESForm* held,bool left,bool bash) {
        auto* tree=FROZEN_LAKES_EDITION(pc->Get3D(first), playerTree(pc,first));
        const auto kind=heldKind(held);
        if(!tree || !physical(kind,bash)) {
            *this={}; return false;
        }
        static const RE::BSFixedString rightWeapon("WEAPON"),leftWeapon("SHIELD");
        static const RE::BSFixedString rightHand("NPC R Hand [RHnd]"),leftHand("NPC L Hand [LHnd]");
        auto* gripNode=tree->GetObjectByName(left?leftHand:rightHand);
        auto* anchor=tree->GetObjectByName(left?leftWeapon:rightWeapon);
#ifdef FROZEN_LAKES_VR_ONLY
        // Vanilla VR mounts drawn items beneath controller-specific nodes.
        // Tracked skeletal hands remain available on body/hand replacement rigs.
        if(auto* tracking=pc->GetVRNodeData()) {
            if(!gripNode) gripNode=left ? tracking->NPCLHnd.get() : tracking->NPCRHnd.get();
            if(!gripNode) gripNode=left ? tracking->LeftWandNode.get() : tracking->RightWandNode.get();
            if(!anchor) {
                if(kind==Held::shield) anchor=left ? tracking->LeftShieldOffsetNode.get() : tracking->RightShieldOffsetNode.get();
                else if(kind==Held::oneHand || kind==Held::twoHand)
                    anchor=left ? tracking->LeftMeleeWeaponOffsetNode.get() : tracking->RightMeleeWeaponOffsetNode.get();
                if(!anchor) anchor=left ? tracking->LeftWeaponOffsetNode.get() : tracking->RightWeaponOffsetNode.get();
            }
        }
#endif
        auto* object=kind==Held::fist ? gripNode : anchor;
        const auto& biped=pc->GetBiped(first);
        if(kind!=Held::fist && biped) {
            // Match the worn form and its drawn attachment. Modded rigs can put
            // the clone directly under a hand instead of WEAPON or SHIELD.
            bool listed=false;
            auto mounted=[&](RE::NiAVObject* mount,RE::NiAVObject* palm,RE::NiAVObject* forearm=nullptr) -> RE::NiAVObject* {
                for(const auto& part:biped->objects) {
                    if(part.item!=held || !part.partClone) continue;
                    listed=true;
                    for(auto* p=part.partClone.get();p;p=p->parent)
                        if(p==mount || p==palm || p==forearm) return part.partClone.get();
                }
                return nullptr;
            };
            static const RE::BSFixedString leftForearm("NPC L Forearm [LLar]");
            if(auto* clone=mounted(anchor,gripNode,kind==Held::shield ? tree->GetObjectByName(leftForearm) : nullptr)) object=clone;
            else if(kind==Held::bow || kind==Held::crossbow) {
                auto* oppositeGrip=tree->GetObjectByName(left?rightHand:leftHand);
                auto* opposite=mounted(tree->GetObjectByName(left?rightWeapon:leftWeapon),oppositeGrip);
                if(opposite) {object=opposite;gripNode=oppositeGrip;}
                else if(listed) object=nullptr;
            } else if(listed) object=nullptr;
        }
        if(!object || !gripNode) { *this={};return false; }
        const auto id=held?held->GetFormID():0;
        if(root.get()!=object || grip.get()!=gripNode || item!=id) {
            *this={}; root.reset(object); grip.reset(gripNode); item=id;
            if(kind!=Held::fist) collect(object);
            else {
                joints[0].reset(gripNode);
                for(int finger=0;finger<5;++finger) {
                    const auto name=std::format("NPC {} Finger{}2 [{}F{}2]",left?'L':'R',finger,left?'L':'R',finger);
                    joints[finger+1].reset(gripNode->GetObjectByName(RE::BSFixedString(name)));
                }
            }
        }
        const auto priorLayout=layout;
        layout=0;
        previous.swap(now); now.clear();
        if(kind!=Held::fist) {
            for(auto& leaf:leaves) {
                if(exclude(leaf.shape.get())) continue;
                leaf.prepare();
                if(!leaf.vertices.empty())
                    layout^=reinterpret_cast<std::uintptr_t>(leaf.shape.get())+(layout<<6)+(layout>>2);
                leaf.appendPose(now);
            }
        } else for(const auto& joint:joints) if(joint) now.push_back(joint->world.translate);
        return !now.empty() && layout==priorLayout && now.size()==previous.size();
    }
};
}
