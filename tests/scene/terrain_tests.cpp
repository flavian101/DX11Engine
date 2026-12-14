// Terrain: TerrainSettings -> the ground (noise, or a 16-bit heightmap), and the mesh made from it. No GPU, no window, no files:
// heightmap "files" are bytes in memory, handed to the builder through the same FileReader the engine uses for real files.
#include "scene/Scene.h"
#include "scene/SceneFactory.h"
#include "scene/terrain/TerrainBuilder.h"
#include "scene/terrain/Heightfield.h"
#include "resources/mesh/Mesh.h"
#include "resources/material/Material.h"
#include "resources/texture/ImageDecode.h"
#include <cmath>
#include <cstdio>
#include <limits>
#include <map>

using namespace DXEngine;

static int g_failed = 0;
#define CHECK(cond) do { if (!(cond)) { std::printf("  FAILED line %d: %s\n", __LINE__, #cond); ++g_failed; } } while (0)
static bool Near(float a, float b, float e = 1e-3f) { return std::fabs(a - b) < e; }

// a 4 x 2 picture of 16-bit grey (row 0 = top): 0 1 32768 65535 / 65535 32768 1 0, and a 2 x 2 picture of 8-bit grey: 0 128 / 255 64
static const uint8_t kPng16[] = {
    0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A, 0x00, 0x00, 0x00, 0x0D, 0x49, 0x48, 0x44, 0x52,
    0x00, 0x00, 0x00, 0x04, 0x00, 0x00, 0x00, 0x02, 0x10, 0x00, 0x00, 0x00, 0x00, 0x0A, 0x53, 0xFE,
    0xFC, 0x00, 0x00, 0x00, 0x17, 0x49, 0x44, 0x41, 0x54, 0x78, 0x9C, 0x63, 0x60, 0x60, 0x60, 0x60,
    0x6C, 0x60, 0xF8, 0xFF, 0x1F, 0x88, 0x1A, 0x80, 0x4C, 0x06, 0x06, 0x00, 0x2D, 0x7F, 0x04, 0xFF,
    0xC8, 0xA2, 0xB5, 0x69, 0x00, 0x00, 0x00, 0x00, 0x49, 0x45, 0x4E, 0x44, 0xAE, 0x42, 0x60, 0x82,
};

static const uint8_t kPng8[] = {
    0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A, 0x00, 0x00, 0x00, 0x0D, 0x49, 0x48, 0x44, 0x52,
    0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x02, 0x08, 0x00, 0x00, 0x00, 0x00, 0x57, 0xDD, 0x52,
    0xF8, 0x00, 0x00, 0x00, 0x0E, 0x49, 0x44, 0x41, 0x54, 0x78, 0x9C, 0x63, 0x60, 0x68, 0x60, 0xF8,
    0xEF, 0x00, 0x00, 0x04, 0x44, 0x01, 0xC0, 0xEA, 0x6A, 0xE1, 0xDF, 0x00, 0x00, 0x00, 0x00, 0x49,
    0x45, 0x4E, 0x44, 0xAE, 0x42, 0x60, 0x82,
};

static std::vector<uint8_t> Raw16(std::initializer_list<uint16_t> values)       // little endian, whatever this machine is
{
    std::vector<uint8_t> bytes;
    for (const uint16_t v : values) { bytes.push_back(static_cast<uint8_t>(v & 0xFF)); bytes.push_back(static_cast<uint8_t>(v >> 8)); }
    return bytes;
}

// "files" in memory
using Files = std::map<std::string, std::vector<uint8_t>>;
static TerrainBuilder::FileReader ReaderOf(const Files& files)
{
    return [&files](const std::string& path, std::vector<uint8_t>& bytes)
    {
        const auto it = files.find(path);
        if (it == files.end()) return false;
        bytes = it->second;
        return true;
    };
}

static TerrainSettings FromPicture(const std::string& file, uint32_t columns = 0, uint32_t rows = 0)
{
    TerrainSettings s;
    s.source = TerrainSettings::Source::Heightmap;
    s.heightmap = file; s.columns = columns; s.rows = rows;
    s.spacing = 1.0f; s.baseHeight = 0.0f; s.heightScale = 6553.5f;          // 6553.5 m for white: a sample of value v is v / 10 metres
    return s;
}

