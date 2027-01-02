#include "dxpch.h"
#include "Project.h"
#include "assets/AssetIds.h"
#include "audio/SoundJson.h"
#include "serialization/Json.h"
#include <algorithm>
#include <fstream>
#include <sstream>
#include <vector>

namespace DXEngine
{
    namespace fs = std::filesystem;

    namespace
    {
        std::string Lower(std::string s)
        {
            std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            return s;
        }

        bool ReadText(const fs::path& file, std::string& text)
        {
            std::ifstream in(file, std::ios::binary);
            if (!in) return false;
            std::ostringstream s;
            s << in.rdbuf();
            text = s.str();
            return true;
        }

        bool WriteText(const fs::path& file, const std::string& text)
        {
            std::ofstream out(file, std::ios::binary | std::ios::trunc);
            out << text;
            return static_cast<bool>(out);
        }
    }

    namespace Project
    {
        std::optional<fs::path> FileIn(const fs::path& folder)
        {
            std::error_code ec;
            if (!fs::is_directory(folder, ec)) return std::nullopt;
            std::vector<fs::path> found;
            // (increment(ec): the ++ of a range-for throws when the folder goes away meanwhile)
            for (fs::directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec))
                if (it->is_regular_file(ec) && Lower(it->path().extension().string()) == kExtension)
                    found.push_back(it->path());
            if (found.empty()) return std::nullopt;
            std::sort(found.begin(), found.end());
            return found.front();
        }

        bool IsProject(const fs::path& folder) { return FileIn(folder).has_value(); }

        std::optional<fs::path> FolderOf(const fs::path& folderOrFile)
        {
            std::error_code ec;
            const fs::path absolute = fs::absolute(folderOrFile, ec).lexically_normal();
            if (ec) return std::nullopt;
            if (fs::is_regular_file(absolute, ec))
                return Lower(absolute.extension().string()) == kExtension ? std::optional<fs::path>(absolute.parent_path()) : std::nullopt;
            fs::path folder = absolute;
            if (!folder.has_filename()) folder = folder.parent_path();          // "a/b/" -> "a/b"
            return IsProject(folder) ? std::optional<fs::path>(folder) : std::nullopt;
        }

        std::string ToJson(const ProjectInfo& info, const std::string& over)
        {
            Json::Value o = Json::Value::MakeObject();
            if (Json::ParseResult known = Json::Parse(over); known.ok && known.value.IsObject()) o = std::move(known.value);
            const auto text = [](Json::Value& in, const char* key, const std::string& value) { if (value.empty()) in.Erase(key); else in.Set(key, value); };
            o.Set("format", kFormat).Set("version", kVersion).Set("name", info.name);
            text(o, "startScene", info.startScene);
            if (o.Has("game") || info.game != ProjectInfo::Game{})
            {
                Json::Value game = o["game"].IsObject() ? o["game"] : Json::Value::MakeObject();
                text(game, "title", info.game.title);
                game.Set("width", info.game.width).Set("height", info.game.height).Set("fullScreen", info.game.fullScreen);
                text(game, "icon", info.game.icon);
                text(game, "loadingPicture", info.game.loadingPicture);
                if (Json::Value sound = SoundJson::Write(info.game.sound); info.game.sound != SoundMix{}) game.Set("sound", std::move(sound)); else game.Erase("sound");
                if (info.game.layers != PhysicsLayers{}) game.Set("physics", info.game.layers.ToJson()); else game.Erase("physics");
                o.Set("game", std::move(game));
            }
            return o.Dump(2) + "\n";
        }

