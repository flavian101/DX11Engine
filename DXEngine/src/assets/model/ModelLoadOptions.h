#pragma once
#include <cstdint>
#include <string>

namespace DXEngine
{
    // How ModelLoader reads one file. The defaults are what the engine wants from any model; the per-model choices a user makes
    // (unit, up axis, texture size) come from ModelImportSettings (ModelImportSettings::ToLoadOptions).
    // The colours painted on a file's vertices tint its surface: glTF says so, and in a file without a colour picture they are all the colour
    // there is. Other files keep data for a shader of their own in them (how far a leaf sways): there they are only read when asked for.
    enum class VertexColorUse { Auto, On, Off };

    struct ModelLoadOptions
    {
        // ---- what assimp does to the file
        bool makeLeftHanded = true;            // the engine is left-handed (D3D)
        bool triangulate = true;
        bool generateNormals = true;           // only where the file has none
        bool generateTangents = true;
        bool flipUVs = false;
        bool joinIdenticalVertices = true;
        bool removeRedundantMaterials = true;
        bool fixInfacingNormals = true;        // a guess, for files whose surfaces are inside out. Never for a glTF: it says which side is which
        bool limitBoneWeights = true;          // to 4 per vertex: what the skinning shader reads
        bool optimizeMeshes = true;            // assimp merges small meshes, meshoptimizer reorders for the GPU cache
        bool keepParts = false;                // ... but nothing is merged: every object of the file stays one of its own

        // ---- what is read
        bool loadAnimations = true;
        bool loadMaterials = true;
        bool loadTextures = true;
        bool loadLights = true;
        float lightStrength = 1.0f;            // times what the file says (LightImport.h)
        bool loadEffects = true;               // its fires and smoke (GltfNotes.h)
        bool collisionByName = true;           // "UCX_Wall", "Wall-colonly"... are to be bumped into and not to be seen (CollisionImport.h)
        VertexColorUse vertexColors = VertexColorUse::Auto;

        // ---- scale, orientation, textures
        bool     useFileUnit = true;           // assimp converts the file's own unit to metres (FBX in cm: x0.01; glTF is metres)
        float    globalScale = 1.0f;           // then the whole model is scaled by this (on its root node)
        bool     zUp = false;                  // the file is Z-up: turned so that its up is the engine's +Y
        uint32_t maxTextureSize = 0;           // a larger texture is halved until it fits; 0 = as in the file
        // ---- levels of detail
        uint32_t lodLevels = 4;                // coarser levels made for each mesh at most; 0 = none
        bool     fileLods = true;              // "Rock_LOD0", "Rock_LOD1" of the file become the levels of one mesh (LodImport.h)
        float    lodReduction = 0.5f;          // each level aims at this share of the triangles of the one before

        // Every field, so that two loads with different options never share a cached result.
        std::string Key() const
        {
            std::string key;
            for (bool flag : { makeLeftHanded, triangulate, generateNormals, generateTangents, flipUVs, joinIdenticalVertices,
                               removeRedundantMaterials, fixInfacingNormals, limitBoneWeights, optimizeMeshes, loadAnimations,
                               loadMaterials, loadTextures, useFileUnit, zUp, keepParts, loadLights, fileLods, loadEffects, collisionByName })
                key += flag ? '1' : '0';
            key += "|" + std::to_string(globalScale) + "|" + std::to_string(maxTextureSize) + "|" + std::to_string(lodLevels) + "|" + std::to_string(lodReduction) +
                   "|" + std::to_string(lightStrength) + "|" + std::to_string(static_cast<int>(vertexColors));
            return key;
        }
    };
}
