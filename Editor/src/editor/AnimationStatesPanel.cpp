#include "dxpch.h"
#include "AnimationStatesPanel.h"
#include "EditorContext.h"
#include "EditorIcons.h"
#include "EditorTheme.h"
#include "PropertyGrid.h"
#include "inspector/InputFields.h"
#include "inspector/TriggerField.h"
#include "game/AnimationSources.h"
#include "input/InputActions.h"
#include "scene/AnimationSystem.h"
#include "scene/Components.h"
#include "scene/LinkedCopies.h"
#include "scene/animation/AnimationEvents.h"
#include "scene/animation/AnimationSetup.h"
#include "scene/animation/AnimationStatePlayer.h"
#include "scene/animation/RootMotion.h"
#include "imgui_internal.h"
#include <algorithm>
#include <cmath>

namespace DXEngine
{
    namespace
    {
        constexpr const char* kAny = "Any state";

        const char* SourceName(AnimationSource source)
        {
            switch (source)
            {
            case AnimationSource::Game:          return "By hand, or a game's code";
            case AnimationSource::Speed:         return "Speed over the ground";
            case AnimationSource::ForwardSpeed:  return "Speed forward";
            case AnimationSource::SidewaysSpeed: return "Speed to the right";
            case AnimationSource::UpSpeed:       return "Speed upwards";
            case AnimationSource::SecondsInAir:  return "Seconds in the air";
            case AnimationSource::OnGround:      return "It is on the ground";
            case AnimationSource::InTrigger:     return "Somebody in a Trigger";
            case AnimationSource::Jumped:        return "It jumps";
            case AnimationSource::Key:           return "A key";
            }
            return "";
        }
        constexpr AnimationSource kSources[] = { AnimationSource::Game, AnimationSource::Speed, AnimationSource::ForwardSpeed, AnimationSource::SidewaysSpeed, AnimationSource::UpSpeed,
                                                 AnimationSource::SecondsInAir, AnimationSource::OnGround, AnimationSource::InTrigger, AnimationSource::Jumped, AnimationSource::Key };

        const char* TestName(AnimationTest test)
        {
            switch (test)
            {
            case AnimationTest::Above: return "above";
            case AnimationTest::Below: return "below";
            case AnimationTest::Is:    return "yes";
            case AnimationTest::IsNot: return "no";
            case AnimationTest::Fired: return "fired";
            }
            return "";
        }
        constexpr AnimationTest kTests[] = { AnimationTest::Above, AnimationTest::Below, AnimationTest::Is, AnimationTest::IsNot, AnimationTest::Fired };

        bool HasClip(const AnimatorComponent& a, const std::string& name) { return AnimationSystem::FindClip(a, name) >= 0; }

        // A small square button at the right end of the line; the control before it leaves room (RoomForOne)
        float RoomForOne() { return -(ImGui::GetFrameHeight() + ImGui::GetStyle().ItemInnerSpacing.x); }
        bool RemoveButton(const char* id, const char* tooltip)
        {
            ImGui::SameLine(0.0f, ImGui::GetStyle().ItemInnerSpacing.x);
            return EditorIcons::Button(id, Icon::Close, false, tooltip, ImGui::GetFrameHeight());
        }

        // Which clip: the model's, or the name of one it does not have
        bool ClipCombo(const char* id, const AnimatorComponent& a, std::string& clip)
        {
            bool changed = false;
            const bool there = HasClip(a, clip);
            const std::string text = clip.empty() ? "Choose an animation" : there ? AnimationSetup::Readable(clip) : AnimationSetup::Readable(clip) + " (missing)";
            if (!there) ImGui::PushStyleColor(ImGuiCol_Text, EditorTheme::Colors().warning);
            const bool open = ImGui::BeginCombo(id, text.c_str(), ImGuiComboFlags_HeightLarge);
            if (!there) ImGui::PopStyleColor();
            if (!clip.empty() && ImGui::IsItemHovered()) ImGui::SetTooltip("%s", clip.c_str());
            if (!open) return false;
            for (size_t i = 0; i < a.clips.size(); ++i)
            {
                if (!a.clips[i]) continue;
                const std::string& name = a.clips[i]->GetName();
                ImGui::PushID(static_cast<int>(i));
                if (ImGui::Selectable(AnimationSetup::Readable(name).c_str(), name == clip)) { clip = name; changed = true; }
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s, %.2f s", name.c_str(), a.clips[i]->GetDurationSeconds());
                ImGui::PopID();
            }
            ImGui::EndCombo();
            return changed;
        }

        bool ValueCombo(const char* id, const AnimationStatesComponent& s, std::string& value, bool onlyNumbers, const char* none)
        {
            bool changed = false;
            const AnimationValue* now = AnimationStates::FindValue(s, value);
            const bool good = now && (!onlyNumbers || now->kind == AnimationValueKind::Number);
            const std::string text = value.empty() ? none : good ? value : value + " (missing)";
            if (!ImGui::BeginCombo(id, text.c_str())) return false;
            for (const AnimationValue& v : s.values)
                if ((!onlyNumbers || v.kind == AnimationValueKind::Number) && ImGui::Selectable(v.name.c_str(), v.name == value)) { value = v.name; changed = true; }
            if (s.values.empty()) ImGui::TextDisabled("There are no values yet");
            ImGui::EndCombo();
            return changed;
        }
    }

    // ------------------------------------------------------------------ whose
    Entity AnimationStatesPanel::AnimatedOf(Scene& scene, Entity selected)
    {
        if (!selected.IsValid() || !scene.Registry().valid(selected.Id())) return Entity();
        if (const entt::entity above = AnimationSystem::FindAnimatorEntity(scene, selected.Id()); above != entt::null) return scene.Wrap(above);
        std::vector<Entity> open{ selected };                    // the nearest below it
        for (size_t i = 0; i < open.size(); ++i)
        {
            if (open[i].Has<AnimatorComponent>()) return open[i];
            for (Entity c = scene.FirstChild(open[i]); c.IsValid(); c = scene.NextSibling(c)) open.push_back(c);
        }
        return Entity();
    }

    bool AnimationStatesPanel::SetUp(Scene& scene, Entity animated)
    {
        const AnimatorComponent* a = animated.TryGet<AnimatorComponent>();
        if (!a || a->clips.empty()) return false;
        float walk = 4.0f, run = 8.0f;
        if (const CharacterControllerComponent* c = AnimationSources::BodyOf(scene, animated).TryGet<CharacterControllerComponent>()) { walk = c->walkSpeed; run = c->runSpeed; }
        AnimationStatesComponent made = AnimationSetup::ForCharacter(a->clips, AnimationSetup::FindCharacter(a->clips), a->skeleton.get(),
                                                                     DirectX::XMLoadFloat4x4(&animated.Get<TransformComponent>().world), walk, run);
        if (made.states.empty()) return false;
        animated.Get<AnimatorComponent>().playing = true;        // (off when its one clip had played once: that was not somebody pausing it)
        if (AnimationStatesComponent* had = animated.TryGet<AnimationStatesComponent>()) *had = std::move(made);
        else animated.Add<AnimationStatesComponent>(std::move(made));
        return true;
    }

