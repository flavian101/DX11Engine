#include "dxpch.h"
#include "ModelImporter.h"
#include "assets/AssetCatalog.h"
#include "ModelAsset.h"
#include <algorithm>
#include <chrono>
#include <filesystem>

namespace DXEngine
{
    std::string ModelImporter::FormatSize(float x, float y, float z)
    {
        // metres with three significant figures, or centimetres for something under a metre
        auto one = [](float v) {
            char text[32];
            if (v >= 100.0f)     snprintf(text, sizeof(text), "%.0f", v);
            else if (v >= 10.0f) snprintf(text, sizeof(text), "%.1f", v);
            else                 snprintf(text, sizeof(text), "%.2f", v);
            return std::string(text);
        };
        const float largest = std::max({ x, y, z });
        if (largest > 0.0f && largest < 1.0f)
        {
            char text[64];
            snprintf(text, sizeof(text), "%.1f x %.1f x %.1f cm", x * 100.0f, y * 100.0f, z * 100.0f);
            return text;
        }
        return one(x) + " x " + one(y) + " x " + one(z) + " m";
    }

    ModelImporter::Result ModelImporter::Import(ModelLibrary& library, Assets::ImportLog& log, const std::string& path, bool reload)
    {
        Result result;
        const std::string name = std::filesystem::path(path).filename().string();

        if (!reload)
        {
            if (const ImportedModel* known = library.Find(path))
            {
                result.model = known;
                result.wasAlreadyImported = true;
                result.message = name + " is already imported";
                return result;
            }
        }

        if (!m_Load)
        {
            result.message = "Cannot import " + name + ": no importer is set up";
            log.Error(result.message);
            return result;
        }

        const auto start = std::chrono::steady_clock::now();
        std::string error;
        std::shared_ptr<ModelAsset> asset = m_Load(path, reload, error);
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();

        if (!asset)
        {
            result.message = "Could not import " + name + (error.empty() ? "" : ": " + error);
            log.Error(result.message);
            return result;
        }

        const ImportedModel& entry = library.Add(path, asset, ms);
        result.model = &entry;

        std::string summary = std::string(reload ? "Reimported " : "Imported ") + name + ": " +
            std::to_string(asset->meshes.size()) + " meshes, " + std::to_string(asset->GetTotalTriangleCount()) + " triangles, " +
            std::to_string(asset->materials.size()) + " materials";
        if (asset->IsSkinned())
            summary += ", " + std::to_string(asset->clips.size()) + " animations";
        DirectX::XMFLOAT3 lo, hi;                              // the size: a model at the wrong scale shows at once
        if (asset->ComputeBounds(lo, hi))
            summary += ", " + FormatSize(hi.x - lo.x, hi.y - lo.y, hi.z - lo.z);
        char time[224];
        const ModelAsset::LoadTimes& t = asset->loadTimes;
        if (t.cooked)                                          // ready since an earlier import (ModelCache)
            snprintf(time, sizeof(time), " in %.0f ms (kept ready: read %.0f, %u textures %.0f)", ms, t.read * 1000.0, t.textureCount, t.textures * 1000.0);
        else if (t.total > 0.0)                                // where the time went: reading, textures, building
            snprintf(time, sizeof(time), " in %.0f ms (read %.0f, %u textures %.0f, build %.0f, of it levels of detail for %u meshes %.0f)",
                     ms, t.read * 1000.0, t.textureCount, t.textures * 1000.0, t.build * 1000.0, t.lodMeshes, t.lods * 1000.0);
        else
            snprintf(time, sizeof(time), " in %.0f ms", ms);
        result.message = summary + time;
        log.Info(result.message);
        for (const std::string& w : asset->warnings)
            log.Warning(name + ": " + w);
        if (!asset->warnings.empty())
            result.message += " (" + std::to_string(asset->warnings.size()) + " warnings)";
        return result;
    }
}
