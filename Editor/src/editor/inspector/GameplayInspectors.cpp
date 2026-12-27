#include "dxpch.h"
#include "editor/inspector/ComponentEditor.h"
#include "editor/PropertyGrid.h"
#include "editor/inspector/TriggerField.h"
#include "editor/SceneEditing.h"
#include "game/GameSystems.h"
#include "physics/TriggerComponent.h"
#include "scene/SceneFactory.h"
#include "scene/ViewRange.h"

#include "imgui.h"

namespace DXEngine
{
    namespace
    {
        // The built-in gameplay (game/GameSystems.h). They act only while the game runs (Play, Game.exe); here they are settings.
        class CharacterControllerEditor final : public ValueComponentEditor<CharacterControllerComponent>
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
                    static const char* const kFacings[] = { "With the camera", "Where it goes", "Where it goes, in a bend" };
                    int facing = static_cast<int>(c.facing);
                    if (PropertyGrid::Combo("Looks", facing, kFacings, IM_ARRAYSIZE(kFacings))) c.facing = static_cast<CharacterFacing>(facing);
                    if (c.facing != CharacterFacing::Camera)
                    {
                        PropertyGrid::Float("Turn speed", c.turnSpeed, 2.0f, 0.0f, 36000.0f, "%.0f deg/s", "Walking and standing (0: at once)");
                        PropertyGrid::Float("... running", c.runTurnSpeed, 2.0f, 0.0f, 36000.0f, "%.0f deg/s", "At running speed: less makes a wide bend, like a horse at a gallop");
                    }
                    PropertyGrid::Float("Acceleration", c.acceleration, 0.1f, 0.0f, 10000.0f, "%.1f m/s2", "How quickly it gets going (0: at once)");
                    PropertyGrid::Float("Braking", c.braking, 0.1f, 0.0f, 10000.0f, "%.1f m/s2", "How quickly it slows down (0: at once)");
                    PropertyGrid::Slider("Control in the air", c.airControl, 0.0f, 1.0f);
                    PropertyGrid::Float("Jump grace", c.jumpGrace, 0.005f, 0.0f, 1.0f, "%.2f s", "A jump still works so long after an edge, and when pressed so long before landing");
                    PropertyGrid::Float("Look sensitivity", c.lookSensitivity, 0.005f, 0.0f, 5.0f, "%.3f deg/px");
                    PropertyGrid::Slider("Look up / down", c.maxPitch, 0.0f, 89.0f, "%.0f deg");
                    PropertyGrid::Float("Height", c.height, 0.01f, 0.1f, 50.0f, "%.2f m", "Of the body that bumps into things, from the feet up");
                    PropertyGrid::Float("Radius", c.radius, 0.005f, 0.05f, 10.0f, "%.2f m", "Of the body that bumps into things");
                    PropertyGrid::Float("Step height", c.stepHeight, 0.01f, 0.0f, 10.0f, "%.2f m", "A step no higher is walked up");
                    PropertyGrid::Slider("Steepest slope", c.maxSlope, 0.0f, 89.0f, "%.0f deg");
                    PropertyGrid::Float("Strength", c.strength, 5.0f, 0.0f, 1000000.0f, "%.0f N", "How hard it pushes what has a Rigid Body: 500 moves a crate of about 100 kg");
                    PropertyGrid::End();
                }
                if (ctx.scene && !GameSystems::LookPivot(*ctx.scene, e).IsValid())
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
                    PropertyGrid::Note("Play: W A S D walk, Shift runs, Space jumps, the wheel zooms; click to look with the mouse, Esc lets it go.");
            }
        };

        // A spring arm: in the editor it only places its camera; while the game runs it also pulls in and trails (GameSystems)
        class SpringArmEditor final : public ValueComponentEditor<SpringArmComponent>
        {
        public:
            const char* Name() const override { return "Spring Arm"; }
        protected:
            void KeepOnPaste(SpringArmComponent& pasted, const SpringArmComponent&) const override { pasted.runtime = {}; }
            void Placed(EditorContext& ctx, Entity e) const { if (ctx.scene) GameSystems::PlaceArmCamera(*ctx.scene, e); }
        public:
            bool PasteValues(EditorContext& ctx, Entity e, const void* values) override
            {
                const bool ok = ValueComponentEditor::PasteValues(ctx, e, values);
                if (ok) Placed(ctx, e);                                // the camera goes where the new length and offset hold it
                return ok;
            }
            void Reset(EditorContext& ctx, Entity e) override { ValueComponentEditor::Reset(ctx, e); Placed(ctx, e); }
            ComponentCategory Category() const override { return ComponentCategory::Gameplay; }
            bool Has(Entity e) const override { return e.Has<SpringArmComponent>(); }
            bool Removable(Entity) const override { return true; }
            void Remove(EditorContext&, Entity e) override { e.Remove<SpringArmComponent>(); }
            bool CanAdd(const EditorContext&, Entity e) const override { return !e.Has<SpringArmComponent>(); }
            bool AddMenu(EditorContext& ctx, Entity e) override
            {
                if (!ImGui::MenuItem(Name())) return false;
                e.Add<SpringArmComponent>();
                if (ctx.scene) GameSystems::PlaceArmCamera(*ctx.scene, e);
                return true;
            }

            void Draw(EditorContext& ctx, Entity e) override
            {
                SpringArmComponent& a = e.Get<SpringArmComponent>();
                bool changed = false;
                if (PropertyGrid::Begin("springarm"))
                {
                    changed |= PropertyGrid::Float("Length", a.length, 0.05f, 0.0f, 1000.0f, "%.2f m", "How far behind the arm the camera is");
                    changed |= PropertyGrid::Vec3("Offset", a.offset, 0.02f, { 0.0f, 0.0f, 0.0f });
                    PropertyGrid::Float("Lag", a.lagSpeed, 0.1f, 0.0f, 1000.0f, "%.1f /s", "How fast the camera catches up (0: it does not trail)");
                    PropertyGrid::Float("Most lag", a.maxLag, 0.05f, 0.0f, 1000.0f, "%.2f m");
                    PropertyGrid::Checkbox("Collide", a.collide, "Pull in where something solid is between the arm and the camera");
                    PropertyGrid::Float("Margin", a.probeMargin, 0.01f, 0.0f, 10.0f, "%.2f m", "How far the camera keeps from what is solid");
                    PropertyGrid::Float("Nearest", a.nearest, 0.05f, 0.0f, 1000.0f, "%.2f m", "The mouse wheel changes the length of a character's arm between Nearest and Farthest (both 0: it does not)");
                    PropertyGrid::Float("Farthest", a.farthest, 0.05f, 0.0f, 1000.0f, "%.2f m");
                    PropertyGrid::Float("Follow after", a.followAfter, 0.05f, 0.0f, 3600.0f, "%.1f s", "The camera comes behind a character that goes on, when the mouse has been still for so long (0: never)");
                    PropertyGrid::End();
                }
                if (!ctx.scene) return;
                if (!GameSystems::ArmCamera(*ctx.scene, e).IsValid())
                {
                    PropertyGrid::Note("No camera child: the arm holds nothing.");
                    if (ImGui::SmallButton("Add a camera child"))
                    {
                        SceneFactory::CreateCamera(*ctx.scene, "Camera", e);
                        GameSystems::PlaceArmCamera(*ctx.scene, e);
                        ctx.MarkEdited();
                    }
                }
                else if (changed)
                    GameSystems::PlaceArmCamera(*ctx.scene, e);              // the camera follows the length and offset as they are edited
            }
        };

        class RotatorEditor final : public ValueComponentEditor<RotatorComponent>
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

        class ViewRangeEditor final : public ValueComponentEditor<ViewRangeComponent>
        {
        public:
            const char* Name() const override { return "View range"; }
            ComponentCategory Category() const override { return ComponentCategory::Rendering; }
            bool Removable(Entity) const override { return true; }
            void Remove(EditorContext&, Entity e) override { e.Remove<ViewRangeComponent>(); }
            bool CanAdd(const EditorContext&, Entity e) const override { return !e.Has<ViewRangeComponent>(); }
            bool AddMenu(EditorContext&, Entity e) override
            {
                if (!ImGui::MenuItem(Name())) return false;
                e.Add<ViewRangeComponent>();
                return true;
            }

            void Draw(EditorContext& ctx, Entity e) override
            {
                ViewRangeComponent& r = e.Get<ViewRangeComponent>();
                if (!PropertyGrid::Begin("viewrange")) return;
                PropertyGrid::Float("Distance", r.distance, 1.0f, 0.0f, 100000.0f, "%.0f m", "The game draws this object, and everything below it, only while the camera is this near. For a place that mountains or walls hide from further away.");
                PropertyGrid::Vec3("Centre", r.centre, 0.1f, { 0.0f, 0.0f, 0.0f });
                if (ctx.camera && ctx.camera->GetCamera())
                    PropertyGrid::Note(ViewRange::IsBeyond(e, ctx.camera->GetCamera()->GetPositionFloat3()) ? "From here the game would not draw it. The editor always does."
                                                                                                      : "From here the game would draw it.");
                PropertyGrid::End();
            }
        };

        class MoverEditor final : public ValueComponentEditor<MoverComponent>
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

            void Draw(EditorContext& ctx, Entity e) override
            {
                MoverComponent& m = e.Get<MoverComponent>();
                if (!PropertyGrid::Begin("mover")) return;
                PropertyGrid::Vec3("Offset", m.offset, 0.05f, { 0.0f, 2.0f, 0.0f });
                PropertyGrid::Float("Duration", m.duration, 0.05f, 0.0f, 3600.0f, "%.2f s", "Seconds for one way");
                if (ctx.scene) TriggerField::Draw(ctx, m.trigger, "A Trigger: it moves while somebody is in there. Nothing: it moves all the time.");
                if (!m.trigger) PropertyGrid::Checkbox("Back and forth", m.pingPong, "Off: it goes once and stays at the end");
                else
                {
                    PropertyGrid::Checkbox("Goes back", m.pingPong, "When nobody is in there any more. Off: it goes once and stays at the end.");
                    if (m.pingPong) PropertyGrid::Float("Stays", m.stay, 0.05f, 0.0f, 3600.0f, "%.2f s", "How long it waits at the end, once the last one has left");
                }
                PropertyGrid::Checkbox("Ease", m.smooth, "Slows down at the ends");
                PropertyGrid::End();

                if (!ctx.scene) return;
                if (!m.trigger)
                {
                    if (ImGui::SmallButton("Move when somebody comes near"))
                    {
                        m.trigger = ctx.scene->GetUuid(SceneEditing::CreateTriggerFor(*ctx.scene, e));
                        ctx.MarkEdited();
                    }
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Puts a Trigger round it, and waits for that");
                }
                else if (!TriggerField::Of(*ctx.scene, m.trigger).IsValid())
                    PropertyGrid::Note("There is no such Trigger any more: it stands still.");
            }
        };
    }

    std::vector<std::unique_ptr<IComponentEditor>> MakeGameplayEditors()
    {
        std::vector<std::unique_ptr<IComponentEditor>> editors;
        editors.push_back(std::make_unique<CharacterControllerEditor>());
        editors.push_back(std::make_unique<SpringArmEditor>());
        editors.push_back(std::make_unique<RotatorEditor>());
        editors.push_back(std::make_unique<MoverEditor>());
        editors.push_back(std::make_unique<ViewRangeEditor>());
        return editors;
    }
}