    std::string AnimationStatesPanel::AddOnKey(Scene& scene, Entity animated, const std::string& clip, AnimationSetup::OnKey how)
    {
        const AnimatorComponent* a = animated.TryGet<AnimatorComponent>();
        if (!a || !HasClip(*a, clip)) return {};
        if (const AnimationStatesComponent* had = animated.TryGet<AnimationStatesComponent>(); (!had || had->states.empty()) && !SetUp(scene, animated)) return {};
        const std::string action = AnimationSetup::Readable(clip);
        InputFields::Need(scene, animated, action);
        return AnimationSetup::AddOnKey(animated.Get<AnimationStatesComponent>(), clip, action, how);
    }

    std::vector<AnimationStates::Problem> AnimationStatesPanel::Problems(const Shown& s)
    {
        std::vector<AnimationStates::Problem> all = AnimationStates::Problems(s.states, s.animator.clips);
        const InputActionsComponent* own = InputActions::Of(*s.ctx.scene, s.entity);
        for (const AnimationValue& v : s.states.values)
        {
            if (v.source != AnimationSource::Key || v.action.empty()) continue;
            const InputAction* action = InputActions::Find(own, v.action);
            if (!action) all.push_back({ "'" + v.name + "' waits for the input action '" + v.action + "', which does not exist.", {}, -1 });
            else if (action->keys.empty()) all.push_back({ "No key does '" + v.action + "' yet.", {}, -1 });
        }
        return all;
    }

    void AnimationStatesPanel::Changed(Shown& s)
    {
        s.ctx.MarkEdited();
        PassOn(s.ctx, s.entity);
    }

    // The editor passes an edit on to the linked copies from the FIRST selected of them; this window may be about its model, or about another copy.
    void AnimationStatesPanel::PassOn(EditorContext& ctx, Entity entity) { LinkedCopies::SyncFrom(*ctx.scene, { entity }); }

    // A state has another name: also in what is chosen, and in a menu that opened while the name was still being typed.
    void AnimationStatesPanel::Rename(AnimationStatesComponent& states, AnimationStatesRuntime& now, const std::string& state, const std::string& name)
    {
        const std::string from = state, to = AnimationStates::RenameState(states, from, name, &now);      // ('state' may be the name that changes)
        for (std::string* held : { &m_State, &m_From, &m_To, &m_MenuState, &m_MenuFrom, &m_MenuTo, &m_JoinFrom })
            if (*held == from) *held = to;
    }

    // A name was typed and its field is gone (another state was clicked, another character): it is taken for the one it was typed for.
    void AnimationStatesPanel::TakeTyped(EditorContext& ctx, Entity entity)
    {
        if (!m_TypingIn) return;
        m_TypingIn = 0;
        AnimationStatesComponent* states = entity.IsValid() ? entity.TryGet<AnimationStatesComponent>() : nullptr;
        if (!states || m_Typing.empty() || m_Typing == m_TypingFor) return;
        if (m_TypingState ? !AnimationStates::FindState(*states, m_TypingFor) : !AnimationStates::FindValue(*states, m_TypingFor)) return;
        AnimationStatesRuntime& now = entity.Runtime<AnimationStatesComponent>();
        if (m_TypingState) Rename(*states, now, m_TypingFor, m_Typing);
        else               AnimationStates::RenameValue(*states, m_TypingFor, m_Typing, &now);
        ctx.MarkEdited();
        PassOn(ctx, entity);
    }

    // ------------------------------------------------------------------ the window
    void AnimationStatesPanel::OnImGui(EditorContext& ctx, bool* open)
    {
        if (open && !*open) return;
        const bool editedBefore = ImGui::GetCurrentContext()->ActiveIdHasBeenEditedThisFrame;       // (by another window)
        if (!ImGui::Begin(kWindowTitle, open)) { ImGui::End(); return; }
        const Entity animated = ctx.scene ? AnimatedOf(*ctx.scene, ctx.selection.Get()) : Entity();
        if (!animated.IsValid())
        {
            if (ctx.scene) TakeTyped(ctx, ctx.scene->FindByUuid(m_Entity));
            m_Entity = Uuid();
            PropertyGrid::Note("Select an animated model (one with an Animator) to decide here when it stands, walks, runs or jumps.");
            ImGui::End();
            return;
        }
        Entity entity = animated;
        AnimatorComponent& animator = entity.Get<AnimatorComponent>();
        if (const Uuid id = ctx.scene->GetUuid(entity); id != m_Entity)
        {
            if (m_Entity) TakeTyped(ctx, ctx.scene->FindByUuid(m_Entity));
            m_TypingIn = 0;
            m_Entity = id;
            m_State.clear(); m_OpenValue.clear();
            m_Arrow = false;
            m_Feet.clear();
            m_Canvas.StartOver();
        }
        if (!entity.Has<AnimationStatesComponent>() || entity.Get<AnimationStatesComponent>().states.empty())
        {
            const NameComponent* name = entity.TryGet<NameComponent>();
            ImGui::TextWrapped("'%s' plays the one animation that is set in its Animator.", name ? name->name.c_str() : "");
            ImGui::Spacing();
            if (animator.clips.empty()) PropertyGrid::Note("This model has no animations.");
            else
            {
                if (ImGui::Button("Set up from its animations") && SetUp(*ctx.scene, entity)) { ctx.MarkEdited(); PassOn(ctx, entity); m_Canvas.StartOver(); }
                PropertyGrid::Note("Finds the ones for standing, walking, running, jumping, falling and landing by their names, and how fast each walks by its feet.");
                if (ImGui::Button("Start with an empty graph"))
                {
                    if (!entity.Has<AnimationStatesComponent>()) entity.Add<AnimationStatesComponent>();
                    AnimationState& first = AnimationStates::AddState(entity.Get<AnimationStatesComponent>(), "Start");
                    const int clip = std::clamp(animator.clip, 0, static_cast<int>(animator.clips.size()) - 1);
                    if (animator.clips[clip]) { first.name = AnimationSetup::Readable(animator.clips[clip]->GetName()); first.clips.push_back({ animator.clips[clip]->GetName() }); }
                    entity.Get<AnimationStatesComponent>().start = first.name;
                    animator.playing = true;
                    ctx.MarkEdited();
                    PassOn(ctx, entity);
                    m_Canvas.StartOver();
                }
            }
            ImGui::End();
            return;
        }

        Shown s{ ctx, entity, animator, entity.Get<AnimationStatesComponent>(), entity.Runtime<AnimationStatesComponent>() };
        AnimationStates::SyncValues(s.states, s.now.values);
        // (undo, or somebody else, may have taken what was chosen away)
        if (!m_State.empty() && !AnimationStates::FindState(s.states, m_State)) m_State.clear();
        if (m_Arrow && std::none_of(s.states.transitions.begin(), s.states.transitions.end(), [&](const AnimationTransition& t) { return t.from == m_From && t.to == m_To; })) m_Arrow = false;

        const float scale = EditorTheme::Scale(), gap = 6.0f * scale;
        const ImVec2 room = ImGui::GetContentRegionAvail();
        const float most = ImMax(room.x / scale * 0.4f, 160.0f);
        const float left = ImClamp(m_LeftWidth, 150.0f, most) * scale, right = ImClamp(m_RightWidth, 200.0f, most) * scale;
        const auto splitter = [&](const char* id, float& width, float sign)
        {
            ImGui::SameLine(0.0f, 0.0f);
            ImGui::InvisibleButton(id, ImVec2(gap, room.y));
            if (ImGui::IsItemHovered() || ImGui::IsItemActive()) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
            if (ImGui::IsItemActive()) width = ImClamp(width + sign * ImGui::GetIO().MouseDelta.x / scale, 150.0f, most);
            ImGui::SameLine(0.0f, 0.0f);
        };
        ImGui::BeginChild("Values", ImVec2(left, room.y));
        Values(s);
        ImGui::EndChild();
        splitter("##left", m_LeftWidth, 1.0f);
        Graph(s, ImVec2(ImMax(room.x - left - right - gap * 2.0f, 80.0f), room.y));
        splitter("##right", m_RightWidth, -1.0f);
        ImGui::BeginChild("Details", ImVec2(0.0f, room.y));
        Details(s);
        ImGui::EndChild();
        Menus(s);
        if (m_TypingFrame != ImGui::GetFrameCount()) TakeTyped(ctx, entity);
        // a field in here was changed (the editor sees that for its undo step, but passes on only what is selected)
        if (!editedBefore && ImGui::GetCurrentContext()->ActiveIdHasBeenEditedThisFrame) PassOn(ctx, entity);
        ImGui::End();
    }

