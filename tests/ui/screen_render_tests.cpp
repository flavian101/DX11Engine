// ScreenPass: text and pictures over a view's finished picture. A real render, the pixels read back: plain colours are what was written whatever the exposure
// and the anti-aliasing, letters are sharp at any size, pictures and their see-through parts, bars, round corners; nothing drawn = nothing changed; the cover
// is over it. --look <folder> writes pictures to look at.
//
// Needs a D3D11 device. Where none can be created it prints SKIPPED and exits 0. Run by hand (ctest -L gpu).
#include "camera/Camera.h"
#include "renderer/Renderer.h"
#include "renderer/Core/RenderView.h"
#include "RHI/GraphicsDevice.h"
#include "scene/Scene.h"
#include "ui/ScreenComponents.h"
#include "ui/ScreenDrawList.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <windows.h>

using namespace DXEngine;

static int fails = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); ++fails; } } while (0)

static Entity Rect(Scene& scene, Entity parent, DirectX::XMFLOAT2 anchor, DirectX::XMFLOAT2 offset, DirectX::XMFLOAT2 size)
{
    Entity e = parent ? scene.CreateEntity("rect", parent) : scene.CreateEntity("rect");
    ScreenRectComponent r;
    r.anchor = r.pivot = anchor; r.offset = offset; r.size = size;
    e.Add<ScreenRectComponent>(r);
    return e;
}

