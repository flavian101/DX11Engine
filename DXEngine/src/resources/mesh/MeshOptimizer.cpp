// (no dxpch.h on purpose: this file needs nothing from the engine, so it also builds in the GPU-free tests)
#include "MeshOptimizer.h"
#include <meshoptimizer.h>
#include <algorithm>

namespace DXEngine::MeshOpt
{
    namespace
    {
        bool ValidTriangles(const uint32_t* indices, size_t indexCount, size_t vertexCount)
        {
            if (!indices || indexCount < 3 || indexCount % 3 != 0 || vertexCount == 0)
                return false;
            return std::all_of(indices, indices + indexCount, [vertexCount](uint32_t i) { return i < vertexCount; });
        }
    }

    bool OptimizeVertexCache(uint32_t* indices, size_t indexCount, size_t vertexCount)
    {
        if (!ValidTriangles(indices, indexCount, vertexCount))
            return false;
        // the library writes a new buffer: it does not promise to work in place
        std::vector<uint32_t> result(indexCount);
        meshopt_optimizeVertexCache(result.data(), indices, indexCount, vertexCount);
        std::copy(result.begin(), result.end(), indices);
        return true;
    }

    size_t BuildVertexFetchRemap(uint32_t* indices, size_t indexCount, size_t vertexCount, std::vector<uint32_t>& remap)
    {
        remap.clear();
        if (!ValidTriangles(indices, indexCount, vertexCount))
            return 0;
        remap.resize(vertexCount);
        const size_t unique = meshopt_optimizeVertexFetchRemap(remap.data(), indices, indexCount, vertexCount);
        std::vector<uint32_t> result(indexCount);
        meshopt_remapIndexBuffer(result.data(), indices, indexCount, remap.data());
        std::copy(result.begin(), result.end(), indices);
        return unique;
    }

    float AverageCacheMissRatio(const uint32_t* indices, size_t indexCount, size_t vertexCount, unsigned cacheSize)
    {
        if (!ValidTriangles(indices, indexCount, vertexCount))
            return 0.0f;
        return meshopt_analyzeVertexCache(indices, indexCount, vertexCount, cacheSize, 0, 0).acmr;
    }
}

namespace DXEngine::MeshOpt
{
    SimplifyResult Simplify(const uint32_t* indices, size_t indexCount, const float* positions, size_t vertexCount, size_t stride,
                            size_t targetIndexCount, float maxError, const float* normals, size_t normalStride, const uint8_t* locked, bool prune, float normalWeight)
    {
        SimplifyResult result;
        if (!positions || stride < sizeof(float) * 3 || !ValidTriangles(indices, indexCount, vertexCount))
            return result;
        targetIndexCount -= targetIndexCount % 3;

        result.indices.resize(indexCount);
        const bool withNormals = normals && normalStride >= sizeof(float) * 3;
        const float weights[3] = { normalWeight, normalWeight, normalWeight };
        // Prune: separate small pieces may go (otherwise a model of many planks cannot get much coarser)
        const size_t count = meshopt_simplifyWithAttributes(result.indices.data(), indices, indexCount, positions, vertexCount, stride,
                                                            withNormals ? normals : nullptr, withNormals ? normalStride : 0,
                                                            withNormals ? weights : nullptr, withNormals ? 3 : 0,
                                                            reinterpret_cast<const unsigned char*>(locked), targetIndexCount, maxError,
                                                            prune ? meshopt_SimplifyPrune : 0, &result.error);
        if (count == 0 || count >= indexCount)
        {
            result.indices.clear();
            result.error = 0.0f;
            return result;
        }
        result.indices.resize(count);
        OptimizeVertexCache(result.indices.data(), count, vertexCount);
        return result;
    }

    float SimplifyScale(const float* positions, size_t vertexCount, size_t stride)
    {
        if (!positions || vertexCount == 0 || stride < sizeof(float) * 3) return 0.0f;
        return meshopt_simplifyScale(positions, vertexCount, stride);
    }
}
