#include "dxpch.h"
#include "TerrainSplatGpu.h"
#include "Components.h"
#include "RHI/GraphicsDevice.h"
#include "resources/material/Material.h"
#include <vector>

namespace DXEngine::TerrainSplatGpu
{
    bool Upload(const Splatmap& splat, const std::shared_ptr<RHI::IGraphicsDevice>& device, std::array<std::shared_ptr<RHI::ITexture>, 2>& textures)
    {
        if (!device) return false;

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

    void Bind(const TerrainComponent& terrain, Material& material)
    {
        const TextureSlot slots[2] = { TextureSlot::TerrainSplat0, TextureSlot::TerrainSplat1 };
        for (int i = 0; i < 2; ++i)
            if (material.GetTexture(slots[i]) != terrain.splatTextures[i])
                material.SetTexture(slots[i], terrain.splatTextures[i]);
    }
}
