// The editor's title bar (editor/TitleBar) in frames of ImGui without a window: where its buttons, its menus and the part that moves the window are, at several
// scales, with a menu open and without buttons. "--look <folder>" writes pictures of it.
#include "UiPicture.h"
#include "editor/EditorTheme.h"
#include "editor/TitleBar.h"
#include <cstdio>
#include <cstring>

using namespace DXEngine;
using Button = TitleBarFrame::Button;

static int g_failed = 0;
#define CHECK(c) do { if (!(c)) { std::printf("  FAILED line %d: %s\n", __LINE__, #c); ++g_failed; } } while (0)

struct Bench
{
    TitleBar bar;
    TitleBar::State state;
    bool question = false, panelOver = false;
    ImRect menu, play;
    float workTop = 0.0f;

    explicit Bench(float scale = 1.0f)
    {
        ImGui::CreateContext();
        ImGuiIO& io = ImGui::GetIO();
        io.IniFilename = nullptr;
        io.DisplaySize = ImVec2(1280, 720);
        io.DeltaTime = 1.0f / 60.0f;
        io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
        EditorTheme::Apply(scale);
        for (int i = 0; i < 3; ++i) Draw();
    }
    ~Bench() { ImGui::DestroyContext(); }

    void Draw()
    {
        ImGui::NewFrame();
        if (bar.Begin(state))
        {
            if (ImGui::BeginMenu("File")) { ImGui::MenuItem("New Project..."); ImGui::EndMenu(); }
            menu = ImRect(ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
            if (ImGui::BeginMenu("Edit")) { ImGui::MenuItem("Undo"); ImGui::EndMenu(); }
            bar.KeepSoFar();
            ImGui::SetCursorPosX(640.0f);
            ImGui::SmallButton("Play");
            play = ImRect(ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
            bar.Keep();
            bar.End();
        }
        workTop = ImGui::GetMainViewport()->WorkPos.y;
        if (question) ImGui::OpenPopup("Save?");
        if (ImGui::BeginPopupModal("Save?")) { ImGui::TextUnformatted("Save the scene?"); ImGui::EndPopup(); }
        if (panelOver)
        {
            ImGui::SetNextWindowPos(ImVec2(800, 0));
            ImGui::SetNextWindowSize(ImVec2(200, 200));
            ImGui::Begin("Over");
            ImGui::End();
        }
        ImGui::Render();
        ServiceTextures();
    }
    void Mouse(float x, float y) { ImGui::GetIO().AddMousePosEvent(x, y); Draw(); Draw(); }
    void Click(float x, float y)
    {
        Mouse(x, y);
        ImGui::GetIO().AddMouseButtonEvent(0, true); Draw();
        ImGui::GetIO().AddMouseButtonEvent(0, false); Draw(); Draw();
    }
    LRESULT At(float x, float y) const { return TitleBarFrame::At(bar.Drawn(), { static_cast<LONG>(x), static_cast<LONG>(y) }, 1280, 4, false); }
};

static void TestPlaces()
{
    for (const float scale : EditorTheme::kScales)
    {
        Bench b(scale);
        const TitleBarFrame::Layout& drawn = b.bar.Drawn();
        const float middle = TitleBar::Height() * 0.5f;
        CHECK(drawn.height == static_cast<int>(TitleBar::Height()) && b.workTop == TitleBar::Height());          // the panels begin where it ends
        CHECK(drawn.close.right == 1280 && drawn.close.top == 0 && drawn.close.bottom == drawn.height);           // up to the corner
        CHECK(drawn.maximise.right == drawn.close.left && drawn.minimise.right == drawn.maximise.left);
        CHECK(b.At(1270, middle) == HTCLOSE && b.At(b.bar.Right() - 5.0f, middle) == HTCAPTION);
        CHECK(b.At(b.menu.GetCenter().x, middle) == HTCLIENT && b.At(b.play.GetCenter().x, middle) == HTCLIENT);
        CHECK(b.At((b.play.Min.x - 60.0f), middle) == HTCAPTION && b.At(b.play.Max.x + 20.0f, middle) == HTCAPTION);
        CHECK(std::abs(b.menu.GetCenter().y - middle) <= 2.0f && b.menu.Min.y >= 0.0f && b.menu.Max.y <= TitleBar::Height());      // in its middle
    }
}

static void TestWhatIsOpen()
{
    Bench b;
    const float middle = TitleBar::Height() * 0.5f;
    CHECK(b.At(500, middle) == HTCAPTION);
    b.Click(b.menu.GetCenter().x, middle);
    CHECK(ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopup) && b.At(500, middle) == HTCLIENT && b.At(1270, middle) == HTCLOSE);
    b.Click(500, middle);                                            // beside it: it closes, and the bar moves the window again
    CHECK(!ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopup) && b.At(500, middle) == HTCAPTION);

    b.panelOver = true;
    b.Mouse(900, middle);
    CHECK(b.At(900, middle) == HTCLIENT);                            // the click is the panel's
    b.Mouse(500, middle);
    CHECK(b.At(500, middle) == HTCAPTION);
    b.Mouse(900, 150);                                               // on that panel, but under the bar: the bar can be taken hold of at once
    CHECK(ImGui::GetCurrentContext()->HoveredWindow && b.At(500, middle) == HTCAPTION);
    b.panelOver = false;

    b.question = true;
    b.Mouse(500, middle);
    CHECK(ImGui::GetTopMostPopupModal() && b.At(500, middle) == HTCAPTION);      // the window can be moved off what lies under it
}

static void TestWithoutButtons()
{
    Bench b;
    b.state.buttons = false;                                         // over the whole screen, or with Windows' own title bar
    b.Draw();
    CHECK(b.bar.Drawn().height == 0 && b.bar.Right() == 1280.0f && b.At(1270, 10) == HTCLIENT);
    b.state.buttons = true;
    b.Draw();
    CHECK(b.bar.Drawn().height > 0);
    b.bar.Hide();
    CHECK(b.bar.Drawn().height == 0 && b.bar.Drawn().kept.empty());
    CHECK(!TitleBar::StateOf(nullptr).buttons);
    TitleBar::Tell(nullptr, b.bar.Drawn());
}

int main(int argc, char** argv)
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    TestPlaces();
    TestWhatIsOpen();
    TestWithoutButtons();
    if (argc > 2 && std::strcmp(argv[1], "--look") == 0)
    {
        const std::string folder = argv[2];
        const auto look = [&](const char* name, float scale, auto&& change) { Bench b(scale); change(b); b.Draw(); Picture(folder + "/" + name + ".ppm"); };
        look("title_bar", 1.0f, [](Bench&) {});
        look("title_bar_close", 1.0f, [](Bench& b) { b.state.hovered = Button::Close; b.state.maximised = true; });
        look("title_bar_large", 2.0f, [](Bench& b) { b.state.hovered = Button::Maximise; });
    }
    std::printf(g_failed ? "%d FAILED\n" : "ok\n", g_failed);
    return g_failed ? 1 : 0;
}
