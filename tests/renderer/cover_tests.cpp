// CoverPass: a colour and a picture over a view's finished picture. A real render, the pixels read back: how much of it shows, whatever the
// exposure and the anti-aliasing; the picture whole and not stretched; nothing at 0.
//
// Needs a D3D11 device. Where none can be created it prints SKIPPED and exits 0. Run by hand (ctest -L gpu).
#include "camera/Camera.h"
#include "renderer/Renderer.h"
#include "renderer/Core/RenderView.h"
#include "resources/texture/ImageLoader.h"
#include "RHI/GraphicsDevice.h"
#include "scene/Scene.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <windows.h>

using namespace DXEngine;

static int fails = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); ++fails; } } while (0)

int main()
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    std::filesystem::current_path(std::filesystem::path(SHADER_DIR).parent_path().parent_path().parent_path());
    HWND window = CreateWindowExA(0, "STATIC", "cover test", WS_OVERLAPPEDWINDOW, 0, 0, 320, 240, nullptr, nullptr, GetModuleHandleA(nullptr), nullptr);
    Renderer renderer;
    if (!window || !renderer.Init(window, 320, 240)) { std::printf("SKIPPED: no D3D11 device\n"); return 0; }

    constexpr int kWidth = 160, kHeight = 80;
    Scene scene;
    auto camera = std::make_shared<Camera>();
    camera->SetProjectionParams(0.9f, 2.0f, 0.1f, 200.0f);
    auto view = renderer.CreateView("cover");
    view->SetSize(kWidth, kHeight);
    view->SetClearColor(0.2f, 0.2f, 0.2f);
    std::vector<uint8_t> rgba;
    const auto draw = [&] { renderer.Render(*view, &scene, camera); renderer.GetDevice()->ReadTexture(view->GetTexture(), 0, 0, rgba); renderer.Present(); rgba.resize(kWidth * kHeight * 4); };
    const auto at = [&](int x, int y) { return &rgba[(static_cast<size_t>(y) * kWidth + x) * 4]; };
    const auto near3 = [](const uint8_t* p, int r, int g, int b) { return std::abs(p[0] - r) <= 2 && std::abs(p[1] - g) <= 2 && std::abs(p[2] - b) <= 2; };

    for (const AntiAliasing method : { AntiAliasing::Off, AntiAliasing::Fxaa, AntiAliasing::Temporal })
        for (const float stops : { 0.0f, 3.0f })
        {
            view->SetAntiAliasing(method);
            view->SetFixedExposure(stops);
            view->SetCover({});
            draw(); draw();
            const int plain = at(80, 40)[0];
            CHECK(plain > 20);
            const uint32_t draws = view->GetStats().drawCalls;

            ScreenCover cover;
            cover.colour[0] = 1.0f; cover.colour[1] = 0.5f; cover.colour[2] = 0.0f;
            cover.amount = 1.0f;
            view->SetCover(cover);
            draw();
            CHECK(near3(at(0, 0), 255, 128, 0) && near3(at(159, 79), 255, 128, 0) && view->GetStats().drawCalls == draws + 1);
            cover.amount = 0.25f;
            view->SetCover(cover);
            draw();
            CHECK(std::abs(at(80, 40)[0] - (plain * 0.75f + 255 * 0.25f)) <= 2 && std::abs(at(80, 40)[2] - plain * 0.75f) <= 2);

            // a square picture, left half red and right half blue, in the middle of a view twice as wide as it is high
            std::vector<uint8_t> pixels;
            for (int y = 0; y < 64; ++y) for (int x = 0; x < 64; ++x) for (const int v : { x < 32 ? 200 : 0, 0, x < 32 ? 0 : 200, 255 }) pixels.push_back(static_cast<uint8_t>(v));
            cover.picture = ImageLoader::CreateTexture2DFromRGBA8(*renderer.GetDevice(), pixels.data(), 64, 64, "loading", TextureColorSpace::Linear, false);
            cover.amount = 1.0f;
            view->SetCover(cover);
            draw();
            CHECK(near3(at(20, 40), 255, 128, 0) && near3(at(140, 40), 255, 128, 0));
            CHECK(near3(at(45, 3), 200, 0, 0) && near3(at(70, 76), 200, 0, 0) && near3(at(90, 3), 0, 0, 200) && near3(at(115, 76), 0, 0, 200));

            view->SetCover({});
            draw();
            CHECK(std::abs(at(80, 40)[0] - plain) <= 1 && view->GetStats().drawCalls == draws);
        }
    view.reset();
    renderer.Shutdown();
    DestroyWindow(window);
    std::printf(fails ? "%d FAILED\n" : "ok\n", fails);
    return fails ? 1 : 0;
}
