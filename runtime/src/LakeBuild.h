#pragma once
#ifdef FROZEN_LAKES_VR_ONLY
#include <cstddef>
#define FROZEN_LAKES_EDITION(desktop, headset) headset

namespace lake_build {
#  ifndef ENABLE_SKYRIM_VR
#    error "The Frozen Lakes VR build requires a VR-enabled CommonLibSSE-NG library"
#  endif
inline constexpr bool vr = true;
// CommonLibSSE-NG Projectile::AddImpact, Explosion::Initialize and Actor::Update.
inline constexpr std::size_t projectileImpact = vr ? 0xBE : 0xBD;
inline constexpr std::size_t explosionInitialize = vr ? 0xA3 : 0xA2;
inline constexpr std::size_t actorUpdate = vr ? 0xAF : 0xAD;
}

#else
#define FROZEN_LAKES_EDITION(desktop, headset) desktop
#endif