    bool AnimationStatesPanel::NameField(const std::string& name, bool ofState, std::string& typed)
    {
        // The name is taken when the typing is over: half a name would be a name of its own, and everything would follow it.
        // (Each has a field of its own: what is typed for one state must not end up at the next one that is chosen.)
        ImGui::PushID(name.c_str());
        const ImGuiID item = ImGui::GetID("##name");
        char buffer[96];
        std::snprintf(buffer, sizeof buffer, "%s", m_TypingIn == item ? m_Typing.c_str() : name.c_str());
        if (ImGui::InputText("##name", buffer, sizeof buffer)) { m_Typing = buffer; m_TypingIn = item; m_TypingFor = name; m_TypingState = ofState; }
        ImGui::PopID();
        if (m_TypingIn == item) m_TypingFrame = ImGui::GetFrameCount();
        if (!ImGui::IsItemDeactivated() || m_TypingIn != item) return false;
        m_TypingIn = 0;
        typed = m_Typing;
        return !typed.empty() && typed != name;
    }

    // ------------------------------------------------------------------ left: the values
    void AnimationStatesPanel::Values(Shown& s)
    {
        const auto& colors = EditorTheme::Colors();
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted("Values");
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("What the rules look at. Move one here to try what happens:\nthat changes nothing in the scene.");
        ImGui::SameLine();
        ImGui::SetCursorPosX(ImMax(ImGui::GetCursorPosX(), ImGui::GetContentRegionMax().x - ImGui::GetFrameHeight()));
        if (EditorIcons::Button("##add value", Icon::Plus, false, "Add a value", ImGui::GetFrameHeight())) ImGui::OpenPopup("Add a value");
        if (ImGui::BeginPopup("Add a value"))
        {
            const auto add = [&](const char* label, const char* name, AnimationValueKind kind, AnimationSource source)
            {
                if (!ImGui::MenuItem(label)) return;
                AnimationValue& v = AnimationStates::AddValue(s.states, name, kind);
                v.source = source;
                if (source == AnimationSource::OnGround) v.start = 1.0f;
                m_OpenValue = v.name;
                Changed(s);
            };
            ImGui::TextDisabled("Filled in while the game runs");
            add("Speed over the ground", "Speed", AnimationValueKind::Number, AnimationSource::Speed);
            add("On the ground", "On the ground", AnimationValueKind::YesNo, AnimationSource::OnGround);
            add("Seconds in the air", "In the air", AnimationValueKind::Number, AnimationSource::SecondsInAir);
            add("Speed upwards", "Up", AnimationValueKind::Number, AnimationSource::UpSpeed);
            add("It jumps", "Jumps", AnimationValueKind::Signal, AnimationSource::Jumped);
            add("Somebody in a Trigger", "Somebody near", AnimationValueKind::YesNo, AnimationSource::InTrigger);
            add("A key is pressed", "Key", AnimationValueKind::Signal, AnimationSource::Key);
            add("A key is held", "Key held", AnimationValueKind::YesNo, AnimationSource::Key);
            ImGui::Separator();
            ImGui::TextDisabled("Set by a game's code");
            add("Number", "Number", AnimationValueKind::Number, AnimationSource::Game);
            add("Yes or no", "Yes or no", AnimationValueKind::YesNo, AnimationSource::Game);
            add("Signal", "Signal", AnimationValueKind::Signal, AnimationSource::Game);
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Something that happens once: a hit, a wave of the hand");
            ImGui::EndPopup();
        }
        ImGui::Separator();
        if (s.states.values.empty()) PropertyGrid::Note("None yet: + adds one, for example the speed.");
        const size_t count = s.states.values.size();
        for (size_t i = 0; i < s.states.values.size() && s.states.values.size() == count; ++i)
        {
            ImGui::PushID(static_cast<int>(i));
            ValueRow(s, i);
            ImGui::PopID();
        }
        if (!s.animator.playing) ImGui::TextColored(colors.warning, "The Animator is paused.");
    }

