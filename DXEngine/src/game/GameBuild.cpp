#include "dxpch.h"
#include "GameBuild.h"
#include "GameProject.h"
#include "assets/AssetNames.h"
#include "assets/AssetIndex.h"
#include "assets/model/ModelCache.h"
#include "assets/model/ModelImportSettings.h"
#include "assets/model/TextureSearch.h"
#include "resources/texture/TextureCache.h"
#include "serialization/Json.h"
#include <algorithm>
#include <array>
#include <cctype>
#include <cstdio>
#include <deque>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <unordered_map>

namespace DXEngine
{
    namespace GameBuild
    {
        namespace fs = std::filesystem;

        namespace
        {
            std::string Lower(std::string s)
            {
                for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
                return s;
            }

            std::string ExtensionOf(const fs::path& p) { return Lower(p.extension().string()); }

            // the files a model refers to are of these kinds (a model's folder may hold anything else too: it is not copied)
            bool IsDependencyKind(const fs::path& p)
            {
                static const std::set<std::string> kinds = {
                    ".png", ".jpg", ".jpeg", ".tga", ".bmp", ".dds", ".hdr", ".exr", ".tif", ".tiff", ".ktx", ".ktx2", ".webp", ".gif",
                    ".psd", ".bin", ".mtl" };
                return kinds.count(ExtensionOf(p)) != 0;
            }

            // files that name more files (scanned in turn)
            bool NamesMoreFiles(const fs::path& p)
            {
                const std::string e = ExtensionOf(p);
                return e == ".mtl" || e == ".gltf";
            }

            bool ReadBytes(const fs::path& file, std::string& bytes)
            {
                std::ifstream in(file, std::ios::binary);
                if (!in) return false;
                std::ostringstream all;
                all << in.rdbuf();
                bytes = all.str();
                return true;
            }

            std::string PercentDecoded(const std::string& s)
            {
                std::string out;
                out.reserve(s.size());
                for (size_t i = 0; i < s.size(); ++i)
                {
                    if (s[i] == '%' && i + 2 < s.size() && std::isxdigit(static_cast<unsigned char>(s[i + 1])) && std::isxdigit(static_cast<unsigned char>(s[i + 2])))
                    {
                        out += static_cast<char>(std::stoi(s.substr(i + 1, 2), nullptr, 16));
                        i += 2;
                    }
                    else
                        out += s[i];
                }
                return out;
            }

            std::string Hash8(const std::string& text)
            {
                uint64_t h = 1469598103934665603ull;                  // FNV-1a
                for (const unsigned char c : text) { h ^= c; h *= 1099511628211ull; }
                char hex[9];
                std::snprintf(hex, sizeof hex, "%08x", static_cast<unsigned>(h ^ (h >> 32)));
                return hex;
            }

            std::string SafeFolderName(const std::string& name)
            {
                std::string out;
                for (const char c : name)
                    out += (std::isalnum(static_cast<unsigned char>(c)) || c == '-' || c == '_' || c == '.') ? c : '_';
                if (out.empty() || out == "." || out == "..") out = "files";
                return out;
            }

            bool IsInside(const std::string& relative)
            {
                return !relative.empty() && !fs::path(relative).is_absolute() && relative.rfind("..", 0) != 0;
            }

            // keys whose text is never a file, whatever it looks like
            bool NeverAFile(const std::string& path)
            {
                const std::string key = path.substr(path.rfind('/') + 1);      // (a change of a prefab's copy has a path: "scatter/items/0/name")
                return key == "name" || key == "id" || key == "parent" || key == "format" || key == "biome" || key == "shading";
            }

            class Builder
            {
            public:
                Builder(const Options& options, Result& result) : m_Options(options), m_Result(result)
                {
                    m_Root = fs::absolute(options.projectRoot).lexically_normal();
                    m_Out = fs::absolute(options.output).lexically_normal();
                }

