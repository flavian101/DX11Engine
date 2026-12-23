#include "dxpch.h"
#include "editor/modes/RockMode.h"
#include "editor/modes/EditorModes.h"
#include "editor/EditorTheme.h"
#include "editor/PropertyGrid.h"
#include "editor/AssetPicker.h"
#include "assets/AssetCatalog.h"
#include "assets/AssetNames.h"
#include "camera/Camera.h"
#include "core/Log.h"
#include "scene/scatter/ScatterSystem.h"
#include "scene/SceneSerializer.h"
#include "scene/foliage/FoliageComponent.h"
#include "scene/rock/RockAsset.h"
#include "scene/rock/RockComponent.h"
#include "scene/terrain/TerrainEditing.h"
#include "scene/terrain/TerrainQuery.h"

#include "imgui.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <random>

namespace DXEngine
{
    using namespace DirectX;
    using RockSculpting::Tool;

    namespace
    {
        Entity SelectedRock(const EditorContext& ctx)
        {
            const Entity e = ctx.selection.Get();
            return e.IsValid() && e.Has<RockComponent>() ? e : Entity();
        }

        // Colours are LINEAR (the shader's numbers); the picker shows display (sRGB) ones.
        float ToDisplay(float v) { return std::pow(std::clamp(v, 0.0f, 1.0f), 1.0f / 2.2f); }
        float ToLinear(float v) { return std::pow(std::clamp(v, 0.0f, 1.0f), 2.2f); }

        bool LinearColor(const char* label, XMFLOAT3& color)
        {
            float rgb[3] = { ToDisplay(color.x), ToDisplay(color.y), ToDisplay(color.z) };
            if (!PropertyGrid::Color3(label, rgb)) return false;
            color = { ToLinear(rgb[0]), ToLinear(rgb[1]), ToLinear(rgb[2]) };
            return true;
        }

        bool IntRow(const char* label, uint32_t& value, int lowest, int highest, const char* format = "%d", const char* tip = nullptr)
        {
            PropertyGrid::Label(label, tip);
            ImGui::PushID(label);
            ImGui::SetNextItemWidth(-FLT_MIN);
            int v = static_cast<int>(value);
            const bool changed = ImGui::SliderInt("##v", &v, lowest, highest, format, ImGuiSliderFlags_AlwaysClamp);
            ImGui::PopID();
            if (changed) value = static_cast<uint32_t>(std::clamp(v, lowest, highest));
            return changed;
        }

        uint32_t NewSeed()
        {
            static std::mt19937 random{ std::random_device{}() };
            return std::uniform_int_distribution<uint32_t>(1u, 999999u)(random);
        }

        // A button lit while 'on'.
        bool Toggle(const char* label, bool on, const ImVec2& size = ImVec2(0, 0))
        {
            if (on) ImGui::PushStyleColor(ImGuiCol_Button, EditorTheme::Colors().accent);
            const bool clicked = ImGui::Button(label, size);
            if (on) ImGui::PopStyleColor();
            return clicked;
        }

        constexpr ImGuiKey kNumbers[] = { ImGuiKey_1, ImGuiKey_2, ImGuiKey_3, ImGuiKey_4, ImGuiKey_5, ImGuiKey_6 };

        // ---- rock files
        bool WriteRockFile(const EditorContext& ctx, const RockComponent& rock, const std::string& stored)
        {
            const std::string path = AssetNames::FromStoredPath(stored, ctx.projectRoot);
            const std::filesystem::path file(std::u8string(path.begin(), path.end()));
            std::error_code ec;
            std::filesystem::create_directories(file.parent_path(), ec);
            std::ofstream out(file, std::ios::binary | std::ios::trunc);
            out << RockAsset::ToText(rock);
            if (!out)
            {
                Log::Error("Rock", "the rock file '" + stored + "' could not be written");
                return false;
            }
            Log::Trace("Rock", "wrote the rock file '" + stored + "'");
            return true;
        }

        // A new file for 'name' in the project's assets/rocks (a number after the name when that one is taken), as a stored path.
        std::string NewRockFile(const EditorContext& ctx, const std::string& name)
        {
            const std::filesystem::path folder = std::filesystem::path(ctx.projectRoot) / "assets" / "rocks";
            std::string base = name.empty() ? std::string("Rock") : name;
            for (char& c : base) if (std::strchr("<>:\"/\\|?*", c) || static_cast<unsigned char>(c) < 32) c = '_';
            std::error_code ec;
            std::filesystem::path file = folder / (base + RockAsset::kExtension);
            for (int n = 2; std::filesystem::exists(file, ec) && n < 1000; ++n)
                file = folder / (base + " " + std::to_string(n) + RockAsset::kExtension);
            return AssetNames::ToStoredPath(file.generic_string(), ctx.projectRoot);
        }

