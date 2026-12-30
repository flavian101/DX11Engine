// Materials without a GPU. The texture slot table (MaterialSlots) is the one description of a material texture slot,
// and these tests are what keeps it honest: ordering, uniqueness, registers, the generated #defines and HLSL
// declarations, and that a Material's texture mask can never disagree with the textures it holds. Also the colour-space
// aware mip generation (ImageMips): sRGB images are filtered in linear light, data images as plain numbers.
// And the shading model + render state split: what a material computes vs. how it is drawn.
#include "renderer/ConstantBufferTypes.h"
#include "resources/texture/ImageMips.h"
#include "resources/material/Material.h"
#include "resources/material/MaterialFields.h"
#include "resources/material/MaterialSetup.h"
#include "assets/model/processors/MaterialMapPlan.h"
#include "assets/model/GltfNotes.h"
#include <map>
#include "resources/material/MaterialSlots.h"
#include "resources/material/MaterialTypes.h"
#include "scene/terrain/TerrainLayers.h"
#include <fstream>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <filesystem>
#include <cstdio>
#include <random>
#include <set>
#include <sstream>
#include <string>
#include <vector>

using namespace DXEngine;

static int g_failed = 0;
#define CHECK(cond) do { if (!(cond)) { std::printf("  FAILED line %d: %s\n", __LINE__, #cond); ++g_failed; } } while (0)

// A texture that is only a handle: enough for a Material to hold.
struct FakeTexture : RHI::ITexture
{
    std::string name = "fake";
    const std::string& GetDebugName() const override { return name; }
    void SetDebugName(const std::string& n) override { name = n; }
    uint64_t GetGPUHandle() const override { return 0; }
    size_t GetMemoryUsage() const override { return 0; }
    bool IsValid() const override { return true; }
    RHI::TextureType GetType() const override { return RHI::TextureType::Texture2D; }
    RHI::TextureFormat GetFormat() const override { return RHI::TextureFormat::RGBA8_UNORM; }
    uint32_t GetWidth() const override { return 1; }
    uint32_t GetHeight() const override { return 1; }
    uint32_t GetDepth() const override { return 1; }
    uint32_t GetMipLevels() const override { return 1; }
    uint32_t GetArraySize() const override { return 1; }
    uint32_t GetSampleCount() const override { return 1; }
    bool Update(const void*, uint32_t, uint32_t) override { return true; }
    bool GenerateMips() override { return true; }
    bool ReadPixels(void*, uint32_t, uint32_t) override { return true; }
    void* GetNativeHandle() const override { return nullptr; }
};
static std::shared_ptr<RHI::ITexture> Tex() { return std::make_shared<FakeTexture>(); }

static bool IsIdentifier(const std::string& s)
{
    if (s.empty() || !(std::isalpha(static_cast<unsigned char>(s[0])) || s[0] == '_')) return false;
    for (char c : s) if (!(std::isalnum(static_cast<unsigned char>(c)) || c == '_')) return false;
    return true;
}

static std::vector<std::string> Lines(const std::string& text)
{
    std::vector<std::string> out; std::istringstream in(text); std::string l;
    while (std::getline(in, l)) out.push_back(l);
    return out;
}

static bool Contains(const std::string& hay, const std::string& needle) { return hay.find(needle) != std::string::npos; }
static int CountOf(const std::string& hay, const std::string& needle)
{
    int n = 0; for (size_t p = hay.find(needle); p != std::string::npos; p = hay.find(needle, p + needle.size())) ++n; return n;
}

// ----------------------------------------------------------------------------------------- the table
static void TestTableShape()
{
    const auto& rows = MaterialSlots::All();
    CHECK(rows.size() == kTextureSlotCount);                          // a slot without a row (or the reverse) fails here
    for (uint32_t i = 0; i < rows.size(); ++i)
    {
        CHECK(static_cast<uint32_t>(rows[i].slot) == i);              // row i IS slot i
        CHECK(MaterialSlots::Register(i) == i || (i >= kMaterialRegisterLimit && MaterialSlots::Register(i) > SRV_SceneBehind + 20 && MaterialSlots::Register(i) < 128));   // clear of the engine's
        CHECK(MaterialSlots::IsValid(rows[i].slot));
        CHECK(&MaterialSlots::Info(rows[i].slot) == &rows[i]);
    }
    CHECK(!MaterialSlots::IsValid(TextureSlot::Count));
    CHECK(!MaterialSlots::IsValid(static_cast<TextureSlot>(99)));
    CHECK(std::string(MaterialSlots::Name(static_cast<TextureSlot>(99))) == "?");
    CHECK(MaterialSlots::Register(31) == 31 && MaterialSlots::Register(static_cast<uint32_t>(TextureSlot::Transmission)) == 96);
}

static void TestTableNamesAreUniqueAndValid()
{
    std::set<std::string> names, hlsl, defines;
    for (const SlotInfo& r : MaterialSlots::All())
    {
        CHECK(names.insert(r.name).second);                           // two rows with one name would make logs ambiguous
        CHECK(hlsl.insert(r.hlslName).second);                        // ... two with one HLSL variable would not compile
        CHECK(defines.insert(r.define).second);                       // ... two with one define would switch both on together
        CHECK(IsIdentifier(r.name) && IsIdentifier(r.hlslName) && IsIdentifier(r.define));
        CHECK(std::string(r.define).rfind("HAS_", 0) == 0);
        const std::string type = r.hlslType;
        CHECK(type == "Texture2D" || type == "TextureCube" || type == "Texture2DArray");     // (arrays: the terrain's layers)
        CHECK((type == "TextureCube") == r.isCube);
    }
    // the derived switches must not collide with a slot define
    CHECK(defines.count("HAS_DETAIL_TEXTURES") == 0 && defines.count("ENABLE_PARALLAX_MAPPING") == 0);
}

static void TestEngineRegistersStayClear()
{
    // material textures are t0..t(Count-1); everything the engine binds itself must start above t31
    CHECK(SRV_Lights >= kMaterialRegisterLimit);
    CHECK(SRV_ShadowAtlas >= kMaterialRegisterLimit && SRV_ShadowViews >= kMaterialRegisterLimit);
    CHECK(SRV_ClusterRanges >= kMaterialRegisterLimit && SRV_LightIndices >= kMaterialRegisterLimit);
}

static void TestColourSpaceRule()
{
    // The rule: COLOURS are sRGB (albedo, emissive, detail albedo, the sky), DATA is linear (everything else).
    // Reading data as colour (or the other way round) silently changes the numbers, so the set is pinned here.
    std::set<TextureSlot> colour = { TextureSlot::Diffuse, TextureSlot::Emissive, TextureSlot::DetailDiffuse,
                                     TextureSlot::Environment };
    for (uint32_t layer = 0; layer < kTerrainLayers; ++layer) colour.insert(TerrainAlbedoSlot(layer));      // a terrain layer's colour (its normal map and the splat weights are data)
    colour.insert(TextureSlot::TerrainLayerColor);                // the layers' colour array (its alpha, the height, is never converted; the surface array is data)
    for (int i = 0; i < 4; ++i) colour.insert(GraphPictureSlot(i, false));      // the pictures of a material graph: four of each kind
    for (const SlotInfo& r : MaterialSlots::All())
        CHECK((r.colorSpace == TextureColorSpace::SRGB) == (colour.count(r.slot) == 1));
}

// ----------------------------------------------------------------------------------------- generated text
static void TestMask()
{
    CHECK(MaterialSlots::MaskBit(TextureSlot::Diffuse) == 1u);
    CHECK(MaterialSlots::MaskBit(TextureSlot::Normal) == 2u);
    CHECK(MaterialSlots::MaskBit(TextureSlot::Environment) == (1u << 11));
    std::set<uint64_t> bits;
    for (const SlotInfo& r : MaterialSlots::All()) CHECK(bits.insert(MaterialSlots::MaskBit(r.slot)).second);   // one bit each
    const uint32_t m = MaterialSlots::MaskBit(TextureSlot::Normal) | MaterialSlots::MaskBit(TextureSlot::Height);
    CHECK(MaterialSlots::Has(m, TextureSlot::Normal) && MaterialSlots::Has(m, TextureSlot::Height) && !MaterialSlots::Has(m, TextureSlot::Diffuse));
}

static void TestGeneratedDefines()
{
    CHECK(MaterialSlots::GenerateTextureDefines(0).empty());
    CHECK(MaterialSlots::GenerateTextureDefines(MaterialSlots::MaskBit(TextureSlot::Diffuse)) == "#define HAS_DIFFUSE_TEXTURE 1\n");

    // slot order, whatever order the bits were set in
    const std::string two = MaterialSlots::GenerateTextureDefines(MaterialSlots::MaskBit(TextureSlot::Normal) | MaterialSlots::MaskBit(TextureSlot::Diffuse));
    CHECK(two == "#define HAS_DIFFUSE_TEXTURE 1\n#define HAS_NORMAL_MAP 1\n");

    // derived switches
    const std::string height = MaterialSlots::GenerateTextureDefines(MaterialSlots::MaskBit(TextureSlot::Height));
    CHECK(Contains(height, "#define HAS_HEIGHT_MAP 1\n") && Contains(height, "#define ENABLE_PARALLAX_MAPPING 1\n"));
    const std::string dd = MaterialSlots::GenerateTextureDefines(MaterialSlots::MaskBit(TextureSlot::DetailDiffuse));
    CHECK(Contains(dd, "HAS_DETAIL_DIFFUSE_MAP") && CountOf(dd, "HAS_DETAIL_TEXTURES") == 1);
    const std::string both = MaterialSlots::GenerateTextureDefines(MaterialSlots::MaskBit(TextureSlot::DetailDiffuse) | MaterialSlots::MaskBit(TextureSlot::DetailNormal));
    CHECK(CountOf(both, "HAS_DETAIL_TEXTURES") == 1);                                    // once, not once per map
    CHECK(!Contains(MaterialSlots::GenerateTextureDefines(MaterialSlots::MaskBit(TextureSlot::Diffuse)), "PARALLAX"));

    // bits that belong to no slot are ignored, not turned into garbage
    CHECK(MaterialSlots::GenerateTextureDefines(uint64_t{ 1 } << kTextureSlotCount).empty());
    CHECK(MaterialSlots::GenerateTextureDefines(1u) == "#define HAS_DIFFUSE_TEXTURE 1\n");

    // every slot's define appears exactly once when every slot is set
    const std::string all = MaterialSlots::GenerateTextureDefines(~uint64_t{ 0 });
    for (const SlotInfo& r : MaterialSlots::All()) CHECK(CountOf(all, std::string("#define ") + r.define + " 1\n") == 1);
}

static void TestGeneratedDeclarations()
{
    const std::string text = MaterialSlots::GenerateHlslDeclarations();
    const auto lines = Lines(text);
    CHECK(lines.size() == kTextureSlotCount);
    CHECK(!text.empty() && text.back() == '\n');

    std::set<int> registers;
    for (size_t i = 0; i < lines.size(); ++i)
    {
        const SlotInfo& r = MaterialSlots::All()[i];
        const std::string expect = std::string(r.hlslType) + " " + r.hlslName + " : register(t" + std::to_string(MaterialSlots::Register(static_cast<uint32_t>(i))) + ");";
        CHECK(lines[i].rfind(expect, 0) == 0);                                           // type, name and register
        registers.insert(static_cast<int>(MaterialSlots::Register(static_cast<uint32_t>(i))));
    }
    CHECK(registers.size() == kTextureSlotCount);                                        // no register used twice
    CHECK(Contains(text, "TextureCube environmentTexture : register(t11);"));            // spot-check against the old hand-written file
    CHECK(!Contains(text, "irradianceTexture") && !Contains(text, "brdfLUTTexture"));   // lighting textures are engine-wide now, not material slots
}

// ----------------------------------------------------------------------------------------- terrain layers
static void TestTerrainSlots()
{
    // 8 layers of colour + normal and the two paint-weight images, right after the sky's cube
    CHECK(static_cast<uint32_t>(TextureSlot::TerrainSplat0) == 12 && static_cast<uint32_t>(TextureSlot::TerrainSplat1) == 13);
    CHECK(static_cast<uint32_t>(TerrainAlbedoSlot(0)) == 14 && static_cast<uint32_t>(TerrainAlbedoSlot(7)) == 21);
    CHECK(static_cast<uint32_t>(TerrainNormalSlot(0)) == 22 && static_cast<uint32_t>(TerrainNormalSlot(7)) == 29);
    CHECK(kTerrainLayers == 8);
    CHECK(static_cast<uint32_t>(TextureSlot::TerrainLayerColor) == 30 && static_cast<uint32_t>(TextureSlot::TerrainLayerSurface) == 31);
    for (uint32_t layer = 0; layer < kTerrainLayers; ++layer)
    {
        const std::string n = std::to_string(layer);
        CHECK(std::string(MaterialSlots::Info(TerrainAlbedoSlot(layer)).define) == "HAS_TERRAIN_ALBEDO_" + n);
        CHECK(std::string(MaterialSlots::Info(TerrainNormalSlot(layer)).define) == "HAS_TERRAIN_NORMAL_" + n);
        CHECK(std::string(MaterialSlots::Info(TerrainAlbedoSlot(layer)).hlslName) == "terrainAlbedo" + n);
    }
    // only the paint weights and the layer arrays are made by the engine; every other slot is a file of the project
    for (const SlotInfo& r : MaterialSlots::All())
        CHECK(r.saved == (r.slot != TextureSlot::TerrainSplat0 && r.slot != TextureSlot::TerrainSplat1      // the engine makes these: never named in a file
                          && r.slot != TextureSlot::TerrainLayerColor && r.slot != TextureSlot::TerrainLayerSurface));

    const std::string text = MaterialSlots::GenerateHlslDeclarations();
    CHECK(Contains(text, "Texture2D terrainSplat0 : register(t12);") && Contains(text, "Texture2D terrainNormal7 : register(t29);"));
    const std::string defines = MaterialSlots::GenerateTextureDefines(MaterialSlots::MaskBit(TerrainAlbedoSlot(2)) | MaterialSlots::MaskBit(TextureSlot::TerrainSplat0));
    CHECK(defines == "#define HAS_TERRAIN_SPLAT_0 1\n#define HAS_TERRAIN_ALBEDO_2 1\n");
}

