#include "dxpch.h"
#include "EnvironmentPanel.h"
#include "AssetPicker.h"
#include "EditorContext.h"
#include "EditorTheme.h"
#include "PlatformDialogs.h"
#include "PropertyGrid.h"
#include "SceneEditing.h"
#include "assets/AssetNames.h"
#include "renderer/Core/AutoExposure.h"
#include "renderer/Core/RenderView.h"
#include "renderer/Environment/EnvironmentMap.h"
#include "renderer/Environment/SceneEnvironmentSync.h"
#include "renderer/Renderer.h"
#include "resources/material/Material.h"
#include "resources/mesh/Mesh.h"
#include "resources/texture/ImageDecode.h"
#include "scene/Scene.h"
#include <array>
#include <filesystem>
#include <initializer_list>
#include <utility>
#include <vector>

#include "imgui.h"

namespace DXEngine
{
    namespace
    {
        using Sky = SceneEnvironment::Sky;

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

        bool AngleRow(const char* label, float& radians, float lo, float hi)
        {
            PropertyGrid::Label(label);
            ImGui::PushID(label);
            const bool changed = ImGui::SliderAngle("##v", &radians, lo, hi);
            ImGui::PopID();
            return changed;
        }

        bool HasSkyDome(Scene& scene)
        {
            return !scene.Registry().view<SkyboxComponent>().empty();
        }

        // Picks where the sky comes from. Choices that need a file or a sky dome only take effect when they get one.
        void SourcePicker(Scene& scene, SceneEnvironment& next, std::string& message)
        {
            static const char* kSources[] = { "None (flat ambient)", "Day and night", "HDR image", "Sky dome images" };
            int source = static_cast<int>(next.sky);
            if (PropertyGrid::Begin("source"))
            {
                const bool picked = PropertyGrid::Combo("Sky type", source, kSources, 4) && source != static_cast<int>(next.sky);
                PropertyGrid::End();
                if (!picked) return;
            }
            message.clear();
            switch (static_cast<Sky>(source))
            {
            case Sky::None:
                next.sky = Sky::None;
                break;
            case Sky::Procedural:
                next.sky = Sky::Procedural;
                Environment::SetTimeOfDay(next, next.timeOfDay);
                Environment::EnsureCelestialLights(scene);
                break;
            case Sky::Image:
            {
                // the image it had, else the project's first sky picture, else one chosen on disk (copied into the project)
                std::string path = next.imagePath;
                if (path.empty())
                    if (IAssetSource* assets = AssetPicker::Source())
                        for (const Assets::AssetEntry& e : assets->Entries())
                            if (e.kind == Assets::AssetKind::Skybox && !e.isCubeMap) { path = assets->FullPath(e); break; }
                if (path.empty())
                {
                    const std::string picked = PlatformDialogs::OpenEnvironmentFile();
                    if (picked.empty()) return;
                    path = picked;
                    if (IAssetSource* assets = AssetPicker::Source())
                        if (const std::string copy = assets->CopyIntoProject(picked, "skies"); !copy.empty()) path = copy;
                }
                next.sky = Sky::Image;
                // inside the project: stored relative, so the project folder can move
                next.imagePath = Environment::StoredPath(path, std::filesystem::current_path().generic_string());
                break;
            }
            case Sky::Cube:
            {
                std::array<std::string, 6> faces;
                if (!DomeCubeFaces(scene, faces))
                {
                    message = "The scene has no sky dome made of six images. Set one from the Content Browser (skybox folder > Set as sky).";
                    return;
                }
                next.sky = Sky::Cube;
                const std::string root = std::filesystem::current_path().generic_string();
                for (size_t i = 0; i < 6; ++i) next.cubeFaces[i] = Environment::StoredPath(faces[i], root);
                break;
            }
            }
        }

