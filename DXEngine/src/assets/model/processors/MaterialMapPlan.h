#pragma once
// ============================================================================
// MaterialMapPlan: which texture file of an imported material feeds which slot of the engine's PBR material, in which
// channel. Pure logic (strings and enums): no assimp, no GPU, so it is tested without either (material_tests).
//
// Why it exists: the model formats disagree about where the PBR maps live, and the old importer read only some of the places.
//   * glTF packs metallic (blue) and roughness (green) in ONE image, and may share it with ambient occlusion (red);
//     assimp reports that one file as both the metalness and the roughness texture. The engine used to bind it to two slots
//     and read the red channel of both.
//   * glTF's occlusion map arrives as a "lightmap", FBX's often as an "ambient" map: both were dropped.
//   * FBX exports of PBR materials report the roughness map as "shininess": dropped.
//   * A classic specular colour map was put into the packed AO/roughness/metallic slot: wrong data in the wrong place.
// ============================================================================
#include "resources/material/MaterialSlots.h"
#include "resources/material/MaterialTypes.h"
#include "resources/material/TextureNames.h"
#include <map>
#include <string>
#include <vector>

namespace DXEngine
{
    // The texture "kinds" an importer can hand over (a neutral copy of the assimp texture types the engine cares about).
    enum class SourceMap
    {
        BaseColor, Diffuse, Normals, NormalCamera, Height, Specular, Shininess,
        Emissive, EmissionColor, Metalness, DiffuseRoughness, AmbientOcclusion, Lightmap, Ambient, Opacity
    };

    struct MapAssignment
    {
        TextureSlot slot = TextureSlot::Diffuse;
        SourceMap   source = SourceMap::Diffuse;   // which of the importer's kinds the file came from
        std::string file;                          // as the importer gave it
        int         channel = 0;                   // which channel carries the data: 0 R, 1 G, 2 B, 3 A (Roughness, Metallic, AO)
    };

    struct MapPlan
    {
        std::vector<MapAssignment> maps;
        std::vector<std::string>   warnings;       // maps that were NOT used, and why: an import that drops things says so

        // A map multiplies the material's factor. A file that gave no factor leaves the engine default (metallic 0), which
        // would silence the map: these ask for factor 1 instead (glTF's rule: no factor = 1 when there is a map). A roughness
        // map that came from FBX "shininess" also asks for 1: the factor assimp derived from that number is not a multiplier.
        bool normalMapIsDirectX = false;           // the normal map's file name says DirectX style ("..._nor_dx_...")
        bool smoothness = false;                   // the roughness map is 1 - roughness (Material::SetSmoothness; of a packed one 'packing' says it)
        const PackedLayout* packing = nullptr;     // of the map in TextureSlot::Specular

        bool metallicFactorToOne  = false;
        bool roughnessFactorToOne = false;

        const MapAssignment* Find(TextureSlot slot) const;
    };

    // 'files': the file of each kind the material has (a kind it does not have is absent). 'fileGave...Factor': the file
    // itself carried an explicit factor (glTF always does; FBX does not). 'channelsAreFixed': the format itself says which channel has what
    // (glTF: roughness in green, metallic in blue), so the files' names are not asked (TextureNames.h).
    MapPlan PlanMaps(const std::map<SourceMap, std::string>& files, bool fileGaveMetallicFactor, bool fileGaveRoughnessFactor, bool channelsAreFixed = false);

    // ---- numbers the engine's material does not have under the same name
    // glTF's "specular" and "index of refraction" as MaterialProperties::specularLevel (1 = the usual 4 %, an index of 1.5).
    float SpecularLevelOf(float indexOfRefraction, float specularFactor);

    // The other way of writing a PBR material (KHR_materials_pbrSpecularGlossiness): a diffuse colour, a mirror colour, a glossiness. Read as
    // it stands, such a file has no metallic value, which glTF reads as 1: everything came out as dark, solid metal.
    struct MetalRough { float metallic = 0.0f, roughness = 1.0f, specularLevel = 1.0f; };
    // 'hasPicture': the mirror colour is a picture as well; one number can not say what is metal in it, so nothing is.
    MetalRough FromSpecularGlossiness(const float specular[3], float glossiness, bool hasPicture);

    // Leaves, as files describe them, are often mirrors (roughness 0, never set by anyone) and let no light through (few formats can say so).
    // For a cut-out material with no roughness map and next to no roughness: a leaf's. Anything else keeps its own.
    float ImportedRoughness(float roughness, bool hasMap, bool cutout);
    // The older formats have a highlight's sharpness (the exponent of Blinn and Phong) in place of a roughness: the roughness whose highlight is as wide.
    float RoughnessFromShininess(float shininess);
    // glTF's glass (KHR_materials_transmission, _volume), as MaterialProperties has it.
    struct Glass { float transmission = 0.0f, thickness = 0.0f, absorbDistance = 0.0f; float absorbColor[3] = { 1.0f, 1.0f, 1.0f }; };
    // What the file says: its factors, and how far light goes until it has 'attenuationColor' (not said, or without end: nothing is absorbed).
    Glass ImportedGlass(float transmission, float thickness, float attenuationDistance, const float attenuationColor[3]);
    // MaterialProperties::lightThrough of a thin thing: cut out, seen from both sides, and not of metal (a wire fence).
    float ImportedLightThrough(bool cutout, bool twoSided, float metallic);

    // How an imported material is DRAWN (its RenderState), from what the file says about alpha. Pure, so it is tested without assimp.
    //   alphaMode  glTF's "OPAQUE" / "MASK" / "BLEND" ("" when the file has none: every other format)
    //   opacity    the material's opacity factor (1 = solid)
    //   twoSided   the file's double-sided flag
    // MASK is a cut-out (RenderState::Cutout, solid with holes): the artist chose a hard edge, so a baseColor alpha below 1 must NOT
    // turn it into a blended material. BLEND is blended even when the factor is 1 (the alpha comes from the texture). Without an
    // alphaMode the old rule holds: blended when the opacity is below 1. The double-sided flag of a glTF holds for all its materials: it is
    // part of the format, and what is one sheet there (a window's glass, a banner) is gone from behind without it. In other formats it is
    // often set by nobody: there only a cut-out honours it, because a leaf card is nearly always drawn from both sides.
    // 'picture' is what the alpha of its colour picture says (Opaque also when it has none), and corrects a BLEND: exporters write it for
    // everything that has an alpha channel, leaves above all, whose picture is a cut-out. Blended, the leaves at the back of a tree show
    // through the ones in front. So a solid material with a cut-out picture is a cut-out, and one with nothing see-through is solid.
    RenderState ImportedRenderState(const std::string& alphaMode, float opacity, bool twoSided, RHI::TextureAlpha picture = RHI::TextureAlpha::Unknown);
}
