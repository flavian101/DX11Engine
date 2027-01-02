// ============================================================================
// The engine's own components: each registered ONCE, with how it is saved, loaded and copied (see ComponentRegistry.h).
//
// The ORDER is the order of the keys in a scene file and the order components are loaded and copied in. Where one component
// reads another while it is loaded, the one that is read comes first: the terrain and the water before the
// mesh renderer that draws them, the renderer before the terrain's layers are matched to its material (Terrain's afterLoad).
//
// A new component: add it to Components.h (or its own header) and describe it, a line for each setting (ComponentFields.h), at its place in
// RegisterBuiltinComponents. One of lists, files or built things gets a save and a load of its own instead, and
// names the other entities it is about (ComponentType::entities). A copy of its own when a
// duplicate must differ from the original, and an Inspector editor.
// ============================================================================
#include "dxpch.h"
#include "BuiltinComponents.h"
#include "scene/ComponentRegistry.h"
#include "scene/ComponentFields.h"
#include "scene/ComponentSerialization.h"
#include "particles/ParticleSerialization.h"
#include "scene/Scene.h"
#include "scene/LinkedCopies.h"
#include "assets/model/ModelAsset.h"
#include "resources/mesh/Mesh.h"
#include "core/ColorTemperature.h"
#include "resources/material/Material.h"
#include "physics/ContactEvents.h"
#include "physics/PhysicsDescriptions.h"
#include "scene/path/PathDescriptions.h"
#include "scene/terrain/TerrainDescriptions.h"
#include "scene/water/WaterDescriptions.h"
#include "input/InputActionsJson.h"
#include "scene/ReflectionProbeComponent.h"
#include "scene/SceneDoorComponent.h"
#include "audio/SoundDescriptions.h"
#include "scene/AnimationEventsJson.h"
#include "scene/AnimationStatesJson.h"
#include "scene/keyframes/Keyframes.h"
#include "scene/keyframes/KeyframesJson.h"
#include "scene/rock/RockJson.h"
#include "scene/rock/RockAsset.h"
#include "scene/scatter/ScatterJson.h"
#include "ui/ScreenDescriptions.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <optional>

namespace DXEngine
{
    using Json::Value;
    using namespace SceneJson;

    namespace
    {
        const EnumName<PlaybackMode> kModes[] = { { PlaybackMode::Once, "once" }, { PlaybackMode::Loop, "loop" }, { PlaybackMode::PingPong, "pingpong" } };

        // ================================================================ one function per component and direction
        // ---- transform (every entity has one: loading changes the values it was created with)
        void SaveTransform(ComponentSaveContext&, Entity e, Value& o)
        {
            const TransformComponent& t = e.Get<TransformComponent>();
            Value tj = Value::MakeObject();
            tj.Set("position", Floats(&t.position.x, 3)).Set("rotation", Floats(&t.rotation.x, 4)).Set("scale", Floats(&t.scale.x, 3));
            o.Set("transform", std::move(tj));
        }

        bool MarkTransform(ComponentSaveContext&, Entity e, ComponentMark& mark)
        {
            const TransformComponent& t = e.Get<TransformComponent>();
            mark.Bytes(&t.position, sizeof t.position); mark.Bytes(&t.rotation, sizeof t.rotation); mark.Bytes(&t.scale, sizeof t.scale);
            return true;
        }

