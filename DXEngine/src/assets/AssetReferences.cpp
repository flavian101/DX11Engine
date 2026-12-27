#include "dxpch.h"
#include "AssetReferences.h"
#include "AssetIndex.h"
#include "AssetNames.h"
#include <array>
#include <cctype>

namespace DXEngine
{
    namespace AssetReferences
    {
        using Json::Value;

        namespace
        {
            // keys whose text is never a file, whatever it looks like
            bool NeverAFile(const std::string& path)
            {
                const std::string key = path.substr(path.rfind('/') + 1);      // (a change of a prefab's copy has a path: "scatter/items/0/name")
                return key == "name" || key == "id" || key == "parent" || key == "format" || key == "biome" || key == "shading" || key == "arriveAt" || key == "text";
            }

            using Map = std::function<std::string(const Reference&)>;

            std::string MapText(const std::string& s, const Map& map)
            {
                if (s.empty() || s.size() > 4096 || s.rfind("primitive/", 0) == 0) return s;
                std::string model;
                AssetNames::ModelPart part{};
                size_t index = 0;
                if (AssetNames::ParseModelPart(s, model, part, index))
                {
                    const std::string mapped = map({ model, true });
                    return mapped.empty() || mapped == model ? s : AssetNames::ModelPartName(mapped, part, index);
                }
                std::array<std::string, 6> faces;
                if (AssetNames::ParseCubeMapName(s, faces))
                {
                    bool changed = false;
                    for (std::string& face : faces)
                        if (std::string mapped = map({ face, true }); !mapped.empty() && mapped != face) { face = std::move(mapped); changed = true; }
                    return changed ? AssetNames::CubeMapName(faces) : s;
                }
                if (s.find_first_of("/\\.") == std::string::npos || s.find('\n') != std::string::npos) return s;
                const std::string mapped = map({ s, AssetNames::IsEngineName(s) });
                return mapped.empty() ? s : mapped;
            }

            // Sculpted ground: its heights live in a file of their own, named by the id only.
            void VisitGround(const Value& object, const Map& map)
            {
                if (object["source"].AsString() == "data" && object["dataId"].IsString())
                    map({ "terrains/" + object["dataId"].AsString() + ".terrain", true, true });
            }

            // A terrain made from a picture once and sculpted since still has the picture's name: nothing is read from it.
            bool IsUnused(const Value& object, const std::string& key) { return key == "heightmap" && object["source"].IsString() && object["source"].AsString() != "heightmap"; }

            // What a scene says of a prefab's copy whose file is missing is kept as text in the open editor (PrefabComponent::missing, waiting).
            bool IsKept(const Value& v, const std::string& key)
            {
                return (key == "missing" || key == "waiting") && v.IsString() && (v.AsString().starts_with('{') || v.AsString().starts_with('['));
            }

            void Visit(const Value& v, const std::string& key, const Map& map)
            {
                if (IsKept(v, key)) { if (const Json::ParseResult kept = Json::Parse(v.AsString()); kept.ok) Visit(kept.value, {}, map); return; }
                if (v.IsString()) { if (!NeverAFile(key)) MapText(v.AsString(), map); return; }
                if (v.IsArray()) { for (size_t i = 0; i < v.Size(); ++i) Visit(v.At(i), key, map); return; }
                if (!v.IsObject()) return;
                VisitGround(v, map);
                for (const std::string& k : v.Keys())
                    if (k != "dataId" && !IsUnused(v, k)) Visit(v[k], k, map);
            }

            Value Mapped(const Value& v, const std::string& key, const Map& map)
            {
                if (IsKept(v, key)) return Value(RewriteKept(v.AsString(), map));
                if (v.IsString()) return NeverAFile(key) ? v : Value(MapText(v.AsString(), map));
                if (v.IsArray())
                {
                    Value a = Value::MakeArray();
                    a.Reserve(v.Size());
                    for (size_t i = 0; i < v.Size(); ++i) a.Push(Mapped(v.At(i), key, map));
                    return a;
                }
                if (!v.IsObject()) return v;
                VisitGround(v, map);
                Value o = Value::MakeObject();
                for (const std::string& k : v.Keys())
                    o.Set(k, k == "dataId" || IsUnused(v, k) ? v[k] : Mapped(v[k], k, map));
                return o;
            }
        }

        void ForEach(const Value& document, const std::function<void(const Reference&)>& visit)
        {
            Visit(document, {}, [&](const Reference& r) { visit(r); return r.file; });
        }

        Value Rewrite(const Value& document, const Map& map) { return Mapped(document, {}, map); }

        std::string RewriteKept(const std::string& text, const Map& map)
        {
            const Json::ParseResult kept = text.empty() ? Json::ParseResult{} : Json::Parse(text);
            if (!kept.ok) return text;
            bool changed = false;
            const Value now = Mapped(kept.value, {}, [&](const Reference& r) { std::string name = map(r); changed = changed || (!name.empty() && name != r.file); return name; });
            return changed ? now.Dump(0) : text;
        }

        bool LooksLikeAsset(const std::string& name)
        {
            const size_t slash = name.find_last_of("/\\");
            const std::string file = slash == std::string::npos ? name : name.substr(slash + 1);
            const size_t dot = file.rfind('.');
            if (dot == std::string::npos || dot == 0) return false;
            const Assets::AssetKind kind = Assets::ClassifyFile(file);
            if (kind != Assets::AssetKind::Other && kind != Assets::AssetKind::Shader) return true;
            std::string extension = file.substr(dot);
            for (char& c : extension) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            for (const char* known : { ".dxgraph", ".dxrock", ".dxfoliage", ".dxscatter", ".terrain", ".r16", ".raw", ".dds", ".tif", ".tiff", ".wav", ".mp3", ".ogg", ".flac" })
                if (extension == known) return true;
            return false;
        }
    }
}