static void TestSettingsAreBroughtIntoRange()
{
    TerrainSettings fine;
    CHECK(!fine.Sanitize());                                      // the defaults are inside every limit

    TerrainSettings wild;
    wild.columns = 5000; wild.rows = 1; wild.spacing = -3.0f; wild.uvRepeat = 0.0f; wild.octaves = 0; wild.heightScale = -1.0f;
    CHECK(wild.Sanitize());
    CHECK(wild.columns == TerrainSettings::kMaxSamples && wild.rows == TerrainSettings::kMinSamples);
    CHECK(wild.spacing >= 0.01f && wild.uvRepeat >= 0.01f && wild.octaves == 1 && wild.heightScale == 0.0f);

    // NaN and infinity cannot be clamped to anything sensible: they become the defaults
    TerrainSettings bad;
    bad.spacing = std::numeric_limits<float>::quiet_NaN();
    bad.amplitude = std::numeric_limits<float>::infinity();
    bad.baseHeight = -std::numeric_limits<float>::infinity();
    CHECK(bad.Sanitize());
    CHECK(Near(bad.spacing, 1.5f) && Near(bad.amplitude, 12.0f) && Near(bad.baseHeight, 0.0f));

    // 0 samples means "as many as the picture has": kept for a heightmap, meaningless (so raised to the minimum) for noise
    TerrainSettings picture; picture.source = TerrainSettings::Source::Heightmap; picture.columns = picture.rows = 0;
    CHECK(!picture.Sanitize() && picture.columns == 0 && picture.rows == 0);
    TerrainSettings noise; noise.columns = noise.rows = 0;
    CHECK(noise.Sanitize() && noise.columns == TerrainSettings::kMinSamples && noise.rows == TerrainSettings::kMinSamples);

    TerrainSettings a, b;
    CHECK(a == b); b.seed = 4; CHECK(a != b);
}

static void TestNoiseTerrainIsTheNoiseHeightfield()
{
    // the settings that ForestScene used to hard-code give exactly the ground it used to build
    TerrainSettings s;                                            // 129 x 129, 1.5 m, seed 3, 12 m, 60 m, 4 octaves
    std::string error;
    auto field = TerrainBuilder::BuildHeightfield(s, nullptr, &error);
    CHECK(field && error.empty());
    Heightfield direct(129, 129, 1.5f);
    direct.FillNoise(3, 12.0f, 60.0f, 4);
    bool same = field != nullptr;
    for (uint32_t r = 0; field && r < 129; ++r)
        for (uint32_t c = 0; c < 129; ++c) same = same && field->At(c, r) == direct.At(c, r);
    CHECK(same);

    // the same settings always give the same ground; another seed gives other hills; settings out of range are repaired
    auto again = TerrainBuilder::BuildHeightfield(s, nullptr, &error);
    CHECK(again && field && again->At(40, 77) == field->At(40, 77));
    TerrainSettings other = s; other.seed = 4;
    auto different = TerrainBuilder::BuildHeightfield(other, nullptr, &error);
    CHECK(different && field && different->At(40, 77) != field->At(40, 77));
    TerrainSettings broken = s; broken.columns = 0; broken.rows = 99999;
    auto repaired = TerrainBuilder::BuildHeightfield(broken, nullptr, &error);
    CHECK(repaired && repaired->Columns() == TerrainSettings::kMinSamples && repaired->Rows() == TerrainSettings::kMaxSamples);
}

static void TestRawHeightmap()
{
    // 3 x 3, "as many samples as the picture has": brighter to the right, bright on top (the far side)
    Files files;
    files["hills.r16"] = Raw16({ 100, 200, 300,   100, 200, 300,   0, 100, 200 });
    std::string error;
    auto field = TerrainBuilder::BuildHeightfield(FromPicture("hills.r16"), ReaderOf(files), &error);
    CHECK(field && error.empty());
    CHECK(field && field->Columns() == 3 && field->Rows() == 3);
    CHECK(field && Near(field->At(2, 1), 30.0f) && Near(field->At(0, 0), 0.0f) && Near(field->At(2, 2), 30.0f));
    CHECK(field && Near(field->Width(), 2.0f));                   // spacing 1 m: 3 samples = 2 m

    // a different grid than the picture: resampled; base and scale apply
    TerrainSettings s = FromPicture("hills.r16", 5, 5);
    s.baseHeight = 10.0f; s.heightScale = 6553.5f * 1.5f;                         // 0.15 m per unit, above 10 m (the limit is 10000 m)
    auto bigger = TerrainBuilder::BuildHeightfield(s, ReaderOf(files), &error);
    CHECK(bigger && bigger->Columns() == 5 && Near(bigger->At(0, 0), 10.0f) && Near(bigger->At(4, 2), 10.0f + 300.0f * 0.15f));

    // the extension is not case sensitive; ".raw" is the same format
    files["HILLS.R16"] = files["hills.r16"];
    files["ground.raw"] = files["hills.r16"];
    CHECK(TerrainBuilder::BuildHeightfield(FromPicture("HILLS.R16"), ReaderOf(files), &error) != nullptr);
    CHECK(TerrainBuilder::BuildHeightfield(FromPicture("ground.raw"), ReaderOf(files), &error) != nullptr);
}