        void TimeOfDaySettings(Scene& scene, SceneEnvironment& next)
        {
            bool moved = false;
            if (PropertyGrid::Begin("time"))
            {
                float hours = next.timeOfDay;
                const int minutes = static_cast<int>(hours * 60.0f + 0.5f);
                char clock[16];
                snprintf(clock, sizeof(clock), "%02d:%02d", minutes / 60, minutes % 60);
                PropertyGrid::Label("Time of day");
                if (ImGui::SliderFloat("##time", &hours, 0.0f, 24.0f, clock)) { next.timeOfDay = hours; moved = true; }
                PropertyGrid::End();
            }
            const struct { const char* name; float hour; } presets[] = { { "Dawn", 6.5f }, { "Noon", 12.0f }, { "Dusk", 17.6f }, { "Night", 0.0f } };
            const float width = (ImGui::GetContentRegionAvail().x - 3.0f * ImGui::GetStyle().ItemSpacing.x) / 4.0f;
            for (int i = 0; i < 4; ++i)
            {
                if (i) ImGui::SameLine();
                if (ImGui::Button(presets[i].name, ImVec2(width, 0.0f))) { next.timeOfDay = presets[i].hour; moved = true; }
            }
            if (PropertyGrid::Begin("path"))
            {
                if (AngleRow("Sun path", next.sunHeading, -180.0f, 180.0f)) moved = true;
                if (next.dayNight)
                {
                    PropertyGrid::Slider("Sun light", next.sunStrength, 0.0f, 10.0f);
                    PropertyGrid::Slider("Moon light", next.moonStrength, 0.0f, 2.0f);
                }
                PropertyGrid::End();
            }
            if (moved)
            {
                if (!next.dayNight) Environment::EnsureCelestialLights(scene);
                Environment::SetTimeOfDay(next, next.timeOfDay);
            }
            if (next.dayNight)
                PropertyGrid::Note("Drives the lights \"%s\" and \"%s\"; the brighter one casts the shadows.",
                                   Environment::kSunLightName, Environment::kMoonLightName);
            else
                PropertyGrid::Note("This scene's lights were placed by hand. Change the time to let the sun and moon take over.");
        }

        void SkyAppearance(SceneEnvironment& next)
        {
            if (!PropertyGrid::Section("Sky appearance", false)) return;
            if (PropertyGrid::Begin("look"))
            {
                PropertyGrid::Color3("Zenith", &next.zenithColor.x);
                PropertyGrid::Color3("Horizon", &next.horizonColor.x);
                PropertyGrid::Color3("Ground", &next.groundColor.x);
                PropertyGrid::Slider("Brightness", next.skyBrightness, 0.1f, 4.0f);
                AngleRow("Sun size", next.sunSize, 0.5f, 8.0f);
                AngleRow("Moon size", next.moonSize, 0.5f, 8.0f);
                PropertyGrid::Slider("Moon phase", next.moonPhase, 0.0f, 1.0f, "%.2f", "0 = new, 0.25 = half, 0.5 = full, 1 = new again. The moon's light goes with it.");
                PropertyGrid::Slider("Stars", next.starBrightness, 0.0f, 3.0f);
                PropertyGrid::Slider("Milky Way", next.milkyWay, 0.0f, 3.0f);
                PropertyGrid::End();
            }
            if (ImGui::Button("Reset appearance", ImVec2(-FLT_MIN, 0.0f)))
            {
                const SceneEnvironment d;
                next.zenithColor = d.zenithColor;   next.horizonColor = d.horizonColor;   next.groundColor = d.groundColor;
                next.skyBrightness = d.skyBrightness;
                next.sunSize = d.sunSize;           next.moonSize = d.moonSize;           next.starBrightness = d.starBrightness;
                next.moonPhase = d.moonPhase;       next.milkyWay = d.milkyWay;
            }
        }