int main(int argc, char** argv)
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    std::filesystem::path look;
    if (argc == 3 && std::strcmp(argv[1], "--look") == 0) { look = std::filesystem::absolute(argv[2]); std::filesystem::create_directories(look); }
    std::filesystem::current_path(std::filesystem::path(SHADER_DIR).parent_path().parent_path().parent_path());
    HWND window = CreateWindowExA(0, "STATIC", "screen test", WS_OVERLAPPEDWINDOW, 0, 0, 320, 240, nullptr, nullptr, GetModuleHandleA(nullptr), nullptr);
    Renderer renderer;
    if (!window || !renderer.Init(window, 320, 240)) { std::printf("SKIPPED: no D3D11 device\n"); return 0; }

    constexpr int kWidth = 960, kHeight = 540;                                       // half a unit to a pixel
    Scene world;
    auto camera = std::make_shared<Camera>();
    camera->SetProjectionParams(0.9f, 960.0f / 540.0f, 0.1f, 200.0f);
    auto view = renderer.CreateView("screen");
    view->SetSize(kWidth, kHeight);
    view->SetClearColor(0.2f, 0.2f, 0.2f);
    std::vector<uint8_t> rgba;
    const auto draw = [&] { renderer.Render(*view, &world, camera); renderer.GetDevice()->ReadTexture(view->GetTexture(), 0, 0, rgba); renderer.Present(); rgba.resize(size_t(kWidth) * kHeight * 4); };
    const auto at = [&](int x, int y) { return &rgba[(static_cast<size_t>(y) * kWidth + x) * 4]; };
    const auto is = [](const uint8_t* p, int r, int g, int b) { return std::abs(p[0] - r) <= 1 && std::abs(p[1] - g) <= 1 && std::abs(p[2] - b) <= 1; };
    const auto save = [&](const char* name)
    {
        if (look.empty()) return;
        std::ofstream out(look / name, std::ios::binary);
        out << "P6\n" << kWidth << " " << kHeight << "\n255\n";
        for (size_t i = 0; i < rgba.size(); i += 4) out.write(reinterpret_cast<const char*>(&rgba[i]), 3);
    };
    ScreenLayout::Options edit;
    edit.playing = false;
    const auto show = [&](Scene& scene) { view->SetScreen(std::make_shared<ScreenDrawList>(ScreenDrawing::Build(scene, kWidth, kHeight, edit))); };

    // a picture: 64 x 32, red with a see-through right half
    const std::filesystem::path folder = std::filesystem::temp_directory_path() / ("screen_test_" + std::to_string(GetCurrentProcessId()));
    std::filesystem::create_directories(folder);
    const std::string picture = (folder / "half.tga").generic_string();
    {
        std::ofstream out(picture, std::ios::binary);
        const uint8_t header[18] = { 0, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 64, 0, 32, 0, 32, 0x28 };
        out.write(reinterpret_cast<const char*>(header), 18);
        for (int y = 0; y < 32; ++y) for (int x = 0; x < 64; ++x) { const uint8_t p[4] = { 0, 0, 200, static_cast<uint8_t>(x < 32 ? 255 : 0) }; out.write(reinterpret_cast<const char*>(p), 4); }
    }

    Scene hud;
    Entity plain = Rect(hud, {}, { 0, 0 }, { 40, 40 }, { 200, 100 });                  // pixels 20..120, 20..70
    plain.Add<ScreenImageComponent>().colour = { 1.0f, 0.5f, 0.0f, 1.0f };
    Entity faint = Rect(hud, {}, { 1, 0 }, { -40, 40 }, { 200, 100 });                 // 840..940, 20..70
    faint.Add<ScreenImageComponent>().colour = { 0.0f, 0.0f, 0.0f, 0.5f };
    Entity round = Rect(hud, {}, { 0, 1 }, { 40, -40 }, { 200, 100 });                 // 20..120, 470..520
    round.Add<ScreenImageComponent>().colour = { 0.0f, 1.0f, 0.0f, 1.0f };
    round.Get<ScreenImageComponent>().rounding = 50;
    Entity shown = Rect(hud, {}, { 1, 1 }, { -40, -40 }, { 200, 100 });                // 840..940, 470..520
    shown.Add<ScreenImageComponent>().picture = picture;

    for (const AntiAliasing method : { AntiAliasing::Off, AntiAliasing::Fxaa, AntiAliasing::Temporal })
        for (const float stops : { 0.0f, 3.0f })
        {
            view->SetAntiAliasing(method);
            view->SetFixedExposure(stops);
            view->SetScreen(nullptr);
            draw(); draw();
            const int under = at(480, 270)[0];
            const uint32_t draws = view->GetStats().drawCalls;
            show(hud);
            draw();
            CHECK(is(at(21, 21), 255, 128, 0) && is(at(119, 69), 255, 128, 0) && std::abs(at(18, 18)[0] - under) <= 1 && std::abs(at(122, 45)[0] - under) <= 1);
            CHECK(std::abs(at(890, 45)[0] - under / 2) <= 2 && at(890, 45)[3] == 255);
            CHECK(is(at(70, 495), 0, 255, 0) && std::abs(at(21, 471)[0] - under) <= 1 && std::abs(at(119, 519)[0] - under) <= 1);     // no corners
            CHECK(is(at(860, 495), 200, 0, 0) && std::abs(at(920, 495)[0] - under) <= 1);
            CHECK(view->GetStats().drawCalls == draws + 2);                             // three plain ones at once, and the picture
        }

    // ---- under the cover
    ScreenCover cover;
    cover.amount = 1.0f;
    view->SetCover(cover);
    draw();
    CHECK(is(at(60, 40), 0, 0, 0));
    view->SetCover({});

    // ---- letters: black on white, at three sizes. How much ink there is grows with the square of the size, and the edges stay a pixel or two wide
    view->SetAntiAliasing(AntiAliasing::Off);
    view->SetFixedExposure(0.0f);
    double inkOf40 = 0.0;
    for (const float size : { 40.0f, 160.0f, 640.0f })
    {
        Scene page;
        Entity sheet = Rect(page, {}, { 0, 0 }, {}, { 1920, 1080 });
        sheet.Add<ScreenImageComponent>();
        Entity words = Rect(page, sheet, { 0.5f, 0.5f }, {}, { 1920, 1080 });
        ScreenTextComponent t;
        t.text = "HE"; t.size = size; t.colour = { 0, 0, 0, 1 };
        words.Add<ScreenTextComponent>(t);
        show(page);
        draw();
        double ink = 0.0; size_t grey = 0, black = 0;
        int left = kWidth, right = 0, top = kHeight, bottom = 0;
        for (int y = 0; y < kHeight; ++y) for (int x = 0; x < kWidth; ++x)
        {
            const int v = at(x, y)[0];
            ink += (255 - v) / 255.0;
            if (v < 4) ++black; else if (v < 251) ++grey;
            if (v < 128) { left = std::min(left, x); right = std::max(right, x); top = std::min(top, y); bottom = std::max(bottom, y); }
        }
        const double shareOfEdge = double(grey) / double(grey + black);
        std::printf("letters of %.0f pixels: %.0f of ink, %.0f %% of it edge, %d x %d\n", size / 2, ink, 100.0 * shareOfEdge, right - left + 1, bottom - top + 1);
        if (size == 40.0f) inkOf40 = ink / (40.0 * 40.0);
        CHECK(std::abs(ink / (size * size) / inkOf40 - 1.0) < 0.06);
        CHECK(std::abs((left + right) / 2 - kWidth / 2) <= 3 + size * 0.02f && std::abs((bottom - top + 1) - 0.711f * size / 2) <= 2.0f);     // in the middle, as high as a capital is
        if (size == 640.0f) CHECK(shareOfEdge < 0.08);                                       // (less than a pixel along every edge)
        if (size == 640.0f) save("letters_large.ppm");
    }

    // ---- what a game may look like
    {
        Scene game;
        const auto text = [&](Entity e, const char* what, float size, DirectX::XMFLOAT4 colour, float outline, float shadow, TextAlign align = TextAlign::Centre)
        { ScreenTextComponent t; t.text = what; t.size = size; t.colour = colour; t.outline = outline; t.shadow = shadow; t.align = align; e.Add<ScreenTextComponent>(t); };
        text(Rect(game, {}, { 0.5f, 0.35f }, {}, { 1600, 260 }), "The Hollow", 160, { 0.93f, 0.87f, 0.72f, 1 }, 0.0f, 0.9f);
        text(Rect(game, {}, { 0.5f, 0.52f }, {}, { 900, 160 }), "The fire fades, and the path below the old bridge is open again.", 40, { 1, 1, 1, 1 }, 0.05f, 0.0f);
        text(Rect(game, {}, { 0.5f, 0.92f }, {}, { 700, 60 }), "E   Rest at the bonfire", 34, { 1, 1, 1, 0.9f }, 0.0f, 0.8f);
        text(Rect(game, {}, { 1, 1 }, { -40, -30 }, { 500, 50 }), "small print, 18 units: àéîöü ñ ç ß", 18, { 1, 1, 1, 1 }, 0.0f, 0.0f, TextAlign::Right);
        Entity frame = Rect(game, {}, { 0, 0 }, { 60, 60 }, { 520, 26 });
        frame.Add<ScreenImageComponent>().colour = { 0, 0, 0, 0.6f };
        frame.Get<ScreenImageComponent>().rounding = 8;
        Entity health = Rect(game, frame, { 0.5f, 0.5f }, {}, { 0, 0 });
        health.Get<ScreenRectComponent>().fillWidth = health.Get<ScreenRectComponent>().fillHeight = true;
        health.Get<ScreenRectComponent>().margin = 4;
        ScreenImageComponent bar;
        bar.colour = { 0.75f, 0.12f, 0.1f, 1 }; bar.amount = 0.7f; bar.rounding = 5;
        health.Add<ScreenImageComponent>(bar);
        show(game);
        draw();
        save("game.ppm");
        const auto from = std::chrono::steady_clock::now();
        for (int i = 0; i < 1000; ++i) ScreenDrawing::Build(game, kWidth, kHeight, edit);
        std::printf("working out that picture's screen: %.3f ms\n", std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - from).count() / 1000.0);
        CHECK(at(60, 36)[0] > 180 && at(270, 36)[0] < 100);                               // the bar is full on the left and empty on the right
    }

    // ---- a picture that is not there: a plain colour, and it goes on; found once it is there and the files are read again
    {
        Scene lost;
        const std::string later = (folder / "later.tga").generic_string();
        Rect(lost, {}, { 0, 0 }, {}, { 200, 200 }).Add<ScreenImageComponent>().picture = later;
        show(lost);
        draw();
        CHECK(is(at(20, 20), 255, 255, 255));
        std::filesystem::copy_file(picture, later);
        renderer.ForgetSprites();
        draw();
        CHECK(is(at(20, 20), 200, 0, 0));
    }
    view.reset();
    renderer.Shutdown();
    DestroyWindow(window);
    std::error_code ec;
    std::filesystem::remove_all(folder, ec);
    std::printf(fails ? "%d FAILED\n" : "ok\n", fails);
    return fails ? 1 : 0;
}
