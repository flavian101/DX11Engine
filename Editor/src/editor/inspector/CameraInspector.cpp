#include "dxpch.h"
#include "editor/inspector/ComponentEditor.h"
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
                static const char* const kProjections[] = { "Perspective", "Orthographic" };
                int projection = static_cast<int>(c.projection);
                if (PropertyGrid::Combo("Projection", projection, kProjections, 2)) c.projection = static_cast<CameraProjection>(projection);
                if (c.projection == CameraProjection::Orthographic)
                    PropertyGrid::Float("Size", c.orthoSize, 0.1f, 0.01f, 1.0e6f, "%.1f m", "The height of the picture");
                else
                    PropertyGrid::Slider("Field of view", c.fieldOfView, 10.0f, 150.0f, "%.0f deg");
                PropertyGrid::Float("Near", c.nearPlane, 0.01f, 0.01f, (std::max)(c.farPlane - 0.01f, 0.01f), "%.2f m");
                PropertyGrid::Float("Far", c.farPlane, 1.0f, c.nearPlane + 0.01f, 1.0e6f, "%.0f m");
                if (PropertyGrid::Checkbox("Primary", c.primary, "The camera the game starts with (worth 1000 of priority). One per scene.") && c.primary)
                    MakeOnlyPrimary(ctx, e);
                PropertyGrid::Label("Priority", "Of the scene's cameras the game looks through the highest (primary adds 1000)");
                ImGui::SetNextItemWidth(-FLT_MIN);
                ImGui::DragInt("##priority", &c.priority, 0.2f, -100000, 100000);
                PropertyGrid::Float("Blend in", c.blendSeconds, 0.01f, 0.0f, 60.0f, "%.2f s", "When this camera takes over, the view moves here in this time (0: a cut)");
                PropertyGrid::End();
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
