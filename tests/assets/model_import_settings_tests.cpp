// Per-model import settings (ModelImportSettings: the "<file>.import" next to a model) and what they turn into, without a GPU:
// the loader options, the file's text, a model turned from Z-up, its size in metres, and a texture capped at a size.
#include "assets/model/ModelImportSettings.h"
#include "assets/model/ModelImporter.h"
#include "assets/model/ModelAsset.h"
#include "resources/mesh/Mesh.h"
#include "resources/mesh/MeshResource.h"
#include "resources/texture/ImageMips.h"
#include <DirectXMath.h>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>

using namespace DXEngine;
using namespace DirectX;

static int g_failed = 0;
#define CHECK(c) do { if (!(c)) { std::printf("  FAILED line %d: %s\n", __LINE__, #c); ++g_failed; } } while (0)
static bool Near(float a, float b, float e = 1e-4f) { return std::fabs(a - b) <= e; }

static void TestDefaultsAndLoadOptions()
{
    ModelImportSettings s;
    CHECK(s.IsDefault());
    ModelLoadOptions o = s.ToLoadOptions();
    CHECK(o.useFileUnit && o.globalScale == 1.0f && !o.zUp && o.maxTextureSize == 0);

    s.unit = ModelImportSettings::Unit::Centimetres;             // the file's numbers are centimetres, whatever it says
    o = s.ToLoadOptions();
    CHECK(!o.useFileUnit && Near(o.globalScale, 0.01f));
    s.unit = ModelImportSettings::Unit::Inches;
    CHECK(Near(s.ToLoadOptions().globalScale, 0.0254f));
    s.unit = ModelImportSettings::Unit::Custom; s.customScale = 2.5f;
    CHECK(Near(s.ToLoadOptions().globalScale, 2.5f));
    ModelLoadOptions base; base.globalScale = 2.0f;               // a scale already asked for is kept, times the unit
    CHECK(Near(s.ToLoadOptions(base).globalScale, 5.0f));

    s = {};
    s.up = ModelImportSettings::UpAxis::Z;
    s.maxTextureSize = 1024;
    o = s.ToLoadOptions();
    CHECK(o.useFileUnit && o.zUp && o.maxTextureSize == 1024 && !s.IsDefault());

    // the options' key tells every difference apart (the loader's cache)
    ModelLoadOptions a, b;
    b.zUp = true;
    CHECK(a.Key() != b.Key());
    b = a; b.maxTextureSize = 512;
    CHECK(a.Key() != b.Key());
    b = a; b.useFileUnit = false;
    CHECK(a.Key() != b.Key());
    b = a; b.lodLevels = 2;
    CHECK(a.Key() != b.Key());
    b = a; b.lodReduction = 0.3f;
    CHECK(a.Key() != b.Key());
    b = a; b.fileLods = false;
    CHECK(a.Key() != b.Key());
    b = a; b.keepParts = true;
    CHECK(a.Key() != b.Key());
    b = a; b.vertexColors = VertexColorUse::Off;
    CHECK(a.Key() != b.Key());
    b = a; b.loadLights = false;
    CHECK(a.Key() != b.Key());
    b = a; b.lightStrength = 2.0f;
    CHECK(a.Key() != b.Key());
    b = a; b.loadEffects = false;
    CHECK(a.Key() != b.Key());
    b = a; b.collisionByName = false;
    CHECK(a.Key() != b.Key());

    // levels of detail reach the loader
    ModelImportSettings lod;
    lod.lodLevels = 0;
    lod.lodReduction = 0.25f;
    CHECK(!lod.IsDefault() && lod.ToLoadOptions().lodLevels == 0 && lod.ToLoadOptions().lodReduction == 0.25f);
    CHECK(ModelImportSettings{}.ToLoadOptions().lodLevels == 4);
    CHECK(a.Key() == ModelLoadOptions{}.Key());
}

static void CheckOptions(const ModelLoadOptions& o)
{
    CHECK(!o.fileLods && o.keepParts && o.vertexColors == VertexColorUse::On && !o.loadLights && o.lightStrength == 0.25f && !o.loadEffects && !o.collisionByName);
}

