// The Animation window and the sheet it draws on (Editor/src/editor/AnimationStatesPanel.h, NodeCanvas.h): real ImGui frames with no window and
// no GPU, driven with the mouse. "--look <folder>" also writes pictures of it (drawn by a small rasteriser of its own): the one thing a check
// cannot say is whether it looks right.
#include "UiPicture.h"
#include "editor/AnimationStatesPanel.h"
#include "editor/EditorContext.h"
#include "editor/EditorTheme.h"
#include "game/BuiltinComponents.h"
#include "input/InputActions.h"
#include "scene/AnimationSystem.h"
#include "scene/Components.h"
#include "scene/LinkedCopies.h"
#include "scene/animation/AnimationSetup.h"
#include "scene/animation/AnimationStatePlayer.h"
#include "scene/TransformSystem.h"
#include "imgui.h"
#include "imgui_internal.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

using namespace DXEngine;

static int g_failed = 0;
#define CHECK(cond) do { if (!(cond)) { std::printf("  FAILED line %d: %s\n", __LINE__, #cond); ++g_failed; } } while (0)

static std::string g_look;

// ------------------------------------------------------------------ somebody who can stand, walk, run and jump
static std::shared_ptr<AnimationClip> Clip(const char* name, float seconds)
{
    auto clip = std::make_shared<AnimationClip>(name, seconds * 30.0f);
    Keyframe a, b;
    b.TimeStamp = seconds * 30.0f;
    clip->AddBoneAnimation("root", { a, b });
    return clip;
}

struct Bench
{
    Scene scene;
    EditorContext ctx;
    AnimationStatesPanel panel;
    Entity player, model;
    bool open = true;
    float width = 1240.0f, height = 420.0f;

    Bench()
    {
        ImGui::CreateContext();
        ImGuiIO& io = ImGui::GetIO();
        io.IniFilename = nullptr;
        io.DisplaySize = ImVec2(1280, 460);
        io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
        io.DeltaTime = 1.0f / 60.0f;
        io.Fonts->AddFontDefault();
        EditorTheme::Apply(1.0f);
        ctx.scene = &scene;
        player = scene.CreateEntity("Player");
        model = scene.CreateEntity("Model", player);
        AnimatorComponent& a = model.Add<AnimatorComponent>();
        a.skeleton = std::make_shared<Skeleton>();
        Bone root; root.Name = "root";
        a.skeleton->AddBone(root);
        for (const char* name : { "Armature|Idle", "Armature|Walk", "Armature|Run", "Armature|Jump", "Armature|Falling", "Armature|Jump_Land" }) a.clips.push_back(Clip(name, 1.0f));
        TransformSystem::Update(scene);
        ctx.selection.Set(player);
        Draw(3);
    }
    ~Bench() { ImGui::DestroyContext(); }

    AnimationStatesComponent& States() { return model.Get<AnimationStatesComponent>(); }
    void Draw(int times = 1)
    {
        for (int i = 0; i < times; ++i)
        {
            ImGui::NewFrame();
            ImGui::SetNextWindowPos(ImVec2(20, 20));
            ImGui::SetNextWindowSize(ImVec2(width, height));
            panel.OnImGui(ctx, &open);
            ImGui::Render();
            ServiceTextures();
        }
    }
    void Play(int frames = 1) { for (int i = 0; i < frames; ++i) { AnimationSystem::Update(scene, 1.0f / 60.0f); Draw(); } }

