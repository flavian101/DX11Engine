#include "dxpch.h"
#include "core/Log.h"
#include "TexturePool.h"
#include "RHI/GraphicsDevice.h"
#include <set>

namespace DXEngine
{
    static bool Same(const RHI::TextureDesc& a, const RHI::TextureDesc& b)
    {
        return a.width == b.width && a.height == b.height && a.format == b.format && a.type == b.type && a.depth == b.depth
            && a.mipLevels == b.mipLevels && a.arraySize == b.arraySize && a.isRenderTarget == b.isRenderTarget
            && a.isDepthStencil == b.isDepthStencil && a.generateMips == b.generateMips;
    }

    std::shared_ptr<RHI::ITexture> TexturePool::Take(const RHI::TextureDesc& desc)
    {
        for (Kept& kept : m_Textures)
            if (kept.texture.use_count() == 1 && Same(kept.desc, desc)) { kept.idle = 0; return kept.texture; }

        std::string why = "the device made none";
        std::shared_ptr<RHI::ITexture> made;
        try { made = m_Device->CreateTexture(desc); }
        catch (const std::exception& e) { why = e.what(); }              // (how D3D11Texture says that it failed)
        if (!made)
        {
            static std::set<std::string> said;
            if (said.insert(desc.debugName).second) Log::Warning("Renderer", "the texture '" + desc.debugName + "' could not be created: " + why);
            return nullptr;
        }
        ++m_Made;
        m_Textures.push_back({ desc, made });
        return made;
    }

    void TexturePool::EndFrame()
    {
        std::erase_if(m_Textures, [](Kept& kept) { return kept.texture.use_count() == 1 && ++kept.idle > kFramesKept; });
    }
}
