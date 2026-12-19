#include "Base.h"

#include "Dds.h"

#include <fstream>

Dds::MipSize Dds::SizeOf(DXGI_FORMAT a_format, std::uint32_t a_width, std::uint32_t a_height)
{
    const std::uint32_t blocksWide = std::max(1u, (a_width + 3) / 4), blocksHigh = std::max(1u, (a_height + 3) / 4);
    switch (a_format) {
    case DXGI_FORMAT_BC1_UNORM:
    case DXGI_FORMAT_BC4_UNORM:
        return { blocksWide * 8, blocksWide * 8 * blocksHigh };
    case DXGI_FORMAT_BC3_UNORM:
    case DXGI_FORMAT_BC5_UNORM:
    case DXGI_FORMAT_BC5_SNORM:
    case DXGI_FORMAT_BC7_UNORM:
        return { blocksWide * 16, blocksWide * 16 * blocksHigh };
    case DXGI_FORMAT_R8G8B8A8_UNORM:
        return { a_width * 4, a_width * 4 * a_height };
    case DXGI_FORMAT_R16G16B16A16_SNORM:
    case DXGI_FORMAT_R16G16B16A16_UNORM:
    case DXGI_FORMAT_R16G16B16A16_FLOAT:
        return { a_width * 8, a_width * 8 * a_height };
    default:
        return {};
    }
}

ID3D11ShaderResourceView* Dds::Load(ID3D11Device* a_device, const std::filesystem::path& a_path)
{
    std::ifstream file(a_path, std::ios::binary);
    std::vector<char> bytes{ std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>() };
    constexpr std::size_t headerEnd = 4 + 124 + 20;
    const auto read = [&](std::size_t a_at) {
        std::uint32_t value = 0;
        std::memcpy(&value, bytes.data() + a_at, sizeof(value));
        return value;
    };
    if (bytes.size() < headerEnd || std::memcmp(bytes.data(), "DDS ", 4) != 0 || std::memcmp(bytes.data() + 84, "DX10", 4) != 0) {
        SKSE::log::error("{} is missing or not a DDS file with the DX10 header", a_path.filename().string());
        return nullptr;
    }
    const std::uint32_t height = read(12), width = read(16), mips = std::max(read(28), 1u);
    const auto format = static_cast<DXGI_FORMAT>(read(128));
    // Past what Direct3D 11 can make, a mip's size would not fit the 32 bits SizeOf works in
    if (width == 0 || height == 0 || width > D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION || height > D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION || mips > D3D11_REQ_MIP_LEVELS) {
        SKSE::log::error("{}: {} x {} with {} mips is not a texture this device can make", a_path.filename().string(), width, height, mips);
        return nullptr;
    }
    std::vector<D3D11_SUBRESOURCE_DATA> levels;
    std::size_t at = headerEnd;
    for (std::uint32_t mip = 0; mip < mips; ++mip) {
        const auto size = SizeOf(format, std::max(width >> mip, 1u), std::max(height >> mip, 1u));
        if (size.bytes == 0 || at + size.bytes > bytes.size()) {
            SKSE::log::error("{}: format {} or its mip {} is not readable here", a_path.filename().string(), static_cast<int>(format), mip);
            return nullptr;
        }
        levels.push_back({ bytes.data() + at, size.rowPitch, 0 });
        at += size.bytes;
    }
    const D3D11_TEXTURE2D_DESC desc{
        .Width = width,
        .Height = height,
        .MipLevels = mips,
        .ArraySize = 1,
        .Format = format,
        .SampleDesc = { 1, 0 },
        .Usage = D3D11_USAGE_IMMUTABLE,
        .BindFlags = D3D11_BIND_SHADER_RESOURCE,
        .CPUAccessFlags = 0,
        .MiscFlags = 0
    };
    ID3D11Texture2D* texture = nullptr;
    ID3D11ShaderResourceView* view = nullptr;
    if (FAILED(a_device->CreateTexture2D(&desc, levels.data(), &texture)) || FAILED(a_device->CreateShaderResourceView(texture, nullptr, &view)))
        SKSE::log::error("{}: the device refused the texture", a_path.filename().string());
    if (texture)
        texture->Release();
    return view;
}