        // The rest of the scene that uses the file 'stored' takes 'rock' as it now is: the other rocks linked to it, and the foliage types
        // that scatter it. True when a rock changed (the scene did: an undo step).
        bool Spread(EditorContext& ctx, Entity from, const RockComponent& rock, const std::string& stored)
        {
            bool changedRock = false, scattered = false;
            for (auto [id, other] : ctx.scene->Registry().view<RockComponent>().each())
            {
                if (id == from.Id() || other.asset != stored) continue;
                const uint32_t version = other.runtime.sculptVersion + 1;     // (what its mesh was built from is not this)
                other.shape = rock.shape;
                other.look = rock.look;
                other.sculpt = rock.sculpt;
                other.sculpt.version = version;
                other.preset = rock.preset;
                changedRock = true;
            }
            for (auto [id, foliage] : ctx.scene->Registry().view<FoliageComponent>().each())
                for (const FoliageType& type : foliage.types) scattered |= type.model == stored;
            for (auto [id, scatter] : ctx.scene->Registry().view<ScatterComponent>().each())
                for (const ScatterItem& item : scatter.items)
                    for (const ScatterVariant& v : item.variants) scattered |= v.model == stored;
            if (scattered)
                if (const std::shared_ptr<const FoliageModel> model = RockAsset::FoliageModelOf(rock, ctx.device))
                {
                    TerrainEditing::ReplaceFoliageModel(*ctx.scene, stored, model);
                    ScatterSystem::ReplaceModel(*ctx.scene, stored, model);
                }
            return changedRock;
        }
    }

    bool RockMode::ShowsGizmo(const EditorContext& ctx) const
    {
        return !SelectedRock(ctx).IsValid() || tab != Tab::Sculpt;
    }

    Entity RockMode::CreateRock(EditorContext& ctx, const char* preset)
    {
        if (!ctx.scene) return Entity();
        return Place(ctx, RockSystem::Create(*ctx.scene, ctx.device, preset ? preset : "Boulder", NewSeed()));
    }

    Entity RockMode::CreateFromFile(EditorContext& ctx, const std::string& stored)
    {
        if (!ctx.scene || !ctx.makeBridge) return Entity();
        RockAsset::Read read = RockAsset::Load(*ctx.makeBridge(), stored);
        for (const std::string& w : read.warnings) Log::Warning("Rock", w);
        if (!read.ok)
        {
            Log::Warning("Rock", read.error);
            m_FileProblem = "That is not a rock file (the Console says why).";
            return Entity();
        }
        m_FileProblem = nullptr;
        read.rock.asset = stored;
        Entity rock = ctx.scene->CreateEntity(Assets::FileStem(stored));
        rock.Add<RockComponent>(std::move(read.rock));
        RockSystem::Build(rock, ctx.device);
        Remember(ctx.scene->GetUuid(rock), rock.Get<RockComponent>());
        return Place(ctx, rock);
    }

    Entity RockMode::Place(EditorContext& ctx, Entity rock)
    {
        XMFLOAT3 at = ctx.SpawnPoint();
        TerrainQuery::HeightAt(*ctx.scene, at.x, at.z, at.y);          // standing on the ground, where there is some
        TransformComponent& t = rock.Get<TransformComponent>();
        t.position = at;
        t.MarkDirty();
        ctx.MarkEdited();
        ctx.selection.Set(rock);
        ctx.revealSelection = true;
        ctx.Modes().Enter(ctx, EditorModeId::Rock);
        tab = Tab::Shape;
        return rock;
    }

    void RockMode::OnExit(EditorContext& ctx)
    {
        EndStroke(ctx);
        if (const Entity rock = SelectedRock(ctx); rock.IsValid()) WriteBack(ctx, rock, true);      // what was edited reaches its file
    }

    // ---------------------------------------------------------------- the rock's file
    void RockMode::Remember(const Uuid& id, const RockComponent& rock)
    {
        m_Written = { id, rock.asset, rock.shape, rock.look, rock.sculpt, rock.preset, true };
    }

