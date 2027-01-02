// The render graph without a graphics card: which passes run and which are left out, what a wrong order says, that a pass gets only the pictures
// it named, when a picture is let go of, and the textures that go from one to the next (TexturePool).
#include "core/Log.h"
#include "renderer/Core/FrameContext.h"
#include "renderer/Core/RenderGraph.h"
#include "renderer/Core/RenderPass.h"
#include "renderer/Core/TexturePool.h"
#include "RHI/GraphicsDevice.h"
#include <cstdio>
#include <functional>
#include <stdexcept>

using namespace DXEngine;

static int g_failed = 0;
#define CHECK(cond) do { if (!(cond)) { std::printf("  FAILED line %d: %s\n", __LINE__, #cond); ++g_failed; } } while (0)

namespace
{
    class FakeTexture final : public RHI::ITexture
    {
    public:
        explicit FakeTexture(const RHI::TextureDesc& desc) : m_Desc(desc) {}
        const std::string& GetDebugName() const override { return m_Desc.debugName; }
        void SetDebugName(const std::string& name) override { m_Desc.debugName = name; }
        bool IsValid() const override { return true; }
        size_t GetMemoryUsage() const override { return 0; }
        RHI::TextureFormat GetFormat() const override { return m_Desc.format; }
        uint32_t GetWidth() const override { return m_Desc.width; }
        uint32_t GetHeight() const override { return m_Desc.height; }
        uint32_t GetMipLevels() const override { return m_Desc.mipLevels; }
        bool Update(const void*, uint32_t, uint32_t) override { return true; }
        bool GenerateMips() override { return true; }
        void* GetNativeHandle() const override { return nullptr; }
    private:
        RHI::TextureDesc m_Desc;
    };

    class FakeDevice final : public RHI::IGraphicsDevice
    {
    public:
        int  made = 0;
        bool full = false;                       // no memory left
        std::shared_ptr<RHI::ITexture> CreateTexture(const RHI::TextureDesc& desc) override
        {
            if (full) throw std::runtime_error("out of memory");
            ++made;
            return std::make_shared<FakeTexture>(desc);
        }

        bool Initialize(void*, uint32_t, uint32_t) override { return true; }
        void Shutdown() override {}
        std::shared_ptr<RHI::IBuffer> CreateBuffer(const RHI::BufferDesc&) override { return nullptr; }
        std::shared_ptr<RHI::IShader> CreateShader(const RHI::ShaderDesc&) override { return nullptr; }
        std::shared_ptr<RHI::IPipeline> CreatePipeline(const RHI::PipelineDesc&) override { return nullptr; }
        std::shared_ptr<RHI::ISampler> CreateSampler(const RHI::SamplerDesc&) override { return nullptr; }
        std::shared_ptr<RHI::IQuery> CreateQuery(const RHI::QueryDesc&) override { return nullptr; }
        std::shared_ptr<RHI::ITextureReadback> CreateTextureReadback() override { return nullptr; }
        std::shared_ptr<RHI::ICommandBuffer> CreateCommandBuffer() override { return nullptr; }
        void Submit(RHI::ICommandBuffer*) override {}
        void Present() override {}
        RHI::GraphicsAPI GetAPI() const override { return RHI::GraphicsAPI::DirectX11; }
        const RHI::DeviceCapability& GetCapabilities() const override { return m_Caps; }
        void* GetnativeDevice() const override { return nullptr; }
        void Resize(uint32_t, uint32_t) override {}
        RHI::ITexture* GetBackBuffer() override { return nullptr; }
        RHI::ITexture* GetDepthBuffer() override { return nullptr; }
        uint32_t GetBackBufferWidth() const override { return 0; }
        uint32_t GetBackBufferHeight() const override { return 0; }
        MemoryStats GetMemoryStats() const override { return {}; }
        void SetVSync(bool) override {}
        bool IsVSync() const override { return false; }
        bool ReadTexture(RHI::ITexture*, uint32_t, uint32_t, std::vector<uint8_t>&) override { return false; }
    private:
        RHI::DeviceCapability m_Caps{};
    };