    void Move(ImVec2 p) { ImGui::GetIO().AddMousePosEvent(p.x, p.y); Draw(2); }
    void Press(ImVec2 p, int button = 0) { Move(p); ImGui::GetIO().AddMouseButtonEvent(button, true); Draw(); ImGui::GetIO().AddMouseButtonEvent(button, false); Draw(2); }
    void Drag(ImVec2 a, ImVec2 b, int button = 0)
    {
        Move(a);
        ImGui::GetIO().AddMouseButtonEvent(button, true); Draw();
        for (int i = 1; i <= 8; ++i) { ImGui::GetIO().AddMousePosEvent(a.x + (b.x - a.x) * i / 8.0f, a.y + (b.y - a.y) * i / 8.0f); Draw(); }
        ImGui::GetIO().AddMouseButtonEvent(button, false); Draw(2);
    }
    // The window's name field for a state, which is at the top of the right side
    void ClickName() { Press(ImVec2(20.0f + width - 150.0f, 65.0f)); }
    void Type(const char* text)
    {
        ImGui::GetIO().AddKeyEvent(ImGuiMod_Ctrl, true); ImGui::GetIO().AddKeyEvent(ImGuiKey_A, true); Draw(2);
        ImGui::GetIO().AddKeyEvent(ImGuiKey_A, false); ImGui::GetIO().AddKeyEvent(ImGuiMod_Ctrl, false); Draw(2);
        ImGui::GetIO().AddInputCharactersUTF8(text); Draw(4);
    }
    void Key(ImGuiKey key) { ImGui::GetIO().AddKeyEvent(key, true); Draw(); ImGui::GetIO().AddKeyEvent(key, false); Draw(2); }

    ImVec2 At(const char* state)
    {
        const AnimationState* s = AnimationStates::FindState(States(), state);
        return s ? panel.Canvas().ToScreen(ImVec2(s->place.x, s->place.y)) : ImVec2(-1, -1);
    }
    ImVec2 Knob(const char* state)          // the box is as wide as its text: found by where the mouse shows its hint
    {
        const ImVec2 c = At(state);
        for (float x = c.x + 20.0f; x < c.x + 260.0f; x += 3.0f)
        {
            Move(ImVec2(x, c.y));
            for (int i = 0; i < 1; ++i)
                if (const ImGuiID id = ImGui::GetCurrentContext()->HoveredId; id && id != m_Box) { if (m_Box) { const ImVec2 at(x + 3.0f, c.y); m_Box = 0; return at; } m_Box = id; }
        }
        m_Box = 0;
        return ImVec2(-1, -1);
    }
    ImGuiID m_Box = 0;

    // Presses the item with this label somewhere in a window or popup: found by where the mouse is over it.
    bool Click(const char* label, const char* window)
    {
        Draw();
        for (ImGuiWindow* w : ImGui::GetCurrentContext()->Windows)
        {
            if (!w->Active || !w->WasActive || !std::strstr(w->Name, window)) continue;
            for (float y = w->Pos.y + 3.0f; y < w->Pos.y + w->Size.y; y += 6.0f)
                for (float x = w->Pos.x + 8.0f; x < w->Pos.x + w->Size.x; x += 14.0f)
                {
                    ImGui::GetIO().AddMousePosEvent(x, y);
                    Draw();
                    const ImGuiID over = ImGui::GetCurrentContext()->HoveredId ? ImGui::GetCurrentContext()->HoveredId : ImGui::GetCurrentContext()->HoveredIdPreviousFrame;
                    if (!over) continue;
                    for (const ImGuiID scope : { w->ID, m_Scope }) if (scope && over == ImHashStr(label, 0, scope)) { Press(ImVec2(x, y)); return true; }
                }
        }
        return false;
    }
    ImGuiID m_Scope = 0;
};

static bool Has(const AnimationStatesComponent& s, const char* from, const char* to)
{
    return std::any_of(s.transitions.begin(), s.transitions.end(), [&](const AnimationTransition& t) { return t.from == from && t.to == to; });
}

static void SettingUp()
{
    Bench b;
    CHECK(AnimationStatesPanel::AnimatedOf(b.scene, b.player) == b.model);           // the character is selected: its model has the Animator
    CHECK(AnimationStatesPanel::AnimatedOf(b.scene, b.model) == b.model);
    CHECK(!AnimationStatesPanel::AnimatedOf(b.scene, b.scene.CreateEntity("Rock")).IsValid());
    b.ctx.editsPending = false;
    CHECK(b.Click("Set up from its animations", "Animation"));
    CHECK(b.ctx.editsPending && b.model.Has<AnimationStatesComponent>() && b.States().states.size() == 4);
    CHECK(AnimationStates::Problems(b.States(), b.model.Get<AnimatorComponent>().clips).empty());
    b.Play(3);
    CHECK(AnimationStates::Current(b.model) == "Move");
    if (!g_look.empty()) { b.Press(b.At("Move")); b.Move(ImVec2(5, 5)); Picture(g_look + "/anim_state.ppm"); }
}