    void RockMode::WriteBack(EditorContext& ctx, Entity rock, bool now)
    {
        RockComponent& r = rock.Get<RockComponent>();
        if (r.asset.empty() || !ctx.scene) { m_Written = {}; return; }
        const Uuid id = ctx.scene->GetUuid(rock);
        if (!m_Written.valid || !(m_Written.rock == id) || m_Written.asset != r.asset)
        {
            Remember(id, r);                     // first seen: the file is taken to hold what the rock does
            return;
        }
        if (m_Written.shape == r.shape && m_Written.look == r.look && m_Written.sculpt == r.sculpt && m_Written.preset == r.preset) return;
        if (!now && (m_Stroking || ImGui::IsAnyItemActive() || ImGui::IsMouseDown(ImGuiMouseButton_Left))) return;     // still going on
        Remember(id, r);                         // (also when it fails: said once, not every frame)
        if (!WriteRockFile(ctx, r, r.asset)) { m_FileProblem = "Its file could not be written (the Console says why)."; return; }
        m_FileProblem = nullptr;
        if (Spread(ctx, rock, r, r.asset)) ctx.MarkEdited();
    }

    bool RockMode::FileRow(EditorContext& ctx, Entity rock)
    {
        RockComponent& r = rock.Get<RockComponent>();
        if (r.asset.empty())
        {
            ImGui::BeginDisabled(ctx.projectRoot.empty());
            const bool save = ImGui::Button("Save as rock file", ImVec2(-FLT_MIN, 0));
            ImGui::EndDisabled();
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                ImGui::SetTooltip("Saves it to assets/rocks in the project: place it again in any scene, and scatter it over a terrain\n"
                                  "(Foliage mode: a type's Rock). Edits to it then change the file, and everything that uses it.");
            if (!save) return false;
            const std::string stored = NewRockFile(ctx, rock.Get<NameComponent>().name);
            if (!WriteRockFile(ctx, r, stored)) { m_FileProblem = "The file could not be written (the Console says why)."; return false; }
            m_FileProblem = nullptr;
            r.asset = stored;
            Remember(ctx.scene->GetUuid(rock), r);
            ctx.MarkEdited();
            return true;
        }
        const size_t slash = r.asset.find_last_of('/');
        ImGui::AlignTextToFramePadding();
        ImGui::TextDisabled("File:");
        ImGui::SameLine();
        ImGui::TextUnformatted(slash == std::string::npos ? r.asset.c_str() : r.asset.c_str() + slash + 1);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s\nEdits are written to this file, and every rock and terrain that uses it shows them.", r.asset.c_str());
        ImGui::SameLine();
        if (ImGui::SmallButton("Make local"))
        {
            WriteBack(ctx, rock, true);          // what was edited reaches the file first
            r.asset.clear();
            m_Written = {};
            ctx.MarkEdited();
            return true;
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("This rock keeps its shape as its own: editing it no longer changes the file.");
        return false;
    }

    // ---------------------------------------------------------------- the brush in the viewport
    void RockMode::EndStroke(EditorContext& ctx)
    {
        if (m_Stroking && m_Changed) ctx.MarkEdited();                  // the whole stroke: one undo step
        m_Stroking = false;
        m_Changed = false;
        m_StrokeRock = entt::null;
    }

    bool RockMode::OnViewport(EditorContext& ctx, const ViewportInput& in)
    {
        Entity rock = SelectedRock(ctx);
        if (!rock.IsValid() || tab != Tab::Sculpt || ctx.flying || !ctx.camera || !ctx.scene)
        {
            EndStroke(ctx);
            if (!ctx.flying)
                in.Hint(ImGui::GetWindowDrawList(), rock.IsValid() ? "Rock: Shape and Look in the Tools window   |   Sculpt tab: brushes on the rock   |   Esc: Select"
                                                                   : "Rock: select a rock to shape it, or make one in the Tools window   |   Esc: Select");
            return false;
        }
        RockComponent& r = rock.Get<RockComponent>();
        if (!r.runtime.surface) RockSystem::Build(rock, ctx.device);
        if (!r.runtime.surface) return false;
        const TransformComponent& transform = rock.Get<TransformComponent>();
        const XMMATRIX world = transform.World();
        XMVECTOR determinant;
        const XMMATRIX inverse = XMMatrixInverse(&determinant, world);
        if (std::fabs(XMVectorGetX(determinant)) < 1e-18f) return false;

        const ImGuiIO& io = ImGui::GetIO();
        const bool over = ctx.viewportHovered;
        const bool down = ImGui::IsMouseDown(ImGuiMouseButton_Left);
        if (m_Stroking && (!down || m_StrokeRock != rock.Id())) EndStroke(ctx);
        if (over && io.KeyCtrl && io.MouseWheel != 0.0f) radius = std::clamp(radius * std::pow(1.1f, io.MouseWheel), 0.01f, 50.0f);

        // the brush is in metres of the world; the rock is measured in its own units, which a scaled entity makes different
        const float scale = std::max(XMVectorGetX(XMVector3Length(world.r[0])), 1e-4f);
        const float localRadius = radius / scale;

        // where the mouse ray meets the rock, in the rock's own space
        XMFLOAT3 origin{}, direction{}, hitPoint{}, hitNormal{ 0, 1, 0 };
        bool hit = false, ray = false;
        if ((over || m_Stroking) && in.MouseRay(ctx, origin, direction))
        {
            ray = true;
            XMFLOAT3 localOrigin, localDirection;
            XMStoreFloat3(&localOrigin, XMVector3TransformCoord(XMLoadFloat3(&origin), inverse));
            XMStoreFloat3(&localDirection, XMVector3Normalize(XMVector3TransformNormal(XMLoadFloat3(&direction), inverse)));
            float distance = 0.0f;
            if (r.runtime.surface->Raycast(localOrigin, localDirection, distance, hitNormal))
            {
                hit = true;
                XMStoreFloat3(&hitPoint, XMLoadFloat3(&localOrigin) + XMLoadFloat3(&localDirection) * distance);
            }
        }

        // a stroke starts on the rock
        if (!m_Stroking && over && hit && ImGui::IsMouseClicked(ImGuiMouseButton_Left))
        {
            m_Stroking = true;
            m_Changed = false;
            m_StrokeRock = rock.Id();
            m_Dab = RockSculpting::Dab{};
            m_Dab.tool = tool;
            m_Dab.centre = hitPoint;
            m_Dab.normal = hitNormal;
            m_Dab.radius = localRadius;
            m_Dab.strength = strength;
            m_Dab.invert = io.KeyShift;
            if (tool == Tool::Flatten || tool == Tool::Chisel) RockSculpting::ChoosePlane(*r.runtime.surface, m_Dab);
            XMStoreFloat3(&m_GrabPoint, XMVector3TransformCoord(XMLoadFloat3(&hitPoint), world));
            const XMFLOAT3 forward = ctx.camera->GetCamera()->GetForwardVector();
            m_GrabNormal = { -forward.x, -forward.y, -forward.z };
        }

        // each frame of it, one dab
        if (m_Stroking && down)
        {
            RockSculpting::Dab dab = m_Dab;
            dab.radius = localRadius;
            dab.strength = strength;
            dab.invert = io.KeyShift;
            dab.mirror = mirror;
            dab.dt = io.DeltaTime;
            bool apply = false;
            if (tool == Tool::Grab)
            {
                // the brush moves on the plane through where it took hold, facing the camera
                const XMVECTOR n = XMLoadFloat3(&m_GrabNormal), o = XMLoadFloat3(&origin), d = XMLoadFloat3(&direction);
                const float facing = XMVectorGetX(XMVector3Dot(d, n));
                if (ray && std::fabs(facing) > 1e-5f)
                {
                    const float t = XMVectorGetX(XMVector3Dot(XMLoadFloat3(&m_GrabPoint) - o, n)) / facing;
                    if (t > 0.0f)
                    {
                        const XMVECTOR now = o + d * t;
                        const XMVECTOR moved = now - XMLoadFloat3(&m_GrabPoint);
                        XMStoreFloat3(&dab.centre, XMVector3TransformCoord(XMLoadFloat3(&m_GrabPoint), inverse));
                        XMStoreFloat3(&dab.drag, XMVector3TransformNormal(moved, inverse));
                        XMStoreFloat3(&m_GrabPoint, now);
                        apply = XMVectorGetX(XMVector3LengthSq(moved)) > 0.0f;
                    }
                }
            }
            else if (hit)
            {
                dab.centre = hitPoint;
                dab.normal = hitNormal;
                apply = true;
            }
            if (apply && RockSculpting::Apply(*r.runtime.surface, r.sculpt, dab))
            {
                m_Changed = true;
                RockSystem::Build(rock, ctx.device);                     // the next dab works on what this one made
            }
        }

        // the ring: the brush's edge on the plane of the rock's surface under it
        const bool grabbing = m_Stroking && tool == Tool::Grab;
        if (hit || grabbing)
        {
            ImDrawList* dl = ImGui::GetWindowDrawList();
            dl->PushClipRect(ImVec2(in.imageX, in.imageY), ImVec2(in.imageX + in.imageW, in.imageY + in.imageH), true);
            Camera& camera = *ctx.camera->GetCamera();
            const XMFLOAT4X4 view = camera.GetViewMatrix4X4(), proj = camera.GetProjection4X4();
            XMFLOAT3 centre = hitPoint, normal = hitNormal;
            if (grabbing) { XMStoreFloat3(&centre, XMVector3TransformCoord(XMLoadFloat3(&m_GrabPoint), inverse)); XMStoreFloat3(&normal, XMVector3Normalize(XMVector3TransformNormal(XMLoadFloat3(&m_GrabNormal), inverse))); }
            const XMVECTOR n = XMVector3Normalize(XMLoadFloat3(&normal));
            const XMVECTOR side = XMVector3Normalize(XMVector3Cross(n, std::fabs(normal.y) < 0.9f ? XMVectorSet(0, 1, 0, 0) : XMVectorSet(1, 0, 0, 0)));
            const XMVECTOR other = XMVector3Cross(n, side);
            const ImU32 color = m_Stroking ? IM_COL32(255, 200, 70, 255) : IM_COL32(210, 190, 160, 230);
            const auto screen = [&](XMVECTOR local, ImVec2& out)
            {
                XMFLOAT3 w;
                XMStoreFloat3(&w, XMVector3TransformCoord(local, world));
                XMFLOAT2 s;
                if (!ViewportMath::ProjectToViewport(w, view, proj, in.imageW, in.imageH, s)) return false;
                out = ImVec2(in.imageX + s.x, in.imageY + s.y);
                return true;
            };
            const XMVECTOR c = XMLoadFloat3(&centre) + n * (localRadius * 0.02f);
            ImVec2 previous; bool havePrevious = false;
            for (int i = 0; i <= 48; ++i)
            {
                const float a = 6.2831853f * static_cast<float>(i) / 48.0f;
                ImVec2 p;
                const bool ok = screen(c + (side * std::cos(a) + other * std::sin(a)) * localRadius, p);
                if (ok && havePrevious) dl->AddLine(previous, p, color, 2.0f);
                previous = p; havePrevious = ok;
            }
            ImVec2 middle, tip;
            if (screen(c, middle) && screen(c + n * (localRadius * 0.5f), tip)) { dl->AddCircleFilled(middle, 2.5f, color); dl->AddLine(middle, tip, color, 1.5f); }
            dl->PopClipRect();
        }

        if (!ctx.flying)
        {
            char hint[200];
            std::snprintf(hint, sizeof(hint), "%s: drag on the rock   |   1-6 brushes   |   Shift: %s   |   [ ] or Ctrl+wheel: size   |   Esc: Select",
                          RockSculpting::ToolName(tool), tool == Tool::Chisel ? "fill up to the face" : tool == Tool::Inflate ? "push in" : "the other way");
            in.Hint(ImGui::GetWindowDrawList(), hint);
        }
        return m_Stroking || (over && hit);         // over the rock a click sculpts; elsewhere it picks, as in Select mode
    }

    bool RockMode::HandleKeys(EditorContext& ctx)
    {
        if (!SelectedRock(ctx).IsValid()) return false;
        if (tab == Tab::Sculpt)
            for (size_t i = 0; i < std::size(kNumbers) && i < static_cast<size_t>(Tool::Count); ++i)
                if (ImGui::IsKeyPressed(kNumbers[i], false)) { EndStroke(ctx); tool = static_cast<Tool>(i); }
        if (ImGui::IsKeyPressed(ImGuiKey_LeftBracket, true))  radius = std::max(radius * 0.9f, 0.01f);
        if (ImGui::IsKeyPressed(ImGuiKey_RightBracket, true)) radius = std::min(radius * 1.1f, 50.0f);
        return false;
    }

    // ---------------------------------------------------------------- the panel
    bool RockMode::CreatePanel(EditorContext& ctx)
    {
        PropertyGrid::Note("Select a rock to shape, sculpt and colour it, or make one here. It appears where the camera looks, on the ground.");
        const auto& presets = Rocks::Presets();
        m_Preset = std::clamp(m_Preset, 0, static_cast<int>(presets.size()) - 1);
        for (int i = 0; i < static_cast<int>(presets.size()); ++i)
        {
            if (ImGui::Selectable(presets[static_cast<size_t>(i)].name, m_Preset == i)) m_Preset = i;
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", presets[static_cast<size_t>(i)].tip);
        }
        ImGui::Spacing();
        ImGui::BeginDisabled(!ctx.scene);
        const bool make = ImGui::Button("Create rock", ImVec2(-FLT_MIN, 0));
        ImGui::EndDisabled();
        if (make) return CreateRock(ctx, presets[static_cast<size_t>(m_Preset)].name).IsValid();

        // a rock saved before (assets/rocks): placed again, linked to its file
        ImGui::BeginDisabled(!ctx.scene || !ctx.makeBridge);
        if (ImGui::Button("Place a rock file...", ImVec2(-FLT_MIN, 0))) ImGui::OpenPopup("rockfile");
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("A rock saved with 'Save as rock file', linked to it.");
        bool placed = false;
        if (ImGui::BeginPopup("rockfile"))
        {
            AssetPicker::Options options;
            options.kind = AssetPicker::Kind::Rock;
            options.importFolder = "rocks";
            std::string path;
            if (AssetPicker::MenuItems(options, path)) placed = CreateFromFile(ctx, path).IsValid();
            ImGui::EndPopup();
        }
        if (m_FileProblem) PropertyGrid::Note("%s", m_FileProblem);
        return placed;
    }

    bool RockMode::ShapeTab(EditorContext& ctx, Entity rock)
    {
        bool changedScene = false;
        RockComponent& r = rock.Get<RockComponent>();
        RockShape& s = r.shape;

        if (PropertyGrid::Section("Start from"))
        {
            // a preset's settings and colours; the seed and the sculpting stay
            for (const Rocks::Preset& p : Rocks::Presets())
            {
                PropertyGrid::SameLineIfFits(p.name);
                if (Toggle(p.name, r.preset == p.name))
                {
                    const uint32_t seed = s.seed;
                    s = p.shape;
                    s.seed = seed;
                    r.look = p.look;
                    r.preset = p.name;
                    ctx.MarkEdited();
                    changedScene = true;
                }
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s\nThe seed and the sculpting stay.", p.tip);
            }
        }

        if (PropertyGrid::Begin("rock"))
        {
            PropertyGrid::Label("Seed", "Another number, another rock of the same kind.");
            ImGui::PushID("seed");
            const float button = ImGui::CalcTextSize("New").x + ImGui::GetStyle().FramePadding.x * 2.0f;
            ImGui::SetNextItemWidth(std::max(40.0f, ImGui::GetContentRegionAvail().x - button - ImGui::GetStyle().ItemSpacing.x));
            ImGui::InputScalar("##v", ImGuiDataType_U32, &s.seed);
            ImGui::SameLine();
            if (ImGui::Button("New")) { s.seed = NewSeed(); ctx.MarkEdited(); changedScene = true; }
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("A new rock of the same kind.");
            ImGui::PopID();
            PropertyGrid::Vec3("Size", s.size, 0.02f, RockShape{}.size, "%.2f m");
            char detail[64];
            std::snprintf(detail, sizeof(detail), "%%d  (%u triangles)", 20u << (2u * s.detail));
            IntRow("Detail", s.detail, static_cast<int>(Rocks::kMinDetail), static_cast<int>(Rocks::kMaxDetail), detail,
                   "How many triangles. More shows small cracks and sharper faces; sculpting carries over.");
            PropertyGrid::Checkbox("Faceted", s.faceted, "Flat-shaded triangles, the look of low-poly scenery.");
            PropertyGrid::End();
        }
        if (PropertyGrid::Section("Form") && PropertyGrid::Begin("form"))
        {
            PropertyGrid::Slider("Lumps", s.lumps, 0.0f, 1.0f);
            PropertyGrid::Float("Lump count", s.lumpScale, 0.02f, 0.3f, 4.0f, "%.2f", "Few big lumps (low) or many small ones (high).");
            PropertyGrid::Slider("Taper", s.taper, -1.0f, 1.0f);
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Narrower toward the top (a spire); below 0 wider at the top.");
            PropertyGrid::Slider("Roughness", s.roughness, 0.0f, 1.0f);
            PropertyGrid::End();
        }
        if (PropertyGrid::Section("Broken faces") && PropertyGrid::Begin("faces"))
        {
            IntRow("Faces", s.faces, 0, 24, "%d", "Flat faces cut into it: what makes a stone look broken rather than melted.");
            PropertyGrid::Slider("Depth", s.cuts, 0.0f, 1.0f);
            PropertyGrid::End();
        }
        if (PropertyGrid::Section("Cracks") && PropertyGrid::Begin("cracks"))
        {
            PropertyGrid::Slider("Depth", s.cracks, 0.0f, 1.0f);
            PropertyGrid::Float("Count", s.crackScale, 0.02f, 0.3f, 4.0f, "%.2f", "Few long cracks (low) or many short ones (high).");
            PropertyGrid::End();
        }
        if (PropertyGrid::Section("Layers", false) && PropertyGrid::Begin("layers"))
        {
            PropertyGrid::Slider("Ledges", s.strata, 0.0f, 1.0f);
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Layered rock (sandstone, shale): each layer ends in a ledge.");
            PropertyGrid::Float("Spacing", s.strataSpacing, 0.005f, 0.02f, 20.0f, "%.2f m", "From one layer to the next.");
            PropertyGrid::Slider("Tilt", s.strataTilt, 0.0f, 90.0f, "%.0f deg");
            PropertyGrid::End();
        }
        if (PropertyGrid::Section("Weathering") && PropertyGrid::Begin("weather"))
        {
            PropertyGrid::Slider("Erosion", s.erosion, 0.0f, 1.0f);
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Rounds sharp edges and fills small dents.");
            PropertyGrid::Slider("Flat base", s.flatBase, 0.0f, 1.0f);
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("How much of the bottom is cut flat, so it sits on the ground.");
            PropertyGrid::End();
        }
        Rocks::Sanitize(s);

        if (!r.sculpt.Empty())
        {
            ImGui::Spacing();
            if (ImGui::Button("Clear sculpting", ImVec2(-FLT_MIN, 0)))
            {
                const uint32_t version = r.sculpt.version;
                r.sculpt = RockSculpt{};
                r.sculpt.version = version + 1;
                ctx.MarkEdited();
                changedScene = true;
            }
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Back to the shape the settings make.");
        }
        return changedScene;
    }

    bool RockMode::SculptTab(EditorContext& ctx, Entity rock)
    {
        bool changedScene = false;
        const float width = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x * 2.0f) / 3.0f;
        for (int i = 0; i < static_cast<int>(Tool::Count); ++i)
        {
            if (i % 3) ImGui::SameLine();
            const Tool t = static_cast<Tool>(i);
            char label[32];
            std::snprintf(label, sizeof(label), "%s  %d", RockSculpting::ToolName(t), i + 1);
            if (Toggle(label, tool == t, ImVec2(width, 0))) { EndStroke(ctx); tool = t; }
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s  (%d)", RockSculpting::ToolTip(t), i + 1);
        }
        ImGui::Spacing();
        if (PropertyGrid::Begin("brush"))
        {
            PropertyGrid::Float("Size", radius, 0.005f, 0.01f, 50.0f, "%.2f m", "The brush radius.  [ ]  or  Ctrl + mouse wheel  in the viewport.");
            PropertyGrid::Slider("Strength", strength, 0.0f, 1.0f);
            PropertyGrid::Checkbox("Mirror", mirror, "Whatever the brush does on one side of the rock (along its x), it does on the other.");
            PropertyGrid::End();
        }
        PropertyGrid::Note("Drag on the rock. Shift works the other way: Inflate pushes in, Chisel fills up to its face. A stroke is one undo step.");
        PropertyGrid::Note("Chisel cuts a flat face at the surface where the stroke starts: a few short strokes make a broken stone.");

        RockComponent& r = rock.Get<RockComponent>();
        if (!r.sculpt.Empty())
        {
            ImGui::Spacing();
            if (ImGui::Button("Clear sculpting", ImVec2(-FLT_MIN, 0)))
            {
                const uint32_t version = r.sculpt.version;
                r.sculpt = RockSculpt{};
                r.sculpt.version = version + 1;
                ctx.MarkEdited();
                changedScene = true;
            }
        }
        return changedScene;
    }

