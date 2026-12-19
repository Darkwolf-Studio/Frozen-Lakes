#pragma once

#include <cstdint>

/** @brief What our pixel shaders are told of a draw: which of the game's textures it bound. */
namespace WaterTechnique
{
    /** @brief Must match FrameInputs in IcePiece.hlsl. */
    enum Input : std::uint32_t
    {
        kAlphaTest = 16,
        kShadowMask = 64  // the game's shadow mask is bound at t14
    };
}
