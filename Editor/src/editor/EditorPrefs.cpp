#include "dxpch.h"
#include "EditorPrefs.h"
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace DXEngine
{
    namespace
    {
        // strict float: the whole text must be a number (strtof alone would accept "1.5abc")
        bool ParseFloat(const std::string& text, float& out)
        {
            if (text.empty()) return false;
            char* end = nullptr;
            const float v = std::strtof(text.c_str(), &end);
            if (end == text.c_str() || *end != '\0') return false;
            if (!(v == v) || v > 1e9f || v < -1e9f) return false;       // NaN / absurd
            out = v;
            return true;
        }

        std::string Trim(const std::string& s)
        {
            const size_t a = s.find_first_not_of(" \t\r\n");
            if (a == std::string::npos) return std::string();
            const size_t b = s.find_last_not_of(" \t\r\n");
            return s.substr(a, b - a + 1);
        }
    }

    EditorPrefs ParseEditorPrefs(const std::string& text)
    {
        EditorPrefs prefs;
        std::istringstream in(text);
        std::string line;
        while (std::getline(in, line))
        {
            const size_t eq = line.find('=');
            if (eq == std::string::npos) continue;
            const std::string key = Trim(line.substr(0, eq));
            const std::string value = Trim(line.substr(eq + 1));
            if (key == "last_scene") { prefs.lastScene = value; continue; }          // the text settings (a path may contain '=')
            if (key == "build_folder") { prefs.buildFolder = value; continue; }
            if (key == "anti_aliasing") { prefs.antiAliasing.method = AntiAliasingFrom(value, prefs.antiAliasing.method); continue; }
            float v = 0.0f;
            if (!ParseFloat(value, v)) continue;
            if (key == "ui_scale"  && v >= 0.75f && v <= 2.5f)   prefs.uiScale = v;
            if (key == "fly_speed" && v >= 0.5f  && v <= 400.0f) prefs.flySpeed = v;
            if (key == "vsync"     && (v == 0.0f || v == 1.0f))  prefs.vsync = v == 1.0f;
            if (key == "sharpness" && v >= 0.0f && v <= 1.0f)    prefs.antiAliasing.sharpness = v;
            if (key == "render_scale" && v >= kMinRenderScale && v <= 1.0f) prefs.antiAliasing.renderScale = v;
            if (key == "water_mirror_steps" && v >= 0.0f && v <= 32.0f) prefs.waterMirrorSteps = static_cast<int>(v);
            if (key == "brush_size"     && v >= 0.5f && v <= 500.0f) prefs.brushSize = v;
            if (key == "brush_strength" && v >= 0.0f && v <= 1.0f)   prefs.brushStrength = v;
            if (key == "brush_falloff"  && v >= 0.0f && v <= 1.0f)   prefs.brushFalloff = v;
            if (key == "play_from"      && (v == 0.0f || v == 1.0f)) prefs.playFromEditorView = v == 1.0f;
            if (key == "show_bounds"    && (v == 0.0f || v == 1.0f)) prefs.showBounds = v == 1.0f;
            if (key == "show_collision" && (v == 0.0f || v == 1.0f)) prefs.showCollision = v == 1.0f;
            if (key == "show_screen" && (v == 0.0f || v == 1.0f)) prefs.showScreen = v == 1.0f;
            if (key == "sound_icons" && (v == 0.0f || v == 1.0f)) prefs.soundIcons = v == 1.0f;
            if (key == "path_icons" && (v == 0.0f || v == 1.0f)) prefs.pathIcons = v == 1.0f;
            if (key == "sound_muted" && (v == 0.0f || v == 1.0f)) prefs.soundMuted = v == 1.0f;
            if (key == "sound_volume" && v >= 0.0f && v <= 1.0f) prefs.soundVolume = v;
            if (key == "trigger_icons" && (v == 0.0f || v == 1.0f)) prefs.triggerIcons = v == 1.0f;
            if (key == "solid_when_placed" && (v == 0.0f || v == 1.0f)) prefs.solidWhenPlaced = v == 1.0f;
            if (key == "outline_width"  && v >= 1.0f && v <= 6.0f)   prefs.outlineWidth = v;
            if (key == "show_icons"     && v >= 0.0f && v <= 7.0f)   prefs.showIcons = static_cast<int>(v);
            if (key == "camera_preview" && (v == 0.0f || v == 1.0f)) prefs.cameraPreview = v == 1.0f;
        }
        return prefs;
    }

    std::string FormatEditorPrefs(const EditorPrefs& prefs)
    {
        char buffer[256];
        snprintf(buffer, sizeof(buffer), "ui_scale=%.3f\nfly_speed=%.3f\nvsync=%d\nbrush_size=%.3f\nbrush_strength=%.3f\nbrush_falloff=%.3f\n",
                 prefs.uiScale, prefs.flySpeed, prefs.vsync ? 1 : 0, prefs.brushSize, prefs.brushStrength, prefs.brushFalloff);
        std::string text = buffer;
        text += prefs.playFromEditorView ? "play_from=1\n" : "play_from=0\n";
        text += prefs.showCollision ? "show_collision=1\n" : "show_collision=0\n";
        text += prefs.showScreen ? "show_screen=1\n" : "show_screen=0\n";
        text += prefs.soundIcons ? "sound_icons=1\n" : "sound_icons=0\n";
        text += prefs.pathIcons ? "path_icons=1\n" : "path_icons=0\n";
        text += prefs.soundMuted ? "sound_muted=1\n" : "sound_muted=0\n";
        snprintf(buffer, sizeof(buffer), "sound_volume=%.3f\n", prefs.soundVolume);
        text += buffer;
        text += prefs.triggerIcons ? "trigger_icons=1\n" : "trigger_icons=0\n";
        text += prefs.solidWhenPlaced ? "solid_when_placed=1\n" : "solid_when_placed=0\n";
        text += prefs.showBounds ? "show_bounds=1\n" : "show_bounds=0\n";
        snprintf(buffer, sizeof(buffer), "outline_width=%.2f\nshow_icons=%d\ncamera_preview=%d\n", prefs.outlineWidth, prefs.showIcons, prefs.cameraPreview ? 1 : 0);
        text += buffer;
        snprintf(buffer, sizeof(buffer), "anti_aliasing=%s\nsharpness=%.3f\nrender_scale=%.2f\nwater_mirror_steps=%d\n", AntiAliasingId(prefs.antiAliasing.method), prefs.antiAliasing.sharpness, prefs.antiAliasing.renderScale, prefs.waterMirrorSteps);
        text += buffer;
        if (!prefs.lastScene.empty()) text += "last_scene=" + prefs.lastScene + "\n";
        if (!prefs.buildFolder.empty()) text += "build_folder=" + prefs.buildFolder + "\n";
        return text;
    }

    EditorPrefs LoadEditorPrefs(const char* path)
    {
        std::ifstream file(path);
        if (!file) return EditorPrefs();
        std::stringstream text;
        text << file.rdbuf();
        return ParseEditorPrefs(text.str());
    }

    void SaveEditorPrefs(const EditorPrefs& prefs, const char* path)
    {
        std::error_code ec;
        if (const std::filesystem::path folder = std::filesystem::path(path).parent_path(); !folder.empty())
            std::filesystem::create_directories(folder, ec);
        std::ofstream file(path, std::ios::trunc);
        if (file) file << FormatEditorPrefs(prefs);
    }
}