    bool RockMode::LookTab(EditorContext& ctx, Entity rock)
    {
        bool changedScene = false;
        RockLook& l = rock.Get<RockComponent>().look;
        if (PropertyGrid::Begin("stone"))
        {
            LinearColor("Colour", l.color);
            PropertyGrid::Slider("Variation", l.variation, 0.0f, 1.0f);
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Lighter and darker patches, and bands along the layers.");
            PropertyGrid::Slider("Cavities", l.cavity, 0.0f, 1.0f);
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Darker in cracks and hollows, and where it meets the ground.");
            PropertyGrid::Slider("Worn edges", l.edgeWear, 0.0f, 1.0f);
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Lighter on sharp edges, where weather and feet wear it.");
            PropertyGrid::End();
        }
        if (PropertyGrid::Section("Cover"))
        {
            for (const Rocks::Cover& c : Rocks::Covers())
            {
                PropertyGrid::SameLineIfFits(c.name);
                if (ImGui::Button(c.name))
                {
                    l.coverColor = c.color;
                    if (l.cover <= 0.0f) l.cover = 0.4f;
                    ctx.MarkEdited();
                    changedScene = true;
                }
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s on what faces up.", c.name);
            }
            if (PropertyGrid::Begin("cover"))
            {
                PropertyGrid::Slider("Amount", l.cover, 0.0f, 1.0f);
                LinearColor("Cover colour", l.coverColor);
                PropertyGrid::Slider("Softness", l.coverSoftness, 0.0f, 1.0f);
                PropertyGrid::End();
            }
        }
        if (PropertyGrid::Section("Texture", false))
        {
            if (PropertyGrid::Begin("texture"))
            {
                PropertyGrid::Float("Tile size", l.tile, 0.02f, 0.05f, 100.0f, "%.2f m", "How many metres one repeat of the material's texture covers.");
                PropertyGrid::End();
            }
            PropertyGrid::Note("A texture goes on the rock's material (Inspector, Mesh renderer): it is laid on from the side each part faces, and these colours tint it.");
        }
        Rocks::Sanitize(l);
        return changedScene;
    }

