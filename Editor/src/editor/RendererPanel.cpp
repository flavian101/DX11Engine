#include "dxpch.h"
#include "RendererPanel.h"
#include "EditorCamera.h"
#include "EditorContext.h"
#include "PropertyGrid.h"
#include "camera/Camera.h"
#include "renderer/Core/RenderTypes.h"
#include "renderer/Renderer.h"

#include "imgui.h"

namespace DXEngine
{
    namespace
    {
        // Resolutions the renderer rounds to anyway (powers of two).
        bool ResolutionRow(const char* label, uint32_t& value)
        {
            static const uint32_t kSizes[] = { 128, 256, 512, 1024, 2048, 4096, 8192 };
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

        struct ShadowPreset { const char* name; uint32_t atlas, cascade, spot, point, softness; bool soften; };
        constexpr ShadowPreset kShadowPresets[] = {
            { "Low",    2048,  512,  512, 256, 1, false },
            { "Medium", 4096, 1024, 1024, 512, 1, true },
            { "High",   8192, 2048, 2048, 1024, 2, true },
        };

        bool DrawShadows(ShadowSettings& sh)
        {
            bool changed = false;
            int preset = 3;                                     // "Custom" until the numbers match one
            for (int i = 0; i < 3; ++i)
            {
                const ShadowPreset& p = kShadowPresets[i];
                if (sh.atlasSize == p.atlas && sh.cascadeResolution == p.cascade && sh.spotResolution == p.spot &&
                    sh.pointFaceResolution == p.point && sh.pcfRadius == p.softness && sh.softenWithDistance == p.soften) preset = i;
            }
            if (PropertyGrid::Begin("shadows"))
            {
                changed |= PropertyGrid::Checkbox("Shadows", sh.enabled);
                if (sh.enabled)
                {
                    const char* names[] = { "Low", "Medium", "High", "Custom" };
                    if (PropertyGrid::Combo("Quality", preset, names, 4) && preset < 3)
                    {
                        const ShadowPreset& p = kShadowPresets[preset];
                        sh.atlasSize = p.atlas; sh.cascadeResolution = p.cascade; sh.spotResolution = p.spot;
                        sh.pointFaceResolution = p.point; sh.pcfRadius = p.softness; sh.softenWithDistance = p.soften;
                        changed = true;
                    }
                    static const char* kSoft[] = { "Hard", "Soft", "Softer", "Softest" };
                    int softness = static_cast<int>(sh.pcfRadius);
                    if (PropertyGrid::Combo("Edges", softness, kSoft, 4)) { sh.pcfRadius = static_cast<uint32_t>(softness); changed = true; }
                    if (sh.pcfRadius > 0) changed |= PropertyGrid::Checkbox("Soften with distance", sh.softenWithDistance);
                }
                PropertyGrid::End();
            }
            if (!sh.enabled) return changed;

            ImGui::SeparatorText("Sun and moon");
            if (PropertyGrid::Begin("cascades"))
            {
                changed |= IntSlider("Shadowed lights", sh.maxShadowedDirectional, 0, 4);
                if (sh.maxShadowedDirectional > 0)
                {
                    changed |= PropertyGrid::Float("Distance", sh.maxDistance, 1.0f, 5.0f, 500.0f, "%.0f m");
                    changed |= IntSlider("Cascades", sh.cascadeCount, 1, 4);
                    changed |= ResolutionRow("Resolution", sh.cascadeResolution);
                    if (sh.cascadeCount > 1) changed |= PropertyGrid::Slider("Split balance", sh.cascadeLambda, 0.0f, 1.0f);
                    changed |= PropertyGrid::Slider("Fade out", sh.fadeFraction, 0.0f, 0.5f);
                }
                PropertyGrid::End();
            }

            ImGui::SeparatorText("Point and spot lights");
            if (PropertyGrid::Begin("local"))
            {
                changed |= IntSlider("Shadowed lights", sh.maxShadowedLocalLights, 0, 32);
                if (sh.maxShadowedLocalLights > 0)
                {
                    changed |= ResolutionRow("Spot resolution", sh.spotResolution);
                    changed |= ResolutionRow("Point resolution", sh.pointFaceResolution);
                }
                PropertyGrid::End();
            }

            if (ImGui::TreeNode("Advanced: atlas and bias"))
            {
                if (PropertyGrid::Begin("bias"))
                {
                    changed |= ResolutionRow("Atlas size", sh.atlasSize);
                    changed |= ResolutionRow("Smallest tile", sh.minTileResolution);
                    changed |= PropertyGrid::Slider("Normal bias", sh.normalBias, 0.0f, 5.0f);
                    changed |= PropertyGrid::Slider("Constant bias", sh.constantBias, 0.0f, 10.0f);
                    PropertyGrid::Label("Raster depth bias");
                    changed |= ImGui::SliderInt("##rdb", &sh.rasterDepthBias, 0, 2000);
                    changed |= PropertyGrid::Slider("Raster slope bias", sh.rasterSlopeBias, 0.0f, 8.0f);
                    if (sh.maxShadowedDirectional > 0)
                    {
                        changed |= PropertyGrid::Float("Caster extent", sh.casterExtent, 1.0f, 10.0f, 500.0f, "%.0f m");
                        changed |= PropertyGrid::Checkbox("Snap to texels", sh.snapToTexels);
                    }
                    PropertyGrid::End();
                }
                ImGui::TreePop();
            }
            return changed;
        }

        // Mesh levels of detail: how coarse far objects may get, and the tools to look at the choice (a level for everything, the choice
        // frozen where the camera is now, every object in the colour of its level). These last until the editor closes.
        void DrawLevelsOfDetail(EditorContext& ctx)
        {
            if (!PropertyGrid::Section("Levels of detail", false) || !PropertyGrid::Begin("lod")) return;
            Renderer::MeshLodOptions lod = ctx.renderer->GetMeshLodOptions();
            bool set = false;

            PropertyGrid::Label("Detail error", "How many pixels a coarser level may be off the full mesh on screen. 0 = always full detail.");
            set |= ImGui::SliderFloat("##lodpixels", &lod.pixels, 0.0f, 8.0f, "%.1f px");
            PropertyGrid::Label("Bias", "Added to every object's level: +1 = everything one level coarser, -1 = one finer.");
            set |= ImGui::SliderInt("##lodbias", &lod.bias, -2, 4);
            static const char* kShow[] = { "Chosen by distance", "Level 0 (full)", "Level 1", "Level 2", "Level 3", "Level 4", "Level 5" };
            int show = lod.forced + 1;
            if (PropertyGrid::Combo("Show", show, kShow, static_cast<int>(std::size(kShow)))) { lod.forced = show - 1; set = true; }
            bool frozen = lod.frozen;
            if (PropertyGrid::Checkbox("Freeze", frozen, "Keep the levels chosen from where the camera is now, and fly around them."))
            {
                lod.frozen = frozen;
                if (frozen && ctx.camera) lod.frozenAt = ctx.camera->GetCamera()->GetPositionFloat3();
                set = true;
            }
            set |= PropertyGrid::Checkbox("Colour by level", lod.colourByLevel,
                                          "Every object in the colour of its level: white 0, green 1, yellow 2, orange 3, red 4, purple 5.\n"
                                          "Blue: a picture of a scattered thing far away.");
            float percent = lod.minScreenSize * 100.0f;
            PropertyGrid::Label("Hide smaller than", "Objects that cover less of the screen's height are not drawn (their shadows are). 0 = never.");
            if (ImGui::SliderFloat("##lodsmall", &percent, 0.0f, 5.0f, "%.2f %%")) { lod.minScreenSize = percent / 100.0f; set = true; }
            bool pictures = ctx.renderer->GetImpostors();
            if (PropertyGrid::Checkbox("Pictures far away", pictures, "Scattered things far away as pictures of themselves (each item of a Scatter can say no). To compare: off, all are drawn as models."))
                ctx.renderer->SetImpostors(pictures);
            PropertyGrid::End();
            if (set) ctx.renderer->SetMeshLodOptions(lod);
        }

        bool DrawRendererSettings(EditorContext& ctx, RenderEnvironment& env)
        {
            EditorCamera* const controller = ctx.camera.get();
            bool changed = false;
            if (PropertyGrid::Section("Display") && PropertyGrid::Begin("display"))
            {
                bool vsync = ctx.renderer->IsVSyncEnabled();
                if (PropertyGrid::Checkbox("V-Sync", vsync)) ctx.renderer->SetVSync(vsync);
                bool wireframe = ctx.renderer->IsWireframeEnabled();
                if (PropertyGrid::Checkbox("Wireframe", wireframe)) ctx.renderer->EnableWireframe(wireframe);
                changed |= PropertyGrid::Slider("Gamma", env.gamma, 1.0f, 3.0f);
                PropertyGrid::End();
            }
            if (PropertyGrid::Section("Anti-aliasing") && PropertyGrid::Begin("antialiasing"))
            {
                AntiAliasingSettings& aa = env.antiAliasing;
                static const char* kMethods[] = { "Off", "FXAA", "Temporal" };
                int method = static_cast<int>(aa.method);
                if (PropertyGrid::Combo("Method", method, kMethods, static_cast<int>(kAntiAliasingCount))) { aa.method = static_cast<AntiAliasing>(method); changed = true; }
                if (ImGui::IsItemHovered())
                    ImGui::SetTooltip("Off: edges are jagged.\n"
                                      "FXAA: softens the edges of the finished picture. The cheapest; thin things still flicker as the camera moves.\n"
                                      "Temporal: mixes every picture with the ones before it. Also steadies leaves, grass, wires and highlights.\n\n"
                                      "Kept for this project; File > Build Game gives it to the game.");
                if (aa.method == AntiAliasing::Temporal)
                    changed |= PropertyGrid::Slider("Sharpness", aa.sharpness, 0.0f, 1.0f, "%.2f", "Takes back the softness the mixing brings. 0.3 is a good start.");
                if (aa.method == AntiAliasing::Temporal)
                {
                    float percent = std::round(aa.renderScale * 100.0f);
                    if (PropertyGrid::Slider("Render scale", percent, kMinRenderScale * 100.0f, 100.0f, "%.0f %%",
                                  "How big the scene is drawn: at 67 % of the width and height, less than half the pixels are lit, and the full picture is put\n"
                                  "together from several small ones. Faster where the graphics card is the limit, a little softer, above all in motion.\n"
                                  "100 % is the best picture, 67 % a good trade, 50 % the fastest."))
                    {
                        aa.renderScale = std::clamp(std::round(percent) / 100.0f, kMinRenderScale, 1.0f);
                        changed = true;
                    }
                }
                PropertyGrid::End();
            }
            if (PropertyGrid::Section("Shading") && PropertyGrid::Begin("shading"))
            {
                ShadingSettings& sh = env.shading;
                changed |= PropertyGrid::Checkbox("Specular anti-aliasing", sh.specularAntiAliasing,
                                                  "Widens highlights where the surface's normal changes within a pixel (bumpy ground far away, thin edges), "
                                                  "so they stop sparkling and crawling as the camera moves.");
                if (sh.specularAntiAliasing)
                {
                    changed |= PropertyGrid::Slider("Strength", sh.specularAAVariance, 0.0f, 1.0f, "%.2f", "How much the highlight widens. 0.15 is a good start.");
                    changed |= PropertyGrid::Slider("Limit", sh.specularAAThreshold, 0.0f, 1.0f, "%.2f", "The most it may roughen a surface.");
                }
                static const char* kDiffuse[] = { "Lambert", "Burley (Disney)" };
                int diffuse = static_cast<int>(sh.diffuse);
                if (PropertyGrid::Combo("Diffuse model", diffuse, kDiffuse, 2)) { sh.diffuse = static_cast<DiffuseModel>(diffuse); changed = true; }
                if (ImGui::IsItemHovered())
                    ImGui::SetTooltip("Lambert: the same from every angle.\nBurley: rough surfaces brighten a little at grazing angles, smooth ones darken at the rim.");
                static const char* kMirrors[] = { "Sky and probes only", "Low", "Normal", "High" };
                static const int kSteps[] = { 0, 5, 8, 16 };
                int mirrors = sh.waterMirrorSteps <= 0 ? 0 : sh.waterMirrorSteps < 7 ? 1 : sh.waterMirrorSteps < 13 ? 2 : 3;
                if (PropertyGrid::Combo("Water reflections", mirrors, kMirrors, 4)) { sh.waterMirrorSteps = kSteps[mirrors]; changed = true; }
                if (ImGui::IsItemHovered())
                    ImGui::SetTooltip("Water mirrors the banks, trees and rocks that are on the picture. Higher finds thinner things and costs more.\n"
                                      "What is not on the picture comes from the sky, or from a Reflection probe over the water.\n\n"
                                      "Kept for this project; File > Build Game gives it to the game.");
                PropertyGrid::End();
            }
            if (PropertyGrid::Section("Shadows"))
                changed |= DrawShadows(env.shadows);
            if (PropertyGrid::Section("Performance", false) && PropertyGrid::Begin("performance"))
            {
                bool culling = ctx.renderer->IsFrustumCullingEnabled();
                if (PropertyGrid::Checkbox("Frustum culling", culling)) ctx.renderer->EnableFrustumCulling(culling);
                // how far the terrain's finest level reaches (each coarser one twice as far): more = finer ground further out
                float detail = ctx.renderer->GetTerrainDetail();
                if (PropertyGrid::Slider("Terrain detail", detail, 2.0f, 16.0f, "%.1f patches")) ctx.renderer->SetTerrainDetail(detail);
                static const char* kModes[] = { "Off (loop all lights)", "Clustered", "Cluster heat map" };
                int mode = static_cast<int>(env.lightCulling);
                if (PropertyGrid::Combo("Light culling", mode, kModes, 3))
                {
                    env.lightCulling = static_cast<LightCullingMode>(mode);
                    changed = true;
                }
                changed |= PropertyGrid::Checkbox("Depth pre-pass", env.depthPrepass);      // worth it with overdraw and many lights
                PropertyGrid::End();
            }
            DrawLevelsOfDetail(ctx);
            if (controller && PropertyGrid::Section("Viewport camera", false) && PropertyGrid::Begin("camera"))
            {
                Camera& camera = *controller->GetCamera();
                float fov = camera.GetFieldOfView();
                float nearPlane = camera.GetNearPlane(), farPlane = camera.GetFarPlane();
                PropertyGrid::Label("Field of view", "Vertical. Lasts until the editor closes.");
                bool lens = ImGui::SliderAngle("##fov", &fov, 20.0f, 110.0f);
                lens |= PropertyGrid::Float("Near plane", nearPlane, 0.01f, 0.01f, 10.0f, "%.2f m");
                lens |= PropertyGrid::Float("Far plane", farPlane, 5.0f, 20.0f, 20000.0f, "%.0f m");
                if (lens)
                    camera.SetProjectionParams(fov, camera.GetAspectRatio(), nearPlane, (std::max)(farPlane, nearPlane + 1.0f));
                float speed = controller->GetMoveSpeed();
                PropertyGrid::Label("Fly speed", "Also the mouse wheel while flying.");
                if (ImGui::SliderFloat("##speed", &speed, 0.5f, 400.0f, "%.1f", ImGuiSliderFlags_Logarithmic))
                    controller->SetMoveSpeed(speed);
                PropertyGrid::End();
            }
            return changed;
        }
    }

    bool RendererPanel::OnImGui(EditorContext& ctx, bool* open)
    {
        if (open && !*open) return false;
        if (!ImGui::Begin("Renderer", open) || !ctx.renderer)
        {
            ImGui::End();
            return false;
        }
        RenderEnvironment env = ctx.renderer->GetEnvironment();
        const bool changed = DrawRendererSettings(ctx, env);
        if (changed) ctx.renderer->SetEnvironment(env);
        ImGui::End();
        return changed;
    }
}