    // A pass that is what the test says it is
    struct Pass final : RenderPass
    {
        std::function<void(PassUse&)> declare;
        std::function<void(FrameContext&)> execute;
        int ran = 0;
        Pass(std::function<void(PassUse&)> d, std::function<void(FrameContext&)> e = {}) : declare(std::move(d)), execute(std::move(e)) {}
        void Declare(const FrameContext&, PassUse& use) const override { declare(use); }
        void Execute(FrameContext& ctx) override { ++ran; if (execute) execute(ctx); }
    };

    RHI::TextureDesc Size(uint32_t width, uint32_t height, RHI::TextureFormat format = RHI::TextureFormat::RGBA8_UNORM)
    {
        RHI::TextureDesc desc;
        desc.width = width;
        desc.height = height;
        desc.format = format;
        desc.isRenderTarget = true;
        desc.debugName = "test";
        return desc;
    }

    // What was said as an error while 'what' ran, all in one
    std::string Errors(const std::function<void()>& what)
    {
        const uint64_t before = Log::LastSequence();
        what();
        std::string all;
        for (const LogMessage& m : Log::Since(before)) if (m.level == LogLevel::Error) all += m.text + "\n";
        return all;
    }

    using D = RenderGraph::Decision;
}

static void TheyRunInTheOrderTheyWereAdded()
{
    std::string order;
    const auto says = [&](char c) { return [&order, c](FrameContext&) { order += c; }; };
    RenderGraph graph;
    graph.AddPass<Pass>("a", [](PassUse& u) { u.Makes(FramePicture::SceneColor); }, says('a'));
    graph.AddPass<Pass>("b", [](PassUse& u) { u.Changes(FramePicture::SceneColor); }, says('b'));
    graph.AddPass<Pass>("c", [](PassUse& u) { u.Changes(FramePicture::SceneColor); }, says('c'));
    graph.AddPass<Pass>("d", [](PassUse& u) { u.Reads(FramePicture::SceneColor); u.Makes(FramePicture::Output); }, says('d'));
    CHECK(!graph.AddPass<Pass>("b", [](PassUse&) {}));                       // that name is taken
    FrameContext ctx;
    graph.Execute(ctx, FramePicture::Output);
    CHECK(order.empty());                                                   // not before Initialize
    CHECK(graph.Initialize(ctx));
    graph.Execute(ctx, FramePicture::Output);
    CHECK(order == "abcd");
}

static void WhatNobodyLooksAtIsLeftOut()
{
    bool glow = true, clouds = true, idle = false;
    RenderGraph graph;
    graph.AddPass<Pass>("clear",  [&](PassUse& u) { u.Makes(FramePicture::SceneColor); u.Makes(FramePicture::SceneDepth); });
    graph.AddPass<Pass>("clouds", [&](PassUse& u) { u.Makes(FramePicture::Clouds); });
    graph.AddPass<Pass>("sky",    [&](PassUse& u) { if (!clouds) return; u.MayRead(FramePicture::Clouds); u.Changes(FramePicture::SceneColor); });
    graph.AddPass<Pass>("idle",   [&](PassUse& u) { if (idle) u.Changes(FramePicture::SceneColor); else u.Reads(FramePicture::SceneColor); });
    graph.AddPass<Pass>("bloom",  [&](PassUse& u) { if (!glow) return; u.Reads(FramePicture::SceneColor); u.Makes(FramePicture::Bloom); });
    graph.AddPass<Pass>("tone",   [&](PassUse& u) { u.Reads(FramePicture::SceneColor); u.MayRead(FramePicture::Bloom); u.Makes(FramePicture::Output); });
    graph.AddPass<Pass>("depth",  [&](PassUse& u) { u.Changes(FramePicture::SceneDepth); });
    FrameContext ctx;
    CHECK(graph.Initialize(ctx));
    const auto plan = [&](FramePicture wanted) { std::vector<D> d; for (const auto& s : graph.Plan(ctx, wanted)) d.push_back(s.decision); return d; };
    const D yes = D::Runs, idles = D::NothingToDo, unseen = D::NobodyLooks;

    CHECK(Errors([&]
    {
        CHECK((plan(FramePicture::Output) == std::vector<D>{ yes, yes, yes, idles, yes, yes, unseen }));
        clouds = false;                                                     // no sky in view: nobody asks for its clouds
        CHECK((plan(FramePicture::Output) == std::vector<D>{ yes, unseen, idles, idles, yes, yes, unseen }));
        glow = false; idle = true;
        CHECK((plan(FramePicture::Output) == std::vector<D>{ yes, unseen, idles, yes, idles, yes, unseen }));
        glow = clouds = true; idle = false;                                 // only the scene is wanted: the glow and the finished picture are not
        CHECK((plan(FramePicture::SceneColor) == std::vector<D>{ yes, yes, yes, idles, unseen, unseen, unseen }));
        CHECK((plan(FramePicture::SceneDepth) == std::vector<D>{ yes, unseen, unseen, idles, unseen, unseen, yes }));
    }).empty());
    const std::string words = graph.GetDebugInfo();
    CHECK(words.find("tone: left out, nobody looks at its output") != std::string::npos && words.find("idle: nothing to do") != std::string::npos);
    CHECK(words.find("depth: changes scene depth") != std::string::npos);
}