static void TestTextRoundTripAndBadLines()
{
    ModelImportSettings s;
    s.unit = ModelImportSettings::Unit::Custom;
    s.customScale = 0.125f;
    s.up = ModelImportSettings::UpAxis::Z;
    s.maxTextureSize = 2048;
    s.lodLevels = 2;
    s.lodReduction = 0.3f;
    s.fileLods = false;
    s.keepParts = true;
    s.vertexColors = VertexColorUse::On;
    s.lights = false;
    s.lightStrength = 0.25f;
    s.effects = false;
    s.collision = false;
    CheckOptions(s.ToLoadOptions());
    std::vector<std::string> problems;
    CHECK(ModelImportSettings::Parse(s.Format(), &problems) == s && problems.empty());

    for (ModelImportSettings::Unit u : { ModelImportSettings::Unit::File, ModelImportSettings::Unit::Metres, ModelImportSettings::Unit::Centimetres,
                                         ModelImportSettings::Unit::Millimetres, ModelImportSettings::Unit::Inches, ModelImportSettings::Unit::Feet })
    {
        ModelImportSettings one; one.unit = u;
        CHECK(ModelImportSettings::Parse(one.Format()) == one);
    }

    // junk is reported and skipped; what is good on the other lines is kept
    problems.clear();
    const ModelImportSettings r = ModelImportSettings::Parse(
        "# comment\n\n  unit = cm  \nup=sideways\nscale=-3\nmax_texture=1000\ncolour=red\nno equals sign\nmax_texture=512\nlod_levels=9\nlod_reduction=1.5\nlod_levels=3\r\nlights=maybe\nvertex_colors=blue\nlight_strength=0\nkeep_parts=1\n", &problems);
    CHECK(r.unit == ModelImportSettings::Unit::Centimetres);
    CHECK(r.up == ModelImportSettings::UpAxis::File);
    CHECK(r.customScale == 1.0f);
    CHECK(r.maxTextureSize == 512);
    CHECK(r.lodLevels == 3 && r.lodReduction == 0.5f);
    CHECK(r.keepParts && r.lights && r.vertexColors == VertexColorUse::Auto && r.lightStrength == 1.0f);
    CHECK(problems.size() == 10);
    CHECK(ModelImportSettings::Parse("") == ModelImportSettings{});
}

static void TestFileNextToTheModel()
{
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / "dx_model_import_settings_tests";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    const std::string model = (dir / "ship.gltf").string();
    CHECK(ModelImportSettings::FileFor(model) == model + ".import");

    CHECK(ModelImportSettings::LoadFor(model).IsDefault());          // no file: the defaults

    ModelImportSettings s;
    s.unit = ModelImportSettings::Unit::Feet;
    std::string error;
    CHECK(ModelImportSettings::SaveFor(model, s, &error) && error.empty());
    CHECK(std::filesystem::exists(ModelImportSettings::FileFor(model)));
    CHECK(ModelImportSettings::LoadFor(model) == s);

    CHECK(ModelImportSettings::SaveFor(model, ModelImportSettings{}, &error));   // back to the defaults: no file is left
    CHECK(!std::filesystem::exists(ModelImportSettings::FileFor(model)));
    CHECK(ModelImportSettings::SaveFor(model, ModelImportSettings{}, &error));   // and removing nothing is fine

    { std::ofstream bad(ModelImportSettings::FileFor(model)); bad << "unit=parsecs\nup=z\n"; }
    std::vector<std::string> problems;
    const ModelImportSettings loaded = ModelImportSettings::LoadFor(model, &problems);
    CHECK(loaded.up == ModelImportSettings::UpAxis::Z && loaded.unit == ModelImportSettings::Unit::File && problems.size() == 1);

    std::filesystem::remove_all(dir);
}

// A Z-up file comes in mirrored to left-handed (z -> -z), so its up is -Z: the turn makes that +Y, and the file's +Y becomes +Z.
static void TestZUpTurn()
{
    ModelAsset asset;
    asset.AddNode("root", -1, XMFLOAT4X4(1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 3, 1));   // the root stands at z = 3
    asset.TurnZUpToYUp();
    const ModelNode& root = asset.nodes[0];
    const XMVECTOR q = XMLoadFloat4(&root.rotation);
    XMFLOAT3 up, back;
    XMStoreFloat3(&up, XMVector3Rotate(XMVectorSet(0, 0, -1, 0), q));
    XMStoreFloat3(&back, XMVector3Rotate(XMVectorSet(0, 1, 0, 0), q));
    CHECK(Near(up.x, 0) && Near(up.y, 1) && Near(up.z, 0));
    CHECK(Near(back.x, 0) && Near(back.y, 0) && Near(back.z, 1));
    CHECK(Near(root.position.x, 0) && Near(root.position.y, -3) && Near(root.position.z, 0));    // its offset turns with it

    ModelAsset empty;
    empty.TurnZUpToYUp();                                            // nothing to turn: no crash
    CHECK(empty.nodes.empty());
}