static void TestTerrainMaterial()
{
    auto m = MaterialFactory::CreateTerrainMaterial("ground");
    CHECK(m->GetShadingModel() == ShadingModel::Terrain && m->GetName() == "ground");
    CHECK(m->GetRenderQueue() == RenderQueue::Opaque && m->GetTextureMask() == 0);
    CHECK(m->GetProperties().metallic == 0.0f && m->GetProperties().roughness > 0.5f);
    CHECK(std::string(ShadingModels::Name(ShadingModel::Terrain)) == "Terrain");
    CHECK(std::string(ShadingModels::Info(ShadingModel::Terrain).pixelShader) == "Terrain.ps.hlsl");
    ShadingModel parsed = ShadingModel::Lit;
    CHECK(ShadingModels::Parse("Terrain", parsed) && parsed == ShadingModel::Terrain);

    // tile sizes: metres per repeat, 4 m by default, never zero or not-a-number (a repeat count of infinity)
    CHECK(m->GetProperties().terrainTileA.x == 4.0f && m->GetProperties().terrainTileB.w == 4.0f);
    m->SetTerrainTiling({ 0.0f, 2.5f, std::nanf(""), 1.0e9f }, { -3.0f, 8.0f, 8.0f, 8.0f });
    const MaterialProperties& p = m->GetProperties();
    CHECK(p.terrainTileA.x == 0.1f && p.terrainTileA.y == 2.5f && p.terrainTileA.z == 4.0f && p.terrainTileA.w == 100000.0f);
    CHECK(p.terrainTileB.x == 0.1f && p.terrainTileB.y == 8.0f);

    // a layer's flat colour: the default until one is chosen, kept inside 0..1, and a layer past the last is ignored
    for (uint32_t layer = 0; layer < kTerrainLayers; ++layer)
    {
        const TerrainLayers::LayerDefault& d = TerrainLayers::Default(layer);
        CHECK(p.terrainColor[layer].x == d.r && p.terrainColor[layer].y == d.g && p.terrainColor[layer].z == d.b);
    }
    m->SetTerrainColor(2, { -1.0f, 0.5f, std::nanf("") });
    m->SetTerrainColor(8, { 1.0f, 1.0f, 1.0f });
    CHECK(p.terrainColor[2].x == 0.0f && p.terrainColor[2].y == 0.5f && p.terrainColor[2].z == TerrainLayers::Default(2).b);
    CHECK(p.terrainColor[7].x == TerrainLayers::Default(7).r);

    // the paint weights and the layers are ordinary slots: they switch the shader's defines on and off
    m->SetTexture(TextureSlot::TerrainSplat0, Tex());
    m->SetTexture(TerrainAlbedoSlot(3), Tex());
    CHECK(m->GetTextureMask() == (MaterialSlots::MaskBit(TextureSlot::TerrainSplat0) | MaterialSlots::MaskBit(TerrainAlbedoSlot(3))));
    m->SetTexture(TextureSlot::TerrainSplat0, nullptr);
    CHECK(m->GetTextureMask() == MaterialSlots::MaskBit(TerrainAlbedoSlot(3)));
}

static void TestMaskToString()
{
    CHECK(MaterialSlots::MaskToString(0) == "none");
    CHECK(MaterialSlots::MaskToString(MaterialSlots::MaskBit(TextureSlot::Normal) | MaterialSlots::MaskBit(TextureSlot::Diffuse)) == "Diffuse+Normal");
}

// ----------------------------------------------------------------------------------------- Material
static uint64_t MaskFromTextures(const Material& m)
{
    uint64_t mask = 0;
    const auto& t = m.GetTextures();
    for (uint32_t i = 0; i < t.size(); ++i) if (t[i]) mask |= uint64_t{ 1 } << i;
    return mask;
}

static void TestMaterialMaskFollowsTextures()
{
    Material m("m");
    CHECK(m.GetTextureMask() == 0 && m.GetTextures().size() == kTextureSlotCount);

    m.SetTexture(TextureSlot::Diffuse, Tex());
    CHECK(m.GetTextureMask() == MaterialSlots::MaskBit(TextureSlot::Diffuse));
    m.SetTexture(TextureSlot::Normal, Tex());
    CHECK(m.GetTextureMask() == (MaterialSlots::MaskBit(TextureSlot::Diffuse) | MaterialSlots::MaskBit(TextureSlot::Normal)));

    m.SetTexture(TextureSlot::Diffuse, Tex());                       // replacing keeps the bit
    CHECK(MaterialSlots::Has(m.GetTextureMask(), TextureSlot::Diffuse));

    m.SetTexture(TextureSlot::Diffuse, nullptr);                     // removing CLEARS it: the shader must stop sampling it
    CHECK(!MaterialSlots::Has(m.GetTextureMask(), TextureSlot::Diffuse) && m.GetTexture(TextureSlot::Diffuse) == nullptr);
    CHECK(MaterialSlots::Has(m.GetTextureMask(), TextureSlot::Normal));

    // every slot, one at a time: the bit is the slot's bit and nothing else
    for (const SlotInfo& r : MaterialSlots::All())
    {
        Material one("one");
        one.SetTexture(r.slot, Tex());
        CHECK(one.GetTextureMask() == MaterialSlots::MaskBit(r.slot));
        CHECK(one.GetTexture(r.slot) != nullptr);
    }
}

static void TestMaterialRejectsInvalidSlots()
{
    Material m("m");
    m.SetTexture(TextureSlot::Normal, Tex());
    const uint64_t before = m.GetTextureMask();
    m.SetTexture(TextureSlot::Count, Tex());                          // the sentinel is not a slot
    m.SetTexture(static_cast<TextureSlot>(kTextureSlotCount + 1), Tex());
    m.SetTexture(static_cast<TextureSlot>(500), Tex());
    CHECK(m.GetTextureMask() == before);
    CHECK(m.GetTexture(static_cast<TextureSlot>(500)) == nullptr && m.GetTexture(TextureSlot::Count) == nullptr);
    CHECK(m.GetTextures().size() == kTextureSlotCount);               // nothing grew
}

static void TestMaterialMaskNeverDrifts()
{
    // the bug class this milestone removes: a flag and a pointer that can disagree. Hammer it.
    std::mt19937 rng(1234);
    Material m("m");
    for (int i = 0; i < 5000; ++i)
    {
        const TextureSlot slot = static_cast<TextureSlot>(rng() % (kTextureSlotCount + 3));   // includes invalid slots
        if (rng() % 2) m.SetTexture(slot, Tex()); else m.SetTexture(slot, nullptr);
        CHECK(m.GetTextureMask() == MaskFromTextures(m));
    }
}

static void TestMaterialToDefinesEndToEnd()
{
    Material m("m");
    m.SetTexture(TextureSlot::Diffuse, Tex());
    m.SetTexture(TextureSlot::Height, Tex());
    const std::string defs = MaterialSlots::GenerateTextureDefines(m.GetTextureMask());
    CHECK(defs == "#define HAS_DIFFUSE_TEXTURE 1\n#define HAS_HEIGHT_MAP 1\n#define ENABLE_PARALLAX_MAPPING 1\n");
    m.SetTexture(TextureSlot::Height, nullptr);
    CHECK(MaterialSlots::GenerateTextureDefines(m.GetTextureMask()) == "#define HAS_DIFFUSE_TEXTURE 1\n");   // parallax switches off with the map
}


// ----------------------------------------------------------------------------------------- colour spaces + mips
static std::vector<uint8_t> Image(uint32_t w, uint32_t h, std::initializer_list<uint8_t> rgbaPerPixel)
{
    std::vector<uint8_t> px(rgbaPerPixel);
    px.resize(static_cast<size_t>(w) * h * 4, 255);
    return px;
}

static void TestSrgbConversion()
{
    CHECK(ImageMips::SrgbToLinear(0) == 0.0f);
    CHECK(std::fabs(ImageMips::SrgbToLinear(255) - 1.0f) < 1e-6f);
    CHECK(std::fabs(ImageMips::SrgbToLinear(188) - 0.5f) < 0.01f);              // "188" is the sRGB code of half the light
    CHECK(std::fabs(ImageMips::SrgbToLinear(128) - 0.2159f) < 0.001f);          // ... and 128 is only ~22%: the whole point
    CHECK(ImageMips::LinearToSrgb(0.0f) == 0 && ImageMips::LinearToSrgb(1.0f) == 255);
    CHECK(ImageMips::LinearToSrgb(-3.0f) == 0 && ImageMips::LinearToSrgb(7.0f) == 255);   // clamped, not wrapped
    CHECK(ImageMips::LinearToSrgb(0.5f) == 188);
    for (int i = 0; i < 256; ++i)                                                // exact inverses over the whole byte range
        CHECK(ImageMips::LinearToSrgb(ImageMips::SrgbToLinear(static_cast<uint8_t>(i))) == i);
    float prev = -1.0f;
    for (int i = 0; i < 256; ++i)                                                // strictly increasing: no code decodes lower than the one below
    {
        const float v = ImageMips::SrgbToLinear(static_cast<uint8_t>(i));
        CHECK(v > prev);
        prev = v;
    }
}

static void TestMipLevelCount()
{
    CHECK(ImageMips::MipLevelCount(1, 1) == 1);
    CHECK(ImageMips::MipLevelCount(2, 2) == 2);
    CHECK(ImageMips::MipLevelCount(256, 256) == 9);
    CHECK(ImageMips::MipLevelCount(1024, 256) == 11);        // follows the LARGER side
    CHECK(ImageMips::MipLevelCount(5, 3) == 3);
    CHECK(ImageMips::MipLevelCount(4096, 1) == 13);
}

static void TestMipChainLayout()
{
    // total size, level count, and the last level being exactly 1x1, for square / non-square / non-power-of-two images
    const uint32_t sizes[][2] = { { 1, 1 }, { 2, 2 }, { 4, 4 }, { 8, 2 }, { 1, 8 }, { 3, 3 }, { 5, 7 }, { 33, 17 }, { 64, 64 } };
    for (const auto& wh : sizes)
        for (TextureColorSpace cs : { TextureColorSpace::Linear, TextureColorSpace::SRGB })
        {
            const uint32_t w = wh[0], h = wh[1];
            std::vector<uint8_t> px(static_cast<size_t>(w) * h * 4, 77);
            const uint32_t levels = ImageMips::AppendMipChain(px, w, h, cs);
            CHECK(levels == ImageMips::MipLevelCount(w, h));
            size_t expect = 0; uint32_t lw = w, lh = h;
            for (uint32_t l = 0; l < levels; ++l) { expect += static_cast<size_t>(lw) * lh * 4; lw = std::max(1u, lw / 2); lh = std::max(1u, lh / 2); }
            CHECK(px.size() == expect);                                          // exactly the layout D3D11Texture reads
            CHECK(lw == 1 && lh == 1);
        }
}

static void TestSrgbMipsAverageLight()
{
    // 2x2 black / white checkerboard, one mip level.
    const auto checker = Image(2, 2, { 0, 0, 0, 255,   255, 255, 255, 255,   255, 255, 255, 255,   0, 0, 0, 255 });

    auto srgb = checker;   ImageMips::AppendMipChain(srgb, 2, 2, TextureColorSpace::SRGB);
    auto data = checker;   ImageMips::AppendMipChain(data, 2, 2, TextureColorSpace::Linear);
    const size_t m = 16;                                                         // level 1 starts after the 4 level-0 pixels

    // half the light of the checkerboard is sRGB 188; averaging the CODES would give 128 and a too-dark distance
    CHECK(srgb[m] == 188 && srgb[m + 1] == 188 && srgb[m + 2] == 188 && srgb[m + 3] == 255);
    // data is averaged as plain numbers
    CHECK(data[m] == 128 && data[m + 1] == 128 && data[m + 2] == 128 && data[m + 3] == 255);
}

static void TestAlphaIsNeverGammaEncoded()
{
    const auto img = Image(2, 2, { 10, 10, 10, 0,   10, 10, 10, 255,   10, 10, 10, 255,   10, 10, 10, 0 });
    auto srgb = img;   ImageMips::AppendMipChain(srgb, 2, 2, TextureColorSpace::SRGB);
    CHECK(srgb[16 + 3] == 128);                                                  // alpha: the plain average, even in an sRGB image
    CHECK(srgb[16] == 10);                                                       // a uniform colour stays exactly what it was
}