// What a picture held is not needed when another is made in its place: who made the first one is left out.
static void ANewPictureEndsTheOldOne()
{
    RenderGraph graph;
    graph.AddPass<Pass>("first",  [](PassUse& u) { u.Makes(FramePicture::SceneColor); });
    graph.AddPass<Pass>("more",   [](PassUse& u) { u.Changes(FramePicture::SceneColor); });
    graph.AddPass<Pass>("second", [](PassUse& u) { u.Makes(FramePicture::SceneColor); });
    graph.AddPass<Pass>("end",    [](PassUse& u) { u.Reads(FramePicture::SceneColor); u.Makes(FramePicture::Output); });
    FrameContext ctx;
    const auto& plan = graph.Plan(ctx, FramePicture::Output);
    CHECK(plan[0].decision == D::NobodyLooks && plan[1].decision == D::NobodyLooks && plan[2].decision == D::Runs && plan[3].decision == D::Runs);
}

static void AWrongOrderIsSaid()
{
    {   // it needs what comes after it
        RenderGraph graph;
        graph.AddPass<Pass>("too early", [](PassUse& u) { u.Reads(FramePicture::Motion); u.Changes(FramePicture::SceneColor); });
        graph.AddPass<Pass>("the scene", [](PassUse& u) { u.Makes(FramePicture::SceneColor); u.Makes(FramePicture::Motion); });
        FrameContext ctx;
        const std::string said = Errors([&] { graph.Plan(ctx, FramePicture::SceneColor); });
        CHECK(said.find("'too early' needs what no pass before it makes: scene color, motion") != std::string::npos);
        CHECK(graph.LastPlan()[0].decision == D::Missing && graph.LastPlan()[1].decision == D::Runs);
        CHECK(Errors([&] { graph.Plan(ctx, FramePicture::SceneColor); }).empty());          // once, not sixty times a second
    }
    {   // it could have had what comes after it: nothing fails, and the picture is wrong
        RenderGraph graph;
        graph.AddPass<Pass>("scene", [](PassUse& u) { u.Makes(FramePicture::SceneColor); });
        graph.AddPass<Pass>("tones", [](PassUse& u) { u.Reads(FramePicture::SceneColor); u.MayRead(FramePicture::Bloom); u.Makes(FramePicture::Output); });
        graph.AddPass<Pass>("glow",  [](PassUse& u) { u.Reads(FramePicture::SceneColor); u.Makes(FramePicture::Bloom); });
        FrameContext ctx;
        const std::string said = Errors([&] { graph.Plan(ctx, FramePicture::Output); });
        CHECK(said.find("'tones' asks for what 'glow' makes only after it: bloom") != std::string::npos);
        CHECK(graph.LastPlan()[1].decision == D::Runs);
    }
    {   // who is left out for that makes nothing for the others, either
        RenderGraph graph;
        graph.AddPass<Pass>("needs exposure", [](PassUse& u) { u.Reads(FramePicture::Exposure); u.Makes(FramePicture::Bloom); });
        graph.AddPass<Pass>("needs bloom",    [](PassUse& u) { u.Reads(FramePicture::Bloom); u.Makes(FramePicture::Output); });
        FrameContext ctx;
        Errors([&] { graph.Plan(ctx, FramePicture::Output); });
        CHECK(graph.LastPlan()[0].decision == D::Missing && graph.LastPlan()[1].decision == D::Missing);
    }
}