static void TheGraph()
{
    Bench b;
    AnimationStatesPanel::SetUp(b.scene, b.model);
    b.Draw(4);
    // a click chooses, and is no edit
    b.ctx.editsPending = false;
    b.Press(b.At("Fall"));
    CHECK(b.panel.State() == "Fall" && !b.ctx.editsPending);
    // a right click: the menu of what is under the mouse
    b.Press(b.At("Jump"), 1);
    CHECK(b.panel.State() == "Jump" && b.Click("Start here", "##Popup") && b.States().start == "Jump");
    b.Press(ImVec2(b.At("Move").x, 415.0f), 1);
    CHECK(!b.Click("Start here", "##Popup") && b.Click("Empty", "##Popup") && b.States().states.size() == 5);
    AnimationStates::RemoveState(b.States(), "State");
    b.States().start = "Move";
    b.Draw(2);
    // a drag moves the box as far as the mouse went, and is one
    const DirectX::XMFLOAT2 was = AnimationStates::FindState(b.States(), "Fall")->place;
    const float zoom = b.panel.Canvas().Zoom();
    const ImVec2 at = b.At("Fall");
    b.Drag(at, ImVec2(at.x + 40.0f, at.y + 20.0f));
    const DirectX::XMFLOAT2 is = AnimationStates::FindState(b.States(), "Fall")->place;
    CHECK(std::fabs(is.x - was.x - 40.0f / zoom) < 1.0f && std::fabs(is.y - was.y - 20.0f / zoom) < 1.0f && b.ctx.editsPending);
    CHECK(std::fabs(b.At("Fall").x - at.x - 40.0f) < 1.5f);
    // the sheet: dragged on an empty place, and zoomed about the mouse
    const ImVec2 empty(b.At("Move").x, 415.0f);
    const ImVec2 before = b.At("Move");
    b.ctx.editsPending = false;
    b.Drag(empty, ImVec2(empty.x + 30.0f, empty.y - 10.0f), 2);
    CHECK(std::fabs(b.At("Move").x - before.x - 30.0f) < 1.5f && std::fabs(b.At("Move").y - before.y + 10.0f) < 1.5f);
    const ImVec2 mouse = b.At("Move");
    b.Move(mouse);
    ImGui::GetIO().AddMouseWheelEvent(0.0f, 2.0f);
    b.Draw(2);
    CHECK(b.panel.Canvas().Zoom() > zoom * 1.1f && std::fabs(b.At("Move").x - mouse.x) < 1.0f && std::fabs(b.At("Move").y - mouse.y) < 1.0f);
    CHECK(!b.ctx.editsPending);                                                       // looking around changes nothing
}

