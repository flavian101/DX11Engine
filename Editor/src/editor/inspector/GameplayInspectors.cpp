#include "dxpch.h"
#include "editor/inspector/ComponentEditor.h"
#include "editor/PropertyGrid.h"
#include "editor/inspector/InputFields.h"
#include "editor/inspector/TriggerField.h"
#include "editor/EditorIcons.h"
#include "editor/SceneEditing.h"
#include "game/GameSystems.h"
#include "input/InputActions.h"
#include "physics/TriggerComponent.h"
#include "scene/SceneFactory.h"
#include "scene/ViewRange.h"

#include "imgui.h"
#include <algorithm>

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
                const InputActionsComponent* own = ctx.scene ? InputActions::Of(*ctx.scene, e) : nullptr;
                const auto keys = [&](const char* action) { return InputActions::KeysText(*InputActions::Find(own, action)); };
                if (PropertyGrid::Begin("character"))
                {
                    static const char* const kDrivers[] = { "The player", "Nobody" };
                    int driver = static_cast<int>(c.driver);
                    if (PropertyGrid::Combo("Driven by", driver, kDrivers, IM_ARRAYSIZE(kDrivers))) c.driver = static_cast<CharacterDriver>(driver);
                    PropertyGrid::Float("Walk speed", c.walkSpeed, 0.05f, 0.0f, 100.0f, "%.1f m/s");
                    PropertyGrid::Float("Run speed", c.runSpeed, 0.05f, 0.0f, 200.0f, "%.1f m/s", ("Held: " + keys(InputActions::kRun)).c_str());
                    PropertyGrid::Float("Jump speed", c.jumpSpeed, 0.05f, 0.0f, 100.0f, "%.1f m/s", (keys(InputActions::kJump) + ": the speed it leaves the ground with").c_str());
                    PropertyGrid::Float("Gravity", c.gravity, 0.1f, 0.0f, 200.0f, "%.1f m/s2");
                    if (c.gravity > 0.0f) PropertyGrid::Text("Jumps", "%.1f m high", c.jumpSpeed * c.jumpSpeed / (2.0f * c.gravity));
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
                if (!ctx.scene) return;
                if (ImGui::Button("Fit the body to the model") && GameSystems::FitCharacter(*ctx.scene, e)) ctx.MarkEdited();
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Height and Radius from the model below it. View > Collision shows the body.\nIt is part of the controller: a Collider on the character would be one too many.");
                if (c.driver == CharacterDriver::Nobody)
                {
                    PropertyGrid::Note("No keys move it. It stands, falls, and goes where an animation with Root Motion takes it.");
                    return;
                }
                if (!GameSystems::LookPivot(*ctx.scene, e).IsValid())
                {
                    PropertyGrid::Note("No camera child: the player cannot look through it.");
                    if (ImGui::SmallButton("Add eyes (a camera child)"))
                    {
                        Entity eyes = SceneFactory::CreateCamera(*ctx.scene, "Eyes", e);
                        eyes.Get<TransformComponent>().position = { 0.0f, 1.7f, 0.0f };
                        ctx.MarkEdited();
                    }
                }
                PropertyGrid::Note("Play: %s, %s, %s, %s walk, %s runs, %s jumps, the wheel zooms; click to look with the mouse, Esc lets it go.", keys(InputActions::kForward).c_str(), keys(InputActions::kLeft).c_str(),
                                   keys(InputActions::kBack).c_str(), keys(InputActions::kRight).c_str(), keys(InputActions::kRun).c_str(), keys(InputActions::kJump).c_str());
                if (!own)
                {
                    if (ImGui::SmallButton("Other keys, and more of them")) { e.Add<InputActionsComponent>(); ctx.MarkEdited(); }
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Input Actions: change these keys, and give it others for an attack, a wave ...");
                }
            }
        };

        // What the player can do, by name, and the keys that do it (input/InputActions.h)
        class InputActionsEditor final : public ValueComponentEditor<InputActionsComponent>
        {
        public:
            const char* Name() const override { return "Input Actions"; }
            ComponentCategory Category() const override { return ComponentCategory::Gameplay; }
            bool Has(Entity e) const override { return e.Has<InputActionsComponent>(); }
            bool Removable(Entity) const override { return true; }
            void Remove(EditorContext&, Entity e) override { e.Remove<InputActionsComponent>(); }
            bool CanAdd(const EditorContext&, Entity e) const override { return !e.Has<InputActionsComponent>(); }
            bool AddMenu(EditorContext&, Entity e) override
            {
                if (!ImGui::MenuItem(Name())) return false;
                e.Add<InputActionsComponent>();
                return true;
            }

            void Draw(EditorContext& ctx, Entity e) override
            {
                InputActionsComponent& own = e.Get<InputActionsComponent>();
                std::string removed, renamed, to;
                const auto shared = [&](const InputAction& a)
                {
                    const std::string other = InputActions::AlsoDoes(&own, a);
                    if (!other.empty()) PropertyGrid::Note("The same key as '%s': both happen.", other.c_str());
                };
                const auto keysOf = [&](const InputAction& a, const char* button, const char* tooltip)
                {
                    const float room = ImGui::GetFrameHeight() + ImGui::GetStyle().ItemInnerSpacing.x;
                    ImGui::SetNextItemWidth(button ? -room : -FLT_MIN);
                    std::vector<int> keys = a.keys;
                    const std::string name = a.name;
                    const bool changed = InputFields::SeveralKeys("##keys", keys);
                    if (button)
                    {
                        ImGui::SameLine(0.0f, ImGui::GetStyle().ItemInnerSpacing.x);
                        if (EditorIcons::Button(button, Icon::Close, false, tooltip, ImGui::GetFrameHeight())) removed = name;
                    }
                    if (changed) { InputActions::Edit(own, name).keys = std::move(keys); ctx.MarkEdited(); }
                };

                ImGui::TextUnformatted("Its own");
                ImGui::Separator();
                bool any = false;
                for (size_t i = 0; i < own.actions.size(); ++i)
                {
                    if (InputActions::IsStandard(own.actions[i].name)) continue;
                    any = true;
                    ImGui::PushID(static_cast<int>(i));
                    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.42f);
                    // the name counts when the typing is over (half a name would be one of its own)
                    const ImGuiID field = ImGui::GetID("##name");
                    char name[64];
                    std::snprintf(name, sizeof name, "%s", m_TypingIn == field ? m_Typing.c_str() : own.actions[i].name.c_str());
                    if (ImGui::InputText("##name", name, sizeof name)) { m_Typing = name; m_TypingIn = field; }
                    if (ImGui::IsItemDeactivated() && m_TypingIn == field) { m_TypingIn = 0; renamed = own.actions[i].name; to = m_Typing; }
                    ImGui::SameLine();
                    keysOf(own.actions[i], "##remove", "Take this action out");
                    shared(own.actions[i]);
                    ImGui::PopID();
                }
                if (!any) PropertyGrid::Note("None yet: an attack, a wave of the hand ...");
                if (ImGui::Button("Add an action"))
                {
                    std::string name = "Action";
                    for (int n = 2; InputActions::Find(&own, name); ++n) name = "Action " + std::to_string(n);
                    const int key = InputActions::SuggestKey(&own, name);
                    InputActions::Edit(own, name).keys = key ? std::vector<int>{ key } : std::vector<int>{};
                    ctx.MarkEdited();
                }
                PropertyGrid::Note("The Animation window plays an animation on one: \"Play one on a key\".");
                ImGui::Spacing();

                ImGui::TextUnformatted("Every character has");
                ImGui::Separator();
                if (PropertyGrid::Begin("standard"))
                {
                    for (const InputAction& usual : InputActions::Standard())
                    {
                        const InputAction now = *InputActions::Find(&own, usual.name);
                        const bool other = std::ranges::any_of(own.actions, [&](const InputAction& a) { return a.name == usual.name; });
                        ImGui::PushID(usual.name.c_str());
                        PropertyGrid::Label(usual.name.c_str());
                        keysOf(now, other ? "##usual" : nullptr, "Back to the usual key");
                        ImGui::PopID();
                    }
                    PropertyGrid::End();
                }

                if (!renamed.empty()) { if (InputActions::Rename(*ctx.scene, e, renamed, to) != renamed) ctx.MarkEdited(); }
                else if (!removed.empty()) { std::erase_if(own.actions, [&](const InputAction& a) { return a.name == removed; }); ctx.MarkEdited(); }
            }

        private:
            std::string m_Typing;                                    // a name while it is being typed
            ImGuiID     m_TypingIn = 0;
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
        editors.push_back(std::make_unique<InputActionsEditor>());
        editors.push_back(std::make_unique<SpringArmEditor>());
        editors.push_back(std::make_unique<RotatorEditor>());
        editors.push_back(std::make_unique<MoverEditor>());
        editors.push_back(std::make_unique<ViewRangeEditor>());
        return editors;
    }
}