        // A choice of sizes: 'sizes' with the names to show for them.
        void SizeRow(const char* label, int& value, std::initializer_list<std::pair<int, const char*>> sizes, const char* tooltip)
        {
            std::vector<const char*> names;
            int index = 0;
            for (const auto& [size, name] : sizes)
            {
                if (size == value) index = static_cast<int>(names.size());
                names.push_back(name);
            }
            if (PropertyGrid::Combo(label, index, names.data(), static_cast<int>(names.size()))) value = (sizes.begin() + index)->first;
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tooltip);
        }

        void SkyResolution(SceneEnvironment& next)
        {
            if (!PropertyGrid::Section("Resolution", false)) return;
            const bool painted = next.sky == Sky::Procedural;
            if (PropertyGrid::Begin("resolution"))
            {
                SizeRow("Sky", next.skyResolution, { { 0, "Automatic" }, { 128, "128 (1 MB)" }, { 256, "256 (4 MB)" }, { 512, "512 (16 MB)" }, { 1024, "1024 (64 MB)" }, { 2048, "2048 (256 MB)" } },
                        painted ? "Pixels along each of the sky's six faces, and the graphics memory they take. This sky keeps only its colours and the Milky Way there:\n"
                                  "sun, moon and stars are always as sharp as the picture. Automatic = 256 at night, 128 by day. Large sizes make changing the hour slow."
                                : "Pixels along each of the sky's six faces, and the graphics memory they take. Automatic = 512.\n"
                                  "It never gets larger than the picture has detail for: one 4096 wide fills about 1024 to 2048.");
                SizeRow("Reflections", next.reflectionResolution, { { 0, "Automatic" }, { 64, "64" }, { 128, "128" }, { 256, "256" }, { 512, "512" } },
                        painted ? "How sharp smooth metal and still water mirror the sky. Automatic = 128." : "How sharp smooth metal and still water mirror the sky. Automatic = 256.");
                if (painted)
                    SizeRow("Clouds", next.cloudScale, { { 1, "Full" }, { 2, "Half" }, { 4, "Quarter" } },
                            "The size the clouds are drawn at, against the picture's. Half costs about a quarter of Full.");
                PropertyGrid::End();
            }
        }

        void CloudSettings(SceneEnvironment& next)
        {
            if (!PropertyGrid::Section("Clouds")) return;
            if (PropertyGrid::Begin("clouds"))
            {
                PropertyGrid::Slider("Cover", next.cloudCover, 0.0f, 1.0f, "%.2f", "0 = none, 0.35 = fair weather, 1 = a closed, heavy sky, which also dims the sun and the moon.");
                PropertyGrid::Slider("Thickness", next.cloudThickness, 0.1f, 3.0f, "%.2f", "How much light they stop: more is darker underneath.");
                PropertyGrid::Slider("Size", next.cloudSize, 0.3f, 4.0f);
                PropertyGrid::Slider("Height", next.cloudHeight, 0.2f, 3.0f, "%.2f", "How far they tower up: low is flat, high is a summer afternoon's.");
                PropertyGrid::Slider("Detail", next.cloudDetail, 0.0f, 2.0f, "%.2f", "0 = smooth, 1 = heaps with creases between them, 2 = torn.");
                PropertyGrid::Slider("Shadows", next.cloudShadows, 0.0f, 1.0f, "%.2f", "How dark their shadows are on the ground. Only where the sun or the moon casts shadows.");
                PropertyGrid::Slider("High wisps", next.cloudWisps, 0.0f, 1.0f, "%.2f", "Thin, drawn out clouds far above the others.");
                PropertyGrid::Slider("Speed", next.cloudSpeed, 0.0f, 60.0f, "%.0f m/s", "They go the way the wind blows (Wind > Direction).");
                PropertyGrid::End();
            }
            if (ImGui::Button("Reset clouds", ImVec2(-FLT_MIN, 0.0f)))
            {
                const SceneEnvironment d;
                next.cloudCover = d.cloudCover;   next.cloudThickness = d.cloudThickness;   next.cloudSize = d.cloudSize;
                next.cloudWisps = d.cloudWisps;   next.cloudSpeed = d.cloudSpeed;           next.cloudHeight = d.cloudHeight;
                next.cloudDetail = d.cloudDetail; next.cloudShadows = d.cloudShadows;
            }
        }