static void Arrows()
{
    Bench b;
    AnimationStatesPanel::SetUp(b.scene, b.model);
    b.Draw(4);
    AnimationStatesComponent& s = b.States();
    CHECK(!Has(s, "Move", "Land"));
    b.ctx.editsPending = false;
    const ImVec2 knob = b.Knob("Move");
    CHECK(knob.x > 0.0f);
    b.Drag(knob, b.At("Land"));
    CHECK(Has(s, "Move", "Land") && b.panel.HasArrow() && b.panel.ArrowFrom() == "Move" && b.panel.ArrowTo() == "Land" && b.ctx.editsPending);
    CHECK(AnimationStates::Problems(s, b.model.Get<AnimatorComponent>().clips).size() == 1);      // it needs a condition first
    if (!g_look.empty()) { b.Move(ImVec2(5, 5)); Picture(g_look + "/anim_new_arrow.ppm"); }
    // Delete takes the arrow away
    b.Key(ImGuiKey_Delete);
    CHECK(!Has(s, "Move", "Land") && !b.panel.HasArrow());
    // a click on an arrow, in the middle between two boxes that nothing else lies between
    s.transitions.clear();
    AnimationTransition t; t.from = "Move"; t.to = "Jump"; t.conditions.push_back({ "Speed", AnimationTest::Above, 1.0f });
    s.transitions.push_back(t);
    b.Draw(2);
    const ImVec2 a = b.At("Move"), c = b.At("Jump");
    b.Press(ImVec2((a.x + c.x) * 0.5f, (a.y + c.y) * 0.5f));
    CHECK(b.panel.HasArrow() && b.panel.ArrowTo() == "Jump");
    if (!g_look.empty()) { b.Move(ImVec2(5, 5)); Picture(g_look + "/anim_arrow.ppm"); }
    // let go over nothing: a new state is asked for
    b.Drag(b.Knob("Move"), ImVec2(b.At("Move").x, 410.0f));
    CHECK(ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel));
    CHECK(b.Click("Empty", "##Popup") && AnimationStates::FindState(s, "State") && Has(s, "Move", "State"));
    // Delete takes a state away with its arrows
    b.panel.ChooseState("State");
    b.Press(b.At("State"));
    b.Key(ImGuiKey_Delete);
    CHECK(!AnimationStates::FindState(s, "State") && !Has(s, "Move", "State") && AnimationStates::FindState(s, "Move"));
}

static void TryingIt()
{
    Bench b;
    AnimationStatesPanel::SetUp(b.scene, b.model);
    b.Play(4);
    // a value moved here changes what plays, not the scene
    b.ctx.editsPending = false;
    CHECK(AnimationStates::SetYesNo(b.model, "On the ground", false) && AnimationStates::SetNumber(b.model, "In the air", 1.0f));
    b.Play(6);
    CHECK(AnimationStates::Current(b.model) == "Fall" && b.model.Runtime<AnimationStatesComponent>().player->IsBlending());
    if (!g_look.empty()) Picture(g_look + "/anim_blend.ppm");
    // a double click plays a state whatever the rules say
    b.States().transitions.clear();
    b.Play(60);
    const ImVec2 at = b.At("Land");
    b.Move(at);
    for (int i = 0; i < 30; ++i) b.Draw();
    for (int i = 0; i < 2; ++i) { ImGui::GetIO().AddMouseButtonEvent(0, true); b.Draw(); ImGui::GetIO().AddMouseButtonEvent(0, false); b.Draw(); }
    b.Play(2);
    CHECK(AnimationStates::Current(b.model) == "Land" && !b.ctx.editsPending);
    AnimationStatesPanel::Show();
    CHECK(AnimationStatesPanel::TakeShowRequest() && !AnimationStatesPanel::TakeShowRequest());
}

// A name belongs to the state it was typed for, however the typing ends
static void Names()
{
    for (int how = 0; how < 4; ++how)
    {
        Bench b;
        AnimationStatesPanel::SetUp(b.scene, b.model);
        b.Draw(4);
        const Entity other = b.scene.CreateEntity("Other");
        b.Press(b.At("Fall"));
        CHECK(b.panel.State() == "Fall");
        b.ClickName();
        b.Type("Tumble");
        CHECK(AnimationStates::FindState(b.States(), "Fall") && !AnimationStates::FindState(b.States(), "Tumble"));       // not letter by letter
        b.ctx.editsPending = false;
        if (how == 0) { b.Key(ImGuiKey_Enter); CHECK(b.panel.State() == "Tumble"); }
        if (how == 1) { b.Press(b.At("Land")); CHECK(b.panel.State() == "Land"); }
        if (how == 2) { b.ctx.selection.Set(other); b.Draw(3); b.ctx.selection.Set(b.player); b.Draw(4); }
        if (how == 3) { b.Key(ImGuiKey_Escape); CHECK(AnimationStates::FindState(b.States(), "Fall")); continue; }
        CHECK(AnimationStates::FindState(b.States(), "Tumble") && !AnimationStates::FindState(b.States(), "Fall") && AnimationStates::FindState(b.States(), "Land"));
        CHECK(Has(b.States(), "Move", "Tumble") && b.ctx.editsPending);
        b.Press(b.At("Jump"));
        b.ClickName();
        b.Press(b.At("Move"));
        CHECK(AnimationStates::FindState(b.States(), "Jump") && AnimationStates::FindState(b.States(), "Move"));          // nothing is left over
    }
}

