// The events of an animated model in the editor (Editor/src/editor/AnimationEventsView.h) and the two Inspector sections beside the Animator: real ImGui
// frames with no window and no GPU, driven with the mouse. "--look <folder>" also writes pictures of them.
#include "audio/SoundComponents.h"
#include "game/AnimationEventsSystem.h"
#include "UiPicture.h"
#include "editor/AnimationEventsView.h"
#include "editor/AnimationStatesPanel.h"
#include "editor/EditorContext.h"
#include "editor/EditorTheme.h"
#include "editor/inspector/ComponentEditor.h"
#include "game/BuiltinComponents.h"
#include "scene/AnimationSystem.h"
#include "scene/Components.h"
#include "scene/ParticleSystem.h"
#include "scene/TransformSystem.h"
#include "scene/animation/AnimationEvents.h"
#include "scene/animation/AnimationStatePlayer.h"
#include "scene/animation/RootMotion.h"
#include "imgui.h"
#include "imgui_internal.h"
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <functional>
#include <string>

using namespace DXEngine;
using namespace DirectX;

static int g_failed = 0;
#define CHECK(cond) do { if (!(cond)) { std::printf("  FAILED line %d: %s\n", __LINE__, #cond); ++g_failed; } } while (0)
static bool Near(float a, float b, float e) { return std::fabs(a - b) <= e; }
static std::string g_look;

// ------------------------------------------------------------------ somebody with two feet: a walk in place and a lunge of 2 m
static std::shared_ptr<Skeleton> TwoFeet()
{
    auto s = std::make_shared<Skeleton>();
    Bone hips; hips.Name = "hips"; s->AddBone(hips);
    for (const char* n : { "left", "right" }) { Bone foot; foot.Name = n; foot.ParentIndex = 0; s->AddBone(foot); }
    Bone head; head.Name = "head"; head.ParentIndex = 0; XMStoreFloat4x4(&head.LocalTransform, XMMatrixTranslation(0, 0.8f, 0)); s->AddBone(head);
    return s;
}
static std::shared_ptr<AnimationClip> Moves(const char* name, float seconds, float metres, bool steps)
{
    auto clip = std::make_shared<AnimationClip>(name, seconds * 30.0f);
    std::vector<Keyframe> body, feet[2];
    for (int k = 0; k <= 60; ++k)
    {
        const float t = k / 60.0f;
        Keyframe b; b.TimeStamp = t * seconds * 30.0f; b.Translation = { 0, 1, metres * t };
        body.push_back(b);
        for (int f = 0; f < 2; ++f)
        {
            const float p = std::fmod(t + 0.2f + 0.5f * f, 1.0f);           // the left lands at 0.8, the right at 0.3
            Keyframe q; q.TimeStamp = b.TimeStamp;
            q.Translation = !steps ? XMFLOAT3{ 0, -1, 0 } : p < 0.5f ? XMFLOAT3{ 0.1f, -1.0f, 0.35f - 1.4f * p } : XMFLOAT3{ 0.1f, -1.0f + 0.3f * std::sin((p - 0.5f) * XM_2PI), -0.35f + 1.4f * (p - 0.5f) };
            feet[f].push_back(q);
        }
    }
    clip->AddBoneAnimation("hips", body); clip->AddBoneAnimation("left", feet[0]); clip->AddBoneAnimation("right", feet[1]);
    return clip;
}

struct Bench
{
    Scene scene;
    EditorContext ctx;
    AnimationEventsView view;
    ComponentEditors editors = ComponentEditors::Default();
    Entity player, model;
    std::function<void()> draw;
    float width = 420.0f, height = 420.0f;

    Bench()
    {
        ImGui::CreateContext();
        ImGuiIO& io = ImGui::GetIO();
        io.IniFilename = nullptr;
        io.DisplaySize = ImVec2(480, 480);
        io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
        io.DeltaTime = 1.0f / 60.0f;
        io.Fonts->AddFontDefault();
        EditorTheme::Apply(1.0f);
        ctx.scene = &scene;
        player = scene.CreateEntity("Player");
        model = scene.CreateEntity("Model", player);
        AnimatorComponent& a = model.Add<AnimatorComponent>();
        a.skeleton = TwoFeet();
        a.clips = { Moves("Rig|Walk", 1.0f, 0.0f, true), Moves("Rig|Lunge", 1.0f, 2.0f, false) };
        model.Add<AnimationEventsComponent>();
        TransformSystem::Update(scene);
        ctx.selection.Set(model);
        draw = [this] { view.Draw(ctx, model); };
        Draw(3);
    }
    ~Bench() { ImGui::DestroyContext(); }

