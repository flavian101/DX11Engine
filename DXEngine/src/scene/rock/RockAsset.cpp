#include "dxpch.h"
#include "scene/rock/RockAsset.h"
#include "scene/rock/RockJson.h"
#include "scene/ComponentSerialization.h"
#include "scene/SceneSerializer.h"
#include "scene/foliage/FoliageModels.h"
#include "resources/mesh/Mesh.h"
#include "resources/mesh/MeshResource.h"
#include "serialization/Json.h"
#include <algorithm>
#include <cctype>
#include <cmath>

namespace DXEngine::RockAsset
{
    using namespace DirectX;
    using Json::Value;

    bool IsRockFile(const std::string& name)
    {
        const std::string ext = kExtension;
        if (name.size() < ext.size()) return false;
        for (size_t i = 0; i < ext.size(); ++i)
            if (std::tolower(static_cast<unsigned char>(name[name.size() - ext.size() + i])) != ext[i]) return false;
        return true;
    }

    std::string ToText(const RockComponent& rock)
    {
        Value doc = Value::MakeObject();
        doc.Set("format", kFormat).Set("version", kVersion).Set("rock", RockJson::ToJson(rock));
        return doc.Dump(2) + "\n";
    }

    Read FromText(const std::string& text, const std::string& fileName)
    {
        Read in;
        const Json::ParseResult parsed = Json::Parse(text);
        const std::string what = fileName.empty() ? std::string("the rock file") : "'" + fileName + "'";
        if (!parsed.ok) { in.error = what + " is not valid: " + parsed.error; return in; }
        const Value& root = parsed.value;
        if (!root.IsObject() || root["format"].AsString() != kFormat) { in.error = what + " is not a rock file"; return in; }
        const int version = root["version"].AsInt(0);
        if (version < 1 || version > kVersion)
        {
            in.error = what + (version < 1 ? std::string(" has no valid version") : " was made by a newer version of the engine");
            return in;
        }
        if (!root["rock"].IsObject()) { in.error = what + " has no rock"; return in; }
        std::string warning;
        in.rock = RockJson::FromJson(root["rock"], &warning);
        if (!warning.empty()) in.warnings.push_back(what + ": " + warning);
        in.ok = true;
        return in;
    }

    Read Load(IAssetBridge& bridge, const std::string& name)
    {
        std::string text;
        if (!bridge.ReadProjectFile(name, text))
        {
            Read none;
            none.error = "the rock file '" + name + "' was not found";
            return none;
        }
        return FromText(text, name);
    }

    namespace
    {
        // What one file gave, kept for the rest of the load.
        struct Resolved
        {
            std::shared_ptr<const RockComponent> rock;      // null: missing or not a rock
            std::string error;
            std::shared_ptr<const FoliageModel> model;      // made when a foliage type first asks
            bool modelTried = false;
        };

        Resolved& ResolvedOf(ComponentLoadContext& ctx, const std::string& name)
        {
            std::shared_ptr<const void>& cached = ctx.assets[std::string(kExtension) + ":" + name];
            if (!cached)
            {
                auto resolved = std::make_shared<Resolved>();
                Read read = Load(ctx.bridge, name);
                if (read.ok)
                {
                    for (const std::string& w : read.warnings) ctx.Warn(w);
                    resolved->rock = std::make_shared<RockComponent>(std::move(read.rock));
                }
                else resolved->error = read.error;
                cached = std::move(resolved);
            }
            // (the cache holds only what this file made: the cast is the one it was stored as)
            return *const_cast<Resolved*>(static_cast<const Resolved*>(cached.get()));
        }
    }

    std::shared_ptr<const RockComponent> Resolve(ComponentLoadContext& ctx, const std::string& name, std::string& error)
    {
        const Resolved& resolved = ResolvedOf(ctx, name);
        error = resolved.error;
        return resolved.rock;
    }

    std::shared_ptr<const FoliageModel> FoliageModelOf(const RockComponent& rock, const std::shared_ptr<RHI::IGraphicsDevice>& device)
    {
        RockShape shape = rock.shape;
        RockLook look = rock.look;
        Rocks::Sanitize(shape);
        Rocks::Sanitize(look);
        const std::shared_ptr<RockSurface> base = Rocks::Base(shape);
        std::shared_ptr<RockSurface> surface = rock.sculpt.Empty() ? base : Rocks::Sculpted(*base, rock.sculpt);

        // its foot at y = 0 (Rocks::Base stands it there), then sunk by a tenth of its height: on a slope the low side would show a gap
        const float tall = std::max(surface->highest.y - surface->lowest.y, 1e-4f);
        const float sink = 0.1f * tall + surface->lowest.y;
        if (std::fabs(sink) > 0.0f)
        {
            auto sunk = std::make_shared<RockSurface>(*surface);
            for (XMFLOAT3& p : sunk->positions) p.y -= sink;
            sunk->lowest.y -= sink;
            sunk->highest.y -= sink;
            surface = std::move(sunk);
        }

        auto model = std::make_shared<FoliageModel>();
        const std::shared_ptr<Mesh> mesh = Rocks::MakeMesh(*surface, look, shape, device, "Scattered rock");
        if (!mesh || !mesh->IsValid()) return nullptr;
        mesh->GenerateLods();
        model->parts.push_back(FoliagePart{ mesh, RockSystem::NewMaterial() });      // (the identity: it stands where the mesh does)
        model->height = surface->highest.y;
        model->stand._42 = -sink;
        for (const XMFLOAT3& p : surface->positions)
            model->radius = std::max(model->radius, std::sqrt(p.x * p.x + p.y * p.y + p.z * p.z));
        IndexMaterials(*model);
        return model;
    }

    std::shared_ptr<const FoliageModel> ResolveFoliageModel(ComponentLoadContext& ctx, const std::string& name, std::string& error)
    {
        Resolved& resolved = ResolvedOf(ctx, name);
        error = resolved.error;
        if (!resolved.rock) return nullptr;
        if (!resolved.modelTried)
        {
            resolved.modelTried = true;
            resolved.model = FoliageModelOf(*resolved.rock, ctx.bridge.Device());
            if (!resolved.model) resolved.error = "the rock in '" + name + "' made no mesh";
        }
        error = resolved.error;
        return resolved.model;
    }
}
