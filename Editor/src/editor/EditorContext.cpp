#include "dxpch.h"
#include "editor/ColliderTools.h"
#include "EditorContext.h"
#include "modes/EditorModes.h"
#include "modes/PathMode.h"
#include "modes/WaterMode.h"
#include "modes/RockMode.h"
#include "camera/Camera.h"
#include "EditorCamera.h"
#include "scene/SceneFactory.h"
#include "scene/terrain/TerrainQuery.h"
#include "scene/water/TerrainWater.h"
#include "SceneEditing.h"
#include "ScreenCreation.h"
#include "SoundCreation.h"
#include "physics/TriggerComponent.h"
#include "ui/ScreenComponents.h"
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
            ColliderTools::Placed(ctx, e);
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
        if (IconItem(Icon::Mesh, pal.kindMesh, "Rock")) ctx.Modes().Rock().CreateRock(ctx, "Boulder");      // on the ground, in Rock mode
        ImGui::EndDisabled();
        if (IconItem(Icon::Grid, pal.kindTexture, "Scatter")) place(SceneEditing::CreateScatter(scene, ctx.selection.All(), parent));   // over what is selected

        ImGui::SeparatorText("Path");
        const auto path = [&](const char* label, SceneEditing::PathKind kind)
        {
            if (!IconItem(Icon::Path, pal.kindPath, label)) return;
            ctx.selection.Set(SceneEditing::CreatePath(scene, kind, parent));       // not place(): it is where its first point is clicked
            ctx.revealSelection = true;
            ctx.MarkEdited();
            ctx.Modes().Path().Edit(ctx);
        };
        path("Path (something can follow it)", SceneEditing::PathKind::Line);
        path("Road (shapes and paints the ground)", SceneEditing::PathKind::Road);
        path("Terrace (brings the ground to a height)", SceneEditing::PathKind::Terrace);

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

        if (IconItem(Icon::Probe, pal.kindProbe, "Reflection probe (a room's own reflections)")) place(SceneEditing::CreateReflectionProbe(scene, parent));

        ImGui::SeparatorText("Camera and gameplay");
        if (IconItem(Icon::Camera, pal.kindSky, "Camera"))
        {
            // the first camera of a scene is the one the game looks through; a second one is not, until it is made so
            bool another = false;
            for (const auto [id, camera] : scene.Registry().view<CameraComponent>().each()) another = another || camera.primary;
            Entity camera = SceneFactory::CreateCamera(scene, "Camera", parent);
            camera.Get<CameraComponent>().primary = !another;
            place(camera);
            if (!underParent && ctx.camera && ctx.camera->GetCamera())
            {
                // it looks where the editor camera looks, so Play starts from the view that was being looked at
                const DirectX::XMFLOAT3 f = ctx.camera->GetCamera()->GetForwardVector();
                camera.Get<TransformComponent>().SetForward(f);
                camera.Get<TransformComponent>().position = ctx.camera->GetCamera()->GetPositionFloat3();
            }
        }
        if (IconItem(Icon::Entity, pal.kindEmpty, "Player (walks, with a camera)"))
        {
            DirectX::XMFLOAT3 at = ctx.SpawnPoint();
            TerrainQuery::HeightAt(scene, at.x, at.z, at.y);         // standing on the ground, where there is some
            for (const auto [id, camera] : scene.Registry().view<CameraComponent>().each()) camera.primary = false;   // the player's eyes are the view
            Entity player = SceneFactory::CreatePlayer(scene, at);
            ctx.MarkEdited();
            ctx.selection.Set(player);
            ctx.revealSelection = true;
        }
        if (IconItem(Icon::Entity, pal.kindEmpty, "Player (third person)"))
        {
            // seen from behind: a body to look at, and a spring arm at the shoulder holding the camera (Unreal's third-person template)
            DirectX::XMFLOAT3 at = ctx.SpawnPoint();
            TerrainQuery::HeightAt(scene, at.x, at.z, at.y);
            for (const auto [id, camera] : scene.Registry().view<CameraComponent>().each()) camera.primary = false;   // the arm's camera is the view
            Entity player = SceneFactory::CreateThirdPersonPlayer(scene, at);
            Entity body = SceneEditing::CreatePrimitive(scene, ctx.device, SceneEditing::Primitive::Cube, player);
            if (body.IsValid())
            {
                body.Get<NameComponent>().name = "Body";
                TransformComponent& t = body.Get<TransformComponent>();
                t.position = { 0.0f, 0.9f, 0.0f };                          // a 0.6 x 1.8 m stand-in: replace it with a model
                t.scale = { 0.6f, 1.8f, 0.4f };
            }
            ctx.MarkEdited();
            ctx.selection.Set(player);
            ctx.revealSelection = true;
        }

        if (IconItem(Icon::Trigger, pal.kindTrigger, "Trigger (notices who walks in)")) place(SceneEditing::CreateTrigger(scene, parent));
        if (IconItem(Icon::Door, pal.kindTrigger, "Scene Door (to another scene)")) place(SceneEditing::CreateSceneDoor(scene, parent));

        ImGui::SeparatorText("Screen");
        const auto onScreen = [&](Icon icon, const char* label, ScreenCreation::Kind kind)
        {
            if (!IconItem(icon, pal.kindScreen, label)) return;
            Entity trigger = ctx.selection.Get();                // it waits for the selected one
            if (parent.IsValid() && parent.Has<TriggerComponent>()) trigger = parent;
            // (a Trigger is not something on the screen it could be in)
            const Entity e = ScreenCreation::Create(scene, kind, parent.IsValid() && parent.Has<ScreenRectComponent>() ? parent : Entity(), trigger);
            if (ScreenCreation::HasAPlace(e)) { Entity made = e; made.Get<TransformComponent>().position = ctx.SpawnPoint(); }
            ctx.MarkEdited();
            ctx.selection.Set(e);
            ctx.revealSelection = true;
        };
        onScreen(Icon::Letters, "Text", ScreenCreation::Kind::Text);
        onScreen(Icon::Image, "Picture", ScreenCreation::Kind::Picture);
        onScreen(Icon::Screen, "Bar", ScreenCreation::Kind::Bar);
        onScreen(Icon::Screen, "Button", ScreenCreation::Kind::Button);
        onScreen(Icon::Screen, "Pause menu", ScreenCreation::Kind::PauseMenu);
        onScreen(Icon::Screen, "Title screen", ScreenCreation::Kind::TitleScreen);
        onScreen(Icon::Letters, "Name of a place (when walking in)", ScreenCreation::Kind::PlaceName);
        onScreen(Icon::Letters, "Hint (while somebody is there)", ScreenCreation::Kind::Hint);
        onScreen(Icon::Screen, "Fade to black (when walking in)", ScreenCreation::Kind::FadeToBlack);
        onScreen(Icon::Screen, "Fade from black (at the start)", ScreenCreation::Kind::FadeFromBlack);

        ImGui::SeparatorText("Sound");
        const auto heard = [&](Icon icon, const char* label, SoundCreation::Kind kind)
        {
            if (!IconItem(icon, pal.kindSound, label)) return;
            Entity trigger = ctx.selection.Get();                // it waits for the selected one
            if (parent.IsValid() && parent.Has<TriggerComponent>()) trigger = parent;
            place(SoundCreation::Create(scene, kind, parent, trigger));
        };
        heard(Icon::Sound, "Sound (from where it stands)", SoundCreation::Kind::Here);
        heard(Icon::Sound, "Sound when walking in", SoundCreation::Kind::WalkingIn);
        heard(Icon::Sound, "Sound when asked for (footsteps)", SoundCreation::Kind::WhenAsked);
        heard(Icon::Sound, "Ambience (everywhere)", SoundCreation::Kind::Ambience);
        heard(Icon::Sound, "Music", SoundCreation::Kind::Music);
        heard(Icon::Sound, "Echo of a place", SoundCreation::Kind::EchoOfAPlace);

        ImGui::SeparatorText("Effects");
        if (IconItem(Icon::Particles, pal.kindParticles, "Campfire"))        place(SceneEditing::CreateParticleEmitter(scene, SceneEditing::EmitterPreset::Campfire, parent));
        if (IconItem(Icon::Particles, pal.kindParticles, "Embers"))        place(SceneEditing::CreateParticleEmitter(scene, SceneEditing::EmitterPreset::Embers, parent));
        if (IconItem(Icon::Particles, pal.kindParticles, "Smoke"))           place(SceneEditing::CreateParticleEmitter(scene, SceneEditing::EmitterPreset::Smoke, parent));
        if (IconItem(Icon::Particles, pal.kindParticles, "Mist"))           place(SceneEditing::CreateParticleEmitter(scene, SceneEditing::EmitterPreset::Mist, parent));
        if (IconItem(Icon::Particles, pal.kindParticles, "Rain"))           place(SceneEditing::CreateParticleEmitter(scene, SceneEditing::EmitterPreset::Rain, parent));
        if (IconItem(Icon::Particles, pal.kindParticles, "Empty emitter"))   place(SceneEditing::CreateParticleEmitter(scene, SceneEditing::EmitterPreset::Empty, parent));
    }
}
