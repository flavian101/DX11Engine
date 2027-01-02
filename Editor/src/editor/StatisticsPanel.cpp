#include "dxpch.h"
#include "StatisticsPanel.h"
#include "EditorContext.h"
#include "EditorTheme.h"
#include "PropertyGrid.h"
#include "core/CpuProfiler.h"
#include "renderer/Core/GpuTimings.h"
#include "renderer/Core/RenderTypes.h"
#include "renderer/Impostors/ImpostorSystem.h"
#include "renderer/Renderer.h"
#include "renderer/ShaderCache.h"
#include "resources/texture/TextureCache.h"
#include "resources/texture/TextureStreaming.h"
#include "RHI/GraphicsDevice.h"
#include <cstring>
#include <vector>

#include "imgui.h"

namespace DXEngine
{
    namespace
    {
        // a counter that must be zero in a healthy scene: red when it is not
        void Warn(const char* label, uint32_t count)
        {
            if (count == 0) return;
            PropertyGrid::Label(label);
            ImGui::TextColored(EditorTheme::Colors().danger, "%u", count);
        }

        // GPU milliseconds per pass, from timestamp queries read back a few frames late. The averages move slowly on purpose:
        // they are what to compare when a setting is switched (the depth pre-pass, light culling, shadow resolution).
        void DrawGpuTimings(EditorContext& ctx)
        {
            if (!ctx.renderer->IsGpuProfilingAvailable())
            {
                ImGui::TextDisabled("This device cannot create timestamp queries.");
                return;
            }

            bool enabled = ctx.renderer->IsGpuProfilingEnabled();
            if (ImGui::Checkbox("Measure GPU time", &enabled)) ctx.renderer->SetGpuProfilingEnabled(enabled);
            if (!enabled) return;

            const GpuFrameTimings& t = ctx.renderer->GetGpuTimings();
            if (!t.valid)
            {
                ImGui::TextDisabled("Waiting for the first measurement...");
                return;
            }

            if (PropertyGrid::Begin("gpu"))
            {
                PropertyGrid::Text("Total", "%.2f ms  (avg %.2f)", t.totalMs, t.avgTotalMs);
                for (const GpuScopeTiming& s : t.scopes)
                {
                    char value[48];
                    snprintf(value, sizeof(value), "%.2f ms  (avg %.2f)", s.ms, s.avgMs);
                    PropertyGrid::Text(s.name.c_str(), "%s", value);
                }
                if (t.droppedScopes)
                    Warn("Scopes not timed", t.droppedScopes);
                PropertyGrid::End();
            }
        }

        // The main thread's milliseconds per scope (CpuProfiler), nested like the frame. Read with the GPU time below: a frame that is slow while
        // the GPU waits is spent here, and the widest line says where.
        void DrawCpuTimings()
        {
            bool enabled = CpuProfiler::IsEnabled();
            if (ImGui::Checkbox("Measure CPU time", &enabled)) CpuProfiler::SetEnabled(enabled);
            if (!enabled) return;

            const std::vector<CpuProfiler::Entry>& frame = CpuProfiler::Frame();
            const double total = CpuProfiler::SmoothedFrameMs();
            double present = 0.0;
            for (const CpuProfiler::Entry& e : frame)
                if (e.depth == 0 && std::strncmp(e.name, "Present", 7) == 0) present = e.smoothedMs;

            ImGui::Text("Frame %.2f ms on the CPU", total);
            ImGui::SameLine();
            if (ImGui::SmallButton("Copy")) ImGui::SetClipboardText(CpuProfiler::Report().c_str());
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Copies this table as text");
            if (total > 0.0)
            {
                const EditorTheme::Palette& pal = EditorTheme::Colors();
                // Present blocks while the GPU is still busy (or for V-Sync): most of the frame there means the GPU (or V-Sync) is the limit.
                if (present > total * 0.4)
                    ImGui::TextColored(pal.textDim, "Waiting for the GPU or V-Sync %.0f%% of the frame: the GPU side is the limit.", 100.0 * present / total);
                else
                    ImGui::TextColored(pal.textDim, "The main thread is busy %.0f%% of the frame: the CPU side is the limit.", 100.0 * (total - present) / total);
            }

            const ImGuiTableFlags flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_SizingStretchProp;
            if (ImGui::BeginTable("cputime", 3, flags))
            {
                ImGui::TableSetupColumn("Scope", ImGuiTableColumnFlags_WidthStretch, 3.0f);
                ImGui::TableSetupColumn("ms", ImGuiTableColumnFlags_WidthStretch, 1.0f);
                ImGui::TableSetupColumn("calls", ImGuiTableColumnFlags_WidthStretch, 0.6f);
                ImGui::TableHeadersRow();
                for (const CpuProfiler::Entry& e : frame)
                {
                    ImGui::TableNextRow();
                    ImGui::TableNextColumn();
                    ImGui::Indent(static_cast<float>(e.depth) * 12.0f * EditorTheme::Scale() + 0.001f);
                    ImGui::TextUnformatted(e.name);
                    ImGui::Unindent(static_cast<float>(e.depth) * 12.0f * EditorTheme::Scale() + 0.001f);
                    ImGui::TableNextColumn();
                    const bool heavy = total > 0.0 && e.smoothedMs > total * 0.15;
                    if (heavy) ImGui::TextColored(EditorTheme::Colors().warning, "%.2f", e.smoothedMs);
                    else       ImGui::Text("%.2f", e.smoothedMs);
                    ImGui::TableNextColumn();
                    ImGui::Text("%u", e.calls);
                }
                ImGui::EndTable();
            }
        }