    std::vector<AnimationEvent>& Events() { return model.Get<AnimationEventsComponent>().events; }
    void Draw(int times = 1)
    {
        for (int i = 0; i < times; ++i)
        {
            ImGui::NewFrame();
            ImGui::SetNextWindowPos(ImVec2(20, 20));
            ImGui::SetNextWindowSize(ImVec2(width, height));
            ImGui::Begin("Bench");
            draw();
            ImGui::End();
            ImGui::Render();
            ServiceTextures();
        }
    }
    void Mouse(ImVec2 p) { ImGui::GetIO().AddMousePosEvent(p.x, p.y); Draw(2); }
    void Button(bool down) { ImGui::GetIO().AddMouseButtonEvent(0, down); Draw(); }
    void Press(ImVec2 p) { Mouse(p); Button(true); Button(false); Draw(); }
    void Rest() { ImGui::GetIO().DeltaTime = 1.0f; Draw(2); ImGui::GetIO().DeltaTime = 1.0f / 60.0f; }      // (the next press is no double click)
    void Key(ImGuiKey key) { ImGui::GetIO().AddKeyEvent(key, true); Draw(); ImGui::GetIO().AddKeyEvent(key, false); Draw(2); }

    // the strip: found by where the mouse is over it
    ImRect m_Strip;
    ImVec2 On(float at)
    {
        if (m_Strip.GetWidth() <= 0.0f)
        {
            ImGuiWindow* w = ImGui::FindWindowByName("Bench");
            const ImGuiID id = ImHashStr("##strip", 0, ImHashStr("animation events", 0, w->ID));
            float x0 = -1, x1 = -1, y0 = -1, y1 = -1;
            for (float y = w->Pos.y; y < w->Pos.y + 160 && y0 < 0; y += 4) { Mouse(ImVec2(w->Pos.x + 100, y)); if (ImGui::GetCurrentContext()->HoveredId == id) y0 = y; }
            for (float y = y0; y < y0 + 100; y += 1) { Mouse(ImVec2(w->Pos.x + 100, y)); if (ImGui::GetCurrentContext()->HoveredId == id) y1 = y; else break; }
            for (float x = w->Pos.x; x < w->Pos.x + w->Size.x; x += 1) { Mouse(ImVec2(x, y0 + 2)); if (ImGui::GetCurrentContext()->HoveredId == id) { if (x0 < 0) x0 = x; x1 = x + 1; } }
            m_Strip = ImRect(x0, y0, x1, y1);
        }
        const float margin = 7.0f;
        return ImVec2(m_Strip.Min.x + margin + at * (m_Strip.GetWidth() - 2 * margin), m_Strip.GetCenter().y);
    }
    // Presses the button with this label, wherever it is in the window
    bool Click(const char* label, ImGuiID scope = 0)
    {
        ImGuiWindow* w = ImGui::FindWindowByName("Bench");
        if (!scope) scope = ImHashStr("animation events", 0, w->ID);
        for (float y = w->Pos.y + 20; y < w->Pos.y + w->Size.y; y += 7)
            for (float x = w->Pos.x + 8; x < w->Pos.x + w->Size.x; x += 18)
            {
                Mouse(ImVec2(x, y));
                if (ImGui::GetCurrentContext()->HoveredId == ImHashStr(label, 0, scope)) { Press(ImVec2(x, y)); return true; }
            }
        return false;
    }
    float FootAt(int bone) { return model.Runtime<AnimatorComponent>().boneMatrices.at(bone)._34; }
};

