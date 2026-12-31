#include "dxpch.h"
#include "GameProject.h"
#include "audio/SoundJson.h"
#include "serialization/Json.h"
#include <algorithm>
#include <cmath>
#include <fstream>
#include <sstream>

namespace DXEngine
{
    namespace
    {
        constexpr const char* kFormat = "dxengine.game";

        bool ReadText(const std::filesystem::path& file, std::string& text)
        {
            std::ifstream in(file, std::ios::binary);
            if (!in) return false;
            std::ostringstream all;
            all << in.rdbuf();
            text = all.str();
            return true;
        }
    }

    std::string GameProject::ToJson() const
    {
        Json::Value o = Json::Value::MakeObject();
        o.Set("format", kFormat).Set("version", kVersion).Set("title", title).Set("startScene", startScene);
        o.Set("width", width).Set("height", height).Set("fullScreen", fullScreen);
        if (!loadingPicture.empty()) o.Set("loadingPicture", loadingPicture);
        if (sound != SoundMix{}) o.Set("sound", SoundJson::Write(sound));
        if (layers != PhysicsLayers{}) o.Set("physics", layers.ToJson());
        o.Set("antiAliasing", AntiAliasingId(antiAliasing.method)).Set("sharpness", std::round(antiAliasing.sharpness * 1000.0) / 1000.0);
        o.Set("renderScale", std::round(antiAliasing.renderScale * 1000.0) / 1000.0);
        o.Set("waterMirrorSteps", waterMirrorSteps);
        return o.Dump() + "\n";
    }

    GameProject::ParseResult GameProject::FromJson(const std::string& text, GameProject& out)
    {
        ParseResult result;
        const Json::ParseResult parsed = Json::Parse(text);
        if (!parsed.ok) { result.error = parsed.error; return result; }
        const Json::Value& j = parsed.value;
        if (!j.IsObject()) { result.error = "not a JSON object"; return result; }
        if (j.Has("format") && j["format"].AsString() != kFormat) { result.error = "not a game file (format '" + j["format"].AsString() + "')"; return result; }
        if (j["version"].AsInt(kVersion) > kVersion) { result.error = "made by a newer version (" + std::to_string(j["version"].AsInt()) + ")"; return result; }

        GameProject project;
        if (j["title"].IsString() && !j["title"].AsString().empty()) project.title = j["title"].AsString();
        else if (j.Has("title")) result.warnings.push_back("the title is not a text, used '" + project.title + "'");
        project.startScene = j["startScene"].AsString();
        if (project.startScene.empty()) result.warnings.push_back("there is no start scene");
        project.width = std::clamp(j["width"].AsInt(kDefaultWidth), kLeastWidth, kMostSize);
        project.height = std::clamp(j["height"].AsInt(kDefaultHeight), kLeastHeight, kMostSize);
        project.fullScreen = j["fullScreen"].AsBool(false);
        project.loadingPicture = j["loadingPicture"].AsString();
        project.sound = SoundJson::ReadMix(j["sound"]);
        project.layers = PhysicsLayers::FromJson(j["physics"]);
        if (j.Has("antiAliasing"))
        {
            const std::string id = j["antiAliasing"].AsString();
            project.antiAliasing.method = AntiAliasingFrom(id, project.antiAliasing.method);
            if (id != AntiAliasingId(project.antiAliasing.method))
                result.warnings.push_back("the anti-aliasing '" + id + "' is not known, used '" + AntiAliasingId(project.antiAliasing.method) + "'");
        }
        project.antiAliasing.sharpness = std::clamp(j["sharpness"].AsFloat(project.antiAliasing.sharpness), 0.0f, 1.0f);
        project.antiAliasing.renderScale = std::clamp(j["renderScale"].AsFloat(1.0f), kMinRenderScale, 1.0f);
        project.waterMirrorSteps = std::clamp(j["waterMirrorSteps"].AsInt(0), 0, 32);
        out = std::move(project);
        result.ok = true;
        return result;
    }

    std::optional<FoundGameProject> FindGameProject(const std::vector<std::filesystem::path>& folders, std::string* error)
    {
        for (const auto& folder : folders)
        {
            std::error_code ec;
            const std::filesystem::path file = folder / GameProject::kFileName;
            if (!std::filesystem::is_regular_file(file, ec)) continue;
            std::string text;
            if (!ReadText(file, text))
            {
                if (error) *error = file.generic_string() + ": cannot be read";
                return std::nullopt;
            }
            FoundGameProject found;
            const GameProject::ParseResult r = GameProject::FromJson(text, found.project);
            if (!r.ok)
            {
                if (error) *error = file.generic_string() + ": " + r.error;
                return std::nullopt;
            }
            found.folder = folder;
            return found;
        }
        return std::nullopt;
    }

    std::filesystem::path GameProject::StartScenePath(const std::filesystem::path& folder) const
    {
        const std::filesystem::path scene(startScene);
        return scene.is_absolute() ? scene : (folder / scene).lexically_normal();
    }

    bool GameProject::Save(const std::filesystem::path& file, std::string* error) const
    {
        std::ofstream out(file, std::ios::binary | std::ios::trunc);
        if (out) out << ToJson();
        if (!out)
        {
            if (error) *error = file.generic_string() + ": cannot be written";
            return false;
        }
        return true;
    }
}