static void APassGetsOnlyWhatItNamed()
{
    FakeTexture scene(Size(8, 8)), depth(Size(8, 8)), output(Size(8, 8)), other(Size(8, 8));
    RHI::ITexture *sawScene = nullptr, *sawDepth = &depth, *sawBloom = &depth, *sawMotion = &depth;
    RenderGraph graph;
    graph.AddPass<Pass>("scene", [](PassUse& u) { u.Makes(FramePicture::SceneColor); u.Makes(FramePicture::SceneDepth); });
    graph.AddPass<Pass>("nosy",  [](PassUse& u) { u.Reads(FramePicture::SceneColor); u.MayRead(FramePicture::Motion); u.Makes(FramePicture::Output); }, [&](FrameContext& ctx)
    {
        sawMotion = ctx.pictures[FramePicture::Motion];                          // there is none, and it asked: nothing to complain about
        sawScene = ctx.pictures[FramePicture::SceneColor];
        sawDepth = ctx.pictures[FramePicture::SceneDepth];                       // it did not say that, so it is gone already
        sawBloom = ctx.pictures[FramePicture::Bloom];                            // there is none, and it did not ask
        ctx.pictures.Put(FramePicture::SceneColor, &other);                      // it reads that one, it does not make it
    });
    graph.AddPass<Pass>("after", [](PassUse& u) { u.Reads(FramePicture::SceneColor); u.Changes(FramePicture::Output); }, [&](FrameContext& ctx)
    {
        CHECK(ctx.pictures[FramePicture::SceneColor] == &scene);
        ctx.pictures.Put(FramePicture::Output, &other);                          // another in its place
    });
    FrameContext ctx;
    CHECK(graph.Initialize(ctx));
    ctx.pictures.Put(FramePicture::SceneColor, &scene);
    ctx.pictures.Put(FramePicture::SceneDepth, &depth);
    ctx.pictures.Put(FramePicture::Output, &output);
    const std::string said = Errors([&] { graph.Execute(ctx, FramePicture::Output); });
    CHECK(sawScene == &scene && !sawDepth && !sawBloom && !sawMotion);
    CHECK(said.find("'nosy' looks at 'scene depth' without having said so") != std::string::npos);
    CHECK(said.find("'nosy' makes 'scene color' without having said so") != std::string::npos && said.find("looks at 'bloom'") != std::string::npos && said.find("motion") == std::string::npos);
    CHECK(ctx.pictures[FramePicture::Output] == &other && !ctx.pictures[FramePicture::SceneColor] && !ctx.pictures[FramePicture::SceneDepth]);     // only what was wanted is left
}

static void ATextureIsFreeAfterItsLastPass()
{
    const auto device = std::make_shared<FakeDevice>();
    TexturePool pool(device);
    RHI::ITexture *clouds = nullptr, *bloom = nullptr, *mask = nullptr;
    const auto put = [&](FramePicture picture, RHI::ITexture*& which)
    {
        return [&, picture](FrameContext& ctx) { auto t = pool.Take(Size(64, 32)); which = t.get(); ctx.pictures.Put(picture, t); };
    };
    RenderGraph graph;
    graph.AddPass<Pass>("clouds", [](PassUse& u) { u.Makes(FramePicture::Clouds); }, put(FramePicture::Clouds, clouds));
    graph.AddPass<Pass>("scene",  [](PassUse& u) { u.Reads(FramePicture::Clouds); u.Makes(FramePicture::SceneColor); });
    graph.AddPass<Pass>("bloom",  [](PassUse& u) { u.Reads(FramePicture::SceneColor); u.Makes(FramePicture::Bloom); }, put(FramePicture::Bloom, bloom));
    graph.AddPass<Pass>("tone",   [](PassUse& u) { u.Reads(FramePicture::Bloom); u.Makes(FramePicture::Output); }, [&](FrameContext& ctx)
    {
        CHECK(ctx.pictures[FramePicture::Bloom] == bloom);
        mask = pool.Take(Size(64, 32)).get();                               // the bloom's is in use: this is another one
    });
    graph.AddPass<Pass>("later",  [](PassUse& u) { u.Changes(FramePicture::Output); }, [&](FrameContext&) { CHECK(pool.Take(Size(64, 32)).get() == bloom); });
    FrameContext ctx;
    CHECK(graph.Initialize(ctx));
    for (int view = 0; view < 3; ++view)                                    // one view after the other: the same two for all
    {
        graph.Execute(ctx, FramePicture::Output);
        CHECK(clouds && clouds == bloom && mask && mask != bloom && device->made == 2 && pool.Count() == 2 && pool.Made() == 2);
    }
    CHECK(!ctx.pictures[FramePicture::Bloom]);
}

