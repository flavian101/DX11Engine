#pragma once
// ============================================================================
// MaterialSetup: the steps a person takes with a material, done so that something is seen afterwards. The setters of Material set exactly
// what they are told, and then an image on a factor of 0, or a glow of black, shows nothing.
//
//     MaterialSetup::UseTexture(m, TextureSlot::Specular, orm, "hull_orm.png");     // knows the channels by the name, and lets the map speak
//     MaterialSetup::UseShading(m, ShadingModel::Emissive);                         // glows in its own colour if it did not yet
// ============================================================================
#include "Material.h"
#include "TextureNames.h"
#include <string>

namespace DXEngine::MaterialSetup
{
    // Binds an image the user chose (null: takes it away). A slot that was empty lets the map speak: the factor it is multiplied by becomes 1
    // (roughness, metallic, a black emission white). 'file': its name says which channels the data is in, whether it is smoothness, and
    // whether a normal map is DirectX style; what it does not say stays as it is.
    // A roughness or metallic map next to a packed one: the shader reads either the packed image or single ones, so the packed one goes into the
    // other slots too, and nothing but what was chosen looks different. Taken away again, the packed one speaks for that slot as before.
    void UseTexture(Material& material, TextureSlot slot, std::shared_ptr<RHI::ITexture> texture, const std::string& file);

    void UseLayout(Material& material, const PackedLayout& layout);
    const PackedLayout* LayoutOf(const Material& material);                    // null: an order of its own

    // The shading models a material can be changed between: they read the same values. (Sky, terrain and water have their own.)
    bool CanChange(ShadingModel model);
    void UseShading(Material& material, ShadingModel model);                   // Emissive: it glows afterwards, whatever it was

    // Does it give light of its own? Turned on: in its own colour (white when that is black), or white where a picture says where.
    bool Glows(const Material& material);
    void SetGlow(Material& material, bool on);
}
