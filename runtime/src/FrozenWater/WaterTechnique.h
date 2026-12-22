#pragma once

#include <cstdint>
#include <cstring>
#include <type_traits>

/** @brief What our pixel shaders are told of a draw: which of the game's textures it bound. */
namespace WaterTechnique
{
    // Tracks the exact contents of a dedicated dynamic constant buffer.
    // A failed write or resource recreation invalidates every cached byte.
    template <class T>
    struct LastUpload
    {
        static_assert(std::is_trivially_copyable_v<T>);
        T value{};
        bool valid{};

        bool Store(const T& a_data, auto&& a_write)
        {
            if (valid && std::memcmp(&value, &a_data, sizeof(T)) == 0)
                return true;
            valid = a_write();
            if (valid)
                std::memcpy(&value, &a_data, sizeof(T));
            return valid;
        }
    };

    /** @brief Must match FrameInputs in IcePiece.hlsl. */
    enum Input : std::uint32_t
    {
        kAlphaTest = 16,
        kBehind = 32,  // a held piece, with the opaque scene and its depth behind it
        kShadowMask = 64,  // the game's shadow mask is bound at t14
        kPrepassDepth = 512  // the game's prepass depth is bound at t89
    };

    // Ice geometry arrives asynchronously. Keep snow while briefly looking away,
    // then ease out and resume at the same coverage if the lake comes back into view.
    struct ShoreVisibility
    {
        static constexpr std::uint64_t fade = 2000, hold = 8000;
        std::uint64_t first{}, last{};
        bool visible{};

        std::uint64_t Phase(std::uint64_t now) const
        {
            if (!visible || now <= first)
                return 0;
            const auto gap = now > last ? now - last : 0;
            if (gap >= hold + fade)
                return 0;
            if (gap > hold)
                return hold + fade - gap;
            return now - first < fade ? now - first : fade;
        }

        void Seen(std::uint64_t now)
        {
            if (!visible || now < last || now - last > hold)
                first = now - Phase(now);
            last = now;
            visible = true;
        }

        float Coverage(std::uint64_t now) const
        {
            const float t = static_cast<float>(Phase(now)) / static_cast<float>(fade);
            return t * t * (3.0f - 2.0f * t);
        }
    };
}
