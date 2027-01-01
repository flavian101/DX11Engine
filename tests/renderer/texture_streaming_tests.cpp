// ============================================================================
// texture_streaming_tests: only as much of each picture on the graphics card as the view needs (TextureStreaming), and the same picture on screen.
//   - a wall with a detailed 2048 px picture: begins with its small levels, far away it stays small, close up it is there in full; each time
//     the frame is the one with the whole picture on the card
//   - a tiled, a stretched and a turned one; one behind the camera is not read
//   - a scene without pictures, or with nothing in it, has all it needs as soon as it was drawn, and not before
//   - too little memory: what is not seen gives its levels back, and what is seen goes on being drawn
//   - a cooked file that is gone is made again; another size in the picture's settings reaches the texture that is in use; switched off, all of
//     every picture is there
//
// Needs a D3D11 device. Where none can be created it prints SKIPPED and exits 0.
// ============================================================================
#include "camera/Camera.h"
#include "renderer/Renderer.h"
#include "renderer/Core/RenderView.h"
#include "RHI/GraphicsDevice.h"
#include "resources/material/Material.h"
#include "resources/mesh/Mesh.h"
#include "resources/texture/ImageLoader.h"
#include "resources/texture/TextureCache.h"
#include "resources/texture/TextureSettings.h"
#include "resources/texture/TextureStreaming.h"
#include "scene/Components.h"
#include "scene/Scene.h"
#include "scene/SceneFactory.h"
#include "scene/TransformSystem.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <thread>
#include <windows.h>

using namespace DXEngine;
using namespace DirectX;
namespace fs = std::filesystem;

static int fails = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); ++fails; } } while (0)

static constexpr int kView = 400;

// An uncompressed 32-bit TGA with something to see in every size
static std::string WritePicture(const fs::path& path, uint32_t size, uint32_t seed)
{
    std::vector<uint8_t> file(18 + size_t(size) * size * 4, 0);
    file[2] = 2;
    file[12] = file[14] = uint8_t(size & 0xff);
    file[13] = file[15] = uint8_t(size >> 8);
    file[16] = 32;
    file[17] = 0x28;
    uint8_t* p = file.data() + 18;
    uint32_t noise = seed * 2654435761u + 1;
    for (uint32_t y = 0; y < size; ++y)
        for (uint32_t x = 0; x < size; ++x, p += 4)
        {
            noise = noise * 1664525u + 1013904223u;
            p[0] = uint8_t(((x >> 5 ^ y >> 5) & 1) * 120 + (noise >> 25));
            p[1] = uint8_t(((x >> 2 ^ y >> 2) & 1) * 120 + (noise >> 26));
            p[2] = uint8_t(((x >> 8 ^ y >> 8) & 1) * 120 + (noise >> 27));
            p[3] = 255;
        }
    std::ofstream(path, std::ios::binary).write(reinterpret_cast<const char*>(file.data()), static_cast<std::streamsize>(file.size()));
    return path.generic_string();
}

