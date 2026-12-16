#pragma once

#include "LakeStreaming.h"
#include <RE/Skyrim.h>
#include <RE/S/State.h>

namespace lake_draws {
    using Leaf = RE::NiPointer<RE::BSTriShape>;
    using Leaves = std::vector<Leaf>;

    // Main-thread ownership only. Do not pin the cell, reference, collision
    // root or parent group after removal. Shadow passes borrow the leaves.
    inline lake_streaming::DrawRetention<Leaf> outgoing;
    inline std::uint32_t frame() {
        return RE::BSGraphics::State::GetSingleton()->frameCount;
    }
    template<class Visit>
    void forEachLeaf(RE::NiAVObject* root,const Visit& visit) {
        if(!root) return;
        if(auto* shape=root->AsTriShape()) {
            if(!shape->GetCollisionObject()) visit(shape);
        } else if(auto* node=root->AsNode()) {
            for(const auto& child:node->GetChildren()) forEachLeaf(child.get(),visit);
        }
    }
    inline void retain(RE::NiAVObject* root) {
        if(!root) return;
        const auto now=frame();
        forEachLeaf(root,[now](auto* shape){outgoing.hold(Leaf(shape),now);});
    }
}