                bool Run()
                {
                    std::error_code ec;
                    if (m_Options.output.empty()) return Fail("no output folder");
                    if (fs::exists(m_Out, ec) && fs::equivalent(m_Out, m_Root, ec)) return Fail("the output folder is the project itself: choose another folder");
                    fs::create_directories(m_Out, ec);
                    if (!fs::is_directory(m_Out, ec)) return Fail("the folder '" + m_Out.generic_string() + "' cannot be made");

                    // ---- the scene, read and checked before anything is copied
                    std::string text;
                    if (!ReadBytes(m_Options.scene, text)) return Fail("the scene '" + m_Options.scene.generic_string() + "' cannot be read");
                    const Json::ParseResult parsed = Json::Parse(text);
                    if (!parsed.ok) return Fail("the scene is not valid: " + parsed.error);
                    if (!parsed.value.IsObject() || parsed.value["format"].AsString() != "dxengine.scene") return Fail("the file is not a scene");

                    // ---- the runtime
                    if (!m_Options.executable.empty())
                    {
                        if (!fs::is_regular_file(m_Options.executable, ec))
                            return Fail("Game.exe was not found at '" + m_Options.executable.generic_string() + "' (build the Game target)");
                        if (!Copy(m_Options.executable, m_Options.executable.filename().generic_string())) return Fail("Game.exe could not be copied");
                        for (const auto& entry : fs::directory_iterator(m_Options.executable.parent_path(), ec))
                            if (entry.is_regular_file(ec) && ExtensionOf(entry.path()) == ".dll")
                                Copy(entry.path(), entry.path().filename().generic_string());
                    }
                    const fs::path engine = m_Options.engineRoot.empty() ? m_Root : fs::absolute(m_Options.engineRoot).lexically_normal();
                    const fs::path shaders = m_Options.shaders.empty() ? engine / "assets" / "shaders" : m_Options.shaders;
                    if (!fs::is_directory(shaders, ec)) return Fail("the shaders were not found at '" + shaders.generic_string() + "'");
                    CopyFolder(shaders, "assets/shaders/");
                    CopyFolder(engine / "assets" / "content", "assets/content/");      // what a scene names as "engine:..." (small: the presets' textures)
                    // physics is part of Game.exe, and its license asks for its text to come along
                    const fs::path license = engine / "DXEngine" / "vendor" / "JoltPhysics" / "LICENSE";
                    if (fs::is_regular_file(license, ec)) Copy(license, "licenses/JoltPhysics.txt");

                    // ---- everything the scene names, and the scene with the names that point at the copies
                    const Json::Value rewritten = Rewrite(parsed.value, "");
                    CopyCookedTextures();
                    const std::string sceneName = "scenes/" + m_Options.scene.filename().generic_string();
                    if (!Write(sceneName, rewritten.Dump() + "\n")) return false;
                    m_Result.startScene = m_Out / sceneName;

                    GameProject project;
                    project.title = m_Options.title.empty() ? std::string("DXEngine Game") : m_Options.title;
                    project.startScene = sceneName;
                    project.antiAliasing = m_Options.antiAliasing;
                    if (!Write(GameProject::kFileName, project.ToJson())) return false;
                    return true;
                }

            private:
                bool Fail(const std::string& why) { m_Result.error = why; return false; }

                // Every file under 'from', to 'destination' + its path from there.
                void CopyFolder(const fs::path& from, const std::string& destination)
                {
                    std::error_code ec;
                    if (!fs::is_directory(from, ec)) return;
                    for (auto it = fs::recursive_directory_iterator(from, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec))
                        if (it->is_regular_file(ec))
                            Copy(it->path(), destination + it->path().lexically_relative(from).generic_string());
                }
                void Warn(const std::string& what) { m_Result.warnings.push_back(what); }

                bool Copy(const fs::path& from, const std::string& destination)
                {
                    const auto done = m_Copied.find(destination);
                    if (done != m_Copied.end()) return done->second;
                    std::error_code ec;
                    const fs::path to = m_Out / destination;
                    fs::create_directories(to.parent_path(), ec);
                    bool ok = fs::exists(to, ec) && fs::equivalent(from, to, ec);           // already the file itself
                    if (!ok)
                    {
                        ok = fs::copy_file(from, to, fs::copy_options::overwrite_existing, ec);
                        // the time of change goes along: a cooked texture is found by the name, size and time of its source
                        std::error_code timeError;
                        if (ok) fs::last_write_time(to, fs::last_write_time(from, timeError), timeError);
                    }
                    if (ok && Assets::IsTextureExtension(ExtensionOf(from))) m_Images.push_back(from);
                    if (!ok) Warn("'" + from.generic_string() + "' could not be copied: " + ec.message());
                    else m_Result.copied.push_back(destination);
                    m_Copied[destination] = ok;
                    return ok;
                }

