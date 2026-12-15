#pragma once
#include <cstdint>
#include <string>

namespace DXEngine
{
    // How ModelLoader reads one file. The defaults are what the engine wants from any model; the per-model choices a user makes
    // (unit, up axis, texture size) come from ModelImportSettings (ModelImportSettings::ToLoadOptions).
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
        bool fixInfacingNormals = true;
        bool limitBoneWeights = true;          // to 4 per vertex: what the skinning shader reads
        bool optimizeMeshes = true;            // assimp merges small meshes, meshoptimizer reorders for the GPU cache

        // ---- what is read
        bool loadAnimations = true;
        bool loadMaterials = true;
        bool loadTextures = true;

        // ---- scale, orientation, textures
        bool     useFileUnit = true;           // assimp converts the file's own unit to metres (FBX in cm: x0.01; glTF is metres)
        float    globalScale = 1.0f;           // then the whole model is scaled by this (on its root node)
        bool     zUp = false;                  // the file is Z-up: turned so that its up is the engine's +Y
        uint32_t maxTextureSize = 0;           // a larger texture is halved until it fits; 0 = as in the file
        // ---- levels of detail
        uint32_t lodLevels = 4;                // coarser levels made for each mesh at most; 0 = none
        float    lodReduction = 0.5f;          // each level aims at this share of the triangles of the one before

        // Every field, so that two loads with different options never share a cached result.
        std::string Key() const
        {
            std::string key;
            for (bool flag : { makeLeftHanded, triangulate, generateNormals, generateTangents, flipUVs, joinIdenticalVertices,
                               removeRedundantMaterials, fixInfacingNormals, limitBoneWeights, optimizeMeshes, loadAnimations,
                               loadMaterials, loadTextures, useFileUnit, zUp })
                key += flag ? '1' : '0';
            key += "|" + std::to_string(globalScale) + "|" + std::to_string(maxTextureSize) + "|" + std::to_string(lodLevels) + "|" + std::to_string(lodReduction);
            return key;
        }
    };
}
