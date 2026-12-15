#pragma once
#include <cmath>
#include <map>

namespace distant_ice {
// A lake chunk can switch between a baked shape and many clipped shapes.
// Build the changed shapes off scene, retaining work across streaming refreshes.
template<class Key,class Shape>
struct ChunkHandoff {
    using Plan=std::map<Key,float>;
    struct Mesh { Shape shape; float height; };
    Plan wanted;
    std::map<Key,Mesh> visible, staged;
    bool settled=true;
    std::size_t needed=0;

    static bool matches(const auto& meshes,const Key& key,float height) {
        const auto it=meshes.find(key);
        return it!=meshes.end() && std::abs(it->second.height-height)<=.1f;
    }
    bool needs(const Key& key,float height) const {
        return !matches(visible,key,height) && !matches(staged,key,height);
    }
    void plan(Plan next) {
        if(wanted==next) return;
        wanted=std::move(next);
        settled=false;
        std::erase_if(staged,[&](const auto& item) {
            const auto it=wanted.find(item.first);
            return it==wanted.end() || std::abs(it->second-item.second.height)>.1f;
        });
        needed=0;
        for(const auto& [key,height]:wanted) if(needs(key,height)) ++needed;
    }
    void stage(const Key& key,Mesh mesh) {
        if(staged.emplace(key,std::move(mesh)).second) --needed;
    }
    void skip(const Key& key) {
        if(wanted.erase(key)) --needed;
    }
    bool commit(auto attach,auto detach) {
        if(settled) return true;
        if(needed) return false;
        // Both operations run inside the same game-thread task, before rendering.
        for(auto it=visible.begin();it!=visible.end();) {
            const auto want=wanted.find(it->first);
            if(want!=wanted.end() && matches(visible,it->first,want->second)) { ++it; continue; }
            detach(it->second.shape);
            it=visible.erase(it);
        }
        for(const auto& [key,mesh]:staged) attach(mesh.shape);
        visible.merge(staged);
        settled=true;
        return true;
    }
};
}
