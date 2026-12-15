#pragma once
#include <cmath>
#include <optional>

namespace RE {
    class TESObjectREFR;
    class TESWorldSpace;
}

namespace lake_mills {
using Surface = std::optional<float> (*)(float x, float y);
void observe(RE::TESObjectREFR* ref);
void update(RE::TESWorldSpace* world, Surface surface);
void reset();

// The placement origin is on the bank. Use the actual axle and the parent
// frame, which stays still while the wheel turns.
struct Axle {
    float x, y, z;
    float dx, dy;
    float scale;
};

template<class Sample>
bool intersects(const Axle& a, Sample surface) {
    if (!(a.scale>0.f) || !std::isfinite(a.scale) || !std::isfinite(a.x) ||
        !std::isfinite(a.y) || !std::isfinite(a.z) ||
        !(std::abs(a.dx*a.dx+a.dy*a.dy-1.f)<.01f)) return false;
    // Vanilla paddle radius and distances along the shaft from the pivot.
    // Sample across the sweep, including both edges, so opening a small
    // hole directly beneath the axle doesn't release an icebound rim.
    constexpr float radius=256.282f;
    constexpr float offsets[]={0.f,-71.f,52.5f,-35.5f,26.f};
    for (float along : offsets) {
        for (int i=0;i<=32;++i) {
            const float across=16.f*((i+1)/2)*(i%2 ? 1.f : -1.f);
            const float x=a.x+a.scale*(along*a.dx-across*a.dy);
            const float y=a.y+a.scale*(along*a.dy+across*a.dx);
            const auto z=surface(x,y);
            if (!z) continue;
            const float depth=(a.z-*z)/a.scale;
            if (depth>=0.f && depth*depth+across*across<=radius*radius) return true;
        }
    }
    return false;
}
}