        bool FromJson(const std::string& text, ProjectInfo& out, std::string* error)
        {
            const auto fail = [error](const std::string& why) { if (error) *error = why; return false; };
            const Json::ParseResult parsed = Json::Parse(text);
            if (!parsed.ok) return fail("not valid JSON: " + parsed.error);
            const Json::Value& j = parsed.value;
            if (!j.IsObject() || j["format"].AsString() != kFormat) return fail("not a Somnium Engine project file (the 'format' key is missing or different)");
            const int version = j["version"].AsInt(0);
            if (version < 1) return fail("the project file has no valid version");
            if (version > kVersion) return fail("the project was made by a newer version of the engine (version " + std::to_string(version) + ")");
            ProjectInfo info;
            info.name = j["name"].AsString();
            info.startScene = j["startScene"].AsString();
            const Json::Value& game = j["game"];
            const ProjectInfo::Game usual;
            info.game.title = game["title"].AsString();
            info.game.width = std::clamp(game["width"].AsInt(usual.width), 960, 16384);               // (GameProject's limits)
            info.game.height = std::clamp(game["height"].AsInt(usual.height), 600, 16384);
            info.game.fullScreen = game["fullScreen"].AsBool(false);
            info.game.icon = game["icon"].AsString();
            info.game.loadingPicture = game["loadingPicture"].AsString();
            info.game.sound = SoundJson::ReadMix(game["sound"]);
            info.game.layers = PhysicsLayers::FromJson(game["physics"]);
            out = std::move(info);
            return true;
        }

        Opened Open(const fs::path& folderOrFile)
        {
            Opened r;
            const std::optional<fs::path> folder = FolderOf(folderOrFile);
            if (!folder) { r.error = "'" + folderOrFile.generic_string() + "' is not a project (it has no " + kExtension + " file)"; return r; }
            std::error_code ec;
            const fs::path file = fs::is_regular_file(folderOrFile, ec) ? fs::absolute(folderOrFile, ec).lexically_normal() : *FileIn(*folder);
            std::string text;
            if (!ReadText(file, text)) { r.error = "'" + file.generic_string() + "' cannot be read"; return r; }
            text = AssetIds(folder->generic_string()).Read(text);
            if (!FromJson(text, r.info, &r.error)) { r.error = file.filename().generic_string() + ": " + r.error; return r; }
            if (r.info.name.empty()) r.info.name = file.stem().string();
            r.folder = *folder;
            r.file = file;
            r.ok = true;
            return r;
        }

        Opened Create(const fs::path& folder, const std::string& name)
        {
            Opened r;
            std::error_code ec;
            fs::path at = fs::absolute(folder, ec).lexically_normal();
            if (!at.has_filename()) at = at.parent_path();
            if (ec || at.empty()) { r.error = "no folder was given"; return r; }
            if (fs::exists(at, ec) && !fs::is_directory(at, ec)) { r.error = "'" + at.generic_string() + "' is a file, not a folder"; return r; }
            if (IsProject(at)) { r.error = "'" + at.generic_string() + "' is a project already"; return r; }

            r.info.name = name.empty() ? at.filename().string() : name;
            for (const char* sub : { "assets/scenes", "assets/models", "assets/textures" })
                fs::create_directories(at / sub, ec);
            if (!fs::is_directory(at / "assets", ec)) { r.error = "the folder '" + at.generic_string() + "' cannot be made"; return r; }

            // a file name the name can be: what Windows refuses becomes '_'
            std::string stem = r.info.name;
            for (char& c : stem) if (std::string("<>:\"/\\|?*").find(c) != std::string::npos || static_cast<unsigned char>(c) < 32) c = '_';
            if (stem.empty()) stem = "Project";
            r.file = at / (stem + kExtension);
            if (!WriteText(r.file, ToJson(r.info))) { r.error = "'" + r.file.generic_string() + "' cannot be written"; return r; }
            if (!fs::exists(at / ".gitignore", ec))
                WriteText(at / ".gitignore", "# made again by the engine and the editor\n.cache/\n.editor/\n");
            r.folder = at;
            r.ok = true;
            return r;
        }

        std::string Save(const fs::path& file, const ProjectInfo& info)
        {
            std::string before;
            ReadText(file, before);
            before = AssetIds::Strip(before);
            const std::string now = ToJson(info, before);
            if (now == before) return {};
            // whole or not at all: written beside it, then put in its place
            fs::path made = file;
            made += ".new";
            std::error_code ec;
            if (WriteText(made, AssetIds(file.parent_path().generic_string()).Stamp(now, file.generic_string()))) fs::rename(made, file, ec);
            else ec = std::make_error_code(std::errc::io_error);
            if (!ec) return {};
            std::error_code ignored;
            fs::remove(made, ignored);
            return "'" + file.generic_string() + "' cannot be written";
        }

        bool Enter(const fs::path& folder)
        {
            std::error_code ec;
            fs::current_path(folder, ec);
            return !ec;
        }
    }
}