                // The cooked copies of the images copied (TextureCache), so the game's first start does not decode and compress them again.
                // Every setting an image may have been cooked with is looked for (a material decides the colour space, a model's import
                // settings the size cap); only the ones that exist are copied. None at all is fine: the game cooks them itself.
                void CopyCookedTextures()
                {
                    const fs::path cache = m_Options.textureCache.empty() ? m_Root / ".cache" / "textures" : m_Options.textureCache;
                    std::error_code ec;
                    if (!fs::is_directory(cache, ec)) return;
                    // the models kept ready to load (ModelCache), each with the pictures that are inside it
                    const fs::path models = cache.parent_path() / "models";
                    for (const fs::path& model : m_Models)
                    {
                        const std::string name = ModelCache::NameFor(model.string(), ModelImportSettings::LoadFor(model.string()).ToLoadOptions().Key());
                        if (name.empty() || !fs::is_regular_file(models / name, ec)) continue;
                        Copy(models / name, ".cache/models/" + name);
                        for (const std::string& picture : ModelCache::CookedPictures((models / name).string(), model.string()))
                            if (fs::is_regular_file(cache / picture, ec)) Copy(cache / picture, ".cache/textures/" + picture);
                    }
                    const std::vector<uint32_t> caps(std::begin(ModelImportSettings::kTextureSizes), std::end(ModelImportSettings::kTextureSizes));
                    const std::vector<fs::path> images = m_Images;          // Copy below adds to the list only for images, never for .dds
                    for (const fs::path& image : images)
                        for (const std::string& name : TextureCache::CookedNamesFor(image.string(), caps))
                            if (fs::is_regular_file(cache / name, ec))
                                Copy(cache / name, ".cache/textures/" + name);
                }

                bool Write(const std::string& destination, const std::string& text)
                {
                    std::error_code ec;
                    const fs::path to = m_Out / destination;
                    fs::create_directories(to.parent_path(), ec);
                    std::ofstream out(to, std::ios::binary | std::ios::trunc);
                    if (out) out << text;
                    if (!out) return Fail("'" + to.generic_string() + "' cannot be written");
                    m_Result.copied.push_back(destination);
                    return true;
                }

                // A stored name of a file -> its stored name in the build (copying it, and for a model what it refers to). "" = no such file.
                std::string MapFile(const std::string& stored)
                {
                    if (AssetNames::IsEngineName(stored)) return stored;     // the engine's content is copied whole, and found by the same name
                    const auto known = m_Mapped.find(stored);
                    if (known != m_Mapped.end()) return known->second;
                    std::error_code ec;
                    const fs::path file = fs::path(AssetNames::FromStoredPath(stored, m_Root.generic_string())).lexically_normal();
                    std::string destination;
                    if (fs::is_regular_file(file, ec))
                    {
                        destination = Destination(file, m_Root);
                        if (ExtensionOf(file) == ".dxprefab") { if (!TakePrefab(stored, file, destination)) destination.clear(); }
                        else if (!Copy(file, destination)) destination.clear();
                        else if (IsModelFile(file))
                        {
                            m_Models.push_back(file);
                            const fs::path home = fs::path(destination).parent_path();
                            for (const fs::path& dependency : ModelDependencies(file))
                            {
                                const std::string at = (home / dependency.lexically_relative(file.parent_path())).lexically_normal().generic_string();
                                if (IsInside(at)) Copy(dependency, at);
                            }
                        }
                    }
                    if (destination.empty()) Warn("'" + stored + "' is named by the scene but was not found: the game will be without it");
                    m_Mapped[stored] = destination;
                    return destination;
                }

