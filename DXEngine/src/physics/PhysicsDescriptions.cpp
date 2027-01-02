#include "dxpch.h"
#include "PhysicsDescriptions.h"
#include "physics/RigidBodyComponent.h"
#include "physics/TriggerComponent.h"
#include "scene/ColliderComponent.h"
#include "scene/ComponentFields.h"
#include "scene/ComponentRegistry.h"
#include "scene/ComponentSerialization.h"
#include <string>

namespace DXEngine
{
    using Json::Value;

    namespace
    {
        // "xz": along (or about) these it does not go
        void SaveAxes(Value& o, const char* key, bool x, bool y, bool z)
        {
            std::string axes;
            if (x) axes += 'x';
            if (y) axes += 'y';
            if (z) axes += 'z';
            if (!axes.empty()) o.Set(key, axes);
        }
        void LoadAxes(const Value& j, const char* key, bool& x, bool& y, bool& z)
        {
            const std::string& axes = j[key].AsString();
            x = axes.find('x') != std::string::npos; y = axes.find('y') != std::string::npos; z = axes.find('z') != std::string::npos;
        }
    }

    void DescribeCharacter(ComponentRegistry& registry)
    {
        using C = CharacterControllerComponent;
        Describe<C>(registry, "Character controller", "character")
            .Number("walkSpeed", &C::walkSpeed, "Walk speed", 0.0, 100.0).Step(0.05).Unit("%.1f m/s")
            .Number("runSpeed", &C::runSpeed, "Run speed", 0.0, 200.0).Step(0.05).Unit("%.1f m/s")
            .Number("jumpSpeed", &C::jumpSpeed, "Jump speed", 0.0, 100.0).Step(0.05).Unit("%.1f m/s").Hint("The speed it leaves the ground with")
            .Number("gravity", &C::gravity, "Gravity", 0.0, 200.0).Step(0.1).Unit("%.1f m/s2")
            .Number("lookSensitivity", &C::lookSensitivity, "Look sensitivity", 0.0, 5.0).Step(0.005).Unit("%.3f deg/px")
            .Number("maxPitch", &C::maxPitch, "Look up / down", 0.0, 89.9f).Usual(0.0, 89.0).Unit("%.0f deg")
            .Number("radius", &C::radius, "Radius", 0.05f, 10.0).Step(0.005).Unit("%.2f m").Hint("Of the body that bumps into things")
            .Number("height", &C::height, "Height", 0.1f, 50.0).Step(0.01).Unit("%.2f m").Hint("Of the body that bumps into things, from the feet up")
            .Number("stepHeight", &C::stepHeight, "Step height", 0.0, 10.0).Step(0.01).Unit("%.2f m").Hint("A step no higher is walked up")
            .Number("maxSlope", &C::maxSlope, "Steepest slope", 0.0, 89.0).Usual(0.0, 89.0).Unit("%.0f deg")
            .Number("strength", &C::strength, "Strength", 0.0, 1000000.0).Step(5.0).Unit("%.0f N").Hint("How hard it pushes what has a Rigid Body: 500 moves a crate of about 100 kg")
            .Layer("layer", &C::layer, "Layer", "characters").IfChanged().Hint("What stops it. The project says which layers meet.")
            .Choice("driver", &C::driver, "Driven by", { { CharacterDriver::Player, "player", "The player" }, { CharacterDriver::Nobody, "nobody", "Nobody" } }).IfChanged()
            .Choice("facing", &C::facing, "Looks", { { CharacterFacing::Camera, "camera", "With the camera" }, { CharacterFacing::Movement, "movement", "Where it goes" },
                { CharacterFacing::Steered, "steered", "Where it goes, in a bend" } }).IfChanged()
            // how it turns and gets going: only what differs from a character that does both at once is written
            .Number("turnSpeed", &C::turnSpeed, "Turn speed", 0.0, 36000.0).IfChanged().Step(2.0).Unit("%.0f deg/s").Hint("Walking and standing (0: at once)")
            .Number("runTurnSpeed", &C::runTurnSpeed, "Turn speed, running", 0.0, 36000.0).IfChanged().Step(2.0).Unit("%.0f deg/s").Hint("At running speed: less makes a wide bend, like a horse at a gallop")
            .Number("acceleration", &C::acceleration, "Acceleration", 0.0, 10000.0).IfChanged().Step(0.1).Unit("%.1f m/s2").Hint("How quickly it gets going (0: at once)")
            .Number("braking", &C::braking, "Braking", 0.0, 10000.0).IfChanged().Step(0.1).Unit("%.1f m/s2").Hint("How quickly it slows down (0: at once)")
            .Number("airControl", &C::airControl, "Control in the air", 0.0, 1.0).IfChanged().Usual(0.0, 1.0)
            .Number("jumpGrace", &C::jumpGrace, "Jump grace", 0.0, 1.0).IfChanged().Step(0.005).Unit("%.2f s").Hint("A jump still works so long after an edge, and when pressed so long before landing");
    }

