#pragma once
#include <cstdint>
#include <deque>
#include <optional>
#include <vector>

namespace lake_streaming {
// A busy cell can take just one placement before its next attach. Reserve
// three of the ordinary update's ten slots for the closest missing sheets.
// The regular update still services other cells and all changes to live ice.
struct StartupBudget {
    static constexpr unsigned slots=3;
    unsigned used{};
    bool available(unsigned created,unsigned attempted) const {
        return used<slots && created<10 && attempted<60;
    }
    static bool reserve(bool priming,unsigned created,unsigned attempted) {
        return priming && (created>=10-slots || attempted>=60-slots);
    }
};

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
    if(resident && collision && queueIdle) return Load::promote;
    return queueIdle && timedOut ? Load::discard : Load::wait;
}

enum class Phase { cancel, disabling, deleted };
enum class Cleanup { wait, disable, erase, release };

// A cell can briefly expose a root with a parent and collision before the
// attach task has finished. All three counters must agree before touching it.
constexpr bool quietCell(bool loaded, int critical, int local, int distant) {
    return loaded && critical==0 && local==0 && distant==0;
}

// Require two observations separated by actual rendered frames. Any renewed
// activity cancels the observation, even on a repeated tick in the same frame.
struct QuietPeriod {
    std::uint32_t start{};
    bool watching{};
    bool reached(bool quiet, std::uint32_t frame) {
        if(!quiet) { watching=false; return false; }
        if(!watching) { start=frame; watching=true; return false; }
        return std::uint32_t(frame-start)>=3u;
    }
};

// Travel can drop a whole band of sheets during a single update. Limit
// routine work independently in each phase so neither can starve the other.
// The small number of direct replacements at a break must not queue behind it.
struct Budget {
    static constexpr unsigned limit=12;
    std::uint32_t frame{};
    unsigned disables{}, deletes{};
    bool canDisable(std::uint32_t now) const { return frame!=now || disables<limit; }
    bool take(Cleanup op,std::uint32_t now,bool replacement=false) {
        if(now!=frame) { frame=now; disables=deletes=0; }
        if(op==Cleanup::disable && replacement) return true;
        if(op!=Cleanup::disable && op!=Cleanup::erase) return false;
        auto& count=op==Cleanup::disable ? disables : deletes;
        if(count>=limit) return false;
        ++count;
        return true;
    }
};

// Keep the owner through both asynchronous operations. A single observation
// with no root can be a transient detach, even if the cell looks quiet.
struct Retirement {
    std::optional<std::uint32_t> requestedFrame;
    Phase phase{Phase::cancel};
    QuietPeriod detached;
    std::uint32_t deletedAt{};

    bool releasable(std::uint32_t frame) const {
        return phase==Phase::deleted && std::uint32_t(frame-deletedAt)>=3u;
    }
    Cleanup advance(bool disabled,bool resident,bool idle,std::uint32_t frame,
                    Budget& budget,bool replacement=false) {
        if(phase==Phase::deleted) return releasable(frame) ? Cleanup::release : Cleanup::wait;
        // A cancellation can race initial attachment before the queue counts
        // are published. Never disable in the frame we requested placement.
        if(requestedFrame==frame) return Cleanup::wait;
        if(detached.reached(idle && disabled && !resident,frame) && budget.take(Cleanup::erase,frame)) {
            phase=Phase::deleted;
            deletedAt=frame;
            return Cleanup::erase;
        }
        if(idle && !disabled && phase==Phase::cancel && budget.take(Cleanup::disable,frame,replacement)) {
            phase=Phase::disabling;
            return Cleanup::disable;
        }
        return Cleanup::wait;
    }
};
}