        void PictureSkySettings(SceneEnvironment& next)
        {
            const std::string& file = next.sky == Sky::Image ? next.imagePath : next.cubeFaces[0];
            std::string extension = std::filesystem::path(file).extension().string();
            for (char& c : extension) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            const bool hdr = extension == ".hdr" || extension == ".exr";

            if (PropertyGrid::Begin("picture"))
            {
                if (next.sky == Sky::Image)
                {
                    AssetPicker::Options options;
                    options.kind = AssetPicker::Kind::Environment;
                    options.importFolder = "skies";
                    options.allowClear = false;
                    options.tooltip = "An equirectangular picture of the sky: .hdr or .exr light the scene best.";
                    std::string chosen = next.imagePath;
                    if (AssetPicker::Row("Image", chosen, options))
                        next.imagePath = Environment::StoredPath(chosen, std::filesystem::current_path().generic_string());
                }
                else
                    PropertyGrid::Text("First face", "%s", file.c_str());
                AngleRow("Rotation", next.skyRotation, -180.0f, 180.0f);
                PropertyGrid::Color3("Tint", &next.skyTint.x);
                if (!hdr)       // an HDR picture has its own range: the boost does nothing to it
                    PropertyGrid::Slider("Highlight boost", next.ldrHighlightBoost, 1.0f, 32.0f, "%.1f", "Raises near white, so an 8-bit picture can light like a sky.");
                PropertyGrid::End();
            }
        }

        void SkyStatus(const EnvironmentSync* sync)
        {
            if (!sync) return;
            // (while it is being baked the editor's loading bar says so: BusyWork)
            if (!sync->IsBuilding() && sync->StatusIsError())
            {
                ImGui::PushStyleColor(ImGuiCol_Text, EditorTheme::Colors().danger);
                ImGui::TextWrapped("%s", sync->Status().c_str());
                ImGui::PopStyleColor();
            }
        }

        // only what acts on the picture: without a sky there is nothing for the sky's strengths to scale
        void LightingSettings(Scene& scene, SceneEnvironment& next)
        {
            if (!PropertyGrid::Section("Ambient light")) return;
            const bool sky = next.sky != Sky::None;
            if (PropertyGrid::Begin("lighting"))
            {
                if (sky)
                {
                    PropertyGrid::Slider("Sky light", next.iblIntensity, 0.0f, 4.0f, "%.2f", "Image based lighting: the sky's light on every surface.");
                    PropertyGrid::Slider("Reflections", next.reflectionIntensity, 0.0f, 1.0f, "%.2f", "Dims the sky's reflections only.");
                    if (HasSkyDome(scene))
                        PropertyGrid::Slider("Sky dome", next.skyIntensity, 0.0f, 4.0f, "%.2f", "How bright the sky looks. Lighting is not affected.");
                }
                PropertyGrid::Color3(sky ? "Fill colour" : "Colour", &next.ambientColor.x);
                PropertyGrid::Slider(sky ? "Fill amount" : "Amount", next.ambientIntensity, 0.0f, 2.0f);
                PropertyGrid::End();
            }
            if (sky && !HasSkyDome(scene))
                PropertyGrid::Note("Add a sky dome to see the sky itself; it already lights the scene.");
        }

