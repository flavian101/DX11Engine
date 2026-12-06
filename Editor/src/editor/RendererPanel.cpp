#include "dxpch.h"
#include "RendererPanel.h"
#include "EditorTheme.h"
#include "PlatformDialogs.h"
#include "PropertyGrid.h"
#include "SceneEditing.h"
#include "renderer/Renderer.h"
#include "renderer/ShaderCache.h"
#include "renderer/Core/RenderTypes.h"
#include "renderer/Environment/EnvironmentMap.h"
#include "renderer/Environment/SceneEnvironmentSync.h"
#include "scene/Scene.h"
#include <filesystem>
#include "resources/texture/ImageDecode.h"
#include "assets/AssetNames.h"
#include "resources/material/Material.h"
#include "resources/mesh/Mesh.h"
#include "RHI/GraphicsDevice.h"

#include "imgui.h"

namespace DXEngine
{
    namespace
    {
        // Resolutions the renderer rounds to anyway (powers of two).
        bool ResolutionRow(const char* label, uint32_t& value)
        {
            static const uint32_t kSizes[] = { 128, 256, 512, 1024, 2048, 4096 };
            PropertyGrid::Label(label);
            ImGui::PushID(label);
            bool changed = false;
            char preview[16];
            snprintf(preview, sizeof(preview), "%u", value);
            if (ImGui::BeginCombo("##v", preview))
            {
                for (uint32_t size : kSizes)
                {
                    char item[16];
                    snprintf(item, sizeof(item), "%u", size);
                    if (ImGui::Selectable(item, value == size)) { value = size; changed = true; }
                }
                ImGui::EndCombo();
            }
            ImGui::PopID();
            return changed;
        }

        bool IntSlider(const char* label, uint32_t& value, int min, int max)
        {
            PropertyGrid::Label(label);
            ImGui::PushID(label);
            int v = static_cast<int>(value);
            const bool changed = ImGui::SliderInt("##v", &v, min, max);
            if (changed) value = static_cast<uint32_t>(v);
            ImGui::PopID();
            return changed;
        }

        // a counter that must be zero in a healthy scene: red when it is not
        void Warn(const char* label, uint32_t count)
        {
            if (count == 0) return;
            PropertyGrid::Label(label);
            ImGui::TextColored(EditorTheme::Colors().danger, "%u", count);
        }

        bool DrawEnvironment(RenderEnvironment& env)
        {
            bool changed = false;
            if (PropertyGrid::Begin("environment"))
            {
                // With a sky the ambient is a diffuse-only fill under the sky's light; without one it is the whole environment.
                changed |= PropertyGrid::Color3("Ambient fill colour", &env.ambientColor.x);
                changed |= PropertyGrid::Slider("Ambient fill", env.ambientIntensity, 0.0f, 2.0f);
                // 1 = neutral (a uniform sky of radiance L lights a white surface with L); the sky dome has its own slider
                changed |= PropertyGrid::Slider("IBL strength", env.iblIntensity, 0.0f, 4.0f);
                changed |= PropertyGrid::Slider("Reflections", env.reflectionIntensity, 0.0f, 1.0f);      // dims only
                changed |= PropertyGrid::Slider("Sky dome", env.skyIntensity, 0.0f, 4.0f);
                changed |= PropertyGrid::Slider("Gamma", env.gamma, 1.0f, 3.0f);

                static const char* kModes[] = { "None (every pixel loops all lights)", "Clustered", "Cluster heat map" };
                int mode = static_cast<int>(env.lightCulling);
                if (PropertyGrid::Combo("Light culling", mode, kModes, 3))
                {
                    env.lightCulling = static_cast<LightCullingMode>(mode);
                    changed = true;
                }
                // Draws the opaque geometry depth-only first so the lit pixel shader runs once per visible pixel.
                // Costs a second vertex pass: worth it with overdraw and many lights, not for a near-empty scene.
                changed |= PropertyGrid::Checkbox("Depth pre-pass", env.depthPrepass);
                PropertyGrid::End();
            }
            // Back to the neutral values (IBL 1, reflections 1, sky 1, a faint ambient floor): the starting point for judging a scene.
            if (ImGui::Button("Reset ambient, IBL and sky"))
            {
                const RenderEnvironment neutral;
                env.ambientColor = neutral.ambientColor;           env.ambientIntensity = neutral.ambientIntensity;
                env.iblIntensity = neutral.iblIntensity;           env.reflectionIntensity = neutral.reflectionIntensity;
                env.skyIntensity = neutral.skyIntensity;
                changed = true;
            }
            return changed;
        }