    void DescribeCollider(ComponentRegistry& registry)
    {
        Describe<ColliderComponent>(registry, "Collider", "collider")
            .Choice("shape", &ColliderComponent::shape, "Shape", { { ColliderShape::Automatic, "automatic", "Automatic" }, { ColliderShape::Box, "box", "Box" }, { ColliderShape::Sphere, "sphere", "Sphere" },
                { ColliderShape::Capsule, "capsule", "Capsule" }, { ColliderShape::Hull, "hull", "Hull" }, { ColliderShape::Pieces, "pieces", "Pieces" }, { ColliderShape::Triangles, "triangles", "Triangles" } })
            .Vector("offset", &ColliderComponent::offset, "Middle").Step(0.02)
            .Vector("size", &ColliderComponent::size, "Size").Step(0.02)
            .Number("radius", &ColliderComponent::radius, "Radius", 0.0, 10000.0).Step(0.01).Unit("%.2f m")
            .Number("height", &ColliderComponent::height, "Height", 0.0, 10000.0).Step(0.02).Unit("%.2f m").Hint("From end to end")
            .Number("friction", &ColliderComponent::friction, "Friction", 0.0, 10.0).Step(0.01).Hint("0 is ice")
            .Number("bounce", &ColliderComponent::bounce, "Bounce", 0.0, 1.0).Step(0.01).Hint("0 is none, 1 is all of it")
            // (a scene from before there was one: its triangles stay exact)
            .Number("tolerance", &ColliderComponent::tolerance, "Within", 0.0, 1.0).IfMissing(0.0).Step(0.0002).Unit("%.3f m")
                .Hint("How far its triangles may lie from the drawn ones. 1 cm: nobody notices, and of a dense model few are left.\n0: exactly the drawn ones. From about 3 cm on thin things (a plank, a railing) may get holes.")
            .Whole("pieces", &ColliderComponent::mostPieces, "At most", 1, 64).IfChanged().Step(0.1).Unit("%.0f wraps").Hint("More follow the model more closely, take longer to make when the game starts, and cost a little more")
            .Choice("axis", &ColliderComponent::axis, "Along", { { 0, "x", "Its X" }, { 1, "y", "Its Y" }, { 2, "z", "Its Z" } }).IfChanged()
            .Layer("layer", &ColliderComponent::layer, "Layer").IfChanged().Hint("Who meets it. The project says which layers meet.");
    }

    void DescribeRigidBody(ComponentRegistry& registry)
    {
        using B = RigidBodyComponent;
        Describe<B>(registry, "Rigid body", "rigidBody")
            .Number("mass", &B::mass, "Mass", 0.0, 10000000.0).Step(0.5).Unit("%.1f kg").Hint("0: from its size, as if it were of light wood (a cubic metre has 300 kg)")
            .Number("gravity", &B::gravity, "Gravity", -100.0, 100.0).Step(0.01).Unit("x %.2f").Hint("1: as usual, 0: it floats, below 0: it rises")
            .Number("damping", &B::damping, "Slows down", 0.0, 100.0).Step(0.005).Hint("By itself, without touching anything, as in water")
            .Number("turnDamping", &B::turnDamping, "Turns slower", 0.0, 100.0).Step(0.005).Hint("The same for turning: more, and round things come to rest sooner")
            .Own("lock", "Not along", [](const B& b, Value& o) { SaveAxes(o, "lock", b.lockX, b.lockY, b.lockZ); },
                 [](ComponentLoadContext&, B& b, const Value& j) { LoadAxes(j, "lock", b.lockX, b.lockY, b.lockZ); }).Hint("It does not move along these axes of the world")
            .Own("lockTurn", "Not about", [](const B& b, Value& o) { SaveAxes(o, "lockTurn", b.lockTurnX, b.lockTurnY, b.lockTurnZ); },
                 [](ComponentLoadContext&, B& b, const Value& j) { LoadAxes(j, "lockTurn", b.lockTurnX, b.lockTurnY, b.lockTurnZ); })
                .Hint("It does not turn about these axes of the world: X and Z, and it stays upright")
            .YesNo("fast", &B::fast, "Fast").IfChanged().Hint("Never goes through a thin wall, however fast it is. Costs more.");
    }

    void DescribeTrigger(ComponentRegistry& registry)
    {
        using T = TriggerComponent;
        // (whom it notices is said once it is another than the characters alone)
        constexpr auto others = [](const T& t) { return !t.characters || t.things; };
        Describe<T>(registry, "Trigger", "trigger")
            .Choice("shape", &T::shape, "Shape", { { ColliderShape::Box, "box", "Box" }, { ColliderShape::Sphere, "sphere", "Sphere" }, { ColliderShape::Capsule, "capsule", "Capsule" } })
            .Vector("offset", &T::offset, "Middle").Step(0.02)
            .Vector("size", &T::size, "Size").Step(0.02)
            .Number("radius", &T::radius, "Radius", 0.0, 10000.0).Step(0.01).Unit("%.2f m")
            .Number("height", &T::height, "Height", 0.0, 10000.0).Step(0.02).Unit("%.2f m").Hint("From end to end")
            .YesNo("characters", &T::characters, "Characters").WrittenIf(others).Hint("Notices who walks in and out")
            .YesNo("things", &T::things, "Things that fall").WrittenIf(others).Hint("Notices what has a Rigid Body: a plate that a crate holds down")
            .Layers("only", &T::only, "Only").IfChanged().Hint("Of those, only who is on one of these physics layers: the player, but not the animals");
    }
}