    void AnimationStatesPanel::ValueRow(Shown& s, size_t index)
    {
        AnimationValue& v = s.states.values[index];
        const bool wasOpen = m_OpenValue == v.name;
        const auto live = std::find_if(s.now.values.begin(), s.now.values.end(), [&](const AnimationLive& l) { return l.name == v.name; });

        if (EditorIcons::Button("##open", wasOpen ? Icon::ChevronDown : Icon::ChevronRight, false, nullptr, ImGui::GetFrameHeight())) m_OpenValue = wasOpen ? std::string() : v.name;
        ImGui::SameLine(0.0f, 2.0f * EditorTheme::Scale());
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(v.name.c_str());
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s\nWhile the game runs: %s", v.kind == AnimationValueKind::Number ? "A number" : v.kind == AnimationValueKind::YesNo ? "Yes or no" : "A signal: once, then it is used up", SourceName(v.source));
        if (v.source == AnimationSource::Key)
            if (const InputAction* action = InputActions::Find(InputActions::Of(*s.ctx.scene, s.entity), v.action))
            {
                const std::string keys = InputActions::KeysText(*action);
                const float room = ImGui::GetWindowPos().x + ImGui::GetContentRegionMax().x - ImGui::GetFrameHeight() * 2.2f - ImGui::GetItemRectMax().x;
                if (ImGui::CalcTextSize(keys.c_str()).x + ImGui::GetStyle().ItemSpacing.x < room) { ImGui::SameLine(); ImGui::TextDisabled("%s", keys.c_str()); }
            }

        if (live != s.now.values.end())               // to try it
        {
            const float indent = ImGui::GetFrameHeight() + 2.0f * EditorTheme::Scale();
            switch (v.kind)
            {
            case AnimationValueKind::Number:
            {
                // as far as the states and the conditions that ask about it go
                float low = 0.0f, high = 0.0f;
                const auto reach = [&](float at) { low = ImMin(low, at); high = ImMax(high, at); };
                for (const AnimationState& state : s.states.states) if (state.blendBy == v.name) for (const AnimationMotion& m : state.clips) reach(m.at * 1.25f);
                for (const AnimationTransition& t : s.states.transitions) for (const AnimationCondition& c : t.conditions) if (c.value == v.name) reach(c.than * 3.0f);
                if (v.source == AnimationSource::UpSpeed || v.source == AnimationSource::ForwardSpeed || v.source == AnimationSource::SidewaysSpeed) low = ImMin(low, -high);
                if (high - low < 1e-3f) high = low + 1.0f;
                ImGui::Indent(indent);
                ImGui::SetNextItemWidth(-FLT_MIN);
                float now = live->now;
                if (ImGui::SliderFloat("##try", &now, low, high, "%.2f")) live->now = now;
                ImGui::Unindent(indent);
                break;
            }
            case AnimationValueKind::YesNo:
            {
                ImGui::SameLine();
                ImGui::SetCursorPosX(ImMax(ImGui::GetCursorPosX(), ImGui::GetContentRegionMax().x - ImGui::GetFrameHeight()));
                bool yes = live->now != 0.0f;
                if (ImGui::Checkbox("##try", &yes)) live->now = yes ? 1.0f : 0.0f;
                break;
            }
            case AnimationValueKind::Signal:
            {
                ImGui::SameLine();
                const float width = ImGui::CalcTextSize("Fire").x + ImGui::GetStyle().FramePadding.x * 2.0f;
                ImGui::SetCursorPosX(ImMax(ImGui::GetCursorPosX(), ImGui::GetContentRegionMax().x - width));
                const bool waits = live->left >= 0.0f;
                if (waits) ImGui::PushStyleColor(ImGuiCol_Button, EditorTheme::Colors().accent);
                if (ImGui::Button("Fire##try")) live->left = v.keep;
                if (waits) ImGui::PopStyleColor();
                break;
            }
            }
        }
        if (!wasOpen) return;

        std::string renamed;
        bool remove = false;
        ImGui::Indent(8.0f * EditorTheme::Scale());
        if (PropertyGrid::Begin("value"))
        {
            PropertyGrid::Label("Name");
            NameField(v.name, false, renamed);
            PropertyGrid::Label("Filled in by", "What sets it while the game runs");
            if (ImGui::BeginCombo("##source", SourceName(v.source)))
            {
                for (const AnimationSource source : kSources)
                    if (AnimationStates::Fits(source, v.kind) && ImGui::Selectable(SourceName(source), source == v.source)) { v.source = source; Changed(s); }
                ImGui::EndCombo();
            }
            if (v.source == AnimationSource::InTrigger)
            {
                const Uuid before = v.trigger;
                TriggerField::Draw(s.ctx, v.trigger, "Whose coming in it is about", "Choose a Trigger", "Trigger");
                if (v.trigger != before) Changed(s);
            }
            if (v.source == AnimationSource::Key && InputFields::Action(s.ctx, s.entity, v.action, v.name)) Changed(s);
            if (v.kind == AnimationValueKind::Number)
            {
                if (PropertyGrid::Float("Starts at", v.start, 0.05f, -1.0e6f, 1.0e6f) && live != s.now.values.end()) live->now = v.start;
                PropertyGrid::Float("Smooth", v.smooth, 0.005f, 0.0f, 10.0f, "%.2f s", "How long a blend takes to follow it, so that a walk does not jump into a run. Conditions see it at once.");
            }
            else if (v.kind == AnimationValueKind::YesNo)
            {
                bool yes = v.start != 0.0f;
                if (PropertyGrid::Checkbox("Starts as yes", yes)) { v.start = yes ? 1.0f : 0.0f; if (live != s.now.values.end()) live->now = v.start; }
            }
            else PropertyGrid::Float("Waits for", v.keep, 0.005f, 0.0f, 10.0f, "%.2f s", "How long it waits for a transition that wants it. Then it is forgotten, so it does not go off later when nobody expects it.");
            PropertyGrid::End();
        }
        if (ImGui::SmallButton("Remove this value")) remove = true;
        ImGui::Unindent(8.0f * EditorTheme::Scale());
        ImGui::Spacing();

        if (remove) { AnimationStates::RemoveValue(s.states, std::string(v.name)); m_OpenValue.clear(); Changed(s); }
        else if (!renamed.empty() && renamed != v.name) { m_OpenValue = AnimationStates::RenameValue(s.states, std::string(v.name), renamed, &s.now); Changed(s); }
    }