static void TheStrip()
{
    Bench b;
    CHECK(b.view.Clip() == "Rig|Walk" && b.Events().empty() && !b.ctx.editsPending);
    // a click is no event, a double click is one, where it was
    b.Press(b.On(0.25f));
    CHECK(b.Events().empty() && !b.ctx.editsPending);
    b.Rest();
    b.Press(b.On(0.25f)); b.Press(b.On(0.25f));
    CHECK(b.Events().size() == 1 && Near(b.Events()[0].at, 0.25f, 0.01f) && b.Events()[0].clip == "Rig|Walk" && b.view.Chosen() == 0 && b.ctx.editsPending);
    b.Rest();
    // dragged: as far as the mouse goes, and it does not jump to it; meanwhile the model is seen at that moment
    b.ctx.editsPending = false;
    ImVec2 at = b.On(b.Events()[0].at);
    at.x += 3.0f;
    b.Mouse(at);
    b.Button(true);
    CHECK(Near(b.Events()[0].at, 0.25f, 0.01f) && !b.ctx.editsPending);
    const float by = (b.On(0.6f).x - b.On(0.25f).x);
    b.Mouse(ImVec2(at.x + by, at.y));
    CHECK(Near(b.Events()[0].at, 0.6f, 0.012f) && b.ctx.editsPending);
    const AnimationEventsRuntime& rt = b.model.Runtime<AnimationEventsComponent>();
    CHECK(rt.lookClip == "Rig|Walk" && Near(rt.lookPart, 0.6f, 0.012f));
    AnimationSystem::Update(b.scene, 1.0f / 60.0f);
    CHECK(b.model.Get<AnimatorComponent>().time == 0.0f && rt.lookPart < 0.0f);
    b.Mouse(ImVec2(b.On(0.0f).x - 200.0f, at.y));
    CHECK(b.Events()[0].at == 0.0f);                             // (no further than the clip)
    b.Mouse(b.On(0.5f));
    b.Button(false);
    b.Draw(2);
    CHECK(rt.lookPart >= 0.0f);                                  // (asked for in the last frame it was held)
    AnimationSystem::Update(b.scene, 1.0f / 60.0f);
    b.Draw(2);
    CHECK(rt.lookPart < 0.0f);                                   // let go: it plays on
    // the strip itself: only looking
    b.Rest();
    b.ctx.editsPending = false;
    b.Mouse(b.On(0.9f)); b.Button(true); b.Mouse(b.On(0.8f));
    CHECK(Near(rt.lookPart, 0.8f, 0.01f) && b.Events().size() == 1 && !b.ctx.editsPending && b.view.Chosen() == -1);
    b.Button(false);
    // taken out with the key, over the strip
    b.Rest();
    b.Press(b.On(b.Events()[0].at));
    CHECK(b.view.Chosen() == 0);
    b.Key(ImGuiKey_Delete);
    CHECK(b.Events().empty() && b.view.Chosen() == -1 && b.ctx.editsPending);
}

static void Footsteps()
{
    Bench b;
    CHECK(b.Click("Find the footsteps"));
    CHECK(b.Events().size() == 2 && b.Events()[0].name == "Footstep" && Near(b.Events()[0].at, 0.3f, 0.04f) && Near(b.Events()[1].at, 0.8f, 0.04f) && b.ctx.editsPending);
    b.Events()[0].does = b.Events()[1].does = AnimationEventDoes::Particles;
    b.Events()[1].amount = 33;
    AnimationEvent mine; mine.clip = "Rig|Walk"; mine.name = "Mine"; mine.at = 0.5f;
    b.Events().push_back(mine);
    b.Draw(2);
    CHECK(b.Click("Find the footsteps"));                        // again: instead of them, doing what they did; the others stay
    CHECK(b.Events().size() == 3 && b.Events()[0].name == "Mine" && b.Events()[2].does == AnimationEventDoes::Particles && b.Events()[2].amount == 33);
    // nobody to do it: an emitter of its own, which gives off nothing by itself
    const int chosen = b.view.Chosen();
    CHECK(chosen == 1);
    ImGuiWindow* w = ImGui::FindWindowByName("Bench");
    const ImGuiID events = ImHashStr("animation events", 0, w->ID), row = ImHashData(&chosen, sizeof chosen, events);
    if (!g_look.empty()) { b.Mouse(ImVec2(5, 5)); Picture(g_look + "/events_nobody.ppm"); }
    CHECK(b.Click("Give it dust", row));
    Entity dust = b.scene.FindByName("Dust");
    CHECK(dust.IsValid() && dust.Has<ParticleEmitterComponent>() && b.scene.GetParent(dust) == b.model);
    if (!dust.IsValid()) return;
    ParticleSystem::Update(b.scene, 0.5f);
    CHECK(ParticleSystem::AliveCount(dust.Runtime<ParticleEmitterComponent>()) == 0);
    b.Draw(2);
    b.ctx.editsPending = false;
    CHECK(b.Click("Try it", row));
    ParticleSystem::Update(b.scene, 0.05f);
    CHECK(ParticleSystem::AliveCount(dust.Runtime<ParticleEmitterComponent>()) == 33 && !b.ctx.editsPending);
    if (!g_look.empty()) { b.Mouse(ImVec2(5, 5)); Picture(g_look + "/events.ppm"); }
    // ... and a sound of its own, that waits to be asked for: not the one that is there from the start
    b.scene.CreateEntity("Breath", b.model).Add<SoundComponent>();
    b.Events()[1].does = AnimationEventDoes::Sound;
    b.Draw(2);
    CHECK(b.Click("Give it a sound", row));
    Entity steps = b.scene.FindByName("Footsteps");
    CHECK(steps.IsValid() && steps.Has<SoundComponent>() && steps.Get<SoundComponent>().plays == SoundPlays::WhenAsked && b.scene.GetParent(steps) == b.model);
    CHECK(AnimationEventDoing::TargetOf(b.scene, b.model, b.Events()[1]) == steps);
    b.Draw(2);
    if (!g_look.empty()) { b.Mouse(ImVec2(5, 5)); Picture(g_look + "/events_sound.ppm"); }
}