        // Shaders: hot reload and the variants, and the compile errors with the compiler's own messages (open by itself while there are any).
        void DrawShaders(EditorContext& ctx)
        {
            const std::shared_ptr<ShaderCache> shaders = ctx.renderer->GetShaderCache();
            if (!shaders) return;
            const std::vector<ShaderCompileError> errors = shaders->GetErrors();
            const EditorTheme::Palette& pal = EditorTheme::Colors();

            ImGui::PushStyleColor(ImGuiCol_Text, errors.empty() ? ImGui::GetStyleColorVec4(ImGuiCol_Text) : pal.danger);
            char title[48];
            snprintf(title, sizeof(title), errors.empty() ? "Shaders###shaders" : "Shaders (%zu error%s)###shaders", errors.size(), errors.size() == 1 ? "" : "s");
            const bool open = PropertyGrid::Section(title, !errors.empty());
            ImGui::PopStyleColor();
            if (!open) return;

            const ShaderCacheStats& st = shaders->GetStats();
            if (PropertyGrid::Begin("shaders"))
            {
                PropertyGrid::Text("Hot reload", "%s", shaders->GetConfig().enableHotReload ? "on: a saved shader file is rebuilt automatically" : "off");
                PropertyGrid::Text("Variants", "%zu built, %zu rebuilt after a change", st.totalVariants, st.hotReloads);
                if (const size_t making = shaders->Making())
                    PropertyGrid::Text("Being made", "%zu (what needs them is drawn with the nearest one, or left out, until then)", making);
                PropertyGrid::Text("Lookups", "%zu hits, %zu misses", st.cacheHits, st.cacheMisses);
                PropertyGrid::End();
            }
            if (ImGui::Button("Rebuild all shaders"))
                shaders->ReloadAllShaders();

            for (const ShaderCompileError& error : errors)
            {
                ImGui::Spacing();
                ImGui::TextColored(pal.danger, "%s", error.file.c_str());
                ImGui::PushTextWrapPos(0.0f);
                ImGui::TextUnformatted(error.message.c_str());
                ImGui::PopTextWrapPos();
            }
            if (!errors.empty())
                ImGui::TextColored(pal.textDim, "The old version keeps drawing until this compiles.");
        }