static void TestPngHeightmaps()
{
    Files files;
    files["a.png"] = std::vector<uint8_t>(kPng16, kPng16 + sizeof(kPng16));
    files["b.png"] = std::vector<uint8_t>(kPng8, kPng8 + sizeof(kPng8));

    // the decoder itself: 16 bits stay 16 bits, row 0 is the top
    const ImageDecode::Gray16Image png16 = ImageDecode::DecodeGray16Memory(kPng16, sizeof(kPng16), "a.png");
    CHECK(png16.ok() && png16.width == 4 && png16.height == 2);
    CHECK(png16.samples.size() == 8 && png16.samples[0] == 0 && png16.samples[1] == 1 && png16.samples[2] == 32768 && png16.samples[3] == 65535);
    CHECK(png16.samples.size() == 8 && png16.samples[4] == 65535 && png16.samples[7] == 0);

    // an 8-bit picture is widened (v * 257): it decodes, with the 256 steps it really has
    const ImageDecode::Gray16Image png8 = ImageDecode::DecodeGray16Memory(kPng8, sizeof(kPng8), "b.png");
    CHECK(png8.ok() && png8.width == 2 && png8.height == 2);
    CHECK(png8.samples.size() == 4 && png8.samples[0] == 0 && png8.samples[1] == 128 * 257 && png8.samples[2] == 65535 && png8.samples[3] == 64 * 257);

    // through the builder: the precision of ONE 16-bit step survives all the way to the metres (a step is 0.1 m here; 8 bits could not show it)
    std::string error;
    auto field = TerrainBuilder::BuildHeightfield(FromPicture("a.png"), ReaderOf(files), &error);
    CHECK(field && field->Columns() == 4 && field->Rows() == 2);
    // grid row 1 = the far side = the picture's TOP row: 0, 1, 32768, 65535
    CHECK(field && Near(field->At(0, 1), 0.0f) && Near(field->At(1, 1), 0.1f) && Near(field->At(2, 1), 3276.8f) && Near(field->At(3, 1), 6553.5f));
    CHECK(field && Near(field->At(0, 0), 6553.5f) && Near(field->At(3, 0), 0.0f));          // the bottom row
}

static void TestBuildErrorsSaySomething()
{
    Files files;
    files["tiny.png"]  = std::vector<uint8_t>(kPng8, kPng8 + sizeof(kPng8));
    files["odd.r16"]   = std::vector<uint8_t>(7, 1);                             // an odd number of bytes
    files["rect.r16"]  = Raw16({ 1, 2, 3, 4, 5, 6 });                            // 6 samples: not a square
    files["empty.r16"] = {};
    files["junk.png"]  = std::vector<uint8_t>{ 1, 2, 3, 4, 5, 6, 7, 8, 9, 10 };

    const auto fails = [&](TerrainSettings s, const char* mustMention)
    {
        std::string error;
        auto field = TerrainBuilder::BuildHeightfield(s, ReaderOf(files), &error);
        const bool ok = field == nullptr && error.find(mustMention) != std::string::npos;
        if (!ok) std::printf("    (error was: '%s')\n", error.c_str());
        return ok;
    };
    TerrainSettings none = FromPicture("");
    CHECK(fails(none, "no heightmap"));                                                  // nothing named
    CHECK(fails(FromPicture("missing.r16"), "could not be read"));                       // not there
    CHECK(fails(FromPicture("odd.r16"), "not a square"));
    CHECK(fails(FromPicture("rect.r16"), "not a square"));
    CHECK(fails(FromPicture("empty.r16"), "empty"));
    CHECK(fails(FromPicture("junk.png"), "could not decode"));

    std::string error;
    CHECK(TerrainBuilder::BuildHeightfield(FromPicture("tiny.png"), nullptr, &error) == nullptr && error.find("cannot be read") != std::string::npos);   // no reader at all
    CHECK(TerrainBuilder::BuildHeightfield(FromPicture("tiny.png"), ReaderOf(files), &error) != nullptr);                 // (2 x 2 is the smallest that works)

    // a file in the working directory that does not exist: the default reader says no, it does not throw
    std::vector<uint8_t> bytes;
    CHECK(!TerrainBuilder::ReadFile("no/such/heightmap.r16", bytes));
}

