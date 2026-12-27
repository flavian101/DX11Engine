#include "dxpch.h"
#include "ScreenLayout.h"
#include "ScreenComponents.h"
#include "physics/TriggerComponent.h"
#include <algorithm>
#include <iterator>

namespace DXEngine
{
    namespace
    {
        constexpr float kSeen = 1.0f / 512.0f;                   // less cannot be seen

        const ScreenKeys::Key kKeys[] = {
            { 0x1B, "Escape" }, { 0x09, "Tab" }, { 0x0D, "Enter" }, { 0x20, "Space" }, { 0x08, "Backspace" },
            { 'A', "A" }, { 'B', "B" }, { 'C', "C" }, { 'D', "D" }, { 'E', "E" }, { 'F', "F" }, { 'G', "G" }, { 'H', "H" }, { 'I', "I" }, { 'J', "J" },
            { 'K', "K" }, { 'L', "L" }, { 'M', "M" }, { 'N', "N" }, { 'O', "O" }, { 'P', "P" }, { 'Q', "Q" }, { 'R', "R" }, { 'S', "S" }, { 'T', "T" },
            { 'U', "U" }, { 'V', "V" }, { 'W', "W" }, { 'X', "X" }, { 'Y', "Y" }, { 'Z', "Z" } };

        void Fit(const ScreenRectComponent& r, const ScreenElement& in, float scale, ScreenElement& out)
        {
            const auto along = [&](float from, float to, bool fill, float anchor, float pivot, float offset, float size, float& a, float& b)
            {
                if (fill)
                {
                    a = from + r.margin * scale;
                    b = std::max(a, to - r.margin * scale);
                    return;
                }
                a = from + (to - from) * anchor + (offset - size * pivot) * scale;
                b = a + size * scale;
            };
            along(in.x0, in.x1, r.fillWidth, r.anchor.x, r.pivot.x, r.offset.x, r.size.x, out.x0, out.x1);
            along(in.y0, in.y1, r.fillHeight, r.anchor.y, r.pivot.y, r.offset.y, r.size.y, out.y0, out.y1);
        }

        struct Placing
        {
            Scene& scene;
            const ScreenLayout::Options& options;
            float scale;
            std::unordered_set<entt::entity> holds;              // has something chosen in it
            std::vector<ScreenElement> placed;

            void One(entt::entity e, const ScreenElement& in, bool chosenAbove)
            {
                entt::registry& registry = scene.Registry();
                const ScreenRectComponent& r = registry.get<ScreenRectComponent>(e);
                const bool chosen = chosenAbove || (options.chosen && options.chosen->contains(e));
                float shown = 1.0f;
                if (options.playing) shown = r.runtime.shown;
                else
                {
                    if (!chosen && !holds.contains(e) && ScreenLayout::ComesLater(scene, scene.Wrap(e))) return;
                    if (const EditorFlagsComponent* flags = registry.try_get<EditorFlagsComponent>(e); flags && flags->hiddenInEditor) return;
                }
                ScreenElement me;
                me.entity = e;
                me.opacity = in.opacity * std::clamp(r.opacity, 0.0f, 1.0f) * shown;
                if (!r.visible || me.opacity < kSeen) return;
                Fit(r, in, scale, me);
                me.tint = in.tint;
                me.button = in.button;
                me.menu = in.menu;
                if (registry.all_of<ScreenMenuComponent>(e)) me.menu = e;
                if (const ScreenButtonComponent* b = registry.try_get<ScreenButtonComponent>(e))
                {
                    const float h = options.playing ? std::clamp(b->runtime.hover, 0.0f, 1.0f) : 0.0f;
                    me.button = e;
                    me.tint.x *= b->idle.x + (b->chosen.x - b->idle.x) * h;
                    me.tint.y *= b->idle.y + (b->chosen.y - b->idle.y) * h;
                    me.tint.z *= b->idle.z + (b->chosen.z - b->idle.z) * h;
                }
                placed.push_back(me);

                std::vector<entt::entity> children;
                for (Entity c = scene.FirstChild(scene.Wrap(e)); c; c = scene.NextSibling(c))
                    if (c.Has<ScreenRectComponent>()) children.push_back(c.Id());
                Several(children, me, chosen);
            }

