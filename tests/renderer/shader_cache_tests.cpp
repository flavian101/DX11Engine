// ShaderCache and the shader variant key, without a GPU: a fake device stands in for the compiler (it records what it was asked to
// compile). What is checked: the vertex layout's hash and attribute mask, the key (four integers), which variants exist, what they
// are compiled WITH, hot reload, and that a lookup that hits the cache allocates nothing (it runs for every draw).
#include "core/LoadProgress.h"
#include "renderer/ShaderCache.h"
#include "resources/mesh/VertexAttribute.h"
#include "resources/material/Material.h"
#include "resources/material/MaterialTypes.h"
#include "resources/material/graph/MaterialGraphAsset.h"
#include "resources/material/graph/MaterialGraphNodes.h"
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <new>
#include <set>
#include <thread>

using namespace DXEngine;
namespace fs = std::filesystem;

static int g_failed = 0;
#define CHECK(c) do { if (!(c)) { std::printf("  FAILED line %d: %s\n", __LINE__, #c); ++g_failed; } } while (0)

// ------------------------------------------------------------------------------------------------ counting heap allocations
static std::atomic<size_t> g_allocations{ 0 };
static thread_local bool g_counting = false;      // (what the workers allocate meanwhile is theirs)
void* operator new(size_t size)
{
    if (g_counting) ++g_allocations;
    if (void* p = std::malloc(size ? size : 1)) return p;
    throw std::bad_alloc();
}
void operator delete(void* p) noexcept { std::free(p); }
void operator delete(void* p, size_t) noexcept { std::free(p); }

// ------------------------------------------------------------------------------------------------ fakes
struct FakeShader : RHI::IShader
{
    explicit FakeShader(RHI::ShaderStage s, std::string n) : stage(s), name(std::move(n)) {}
    RHI::ShaderStage stage; std::string name; RHI::IShader::ReflectionData reflection;
    const std::string& GetDebugName() const override { return name; }
    void SetDebugName(const std::string& n) override { name = n; }
    uint64_t GetGPUHandle() const override { return 0; }
    size_t GetMemoryUsage() const override { return 0; }
    bool IsValid() const override { return true; }
    RHI::ShaderStage GetStage() const override { return stage; }
    const void* GetBytecode() const override { return nullptr; }
    size_t GetBytecodeSize() const override { return 0; }
    bool IsCompiled() const override { return true; }
    const ReflectionData& GetReflection() const override { return reflection; }
};

struct FakeTexture : RHI::ITexture
{
    std::string name = "t";
    const std::string& GetDebugName() const override { return name; }
    void SetDebugName(const std::string& n) override { name = n; }
    uint64_t GetGPUHandle() const override { return 0; }
    size_t GetMemoryUsage() const override { return 0; }
    bool IsValid() const override { return true; }
    RHI::TextureType GetType() const override { return RHI::TextureType{}; }
    RHI::TextureFormat GetFormat() const override { return RHI::TextureFormat{}; }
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

// Only CreateShader does anything: it records the request and "compiles" it (or fails, when asked to).
struct FakeDevice : RHI::IGraphicsDevice
{
    struct Compile { std::string file; RHI::ShaderStage stage; std::string source; };
    std::vector<Compile> compiles;
    bool failCompiles = false;
    std::atomic<bool> hold{ false };                // the shaders of material graphs are not ready before this is false again
    std::atomic<bool> holdAll{ false };             // nor is any
    std::mutex mutex;                               // (those may be made on a worker)
    std::string failMatching;                       // fail only the compiles whose file name contains this (empty: all, when failCompiles)
    RHI::DeviceCapability capability{};

    bool Initialize(void*, uint32_t, uint32_t) override { return true; }
    void Shutdown() override {}
    std::shared_ptr<RHI::IBuffer> CreateBuffer(const RHI::BufferDesc&) override { return nullptr; }
    std::shared_ptr<RHI::ITexture> CreateTexture(const RHI::TextureDesc&) override { return nullptr; }
    std::shared_ptr<RHI::IShader> CreateShader(const RHI::ShaderDesc& desc) override
    {
        while (hold && desc.sourceCode.find("HAS_MATERIAL_GRAPH") != std::string::npos) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        while (holdAll) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        const std::lock_guard<std::mutex> lock(mutex);
        compiles.push_back({ desc.debugName, desc.stage, desc.sourceCode });
        if (failCompiles && (failMatching.empty() || desc.debugName.find(failMatching) != std::string::npos))
        {
            if (desc.errorOutput) *desc.errorOutput = desc.debugName + "(3,1): error X3000: boom\nsecond line of the message";
            return nullptr;
        }
        return std::make_shared<FakeShader>(desc.stage, desc.debugName);
    }
    std::shared_ptr<RHI::IPipeline> CreatePipeline(const RHI::PipelineDesc&) override { return nullptr; }
    std::shared_ptr<RHI::ISampler> CreateSampler(const RHI::SamplerDesc&) override { return nullptr; }
    std::shared_ptr<RHI::IRenderPass> CreateRenderPass(const RHI::RenderPassDesc&) override { return nullptr; }
    std::shared_ptr<RHI::IFence> CreateFence(const RHI::FenceDesc&) override { return nullptr; }
    std::shared_ptr<RHI::IQuery> CreateQuery(const RHI::QueryDesc&) override { return nullptr; }
    std::shared_ptr<RHI::ICommandBuffer> CreateCommandBuffer() override { return nullptr; }
    void Submit(RHI::ICommandBuffer*) override {}
    void Submit(RHI::ICommandBuffer**, uint32_t, RHI::IFence*) override {}
    void Present() override {}
    void WaitIdle() override {}
    RHI::GraphicsAPI GetAPI() const override { return RHI::GraphicsAPI::DirectX11; }
    const RHI::DeviceCapability& GetCapabilities() const override { return capability; }
    void* GetnativeDevice() const override { return nullptr; }
    void Resize(uint32_t, uint32_t) override {}
    RHI::ITexture* GetBackBuffer() override { return nullptr; }
    RHI::ITexture* GetDepthBuffer() override { return nullptr; }
    uint32_t GetBackBufferWidth() const override { return 0; }
    uint32_t GetBackBufferHeight() const override { return 0; }
    uint32_t GetCurrentBackBufferIndex() const override { return 0; }
    MemoryStats GetMemoryStats() const override { return MemoryStats{}; }
    uint64_t GetTimestampFrequency() const override { return 1; }
    void SetVSync(bool) override {}
    bool IsVSync() const override { return false; }
    std::shared_ptr<RHI::ITextureReadback> CreateTextureReadback() override { return nullptr; }
    bool ReadTexture(RHI::ITexture*, uint32_t, uint32_t, std::vector<uint8_t>&) override { return false; }
};

// A folder with a dummy file for every shader of every shading model, and a cache that reads them.
struct Env
{
    Env()
    {
        dir = (fs::temp_directory_path() / "dx_shader_cache_tests").generic_string() + "/";
        fs::remove_all(dir);
        fs::create_directories(dir);
        std::ofstream(dir + "common.hlsli") << "// common\n";
        std::ofstream(dir + "surface.hlsli") << "#include \"common.hlsli\"\n";          // an include that includes: both are dependencies
        for (const ShadingModelInfo& info : ShadingModels::All())
            for (const char* file : { info.vertexShader, info.pixelShader })
                std::ofstream(dir + file) << "// " << file << "\n#include \"common.hlsli\"\n#include \"surface.hlsli\"\n";
        std::ofstream(dir + "ShadowCaster.vs.hlsl") << "#include \"common.hlsli\"\n";
        std::ofstream(dir + "ShadowCaster.ps.hlsl") << "#include \"common.hlsli\"\n";      // the pixel shader of a cut-out caster
        std::ofstream(dir + "Fullscreen.vs.hlsl") << "// one triangle\n";
        device = std::make_shared<FakeDevice>();
        cache = std::make_unique<ShaderCache>(device);
        ShaderCacheConfig config;
        config.shaderDirectory = dir;
        initialized = cache->Initialize(config);
        nothingAtStart = device->compiles.empty();
    }
    ~Env() { cache.reset(); std::error_code ec; fs::remove_all(dir, ec); }

    // "the file was saved": new content and a modification time that is different from before
    void Touch(const std::string& name, const std::string& content = "// edited\n")
    {
        std::ofstream(dir + name) << content;
        fs::last_write_time(dir + name, fs::file_time_type::clock::now() + std::chrono::seconds(++touches * 10));
    }
    void Frames(int count) { for (int i = 0; i < count; ++i) cache->Update(); }
    int touches = 0;

    // the compiles of the pixel shader since the last call, as the file names
    std::vector<std::string> Compiled()
    {
        std::vector<std::string> out;
        for (const auto& c : device->compiles) out.push_back(fs::path(c.file).filename().string() + (c.stage == RHI::ShaderStage::Vertex ? "(vs)" : "(ps)"));
        device->compiles.clear();
        return out;
    }
    bool SourceHas(size_t compile, const char* text) const { return device->compiles.at(compile).source.find(text) != std::string::npos; }

    std::string dir;
    std::shared_ptr<FakeDevice> device;
    std::unique_ptr<ShaderCache> cache;
    bool initialized = false, nothingAtStart = false;

