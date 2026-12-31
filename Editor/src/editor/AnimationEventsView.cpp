#include "dxpch.h"
#include "AnimationEventsView.h"
#include "EditorContext.h"
#include "EditorIcons.h"
#include "EditorTheme.h"
#include "PropertyGrid.h"
#include "SceneEditing.h"
#include "SoundCreation.h"
#include "inspector/SoundField.h"
#include "game/AnimationEventsSystem.h"
#include "scene/AnimationSystem.h"
#include "scene/Components.h"
#include "scene/animation/AnimationEvents.h"
#include "scene/animation/AnimationSetup.h"
#include "scene/animation/AnimationStatePlayer.h"
#include "scene/keyframes/Keyframes.h"

#include "imgui_internal.h"
#include <algorithm>
#include <cmath>

namespace DXEngine
{
    namespace
    {
        constexpr float kFlash = 0.35f;                          // seconds a mark stays lit
        constexpr const char* kFootstep = "Footstep";
        const char* kDoes[] = { "Nothing (for a game's code)", "Particles", "Fires a signal", "Plays keyframes", "Sound" };

        // Where the clip is right now, 0..1; below 0 when it does not play
        float PlaysAt(Entity animated, const std::string& clip)
        {
            const AnimatorComponent& a = animated.Get<AnimatorComponent>();
            const auto heard = [&](const std::vector<AnimationPlayed>& list)
            {
                for (const AnimationPlayed& p : list) if (p.clip && p.clip->GetName() == clip) return p.span.InClip(p.span.to);
                return -1.0f;
            };
            if (const AnimationStatesComponent* s = animated.TryGet<AnimationStatesComponent>(); s && !s->states.empty())
                {
                const std::shared_ptr<AnimationStatePlayer>& player = animated.Runtime<AnimationStatesComponent>().player;
                return player ? heard(player->Moved()) : -1.0f;
            }
            if (a.clip < 0 || a.clip >= static_cast<int>(a.clips.size()) || !a.clips[a.clip] || a.clips[a.clip]->GetName() != clip) return -1.0f;
            const float duration = a.clips[a.clip]->GetDurationSeconds();
            return duration > 0.0f ? a.time / duration : -1.0f;
        }

        // Played over and over?
        bool Repeats(Entity animated, const std::string& clip)
        {
            if (const AnimationStatesComponent* s = animated.TryGet<AnimationStatesComponent>(); s && !s->states.empty())
                return std::ranges::any_of(s->states, [&](const AnimationState& state) { return state.loop && std::ranges::any_of(state.clips, [&](const AnimationMotion& m) { return m.clip == clip; }); });
            return animated.Get<AnimatorComponent>().mode == PlaybackMode::Loop;
        }

        template<typename T>
        void Targets(Scene& scene, Uuid& target, bool& changed)
        {
            for (const auto [id, component, name] : scene.Registry().view<T, NameComponent>().each())
            {
                const Uuid uuid = scene.GetUuid(scene.Wrap(id));
                ImGui::PushID(static_cast<int>(static_cast<uint32_t>(id)));
                if (ImGui::Selectable(name.name.empty() ? "(no name)" : name.name.c_str(), uuid == target)) { target = uuid; changed = true; }
                ImGui::PopID();
            }
        }
    }