static void TestUniformImagesStayUniform()
{
    for (TextureColorSpace cs : { TextureColorSpace::Linear, TextureColorSpace::SRGB })
        for (int v : { 0, 1, 37, 128, 200, 254, 255 })
        {
            std::vector<uint8_t> px(8 * 8 * 4, static_cast<uint8_t>(v));
            const uint32_t levels = ImageMips::AppendMipChain(px, 8, 8, cs);
            for (size_t i = 0; i < px.size(); ++i) CHECK(px[i] == v);            // no drift at ANY level, in either space
            CHECK(levels == 4);
        }
}

static void TestFlatNormalMapSurvivesMips()
{
    // a flat normal map (128, 128, 255) must stay (128, 128, 255) down to 1x1, or distant normals tilt
    std::vector<uint8_t> px;
    for (int i = 0; i < 16 * 16; ++i) { px.push_back(128); px.push_back(128); px.push_back(255); px.push_back(255); }
    ImageMips::AppendMipChain(px, 16, 16, TextureColorSpace::Linear);
    for (size_t i = 0; i < px.size(); i += 4) CHECK(px[i] == 128 && px[i + 1] == 128 && px[i + 2] == 255 && px[i + 3] == 255);
}

static void TestSrgbMipsAreBrighterThanNaive()
{
    // On a random image the linear-light mip is never darker than the naive byte average (a concave function): checked per pixel.
    std::mt19937 rng(9);
    std::vector<uint8_t> a(32 * 32 * 4);
    for (auto& b : a) b = static_cast<uint8_t>(rng());
    auto correct = a, naive = a;
    ImageMips::AppendMipChain(correct, 32, 32, TextureColorSpace::SRGB);
    ImageMips::AppendMipChain(naive,   32, 32, TextureColorSpace::Linear);
    const size_t level1 = 32 * 32 * 4;
    int brighter = 0;
    for (size_t i = 0; i < 16 * 16 * 4; ++i)
    {
        if ((i % 4) == 3) continue;                                              // alpha is identical in both
        CHECK(correct[level1 + i] + 1 >= naive[level1 + i]);                     // never meaningfully darker (+1 for rounding)
        brighter += correct[level1 + i] > naive[level1 + i];
    }
    CHECK(brighter > 200);                                                       // and usually brighter: the test has teeth
}

// A picture of leaves: discs of 'radius' in a grid, 'soft' pixels from solid to nothing.
static std::vector<uint8_t> LeafPicture(uint32_t size, uint32_t cell, float radius, float soft)
{
    std::vector<uint8_t> px;
    for (uint32_t y = 0; y < size; ++y)
        for (uint32_t x = 0; x < size; ++x)
        {
            const float dx = static_cast<float>(x % cell) - (cell - 1) * 0.5f, dy = static_cast<float>(y % cell) - (cell - 1) * 0.5f;
            const float a = std::min(1.0f, std::max(0.0f, (radius - std::sqrt(dx * dx + dy * dy)) / soft + 0.5f));
            px.insert(px.end(), { 40, 120, 30, static_cast<uint8_t>(a * 255.0f + 0.5f) });
        }
    return px;
}

static void TestWhatAPicturesAlphaSays()
{
    using RHI::TextureAlpha;
    using ImageMips::AlphaOf;
    const std::vector<uint8_t> solid(64 * 64 * 4, 255);
    CHECK(AlphaOf(solid, 64, 64) == TextureAlpha::Opaque);
    CHECK(AlphaOf(LeafPicture(256, 32, 12.0f, 1.0f), 256, 256) == TextureAlpha::Cutout);
    CHECK(AlphaOf(LeafPicture(256, 32, 12.0f, 3.0f), 256, 256) == TextureAlpha::Cutout);          // the edge is a few pixels wide
    CHECK(AlphaOf(LeafPicture(256, 256, 60.0f, 90.0f), 256, 256) == TextureAlpha::Soft);          // smoke: nearly all of it is in between
    CHECK(AlphaOf(std::vector<uint8_t>(64 * 64 * 4, 100), 64, 64) == TextureAlpha::Soft);         // see-through everywhere
    // a window: a solid frame, nothing around it, and a pane that is a small part of the picture: glass, whatever the rest is
    std::vector<uint8_t> window(128 * 128 * 4, 255);
    for (uint32_t y = 0; y < 128; ++y)
        for (uint32_t x = 0; x < 128; ++x)
            window[(y * 128 + x) * 4 + 3] = x < 20 ? 0 : (x > 60 && x < 85 && y > 40 && y < 65) ? 90 : 255;
    CHECK(AlphaOf(window, 128, 128) == TextureAlpha::Soft);
    CHECK(AlphaOf(solid, 0, 0) == TextureAlpha::Unknown && AlphaOf(solid, 640, 64) == TextureAlpha::Unknown);
}

static void TestLeavesKeepTheirShareInTheMips()
{
    const uint32_t size = 256;
    const auto share = [](const std::vector<uint8_t>& px, size_t offset, uint32_t s)
    {
        size_t n = 0;
        for (size_t i = 0; i < static_cast<size_t>(s) * s; ++i) n += px[offset + i * 4 + 3] >= 128;
        return static_cast<double>(n) / (static_cast<double>(s) * s);
    };
    auto plain = LeafPicture(size, 16, 4.0f, 1.0f);                                 // a fifth of the picture is leaf
    const uint32_t levels = ImageMips::AppendMipChain(plain, size, size, TextureColorSpace::SRGB);
    auto kept = plain;
    ImageMips::KeepCoverage(kept, size, size, levels);
    CHECK(std::equal(plain.begin(), plain.begin() + size * size * 4, kept.begin()));     // the picture itself is untouched
    const double full = share(plain, 0, size);
    size_t offset = 0;
    double least = 1.0, lost = 1.0;
    for (uint32_t s = size, level = 0; level < levels; ++level, s = std::max(1u, s / 2))
    {
        lost = std::min(lost, share(plain, offset, s));
        least = std::min(least, share(kept, offset, s) / full);
        for (size_t i = 0; i < static_cast<size_t>(s) * s; ++i)
            for (int c = 0; c < 3; ++c) CHECK(plain[offset + i * 4 + c] == kept[offset + i * 4 + c]);      // only alpha changes
        offset += static_cast<size_t>(s) * s * 4;
    }
    CHECK(full > 0.15 && full < 0.25);
    CHECK(lost == 0.0);                                                              // without it, there is nothing left of them far away
    CHECK(least > 0.8);
    // the colour of what is not there (black here) stays out of the smaller levels; without holes it is the same average as ever
    auto black = LeafPicture(size, 16, 4.0f, 1.0f);
    for (size_t i = 0; i < black.size(); i += 4) if (black[i + 3] == 0) black[i] = black[i + 1] = black[i + 2] = 0;
    auto dark = black;
    ImageMips::AppendMipChain(dark, size, size, TextureColorSpace::SRGB);
    ImageMips::AppendMipChain(black, size, size, TextureColorSpace::SRGB, true);
    CHECK(dark[dark.size() - 3] < 70);                                               // the last level: a fifth of the green
    CHECK(std::abs(black[black.size() - 3] - 120) <= 3 && black[black.size() - 1] == dark[dark.size() - 1]);
    auto a = std::vector<uint8_t>(size_t(16) * 16 * 4, 255), b = a;
    for (size_t i = 0; i < a.size(); ++i) if (i % 4 != 3) a[i] = b[i] = static_cast<uint8_t>(i * 7);
    ImageMips::AppendMipChain(a, 16, 16, TextureColorSpace::SRGB);
    ImageMips::AppendMipChain(b, 16, 16, TextureColorSpace::SRGB, true);
    CHECK(std::equal(a.begin(), a.end(), b.begin(), [](int x, int y) { return std::abs(x - y) <= 1; }));
    // nothing solid in it: nothing to keep
    std::vector<uint8_t> faint(8 * 8 * 4, 60);
    const uint32_t few = ImageMips::AppendMipChain(faint, 8, 8, TextureColorSpace::SRGB);
    const auto before = faint;
    ImageMips::KeepCoverage(faint, 8, 8, few);
    CHECK(faint == before);
}

// ----------------------------------------------------------------------------------------- shading models + render state
static void TestShadingModelTable()
{
    const auto& rows = ShadingModels::All();
    CHECK(rows.size() == static_cast<size_t>(ShadingModel::Count));
    std::set<std::string> names;
    for (uint32_t i = 0; i < rows.size(); ++i)
    {
        CHECK(static_cast<uint32_t>(rows[i].model) == i);                           // row i IS model i
        CHECK(names.insert(rows[i].name).second);
        const std::string vs = rows[i].vertexShader, ps = rows[i].pixelShader;
        CHECK(vs.size() > 9 && vs.compare(vs.size() - 9, 9, ".vs.hlsl") == 0 || vs.find(".vs.hlsl") != std::string::npos);
        CHECK(ps.find(".ps.hlsl") != std::string::npos);

        ShadingModel parsed = ShadingModel::Count;                                  // name <-> model round trip
        CHECK(ShadingModels::Parse(rows[i].name, parsed) && parsed == rows[i].model);
        CHECK(&ShadingModels::Info(rows[i].model) == &rows[i]);
    }
    ShadingModel out = ShadingModel::Lit;
    CHECK(!ShadingModels::Parse("PBR", out));            // the retired names do not parse (they used to silently become UI)
    CHECK(!ShadingModels::Parse("Transparent", out) && !ShadingModels::Parse("Skybox", out) && !ShadingModels::Parse("", out) && !ShadingModels::Parse("lit", out));
    CHECK(&ShadingModels::Info(static_cast<ShadingModel>(77)) == &ShadingModels::Info(ShadingModel::Lit));   // out of range: stays in bounds

    // only Lit, Terrain (a Lit that blends ground layers), Water and Waterfall are lit by the scene's lights (and so get the lighting + shadow features)
    for (const auto& r : rows) CHECK(r.litByScene == (r.model == ShadingModel::Lit || r.model == ShadingModel::Terrain || r.model == ShadingModel::Water
                                                      || r.model == ShadingModel::Waterfall));
}

#ifdef SHADER_DIR
// The flat colour of a layer with no texture is the material's (terrainColor, which starts as TerrainLayers.h says): the shader has to read it
// for every layer.
static void TestTerrainShaderMatchesTheLayerDefaults()
{
    std::ifstream in(std::filesystem::path(SHADER_DIR) / "Terrain.ps.hlsl");
    std::stringstream text;
    text << in.rdbuf();
    const std::string source = text.str();
    CHECK(!source.empty());
    // the layers come from the two arrays (TerrainLayerArrays), one loop for all of them; a layer with no colour image shows its flat colour
    CHECK(Contains(source, "terrainLayerColor.SampleGrad") && Contains(source, "terrainLayerSurface.SampleGrad"));
    CHECK(Contains(source, "HAS_TERRAIN_LAYER_ARRAYS") && Contains(source, "HAS_TERRAIN_LAYER_SURFACE"));
    // (the terrain's own layers take it from terrainColor; a blended biome's from the patch's PatchSetColor, TerrainBlend)
    CHECK(Contains(source, "l.color = terrainColor[i];") && CountOf(source, "Mottled(l.color.rgb") == 1 && Contains(source, "terrainLayers.x"));
    CHECK(!Contains(source, "terrainAlbedo0") && !Contains(source, "terrainNormal0"));          // the old one-slot-per-image textures are gone
    CHECK(Contains(source, "terrainSplat0") && Contains(source, "terrainTileA") && Contains(source, "ShadeSurface"));
}

static void TestShaderFilesMatchTheTable()
{
    namespace fs = std::filesystem;
    const fs::path dir(SHADER_DIR);
    CHECK(fs::exists(dir));

    // the shaders that belong to no shading model: the shadow caster (its vertex shader, and the pixel shader that only a CUT-OUT
    // caster has), and the fullscreen post-process pair (tone mapping)
    std::set<std::string> referenced = { "ShadowCaster.vs.hlsl", "ShadowCaster.ps.hlsl", "Fullscreen.vs.hlsl", "Tonemap.ps.hlsl",
                                         "BloomDownsample.ps.hlsl", "BloomUpsample.ps.hlsl",             // BloomPass's chain
                                         "AmbientOcclusionDepth.ps.hlsl", "AmbientOcclusion.ps.hlsl", "AmbientOcclusionBlur.ps.hlsl", "AmbientOcclusionApply.ps.hlsl",
                                         "Temporal.ps.hlsl", "TemporalUpscale.ps.hlsl", "Fxaa.ps.hlsl",  // TemporalPass, FxaaPass
                                         "ExposureMeter.ps.hlsl", "ExposureAdapt.ps.hlsl",             // ExposurePass
                                         "ProbeBlur.ps.hlsl", "ProbeLight.ps.hlsl",                    // ReflectionProbeSystem
                                         "TerrainPatch.vs.hlsl",        // the GPU terrain's patch, under any shading model (ShaderFeature::TerrainPatch)
                                         "TerrainCliff.vs.hlsl",        // the rock of a terrain's steep ground (ShaderFeature::TerrainCliff)
                                         "WaterWaves.vs.hlsl",          // water with waves that have a height (ShaderFeature::WaterWaves)
                                         "Impostor.vs.hlsl", "Impostor.ps.hlsl", "ImpostorBake.ps.hlsl", "ImpostorPack.ps.hlsl", "ImpostorPackSurface.ps.hlsl",   // ImpostorSystem
                                         "Particle.vs.hlsl", "Particle.ps.hlsl",                         // ParticlePass
                                         "PictureDepth.ps.hlsl",                                         // PictureDepthPass
                                         "Lines.vs.hlsl", "Lines.ps.hlsl",                               // LinesPass
                                         "Screen.vs.hlsl", "Screen.ps.hlsl",                             // ScreenPass
                                         "Clouds.ps.hlsl",                                               // CloudPass
                                         "Cover.ps.hlsl",                                                // CoverPass
                                         "SelectionMask.ps.hlsl", "SelectionOutline.ps.hlsl" };          // SelectionOutlinePass
    for (const auto& r : ShadingModels::All())
    {
        referenced.insert(r.vertexShader);
        referenced.insert(r.pixelShader);
        CHECK(fs::exists(dir / r.vertexShader));                                      // the table never names a missing file
        CHECK(fs::exists(dir / r.pixelShader));
    }
    // ... and no shader file is orphaned: a stray PBR.ps.hlsl / Lit.vs.hlsl copy is exactly how the old duplicates crept in
    for (const auto& e : fs::directory_iterator(dir))
    {
        const std::string file = e.path().filename().string();
        if (file.find(".vs.hlsl") != std::string::npos || file.find(".ps.hlsl") != std::string::npos)
            CHECK(referenced.count(file) == 1);
    }
}
#endif