static void TestBuildMakesTheMeshToo()
{
    TerrainSettings s;
    s.columns = 9; s.rows = 5; s.spacing = 2.0f; s.amplitude = 4.0f; s.uvRepeat = 3.0f;
    TerrainBuild build = TerrainBuilder::Build(s, nullptr, nullptr);                 // no device: a mesh without GPU buffers
    CHECK(build.ok() && build.error.empty());
    CHECK(build.heightfield && build.heightfield->Columns() == 9 && build.heightfield->Rows() == 5);
    CHECK(build.chunks.size() == 1 && build.chunks[0].mesh && build.chunks[0].mesh->GetVertexCount() == 9u * 5u);     // one chunk, one vertex per sample

    TerrainBuild missing = TerrainBuilder::Build(FromPicture("nowhere.r16"), ReaderOf(Files{}), nullptr);
    CHECK(!missing.ok() && !missing.heightfield && missing.chunks.empty() && !missing.error.empty());
}

static void TestCreateTerrainFromSettings()
{
    Scene scene;
    TerrainSettings s;
    s.columns = 17; s.rows = 9; s.spacing = 2.0f; s.seed = 11;
    auto grass = MaterialFactory::CreateLitMaterial("grass");
    std::string error;
    Entity ground = SceneFactory::CreateTerrain(scene, nullptr, "Ground", s, grass, &error);
    CHECK(ground && error.empty());
    const TerrainComponent* t = ground ? ground.TryGet<TerrainComponent>() : nullptr;
    const MeshRendererComponent* r = ground ? ground.TryGet<MeshRendererComponent>() : nullptr;
    CHECK(t && t->settings == s && t->heightfield && t->heightfield->Columns() == 17 && !t->chunks.empty());
    CHECK(r && !r->mesh && r->materials.size() == 1 && r->materials[0] == grass);                     // its chunks are drawn, with the material given

    // settings out of range are repaired, and what is stored is what was built
    TerrainSettings wild; wild.columns = 99999; wild.rows = 3;
    Entity big = SceneFactory::CreateTerrain(scene, nullptr, "Big", wild);
    CHECK(big && big.Get<TerrainComponent>().settings.columns == TerrainSettings::kMaxSamples);
    CHECK(big && big.Get<TerrainComponent>().heightfield->Columns() == TerrainSettings::kMaxSamples);

    // a ground that cannot be built creates NOTHING (no half terrain in the scene) and says why
    const size_t before = scene.EntityCount();
    TerrainSettings missing = FromPicture("nowhere.r16");
    std::string why;
    Entity none = SceneFactory::CreateTerrain(scene, nullptr, "Nothing", missing, nullptr, &why);
    CHECK(!none && scene.EntityCount() == before && !why.empty());
}

