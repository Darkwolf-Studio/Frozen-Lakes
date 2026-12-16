#pragma once
#include <cstdint>
#include <deque>
#include <vector>

namespace lake_streaming {
// A queued render pass has raw pointers to the geometry and its property.
// Removing collision or detaching a node does not finish those draws. Count
// rendered frames, not streaming ticks (several ticks can run in one frame).
template<class Shape>
class DrawRetention {
    struct Batch { std::uint32_t frame; std::vector<Shape> leaves; };
    std::deque<Batch> pending;
public:
    void hold(const Shape& shape,std::uint32_t frame) {
        if(!shape) return;
        if(pending.empty() || pending.back().frame!=frame) pending.push_back({frame,{}});
        pending.back().leaves.push_back(shape);
    }
    void drain(std::uint32_t frame) {
        while(!pending.empty() && std::uint32_t(frame-pending.front().frame)>=3u)
            pending.pop_front();
    }
    void clear() { pending.clear(); }
};

// A queued model and the model currently owned by a reference need not
// be the same. Only the installed, collidable model can replace support.
// A loader can capture the default scale before the placed reference
// has its final size. A full-size model on a half-size tile also puts
// the collision surface 16 units too high.
constexpr bool fits(int span, float scale) {
    const float error=scale-.5f*span;
    return error>=-.001f && error<=.001f;
}

enum class Load { wait, promote, discard };
constexpr Load pending(bool wanted, bool valid, bool resident, bool collision,
                       bool queueIdle, bool timedOut) {
    if(!wanted || !valid) return Load::discard;
    if(resident && collision) return Load::promote;
    return queueIdle && timedOut ? Load::discard : Load::wait;
}

enum class Phase { cancel, disabling, deleted };
enum class Cleanup { wait, disable, erase, release };

// One action per streaming update. The owner survives both the disable
// request and the delete request. An unloaded cell belongs to Skyrim.
constexpr Cleanup next(Phase phase, bool valid, bool disabled, bool resident,
                       bool mounted, bool queueIdle) {
    if(phase==Phase::deleted || !valid) return Cleanup::release;
    if(!disabled) {
        if(phase==Phase::disabling || (!mounted && !queueIdle)) return Cleanup::wait;
        return Cleanup::disable;
    }
    return !resident && queueIdle ? Cleanup::erase : Cleanup::wait;
}
}

