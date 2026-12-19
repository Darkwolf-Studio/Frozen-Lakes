#pragma once

#include "Base.h"

/** @brief Our own textures: a DDS file with the DX10 header, every mip in it, as one shader resource. */
namespace Dds
{
    /** @brief Bytes of one mip's row and of the whole mip, or 0 for a format this reader does not know. */
    struct MipSize
    {
        std::uint32_t rowPitch = 0;
        std::uint32_t bytes = 0;
    };
    MipSize SizeOf(DXGI_FORMAT a_format, std::uint32_t a_width, std::uint32_t a_height);

    /** @brief Null with a log line when the file is missing, short or of a format this reader does not know. */
    ID3D11ShaderResourceView* Load(ID3D11Device* a_device, const std::filesystem::path& a_path);
}