static void BesideTheAnimator()
{
    Bench b;
    IComponentEditor* events = b.editors.Find("Animation Events");
    IComponentEditor* root = b.editors.Find("Root Motion");
    CHECK(events && root);
    if (!events || !root) return;
    CHECK(events->Has(b.model) && !events->CanAdd(b.ctx, b.model) && root->CanAdd(b.ctx, b.model) && !root->CanAdd(b.ctx, b.player));
    b.draw = [&] { events->Draw(b.ctx, b.model); ImGui::Separator(); if (b.model.Has<RootMotionComponent>()) root->Draw(b.ctx, b.model); };
    b.model.Add<RootMotionComponent>();
    b.Draw(3);
    CHECK(!b.ctx.editsPending);
    const AnimatorComponent& a = b.model.Get<AnimatorComponent>();
    CHECK(!RootMotion::PathOf(*a.clips[0], *a.skeleton, { 0, 1, 0 }).Goes());             // (hips that stand still over legs that swing: nobody goes)
    if (!g_look.empty()) { b.Mouse(ImVec2(5, 5)); Picture(g_look + "/beside.ppm"); }
    // the box of the one that goes somewhere
    ImGuiWindow* w = ImGui::FindWindowByName("Bench");
    const int which = 1;
    CHECK(b.Click("Lunge: 2.00 m", ImHashData(&which, sizeof which, w->ID)));
    CHECK(b.model.Get<RootMotionComponent>().leaveOut == std::vector<std::string>{ "Rig|Lunge" } && b.ctx.editsPending);
    CHECK(b.Click("Lunge: 2.00 m", ImHashData(&which, sizeof which, w->ID)) && b.model.Get<RootMotionComponent>().leaveOut.empty());
    // all there is, narrow and wide, and what is not there any more
    AnimationEvent odd; odd.clip = "gone"; odd.does = AnimationEventDoes::Signal; odd.signal = "no such"; odd.target = Uuid{ 77 };
    b.Events() = { odd };
    odd.does = AnimationEventDoes::Keyframes; odd.target = Uuid(); odd.clip = "Rig|Walk"; b.Events().push_back(odd);
    b.model.Get<RootMotionComponent>().bone = "tail";
    for (const float width : { 420.0f, 200.0f, 60.0f })
    {
        b.width = width;
        b.draw = [&] { b.view.Choose("gone", 0); b.view.Draw(b.ctx, b.model); root->Draw(b.ctx, b.model); }; b.Draw(3);
        b.draw = [&] { b.view.Choose("Rig|Walk", 1); b.view.Draw(b.ctx, b.model); }; b.Draw(3);
    }
    b.model.Get<AnimatorComponent>().clips.clear();
    b.draw = [&] { events->Draw(b.ctx, b.model); root->Draw(b.ctx, b.model); };
    b.Draw(3);
    b.model.Remove<AnimatorComponent>();
    b.Draw(3);
}

