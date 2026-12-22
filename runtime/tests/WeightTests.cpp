#include "LakeModel.h"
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
    // Bounds read in game: a hare, a chicken, a troll and a person. Hare and
    // chicken have base mass 3.5 like the troll.
    CHECK(actorLoad(0.f, 3.5f, Size::kMedium, 0.f, 11.2f * 37.1f * 26.5f) < .08f);
    CHECK(actorLoad(0.f, 3.5f, Size::kMedium, 0.f, 18.8f * 34.9f * 35.8f) < .16f);
    CHECK(std::abs(actorLoad(0.f, 3.5f, Size::kMedium, 0.f, 80.f * 72.f * 128.f) - 1.f) < 1e-6f);
    CHECK(std::abs(actorLoad(110.f, 1.f, Size::kMedium, 0.f, personVolume) - 1.f) < 1e-6f);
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

    // A break earned by an actor waits for its sheet to be split: a landing on
    // the tile it hit, a stride's wherever the walker goes, neither for ever
    // and neither once the danger is 0.
    // A landing while a coarse sheet splits must not disappear on a pending
    // fine tile, or turn into a stride when the actor moves within that tile.
    for(float dx : {0.f,3.f}) {
        Tracker step;
        Owed landing;
        const auto hit=step.stepLoad(0,0,1.,1.f,100.f,low,false,1.f);
        CHECK(hit==Result::landing);
        landing.owe(hit,8,0,1.,5.);
        CHECK(step.stepLoad(0,0,1.1,1.f,0,low,false,1.f)==Result::none);
        CHECK(landing.waitForSheet(landing.due(8,0,1.1,1.f),true,8,0,1.1));
        CHECK(step.stepLoad(dx,0,1.2,1.f,0,low,false,1.f)==Result::none);
        CHECK(landing.due(8,0,1.2,1.f)==Result::landing);
        CHECK(!landing.waitForSheet(hit,false,8,0,1.2));
        CHECK(!landing.waitForSheet(Result::walk,true,8,0,1.2));
        CHECK(landing.due(8,0,6.05,1.f)==Result::none);
        CHECK(landing.waitForSheet(hit,true,8,0,7.));
        CHECK(landing.due(9,0,7.1,1.f)==Result::none);
        CHECK(landing.waitForSheet(hit,true,8,0,8.));
        CHECK(landing.due(8,0,8.1,0.f)==Result::none);
    }
    Owed owed;
    CHECK(owed.due(8, 0, 0., 1.f) == Result::none);
    owed.owe(Result::landing, 8, 0, 0., 5.);
    CHECK(owed.due(8, 0, 1., 1.f) == Result::landing);
    owed.owe(Result::landing, 8, 0, 4., 5.);  // asked again: the same deadline
    CHECK(owed.due(8, 0, 4.9, 1.f) == Result::landing);
    CHECK(owed.due(8, 0, 5.1, 1.f) == Result::none);
    owed.owe(Result::landing, 8, 0, 10., 5.);
    CHECK(owed.due(9, 0, 11., 1.f) == Result::none);
    owed.owe(Result::walk, 8, 0, 20., 5.);
    CHECK(owed.due(9, 0, 21., 1.f) == Result::walk);
    CHECK(owed.due(9, 0, 22., 0.f) == Result::none);
    CHECK(owed.due(9, 0, 22., 1.f) == Result::none);
    CHECK(!mayBreak(0.f) && mayBreak(.01f) && mayBreak(3.f));

    // A hole whose time ran out during a wait opens again for whoever is in
    // it, when asked before the expired damage is erased, and closes once they
    // have left.
    using namespace Lake;
    const Tile hole{3, 4};
    DamageMap damage;
    CHECK(strike(damage, hole, 1.f, 10.));
    CHECK(open(damage, hole, 27.9) && !open(damage, hole, 29.));
    const auto refresh = [&](double hour) {
        std::erase_if(damage, [&](const auto& item) { return item.second.until <= hour && residual(item.second, hour) <= 0.f; });
    };
    CHECK(!holdOpen(damage, hole, 12.));            // nothing to do while it has time left
    CHECK(holdOpen(damage, hole, 29.));
    refresh(29.);
    CHECK(open(damage, hole, 29.1));
    CHECK(!holdOpen(damage, {5, 5}, 29.));          // no hole there
    refresh(29.5);                                  // nobody in it any more
    CHECK(!open(damage, hole, 29.5) && !damage.contains(hole));

    // The player stands back at (0, 0); a heavy actor's tile lies under a 2x2
    // sheet from (8, 0). The borrowed split gives it its own tile, and the
    // sheets join again after it.
    Heights lake;
    for (int y = 0; y < 8; ++y) for (int x = 0; x < 16; ++x) lake[{x, y}] = 100.f;
    const Patch coarse{{8, 0}, 2};
    const auto has = [](const std::vector<Patch>& sheets, Patch p) { return std::ranges::find(sheets, p) != sheets.end(); };
    BorrowedSplits borrowed;
    CHECK(has(cover(lake, {}, {0, 0}, 1.), coarse));
    CHECK(borrowed.request({8, 0}, 0., 6.));
    CHECK(!borrowed.request({8, 0}, 1., 6.));       // asked again: kept, not new
    auto fine = cover(lake, {}, {0, 0}, 1., {}, borrowed.with({}));
    CHECK(!has(fine, coarse));
    for (const Tile t : {Tile{8, 0}, Tile{9, 0}, Tile{8, 1}, Tile{9, 1}}) CHECK(has(fine, {t, 1}));
    CHECK(!borrowed.release(6.5));
    CHECK(borrowed.release(7.));
    CHECK(has(cover(lake, {}, {0, 0}, 1., {}, borrowed.with({})), coarse));
    // A group asks for a few at a time, never the whole lake.
    int granted = 0;
    for (int x = 0; x < 16; ++x) granted += borrowed.request({x, 7}, 20., 6.);
    CHECK(granted == int(BorrowedSplits::most));
    std::cout << "Actor loads, the danger factor, waiting breaks, occupied holes and borrowed splits passed.\n";
    return 0;
}
