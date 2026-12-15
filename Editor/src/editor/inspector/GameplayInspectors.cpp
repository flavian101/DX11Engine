#include "dxpch.h"
#include "editor/inspector/ComponentEditor.h"
#include "editor/PropertyGrid.h"
#include "game/GameSystems.h"
#include "scene/SceneFactory.h"

#include "imgui.h"

namespace DXEngine
{
    namespace
    {
        // The built-in gameplay (game/GameSystems.h). They act only while the game runs (Play, Game.exe); here they are settings.
        class CharacterControllerEditor final : public IComponentEditor
        {
        public:
            const char* Name() const override { return "Character Controller"; }
            ComponentCategory Category() const override { return ComponentCategory::Gameplay; }
            bool Has(Entity e) const override { return e.Has<CharacterControllerComponent>(); }
            bool Removable(Entity) const override { return true; }
            void Remove(EditorContext&, Entity e) override { e.Remove<CharacterControllerComponent>(); }
            bool CanAdd(const EditorContext&, Entity e) const override { return !e.Has<CharacterControllerComponent>(); }
            bool AddMenu(EditorContext&, Entity e) override
            {
                if (!ImGui::MenuItem(Name())) return false;
                e.Add<CharacterControllerComponent>();
                return true;
            }

            void Draw(EditorContext& ctx, Entity e) override
            {
                CharacterControllerComponent& c = e.Get<CharacterControllerComponent>();
                if (PropertyGrid::Begin("character"))
                {
                    PropertyGrid::Float("Walk speed", c.walkSpeed, 0.05f, 0.0f, 100.0f, "%.1f m/s");
                    PropertyGrid::Float("Run speed", c.runSpeed, 0.05f, 0.0f, 200.0f, "%.1f m/s", "With Shift held");
                    PropertyGrid::Float("Jump speed", c.jumpSpeed, 0.05f, 0.0f, 100.0f, "%.1f m/s", "Space: the speed it leaves the ground with");
                    PropertyGrid::Float("Gravity", c.gravity, 0.1f, 0.0f, 200.0f, "%.1f m/s2");
                    PropertyGrid::Float("Look sensitivity", c.lookSensitivity, 0.005f, 0.0f, 5.0f, "%.3f deg/px");
                    PropertyGrid::Slider("Look up / down", c.maxPitch, 0.0f, 89.0f, "%.0f deg");
                    PropertyGrid::End();
                }
                if (ctx.scene && !GameSystems::CharacterCamera(*ctx.scene, e).IsValid())
                {
                    PropertyGrid::Note("No camera child: the player cannot look through it.");
                    if (ImGui::SmallButton("Add eyes (a camera child)"))
                    {
                        Entity eyes = SceneFactory::CreateCamera(*ctx.scene, "Eyes", e);
                        eyes.Get<TransformComponent>().position = { 0.0f, 1.7f, 0.0f };
                        ctx.MarkEdited();
                    }
                }
                else
                    PropertyGrid::Note("Play: W A S D walk, Shift runs, Space jumps; click to look with the mouse, Esc lets it go.");
            }
        };

        class RotatorEditor final : public IComponentEditor
        {
        public:
            const char* Name() const override { return "Rotator"; }
            ComponentCategory Category() const override { return ComponentCategory::Gameplay; }
            bool Has(Entity e) const override { return e.Has<RotatorComponent>(); }
            bool Removable(Entity) const override { return true; }
            void Remove(EditorContext&, Entity e) override { e.Remove<RotatorComponent>(); }
            bool CanAdd(const EditorContext&, Entity e) const override { return !e.Has<RotatorComponent>(); }
            bool AddMenu(EditorContext&, Entity e) override
            {
                if (!ImGui::MenuItem(Name())) return false;
                e.Add<RotatorComponent>();
                return true;
            }

            void Draw(EditorContext&, Entity e) override
            {
                RotatorComponent& r = e.Get<RotatorComponent>();
                if (!PropertyGrid::Begin("rotator")) return;
                PropertyGrid::Vec3("Axis", r.axis, 0.01f, { 0.0f, 1.0f, 0.0f });
                PropertyGrid::Float("Speed", r.degreesPerSecond, 0.5f, -36000.0f, 36000.0f, "%.1f deg/s");
                PropertyGrid::Checkbox("Own axis", r.localAxis, "On: the axis turns with the object. Off: a world axis.");
                PropertyGrid::End();
            }
        };

        class MoverEditor final : public IComponentEditor
        {
        public:
            const char* Name() const override { return "Mover"; }
            ComponentCategory Category() const override { return ComponentCategory::Gameplay; }
            bool Has(Entity e) const override { return e.Has<MoverComponent>(); }
            bool Removable(Entity) const override { return true; }
            void Remove(EditorContext&, Entity e) override { e.Remove<MoverComponent>(); }
            bool CanAdd(const EditorContext&, Entity e) const override { return !e.Has<MoverComponent>(); }
            bool AddMenu(EditorContext&, Entity e) override
            {
                if (!ImGui::MenuItem(Name())) return false;
                e.Add<MoverComponent>();
                return true;
            }

            void Draw(EditorContext&, Entity e) override
            {
                MoverComponent& m = e.Get<MoverComponent>();
                if (!PropertyGrid::Begin("mover")) return;
                PropertyGrid::Vec3("Offset", m.offset, 0.05f, { 0.0f, 2.0f, 0.0f });
                PropertyGrid::Float("Duration", m.duration, 0.05f, 0.0f, 3600.0f, "%.2f s", "Seconds for one way");
                PropertyGrid::Checkbox("Back and forth", m.pingPong, "Off: it goes once and stays at the end");
                PropertyGrid::Checkbox("Ease", m.smooth, "Slows down at the ends");
                PropertyGrid::End();
            }
        };
    }

    std::vector<std::unique_ptr<IComponentEditor>> MakeGameplayEditors()
    {
        std::vector<std::unique_ptr<IComponentEditor>> editors;
        editors.push_back(std::make_unique<CharacterControllerEditor>());
        editors.push_back(std::make_unique<RotatorEditor>());
        editors.push_back(std::make_unique<MoverEditor>());
        return editors;
    }
}