static void InTheAnimationWindow()
{
    Bench b;
    b.model.Remove<AnimationEventsComponent>();
    AnimationStatesComponent& s = b.model.Add<AnimationStatesComponent>();
    AnimationStates::AddState(s, "Lunge").clips = { { "Rig|Lunge" } };
    AnimationStatesPanel panel;
    bool open = true;
    ImGui::GetIO().DisplaySize = ImVec2(1200, 480);
    b.draw = [&] { ImGui::SetNextWindowPos(ImVec2(0, 0)); ImGui::SetNextWindowSize(ImVec2(1190, 470)); panel.OnImGui(b.ctx, &open); };
    b.Draw(2);
    panel.ChooseState("Lunge");
    for (int i = 0; i < 4; ++i) { AnimationSystem::Update(b.scene, 0.05f); b.Draw(); }
    if (!g_look.empty()) Picture(g_look + "/window_before.ppm");
    // both buttons of the state: found by what they do
    const auto press = [&](const auto& done)
    {
        for (float y = 60; y < 460 && !done(); y += 8) for (float x = 890; x < 1180 && !done(); x += 40)
        {
            b.Mouse(ImVec2(x, y));
            const ImGuiID over = ImGui::GetCurrentContext()->HoveredId;
            ImGuiWindow* in = ImGui::GetCurrentContext()->HoveredWindow;
            const int zero = 0;
            if (over && in && (over == ImHashStr("Add events", 0, in->ID) || over == ImHashStr("Take it along", 0, ImHashData(&zero, sizeof zero, in->ID)))) b.Press(ImVec2(x, y));
        }
        return done();
    };
    CHECK(press([&] { return b.model.Has<RootMotionComponent>() && b.model.Has<AnimationEventsComponent>(); }));
    CHECK(b.ctx.editsPending);
    if (!b.model.Has<AnimationEventsComponent>()) return;
    AnimationEvent hit; hit.clip = "Rig|Lunge"; hit.name = "Hit"; hit.at = 0.5f;
    b.Events().push_back(hit);
    for (int i = 0; i < 8; ++i) { AnimationSystem::Update(b.scene, 0.05f); b.Draw(); }
    CHECK(panel.Events().Clip() == "Rig|Lunge");
    if (!g_look.empty()) { b.Mouse(ImVec2(5, 5)); Picture(g_look + "/window.ppm"); }
}

// Two that lie on each other: the strip gives only one of them, the list both
static void TheList()
{
    Bench b;
    AnimationEvent one; one.clip = "Rig|Walk"; one.name = "Footstep"; one.at = 0.529f;
    AnimationEvent two = one; two.at = 0.52f; two.name = "Dust";
    AnimationEvent elsewhere = one; elsewhere.clip = "Rig|Lunge";
    b.Events() = { one, elsewhere, two };
    b.Draw(3);
    b.ctx.editsPending = false;
    if (!g_look.empty()) { b.Mouse(ImVec2(5, 5)); Picture(g_look + "/events_list.ppm"); }
    ImGuiWindow* list = nullptr;
    for (ImGuiWindow* w : ImGui::GetCurrentContext()->Windows) if (w->Active && w->ParentWindow == ImGui::FindWindowByName("Bench")) list = w;
    CHECK(list);
    if (!list) return;
    const float line = ImGui::GetTextLineHeightWithSpacing();
    const ImVec2 first(list->Pos.x + 60, list->Pos.y + ImGui::GetStyle().FramePadding.y + line * 0.4f);
    b.Press(first);
    CHECK(b.view.Chosen() == 2);                                 // by their time, not by their place in the list
    b.Press(ImVec2(first.x, first.y + line));
    CHECK(b.view.Chosen() == 0 && !b.ctx.editsPending);
}

int main(int argc, char** argv)
{
    UseBuiltinComponents();
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    if (argc > 2 && std::strcmp(argv[1], "--look") == 0) g_look = argv[2];
    struct { const char* name; void (*run)(); } tests[] = {
        { "the strip: a double click, a drag, looking, Delete", TheStrip },
        { "two that lie on each other", TheList },
        { "footsteps, and dust for them", Footsteps },
        { "the Inspector's sections", BesideTheAnimator },
        { "in the Animation window", InTheAnimationWindow },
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
