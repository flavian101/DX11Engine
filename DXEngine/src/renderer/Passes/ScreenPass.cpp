#include "dxpch.h"
#include "ScreenPass.h"
#include "../Cache/ResourceCache.h"
#include "../ShaderCache.h"
#include "RHI/GraphicsDevice.h"
#include "assets/AssetNames.h"
#include "core/Log.h"
#include "renderer/ConstantBufferTypes.h"
#include "resources/texture/ImageLoader.h"
#include "ui/Font.h"
#include "ui/ScreenDrawList.h"

namespace DXEngine
{
    bool ScreenPass::Initialize(FrameContext& ctx)
    {
        m_Constants = ctx.services->resources->GetOrCreateConstantBuffer("Post.Screen", sizeof(ScreenConstants));
        return m_Constants != nullptr;
    }

    void ScreenPass::Shutdown()
    {
        ForgetPictures();
        m_Constants.reset();
        m_Quads.reset();
        m_Capacity = 0;
    }

    RHI::ITexture* ScreenPass::PictureOf(FrameContext& ctx, const std::string& name)
    {
        const auto [place, fresh] = m_Pictures.try_emplace(name);
        if (fresh)
        {
            // (as display colours: nothing is converted, what is in the file is what is seen)
            place->second = ImageLoader::LoadTexture2D(*ctx.services->device, AssetNames::FromStoredPath(name, std::string()), TextureColorSpace::Linear);
            if (!place->second) Log::Warning("Renderer", "the picture '" + name + "' on the screen could not be read, it is drawn as a plain colour");
        }
        return place->second.get();
    }

    RHI::ITexture* ScreenPass::LettersOf(FrameContext& ctx, const std::shared_ptr<Font>& font)
    {
        Letters& l = m_Letters[font.get()];
        if (l.font.lock() != font) l = { font, nullptr, 0 };                   // (another font where an old one was)
        if (l.texture && l.version == font->GetVersion()) return l.texture.get();
        if (!l.texture || l.texture->GetHeight() != font->AtlasHeight())
        {
            RHI::TextureDesc desc;
            desc.format = RHI::TextureFormat::R8_UNORM;
            desc.width = Font::kAtlasWidth;
            desc.height = font->AtlasHeight();
            desc.initialData = font->Pixels().data();
            desc.debugName = "Screen.Letters";
            try { l.texture = ctx.services->device->CreateTexture(desc); }
            catch (const std::exception& e) { l.texture = nullptr; Log::Error("Renderer", std::string("ScreenPass: ") + e.what()); }
        }
        else l.texture->UpdateRegion(font->Pixels().data(), 0, 0, Font::kAtlasWidth, font->AtlasHeight());
        l.version = font->GetVersion();
        return l.texture.get();
    }

    void ScreenPass::Programs(const FrameContext& ctx, std::vector<const char*>& programs) const
    {
        if (ctx.screen) programs.push_back(ShaderCache::kScreenPixelShader);
    }

    void ScreenPass::EndFrame()
    {
        std::erase_if(m_Letters, [](const auto& kept) { return kept.second.font.expired(); });
    }

    void ScreenPass::Declare(const FrameContext& ctx, PassUse& use) const
    {
        if (ctx.screen && !ctx.screen->Empty()) use.Changes(FramePicture::Output);
    }