static void TestRenderStateDefaultsAndPresets()
{
    const RenderState d;
    CHECK(d.blend == RHI::BlendMode::Opaque && d.cull == RHI::CullMode::Back && d.depthTest == RHI::DepthTestMode::Less);
    CHECK(d.depthWrite == DepthWriteMode::Auto && d.queue == RenderQueue::Auto && d == RenderState::Opaque());

    const RenderState b = RenderState::Blended();
    CHECK(b.blend == RHI::BlendMode::AlphaBlend && b.cull == RHI::CullMode::Back && b != d);

    const RenderState sky = RenderState::Sky();
    CHECK(sky.cull == RHI::CullMode::Front && sky.depthTest == RHI::DepthTestMode::LessEqual && sky.queue == RenderQueue::Background);

    const RenderState ui = RenderState::Overlay();
    CHECK(ui.blend == RHI::BlendMode::AlphaBlend && ui.cull == RHI::CullMode::None && ui.depthTest == RHI::DepthTestMode::None && ui.queue == RenderQueue::UI);

    RenderState x = d;                                                                 // equality sees every field
    x.queue = RenderQueue::Overlay;        CHECK(x != d);  x = d;
    x.depthWrite = DepthWriteMode::Off;    CHECK(x != d);  x = d;
    x.cull = RHI::CullMode::None;          CHECK(x != d);  x = d;
    x.depthTest = RHI::DepthTestMode::Always; CHECK(x != d); x = d;
    CHECK(x == d);
}

static void TestRenderQueueResolution()
{
    RenderState s;
    CHECK(ResolveRenderQueue(s) == RenderQueue::Opaque && !IsBlended(s));
    for (RHI::BlendMode m : { RHI::BlendMode::AlphaBlend, RHI::BlendMode::Additive, RHI::BlendMode::Multiply, RHI::BlendMode::Premultiplied })
    {
        s.blend = m;
        CHECK(IsBlended(s) && ResolveRenderQueue(s) == RenderQueue::Transparent);      // any blending -> the transparent bucket
    }
    s.queue = RenderQueue::Background;                                                  // an explicit queue always wins
    CHECK(ResolveRenderQueue(s) == RenderQueue::Background);
    s.blend = RHI::BlendMode::Opaque; s.queue = RenderQueue::Transparent;
    CHECK(ResolveRenderQueue(s) == RenderQueue::Transparent);                           // ... even for an opaque surface
    CHECK(ResolveRenderQueue(RenderState::Sky()) == RenderQueue::Background);
    CHECK(ResolveRenderQueue(RenderState::Overlay()) == RenderQueue::UI);
}

static void TestDepthWriteResolution()
{
    // Auto must equal the rule the pipeline cache used before the state existed: write unless blended or no depth test
    const RHI::BlendMode blends[] = { RHI::BlendMode::Opaque, RHI::BlendMode::AlphaBlend, RHI::BlendMode::Additive, RHI::BlendMode::Multiply, RHI::BlendMode::Premultiplied };
    const RHI::DepthTestMode tests[] = { RHI::DepthTestMode::None, RHI::DepthTestMode::Less, RHI::DepthTestMode::LessEqual, RHI::DepthTestMode::Greater,
                                         RHI::DepthTestMode::GreaterEqual, RHI::DepthTestMode::Equal, RHI::DepthTestMode::NotEqual, RHI::DepthTestMode::Always };
    for (auto b : blends)
        for (auto t : tests)
        {
            RenderState s; s.blend = b; s.depthTest = t;
            CHECK(ResolveDepthWrite(s) == (b == RHI::BlendMode::Opaque && t != RHI::DepthTestMode::None));
            s.depthWrite = DepthWriteMode::On;   CHECK(ResolveDepthWrite(s));            // explicit choices win
            s.depthWrite = DepthWriteMode::Off;  CHECK(!ResolveDepthWrite(s));
        }
    CHECK(ResolveDepthWrite(RenderState::Sky()));                                        // the dome is opaque with a depth test
    CHECK(!ResolveDepthWrite(RenderState::Blended()) && !ResolveDepthWrite(RenderState::Overlay()));
}

// Which draws take part in the depth pre-pass: ONLY solid geometry that writes depth with the normal "nearer wins" test.
// The pre-pass and the colour pass both rely on this one predicate staying right: a draw that wrongly took part would lose
// its blending / its reversed depth test, a draw that wrongly stayed out would just not be accelerated.
static void TestDepthPrepassParticipation()
{
    CHECK(UsesDepthPrepass(RenderState::Opaque()));                      // the default: yes

    RenderState lessEqual; lessEqual.depthTest = RHI::DepthTestMode::LessEqual;
    CHECK(UsesDepthPrepass(lessEqual));

    CHECK(!UsesDepthPrepass(RenderState::Blended()));                    // blended: back-to-front, never writes depth
    CHECK(!UsesDepthPrepass(RenderState::Sky()));                        // Background queue
    CHECK(!UsesDepthPrepass(RenderState::Overlay()));                    // UI: no depth test

    RenderState noWrite;  noWrite.depthWrite = DepthWriteMode::Off;      CHECK(!UsesDepthPrepass(noWrite));
    RenderState noTest;   noTest.depthTest = RHI::DepthTestMode::None;   CHECK(!UsesDepthPrepass(noTest));
    RenderState reversed; reversed.depthTest = RHI::DepthTestMode::Greater; CHECK(!UsesDepthPrepass(reversed));
    RenderState equal;    equal.depthTest = RHI::DepthTestMode::Equal;   CHECK(!UsesDepthPrepass(equal));
    // hiding what is behind: a cut-out does too (it has no pre-pass only for its holes)
    CHECK(HidesWhatIsBehind(RenderState::Opaque()) && HidesWhatIsBehind(RenderState::Cutout()) && !UsesDepthPrepass(RenderState::Cutout()));
    CHECK(!HidesWhatIsBehind(noWrite) && !HidesWhatIsBehind(noTest) && !HidesWhatIsBehind(reversed) && !HidesWhatIsBehind(RenderState::Blended()));

    RenderState forcedTransparent; forcedTransparent.queue = RenderQueue::Transparent;
    CHECK(!UsesDepthPrepass(forcedTransparent));                         // an explicit queue wins
    RenderState forcedWrite = RenderState::Blended(); forcedWrite.depthWrite = DepthWriteMode::On;
    CHECK(!UsesDepthPrepass(forcedWrite));                               // blended stays in the transparent queue

    // exhaustive: it is exactly "opaque queue && depth write && Less/LessEqual", whatever the combination
    const RHI::BlendMode blends[] = { RHI::BlendMode::Opaque, RHI::BlendMode::AlphaBlend };
    const RHI::DepthTestMode tests[] = { RHI::DepthTestMode::None, RHI::DepthTestMode::Less, RHI::DepthTestMode::LessEqual,
                                         RHI::DepthTestMode::Greater, RHI::DepthTestMode::GreaterEqual, RHI::DepthTestMode::Equal,
                                         RHI::DepthTestMode::NotEqual, RHI::DepthTestMode::Always };
    for (auto b : blends)
        for (auto t : tests)
            for (auto w : { DepthWriteMode::Auto, DepthWriteMode::On, DepthWriteMode::Off })
            {
                RenderState st; st.blend = b; st.depthTest = t; st.depthWrite = w;
                const bool expected = ResolveRenderQueue(st) == RenderQueue::Opaque && ResolveDepthWrite(st) &&
                                      (t == RHI::DepthTestMode::Less || t == RHI::DepthTestMode::LessEqual);
                CHECK(UsesDepthPrepass(st) == expected);
            }
}

static void TestMaterialModelIsFixed()
{
    // The old Material turned itself from Lit into PBR when a metallic or roughness value was set: the importer set
    // roughness on EVERY material, so every imported Lit material silently became PBR. The model never changes now.
    Material m("m", ShadingModel::Lit);
    m.SetMetallic(0.9f); m.SetRoughness(0.3f); m.SetRoughness(0.9f); m.SetMetallic(0.0f);
    CHECK(m.GetShadingModel() == ShadingModel::Lit);
    CHECK(m.GetMetallic() == 0.0f && std::fabs(m.GetRoughness() - 0.9f) < 1e-6f);        // ... but the values are stored

    for (ShadingModel model : { ShadingModel::Unlit, ShadingModel::Emissive, ShadingModel::Sky })
    {
        Material other("o", model);
        other.SetMetallic(1.0f); other.SetRoughness(0.5f);
        CHECK(other.GetShadingModel() == model);
    }
}

static void TestMaterialRenderStateIsTheSourceOfTruth()
{
    Material m("m");
    CHECK(m.GetRenderQueue() == RenderQueue::Opaque && !m.IsBlended());

    m.SetBlendMode(RHI::BlendMode::AlphaBlend);                                           // the shortcuts write the state ...
    CHECK(m.GetRenderState().blend == RHI::BlendMode::AlphaBlend && m.IsBlended() && m.GetRenderQueue() == RenderQueue::Transparent);
    m.SetBlendMode(RHI::BlendMode::Opaque);                                               // ... and the queue FOLLOWS: nothing to keep in sync
    CHECK(m.GetRenderQueue() == RenderQueue::Opaque);

    m.SetCullMode(RHI::CullMode::None); m.SetDepthTest(RHI::DepthTestMode::LessEqual);
    CHECK(m.GetRenderState().cull == RHI::CullMode::None && m.GetRenderState().depthTest == RHI::DepthTestMode::LessEqual);
    CHECK(m.GetCullMode() == RHI::CullMode::None && m.GetDepthTest() == RHI::DepthTestMode::LessEqual);

    m.SetRenderState(RenderState::Sky());
    CHECK(m.GetCullMode() == RHI::CullMode::Front && m.GetRenderQueue() == RenderQueue::Background);
}

static void TestFactories()
{
    auto lit = MaterialFactory::CreateLitMaterial();
    CHECK(lit->GetShadingModel() == ShadingModel::Lit && lit->GetRenderQueue() == RenderQueue::Opaque);

    auto pbr = MaterialFactory::CreatePBRMaterial();                                      // PBR IS the Lit model
    CHECK(pbr->GetShadingModel() == ShadingModel::Lit && pbr->GetRenderQueue() == RenderQueue::Opaque);

    auto glass = MaterialFactory::CreateTransparentMaterial();                            // transparent = Lit + a blended state
    CHECK(glass->GetShadingModel() == ShadingModel::Lit && glass->IsBlended() && glass->GetRenderQueue() == RenderQueue::Transparent);
    CHECK(!ResolveDepthWrite(glass->GetRenderState()));

    auto sky = MaterialFactory::CreateSkyboxMaterial();
    CHECK(sky->GetShadingModel() == ShadingModel::Sky && sky->GetRenderQueue() == RenderQueue::Background);
    CHECK(sky->GetCullMode() == RHI::CullMode::Front && sky->GetDepthTest() == RHI::DepthTestMode::LessEqual);

    auto ui = std::make_shared<Material>("overlay", ShadingModel::Unlit);
    ui->SetRenderState(RenderState::Overlay());
    CHECK(ui->GetRenderQueue() == RenderQueue::UI);
    CHECK(ui->GetCullMode() == RHI::CullMode::None && ui->GetDepthTest() == RHI::DepthTestMode::None && ui->IsBlended());

    CHECK(MaterialFactory::CreateEmissiveMaterial()->GetShadingModel() == ShadingModel::Emissive);
    CHECK(MaterialFactory::CreateUnlitMaterial()->GetShadingModel() == ShadingModel::Unlit);
}

// ------------------------------------------------------------ which file feeds which slot (MaterialMapPlan)
static std::map<SourceMap, std::string> Files(std::initializer_list<std::pair<SourceMap, const char*>> l)
{
    std::map<SourceMap, std::string> m;
    for (auto& p : l) m[p.first] = p.second;
    return m;
}