        // Distance and height fog. Costs nothing to change: the next frame shows it.
        void FogSettings(SceneEnvironment& next)
        {
            if (!PropertyGrid::Section("Fog", false)) return;
            SceneFog& fog = next.fog;
            if (PropertyGrid::Begin("fog"))
            {
                PropertyGrid::Checkbox("Fog", fog.enabled);
                if (fog.enabled)
                {
                    PropertyGrid::Float("Density", fog.density, 0.0005f, 0.0f, 1.0f, "%.4f", "How thick, per metre, at the base height. 0.01 hides about two thirds at 100 m.");
                    PropertyGrid::Float("Height falloff", fog.heightFalloff, 0.002f, 0.0f, 2.0f, "%.3f", "How fast it thins going up. 0 = as thick at every height; higher hugs the ground.");
                    PropertyGrid::Float("Base height", fog.baseHeight, 0.25f, 0.0f, 0.0f, "%.1f m", "The world height the density is meant at.");
                    PropertyGrid::Float("Start", fog.start, 1.0f, 0.0f, 10000.0f, "%.0f m", "Clear air in front of the camera.");
                    PropertyGrid::Slider("Sun glow", fog.sunGlow, 0.0f, 2.0f, "%.2f");
                    PropertyGrid::Checkbox("Sky colour", fog.skyColor);
                    if (!fog.skyColor || next.sky == SceneEnvironment::Sky::None) PropertyGrid::Color3("Colour", &fog.color.x);
                }
                PropertyGrid::End();
            }
        }

        // The scene's breeze: what moves particles whose emitter has a Wind influence above 0. Not part of the picture.
        void WindSettings(SceneEnvironment& next)
        {
            if (!PropertyGrid::Section("Wind", false)) return;
            if (PropertyGrid::Begin("wind"))
            {
                PropertyGrid::Slider("Speed", next.windSpeed, 0.0f, 30.0f, "%.1f m/s", "0 = still air. Ctrl+click to type a larger value.");
                AngleRow("Direction", next.windHeading, -180.0f, 180.0f);
                PropertyGrid::End();
            }
            PropertyGrid::Note("Blows toward 0 degrees = world +Z, 90 degrees = world +X. It pushes the particles of emitters whose Wind influence is above 0.");
        }

        void ExposureSettings(SceneEnvironment& next, Renderer* renderer)
        {
            if (!PropertyGrid::Section("Exposure and tone")) return;
            if (!PropertyGrid::Begin("exposure")) return;
            const char* names[kToneMapperCount];
            for (uint32_t i = 0; i < kToneMapperCount; ++i) names[i] = ToneMapperName(static_cast<ToneMapper>(i));
            int mapper = static_cast<int>(Environment::ParseToneMapper(next.toneMapper));
            if (PropertyGrid::Combo("Tone mapper", mapper, names, static_cast<int>(kToneMapperCount)))
                next.toneMapper = Environment::ToneMapperId(static_cast<ToneMapper>(mapper));
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("ACES Filmic: contrasty, the usual game look.\nAgX: soft, bright colours go to white without changing hue.\n"
                                  "Khronos PBR Neutral: colours exactly as authored until the highlights.");
            SceneAutoExposure& eye = next.autoExposure;
            PropertyGrid::Slider("Exposure", next.exposureEV, -6.0f, 6.0f, "%+.1f EV", eye.enabled ? "Brighter or darker than the automatic exposure makes it." : nullptr);
            PropertyGrid::Checkbox("Automatic exposure", eye.enabled,
                                   "The picture gets used to the light, as an eye does: a dark room is brightened, bright daylight darkened.");
            const std::optional<ExposureReading> now = eye.enabled && renderer ? renderer->GetMainView().GetAutoExposure() : std::nullopt;
            if (eye.enabled)
            {
                if (now) PropertyGrid::Text("Now", "%+.1f EV", now->stops);
                else     PropertyGrid::Text("Now", "...");
                PropertyGrid::Slider("Adapts by", eye.strength, 0.0f, 1.0f, "%.2f", "1 = every place comes out equally bright, a night like a day. Lower keeps dark places darker.");
                PropertyGrid::Slider("Brighten up to", eye.brighten, 0.0f, 8.0f, "%.1f EV", "The most it may add in the dark. Each EV doubles the light.");
                PropertyGrid::Slider("Darken up to", eye.darken, 0.0f, 8.0f, "%.1f EV", "The most it may take away in bright light.");
                PropertyGrid::Slider("Speed into light", eye.speedToBright, 0.1f, 10.0f, "%.1f", "How fast it gets used to a brighter place. 3 = nearly there after a second.");
                PropertyGrid::Slider("Speed into dark", eye.speedToDark, 0.1f, 10.0f, "%.1f", "How fast it gets used to a darker place. 1 = nearly there after three seconds.");
                PropertyGrid::Checkbox("Middle counts more", eye.middle, "What the camera looks at decides, more than the edges of the picture.");
                PropertyGrid::Slider("Ignore darkest", eye.ignoreDarkest, 0.0f, 0.9f, "%.2f", "The share of the picture that is left out, from the darkest on.");
                PropertyGrid::Slider("Ignore brightest", eye.ignoreBrightest, 0.0f, 0.9f, "%.2f", "The share that is left out from the brightest on: the sun, a lamp.");
            }
            PropertyGrid::End();
            if (now && ImGui::Button("Keep it as it is now", ImVec2(-FLT_MIN, 0.0f)))      // to go on by hand from here
            {
                next.exposureEV = std::clamp(next.exposureEV + now->stops, -20.0f, 20.0f);
                eye.enabled = false;
            }
            if (eye.enabled && eye != SceneAutoExposure{ .enabled = true } && ImGui::Button("Reset automatic exposure", ImVec2(-FLT_MIN, 0.0f)))
                eye = SceneAutoExposure{ .enabled = true };
        }

