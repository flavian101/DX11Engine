#pragma once
#include "FramePictures.h"
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace DXEngine
{
    class RenderPass;
    class FrameContext;

    // ==================================================================
    // RenderGraph: the passes of a picture, and what they hand to each other (FramePicture).
    //
    // They run in the order they were added: two that draw into the same picture have no other order that could be worked out. Everything else
    // follows from what each says it reads, changes and makes, asked anew for every picture of every view (RenderPass::Declare):
    //
    //   * a pass with nothing to do is left out, and so is one whose pictures nobody looks at: the clouds when no sky is in view, the tone mapping
    //     of a picture that is taken as light
    //   * a pass that reads what only a later one makes, or nobody, is an error: it is said, and the pass is left out
    //   * a pass gets the pictures it named and no others (FramePictures)
    //   * a picture is let go of after the last pass that uses it, and its texture is free for the next (TexturePool)
    // ==================================================================
    class RenderGraph
    {
    public:
        // Returns the typed pass so the caller can keep a handle. Null if a pass with that name already exists.
        template<typename T, typename... Args>
        std::shared_ptr<T> AddPass(const std::string& name, Args&&... args)
        {
            auto pass = std::make_shared<T>(std::forward<Args>(args)...);
            return Add(name, pass) ? pass : nullptr;
        }

        bool Initialize(FrameContext& ctx);
        // One picture of one view: 'wanted' is what it is drawn for. That one is there afterwards, the others are not.
        void Execute(FrameContext& ctx, FramePicture wanted);
        void EndFrame();
        void Shutdown();

        std::vector<std::shared_ptr<RenderPass>> Passes() const;

        // What was decided for the last picture, pass by pass
        enum class Decision : uint8_t
        {
            Runs,
            NothingToDo,        // it said so
            NobodyLooks,        // at what it would have made
            Missing             // it needs a picture that nobody has made before it
        };
        struct Step
        {
            std::string name;
            PictureMask reads = 0, makes = 0;        // (one it changes is in both)
            Decision    decision = Decision::NothingToDo;
        };
        const std::vector<Step>& LastPlan() const { return m_Plan; }
        // Decides, and runs nothing.
        const std::vector<Step>& Plan(const FrameContext& ctx, FramePicture wanted);

        std::string GetDebugInfo() const;            // the last plan in words

    private:
        bool Add(const std::string& name, std::shared_ptr<RenderPass> pass);

        std::vector<std::shared_ptr<RenderPass>> m_Passes;
        std::vector<Step> m_Plan;                    // one for each
        std::vector<PictureMask> m_Absent, m_Later;  // what each asked for in vain; what is used after each (kept for their memory)
        bool m_Initialized = false;
    };
}
