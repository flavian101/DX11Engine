#include "dxpch.h"
#include "PathDescriptions.h"
#include "scene/ComponentFields.h"
#include "scene/ComponentRegistry.h"
#include "scene/ComponentSerialization.h"
#include "scene/Scene.h"
#include "scene/path/PathJson.h"

namespace DXEngine
{
    using Json::Value;

    namespace
    {
        // ---------------------------------------------------------------- paths, and what uses them
        void SavePath(ComponentSaveContext&, Entity e, Value& o) { o.Set("path", PathJson::ToJson(e.Get<PathComponent>())); }
        void LoadPath(ComponentLoadContext& ctx, Entity e, const Value& j) { if (j["path"].IsObject()) e.Add<PathComponent>(PathJson::PathFromJson(ctx, j["path"])); }
        void SaveGroundShape(ComponentSaveContext&, Entity e, Value& o) { o.Set("groundShape", PathJson::ToJson(e.Get<GroundShapeComponent>())); }
        void LoadGroundShape(ComponentLoadContext& ctx, Entity e, const Value& j)
        {
            if (j["groundShape"].IsObject()) e.Add<GroundShapeComponent>(PathJson::ShapeFromJson(ctx, j["groundShape"]));
        }
        void SaveGroundPaint(ComponentSaveContext&, Entity e, Value& o) { o.Set("groundPaint", PathJson::ToJson(e.Get<GroundPaintComponent>())); }
        void LoadGroundPaint(ComponentLoadContext& ctx, Entity e, const Value& j)
        {
            if (j["groundPaint"].IsObject()) e.Add<GroundPaintComponent>(PathJson::PaintFromJson(ctx, j["groundPaint"]));
        }
        // The original changed the ground; the copy does so itself, where it is moved to.
        template<class T> void CopyWithoutRecord(Scene& fromScene, entt::entity from, Scene& toScene, entt::entity to)
        {
            T copy = fromScene.Registry().get<T>(from);
            copy.record.reset();
            copy.recordOf = {};
            toScene.Registry().emplace_or_replace<T>(to, std::move(copy));
        }

        // (which path it follows, from where, and which Trigger it waits for is about where it is: each linked copy keeps its own)
        void DescribeFollower(ComponentRegistry& registry)
        {
            using F = PathFollowerComponent;
            Describe<F>(registry, "Follow path", "followPath")
                .Entity("path", &F::path, "Path", LinkTo::Path).OwnPerCopy().Hint("Choose it here, or drop it from the Hierarchy")
                .Number("speed", &F::speed, "Speed", 0.0, 1000.0).Step(0.05).Unit("%.2f m/s")
                .Number("start", &F::start, "Starts at", 0.0, 1.0e6).OwnPerCopy().Step(0.1).Unit("%.1f m").Hint("Metres from the beginning of the path")
                .Number("ease", &F::ease, "Ease", 0.0, 600.0).Step(0.02).Unit("%.2f s").Hint("Seconds to get up to its speed, and to come to rest")
                .Number("side", &F::side, "Beside", -1000.0, 1000.0).Step(0.02).Unit("%.2f m").Hint("To the right of the line, looking along the path (left: less than 0). So several go side by side.")
                .Number("up", &F::up, "Above", -1000.0, 1000.0).Step(0.02).Unit("%.2f m")
                .Number("turnSpeed", &F::turnSpeed, "Turn speed", 0.0, 36000.0).Step(1.0).Unit("%.0f deg/s")
                .Number("yaw", &F::yaw, "Turned by", -360.0, 360.0).Step(1.0).Unit("%.0f deg").Hint("For a model that does not look along its +Z")
                .Number("stay", &F::stay, "Stays", 0.0, 3600.0).Step(0.05).Unit("%.2f s").Hint("How long it waits, once the last one has left, before it goes back")
                .YesNo("backwards", &F::backwards, "Backwards").Hint("From the end of the path to its beginning")
                .Choice("atEnd", &F::atEnd, "At the end", { { PathEnd::Stop, "stop", "Stops" }, { PathEnd::Back, "back", "Goes back" }, { PathEnd::Again, "again", "Starts again" } })
                .YesNo("onGround", &F::onGround, "On the ground").Hint("It keeps to the height of the terrain under it instead of the path's own")
                .YesNo("turns", &F::turns, "Turns").Hint("It looks where it goes (its +Z)")
                .YesNo("level", &F::level, "Stays level").Hint("Off: it tips up and down with the path, as a wagon on rails does")
                .Entity("trigger", &F::trigger, "Waits for", LinkTo::Trigger).OwnPerCopy().Hint("A Trigger: it goes while somebody is in there. Nothing: it goes all the time.");
        }
    }

    void DescribePaths(ComponentRegistry& registry)
    {
        ComponentType* t = &registry.Register<PathComponent>("Path", "path");
        t->save = SavePath; t->load = LoadPath; t->byItself = true;

        t = &registry.Register<GroundShapeComponent>("Ground shape", "groundShape");
        t->save = SaveGroundShape; t->load = LoadGroundShape; t->copy = CopyWithoutRecord<GroundShapeComponent>; t->byItself = true;

        t = &registry.Register<GroundPaintComponent>("Ground paint", "groundPaint");
        t->save = SaveGroundPaint; t->load = LoadGroundPaint; t->copy = CopyWithoutRecord<GroundPaintComponent>; t->byItself = true;

        DescribeFollower(registry);
    }
}
