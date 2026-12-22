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
// The chances below take a load: 1 is the top of the player's curve (110
// weight of worn and held gear), up to 2 for the heaviest creatures, and a
// danger factor from the menu (1 = the ice as it always was, 0 = it never
// gives way under weight). No chance passes 95 %.
constexpr float heaviestLoad = 2.0f;
constexpr float surestBreak = .95f;
// At 0 the ice never gives way under weight, a break already on its way included.
inline bool mayBreak(float danger) { return !std::isfinite(danger) || danger > 0.0f; }
inline float walkChanceLoad(float load,bool weakened=false,float danger=1.f) {
    load = std::isfinite(load) ? std::clamp(load, 0.0f, heaviestLoad) : 0.0f;
    danger = std::isfinite(danger) ? std::max(danger, 0.0f) : 1.0f;
    const float chance = weakened ? .075f + .30f*load*load : 0.0005f + 0.1195f * load * load;
    return std::min(surestBreak, chance * danger);
}
inline float landingChanceLoad(float load, float fall,bool weakened=false,float danger=1.f) {
    if (!std::isfinite(fall) || fall < minimumFall) return 0.0f;
    load = std::isfinite(load) ? std::clamp(load, 0.0f, heaviestLoad) : 0.0f;
    danger = std::isfinite(danger) ? std::max(danger, 0.0f) : 1.0f;
    const float chance = weakened ? std::min(.94f,(.34f+.51f*load)*std::clamp(fall/76.f,.65f,1.4f))
                                  : (0.008f + 0.34f * load * load) * std::clamp(fall / 100.0f, 0.55f, 1.8f);
    return std::min(surestBreak, chance * danger);
}
inline float walkChance(float weight,bool weakened=false) {
    return walkChanceLoad(normalizedWeight(weight),weakened);
}
inline float landingChance(float weight, float fall,bool weakened=false) {
    return landingChanceLoad(normalizedWeight(weight),fall,weakened);
}

// The game's race sizes (TESRace data: small, medium, large, extra large).
enum class Size : std::uint32_t { kSmall, kMedium, kLarge, kExtraLarge };
// An actor's load: its worn and held gear weighed as the player's, plus its
// race's own weight. Every playable race and most people have base mass 1
// and add nothing; a horse, bear or sabre cat (base mass 3.5) bears down like
// the player at the top of the curve, a giant, mammoth or dragon (4, extra
// large) twice that, as real ice needs about 20 cm for a horse and 30 cm and
// more for a mammoth where 5-6 cm holds a person. A mount carries its rider's
// gear too. The game gives hares and chickens the base mass of a bear, so a body
// smaller than a person's adds only its share. bodyVolume is that of the actor's
// bounds in cubic units, 0 when it is not known.
constexpr float personVolume = 44.0f * 28.0f * 128.0f;
inline float actorLoad(float equipped,float baseMass,Size size,float riderEquipped=0.0f,float bodyVolume=0.0f) {
    const float body = std::isfinite(bodyVolume) && bodyVolume > 0.0f ? std::min(bodyVolume / personVolume, 1.0f) : 1.0f;
    const float mass = std::isfinite(baseMass) ? std::clamp((baseMass - 1.0f) / 2.5f, 0.0f, 1.0f) * body : 0.0f;
    const float bulk = size == Size::kExtraLarge ? .75f : size == Size::kLarge ? .25f : 0.0f;
    return std::min(heaviestLoad, normalizedWeight(equipped) + mass + bulk + normalizedWeight(riderEquipped));
}

// Normally a two-handed weapon is supplied by one hand. Some actor states expose
// it in both. Two one-handed copies of the same base form really are two items.
inline float weaponWeight(std::uint32_t right, float rightWeight, std::uint32_t left, float leftWeight,
                          bool occupiesBothHands) {
    if (right && right == left && occupiesBothHands) return std::max(rightWeight, leftWeight);
    return rightWeight + leftWeight;
}

// A break an actor earned that must wait: for the coarse sheet under it to be
// split, or for room in this update's share of new sheets. A landing belongs to
// the tile it hit; a stride's break follows the walker, as a deferred one does.
struct Owed {
    Result event{Result::none};
    int x{}, y{};
    double until{};
    void owe(Result what, int tileX, int tileY, double now, double hold) {
        if (event == Result::none) until = now + hold;
        event = what; x = tileX; y = tileY;
    }
    Result due(int tileX, int tileY, double now, float danger) {
        if (event != Result::none && (now > until || !mayBreak(danger) ||
            (event == Result::landing && (x != tileX || y != tileY)))) event = Result::none;
        return event;
    }
    // A replacement sheet has no break of its own. Keep the original deadline
    // and impact tile while it streams in. A queued rim already owns its hit.
    bool waitForSheet(Result what, bool intact, int tileX, int tileY, double now) {
        if (!intact || what != Result::landing) return false;
        owe(what, tileX, tileY, now, 5.);
        return true;
    }
    void clear() { event = Result::none; }
};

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
        return stepLoad(x,y,seconds,normalizedWeight(equipped),fall,roll,weakened,1.f);
    }
    // The same walk for any actor: `load` from actorLoad, `danger` from the menu.
    template<class Roll>
    Result stepLoad(float x, float y, double seconds, float load, float fall, Roll&& roll,bool weakened,float danger) {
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
            return landing && roll() < landingChanceLoad(load,fall,weakened,danger) ? Result::landing : Result::none;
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
            return !recorded && roll() < landingChanceLoad(load,fall,weakened,danger) ? Result::landing : Result::none;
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
            // A break earned before the danger was set to 0 is let go.
            if (!mayBreak(danger)) return Result::none;
            return Result::walk;
        }
        const double interval=weakened ? 32. : stride;
        while (travel >= interval) {
            travel-=interval;
            if (roll()<walkChanceLoad(load,weakened,danger)) {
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
