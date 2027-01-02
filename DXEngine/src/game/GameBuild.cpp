#include "dxpch.h"
#include "GameBuild.h"
#include "GameProject.h"
#include "SceneFiles.h"
#include "assets/AssetIds.h"
#include "assets/AssetNames.h"
#include "assets/AssetReferences.h"
#include "assets/AssetIndex.h"
#include "assets/model/ModelCache.h"
#include "assets/model/ModelFiles.h"
#include "assets/model/ModelImportSettings.h"
#include "platform/windows/ProgramIcon.h"
#include "resources/texture/TextureCache.h"
#include "resources/texture/TextureSettings.h"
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

            // A path from .build.json: inside the folder, whatever somebody wrote there.
            bool StaysInside(const std::string& relative)
            {
                if (!IsInside(relative)) return false;
                const fs::path path(relative);
                if (path.has_root_name() || path.has_root_directory()) return false;
                return std::none_of(path.begin(), path.end(), [](const fs::path& part) { return part == ".."; });
            }

            std::string Megabytes(uint64_t bytes)
            {
                char text[32];
                std::snprintf(text, sizeof text, "%.0f MB", static_cast<double>(bytes) / (1024.0 * 1024.0));
                return text;
            }

            // The size and the time of change: the same = the same file ("" = there is none).
            std::string StampOf(const fs::path& file)
            {
                std::error_code ec;
                const auto size = fs::file_size(file, ec);
                if (ec) return {};
                const auto time = fs::last_write_time(file, ec);
                if (ec) return {};
                return std::to_string(size) + "-" + std::to_string(time.time_since_epoch().count());
            }

            constexpr const char* kRecord = ".build.json";
            constexpr const char* kCompiled = ".dxbc";               // a compiled shader: its name says what is in it, and its time only when it was used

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
                    if (!Look()) return false;                       // nothing is written before everything is known
                    if (Stopped()) return false;
                    ReadRecord();
                    const bool done = WriteAll();
                    WriteRecord(done);
                    return done;
                }

            private:
                struct Item
                {
                    enum class Kind { File, Text, Program };
                    std::string to;
                    fs::path from;                                   // File, Program
                    std::string text;                                // Text
                    Kind kind = Kind::File;
                    uint64_t size = 0;
                    bool same = false;                               // it is there already
                };

                // ------------------------------------------------------------ what the game needs
                bool Look()
                {
                    std::error_code ec;
                    if (m_Options.output.empty()) return Fail("no output folder");
                    if (fs::exists(m_Out, ec) && fs::equivalent(m_Out, m_Root, ec)) return Fail("the output folder is the project itself: choose another folder");
                    if (fs::exists(m_Out, ec) && !fs::is_directory(m_Out, ec)) return Fail("'" + m_Out.generic_string() + "' is a file, not a folder");

                    // ---- the start scene is checked before anything else
                    std::string text;
                    if (!ReadDocument(m_Options.scene, text)) return Fail("the scene '" + m_Options.scene.generic_string() + "' cannot be read");
                    const Json::ParseResult parsed = Json::Parse(text);
                    if (!parsed.ok) return Fail("the scene is not valid: " + parsed.error);
                    if (!parsed.value.IsObject() || parsed.value["format"].AsString() != "dxengine.scene") return Fail("the file is not a scene");

                    // ---- the runtime
                    if (!m_Options.executable.empty())
                    {
                        if (!fs::is_regular_file(m_Options.executable, ec))
                            return Fail("Game.exe was not found at '" + m_Options.executable.generic_string() + "' (build the Game target)");
                        if (!m_Options.icon.empty())
                        {
                            std::string why;
                            m_Icon = ProgramIcon::Read(m_Options.icon, why);
                            if (m_Icon.empty()) Warn("the icon '" + m_Options.icon.generic_string() + "' is not used: " + why);
                        }
                        const std::string name = FileName(m_Options.programName);
                        const std::string program = name.empty() ? m_Options.executable.filename().generic_string() : name + ".exe";
                        m_Items.push_back({ program, m_Options.executable, {}, Item::Kind::Program, fs::file_size(m_Options.executable, ec) });
                        m_Copied[program] = true;
                        m_Result.program = m_Out / program;
                        for (fs::directory_iterator it(m_Options.executable.parent_path(), ec), end; !ec && it != end; it.increment(ec))
                            if (it->is_regular_file(ec) && ExtensionOf(it->path()) == ".dll")
                                Copy(it->path(), it->path().filename().generic_string());
                    }
                    const fs::path engine = m_Options.engineRoot.empty() ? m_Root : fs::absolute(m_Options.engineRoot).lexically_normal();
                    const fs::path shaders = m_Options.shaders.empty() ? engine / "assets" / "shaders" : m_Options.shaders;
                    if (!fs::is_directory(shaders, ec)) return Fail("the shaders were not found at '" + shaders.generic_string() + "'");
                    CopyFolder(shaders, "assets/shaders/");
                    CopyCompiledShaders(engine / ".cache" / "shaders", shaders);
                    CopyFolder(engine / "assets" / "content", "assets/content/");      // what a scene names as "engine:..." (small: the presets' textures)
                    CopyFolder(engine / "licenses", "licenses/");     // the libraries that are part of Game.exe ask for the text of their licenses to come along (ThirdParty.cmake)

                    // ---- the start scene and everything it names; a Scene door names another scene, which goes along the same way
                    const std::string start = AssetNames::ToStoredPath(fs::absolute(m_Options.scene).lexically_normal().generic_string(), m_Root.generic_string());
                    const std::string startScene = MapFile(start);
                    if (Stopped()) return false;
                    if (startScene.empty()) return Fail("the scene '" + m_Options.scene.generic_string() + "' cannot be used");
                    m_Result.startScene = m_Out / startScene;
                    const std::vector<SceneFiles::Reached> scenes = SceneFiles::From(start, [this](const std::string& stored, std::string& out)
                        { return ReadDocument(fs::path(AssetNames::FromStoredPath(stored, m_Root.generic_string())), out); });
                    for (const SceneFiles::Reached& scene : scenes)
                    {
                        m_Result.scenes += scene.found ? 1 : 0;
                        for (const std::string& problem : scene.problems) Warn("Scene door in '" + scene.scene + "': " + problem);
                    }

                    GameProject project;
                    project.title = m_Options.title.empty() ? std::string("Somnium Engine Game") : m_Options.title;
                    project.startScene = startScene;
                    project.width = m_Options.width;
                    project.height = m_Options.height;
                    project.fullScreen = m_Options.fullScreen;
                    if (!m_Options.loadingPicture.empty()) project.loadingPicture = MapFile(m_Options.loadingPicture);
                    project.sound = m_Options.sound;
                    project.layers = m_Options.layers;
                    project.antiAliasing = m_Options.antiAliasing;
                    project.waterMirrorSteps = m_Options.waterMirrorSteps;
                    CopyCookedTextures();
                    Write(GameProject::kFileName, project.ToJson());
                    return !Stopped();
                }

                // ------------------------------------------------------------ writing it
                bool WriteAll()
                {
                    std::error_code ec;
                    fs::create_directories(m_Out, ec);
                    if (!fs::is_directory(m_Out, ec)) return Fail("the folder '" + m_Out.generic_string() + "' cannot be made");
                    uint64_t needed = 0, done = 0;
                    for (Item& item : m_Items)
                    {
                        item.same = IsThere(item);
                        m_Result.bytes += item.size;
                        if (!item.same) needed += item.size;
                    }
                    // (what is replaced is still there while the new one is written, so nothing is counted against it)
                    if (const fs::space_info space = fs::space(m_Out, ec); !ec && space.available < needed + (uint64_t(16) << 20))
                        return Fail("the disk of '" + m_Out.generic_string() + "' has " + Megabytes(space.available) + " free, and the game needs " + Megabytes(needed) + " more");

                    for (const Item& item : m_Items)
                    {
                        if (Stopped()) return false;
                        if (!item.same)
                        {
                            Say(item.to, done, needed);
                            if (Put(item)) { ++m_Result.written; m_Result.bytesWritten += item.size; }
                            else if (item.kind != Item::Kind::File) return false;             // the game is nothing without it; without a picture it is
                            else continue;
                            done += item.size;
                        }
                        m_Result.copied.push_back(item.to);
                        m_Record[Lower(item.to)] = { item.to, StampOf(m_Out / item.to) };
                    }
                    Say("", needed, needed);
                    return true;
                }

                bool IsThere(const Item& item) const
                {
                    const fs::path to = m_Out / item.to;
                    std::error_code ec;
                    switch (item.kind)
                    {
                    case Item::Kind::Text:
                    {
                        std::string there;
                        return fs::file_size(to, ec) == item.text.size() && !ec && ReadBytes(to, there) && there == item.text;
                    }
                    case Item::Kind::Program:
                    {
                        const auto known = m_Record.find(Lower(item.to));
                        return known != m_Record.end() && m_RecordProgram == ProgramStamp() && known->second.stamp == StampOf(to);
                    }
                    default:
                        if (ExtensionOf(to) == kCompiled) return fs::file_size(to, ec) == item.size && !ec;
                        return (fs::exists(to, ec) && fs::equivalent(item.from, to, ec)) || (!StampOf(to).empty() && StampOf(item.from) == StampOf(to));
                    }
                }

                bool Put(const Item& item)
                {
                    std::error_code ec;
                    const fs::path to = m_Out / item.to;
                    fs::create_directories(to.parent_path(), ec);
                    if (item.kind == Item::Kind::Text)
                    {
                        std::ofstream out(to, std::ios::binary | std::ios::trunc);
                        if (out) out << item.text;
                        out.close();
                        return out ? true : Fail("'" + to.generic_string() + "' cannot be written");
                    }
                    if (item.kind == Item::Kind::Program)
                    {
                        // made whole beside it first: the program that is there stays until the new one is ready
                        fs::path made = to;
                        made += ".new";
                        std::string why;
                        if (!fs::copy_file(item.from, made, fs::copy_options::overwrite_existing, ec)) return Fail("Game.exe could not be copied: " + ec.message());
                        if (!m_Icon.empty())
                            if (why = ProgramIcon::Set(made, m_Icon); !why.empty()) Warn("the game keeps the engine's icon: " + why);
                        fs::rename(made, to, ec);
                        if (!ec) return true;
                        std::error_code ignored;
                        fs::remove(made, ignored);
                        return Fail("'" + to.generic_string() + "' cannot be replaced: is the game still running?");
                    }
                    // the time of change goes along: a cooked texture is found by the name, size and time of its source, and the next build sees it is the same
                    if (fs::copy_file(item.from, to, fs::copy_options::overwrite_existing, ec))
                    {
                        std::error_code timeError;
                        fs::last_write_time(to, fs::last_write_time(item.from, timeError), timeError);
                        return true;
                    }
                    Warn("'" + item.from.generic_string() + "' could not be copied: " + ec.message());
                    return false;
                }

                // ------------------------------------------------------------ what earlier builds wrote
                std::string ProgramStamp() const
                {
                    return StampOf(m_Options.executable) + (m_Icon.empty() ? std::string() : "+" + m_Options.icon.generic_string() + "=" + StampOf(m_Options.icon));
                }

                void ReadRecord()
                {
                    std::string text;
                    if (!ReadBytes(m_Out / kRecord, text)) return;
                    const Json::ParseResult parsed = Json::Parse(text);
                    if (!parsed.ok || parsed.value["format"].AsString() != "dxengine.build") return;
                    m_RecordProgram = parsed.value["program"].AsString();
                    const Json::Value& files = parsed.value["files"];
                    for (const std::string& name : files.Keys())
                        if (StaysInside(name)) m_Record[Lower(fs::path(name).lexically_normal().generic_string())] = { name, files[name].AsString() };
                }

                // 'whole': the game is complete, so what else was written before is not part of it.
                void WriteRecord(bool whole)
                {
                    std::error_code ec;
                    if (!fs::is_directory(m_Out, ec)) return;
                    if (whole)
                    {
                        std::set<std::string> now;
                        for (const Item& item : m_Items) now.insert(Lower(item.to));
                        for (auto it = m_Record.begin(); it != m_Record.end();)
                        {
                            if (now.count(it->first)) { ++it; continue; }
                            const fs::path file = m_Out / it->second.name;
                            if ((it->second.stamp == StampOf(file) || ExtensionOf(file) == kCompiled) && fs::is_regular_file(fs::symlink_status(file, ec)) && fs::remove(file, ec))      // (changed since: it is somebody's own now)
                            {
                                m_Result.removed.push_back(it->second.name);
                                for (fs::path folder = file.parent_path(); folder != m_Out && folder.has_relative_path() && fs::is_empty(folder, ec) && !ec; folder = folder.parent_path())
                                    if (!fs::remove(folder, ec)) break;
                            }
                            it = m_Record.erase(it);
                        }
                    }
                    Json::Value files = Json::Value::MakeObject();
                    for (const auto& [key, entry] : m_Record) files.Set(entry.name, entry.stamp);
                    Json::Value o = Json::Value::MakeObject();
                    const bool program = !m_Options.executable.empty() && whole;
                    o.Set("format", "dxengine.build").Set("version", 1).Set("program", program ? ProgramStamp() : std::string()).Set("files", std::move(files));
                    std::ofstream(m_Out / kRecord, std::ios::binary | std::ios::trunc) << o.Dump() << "\n";
                }

                bool Stopped()
                {
                    if (!m_Options.stop || !m_Options.stop->load()) return false;
                    m_Result.stopped = true;
                    m_Result.error = "it was stopped";
                    return true;
                }
                void Say(const std::string& what, uint64_t done, uint64_t total) const { if (m_Options.progress) m_Options.progress(what, done, total); }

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

                // The shaders the editor has compiled (ShaderBytecodeCache: named by what is in them, so one that does not fit is only not found).
                // Taken: the ones used since any shader was changed last; an older one may belong to a shader that is different now.
                void CopyCompiledShaders(const fs::path& compiled, const fs::path& shaders)
                {
                    std::error_code ec;
                    if (!fs::is_directory(compiled, ec)) return;
                    fs::file_time_type changed = fs::file_time_type::min();
                    for (auto it = fs::recursive_directory_iterator(shaders, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec))
                        if (std::error_code none; it->is_regular_file(none)) if (const auto time = it->last_write_time(none); !none) changed = std::max(changed, time);
                    for (fs::directory_iterator it(compiled, ec), end; !ec && it != end; it.increment(ec))
                        if (std::error_code none; ExtensionOf(it->path()) == kCompiled && it->last_write_time(none) >= changed && !none)
                            Copy(it->path(), ".cache/shaders/" + it->path().filename().generic_string());
                }
                void Warn(const std::string& what) { m_Result.warnings.push_back(what); }

                // It goes along, to that place. False: there is no such file.
                bool Copy(const fs::path& from, const std::string& destination)
                {
                    const auto done = m_Copied.find(destination);
                    if (done != m_Copied.end()) return done->second;
                    std::error_code ec;
                    const uint64_t size = fs::file_size(from, ec);
                    const bool ok = !ec;
                    if (ok) m_Items.push_back({ destination, from, {}, Item::Kind::File, size });
                    else Warn("'" + from.generic_string() + "' could not be copied: " + ec.message());
                    if (ok && Assets::IsTextureExtension(ExtensionOf(from)))
                    {
                        m_Images.push_back(from);
                        const fs::path settings = TextureSettings::FileFor(from.string());
                        if (fs::is_regular_file(settings, ec)) Copy(settings, destination + ".import");
                    }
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
                    const std::vector<fs::path> images = m_Images;          // Copy below adds to the list only for images, never for .dds
                    for (const fs::path& image : images)
                    {
                        // (what a model may limit it to, and its own limit: the smaller one is in the name)
                        const uint32_t own = TextureSettings::LoadFor(image.string()).maxSize;
                        std::set<uint32_t> sizes;
                        for (const uint32_t cap : ModelImportSettings::kTextureSizes) sizes.insert(TextureSettings::Smaller(cap, own));
                        const std::vector<uint32_t> caps(sizes.begin(), sizes.end());
                        for (const std::string& name : TextureCache::CookedNamesFor(image.string(), caps))
                            if (fs::is_regular_file(cache / name, ec))
                                Copy(cache / name, ".cache/textures/" + name);
                    }
                }

                void Write(const std::string& destination, std::string text)
                {
                    const uint64_t size = text.size();
                    m_Items.push_back({ destination, {}, std::move(text), Item::Kind::Text, size });
                }

                // A stored name of a file -> its stored name in the build (copying it, and for a model what it refers to). "" = no such file.
                std::string MapFile(const std::string& stored)
                {
                    if (AssetNames::IsEngineName(stored)) return stored;     // the engine's content is copied whole, and found by the same name
                    const auto known = m_Mapped.find(stored);
                    if (known != m_Mapped.end()) return known->second;
                    if (Stopped()) return {};
                    Say(stored, 0, 0);
                    std::error_code ec;
                    const fs::path file = fs::path(AssetNames::FromStoredPath(stored, m_Root.generic_string())).lexically_normal();
                    std::string destination;
                    if (fs::is_regular_file(file, ec))
                    {
                        destination = Destination(file, m_Root);
                        if (IsDocument(file)) { if (!TakeDocument(stored, file, destination)) destination.clear(); }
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
                    if (destination.empty()) Warn("'" + stored + "' is named by a scene but was not found: the game will be without it");
                    m_Mapped[stored] = destination;
                    return destination;
                }

                // With the names of now, and without their ids: nothing is moved in a built game.
                bool ReadDocument(const fs::path& file, std::string& text) const
                {
                    if (!ReadBytes(file, text)) return false;
                    text = AssetIds(m_Root.generic_string()).Read(text);
                    return true;
                }

                static bool IsDocument(const fs::path& file)
                {
                    const std::string e = ExtensionOf(file);
                    return e == ".dxscene" || e == ".dxprefab" || e == ".dxmat";
                }

                // A prefab names files as a scene does (and other prefabs), a material file its pictures, a Scene door another scene: it goes along with the
                // names that point at the copies.
                bool TakeDocument(const std::string& stored, const fs::path& file, const std::string& destination)
                {
                    m_Mapped[stored] = destination;                      // (known before what is in it is read: one inside itself, two scenes with doors to each other, end here)
                    if (!m_Documents.insert(Lower(destination)).second) return true;                 // (the same file, spelled otherwise)
                    std::string text;
                    if (!ReadDocument(file, text)) { Warn("'" + stored + "' cannot be read"); return false; }
                    const Json::ParseResult parsed = Json::Parse(text);
                    if (!parsed.ok) { Warn("'" + stored + "' is not valid: " + parsed.error); return false; }
                    Write(destination, Rewrite(parsed.value).Dump() + "\n");
                    return true;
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
                std::vector<Item> m_Items;                                // the game, in the order it is written
                std::vector<ProgramIcon::Size> m_Icon;
                struct Entry { std::string name, stamp; };
                std::map<std::string, Entry> m_Record;                    // .build.json: what is in the folder that a build wrote, by its name in lower case
                std::string m_RecordProgram;                              // what its program was made of
                std::set<std::string> m_Documents;                        // the scenes, prefabs and materials taken (destinations)
                std::unordered_map<std::string, bool> m_Copied;          // destination -> there is such a file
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

        std::string FileName(const std::string& name)
        {
            std::string out;
            for (const char c : name) out += static_cast<unsigned char>(c) < 32 || std::string("<>:\"/\\|?*").find(c) != std::string::npos ? '_' : c;
            while (!out.empty() && (out.back() == '.' || out.back() == ' ')) out.pop_back();
            while (!out.empty() && out.front() == ' ') out.erase(out.begin());
            // (the names of devices, which no file can have)
            const std::string first = Lower(out.substr(0, out.find('.')));
            if (first == "con" || first == "prn" || first == "aux" || first == "nul"
                || (first.size() == 4 && (first.rfind("com", 0) == 0 || first.rfind("lpt", 0) == 0) && std::isdigit(static_cast<unsigned char>(first[3])))) out = "_" + out;
            return out;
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