    // ------------------------------------------------------------------ the middle: the graph
    void AnimationStatesPanel::Graph(Shown& s, ImVec2 size)
    {
        const auto& colors = EditorTheme::Colors();
        const AnimationStatePlayer* player = s.now.player.get();
        const AnimationState* start = AnimationStates::StartOf(s.states);
        const std::vector<AnimationStates::Problem> problems = Problems(s);
        const auto hasProblem = [&](const std::string& state) { return std::any_of(problems.begin(), problems.end(), [&](const auto& p) { return p.state == state; }); };

        std::string pressed, menu;
        bool moved = false, play = false;
        const std::string now = player ? player->Current() : std::string(), left = player && player->IsBlending() ? player->Leaving() : std::string();
        m_Canvas.Begin("##graph", size);
        for (AnimationState& state : s.states.states)
        {
            NodeCanvas::BoxLook look;
            look.title = state.name;
            if (state.clips.size() > 1) look.below = std::to_string(state.clips.size()) + " by " + (state.blendBy.empty() ? std::string("nothing") : state.blendBy);
            else if (!state.clips.empty() && AnimationSetup::Readable(state.clips[0].clip) != state.name) look.below = AnimationSetup::Readable(state.clips[0].clip);
            look.color = state.clips.size() > 1 ? colors.kindSky : state.loop ? colors.kindMesh : colors.kindParticles;
            look.selected = state.name == m_State;
            look.marked = &state == start;
            look.problem = hasProblem(state.name);
            if (state.name == now)
            {
                look.lit = player->IsBlending() ? 0.4f + 0.6f * player->BlendProgress() : 1.0f;
                look.progress = player->Progress();
            }
            else if (state.name == left) look.lit = 0.6f * (1.0f - player->BlendProgress());
            ImVec2 place(state.place.x, state.place.y);
            // (not by its name: that may change while the mouse holds it)
            const std::string box = "##box" + std::to_string(&state - s.states.states.data());
            const NodeCanvas::Did did = m_Canvas.Box(box.c_str(), place, look);
            if (did.moved) { state.place = { place.x, place.y }; moved = true; }
            if (did.pressed) pressed = state.name;
            if (did.menu) menu = state.name;
            if (did.doubleClicked) { pressed = state.name; play = true; }
        }

        // one arrow for all transitions of the same way
        struct Way { int from, to; NodeCanvas::ArrowLook look; };
        std::vector<Way> ways;
        const auto indexOf = [&](const std::string& name)
        {
            for (size_t i = 0; i < s.states.states.size(); ++i) if (s.states.states[i].name == name) return static_cast<int>(i);
            return -1;
        };
        for (size_t i = 0; i < s.states.transitions.size(); ++i)
        {
            const AnimationTransition& t = s.states.transitions[i];
            const int from = t.from.empty() ? -1 : indexOf(t.from), to = indexOf(t.to);
            if (to < 0 || (from < 0 && !t.from.empty())) continue;
            auto way = std::find_if(ways.begin(), ways.end(), [&](const Way& w) { return w.from == from && w.to == to; });
            if (way == ways.end())
            {
                ways.push_back({ from, to, {} });
                way = ways.end() - 1;
                way->look.count = 0;
                way->look.selected = m_Arrow && m_From == t.from && m_To == t.to;
            }
            ++way->look.count;
            way->look.problem |= std::any_of(problems.begin(), problems.end(), [&](const auto& p) { return p.transition == static_cast<int>(i); });
            if (player && player->LastTaken() == static_cast<int>(i)) way->look.lit = ImSaturate(1.0f - player->SinceTaken() / 0.8f);
        }
        for (const Way& w : ways) m_Canvas.Arrow(w.from, w.to, w.look, w.from < 0 ? "Any" : nullptr);
        const NodeCanvas::Sheet sheet = m_Canvas.End();
        const bool focused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) && !ImGui::GetIO().WantTextInput;

        const auto wayName = [&](int i) { return std::pair(ways[i].from < 0 ? std::string() : s.states.states[ways[i].from].name, s.states.states[ways[i].to].name); };
        if (!pressed.empty()) ChooseState(pressed);
        if (play) AnimationStates::GoTo(s.entity, pressed);
        if (sheet.arrowClicked >= 0) { const auto [from, to] = wayName(sheet.arrowClicked); ChooseArrow(from, to); }
        if (sheet.clicked) { m_State.clear(); m_Arrow = false; }
        if (moved) Changed(s);

        if (!menu.empty()) { ChooseState(menu); m_MenuState = menu; ImGui::OpenPopup("State menu"); }
        if (sheet.arrowMenu >= 0)
        {
            const auto [from, to] = wayName(sheet.arrowMenu);
            ChooseArrow(from, to);
            m_MenuFrom = from; m_MenuTo = to;
            ImGui::OpenPopup("Arrow menu");
        }
        if (sheet.menu) { m_MenuAt = sheet.at; m_JoinFrom.clear(); ImGui::OpenPopup("Sheet menu"); }
        if (sheet.joinToNothing >= 0) { m_MenuAt = sheet.at; m_JoinFrom = s.states.states[sheet.joinToNothing].name; ImGui::OpenPopup("Sheet menu"); }
        if (sheet.joinFrom >= 0) AddTransition(s, s.states.states[sheet.joinFrom].name, s.states.states[sheet.joinTo].name);

