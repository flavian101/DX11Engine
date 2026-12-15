#include "dxpch.h"
#include "EditorContext.h"
#include "modes/EditorModes.h"
#include "modes/WaterMode.h"
#include "scene/terrain/TerrainQuery.h"
#include "scene/water/TerrainWater.h"
#include "SceneEditing.h"
#include "EditorIcons.h"
#include "EditorTheme.h"

#include "imgui.h"

namespace DXEngine
{
    namespace
    {
        // a menu item with an icon in front of its label (drawn after the item, so the hover highlight does not cover it)
        bool IconItem(Icon icon, const ImVec4& color, const char* label)
        {
            const float h = ImGui::GetFrameHeight();
            const ImVec2 p = ImGui::GetCursorScreenPos();
            char padded[128];
            snprintf(padded, sizeof(padded), "      %s", label);          // room for the icon
            const bool clicked = ImGui::MenuItem(padded);
            EditorIcons::Draw(ImGui::GetWindowDrawList(), icon, ImVec2(p.x + h * 0.55f, p.y + h * 0.5f), h * 0.62f,
                              ImGui::ColorConvertFloat4ToU32(color));
            return clicked;
        }
    }

    void DrawCreateMenu(EditorContext& ctx, Entity parent)
    {
        if (!ctx.scene) return;
        Scene& scene = *ctx.scene;
        const EditorTheme::Palette& pal = EditorTheme::Colors();
        const bool underParent = parent.IsValid();

        auto place = [&](Entity e)
        {
            if (!e.IsValid()) return;
            ctx.MarkEdited();
            // a child appears at its parent's origin; a root where the camera is looking
            if (!underParent)
                e.Get<TransformComponent>().position = ctx.SpawnPoint();
            ctx.selection.Set(e);
            ctx.revealSelection = true;
        };

        if (IconItem(Icon::Entity, pal.kindEmpty, "Empty"))
            place(SceneEditing::CreateEmpty(scene, "Empty", parent));

        ImGui::SeparatorText("3D object");
        ImGui::BeginDisabled(!ctx.device);                    // a mesh needs the GPU
        if (IconItem(Icon::Mesh, pal.kindMesh, "Cube"))   place(SceneEditing::CreatePrimitive(scene, ctx.device, SceneEditing::Primitive::Cube, parent));
        if (IconItem(Icon::Mesh, pal.kindMesh, "Sphere")) place(SceneEditing::CreatePrimitive(scene, ctx.device, SceneEditing::Primitive::Sphere, parent));
        if (IconItem(Icon::Mesh, pal.kindMesh, "Plane"))  place(SceneEditing::CreatePrimitive(scene, ctx.device, SceneEditing::Primitive::Plane, parent));
        if (IconItem(Icon::Mesh, pal.kindMesh, "Terrain")) place(SceneEditing::CreateTerrain(scene, ctx.device, parent));
        ImGui::EndDisabled();

        // water: each kind is its own entity, built from the ground (rivers and lakes are shaped in the viewport)
        ImGui::SeparatorText("Water");
        ImGui::BeginDisabled(!ctx.device);
        const auto made = [&](Entity water)
        {
            if (!water.IsValid()) return false;
            ctx.MarkEdited();                       // not place(): water puts itself where it belongs
            ctx.selection.Set(water);
            ctx.revealSelection = true;
            return true;
        };
        if (IconItem(Icon::Mesh, pal.kindMesh, "River"))
        {
            DirectX::XMFLOAT3 at = ctx.SpawnPoint();
            TerrainQuery::HeightAt(scene, at.x, at.z, at.y);
            Entity river = TerrainWater::CreateRiver(scene, {}, ctx.device);
            river.Get<TransformComponent>().position = at;
            river.Get<TransformComponent>().MarkDirty();
            if (made(river)) ctx.Modes().Water().EditCourse(ctx);
        }
        if (IconItem(Icon::Mesh, pal.kindMesh, "Lake or pond"))
        {
            if (!scene.Registry().view<TerrainComponent>().empty()) ctx.Modes().Water().PlaceLake(ctx);
            else made(SceneEditing::CreateWater(scene, ctx.device, parent));
        }
        if (IconItem(Icon::Mesh, pal.kindMesh, "Sea")) made(SceneEditing::CreateWater(scene, ctx.device, parent));
        if (IconItem(Icon::Mesh, pal.kindMesh, "Ocean")) made(SceneEditing::CreateOcean(scene, ctx.device));
        ImGui::EndDisabled();

        ImGui::SeparatorText("Light");
        if (IconItem(Icon::Light, pal.kindLight, "Point light"))       place(SceneEditing::CreateLight(scene, LightType::Point, parent));
        if (IconItem(Icon::Spot,  pal.kindLight, "Spot light"))        place(SceneEditing::CreateLight(scene, LightType::Spot, parent));
        if (IconItem(Icon::Sun,   pal.kindLight, "Directional light")) place(SceneEditing::CreateLight(scene, LightType::Directional, parent));

        ImGui::SeparatorText("Effects");
        if (IconItem(Icon::Particles, pal.kindParticles, "Campfire"))        place(SceneEditing::CreateParticleEmitter(scene, SceneEditing::EmitterPreset::Campfire, parent));
        if (IconItem(Icon::Particles, pal.kindParticles, "Smoke"))           place(SceneEditing::CreateParticleEmitter(scene, SceneEditing::EmitterPreset::Smoke, parent));
        if (IconItem(Icon::Particles, pal.kindParticles, "Empty emitter"))   place(SceneEditing::CreateParticleEmitter(scene, SceneEditing::EmitterPreset::Empty, parent));
    }
}
