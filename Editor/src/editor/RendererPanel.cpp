#include "dxpch.h"
#include "RendererPanel.h"
#include "core/CpuProfiler.h"
#include "EditorTheme.h"
#include "AssetPicker.h"
#include "PlatformDialogs.h"
#include "PropertyGrid.h"
#include "SceneEditing.h"
#include "EditorCamera.h"
#include "camera/Camera.h"
#include "renderer/Renderer.h"
#include "renderer/Impostors/ImpostorSystem.h"
#include "renderer/ShaderCache.h"
#include "renderer/Core/RenderTypes.h"
#include "renderer/Environment/EnvironmentMap.h"
#include "renderer/Environment/SceneEnvironmentSync.h"
#include "scene/Scene.h"
#include <cstring>
#include <filesystem>
#include <initializer_list>
#include <utility>
#include <vector>
#include "resources/texture/ImageDecode.h"
#include "resources/texture/TextureCache.h"
#include "resources/texture/TextureStreaming.h"
#include "renderer/Core/AutoExposure.h"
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

        // a counter that must be zero in a healthy scene: red when it is not
        void Warn(const char* label, uint32_t count)
        {
            if (count == 0) return;
            PropertyGrid::Label(label);
            ImGui::TextColored(EditorTheme::Colors().danger, "%u", count);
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

        // ---------------------------------------------------------------- Environment: what the scene saves
        using Sky = SceneEnvironment::Sky;

        bool SliderRow(const char* label, float& v, float lo, float hi, const char* format = "%.2f", const char* tooltip = nullptr)
        {
            PropertyGrid::Label(label, tooltip);
            ImGui::PushID(label);
            const bool changed = ImGui::SliderFloat("##v", &v, lo, hi, format);
            ImGui::PopID();
            return changed;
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
                    SliderRow("Sun light", next.sunStrength, 0.0f, 10.0f);
                    SliderRow("Moon light", next.moonStrength, 0.0f, 2.0f);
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
                SliderRow("Brightness", next.skyBrightness, 0.1f, 4.0f);
                AngleRow("Sun size", next.sunSize, 0.5f, 8.0f);
                AngleRow("Moon size", next.moonSize, 0.5f, 8.0f);
                SliderRow("Moon phase", next.moonPhase, 0.0f, 1.0f, "%.2f", "0 = new, 0.25 = half, 0.5 = full, 1 = new again. The moon's light goes with it.");
                SliderRow("Stars", next.starBrightness, 0.0f, 3.0f);
                SliderRow("Milky Way", next.milkyWay, 0.0f, 3.0f);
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
                SliderRow("Cover", next.cloudCover, 0.0f, 1.0f, "%.2f", "0 = none, 0.35 = fair weather, 1 = a closed, heavy sky, which also dims the sun and the moon.");
                SliderRow("Thickness", next.cloudThickness, 0.1f, 3.0f, "%.2f", "How much light they stop: more is darker underneath.");
                SliderRow("Size", next.cloudSize, 0.3f, 4.0f);
                SliderRow("Height", next.cloudHeight, 0.2f, 3.0f, "%.2f", "How far they tower up: low is flat, high is a summer afternoon's.");
                SliderRow("Detail", next.cloudDetail, 0.0f, 2.0f, "%.2f", "0 = smooth, 1 = heaps with creases between them, 2 = torn.");
                SliderRow("Shadows", next.cloudShadows, 0.0f, 1.0f, "%.2f", "How dark their shadows are on the ground. Only where the sun or the moon casts shadows.");
                SliderRow("High wisps", next.cloudWisps, 0.0f, 1.0f, "%.2f", "Thin, drawn out clouds far above the others.");
                SliderRow("Speed", next.cloudSpeed, 0.0f, 60.0f, "%.0f m/s", "They go the way the wind blows (Wind > Direction).");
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
                    SliderRow("Highlight boost", next.ldrHighlightBoost, 1.0f, 32.0f, "%.1f", "Raises near white, so an 8-bit picture can light like a sky.");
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
                    SliderRow("Sky light", next.iblIntensity, 0.0f, 4.0f, "%.2f", "Image based lighting: the sky's light on every surface.");
                    SliderRow("Reflections", next.reflectionIntensity, 0.0f, 1.0f, "%.2f", "Dims the sky's reflections only.");
                    if (HasSkyDome(scene))
                        SliderRow("Sky dome", next.skyIntensity, 0.0f, 4.0f, "%.2f", "How bright the sky looks. Lighting is not affected.");
                }
                PropertyGrid::Color3(sky ? "Fill colour" : "Colour", &next.ambientColor.x);
                SliderRow(sky ? "Fill amount" : "Amount", next.ambientIntensity, 0.0f, 2.0f);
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
                SliderRow("Speed", next.windSpeed, 0.0f, 30.0f, "%.1f m/s", "0 = still air. Ctrl+click to type a larger value.");
                AngleRow("Direction", next.windHeading, -180.0f, 180.0f);
                PropertyGrid::End();
            }
            PropertyGrid::Note("Blows toward 0 degrees = world +Z, 90 degrees = world +X. It pushes the particles of emitters whose Wind influence is above 0.");
        }

        void ExposureSettings(SceneEnvironment& next)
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
            SliderRow("Exposure", next.exposureEV, -6.0f, 6.0f, "%+.1f EV", eye.enabled ? "Brighter or darker than the automatic exposure makes it." : nullptr);
            PropertyGrid::Checkbox("Automatic exposure", eye.enabled,
                                   "The picture gets used to the light, as an eye does: a dark room is brightened, bright daylight darkened.");
            const std::optional<ExposureReading> now = eye.enabled ? Renderer::Get().GetMainView().GetAutoExposure() : std::nullopt;
            if (eye.enabled)
            {
                if (now) PropertyGrid::Text("Now", "%+.1f EV", now->stops);
                else     PropertyGrid::Text("Now", "...");
                SliderRow("Adapts by", eye.strength, 0.0f, 1.0f, "%.2f", "1 = every place comes out equally bright, a night like a day. Lower keeps dark places darker.");
                SliderRow("Brighten up to", eye.brighten, 0.0f, 8.0f, "%.1f EV", "The most it may add in the dark. Each EV doubles the light.");
                SliderRow("Darken up to", eye.darken, 0.0f, 8.0f, "%.1f EV", "The most it may take away in bright light.");
                SliderRow("Speed into light", eye.speedToBright, 0.1f, 10.0f, "%.1f", "How fast it gets used to a brighter place. 3 = nearly there after a second.");
                SliderRow("Speed into dark", eye.speedToDark, 0.1f, 10.0f, "%.1f", "How fast it gets used to a darker place. 1 = nearly there after three seconds.");
                PropertyGrid::Checkbox("Middle counts more", eye.middle, "What the camera looks at decides, more than the edges of the picture.");
                SliderRow("Ignore darkest", eye.ignoreDarkest, 0.0f, 0.9f, "%.2f", "The share of the picture that is left out, from the darkest on.");
                SliderRow("Ignore brightest", eye.ignoreBrightest, 0.0f, 0.9f, "%.2f", "The share that is left out from the brightest on: the sun, a lamp.");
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
                    SliderRow("Intensity", bloom.intensity, 0.0f, 0.3f, "%.3f",
                              "How much of the light is spread into the glow. 0.02-0.08 looks like a camera lens.");
                    SliderRow("Threshold", bloom.threshold, 0.0f, 4.0f, "%.2f",
                              "0 = everything glows a little and the picture keeps its brightness (physical).\n"
                              "Above 0: only light brighter than this (1 = white on screen) glows, and the glow is added on top.");
                    SliderRow("Scatter", bloom.scatter, 0.0f, 1.0f, "%.2f", "How far the glow reaches.");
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
                    SliderRow("Strength", occlusion.strength, 0.0f, 3.0f, "%.2f", "1 = as it would really be. More is darker.");
                    SliderRow("Reach", occlusion.radius, 0.1f, 5.0f, "%.2f m", "How near things must be to darken each other. Small for a room, larger for buildings.");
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
                SliderRow("Tint", g.tint, -1.0f, 1.0f, "%+.2f", "Toward green (-) or magenta (+).");
                SliderRow("Contrast", g.contrast, 0.5f, 2.0f, "%.2f", "Around middle grey: blacks and whites move apart (> 1) or together (< 1).");
                SliderRow("Saturation", g.saturation, 0.0f, 2.0f, "%.2f", "0 = black and white.");
                PropertyGrid::Color3("Colour filter", &g.filter.x);
                SliderRow("Vignette", g.vignette, 0.0f, 1.0f, "%.2f", "How dark the corners get.");
                if (g.vignette > 0.0f)
                    SliderRow("Vignette reach", g.vignetteSmoothness, 0.0f, 1.0f, "%.2f", "How far into the picture it darkens.");
                SliderRow("Film grain", g.grain, 0.0f, 1.0f, "%.2f");
                PropertyGrid::End();
            }
            if (g != SceneColorGrading{} && ImGui::Button("Reset grading", ImVec2(-FLT_MIN, 0.0f))) g = SceneColorGrading{};
        }

        // ---------------------------------------------------------------- Renderer: quality and the viewport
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
        void DrawLevelsOfDetail(EditorCamera* controller)
        {
            if (!PropertyGrid::Section("Levels of detail", false) || !PropertyGrid::Begin("lod")) return;
            Renderer::MeshLodOptions lod = Renderer::Get().GetMeshLodOptions();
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
                if (frozen && controller) lod.frozenAt = controller->GetCamera()->GetPositionFloat3();
                set = true;
            }
            set |= PropertyGrid::Checkbox("Colour by level", lod.colourByLevel,
                                          "Every object in the colour of its level: white 0, green 1, yellow 2, orange 3, red 4, purple 5.\n"
                                          "Blue: a picture of a scattered thing far away.");
            float percent = lod.minScreenSize * 100.0f;
            PropertyGrid::Label("Hide smaller than", "Objects that cover less of the screen's height are not drawn (their shadows are). 0 = never.");
            if (ImGui::SliderFloat("##lodsmall", &percent, 0.0f, 5.0f, "%.2f %%")) { lod.minScreenSize = percent / 100.0f; set = true; }
            bool pictures = Renderer::Get().GetImpostors();
            if (PropertyGrid::Checkbox("Pictures far away", pictures, "Scattered things far away as pictures of themselves (each item of a Scatter can say no). To compare: off, all are drawn as models."))
                Renderer::Get().SetImpostors(pictures);
            PropertyGrid::End();
            if (set) Renderer::Get().SetMeshLodOptions(lod);
        }

        bool DrawRendererSettings(RenderEnvironment& env, EditorCamera* controller)
        {
            bool changed = false;
            if (PropertyGrid::Section("Display") && PropertyGrid::Begin("display"))
            {
                bool vsync = Renderer::Get().IsVSyncEnabled();
                if (PropertyGrid::Checkbox("V-Sync", vsync)) Renderer::Get().SetVSync(vsync);
                bool wireframe = Renderer::Get().IsWireframeEnabled();
                if (PropertyGrid::Checkbox("Wireframe", wireframe)) Renderer::Get().EnableWireframe(wireframe);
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
                    changed |= SliderRow("Sharpness", aa.sharpness, 0.0f, 1.0f, "%.2f", "Takes back the softness the mixing brings. 0.3 is a good start.");
                if (aa.method == AntiAliasing::Temporal)
                {
                    float percent = std::round(aa.renderScale * 100.0f);
                    if (SliderRow("Render scale", percent, kMinRenderScale * 100.0f, 100.0f, "%.0f %%",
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
                    changed |= SliderRow("Strength", sh.specularAAVariance, 0.0f, 1.0f, "%.2f", "How much the highlight widens. 0.15 is a good start.");
                    changed |= SliderRow("Limit", sh.specularAAThreshold, 0.0f, 1.0f, "%.2f", "The most it may roughen a surface.");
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
                bool culling = Renderer::Get().IsFrustumCullingEnabled();
                if (PropertyGrid::Checkbox("Frustum culling", culling)) Renderer::Get().EnableFrustumCulling(culling);
                // how far the terrain's finest level reaches (each coarser one twice as far): more = finer ground further out
                float detail = Renderer::Get().GetTerrainDetail();
                if (PropertyGrid::Slider("Terrain detail", detail, 2.0f, 16.0f, "%.1f patches")) Renderer::Get().SetTerrainDetail(detail);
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
            DrawLevelsOfDetail(controller);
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

    // The main thread's milliseconds per scope (CpuProfiler), nested like the frame. Read with the GPU time below: a frame that is slow while
    // the GPU waits is spent here, and the widest line says where.
    static void DrawCpuTimings()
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
        void DrawShaders()
        {
            const std::shared_ptr<ShaderCache> shaders = Renderer::Get().GetShaderCache();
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

        void DrawStatistics()
        {
            if (PropertyGrid::Section("Last frame") && PropertyGrid::Begin("stats"))
            {
                const RenderStatistics& st = Renderer::Get().GetStats();
                const float fps = ImGui::GetIO().Framerate;
                PropertyGrid::Text("Frame", "%.1f FPS  (%.2f ms)", fps, fps > 0.0f ? 1000.0f / fps : 0.0f);
                PropertyGrid::Text("Objects", "%u drawn, %u culled", st.objectsSubmitted, st.objectsCulled);
                if (st.objectsCoarser || st.objectsTooSmall)
                    PropertyGrid::Text("Levels of detail", "%u objects coarser, %u too small to draw", st.objectsCoarser, st.objectsTooSmall);
                if (st.impostorsDrawn)
                    PropertyGrid::Text("Pictures far away", "%u things, of %u models (%.0f MB)", st.impostorsDrawn, Renderer::Get().ImpostorsReady(),
                                       Renderer::Get().ImpostorsReady() * ImpostorSystem::kMegabytes);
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
                if (const std::shared_ptr<RHI::IGraphicsDevice> device = Renderer::PrimaryDevice())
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
                DrawGpuTimings();
            DrawShaders();
        }

    }

    bool RendererPanel::DrawEnvironment(Scene* scene, const EnvironmentSync* sync, bool* open)
    {
        if (open && !*open) return false;
        if (!ImGui::Begin("Environment", open))
        {
            ImGui::End();
            return false;
        }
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
            ExposureSettings(next);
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

    bool RendererPanel::OnImGui(bool* open, EditorCamera* camera)
    {
        if (open && !*open) return false;
        if (!ImGui::Begin("Renderer", open))
        {
            ImGui::End();
            return false;
        }
        RenderEnvironment env = Renderer::Get().GetEnvironment();
        const bool changed = DrawRendererSettings(env, camera);
        if (changed) Renderer::Get().SetEnvironment(env);
        ImGui::End();
        return changed;
    }

    void RendererPanel::Statistics(bool* open)
    {
        if (open && !*open) return;
        if (ImGui::Begin("Statistics", open))
            DrawStatistics();
        ImGui::End();
    }
}
