// A window that changes its size while a frame is being drawn. Windows hands a new size over whenever the program looks at its messages, and the loading
// bar does that after every shader that is made, in the middle of a frame. The frame must end with the picture it began with; the next one has
// the new size.
//
// A real Application with a window nobody sees, its frames drawn through a layer. Needs a D3D11 device. Where none can be created it
// prints SKIPPED and exits 0. Run by hand (ctest -L gpu).
#include "app/Application.h"
#include "camera/Camera.h"
#include "core/LoadProgress.h"
#include "renderer/Renderer.h"
#include "RHI/GraphicsDevice.h"
#include "scene/Scene.h"
#include <atomic>
#include <cstdio>
#include <filesystem>
#include <functional>
#include <thread>
#include <vector>

using namespace DXEngine;

static int fails = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); ++fails; } } while (0)

namespace
{
    struct Size
    {
        uint32_t width = 0, height = 0;
        bool operator==(const Size&) const = default;
    };
    Application* g_app = nullptr;                    // (one at a time)

    Size Picture()                                   // what the renderer draws into
    {
        RHI::ITexture* t = g_app->GetRenderer().GetDevice()->GetBackBuffer();
        return t ? Size{ t->GetWidth(), t->GetHeight() } : Size{};
    }
    HWND Handle() { return g_app->GetWindow().GetHwnd(); }
    Size Inside()
    {
        RECT r{};
        GetClientRect(Handle(), &r);
        return { static_cast<uint32_t>(r.right), static_cast<uint32_t>(r.bottom) };
    }
    void MakeWindow(int width, int height) { SetWindowPos(Handle(), nullptr, 0, 0, width, height, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE); }

    // Another thread changes the size, which waits until this one looks at its messages: as when somebody drags or maximises the window
    // while a shader is being made. Only the loading bar looks at them here.
    void MakeWindowWhileLoading(int width, int height)
    {
        std::atomic<bool> done{ false };
        std::thread other([&] { MakeWindow(width, height); done = true; });
        const ULONGLONG start = GetTickCount64();
        while (!done && GetTickCount64() - start < 10000) { LoadProgress::Scope scope("a shader"); Sleep(1); }
        CHECK(done);
        other.join();
    }

    class Steps : public Layer                       // one step a frame, then the program ends
    {
    public:
        std::vector<std::function<void()>> steps;      // in the middle of drawing
        size_t frame = 0;
        Scene scene;
        std::shared_ptr<Camera> camera = std::make_shared<Camera>();

        void OnAttach() override { MakeWindow(1010, 640); before = Inside(); }
        void OnUpdate(float) override
        {
            began = Picture();
            g_app->GetRenderer().Render(g_app->GetRenderer().GetMainView(), &scene, camera);
            if (frame < steps.size()) steps[frame]();
            g_app->GetRenderer().Render(g_app->GetRenderer().GetMainView(), &scene, camera);       // goes on drawing, as a frame does
            CHECK(Picture() == began);
        }
        void OnUIRender() override
        {
            CHECK(Picture() == began);
            if (++frame >= steps.size()) PostQuitMessage(7);
        }
        Size began, before;
    };

    class TestApp : public Application
    {
    public:
        TestApp() : Application({ .title = L"window size test", .width = 1000, .height = 620, .shown = false }) { g_app = this; }
    };
}

int main()
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    std::filesystem::current_path(std::filesystem::path(SHADER_DIR).parent_path().parent_path().parent_path());
    std::unique_ptr<TestApp> app;
    try { app = std::make_unique<TestApp>(); }
    catch (const std::exception& e) { std::printf("SKIPPED: no D3D11 device (%s)\n", e.what()); return 0; }
    CHECK(!IsWindowVisible(Handle()));

    auto* layer = new Steps;                         // (the application's from PushLayer on)
    Size wanted;
    std::thread restores;
    ULONGLONG minimised = 0;
    layer->steps = {
        [&] { CHECK(layer->began == layer->before && layer->before == Inside());                 // changed before the first frame: that one has it
              MakeWindow(1100, 700); wanted = Inside(); CHECK(!(wanted == layer->began)); },
        [&] { CHECK(layer->began == wanted);
              MakeWindowWhileLoading(1200, 660); wanted = Inside(); CHECK(!(wanted == layer->began)); },
        [&] { CHECK(layer->began == wanted);
              MakeWindow(1300, 700); MakeWindow(980, 610); wanted = Inside(); },                 // twice in a frame: the last one counts
        [&] { CHECK(layer->began == wanted); },
        [&] { CHECK(layer->began == wanted);                                                     // nothing new: nothing changes
              SendMessageW(Handle(), WM_SIZE, SIZE_MINIMIZED, 0);
              minimised = GetTickCount64();
              restores = std::thread([at = Handle(), wanted] { Sleep(300); SendMessageW(at, WM_SIZE, SIZE_RESTORED, MAKELPARAM(wanted.width, wanted.height)); }); },
        [&] { CHECK(GetTickCount64() - minimised >= 250);                                        // no frame while there is nothing to draw into
              CHECK(layer->began == wanted); },
    };
    app->PushLayer(layer);
    CHECK(app->createLoop() == 7);
    CHECK(layer->frame == layer->steps.size());
    if (restores.joinable()) restores.join();
    app.reset();

    std::printf(fails ? "%d CHECKS FAILED\n" : "all window size tests passed\n", fails);
    return fails ? 1 : 0;
}