static void TestPlanSeparateMaps()
{
    const auto plan = PlanMaps(Files({ { SourceMap::Diffuse, "a_diff.jpg" }, { SourceMap::Normals, "a_nor_gl.exr" }, { SourceMap::DiffuseRoughness, "a_rough.exr" },
                                       { SourceMap::Metalness, "a_metal.exr" }, { SourceMap::AmbientOcclusion, "a_ao.png" } }), false, false);
    CHECK(plan.warnings.empty() && plan.maps.size() == 5);
    CHECK(plan.Find(TextureSlot::Diffuse) && plan.Find(TextureSlot::Normal));
    for (TextureSlot slot : { TextureSlot::Roughness, TextureSlot::Metallic, TextureSlot::AmbientOcclusion })
        CHECK(plan.Find(slot) && plan.Find(slot)->channel == 0);          // separate grey maps: red
    CHECK(plan.metallicFactorToOne && plan.roughnessFactorToOne);         // no factors in the file: maps must not be silenced
}

static void TestPlanFactorsOfTheFileWin()
{
    const auto plan = PlanMaps(Files({ { SourceMap::Metalness, "m.png" }, { SourceMap::DiffuseRoughness, "r.png" } }), true, true);
    CHECK(!plan.metallicFactorToOne && !plan.roughnessFactorToOne);       // the file said 0.2: keep it
    const auto none = PlanMaps(Files({ { SourceMap::Diffuse, "d.png" } }), false, false);
    CHECK(!none.metallicFactorToOne && !none.roughnessFactorToOne && none.maps.size() == 1);   // no map: nothing to multiply
}

static void TestPlanGltfPackedMetallicRoughness()
{
    // assimp reports glTF's one metallicRoughness image as BOTH the metalness and the roughness texture
    const auto plan = PlanMaps(Files({ { SourceMap::BaseColor, "base.png" }, { SourceMap::Diffuse, "base.png" }, { SourceMap::Normals, "n.png" },
                                       { SourceMap::Metalness, "textures/MR.png" }, { SourceMap::DiffuseRoughness, "textures\\mr.PNG" },
                                       { SourceMap::Lightmap, "ao.png" } }), true, true);
    CHECK(plan.Find(TextureSlot::Roughness) && plan.Find(TextureSlot::Roughness)->channel == 1);   // green
    CHECK(plan.Find(TextureSlot::Metallic) && plan.Find(TextureSlot::Metallic)->channel == 2);     // blue
    CHECK(plan.Find(TextureSlot::AmbientOcclusion) && plan.Find(TextureSlot::AmbientOcclusion)->channel == 0 &&
          plan.Find(TextureSlot::AmbientOcclusion)->source == SourceMap::Lightmap);                // glTF's occlusion map, red of its own image
    CHECK(plan.Find(TextureSlot::Diffuse)->source == SourceMap::BaseColor);                        // base colour wins over diffuse

    // the occlusion map is the same image as metallic/roughness (an ORM pack): still red
    const auto orm = PlanMaps(Files({ { SourceMap::Metalness, "orm.png" }, { SourceMap::DiffuseRoughness, "orm.png" }, { SourceMap::Lightmap, "orm.png" } }), true, true);
    CHECK(orm.Find(TextureSlot::AmbientOcclusion)->channel == 0 && orm.Find(TextureSlot::Roughness)->channel == 1 && orm.Find(TextureSlot::Metallic)->channel == 2);
}

static void TestPlanFbxShininessIsRoughnessByName()
{
    auto plan = PlanMaps(Files({ { SourceMap::Shininess, "ship_rough_2k.jpg" }, { SourceMap::Metalness, "ship_metal_2k.jpg" } }), false, false);
    CHECK(plan.Find(TextureSlot::Roughness) && plan.Find(TextureSlot::Roughness)->source == SourceMap::Shininess && plan.Find(TextureSlot::Roughness)->channel == 0);
    CHECK(plan.warnings.empty() && plan.roughnessFactorToOne);
    // assimp also derives a roughness FACTOR (0.5) from the FBX shininess number: it must not darken the map
    plan = PlanMaps(Files({ { SourceMap::Shininess, "ship_rough_2k.jpg" } }), false, true);
    CHECK(plan.roughnessFactorToOne);
    plan = PlanMaps(Files({ { SourceMap::DiffuseRoughness, "r.png" } }), false, true);          // a real roughness texture with a factor: glTF, the factor stays
    CHECK(!plan.roughnessFactorToOne);

    plan = PlanMaps(Files({ { SourceMap::Shininess, "ship_gloss.png" } }), false, false);
    CHECK(plan.Find(TextureSlot::Roughness) && plan.smoothness && plan.roughnessFactorToOne && plan.warnings.empty());     // 1 - roughness: the material says so
    CHECK(!PlanMaps(Files({ { SourceMap::Shininess, "ship_rough.png" } }), false, false).smoothness);

    plan = PlanMaps(Files({ { SourceMap::Shininess, "ship_s.png" } }), false, false);        // cannot tell: not used, and said so
    CHECK(!plan.Find(TextureSlot::Roughness) && plan.warnings.size() == 1 && plan.warnings[0].find("ship_s.png") != std::string::npos);

    // a real roughness texture wins over a shininess one
    plan = PlanMaps(Files({ { SourceMap::DiffuseRoughness, "r.png" }, { SourceMap::Shininess, "x_rough.png" } }), false, false);
    CHECK(plan.Find(TextureSlot::Roughness)->file == "r.png" && plan.warnings.empty());
}

static void TestPlanOcclusionFallbacksAndSpecular()
{
    CHECK(PlanMaps(Files({ { SourceMap::Lightmap, "l.png" } }), false, false).Find(TextureSlot::AmbientOcclusion));
    CHECK(PlanMaps(Files({ { SourceMap::Ambient, "a.png" } }), false, false).Find(TextureSlot::AmbientOcclusion));
    const auto both = PlanMaps(Files({ { SourceMap::AmbientOcclusion, "ao.png" }, { SourceMap::Lightmap, "l.png" }, { SourceMap::Ambient, "a.png" } }), false, false);
    CHECK(both.Find(TextureSlot::AmbientOcclusion)->file == "ao.png");                      // the dedicated one wins

    // the engine's Specular slot is a PACKED data map: only a file that says so goes there
    auto plan = PlanMaps(Files({ { SourceMap::Specular, "wall_ORM.png" } }), false, false);
    CHECK(plan.Find(TextureSlot::Specular) && plan.warnings.empty());
    plan = PlanMaps(Files({ { SourceMap::Specular, "wall_spec.png" } }), false, false);
    CHECK(!plan.Find(TextureSlot::Specular) && plan.warnings.size() == 1);                  // a specular COLOUR map is not used, and said so

    // normals: the camera-space kind as a fallback; emissive; height; opacity
    CHECK(PlanMaps(Files({ { SourceMap::NormalCamera, "n.png" } }), false, false).Find(TextureSlot::Normal));
    CHECK(PlanMaps(Files({ { SourceMap::EmissionColor, "e.png" } }), false, false).Find(TextureSlot::Emissive));
    const auto extras = PlanMaps(Files({ { SourceMap::Height, "h.png" }, { SourceMap::Opacity, "o.png" } }), false, false);
    CHECK(extras.Find(TextureSlot::Height) && extras.Find(TextureSlot::Opacity));
    CHECK(PlanMaps({}, false, false).maps.empty());
}

static void TestPlanPackedByName()
{
    const auto at = [](const MapPlan& p, TextureSlot slot) { return p.Find(slot) ? p.Find(slot)->channel : -1; };
    // an FBX that names one packed image for its metalness only: it is all three
    auto plan = PlanMaps(Files({ { SourceMap::Metalness, "hull_ORM.png" } }), false, true);
    CHECK(at(plan, TextureSlot::AmbientOcclusion) == 0 && at(plan, TextureSlot::Roughness) == 1 && at(plan, TextureSlot::Metallic) == 2);
    CHECK(plan.metallicFactorToOne && plan.roughnessFactorToOne && !plan.smoothness);
    plan = PlanMaps(Files({ { SourceMap::DiffuseRoughness, "hull_RMA.png" }, { SourceMap::Metalness, "hull_RMA.png" }, { SourceMap::AmbientOcclusion, "hull_ao.png" } }), false, false);
    CHECK(at(plan, TextureSlot::Roughness) == 0 && at(plan, TextureSlot::Metallic) == 1 && at(plan, TextureSlot::AmbientOcclusion) == 0);
    CHECK(plan.Find(TextureSlot::AmbientOcclusion)->file == "hull_ao.png");                 // the one of its own stays
    plan = PlanMaps(Files({ { SourceMap::Metalness, "hull_MaskMap.png" } }), false, false);
    CHECK(at(plan, TextureSlot::Metallic) == 0 && at(plan, TextureSlot::AmbientOcclusion) == 1 && at(plan, TextureSlot::Roughness) == 3 && plan.smoothness);
    plan = PlanMaps(Files({ { SourceMap::Specular, "hull_mra.png" } }), false, false);
    CHECK(plan.packing && plan.packing->roughness == 1 && plan.packing->metallic == 0 && plan.packing->occlusion == 2);
    // glTF says itself which channel has what: whatever the name
    plan = PlanMaps(Files({ { SourceMap::Metalness, "hull_RMA.png" }, { SourceMap::DiffuseRoughness, "hull_RMA.png" } }), true, true, true);
    CHECK(at(plan, TextureSlot::Roughness) == 1 && at(plan, TextureSlot::Metallic) == 2 && !plan.Find(TextureSlot::AmbientOcclusion) && !plan.metallicFactorToOne);
}

static void TestTextureNames()
{
    const auto layout = [](const char* file) { const PackedLayout* l = PackedLayouts::FromName(file); return l ? static_cast<int>(l - PackedLayouts::All().data()) : -1; };
    CHECK(layout("a_orm.png") == 0 && layout("ship_pinnace_arm_4k.jpg") == 0 && layout("RockORM.tga") == 0 && layout("T_Rock_OcclusionRoughnessMetallic.png") == 0);
    CHECK(layout("a_RMA.png") == 1 && layout("a_mra.png") == 2 && layout("Mat_metallicRoughness.png") == 3 && layout("x_metallic_roughness.png") == 3);
    CHECK(layout("x_MaskMap.png") == 4 && layout("x_MetallicSmoothness.png") == 5);
    // a word after it says what it is; one before it is what the thing is made of
    for (const char* single : { "robot_arm_diffuse.png", "robot_arm_normal.png", "robot_arm_roughness_2k.png", "arm_emissive.png", "rusty_metal_rough.png", "Gun_Metal_Roughness.png", "gun_metal_gloss.png" }) CHECK(layout(single) == -1);
    CHECK(layout("rusty_metal_arm_2k.jpg") == 0 && layout("smooth_concrete_orm.png") == 0 && layout("Rusty_MetalORM.png") == 0 && layout("gun_metallic_gloss.png") == 5);
    CHECK(layout("robot_arm_roughness.png") == -1 && layout("farm.png") == -1 && layout("storm.png") == -1 && layout("FORM.png") == -1 && layout("wall.png") == -1 && layout("") == -1);
    CHECK(PackedLayouts::Find(0, 1, 2, false) == &PackedLayouts::All()[0] && !PackedLayouts::Find(0, 1, 2, true));

    const auto is = [](const char* file, TextureSlot slot, const char* subject) { const auto m = TextureNames::Of(file); return m.slot == slot && m.subject == subject; };
    CHECK(is("x/Rock_02_diffuse.jpg", TextureSlot::Diffuse, "rock_02") && is("rock_02_nor_gl_2k.jpg", TextureSlot::Normal, "rock_02") && is("wall_base_color.png", TextureSlot::Diffuse, "wall"));
    CHECK(is("metal_door_normal.png", TextureSlot::Normal, "metal_door") && is("RockORM.png", TextureSlot::Specular, "rock") && is("lamp_glow.png", TextureSlot::Emissive, "lamp"));
    CHECK(is("robot_arm_diffuse.png", TextureSlot::Diffuse, "robot_arm") && is("Gun_Metal_Roughness.png", TextureSlot::Roughness, "gun_metal") && is("plate_metal_02.png", TextureSlot::Metallic, "plate"));
    CHECK(is("smooth_concrete.png", TextureSlot::Count, "smooth_concrete") && is("metal_plate.png", TextureSlot::Count, "metal_plate"));
    CHECK(layout("Hull_Occlusion_Roughness_Metallic.png") == 0 && layout("hull_roughness_metallic_ao.png") == 1 && layout("hull_metallic_roughness_ao.png") == 2);
    CHECK(layout("Avocado_roughnessMetallic.png") == 3 && layout("Hull_OcclusionRoughMetal.png") == 0 && layout("metallic_rough_concrete.png") == -1);
    CHECK(is("Hull_AlbedoTransparency.png", TextureSlot::Diffuse, "hull") && is("hull_ambient_occlusion.png", TextureSlot::AmbientOcclusion, "hull"));
    const auto arm = TextureNames::Sort({ "robot_arm.png", "robot_arm_normal.png", "robot_arm_roughness.png" });
    CHECK(arm.size() == 3 && arm[0] == std::pair(TextureSlot::Diffuse, std::string("robot_arm.png")) && TextureNames::Sort({ "rock_arm_2k.jpg" })[0].first == TextureSlot::Specular);
    CHECK(TextureNames::SameSubject(TextureNames::Of("robot_arm.png"), TextureNames::Of("robot_arm_normal.png")) && TextureNames::SameSubject(TextureNames::Of("rock_arm.png"), TextureNames::Of("rock_diff.png")));
    const auto odd = TextureNames::Sort({ "rusty_metal_spec.jpg", "rusty_metal.jpg", "rusty_metal_normal.jpg" }, "rusty_metal_spec.jpg");
    CHECK(odd.size() == 2 && odd[0] == std::pair(TextureSlot::Diffuse, std::string("rusty_metal.jpg")));
    for (const char* part : { "T_Arm_M.png", "T_Arm_R.png", "robot_arm_shininess.png" }) CHECK(layout(part) == -1);
    CHECK(NameHintsGloss("rough_concrete_gloss_2k.png") && !NameHintsRoughness("rough_concrete_gloss_2k.png") && NameHintsRoughness("smooth_concrete_roughness.png") && !NameHintsGloss("smooth_concrete_roughness.png"));
    CHECK(is("Wood041_1K-JPG_NormalGL.jpg", TextureSlot::Normal, "wood041_1k_jpg") && NameHintsDirectX("Wood041_1K-JPG_NormalDX.jpg") && NameHintsNormal("Wood041_1K-JPG_NormalDX.jpg"));
    const auto metal = TextureNames::Sort({ "rusty_metal.jpg", "rusty_metal_normal.jpg", "rusty_metal_roughness.jpg" });
    CHECK(metal.size() == 3 && metal[0] == std::pair(TextureSlot::Diffuse, std::string("rusty_metal.jpg")));
    CHECK(TextureNames::Sort({ "metal_01.jpg" })[0].first == TextureSlot::Diffuse && TextureNames::Sort({ "a_diff.png", "a_metal.png" })[1].first == TextureSlot::Metallic);
    CHECK(TextureNames::SameSubject(TextureNames::Of("oak_normal.png"), TextureNames::Of("oak.png")) && !TextureNames::SameSubject(TextureNames::Of("oak.png"), TextureNames::Of("oak2.png")));
    CHECK(!NameHintsGloss("smooth_concrete.png") && NameHintsGloss("concrete_smooth_2k.png"));
    CHECK(is("oak.png", TextureSlot::Count, "oak") && is("", TextureSlot::Count, ""));

    const auto sorted = TextureNames::Sort({ "a_nor_dx.png", "a_nor_gl.png", "a_arm.png", "a.png", "notes.png" }, "a.png");
    CHECK(sorted.size() == 3 && sorted[0] == std::pair(TextureSlot::Diffuse, std::string("a.png")) && sorted[1].second == "a_nor_gl.png" && sorted[2].first == TextureSlot::Specular);
    const auto both = TextureNames::Sort({ "r_diff.png", "r_arm.png", "r_rough.png", "r_metal.png", "r_ao.png" }, "");
    CHECK(both.size() == 2 && both[1] == std::pair(TextureSlot::Specular, std::string("r_arm.png")));      // the packed one has them all
    CHECK(TextureNames::Sort({ "r_metallicRoughness.png", "r_ao.png" }, "").size() == 2);
    CHECK(TextureNames::Sort({ "a_diff.png", "b.png" }, "b.png").size() == 1);              // there is a colour already
}

