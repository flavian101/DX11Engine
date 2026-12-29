#include "dxpch.h"
#include "MaterialFields.h"
#include <cstddef>
#include <cstring>

namespace DXEngine
{
    namespace MaterialFields
    {
        namespace
        {
            // The order is the order in the struct (and so in the constant buffer). The names are the keys SceneSerializer writes.
#define DX_FIELD(key, member, floats) { key, static_cast<uint32_t>(offsetof(MaterialProperties, member)), floats }
            const std::vector<MaterialFieldInfo> kFields = {
                DX_FIELD("diffuse",           diffuseColor,      4),
                DX_FIELD("specular",          specularColor,     4),
                DX_FIELD("emissive",          emissiveColor,     4),
                DX_FIELD("shininess",         shininess,         1),
                DX_FIELD("metallic",          metallic,          1),
                DX_FIELD("roughness",         roughness,         1),
                DX_FIELD("alpha",             alpha,             1),
                DX_FIELD("normalScale",       normalScale,       1),
                DX_FIELD("heightScale",       heightScale,       1),
                DX_FIELD("occlusionStrength", occlusionStrength, 1),
                DX_FIELD("emissiveIntensity", emissiveIntensity, 1),
                DX_FIELD("textureScale",      textureScale,      2),
                DX_FIELD("textureOffset",     textureOffset,     2),
                DX_FIELD("detailScale",       detailScale,       2),
                DX_FIELD("detailOffset",      detailOffset,      2),
                DX_FIELD("dataChannels",      dataChannels,      4),
                DX_FIELD("terrainTileA",      terrainTileA,      4),
                DX_FIELD("terrainTileB",      terrainTileB,      4),
                DX_FIELD("terrainColor0",     terrainColor[0],   4),
                DX_FIELD("terrainColor1",     terrainColor[1],   4),
                DX_FIELD("terrainColor2",     terrainColor[2],   4),
                DX_FIELD("terrainColor3",     terrainColor[3],   4),
                DX_FIELD("terrainColor4",     terrainColor[4],   4),
                DX_FIELD("terrainColor5",     terrainColor[5],   4),
                DX_FIELD("terrainColor6",     terrainColor[6],   4),
                DX_FIELD("terrainColor7",     terrainColor[7],   4),
                DX_FIELD("terrainLayers",     terrainLayers,     4),
                DX_FIELD("specularLevel",      specularLevel,      1),
                DX_FIELD("clearCoat",          clearCoat,          1),
                DX_FIELD("clearCoatRoughness", clearCoatRoughness, 1),
                DX_FIELD("lightThrough",       lightThrough,       1),
                DX_FIELD("throughColor",       throughColor,       4),
                DX_FIELD("transmission",       transmission,       1),
                DX_FIELD("refraction",         refraction,         1),
                DX_FIELD("thickness",          thickness,          1),
                DX_FIELD("absorbDistance",     absorbDistance,     1),
                DX_FIELD("absorbColor",        absorbColor,        4),
                DX_FIELD("packedChannels",     packedChannels,     4),
                DX_FIELD("flipbook",           flipbook,           4),
            };
#undef DX_FIELD

            const float* At(const MaterialProperties& p, const MaterialFieldInfo& f)
            {
                return reinterpret_cast<const float*>(reinterpret_cast<const unsigned char*>(&p) + f.offset);
            }
            float* At(MaterialProperties& p, const MaterialFieldInfo& f)
            {
                return reinterpret_cast<float*>(reinterpret_cast<unsigned char*>(&p) + f.offset);
            }
        }

        const std::vector<MaterialFieldInfo>& All() { return kFields; }

        bool Differs(const MaterialFieldInfo& field, const MaterialProperties& a, const MaterialProperties& b)
        {
            return std::memcmp(At(a, field), At(b, field), field.count * sizeof(float)) != 0;
        }

        void Read(const MaterialFieldInfo& field, const MaterialProperties& from, float* out)
        {
            std::memcpy(out, At(from, field), field.count * sizeof(float));
        }

        void Write(const MaterialFieldInfo& field, MaterialProperties& to, const float* in)
        {
            std::memcpy(At(to, field), in, field.count * sizeof(float));
        }
    }
}
