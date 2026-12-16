#pragma once
#include <RE/Skyrim.h>
#include <functional>
#include <optional>

// Walking paths over frozen water (see LakePathsModel.h for the rules).
// Callable from any thread: Frozen Lakes' update runs as an SKSE task, which
// on 1.6.1170 is not always the game's main thread, and the loading-screen
// event comes from the UI. The calls take this file's own lock; the
// navmeshes are changed only under the engine's own locks, as its own
// obstacle updates change them (they too run off the main thread).
namespace lake_paths {
using Surface=std::function<std::optional<float>(float,float)>;
// The ice as the paths ask it: where it bears an actor, and where a hole is open in it.
struct Ice {
    Surface surface;
    std::function<bool(float,float)> opening;
};

// Bring the navmeshes of the loaded cells of `world` in line with the ice:
// cells near the player get their frozen bed raised, every other loaded cell
// is put back. Call it when the set of walkable ice or the player's cell has
// changed; it does nothing when neither has.
void sync(RE::TESWorldSpace* world,const Ice& ice,std::uint64_t iceGeneration);

// Put every raised navmesh back, at once. Called before a loading screen,
// a load, a new game and when the player leaves the worldspace.
void restoreAll(const char* why);

// Finish a put-back that could not be done at once, where sync does not run:
// an interior or a worldspace with no frozen lakes. Does nothing otherwise.
void putBackPending();

// The loading-screen listener (a door, fast travel, coc, a load).
void install();
}