// A packed image and single ones in one material: each is read in its own way, and what was not chosen does not change.
static void TestPackedAndSingle()
{
    const auto tex = Tex(), other = Tex();
    Material m("m", ShadingModel::Lit);
    MaterialSetup::UseTexture(m, TextureSlot::Specular, tex, "hull_MaskMap.png");
    CHECK(m.IsSmoothness(TextureSlot::Specular) && !m.IsSmoothness(TextureSlot::Roughness) && !m.GetTexture(TextureSlot::Metallic));
    MaterialSetup::UseTexture(m, TextureSlot::Metallic, other, "hull_metal.png");
    CHECK(m.GetTexture(TextureSlot::Metallic) == other && m.GetDataChannel(TextureSlot::Metallic) == 0);
    CHECK(m.GetTexture(TextureSlot::Roughness) == tex && m.GetDataChannel(TextureSlot::Roughness) == 3 && m.IsSmoothness(TextureSlot::Roughness));
    CHECK(m.GetTexture(TextureSlot::AmbientOcclusion) == tex && m.GetDataChannel(TextureSlot::AmbientOcclusion) == 1);
    MaterialSetup::UseTexture(m, TextureSlot::Roughness, other, "hull_rough.png");
    CHECK(m.GetDataChannel(TextureSlot::Roughness) == 0 && !m.IsSmoothness(TextureSlot::Roughness) && m.IsSmoothness(TextureSlot::Specular));

    MaterialSetup::UseTexture(m, TextureSlot::Metallic, nullptr, "");                      // taken away: the packed one speaks again
    CHECK(m.GetTexture(TextureSlot::Metallic) == tex && m.GetTexture(TextureSlot::Roughness) == other);
    MaterialSetup::UseTexture(m, TextureSlot::Roughness, nullptr, "");
    CHECK(!m.GetTexture(TextureSlot::Metallic) && !m.GetTexture(TextureSlot::Roughness) && !m.GetTexture(TextureSlot::AmbientOcclusion) && m.GetTexture(TextureSlot::Specular) == tex);

    Material g("g", ShadingModel::Lit);                                                    // a gloss map stays one, whatever is packed
    MaterialSetup::UseTexture(g, TextureSlot::Roughness, other, "hull_gloss.png");
    MaterialSetup::UseTexture(g, TextureSlot::Specular, tex, "hull_orm.png");
    CHECK(g.IsSmoothness(TextureSlot::Roughness) && !g.IsSmoothness(TextureSlot::Specular) && !g.GetTexture(TextureSlot::Metallic));
    MaterialSetup::UseTexture(g, TextureSlot::Roughness, tex, "smooth_concrete_roughness.png");
    CHECK(!g.IsSmoothness(TextureSlot::Roughness));
    g.SetSmoothness(TextureSlot::Normal, true);
    CHECK(g.GetProperties().packedChannels.w == 0.0f && !g.IsSmoothness(TextureSlot::Normal));
}

// What a person does in the panel is seen afterwards.
static void TestMaterialSetup()
{
    Material m("m", ShadingModel::Lit);
    m.SetDiffuseColor({ 0.2f, 0.4f, 0.6f, 0.5f });
    CHECK(!MaterialSetup::Glows(m));
    MaterialSetup::UseShading(m, ShadingModel::Emissive);
    const DirectX::XMFLOAT4 glow = m.GetProperties().emissiveColor;
    CHECK(m.GetShadingModel() == ShadingModel::Emissive && MaterialSetup::Glows(m) && glow.x == 0.2f && glow.z == 0.6f && m.GetProperties().emissiveIntensity > 1.0f);
    m.SetEmissiveColor({ 1, 0, 0, 1 }); m.SetEmissiveIntensity(7.0f);
    MaterialSetup::UseShading(m, ShadingModel::Unlit);
    MaterialSetup::UseShading(m, ShadingModel::Emissive);
    CHECK(m.GetProperties().emissiveColor.x == 1.0f && m.GetProperties().emissiveIntensity == 7.0f);       // it glowed: left alone
    MaterialSetup::SetGlow(m, false);
    CHECK(!MaterialSetup::Glows(m));
    MaterialSetup::UseShading(m, ShadingModel::Water);
    CHECK(m.GetShadingModel() == ShadingModel::Emissive);                                  // the others read the values in their own way
    Material water("w", ShadingModel::Water);
    MaterialSetup::UseShading(water, ShadingModel::Lit);
    CHECK(water.GetShadingModel() == ShadingModel::Water);

    Material p("p", ShadingModel::Lit);
    p.SetMetallic(0.0f); p.SetRoughness(0.3f);
    MaterialSetup::UseTexture(p, TextureSlot::Specular, Tex(), "hull_rma.png");
    CHECK(p.GetMetallic() == 1.0f && p.GetRoughness() == 1.0f && MaterialSetup::LayoutOf(p) == &PackedLayouts::All()[1]);
    p.SetRoughness(0.5f);
    MaterialSetup::UseTexture(p, TextureSlot::Specular, Tex(), "other.png");                // another one: what was set stays
    CHECK(p.GetRoughness() == 0.5f && MaterialSetup::LayoutOf(p) == &PackedLayouts::All()[1]);
    p.SetPackedChannels(0, 0, 9);
    CHECK(!MaterialSetup::LayoutOf(p) && p.GetProperties().packedChannels.z == 4.0f);
    MaterialSetup::UseTexture(p, TextureSlot::Roughness, Tex(), "hull_gloss.png");
    CHECK(p.IsSmoothness(TextureSlot::Roughness) && !p.IsSmoothness(TextureSlot::Specular));
    MaterialSetup::UseTexture(p, TextureSlot::Roughness, Tex(), "hull_rough.png");
    CHECK(!p.IsSmoothness(TextureSlot::Roughness));
    MaterialSetup::UseTexture(p, TextureSlot::Metallic, Tex(), "hull_orm.png");
    CHECK(p.GetDataChannel(TextureSlot::Metallic) == 2);
    MaterialSetup::UseTexture(p, TextureSlot::Normal, Tex(), "hull_nor_dx.png");
    CHECK(p.GetNormalFlipY());
    MaterialSetup::UseTexture(p, TextureSlot::Emissive, Tex(), "hull_glow.png");
    CHECK(MaterialSetup::Glows(p) && p.GetProperties().emissiveColor.x == 1.0f);
    MaterialSetup::UseTexture(p, TextureSlot::Emissive, nullptr, "");
    CHECK(!p.GetTexture(TextureSlot::Emissive));
}

static void TestNameHints()
{
    CHECK(NameHintsPackedData("tex/Wall_ORM.png") && NameHintsPackedData("x-arm.jpg") && !NameHintsPackedData("warm.png") && !NameHintsPackedData("farm_diffuse.png"));
    CHECK(NameHintsGloss("a_gloss.png") && NameHintsGloss("Smoothness.tga") && !NameHintsGloss("glossary.png"));
    CHECK(NameHintsRoughness("lion_head_rough_2k.exr") && NameHintsRoughness("ROUGHNESS.png") && !NameHintsRoughness("roughly.png"));
    CHECK(NameHintsNormal("lion_head_nor_gl_2k.exr") && NameHintsNormal("a_Normal.png") && !NameHintsNormal("normalize.png"));
    CHECK(!NameHintsRoughness("C:\\folder_rough\\texture.png"));                          // only the FILE name counts, not the folders
}

static void TestDirectXNormalMapsAreRecognised()
{
    CHECK(NameHintsDirectX("lion_head_nor_dx_2k.exr") && NameHintsDirectX("wall_normal_directx.png") && !NameHintsDirectX("lion_head_nor_gl_2k.exr"));
    CHECK(!NameHintsDirectX("index.png") && !NameHintsDirectX("dxf_plan.png"));            // whole tokens only
    CHECK(PlanMaps(Files({ { SourceMap::Normals, "a_nor_dx.png" } }), false, false).normalMapIsDirectX);
    CHECK(!PlanMaps(Files({ { SourceMap::Normals, "a_nor_gl.png" } }), false, false).normalMapIsDirectX);
    CHECK(!PlanMaps(Files({ { SourceMap::Diffuse, "a_dx.png" } }), false, false).normalMapIsDirectX);   // only the NORMAL map's name counts

    Material m("m", ShadingModel::Lit);
    CHECK(!m.GetNormalFlipY());
    m.SetNormalFlipY(true);
    CHECK(m.GetNormalFlipY() && m.GetProperties().dataChannels.w == 1.0f);
    m.SetDataChannel(TextureSlot::Roughness, 2);                                           // the channels share the float4 but not the flag
    CHECK(m.GetNormalFlipY() && m.GetDataChannel(TextureSlot::Roughness) == 2);
    m.SetNormalFlipY(false);
    CHECK(!m.GetNormalFlipY());
}

static void TestDataChannelsOfAMaterial()
{
    Material m("m", ShadingModel::Lit);
    CHECK(m.GetDataChannel(TextureSlot::Roughness) == 0 && m.GetDataChannel(TextureSlot::Metallic) == 0 && m.GetDataChannel(TextureSlot::AmbientOcclusion) == 0);
    m.SetDataChannel(TextureSlot::Roughness, 1);
    m.SetDataChannel(TextureSlot::Metallic, 2);
    m.SetDataChannel(TextureSlot::AmbientOcclusion, 3);
    CHECK(m.GetDataChannel(TextureSlot::Roughness) == 1 && m.GetDataChannel(TextureSlot::Metallic) == 2 && m.GetDataChannel(TextureSlot::AmbientOcclusion) == 3);
    const MaterialProperties& p = m.GetProperties();
    CHECK(p.dataChannels.x == 1.0f && p.dataChannels.y == 2.0f && p.dataChannels.z == 3.0f && p.dataChannels.w == 0.0f);   // what the shader reads
    m.SetDataChannel(TextureSlot::Metallic, 99);
    CHECK(m.GetDataChannel(TextureSlot::Metallic) == 3);               // clamped
    m.SetDataChannel(TextureSlot::Metallic, -4);
    CHECK(m.GetDataChannel(TextureSlot::Metallic) == 0);
    m.SetDataChannel(TextureSlot::Diffuse, 2);                         // a slot without a channel: ignored
    CHECK(m.GetDataChannel(TextureSlot::Diffuse) == 0 && p.dataChannels.x == 1.0f);
}