// The name is still being typed when the mouse takes the next thing up: that is done all the same, with the new name
static void NamesInTheMiddle()
{
    const auto typed = [](Bench& b)
    {
        AnimationStatesPanel::SetUp(b.scene, b.model);
        b.Draw(4);
        b.Press(b.At("Fall"));
        b.ClickName();
        b.Type("Tumble");
    };
    {
        Bench b; typed(b);
        const ImVec2 at = b.At("Fall");
        b.Drag(at, ImVec2(at.x, at.y + 50.0f));                  // the box itself
        CHECK(std::fabs(b.At("Tumble").y - at.y - 50.0f) < 1.5f);
    }
    {
        Bench b; typed(b);
        CHECK(!Has(b.States(), "Fall", "Jump"));
        b.Drag(b.Knob("Fall"), b.At("Jump"));                    // an arrow from it
        CHECK(Has(b.States(), "Tumble", "Jump") && b.panel.ArrowFrom() == "Tumble");
    }
    {
        Bench b; typed(b);
        b.Press(b.At("Fall"), 1);                                // its menu
        b.Draw(2);
        CHECK(AnimationStates::FindState(b.States(), "Tumble") && b.panel.State() == "Tumble");
        CHECK(b.Click("Delete", "##Popup") && !AnimationStates::FindState(b.States(), "Tumble"));
    }
}

// Two boxes over each other: the one on top is meant. Another character's graph: it is looked for where it is.
static void WhatIsOnTop()
{
    Bench b;
    AnimationStatesPanel::SetUp(b.scene, b.model);
    b.Draw(4);
    AnimationStates::FindState(b.States(), "Land")->place = AnimationStates::FindState(b.States(), "Move")->place;       // Land is drawn after Move
    b.Draw(2);
    b.Press(b.At("Land"));
    CHECK(b.panel.State() == "Land");
    const ImVec2 at = b.At("Land");
    b.Drag(at, ImVec2(at.x + 60.0f, at.y + 80.0f));
    CHECK(std::fabs(b.At("Move").x - at.x) < 0.5f && std::fabs(b.At("Land").x - at.x - 60.0f) < 1.0f);

    Entity far_ = b.scene.CreateEntity("Far");
    far_.Add<AnimatorComponent>(b.model.Get<AnimatorComponent>());
    AnimationStatesPanel::SetUp(b.scene, far_);
    for (AnimationState& s : far_.Get<AnimationStatesComponent>().states) s.place.x += 5000.0f;
    b.ctx.selection.Set(far_);
    b.Draw(4);
    const auto& states = far_.Get<AnimationStatesComponent>().states;
    for (const AnimationState& s : states)
    {
        const ImVec2 p = b.panel.Canvas().ToScreen(ImVec2(s.place.x, s.place.y));
        CHECK(p.x > 280.0f && p.x < 960.0f && p.y > 40.0f && p.y < 440.0f);
    }
    // set up over an Animator whose one clip had played to its end: it goes on
    far_.Get<AnimatorComponent>().playing = false;
    AnimationStatesPanel::SetUp(b.scene, far_);
    CHECK(far_.Get<AnimatorComponent>().playing);
}

