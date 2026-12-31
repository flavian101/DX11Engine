// The section "Contact Events" of the Inspector (editor/inspector/ContactEventsInspector.cpp), without a window, with the mouse: added, one more, taken away; a sound and
// dust made for it; what it says when nothing can strike it; the layers of the project. "--look <folder>": pictures of it.
#include "UiByHand.h"
#include "audio/SoundComponents.h"
#include "editor/EditorContext.h"
#include "editor/PhysicsLayersWindow.h"
#include "editor/inspector/ComponentEditor.h"
#include "game/BuiltinComponents.h"
#include "game/EventActions.h"
#include "physics/ContactEvents.h"
#include "physics/RigidBodyComponent.h"
#include "scene/Components.h"
#include "scene/scatter/ScatterComponent.h"
#include <cstdio>
#include <filesystem>

using namespace DXEngine;

static int g_failed = 0;
#define CHECK(c) do { if (!(c)) { std::printf("  FAILED line %d: %s\n", __LINE__, #c); ++g_failed; } } while (0)
static std::string g_look;
static bool Has(const std::string& text, const std::string& part) { return text.find(part) != std::string::npos; }

struct Section
{
    Ui ui;
    Scene scene;
    EditorContext ctx;
    ComponentEditors editors = ComponentEditors::Default();
    IComponentEditor* editor = editors.Find("Contact Events");
    Entity e;

    Section()
    {
        ui.look = g_look;
        ctx.scene = &scene;
        CHECK(editor && editor->Category() == ComponentCategory::Physics);
        ui.draw = [this]
        {
            ImGui::SetNextWindowPos(ImVec2(0, 0));
            ImGui::SetNextWindowSize(ImVec2(440, 700));
            ImGui::Begin("Section");
            if (e.IsValid() && editor->Has(e)) editor->Draw(ctx, e);
            ImGui::End();
        };
    }
    std::string Shows(Entity of) { e = of; return ui.Frame(3); }
    // A button of event 'i'; -1: below them all
    bool Press(int i, const char* label) { const ImGuiID window = ui.Of("Section"); return ui.Click("Section", ui.In(i < 0 ? window : ui.In(window, i), label)); }
    std::vector<ContactEvent>& Events() { return e.Get<ContactEventsComponent>().events; }
};

static void TestTheSection()
{
    Section s;
    Entity crate = s.scene.CreateEntity("crate");
    CHECK(s.editor->CanAdd(s.ctx, crate) && !s.editor->Has(crate));
    crate.Add<ContactEventsComponent>();
    CHECK(!s.editor->CanAdd(s.ctx, crate) && s.editor->Has(crate) && s.editor->Removable(crate) && s.editor->CanReset() && s.editor->CanCopy());

    // a sound, from the start; but nothing strikes a thing without a Collider
    std::string text = s.Shows(crate);
    CHECK(Has(text, "Does { Sound }") && Has(text, "Its own: none") && Has(text, "1.0 m/s") && Has(text, "6.0 m/s") && Has(text, "0.10 s") && Has(text, "Only by { Everything }"));
    CHECK(Has(text, "It is not solid"));
    crate.Add<ColliderComponent>();
    CHECK(!Has(s.ui.Frame(), "It is not solid"));

    // a Sound of its own: heard when asked for, named for what it is, and the button is gone
    s.ctx.editsPending = false;
    CHECK(s.Press(0, "Give it a sound") && s.ctx.editsPending);
    Entity voice = EventActions::TargetOf(s.scene, crate, s.Events()[0]);
    CHECK(voice.IsValid() && s.scene.GetParent(voice) == crate && voice.Get<SoundComponent>().plays == SoundPlays::WhenAsked && voice.Get<NameComponent>().name == "Blow");
    text = s.ui.Frame(2);
    CHECK(Has(text, "Its own: Blow") && Has(text, "File") && !Has(text, "Give it a sound"));
    s.ui.Look("contact_events_sound");

    // one more: what is missing yet
    s.ctx.editsPending = false;
    CHECK(s.Press(-1, "Add another##event") && s.Events().size() == 2 && s.Events()[1].does == EventDoes::Particles && s.ctx.editsPending);
    text = s.ui.Frame(2);
    CHECK(Has(text, "Does { Particles }") && Has(text, "All of them at") && Has(text, "How many"));
    CHECK(s.Press(1, "Give it dust"));
    Entity dust = EventActions::TargetOf(s.scene, crate, s.Events()[1]);
    CHECK(dust.IsValid() && s.scene.GetParent(dust) == crate);
    CHECK(s.Press(1, "Try it") && dust.Runtime<ParticleEmitterComponent>().emitRequested == s.Events()[1].amount);
    s.ui.Look("contact_events_both");

    // what is not of this kind is not shown; 0 has a word of its own
    s.Events()[1].does = EventDoes::Keyframes;
    s.Events()[0].full = 0.0f;
    text = s.ui.Frame(2);
    CHECK(!Has(text, "All of them at") && Has(text, "There are no Keyframes on it") && Has(text, "always"));
    s.Events()[1].does = EventDoes::Nothing;
    CHECK(Has(s.ui.Frame(2), "Does { Nothing }"));

    // taken away, one by one
    s.ctx.editsPending = false;
    CHECK(s.Press(0, "Remove it") && s.Events().size() == 1 && s.Events()[0].does == EventDoes::Nothing && s.ctx.editsPending);
    CHECK(s.Press(0, "Remove it") && s.Events().empty() && Has(s.ui.Frame(), "Nothing happens yet"));
    CHECK(s.Press(-1, "Add another##event") && s.Events().size() == 1 && s.Events()[0].does == EventDoes::Sound);
}

