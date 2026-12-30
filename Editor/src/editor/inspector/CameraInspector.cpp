#include "dxpch.h"
#include "editor/inspector/ComponentEditor.h"
#include "editor/inspector/FieldRows.h"
#include "editor/PropertyGrid.h"
#include "game/CameraDirector.h"
#include <cfloat>

#include "imgui.h"

namespace DXEngine
{
    namespace
    {
        // A scene camera: its lens, and whether the game looks through it. Making one primary makes the others not: a game has one view.
        class CameraEditor final : public ValueComponentEditor<CameraComponent>
        {
        public:
            const char* Name() const override { return "Camera"; }
        protected:
            // which camera the game looks through is decided where it is set, never by pasting values
            void KeepOnPaste(CameraComponent& pasted, const CameraComponent& current) const override { pasted.primary = current.primary; }
            void KeepOnReset(CameraComponent& fresh, const CameraComponent& current) const override { fresh.primary = current.primary; }
        public:
            ComponentCategory Category() const override { return ComponentCategory::Rendering; }
            bool Has(Entity e) const override { return e.Has<CameraComponent>(); }
            bool Removable(Entity) const override { return true; }
            void Remove(EditorContext&, Entity e) override { e.Remove<CameraComponent>(); }
            bool CanAdd(const EditorContext&, Entity e) const override { return !e.Has<CameraComponent>(); }
            bool AddMenu(EditorContext& ctx, Entity e) override
            {
                if (!ImGui::MenuItem(Name())) return false;
                CameraComponent camera;
                camera.primary = !AnotherPrimary(ctx, e);          // the first camera of a scene is the one the game uses
                e.Add<CameraComponent>(camera);
                return true;
            }

            void Draw(EditorContext& ctx, Entity e) override
            {
                CameraComponent& c = e.Get<CameraComponent>();
                if (!PropertyGrid::Begin("camera")) return;
                FieldRows rows = FieldRows::Of<CameraComponent>(ctx, e);
                rows.Row("projection");
                rows.RowIf(c.projection == CameraProjection::Orthographic, "orthoSize");
                rows.RowIf(c.projection == CameraProjection::Perspective, "fov");
                rows.Row("near", { .lowest = 0.01, .highest = (std::max)(c.farPlane - 0.01f, 0.01f) });
                rows.Row("far", { .lowest = c.nearPlane + 0.01f });
                if (rows.Row("primary") && c.primary) MakeOnlyPrimary(ctx, e);
                rows.Row("priority");
                rows.Row("blend");
                PropertyGrid::End();
                rows.Rest();
                if (ctx.scene)
                {
                    Entity live = CameraDirector::Pick(*ctx.scene);
                    if (live == e) PropertyGrid::Note("The game looks through this camera (the highest priority).");
                    else if (live.IsValid()) PropertyGrid::Note("The game looks through '%s', which has a higher priority.", live.Get<NameComponent>().name.c_str());
                }
            }

        private:
            static bool AnotherPrimary(const EditorContext& ctx, Entity e)
            {
                if (!ctx.scene) return false;
                for (const auto [id, camera] : ctx.scene->Registry().view<CameraComponent>().each())
                    if (camera.primary && id != e.Id()) return true;
                return false;
            }

            static void MakeOnlyPrimary(EditorContext& ctx, Entity e)
            {
                if (!ctx.scene) return;
                for (const auto [id, camera] : ctx.scene->Registry().view<CameraComponent>().each())
                    if (id != e.Id()) camera.primary = false;
            }
        };
    }

    std::unique_ptr<IComponentEditor> MakeCameraEditor() { return std::make_unique<CameraEditor>(); }
}