// ------------------------------------------------------------------------------------------------ overrides
// A model's material is shared; an OVERRIDE is a material of one object that remembers the shared one (Material::GetParent).

static bool SameBytes(const MaterialProperties& a, const MaterialProperties& b) { return std::memcmp(&a, &b, sizeof(MaterialProperties)) == 0; }

static void TestFieldTableCoversTheStruct()
{
    // Every byte of MaterialProperties belongs to exactly one row: a field added to the struct without a row (which would be
    // left out when an override is compared with its parent and silently lose an edit) fails here.
    std::vector<int> covered(sizeof(MaterialProperties), 0);
    std::set<std::string> names;
    for (const MaterialFieldInfo& f : MaterialFields::All())
    {
        CHECK(f.count == 1 || f.count == 2 || f.count == 4);
        CHECK(f.offset % sizeof(float) == 0 && f.offset + f.count * sizeof(float) <= sizeof(MaterialProperties));
        CHECK(IsIdentifier(f.name) && names.insert(f.name).second);        // a key of a scene file: valid and unique
        for (uint32_t b = 0; b < f.count * sizeof(float); ++b) ++covered[f.offset + b];
    }
    for (const int c : covered) CHECK(c == 1);
}

static void TestFieldDiffersReadWrite()
{
    MaterialProperties a, b;
    for (const MaterialFieldInfo& f : MaterialFields::All()) CHECK(!MaterialFields::Differs(f, a, b));

    // change one field at a time (the LAST float of it, so a compare that stops early would miss it)
    for (const MaterialFieldInfo& changed : MaterialFields::All())
    {
        MaterialProperties c = a;
        float values[4] = {};
        MaterialFields::Read(changed, c, values);
        values[changed.count - 1] += 0.25f;
        MaterialFields::Write(changed, c, values);

        for (const MaterialFieldInfo& f : MaterialFields::All())
            CHECK(MaterialFields::Differs(f, a, c) == (&f == &changed));    // only that row differs
        float back[4] = {};
        MaterialFields::Read(changed, c, back);
        CHECK(back[changed.count - 1] == values[changed.count - 1]);
    }

    // bit for bit: a NaN equals itself, 0 and -0 are different
    MaterialProperties n = a, m = a;
    n.roughness = m.roughness = std::nanf("");
    const MaterialFieldInfo* rough = nullptr;
    for (const MaterialFieldInfo& f : MaterialFields::All()) if (std::string(f.name) == "roughness") rough = &f;
    CHECK(rough && !MaterialFields::Differs(*rough, n, m));
    n.roughness = 0.0f; m.roughness = -0.0f;
    CHECK(rough && MaterialFields::Differs(*rough, n, m));
}

static void TestOverrideStartsAsACopy()
{
    auto parent = MaterialFactory::CreatePBRMaterial("wood");
    parent->SetDiffuseColor({ 0.4f, 0.3f, 0.2f, 1.0f });
    parent->SetRoughness(0.7f);
    parent->SetTextureScale({ 3.0f, 2.0f });
    auto albedo = Tex();
    parent->SetTexture(TextureSlot::Diffuse, albedo);
    parent->SetBlendMode(RHI::BlendMode::AlphaBlend);

    auto o = MaterialFactory::CreateOverride(parent);
    CHECK(o && o != parent);
    CHECK(o->IsOverride() && o->GetParent() == parent && !parent->IsOverride());
    CHECK(o->GetName() == "wood" && o->GetShadingModel() == parent->GetShadingModel());
    CHECK(SameBytes(o->GetProperties(), parent->GetProperties()));
    CHECK(o->GetTexture(TextureSlot::Diffuse) == albedo && o->GetTextureMask() == parent->GetTextureMask());
    CHECK(o->GetRenderState() == parent->GetRenderState());

    // from here on they are two materials: an edit of the override leaves the shared one alone ...
    o->SetRoughness(0.1f);
    o->SetTexture(TextureSlot::Diffuse, nullptr);
    o->SetBlendMode(RHI::BlendMode::Opaque);
    CHECK(parent->GetRoughness() == 0.7f && parent->GetTexture(TextureSlot::Diffuse) == albedo && parent->GetBlendMode() == RHI::BlendMode::AlphaBlend);
    CHECK(parent->GetTextureMask() != o->GetTextureMask());
    // ... and the copy was taken at creation, it does not follow the shared one afterwards
    parent->SetMetallic(1.0f);
    CHECK(o->GetMetallic() == 0.0f);

    CHECK(MaterialFactory::CreateOverride(nullptr) == nullptr);
}

static void TestOverrideOfAnOverrideIsACopyWithTheSameParent()
{
    auto parent = MaterialFactory::CreateLitMaterial("stone");
    auto first = MaterialFactory::CreateOverride(parent);
    first->SetRoughness(0.33f);
    first->SetDiffuseColor({ 1.0f, 0.0f, 0.0f, 1.0f });

    // what duplicating an object does: the copy has its own material, with the same values and the same parent (no chain)
    auto copy = MaterialFactory::CreateOverride(first);
    CHECK(copy != first && copy->GetParent() == parent);
    CHECK(SameBytes(copy->GetProperties(), first->GetProperties()));
    copy->SetRoughness(0.9f);
    CHECK(first->GetRoughness() == 0.33f);                     // editing the copy does not touch the original
}

static void TestCopyValuesKeepsIdentity()
{
    auto parent = MaterialFactory::CreateLitMaterial("a");
    auto o = MaterialFactory::CreateOverride(parent);
    auto other = MaterialFactory::CreateEmissiveMaterial("b");
    other->SetEmissiveIntensity(7.0f);

    o->CopyValuesFrom(*other);
    CHECK(o->GetName() == "b" && o->GetProperties().emissiveIntensity == 7.0f);
    CHECK(o->GetShadingModel() == ShadingModel::Lit);          // the shading model is fixed: it chooses the shader
    CHECK(o->GetParent() == parent);                           // and the parent is not a value
    o->CopyValuesFrom(*o);                                     // itself: nothing happens
    CHECK(o->GetName() == "b");
}


// ------------------------------------------------------------------------------------------------ cut-out (alpha test)
// A cut-out material (leaves, grass, fences) is SOLID with holes: opaque queue, depth write, no sorting. Everything below pins
// what that means for the helpers every pass reads, so the pipeline, the extraction and the shadow pass cannot disagree.

static void TestCutoutRenderState()
{
    const RenderState cut = RenderState::Cutout();
    CHECK(cut.alphaTest && !IsBlended(cut));
    CHECK(ResolveRenderQueue(cut) == RenderQueue::Opaque);          // NOT the transparent queue: no back-to-front sorting
    CHECK(ResolveDepthWrite(cut));                                   // solid: it hides what is behind it
    CHECK(cut.cull == RHI::CullMode::None);                          // the back of a leaf card is a leaf too
    CHECK(!UsesDepthPrepass(cut));                                   // the pre-pass has no pixel shader: it would fill the holes

    // the same state without the flag IS pre-passed: the flag is the only difference
    RenderState solid = cut; solid.alphaTest = false;
    CHECK(UsesDepthPrepass(solid));
    CHECK(solid != cut && !(solid == cut));                          // part of the state's identity (an override compares it)
    CHECK(RenderState::Opaque() == RenderState{} && !RenderState::Opaque().alphaTest);   // nothing is cut out by default

    // alpha test with blending: hard holes AND a blended body. It is blended (transparent queue, no depth write), so no pre-pass either
    RenderState both = RenderState::Blended(); both.alphaTest = true;
    CHECK(IsBlended(both) && ResolveRenderQueue(both) == RenderQueue::Transparent && !ResolveDepthWrite(both) && !UsesDepthPrepass(both));
}

static void TestCutoutMaterial()
{
    auto leaf = MaterialFactory::CreateCutoutMaterial("leaf");
    CHECK(leaf->GetName() == "leaf" && leaf->GetShadingModel() == ShadingModel::Lit);
    CHECK(leaf->IsAlphaTest() && !leaf->IsBlended() && leaf->GetRenderQueue() == RenderQueue::Opaque);
    CHECK(leaf->GetRenderState() == RenderState::Cutout());

    auto plain = MaterialFactory::CreateLitMaterial("plain");
    CHECK(!plain->IsAlphaTest());
    plain->SetAlphaTest(true);                                       // any material can be switched
    CHECK(plain->IsAlphaTest() && plain->GetBlendMode() == RHI::BlendMode::Opaque && plain->GetCullMode() == RHI::CullMode::Back);
    plain->SetAlphaTest(false);
    CHECK(!plain->IsAlphaTest());

    // an override of a cut-out is a cut-out, and switching it off there leaves the shared material alone
    auto o = MaterialFactory::CreateOverride(leaf);
    CHECK(o->IsAlphaTest());
    o->SetAlphaTest(false);
    CHECK(!o->IsAlphaTest() && leaf->IsAlphaTest());
}

static void TestImportedRenderState()
{
    const RenderState solid = RenderState{};
    // no alphaMode (every format but glTF): the old rule, blended below 1
    CHECK(ImportedRenderState("", 1.0f, false) == solid);
    CHECK(ImportedRenderState("", 0.5f, false) == RenderState::Blended());
    CHECK(ImportedRenderState("", 1.0f, true) == solid);             // double-sided alone changes nothing for a solid material that is no glTF's
    RenderState both = solid, glass = RenderState::Blended();
    both.cull = glass.cull = RHI::CullMode::None;
    CHECK(ImportedRenderState("OPAQUE", 1.0f, true) == both && ImportedRenderState("BLEND", 1.0f, true) == glass);

    // glTF MASK: a cut-out, even when the base colour factor has alpha below 1 (that would otherwise make it BLENDED)
    const RenderState masked = ImportedRenderState("MASK", 1.0f, true);
    CHECK(masked.alphaTest && !IsBlended(masked) && masked.cull == RHI::CullMode::None);
    CHECK(ImportedRenderState("MASK", 0.4f, true).alphaTest && !IsBlended(ImportedRenderState("MASK", 0.4f, true)));
    CHECK(ImportedRenderState("MASK", 1.0f, false).cull == RHI::CullMode::Back);     // it honours the file: one-sided stays one-sided

    // glTF BLEND: blended even at factor 1 (the alpha lives in the texture); OPAQUE ignores a stray factor
    CHECK(ImportedRenderState("BLEND", 1.0f, false) == RenderState::Blended());
    CHECK(ImportedRenderState("OPAQUE", 0.3f, false) == solid);
    CHECK(ImportedRenderState("something else", 0.5f, false) == RenderState::Blended());   // unknown: the old rule

    // BLEND with a picture that was looked at: leaves are a cut-out, a solid picture (or none) is solid, a soft one stays blended
    using RHI::TextureAlpha;
    const RenderState leaves = ImportedRenderState("BLEND", 1.0f, true, TextureAlpha::Cutout);
    CHECK(leaves.alphaTest && !IsBlended(leaves) && leaves.cull == RHI::CullMode::None);
    CHECK(ImportedRenderState("BLEND", 1.0f, true, TextureAlpha::Opaque) == both);
    CHECK(ImportedRenderState("BLEND", 1.0f, true, TextureAlpha::Soft) == glass && ImportedRenderState("BLEND", 1.0f, false, TextureAlpha::Soft) == RenderState::Blended());
    // see-through by its own opacity: glass, whatever its picture says; and the picture of an OPAQUE one is not asked
    for (TextureAlpha a : { TextureAlpha::Unknown, TextureAlpha::Opaque, TextureAlpha::Cutout, TextureAlpha::Soft })
    {
        CHECK(ImportedRenderState("BLEND", 0.25f, true, a) == glass);
        CHECK(ImportedRenderState("OPAQUE", 1.0f, true, a) == both && ImportedRenderState("", 1.0f, true, a) == solid);
        CHECK(ImportedRenderState("MASK", 1.0f, true, a) == masked);
    }
}

static void TestImportedSurfaceNumbers()
{
    const auto close = [](float a, float b) { return std::fabs(a - b) < 0.01f; };
    // reflectance: the usual index of refraction is the usual 4 %, water less, diamond more; the file's factor scales it, 0 is none
    CHECK(close(SpecularLevelOf(1.5f, 1.0f), 1.0f) && close(SpecularLevelOf(1.33f, 1.0f), 0.50f) && close(SpecularLevelOf(2.42f, 1.0f), 4.31f));
    CHECK(close(SpecularLevelOf(1.5f, 0.05f), 0.05f) && SpecularLevelOf(1.5f, 0.0f) == 0.0f && close(SpecularLevelOf(0.0f, 1.0f), 1.0f));

    // specular / glossiness: bark, gold, and a leaf whose mirror colour is a picture (nothing can be said to be metal in it)
    const float bark[3] = { 0.032f, 0.032f, 0.032f }, gold[3] = { 1.0f, 0.78f, 0.34f }, leaf[3] = { 0.75f, 0.75f, 0.75f };
    MetalRough m = FromSpecularGlossiness(bark, 0.0f, false);
    CHECK(m.metallic == 0.0f && m.roughness == 1.0f && close(m.specularLevel, 0.8f));
    m = FromSpecularGlossiness(gold, 0.8f, false);
    CHECK(m.metallic == 1.0f && close(m.roughness, 0.2f) && m.specularLevel == 1.0f);
    m = FromSpecularGlossiness(leaf, 0.83f, true);
    CHECK(m.metallic == 0.0f && close(m.roughness, 0.17f) && m.specularLevel == 1.0f);

    // leaves are not mirrors, unless a map says what they are; anything that is not cut out keeps its number
    CHECK(ImportedRoughness(0.0f, false, true) == 0.6f && ImportedRoughness(0.0f, true, true) == 0.0f);
    CHECK(ImportedRoughness(0.0f, false, false) == 0.0f && ImportedRoughness(0.5f, false, true) == 0.5f);
    CHECK(ImportedLightThrough(true, true, 0.0f) > 0.0f);
    CHECK(ImportedLightThrough(true, false, 0.0f) == 0.0f && ImportedLightThrough(false, true, 0.0f) == 0.0f && ImportedLightThrough(true, true, 1.0f) == 0.0f);
}

