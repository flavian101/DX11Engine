#include "dxpch.h"
#include "ModelImporter.h"
#include "assets/AssetCatalog.h"
#include "ModelAsset.h"
#include <algorithm>
#include <chrono>
#include <filesystem>
#include <utility>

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

        // It is on its way already: that one is used. Taken out of the queue when nobody has started on it (this thread is as good), else
        // waited for. Whoever asked for it hears of it all the same.
        bool asked = false, askedReload = false;
        if (m_Queue && !reload)
        {
            asked = m_Queue->GiveBack(path, askedReload);
            Collect();
            const std::string key = Assets::NormalizePath(path);
            for (auto it = m_Arrived.rbegin(); it != m_Arrived.rend(); ++it)
            {
                if (Assets::NormalizePath(it->loaded.path) != key) continue;
                if (it->finished && it->loaded.asset) break;                  // (it was in the library, and somebody unloaded it since)
                Finish(library, log, *it);
                result.model = library.Find(path);
                result.message = it->message;
                return result;
            }
        }

        Arrival arrival = ReadNow(path, reload || askedReload);
        Finish(library, log, arrival);
        if (arrival.loaded.asset) result.model = library.Find(path);
        result.message = arrival.message;
        if (asked) m_Arrived.push_back(std::move(arrival));
        return result;
    }

    ModelImporter::Arrival ModelImporter::ReadNow(const std::string& path, bool reload)
    {
        Arrival arrival;
        arrival.loaded.path = path;
        arrival.loaded.reload = reload;
        if (!m_Load) { arrival.loaded.error = "no importer is set up"; return arrival; }
        const auto start = std::chrono::steady_clock::now();
        arrival.loaded.asset = m_Load(path, reload, arrival.loaded.error);
        arrival.loaded.ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        return arrival;
    }

    void ModelImporter::LoadInBackground(std::vector<LoadFunction> readers)
    {
        m_Queue.reset();
        m_Arrived.clear();
        if (!readers.empty()) m_Queue = std::make_unique<ModelLoadQueue>(std::move(readers));
    }

    void ModelImporter::Ask(const std::string& path, bool reload, bool whenIdle)
    {
        if (m_Queue) m_Queue->Ask(path, reload, whenIdle);
    }

    void ModelImporter::Collect()
    {
        Arrival arrival;
        while (m_Queue && m_Queue->Take(arrival.loaded)) m_Arrived.push_back(std::exchange(arrival, {}));
    }

    bool ModelImporter::IsOnItsWay(const std::string& path) const
    {
        const std::string key = Assets::NormalizePath(path);
        return (m_Queue && m_Queue->Has(path)) ||
               std::any_of(m_Arrived.begin(), m_Arrived.end(), [&](const Arrival& a) { return Assets::NormalizePath(a.loaded.path) == key; });
    }

    bool ModelImporter::NextArrival(Arrival& out)
    {
        Collect();
        if (m_Arrived.empty()) return false;
        out = std::move(m_Arrived.front());
        m_Arrived.pop_front();
        return true;
    }

    void ModelImporter::Finish(ModelLibrary& library, Assets::ImportLog& log, Arrival& arrival)
    {
        if (arrival.finished) return;
        arrival.finished = true;
        const std::string& path = arrival.loaded.path;
        const std::string name = std::filesystem::path(path).filename().string();
        const std::shared_ptr<ModelAsset>& asset = arrival.loaded.asset;
        const double ms = arrival.loaded.ms;
        if (const ImportedModel* known = library.Find(path)) arrival.before = known->asset;

        if (!asset)
        {
            arrival.message = "Could not import " + name + (arrival.loaded.error.empty() ? "" : ": " + arrival.loaded.error);
            log.Error(arrival.message);
            return;
        }
        library.Add(path, asset, ms);

        std::string summary = std::string(arrival.loaded.reload ? "Reimported " : "Imported ") + name + ": " +
            std::to_string(asset->meshes.size()) + " meshes, " + std::to_string(asset->GetTotalTriangleCount()) + " triangles, " +
            std::to_string(asset->materials.size()) + " materials";
        if (asset->IsSkinned())
            summary += ", " + std::to_string(asset->clips.size()) + " animations";
        if (!asset->lights.empty())
            summary += ", " + std::to_string(asset->lights.size()) + (asset->lights.size() == 1 ? " light" : " lights");
        if (!asset->effects.empty())
            summary += ", " + std::to_string(asset->effects.size()) + (asset->effects.size() == 1 ? " effect" : " effects");
        if (const size_t solid = asset->GetSolidCount())
            summary += ", " + std::to_string(solid) + (solid == 1 ? " collision shape" : " collision shapes");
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
        arrival.message = summary + time;
        log.Info(arrival.message);
        for (const std::string& w : asset->warnings)
            log.Warning(name + ": " + w);
        if (!asset->warnings.empty())
            arrival.message += " (" + std::to_string(asset->warnings.size()) + " warnings)";
    }
}