            void Several(std::vector<entt::entity>& all, const ScreenElement& in, bool chosenAbove)
            {
                std::stable_sort(all.begin(), all.end(), [&](entt::entity a, entt::entity b)
                    { return scene.Registry().get<ScreenRectComponent>(a).order < scene.Registry().get<ScreenRectComponent>(b).order; });
                for (const entt::entity e : all) One(e, in, chosenAbove);
            }
        };

        ScreenElement Whole(float width, float height) { ScreenElement e; e.x1 = width; e.y1 = height; return e; }
    }

    const ScreenKeys::Key* ScreenKeys::All(int& count) { count = static_cast<int>(std::size(kKeys)); return kKeys; }
    const char* ScreenKeys::NameOf(int code)
    {
        for (const Key& k : kKeys) if (k.code == code) return k.name;
        return "";
    }
    int ScreenKeys::Parse(const std::string& name)
    {
        for (const Key& k : kKeys) if (name == k.name) return k.code;
        return 0;
    }

    float ScreenLayout::Scale(float width, float height) { return std::max(std::min(height / 1080.0f, width / 1440.0f), 1e-4f); }

    Uuid ScreenLayout::TriggerOf(Scene& scene, Entity entity)
    {
        const ScreenRectComponent* r = entity.TryGet<ScreenRectComponent>();
        if (!r) return {};
        return r->trigger ? r->trigger : entity.Has<TriggerComponent>() ? scene.GetUuid(entity) : Uuid();
    }

    bool ScreenLayout::ComesLater(Scene& scene, Entity entity)
    {
        const ScreenRectComponent* r = entity.TryGet<ScreenRectComponent>();
        const ScreenMenuComponent* menu = entity.TryGet<ScreenMenuComponent>();
        return r && (TriggerOf(scene, entity) || r->delay > 0.0f || r->seconds > 0.0f || (menu && !menu->openAtStart));
    }

    std::vector<ScreenElement> ScreenLayout::Place(Scene& scene, float width, float height, const Options& options)
    {
        auto view = scene.Registry().view<ScreenRectComponent>();
        if (view.empty() || !(width > 0.0f) || !(height > 0.0f)) return {};
        Placing placing{ scene, options, Scale(width, height), {}, {} };
        if (options.chosen)
            for (const entt::entity e : *options.chosen)
                for (Entity up = scene.Wrap(e); up; up = scene.GetParent(up))
                    if (!placing.holds.insert(up.Id()).second) break;

        std::vector<entt::entity> roots;                         // in the order they were made, which is the file's
        for (const entt::entity e : view)
            if (const Entity above = scene.GetParent(scene.Wrap(e)); !above || !above.Has<ScreenRectComponent>()) roots.push_back(e);
        std::sort(roots.begin(), roots.end(), [](entt::entity a, entt::entity b) { return entt::to_entity(a) < entt::to_entity(b); });
        placing.Several(roots, Whole(width, height), false);
        return std::move(placing.placed);
    }

    bool ScreenLayout::RectOf(Scene& scene, Entity entity, float width, float height, ScreenElement& out)
    {
        std::vector<entt::entity> way;
        for (Entity e = entity; e && e.Has<ScreenRectComponent>(); e = scene.GetParent(e)) way.push_back(e.Id());
        if (way.empty()) return false;
        ScreenElement in = Whole(width, height);
        const float scale = Scale(width, height);
        for (auto it = way.rbegin(); it != way.rend(); ++it)
        {
            const ScreenRectComponent& r = scene.Registry().get<ScreenRectComponent>(*it);
            ScreenElement next;
            Fit(r, in, scale, next);
            next.entity = *it;
            next.opacity = in.opacity * r.opacity;
            in = next;
        }
        out = in;
        return true;
    }
}
