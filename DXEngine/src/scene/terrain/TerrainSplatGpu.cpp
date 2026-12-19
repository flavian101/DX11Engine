#include "dxpch.h"
#include "scene/terrain/TerrainSplatGpu.h"
#include "scene/Components.h"
#include "scene/terrain/TerrainSculpt.h"
#include "scene/terrain/TerrainBlend.h"
#include "RHI/GraphicsDevice.h"
#include "resources/material/Material.h"
#include <vector>

namespace DXEngine::TerrainSplatGpu
{
    bool Upload(const Splatmap& splat, const std::shared_ptr<RHI::IGraphicsDevice>& device, std::array<std::shared_ptr<RHI::ITexture>, 2>& textures,
                const SampleRect* changed)
    {
        if (!device) return false;

        const auto fits = [&](const std::shared_ptr<RHI::ITexture>& t) { return t && t->GetWidth() == splat.Columns() && t->GetHeight() == splat.Rows(); };
        if (changed && fits(textures[0]) && fits(textures[1]))
        {
            if (changed->empty()) return true;
            const uint32_t columns = changed->column1 - changed->column0 + 1, rows = changed->row1 - changed->row0 + 1;
            std::vector<uint8_t> part[2];
            splat.Pack(changed->column0, changed->row0, columns, rows, part[0], part[1]);
            if (textures[0]->UpdateRegion(part[0].data(), changed->column0, changed->row0, columns, rows)
                && textures[1]->UpdateRegion(part[1].data(), changed->column0, changed->row0, columns, rows))
                return true;                                    // (else: a texture that cannot, so the whole image below)
        }

        std::vector<uint8_t> images[2];
        splat.Pack(images[0], images[1]);

        for (int i = 0; i < 2; ++i)
        {
            std::shared_ptr<RHI::ITexture>& texture = textures[i];
            if (texture && texture->GetWidth() == splat.Columns() && texture->GetHeight() == splat.Rows())
            {
                if (!texture->Update(images[i].data())) return false;
                continue;
            }

            RHI::TextureDesc desc;
            desc.type = RHI::TextureType::Texture2D;
            desc.format = RHI::TextureFormat::RGBA8_UNORM;          // weights are numbers, not colours: no sRGB conversion
            desc.width = splat.Columns();
            desc.height = splat.Rows();
            desc.mipLevels = 1;
            desc.initialData = images[i].data();
            desc.debugName = i == 0 ? "terrain splat 0 (layers 0-3)" : "terrain splat 1 (layers 4-7)";
            try { texture = device->CreateTexture(desc); }
            catch (...) { texture = nullptr; }                      // D3D11Texture reports failure by throwing
            if (!texture) return false;
        }
        return true;
    }

    bool UploadMix(const Splatmap& mix, const std::shared_ptr<RHI::IGraphicsDevice>& device, std::shared_ptr<RHI::ITexture>& texture,
                   const SampleRect* changed)
    {
        if (!device) return false;
        const bool fits = texture && texture->GetWidth() == mix.Columns() && texture->GetHeight() == mix.Rows();
        if (changed && fits)
        {
            if (changed->empty()) return true;
            const uint32_t columns = changed->column1 - changed->column0 + 1, rows = changed->row1 - changed->row0 + 1;
            std::vector<uint8_t> part;
            TerrainBlend::Pack(mix, changed->column0, changed->row0, columns, rows, part);
            if (texture->UpdateRegion(part.data(), changed->column0, changed->row0, columns, rows)) return true;
        }

        std::vector<uint8_t> image;
        TerrainBlend::Pack(mix, 0, 0, mix.Columns(), mix.Rows(), image);
        if (fits) return texture->Update(image.data());

        RHI::TextureDesc desc;
        desc.type = RHI::TextureType::Texture2D;
        desc.format = RHI::TextureFormat::RGBA8_UNORM;
        desc.width = mix.Columns();
        desc.height = mix.Rows();
        desc.mipLevels = 1;
        desc.initialData = image.data();
        desc.debugName = "terrain biome mix";
        try { texture = device->CreateTexture(desc); }
        catch (...) { texture = nullptr; }
        return texture != nullptr;
    }

    void Bind(const TerrainComponent& terrain, Material& material)
    {
        const TextureSlot slots[2] = { TextureSlot::TerrainSplat0, TextureSlot::TerrainSplat1 };
        for (int i = 0; i < 2; ++i)
            if (material.GetTexture(slots[i]) != terrain.splatTextures[i])
                material.SetTexture(slots[i], terrain.splatTextures[i]);
    }
}
