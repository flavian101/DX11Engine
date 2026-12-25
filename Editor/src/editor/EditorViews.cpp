#include "dxpch.h"
#include "EditorViews.h"
#include "assets/RenamedFiles.h"
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace DXEngine
{
    EditorViews EditorViews::Parse(const std::string& text)
    {
        EditorViews views;
        std::istringstream in(text);
        std::string line;
        while (std::getline(in, line) && views.m_Entries.size() < kMostScenes)
        {
            std::istringstream fields(line);
            Entry e;
            float v[7];
            bool read = true;
            for (float& f : v) read = read && static_cast<bool>(fields >> f) && std::isfinite(f) && std::fabs(f) < 1e7f;
            if (!read) continue;
            std::getline(fields, e.scene);
            const size_t a = e.scene.find_first_not_of(" \t"), b = e.scene.find_last_not_of(" \t\r");
            if (a == std::string::npos) continue;
            e.scene = e.scene.substr(a, b - a + 1);
            e.view.position = { v[0], v[1], v[2] };
            e.view.rotation = { v[3], v[4], v[5] };
            e.view.flySpeed = v[6] >= 0.5f && v[6] <= 400.0f ? v[6] : EditorView{}.flySpeed;
            if (!views.Find(e.scene)) views.m_Entries.push_back(std::move(e));
        }
        return views;
    }

    std::string EditorViews::Format() const
    {
        std::string text;
        char numbers[192];
        for (const Entry& e : m_Entries)
        {
            std::snprintf(numbers, sizeof(numbers), "%.4f %.4f %.4f %.5f %.5f %.5f %.3f ", e.view.position.x, e.view.position.y, e.view.position.z,
                          e.view.rotation.x, e.view.rotation.y, e.view.rotation.z, e.view.flySpeed);
            text += numbers + e.scene + "\n";
        }
        return text;
    }

    EditorViews EditorViews::Load(const char* path)
    {
        std::ifstream file(path);
        if (!file) return {};
        std::stringstream text;
        text << file.rdbuf();
        return Parse(text.str());
    }

    void EditorViews::Save(const char* path) const
    {
        std::error_code ec;
        if (const std::filesystem::path folder = std::filesystem::path(path).parent_path(); !folder.empty())
            std::filesystem::create_directories(folder, ec);
        std::ofstream file(path, std::ios::trunc);
        if (file) file << Format();
    }

    const EditorView* EditorViews::Find(const std::string& scene) const
    {
        for (const Entry& e : m_Entries)
            if (e.scene == scene) return &e.view;
        return nullptr;
    }

    void EditorViews::Renamed(const RenamedFiles& renamed)
    {
        for (Entry& e : m_Entries) e.scene = renamed.Now(e.scene);
    }

    void EditorViews::Set(const std::string& scene, const EditorView& view)
    {
        if (scene.empty()) return;
        for (size_t i = 0; i < m_Entries.size(); ++i)
            if (m_Entries[i].scene == scene) { m_Entries.erase(m_Entries.begin() + static_cast<std::ptrdiff_t>(i)); break; }
        m_Entries.insert(m_Entries.begin(), Entry{ scene, view });
        if (m_Entries.size() > kMostScenes) m_Entries.resize(kMostScenes);
    }
}