// The character is selected, its model has the graph, and there is a linked copy of both: a number that is dragged reaches the copy too
static void LinkedCopiesFollow()
{
    Bench b;
    AnimationStatesPanel::SetUp(b.scene, b.model);
    Entity twin = b.scene.CreateEntity("Twin model");
    LinkedCopies::Link(b.scene, b.model, twin);
    CHECK(twin.Has<AnimationStatesComponent>());
    const auto blends = [](Entity e) { std::vector<float> out; for (const AnimationTransition& t : e.Get<AnimationStatesComponent>().transitions) out.push_back(t.seconds); return out; };
    const std::vector<float> was = blends(b.model);
    CHECK(blends(twin) == was);
    b.panel.ChooseArrow("Move", "Jump");
    b.Draw(3);
    for (float y = 60.0f; y < 430.0f && blends(b.model) == was; y += 8.0f) b.Drag(ImVec2(1130.0f, y), ImVec2(1180.0f, y));     // the length of the blend is one of the rows
    CHECK(blends(b.model) != was && blends(twin) == blends(b.model));

    // a checkbox (ImGui has let go of the mouse by the time that changes)
    b.panel.ChooseState("Fall");
    b.Draw(3);
    const auto repeats = [](Entity e) { return AnimationStates::FindState(e.Get<AnimationStatesComponent>(), "Fall")->loop; };
    const bool loop = repeats(b.model);
    for (float y = 226.0f; y < 430.0f && repeats(b.model) == loop; y += 8.0f)
        for (float x = 1030.0f; x < 1100.0f && repeats(b.model) == loop; x += 10.0f) b.Press(ImVec2(x, y));
    CHECK(repeats(b.model) != loop && repeats(twin) == repeats(b.model));

    // both are selected, the other one first: the editor passes the change on from that one, which must have it by then
    b.ctx.selection.Set(twin);
    b.ctx.selection.Add(b.model);
    b.Draw(4);
    const ImVec2 at = b.At("Land");
    b.Drag(at, ImVec2(at.x + 40.0f, at.y));
    LinkedCopies::SyncFrom(b.scene, b.ctx.selection.All());
    CHECK(std::fabs(b.At("Land").x - at.x - 40.0f) < 1.5f);
}

// Every view of it for every kind of thing, whole and damaged, small and large: ImGui's own assertions are the test.
static void Everything()
{
    Bench b;
    AnimationStatesPanel::SetUp(b.scene, b.model);
    AnimationStatesComponent& s = b.States();
    AnimationStates::AddValue(s, "Hit", AnimationValueKind::Signal);
    AnimationStates::AddValue(s, "Near", AnimationValueKind::YesNo).source = AnimationSource::InTrigger;
    AnimationState& odd = AnimationStates::AddState(s, "Odd");
    odd.clips = { { "gone", 0.0f }, { "Armature|Walk", 1.0f } };
    odd.blendBy = "no such value";
    AnimationTransition any; any.to = "Odd"; any.restarts = true; any.conditions = { { "Hit", AnimationTest::Fired }, { "gone", AnimationTest::Is } };
    s.transitions.push_back(any);
    s.transitions.push_back(any);
    AnimationTransition self; self.from = "Odd"; self.to = "Odd"; self.moment = AnimationMoment::AtPoint;
    s.transitions.push_back(self);
    b.panel.ChooseState("");
    b.Play(3);
    if (!g_look.empty()) Picture(g_look + "/anim_problems.ppm");
    for (const float size : { 1240.0f, 420.0f, 90.0f })
    {
        b.width = size;
        for (const AnimationState& state : std::vector<AnimationState>(s.states)) { b.panel.ChooseState(state.name); b.Play(2); }
        for (const AnimationTransition& t : std::vector<AnimationTransition>(s.transitions)) { b.panel.ChooseArrow(t.from, t.to); b.Play(2); }
    }
    b.width = 1240.0f;
    b.panel.ChooseState("gone"); b.Draw(2);
    CHECK(b.panel.State().empty());
    b.model.Get<AnimatorComponent>().clips.clear();                                   // the model lost its animations
    b.Play(2);
    b.model.Remove<AnimationStatesComponent>();
    b.Draw(2);
    b.scene.DestroyEntity(b.player);
    b.Draw(2);
    b.open = false;
    b.Draw(2);
}