        if (focused && ImGui::IsKeyPressed(ImGuiKey_Delete, false))
        {
            if (!m_State.empty()) { AnimationStates::RemoveState(s.states, m_State); m_State.clear(); Changed(s); }
            else if (m_Arrow)
            {
                std::erase_if(s.states.transitions, [&](const AnimationTransition& t) { return t.from == m_From && t.to == m_To; });
                m_Arrow = false;
                Changed(s);
            }
        }
        if (focused && ImGui::IsKeyPressed(ImGuiKey_F, false) && !ImGui::GetIO().KeyCtrl) m_Canvas.ShowAll();
    }

    void AnimationStatesPanel::AddTransition(Shown& s, const std::string& from, const std::string& to)
    {
        const std::string a = from, b = to;                      // (may be names in the list)
        AnimationTransition t;
        t.from = a; t.to = b;
        // out of something that plays once it is mostly "when it is over"; and that is a transition which works from the start
        const AnimationState* state = AnimationStates::FindState(s.states, a);
        if (state && !state->loop) t.moment = AnimationMoment::AtEnd;
        s.states.transitions.push_back(std::move(t));
        ChooseArrow(a, b);
        Changed(s);
    }

    void AnimationStatesPanel::AddStateAt(Shown& s, ImVec2 place, const std::string& clip, const std::string& cameFrom)
    {
        const std::string from = cameFrom;
        AnimationState& state = AnimationStates::AddState(s.states, clip.empty() ? "State" : AnimationSetup::Readable(clip));
        if (!clip.empty()) state.clips.push_back({ clip });
        state.place = { place.x, place.y };
        const std::string name = state.name;
        ChooseState(name);
        Changed(s);
        if (!from.empty()) AddTransition(s, from, name);
    }

    void AnimationStatesPanel::OnKeyMenu(Shown& s)
    {
        for (const AnimationSetup::OnKey how : { AnimationSetup::OnKey::Once, AnimationSetup::OnKey::Held })
        {
            if (!ImGui::BeginMenu(how == AnimationSetup::OnKey::Once ? "Once, when it is pressed" : "As long as it is held")) continue;
            for (size_t i = 0; i < s.animator.clips.size(); ++i)
            {
                if (!s.animator.clips[i]) continue;
                ImGui::PushID(static_cast<int>(i));
                if (ImGui::MenuItem(AnimationSetup::Readable(s.animator.clips[i]->GetName()).c_str()))
                    if (const std::string made = AddOnKey(*s.ctx.scene, s.entity, s.animator.clips[i]->GetName(), how); !made.empty())
                    {
                        ChooseState(made);
                        Changed(s);
                        // its value is opened: there the key can be changed
                        for (const AnimationTransition& t : s.states.transitions) if (t.from.empty() && t.to == made && !t.conditions.empty()) m_OpenValue = t.conditions[0].value;
                        m_Canvas.ShowAll();
                    }
                ImGui::PopID();
            }
            ImGui::EndMenu();
        }
    }

    void AnimationStatesPanel::Menus(Shown& s)
    {
        if (ImGui::BeginPopup("State menu"))
        {
            const std::string name = m_MenuState;
            if (AnimationStates::FindState(s.states, name))
            {
                if (ImGui::MenuItem("Play it now")) AnimationStates::GoTo(s.entity, name);
                if (ImGui::MenuItem("Start here", nullptr, AnimationStates::StartOf(s.states)->name == name)) { s.states.start = name; Changed(s); }
                if (ImGui::BeginMenu("Transition to", s.states.states.size() > 1))
                {
                    for (size_t i = 0; i < s.states.states.size(); ++i)
                        if (s.states.states[i].name != name && ImGui::MenuItem(s.states.states[i].name.c_str())) { AddTransition(s, name, s.states.states[i].name); break; }
                    ImGui::EndMenu();
                }
                if (ImGui::MenuItem("Transition from any state")) AddTransition(s, "", name);
                ImGui::Separator();
                if (ImGui::MenuItem("Delete", "Del")) { AnimationStates::RemoveState(s.states, name); m_State.clear(); Changed(s); }
            }
            ImGui::EndPopup();
        }
        if (ImGui::BeginPopup("Arrow menu"))
        {
            if (ImGui::MenuItem("One more transition")) AddTransition(s, m_MenuFrom, m_MenuTo);
            if (ImGui::MenuItem("Delete", "Del"))
            {
                std::erase_if(s.states.transitions, [&](const AnimationTransition& t) { return t.from == m_MenuFrom && t.to == m_MenuTo; });
                m_Arrow = false;
                Changed(s);
            }
            ImGui::EndPopup();
        }
        if (ImGui::BeginPopup("Sheet menu"))
        {
            ImGui::TextDisabled("%s", m_JoinFrom.empty() ? "Add a state" : "Go to a new state");
            if (ImGui::MenuItem("Empty")) AddStateAt(s, m_MenuAt, "", m_JoinFrom);
            if (!s.animator.clips.empty() && ImGui::BeginMenu("With an animation"))
            {
                for (size_t i = 0; i < s.animator.clips.size(); ++i)
                {
                    if (!s.animator.clips[i]) continue;
                    ImGui::PushID(static_cast<int>(i));
                    if (ImGui::MenuItem(AnimationSetup::Readable(s.animator.clips[i]->GetName()).c_str())) AddStateAt(s, m_MenuAt, s.animator.clips[i]->GetName(), m_JoinFrom);
                    ImGui::PopID();
                }
                ImGui::EndMenu();
            }
            if (m_JoinFrom.empty())
            {
                if (!s.animator.clips.empty() && ImGui::BeginMenu("Play one on a key")) { OnKeyMenu(s); ImGui::EndMenu(); }
                ImGui::Separator();
                if (ImGui::MenuItem("Show everything", "F")) m_Canvas.ShowAll();
                if (ImGui::MenuItem("Set up again from its animations") && SetUp(*s.ctx.scene, s.entity)) { m_State.clear(); m_Arrow = false; m_Canvas.StartOver(); Changed(s); }
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Replaces everything here (Ctrl+Z brings it back)");
            }
            ImGui::EndPopup();
        }
    }

    // ------------------------------------------------------------------ right: what is chosen
    void AnimationStatesPanel::Details(Shown& s)
    {
        if (AnimationState* state = m_State.empty() ? nullptr : AnimationStates::FindState(s.states, m_State)) StateDetails(s, *state);
        else if (m_Arrow) ArrowDetails(s);
        else Nothing(s);
    }

    void AnimationStatesPanel::Nothing(Shown& s)
    {
        const auto& colors = EditorTheme::Colors();
        const std::vector<AnimationStates::Problem> problems = Problems(s);
        if (!problems.empty())
        {
            ImGui::TextUnformatted("What does not work yet");
            ImGui::Separator();
            int i = 0;
            for (const AnimationStates::Problem& p : problems)
            {
                ImGui::PushID(i++);
                ImGui::PushStyleColor(ImGuiCol_Text, colors.warning);
                ImGui::PushTextWrapPos(0.0f);
                ImGui::TextUnformatted(p.text.c_str());
                ImGui::PopTextWrapPos();
                ImGui::PopStyleColor();
                if (ImGui::IsItemClicked())
                {
                    if (!p.state.empty()) ChooseState(p.state);
                    else if (p.transition >= 0) ChooseArrow(s.states.transitions[p.transition].from, s.states.transitions[p.transition].to);
                }
                ImGui::PopID();
            }
            ImGui::Spacing();
        }
        if (!s.animator.clips.empty())
        {
            if (ImGui::Button("Play one on a key")) ImGui::OpenPopup("On a key");
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("An attack, a wave of the hand: choose the animation, and it is there with a key, a state\nand the ways there and back. Then change what you like.");
            if (ImGui::BeginPopup("On a key")) { OnKeyMenu(s); ImGui::EndPopup(); }
            ImGui::Spacing();
        }
        PropertyGrid::Note("Click a state or an arrow to change it. Double click a state to play it.");
        PropertyGrid::Note("Drag from the knob at a state's right edge to another one for a transition, or to an empty place for a new state.");
        PropertyGrid::Note("Move the values at the left to try it.");
    }

    AnimationStatesPanel::Feet AnimationStatesPanel::FeetOf(Shown& s, const std::string& clip)
    {
        const int index = AnimationSystem::FindClip(s.animator, clip);
        if (index < 0 || !s.animator.skeleton) return {};
        DirectX::XMFLOAT3X3 size;
        DirectX::XMStoreFloat3x3(&size, DirectX::XMLoadFloat4x4(&s.entity.Get<TransformComponent>().world));
        if (std::memcmp(&size, &m_FeetAt, sizeof size) != 0) { m_FeetAt = size; m_Feet.clear(); }
        const void* key = s.animator.clips[index].get();
        for (const Feet& f : m_Feet) if (f.clip == key) return f;
        const AnimationSetup::Ground g = AnimationSetup::GroundOf(*s.animator.clips[index], *s.animator.skeleton, DirectX::XMLoadFloat4x4(&s.entity.Get<TransformComponent>().world));
        m_Feet.push_back({ key, g.speed, g.travels });
        return m_Feet.back();
    }

    void AnimationStatesPanel::StateDetails(Shown& s, AnimationState& state)
    {
        const auto& colors = EditorTheme::Colors();
        std::string renamed;
        ImGui::SetNextItemWidth(-FLT_MIN);
        NameField(state.name, true, renamed);
        const bool starts = AnimationStates::StartOf(s.states) == &state;
        if (ImGui::Button("Play it now")) AnimationStates::GoTo(s.entity, state.name);
        PropertyGrid::SameLineIfFits("Start here");
        if (starts)
        {
            ImGui::AlignTextToFramePadding();
            ImGui::TextColored(colors.success, "It starts here");
        }
        else if (ImGui::Button("Start here")) { s.states.start = state.name; Changed(s); }
        ImGui::Spacing();

        const bool several = state.clips.size() > 1;
        ImGui::TextUnformatted(several ? "Animations, blended" : "Animation");
        ImGui::Separator();
        const AnimationStatePlayer::Mix mix = [&]
        {
            const AnimationLive* v = AnimationStates::FindLive(s.now.values, state.blendBy);
            return AnimationStatePlayer::MixOf(state, v ? v->smooth : 0.0f);
        }();
        const AnimationValue* by = AnimationStates::FindValue(s.states, state.blendBy);
        const bool bySpeed = by && (by->source == AnimationSource::Speed || by->source == AnimationSource::ForwardSpeed);
        int removed = -1;
        for (int i = 0; i < static_cast<int>(state.clips.size()); ++i)
        {
            AnimationMotion& m = state.clips[i];
            ImGui::PushID(i);
            ImGui::SetNextItemWidth(RoomForOne());
            if (ClipCombo("##clip", s.animator, m.clip)) Changed(s);
            if (RemoveButton("##remove clip", "Take this animation out")) removed = i;
            const Feet feet = FeetOf(s, m.clip);
            if (several)
            {
                const float weight = i == mix.a ? 1.0f - mix.weightB : i == mix.b ? mix.weightB : 0.0f;
                ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.45f);
                ImGui::DragFloat("##at", &m.at, 0.02f, -1.0e6f, 1.0e6f, bySpeed ? "at %.2f m/s" : "at %.2f");
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Where only this one is seen. In between, its neighbours are mixed.");
                ImGui::SameLine();
                ImGui::Checkbox("In step", &m.inStep);
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Its feet move together with the others'. Off for standing: it keeps its own time.");
                ImGui::PushStyleColor(ImGuiCol_PlotHistogram, colors.accent);
                ImGui::ProgressBar(weight, ImVec2(-FLT_MIN, 3.0f * EditorTheme::Scale()), "");
                ImGui::PopStyleColor();
                if (bySpeed && m.inStep && feet.speed > 0.05f && std::fabs(feet.speed - m.at) > 0.05f * ImMax(feet.speed, 1.0f))
                {
                    ImGui::PushStyleColor(ImGuiCol_Text, colors.textDim);
                    ImGui::Text("Its feet go %.2f m/s", feet.speed);
                    ImGui::PopStyleColor();
                    ImGui::SameLine();
                    if (ImGui::SmallButton("Use that")) { m.at = std::round(feet.speed * 100.0f) / 100.0f; Changed(s); }
                }
            }
            if (feet.travels > 0.0f)
            {
                RootMotionComponent* root = s.entity.TryGet<RootMotionComponent>();
                const auto out = root ? std::find(root->leaveOut.begin(), root->leaveOut.end(), m.clip) : std::vector<std::string>::iterator();
                // Root motion follows one bone, so it can see less than there is (somebody who gets up): then it is of no use here
                const DirectX::XMMATRIX world = DirectX::XMLoadFloat4x4(&s.entity.Get<TransformComponent>().world);
                m_Paths.Follow(s.animator.skeleton, RootMotion::UpOf(world), root ? root->bone : std::string(), true, {});
                const int index = AnimationSystem::FindClip(s.animator, m.clip);
                const RootMotion::Path* path = index >= 0 ? m_Paths.Of(s.animator.clips[index]) : nullptr;
                const bool goes = path && path->travels;
                if (goes && root && out == root->leaveOut.end()) ImGui::TextDisabled("Takes it %.1f m along", RootMotion::Metres(*path, world));
                else
                {
                    ImGui::TextColored(colors.warning, "It moves %.1f m by itself", feet.travels);
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("The model walks away from its place and jumps back every time round.\n%s", goes ? "Take it along (Root Motion), or export this animation \"in place\"." : "Export this animation \"in place\".");
                    if (goes)
                    {
                        PropertyGrid::SameLineIfFits("Take it along");
                        if (ImGui::SmallButton("Take it along"))
                        {
                            if (root) root->leaveOut.erase(out); else s.entity.Add<RootMotionComponent>();
                            Changed(s);
                        }
                        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Root Motion: the entity goes where the animation goes, while the game runs");
                    }
                }
            }
            ImGui::PopID();
        }
        if (removed >= 0) { state.clips.erase(state.clips.begin() + removed); Changed(s); }
        if (ImGui::SmallButton(state.clips.empty() ? "Add an animation" : "Add another, blended by a number"))
        {
            AnimationMotion m;
            if (!state.clips.empty()) m.at = std::max_element(state.clips.begin(), state.clips.end(), [](const auto& a, const auto& b) { return a.at < b.at; })->at + 1.0f;
            state.clips.push_back(m);
            if (state.clips.size() > 1 && state.blendBy.empty())
                for (const AnimationValue& v : s.states.values) if (v.kind == AnimationValueKind::Number) { state.blendBy = v.name; break; }
            Changed(s);
        }
        ImGui::Spacing();

        if (PropertyGrid::Begin("state"))
        {
            if (state.clips.size() > 1)
            {
                PropertyGrid::Label("Blend by", "The number that decides which of them are seen");
                if (ValueCombo("##by", s.states, state.blendBy, true, "Choose a number")) Changed(s);
                PropertyGrid::Checkbox("Feet keep up", state.keepUp, "Steps as fast as it has to for the feet not to slide. Needs the speed as its number, and each animation at the speed it was made for.");
            }
            PropertyGrid::Float("Speed", state.speed, 0.01f, -10.0f, 10.0f, "%.2fx", "Below 0 plays backwards");
            PropertyGrid::Checkbox("Repeat", state.loop, "Off: it plays once and its last picture stays");
            PropertyGrid::End();
        }

        // ---- what happens in its animations
        if (!state.clips.empty())
        {
            ImGui::Spacing();
            ImGui::TextUnformatted("Events");
            ImGui::Separator();
            if (!s.entity.Has<AnimationEventsComponent>())
            {
                if (ImGui::SmallButton("Add events")) { s.entity.Add<AnimationEventsComponent>(); Changed(s); }
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Something that happens at a moment of an animation: a footstep, a hit");
            }
            else
            {
                std::vector<std::string> clips;
                for (const AnimationMotion& m : state.clips) if (!m.clip.empty() && std::find(clips.begin(), clips.end(), m.clip) == clips.end()) clips.push_back(m.clip);
                if (!clips.empty() && m_Events.Draw(s.ctx, s.entity, clips)) Changed(s);
            }
        }

        // ---- where it leads
        ImGui::Spacing();
        ImGui::TextUnformatted("Goes to");
        ImGui::SameLine();
        ImGui::TextDisabled("(the first that can)");
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("One transition is taken at a time: those from any state first, then these from the top.");
        ImGui::Separator();
        int up = -1, last = -1;
        bool none = true;
        for (int i = 0; i < static_cast<int>(s.states.transitions.size()); ++i)
        {
            const AnimationTransition& t = s.states.transitions[i];
            if (t.from != state.name) continue;
            none = false;
            ImGui::PushID(i);
            std::string text = t.to;
            for (size_t c = 0; c < t.conditions.size(); ++c)
            {
                const AnimationCondition& q = t.conditions[c];
                char number[32] = "";
                if (q.test == AnimationTest::Above || q.test == AnimationTest::Below) std::snprintf(number, sizeof number, " %.4g", q.than);
                text += (c ? " and " : ": ") + q.value + " " + TestName(q.test) + number;
            }
            if (t.moment == AnimationMoment::AtEnd) text += t.conditions.empty() ? ": at its end" : ", at its end";
            if (last >= 0) { if (ImGui::ArrowButton("##up", ImGuiDir_Up)) up = i; if (ImGui::IsItemHovered()) ImGui::SetTooltip("Before the one above it"); ImGui::SameLine(); }
            else { ImGui::Dummy(ImVec2(ImGui::GetFrameHeight(), ImGui::GetFrameHeight())); ImGui::SameLine(); }
            if (ImGui::Selectable(text.c_str())) ChooseArrow(t.from, t.to);
            if (up == i) { std::swap(s.states.transitions[i], s.states.transitions[last]); Changed(s); ImGui::PopID(); break; }
            last = i;
            ImGui::PopID();
        }
        if (none) PropertyGrid::Note("Nowhere: drag from its knob to another state.");

        if (!renamed.empty()) { Rename(s.states, s.now, state.name, renamed); Changed(s); }
    }

    void AnimationStatesPanel::ArrowDetails(Shown& s)
    {
        ImGui::AlignTextToFramePadding();
        ImGui::Text("%s  to  %s", m_From.empty() ? kAny : m_From.c_str(), m_To.c_str());
        ImGui::Separator();
        const size_t count = s.states.transitions.size();
        int shown = 0;
        for (size_t i = 0; i < s.states.transitions.size() && s.states.transitions.size() == count; ++i)
        {
            if (s.states.transitions[i].from != m_From || s.states.transitions[i].to != m_To) continue;
            if (shown++) { ImGui::Spacing(); ImGui::SeparatorText("or"); }
            ImGui::PushID(static_cast<int>(i));
            TransitionDetails(s, i);
            ImGui::PopID();
        }
        ImGui::Spacing();
        if (ImGui::SmallButton("Or in another case")) AddTransition(s, m_From, m_To);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("A second transition the same way, with conditions of its own");
    }

    void AnimationStatesPanel::TransitionDetails(Shown& s, size_t index)
    {
        const auto& colors = EditorTheme::Colors();
        AnimationTransition& t = s.states.transitions[index];
        const AnimationStatePlayer* player = s.now.player.get();
        const bool here = player && (t.from.empty() || player->Current() == t.from);
        const auto tick = [&](bool holds)
        {
            const float h = ImGui::GetFrameHeight();
            const ImVec2 at = ImGui::GetCursorScreenPos();
            ImGui::Dummy(ImVec2(h * 0.7f, h));
            EditorIcons::Draw(ImGui::GetWindowDrawList(), holds ? Icon::Check : Icon::Close, ImVec2(at.x + h * 0.35f, at.y + h * 0.5f), h * 0.5f, ImGui::GetColorU32(holds ? colors.success : colors.textDim));
            if (ImGui::IsItemHovered()) ImGui::SetTooltip(holds ? "True right now" : "Not true right now");
            ImGui::SameLine(0.0f, ImGui::GetStyle().ItemInnerSpacing.x);
        };

        // ---- if
        int removed = -1;
        for (int i = 0; i < static_cast<int>(t.conditions.size()); ++i)
        {
            AnimationCondition& c = t.conditions[i];
            ImGui::PushID(i);
            tick(AnimationStates::Holds(c, s.now.values));
            const AnimationValue* v = AnimationStates::FindValue(s.states, c.value);
            const float room = ImGui::GetContentRegionAvail().x - ImGui::GetFrameHeight() - ImGui::GetStyle().ItemInnerSpacing.x * 3.0f;
            const bool number = v && v->kind == AnimationValueKind::Number;
            ImGui::SetNextItemWidth(room * (number ? 0.42f : 0.62f));
            if (ValueCombo("##value", s.states, c.value, false, "Choose a value"))
            {
                const AnimationValue* now = AnimationStates::FindValue(s.states, c.value);
                if (now && !AnimationStates::Fits(c.test, now->kind)) c.test = AnimationStates::FirstTest(now->kind);
                Changed(s);
            }
            ImGui::SameLine(0.0f, ImGui::GetStyle().ItemInnerSpacing.x);
            ImGui::SetNextItemWidth(room * (number ? 0.32f : 0.38f));
            if (ImGui::BeginCombo("##test", TestName(c.test), ImGuiComboFlags_NoArrowButton))
            {
                for (const AnimationTest test : kTests)
                    if (v && AnimationStates::Fits(test, v->kind) && ImGui::Selectable(TestName(test), test == c.test)) { c.test = test; Changed(s); }
                ImGui::EndCombo();
            }
            if (number)
            {
                ImGui::SameLine(0.0f, ImGui::GetStyle().ItemInnerSpacing.x);
                ImGui::SetNextItemWidth(room * 0.26f);
                ImGui::DragFloat("##than", &c.than, 0.02f, -1.0e6f, 1.0e6f, "%.2f");
            }
            if (RemoveButton("##remove condition", "Take this condition out")) removed = i;
            ImGui::PopID();
        }
        if (removed >= 0) { t.conditions.erase(t.conditions.begin() + removed); Changed(s); }
        if (t.conditions.empty() && t.moment == AnimationMoment::Any)
        {
            ImGui::PushStyleColor(ImGuiCol_Text, colors.warning);
            ImGui::TextWrapped("Never taken yet: give it a condition, or a moment.");
            ImGui::PopStyleColor();
        }
        if (ImGui::SmallButton(t.conditions.empty() ? "Add a condition" : "And ..."))
        {
            AnimationCondition c;
            if (!s.states.values.empty()) { c.value = s.states.values.front().name; c.test = AnimationStates::FirstTest(s.states.values.front().kind); }
            t.conditions.push_back(std::move(c));
            Changed(s);
        }
        ImGui::Spacing();

        // ---- when and how
        if (PropertyGrid::Begin("transition"))
        {
            static const char* kMoments[] = { "At any moment", "At the end of the animation", "When it has got to ..." };
            int moment = static_cast<int>(t.moment);
            if (PropertyGrid::Combo("When", moment, kMoments, 3)) { t.moment = static_cast<AnimationMoment>(moment); Changed(s); }
            if (t.moment == AnimationMoment::AtPoint)
            {
                float percent = t.point * 100.0f;
                if (PropertyGrid::Slider("Point", percent, 0.0f, 100.0f, "%.0f %%")) t.point = percent * 0.01f;
            }
            PropertyGrid::Float("Blend", t.seconds, 0.005f, 0.0f, 10.0f, "%.2f s", "How long the two are mixed. 0 cuts.");
            if (t.from.empty()) PropertyGrid::Checkbox("Start over", t.restarts, "Also when it is that state already: a second hit begins again. Needs a signal among the conditions.");
            PropertyGrid::End();
        }
        if (here && player->IsBlending() && player->LastTaken() == static_cast<int>(index)) ImGui::ProgressBar(player->BlendProgress(), ImVec2(-FLT_MIN, 0.0f), "Blending");
        if (ImGui::SmallButton("Remove this transition"))
        {
            s.states.transitions.erase(s.states.transitions.begin() + static_cast<ptrdiff_t>(index));
            Changed(s);
        }
    }
}