                // A prefab names files as a scene does (and other prefabs): it goes along with the names that point at the copies.
                bool TakePrefab(const std::string& stored, const fs::path& file, const std::string& destination)
                {
                    m_Mapped[stored] = destination;                      // (known before what is in it is read: one inside itself ends here)
                    std::string text;
                    if (!ReadBytes(file, text)) { Warn("the prefab '" + stored + "' cannot be read"); return false; }
                    const Json::ParseResult parsed = Json::Parse(text);
                    if (!parsed.ok) { Warn("the prefab '" + stored + "' is not valid: " + parsed.error); return false; }
                    return Write(destination, Rewrite(parsed.value, "").Dump() + "\n");
                }

                std::string RewriteText(const std::string& s)
                {
                    if (s.empty() || s.size() > 4096 || s.rfind("primitive/", 0) == 0 || AssetNames::IsEngineName(s)) return s;
                    std::string modelPath;
                    AssetNames::ModelPart part{};
                    size_t index = 0;
                    if (AssetNames::ParseModelPart(s, modelPath, part, index))
                    {
                        const std::string mapped = MapFile(modelPath);
                        return mapped.empty() ? s : AssetNames::ModelPartName(mapped, part, index);
                    }
                    std::array<std::string, 6> faces;
                    if (AssetNames::ParseCubeMapName(s, faces))
                    {
                        for (std::string& face : faces)
                        {
                            const std::string mapped = MapFile(face);
                            if (!mapped.empty()) face = mapped;
                        }
                        return AssetNames::CubeMapName(faces);
                    }
                    if (s.find_first_of("/\\.") == std::string::npos || s.find('\n') != std::string::npos) return s;
                    std::error_code ec;
                    if (!fs::is_regular_file(fs::path(AssetNames::FromStoredPath(s, m_Root.generic_string())), ec)) return s;   // not a file: a plain text
                    const std::string mapped = MapFile(s);
                    return mapped.empty() ? s : mapped;
                }

                Json::Value Rewrite(const Json::Value& v, const std::string& key)
                {
                    if (v.IsString()) return NeverAFile(key) ? v : Json::Value(RewriteText(v.AsString()));
                    if (v.IsArray())
                    {
                        Json::Value a = Json::Value::MakeArray();
                        for (size_t i = 0; i < v.Size(); ++i) a.Push(Rewrite(v.At(i), key));
                        return a;
                    }
                    if (!v.IsObject()) return v;

                    // sculpted ground: its heights live in terrains/<id>.terrain, named by the id only
                    if (v["source"].AsString() == "data" && v["dataId"].IsString())
                    {
                        const std::string file = "terrains/" + v["dataId"].AsString() + ".terrain";
                        std::error_code ec;
                        if (fs::is_regular_file(m_Root / file, ec)) Copy(m_Root / file, file);
                        else Warn("the sculpted ground '" + file + "' was not found (save the scene in the editor first): the game will be without it");
                    }
                    Json::Value o = Json::Value::MakeObject();
                    for (const std::string& k : v.Keys())
                        o.Set(k, k == "dataId" ? v[k] : Rewrite(v[k], k));
                    return o;
                }

                const Options& m_Options;
                Result& m_Result;
                fs::path m_Root, m_Out;
                std::unordered_map<std::string, bool> m_Copied;          // destination -> copied
                std::vector<fs::path> m_Models;                           // the model files copied
                std::vector<fs::path> m_Images;                           // the image files copied, as they were in the project
                std::unordered_map<std::string, std::string> m_Mapped;   // stored name -> its name in the build ("" = missing)
            };
        }

        bool IsModelFile(const fs::path& file)
        {
            static const std::set<std::string> kinds = {
                ".gltf", ".glb", ".fbx", ".obj", ".dae", ".3ds", ".blend", ".ply", ".stl", ".x", ".md5mesh", ".ms3d", ".lwo", ".ase",
                ".3mf", ".ifc", ".off", ".smd", ".b3d", ".dxf", ".ac" };
            return kinds.count(ExtensionOf(file)) != 0;
        }

        std::string Destination(const fs::path& file, const fs::path& projectRoot)
        {
            const fs::path normal = fs::absolute(file).lexically_normal();
            const std::string stored = AssetNames::ToStoredPath(normal.generic_string(), fs::absolute(projectRoot).lexically_normal().generic_string());
            if (IsInside(stored)) return stored;                          // inside the project: the same place in the build
            const fs::path folder = normal.parent_path();
            return "external/" + SafeFolderName(folder.filename().string()) + "-" + Hash8(Lower(folder.generic_string())) + "/"
                 + normal.filename().generic_string();
        }