        // The six pictures of the sky dome's cube map, from the name the texture was loaded under ("cube:a|b|c|d|e|f"). False when the
        // scene has no sky dome, or its sky is not made of six files.
        bool DomeCubeFaces(Scene& scene, std::array<std::string, 6>& faces)
        {
            for (entt::entity id : scene.Registry().view<SkyboxComponent>())
            {
                Entity sky(id, &scene);
                const MeshRendererComponent* renderer = sky.TryGet<MeshRendererComponent>();
                if (!renderer) continue;
                std::shared_ptr<Material> material;
                if (!renderer->materials.empty()) material = renderer->materials[0];
                else if (renderer->mesh)          material = renderer->mesh->GetMaterial(0);
                if (!material) continue;
                const std::shared_ptr<RHI::ITexture> texture = material->GetTexture(TextureSlot::Environment);
                if (texture && AssetNames::ParseCubeMapName(texture->GetDebugName(), faces)) return true;
            }
            return false;
        }

        // The scene's image based lighting: a procedural sky, an HDR image or six pictures. The scene stores the RECIPE (and saves it
        // with the file); EnvironmentSync bakes it, on the CPU, about a second, so it happens when a slider is LET GO or a button is
        // pressed, never while a slider is dragged. True when the scene was changed (the editor records an undo step).
        bool DrawSky(Scene* scene, const EnvironmentSync* sync)
        {
            bool edited = false;
            static SceneEnvironment pending;          // the sliders' values, until "Build" commits them to the scene
            static SceneEnvironment lastSeen;
            static std::string fileError;

            if (!scene)
            {
                ImGui::TextDisabled("No scene: nothing to attach a sky to.");
                return false;
            }
            const SceneEnvironment current = scene->GetEnvironment();
            if (current != lastSeen)                  // the scene changed under the panel (open, undo, play): show its values
            {
                pending = current;
                lastSeen = current;
            }

            auto commit = [&](SceneEnvironment next) { scene->SetEnvironment(next); fileError.clear(); edited = true; };

            // The sun in the sky is also where the light comes from: pointing the scene's directional light at it keeps the sky, the
            // diffuse light (which has the sun in it) and the shadows telling the same story. Without it the sun sliders only move a
            // picture of the sun and the shadows stay where they were, which reads as "the settings do nothing".
            static bool aimLight = true;
            auto aim = [&](const SceneEnvironment& sun)
            {
                const EnvBake::Vec3 d = Environment::ProceduralSkyFor(sun).sunDirection;
                if (SceneEditing::AimDirectionalLightAtSun(*scene, DirectX::XMFLOAT3(d.x, d.y, d.z)).IsValid()) edited = true;
            };
            // the sun sliders' values as a procedural sky of the scene
            auto procedural = [&]()
            {
                SceneEnvironment next = current;
                next.sky = SceneEnvironment::Sky::Procedural;
                next.sunElevation = pending.sunElevation; next.sunAzimuth = pending.sunAzimuth;
                next.sunRadiance = pending.sunRadiance;   next.skyBrightness = pending.skyBrightness;
                return next;
            };

            bool released = false;                    // a slider was let go: the sky is rebuilt (while dragging it only shows the number)
            if (PropertyGrid::Begin("sky"))
            {
                PropertyGrid::Slider("Sun elevation", pending.sunElevation, 0.0f, 1.55f);
                released |= ImGui::IsItemDeactivatedAfterEdit();
                PropertyGrid::Slider("Sun azimuth", pending.sunAzimuth, -3.14f, 3.14f);
                released |= ImGui::IsItemDeactivatedAfterEdit();
                PropertyGrid::Slider("Sun radiance", pending.sunRadiance, 0.0f, 400.0f, "%.0f");
                released |= ImGui::IsItemDeactivatedAfterEdit();
                PropertyGrid::Slider("Sky brightness", pending.skyBrightness, 0.1f, 4.0f);
                released |= ImGui::IsItemDeactivatedAfterEdit();
                PropertyGrid::End();
            }
            ImGui::Checkbox("Aim the first directional light at the sun", &aimLight);
            if (released && current.sky == SceneEnvironment::Sky::Procedural)       // editing a procedural sky: it follows the sliders
            {
                const SceneEnvironment next = procedural();
                commit(next);
                if (aimLight) aim(next);
            }

            if (ImGui::Button("Build procedural sky"))
            {
                const SceneEnvironment next = procedural();
                commit(next);
                if (aimLight) aim(next);
            }
            ImGui::SameLine();
            if (ImGui::Button("Aim light at sun"))
                aim(current.sky == SceneEnvironment::Sky::Procedural ? current : procedural());
            ImGui::SameLine();
            if (ImGui::Button("Load HDR image..."))
            {
                const std::string path = PlatformDialogs::OpenEnvironmentFile();
                if (!path.empty())
                {
                    SceneEnvironment next = current;
                    next.sky = SceneEnvironment::Sky::Image;
                    // inside the project: stored relative, so the project folder can move
                    next.imagePath = Environment::StoredPath(path, std::filesystem::current_path().generic_string());
                    commit(next);
                }
            }
            ImGui::SameLine();
            // The pictures the sky dome is drawn from, as the light of the scene: without this the dome is only a picture and every
            // lit object, metals above all, has nothing around it to reflect.
            std::array<std::string, 6> domeFaces;
            const bool haveDomeFaces = DomeCubeFaces(*scene, domeFaces);
            ImGui::BeginDisabled(!haveDomeFaces);
            if (ImGui::Button("Light from sky dome images"))
            {
                SceneEnvironment next = current;
                next.sky = SceneEnvironment::Sky::Cube;
                const std::string root = std::filesystem::current_path().generic_string();
                for (size_t i = 0; i < 6; ++i) next.cubeFaces[i] = Environment::StoredPath(domeFaces[i], root);
                commit(next);
            }
            ImGui::EndDisabled();
            if (!haveDomeFaces && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                ImGui::SetTooltip("The scene has no sky dome made of six image files.\nSet one from the Content Browser (a skybox folder > Set as sky).");
            ImGui::SameLine();
            if (ImGui::Button("Remove"))
            {
                SceneEnvironment next = current;
                next.sky = SceneEnvironment::Sky::None;
                commit(next);
            }

            // Pictures of 8 bits end at 1.0: a sun and a white cloud are the same value, and every reflection is flat. This raises what
            // is near white (it needs a rebake: applied when the slider is let go).
            if (PropertyGrid::Begin("ldr"))
            {
                PropertyGrid::Slider("HDR highlight boost", pending.ldrHighlightBoost, 1.0f, 32.0f, "%.1f");
                const bool boostReleased = ImGui::IsItemDeactivatedAfterEdit();
                PropertyGrid::End();
                if (boostReleased && (current.sky == SceneEnvironment::Sky::Image || current.sky == SceneEnvironment::Sky::Cube))
                {
                    SceneEnvironment next = current;
                    next.ldrHighlightBoost = pending.ldrHighlightBoost;
                    commit(next);
                }
            }
            ImGui::TextDisabled("For 8-bit images and six-picture skies only: how much brighter a white texel becomes (1 = off). A .hdr / .exr has its own range.");

            const std::string status = sync ? sync->Status() : std::string("No environment sync: the sky is not applied.");
            if (sync && sync->StatusIsError()) ImGui::TextColored(EditorTheme::Colors().danger, "%s", status.c_str());
            else                               ImGui::TextDisabled("%s", status.c_str());
            // The number to balance a sky against the sun by (an HDR image has its own scale; nothing else shows it): the sky's light on a white
            // surface facing up, next to what a sun lights a white surface with (intensity pi gives 1.0 facing it; times the sine of its height).
            if (sync && sync->SkyLightUp() > 0.0f)
            {
                const float skyUp = sync->SkyLightUp() * current.iblIntensity;
                ImGui::TextDisabled("Sky light on a white surface facing up: %.2f  (a clear day: about 0.18 next to a sun of intensity %.1f at 45 degrees; "
                                    "much more and the shadows fill in and the picture goes flat, so lower IBL strength)",
                                    skyUp, Environment::kSunReferenceIntensity);
            }
            if (current.sky == SceneEnvironment::Sky::Image)
                ImGui::TextDisabled("Image: %s", current.imagePath.c_str());
            else if (current.sky == SceneEnvironment::Sky::Cube)
                ImGui::TextDisabled("Six images: %s ...", current.cubeFaces[0].c_str());
            ImGui::TextDisabled("Saved with the scene. The sky draws only if the scene has a sky dome; its light and reflections apply to every lit object either way.");
            return edited;
        }

        // The last pass of every picture: the scene is linear HDR light, this is how it becomes what the screen shows.
        bool DrawToneMapping(RenderEnvironment& env)
        {
            bool changed = false;
            if (PropertyGrid::Begin("tonemapping"))
            {
                const char* names[kToneMapperCount];
                for (uint32_t i = 0; i < kToneMapperCount; ++i)
                    names[i] = ToneMapperName(static_cast<ToneMapper>(i));
                int mapper = static_cast<int>(env.toneMapper);
                if (PropertyGrid::Combo("Tone mapper", mapper, names, static_cast<int>(kToneMapperCount)))
                {
                    env.toneMapper = static_cast<ToneMapper>(mapper);
                    changed = true;
                }
                changed |= PropertyGrid::Slider("Exposure (EV)", env.exposureEV, -6.0f, 6.0f);
                PropertyGrid::Text("Scale", "x %.3f", ExposureScale(env.exposureEV));
                PropertyGrid::End();
            }
            return changed;
        }

        bool DrawShadows(ShadowSettings& sh)
        {
            bool changed = false;
            if (PropertyGrid::Begin("shadows"))
            {
                changed |= PropertyGrid::Checkbox("Enabled", sh.enabled);
                PropertyGrid::Text("Atlas", "%u x %u (set in code)", sh.atlasSize, sh.atlasSize);
                PropertyGrid::End();
            }
            ImGui::BeginDisabled(!sh.enabled);

            ImGui::SeparatorText("Directional (cascades)");
            if (PropertyGrid::Begin("cascades"))
            {
                changed |= IntSlider("Cascades", sh.cascadeCount, 1, 4);
                changed |= ResolutionRow("Resolution", sh.cascadeResolution);
                changed |= PropertyGrid::Float("Max distance", sh.maxDistance, 1.0f, 5.0f, 500.0f, "%.0f m");
                changed |= PropertyGrid::Slider("Split lambda", sh.cascadeLambda, 0.0f, 1.0f);
                changed |= PropertyGrid::Slider("Fade", sh.fadeFraction, 0.0f, 0.5f);
                changed |= PropertyGrid::Checkbox("Snap to texels", sh.snapToTexels);
                PropertyGrid::End();
            }

            ImGui::SeparatorText("Local lights");
            if (PropertyGrid::Begin("local"))
            {
                changed |= IntSlider("Max shadowed", sh.maxShadowedLocalLights, 0, 32);
                changed |= ResolutionRow("Spot resolution", sh.spotResolution);
                changed |= ResolutionRow("Point resolution", sh.pointFaceResolution);
                PropertyGrid::End();
            }

            ImGui::SeparatorText("Quality and bias");
            if (PropertyGrid::Begin("bias"))
            {
                changed |= IntSlider("PCF radius", sh.pcfRadius, 0, 3);
                changed |= PropertyGrid::Slider("Normal bias", sh.normalBias, 0.0f, 5.0f);
                changed |= PropertyGrid::Slider("Constant bias", sh.constantBias, 0.0f, 10.0f);
                PropertyGrid::Label("Raster depth bias");
                ImGui::PushID("rdb");
                changed |= ImGui::SliderInt("##v", &sh.rasterDepthBias, 0, 2000);
                ImGui::PopID();
                changed |= PropertyGrid::Slider("Raster slope bias", sh.rasterSlopeBias, 0.0f, 8.0f);
                changed |= PropertyGrid::Float("Caster extent", sh.casterExtent, 1.0f, 10.0f, 500.0f, "%.0f m");
                PropertyGrid::End();
            }
            ImGui::EndDisabled();
            return changed;
        }
    }

