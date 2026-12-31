#include "dxpch.h"
#include "SceneChanger.h"
#include "core/LoadProgress.h"
#include "game/CameraDirector.h"
#include "game/GameSystems.h"
#include "physics/TriggerComponent.h"
#include "scene/Components.h"
#include "scene/GameRuntime.h"
#include "scene/SceneDoorComponent.h"
#include "scene/SceneSerializer.h"
#include "scene/TransformSystem.h"
#include "scene/WorldSystems.h"
#include "serialization/Json.h"
#include <algorithm>
#include <cmath>
#include <filesystem>

namespace DXEngine
{
    using namespace DirectX;

    namespace
    {
        constexpr int kSettleFrames = 3;             // pictures drawn under the cover at least
        constexpr float kSettleLongest = 6.0f;       // seconds: then it is shown as it is
        constexpr float kSlowFrame = 0.1f;           // seconds: a picture that took longer was still making things

        std::string NameOf(const std::string& scene)
        {
            return std::filesystem::path(std::u8string(scene.begin(), scene.end())).stem().string();
        }

        class SceneDoorSystem final : public IGameSystem
        {
        public:
            void OnStart(Scene& scene) override { Forget(scene); }
            void OnStop(Scene& scene) override { Forget(scene); }
            void OnUpdate(Scene& scene, float) override
            {
                entt::registry& registry = scene.Registry();
                for (auto [id, door] : registry.view<SceneDoorComponent>().each())
                {
                    if (door.scene.empty()) continue;
                    const Entity at = door.trigger ? scene.FindByUuid(door.trigger) : scene.Wrap(id);
                    if (!at.IsValid() || !registry.all_of<TriggerComponent>(at.Id())) continue;
                    // (a crate that falls through it goes nowhere)
                    const auto isCharacter = [&](entt::entity who) { return registry.valid(who) && registry.all_of<CharacterControllerComponent>(who); };
                    const TriggerRuntime& in = RuntimeOf<TriggerComponent>(registry, at.Id());
                    SceneDoorRuntime& now = RuntimeOf<SceneDoorComponent>(registry, id);
                    if (!now.ready) now.ready = std::none_of(in.inside.begin(), in.inside.end(), isCharacter);
                    else if (std::any_of(in.entered.begin(), in.entered.end(), isCharacter)) now.entered = true;
                }
            }

        private:
            static void Forget(Scene& scene) { ForgetRuntime<SceneDoorComponent>(scene.Registry()); }
        };
    }

    std::unique_ptr<IGameSystem> GameSystems::MakeSceneDoorSystem() { return std::make_unique<SceneDoorSystem>(); }

    void SceneChanger::GoTo(const Request& request)
    {
        if (m_Step != Step::None && m_Step != Step::FadeIn) return;
        if (request.scene.empty()) return;
        m_Request = request;
        m_Request.fade = std::clamp(std::isfinite(request.fade) ? request.fade : 0.0f, 0.0f, 60.0f);
        m_Error.clear();
        m_Step = Step::FadeOut;                          // (from as far as it had faded in)
    }

    void SceneChanger::Begin(const Request& request)
    {
        Reset();
        GoTo(request);
        m_Cover = 1.0f;
    }

    void SceneChanger::Reset()
    {
        m_Request = {};
        m_Current.clear();
        m_Error.clear();
        m_Step = Step::None;
        m_Cover = m_Settling = 0.0f;
        m_Frames = 0;
    }

    void SceneChanger::Update(Scene& scene, GameRuntime& game, float dt, const Host& host)
    {
        dt = std::isfinite(dt) ? std::max(dt, 0.0f) : 0.0f;
        // (while it cannot go anywhere yet it is remembered: a doorway one lands in as the scene begins)
        for (auto [id, door] : scene.Registry().view<SceneDoorComponent>().each())
            if (bool& entered = RuntimeOf<SceneDoorComponent>(scene.Registry(), id).entered; entered && (m_Step == Step::None || m_Step == Step::FadeIn))
            {
                entered = false;
                GoTo({ door.scene, door.arriveAt, door.fade, door.colour });
            }

        // a long frame does not eat the fade
        const float step = m_Request.fade > 0.0f ? std::min(dt, kSlowFrame) / m_Request.fade : 1.0f;
        switch (m_Step)
        {
        case Step::None:
            return;
        case Step::FadeOut:
            m_Cover = std::min(m_Cover + step, 1.0f);
            if (m_Cover >= 1.0f) m_Step = Step::Covered;             // the picture of this frame is what stands there while it loads
            return;
        case Step::Covered:
            if (Load(scene, game, host)) { m_Step = Step::Settle; m_Settling = 0.0f; m_Frames = 0; }
            else m_Step = Step::FadeIn;
            return;
        case Step::Settle:
            // the first frame's time is the loading itself
            if (m_Frames++ > 0) m_Settling += dt;
            if (m_Frames <= kSettleFrames) return;
            if (m_Settling < kSettleLongest && (dt > kSlowFrame || (host.settled && !host.settled()))) return;
            m_Step = Step::FadeIn;
            return;
        case Step::FadeIn:
            m_Cover = std::max(m_Cover - step, 0.0f);
            if (m_Cover <= 0.0f) m_Step = Step::None;
            return;
        }
    }

