#include "dxpch.h"
#include "GltfNotes.h"
#include "serialization/Json.h"
#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>

namespace DXEngine
{
    std::vector<GltfMaterialNotes> ParseGltfNotes(const std::string& json)
    {
        std::vector<GltfMaterialNotes> notes;
        const Json::ParseResult parsed = Json::Parse(json);
        if (!parsed.ok) return notes;
        const Json::Value& materials = parsed.value["materials"];
        for (size_t i = 0; i < materials.Size(); ++i)
        {
            const Json::Value& m = materials.At(i);
            GltfMaterialNotes n;
            n.name = m["name"].AsString();
            const Json::Value& specular = m["extensions"]["KHR_materials_specular"];
            n.noReflection = specular["specularFactor"].IsNumber() && specular["specularFactor"].AsFloat(1.0f) <= 0.0f;

            const Json::Value& extensions = m["extensions"];
            const Json::Value& through = extensions["KHR_materials_diffuse_transmission"];
            n.lightThrough = std::clamp(through["diffuseTransmissionFactor"].AsFloat(0.0f), 0.0f, 1.0f);
            if (through["diffuseTransmissionColorFactor"].Size() == 3)
                for (size_t k = 0; k < 3; ++k) n.throughColor[k] = std::clamp(through["diffuseTransmissionColorFactor"].At(k).AsFloat(1.0f), 0.0f, 1.0f);

            const Json::Value& sheet = m["extras"]["flipbook"];
            if (sheet.IsObject())
            {
                n.columns = std::clamp(sheet["columns"].AsInt(1), 1, 256);
                n.rows = std::clamp(sheet["rows"].AsInt(1), 1, 256);
                n.frames = std::clamp(sheet["frames"].AsInt(n.columns * n.rows), 1, n.columns * n.rows);
                n.fps = std::clamp(sheet["fps"].AsFloat(12.0f), 0.0f, 240.0f);
            }

            // ---- where the pictures lie: the engine has one place for all of them, and one set of texture coordinates
            const Json::Value& pbr = m["pbrMetallicRoughness"];
            const struct { const char* name; const Json::Value& picture; } pictures[] = {
                { "colour", pbr["baseColorTexture"] }, { "normal", m["normalTexture"] }, { "metallic / roughness", pbr["metallicRoughnessTexture"] },
                { "occlusion", m["occlusionTexture"] }, { "glow", m["emissiveTexture"] } };
            bool placed = false;
            std::string elsewhere, secondSet;
            const auto add = [](std::string& list, const char* what) { list += (list.empty() ? "" : ", ") + std::string(what); };
            for (const auto& [name, picture] : pictures)
            {
                if (!picture.IsObject()) continue;
                const Json::Value& moved = picture["extensions"]["KHR_texture_transform"];
                float tile[2] = { 1.0f, 1.0f }, offset[2] = { 0.0f, 0.0f };
                for (size_t k = 0; k < 2; ++k)
                {
                    if (moved["scale"].Size() == 2)  tile[k] = moved["scale"].At(k).AsFloat(1.0f);
                    if (moved["offset"].Size() == 2) offset[k] = moved["offset"].At(k).AsFloat(0.0f);
                }
                if (!placed) { std::copy(tile, tile + 2, n.tile); std::copy(offset, offset + 2, n.offset); placed = true; }
                else if (!std::equal(tile, tile + 2, n.tile) || !std::equal(offset, offset + 2, n.offset)) add(elsewhere, name);
                if (moved["rotation"].AsFloat(0.0f) != 0.0f) n.left.push_back("the " + std::string(name) + " picture is turned in the file: it is not turned here");
                if (picture["texCoord"].AsInt(0) != 0 || moved["texCoord"].AsInt(0) != 0) add(secondSet, name);
            }
            if (!elsewhere.empty()) n.left.push_back("tiled differently from its first picture in the file, but alike here: " + elsewhere);
            if (!secondSet.empty()) n.left.push_back("made for the second set of texture coordinates, but shown with the first: " + secondSet);

            // ---- layers the engine does not have
            const Json::Value &coat = extensions["KHR_materials_clearcoat"], &sheen = extensions["KHR_materials_sheen"];
            if (coat["clearcoatTexture"].IsObject() || coat["clearcoatRoughnessTexture"].IsObject() || coat["clearcoatNormalTexture"].IsObject())
                n.left.push_back("the pictures of its clear coat are not used: the coat is the same all over");
            if (specular["specularTexture"].IsObject() || specular["specularColorTexture"].IsObject())
                n.left.push_back("the pictures of its reflectance are not used: it reflects the same all over");
            bool velvet = false;
            for (size_t k = 0; k < sheen["sheenColorFactor"].Size(); ++k) velvet |= sheen["sheenColorFactor"].At(k).AsFloat(0.0f) > 0.0f;
            std::string unknown;
            if (velvet) add(unknown, "sheen (velvet)");
            if (extensions["KHR_materials_iridescence"]["iridescenceFactor"].AsFloat(0.0f) > 0.0f) add(unknown, "iridescence");
            if (extensions["KHR_materials_anisotropy"]["anisotropyStrength"].AsFloat(0.0f) != 0.0f) add(unknown, "anisotropy (brushed metal)");
            if (extensions["KHR_materials_dispersion"]["dispersion"].AsFloat(0.0f) > 0.0f) add(unknown, "dispersion");
            if (!unknown.empty()) n.left.push_back("the engine's materials do not have: " + unknown);
            notes.push_back(std::move(n));
        }
        return notes;
    }