    bool AnimationEventsView::Draw(EditorContext& ctx, Entity animated, const std::vector<std::string>& only)
    {
        AnimatorComponent& a = animated.Get<AnimatorComponent>();
        AnimationEventsComponent& events = animated.Get<AnimationEventsComponent>();
        if (const Uuid id = ctx.scene->GetUuid(animated); id != m_Entity)
        {
            m_Entity = id;
            m_Clip.clear(); m_NoFeet.clear(); m_Flashes.clear();
            m_Chosen = m_Held = -1;
        }
        std::vector<std::string> clips = only;
        if (clips.empty()) for (const auto& c : a.clips) if (c) clips.push_back(c->GetName());
        // events of a clip the model does not have (any more): they are kept and can be reached
        if (only.empty())
            for (const AnimationEvent& e : events.events)
                if (std::ranges::find(clips, e.clip) == clips.end()) clips.push_back(e.clip);
        if (clips.empty()) { PropertyGrid::Note("This model has no animations."); return false; }
        if (std::ranges::find(clips, m_Clip) == clips.end())     // to begin with the one that is seen
        {
            m_Clip = clips.front();
            for (const std::string& c : clips) if (PlaysAt(animated, c) >= 0.0f) { m_Clip = c; break; }
        }
        if (m_Chosen >= static_cast<int>(events.events.size()) || (m_Chosen >= 0 && events.events[m_Chosen].clip != m_Clip)) m_Chosen = -1;

        ImGui::PushID("animation events");
        const auto count = [&](const std::string& clip) { return std::ranges::count_if(events.events, [&](const AnimationEvent& e) { return e.clip == clip; }); };
        if (clips.size() > 1)
        {
            ImGui::SetNextItemWidth(-FLT_MIN);
            if (ImGui::BeginCombo("##clip", (AnimationSetup::Readable(m_Clip) + (AnimationSystem::FindClip(a, m_Clip) < 0 ? " (missing)" : "")).c_str(), ImGuiComboFlags_HeightLarge))
            {
                int i = 0;
                for (const std::string& c : clips)
                {
                    ImGui::PushID(i++);
                    const auto n = count(c);
                    if (ImGui::Selectable((AnimationSetup::Readable(c) + (n ? "  (" + std::to_string(n) + ")" : "")).c_str(), c == m_Clip)) { m_Clip = c; m_Chosen = -1; }
                    ImGui::PopID();
                }
                ImGui::EndCombo();
            }
        }
        const int index = AnimationSystem::FindClip(a, m_Clip);
        const float duration = index >= 0 ? a.clips[index]->GetDurationSeconds() : 0.0f;

        bool changed = Strip(ctx, animated, duration);
        const auto add = [&](float at, const std::string& name)
        {
            AnimationEvent e;
            e.clip = m_Clip; e.at = std::clamp(at, 0.0f, 1.0f); e.name = name;
            events.events.push_back(std::move(e));
        };
        if (ImGui::Button("Add an event"))
        {
            add((std::max)(PlaysAt(animated, m_Clip), 0.0f), "Event");
            m_Chosen = static_cast<int>(events.events.size()) - 1;
            changed = true;
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Where the animation is now. A double click on the strip puts one there.");
        if (index >= 0 && a.skeleton)
        {
            PropertyGrid::SameLineIfFits("Find the footsteps");
            if (ImGui::Button("Find the footsteps"))
            {
                const std::vector<float> falls = AnimationSetup::FootfallsOf(*a.clips[index], *a.skeleton, DirectX::XMLoadFloat4x4(&animated.Get<TransformComponent>().world), Repeats(animated, m_Clip));
                m_NoFeet = falls.empty() ? m_Clip : std::string();
                if (!falls.empty())
                {
                    // instead of the ones there are, and doing what those did
                    AnimationEvent like;
                    for (const AnimationEvent& e : events.events) if (e.name == kFootstep && (e.clip == m_Clip || like.does == AnimationEventDoes::Nothing)) like = e;
                    std::erase_if(events.events, [&](const AnimationEvent& e) { return e.clip == m_Clip && e.name == kFootstep; });
                    for (const float at : falls) { like.clip = m_Clip; like.name = kFootstep; like.at = at; events.events.push_back(like); }
                    m_Chosen = static_cast<int>(events.events.size() - falls.size());
                    changed = true;
                }
            }
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Puts a \"%s\" wherever a foot comes down, instead of those that are there", kFootstep);
        }
        if (m_NoFeet == m_Clip && !m_NoFeet.empty()) PropertyGrid::Note("No foot comes down in this one.");
        List(animated, duration);
        changed |= Details(ctx, animated, duration);
        ImGui::PopID();
        if (changed) ctx.MarkEdited();
        return changed;
    }

