#include "dxpch.h"
#include "KeyframePreview.h"
#include "EditorContext.h"
#include "scene/Components.h"
#include "scene/keyframes/Keyframes.h"
#include <algorithm>

namespace DXEngine
{
    namespace
    {
        bool There(const EditorContext& ctx, Entity e) { return ctx.scene && e.IsValid() && ctx.scene->Registry().valid(e.Id()); }
        std::vector<Entity> Previewed(EditorContext& ctx)
        {
            std::vector<Entity> found;
            if (ctx.scene)
                for (const auto [id, k] : ctx.scene->Registry().view<KeyframesRuntime>().each())
                    if (k.previewed) found.push_back(ctx.scene->Wrap(id));
            return found;
        }
        void ShowAt(Entity e, float time)
        {
            Keyframes::Apply(e, time);
            e.Runtime<KeyframesComponent>().previewed = time > 0.0f;
        }
    }

    Entity KeyframePreview::Shown(EditorContext& ctx) const
    {
        const Entity e = ctx.scene && m_Entity ? ctx.scene->FindByUuid(m_Entity) : Entity();
        return There(ctx, e) ? e : Entity();
    }

    std::vector<Entity> KeyframePreview::Others(EditorContext& ctx, Entity entity) const
    {
        std::vector<Entity> found;
        if (!m_Together) return found;
        Entity root = entity;
        for (Entity up = ctx.scene->GetParent(root); up.IsValid(); up = ctx.scene->GetParent(root)) root = up;
        std::vector<Entity> open{ root };
        for (size_t i = 0; i < open.size(); ++i)
        {
            if (open[i] != entity && open[i].Has<KeyframesComponent>()) found.push_back(open[i]);
            for (Entity c = ctx.scene->FirstChild(open[i]); c.IsValid(); c = ctx.scene->NextSibling(c)) open.push_back(c);
        }
        return found;
    }

    void KeyframePreview::Look(Entity entity)
    {
        m_Seen.clear();
        for (const std::string& id : KeyframeProperties::Of(entity)) KeyframeProperties::Get(entity, id, m_Seen[id]);
        const MeshRendererComponent* r = entity.TryGet<MeshRendererComponent>();
        m_Materials = r ? r->materials : std::vector<std::shared_ptr<Material>>();
    }

    void KeyframePreview::Forget(EditorContext& ctx)
    {
        Rest(ctx);
        m_Time = m_Seconds = 0.0f;
        m_Playing = m_Recording = false;
        m_Seen.clear();
        m_Materials.clear();
    }

    // ------------------------------------------------------------------ once a frame
    void KeyframePreview::Update(EditorContext& ctx, bool open, float seconds)
    {
        if (!ctx.scene) { m_Entity = Uuid(); m_Handle = Entity(); m_Seen.clear(); return; }
        const Entity selected = ctx.selection.Get();
        const Uuid now = open && There(ctx, selected) ? ctx.scene->GetUuid(selected) : Uuid();
        m_Open = open;
        if (now != m_Entity) { Forget(ctx); m_Entity = now; m_Handle = selected; m_Stale = true; }
        if (!m_Entity) return;
        if (m_Handle != selected || m_PutBack != ctx.putBack) { m_Handle = selected; m_PutBack = ctx.putBack; m_Stale = true; }

        const KeyframesComponent* k = selected.TryGet<KeyframesComponent>();
        if (!k) { m_Time = 0.0f; m_Playing = false; }
        if (m_Playing && ctx.gizmo && ctx.gizmo->IsUsing()) m_Playing = false;       // it is in somebody's hands
        if (m_Playing)
        {
            m_Seconds += std::max(seconds, 0.0f) * k->speed;
            m_Time = Keyframes::TimeAt(*k, m_Seconds);
            if (k->mode == KeyframesMode::Once && m_Seconds >= k->length) m_Playing = false;
            m_Stale = true;
        }
        Show(ctx);
    }

    void KeyframePreview::Show(EditorContext& ctx)
    {
        const Entity e = Shown(ctx);
        if (!m_Open || !e.IsValid() || !m_Stale) return;
        m_Stale = false;
        if (const KeyframesComponent* k = e.TryGet<KeyframesComponent>())
        {
            const std::vector<Entity> others = Others(ctx, e);
            // whoever moved along and does not any more
            for (Entity was : Previewed(ctx)) if (was != e && std::ranges::find(others, was) == others.end()) Keyframes::Rest(was);
            ShowAt(e, m_Time);
            const float since = (m_Playing ? m_Seconds : m_Time) / std::max(k->speed, 0.001f);
            for (Entity other : others)
            {
                const KeyframesComponent& its = other.Get<KeyframesComponent>();
                ShowAt(other, Keyframes::TimeAt(its, since * its.speed));
            }
        }
        Look(e);
    }

