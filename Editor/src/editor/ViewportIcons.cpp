#include "dxpch.h"
#include "ViewportIcons.h"
#include "audio/SoundComponents.h"
#include "physics/TriggerComponent.h"
#include "scene/SceneDoorComponent.h"
#include "scene/ReflectionProbeComponent.h"
#include "scene/EditorFlags.h"
#include "EditorSelection.h"
#include "EditorTheme.h"
#include "ViewportMath.h"
#include "ui/ScreenComponents.h"
#include "scene/Components.h"
#include <algorithm>
#include <cmath>

namespace DXEngine::ViewportIcons
{
    namespace
    {
        ImU32 WithAlpha(ImVec4 c, float alpha) { c.w *= alpha; return ImGui::ColorConvertFloat4ToU32(c); }

        // a light's colour, brought to full brightness (a dim warm light still shows as warm, not as black)
        ImVec4 LightTint(const LightComponent& light)
        {
            const float m = std::max({ light.color.x, light.color.y, light.color.z, 1e-3f });
            const ImVec4 c{ light.color.x / m, light.color.y / m, light.color.z / m, 1.0f };
            // a little towards white: a pure blue icon on a blue sky would vanish
            return ImVec4(0.25f + 0.75f * c.x, 0.25f + 0.75f * c.y, 0.25f + 0.75f * c.z, 1.0f);
        }
    }

    std::vector<ViewportIcon> Collect(Scene& scene, const DirectX::XMFLOAT4X4& view, const DirectX::XMFLOAT4X4& projection,
                                      const DirectX::XMFLOAT3& eye, float x, float y, float w, float h,
                                      const ViewportIconSettings& settings, const EditorSelection& selection, ImU32 selectedColour)
    {
        std::vector<ViewportIcon> icons;
        if (w < 1.0f || h < 1.0f) return icons;
        const EditorTheme::Palette& pal = EditorTheme::Colors();
        for (auto [id, transform] : scene.Registry().view<TransformComponent>().each())
        {
            Entity e = scene.Wrap(id);
            ViewportIcon icon;
            if (EditorFlags::IsHidden(scene, e)) continue;                    // the hierarchy's eye
            icon.pickable = !EditorFlags::IsLocked(scene, e);
            ImVec4 colour;
            if (const LightComponent* light = e.TryGet<LightComponent>())
            {
                if (!settings.lights) continue;
                icon.icon = light->type == LightType::Directional ? Icon::Sun : light->type == LightType::Spot ? Icon::Spot : Icon::Light;
                colour = LightTint(*light);
            }
            else if (const CameraComponent* camera = e.TryGet<CameraComponent>())
            {
                if (!settings.cameras) continue;
                icon.icon = Icon::Camera;
                colour = camera->primary ? ImVec4(0.47f, 0.78f, 1.0f, 1.0f) : ImVec4(0.75f, 0.78f, 0.85f, 1.0f);
            }
            else if (e.Has<ParticleEmitterComponent>())
            {
                if (!settings.particles) continue;
                icon.icon = Icon::Particles;
                colour = pal.kindParticles;
            }
            else if (e.Has<ReflectionProbeComponent>() && !e.Has<MeshRendererComponent>())
            {
                if (!settings.lights) continue;
                icon.icon = Icon::Probe;
                colour = pal.kindProbe;
            }
            else if ((e.Has<SoundComponent>() || e.Has<SoundSpaceComponent>()) && !e.Has<MeshRendererComponent>() && !e.Has<ScreenRectComponent>())
            {
                if (!settings.sounds) continue;
                icon.icon = Icon::Sound;
                colour = pal.kindSound;
            }
            else if ((e.Has<TriggerComponent>() || e.Has<SceneDoorComponent>()) && !e.Has<MeshRendererComponent>())
            {
                if (!settings.triggers) continue;
                icon.icon = e.Has<SceneDoorComponent>() ? Icon::Door : Icon::Trigger;
                colour = pal.kindTrigger;
            }
            else if (e.Has<PathComponent>() && !e.Has<MeshRendererComponent>())
            {
                if (!settings.paths) continue;
                icon.icon = Icon::Path;
                colour = pal.kindPath;
            }
            else continue;

            const DirectX::XMFLOAT3 at{ transform.world._41, transform.world._42, transform.world._43 };
            const float dx = at.x - eye.x, dy = at.y - eye.y, dz = at.z - eye.z;
            icon.distance = std::sqrt(dx * dx + dy * dy + dz * dz);
            if (icon.distance > settings.maxDistance) continue;
            DirectX::XMFLOAT2 s;
            if (!ViewportMath::ProjectToViewport(at, view, projection, w, h, s)) continue;
            icon.size = settings.size * EditorTheme::Scale();
            if (s.x < -icon.size || s.y < -icon.size || s.x > w + icon.size || s.y > h + icon.size) continue;

            const float fadeStart = settings.maxDistance * settings.fadeFrom;
            const float fade = icon.distance <= fadeStart ? 1.0f
                             : std::clamp(1.0f - (icon.distance - fadeStart) / std::max(settings.maxDistance - fadeStart, 1e-3f), 0.0f, 1.0f);
            icon.entity = e;
            icon.centre = ImVec2(x + s.x, y + s.y);
            icon.selected = selection.Is(e);
            icon.colour = icon.selected ? selectedColour : WithAlpha(colour, 0.35f + 0.65f * fade);
            icons.push_back(icon);
        }
        std::sort(icons.begin(), icons.end(), [](const ViewportIcon& a, const ViewportIcon& b) { return a.distance > b.distance; });
        return icons;
    }

    Entity HitTest(const std::vector<ViewportIcon>& icons, ImVec2 mouse)
    {
        for (size_t i = icons.size(); i-- > 0;)                 // near to far: the one drawn on top first
        {
            const ViewportIcon& icon = icons[i];
            if (!icon.pickable) continue;                                    // locked: a click goes through
            const float half = icon.size * 0.5f;
            if (std::fabs(mouse.x - icon.centre.x) <= half && std::fabs(mouse.y - icon.centre.y) <= half) return icon.entity;
        }
        return Entity();
    }

    void Draw(ImDrawList* list, const std::vector<ViewportIcon>& icons)
    {
        for (const ViewportIcon& icon : icons)
        {
            const float r = icon.size * 0.5f;
            // a dark disc behind, so the icon reads on a bright sky as on dark ground
            const ImU32 back = icon.selected ? IM_COL32(40, 26, 6, 200) : IM_COL32(14, 16, 22, 150);
            list->AddCircleFilled(icon.centre, r, back, 24);
            list->AddCircle(icon.centre, r, icon.colour, 24, icon.selected ? 2.0f : 1.0f);
            EditorIcons::Draw(list, icon.icon, icon.centre, icon.size * 0.62f, icon.colour);
        }
    }
}
