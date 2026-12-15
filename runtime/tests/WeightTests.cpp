#include "LakePressure.h"
#include <cmath>
#include <iostream>
#include <limits>

#define CHECK(e) do { if (!(e)) { std::cerr << "Failed line " << __LINE__ << ": " #e "\n"; return 1; } } while (false)

using namespace lake_pressure;

int main() {
    // The player's curve is what it always was.
    for (float weight : {0.f, 30.f, 65.f, 110.f, 200.f}) {
        for (bool weak : {false, true}) {
            const float load = normalizedWeight(weight);
            const float old = weak ? .075f + .30f * load * load : 0.0005f + 0.1195f * load * load;
            CHECK(std::abs(walkChance(weight, weak) - old) < 1e-6f);
            CHECK(std::abs(walkChanceLoad(load, weak, 1.f) - old) < 1e-6f);
        }
        const float load = normalizedWeight(weight);
        const float landed = (0.008f + 0.34f * load * load) * std::clamp(120.f / 100.0f, 0.55f, 1.8f);
        CHECK(std::abs(landingChance(weight, 120.f) - landed) < 1e-6f);
    }

    // A person weighs only what they wear and hold, as the player does.
    CHECK(actorLoad(0.f, 1.f, Size::kMedium) == 0.f);
    CHECK(std::abs(actorLoad(55.f, 1.f, Size::kMedium) - .5f) < 1e-6f);
    // A horse, bear or sabre cat bears down like the player at the curve's top.
    CHECK(std::abs(actorLoad(0.f, 3.5f, Size::kMedium) - 1.f) < 1e-6f);
    CHECK(std::abs(actorLoad(0.f, 3.5f, Size::kLarge) - 1.25f) < 1e-6f);
    // A giant, mammoth or dragon about twice that.
    CHECK(std::abs(actorLoad(0.f, 4.f, Size::kExtraLarge) - 1.75f) < 1e-6f);
    CHECK(actorLoad(110.f, 4.f, Size::kExtraLarge) == heaviestLoad);
    // A mount carries its rider's gear.
    CHECK(std::abs(actorLoad(0.f, 3.5f, Size::kMedium, 55.f) - 1.5f) < 1e-6f);
    // Bad numbers weigh nothing.
    CHECK(actorLoad(std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity(), Size::kSmall) == 0.f);

    // Heavier walkers break more often, never surely.
    CHECK(walkChanceLoad(1.75f, false) > walkChanceLoad(1.f, false));
    CHECK(walkChanceLoad(heaviestLoad, true) <= surestBreak);
    CHECK(landingChanceLoad(heaviestLoad, 400.f, false) <= surestBreak);
    // The danger setting: 0 never gives way under weight, 2 twice as often.
    CHECK(walkChanceLoad(1.f, true, 0.f) == 0.f);
    CHECK(landingChanceLoad(1.f, 200.f, false, 0.f) == 0.f);
    CHECK(std::abs(walkChanceLoad(.5f, false, 2.f) - 2.f * walkChanceLoad(.5f, false, 1.f)) < 1e-6f);
    CHECK(walkChanceLoad(1.f, false, std::numeric_limits<float>::quiet_NaN()) == walkChanceLoad(1.f, false, 1.f));
    CHECK(walkChanceLoad(1.f, false, -3.f) == 0.f);

    // The tracker walks an actor the same way: a heavy creature that always
    // rolls low breaks on its first full stride...
    Tracker track;
    auto low = [] { return 0.f; };
    CHECK(track.stepLoad(0, 0, 0, 1.75f, 0, low, false, 1.f) == Result::none);
    CHECK(track.stepLoad(330, 0, .5, 1.75f, 0, low, false, 1.f) == Result::walk);
    // ...and never with the danger at 0.
    Tracker calm;
    CHECK(calm.stepLoad(0, 0, 0, 1.75f, 0, low, false, 0.f) == Result::none);
    CHECK(calm.stepLoad(330, 0, .5, 1.75f, 0, low, false, 0.f) == Result::none);
    std::cout << "Actor loads, the danger factor and the player's unchanged curve passed.\n";
    return 0;
}
