#pragma once

#include <cstdint>

/** @brief What the game's water technique says about the draw: which of our pixel shaders matches its vertex shader's outputs, and which
 * of the game's textures it bound. Read off the game's own compiled shaders (`shaders011.fxp`, every water pixel shader) and code. */
namespace WaterTechnique
{
    /** @brief Must match FrameInputs in IceWater.hlsl and IcePiece.hlsl. */
    enum Input : std::uint32_t
    {
        kReflections = 1,
        kRefractions = 2,
        kDepth = 4,
        kCubemap = 8,
        kAlphaTest = 16,
        kBehind = 32,  // a held piece, with the opaque scene and its depth behind it
        kShadowMask = 64,  // the game's shadow mask is bound at t14
        kPrepassDepth = 512  // the game's prepass depth is bound at t89
    };

    inline constexpr std::uint32_t kStart = 0x5C000071;
    inline constexpr std::uint32_t kNone = 0xFFFFFFFF;

    struct Variant
    {
        int shader = -1;  // IceWater, Tex3, Tex34, Lod
        std::uint32_t inputs = 0;
    };

    /** @brief The pixel shader's descriptor of a technique BSWaterShader::SetupTechnique receives: the descriptor plus kStart, the same in
     * 1.5.97, 1.6.1170 and 1.7.104; of the six ids below the start the first two are the simple technique (0x5800, with vertex colours
     * 0x5801), the rest the stencil one, which keeps no ice. */
    constexpr std::uint32_t Descriptor(std::uint32_t a_technique)
    {
        if (a_technique >= kStart && a_technique - kStart < 0x8000)
            return a_technique - kStart;
        if (a_technique == kStart - 6 || a_technique == kStart - 5)
            return 0x5800 + (a_technique - (kStart - 6));
        return kNone;
    }

    /** @brief Technique 0 (the surface with no lights) outputs TEXCOORD3 with a flowmap, wading, or vertex alpha depth with vertex colours,
     * and TEXCOORD4 with a flowmap; LOD (9) has no model position; the simple one (11) binds no reflection, refraction or depth. */
    constexpr Variant Of(std::uint32_t a_descriptor)
    {
        if (a_descriptor == kNone)
            return {};
        constexpr std::uint32_t vertexColor = 0x1, reflections = 0x4, refractions = 0x8, depth = 0x10, wading = 0x40, vertexAlphaDepth = 0x80, cubemap = 0x100, flowmap = 0x200;
        const std::uint32_t flags = a_descriptor & 0x7FF;
        const std::uint32_t inputCube = flags & cubemap ? kCubemap : 0;
        switch ((a_descriptor >> 11) & 0xF) {
        case 0:
            {
                const bool tex3 = (flags & (flowmap | wading)) || ((flags & vertexAlphaDepth) && (flags & vertexColor));
                const std::uint32_t inputs = (flags & reflections ? kReflections : 0) | (flags & refractions ? kRefractions : 0) |
                                             ((flags & depth) && !(flags & vertexAlphaDepth) ? kDepth : 0) | inputCube;
                return { flags & flowmap ? 2 : tex3 ? 1 : 0, inputs };
            }
        case 9:
            return { 3, inputCube };
        case 11:
            return { 0, 0 };
        default:
            return {};
        }
    }
}
