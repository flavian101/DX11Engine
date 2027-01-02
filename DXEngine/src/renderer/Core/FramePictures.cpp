#include "dxpch.h"
#include "core/Log.h"
#include "FramePictures.h"
#include <set>
#include <string>

namespace DXEngine
{
    const char* NameOf(FramePicture picture)
    {
        switch (picture)
        {
        case FramePicture::ShadowAtlas:  return "shadow atlas";
        case FramePicture::SceneColor:   return "scene color";
        case FramePicture::SceneDepth:   return "scene depth";
        case FramePicture::Clouds:       return "clouds";
        case FramePicture::AmbientLight: return "ambient light";
        case FramePicture::Motion:       return "motion";
        case FramePicture::Exposure:     return "exposure";
        case FramePicture::Bloom:        return "bloom";
        case FramePicture::ToneMapped:   return "tone mapped";
        case FramePicture::Output:       return "output";
        default:                    return "?";
        }
    }

    void FramePictures::Report(FramePicture picture, const char* what) const
    {
        static std::set<std::string> said;                       // (once, not once a frame)
        std::string message = std::string("the pass '") + m_Pass + "' " + what + " '" + NameOf(picture) + "' without having said so (RenderPass::Declare)";
        if (said.insert(message).second) Log::Error("Renderer", message);
    }

    RHI::ITexture* FramePictures::operator[](FramePicture picture) const
    {
        // (also when there is none just now: it may have been let go of because nobody said that they still need it)
        if (m_Pass && !((m_Reads | m_Makes) & MaskOf(picture))) { Report(picture, "looks at"); return nullptr; }
        return m_Textures[static_cast<size_t>(picture)];
    }

    bool FramePictures::MayPut(FramePicture picture) const
    {
        if (!m_Pass || (m_Makes & MaskOf(picture))) return true;
        Report(picture, "makes");
        return false;
    }

    void FramePictures::Put(FramePicture picture, RHI::ITexture* texture)
    {
        if (!MayPut(picture)) return;
        m_Textures[static_cast<size_t>(picture)] = texture;
        m_Held[static_cast<size_t>(picture)].reset();
    }

    void FramePictures::Put(FramePicture picture, std::shared_ptr<RHI::ITexture> texture)
    {
        if (!MayPut(picture)) return;
        m_Textures[static_cast<size_t>(picture)] = texture.get();
        m_Held[static_cast<size_t>(picture)] = std::move(texture);
    }

    void FramePictures::Drop(PictureMask pictures)
    {
        for (size_t i = 0; i < m_Textures.size(); ++i)
            if (pictures & (1u << i)) { m_Textures[i] = nullptr; m_Held[i].reset(); }
    }
}