    // GPU milliseconds per pass, from timestamp queries read back a few frames late. The averages move slowly on purpose:
    // they are what to compare when a setting is switched (the depth pre-pass, light culling, shadow resolution).
    static void DrawGpuTimings()
    {
        if (!Renderer::Get().IsGpuProfilingAvailable())
        {
            ImGui::TextDisabled("This device cannot create timestamp queries.");
            return;
        }

        bool enabled = Renderer::Get().IsGpuProfilingEnabled();
        if (ImGui::Checkbox("Measure GPU time", &enabled)) Renderer::Get().SetGpuProfilingEnabled(enabled);
        if (!enabled) return;

        const GpuFrameTimings& t = Renderer::Get().GetGpuTimings();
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

    namespace
    {
        // Shaders: hot reload and the variants, and the compile errors with the compiler's own messages (open by itself while there are any).
        void DrawShaders()
        {
            const std::shared_ptr<ShaderCache> shaders = Renderer::Get().GetShaderCache();
            if (!shaders) return;
            const std::vector<ShaderCompileError> errors = shaders->GetErrors();
            const EditorTheme::Palette& pal = EditorTheme::Colors();

            if (errors.empty()) ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_Text));
            else                ImGui::PushStyleColor(ImGuiCol_Text, pal.danger);
            char title[48];
            snprintf(title, sizeof(title), errors.empty() ? "Shaders###shaders" : "Shaders (%zu error%s)###shaders", errors.size(), errors.size() == 1 ? "" : "s");
            const bool open = ImGui::CollapsingHeader(title, errors.empty() ? 0 : ImGuiTreeNodeFlags_DefaultOpen);
            ImGui::PopStyleColor();
            if (!open) return;

            const ShaderCacheStats& st = shaders->GetStats();
            if (PropertyGrid::Begin("shaders"))
            {
                PropertyGrid::Text("Hot reload", "%s", shaders->GetConfig().enableHotReload ? "on: a saved shader file is rebuilt automatically" : "off");
                PropertyGrid::Text("Variants", "%zu built, %zu rebuilt after a change", st.totalVariants, st.hotReloads);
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
    }

    bool RendererPanel::OnImGui(Scene* scene, const EnvironmentSync* sync, bool* open)
    {
        if (open && !*open) return false;
        if (!ImGui::Begin("Renderer", open))
        {
            ImGui::End();
            return false;
        }
        bool sceneEdited = false;

        RenderEnvironment env = Renderer::Get().GetEnvironment();
        bool changed = false;

        if (ImGui::CollapsingHeader("Display", ImGuiTreeNodeFlags_DefaultOpen) && PropertyGrid::Begin("display"))
        {
            bool wireframe = Renderer::Get().IsWireframeEnabled();
            if (PropertyGrid::Checkbox("Wireframe", wireframe)) Renderer::Get().EnableWireframe(wireframe);
            bool culling = Renderer::Get().IsFrustumCullingEnabled();
            if (PropertyGrid::Checkbox("Frustum culling", culling)) Renderer::Get().EnableFrustumCulling(culling);
            // waits for the display's refresh: no tearing and a capped frame rate; off shows what the GPU can really do
            bool vsync = Renderer::Get().IsVSyncEnabled();
            if (PropertyGrid::Checkbox("V-Sync", vsync)) Renderer::Get().SetVSync(vsync);
            PropertyGrid::End();
        }

        if (ImGui::CollapsingHeader("Lighting", ImGuiTreeNodeFlags_DefaultOpen))
            changed |= DrawEnvironment(env);

        if (ImGui::CollapsingHeader("Sky and image based lighting", ImGuiTreeNodeFlags_DefaultOpen))
            sceneEdited |= DrawSky(scene, sync);

        if (ImGui::CollapsingHeader("Tone mapping", ImGuiTreeNodeFlags_DefaultOpen))
            changed |= DrawToneMapping(env);

        if (ImGui::CollapsingHeader("Shadows"))
            changed |= DrawShadows(env.shadows);

        if (ImGui::CollapsingHeader("Statistics (last frame)"))
        {
            const RenderStatistics& st = Renderer::Get().GetStats();
            if (PropertyGrid::Begin("stats"))
            {
                PropertyGrid::Text("Frame", "%.1f FPS  (%.2f ms)", ImGui::GetIO().Framerate, ImGui::GetIO().Framerate > 0.0f ? 1000.0f / ImGui::GetIO().Framerate : 0.0f);
                PropertyGrid::Text("Objects", "%u drawn, %u culled", st.objectsSubmitted, st.objectsCulled);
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
        }

        DrawShaders();

        if (ImGui::CollapsingHeader("GPU time"))
            DrawGpuTimings();

        if (changed)
        {
            Renderer::Get().SetEnvironment(env);
            // the lighting settings belong to the scene: it is what gets saved, undone and restored by play mode
            if (scene)
            {
                const SceneEnvironment edited = Environment::ReadLighting(env, scene->GetEnvironment());
                if (edited != scene->GetEnvironment()) scene->SetEnvironment(edited);
            }
        }

        ImGui::End();
        return sceneEdited;
    }
}