        // The glow around bright light. Free to change: the next frame shows it.
        void BloomSettings(SceneEnvironment& next)
        {
            if (!PropertyGrid::Section("Bloom", false)) return;
            SceneBloom& bloom = next.bloom;
            if (PropertyGrid::Begin("bloom"))
            {
                PropertyGrid::Checkbox("Bloom", bloom.enabled, "The glow around bright light, as a lens scatters it.");
                if (bloom.enabled)
                {
                    PropertyGrid::Slider("Intensity", bloom.intensity, 0.0f, 0.3f, "%.3f",
                              "How much of the light is spread into the glow. 0.02-0.08 looks like a camera lens.");
                    PropertyGrid::Slider("Threshold", bloom.threshold, 0.0f, 4.0f, "%.2f",
                              "0 = everything glows a little and the picture keeps its brightness (physical).\n"
                              "Above 0: only light brighter than this (1 = white on screen) glows, and the glow is added on top.");
                    PropertyGrid::Slider("Scatter", bloom.scatter, 0.0f, 1.0f, "%.2f", "How far the glow reaches.");
                    PropertyGrid::Color3("Tint", &bloom.tint.x);
                }
                PropertyGrid::End();
            }
            if (bloom.enabled && ImGui::Button("Reset bloom", ImVec2(-FLT_MIN, 0.0f))) bloom = SceneBloom{};
        }

        // Things that touch darken each other. Free to change: the next frame shows it.
        void AmbientOcclusionSettings(SceneEnvironment& next)
        {
            if (!PropertyGrid::Section("Contact shadows", false)) return;
            SceneAmbientOcclusion& occlusion = next.ambientOcclusion;
            if (PropertyGrid::Begin("occlusion"))
            {
                PropertyGrid::Checkbox("Contact shadows", occlusion.enabled,
                                       "Soft darkening where things touch the ground or meet in corners (ambient occlusion).\n"
                                       "It takes away light from the sky only: what the sun or a lamp shines on keeps that light.");
                if (occlusion.enabled)
                {
                    PropertyGrid::Slider("Strength", occlusion.strength, 0.0f, 3.0f, "%.2f", "1 = as it would really be. More is darker.");
                    PropertyGrid::Slider("Reach", occlusion.radius, 0.1f, 5.0f, "%.2f m", "How near things must be to darken each other. Small for a room, larger for buildings.");
                }
                PropertyGrid::End();
            }
            if (occlusion.enabled && occlusion != SceneAmbientOcclusion{} && ImGui::Button("Reset contact shadows", ImVec2(-FLT_MIN, 0.0f)))
                occlusion = SceneAmbientOcclusion{};
        }