        void DrawStatistics(EditorContext& ctx)
        {
            if (PropertyGrid::Section("Last frame") && PropertyGrid::Begin("stats"))
            {
                const RenderStatistics& st = ctx.renderer->GetStats();
                const float fps = ImGui::GetIO().Framerate;
                PropertyGrid::Text("Frame", "%.1f FPS  (%.2f ms)", fps, fps > 0.0f ? 1000.0f / fps : 0.0f);
                PropertyGrid::Text("Objects", "%u drawn, %u culled", st.objectsSubmitted, st.objectsCulled);
                if (st.objectsCoarser || st.objectsTooSmall)
                    PropertyGrid::Text("Levels of detail", "%u objects coarser, %u too small to draw", st.objectsCoarser, st.objectsTooSmall);
                if (st.impostorsDrawn)
                    PropertyGrid::Text("Pictures far away", "%u things, of %u models (%.0f MB)", st.impostorsDrawn, ctx.renderer->ImpostorsReady(),
                                       ctx.renderer->ImpostorsReady() * ImpostorSystem::kMegabytes);
                PropertyGrid::Text("Draw calls", "%u", st.drawCalls);
                PropertyGrid::Text("Triangles", "%u", st.trianglesRendered);
                PropertyGrid::Text("State changes", "%u pipeline, %u material", st.pipelineChanges, st.materialChanges);
                PropertyGrid::Text("Lights", "%u directional, %u local", st.directionalLights, st.localLights);
                if (st.clusterAssignments)
                    PropertyGrid::Text("Clusters", "%u assignments, max %u in one", st.clusterAssignments, st.clusterMaxLights);
                if (st.shadowViews)
                    PropertyGrid::Text("Shadows", "%u directional, %u local, %u views", st.shadowedDirectional, st.shadowedLocal, st.shadowViews);
                Warn("Lights dropped", st.lightsDropped);
                Warn("Cluster pairs dropped", st.clusterDropped);
                Warn("Shadow lights dropped", st.shadowLightsDropped);
                PropertyGrid::End();
            }
            if (PropertyGrid::Section("Memory and loading") && PropertyGrid::Begin("memory"))
            {
                if (const std::shared_ptr<RHI::IGraphicsDevice> device = ctx.renderer->GetDevice())
                {
                    const RHI::IGraphicsDevice::MemoryStats memory = device->GetMemoryStats();
                    PropertyGrid::Text("GPU", "%s", device->GetCapabilities().deviceName.c_str());
                    if (memory.budget) PropertyGrid::Text("In use", "%.0f of %.0f MB", memory.inUse / (1024.0 * 1024.0), memory.budget / (1024.0 * 1024.0));
                    PropertyGrid::Text("Textures", "%u, %.0f MB", memory.textureCount, memory.textureMemory / (1024.0 * 1024.0));
                }
                // only the detail of each picture that is seen
                TextureStreaming::Settings streaming = TextureStreaming::GetSettings();
                if (PropertyGrid::Checkbox("Only the detail seen", streaming.enabled, "Reads the finest levels of a picture only when something with it is close, and lets them go when memory\nruns short. Off: every picture is there in full."))
                    TextureStreaming::SetSettings(streaming);
                if (streaming.enabled)
                {
                    const TextureStreaming::Stats s = TextureStreaming::GetStats();
                    PropertyGrid::Text("Pictures", "%.0f of %.0f MB, %u of %u in full", s.held / (1024.0 * 1024.0), s.all / (1024.0 * 1024.0), s.whole, s.pictures);
                    if (s.limit) PropertyGrid::Text("They may take", "%.0f MB", s.limit / (1024.0 * 1024.0));
                    if (s.loading || s.tooCoarse) PropertyGrid::Text("Not sharp yet", "%u (%u on their way)", s.tooCoarse, s.loading);
                }
                // the cooked texture cache, this run: a first load cooks (compresses on the GPU), later ones read
                const TextureCache::Stats cache = TextureCache::GetStats();
                PropertyGrid::Text("Texture cache", "%u read, %u cooked", cache.read, cache.written);
                if (cache.compressed)
                    PropertyGrid::Text("Compressed", "%u to BC7 (%u on the GPU) in %.1f s", cache.compressed, cache.onGpu, cache.compressSeconds);
                const std::string folder = TextureCache::Directory();
                PropertyGrid::Text("Cache folder", "%s", folder.empty() ? "(off)" : folder.c_str());
                PropertyGrid::End();
            }
            if (PropertyGrid::Section("CPU time", false))
                DrawCpuTimings();
            if (PropertyGrid::Section("GPU time", false))
                DrawGpuTimings(ctx);
            DrawShaders(ctx);
        }
    }

    void StatisticsPanel::OnImGui(EditorContext& ctx, bool* open)
    {
        if (open && !*open) return;
        if (ImGui::Begin("Statistics", open) && ctx.renderer)
            DrawStatistics(ctx);
        ImGui::End();
    }
}