static void TestSetTerrainRebuildsInPlace()
{
    Scene scene;
    TerrainSettings a; a.columns = 9; a.rows = 9; a.seed = 1;
    auto grass = MaterialFactory::CreateLitMaterial("grass");
    Entity ground = SceneFactory::CreateTerrain(scene, nullptr, "Ground", a, grass);
    auto& renderer = ground.Get<MeshRendererComponent>();
    renderer.castsShadows = false;                                  // a choice the user made: it must survive a rebuild
    const auto oldChunks = ground.Get<TerrainComponent>().chunks;
    const auto oldField = ground.Get<TerrainComponent>().heightfield;

    TerrainSettings b = a; b.seed = 2; b.columns = 17; b.rows = 17;
    CHECK(SceneFactory::SetTerrain(ground, b, TerrainBuilder::Build(b, nullptr, nullptr)));
    const TerrainComponent& t = ground.Get<TerrainComponent>();
    CHECK(t.settings == b && t.heightfield != oldField && !t.chunks.empty() && t.chunks[0].mesh != oldChunks[0].mesh && t.heightfield->Columns() == 17);
    CHECK(!renderer.mesh && t.chunks.size() == 1);                  // it draws the NEW ground (its chunks) ...
    CHECK(renderer.materials.size() == 1 && renderer.materials[0] == grass && !renderer.castsShadows);   // ... with what it had

    // a mesh the user chose on purpose is not taken away
    auto chosen = TerrainBuilder::Build(a, nullptr, nullptr).chunks[0].mesh;
    renderer.mesh = chosen;
    TerrainSettings c = b; c.seed = 3;
    CHECK(SceneFactory::SetTerrain(ground, c, TerrainBuilder::Build(c, nullptr, nullptr)));
    CHECK(renderer.mesh == chosen && ground.Get<TerrainComponent>().settings == c);

    // refusals change nothing: a failed build, and an entity that is no terrain
    const TerrainSettings kept = ground.Get<TerrainComponent>().settings;
    CHECK(!SceneFactory::SetTerrain(ground, a, TerrainBuild{}) && ground.Get<TerrainComponent>().settings == kept);
    Entity plain = scene.CreateEntity("plain");
    CHECK(!SceneFactory::SetTerrain(plain, a, TerrainBuilder::Build(a, nullptr, nullptr)));
    CHECK(!SceneFactory::SetTerrain(Entity{}, a, TerrainBuilder::Build(a, nullptr, nullptr)));
}

// A ground written as a heightmap picture and loaded again is the same ground, to the 1 part in 65535 the picture holds.
static void TestAHeightmapExportLoadsBack()
{
    Heightfield ground(97, 65, 2.0f);                                       // not square, rows and columns differ
    ground.FillNoise(11, 30.0f, 40.0f, 4);
    ground.At(0, 64) = -7.5f;                                               // the far left corner is the lowest
    ground.At(96, 0) = 52.0f;                                               // the near right corner the highest

    TerrainBuilder::ExportedHeightmap file;
    std::string error;
    CHECK(TerrainBuilder::EncodeHeightmap("hills.png", ground, file, &error) && error.empty());
    CHECK(file.baseHeight == -7.5f && file.heightScale == 59.5f);

    TerrainBuilder::Heightmap picture;
    CHECK(TerrainBuilder::DecodeHeightmap("hills.png", file.bytes, picture, &error));
    CHECK(picture.width == 97 && picture.height == 65);
    CHECK(picture.samples.front() == 0 && picture.samples.back() == 65535);  // the far side is the top of the picture
    Heightfield again(97, 65, 2.0f);
    again.FillFromGrid16(picture.samples.data(), picture.width, picture.height, file.baseHeight, file.heightScale);
    float worst = 0.0f;
    for (uint32_t row = 0; row < 65; ++row)
        for (uint32_t column = 0; column < 97; ++column)
            worst = std::max(worst, std::fabs(again.At(column, row) - ground.At(column, row)));
    CHECK(worst < 0.002f);

    // raw holds no size: only a square ground
    CHECK(!TerrainBuilder::EncodeHeightmap("hills.r16", ground, file, &error) && !error.empty() && file.bytes.empty());
    const Heightfield flat(33, 33, 1.0f);
    CHECK(TerrainBuilder::EncodeHeightmap("flat.R16", flat, file, &error) && file.bytes.size() == 33 * 33 * 2);
    CHECK(file.baseHeight == 0.0f && file.heightScale == 0.0f);              // flat: nothing to scale
    CHECK(TerrainBuilder::DecodeHeightmap("flat.r16", file.bytes, picture, &error) && picture.width == 33);

    // big enough for several blocks in the compressed stream
    Heightfield big(513, 513, 1.0f);
    big.FillNoise(3, 100.0f, 80.0f, 5);
    CHECK(TerrainBuilder::EncodeHeightmap("big.png", big, file, &error));
    CHECK(TerrainBuilder::DecodeHeightmap("big.png", file.bytes, picture, &error) && picture.width == 513 && picture.height == 513);
}

int main()
{
    TestSettingsAreBroughtIntoRange();
    TestNoiseTerrainIsTheNoiseHeightfield();
    TestRawHeightmap();
    TestPngHeightmaps();
    TestBuildErrorsSaySomething();
    TestBuildMakesTheMeshToo();
    TestCreateTerrainFromSettings();
    TestSetTerrainRebuildsInPlace();
    TestAHeightmapExportLoadsBack();
    std::printf(g_failed ? "terrain_tests: %d FAILED\n" : "terrain_tests: all passed\n", g_failed);
    return g_failed ? 1 : 0;
}