    bool AnimationEventsView::Strip(EditorContext& ctx, Entity animated, float duration)
    {
        (void)ctx;
        AnimationEventsComponent& events = animated.Get<AnimationEventsComponent>();
        AnimationEventsRuntime& run = animated.Runtime<AnimationEventsComponent>();
        const auto& colors = EditorTheme::Colors();
        const float scale = EditorTheme::Scale(), height = 40.0f * scale, margin = 7.0f * scale, reach = 6.0f * scale;
        const ImVec2 from = ImGui::GetCursorScreenPos();
        const ImVec2 size((std::max)(ImGui::GetContentRegionAvail().x, 40.0f * scale), height);
        const float left = from.x + margin, wide = size.x - margin * 2.0f, middle = from.y + height * 0.42f;
        const auto xOf = [&](float at) { return left + at * wide; };
        const auto partAt = [&](float x) { return std::clamp((x - left) / wide, 0.0f, 1.0f); };
        bool changed = false;

        ImGui::InvisibleButton("##strip", size);
        const bool over = ImGui::IsItemHovered(), active = ImGui::IsItemActive(), pressed = ImGui::IsItemActivated(), released = ImGui::IsItemDeactivated();
        const ImGuiID item = ImGui::GetItemID();
        const float mouse = ImGui::GetIO().MousePos.x;
        int under = -1;
        if (over && !active)
        {
            float nearest = reach;
            for (int i = 0; i < static_cast<int>(events.events.size()); ++i)
                if (events.events[i].clip == m_Clip)
                    if (const float d = std::fabs(xOf(events.events[i].at) - mouse); d <= nearest) { nearest = d; under = i; }
        }
        else if (pressed)
        {
            float nearest = reach;
            for (int i = 0; i < static_cast<int>(events.events.size()); ++i)
                if (events.events[i].clip == m_Clip)
                    if (const float d = std::fabs(xOf(events.events[i].at) - mouse); d <= nearest) { nearest = d; under = i; }
        }
        if (pressed)
        {
            if (under < 0 && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
            {
                AnimationEvent e;
                e.clip = m_Clip; e.at = partAt(mouse); e.name = "Event";
                events.events.push_back(std::move(e));
                under = static_cast<int>(events.events.size()) - 1;
                changed = true;
            }
            m_Chosen = under;
            m_Held = under >= 0 ? under : -2;
            m_HeldBy = under >= 0 ? xOf(events.events[under].at) - mouse : 0.0f;
        }
        if (active && m_Held >= 0 && m_Held < static_cast<int>(events.events.size()) && ImGui::GetIO().MouseDelta.x != 0.0f)
        {
            const float at = partAt(mouse + m_HeldBy);
            if (at != events.events[m_Held].at) { events.events[m_Held].at = at; changed = true; }
        }
        float held = -1.0f;
        if (active && m_Held != -1)
        {
            held = m_Held >= 0 && m_Held < static_cast<int>(events.events.size()) ? events.events[m_Held].at : partAt(mouse);
            run.lookClip = m_Clip;                    // the model is seen at that moment
            run.lookPart = held;
        }
        if (released || !active) m_Held = -1;
        if (m_Chosen >= 0 && ImGui::IsWindowFocused() && !ImGui::GetIO().WantTextInput && (over || ImGui::GetFocusID() == item) && ImGui::IsKeyPressed(ImGuiKey_Delete, false))
        {
            events.events.erase(events.events.begin() + m_Chosen);
            m_Chosen = -1; under = -1;
            m_Flashes.clear();
            changed = true;
        }

        // ---- drawn
        for (const AnimationHappened& h : run.happened) m_Flashes.push_back({ h.event, kFlash });
        for (Flash& f : m_Flashes) f.left -= ImGui::GetIO().DeltaTime;
        std::erase_if(m_Flashes, [](const Flash& f) { return f.left <= 0.0f; });
        ImDrawList* list = ImGui::GetWindowDrawList();
        list->AddRectFilled(from, ImVec2(from.x + size.x, from.y + size.y), ImGui::GetColorU32(ImGuiCol_FrameBg), 3.0f * scale);
        if (duration > 0.0f)
        {
            float every = 0.1f;                                  // seconds between two lines, so that their numbers have room
            for (const float next : { 0.25f, 0.5f, 1.0f, 2.0f, 5.0f, 10.0f, 30.0f, 60.0f, 300.0f }) if (every / duration * wide < 34.0f * scale) every = next;
            for (int i = 0; i * every <= duration * 1.0001f && i < 500; ++i)
            {
                const float x = xOf(i * every / duration);
                list->AddLine(ImVec2(x, from.y + size.y - 5.0f * scale), ImVec2(x, from.y + size.y), ImGui::GetColorU32(ImGuiCol_TextDisabled, 0.7f));
                char text[24];
                std::snprintf(text, sizeof text, "%.4g", i * every);
                const ImVec2 room = ImGui::CalcTextSize(text);
                if (x + room.x + 2.0f * scale < from.x + size.x) list->AddText(ImVec2(x + 2.0f * scale, from.y + size.y - room.y), ImGui::GetColorU32(ImGuiCol_TextDisabled, 0.8f), text);
            }
        }
        list->AddLine(ImVec2(left, middle), ImVec2(left + wide, middle), ImGui::GetColorU32(ImGuiCol_TextDisabled, 0.5f));
        if (const float now = held >= 0.0f ? held : PlaysAt(animated, m_Clip); now >= 0.0f)
            list->AddLine(ImVec2(xOf(now), from.y + 2.0f * scale), ImVec2(xOf(now), from.y + size.y - 2.0f * scale), ImGui::GetColorU32(colors.accent), 1.5f * scale);
        const auto mark = [&](int i)
        {
            const AnimationEvent& e = events.events[i];
            float lit = 0.0f;
            for (const Flash& f : m_Flashes) if (f.event == i) lit = (std::max)(lit, f.left / kFlash);
            const ImVec2 c(xOf(e.at), middle);
            const float r = (i == m_Chosen ? 6.0f : 5.0f) * scale * (1.0f + 0.4f * lit);
            const ImVec4 color = ImLerp(e.does == AnimationEventDoes::Nothing ? colors.kindMesh : e.does == AnimationEventDoes::Particles ? colors.kindParticles : e.does == AnimationEventDoes::Signal ? colors.kindTrigger : colors.kindSky,
                                        ImVec4(1, 1, 1, 1), lit * 0.8f);
            list->AddNgonFilled(c, r, ImGui::GetColorU32(color), 4);
            if (i == m_Chosen || i == under) list->AddNgon(c, r + 1.5f * scale, ImGui::GetColorU32(ImGuiCol_Text), 4, 1.5f * scale);
        };
        list->PushClipRect(from, ImVec2(from.x + size.x, from.y + size.y), true);
        for (int i = 0; i < static_cast<int>(events.events.size()); ++i) if (events.events[i].clip == m_Clip && i != m_Chosen) mark(i);
        if (m_Chosen >= 0) mark(m_Chosen);
        list->PopClipRect();
        if (under >= 0 && over && !active)
        {
            ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
            ImGui::SetTooltip("%s at %.2f s", events.events[under].name.c_str(), events.events[under].at * duration);
        }
        else if (active) ImGui::SetTooltip("%.2f s", held * duration);
        return changed;
    }

    void AnimationEventsView::List(Entity animated, float duration)
    {
        const AnimationEventsComponent& events = animated.Get<AnimationEventsComponent>();
        std::vector<int> here;
        for (int i = 0; i < static_cast<int>(events.events.size()); ++i) if (events.events[i].clip == m_Clip) here.push_back(i);
        if (here.size() < 2) return;                             // (one mark is easily found)
        std::ranges::stable_sort(here, {}, [&](int i) { return events.events[i].at; });
        const float rows = static_cast<float>((std::min)(here.size(), static_cast<size_t>(6)));
        if (!ImGui::BeginListBox("##events", ImVec2(-FLT_MIN, rows * ImGui::GetTextLineHeightWithSpacing() + ImGui::GetStyle().FramePadding.y * 2.0f))) return;
        for (const int i : here)
        {
            const AnimationEvent& e = events.events[i];
            char text[160];
            if (duration > 0.0f) std::snprintf(text, sizeof text, "%.2f s   %s", e.at * duration, e.name.c_str());
            else                 std::snprintf(text, sizeof text, "%.0f %%   %s", e.at * 100.0f, e.name.c_str());
            ImGui::PushID(i);
            if (ImGui::Selectable(text, i == m_Chosen)) m_Chosen = i;
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", kDoes[static_cast<int>(e.does)]);
            ImGui::PopID();
        }
        ImGui::EndListBox();
    }

    bool AnimationEventsView::Details(EditorContext& ctx, Entity animated, float duration)
    {
        AnimationEventsComponent& events = animated.Get<AnimationEventsComponent>();
        AnimationEventsRuntime& run = animated.Runtime<AnimationEventsComponent>();
        if (m_Chosen < 0)
        {
            const bool any = std::ranges::any_of(events.events, [&](const AnimationEvent& e) { return e.clip == m_Clip; });
            PropertyGrid::Note(any ? "Click a mark to change it. Drag along the strip to see the model at that moment." : "Nothing happens in this one yet. Drag along the strip to see the model at a moment, double click for an event there.");
            return false;
        }
        Scene& scene = *ctx.scene;
        AnimationEvent& e = events.events[m_Chosen];
        bool changed = false;
        ImGui::PushID(m_Chosen);
        if (PropertyGrid::Begin("event"))
        {
            PropertyGrid::Label("Name", "What a game's code asks for: AnimationEvents::Happened(events, \"...\"). Several may have the same.");
            char name[96];
            std::snprintf(name, sizeof name, "%s", e.name.c_str());
            ImGui::SetNextItemWidth(-FLT_MIN);
            if (ImGui::InputText("##name", name, sizeof name)) e.name = name;
            if (duration > 0.0f)
            {
                float seconds = e.at * duration;
                if (PropertyGrid::Slider("At", seconds, 0.0f, duration, "%.3f s")) e.at = std::clamp(seconds / duration, 0.0f, 1.0f);
                if (ImGui::IsItemActive()) { run.lookClip = m_Clip; run.lookPart = e.at; }
            }
            int does = static_cast<int>(e.does);
            if (PropertyGrid::Combo("Does", does, kDoes, IM_ARRAYSIZE(kDoes))) { e.does = static_cast<AnimationEventDoes>(does); e.target = Uuid(); changed = true; }
            if (e.does != AnimationEventDoes::Nothing)
            {
                const Entity named = e.target ? scene.FindByUuid(e.target) : Entity();
                const Entity found = AnimationEventDoing::TargetOf(scene, animated, e);
                const auto nameOf = [&](Entity x) { const NameComponent* n = x.IsValid() ? scene.Registry().try_get<NameComponent>(x.Id()) : nullptr; return n && !n->name.empty() ? n->name : std::string("(no name)"); };
                const std::string text = e.target ? (named.IsValid() ? nameOf(named) : "(missing)") : found.IsValid() ? "Its own: " + nameOf(found) : "Its own: none";
                PropertyGrid::Label("Whose", "Its own: the first there is on this model or below it, or on its character. A copy of the character then uses its own, too.");
                ImGui::SetNextItemWidth(-FLT_MIN);
                if (ImGui::BeginCombo("##whose", text.c_str()))
                {
                    if (ImGui::Selectable("Its own", !e.target)) { e.target = Uuid(); changed = true; }
                    if (e.does == AnimationEventDoes::Particles)      Targets<ParticleEmitterComponent>(scene, e.target, changed);
                    else if (e.does == AnimationEventDoes::Signal)    Targets<AnimationStatesComponent>(scene, e.target, changed);
                    else if (e.does == AnimationEventDoes::Sound)     Targets<SoundComponent>(scene, e.target, changed);
                    else                                              Targets<KeyframesComponent>(scene, e.target, changed);
                    ImGui::EndCombo();
                }
                if (e.does == AnimationEventDoes::Particles)
                {
                    float amount = static_cast<float>(e.amount);
                    if (PropertyGrid::Float("How many", amount, 0.2f, 0.0f, static_cast<float>(AnimationEvent::kMostParticles), "%.0f")) e.amount = static_cast<int>(std::lround(amount));
                }
                if (e.does == AnimationEventDoes::Sound && found.IsValid()) SoundField::Files(ctx, scene.Registry().get<SoundComponent>(found.Id()));
                if (e.does == AnimationEventDoes::Signal)
                {
                    PropertyGrid::Label("Signal");
                    ImGui::SetNextItemWidth(-FLT_MIN);
                    const AnimationStatesComponent* s = found.IsValid() ? scene.Registry().try_get<AnimationStatesComponent>(found.Id()) : nullptr;
                    const auto isSignal = [](const AnimationValue& v) { return v.kind == AnimationValueKind::Signal; };
                    const AnimationValue* v = s ? AnimationStates::FindValue(*s, e.signal) : nullptr;
                    if (ImGui::BeginCombo("##signal", e.signal.empty() ? "Choose a signal" : v && isSignal(*v) ? e.signal.c_str() : (e.signal + " (missing)").c_str()))
                    {
                        if (s) for (const AnimationValue& x : s->values) if (isSignal(x) && ImGui::Selectable(x.name.c_str(), x.name == e.signal)) { e.signal = x.name; changed = true; }
                        if (!s || std::ranges::none_of(s->values, isSignal)) ImGui::TextDisabled("There are no signals");
                        ImGui::EndCombo();
                    }
                }
            }
            PropertyGrid::End();
        }
        if (e.does != AnimationEventDoes::Nothing)
        {
            if (AnimationEventDoing::TargetOf(scene, animated, e).IsValid())
            {
                if (e.does == AnimationEventDoes::Particles || e.does == AnimationEventDoes::Signal)
                {
                    if (ImGui::Button("Try it")) AnimationEventDoing::Do(scene, animated, e);
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Now, here in the editor. By itself it happens only while the game runs.");
                    PropertyGrid::SameLineIfFits("Remove it");
                }
            }
            else if (e.does == AnimationEventDoes::Particles)
            {
                if (ImGui::Button("Give it dust"))
                {
                    SceneEditing::CreateParticleEmitter(scene, SceneEditing::EmitterPreset::Dust, animated);
                    e.target = Uuid();
                    changed = true;
                }
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Puts a Particle emitter at its feet that gives off dust only when an event asks for it");
                PropertyGrid::SameLineIfFits("Remove it");
            }
            else if (e.does == AnimationEventDoes::Sound)
            {
                if (ImGui::Button("Give it a sound"))
                {
                    SoundCreation::Create(scene, SoundCreation::Kind::WhenAsked, animated);
                    e.target = Uuid();
                    changed = true;
                }
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Puts a Sound at its feet that is heard only when an event asks for it");
                PropertyGrid::SameLineIfFits("Remove it");
            }
            else PropertyGrid::Note(e.does == AnimationEventDoes::Signal ? "There are no Animation states to fire it in." : "There are no Keyframes on it: choose whose.");
        }
        const bool remove = ImGui::Button("Remove it");
        if (!e.name.empty() && std::ranges::count_if(events.events, [&](const AnimationEvent& x) { return x.name == e.name; }) > 1)
        {
            // four hooves, one kind of dust
            if (ImGui::Button("All of this name do the same"))
            {
                for (AnimationEvent& x : events.events) if (x.name == e.name) { x.does = e.does; x.target = e.target; x.signal = e.signal; x.amount = e.amount; }
                changed = true;
            }
        }
        ImGui::PopID();
        if (remove)
        {
            events.events.erase(events.events.begin() + m_Chosen);
            m_Chosen = -1;
            m_Flashes.clear();
            changed = true;
        }
        return changed;
    }
}
