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
            const Json::Value& moved = m["pbrMetallicRoughness"]["baseColorTexture"]["extensions"]["KHR_texture_transform"];
            for (size_t k = 0; k < 2; ++k)
            {
                if (moved["scale"].Size() == 2)  n.tile[k] = moved["scale"].At(k).AsFloat(1.0f);
                if (moved["offset"].Size() == 2) n.offset[k] = moved["offset"].At(k).AsFloat(0.0f);
            }
            notes.push_back(std::move(n));
        }
        return notes;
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
        return true;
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