    // ------------------------------------------------------------------ an edit is over
    bool KeyframePreview::TakeEdits(EditorContext& ctx)
    {
        bool back = false;
        Entity shown = Shown(ctx);
        if (There(ctx, shown) && shown == m_Handle && m_PutBack == ctx.putBack && !m_Stale && m_Recording && !m_Playing)
        {
            // another material was put on: that is no change of the one's values
            const MeshRendererComponent* r = shown.TryGet<MeshRendererComponent>();
            const bool sameMaterials = !r || r->materials == m_Materials;
            for (const auto& [property, was] : std::map<std::string, DirectX::XMFLOAT4>(m_Seen))
            {
                DirectX::XMFLOAT4 now;
                const KeyframeProperty* p = KeyframeProperties::Find(property);
                if (!p || !KeyframeProperties::Get(shown, property, now) || KeyframeProperties::Same(p->kind, was, now)) continue;
                if (!sameMaterials && property.starts_with("material.")) continue;
                if (!shown.Has<KeyframesComponent>()) shown.Add<KeyframesComponent>();
                Keyframes::Record(shown, property, m_Time, was);
            }
            Look(shown);
        }
        // What has keys and was changed at another time than 0 without recording: it goes back to where they say.
        else if (shown.IsValid() && shown == m_Handle && m_PutBack == ctx.putBack && !m_Stale && !m_Playing && shown.Has<KeyframesComponent>() && shown.Runtime<KeyframesComponent>().previewed)
            for (const KeyframeTrack& t : shown.Get<KeyframesComponent>().tracks)
            {
                const auto seen = m_Seen.find(t.property);
                DirectX::XMFLOAT4 now;
                if (seen != m_Seen.end() && KeyframeProperties::Get(shown, t.property, now) && !KeyframeProperties::Same(KeyframeProperties::Find(t.property)->kind, seen->second, now)) back = true;
            }
        return back;
    }

    void KeyframePreview::BeginStep(EditorContext& ctx)
    {
        if (!ctx.scene) return;
        const bool back = TakeEdits(ctx);
        Rest(ctx);
        Keyframes::FollowEdits(*ctx.scene);
        if (back) ctx.notice = "That has keyframes: turn on Record to change it at this time, or go to the start to move all of it";
    }

    void KeyframePreview::Rest(EditorContext& ctx)
    {
        for (Entity e : Previewed(ctx)) { Keyframes::Rest(e); }
        m_Stale = true;
    }

    // ------------------------------------------------------------------ the Timeline's controls
    void KeyframePreview::SetTime(EditorContext& ctx, float seconds)
    {
        m_Playing = false;
        m_Time = m_Seconds = std::max(seconds, 0.0f);
        m_Stale = true;
        Show(ctx);
    }

    void KeyframePreview::Play(EditorContext& ctx)
    {
        const Entity e = Shown(ctx);
        const KeyframesComponent* k = e.IsValid() ? e.TryGet<KeyframesComponent>() : nullptr;
        if (!k) return;
        m_Seconds = m_Time >= k->length - Keyframes::kSameTime ? 0.0f : m_Time;
        m_Playing = true;
        m_Recording = false;
    }

    void KeyframePreview::Record(EditorContext& ctx, bool on)
    {
        if (on && !m_Recording && Shown(ctx).IsValid()) { m_Playing = false; Look(Shown(ctx)); }       // (what was changed before is no key)
        m_Recording = on;
    }

    void KeyframePreview::SetTogether(EditorContext& ctx, bool on)
    {
        m_Together = on;
        m_Stale = true;
        Show(ctx);
    }

    // ------------------------------------------------------------------
    KeyframePreview::AtRest::AtRest(EditorContext& ctx)
    {
        m_Entities = Previewed(ctx);
        for (Entity e : m_Entities)
        {
            for (const KeyframeTrack& t : e.Get<KeyframesComponent>().tracks)
                if (DirectX::XMFLOAT4 v; KeyframeProperties::Get(e, t.property, v)) m_Values.push_back({ e, t.property, v });
            Keyframes::Rest(e);
        }
    }

    KeyframePreview::AtRest::~AtRest()
    {
        for (const Value& v : m_Values) KeyframeProperties::Set(v.entity, v.property, v.value);
        for (Entity e : m_Entities) e.Runtime<KeyframesComponent>().previewed = true;
    }
}