static void OnAKey()
{
    // nothing is set up yet: one call makes all of it
    Bench b;
    b.model.Get<AnimatorComponent>().clips.push_back(Clip("Armature|Wave", 1.0f));
    b.model.Get<AnimatorComponent>().clips.push_back(Clip("Armature|Sword_Attack", 1.0f));
    b.player.Add<CharacterControllerComponent>();
    CHECK(AnimationStatesPanel::AddOnKey(b.scene, b.model, "no such clip").empty() && !b.model.Has<AnimationStatesComponent>());
    CHECK(AnimationStatesPanel::AddOnKey(b.scene, b.model, "Armature|Wave") == "Wave" && b.States().states.size() == 5);
    const InputActionsComponent* own = b.player.TryGet<InputActionsComponent>();                 // on the character, where its controller finds them, too
    CHECK(own && own->actions.size() == 1 && own->actions[0].name == "Wave" && own->actions[0].keys == std::vector<int>{ 'E' } && !b.model.Has<InputActionsComponent>());
    // a second time: nothing twice
    AnimationStatesPanel::AddOnKey(b.scene, b.model, "Armature|Wave");
    CHECK(b.States().states.size() == 5 && b.player.Get<InputActionsComponent>().actions.size() == 1);

    // with the mouse: the button when nothing is chosen, the kind, the animation
    b.Draw(4);
    b.ctx.editsPending = false;
    const ImGuiWindow* right = nullptr;
    for (const ImGuiWindow* w : ImGui::GetCurrentContext()->Windows) if (std::strstr(w->Name, "Details")) right = w;
    CHECK(right);
    if (!right) return;
    CHECK(b.Click("Play one on a key", "Details"));
    CHECK(b.Click("Once, when it is pressed", "##Popup"));
    if (!g_look.empty()) Picture(g_look + "/anim_key_menu.ppm");
    const int clip = 7;
    bool chosen = false;
    for (ImGuiWindow* w : ImGui::GetCurrentContext()->Windows)
        if (!chosen && w->Active && std::strstr(w->Name, "##Menu")) { b.m_Scope = ImHashData(&clip, sizeof clip, w->ID); chosen = b.Click("Sword Attack", "##Menu"); }
    CHECK(chosen && b.panel.State() == "Sword Attack" && b.ctx.editsPending);
    const InputAction* attack = InputActions::Find(b.player.TryGet<InputActionsComponent>(), "Sword Attack");
    CHECK(attack && attack->keys == std::vector<int>{ 1 });                                      // the left mouse button
    const AnimationState* made = AnimationStates::FindState(b.States(), "Sword Attack");
    CHECK(made && !made->loop && Has(b.States(), "", "Sword Attack") && Has(b.States(), "Sword Attack", "Move"));
    b.Play(3);
    b.Move(ImVec2(5, 5));
    if (!g_look.empty()) Picture(g_look + "/anim_key.ppm");

    // an action that has no key, or is gone: said, and nothing breaks
    b.player.Get<InputActionsComponent>().actions[0].keys.clear();
    std::erase_if(b.player.Get<InputActionsComponent>().actions, [](const InputAction& a) { return a.name == "Sword Attack"; });
    b.panel.ChooseState("");
    b.Play(3);
    if (!g_look.empty()) Picture(g_look + "/anim_key_missing.ppm");
    b.player.Remove<InputActionsComponent>();
    b.Play(3);
}

int main(int argc, char** argv)
{
    UseBuiltinComponents();
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    if (argc > 2 && std::strcmp(argv[1], "--look") == 0) g_look = argv[2];
    struct { const char* name; void (*run)(); } tests[] = {
        { "set up from the model's animations", SettingUp },
        { "the sheet: choose, move, look around", TheGraph },
        { "arrows: drawn, chosen, deleted, to a new state", Arrows },
        { "trying it changes nothing in the scene", TryingIt },
        { "a name goes to the state it was typed for", Names },
        { "a name still being typed", NamesInTheMiddle },
        { "boxes over each other, another graph", WhatIsOnTop },
        { "linked copies follow a field", LinkedCopiesFollow },
        { "an animation on a key", OnAKey },
        { "everything there is, whole and damaged", Everything },
    };
    for (const auto& t : tests)
    {
        const int before = g_failed;
        t.run();
        std::printf("%s  %s\n", g_failed == before ? "PASS" : "FAIL", t.name);
    }
    std::printf(g_failed ? "%d FAILED\n" : "All tests passed\n", g_failed);
    return g_failed ? 1 : 0;
}