int main()
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    std::filesystem::current_path(std::filesystem::path(SHADER_DIR).parent_path().parent_path().parent_path());
    HWND window = CreateWindowExA(0, "STATIC", "texture streaming test", WS_OVERLAPPEDWINDOW, 0, 0, 320, 240, nullptr, nullptr, GetModuleHandleA(nullptr), nullptr);
    Renderer renderer;
    if (!window || !renderer.Init(window, 320, 240)) { std::printf("SKIPPED: no D3D11 device\n"); return 0; }
    renderer.SetVSync(false);
    const auto device = renderer.GetDevice();
    RenderEnvironment e;
    e.toneMapper = ToneMapper::Linear;
    e.bloom.enabled = false;
    e.ambientOcclusion.enabled = false;
    e.autoExposure.enabled = false;
    renderer.SetEnvironment(e);

    const fs::path root = fs::temp_directory_path() / "dxengine_texture_streaming_tests";
    std::error_code ec;
    fs::remove_all(root, ec);
    fs::create_directories(root);
    TextureCache::SetDirectory((root / "cache").generic_string());
    const std::string bricks = WritePicture(root / "bricks.tga", 2048, 1), stone = WritePicture(root / "stone.tga", 2048, 2);

    // the wall faces the camera, which looks along +z or back along -z
    Scene scene;
    auto camera = std::make_shared<Camera>();
    camera->SetProjectionParams(0.8f, 1.0f, 0.05f, 500.0f);
    auto view = renderer.CreateView("texture streaming");
    view->SetSize(kView, kView);
    view->SetAntiAliasing(AntiAliasing::Off);
    const auto look = MaterialFactory::CreateUnlitMaterial("wall");
    Entity wall = SceneFactory::CreateCube(scene, device, "Wall", 2.0f, look);

    const auto draw = [&](bool read = true)
    {
        TransformSystem::Update(scene);
        camera->GetViewMatrix4X4();
        camera->GetProjection4X4();
        renderer.Render(*view, &scene, camera);
        std::vector<uint8_t> rgba;
        if (read) device->ReadTexture(view->GetTexture(), 0, 0, rgba);
        renderer.Present();
        return rgba;
    };
    const auto settle = [&]
    {
        TextureStreaming::Expect();
        const auto start = std::chrono::steady_clock::now();
        while (std::chrono::steady_clock::now() - start < std::chrono::seconds(20))
        {
            draw(false);
            if (TextureStreaming::Settled()) return true;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        return false;
    };
    // (the finished picture is dithered, by one step at most and another way each time: that much is no difference)
    const auto different = [](const std::vector<uint8_t>& a, const std::vector<uint8_t>& b)
    {
        if (a.empty() || a.size() != b.size()) return -1;
        int n = 0;
        for (size_t i = 0; i < a.size(); i += 4) n += std::abs(a[i] - b[i]) > 1 || std::abs(a[i + 1] - b[i + 1]) > 1 || std::abs(a[i + 2] - b[i + 2]) > 1;
        return n;
    };
    struct Place { const char* name; float distance; XMFLOAT2 tiles; XMFLOAT3 scale; float turn; };
    const Place places[] = {
        { "far",       60.0f, { 1, 1 }, { 1, 1, 1 }, 0.0f },
        { "nearer",     9.0f, { 1, 1 }, { 1, 1, 1 }, 0.5f },
        { "tiled",      9.0f, { 6, 6 }, { 1, 1, 1 }, 0.3f },
        { "stretched", 12.0f, { 1, 1 }, { 4, 1, 1 }, 0.2f },
        { "edge on",    6.0f, { 1, 1 }, { 1, 1, 3 }, 1.2f },
        { "close",      1.2f, { 1, 1 }, { 1, 1, 1 }, 0.0f },
    };
    const auto stand = [&](const Place& p)
    {
        camera->SetPosition({ 0, 0, p.distance });
        camera->SetRotation({ 0, 0, 0 });
        look->SetTextureScale(p.tiles);
        TransformComponent& t = wall.Get<TransformComponent>();
        t.scale = p.scale;
        t.rotation = { 0, std::sin(p.turn * 0.5f), 0, std::cos(p.turn * 0.5f) };
    };

    // ---- nothing in view has a picture: there is nothing to wait for (a game's cover stays on until this is settled). But only once it was drawn.
    TextureStreaming::SetSettings({ .enabled = true, .memory = 512ull << 20 });
    camera->SetPosition({ 0, 0, 9 });
    const auto framesToSettle = [&](Scene* drawn)
    {
        TextureStreaming::Expect();
        for (int i = 0; i < 40; ++i)
        {
            if (TextureStreaming::Settled()) return i;
            TransformSystem::Update(scene);
            if (drawn) renderer.Render(*view, drawn, camera);
            renderer.Present();
        }
        return -1;
    };
    Scene nothing;
    CHECK(framesToSettle(nullptr) == -1);                                                       // nobody looked: nobody knows
    const int plain = framesToSettle(&scene), empty = framesToSettle(&nothing);
    std::printf("without pictures settled after %d frames, with nothing at all after %d\n", plain, empty);
    CHECK(plain > 0 && plain <= 12 && empty > 0 && empty <= 12);
    CHECK(framesToSettle(nullptr) == -1);                                                       // ... and again for whatever is looked at next
    TextureStreaming::SetSettings({});

    // ---- the whole picture on the card
    std::vector<std::vector<uint8_t>> whole;
    {
        const auto texture = ImageLoader::LoadForSlot(*device, bricks, TextureSlot::Diffuse, true, true);
        CHECK(texture && texture->GetFirstLevel() == 0 && texture->GetWidth() == 2048 && texture->GetFormat() == RHI::TextureFormat::BC7_SRGB);
        look->SetTexture(TextureSlot::Diffuse, texture);
        for (const Place& p : places) { stand(p); draw(false); whole.push_back(draw()); }
        CHECK(different(whole.front(), whole.back()) > kView * kView / 3);
    }

    // ---- ... and only as much as is needed: each place from the beginning
    TextureStreaming::SetSettings({ .enabled = true, .memory = 512ull << 20 });
    uint32_t before = 99;
    for (size_t i = 0; i < std::size(places); ++i)
    {
        const auto texture = ImageLoader::LoadForSlot(*device, bricks, TextureSlot::Diffuse, true, true);
        CHECK(texture && texture->GetFirstLevel() == 3 && texture->GetWidth() == 2048 && texture->GetHeight() == 2048 && texture->GetMipLevels() == 12);
        CHECK(texture && texture->GetMemoryUsage() < 100000);                                  // (of 5.6 MB)
        look->SetTexture(TextureSlot::Diffuse, texture);
        stand(places[i]);
        CHECK(settle());
        const int off = different(whole[i], draw());
        std::printf("%-10s from level %u on, %.2f MB; %d of %d pixels differ\n", places[i].name, texture->GetFirstLevel(), texture->GetMemoryUsage() / 1048576.0, off, kView * kView);
        CHECK(off == 0);
        if (i == 0) before = texture->GetFirstLevel();
        if (std::string(places[i].name) == "close") CHECK(texture->GetFirstLevel() == 0);
    }
    CHECK(before == 3);

    // ---- behind the camera nothing is read; and what was read stays when one looks away
    const auto first = ImageLoader::LoadForSlot(*device, bricks, TextureSlot::Diffuse, true, true), second = ImageLoader::LoadForSlot(*device, stone, TextureSlot::Diffuse, true, true);
    look->SetTextureScale({ 1, 1 });
    look->SetTexture(TextureSlot::Diffuse, first);
    const auto otherLook = MaterialFactory::CreateUnlitMaterial("other wall");
    otherLook->SetTexture(TextureSlot::Diffuse, second);
    Entity other = SceneFactory::CreateCube(scene, device, "Other", 2.0f, otherLook);
    other.Get<TransformComponent>().position = { 0, 0, 10 };
    stand({ "between", 5.0f, { 1, 1 }, { 1, 1, 1 }, 0.0f });
    camera->SetPosition({ 0, 0, 1.3f });
    CHECK(settle());
    CHECK(first->GetFirstLevel() == 0 && second->GetFirstLevel() == 3);
    camera->SetPosition({ 0, 0, 8.7f });
    camera->SetRotation({ 0, XM_PI, 0 });
    CHECK(settle());
    CHECK(first->GetFirstLevel() == 0 && second->GetFirstLevel() == 0);

    // ---- no room for both in full: the one that is not seen gives back, not the one that is
    const std::vector<uint8_t> sharp = draw();
    TextureStreaming::SetSettings({ .enabled = true, .memory = 7ull << 20 });
    for (int i = 0; i < 300; ++i) draw(false);
    CHECK(settle());
    CHECK(first->GetFirstLevel() == 3 && second->GetFirstLevel() == 0 && different(sharp, draw()) == 0);
    const TextureStreaming::Stats stats = TextureStreaming::GetStats();
    CHECK(stats.pictures == 2 && stats.whole == 1 && stats.held <= (7ull << 20) && stats.all > (10ull << 20) && stats.tooCoarse == 0);
    // not even for one: it stays as fine as there is room for, and nothing goes back and forth
    TextureStreaming::SetSettings({ .enabled = true, .memory = 2ull << 20 });
    camera->SetPosition({ 0, 0, 1.3f });
    camera->SetRotation({ 0, 0, 0 });
    for (int i = 0; i < 300; ++i) draw(false);
    CHECK(settle());
    const uint32_t little = first->GetFirstLevel();
    CHECK(little == 1 && TextureStreaming::GetStats().held <= (2ull << 20) && TextureStreaming::GetStats().tooCoarse == 1);
    for (int i = 0; i < 60; ++i) { draw(false); CHECK(first->GetFirstLevel() == little); }

    // ---- its cooked file is gone: the picture is read and cooked again
    TextureStreaming::SetSettings({ .enabled = true, .memory = 512ull << 20 });
    const std::string cooked = TextureCache::CookedFileFor(bricks, TextureColorSpace::SRGB, 0, true);
    CHECK(fs::remove(cooked, ec));
    CHECK(settle());
    CHECK(first->GetFirstLevel() == 0 && first->GetWidth() == 2048 && fs::exists(cooked));

    // ---- another largest size: the texture in use changes, nobody has to be told
    std::string error;
    CHECK(TextureSettings::SaveFor(bricks, { 512 }, &error) && TextureStreaming::ReadAgain(device, bricks) >= 1);
    TextureStreaming::Finish(device);
    CHECK(settle());
    CHECK(look->GetTexture(TextureSlot::Diffuse) == first && first->GetWidth() == 512 && first->GetMipLevels() == 10 && first->GetFirstLevel() == 0 && second->GetWidth() == 2048);
    const std::vector<uint8_t> limited = draw();
    CHECK(TextureSettings::SaveFor(bricks, {}) && !fs::exists(TextureSettings::FileFor(bricks)) && TextureStreaming::ReadAgain(device, bricks) >= 1);
    TextureStreaming::Finish(device);
    CHECK(settle());
    CHECK(first->GetWidth() == 2048 && first->GetFirstLevel() == 0 && different(limited, draw()) > 1000);

    // ---- switched off: all of every picture, whatever is seen
    const auto third = ImageLoader::LoadForSlot(*device, stone, TextureSlot::Diffuse, true, true);
    CHECK(third->GetFirstLevel() == 3);
    TextureStreaming::SetSettings({});
    draw(false);
    TextureStreaming::Finish(device);
    CHECK(third->GetFirstLevel() == 0 && first->GetFirstLevel() == 0 && second->GetFirstLevel() == 0);

    view.reset();
    TextureCache::SetDirectory("");
    renderer.Shutdown();
    TextureCache::ReleaseEncoder();
    fs::remove_all(root, ec);
    std::printf(fails ? "%d FAILED\n" : "texture_streaming_tests passed\n", fails);
    return fails ? 1 : 0;
}
