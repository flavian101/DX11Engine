#include "dxpch.h"
#include "core/Log.h"
#include "game/EventActions.h"
#include "game/GameSystems.h"
#include "physics/ContactEvents.h"
#include "physics/ScenePhysics.h"
#include "scene/Scene.h"
#include <algorithm>
#include <set>
#include <unordered_map>

namespace DXEngine
{
    namespace
    {
        // Does what Contact events say of the blows of this frame (physics/ContactEvents.h).
        class ContactEventsSystem final : public IGameSystem
        {
        public:
            explicit ContactEventsSystem(std::shared_ptr<const ScenePhysics> physics) : m_Physics(std::move(physics)) {}

            void OnStart(Scene& scene) override
            {
                ForgetRuntime<ContactEventsComponent>(scene.Registry());
                m_Unknown.clear();
            }

            void OnUpdate(Scene& scene, float seconds) override
            {
                const auto view = scene.Registry().view<ContactEventsComponent>();
                if (view.empty() || !m_Physics || !m_Physics->Running()) return;
                m_Blows.clear();
                for (const Contact& c : m_Physics->Contacts())
                {
                    if (c.what == Contact::Ended) continue;
                    m_Blows[c.a.Id()].push_back(&c);
                    m_Blows[c.b.Id()].push_back(&c);
                }
                for (auto [id, component] : view.each())
                {
                    ContactEventsRuntime& now = RuntimeOf<ContactEventsComponent>(scene.Registry(), id);
                    now.wait.resize(component.events.size(), 0.0f);
                    for (float& wait : now.wait) wait -= seconds;
                    if (m_Blows.empty()) continue;
                    const Entity whose = scene.Wrap(id), solid = m_Physics->SolidOf(whose);
                    const auto blows = solid.IsValid() ? m_Blows.find(solid.Id()) : m_Blows.end();
                    if (blows == m_Blows.end()) continue;
                    now.last = 0.0f;
                    for (const Contact* c : blows->second) now.last = std::max(now.last, c->speed);
                    now.hardest = std::max(now.hardest, now.last);
                    for (size_t i = 0; i < component.events.size(); ++i)
                    {
                        const ContactEvent& e = component.events[i];
                        const LayerMask by = Named(scene, id, e);
                        const Contact* hardest = nullptr;
                        for (const Contact* c : blows->second)
                            if (c->speed >= e.from && by.Has(c->LayerWith(solid)) && (!hardest || c->speed > hardest->speed)) hardest = c;
                        if (!hardest || now.wait[i] > 0.0f) continue;
                        now.wait[i] = e.pause;
                        const float away = hardest->a == solid ? -1.0f : 1.0f;                       // (the normal goes from a to b)
                        const DirectX::XMFLOAT3& n = hardest->normal;
                        EventActions::Do(scene, whose, e, { e.StrengthOf(hardest->speed), EventActions::How::Place{ hardest->point, { n.x * away, n.y * away, n.z * away } } });
                    }
                }
            }

        private:
            // (a layer that is not there has nobody on it)
            LayerMask Named(Scene& scene, entt::entity owner, const ContactEvent& e)
            {
                if (e.only.empty()) return {};
                for (const std::string& layer : e.only)
                    if (m_Physics->Layers().Find(layer) < 0 && m_Unknown.insert(layer).second)
                    {
                        const NameComponent* name = scene.Registry().try_get<NameComponent>(owner);
                        Log::Warning("Physics", "A contact event of '" + (name ? name->name : std::string("something")) + "' waits for the layer '" + layer + "', which this project does not have: nobody is on it");
                    }
                return m_Physics->Layers().Mask(e.only);
            }

            std::shared_ptr<const ScenePhysics> m_Physics;
            std::unordered_map<entt::entity, std::vector<const Contact*>> m_Blows;       // of this frame, by who took part
            std::set<std::string> m_Unknown;                                             // said once
        };
    }

    std::unique_ptr<IGameSystem> GameSystems::MakeContactEventsSystem(std::shared_ptr<const ScenePhysics> physics) { return std::make_unique<ContactEventsSystem>(std::move(physics)); }
}
