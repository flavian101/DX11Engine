#include "dxpch.h"
#include "KeyframeProperties.h"
#include "resources/material/Material.h"
#include "resources/mesh/Mesh.h"
#include "scene/Components.h"
#include "scene/SceneMaterials.h"
#include "audio/SoundComponents.h"
#include "ui/ScreenComponents.h"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace DXEngine
{
    using namespace DirectX;

    namespace
    {
        XMFLOAT4 Three(const XMFLOAT3& v) { return { v.x, v.y, v.z, 0.0f }; }
        XMFLOAT3 Three(const XMFLOAT4& v) { return { v.x, v.y, v.z }; }
        XMFLOAT4 One(float v) { return { v, 0.0f, 0.0f, 0.0f }; }
        constexpr float kMostPriority = 1000000.0f;          // (as a scene file may have)

        // ---- a material of a Mesh renderer: the slot's, else the mesh's own
        std::shared_ptr<Material> MaterialOf(Entity e, int slot)
        {
            const MeshRendererComponent* r = e.TryGet<MeshRendererComponent>();
            if (!r || slot < 0) return nullptr;
            if (static_cast<size_t>(slot) < r->materials.size() && r->materials[slot]) return r->materials[slot];
            return r->mesh && static_cast<size_t>(slot) < r->mesh->GetDrawnSubmeshCount() ? r->mesh->GetMaterial(slot) : nullptr;
        }

        // One that nobody else draws with: an override of what is there
        Material* OwnMaterial(Entity e, int slot)
        {
            const std::shared_ptr<Material> now = MaterialOf(e, slot);
            if (!now) return nullptr;
            MeshRendererComponent& r = e.Get<MeshRendererComponent>();
            bool own = static_cast<size_t>(slot) < r.materials.size() && r.materials[slot] && r.materials[slot]->GetFile().empty();
            if (own)
            {
                int users = 0;
                SceneMaterials::ForEach(*e.GetScene(), [&](Entity, std::shared_ptr<Material>& m) { users += m == now; });
                own = users <= 1;
            }
            if (own) return now.get();
            if (r.materials.size() <= static_cast<size_t>(slot)) r.materials.resize(static_cast<size_t>(slot) + 1);
            r.materials[slot] = MaterialFactory::CreateOverride(now);
            return r.materials[slot].get();
        }

        // What the game or the Timeline writes to: never a file's or a model's own, which others draw with
        Material* Written(Entity e, int slot)
        {
            const MeshRendererComponent* r = e.TryGet<MeshRendererComponent>();
            if (!r || slot < 0) return nullptr;
            const bool own = static_cast<size_t>(slot) < r->materials.size() && r->materials[slot] && r->materials[slot]->GetFile().empty();
            return own ? r->materials[slot].get() : OwnMaterial(e, slot);
        }

        int MaterialCount(Entity e)
        {
            const MeshRendererComponent* r = e.TryGet<MeshRendererComponent>();
            if (!r) return 0;
            return static_cast<int>(std::max<size_t>(r->mesh ? r->mesh->GetDrawnSubmeshCount() : 0, r->materials.size()));
        }
        bool HasMaterial(Entity e, int slot) { return MaterialOf(e, slot) != nullptr; }

        // ---- the values of a material that can be keyed
        void WriteColor(Material& m, const XMFLOAT4& v)     { m.SetDiffuseColor({ v.x, v.y, v.z, m.GetProperties().diffuseColor.w }); }
        void WriteGlow(Material& m, const XMFLOAT4& v)      { m.SetEmissiveColor({ v.x, v.y, v.z, m.GetProperties().emissiveColor.w }); }
        void WriteGlowPower(Material& m, const XMFLOAT4& v) { m.SetEmissiveIntensity(std::max(v.x, 0.0f)); }

        void WriteAlpha(Material& m, const XMFLOAT4& v)     { m.SetAlpha(v.x); }
        // (a solid or an additive material takes no notice of its alpha unless it is told to, and a blended one is gone at a tenth: RenderState::fades)
        void Fades(Material& m) { m.GetRenderState().fades = true; }
        void WriteOpacity(Material& m, const XMFLOAT4& v)   { m.SetAlpha(v.x); Fades(m); }

        template<void (*Write)(Material&, const XMFLOAT4&)>
        void SetMaterial(Entity e, int slot, const XMFLOAT4& v) { if (Material* m = Written(e, slot)) Write(*m, v); }

        // The edit that made the first key was one of a material others draw with, too: it was meant for this entity alone.
        template<void (*Write)(Material&, const XMFLOAT4&)>
        void MakeOwn(Entity e, int slot, const XMFLOAT4& before)
        {
            const std::shared_ptr<Material> shared = MaterialOf(e, slot);
            Material* own = OwnMaterial(e, slot);
            if (!own || own == shared.get()) return;
            Write(*shared, before);
        }

        void MakeOwnThatFades(Entity e, int slot, const XMFLOAT4& before)
        {
            MakeOwn<WriteAlpha>(e, slot, before);
            if (Material* m = Written(e, slot)) Fades(*m);
        }

        std::vector<KeyframeProperty> BuiltIn()
        {
            std::vector<KeyframeProperty> all;
            const auto transform = [](Entity e, int) { return e.Has<TransformComponent>(); };
            all.push_back({ "transform.position", "Position", KeyframeKind::Vector, transform,
                [](Entity e, int) { return Three(e.Get<TransformComponent>().position); },
                [](Entity e, int, const XMFLOAT4& v) { e.Get<TransformComponent>().position = Three(v); } });
            all.push_back({ "transform.rotation", "Rotation", KeyframeKind::Rotation, transform,
                [](Entity e, int) { return e.Get<TransformComponent>().rotation; },
                [](Entity e, int, const XMFLOAT4& v) { e.Get<TransformComponent>().rotation = v; } });
            all.push_back({ "transform.scale", "Scale", KeyframeKind::Vector, transform,
                [](Entity e, int) { return Three(e.Get<TransformComponent>().scale); },
                [](Entity e, int, const XMFLOAT4& v) { e.Get<TransformComponent>().scale = Three(v); } });

            const auto light = [](Entity e, int) { return e.Has<LightComponent>(); };
            all.push_back({ "light.color", "Light: colour", KeyframeKind::Color, light,
                [](Entity e, int) { return Three(e.Get<LightComponent>().color); },
                [](Entity e, int, const XMFLOAT4& v) { e.Get<LightComponent>().color = Three(v); } });
            all.push_back({ "light.intensity", "Light: brightness", KeyframeKind::Number, light,
                [](Entity e, int) { return One(e.Get<LightComponent>().intensity); },
                [](Entity e, int, const XMFLOAT4& v) { e.Get<LightComponent>().intensity = std::max(v.x, 0.0f); }, nullptr, 0.0f, 100000.0f });
            all.push_back({ "light.range", "Light: range", KeyframeKind::Number, light,
                [](Entity e, int) { return One(e.Get<LightComponent>().range); },
                [](Entity e, int, const XMFLOAT4& v) { e.Get<LightComponent>().range = std::max(v.x, 0.01f); }, nullptr, 0.01f, 100000.0f });

            all.push_back({ "camera.fov", "Camera: field of view", KeyframeKind::Number, [](Entity e, int) { return e.Has<CameraComponent>(); },
                [](Entity e, int) { return One(e.Get<CameraComponent>().fieldOfView); },
                [](Entity e, int, const XMFLOAT4& v) { e.Get<CameraComponent>().fieldOfView = std::clamp(v.x, 1.0f, 170.0f); }, nullptr, 1.0f, 170.0f });
            all.push_back({ "camera.priority", "Camera: priority", KeyframeKind::Whole, [](Entity e, int) { return e.Has<CameraComponent>(); },
                [](Entity e, int) { return One(static_cast<float>(e.Get<CameraComponent>().priority)); },
                [](Entity e, int, const XMFLOAT4& v) { e.Get<CameraComponent>().priority = static_cast<int>(std::lround(std::clamp(v.x, -kMostPriority, kMostPriority))); },
                nullptr, -kMostPriority, kMostPriority });
            all.back().hint = "The game looks through the camera with the highest one, and Primary counts as 1000: a key of 2000 takes the view, one of 0 gives it back. "
                              "The view moves over in the Blend time of the camera it goes to.";

            all.push_back({ "mesh.visible", "Visible", KeyframeKind::YesNo, [](Entity e, int) { return e.Has<MeshRendererComponent>(); },
                [](Entity e, int) { return One(e.Get<MeshRendererComponent>().visible ? 1.0f : 0.0f); },
                [](Entity e, int, const XMFLOAT4& v) { e.Get<MeshRendererComponent>().visible = v.x >= 0.5f; } });

            all.push_back({ "material.color", "Material: colour", KeyframeKind::Color, HasMaterial,
                [](Entity e, int slot) { const XMFLOAT4 c = MaterialOf(e, slot)->GetProperties().diffuseColor; return XMFLOAT4{ c.x, c.y, c.z, 0.0f }; },
                SetMaterial<WriteColor>, MakeOwn<WriteColor>, 0.0f, 0.0f, MaterialCount });
            all.push_back({ "material.glow", "Material: glow colour", KeyframeKind::Color, HasMaterial,
                [](Entity e, int slot) { const XMFLOAT4 c = MaterialOf(e, slot)->GetProperties().emissiveColor; return XMFLOAT4{ c.x, c.y, c.z, 0.0f }; },
                SetMaterial<WriteGlow>, MakeOwn<WriteGlow>, 0.0f, 0.0f, MaterialCount });
            all.push_back({ "material.glowPower", "Material: glow", KeyframeKind::Number, HasMaterial,
                [](Entity e, int slot) { return One(MaterialOf(e, slot)->GetProperties().emissiveIntensity); },
                SetMaterial<WriteGlowPower>, MakeOwn<WriteGlowPower>, 0.0f, 100.0f, MaterialCount });
            all.push_back({ "material.opacity", "Material: opacity", KeyframeKind::Number, HasMaterial,
                [](Entity e, int slot) { return One(MaterialOf(e, slot)->GetProperties().alpha); },
                SetMaterial<WriteOpacity>, MakeOwnThatFades, 0.0f, 1.0f, MaterialCount });
            all.back().hint = "1: as it is, 0: gone. A solid thing is see-through only in between. A material graph that says its own opacity goes by that instead.";

            const auto particles = [](Entity e, int) { return e.Has<ParticleEmitterComponent>(); };
            all.push_back({ "particles.rate", "Particles: rate", KeyframeKind::Number, particles,
                [](Entity e, int) { return One(e.Get<ParticleEmitterComponent>().settings.spawnRate); },
                [](Entity e, int, const XMFLOAT4& v)
                {
                    ParticleEmitterComponent& c = e.Get<ParticleEmitterComponent>();
                    c.settings.spawnRate = std::clamp(v.x, 0.0f, Particles::EmitterSettings::kSpawnRateMax);
                    c.MarkChanged();
                }, nullptr, 0.0f, Particles::EmitterSettings::kSpawnRateMax });
            all.back().hint = "How many are born in a second. 0 ends an effect softly: those that are there live on to their end.";
            all.push_back({ "particles.playing", "Particles: playing", KeyframeKind::YesNo, particles,
                [](Entity e, int) { return One(e.Get<ParticleEmitterComponent>().playing ? 1.0f : 0.0f); },
                [](Entity e, int, const XMFLOAT4& v) { e.Get<ParticleEmitterComponent>().playing = v.x >= 0.5f; } });
            all.back().hint = "From no to yes starts an effect, bursts and all. From yes to no holds it still in the air: to end one, take its rate to 0.";

            all.push_back({ "animator.speed", "Animator: speed", KeyframeKind::Number, [](Entity e, int) { return e.Has<AnimatorComponent>(); },
                [](Entity e, int) { return One(e.Get<AnimatorComponent>().speed); },
                [](Entity e, int, const XMFLOAT4& v) { e.Get<AnimatorComponent>().speed = v.x; }, nullptr, -10.0f, 10.0f });

            const auto sound = [](Entity e, int) { return e.Has<SoundComponent>(); };
            all.push_back({ "sound.volume", "Sound: volume", KeyframeKind::Number, sound,
                [](Entity e, int) { return One(e.Get<SoundComponent>().volume); },
                [](Entity e, int, const XMFLOAT4& v) { e.Get<SoundComponent>().volume = std::clamp(v.x, 0.0f, SoundComponent::kLoudest); }, nullptr, 0.0f, SoundComponent::kLoudest });
            all.push_back({ "sound.pitch", "Sound: pitch", KeyframeKind::Number, sound,
                [](Entity e, int) { return One(e.Get<SoundComponent>().pitch); },
                [](Entity e, int, const XMFLOAT4& v) { e.Get<SoundComponent>().pitch = std::clamp(v.x, SoundComponent::kLowest, SoundComponent::kHighest); }, nullptr, SoundComponent::kLowest, SoundComponent::kHighest });
            all.push_back({ "sound.on", "Sound: on", KeyframeKind::YesNo, sound,
                [](Entity e, int) { return One(e.Get<SoundComponent>().on ? 1.0f : 0.0f); },
                [](Entity e, int, const XMFLOAT4& v) { e.Get<SoundComponent>().on = v.x >= 0.5f; } });
            all.back().hint = "Turned on, it is heard from its start: one moment on a Timeline.";

            const auto rect = [](Entity e, int) { return e.Has<ScreenRectComponent>(); };
            all.push_back({ "screen.opacity", "Screen: opacity", KeyframeKind::Number, rect,
                [](Entity e, int) { return One(e.Get<ScreenRectComponent>().opacity); },
                [](Entity e, int, const XMFLOAT4& v) { e.Get<ScreenRectComponent>().opacity = std::clamp(v.x, 0.0f, 1.0f); }, nullptr, 0.0f, 1.0f });
            all.back().hint = "Of it and all that is in it. A black image over the whole screen that goes from 0 to 1 is a fade to black.";
            all.push_back({ "screen.offset", "Screen: offset", KeyframeKind::Vector, rect,
                [](Entity e, int) { const XMFLOAT2 o = e.Get<ScreenRectComponent>().offset; return XMFLOAT4{ o.x, o.y, 0.0f, 0.0f }; },
                [](Entity e, int, const XMFLOAT4& v) { e.Get<ScreenRectComponent>().offset = { v.x, v.y }; } });
            all.push_back({ "screen.size", "Screen: size", KeyframeKind::Vector, rect,
                [](Entity e, int) { const XMFLOAT2 s = e.Get<ScreenRectComponent>().size; return XMFLOAT4{ s.x, s.y, 0.0f, 0.0f }; },
                [](Entity e, int, const XMFLOAT4& v) { e.Get<ScreenRectComponent>().size = { std::max(v.x, 0.0f), std::max(v.y, 0.0f) }; } });
            all.push_back({ "screen.visible", "Screen: visible", KeyframeKind::YesNo, rect,
                [](Entity e, int) { return One(e.Get<ScreenRectComponent>().visible ? 1.0f : 0.0f); },
                [](Entity e, int, const XMFLOAT4& v) { e.Get<ScreenRectComponent>().visible = v.x >= 0.5f; } });
            const auto text = [](Entity e, int) { return e.Has<ScreenTextComponent>(); };
            all.push_back({ "text.colour", "Text: colour", KeyframeKind::Color, text,
                [](Entity e, int) { const XMFLOAT4 c = e.Get<ScreenTextComponent>().colour; return XMFLOAT4{ c.x, c.y, c.z, 0.0f }; },
                [](Entity e, int, const XMFLOAT4& v) { XMFLOAT4& c = e.Get<ScreenTextComponent>().colour; c = { v.x, v.y, v.z, c.w }; } });
            all.push_back({ "text.size", "Text: size", KeyframeKind::Number, text,
                [](Entity e, int) { return One(e.Get<ScreenTextComponent>().size); },
                [](Entity e, int, const XMFLOAT4& v) { e.Get<ScreenTextComponent>().size = std::clamp(v.x, 1.0f, 1000.0f); }, nullptr, 1.0f, 1000.0f });
            const auto image = [](Entity e, int) { return e.Has<ScreenImageComponent>(); };
            all.push_back({ "image.colour", "Image: colour", KeyframeKind::Color, image,
                [](Entity e, int) { const XMFLOAT4 c = e.Get<ScreenImageComponent>().colour; return XMFLOAT4{ c.x, c.y, c.z, 0.0f }; },
                [](Entity e, int, const XMFLOAT4& v) { XMFLOAT4& c = e.Get<ScreenImageComponent>().colour; c = { v.x, v.y, v.z, c.w }; } });
            all.push_back({ "image.amount", "Image: how much of it", KeyframeKind::Number, image,
                [](Entity e, int) { return One(e.Get<ScreenImageComponent>().amount); },
                [](Entity e, int, const XMFLOAT4& v) { e.Get<ScreenImageComponent>().amount = std::clamp(v.x, 0.0f, 1.0f); }, nullptr, 0.0f, 1.0f });
            all.back().hint = "A bar: 0 is empty, 1 is full.";
            return all;
        }

        std::vector<KeyframeProperty>& Table() { static std::vector<KeyframeProperty> all = BuiltIn(); return all; }
    }

    const std::vector<KeyframeProperty>& KeyframeProperties::All() { return Table(); }

    void KeyframeProperties::Register(KeyframeProperty property)
    {
        for (KeyframeProperty& p : Table()) if (p.id == property.id) { p = std::move(property); return; }
        Table().push_back(std::move(property));
    }

    const KeyframeProperty* KeyframeProperties::Find(const std::string& id, int* slot)
    {
        const size_t hash = id.find('#');
        int which = 0;
        if (hash != std::string::npos)
        {
            const std::string number = id.substr(hash + 1);
            if (number.empty() || number.size() > 4 || number.find_first_not_of("0123456789") != std::string::npos) return nullptr;
            which = std::stoi(number);
        }
        for (const KeyframeProperty& p : Table())
            if (id.compare(0, hash, p.id) == 0)
            {
                if (which > 0 && !p.slots) return nullptr;
                if (slot) *slot = which;
                return &p;
            }
        return nullptr;
    }

    std::vector<std::string> KeyframeProperties::Of(Entity entity)
    {
        std::vector<std::string> ids;
        for (const KeyframeProperty& p : Table())
            for (int slot = 0, count = p.slots ? p.slots(entity) : 1; slot < count; ++slot)
                if (p.has(entity, slot)) ids.push_back(slot ? p.id + "#" + std::to_string(slot) : p.id);
        return ids;
    }

    std::string KeyframeProperties::NameOf(const std::string& id)
    {
        int slot = 0;
        const KeyframeProperty* p = Find(id, &slot);
        if (!p) return id;
        const size_t colon = p->name.find(':');
        return slot && colon != std::string::npos ? p->name.substr(0, colon) + " " + std::to_string(slot + 1) + p->name.substr(colon) : p->name;
    }

    bool KeyframeProperties::Get(Entity entity, const std::string& id, XMFLOAT4& value)
    {
        int slot = 0;
        const KeyframeProperty* p = entity.IsValid() ? Find(id, &slot) : nullptr;
        if (!p || !p->has(entity, slot)) return false;
        value = p->get(entity, slot);
        return true;
    }

    bool KeyframeProperties::Set(Entity entity, const std::string& id, const XMFLOAT4& value)
    {
        int slot = 0;
        const KeyframeProperty* p = entity.IsValid() ? Find(id, &slot) : nullptr;
        if (!p || !p->has(entity, slot)) return false;
        // (written only when it is another one: what watches a transform or a material is not told of nothing)
        if (const XMFLOAT4 now = p->get(entity, slot); std::memcmp(&now, &value, sizeof now) != 0) p->set(entity, slot, value);
        return true;
    }

    bool KeyframeProperties::Jumps(KeyframeKind kind) { return kind == KeyframeKind::YesNo || kind == KeyframeKind::Whole; }

    bool KeyframeProperties::Same(KeyframeKind kind, const XMFLOAT4& a, const XMFLOAT4& b, float tolerance)
    {
        const float x[4] = { a.x, a.y, a.z, a.w }, y[4] = { b.x, b.y, b.z, b.w };
        const int n = kind == KeyframeKind::Rotation ? 4 : kind == KeyframeKind::Number || Jumps(kind) ? 1 : 3;
        bool same = true, opposite = kind == KeyframeKind::Rotation;
        for (int i = 0; i < n; ++i)
        {
            const float room = tolerance * std::max(1.0f, std::fabs(x[i]));
            same = same && std::fabs(x[i] - y[i]) <= room;
            opposite = opposite && std::fabs(x[i] + y[i]) <= room;
        }
        return same || opposite;
    }
}