    void ScreenPass::Execute(FrameContext& ctx)
    {
        RHI::ICommandBuffer* cmd = ctx.cmd;
        RHI::ITexture* output = ctx.pictures[FramePicture::Output];
        if (!cmd || !m_Constants || !output) return;
        for (const std::string& name : ctx.screen->pictures) PictureOf(ctx, name);
        if (ctx.screen->draws.empty()) return;

        // everything in one buffer; what follows another with the same texture is one draw with it
        struct Batch { RHI::ITexture* texture; bool letters; uint32_t first, count; };
        std::vector<Batch> batches;
        std::vector<ScreenQuad> quads;
        const auto add = [&](RHI::ITexture* texture, bool letters, const std::vector<ScreenQuad>& more)
        {
            if (more.empty()) return;
            if (batches.empty() || batches.back().texture != texture || batches.back().letters != letters)
                batches.push_back({ texture, letters, static_cast<uint32_t>(quads.size()), 0 });
            batches.back().count += static_cast<uint32_t>(more.size());
            quads.insert(quads.end(), more.begin(), more.end());
        };
        for (const ScreenDraw& d : ctx.screen->draws)
        {
            if (d.font)
            {
                if (RHI::ITexture* letters = LettersOf(ctx, d.font)) add(letters, true, d.quads);
                continue;
            }
            RHI::ITexture* picture = d.picture.empty() ? nullptr : PictureOf(ctx, d.picture);
            add(picture, false, ScreenDrawing::Quads(d, picture ? static_cast<float>(picture->GetWidth()) : 0.0f, picture ? static_cast<float>(picture->GetHeight()) : 0.0f));
        }
        if (quads.empty()) return;

        const std::shared_ptr<RHI::IPipeline> pipeline =
            ctx.services->resources->GetFullscreenPipeline(ctx.services->shaders->GetPostProcessShader(ShaderCache::kScreenPixelShader), RHI::BlendMode::Premultiplied);
        RHI::ISampler* clamp = ctx.services->resources->GetLinearClampSampler();
        if (!pipeline || !clamp) return;
        if (!m_Quads || quads.size() > m_Capacity)
        {
            uint32_t capacity = 256;
            while (capacity < quads.size()) capacity *= 2;
            m_Quads = ctx.services->resources->GetOrCreateStructuredBuffer("Screen.Quads", sizeof(ScreenQuad), capacity);
            m_Capacity = m_Quads ? capacity : 0;
            if (!m_Quads) return;
        }
        if (!m_Quads->Update(quads.data(), static_cast<uint32_t>(quads.size() * sizeof(ScreenQuad)), 0)) return;

        cmd->SetRenderTarget(output, nullptr);
        RHI::ViewportDesc vp;
        vp.width = static_cast<float>(output->GetWidth());
        vp.height = static_cast<float>(output->GetHeight());
        vp.minDepth = 0.0f;
        vp.maxDepth = 1.0f;
        cmd->SetViewport(vp);
        cmd->SetPipeline(pipeline.get());
        for (const RHI::ShaderStage stage : { RHI::ShaderStage::Vertex, RHI::ShaderStage::Pixel })
        {
            cmd->SetConstantBuffer(m_Constants.get(), CB_Post_Process, stage);
            cmd->SetBuffer(m_Quads.get(), SRV_ScreenQuads, stage);
        }
        cmd->SetSampler(clamp, 2, RHI::ShaderStage::Pixel);
        for (const Batch& b : batches)
        {
            ScreenConstants c{};
            c.view[0] = vp.width;
            c.view[1] = vp.height;
            c.atlas[0] = b.texture ? static_cast<float>(b.texture->GetWidth()) : 1.0f;
            c.atlas[1] = b.texture ? static_cast<float>(b.texture->GetHeight()) : 1.0f;
            c.first = b.first;
            if (!m_Constants->Update(&c, sizeof(c), 0)) break;
            cmd->SetTexture(b.texture, SRV_PostSource, RHI::ShaderStage::Pixel);
            cmd->DrawInstanced(6, b.count, 0, 0);
            ++ctx.stats.drawCalls;
        }
        cmd->SetTexture(nullptr, SRV_PostSource, RHI::ShaderStage::Pixel);
        cmd->SetBuffer(nullptr, SRV_ScreenQuads, RHI::ShaderStage::Vertex);
        cmd->SetBuffer(nullptr, SRV_ScreenQuads, RHI::ShaderStage::Pixel);
    }
}