        void LoadTransform(ComponentLoadContext& ctx, Entity e, const Value& j)
        {
            if (!j.Has("transform")) return;
            const std::string& who = ctx.who;
            TransformComponent& t = e.Get<TransformComponent>();
            const Value& tj = j["transform"];
            if (tj.Has("position") && !ReadFloats(tj["position"], &t.position.x, 3)) ctx.Warn(who + ": position is not 3 numbers, kept the default");
            if (tj.Has("scale") && !ReadFloats(tj["scale"], &t.scale.x, 3)) ctx.Warn(who + ": scale is not 3 numbers, kept the default");
            if (tj.Has("rotation"))
            {
                float q[4];
                if (!ReadFloats(tj["rotation"], q, 4)) ctx.Warn(who + ": rotation is not 4 numbers, kept the default");
                else
                {
                    const float len = std::sqrt(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
                    if (len < 1e-6f) ctx.Warn(who + ": rotation is a zero quaternion, kept the default");
                    else if (std::fabs(len - 1.0f) <= 1e-4f) t.rotation = { q[0], q[1], q[2], q[3] };      // already unit: stored bit for bit
                    else t.rotation = { q[0] / len, q[1] / len, q[2] / len, q[3] / len };                  // a hand-written one: made unit
                }
            }
        }

        // ---- particle emitter
        void SaveParticles(ComponentSaveContext&, Entity e, Value& o) { o.Set("particles", ParticleSerialization::ToJson(e.Get<ParticleEmitterComponent>())); }

        void LoadParticles(ComponentLoadContext& ctx, Entity e, const Value& j)
        {
            if (!j["particles"].IsObject()) return;
            ParticleEmitterComponent emitter;
            ParticleSerialization::FromJson(j["particles"], emitter, ctx.warnings, ctx.who);
            e.Add<ParticleEmitterComponent>(std::move(emitter));
        }

        // A copied camera is not primary: two primaries would leave which one the game looks through to creation order.
        // ---- linked copies (LinkedCopies): the same settings; what runs belongs to each copy
        // the same effect; what lives of it is each copy's own, and so is which Trigger it waits for
        void ShareParticles(Scene& fromScene, entt::entity from, Scene& toScene, entt::entity to)
        {
            const ParticleEmitterComponent* own = toScene.Registry().try_get<ParticleEmitterComponent>(to);
            const bool had = own != nullptr;
            const Uuid trigger = had ? own->trigger : Uuid();
            ComponentRegistry::ShareValue<ParticleEmitterComponent>(fromScene, from, toScene, to);
            if (had) toScene.Registry().get<ParticleEmitterComponent>(to).trigger = trigger;
        }

        // A copy of what the Timeline shows at some other moment has its own values again: those of time 0
        void CopyKeyframes(Scene& fromScene, entt::entity from, Scene& toScene, entt::entity to)
        {
            const bool previewed = RuntimeOf<KeyframesComponent>(std::as_const(fromScene.Registry()), from).previewed;
            ComponentRegistry::CopyValue<KeyframesComponent>(fromScene, from, toScene, to);
            if (previewed) Keyframes::Rest(toScene.Wrap(to));
        }

        // the keys of one, but which Trigger it waits for is about where it is. (Its own place counts: its keys are moved there, Keyframes::FollowEdits.)
        void ShareKeyframes(Scene& fromScene, entt::entity from, Scene& toScene, entt::entity to)
        {
            const KeyframesComponent* own = toScene.Registry().try_get<KeyframesComponent>(to);
            const bool had = own != nullptr;
            const Uuid trigger = had ? own->trigger : Uuid();
            ComponentRegistry::ShareValue<KeyframesComponent>(fromScene, from, toScene, to);
            if (had) toScene.Registry().get<KeyframesComponent>(to).trigger = trigger;
        }

        // the same states; what plays is each copy's own, and so is which Trigger a value looks at
        void ShareAnimationStates(Scene& fromScene, entt::entity from, Scene& toScene, entt::entity to)
        {
            std::vector<AnimationValue> own;
            if (const AnimationStatesComponent* had = toScene.Registry().try_get<AnimationStatesComponent>(to)) own = had->values;
            AnimationStatesComponent value = fromScene.Registry().get<AnimationStatesComponent>(from);
            const auto named = [](const std::vector<AnimationValue>& list, const std::string& name)
            {
                return std::find_if(list.begin(), list.end(), [&](const AnimationValue& v) { return v.name == name; });
            };
            for (size_t i = 0; i < value.values.size(); ++i)
            {
                AnimationValue& v = value.values[i];
                auto o = named(own, v.name);
                // (renamed over there: it is the one in the same place, whose name nobody has any more)
                if (o == own.end() && own.size() == value.values.size() && named(value.values, own[i].name) == value.values.end()) o = own.begin() + static_cast<ptrdiff_t>(i);
                if (o != own.end() && o->source == AnimationSource::InTrigger) v.trigger = o->trigger;
            }
            toScene.Registry().emplace_or_replace<AnimationStatesComponent>(to, std::move(value));
        }

        // the same events; what one that names somebody is about is each copy's own
        template<class T>
        void ShareEvents(Scene& fromScene, entt::entity from, Scene& toScene, entt::entity to)
        {
            decltype(T::events) own;
            if (const T* had = toScene.Registry().try_get<T>(to)) own = had->events;
            ComponentRegistry::ShareValue<T>(fromScene, from, toScene, to);
            auto& events = toScene.Registry().get<T>(to).events;
            if (own.size() == events.size())
                for (size_t i = 0; i < own.size(); ++i) if (own[i].does == events[i].does) events[i].target = own[i].target;
        }

        // whom its events name
        template<class T>
        void VisitEvents(Scene& s, entt::entity e, const EntityLinkVisitor& visit) { for (EventAction& happens : s.Registry().get<T>(e).events) visit({ happens.target }); }

        // one primary camera: a linked copy keeps whether it is the one
        void ShareCamera(Scene& fromScene, entt::entity from, Scene& toScene, entt::entity to)
        {
            CameraComponent c = fromScene.Registry().get<CameraComponent>(from);
            const CameraComponent* own = toScene.Registry().try_get<CameraComponent>(to);
            c.primary = own && own->primary;
            toScene.Registry().emplace_or_replace<CameraComponent>(to, c);
        }

        // the same mesh and the same materials (the overrides too: the copies are one object); shown or not is each copy's own
        void ShareMeshRenderer(Scene& fromScene, entt::entity from, Scene& toScene, entt::entity to)
        {
            MeshRendererComponent r = fromScene.Registry().get<MeshRendererComponent>(from);
            if (const MeshRendererComponent* own = toScene.Registry().try_get<MeshRendererComponent>(to)) r.visible = own->visible;
            toScene.Registry().emplace_or_replace<MeshRendererComponent>(to, std::move(r));
        }

        // "link": "<group>" (LinkedCopies)
        void SaveLink(ComponentSaveContext&, Entity e, Value& o)
        {
            o.Set("link", e.Get<LinkComponent>().group.ToString());
        }

        bool MarkLink(ComponentSaveContext&, Entity e, ComponentMark& mark) { mark.Add(e.Get<LinkComponent>().group); return true; }

        void LoadLink(ComponentLoadContext& ctx, Entity e, const Value& j)
        {
            if (!j.Has("link")) return;
            Uuid group;
            if (j["link"].IsString() && Uuid::Parse(j["link"].AsString(), group) && !group.IsNull()) e.Add<LinkComponent>(LinkComponent{ group });
            else ctx.Warn(ctx.who + ": \"link\" is not a group id; it is not a linked copy");
        }

        // "instance": which prefab an entity is a copy of, or a part of (scene/prefab/Prefab.h). Only in the program's own texts (undo): a
        // file has "prefab", which the serializer writes and reads.
        void SavePrefab(ComponentSaveContext& ctx, Entity e, Value& o)
        {
            if (!ctx.snapshot) return;
            const PrefabComponent& p = e.Get<PrefabComponent>();
            Value marks = Value::MakeObject();
            if (!p.file.empty())    marks.Set("file", p.file);
            if (!p.part.IsNull())   marks.Set("part", p.part.ToString());
            if (p.up > 0)           marks.Set("up", p.up);
            if (!p.missing.empty()) marks.Set("missing", p.missing);
            if (!p.waiting.empty()) marks.Set("waiting", p.waiting);
            o.Set("instance", std::move(marks));
        }

        bool MarkPrefab(ComponentSaveContext&, Entity e, ComponentMark& mark)
        {
            const PrefabComponent& p = e.Get<PrefabComponent>();
            mark.Add(p.file); mark.Add(p.part); mark.Add(p.up); mark.Add(p.missing); mark.Add(p.waiting);
            return true;
        }

        void LoadPrefab(ComponentLoadContext&, Entity e, const Value& j)
        {
            const Value& marks = j["instance"];
            if (!marks.IsObject()) return;
            PrefabComponent p;
            p.file = marks["file"].AsString();
            Uuid::Parse(marks["part"].AsString(), p.part);
            p.up = std::max(0, marks["up"].AsInt(0));
            p.missing = marks["missing"].AsString();
            p.waiting = marks["waiting"].AsString();
            if (!p.file.empty() || !p.part.IsNull()) e.Add<PrefabComponent>(std::move(p));
        }

        void CopyCamera(Scene& fromScene, entt::entity from, Scene& toScene, entt::entity to)
        {
            CameraComponent c = fromScene.Registry().get<CameraComponent>(from);
            c.primary = false;
            toScene.Registry().emplace_or_replace<CameraComponent>(to, c);
        }

        // ---- the editor's marks: "editor": { "locked": true, "hidden": true }, only the ones that are on
        void SaveEditorFlags(ComponentSaveContext&, Entity e, Value& o)
        {
            const EditorFlagsComponent& flags = e.Get<EditorFlagsComponent>();
            if (!flags.locked && !flags.hiddenInEditor) return;
            Value fj = Value::MakeObject();
            if (flags.locked) fj.Set("locked", true);
            if (flags.hiddenInEditor) fj.Set("hidden", true);
            o.Set("editor", std::move(fj));
        }

        bool MarkEditorFlags(ComponentSaveContext&, Entity e, ComponentMark& mark)
        {
            const EditorFlagsComponent& flags = e.Get<EditorFlagsComponent>();
            mark.Add(flags.locked); mark.Add(flags.hiddenInEditor);
            return true;
        }

        void LoadEditorFlags(ComponentLoadContext&, Entity e, const Value& j)
        {
            if (!j["editor"].IsObject()) return;
            EditorFlagsComponent flags;
            flags.locked = j["editor"]["locked"].AsBool(false);
            flags.hiddenInEditor = j["editor"]["hidden"].AsBool(false);
            if (flags.locked || flags.hiddenInEditor) e.Add<EditorFlagsComponent>(flags);
        }

        // ---------------------------------------------------------------- described: what they are made of is all there is to say (ComponentFields.h)
        void DescribeLight(ComponentRegistry& registry)
        {
            // (its look is written only where it differs: a scene from before it had one reads the same)
            Describe<LightComponent>(registry, "Light", "light")
                .Choice("type", &LightComponent::type, "Type", { { LightType::Point, "point", "Point" }, { LightType::Spot, "spot", "Spot" }, { LightType::Directional, "directional", "Directional" } })
                .Colour("color", &LightComponent::color, "Colour").Keyed("light.color", "Light: colour")
                .Number("intensity", &LightComponent::intensity, "Intensity", 0.0, 100000.0).Step(0.05).Keyed("light.intensity", "Light: brightness")
                .Number("range", &LightComponent::range, "Range", 0.01, 100000.0).Step(0.1).Unit("%.1f m").Keyed("light.range", "Light: range")
                .Number("innerCone", &LightComponent::innerConeDegrees, "Inner cone").Usual(0.0, 89.0).Unit("%.0f deg")
                .Number("outerCone", &LightComponent::outerConeDegrees, "Outer cone").Usual(1.0, 89.0).Unit("%.0f deg")
                .YesNo("castsShadows", &LightComponent::castsShadows, "Casts shadows")
                .YesNo("useTemperature", &LightComponent::useTemperature, "Use temperature").IfChanged()
                    .Hint("Tint the colour by the colour of a black body at a temperature, keeping the brightness.")
                .Number("temperature", &LightComponent::temperatureK, "Temperature", kMinTemperature, kMaxTemperature).IfChanged().Usual(kMinTemperature, kMaxTemperature).Unit("%.0f K")
                    .Hint("6500 K is white. A candle is about 1900 K, a household bulb 2700 K, daylight 5500-6500 K, an overcast sky 7000 K, blue sky 10000 K and above.")
                .Number("sourceRadius", &LightComponent::sourceRadius, "Source radius", 0.0, 100.0).IfChanged().Step(0.005).Unit("%.3f m")
                    .Hint("The size of the bulb. Larger makes highlights on smooth surfaces wider and softer, as a real lamp's are.")
                .Number("sourceAngle", &LightComponent::sourceAngleDegrees, "Source angle", 0.0, 45.0).IfChanged().Step(0.02).Unit("%.2f deg")
                    .Hint("How big the source looks in the sky. The sun and the moon: about 0.5. Larger makes highlights on smooth surfaces softer.")
                .Number("specular", &LightComponent::specularScale, "Specular", 0.0, 10.0).IfChanged().Step(0.01)
                    .Hint("How much the light shows in reflections and highlights. 1 = physical, 0 = it lights surfaces without any shine.")
                .Number("shadowStrength", &LightComponent::shadowStrength, "Shadow strength", 0.0, 1.0).IfChanged().Usual(0.0, 1.0)
                .Choice("falloff", &LightComponent::falloff, "Falloff", { { LightFalloff::Smooth, "smooth", "Smooth" }, { LightFalloff::InverseSquare, "inverseSquare", "Inverse square (physical)" } }).IfChanged();
        }

        void DescribeCamera(ComponentRegistry& registry)
        {
            ComponentType& type = Describe<CameraComponent>(registry, "Camera", "camera")
                .Number("fov", &CameraComponent::fieldOfView, "Field of view", 1.0, 170.0).Usual(10.0, 150.0).Unit("%.0f deg").Keyed("camera.fov", "Camera: field of view")
                .Number("near", &CameraComponent::nearPlane, "Near", 0.001, 1000.0).Step(0.01).Unit("%.2f m")
                .Number("far", &CameraComponent::farPlane, "Far", 0.01, 1.0e7).Step(1.0).Unit("%.0f m")
                .YesNo("primary", &CameraComponent::primary, "Primary").OwnPerCopy().Hint("The camera the game starts with (worth 1000 of priority). One per scene.")
                .Whole("priority", &CameraComponent::priority, "Priority", -1000000, 1000000).IfChanged().Step(0.2)
                    .Hint("Of the scene's cameras the game looks through the highest (primary adds 1000)")
                    .Keyed("camera.priority", "Camera: priority", "The game looks through the camera with the highest one, and Primary counts as 1000: a key of 2000 takes the view, one of 0 gives it back. "
                                                                  "The view moves over in the Blend time of the camera it goes to.")
                .Choice("projection", &CameraComponent::projection, "Projection", { { CameraProjection::Perspective, "perspective", "Perspective" }, { CameraProjection::Orthographic, "orthographic", "Orthographic" } }).IfChanged()
                .Number("orthoSize", &CameraComponent::orthoSize, "Size", 0.01, 1.0e6).IfChanged().Step(0.1).Unit("%.1f m").Hint("The height of the picture")
                .Number("blend", &CameraComponent::blendSeconds, "Blend in", 0.0, 60.0).IfChanged().Step(0.01).Unit("%.2f s").Hint("When this camera takes over, the view moves here in this time (0: a cut)")
                .Repair([](ComponentLoadContext& ctx, CameraComponent& c)
                {
                    if (c.farPlane > c.nearPlane) return;
                    ctx.Warn(ctx.who + ": the camera's far plane is not beyond its near plane, moved out");
                    c.farPlane = c.nearPlane * 1000.0f;
                })
                .Type();
            type.copy = CopyCamera;
            type.share = ShareCamera;
        }

        void DescribeSpringArm(ComponentRegistry& registry)
        {
            Describe<SpringArmComponent>(registry, "Spring arm", "springArm")
                .Number("length", &SpringArmComponent::length, "Length", 0.0, 1000.0).Step(0.05).Unit("%.2f m").Hint("How far behind the arm the camera is")
                .Number("lagSpeed", &SpringArmComponent::lagSpeed, "Lag", 0.0, 1000.0).Step(0.1).Unit("%.1f /s").Hint("How fast the camera catches up (0: it does not trail)")
                .Number("maxLag", &SpringArmComponent::maxLag, "Most lag", 0.0, 1000.0).Step(0.05).Unit("%.2f m")
                .Number("probeMargin", &SpringArmComponent::probeMargin, "Margin", 0.0, 10.0).Step(0.01).Unit("%.2f m").Hint("How far the camera keeps from what is solid")
                .Number("nearest", &SpringArmComponent::nearest, "Nearest", 0.0, 1000.0).IfChanged().Step(0.05).Unit("%.2f m")
                    .Hint("The mouse wheel changes the length of a character's arm between Nearest and Farthest (both 0: it does not)")
                .Number("farthest", &SpringArmComponent::farthest, "Farthest", 0.0, 1000.0).IfChanged().Step(0.05).Unit("%.2f m")
                .Number("followAfter", &SpringArmComponent::followAfter, "Follow after", 0.0, 3600.0).IfChanged().Step(0.05).Unit("%.1f s")
                    .Hint("The camera comes behind a character that goes on, when the mouse has been still for so long (0: never)")
                .Vector("offset", &SpringArmComponent::offset, "Offset").Step(0.02)
                .YesNo("collide", &SpringArmComponent::collide, "Collide").Hint("Pull in where something solid is between the arm and the camera");
        }

        void DescribeRotator(ComponentRegistry& registry)
        {
            Describe<RotatorComponent>(registry, "Rotator", "rotator")
                .Vector("axis", &RotatorComponent::axis, "Axis").Step(0.01)
                .Number("degreesPerSecond", &RotatorComponent::degreesPerSecond, "Speed", -36000.0, 36000.0).Step(0.5).Unit("%.1f deg/s")
                .YesNo("localAxis", &RotatorComponent::localAxis, "Own axis").Hint("On: the axis turns with the object. Off: a world axis.");
        }

        void DescribeViewRange(ComponentRegistry& registry)
        {
            Describe<ViewRangeComponent>(registry, "View range", "viewRange")
                .Number("distance", &ViewRangeComponent::distance, "Distance", 0.0, 100000.0).Step(1.0).Unit("%.0f m")
                    .Hint("The game draws this object, and everything below it, only while the camera is this near. For a place that mountains or walls hide from further away.")
                .Vector("centre", &ViewRangeComponent::centre, "Centre").Step(0.1);
        }

        void DescribeMover(ComponentRegistry& registry)
        {
            Describe<MoverComponent>(registry, "Mover", "mover")
                .Vector("offset", &MoverComponent::offset, "Offset").Step(0.05)
                .Number("duration", &MoverComponent::duration, "Duration", 0.0, 3600.0).Step(0.05).Unit("%.2f s").Hint("Seconds for one way")
                .YesNo("pingPong", &MoverComponent::pingPong, "Back and forth").Hint("Off: it goes once and stays at the end")
                .YesNo("smooth", &MoverComponent::smooth, "Ease").Hint("Slows down at the ends")
                // (which one it waits for is about where it is)
                .Entity("trigger", &MoverComponent::trigger, "Waits for", LinkTo::Trigger).OwnPerCopy().Hint("A Trigger: it moves while somebody is in there. Nothing: it moves all the time.")
                .Number("stay", &MoverComponent::stay, "Stays", 0.0, 3600.0).Step(0.05).Unit("%.2f s").Hint("How long it waits at the end, once the last one has left")
                    .WrittenIf([](const MoverComponent& m) { return !m.trigger.IsNull(); });
        }

        void DescribeSceneDoor(ComponentRegistry& registry)
        {
            Describe<SceneDoorComponent>(registry, "Scene door", "sceneDoor")
                .File("scene", &SceneDoorComponent::scene, "Leads to", FieldFile::Scene).Hint("The scene it leads to. Build Game takes it along.")
                .Text("arriveAt", &SceneDoorComponent::arriveAt, "Arrives at").Hint("The name of an object there. Nothing: where that scene's character stands.")
                .Number("fade", &SceneDoorComponent::fade, "Fade", 0.0, 60.0).Step(0.01).Unit("%.2f s").Hint("Seconds to fade out, and to fade in again")
                .Colour("colour", &SceneDoorComponent::colour, "Colour")
                .Entity("trigger", &SceneDoorComponent::trigger, "Waits for", LinkTo::Trigger).OrItsOwn().OwnPerCopy().Hint("The Trigger one has to go into. Nothing: its own.");
        }

        void DescribeReflectionProbe(ComponentRegistry& registry)
        {
            using P = ReflectionProbeComponent;
            Describe<P>(registry, "Reflection probe", "reflectionProbe")
                .Vector("offset", &P::offset, "Middle").Step(0.02)
                .Vector("size", &P::size, "Size").Step(0.02)
                .Number("blend", &P::blendDistance, "Fades over", 0.0, 10000.0).Step(0.01).Unit("%.2f m")
                    .Hint("Outside of the box, until it is the sky's turn (or another probe's). For a room: no more than its walls are thick.")
                .Number("intensity", &P::intensity, "Intensity", 0.0, 100.0).Step(0.01)
                .YesNo("boxProjection", &P::boxProjection, "Box is the room")
                    .Hint("The reflections lie on the sides of the box, where the walls are. Off: as if everything were far away, for a place that is no room.")
                .YesNo("lightsPlace", &P::lightsPlace, "Lights the place")
                    .Hint("The light from all around comes from here too, not from the sky: a cellar is dark, and a red wall shines red on the floor.")
                .Whole("priority", &P::priority, "Priority", -1000, 1000).Step(0.1).Hint("Where two overlap the higher one counts; with the same, the smaller box")
                .Choice("update", &P::update, "Taken", { { ProbeUpdate::WhenChanged, "whenChanged", "When something changed" }, { ProbeUpdate::Always, "always", "Always" } });
        }

        void SaveKeyframes(ComponentSaveContext&, Entity e, Value& o) { o.Set("keyframes", KeyframesJson::Write(e.Get<KeyframesComponent>())); }
        void LoadKeyframes(ComponentLoadContext& ctx, Entity e, const Value& j)
        {
            if (j["keyframes"].IsObject()) e.Add<KeyframesComponent>(KeyframesJson::Read(ctx, j["keyframes"]));
        }

        // ---- tags
        template<typename Tag>
        void RegisterTag(ComponentRegistry& registry, const char* name, const char* key, uint32_t flags)
        {
            ComponentType& t = registry.Register<Tag>(name, key, flags);
            const std::string k = key;
            t.save = [k](ComponentSaveContext&, Entity, Value& o) { o.Set(k, true); };
            t.load = [k](ComponentLoadContext&, Entity e, const Value& j) { if (j[k].AsBool()) e.Add<Tag>(); };
        }

        // ---- rock: its settings and sculpting; its mesh is built from them (RockSystem), its materials are the mesh renderer's
        // ---- rock: its settings and sculpting (RockJson); a rock linked to a file also names it, and the file is what loads
        void SaveRock(ComponentSaveContext&, Entity e, Value& o)
        {
            const RockComponent& rock = e.Get<RockComponent>();
            Value j = RockJson::ToJson(rock);
            if (!rock.asset.empty()) j.Set("asset", rock.asset);     // (the copy above is what loads when the file is gone)
            if (rock.assetMissing) j.Set("assetMissing", true);
            o.Set("rock", std::move(j));
        }

        void LoadRock(ComponentLoadContext& ctx, Entity e, const Value& j)
        {
            if (!j["rock"].IsObject()) return;
            std::string warning;
            RockComponent rock = RockJson::FromJson(j["rock"], &warning);
            if (!warning.empty()) ctx.Warn(ctx.who + ": " + warning);
            rock.asset = j["rock"]["asset"].AsString();
            // An undo step puts back the rock as it was, not as the file is now, unless that is asked for (Prefabs::RenameFiles).
            if (!rock.asset.empty() && ctx.snapshot && (!ctx.rocksAsTheyAre || ctx.rocksAsTheyAre->count(rock.asset))) rock.assetMissing = j["rock"]["assetMissing"].AsBool();
            else if (!rock.asset.empty())
            {
                std::string error;
                if (const std::shared_ptr<const RockComponent> file = RockAsset::Resolve(ctx, rock.asset, error))
                {
                    rock.shape = file->shape;
                    rock.look = file->look;
                    rock.sculpt = file->sculpt;
                    rock.preset = file->preset;
                }
                else
                {
                    ctx.Missing(ctx.who + ": " + error + ", the copy in the scene is used");
                    rock.assetMissing = true;
                }
            }
            e.Add<RockComponent>(std::move(rock));
        }

        // ---- mesh renderer: a named mesh, or the mesh a terrain, a body of water or a rock above builds; one material per submesh
        void SaveMeshRenderer(ComponentSaveContext& ctx, Entity e, Value& o)
        {
            const MeshRendererComponent& r = e.Get<MeshRendererComponent>();
            const TerrainComponent* terrain = e.TryGet<TerrainComponent>();
            const bool terrainMesh = terrain && !r.mesh;           // a terrain's renderer has no mesh: its chunks are drawn
            const bool waterMesh = e.Has<WaterComponent>();        // built from the "water"
            const bool rockMesh = e.Has<RockComponent>();          // built from the "rock"
            const std::string meshName = r.mesh && !terrainMesh && !waterMesh && !rockMesh ? ctx.NameMesh(*r.mesh) : std::string();
            if (meshName.empty() && !terrainMesh && !waterMesh && !rockMesh)
            {
                ctx.Warn(std::string(r.mesh ? "the mesh of " : "the mesh renderer of ") + ctx.who + (r.mesh ? " has no name a file can use" : " has no mesh") + ": it was not saved");
                return;
            }
            Value rj = Value::MakeObject();
            if (terrainMesh)    rj.Set("terrainMesh", true);     // the mesh the terrain builds, not one with a name
            else if (waterMesh) rj.Set("waterMesh", true);       // (and its materials are generated)
            else if (rockMesh)  rj.Set("rockMesh", true);        // (its materials are its own, below)
            else                rj.Set("mesh", meshName);
            if (terrainMesh && !terrain->layers.empty() && !r.materials.empty() && r.materials[0]
                && r.materials[0]->GetShadingModel() == ShadingModel::Terrain)
                ctx.fromLayers.insert(r.materials[0].get());
            rj.Set("materials", waterMesh ? Value::MakeArray() : MaterialListToJson(ctx, r.materials));
            rj.Set("visible", r.visible).Set("castsShadows", r.castsShadows).Set("receivesShadows", r.receivesShadows);
            if (r.lodBias != 0) rj.Set("lodBias", r.lodBias);          // only when set: files without it read the same
            o.Set("meshRenderer", std::move(rj));
        }

        // What other components draw with it is theirs to say, and they have no mark.
        bool MarkMeshRenderer(ComponentSaveContext& ctx, Entity e, ComponentMark& mark)
        {
            const MeshRendererComponent& r = e.Get<MeshRendererComponent>();
            if (!r.mesh || e.Has<TerrainComponent>() || e.Has<WaterComponent>() || e.Has<RockComponent>()) return false;
            mark.Add(ctx.NameMesh(*r.mesh));
            mark.Add(r.visible); mark.Add(r.castsShadows); mark.Add(r.receivesShadows); mark.Add(r.lodBias);
            return MarkMaterialList(ctx, r.materials, mark);
        }

        void LoadMeshRenderer(ComponentLoadContext& ctx, Entity e, const Value& j)
        {
            if (!j["meshRenderer"].IsObject()) return;
            const std::string& who = ctx.who;
            const Value& rj = j["meshRenderer"];
            const bool drawsTerrain = rj["terrainMesh"].AsBool();
            const bool drawsWater = rj["waterMesh"].AsBool() && j["water"].IsObject();
            const bool drawsRock = rj["rockMesh"].AsBool() && e.Has<RockComponent>();
            const std::string meshName = rj["mesh"].AsString();
            std::shared_ptr<Mesh> mesh = drawsTerrain || drawsWater || drawsRock ? nullptr : ctx.ResolveMesh(meshName);   // (water's is built by WaterBodies, a rock's by RockSystem)
            if (drawsTerrain && !e.Has<TerrainComponent>())
            {
                const UnloadedComponent* unloaded = e.TryGet<UnloadedComponent>();
                if (unloaded && unloaded->Find("terrain")) KeepUnloaded(ctx, e, "meshRenderer", rj);      // (said by the terrain)
                else ctx.Warn(who + ": the terrain it draws is not there, it has no mesh renderer");
                return;
            }
            if (!drawsTerrain && !drawsWater && !drawsRock && !mesh)
            {
                if (meshName.empty() || meshName.rfind("primitive/", 0) == 0)       // (no missing file)
                {
                    ctx.Warn(who + ": the mesh '" + meshName + "' could not be loaded, it has no mesh renderer");
                    return;
                }
                const bool lacks = ctx.ModelIsThere(meshName);
                ctx.Missing(who + ": the mesh '" + meshName + "' " + (lacks ? "is not in its model" : "could not be loaded") + ": it is kept as it was, and not drawn");
                KeepUnloaded(ctx, e, "meshRenderer", rj, lacks);
                return;
            }

            MeshRendererComponent r;
            r.mesh = mesh;
            r.materials = MaterialListFromJson(ctx, rj["materials"], "the mesh's");
            if (mesh) DressStandIns(r.materials, [&](size_t i) { return i < mesh->GetDrawnSubmeshCount() ? mesh->GetMaterial(i) : nullptr; });
            r.visible = rj["visible"].AsBool(true);
            r.castsShadows = rj["castsShadows"].AsBool(true);
            r.receivesShadows = rj["receivesShadows"].AsBool(true);
            r.lodBias = std::clamp(rj["lodBias"].AsInt(0), -8, 8);
            e.Add<MeshRendererComponent>(std::move(r));
        }

        // ---- scatter: its settings; what it places is worked out from them
        void SaveScatter(ComponentSaveContext& ctx, Entity e, Value& o) { o.Set("scatter", ScatterJson::ToJson(ctx, e.Get<ScatterComponent>())); }

        // A copy's items get material overrides of their own, as a mesh renderer's do (CopyMeshRenderer).
        void CopyScatter(Scene& fromScene, entt::entity from, Scene& toScene, entt::entity to)
        {
            ScatterComponent scatter = fromScene.Registry().get<ScatterComponent>(from);
            for (ScatterItem& item : scatter.items) for (ScatterVariant& v : item.variants) v.materials = OwnOverrides(std::move(v.materials));
            toScene.Registry().emplace_or_replace<ScatterComponent>(to, std::move(scatter));
            ComponentRegistry::CopyRuntime<ScatterComponent>(fromScene, from, toScene, to);
        }

        void LoadScatter(ComponentLoadContext& ctx, Entity e, const Value& j)
        {
            if (!j["scatter"].IsObject()) return;
            ScatterComponent scatter = ScatterJson::FromJson(ctx, j["scatter"]);
            ScatterJson::LoadModels(ctx, scatter);
            e.Add<ScatterComponent>(std::move(scatter));
        }

        // A material override belongs to ONE object (Material::GetParent): the copy gets an override of its own, or recolouring the copy
        // would recolour the original too. Materials that are not overrides stay shared. A body of water's mesh and materials are built
        // for the copy (WaterBodies).
        void CopyMeshRenderer(Scene& fromScene, entt::entity from, Scene& toScene, entt::entity to)
        {
            MeshRendererComponent r = fromScene.Registry().get<MeshRendererComponent>(from);
            r.materials = OwnOverrides(std::move(r.materials));
            if (fromScene.Registry().all_of<WaterComponent>(from)) { r.mesh = nullptr; r.materials.clear(); }
            toScene.Registry().emplace_or_replace<MeshRendererComponent>(to, std::move(r));
        }

        // ---- animator: its model (the skeleton and clips come from it) and its settings; the controller is a cache
        void SaveAnimator(ComponentSaveContext& ctx, Entity e, Value& o)
        {
            const AnimatorComponent& a = e.Get<AnimatorComponent>();
            const std::string model = a.skeleton ? ctx.bridge.NameModelOfSkeleton(*a.skeleton) : std::string();
            if (model.empty())
            {
                ctx.Warn("the animator of " + ctx.who + " belongs to no model a file can name: it was not saved");
                return;
            }
            Value aj = Value::MakeObject();
            aj.Set("model", model).Set("clip", a.clip).Set("speed", a.speed).Set("mode", NameOf(kModes, a.mode))
              .Set("playing", a.playing).Set("time", a.time);
            if (a.blendTime != AnimatorComponent().blendTime) aj.Set("blendTime", a.blendTime);
            o.Set("animator", aj);
        }

        void LoadAnimator(ComponentLoadContext& ctx, Entity e, const Value& j)
        {
            if (!j["animator"].IsObject()) return;
            const std::string& who = ctx.who;
            const Value& aj = j["animator"];
            const std::string modelName = aj["model"].AsString();
            const std::shared_ptr<ModelAsset> model = ctx.ResolveModel(modelName);
            if (!model || !model->skeleton)
            {
                if (modelName.empty()) { ctx.Warn(who + ": its animator names no model, it has none"); return; }
                ctx.Missing(who + ": the model '" + modelName + "' " + (model ? "has no skeleton" : "could not be loaded") + ": its animator is kept as it was, and does nothing");
                KeepUnloaded(ctx, e, "animator", aj, model != nullptr);
                return;
            }
            AnimatorComponent a;
            a.skeleton = model->skeleton;
            a.clips = model->clips;
            a.clip = aj["clip"].AsInt(0);
            const auto num = [&](const char* key, float& dst) { if (aj.Has(key) && !ReadFloat(aj[key], dst)) ctx.Warn(who + ": animator '" + key + "' is not a number, kept the default"); };
            num("speed", a.speed); num("time", a.time); num("blendTime", a.blendTime);
            a.blendTime = std::clamp(a.blendTime, 0.0f, 10.0f);
            if (aj.Has("mode") && !ParseEnum(kModes, aj["mode"].AsString(), a.mode)) ctx.Warn(who + ": unknown playback mode '" + aj["mode"].AsString() + "', used loop");
            a.playing = aj["playing"].AsBool(true);
            e.Add<AnimatorComponent>(std::move(a));
        }
    }

