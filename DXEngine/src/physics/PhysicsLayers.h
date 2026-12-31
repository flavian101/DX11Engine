#pragma once
// ============================================================================
// PhysicsLayers: who meets whom. Everything solid is on one layer, and a table says of any two layers whether what is on them collides. A project has one
// table (the names and ticks are its own), and everything asks it: what falls, characters, rays, the camera.
//
//     PhysicsLayers layers;                                             // the four that are always there; everything meets but for the pairs below
//     const int barrier = layers.Add("Barrier");                        // meets everything, as World does
//     layers.SetMeets(barrier, PhysicsLayers::kThings, false);          // stones fly through it
//     PhysicsWorld world(layers);
//
// World        Colliders, the ground, scattered things
// Things       Rigid bodies
// Characters   Character controllers. At first they pass each other
// Camera       nothing is on it: a spring arm asks as this one what stops it (never the character it hangs on), and so does a sound what is between it and who
//              listens (no character is). At first characters do not
//
// A layer is known by its id, which stands in scene files and never changes; its name is for people. An object that chose none ("") is on the one that fits
// what it is, and so is one whose layer the project does not have (any more).
// ============================================================================
#include "serialization/Json.h"
#include <array>
#include <cstdint>
#include <initializer_list>
#include <string>
#include <vector>

namespace DXEngine
{
    // Some of the layers, for a ray or a sweep. As it is made: all of them, but no characters: who asks what is solid does not mean who walks there. One that names
    // its layers (PhysicsLayers::Mask, MetBy) finds the characters on them, too.
    struct LayerMask
    {
        static constexpr uint32_t kSolid = 0xffffu, kWalkers = 0xffff0000u;                      // a bit for every layer, for what is solid on it and for its characters
        uint32_t bits = kSolid;
        bool Has(int layer) const { return (bits >> layer & 1u) != 0; }
        bool HasCharacters(int layer) const { return (bits >> (layer + 16) & 1u) != 0; }
        LayerMask WithoutCharacters() const { return { bits & kSolid }; }
        LayerMask OnlyCharacters() const { return { bits & kWalkers }; }                         // through walls
        LayerMask operator|(LayerMask o) const { return { bits | o.bits }; }
        bool operator==(const LayerMask&) const = default;
    };

    class PhysicsLayers
    {
    public:
        static constexpr int kMost = 16;
        enum BuiltIn : int { kWorld, kThings, kCharacters, kCamera, kBuiltIn };

        struct Layer
        {
            std::string id, name;
            bool operator==(const Layer&) const = default;
        };

        PhysicsLayers();

        const std::vector<Layer>& All() const { return m_Layers; }
        int  Count() const { return static_cast<int>(m_Layers.size()); }
        int  Find(const std::string& id) const;                          // -1: there is none
        // The layer of an object that says 'id': 'usual' when it says nothing or names one that is not there.
        int  Of(const std::string& id, int usual) const { const int found = Find(id); return found < 0 ? usual : found; }

        // Both ways: a meets b as b meets a.
        bool Meets(int a, int b) const { return (m_Meets[static_cast<size_t>(a)] >> b & 1u) != 0; }
        void SetMeets(int a, int b, bool meets);
        LayerMask MetBy(int layer) const { return Named(m_Meets[static_cast<size_t>(layer)]); }
        LayerMask Mask(std::initializer_list<const char*> ids) const;    // those of them that there are
        LayerMask Mask(const std::vector<std::string>& ids) const;

        // A new one that meets whatever 'like' meets. -1: there are kMost already, or the name is empty.
        int  Add(const std::string& name, int like = kWorld);
        // False: one that is always there, or no name. Its id stays.
        bool Rename(int layer, const std::string& name);
        // False: one that is always there. The ones after it move up.
        bool Remove(int layer);

        bool operator==(const PhysicsLayers&) const = default;

        // An empty object: as a project has it that changed nothing. What makes no sense in a file is left out.
        Json::Value ToJson() const;
        static PhysicsLayers FromJson(const Json::Value& from);

    private:
        static LayerMask Named(uint32_t layers) { return { layers | layers << 16 }; }
        bool Put(const std::string& id, const std::string& name, int like);

        std::vector<Layer> m_Layers;
        std::array<uint32_t, kMost> m_Meets{};                           // of each layer: a bit for every one it meets
    };
}
