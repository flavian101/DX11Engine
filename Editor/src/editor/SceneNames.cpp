#include "dxpch.h"
#include "SceneNames.h"
#include "SceneIO.h"
#include "assets/AssetIds.h"
#include "game/SceneFiles.h"
#include "serialization/Json.h"
#include <chrono>
#include <filesystem>
#include <unordered_map>

namespace DXEngine
{
    namespace SceneNames
    {
        Answer In(const std::string& text)
        {
            Answer a;
            const Json::ParseResult parsed = Json::Parse(text);
            if (!parsed.ok || parsed.value["format"].AsString() != "dxengine.scene") return a;
            a.found = true;
            a.names = SceneFiles::Names(parsed.value, [](const std::string& prefab, std::string& out) { return SceneIO::ReadTextFile(prefab, out).ok; });
            return a;
        }

        const Answer& Of(const std::string& path)
        {
            using Clock = std::chrono::steady_clock;
            struct Known { Answer answer; std::filesystem::file_time_type time; Clock::time_point looked; };
            static std::unordered_map<std::string, Known> all;
            const auto [place, fresh] = all.try_emplace(path);
            Known& known = place->second;
            const Clock::time_point now = Clock::now();
            if (!fresh && now - known.looked < std::chrono::seconds(1)) return known.answer;      // (asked every frame)
            known.looked = now;
            std::error_code ec;
            const auto time = std::filesystem::last_write_time(std::filesystem::path(std::u8string(path.begin(), path.end())), ec);
            if (ec) { known.answer = {}; known.time = {}; return known.answer; }
            if (!fresh && known.answer.found && time == known.time) return known.answer;
            known.time = time;
            std::string text;
            known.answer = SceneIO::ReadTextFile(path, text).ok ? In(AssetIds("").Read(text)) : Answer{};
            return known.answer;
        }
    }
}
