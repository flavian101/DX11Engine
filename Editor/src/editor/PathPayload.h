#pragma once
#include "imgui.h"
#include <cstring>
#include <string>
#include <vector>

namespace DXEngine::PathPayload
{
    // ==================================================================
    // Files and folders that are dragged, as one of ImGui's drag and drop payloads: their paths one after the other, each with its NUL, and one more NUL at
    // the end. The first is the one the mouse holds: who takes one thing only reads the payload as a string.
    // ==================================================================
    inline void Set(const char* type, const std::vector<std::string>& paths)
    {
        std::string all;
        for (const std::string& p : paths) if (!p.empty()) all.append(p.c_str()).push_back('\0');
        if (all.empty()) all.push_back('\0');
        all.push_back('\0');
        ImGui::SetDragDropPayload(type, all.data(), all.size());
    }

    // The next frame of the same drag: what is dragged is what it was.
    inline void Keep(const char* type) { ImGui::SetDragDropPayload(type, nullptr, 0, ImGuiCond_Once); }

    inline std::vector<std::string> Read(const ImGuiPayload& payload)
    {
        std::vector<std::string> paths;
        const char* at = static_cast<const char*>(payload.Data);
        const char* const end = at + payload.DataSize;
        while (at < end && *at)
        {
            paths.emplace_back(at, strnlen(at, static_cast<size_t>(end - at)));
            at += paths.back().size() + 1;
        }
        return paths;
    }
}