    std::vector<GltfLightNotes> ParseGltfLights(const std::string& json)
    {
        std::vector<GltfLightNotes> lights;
        if (json.find("\"KHR_lights_punctual\"") == std::string::npos) return lights;
        const Json::ParseResult parsed = Json::Parse(json);
        if (!parsed.ok) return lights;
        const Json::Value& list = parsed.value["extensions"]["KHR_lights_punctual"]["lights"];
        for (size_t i = 0; i < list.Size(); ++i)
        {
            const Json::Value &from = list.At(i), &spot = from["spot"];
            GltfLightNotes light;
            light.type = from["type"].AsString();
            if (from["color"].Size() == 3) for (size_t k = 0; k < 3; ++k) light.color[k] = from["color"].At(k).AsFloat(1.0f);
            light.intensity = from["intensity"].AsFloat(1.0f);
            light.range = from["range"].AsFloat(0.0f);
            light.innerAngle = spot["innerConeAngle"].AsFloat(light.innerAngle);
            light.outerAngle = spot["outerConeAngle"].AsFloat(light.outerAngle);
            lights.push_back(std::move(light));
        }
        return lights;
    }

    std::vector<GltfEffectNotes> ParseGltfEffects(const std::string& json, std::vector<std::string>* problems)
    {
        std::vector<GltfEffectNotes> effects;
        if (json.find("\"particles\"") == std::string::npos) return effects;      // (nearly every file)
        const Json::ParseResult parsed = Json::Parse(json);
        if (!parsed.ok) return effects;
        const Json::Value& nodes = parsed.value["nodes"];
        for (size_t i = 0; i < nodes.Size(); ++i)
        {
            const Json::Value& particles = nodes.At(i)["extras"]["particles"];
            const std::string name = nodes.At(i)["name"].AsString();
            if (particles.IsObject()) { effects.push_back({ name, particles.Dump(0) }); continue; }
            if (!particles.IsString()) continue;
            if (const Json::ParseResult text = Json::Parse(particles.AsString()); text.ok && text.value.IsObject()) effects.push_back({ name, particles.AsString() });
            else if (problems) problems->push_back("The particles of '" + name + "' can not be read: they are left out");
        }
        return effects;
    }

    bool ParseGltfFiles(const std::string& json, std::vector<std::string>& uris)
    {
        const Json::ParseResult parsed = Json::Parse(json);
        if (!parsed.ok || !parsed.value["asset"].IsObject()) return false;
        const auto note = [&](const Json::Value& thing) { if (const std::string uri = thing["uri"].AsString(); !uri.empty() && uri.rfind("data:", 0) != 0) uris.push_back(uri); };
        for (const char* list : { "buffers", "images", "shaders" })            // (glTF 1 has objects where glTF 2 has lists, and shaders)
        {
            const Json::Value& things = parsed.value[list];
            if (things.IsObject()) for (const std::string& key : things.Keys()) note(things[key]);
            else for (size_t i = 0; i < things.Size(); ++i) note(things.At(i));
        }
        for (const GltfEffectNotes& effect : ParseGltfEffects(json))
            if (const std::string picture = Json::Parse(effect.particles).value["render"]["texture"].AsString(); !picture.empty() && std::find(uris.begin(), uris.end(), picture) == uris.end())
                uris.push_back(picture);
        return true;
    }

    std::string GltfUnreadable(const std::string& json)
    {
        const Json::ParseResult parsed = Json::Parse(json);
        if (!parsed.ok) return {};
        const Json::Value& required = parsed.value["extensionsRequired"];
        for (size_t i = 0; i < required.Size(); ++i)
        {
            const std::string& name = required.At(i).AsString();
            if (name == "KHR_draco_mesh_compression") return "its meshes are compressed with Draco, which can not be read. Export it again without compression";
            if (name == "EXT_meshopt_compression" || name == "KHR_meshopt_compression") return "its meshes are compressed with meshopt, which can not be read. Export it again without compression";
            if (name == "KHR_mesh_quantization") return "its meshes are quantized (KHR_mesh_quantization, as gltfpack makes them), which can not be read. Export it again without (gltfpack -noq)";
        }
        return {};
    }

    std::vector<GltfMaterialNotes> ReadGltfNotes(const std::string& file) { return ParseGltfNotes(ReadGltfJson(file)); }

    std::string ReadGltfJson(const std::filesystem::path& file)
    {
        const std::u8string extension = file.extension().u8string();
        std::string kind(extension.begin(), extension.end());
        std::transform(kind.begin(), kind.end(), kind.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        if (kind != ".glb" && kind != ".gltf") return {};

        std::ifstream in(file, std::ios::binary | std::ios::ate);
        if (!in) return {};
        uint64_t size = static_cast<uint64_t>(in.tellg());
        in.seekg(0);
        if (kind == ".glb")                                     // "glTF", version, length; then the JSON: its size, "JSON"
        {
            uint32_t head[5] = {};
            if (size < sizeof(head) || !in.read(reinterpret_cast<char*>(head), sizeof(head))) return {};
            if (std::memcmp(&head[0], "glTF", 4) != 0 || std::memcmp(&head[4], "JSON", 4) != 0 || head[3] > size - sizeof(head)) return {};
            size = head[3];
        }
        if (size > 64ull * 1024 * 1024) return {};              // (a .gltf with its pictures written into the text)
        std::string text(static_cast<size_t>(size), '\0');
        if (!in.read(text.data(), static_cast<std::streamsize>(text.size()))) return {};
        return text;
    }

    const GltfMaterialNotes* FindGltfNotes(const std::vector<GltfMaterialNotes>& notes, size_t index, const std::string& name)
    {
        if (index < notes.size() && notes[index].name == name) return &notes[index];
        for (const GltfMaterialNotes& n : notes) if (!name.empty() && n.name == name) return &n;
        return nullptr;
    }
}
