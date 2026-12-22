#pragma once
#include "LakePathsModel.h"
#include <RE/Skyrim.h>
#include <functional>
#include <optional>
#include <vector>

// Walking paths over frozen water (see LakePathsModel.h for the rules).
// Callable from any thread: Frozen Lakes' update runs as an SKSE task, which
// on 1.6.1170 is not always the game's main thread, and the loading-screen
// event comes from the UI. The calls take this file's own lock; the
// navmeshes are changed only under the engine's own locks, as its own
// obstacle updates change them (they too run off the main thread).
namespace lake_paths {
using Surface=std::function<std::optional<float>(float,float)>;
// The ice as the paths ask it: where it bears an actor, where a hole is open in
// it, and the outlines of the open holes near a box (minX, minY, maxX, maxY).
struct Ice {
    bool hasSheets{};
    std::function<bool()> nearbyReady;
    Surface surface;
    std::function<bool(float,float)> opening;
    std::function<std::vector<std::vector<Corner>>(float,float,float,float)> outlines;
    bool hasOpenings{true};  // conservative unless the caller has checked the active pieces
};

// Bring the navmeshes of the loaded cells of `world` in line with the ice:
// cells near the player get their frozen bed raised, every other loaded cell
// is put back. Call on each update so late arrivals can join settled ice.
void sync(RE::TESWorldSpace* world,const Ice& ice,std::uint64_t iceGeneration);

// Put every raised navmesh back, at once. Called before a loading screen,
// a load, a new game and when the player leaves the worldspace. `close`
// (a load, a new game) also keeps every sync out until `reopen`: an update
// already under way when the message came raises nothing over the old ice.
void restoreAll(const char* why,bool close=false);
void reopen();

// Finish a put-back that could not be done at once, where sync does not run:
// an interior or a worldspace with no frozen lakes. Does nothing otherwise.
void putBackPending();

// The loading-screen listener (a door, fast travel, coc, a load).
void install();
}
