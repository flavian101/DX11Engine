#include "dxpch.h"
#include "GameBuild.h"
#include "GameProject.h"
#include "assets/AssetNames.h"
#include "assets/AssetReferences.h"
#include "assets/AssetIndex.h"
#include "assets/model/ModelCache.h"
#include "assets/model/ModelFiles.h"
#include "assets/model/ModelImportSettings.h"
#include "resources/texture/TextureCache.h"
#include "serialization/Json.h"
#include <algorithm>
#include <cctype>
#include <cstdio>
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

            bool ReadBytes(const fs::path& file, std::string& bytes)
            {
                std::ifstream in(file, std::ios::binary);
                if (!in) return false;
                std::ostringstream all;
                all << in.rdbuf();
                bytes = all.str();
                return true;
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
                        for (fs::directory_iterator it(m_Options.executable.parent_path(), ec), end; !ec && it != end; it.increment(ec))
                            if (it->is_regular_file(ec) && ExtensionOf(it->path()) == ".dll")
                                Copy(it->path(), it->path().filename().generic_string());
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
                    const Json::Value rewritten = Rewrite(parsed.value);
                    CopyCookedTextures();
                    const std::string sceneName = "scenes/" + m_Options.scene.filename().generic_string();
                    if (!Write(sceneName, rewritten.Dump() + "\n")) return false;
                    m_Result.startScene = m_Out / sceneName;

                    GameProject project;
                    project.title = m_Options.title.empty() ? std::string("DXEngine Game") : m_Options.title;
                    project.startScene = sceneName;
                    project.antiAliasing = m_Options.antiAliasing;
                    project.waterMirrorSteps = m_Options.waterMirrorSteps;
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
                    m_From[fs::path(destination).lexically_normal().u8string()] = from.lexically_normal();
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
                        if (ExtensionOf(file) == ".dxprefab" || ExtensionOf(file) == ".dxmat") { if (!TakeDocument(stored, file, destination)) destination.clear(); }
                        else if (!Copy(file, destination)) destination.clear();
                        else if (ModelFiles::IsModel(file))
                        {
                            m_Models.push_back(file);
                            const fs::path home = fs::path(destination).parent_path();
                            for (const ModelFiles::File& needed : ModelFiles::Of(file, nullptr, [&](const std::string& at, const fs::path& from)
                                 {   // (another model beside this one has a picture there)
                                     const auto other = m_From.find((home / fs::path(std::u8string(at.begin(), at.end()))).lexically_normal().u8string());
                                     return other != m_From.end() && other->second != from.lexically_normal();
                                 }))
                            {
                                try
                                {
                                    const std::string at = (home / fs::path(std::u8string(needed.at.begin(), needed.at.end()))).lexically_normal().generic_string();
                                    if (IsInside(at)) Copy(needed.from, at);
                                }
                                catch (const std::exception&) { Warn("'" + stored + "' needs '" + needed.at + "', a name that cannot be used here: it is left out"); }
                            }
                        }
                    }
                    if (destination.empty()) Warn("'" + stored + "' is named by the scene but was not found: the game will be without it");
                    m_Mapped[stored] = destination;
                    return destination;
                }

                // A prefab names files as a scene does (and other prefabs), a material file its pictures: it goes along with the names that point at the copies.
                bool TakeDocument(const std::string& stored, const fs::path& file, const std::string& destination)
                {
                    m_Mapped[stored] = destination;                      // (known before what is in it is read: one inside itself ends here)
                    std::string text;
                    if (!ReadBytes(file, text)) { Warn("'" + stored + "' cannot be read"); return false; }
                    const Json::ParseResult parsed = Json::Parse(text);
                    if (!parsed.ok) { Warn("'" + stored + "' is not valid: " + parsed.error); return false; }
                    return Write(destination, Rewrite(parsed.value).Dump() + "\n");
                }

                // The document with the names of the copies; every file it names is copied on the way.
                Json::Value Rewrite(const Json::Value& document)
                {
                    return AssetReferences::Rewrite(document, [this](const AssetReferences::Reference& reference)
                    {
                        std::error_code ec;
                        if (reference.ground)
                        {
                            const fs::path file = m_Root / reference.file;
                            if (fs::is_regular_file(file, ec)) Copy(file, reference.file);
                            else Warn("the sculpted ground '" + reference.file + "' was not found (save the scene in the editor first): the game will be without it");
                            return reference.file;
                        }
                        if (!reference.certain && !AssetReferences::LooksLikeAsset(reference.file)
                            && !fs::is_regular_file(fs::path(AssetNames::FromStoredPath(reference.file, m_Root.generic_string())), ec))
                            return reference.file;                       // not a file: a plain text
                        const std::string mapped = MapFile(reference.file);
                        return mapped.empty() ? reference.file : mapped;
                    });
                }

                const Options& m_Options;
                Result& m_Result;
                fs::path m_Root, m_Out;
                std::unordered_map<std::string, bool> m_Copied;          // destination -> copied
                std::map<std::u8string, fs::path> m_From;                // destination -> what
                std::vector<fs::path> m_Models;                           // the model files copied
                std::vector<fs::path> m_Images;                           // the image files copied, as they were in the project
                std::unordered_map<std::string, std::string> m_Mapped;   // stored name -> its name in the build ("" = missing)
            };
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
