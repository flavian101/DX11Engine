#pragma once
#include "FramePictures.h"
#include <memory>
#include <string>
#include <vector>

namespace DXEngine
{
    class FrameContext;

    // ==================================================================
    // What a pass does with the pictures of this view. RenderGraph hands one to RenderPass::Declare.
    // ==================================================================
    class PassUse
    {
    public:
        explicit PassUse(PictureMask made) : m_Made(made) {}

        // Has a pass before this one made it in this view?
        bool Has(FramePicture picture) { m_Asked |= MaskOf(picture); return (m_Made & MaskOf(picture)) != 0; }

        void Reads(FramePicture picture)   { m_Reads |= MaskOf(picture); }
        // Goes on with what is in it: draws over it, or looks at it and puts another in its place.
        void Changes(FramePicture picture) { m_Reads |= MaskOf(picture); m_Makes |= MaskOf(picture); }
        // For what it can do without: reads it when a pass before this one has made it. False: there is none.
        bool MayRead(FramePicture picture) { if (Has(picture)) { Reads(picture); return true; } return false; }
        // A new one: whatever was there before is gone.
        void Makes(FramePicture picture)   { m_Makes |= MaskOf(picture); }

        PictureMask Read() const  { return m_Reads; }
        PictureMask Made() const  { return m_Makes; }
        PictureMask Asked() const { return m_Asked | m_Reads; }

    private:
        PictureMask m_Made;                              // by the passes before
        PictureMask m_Asked = 0, m_Reads = 0, m_Makes = 0;
    };

    // ==================================================================
    // RenderPass: GPU work. One pass, one responsibility.
    //
    // Lifecycle
    //   Initialize()  once, when everything it needs is there (create persistent GPU objects)
    //   Declare()     for every picture of every view: what it will read, change and make. A pass that makes and changes nothing has nothing to
    //                 do for this view, and does not run; nor does one whose pictures nobody looks at afterwards.
    //   Execute()     issues the GPU commands
    //   Shutdown()    once, release GPU objects
    //
    // Passes talk ONLY through FrameContext. They never hold another pass. WHETHER there is something to do (a setting, an empty list) is said in
    // Declare alone; Execute only makes sure of what can fail (a shader that does not compile, a texture there is no memory for).
    // ==================================================================
    class RenderPass
    {
    public:
        virtual ~RenderPass() = default;

        virtual bool Initialize(FrameContext& ctx) { return true; }
        virtual void Declare(const FrameContext& ctx, PassUse& use) const = 0;
        virtual void Execute(FrameContext& ctx) = 0;
        virtual void EndFrame()                    {}        // once a frame, whether it ran or not: to let go of what nobody has any more
        virtual void Shutdown()                    {}

        // Adds the post-process programs (ShaderCache::GetPostProcessShader) it will draw this view's pictures with: they are made before the first one.
        // By the settings, not by what is in view: the next picture may look another way.
        virtual void Programs(const FrameContext& ctx, std::vector<const char*>& programs) const {}
    };
}