        // White balance, contrast, saturation, vignette, grain. Free to change: the next frame shows it.
        void GradingSettings(SceneEnvironment& next)
        {
            if (!PropertyGrid::Section("Colour grading", false)) return;
            SceneColorGrading& g = next.grading;
            if (PropertyGrid::Begin("grading"))
            {
                PropertyGrid::Label("White balance", "The light the picture is balanced for. Higher = warmer picture, lower = cooler. 6500 K = neutral.");
                ImGui::PushID("wb");
                ImGui::SliderFloat("##v", &g.temperature, 2500.0f, 12000.0f, "%.0f K", ImGuiSliderFlags_Logarithmic);
                ImGui::PopID();
                PropertyGrid::Slider("Tint", g.tint, -1.0f, 1.0f, "%+.2f", "Toward green (-) or magenta (+).");
                PropertyGrid::Slider("Contrast", g.contrast, 0.5f, 2.0f, "%.2f", "Around middle grey: blacks and whites move apart (> 1) or together (< 1).");
                PropertyGrid::Slider("Saturation", g.saturation, 0.0f, 2.0f, "%.2f", "0 = black and white.");
                PropertyGrid::Color3("Colour filter", &g.filter.x);
                PropertyGrid::Slider("Vignette", g.vignette, 0.0f, 1.0f, "%.2f", "How dark the corners get.");
                if (g.vignette > 0.0f)
                    PropertyGrid::Slider("Vignette reach", g.vignetteSmoothness, 0.0f, 1.0f, "%.2f", "How far into the picture it darkens.");
                PropertyGrid::Slider("Film grain", g.grain, 0.0f, 1.0f, "%.2f");
                PropertyGrid::End();
            }
            if (g != SceneColorGrading{} && ImGui::Button("Reset grading", ImVec2(-FLT_MIN, 0.0f))) g = SceneColorGrading{};
        }
    }

    bool EnvironmentPanel::OnImGui(EditorContext& ctx, const EnvironmentSync* sync, bool* open)
    {
        if (open && !*open) return false;
        if (!ImGui::Begin("Environment", open))
        {
            ImGui::End();
            return false;
        }
        Scene* const scene = ctx.scene;
        bool edited = false;
        if (!scene)
            PropertyGrid::Note("No scene is open.");
        else
        {
            static std::string message;
            const SceneEnvironment current = scene->GetEnvironment();
            SceneEnvironment next = current;                // the widgets edit a copy; written back only if it differs

            if (PropertyGrid::Section("Sky"))
            {
                SourcePicker(*scene, next, message);
                if (next.sky == Sky::Procedural)    TimeOfDaySettings(*scene, next);
                else if (next.sky != Sky::None)     PictureSkySettings(next);
                if (!message.empty())
                {
                    ImGui::PushStyleColor(ImGuiCol_Text, EditorTheme::Colors().warning);
                    ImGui::TextWrapped("%s", message.c_str());
                    ImGui::PopStyleColor();
                }
                SkyStatus(sync);
            }
            if (next.sky == Sky::Procedural)
            {
                SkyAppearance(next);
                CloudSettings(next);
            }
            if (next.sky != Sky::None) SkyResolution(next);
            LightingSettings(*scene, next);
            FogSettings(next);
            WindSettings(next);
            ExposureSettings(next, ctx.renderer);
            AmbientOcclusionSettings(next);
            BloomSettings(next);
            GradingSettings(next);

            if (next != current)
            {
                scene->SetEnvironment(next);
                Environment::DriveCelestialLights(*scene);
                edited = true;
            }
        }
        ImGui::End();
        return edited;
    }
}