static void ThePoolKeepsWhatIsUsedAndNoMore()
{
    const auto device = std::make_shared<FakeDevice>();
    TexturePool pool(device);
    const auto frames = [&](int n) { for (int i = 0; i < n; ++i) pool.EndFrame(); };
    {
        const auto a = pool.Take(Size(64, 32)), b = pool.Take(Size(64, 32));
        CHECK(a && b && a != b);                                            // both in use at once
        const auto other = pool.Take(Size(64, 32, RHI::TextureFormat::RGBA16_FLOAT)), turned = pool.Take(Size(32, 64));
        RHI::TextureDesc depth = Size(64, 32);
        depth.isRenderTarget = false; depth.isDepthStencil = true;
        RHI::TextureDesc levels = Size(64, 32);
        levels.mipLevels = 7;
        CHECK(pool.Take(depth) && pool.Take(levels) && pool.Count() == 6 && device->made == 6);     // only the very same kind is the same
        frames(50);
        CHECK(pool.Count() == 4 && a->GetWidth() == 64 && turned->GetHeight() == 64);               // never what somebody has
    }
    CHECK(pool.Take(Size(64, 32)) && device->made == 6);                    // free again
    for (int i = 0; i < 100; ++i) { pool.Take(Size(64, 32)); pool.EndFrame(); }
    CHECK(device->made == 6 && pool.Count() == 1);                          // the one that is used stays, the others are gone

    for (uint32_t i = 0; i < 200; ++i)                                      // somebody drags the edge of a panel
    {
        pool.Take(Size(300 + i, 200));
        pool.EndFrame();
        CHECK(pool.Count() <= TexturePool::kFramesKept + 2);
    }
    frames(TexturePool::kFramesKept + 1);
    CHECK(pool.Count() == 0);

    device->full = true;                                                    // no memory: null, said once, and it works again later
    const uint64_t before = Log::LastSequence();
    CHECK(!pool.Take(Size(9, 9)) && !pool.Take(Size(9, 9)) && pool.Count() == 0);
    const auto said = Log::Since(before);
    CHECK(said.size() == 1 && said[0].level == LogLevel::Warning && said[0].text.find("'test' could not be created: out of memory") != std::string::npos);
    device->full = false;
    const auto held = pool.Take(Size(9, 9));
    CHECK(held != nullptr);
    pool.Clear();
    CHECK(pool.Count() == 0 && held->GetWidth() == 9);
}

int main()
{
    struct { const char* name; void (*fn)(); } tests[] = {
        { "they run in the order they were added",     TheyRunInTheOrderTheyWereAdded },
        { "what nobody looks at is left out",          WhatNobodyLooksAtIsLeftOut },
        { "a new picture ends the old one",            ANewPictureEndsTheOldOne },
        { "a wrong order is said",                     AWrongOrderIsSaid },
        { "a pass gets only what it named",            APassGetsOnlyWhatItNamed },
        { "a texture is free after its last pass",     ATextureIsFreeAfterItsLastPass },
        { "the pool keeps what is used and no more",   ThePoolKeepsWhatIsUsedAndNoMore },
    };
    for (const auto& t : tests) { std::printf("%s\n", t.name); t.fn(); }
    std::printf(g_failed ? "%d check(s) FAILED\n" : "render_graph_tests: all checks passed\n", g_failed);
    return g_failed ? 1 : 0;
}
