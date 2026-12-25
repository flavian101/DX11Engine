#pragma once
// ============================================================================
// TextureNames: what a picture's FILE NAME says about it. "ship_hull_arm_4k.jpg" is occlusion, roughness and metallic in one image;
// "rock_02_normal.jpg" is the normal map of "rock_02". The only place that knows these words: the model importer, the material panel and
// "Make a material" of pictures ask here.
//
// Pure: strings only. The name without folder and extension counts, whole words of it ("farm.png" is no "arm").
// ============================================================================
#include "MaterialSlots.h"
#include <string>
#include <utility>
#include <vector>

namespace DXEngine
{
    // How occlusion, roughness and metallic share the channels of ONE image: which channel each is in (0 R, 1 G, 2 B, 3 A).
    struct PackedLayout
    {
        static constexpr int kNone = 4;              // the image does not have it: nothing is hidden, nothing is multiplied

        const char* name;                            // for the panel
        int  occlusion, roughness, metallic;
        bool smoothness;                             // the image has 1 - roughness (Unity)
    };

    namespace PackedLayouts
    {
        const std::vector<PackedLayout>& All();                                 // the first is the engine's usual one: ORM
        const PackedLayout* FromName(const std::string& file);                  // null: the name does not say that it is packed
        const PackedLayout* Find(int occlusion, int roughness, int metallic, bool smoothness);     // null: none of them
    }

    bool NameHintsPackedData(const std::string& file);   // PackedLayouts::FromName finds one
    bool NameHintsGloss(const std::string& file);        // "x_gloss.png", "smoothness": 1 - roughness
    bool NameHintsRoughness(const std::string& file);    // "x_rough.exr", "roughness"
    bool NameHintsNormal(const std::string& file);       // "x_nor_gl.exr", "normal", "nrm"
    bool NameHintsDirectX(const std::string& file);      // "x_nor_dx.png", "directx": green channel points down

    namespace TextureNames
    {
        struct Meaning
        {
            TextureSlot slot = TextureSlot::Count;       // Count: the name does not say
            std::string subject;                         // what it is a picture of, lower case: "rock_02" of "Rock_02_normal.jpg"
            std::string whole;                           // the whole name in the same way: "rock_02_normal"
            bool perhaps = false;                        // the word may as well say what the thing is made of: "rusty_metal.jpg"
        };
        Meaning Of(const std::string& file);
        // Two pictures of one thing: "oak.png" and "oak_normal.png", "rusty_metal.jpg" and "rusty_metal_rough.jpg".
        bool SameSubject(const Meaning& a, const Meaning& b);

        // The pictures a material is made of: which goes into which slot, one per slot (the first that says so; a normal map in the engine's
        // own OpenGL style before a DirectX one). The one whose whole name the others have before their word is the colour when nothing
        // else is ("oak.png", "rusty_metal.jpg"), and a "rusty_metal.jpg" that is alone. Files whose name does not say are left out, unless there is no colour picture yet and
        // 'colour' is given: then that one is it.
        std::vector<std::pair<TextureSlot, std::string>> Sort(const std::vector<std::string>& files, const std::string& colour = {});
    }
}
