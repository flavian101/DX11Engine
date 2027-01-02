#include "dxpch.h"
#include "core/CpuProfiler.h"
#include "core/Log.h"
#include "RenderGraph.h"
#include "GpuProfiler.h"
#include "RenderPass.h"
#include "FrameContext.h"
#include <algorithm>
#include <set>

namespace DXEngine
{
    namespace
    {
        std::string NamesOf(PictureMask pictures)
        {
            std::string names;
            for (uint32_t i = 0; i < static_cast<uint32_t>(FramePicture::Count); ++i)
                if (pictures & (1u << i)) names += (names.empty() ? "" : ", ") + std::string(NameOf(static_cast<FramePicture>(i)));
            return names;
        }

        void SayOnce(const std::string& message)                 // (a wrong order is wrong in every picture)
        {
            static std::set<std::string> said;
            if (said.insert(message).second) Log::Error("Renderer", message);
        }
    }

    bool RenderGraph::Add(const std::string& name, std::shared_ptr<RenderPass> pass)
    {
        if (!pass || std::any_of(m_Plan.begin(), m_Plan.end(), [&](const Step& s) { return s.name == name; }))
        {
            Log::Warning("Renderer", "RenderGraph::AddPass - null pass or duplicate name: " + name);
            return false;
        }
        m_Passes.push_back(std::move(pass));
        m_Plan.push_back({ name });
        m_Initialized = false;
        return true;
    }

    bool RenderGraph::Initialize(FrameContext& ctx)
    {
        for (size_t i = 0; i < m_Passes.size(); ++i)
            if (!m_Passes[i]->Initialize(ctx))
            {
                Log::Error("Renderer", "pass failed to initialize: " + m_Plan[i].name);
                return false;
            }
        m_Initialized = true;
        return true;
    }

    const std::vector<RenderGraph::Step>& RenderGraph::Plan(const FrameContext& ctx, FramePicture wanted)
    {
        // ---- from the first to the last: what each does, and whether what it needs is there
        PictureMask made = 0;
        m_Absent.assign(m_Passes.size(), 0);
        for (size_t i = 0; i < m_Passes.size(); ++i)
        {
            Step& step = m_Plan[i];
            PassUse use(made);
            m_Passes[i]->Declare(ctx, use);
            step.reads = use.Read();
            step.makes = use.Made();
            step.decision = step.makes ? Decision::NobodyLooks : Decision::NothingToDo;
            m_Absent[i] = use.Asked() & ~made;
            if (step.makes && (step.reads & ~made))
            {
                step.decision = Decision::Missing;
                SayOnce("the pass '" + step.name + "' needs what no pass before it makes: " + NamesOf(step.reads & ~made));
                continue;                                        // (and so it makes nothing)
            }
            made |= step.makes;
            // one of them asked for this before it was there: it did without what it could have had
            for (size_t before = 0; step.makes && before < i; ++before)
                if (const PictureMask late = m_Absent[before] & step.makes)
                    SayOnce("the pass '" + m_Plan[before].name + "' asks for what '" + step.name + "' makes only after it: " + NamesOf(late));
        }

        // ---- from the last to the first: who makes something that is looked at
        PictureMask needed = MaskOf(wanted);
        for (size_t i = m_Plan.size(); i-- > 0;)
        {
            Step& step = m_Plan[i];
            if (step.decision != Decision::NobodyLooks || !(step.makes & needed)) continue;
            step.decision = Decision::Runs;
            needed = (needed & ~step.makes) | step.reads;
        }
        return m_Plan;
    }

    void RenderGraph::Execute(FrameContext& ctx, FramePicture wanted)
    {
        if (!m_Initialized) return;
        Plan(ctx, wanted);

        // ---- which pictures somebody uses after each
        PictureMask later = MaskOf(wanted);
        m_Later.resize(m_Plan.size());
        for (size_t i = m_Plan.size(); i-- > 0;)
        {
            m_Later[i] = later;
            if (m_Plan[i].decision == Decision::Runs) later |= m_Plan[i].reads | m_Plan[i].makes;
        }

        GpuProfiler* gpu = (ctx.services && ctx.cmd) ? ctx.services->profiler.get() : nullptr;
        for (size_t i = 0; i < m_Passes.size(); ++i)
        {
            const Step& step = m_Plan[i];
            if (step.decision != Decision::Runs) continue;
            {
                // every pass is one GPU timing scope, named like its step
                if (gpu) gpu->BeginScope(*ctx.cmd, step.name);
                CpuProfiler::Scope cpu(CpuProfiler::Intern(step.name));
                ctx.pictures.BeginPass(step.name.c_str(), step.reads | m_Absent[i], step.makes);      // (what it asked for and there is not is null, and no mistake)
                m_Passes[i]->Execute(ctx);
                ctx.pictures.EndPass();
                if (gpu) gpu->EndScope(*ctx.cmd);
            }
            ctx.pictures.Drop(~m_Later[i]);
        }
        ctx.pictures.Drop(~MaskOf(wanted));
    }

    void RenderGraph::EndFrame() { for (auto& pass : m_Passes) pass->EndFrame(); }

    void RenderGraph::Shutdown()
    {
        for (auto& pass : m_Passes) pass->Shutdown();
        m_Passes.clear();
        m_Plan.clear();
        m_Initialized = false;
    }

    std::vector<std::shared_ptr<RenderPass>> RenderGraph::Passes() const { return m_Passes; }

    std::string RenderGraph::GetDebugInfo() const
    {
        std::string text = "RenderGraph, the last picture\n";
        for (const Step& step : m_Plan)
        {
            text += "  " + step.name + ": ";
            switch (step.decision)
            {
            case Decision::NothingToDo: text += "nothing to do"; break;
            case Decision::NobodyLooks: text += "left out, nobody looks at its " + NamesOf(step.makes); break;
            case Decision::Missing:     text += "left out, it needs what is not there"; break;
            case Decision::Runs:
                if (step.reads & ~step.makes) text += "reads " + NamesOf(step.reads & ~step.makes) + "; ";
                if (step.reads & step.makes)  text += "changes " + NamesOf(step.reads & step.makes) + "; ";
                if (step.makes & ~step.reads) text += "makes " + NamesOf(step.makes & ~step.reads) + "; ";
                break;
            }
            text += "\n";
        }
        return text;
    }
}
