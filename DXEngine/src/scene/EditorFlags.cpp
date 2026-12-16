#include "dxpch.h"
#include "EditorFlags.h"

namespace DXEngine
{
    namespace EditorFlags
    {
        namespace
        {
            void Set(Entity e, bool EditorFlagsComponent::*flag, bool on)
            {
                if (!e.IsValid()) return;
                if (EditorFlagsComponent* f = e.TryGet<EditorFlagsComponent>())
                {
                    f->*flag = on;
                    if (!f->locked && !f->hiddenInEditor) e.Remove<EditorFlagsComponent>();
                }
                else if (on)
                {
                    EditorFlagsComponent added;
                    added.*flag = true;
                    e.Add<EditorFlagsComponent>(added);
                }
            }

            bool Inherited(Scene& scene, Entity e, bool EditorFlagsComponent::*flag)
            {
                if (scene.Registry().view<EditorFlagsComponent>().empty()) return false;     // nobody has any: the usual case
                for (Entity at = e; at.IsValid(); at = scene.GetParent(at))
                    if (const EditorFlagsComponent* f = at.TryGet<EditorFlagsComponent>(); f && f->*flag)
                        return true;
                return false;
            }
        }

        bool HiddenHere(Entity e) { const EditorFlagsComponent* f = e.TryGet<EditorFlagsComponent>(); return f && f->hiddenInEditor; }
        bool LockedHere(Entity e) { const EditorFlagsComponent* f = e.TryGet<EditorFlagsComponent>(); return f && f->locked; }
        void SetHidden(Entity e, bool hidden) { Set(e, &EditorFlagsComponent::hiddenInEditor, hidden); }
        void SetLocked(Entity e, bool locked) { Set(e, &EditorFlagsComponent::locked, locked); }

        bool IsHidden(Scene& scene, Entity e) { return Inherited(scene, e, &EditorFlagsComponent::hiddenInEditor); }
        bool IsLocked(Scene& scene, Entity e) { return Inherited(scene, e, &EditorFlagsComponent::locked); }

        std::vector<uint32_t> HiddenEntities(Scene& scene)
        {
            std::vector<uint32_t> out;
            std::vector<Entity> stack;
            for (auto [id, flags] : scene.Registry().view<EditorFlagsComponent>().each())
                if (flags.hiddenInEditor) stack.push_back(scene.Wrap(id));
            while (!stack.empty())                       // (a hidden entity under a hidden one is listed twice: harmless, it is a set)
            {
                const Entity e = stack.back();
                stack.pop_back();
                out.push_back(static_cast<uint32_t>(e.Id()));
                for (Entity c = scene.FirstChild(e); c.IsValid(); c = scene.NextSibling(c)) stack.push_back(c);
            }
            return out;
        }
    }
}