static void TestGltfNotes()
{
    const auto notes = ParseGltfNotes(R"({"materials":[
        {"name":"stone","extensions":{"KHR_materials_specular":{"specularFactor":0}}},
        {"name":"plaster","pbrMetallicRoughness":{"baseColorTexture":{"index":0,"extensions":{"KHR_texture_transform":{"scale":[2,3],"offset":[0,-1]}}}}},
        {"name":"glass","extensions":{"KHR_materials_specular":{"specularColorFactor":[1,1,1]}}}, {}]})");
    CHECK(notes.size() == 4);
    if (notes.size() != 4) return;
    CHECK(notes[0].noReflection && !notes[1].noReflection && !notes[2].noReflection && !notes[3].noReflection);      // (says nothing = 1)
    CHECK(notes[1].tile[0] == 2.0f && notes[1].tile[1] == 3.0f && notes[1].offset[1] == -1.0f && notes[0].tile[0] == 1.0f);
    CHECK(FindGltfNotes(notes, 0, "stone") == &notes[0] && FindGltfNotes(notes, 0, "glass") == &notes[2]);           // counted in another order: by name
    CHECK(!FindGltfNotes(notes, 9, "nobody") && FindGltfNotes(notes, 3, "") == &notes[3] && !FindGltfNotes(notes, 0, ""));
    CHECK(ParseGltfNotes("not json").empty() && ParseGltfNotes("{}").empty() && ReadGltfNotes("no such file.glb").empty() && ReadGltfNotes("x.fbx").empty());
}

static void TestLayersStayInRange()
{
    Material m("layers", ShadingModel::Lit);
    const MaterialProperties& p = m.GetProperties();
    CHECK(p.specularLevel == 1.0f && p.clearCoat == 0.0f && p.lightThrough == 0.0f);            // a material looks as it did before there were any
    m.SetSpecularLevel(-1.0f); m.SetClearCoat(3.0f, 0.0f); m.SetLightThrough(2.0f, { 5.0f, -1.0f, 0.5f });
    CHECK(p.specularLevel == 0.0f && p.clearCoat == 1.0f && p.clearCoatRoughness == 0.04f);
    CHECK(p.lightThrough == 1.0f && p.throughColor.x == 1.0f && p.throughColor.y == 0.0f && p.throughColor.z == 0.5f);
}

static void TestGlass()
{
    Material m("glass", ShadingModel::Lit);
    const MaterialProperties& p = m.GetProperties();
    CHECK(!m.IsGlass() && !m.ReadsWhatIsBehind() && m.CastsShadow() && m.GetRenderQueue() == RenderQueue::Opaque);
    m.SetTransmission(2.0f); m.SetRefraction(0.0f, -1.0f); m.SetAbsorption(-1.0f, { 2.0f, -1.0f, 0.5f });
    CHECK(p.transmission == 1.0f && p.refraction == 1.0f && p.thickness == 0.0f && p.absorbDistance == 0.0f);
    CHECK(p.absorbColor.x == 1.0f && p.absorbColor.y == 0.0f && p.absorbColor.z == 0.5f);
    // glass is drawn with the see-through things, though it is not blended, and has no solid part of its own (it writes its depth)
    CHECK(m.IsGlass() && m.ReadsWhatIsBehind() && !m.IsBlended() && m.GetRenderQueue() == RenderQueue::Transparent && !m.HasSolidPart() && !m.CastsShadow());
    m.SetRenderState(RenderState::Blended());
    CHECK(!m.HasSolidPart() && !m.CastsShadow());
    m.SetRenderState(RenderState::Opaque());
    m.SetTexture(TextureSlot::Transmission, Tex());
    CHECK(m.CastsShadow());                                          // partly glass: the rest of it throws one
    m.GetRenderState().queue = RenderQueue::Opaque;
    CHECK(m.GetRenderQueue() == RenderQueue::Opaque);                // chosen by hand: that counts
    m.SetTexture(TextureSlot::Transmission, nullptr);
    m.SetRenderState(RenderState::Opaque());
    m.SetMetallic(1.0f);                                             // metal lets nothing through ...
    CHECK(!m.IsGlass() && m.CastsShadow() && m.GetRenderQueue() == RenderQueue::Opaque);
    m.SetTexture(TextureSlot::Metallic, Tex());                      // ... where it is metal
    CHECK(m.IsGlass());
    Material flat("flat", ShadingModel::Unlit);
    flat.SetTransmission(1.0f);
    CHECK(!flat.IsGlass() && flat.GetRenderQueue() == RenderQueue::Opaque);
    CHECK(Material("water", ShadingModel::Water).ReadsWhatIsBehind());
    CHECK(MaterialFactory::CreateGlassMaterial()->IsGlass() && MaterialFactory::CreateGlassMaterial()->GetProperties().thickness > 0.0f);

    // what a file says
    const float white[3] = { 1, 1, 1 }, amber[3] = { 1.0f, 0.5f, -1.0f };
    Glass g = ImportedGlass(0.9f, 0.2f, 0.5f, amber);
    CHECK(g.transmission == 0.9f && g.thickness == 0.2f && g.absorbDistance == 0.5f && g.absorbColor[1] == 0.5f && g.absorbColor[2] == 0.0f);
    CHECK(ImportedGlass(1.0f, 1.0f, 0.5f, white).absorbDistance == 0.0f && ImportedGlass(1.0f, 1.0f, std::numeric_limits<float>::infinity(), amber).absorbDistance == 0.0f);
    g = ImportedGlass(std::nanf(""), std::nanf(""), std::nanf(""), amber);
    CHECK(g.transmission == 0.0f && g.thickness == 0.0f && g.absorbDistance == 0.0f);
}

static void TestSolidPartOfABlendedMaterial()
{
    Material m("leaf", ShadingModel::Lit);
    CHECK(!m.HasSolidPart());                                        // not blended: all of it is
    m.SetRenderState(RenderState::Blended());
    CHECK(m.HasSolidPart());
    m.SetAlpha(0.5f);
    CHECK(!m.HasSolidPart());                                        // glass
    m.SetAlpha(1.0f);
    m.GetRenderState().depthWrite = DepthWriteMode::Off;
    CHECK(!m.HasSolidPart());                                        // the material said so
    m.SetRenderState(RenderState::Blended());
    m.SetBlendMode(RHI::BlendMode::Additive);
    CHECK(!m.HasSolidPart());                                        // light added to light hides nothing
    m.SetRenderState(RenderState::Overlay());
    CHECK(!m.HasSolidPart());
    Material water("water", ShadingModel::Water);
    water.SetRenderState(RenderState::Blended());
    CHECK(!water.HasSolidPart());
}

int main()
{
    struct { const char* name; void (*fn)(); } tests[] = {
        { "slots: one row per slot, row i == slot i == register ti", TestTableShape },
        { "slots: names, HLSL names and defines are unique + valid", TestTableNamesAreUniqueAndValid },
        { "slots: engine-wide registers never overlap them",        TestEngineRegistersStayClear },
        { "slots: colours are sRGB, data is linear",                TestColourSpaceRule },
        { "slots: mask bits",                                       TestMask },
        { "slots: generated #defines",                              TestGeneratedDefines },
        { "slots: generated HLSL declarations",                     TestGeneratedDeclarations },
        { "slots: terrain layers (registers, defines, saved or not)", TestTerrainSlots },
        { "material: the terrain model, tile sizes, layer bits",    TestTerrainMaterial },
        { "slots: mask to string",                                  TestMaskToString },
        { "material: mask follows the textures (set / replace / remove)", TestMaterialMaskFollowsTextures },
        { "material: invalid slots are rejected",                   TestMaterialRejectsInvalidSlots },
        { "material: mask never drifts (5000 random operations)",   TestMaterialMaskNeverDrifts },
        { "material: texture -> mask -> #defines",                  TestMaterialToDefinesEndToEnd },
        { "mips: sRGB conversion is exact and invertible",          TestSrgbConversion },
        { "mips: level counts",                                     TestMipLevelCount },
        { "mips: chain layout (square, non-square, odd sizes)",     TestMipChainLayout },
        { "mips: sRGB averages light (checkerboard -> 188, data -> 128)", TestSrgbMipsAverageLight },
        { "mips: alpha is never gamma-encoded",                     TestAlphaIsNeverGammaEncoded },
        { "mips: uniform images do not drift",                      TestUniformImagesStayUniform },
        { "mips: a flat normal map stays flat",                     TestFlatNormalMapSurvivesMips },
        { "mips: sRGB mips are brighter than naive byte averages",  TestSrgbMipsAreBrighterThanNaive },
        { "models: table, names, parse, only Lit and Terrain are lit",           TestShadingModelTable },
#ifdef SHADER_DIR
        { "models: shader files exist and none is orphaned",        TestShaderFilesMatchTheTable },
        { "terrain shader: layer colours match TerrainLayers.h",    TestTerrainShaderMatchesTheLayerDefaults },
#endif
        { "glass: what makes it, its limits, what a file says",      TestGlass },
        { "state: defaults and presets",                            TestRenderStateDefaultsAndPresets },
        { "state: render queue is derived, explicit wins",          TestRenderQueueResolution },
        { "state: depth write == the old pipeline rule",            TestDepthWriteResolution },
        { "state: who takes part in the depth pre-pass",            TestDepthPrepassParticipation },
        { "maps: separate maps, factors of 1 when the file has none", TestPlanSeparateMaps },
        { "maps: the file's own factors are kept",                   TestPlanFactorsOfTheFileWin },
        { "maps: glTF packed metallic-roughness (G, B) + occlusion",  TestPlanGltfPackedMetallicRoughness },
        { "maps: FBX shininess is roughness by its name",            TestPlanFbxShininessIsRoughnessByName },
        { "maps: occlusion fallbacks, specular, normals, extras",     TestPlanOcclusionFallbacksAndSpecular },
        { "maps: one image for several, by its name",                TestPlanPackedByName },
        { "names: layouts, slots, sorting a set of pictures",         TestTextureNames },
        { "setup: a packed image next to single ones",               TestPackedAndSingle },
        { "setup: glow, shading, images are seen at once",            TestMaterialSetup },
        { "maps: name hints look at the file name only",              TestNameHints },
        { "material: data channels reach the constant buffer",        TestDataChannelsOfAMaterial },
        { "maps: DirectX style normal maps are recognised",           TestDirectXNormalMapsAreRecognised },
        { "material: the shading model never changes",              TestMaterialModelIsFixed },
        { "material: render state is the source of truth",          TestMaterialRenderStateIsTheSourceOfTruth },
        { "material: factories produce the right model + state",    TestFactories },
        { "override: the field table covers every byte of the struct", TestFieldTableCoversTheStruct },
        { "override: field compare / read / write",                 TestFieldDiffersReadWrite },
        { "override: starts as a copy, then independent",           TestOverrideStartsAsACopy },
        { "override: an override of an override is a copy",         TestOverrideOfAnOverrideIsACopyWithTheSameParent },
        { "override: CopyValuesFrom keeps model and parent",        TestCopyValuesKeepsIdentity },
        { "cut-out: the render state resolves to solid with holes", TestCutoutRenderState },
        { "cut-out: material, factory, override",                   TestCutoutMaterial },
        { "cut-out: what an importer makes of the file's alpha",    TestImportedRenderState },
        { "import: reflectance, glossiness, leaves",                TestImportedSurfaceNumbers },
        { "import: what assimp leaves out of a glTF",               TestGltfNotes },
        { "layers: reflectance, clear coat, light through",         TestLayersStayInRange },
        { "cut-out: what a picture's alpha says",                   TestWhatAPicturesAlphaSays },
        { "cut-out: leaves do not go thin in the mips",             TestLeavesKeepTheirShareInTheMips },
        { "blended: which materials have a solid part",             TestSolidPartOfABlendedMaterial },
    };
    for (auto& t : tests)
    {
        const int before = g_failed;
        t.fn();
        std::printf("%s  %s\n", g_failed == before ? "[ ok ]" : "[FAIL]", t.name);
    }
    std::printf("\n%s\n", g_failed == 0 ? "all material tests passed" : "SOME MATERIAL TESTS FAILED");
    return g_failed == 0 ? 0 : 1;
}
