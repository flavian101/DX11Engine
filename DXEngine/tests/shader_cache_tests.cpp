// ShaderCache and the shader variant key, without a GPU: a fake device stands in for the compiler (it records what it was asked to
// compile). What is checked: the vertex layout's hash and attribute mask, the key (four integers), which variants exist, what they
// are compiled WITH, hot reload, and that a lookup that hits the cache allocates nothing (it runs for every draw).
#include "renderer/ShaderCache.h"
#include "utils/Mesh/Utils/VertexAttribute.h"
#include "utils/material/Material.h"
#include "utils/material/MaterialTypes.h"
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <new>
#include <set>

using namespace DXEngine;
namespace fs = std::filesystem;

static int g_failed = 0;
#define CHECK(c) do { if (!(c)) { std::printf("  FAILED line %d: %s\n", __LINE__, #c); ++g_failed; } } while (0)

// ------------------------------------------------------------------------------------------------ counting heap allocations
static std::atomic<size_t> g_allocations{ 0 };
static bool g_counting = false;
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
    RHI::DeviceCapability capability{};

    bool Initialize(void*, uint32_t, uint32_t) override { return true; }
    void Shutdown() override {}
    std::shared_ptr<RHI::IBuffer> CreateBuffer(const RHI::BufferDesc&) override { return nullptr; }
    std::shared_ptr<RHI::ITexture> CreateTexture(const RHI::TextureDesc&) override { return nullptr; }
    std::shared_ptr<RHI::IShader> CreateShader(const RHI::ShaderDesc& desc) override
    {
        compiles.push_back({ desc.debugName, desc.stage, desc.sourceCode });
        if (failCompiles) return nullptr;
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
        for (const ShadingModelInfo& info : ShadingModels::All())
            for (const char* file : { info.vertexShader, info.pixelShader })
                std::ofstream(dir + file) << "// " << file << "\n";
        device = std::make_shared<FakeDevice>();
        cache = std::make_unique<ShaderCache>(device);
        ShaderCacheConfig config;
        config.shaderDirectory = dir;
        config.precompileCommonVariants = false;
        initialized = cache->Initialize(config);
        device->compiles.clear();                  // what the base shaders cost is not what the tests are about
        cache->ResetStats();
    }
    ~Env() { cache.reset(); std::error_code ec; fs::remove_all(dir, ec); }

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
    bool initialized = false;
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

static void TestFailuresFallBack()
{
    Env env;
    Material lit("lit", ShadingModel::Lit);
    env.device->failCompiles = true;
    auto broken = env.cache->GetShaderForMaterial(Lit(), &lit);
    CHECK(!broken);                                                                          // nothing compiles: nothing to give (and no crash)
    CHECK(env.cache->GetStats().compilationFailures == 1 && env.cache->GetStats().totalVariants == 0);

    env.device->failCompiles = false;
    auto good = env.cache->GetShaderForMaterial(Lit(), &lit);                                // the failure was not remembered: the next try compiles
    CHECK(good && good->IsValid() && env.cache->GetStats().totalVariants == 1);

    ShaderCache uninitialized(env.device);
    CHECK(!uninitialized.GetShaderForMaterial(Lit(), &lit));                                 // not initialized: refused
}

static void TestHotReloadAndPruning()
{
    Env env;
    Material lit("lit", ShadingModel::Lit), unlit("unlit", ShadingModel::Unlit);
    auto a = env.cache->GetShaderForMaterial(Lit(), &lit);
    auto b = env.cache->GetShaderForMaterial(Lit(), &unlit);
    env.Compiled();

    // a changed pixel shader drops the variants made from it, and only those
    env.cache->ReloadShader(env.dir + "Lit.ps.hlsl");
    CHECK(env.cache->GetShaderForMaterial(Lit(), &unlit) == b && env.device->compiles.empty());
    auto a2 = env.cache->GetShaderForMaterial(Lit(), &lit);
    CHECK(a2 && a2 != a && env.Compiled() == (std::vector<std::string>{ "Standard.vs.hlsl(vs)", "Lit.ps.hlsl(ps)" }));
    CHECK(env.cache->GetStats().hotReloads == 1);

    // the vertex shader is shared by both: reloading it drops both
    env.cache->ReloadShader(env.dir + "Standard.vs.hlsl");
    auto a3 = env.cache->GetShaderForMaterial(Lit(), &lit);
    auto b3 = env.cache->GetShaderForMaterial(Lit(), &unlit);
    CHECK(a3 != a2 && b3 != b && env.Compiled().size() == 4);

    env.cache->ReloadAllShaders();
    CHECK(env.cache->GetShaderForMaterial(Lit(), &lit) != a3);

    // pruning keeps the most recently used variants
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

int main()
{
    struct Test { const char* name; void (*fn)(); };
    const Test tests[] = {
        { "vertex layout: hash and attribute mask",       TestLayoutHashAndMask },
        { "variant key: four integers",                   TestKey },
        { "features of a layout",                         TestFeaturesOfALayout },
        { "variants: compiled once each, with what they need", TestVariantsAreCompiledOnceEach },
        { "failures: nothing cached, no crash",           TestFailuresFallBack },
        { "hot reload and pruning",                       TestHotReloadAndPruning },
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