    bool RockMode::DrawPanel(EditorContext& ctx)
    {
        Entity rock = SelectedRock(ctx);
        if (!rock.IsValid())
        {
            EndStroke(ctx);
            return CreatePanel(ctx);
        }
        RockComponent& r = rock.Get<RockComponent>();
        PropertyGrid::Note("%s%s%s", rock.Get<NameComponent>().name.c_str(), r.preset.empty() ? "" : "  -  from ", r.preset.c_str());

        bool changedScene = FileRow(ctx, rock);
        if (m_FileProblem) PropertyGrid::Note("%s", m_FileProblem);
        ImGui::Spacing();
        if (!ImGui::BeginTabBar("rock")) return changedScene;
        const bool bringForward = tab != m_ShownTab;
        const struct { Tab tab; const char* name; const char* tip; } tabs[] = {
            { Tab::Shape,  "Shape",  "A preset, the seed, the size and the settings that make it a stone." },
            { Tab::Sculpt, "Sculpt", "Brushes on the rock: grab, inflate, smooth, flatten, chisel, roughen." },
            { Tab::Look,   "Look",   "Its colours: the stone, cracks, worn edges, moss or snow on top." } };
        for (const auto& t : tabs)
        {
            const ImGuiTabItemFlags flags = bringForward && t.tab == tab ? ImGuiTabItemFlags_SetSelected : 0;
            const bool open = ImGui::BeginTabItem(t.name, nullptr, flags);
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", t.tip);
            if (!open) continue;
            if (!bringForward && tab != t.tab) { EndStroke(ctx); tab = t.tab; }
            m_ShownTab = t.tab;
            ImGui::Spacing();
            switch (t.tab)
            {
            case Tab::Shape:  changedScene |= ShapeTab(ctx, rock);  break;
            case Tab::Sculpt: changedScene |= SculptTab(ctx, rock); break;
            case Tab::Look:   changedScene |= LookTab(ctx, rock);   break;
            }
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
        if (rock.Has<RockComponent>()) WriteBack(ctx, rock);
        return changedScene;
    }
}