    bool SceneChanger::Load(Scene& scene, GameRuntime& game, const Host& host)
    {
        const auto say = [&](const std::string& line, bool warning) { if (host.log) host.log(line, warning); };
        const auto fail = [&](const std::string& why) { m_Error = why; say(why, true); return false; };
        const std::string label = "loading " + NameOf(m_Request.scene);
        const LoadProgress::Scope loading(label);

        const std::unique_ptr<IAssetBridge> bridge = host.bridge ? host.bridge() : nullptr;
        std::string text;
        SceneSerializer::LoadOptions options;
        options.label = label;
        if (!bridge || (!(host.text && host.text(m_Request.scene, text, options.snapshot)) && !bridge->ReadProjectFile(m_Request.scene, text)))
            return fail("the scene '" + m_Request.scene + "' cannot be read");
        // looked at before the game stops for it (loading replaces everything or nothing, but the game would have to start again)
        if (const Json::ParseResult parsed = Json::Parse(text); !parsed.ok || parsed.value["format"].AsString() != "dxengine.scene")
            return fail("'" + m_Request.scene + "' is not a scene" + (parsed.ok ? std::string() : ": " + parsed.error));

        const bool running = game.IsRunning();
        game.Stop(scene);
        bridge->Reuse(scene);                            // what both scenes show is not read twice
        KeepBuiltWorld(scene);
        const SceneSerializer::LoadResult loaded = SceneSerializer::Load(text, scene, *bridge, options);
        if (!loaded.ok) fail("the scene '" + m_Request.scene + "' cannot be loaded: " + loaded.error);
        else
        {
            for (const std::string& w : loaded.warnings) say(w, true);
            for (const std::string& w : loaded.missing) say(w, true);
            const Entity player = Player(scene);
            if (!m_Request.arriveAt.empty())
            {
                const Entity place = scene.FindByName(m_Request.arriveAt);
                if (!place.IsValid()) say("there is no '" + m_Request.arriveAt + "' in '" + m_Request.scene + "' to arrive at: its character stays where it stands", true);
                else if (!player.IsValid()) say("there is no character in '" + m_Request.scene + "' to arrive at '" + m_Request.arriveAt + "'", true);
                else Arrive(scene, player, place);
            }
            TransformSystem::Update(scene);
            m_Current = m_Request.scene;
            say("now in '" + m_Request.scene + "'", false);
        }
        if (loaded.ok && host.build) host.build(scene);  // (what is solid takes its shape from it)
        if (running && !game.Start(scene)) say("the game could not start in '" + m_Request.scene + "': " + game.LastError(), true);
        if (!loaded.ok) return false;
        if (host.changed) host.changed();
        LoadProgress::HoldUntilDrawn(label);             // the first picture makes its shaders, plants and ground
        return true;
    }

    Entity SceneChanger::Player(Scene& scene)
    {
        for (Entity e = CameraDirector::Pick(scene); e.IsValid(); e = scene.GetParent(e))
            if (e.Has<CharacterControllerComponent>()) return e;
        Entity any;
        for (auto [id, c, t] : scene.Registry().view<CharacterControllerComponent, TransformComponent>().each())
        {
            if (c.driver == CharacterDriver::Player) return scene.Wrap(id);
            if (!any.IsValid()) any = scene.Wrap(id);
        }
        return any;
    }

    bool SceneChanger::Arrive(Scene& scene, Entity who, Entity place)
    {
        TransformComponent* t = who.TryGet<TransformComponent>();
        if (!t || !place.Has<TransformComponent>()) return false;
        const XMMATRIX to = TransformSystem::WorldNow(scene, place);
        const Entity parent = scene.GetParent(who);
        const XMMATRIX above = parent.IsValid() ? TransformSystem::WorldNow(scene, parent) : XMMatrixIdentity();
        XMVECTOR det;
        const XMMATRIX inside = XMMatrixInverse(&det, above);
        if (std::fabs(XMVectorGetX(det)) < 1e-12f) return false;           // a parent of no size
        XMStoreFloat3(&t->position, XMVector3TransformCoord(to.r[3], inside));

        XMFLOAT3 ahead;
        XMStoreFloat3(&ahead, XMVector3TransformNormal(XMVector3TransformNormal(XMVectorSet(0, 0, 1, 0), to), inside));
        if (ahead.x * ahead.x + ahead.z * ahead.z > 1e-10f)                // (straight up or down: it keeps its own)
            XMStoreFloat4(&t->rotation, XMQuaternionRotationRollPitchYaw(0.0f, std::atan2(ahead.x, ahead.z), 0.0f));
        t->MarkDirty();
        return true;
    }
}