    // ---- made by workers (ShaderCacheConfig::compileAside)
    void Aside() { ShaderCacheConfig config = cache->GetConfig(); config.compileAside = true; cache->SetConfig(config); }
    // lets go what was held, and waits until it is made: the program itself is put in its place by the next Update
    void LetGo(size_t compiles)
    {
        device->holdAll = false;
        for (int i = 0; i < 1000; ++i) { { const std::lock_guard<std::mutex> lock(device->mutex); if (device->compiles.size() >= compiles) break; } std::this_thread::sleep_for(std::chrono::milliseconds(1)); }
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    bool AllMade() { for (int i = 0; i < 1000 && cache->Making() > 0; ++i) { cache->Update(); std::this_thread::sleep_for(std::chrono::milliseconds(1)); } return cache->Making() == 0; }
};

static VertexLayout Basic()   { VertexLayout l = VertexLayout::CreateBasic();   l.Finalize(); return l; }
static VertexLayout Lit()     { VertexLayout l = VertexLayout::CreateLit();     l.Finalize(); return l; }
static VertexLayout Skinned() { VertexLayout l = VertexLayout::CreateSkinned(); l.Finalize(); return l; }

// ------------------------------------------------------------------------------------------------ the layout and the key
static void TestLayoutHashAndMask()
{
    // equal layouts built separately hash the same; different ones do not
    CHECK(Lit().GetHash() == Lit().GetHash());
    CHECK(Basic().GetHash() != Lit().GetHash() && Lit().GetHash() != Skinned().GetHash() && Basic().GetHash() != Skinned().GetHash());
    CHECK(Basic().GetHash() != 0);

    // a finalized layout has its hash and mask cached; an unfinalized one computes the same numbers
    VertexLayout open;                                                        // (the CreateXxx helpers hand out finalized layouts)
    open.Position().Normal().Tangent().TexCoord(0);
    CHECK(!open.IsFinalized());
    const uint64_t before = open.GetHash();
    const uint32_t maskBefore = open.GetAttributeMask();
    open.Finalize();
    CHECK(open.GetHash() == before && open.GetAttributeMask() == maskBefore && open.GetHash() == Lit().GetHash());

    // the format and the slot are part of the hash (they used to be part of the string)
    VertexLayout a, b, c;
    a.Position().Normal(RHI::DataFormat::Float3);
    b.Position().Normal(RHI::DataFormat::Float4);
    c.Position().Normal(RHI::DataFormat::Float3, 1);
    CHECK(a.GetHash() != b.GetHash() && a.GetHash() != c.GetHash() && b.GetHash() != c.GetHash());
    VertexLayout order1, order2;
    order1.Position().Normal(); order2.Normal().Position();
    CHECK(order1.GetHash() != order2.GetHash());                              // the order matters, as it does for the input layout

    // the mask is what HasAttribute answers for slot 0, for every type at once
    for (RHI::VertexAttributeType type : { RHI::VertexAttributeType::Position, RHI::VertexAttributeType::Normal, RHI::VertexAttributeType::Tangent,
                                           RHI::VertexAttributeType::TexCoord0, RHI::VertexAttributeType::TexCoord1, RHI::VertexAttributeType::Color0,
                                           RHI::VertexAttributeType::BlendIndices, RHI::VertexAttributeType::BlendWeights })
        for (const VertexLayout& layout : { Basic(), Lit(), Skinned(), a, c })
            CHECK(((layout.GetAttributeMask() >> static_cast<uint32_t>(type)) & 1u) == (layout.HasAttribute(type) ? 1u : 0u));
    CHECK(((c.GetAttributeMask() >> static_cast<uint32_t>(RHI::VertexAttributeType::Normal)) & 1u) == 0u);   // in slot 1: not in the mask
    VertexLayout empty; empty.Finalize();
    CHECK(empty.GetAttributeMask() == 0 && empty.GetHash() != 0);
}

static void TestKey()
{
    ShaderVariantKey a, b;
    a.model = b.model = ShadingModel::Lit; a.featureFlags = b.featureFlags = 5; a.textureMask = b.textureMask = 9; a.layoutHash = b.layoutHash = 77;
    CHECK(a == b && ShaderVariantKeyHash{}(a) == ShaderVariantKeyHash{}(b));
    auto differs = [&](auto change) { ShaderVariantKey k = a; change(k); return !(k == a); };
    CHECK(differs([](ShaderVariantKey& k) { k.model = ShadingModel::Unlit; }));
    CHECK(differs([](ShaderVariantKey& k) { k.featureFlags ^= 1; }));
    CHECK(differs([](ShaderVariantKey& k) { k.textureMask ^= 1; }));
    CHECK(differs([](ShaderVariantKey& k) { k.layoutHash ^= 1; }));

    // many different keys, few collisions in the hash (it is a hash map's key)
    std::set<size_t> hashes;
    size_t keys = 0;
    for (uint32_t flags = 0; flags < 64; ++flags)
        for (uint32_t mask = 0; mask < 64; ++mask)
            for (uint64_t layout = 1; layout <= 3; ++layout)
            {
                ShaderVariantKey k; k.featureFlags = flags; k.textureMask = mask; k.layoutHash = layout;
                hashes.insert(ShaderVariantKeyHash{}(k)); ++keys;
            }
    CHECK(hashes.size() == keys);

    const std::string text = a.ToString();
    CHECK(text.rfind("Lit_5_t9_", 0) == 0 && text.size() == std::string("Lit_5_t9_").size() + 16);
}

// ------------------------------------------------------------------------------------------------ the cache
static void TestFeaturesOfALayout()
{
    Env env;
    CHECK(env.initialized);
    const uint32_t basic = env.cache->AnalyzeVertexLayout(Basic());
    CHECK(basic == (ShaderFeature::HasNormals | ShaderFeature::HasTexCoords));
    CHECK(env.cache->AnalyzeVertexLayout(Lit()) == (ShaderFeature::HasNormals | ShaderFeature::HasTexCoords | ShaderFeature::HasTangents));
    CHECK(env.cache->AnalyzeVertexLayout(Skinned()) == (ShaderFeature::HasNormals | ShaderFeature::HasTexCoords | ShaderFeature::HasTangents | ShaderFeature::HasSkinning));
    VertexLayout extra; extra.Position().Normal().TexCoord(0).TexCoord(1).Color(0);
    extra.Finalize();
    CHECK(env.cache->AnalyzeVertexLayout(extra) == (ShaderFeature::HasNormals | ShaderFeature::HasTexCoords | ShaderFeature::HasSecondTexCoords | ShaderFeature::HasVertexColors));
    VertexLayout none; none.Position(); none.Finalize();
    CHECK(env.cache->AnalyzeVertexLayout(none) == 0);

    // the GPU terrain's patch: its own vertex shader, and to the pixel shader it looks like a mesh with normals, tangents and UVs
    const VertexLayout patch = VertexLayout::CreateTerrainPatch();
    CHECK(patch.IsTerrainPatch() && !Lit().IsTerrainPatch() && !none.IsTerrainPatch());
    CHECK(env.cache->AnalyzeVertexLayout(patch) == (ShaderFeature::TerrainPatch | ShaderFeature::HasNormals | ShaderFeature::HasTexCoords | ShaderFeature::HasTangents));
    CHECK(patch.GetHash() != Lit().GetHash());                     // never the variant of a mesh that really has those attributes
    VertexLayout custom;                                           // another Custom attribute is not a patch
    custom.Position();
    custom.AddAttribute(RHI::VertexAttribute(RHI::VertexAttributeType::Custom, RHI::DataFormat::Float, "SOMETHING"));
    custom.Finalize();
    CHECK(!custom.IsTerrainPatch() && env.cache->AnalyzeVertexLayout(custom) == 0);
}

static void TestVariantsAreCompiledOnceEach()
{
    Env env;
    CHECK(env.initialized);
    Material lit("lit", ShadingModel::Lit);
    const VertexLayout litLayout = Lit();

    auto first = env.cache->GetShaderForMaterial(litLayout, &lit);
    CHECK(first && first->IsValid());
    CHECK(env.Compiled() == (std::vector<std::string>{ "Standard.vs.hlsl(vs)", "Lit.ps.hlsl(ps)" }));
    CHECK(env.cache->GetStats().cacheMisses == 1 && env.cache->GetStats().cacheHits == 0 && env.cache->GetStats().totalVariants == 1);

    // the same again, and with an equal layout that was built separately: the same program, nothing compiled
    CHECK(env.cache->GetShaderForMaterial(litLayout, &lit) == first);
    const VertexLayout again = Lit();
    CHECK(env.cache->GetShaderForMaterial(again, &lit) == first);
    Material otherLit("another material, same shape", ShadingModel::Lit);
    CHECK(env.cache->GetShaderForMaterial(litLayout, &otherLit) == first);                  // materials do not matter, only what the shader depends on
    CHECK(env.device->compiles.empty() && env.cache->GetStats().cacheHits == 3 && env.cache->GetStats().totalVariants == 1);

    // each thing the shader depends on makes another variant, compiled with what it needs
    auto skinned = env.cache->GetShaderForMaterial(Skinned(), &lit);
    CHECK(skinned && skinned != first && env.device->compiles.size() == 2);
    CHECK(env.SourceHas(0, "#define HAS_SKINNING_ATTRIBUTES 1") && env.SourceHas(1, "#define HAS_SKINNING_ATTRIBUTES 1"));
    CHECK(env.SourceHas(0, "#define HAS_TANGENT_ATTRIBUTE 1") && env.SourceHas(0, "#define ENABLE_SHADOWS 1"));
    env.Compiled();

    Material textured("textured", ShadingModel::Lit);
    textured.SetTexture(TextureSlot::Diffuse, std::make_shared<FakeTexture>());
    auto withTexture = env.cache->GetShaderForMaterial(litLayout, &textured);
    CHECK(withTexture && withTexture != first && env.device->compiles.size() == 2);
    CHECK(env.SourceHas(1, "#define HAS_DIFFUSE_TEXTURE 1") && !env.SourceHas(0, "HAS_SKINNING"));
    env.Compiled();
    Material texturedToo("textured too", ShadingModel::Lit);
    texturedToo.SetTexture(TextureSlot::Diffuse, std::make_shared<FakeTexture>());           // another texture OBJECT, the same slot: the same variant
    CHECK(env.cache->GetShaderForMaterial(litLayout, &texturedToo) == withTexture && env.device->compiles.empty());

    Material glass("glass", ShadingModel::Lit);
    glass.SetBlendMode(RHI::BlendMode::AlphaBlend);
    auto blended = env.cache->GetShaderForMaterial(litLayout, &glass);
    CHECK(blended && blended != first && env.SourceHas(1, "#define ALPHA_TEST_THRESHOLD 0.1") && env.SourceHas(1, "#define ENABLE_ALPHA_TEST 1"));
    env.Compiled();

    Material unlit("unlit", ShadingModel::Unlit);
    auto flat = env.cache->GetShaderForMaterial(litLayout, &unlit);
    CHECK(flat && env.Compiled() == (std::vector<std::string>{ "Standard.vs.hlsl(vs)", "Unlit.ps.hlsl(ps)" }));
    CHECK(env.cache->GetStats().totalVariants == 5);                                         // lit, skinned, textured, blended, unlit

    CHECK(env.cache->GetShaderForMaterial(Lit(), nullptr) != nullptr);                       // no material: the fallback, not a crash
}

// A CUT-OUT material (RenderState::alphaTest) is its own variant: the pixel shader discards below alpha 0.5, the shaders' own default,
// so the cut-out defines the switch and NOT a threshold. A blended material keeps its soft 0.1. One that is both gets the cut-out's.
static void TestCutoutVariants()
{
    Env env;
    CHECK(env.initialized);
    const VertexLayout litLayout = Lit();

    Material solid("solid", ShadingModel::Lit);
    auto opaque = env.cache->GetShaderForMaterial(litLayout, &solid);
    CHECK(opaque && env.Compiled().size() == 2);
    CHECK(env.cache->GetStats().totalVariants == 1);

    Material leaf("leaf", ShadingModel::Lit);
    leaf.SetRenderState(RenderState::Cutout());
    auto cutout = env.cache->GetShaderForMaterial(litLayout, &leaf);
    CHECK(cutout && cutout != opaque && env.device->compiles.size() == 2);                      // another variant, compiled
    if (env.device->compiles.size() != 2) return;                                                // (nothing to read below: a clean FAIL, not a crash)
    CHECK(env.SourceHas(1, "#define ENABLE_ALPHA_TEST 1"));                                       // the pixel shader discards ...
    CHECK(!env.SourceHas(1, "ALPHA_TEST_THRESHOLD"));                                            // ... at the shaders' own 0.5
    env.Compiled();

    // another cut-out material of the same shape shares it; switching the flag off gives the solid program back
    Material leaf2("another leaf", ShadingModel::Lit);
    leaf2.SetAlphaTest(true);
    CHECK(env.cache->GetShaderForMaterial(litLayout, &leaf2) == cutout && env.device->compiles.empty());
    leaf2.SetAlphaTest(false);
    CHECK(env.cache->GetShaderForMaterial(litLayout, &leaf2) == opaque && env.device->compiles.empty());

    // the texture mask still splits cut-outs (a leaf with and without a picture are different shaders)
    Material picture("picture", ShadingModel::Lit);
    picture.SetRenderState(RenderState::Cutout());
    picture.SetTexture(TextureSlot::Diffuse, std::make_shared<FakeTexture>());
    auto textured = env.cache->GetShaderForMaterial(litLayout, &picture);
    CHECK(textured && textured != cutout && env.device->compiles.size() == 2);
    if (env.device->compiles.size() != 2) return;
    CHECK(env.SourceHas(1, "#define HAS_DIFFUSE_TEXTURE 1") && env.SourceHas(1, "#define ENABLE_ALPHA_TEST 1"));
    env.Compiled();

    // blended: the soft 0.1, as before
    Material glass("glass", ShadingModel::Lit);
    glass.SetBlendMode(RHI::BlendMode::AlphaBlend);
    auto blended = env.cache->GetShaderForMaterial(litLayout, &glass);
    CHECK(blended && blended != cutout && env.device->compiles.size() == 2);
    if (env.device->compiles.size() != 2) return;
    CHECK(env.SourceHas(1, "#define ALPHA_TEST_THRESHOLD 0.1") && env.SourceHas(1, "#define ENABLE_ALPHA_TEST 1"));
    env.Compiled();

    // both: the artist asked for holes, so the cut-out's threshold wins, and it is a variant of its own
    Material both("both", ShadingModel::Lit);
    both.SetBlendMode(RHI::BlendMode::AlphaBlend);
    both.SetAlphaTest(true);
    auto hybrid = env.cache->GetShaderForMaterial(litLayout, &both);
    CHECK(hybrid && hybrid != blended && hybrid != cutout && env.device->compiles.size() == 2);
    if (env.device->compiles.size() != 2) return;
    CHECK(env.SourceHas(1, "#define ENABLE_ALPHA_TEST 1") && !env.SourceHas(1, "ALPHA_TEST_THRESHOLD"));

    // it works for every shading model that reads a material, not just Lit
    Material unlitLeaf("unlit leaf", ShadingModel::Unlit);
    unlitLeaf.SetAlphaTest(true);
    env.Compiled();
    auto flatCut = env.cache->GetShaderForMaterial(litLayout, &unlitLeaf);
    CHECK(flatCut && env.device->compiles.size() == 2);
    if (env.device->compiles.size() != 2) return;
    CHECK(env.SourceHas(1, "#define ENABLE_ALPHA_TEST 1"));
}

// What the PASS asks for: a second picture to write (only the opaque pass with ambient occlusion has one bound, and a shader that writes
// one that is not there gets a warning per draw from D3D11), and the solid pixels of a blended surface alone.
static void TestPassVariants()
{
    Env env;
    CHECK(env.initialized);
    const VertexLayout layout = Lit();
    Material solid("solid", ShadingModel::Lit);
    auto plain = env.cache->GetShaderForMaterial(layout, &solid);
    CHECK(plain && !env.SourceHas(1, "#define WRITES_AMBIENT 1"));
    env.Compiled();
    auto both = env.cache->GetShaderForMaterial(layout, &solid, ShaderFeature::AmbientTarget);
    CHECK(both && both != plain && env.device->compiles.size() == 2);
    if (env.device->compiles.size() != 2) return;
    CHECK(env.SourceHas(1, "#define WRITES_AMBIENT 1"));
    env.Compiled();
    CHECK(env.cache->GetShaderForMaterial(layout, &solid) == plain && env.device->compiles.empty());

    Material leaf("leaf", ShadingModel::Lit);
    leaf.SetRenderState(RenderState::Blended());
    auto soft = env.cache->GetShaderForMaterial(layout, &leaf);
    env.Compiled();
    auto part = env.cache->GetShaderForMaterial(layout, &leaf, ShaderFeature::SolidPart);
    CHECK(part && part != soft && env.device->compiles.size() == 2);
    if (env.device->compiles.size() != 2) return;
    CHECK(env.SourceHas(1, "#define ALPHA_TEST_THRESHOLD 0.95") && !env.SourceHas(1, "ALPHA_TEST_THRESHOLD 0.1") && env.SourceHas(1, "#define ENABLE_ALPHA_TEST 1"));
}

static void TestFailuresFallBack()
{
    Env env;
    Material lit("lit", ShadingModel::Lit);
    env.device->failCompiles = true;
    auto broken = env.cache->GetShaderForMaterial(Lit(), &lit);
    CHECK(!broken);                                                                          // nothing compiles: nothing to give (and no crash)
    CHECK(env.cache->GetStats().compilationFailures == 1 && env.cache->GetStats().totalVariants == 0);

    // asking again does NOT compile again: a broken shader would otherwise be compiled for every draw of every frame
    env.device->compiles.clear();
    for (int i = 0; i < 50; ++i) CHECK(!env.cache->GetShaderForMaterial(Lit(), &lit));
    CHECK(env.device->compiles.empty() && env.cache->GetStats().compilationFailures == 1);

    // it is tried again when asked to (or when a file it was made from changes: see the hot reload tests)
    env.device->failCompiles = false;
    CHECK(!env.cache->GetShaderForMaterial(Lit(), &lit));                                    // (still remembered as failed)
    env.cache->ReloadAllShaders();
    auto good = env.cache->GetShaderForMaterial(Lit(), &lit);
    CHECK(good && good->IsValid() && env.cache->GetStats().totalVariants == 1 && env.cache->ErrorCount() == 0);

    ShaderCache uninitialized(env.device);
    CHECK(!uninitialized.GetShaderForMaterial(Lit(), &lit));                                 // not initialized: refused
}

static void TestReloadRebuildsWhatDependsOnTheFile()
{
    Env env;
    Material lit("lit", ShadingModel::Lit), unlit("unlit", ShadingModel::Unlit);
    auto a = env.cache->GetShaderForMaterial(Lit(), &lit);
    auto b = env.cache->GetShaderForMaterial(Lit(), &unlit);
    env.Compiled();

    // a changed pixel shader rebuilds, right now, the variants made from it and only those
    env.cache->ReloadShader(env.dir + "Lit.ps.hlsl");
    CHECK(env.Compiled() == (std::vector<std::string>{ "Standard.vs.hlsl(vs)", "Lit.ps.hlsl(ps)" }));
    CHECK(env.cache->GetShaderForMaterial(Lit(), &unlit) == b);
    auto a2 = env.cache->GetShaderForMaterial(Lit(), &lit);
    CHECK(a2 && a2 != a && env.device->compiles.empty());                                   // the lookup that follows costs nothing
    CHECK(env.cache->GetStats().hotReloads == 1 && env.cache->GetStats().totalVariants == 2);

    // the vertex shader is shared by both: both are rebuilt
    env.cache->ReloadShader(env.dir + "Standard.vs.hlsl");
    CHECK(env.Compiled().size() == 4);
    auto a3 = env.cache->GetShaderForMaterial(Lit(), &lit);
    auto b3 = env.cache->GetShaderForMaterial(Lit(), &unlit);
    CHECK(a3 != a2 && b3 != b && env.device->compiles.empty());

    // a file nothing was made from: nothing happens
    env.cache->ReloadShader(env.dir + "Skybox.ps.hlsl");
    CHECK(env.device->compiles.empty());

    env.cache->ReloadAllShaders();
    CHECK(env.Compiled().size() == 4);
    CHECK(env.cache->GetShaderForMaterial(Lit(), &lit) != a3);
}

static void TestIncludesAreFound()
{
    const std::string source =
        "// #include \"in_a_comment.hlsli\"\n"
        "/* #include \"in_a_block.hlsli\"\n"
        "   #include \"still_in_the_block.hlsli\" */\n"
        "#include \"common.hlsli\"\n"
        "  #  include   \"spaced.hlsli\"   // trailing comment\n"
        "#include <system.h>\n"
        "#define NOT_AN_INCLUDE 1\n"
        "#include \"sub/surface.hlsli\"\r\n"
        "float4 main() : SV_Target { return 0; }\n";
    const auto found = ShaderUtils::FindIncludes(source, "assets/shaders");
    CHECK((found == std::vector<std::string>{ "assets/shaders/common.hlsli", "assets/shaders/spaced.hlsli", "assets/shaders/sub/surface.hlsli" }));
    CHECK((ShaderUtils::FindIncludes("#include \"a.hlsli\"", "") == std::vector<std::string>{ "a.hlsli" }));
    CHECK(ShaderUtils::FindIncludes("", "d").empty() && ShaderUtils::FindIncludes("#include \"unterminated", "d").empty());
}

static void TestUpdateWatchesFilesAndTheirIncludes()
{
    Material lit("lit", ShadingModel::Lit), unlit("unlit", ShadingModel::Unlit);
    {   // hot reload is off: files change, frames pass, nothing is rebuilt
        Env off;
        auto a = off.cache->GetShaderForMaterial(Lit(), &lit);
        off.Compiled();
        off.Touch("Lit.ps.hlsl");
        off.Frames(100);
        CHECK(off.device->compiles.empty() && off.cache->GetShaderForMaterial(Lit(), &lit) == a);
    }

    Env env;
    auto a = env.cache->GetShaderForMaterial(Lit(), &lit);
    auto b = env.cache->GetShaderForMaterial(Lit(), &unlit);
    env.Compiled();

    // turned on AFTER the variants were built: they are watched all the same. It looks every 30th frame, not every frame
    env.cache->EnableHotReload(true);
    env.Touch("Lit.ps.hlsl");
    env.Frames(29);
    CHECK(env.device->compiles.empty());
    env.Frames(1);
    CHECK(env.Compiled() == (std::vector<std::string>{ "Standard.vs.hlsl(vs)", "Lit.ps.hlsl(ps)" }));
    auto a2 = env.cache->GetShaderForMaterial(Lit(), &lit);
    CHECK(a2 != a && env.cache->GetShaderForMaterial(Lit(), &unlit) == b);                // only the lit variant was made from Lit.ps.hlsl

    // a file that is only INCLUDED: both shaders include common.hlsli, so a change there rebuilds everything (surface.hlsli includes it too)
    env.Frames(30);
    CHECK(env.device->compiles.empty());                                                   // nothing changed: nothing happens
    env.Touch("common.hlsli");
    env.Frames(30);
    CHECK(env.Compiled().size() == 4);
    auto a3 = env.cache->GetShaderForMaterial(Lit(), &lit);
    CHECK(a3 != a2 && env.cache->GetShaderForMaterial(Lit(), &unlit) != b);

    // an include of an include
    env.Touch("surface.hlsli");
    env.Frames(30);
    CHECK(env.Compiled().size() == 4);

    // a file nobody uses: nothing
    env.Touch("Skybox.vs.hlsl");
    env.Frames(60);
    CHECK(env.device->compiles.empty());

    // the interval is the config's
    ShaderCacheConfig config = env.cache->GetConfig();
    config.hotReloadCheckFrames = 5;
    env.cache->SetConfig(config);
    env.Touch("Lit.ps.hlsl");
    env.Frames(4);
    CHECK(env.device->compiles.empty());
    env.Frames(5);
    CHECK(env.Compiled().size() == 2);
}

static void TestUpdateCountsFrames()
{
    Env env;
    const size_t before = env.cache->GetStats().cacheHits;
    env.Frames(10);
    CHECK(env.cache->GetStats().cacheHits == before);
    ShaderCache notStarted(env.device);
    notStarted.Update();                                                                   // not initialized: nothing happens (it used to be the other way round)
}

static void TestCompileErrorsAreKeptUntilFixed()
{
    Env env;
    std::vector<ShaderCompileError> heard;
    env.cache->SetErrorHandler([&](const ShaderCompileError& e) { heard.push_back(e); });
    Material lit("lit", ShadingModel::Lit);
    CHECK(env.cache->ErrorCount() == 0 && env.cache->GetErrors().empty());

    env.device->failCompiles = true;
    CHECK(!env.cache->GetShaderForMaterial(Lit(), &lit));
    // both files were compiled and both failed: two errors, each with the compiler's message and the file (the fallback fails the same
    // way, and the same failure is listed and reported once)
    const auto errors = env.cache->GetErrors();
    CHECK(errors.size() == 2 && env.cache->ErrorCount() == 2);
    CHECK(errors[0].file.find("Lit.ps.hlsl") != std::string::npos);                          // sorted by file: "Lit.ps" before "Standard.vs"
    CHECK(errors[1].file.find("Standard.vs.hlsl") != std::string::npos);
    CHECK(errors[0].message.find("error X3000: boom") != std::string::npos && errors[0].message.find("second line") != std::string::npos);
    CHECK(heard.size() == 2);                                                                // the handler heard each distinct failure once

    // asking again changes nothing: not compiled again, not reported again
    for (int i = 0; i < 10; ++i) env.cache->GetShaderForMaterial(Lit(), &lit);
    CHECK(env.cache->ErrorCount() == 2 && heard.size() == 2);

    // one of the two is fixed (a reload tries again): only that one goes
    env.device->failMatching = "Lit.ps";
    env.cache->ReloadAllShaders();
    CHECK(env.cache->ErrorCount() == 1 && env.cache->GetErrors()[0].file.find("Lit.ps.hlsl") != std::string::npos);

    // everything compiles: nothing left, and the variant is there
    env.device->failCompiles = false;
    env.cache->ReloadAllShaders();
    CHECK(env.cache->GetShaderForMaterial(Lit(), &lit));
    CHECK(env.cache->ErrorCount() == 0);

    // errors belong to a file AND its defines: another variant compiling does not hide a failing one
    Material textured("textured", ShadingModel::Lit);
    textured.SetTexture(TextureSlot::Diffuse, std::make_shared<FakeTexture>());
    env.device->failCompiles = true; env.device->failMatching = "Lit.ps";
    CHECK(!env.cache->GetShaderForMaterial(Lit(), &textured));
    CHECK(env.cache->ErrorCount() == 1);
    env.device->failCompiles = false;
    CHECK(env.cache->GetShaderForMaterial(Skinned(), &lit));                                 // a different variant of the same files compiles fine
    CHECK(env.cache->ErrorCount() == 1);                                                      // and the failing one is still listed
    env.cache->ReloadAllShaders();
    CHECK(env.cache->GetShaderForMaterial(Lit(), &textured));
    CHECK(env.cache->ErrorCount() == 0);

    // a missing file is an error too, with a message that says so; the fallback shader is what draws meanwhile
    fs::remove(env.dir + "Unlit.ps.hlsl");
    Material unlit("unlit", ShadingModel::Unlit);
    env.device->compiles.clear();
    auto stopgap = env.cache->GetShaderForMaterial(Lit(), &unlit);
    CHECK(stopgap && env.Compiled() == (std::vector<std::string>{ "Standard.vs.hlsl(vs)", "Lit.ps.hlsl(ps)" }));      // (the fallback: Lit's pixel shader)
    const auto missing = env.cache->GetErrors();
    CHECK(missing.size() == 1 && missing[0].file.find("Unlit.ps.hlsl") != std::string::npos && missing[0].message.find("does not exist") != std::string::npos);
    CHECK(heard.size() >= 1 && heard.back().file.find("Unlit.ps.hlsl") != std::string::npos);

    // the file appears: with hot reload on it is noticed, the variant is rebuilt from the real file and the error goes
    env.cache->EnableHotReload(true);
    env.Frames(30);
    CHECK(env.device->compiles.empty());                                                    // nothing changed yet
    std::ofstream(env.dir + "Unlit.ps.hlsl") << "// back\n";
    env.Frames(30);
    CHECK(env.Compiled() == (std::vector<std::string>{ "Standard.vs.hlsl(vs)", "Unlit.ps.hlsl(ps)" }));
    CHECK(env.cache->ErrorCount() == 0 && env.cache->GetShaderForMaterial(Lit(), &unlit) != stopgap);

    fs::remove(env.dir + "Unlit.ps.hlsl");                                                  // and it can go away again: reloading says so
    env.cache->ReloadAllShaders();
    CHECK(env.cache->ErrorCount() == 1);

    env.cache->SetErrorHandler(nullptr);                                                   // (a handler can be taken away)
    const size_t heardBefore = heard.size();
    env.cache->GetShaderForMaterial(Lit(), &unlit);
    CHECK(heard.size() == heardBefore);
    env.cache->ClearCache();
    CHECK(env.cache->ErrorCount() == 0);
}

static void TestAFailedReloadKeepsTheOldProgram()
{
    Env env;
    env.cache->EnableHotReload(true);
    Material lit("lit", ShadingModel::Lit);
    auto good = env.cache->GetShaderForMaterial(Lit(), &lit);
    CHECK(good);
    env.Compiled();

    // the file is saved with an error in it: the variant could not be rebuilt, the old one keeps drawing, the error is listed
    env.device->failCompiles = true; env.device->failMatching = "Lit.ps";
    env.Touch("Lit.ps.hlsl", "this does not compile");
    env.Frames(30);
    CHECK(env.cache->GetShaderForMaterial(Lit(), &lit) == good);                           // not nullptr, not a fallback: the same program
    CHECK(env.cache->ErrorCount() == 1 && env.cache->GetErrors()[0].file.find("Lit.ps.hlsl") != std::string::npos);
    CHECK(env.cache->GetStats().hotReloads == 0 && env.cache->GetStats().totalVariants == 1);
    env.Compiled();

    // the file is not tried again until it changes
    env.Frames(90);
    CHECK(env.device->compiles.empty() && env.cache->ErrorCount() == 1);

    // fixed: rebuilt, the error is gone
    env.device->failCompiles = false;
    env.Touch("Lit.ps.hlsl", "// fixed\n");
    env.Frames(30);
    auto fixed = env.cache->GetShaderForMaterial(Lit(), &lit);
    CHECK(fixed && fixed != good && env.cache->ErrorCount() == 0 && env.cache->GetStats().hotReloads == 1);

    // an error in an INCLUDED file (the compiler reports it against the shader that includes it): same thing
    env.device->failCompiles = true; env.device->failMatching = "";
    env.Touch("common.hlsli", "garbage");
    env.Frames(30);
    CHECK(env.cache->GetShaderForMaterial(Lit(), &lit) == fixed && env.cache->ErrorCount() == 2);
    env.device->failCompiles = false;
    env.Touch("common.hlsli", "// fixed too\n");
    env.Frames(30);
    CHECK(env.cache->GetShaderForMaterial(Lit(), &lit) != fixed && env.cache->ErrorCount() == 0);
}

static void TestShadowCasterIsWatchedToo()
{
    Env env;
    env.cache->EnableHotReload(true);
    auto caster = env.cache->GetShadowCasterShader(Lit());
    CHECK(caster && env.Compiled() == (std::vector<std::string>{ "ShadowCaster.vs.hlsl(vs)" }));
    auto skinnedCaster = env.cache->GetShadowCasterShader(Skinned());
    CHECK(skinnedCaster && skinnedCaster != caster);
    env.Compiled();

    env.Touch("common.hlsli");                                                              // ShadowCaster.vs.hlsl includes it
    env.Frames(30);
    CHECK(env.Compiled().size() == 2);                                                      // both casters rebuilt
    CHECK(env.cache->GetShadowCasterShader(Lit()) != caster && env.device->compiles.empty());

    // a broken edit keeps the old caster
    auto current = env.cache->GetShadowCasterShader(Lit());
    env.device->failCompiles = true;
    env.Touch("ShadowCaster.vs.hlsl", "broken");
    env.Frames(30);
    CHECK(env.cache->GetShadowCasterShader(Lit()) == current && env.cache->ErrorCount() >= 1);
}

// ------------------------------------------------------------------------------------------------ cut-out shadow casters
// A cut-out casts the shadow of its picture: its caster program has a pixel shader that discards the holes. Only what decides the
// alpha splits the variants (diffuse texture, opacity map), and only when the mesh has UVs to read them with.

static void TestShadowCasterVariantNumbers()
{
    const uint32_t diffuse = MaterialSlots::MaskBit(TextureSlot::Diffuse), opacity = MaterialSlots::MaskBit(TextureSlot::Opacity);
    const uint32_t other   = MaterialSlots::MaskBit(TextureSlot::Normal) | MaterialSlots::MaskBit(TextureSlot::Specular);

    // solid casters: two programs, whatever the material or the UVs
    CHECK(ShaderCache::ShadowCasterVariant(false, false, true, diffuse) == 0);
    CHECK(ShaderCache::ShadowCasterVariant(true,  false, false, 0) == 1);

    std::set<size_t> variants;
    variants.insert(0); variants.insert(1);
    for (const bool skinned : { false, true })
        for (const uint32_t mask : { 0u, diffuse, opacity, diffuse | opacity })
        {
            const size_t v = ShaderCache::ShadowCasterVariant(skinned, true, true, mask);
            CHECK(v >= 2 && v < ShaderCache::kShadowCasterVariants);
            variants.insert(v);
            CHECK(ShaderCache::ShadowCasterVariant(skinned, true, true, mask | other) == v);         // the slots that do not decide alpha do not split
            CHECK(ShaderCache::ShadowCasterVariant(skinned, true, false, mask) == ShaderCache::ShadowCasterVariant(skinned, true, true, 0));   // no UV: no picture
        }
    CHECK(variants.size() == ShaderCache::kShadowCasterVariants);                                       // all of them are reachable, none is shared
}

static void TestCutoutShadowCasterPrograms()
{
    Env env;
    env.cache->EnableHotReload(true);
    auto solid = env.cache->GetShadowCasterShader(Lit());
    CHECK(solid && solid->IsDepthOnly() && solid->GetPixelShader() == nullptr);                      // solid casters: no pixel shader, as before
    env.Compiled();

    // a cut-out without a picture: the pixel shader tests the material's own alpha only, so no UV and no texture
    Material bare("bare leaf", ShadingModel::Lit);
    bare.SetAlphaTest(true);
    auto plain = env.cache->GetShadowCasterShader(Lit(), &bare);
    CHECK(plain && plain != solid && plain->IsDepthOnly() && plain->GetPixelShader() != nullptr && plain->IsValid());
    CHECK(env.device->compiles.size() == 2);
    if (env.device->compiles.size() != 2) return;
    CHECK(env.SourceHas(0, "#define SHADOW_ALPHA_TEST 1") && env.SourceHas(1, "#define SHADOW_ALPHA_TEST 1"));
    CHECK(!env.SourceHas(0, "HAS_TEXCOORDS_ATTRIBUTE") && !env.SourceHas(1, "HAS_DIFFUSE_TEXTURE"));
    CHECK(env.Compiled() == (std::vector<std::string>{ "ShadowCaster.vs.hlsl(vs)", "ShadowCaster.ps.hlsl(ps)" }));

    // with a diffuse picture: UVs are passed on and the texture is read
    Material picture("leaf", ShadingModel::Lit);
    picture.SetAlphaTest(true);
    picture.SetTexture(TextureSlot::Diffuse, std::make_shared<FakeTexture>());
    auto textured = env.cache->GetShadowCasterShader(Lit(), &picture);
    CHECK(textured && textured != plain && textured != solid && env.device->compiles.size() == 2);
    if (env.device->compiles.size() != 2) return;
    for (const size_t stage : { size_t(0), size_t(1) })
        CHECK(env.SourceHas(stage, "#define SHADOW_ALPHA_TEST 1") && env.SourceHas(stage, "#define HAS_TEXCOORDS_ATTRIBUTE 1") && env.SourceHas(stage, "#define HAS_DIFFUSE_TEXTURE 1") && !env.SourceHas(stage, "HAS_OPACITY_MAP"));
    env.Compiled();

    // the same shape shares the program (another material, another normal map: nothing that decides alpha)
    Material sibling("another leaf", ShadingModel::Lit);
    sibling.SetAlphaTest(true);
    sibling.SetTexture(TextureSlot::Diffuse, std::make_shared<FakeTexture>());
    sibling.SetTexture(TextureSlot::Normal, std::make_shared<FakeTexture>());
    CHECK(env.cache->GetShadowCasterShader(Lit(), &sibling) == textured && env.device->compiles.empty());
    // a mesh WITHOUT UVs cannot read a picture: it uses the picture-less program
    VertexLayout noUV; noUV.Position(); noUV.Finalize();
    auto noPicture = env.cache->GetShadowCasterShader(noUV, &picture);
    CHECK(noPicture != textured && noPicture == plain && env.device->compiles.empty());           // the same program as the picture-less one: nothing new is compiled
    CHECK(env.cache->GetShadowCasterShader(noUV, &bare) == plain);

    // an opacity map is another variant, and with both pictures yet another
    Material opaque("opacity", ShadingModel::Lit);
    opaque.SetAlphaTest(true);
    opaque.SetTexture(TextureSlot::Opacity, std::make_shared<FakeTexture>());
    auto withOpacity = env.cache->GetShadowCasterShader(Lit(), &opaque);
    CHECK(withOpacity && withOpacity != textured && withOpacity != plain && env.SourceHas(1, "#define HAS_OPACITY_MAP 1") && !env.SourceHas(1, "HAS_DIFFUSE_TEXTURE"));
    env.Compiled();
    opaque.SetTexture(TextureSlot::Diffuse, std::make_shared<FakeTexture>());
    auto both = env.cache->GetShadowCasterShader(Lit(), &opaque);
    CHECK(both && both != withOpacity && both != textured && env.SourceHas(1, "#define HAS_OPACITY_MAP 1") && env.SourceHas(1, "#define HAS_DIFFUSE_TEXTURE 1"));
    env.Compiled();

    // a skinned cut-out is a program of its own
    auto skinned = env.cache->GetShadowCasterShader(Skinned(), &picture);
    CHECK(skinned && skinned != textured && env.SourceHas(0, "#define HAS_SKINNING_ATTRIBUTES 1") && env.SourceHas(1, "#define SHADOW_ALPHA_TEST 1"));
    env.Compiled();

    // hot reload: the pixel shader is watched. Editing it rebuilds every cut-out program and leaves the solid one alone
    env.Touch("ShadowCaster.ps.hlsl");
    env.Frames(30);
    CHECK(env.Compiled().size() == 2 * 5);                                                         // 5 cut-out programs (plain, textured, opacity, both, skinned), vs + ps each
    CHECK(env.cache->GetShadowCasterShader(Lit()) == solid && env.device->compiles.empty());
    CHECK(env.cache->GetShadowCasterShader(Lit(), &picture) != textured);
}

static void TestPruning()
{
    Env env;
    Material lit("lit", ShadingModel::Lit), unlit("unlit", ShadingModel::Unlit);
    env.cache->GetShaderForMaterial(Lit(), &lit);
    env.cache->GetShaderForMaterial(Lit(), &unlit);
    ShaderCacheConfig config = env.cache->GetConfig();
    config.maxCachedVariants = 1;
    env.cache->SetConfig(config);
    env.cache->GetShaderForMaterial(Lit(), &unlit);
    env.cache->PruneUnusedVariants();
    CHECK(env.cache->GetStats().totalVariants == 1);
}

// The cache is asked for a shader for every draw (the depth pre-pass and the colour pass): a hit must not touch the heap.
static void TestAHitAllocatesNothing()
{
    Env env;
    Material lit("lit", ShadingModel::Lit);
    Material textured("textured", ShadingModel::Lit);
    textured.SetTexture(TextureSlot::Diffuse, std::make_shared<FakeTexture>());
    const VertexLayout layout = Skinned();                       // the biggest layout there is
    auto warm = env.cache->GetShaderForMaterial(layout, &lit);
    auto warm2 = env.cache->GetShaderForMaterial(layout, &textured);
    CHECK(warm && warm2);

    const int draws = 1000;
    g_allocations = 0;
    g_counting = true;
    size_t same = 0;
    for (int i = 0; i < draws; ++i)
    {
        auto p = env.cache->GetShaderForMaterial(layout, (i & 1) ? &lit : &textured);
        same += (p == ((i & 1) ? warm : warm2)) ? 1 : 0;
    }
    g_counting = false;
    CHECK(same == static_cast<size_t>(draws));
    std::printf("    %d cached lookups: %zu heap allocations\n", draws, g_allocations.load());
    CHECK(g_allocations == 0);
}

// ------------------------------------------------------------------------------------------------ material graphs
// Wiring makes a new pixel shader, a value never does; every variant without a graph is left alone.
static MaterialGraph GlowGraph(const char* maths = "Multiply")
{
    MaterialGraph g = MaterialGraph::Empty();
    const uint32_t colour = g.Add("Colour", 0, 0), node = g.Add(maths, 0, 0);
    g.Link(colour, 0, node, 0);
    g.Link(node, 0, g.Output()->id, GraphNodes::Glow);
    return g;
}

static void TestMaterialGraphs()
{
    Env env;
    env.Touch("materialgraph.hlsli", "#include \"common.hlsli\"\n");
    env.cache->EnableHotReload(true);
    Material plain("plain", ShadingModel::Lit), glows("glows", ShadingModel::Lit);
    const auto graph = std::make_shared<MaterialGraphAsset>(GlowGraph(), "assets/materials/glow.dxgraph");
    glows.SetGraph(graph);
    const auto usual = env.cache->GetShaderForMaterial(Lit(), &plain);
    env.Compiled();
    const auto drawn = env.cache->GetShaderForMaterial(Lit(), &glows);
    CHECK(drawn && drawn != usual && env.device->compiles.size() == 1 && drawn->GetVertexShader() == usual->GetVertexShader());        // the vertex shader is the usual one
    if (env.device->compiles.size() != 1) return;
    CHECK(env.SourceHas(0, "#define HAS_MATERIAL_GRAPH 1") && env.SourceHas(0, "void MaterialGraph("));
    CHECK(env.SourceHas(0, ("#line 1 \"" + env.dir + "Lit.ps.hlsl\"").c_str()));
    env.Compiled();
    CHECK(env.cache->GetShaderForMaterial(Lit(), &glows) == drawn && env.cache->GetShaderForMaterial(Lit(), &plain) == usual && env.device->compiles.empty());

    // values, places, names, a node that leads nowhere: nothing to compile
    MaterialGraph g = graph->Graph();
    g.Find(2)->values[0] = { 5, 0, 0, 1 };
    g.Find(2)->name = "Glow";
    g.Add("Noise", 0, 0);
    graph->Set(g);
    glows.SetGraphValue(2, { 1, 2, 3, 1 });
    CHECK(env.cache->GetShaderForMaterial(Lit(), &glows) == drawn && env.device->compiles.empty());
    // two materials with one graph share it; pictures of a graph make no variant of a material that has none, nor when the graph does not read them
    Material sibling("sibling", ShadingModel::Lit);
    sibling.SetGraph(graph);
    sibling.SetTexture(TextureSlot::GraphData2, std::make_shared<FakeTexture>());
    plain.SetTexture(TextureSlot::GraphColor0, std::make_shared<FakeTexture>());
    CHECK(env.cache->GetShaderForMaterial(Lit(), &sibling) == drawn && env.cache->GetShaderForMaterial(Lit(), &plain) == usual && env.device->compiles.empty());

    // wiring: the pixel shader alone
    graph->Set(GlowGraph("Add"));
    const auto rewired = env.cache->GetShaderForMaterial(Lit(), &glows);
    CHECK(rewired && rewired != drawn && env.Compiled() == std::vector<std::string>{ "Lit.ps.hlsl(ps)" } && rewired->GetVertexShader() == drawn->GetVertexShader());
    CHECK(env.cache->TakeReplaced() && !env.cache->TakeReplaced());

    // one that does not compile: the last one stays, the message is there once, and it is not tried for every draw
    env.device->failCompiles = true;
    graph->Set(GlowGraph("Divide"));
    for (int i = 0; i < 3; ++i) CHECK(env.cache->GetShaderForMaterial(Lit(), &glows) == rewired);
    CHECK(env.Compiled().size() == 1 && env.cache->GetGraphProblems(graph->Id()).size() == 1 && env.cache->ErrorCount() == 1 && env.cache->GetErrors()[0].file == "assets/materials/glow.dxgraph");
    env.device->failCompiles = false;
    graph->Set(GlowGraph("Subtract"));
    CHECK(env.cache->GetShaderForMaterial(Lit(), &glows) != rewired && env.cache->GetGraphProblems(graph->Id()).empty() && env.cache->ErrorCount() == 0);
    const auto last = env.cache->GetShaderForMaterial(Lit(), &glows);
    env.Compiled();

    // something is wrong with the graph itself: the last one stays as well. Nothing goes into its output: the material alone
    MaterialGraph odd = graph->Graph();
    for (int i = 0; i < 5; ++i) odd.Add("Picture", 0, 0);
    odd.Link(odd.Nodes().back().id, 0, odd.Output()->id, GraphNodes::BaseColour);
    graph->Set(odd);
    CHECK(env.cache->GetShaderForMaterial(Lit(), &glows) == last && env.device->compiles.empty());
    graph->Set(MaterialGraph::Empty());
    CHECK(env.cache->GetShaderForMaterial(Lit(), &glows) == usual);
    graph->Set(GlowGraph("Subtract"));
    env.cache->GetShaderForMaterial(Lit(), &glows);
    env.Compiled();

    // the shared file of all graphs is watched
    env.Touch("materialgraph.hlsli");
    env.Frames(30);
    CHECK(env.device->compiles.empty());                                        // (made again when it is drawn)
    env.cache->GetShaderForMaterial(Lit(), &glows);
    CHECK(env.Compiled() == (std::vector<std::string>{ "Lit.vs.hlsl(vs)", "Lit.ps.hlsl(ps)" }) || env.device->compiles.empty());

    // shadows: only a cut-out whose holes the graph makes
    CHECK(env.cache->GetShadowCasterShader(Lit(), nullptr) != nullptr);
    glows.SetAlphaTest(true);
    const auto usualHoles = env.cache->GetShadowCasterShader(Lit(), &glows);
    MaterialGraph holes = GlowGraph();
    const uint32_t dissolve = holes.Add("Dissolve", 0, 0);
    holes.Link(dissolve, 0, holes.Output()->id, GraphNodes::Opacity);
    graph->Set(holes);
    env.Compiled();
    const auto caster = env.cache->GetShadowCasterShader(Lit(), &glows);
    CHECK(caster && caster != usualHoles && caster->IsDepthOnly() && env.device->compiles.size() == 2 && env.SourceHas(0, "#define SHADOW_GRAPH 1") && env.SourceHas(1, "float MaterialGraphOpacity(") && !env.SourceHas(1, "void MaterialGraph("));
    const auto motion = env.cache->GetMotionShader(Lit(), &glows);
    CHECK(motion && motion != caster && !motion->IsDepthOnly());
    env.Compiled();

    // looking one up is as cheap as any other
    const VertexLayout layout = Lit();
    const auto warm = env.cache->GetShaderForMaterial(layout, &glows);
    g_allocations = 0;
    g_counting = true;
    size_t same = 0;
    for (int i = 0; i < 1000; ++i) same += env.cache->GetShaderForMaterial(layout, &glows) == warm;
    g_counting = false;
    CHECK(same == 1000 && g_allocations == 0);

    // a graph nobody has any more is forgotten
    const uint64_t id = graph->Id();
    glows.SetGraph(nullptr); sibling.SetGraph(nullptr);
    const_cast<std::shared_ptr<MaterialGraphAsset>&>(graph).reset();
    env.cache->TakeReplaced();
    env.Frames(240);
    CHECK(env.cache->TakeReplaced() && env.cache->GetGraphProblems(id).empty());
}

// In an editor: on a worker, one at a time, and what was drawn stays until Update puts the new one there
static void TestGraphsAside()
{
    Env env;
    Material plain("plain", ShadingModel::Lit), glows("glows", ShadingModel::Lit);
    const auto usual = env.cache->GetShaderForMaterial(Lit(), &plain);
    env.Aside();
    const auto wait = [&](uint64_t id) { for (int i = 0; i < 2000 && env.cache->IsMakingGraph(id); ++i) { std::this_thread::sleep_for(std::chrono::milliseconds(1)); env.cache->Update(); } return !env.cache->IsMakingGraph(id); };
    const auto graph = std::make_shared<MaterialGraphAsset>(GlowGraph());
    glows.SetGraph(graph);
    env.device->hold = true;
    const uint64_t unanswered = env.cache->Unanswered();
    const auto meanwhile = env.cache->GetShaderForMaterial(Lit(), &glows);
    CHECK(env.cache->Unanswered() > unanswered);
    CHECK(meanwhile && meanwhile == usual && env.cache->IsMakingGraph(graph->Id()));          // the material without its graph
    env.cache->Update();
    // versions that come meanwhile are not queued
    for (const char* maths : { "Add", "Subtract", "Divide", "Power" }) { graph->Set(GlowGraph(maths)); CHECK(env.cache->GetShaderForMaterial(Lit(), &glows) == usual); }
    env.device->hold = false;
    const uint64_t before = env.cache->GraphGeneration();
    CHECK(wait(graph->Id()) && env.cache->GraphGeneration() == before + 1);
    const auto first = env.cache->GetShaderForMaterial(Lit(), &glows);                        // ... and asks for the last version
    CHECK(first && first != usual && first->GetVertexShader() == usual->GetVertexShader() && env.cache->IsMakingGraph(graph->Id()));
    CHECK(wait(graph->Id()));
    const auto second = env.cache->GetShaderForMaterial(Lit(), &glows);
    CHECK(second != first && !env.cache->IsMakingGraph(graph->Id()));
    size_t made = 0;
    for (const auto& c : env.device->compiles) made += c.source.find("HAS_MATERIAL_GRAPH") != std::string::npos;
    CHECK(made == 2 && env.device->compiles.back().source.find("pow(") != std::string::npos);
    // a picture that is put in is another variant: what was drawn stays meanwhile, it does not go back to the plain one
    MaterialGraph g = MaterialGraph::Empty();
    g.Link(g.Add("Picture", 0, 0), 0, g.Output()->id, GraphNodes::Glow);
    graph->Set(g);
    env.cache->GetShaderForMaterial(Lit(), &glows);
    CHECK(wait(graph->Id()));
    const auto white = env.cache->GetShaderForMaterial(Lit(), &glows);
    glows.SetTexture(TextureSlot::GraphColor0, std::make_shared<FakeTexture>());
    CHECK(env.cache->GetShaderForMaterial(Lit(), &glows) == white && wait(graph->Id()) && env.cache->GetShaderForMaterial(Lit(), &glows) != white);
    // the cache goes while one is on its way
    graph->Set(GlowGraph("Add"));
    env.cache->GetShaderForMaterial(Lit(), &glows);
    env.cache.reset();
}

// ------------------------------------------------------------------------------------------------ nobody who draws waits
static void TestMadeAside()
{
    Env env;
    CHECK(env.nothingAtStart);                                                              // a start makes nothing that nobody asked for
    env.Aside();
    env.device->holdAll = true;
    Material lit("lit", ShadingModel::Lit);
    for (int i = 0; i < 10; ++i) CHECK(!env.cache->GetShaderForMaterial(Lit(), &lit));       // there is nothing like it: left out. And ordered once
    CHECK(env.cache->Making() == 1 && env.cache->Unanswered() == 10 && env.cache->GetStats().totalVariants == 0 && env.cache->GetStats().cacheMisses == 1);
    CHECK(!env.cache->GetShadowCasterShader(Lit()) && !env.cache->GetPostProcessShader("Lit.ps.hlsl") && env.cache->IsMaking("Lit.ps.hlsl") && !env.cache->IsMaking("Unlit.ps.hlsl"));
    CHECK(env.cache->Making() == 3 && env.cache->Unanswered() == 12);

    // ready in the middle of a frame: every request of that frame gets the same answer
    env.LetGo(5);
    CHECK(!env.cache->GetShaderForMaterial(Lit(), &lit) && !env.cache->GetShadowCasterShader(Lit()) && env.cache->Making() == 3);
    env.cache->Update();
    CHECK(env.cache->Making() == 0 && !env.cache->IsMaking("Lit.ps.hlsl"));
    const uint64_t before = env.cache->Unanswered();
    CHECK(env.cache->GetShaderForMaterial(Lit(), &lit) && env.cache->GetShadowCasterShader(Lit()) && env.cache->GetPostProcessShader("Lit.ps.hlsl"));
    CHECK(env.cache->Unanswered() == before && env.device->compiles.size() == 5 && env.cache->GetStats().totalVariants == 1);
}

// What is drawn with meanwhile: the most alike of what is ready, but only where that can be drawn at all
static void TestTheNearestStandsIn()
{
    Env env;
    const VertexLayout layout = Lit();
    const auto picture = std::make_shared<FakeTexture>();
    Material plain("plain", ShadingModel::Lit), coloured("coloured", ShadingModel::Lit), full("full", ShadingModel::Lit);
    coloured.SetTexture(TextureSlot::Diffuse, picture);
    full.SetTexture(TextureSlot::Diffuse, picture);
    full.SetTexture(TextureSlot::Normal, picture);
    full.SetTexture(TextureSlot::Specular, picture);
    const auto bare = env.cache->GetShaderForMaterial(layout, &plain), withColour = env.cache->GetShaderForMaterial(layout, &coloured);
    env.Aside();
    env.device->holdAll = true;
    CHECK(env.cache->GetShaderForMaterial(layout, &full) == withColour);                     // the one with the most of its textures
    Material bumpy("bumpy", ShadingModel::Lit);
    bumpy.SetTexture(TextureSlot::Normal, picture);
    CHECK(env.cache->GetShaderForMaterial(layout, &bumpy) == bare);                          // never one that reads a texture it does not have
    Material faded("faded", ShadingModel::Lit);
    faded.SetRenderState(RenderState::Blended());
    CHECK(env.cache->GetShaderForMaterial(layout, &faded) == bare);                          // what begins to be seen through
    CHECK(env.cache->GetShaderForMaterial(layout, &plain, ShaderFeature::AmbientTarget) == bare && env.cache->GetShaderForMaterial(layout, &plain, ShaderFeature::GivesWay) == bare);

    // not: holes, another way of moving its points, only a part of it, a picture of itself, other vertices, another shading model
    Material leaf("leaf", ShadingModel::Lit), unlit("unlit", ShadingModel::Unlit);
    leaf.SetAlphaTest(true);
    CHECK(!env.cache->GetShaderForMaterial(layout, &leaf) && !env.cache->GetShaderForMaterial(Skinned(), &plain) && !env.cache->GetShaderForMaterial(layout, &unlit));
    for (const uint32_t feature : { ShaderFeature::WaterWaves, ShaderFeature::SolidPart, ShaderFeature::Impostor, ShaderFeature::ImpostorBake })
        CHECK(!env.cache->GetShaderForMaterial(layout, &plain, feature));
    CHECK(env.cache->Unanswered() == 12);
    env.device->holdAll = false;
    CHECK(env.AllMade());
    const auto own = env.cache->GetShaderForMaterial(layout, &full);
    CHECK(own && own != withColour && env.cache->Unanswered() == 12);

    // the one that gives way does not stand in for the others
    Env other;
    const auto gives = other.cache->GetShaderForMaterial(layout, &plain, ShaderFeature::GivesWay);
    other.Aside();
    other.device->holdAll = true;
    CHECK(gives && !other.cache->GetShaderForMaterial(layout, &plain));
    other.device->holdAll = false;
    CHECK(other.AllMade());

    // the other way round it would read a picture that is not there
    {
        Env richer;
        CHECK(richer.cache->GetShaderForMaterial(layout, &full));
        richer.Aside();
        richer.device->holdAll = true;
        CHECK(!richer.cache->GetShaderForMaterial(layout, &plain) && !richer.cache->GetShaderForMaterial(layout, &coloured));
        richer.device->holdAll = false;
    }

    // of several the most alike, in whatever order they came
    {
        Env choice;
        const auto with = [&](std::initializer_list<TextureSlot> slots)
        {
            Material m("some", ShadingModel::Lit);
            for (const TextureSlot slot : slots) m.SetTexture(slot, picture);
            return choice.cache->GetShaderForMaterial(layout, &m);
        };
        using enum TextureSlot;
        with({});
        const auto d = with({ Diffuse }), n = with({ Normal }), s = with({ Specular }), dn = with({ Diffuse, Normal }), ns = with({ Normal, Specular });
        choice.Aside();
        choice.device->holdAll = true;
        CHECK(with({ Diffuse, Normal, Emissive }) == dn && with({ Normal, Specular, Emissive }) == ns);
        CHECK(with({ Diffuse, Emissive }) == d && with({ Normal, Emissive }) == n && with({ Specular, Emissive }) == s);
        choice.device->holdAll = false;
    }

    // looked for once, not for every draw, and nothing is allocated for it
    Env many;
    many.cache->GetShaderForMaterial(layout, &plain);
    many.Aside();
    many.device->holdAll = true;
    many.cache->GetShaderForMaterial(layout, &full);
    g_allocations = 0;
    g_counting = true;
    for (int i = 0; i < 1000; ++i) many.cache->GetShaderForMaterial(layout, &full);
    g_counting = false;
    CHECK(g_allocations == 0);
    many.device->holdAll = false;
}

static void TestFailuresAside()
{
    Env env;
    env.Aside();
    std::vector<std::thread::id> heardOn;
    env.cache->SetErrorHandler([&](const ShaderCompileError&) { heardOn.push_back(std::this_thread::get_id()); });
    env.device->failCompiles = true;
    env.device->failMatching = "Unlit.ps";
    Material unlit("unlit", ShadingModel::Unlit);
    CHECK(!env.cache->GetShaderForMaterial(Lit(), &unlit));
    env.LetGo(2);
    CHECK(env.cache->ErrorCount() == 0 && heardOn.empty());                                  // it is said between two frames, by who draws
    CHECK(env.AllMade() && env.cache->ErrorCount() == 1 && heardOn.size() == 1 && heardOn[0] == std::this_thread::get_id());
    CHECK(!env.cache->GetShaderForMaterial(Lit(), &unlit) && env.AllMade());                 // (the fallback of this model is as broken)
    env.Compiled();
    const uint64_t before = env.cache->Unanswered();
    for (int i = 0; i < 20; ++i) env.cache->GetShaderForMaterial(Lit(), &unlit);
    CHECK(env.cache->Making() == 0 && env.device->compiles.empty() && env.cache->Unanswered() == before);     // broken is an answer: nobody waits for it
    env.cache->SetErrorHandler(nullptr);
}

static void TestReloadAside()
{
    Env env;
    env.cache->EnableHotReload(true);
    Material lit("lit", ShadingModel::Lit);
    const auto old = env.cache->GetShaderForMaterial(Lit(), &lit);
    env.Compiled();
    env.Aside();
    env.device->holdAll = true;
    env.Touch("Lit.ps.hlsl", "// second\n");
    env.Frames(30);
    const uint64_t before = env.cache->Unanswered();
    CHECK(env.cache->Making() == 1 && env.cache->GetShaderForMaterial(Lit(), &lit) == old && env.cache->Unanswered() == before);     // drawn as before the change, and there is no hole
    env.Touch("Lit.ps.hlsl", "// third\n");                                                  // saved again, while that is being made
    env.Frames(30);
    CHECK(env.cache->Making() == 1);
    env.device->holdAll = false;
    CHECK(env.AllMade());
    CHECK(env.device->compiles.size() == 4 && env.device->compiles.back().source.find("// third") != std::string::npos);
    const auto now = env.cache->GetShaderForMaterial(Lit(), &lit);
    CHECK(now != old && env.cache->GetStats().hotReloads == 2 && env.cache->TakeReplaced());
    env.Compiled();
    env.device->failCompiles = true;
    env.Touch("Lit.ps.hlsl", "// broken\n");
    env.Frames(30);
    CHECK(env.AllMade() && env.cache->GetShaderForMaterial(Lit(), &lit) == now && env.cache->ErrorCount() == 2);
}

// Before a scene is shown: everything at once, and a bar that says how far it is
static void TestFinishAndWaiting()
{
    Env env;
    env.Aside();
    Material lit("lit", ShadingModel::Lit), unlit("unlit", ShadingModel::Unlit);
    std::vector<std::pair<size_t, size_t>> said;
    LoadProgress::SetListener([&](const std::string& what, size_t done, size_t total) { if (what == "preparing the shaders" && total > 0) said.push_back({ done, total }); });
    env.cache->Finish();
    CHECK(said.empty());                                                                      // nothing to wait for
    env.device->holdAll = true;
    env.cache->GetShaderForMaterial(Lit(), &lit);
    env.cache->GetShaderForMaterial(Skinned(), &lit);
    env.cache->GetShaderForMaterial(Lit(), &unlit);
    env.cache->GetShadowCasterShader(Lit());
    std::thread later([&] { std::this_thread::sleep_for(std::chrono::milliseconds(100)); env.device->holdAll = false; });
    env.cache->Finish();
    later.join();
    CHECK(env.cache->Making() == 0 && !said.empty() && said[0].first == 0 && said[0].second == 4);
    const uint64_t before = env.cache->Unanswered();
    CHECK(env.cache->GetShaderForMaterial(Lit(), &lit) && env.cache->GetShaderForMaterial(Skinned(), &lit) && env.cache->GetShaderForMaterial(Lit(), &unlit) && env.cache->Unanswered() == before);
    LoadProgress::SetListener({});

    // those that can wait are not waited for, unless somebody draws with one meanwhile
    env.device->holdAll = true;
    Material cutout("cutout", ShadingModel::Unlit), glowing("glowing", ShadingModel::Emissive);
    cutout.SetAlphaTest(true);
    env.cache->Ahead([&] { env.cache->GetShaderForMaterial(Lit(), &cutout); env.cache->GetShaderForMaterial(Lit(), &glowing); }, true);
    CHECK(env.cache->Making() == 2);
    env.cache->Finish();
    CHECK(env.cache->Making() == 2);
    env.cache->GetShaderForMaterial(Lit(), &glowing);
    std::thread more([&] { std::this_thread::sleep_for(std::chrono::milliseconds(50)); env.device->holdAll = false; });
    env.cache->Finish();
    more.join();
    CHECK(env.device->holdAll == false && env.cache->GetShaderForMaterial(Lit(), &glowing));
    {
        const ShaderCache::Waiting whole(*env.cache);                                          // asked for ahead: not even then
        env.device->holdAll = true;
        Material sky("sky", ShadingModel::Sky);
        env.cache->Ahead([&] { CHECK(!env.cache->GetShaderForMaterial(Lit(), &sky)); });
        env.device->holdAll = false;
    }
    CHECK(env.AllMade());

    // whoever must have it now: one that is on its way, and one that is not
    env.device->holdAll = true;
    CHECK(!env.cache->GetShaderForMaterial(Basic(), &lit));
    std::thread again([&] { std::this_thread::sleep_for(std::chrono::milliseconds(50)); env.device->holdAll = false; });
    {
        const ShaderCache::Waiting whole(*env.cache);
        const uint64_t asked = env.cache->Unanswered();
        CHECK(env.cache->GetShaderForMaterial(Basic(), &lit) && env.cache->GetShaderForMaterial(Basic(), &unlit) && env.cache->Unanswered() == asked && env.cache->Making() == 0);
    }
    again.join();
    Material blended("blended", ShadingModel::Unlit);
    blended.SetAlphaTest(true);
    CHECK(!env.cache->GetShaderForMaterial(Basic(), &blended) && env.cache->Making() == 1);    // and then nobody waits again
}

static void TestTheUrgentFirst()
{
    ShaderQueue queue;
    std::vector<std::shared_ptr<ShaderMaking>> jobs;
    for (const bool canWait : { true, true, false, true, false }) { jobs.push_back(std::make_shared<ShaderMaking>()); jobs.back()->canWait = canWait; queue.Add(jobs.back()); }
    CHECK(queue.Next() == jobs[2]);
    jobs[3]->canWait = false;                                                                 // somebody draws with it now
    CHECK(queue.Next() == jobs[3] && queue.Next() == jobs[4] && queue.Next() == jobs[0]);
    queue.Clear();
    CHECK(jobs[1]->done && !jobs[0]->done && !queue.Next());
}

static void TestTheCacheGoesMeanwhile()
{
    Env env;
    env.Aside();
    env.device->holdAll = true;
    Material lit("lit", ShadingModel::Lit);
    size_t asked = 0;
    const VertexLayout layouts[] = { Lit(), Skinned(), Basic() };
    for (const VertexLayout& layout : layouts)
        for (uint32_t features = 0; features < 32; ++features) { env.cache->GetShaderForMaterial(layout, &lit, features * ShaderFeature::AmbientTarget); ++asked; }
    const size_t making = env.cache->Making();
    env.cache->ClearCache();                                                                  // forgets them, and may ask anew
    CHECK(making == asked && env.cache->Making() == 0 && !env.cache->GetShaderForMaterial(Lit(), &lit) && env.cache->Making() == 1);
    std::thread later([&] { std::this_thread::sleep_for(std::chrono::milliseconds(50)); env.device->holdAll = false; });
    env.cache.reset();
    later.join();
    CHECK(env.device->compiles.size() < 2 * asked);                                           // those that had not begun are left
}

int main()
{
    struct Test { const char* name; void (*fn)(); };
    const Test tests[] = {
        { "vertex layout: hash and attribute mask",       TestLayoutHashAndMask },
        { "variant key: four integers",                   TestKey },
        { "features of a layout",                         TestFeaturesOfALayout },
        { "variants: compiled once each, with what they need", TestVariantsAreCompiledOnceEach },
        { "cut-out: its own variant, the hard threshold",  TestCutoutVariants },
        { "what a pass asks for: a second picture, the solid part", TestPassVariants },
        { "failures: nothing cached, no crash",           TestFailuresFallBack },
        { "reload: rebuilds what depends on the file",    TestReloadRebuildsWhatDependsOnTheFile },
        { "includes are found",                           TestIncludesAreFound },
        { "update: watches files and their includes",     TestUpdateWatchesFilesAndTheirIncludes },
        { "update: counts frames",                        TestUpdateCountsFrames },
        { "compile errors are kept until fixed",          TestCompileErrorsAreKeptUntilFixed },
        { "a failed reload keeps the old program",        TestAFailedReloadKeepsTheOldProgram },
        { "the shadow caster is watched too",             TestShadowCasterIsWatchedToo },
        { "cut-out caster: variant numbers",              TestShadowCasterVariantNumbers },
        { "cut-out caster: programs, defines, hot reload", TestCutoutShadowCasterPrograms },
        { "material graphs: variants, failures, shadows", TestMaterialGraphs },
        { "material graphs: made aside",                  TestGraphsAside },
        { "made aside: nobody waits, one answer a frame", TestMadeAside },
        { "made aside: the nearest one stands in",        TestTheNearestStandsIn },
        { "made aside: what does not compile",            TestFailuresAside },
        { "made aside: a changed file",                   TestReloadAside },
        { "made aside: waiting for all, waiting for one", TestFinishAndWaiting },
        { "made aside: what is urgent comes first",       TestTheUrgentFirst },
        { "made aside: the cache goes meanwhile",         TestTheCacheGoesMeanwhile },
        { "pruning",                                      TestPruning },
        { "a cache hit allocates nothing",                TestAHitAllocatesNothing },
    };
    for (const Test& t : tests)
    {
        const int before = g_failed;
        t.fn();
        std::printf("%s  %s\n", g_failed == before ? "PASS" : "FAIL", t.name);
    }
    std::printf(g_failed ? "\n%d check(s) FAILED\n" : "\nAll shader cache tests passed\n", g_failed);
    return g_failed ? 1 : 0;
}
