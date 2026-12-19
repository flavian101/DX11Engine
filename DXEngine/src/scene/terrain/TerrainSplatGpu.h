#pragma once
#include "scene/terrain/Splatmap.h"
#include <array>
#include <memory>

namespace DXEngine
{
    struct TerrainComponent;
    struct SampleRect;
    class Material;
    namespace RHI { class IGraphicsDevice; class ITexture; }

    // ==================================================================
    // A terrain's painted texture layers on the GPU: the Splatmap's weights as two RGBA8 images (layers 0..3 and 4..7), one texel per
    // ground sample, which the Terrain shading model reads to blend the layers (TextureSlot::TerrainSplat0 / TerrainSplat1).
    // ==================================================================
    namespace TerrainSplatGpu
    {
        // Writes 'splat' into the two images, making them first when they are missing or of another size. False (and nothing changed) when
        // there is no device or the device cannot make them.
        // With 'changed', images that are already there get only those samples written (what a brush stroke does every mouse move).
        bool Upload(const Splatmap& splat, const std::shared_ptr<RHI::IGraphicsDevice>& device, std::array<std::shared_ptr<RHI::ITexture>, 2>& textures,
                    const SampleRect* changed = nullptr);

        // The biome mix (TerrainBlend) as one RGBA8 image, the shares of sets 0..3, one texel per sample; the same rules as Upload. The
        // shader reads it through the terrain's draw (SRV_TerrainMix), not the material.
        bool UploadMix(const Splatmap& mix, const std::shared_ptr<RHI::IGraphicsDevice>& device, std::shared_ptr<RHI::ITexture>& texture,
                       const SampleRect* changed = nullptr);

        // Puts the terrain's two images into the material's splat slots, or takes them out when the terrain has none (then the shader shows layer 0 everywhere).
        // Cheap when nothing changed: it only compares pointers, so the renderer may call it every frame.
        void Bind(const TerrainComponent& terrain, Material& material);
    }
}