static void TestBoundsInMetres()
{
    ModelAsset asset;
    CHECK(asset.AddNode("root", -1, XMFLOAT4X4(1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1)) == 0);
    XMFLOAT3 lo, hi;
    CHECK(!asset.ComputeBounds(lo, hi));                             // no meshes: nothing to measure

    const uint32_t cube = asset.AddMesh("cube", Mesh::CreateCube(nullptr, 1.0f));
    XMFLOAT4X4 child;
    XMStoreFloat4x4(&child, XMMatrixTranslation(10.0f, 0.0f, 0.0f));
    const uint32_t a = asset.AddNode("a", 0, XMFLOAT4X4(1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1));
    const uint32_t b = asset.AddNode("b", 0, child);
    asset.AttachMesh(a, cube);
    asset.AttachMesh(b, cube);                                       // the same mesh twice, 10 m apart
    CHECK(asset.ComputeBounds(lo, hi));
    const XMFLOAT3 one = asset.meshes[cube].mesh->GetBoundingBox().max;
    const XMFLOAT3 neg = asset.meshes[cube].mesh->GetBoundingBox().min;
    CHECK(Near(hi.x - lo.x, 10.0f + (one.x - neg.x)) && Near(hi.y - lo.y, one.y - neg.y));

    asset.ApplyScale(0.01f);                                         // the root's scale is part of it: cm -> m
    CHECK(asset.ComputeBounds(lo, hi));
    CHECK(Near(hi.x - lo.x, 0.01f * (10.0f + (one.x - neg.x)), 1e-5f));

    CHECK(ModelImporter::FormatSize(12.4f, 3.1f, 140.0f) == "12.4 x 3.10 x 140 m");
    CHECK(ModelImporter::FormatSize(0.25f, 0.5f, 0.1f) == "25.0 x 50.0 x 10.0 cm");
}

// A texture capped at a size is the matching mip of itself (same filter), and smaller ones are left alone.
static void TestTextureCap()
{
    const uint32_t w0 = 8, h0 = 4;
    std::vector<uint8_t> image(w0 * h0 * 4);
    for (size_t i = 0; i < image.size(); ++i) image[i] = static_cast<uint8_t>((i * 37) % 251);

    std::vector<uint8_t> chain = image;
    ImageMips::AppendMipChain(chain, w0, h0, TextureColorSpace::SRGB);
    const size_t level2 = (8 * 4 + 4 * 2) * 4;                       // level 2 is 2 x 1

    std::vector<uint8_t> capped = image;
    uint32_t w = w0, h = h0;
    CHECK(ImageMips::ShrinkToFit(capped, w, h, 2, TextureColorSpace::SRGB) == 2);
    CHECK(w == 2 && h == 1 && capped.size() == 2 * 1 * 4);
    CHECK(std::equal(capped.begin(), capped.end(), chain.begin() + level2));

    std::vector<uint8_t> same = image;
    w = w0; h = h0;
    CHECK(ImageMips::ShrinkToFit(same, w, h, 8, TextureColorSpace::Linear) == 0 && w == 8 && h == 4 && same == image);
    CHECK(ImageMips::ShrinkToFit(same, w, h, 0, TextureColorSpace::Linear) == 0 && same == image);    // 0: no limit

    // the halving written into the same buffer gives what the mip chain (separate buffers) gives, for data too
    std::vector<uint8_t> dataChain = image;
    ImageMips::AppendMipChain(dataChain, w0, h0, TextureColorSpace::Linear);
    std::vector<uint8_t> dataCapped = image;
    w = w0; h = h0;
    ImageMips::ShrinkToFit(dataCapped, w, h, 4, TextureColorSpace::Linear);
    CHECK(w == 4 && h == 2 && std::equal(dataCapped.begin(), dataCapped.end(), dataChain.begin() + 8 * 4 * 4));
}

int main()
{
    struct Test { const char* name; void (*fn)(); };
    const Test tests[] = {
        { "settings: defaults and the loader options",   TestDefaultsAndLoadOptions },
        { "settings: the text, and lines it cannot use",  TestTextRoundTripAndBadLines },
        { "settings: the file next to the model",         TestFileNextToTheModel },
        { "asset: a Z-up model turned to Y-up",           TestZUpTurn },
        { "asset: its size in metres",                    TestBoundsInMetres },
        { "textures: capped at a size",                   TestTextureCap },
    };
    for (const Test& t : tests)
    {
        const int before = g_failed;
        t.fn();
        std::printf("%s  %s\n", g_failed == before ? "PASS" : "FAIL", t.name);
    }
    std::printf(g_failed ? "\n%d check(s) FAILED\n" : "\nAll model import settings tests passed\n", g_failed);
    return g_failed ? 1 : 0;
}
