#include "dxpch.h"
#include "editor/inspector/ComponentEditor.h"
#include "editor/PropertyGrid.h"

#include "imgui.h"

namespace DXEngine
{
    namespace
    {
        // A scene camera: its lens, and whether the game looks through it. Making one primary makes the others not: a game has one view.
        class CameraEditor final : public IComponentEditor
        {
        public:
            const char* Name() const override { return "Camera"; }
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
                PropertyGrid::Slider("Field of view", c.fieldOfView, 10.0f, 150.0f, "%.0f deg");
                PropertyGrid::Float("Near", c.nearPlane, 0.01f, 0.01f, (std::max)(c.farPlane - 0.01f, 0.01f), "%.2f m");
                PropertyGrid::Float("Far", c.farPlane, 1.0f, c.nearPlane + 0.01f, 1.0e6f, "%.0f m");
                if (PropertyGrid::Checkbox("Primary", c.primary, "The camera the game looks through (Play, Game.exe). One per scene.") && c.primary)
                    MakeOnlyPrimary(ctx, e);
                PropertyGrid::End();
                if (!c.primary) PropertyGrid::Note("Not primary: the game looks through another camera, or flies when there is none.");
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