        std::vector<fs::path> ModelDependencies(const fs::path& model)
        {
            const fs::path home = fs::absolute(model).parent_path();
            std::error_code ec;

            // the files that could be named: by lower-case file name (a few levels down, a bounded number: a model in Downloads must
            // not walk the whole disk)
            std::unordered_map<std::string, std::vector<fs::path>> byName;
            size_t seen = 0;
            for (auto it = fs::recursive_directory_iterator(home, fs::directory_options::skip_permission_denied, ec);
                 !ec && it != fs::recursive_directory_iterator() && seen < 20000; it.increment(ec), ++seen)
            {
                if (it.depth() > 3) { it.disable_recursion_pending(); continue; }
                if (it->is_regular_file(ec) && IsDependencyKind(it->path()))
                    byName[Lower(it->path().filename().string())].push_back(it->path().lexically_normal());
            }
            // and the texture folders the importer also looks in that are not below the model (horse/source/Horse.fbx uses
            // horse/textures/): the same rule as the importer's (TextureSearch), so the build has what the editor shows
            for (const fs::path& folder : TextureSearch::Folders(home))
            {
                const fs::path normal = folder.lexically_normal();
                const fs::path inside = normal.lexically_relative(home.lexically_normal());
                if (!inside.empty() && *inside.begin() != "..") continue;           // below the model: indexed above
                for (const auto& entry : fs::directory_iterator(normal, fs::directory_options::skip_permission_denied, ec))
                    if (entry.is_regular_file(ec) && IsDependencyKind(entry.path()))
                        byName[Lower(entry.path().filename().string())].push_back(entry.path().lexically_normal());
            }

            std::vector<fs::path> found;
            std::set<fs::path> taken;
            std::deque<fs::path> scan{ fs::absolute(model).lexically_normal() };
            std::set<fs::path> scanned;
            const auto consider = [&](const std::string& text)
            {
                const auto it = byName.find(Lower(text));
                if (it == byName.end()) return;
                for (const fs::path& p : it->second)
                    if (taken.insert(p).second)
                    {
                        found.push_back(p);
                        if (NamesMoreFiles(p)) scan.push_back(p);
                    }
            };
            while (!scan.empty())
            {
                const fs::path file = scan.front();
                scan.pop_front();
                if (!scanned.insert(file).second) continue;
                std::string bytes;
                if (!ReadBytes(file, bytes)) continue;

                // every run of characters a file name can have; each part between slashes, and what follows a space or '=' in it
                // ("map_Kd textures/bark.png", "uri":"ship%20hull.bin", an FBX's "RelativeFilename")
                size_t i = 0;
                while (i < bytes.size())
                {
                    const auto nameChar = [](unsigned char c) { return c >= 0x20 && c < 0x7f && c != '"' && c != '<' && c != '>' && c != '|' && c != '*' && c != '?'; };
                    if (!nameChar(static_cast<unsigned char>(bytes[i]))) { ++i; continue; }
                    size_t j = i;
                    while (j < bytes.size() && nameChar(static_cast<unsigned char>(bytes[j]))) ++j;
                    if (j - i >= 3 && j - i < 1024)
                    {
                        const std::string run = bytes.substr(i, j - i);
                        size_t start = 0;
                        while (start <= run.size())
                        {
                            size_t end = run.find_first_of("/\\", start);
                            if (end == std::string::npos) end = run.size();
                            const std::string part = PercentDecoded(run.substr(start, end - start));
                            if (part.find('.') != std::string::npos)
                            {
                                consider(part);
                                for (size_t k = 0; k < part.size(); ++k)
                                    if (part[k] == ' ' || part[k] == '=' || part[k] == ':' || part[k] == '\'') consider(part.substr(k + 1));
                            }
                            start = end + 1;
                        }
                    }
                    i = j;
                }
            }
            return found;
        }

        Result Build(const Options& options)
        {
            Result result;
            Builder builder(options, result);
            result.ok = builder.Run();
            if (!result.ok && result.error.empty()) result.error = "the build failed";
            return result;
        }
    }
}