    void UseBuiltinComponents() { ComponentRegistry::FilledBy(&RegisterBuiltinComponents); }

    void RegisterBuiltinComponents(ComponentRegistry& registry)
    {
        using namespace ComponentFlag;

        // ---- Scene's own: identity, name and the hierarchy's links (the serializer writes them as the entity's "id", "name", "parent")
        registry.Register<IdComponent>("Id", "", Internal | Required);
        registry.Register<NameComponent>("Name", "", Internal | Required);
        registry.Register<RelationshipComponent>("Relationship", "", Internal);
        registry.Register<RootLinkComponent>("Root link", "", Internal);

        // What could not be loaded: the serializer writes each part where the component it belongs to would be. A copy has it too.
        // Linked copies share the parts whose components are shared (LinkedCopies.cpp).
        ComponentType* t = &registry.Register<UnloadedComponent>("Not loaded", "");
        t->copy = CopyUnloaded; t->share = nullptr;

        // ---- in file order. Where a component reads another while it loads, the one it reads is registered first.
        t = &registry.Register<TransformComponent>("Transform", "transform", Required);
        t->save = SaveTransform; t->mark = MarkTransform; t->load = LoadTransform; t->byItself = true;

        DescribeLight(registry);

        t = &registry.Register<ParticleEmitterComponent>("Particle emitter", "particles");
        t->save = SaveParticles; t->load = LoadParticles; t->share = ShareParticles; t->byItself = true;
        t->entities = [](Scene& s, entt::entity e, const EntityLinkVisitor& visit) { visit({ s.Registry().get<ParticleEmitterComponent>(e).trigger, LinkTo::Trigger }); };

        DescribeCamera(registry);
        DescribeSpringArm(registry);

        t = &registry.Register<EditorFlagsComponent>("Editor flags", "editor", EditorOnly | NotDuplicated);
        t->save = SaveEditorFlags; t->mark = MarkEditorFlags; t->load = LoadEditorFlags; t->byItself = true;

        // which linked copies are one object (LinkedCopies). Duplicate leaves it behind: a plain copy is an object of its own.
        t = &registry.Register<PrefabComponent>("Prefab", "instance");
        t->save = SavePrefab; t->mark = MarkPrefab; t->load = LoadPrefab; t->share = nullptr; t->byItself = true;          // each linked copy is a copy of its own prefab

        t = &registry.Register<LinkComponent>("Link", "link", NotDuplicated);
        t->save = SaveLink; t->mark = MarkLink; t->load = LoadLink; t->share = nullptr; t->byItself = true;

        DescribeCharacter(registry);
        DescribeRotator(registry);
        DescribeViewRange(registry);
        DescribeMover(registry);
        DescribeCollider(registry);
        DescribeRigidBody(registry);
        DescribeTrigger(registry);

        t = &registry.Register<ContactEventsComponent>("Contact events", "contactEvents");
        t->save = [](ComponentSaveContext&, Entity e, Value& o) { o.Set("contactEvents", ContactEventsJson::Write(e.Get<ContactEventsComponent>())); };
        t->load = [](ComponentLoadContext& ctx, Entity e, const Value& j)
        { if (j["contactEvents"].IsObject()) e.Add<ContactEventsComponent>(ContactEventsJson::Read(ctx, j["contactEvents"])); };
        t->share = ShareEvents<ContactEventsComponent>; t->byItself = true;
        t->entities = VisitEvents<ContactEventsComponent>;

        DescribeSceneDoor(registry);
        DescribeReflectionProbe(registry);

        RegisterTag<SkyboxComponent>(registry, "Skybox", "skybox", NotDuplicated);     // there is one sky
        RegisterTag<SkinnedMeshComponent>(registry, "Skinned mesh", "skinned", None);

        DescribeTerrain(registry);          // terrain, cliffs (scene/terrain/TerrainDescriptions.cpp)

        DescribeWater(registry);            // water, river, lake, sea, ripples, waves, what disturbs it (scene/water/WaterDescriptions.cpp)

        DescribePaths(registry);            // path, ground shape, ground paint, follow path (scene/path/PathDescriptions.cpp)

        t = &registry.Register<RockComponent>("Rock", "rock");
        t->save = SaveRock; t->load = LoadRock;

        t = &registry.Register<ScatterComponent>("Scatter", "scatter");
        t->save = SaveScatter; t->load = LoadScatter; t->copy = CopyScatter; t->share = ComponentRegistry::ShareValue<ScatterComponent>;

        t = &registry.Register<MeshRendererComponent>("Mesh renderer", "meshRenderer");
        t->save = SaveMeshRenderer; t->mark = MarkMeshRenderer; t->load = LoadMeshRenderer; t->copy = CopyMeshRenderer; t->share = ShareMeshRenderer;

        t = &registry.Register<AnimatorComponent>("Animator", "animator");
        t->save = SaveAnimator; t->load = LoadAnimator; t->share = nullptr;      // each linked copy plays on its own

        t = &registry.Register<AnimationStatesComponent>("Animation states", "animationStates");
        t->save = [](ComponentSaveContext&, Entity e, Value& o) { o.Set("animationStates", AnimationStatesJson::Write(e.Get<AnimationStatesComponent>())); };
        t->load = [](ComponentLoadContext& ctx, Entity e, const Value& j)
        { if (j["animationStates"].IsObject()) e.Add<AnimationStatesComponent>(AnimationStatesJson::Read(ctx, j["animationStates"])); };
        t->share = ShareAnimationStates; t->byItself = true;
        t->entities = [](Scene& s, entt::entity e, const EntityLinkVisitor& visit)
        { for (AnimationValue& v : s.Registry().get<AnimationStatesComponent>(e).values) visit({ v.trigger, LinkTo::Trigger, false, v.source == AnimationSource::InTrigger }); };

        t = &registry.Register<AnimationEventsComponent>("Animation events", "animationEvents");
        t->save = [](ComponentSaveContext&, Entity e, Value& o) { o.Set("animationEvents", AnimationEventsJson::Write(e.Get<AnimationEventsComponent>())); };
        t->load = [](ComponentLoadContext& ctx, Entity e, const Value& j)
        { if (j["animationEvents"].IsObject()) e.Add<AnimationEventsComponent>(AnimationEventsJson::Read(ctx, j["animationEvents"])); };
        t->share = ShareEvents<AnimationEventsComponent>; t->byItself = true;
        t->entities = VisitEvents<AnimationEventsComponent>;

        t = &registry.Register<RootMotionComponent>("Root motion", "rootMotion");
        t->save = [](ComponentSaveContext&, Entity e, Value& o) { o.Set("rootMotion", RootMotionJson::Write(e.Get<RootMotionComponent>())); };
        t->load = [](ComponentLoadContext& ctx, Entity e, const Value& j)
        { if (j["rootMotion"].IsObject()) e.Add<RootMotionComponent>(RootMotionJson::Read(ctx, j["rootMotion"])); };
        t->share = ComponentRegistry::ShareValue<RootMotionComponent>; t->byItself = true;

        t = &registry.Register<InputActionsComponent>("Input actions", "inputActions");
        t->save = [](ComponentSaveContext&, Entity e, Value& o) { o.Set("inputActions", InputActionsJson::Write(e.Get<InputActionsComponent>())); };
        t->load = [](ComponentLoadContext& ctx, Entity e, const Value& j)
        { if (j["inputActions"].IsObject()) e.Add<InputActionsComponent>(InputActionsJson::Read(ctx, j["inputActions"])); };
        t->byItself = true;

        DescribeSounds(registry);           // sound, sound space (audio/SoundDescriptions.cpp)

        DescribeScreen(registry);           // rect, text, image, button, menu (ui/ScreenDescriptions.cpp)

        // the last of all: its keys are about values of the ones before
        t = &registry.Register<KeyframesComponent>("Keyframes", "keyframes");
        t->save = SaveKeyframes; t->load = LoadKeyframes; t->copy = CopyKeyframes; t->share = ShareKeyframes; t->byItself = true;
        t->entities = [](Scene& s, entt::entity e, const EntityLinkVisitor& visit) { visit({ s.Registry().get<KeyframesComponent>(e).trigger, LinkTo::Trigger }); };
    }
}
