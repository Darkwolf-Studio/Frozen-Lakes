#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace lake_pressure {
enum class Result { none, walk, landing };
constexpr double stride = 320.0;
constexpr float minimumFall = 52.0f;

inline float normalizedWeight(float equipped) {
    return std::isfinite(equipped) ? std::clamp(equipped / 110.0f, 0.0f, 1.0f) : 0.0f;
}
inline float walkChance(float weight,bool weakened=false) {
    const float load = normalizedWeight(weight);
    if(weakened) return .075f + .30f*load*load;
    return 0.0005f + 0.1195f * load * load;
}
inline float landingChance(float weight, float fall,bool weakened=false) {
    if (!std::isfinite(fall) || fall < minimumFall) return 0.0f;
    const float load = normalizedWeight(weight);
    if(weakened) return std::min(.94f,(.34f+.51f*load)*std::clamp(fall/76.f,.65f,1.4f));
    return (0.008f + 0.34f * load * load) * std::clamp(fall / 100.0f, 0.55f, 1.8f);
}

// Normally a two-handed weapon is supplied by one hand. Some actor states expose
// it in both. Two one-handed copies of the same base form really are two items.
inline float weaponWeight(std::uint32_t right, float rightWeight, std::uint32_t left, float leftWeight,
                          bool occupiesBothHands) {
    if (right && right == left && occupiesBothHands) return std::max(rightWeight, leftWeight);
    return rightWeight + leftWeight;
}

class Tracker {
public:
    void reset() { *this = {}; }
    // An authored rim can be too narrow under the sole. Keep an earned failure
    // for the next moving contact on this crossing, without rolling again.
    void deferBreak() { deferred=true; }

    // Call only on this mod's supporting ice. Reset on leaving support or on
    // load/pause/teleport. The caller supplies one measured drop on touchdown.
    template<class Roll>
    Result step(float x, float y, double seconds, float equipped, float fall, Roll&& roll,bool weakened=false) {
        if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(seconds)) {
            reset();
            return Result::none;
        }
        const bool landing = std::isfinite(fall) && fall >= minimumFall;
        const bool changedSurface=weakSurface!=weakened;
        if(changedSurface) {
            travel=0.;
            if(weakSurface) deferred=false; // An earned fracture failure stays on the damaged ice.
            weakSurface=weakened;
        }
        if (!ready) {
            sampleX=anchorX=x; sampleY=anchorY=y; lastAdvance=time=seconds; ready=true; lastLanding=landing;
            return landing && roll() < landingChance(equipped,fall,weakened) ? Result::landing : Result::none;
        }
        const double dt=seconds-time;
        time=seconds;
        const bool stationary=std::abs(x-sampleX)<.001f && std::abs(y-sampleY)<.001f;
        sampleX=x; sampleY=y;
        const double moved=std::hypot(static_cast<double>(x)-anchorX, static_cast<double>(y)-anchorY);
        // Movement beyond an ordinary frame or mounted sprint represents a
        // discontinuity, not a long walk across every tile between positions.
        if (dt<=0.0 || dt>2.0 || moved>96.0+dt*1500.0) {
            anchorX=x; anchorY=y; travel=0.0; lastLanding=landing; deferred=false; deadzonePeak=0; lastAdvance=seconds;
            return Result::none;
        }
        if (landing) {
            anchorX=x; anchorY=y; travel=0.0; deadzonePeak=0; lastAdvance=seconds;
            const bool recorded=lastLanding;
            lastLanding=true; deferred=false;
            return !recorded && roll() < landingChance(equipped,fall,weakened) ? Result::landing : Result::none;
        }
        lastLanding=false;
        // Retain the anchor across sub-unit updates. Controller jitter at rest
        // accumulates no travel, while a slow continuous walk still does.
        if (moved < 2.0) {
            if (deferred) {
                if (stationary) deferred=false;
                else if (moved>deadzonePeak+.05) { deadzonePeak=moved; lastAdvance=seconds; }
                else if (seconds-lastAdvance>.2) deferred=false;
            }
            return Result::none;
        }
        anchorX=x; anchorY=y; travel+=changedSurface ? 0. : moved; deadzonePeak=0; lastAdvance=seconds;
        if (deferred) {
            deferred=false;
            travel=0.0;
            return Result::walk;
        }
        const double interval=weakened ? 32. : stride;
        while (travel >= interval) {
            travel-=interval;
            if (roll()<walkChance(equipped,weakened)) {
                travel=0.0;
                return Result::walk;
            }
        }
        return Result::none;
    }
private:
    float anchorX{},anchorY{},sampleX{},sampleY{};
    double time{},travel{},lastAdvance{},deadzonePeak{};
    bool ready{},lastLanding{},deferred{},weakSurface{};
};
}