static void TestWhatIsSolid()
{
    Section s;
    const auto of = [&](Entity e) { if (!e.Has<ContactEventsComponent>()) e.Add<ContactEventsComponent>(); return s.Shows(e); };
    const char* none = "It is not solid";
    const char* cartsBlows = "It is about the blows of 'cart'";
    Entity cart = s.scene.CreateEntity("cart"), board = s.scene.CreateEntity("board", cart), bell = s.scene.CreateEntity("bell", board);
    CHECK(Has(of(bell), none));
    board.Add<ColliderComponent>();
    CHECK(Has(of(bell), "It is about the blows of 'board'") && !Has(of(board), "It is about") && Has(of(cart), none));
    cart.Add<RigidBodyComponent>();                                       // now the board is a part of it
    CHECK(Has(of(bell), cartsBlows) && Has(of(board), cartsBlows) && !Has(of(cart), none) && !Has(of(cart), "It is about"));
    Entity who = s.scene.CreateEntity("who"), wood = s.scene.CreateEntity("wood"), land = s.scene.CreateEntity("land");
    who.Add<CharacterControllerComponent>();
    wood.Add<ScatterComponent>();
    land.Add<TerrainComponent>();
    for (Entity e : { who, wood, land }) CHECK(!Has(of(e), none) && !Has(of(e), "It is about"));
    land.Get<TerrainComponent>().solid = false;
    CHECK(Has(of(land), none));
}

static void TestLayers()
{
    Section s;
    s.ctx.layers.Add("Barrier");
    Entity crate = s.scene.CreateEntity("crate");
    crate.Add<ContactEventsComponent>().events = { ContactEvent(), ContactEvent() };
    crate.Get<ContactEventsComponent>().events[1].only = { "barrier" };
    CHECK(Has(s.Shows(crate), "Only by { Barrier }"));
    CHECK(PhysicsLayersWindow::UsedBy(s.scene, "barrier") == 1 && PhysicsLayersWindow::UsedBy(s.scene, "things") == 0);
}

int main(int argc, char** argv)
{
    for (int i = 1; i + 1 < argc; ++i) if (std::string(argv[i]) == "--look") { g_look = argv[i + 1]; std::filesystem::create_directories(g_look); }
    UseBuiltinComponents();
    struct { const char* name; void (*run)(); } tests[] = {
        { "the section",     TestTheSection },
        { "what is solid",   TestWhatIsSolid },
        { "layers",          TestLayers },
    };
    for (const auto& t : tests) { std::printf("%s\n", t.name); t.run(); }
    std::printf(g_failed ? "%d FAILED\n" : "ok\n", g_failed);
    return g_failed ? 1 : 0;
}
