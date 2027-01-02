// The graphics card is taken away under the editor's interface: a real Application with a window nobody sees, a scene and the ImGui layer over it.
// The next frames show the same picture, letters and pictures in panels too; the time without a device is no time in the game, and the window
// answers meanwhile. (What the renderer makes again: device_lost_tests.)
//
// Needs a D3D11 device. Where none can be created it prints SKIPPED and exits 0. Run by hand (ctest -L gpu).
#include "../RemovableDevice.h"
#include "app/Application.h"
#include "camera/Camera.h"
#include "editor/ImGuiLayer.h"
#include "renderer/Core/RenderView.h"
#include "renderer/Renderer.h"
#include "RHI/D3D11/D3D11Device.h"
#include "resources/material/Material.h"
#include "scene/Scene.h"
#include "scene/SceneFactory.h"
#include "scene/TransformSystem.h"
#include <imgui.h>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <vector>

using namespace DXEngine;

static int fails = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); ++fails; } } while (0)

namespace
{
    HRESULT MakeDevice(const DXGI_SWAP_CHAIN_DESC& wanted, IDXGISwapChain** chain, ID3D11Device** device, ID3D11DeviceContext** context)
    {
        if (g_Devices.made > 0 && g_Devices.refuse == 0) Sleep(400);                 // (everything that is there again takes its time)
        return MakeRemovableDevice(wanted, chain, device, context);
    }
    Renderer* g_renderer = nullptr;                  // the application's
    RHI::D3D11Device& Device() { return static_cast<RHI::D3D11Device&>(*g_renderer->GetDevice()); }

    class Steps : public Layer
    {
    public:
        static constexpr int kSettle = 30, kFrames = 200;
        Scene scene;
        std::shared_ptr<Camera> camera = std::make_shared<Camera>();
        std::unique_ptr<RenderView> view;
        std::vector<uint8_t> before, now;
        int frame = 0, lost = 0, compared = 0;
        float longest = 0.0f;
        ULONGLONG lostAt = 0, away = 0;

        void OnAttach() override
        {
            view = g_renderer->CreateView("panel");
            view->SetSize(200, 150);
            view->SetAntiAliasing(AntiAliasing::Off);
            auto red = MaterialFactory::CreateUnlitMaterial("red");
            red->SetDiffuseColor({ 0.9f, 0.1f, 0.1f, 1 });
            SceneFactory::CreateCube(scene, g_renderer->GetDevice(), "Cube", 1.0f, red);
            camera->SetProjectionParams(0.8f, 4.0f / 3.0f, 0.1f, 50.0f);
            camera->SetPosition({ 0, 0, 3 });
            ImGui::GetIO().IniFilename = nullptr;
        }
        void OnUpdate(float seconds) override
        {
            if (lostAt) { away = std::max(away, GetTickCount64() - lostAt); lostAt = 0; }
            if (frame > kSettle) longest = std::max(longest, seconds);
            TransformSystem::Update(scene);
            camera->GetViewMatrix4X4();
            camera->GetProjection4X4();
            g_renderer->Render(*view, &scene, camera);
        }
        void OnUIRender() override
        {
            ImGui::SetNextWindowPos({ 20, 20 });
            ImGui::SetNextWindowSize({ 400, 300 });
            ImGui::Begin("Panel", nullptr, ImGuiWindowFlags_NoSavedSettings);
            ImGui::TextUnformatted("Letters are a picture too");
            ImGui::Image(static_cast<ImTextureID>(reinterpret_cast<uintptr_t>(view->GetTexture()->GetNativeHandle())), { 200, 150 });
            ImGui::End();
            // over everything, so it is called when the rest is drawn
            ImGui::GetForegroundDrawList()->AddCallback([](const ImDrawList*, const ImDrawCmd* c) { auto& s = *static_cast<Steps*>(c->UserCallbackData); Device().ReadTexture(Device().GetBackBuffer(), 0, 0, s.now); }, this);
            if (++frame == 1)                            // really, and before ImGui made the picture of its letters
            {
                g_Devices.removable = false;
                CHECK(g_Devices.below != nullptr);
                if (g_Devices.below) g_Devices.below->RemoveDevice();
                ++lost;
            }
        }
        void Drawn()                                 // the frame is complete, not shown yet
        {
            if (frame < kSettle) return;
            if (before.empty()) { before = now; return; }
            size_t different = now.size() == before.size() ? 0 : SIZE_MAX;
            for (size_t i = 0; different != SIZE_MAX && i < now.size(); ++i) different += std::abs(now[i] - before[i]) > 2;
            if (different) { std::printf("FAIL frame %d: %zu values are different\n", frame, different); ++fails; }
            ++compared;
            if (frame % 40 == 0 && frame < kFrames)
            {
                g_Devices.refuse = lost == 2 ? 5 : 0;                        // (half a second)
                ++lost;
                lostAt = GetTickCount64();
                Device().AssumeLost();
            }
            if (frame >= kFrames) PostQuitMessage(7);
        }
    };

    class TestApp : public Application
    {
    public:
        TestApp() : Application({ .title = L"device lost test", .width = 640, .height = 480, .shown = false })
        {
            g_renderer = &GetRenderer();
            PushOverlay(ui = new ImGuiLayer(GetRenderer(), GetWindow()));        // (the application's from here on)
            PushLayer(steps = new Steps);
        }
        void OnUIFrameBegin() override { ui->Begin(); }
        void OnUIFrameEnd() override { ui->End(); steps->Drawn(); }
        ImGuiLayer* ui = nullptr;
        Steps* steps = nullptr;
    };
}

int main()
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    std::filesystem::current_path(std::filesystem::path(SHADER_DIR).parent_path().parent_path().parent_path());
    RHI::D3D11Device::SetMaker(MakeDevice);
    std::unique_ptr<TestApp> app;
    try { app = std::make_unique<TestApp>(); }
    catch (const std::exception& e) { std::printf("SKIPPED: no D3D11 device (%s)\n", e.what()); return 0; }
    Steps& s = *app->steps;
    CHECK(app->createLoop() == 7);
    std::printf("lost %d times, %d pictures compared, longest time without one %llu ms, longest step of the game %.0f ms\n", s.lost, s.compared, s.away, s.longest * 1000.0f);
    CHECK(s.lost == 5 && g_Devices.made == 6 && s.compared > 150);
    CHECK(s.away >= 850 && s.longest < 0.3f);        // that time did not go by in the game
    size_t red = 0, light = 0;                       // the cube and the letters were in those pictures
    for (size_t i = 0; i + 3 < s.before.size(); i += 4) { red += s.before[i] > 150 && s.before[i + 1] < 120; light += s.before[i] > 180 && s.before[i + 1] > 180; }
    CHECK(red > 1000 && light > 100);
    app.reset();
    std::printf(fails ? "%d CHECKS FAILED\n" : "all passed\n", fails);
    return fails ? 1 : 0;
}
