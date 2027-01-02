#pragma once
#include "RHI/GraphicsTypes.h"
#include <cstdint>
#include <memory>
#include <vector>

namespace DXEngine
{
    namespace RHI { class IGraphicsDevice; class ITexture; }

    // ==================================================================
    // TexturePool: textures that are needed for a part of one picture: a blurred copy, a mask, what one pass hands to the next. Whoever needs one
    // takes it and lets go of it; the next who asks for the same size and format gets the same texture, in the same picture or for another view.
    //
    // WHAT IS IN IT is whatever the last one left: clear it, or write all of it. And leave it bound to nothing that reads it.
    //
    // Nobody has to say when a texture is no longer needed: that is when the pointer goes. One that nobody took for a few frames is thrown away
    // (a view was resized, a setting turned off).
    // ==================================================================
    class TexturePool
    {
    public:
        explicit TexturePool(std::shared_ptr<RHI::IGraphicsDevice> device) : m_Device(std::move(device)) {}

        // Null when it cannot be made (said once for each name). 'desc.debugName' is that of whoever had it made first.
        std::shared_ptr<RHI::ITexture> Take(const RHI::TextureDesc& desc);

        void EndFrame();                                     // once a frame, whatever was drawn in it
        void Clear() { m_Textures.clear(); }                 // (those in use stay with who has them)

        size_t   Count() const { return m_Textures.size(); }
        uint64_t Made() const { return m_Made; }             // ever: it stands still while nothing changes

        // A view that is being resized has other textures in every frame: they must not pile up.
        static constexpr uint32_t kFramesKept = 4;

    private:
        struct Kept
        {
            RHI::TextureDesc desc;
            std::shared_ptr<RHI::ITexture> texture;          // (in use while somebody else has it, too)
            uint32_t idle = 0;                               // frames that nobody took it
        };
        std::shared_ptr<RHI::IGraphicsDevice> m_Device;
        std::vector<Kept> m_Textures;
        uint64_t m_Made = 0;
    };
}
