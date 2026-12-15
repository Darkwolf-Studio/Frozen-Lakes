#pragma once
#include <cstdint>
#include <unordered_map>

namespace lake_ammo {
// Havok may supply only one of the two references. Conflicting references
// are ambiguous (e.g. an actor standing over ice).
template<class Ref> Ref* target(Ref* reported,Ref* collidable) {
    return reported && collidable && reported!=collidable ? nullptr : (collidable ? collidable : reported);
}

// One strike per arrow or bolt, including when Skyrim reports its contact
// more than once. Stored handles are weak and never keep projectiles loaded.
template<class Handle> class Shots {
    struct Entry { Handle handle; double at; };
    std::unordered_map<std::uint32_t,Entry> seen;
    double nextCleanup{};
public:
    template<class Alive> bool accept(std::uint32_t id,Handle handle,double now,Alive alive) {
        if(!id || seen.contains(id)) return false;
        if(now>=nextCleanup) {
            std::erase_if(seen,[&](const auto& row) {
                return now-row.second.at>2.0 && !alive(row.second.handle);
            });
            nextCleanup=now+10.0;
        }
        seen.emplace(id,Entry{handle,now});
        return true;
    }
};
}
