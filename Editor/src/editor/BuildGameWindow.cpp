#include "dxpch.h"
#include "BuildGameWindow.h"
#include "AssetPicker.h"
#include "EditorTheme.h"
#include "PropertyGrid.h"
#include "SceneIO.h"
#include "assets/AssetIds.h"
#include "assets/AssetNames.h"
#include "core/BusyWork.h"
#include "game/GameProject.h"
#include <algorithm>
#include <cstdio>

#include "imgui.h"

namespace DXEngine
{
    namespace
    {
        const ImVec4 kBad(1.0f, 0.55f, 0.35f, 1.0f);

        std::string Size(uint64_t bytes)
        {
            char text[32];
            const double mb = static_cast<double>(bytes) / (1024.0 * 1024.0);
            if (mb >= 1024.0) std::snprintf(text, sizeof text, "%.1f GB", mb / 1024.0);
            else std::snprintf(text, sizeof text, mb < 10.0 ? "%.1f MB" : "%.0f MB", mb);
            return text;
        }

        bool TextRow(const char* label, std::string& value, const char* hint, const char* tooltip)
        {
            char buffer[256];
            std::snprintf(buffer, sizeof buffer, "%s", value.c_str());
            PropertyGrid::Label(label, tooltip);
            ImGui::PushID(label);
            const bool changed = ImGui::InputTextWithHint("##value", hint, buffer, sizeof buffer);
            ImGui::PopID();
            if (changed) value = buffer;
            return changed;
        }

        std::string Several(size_t n, const char* one, const char* many) { return std::to_string(n) + " " + (n == 1 ? one : many); }
    }

    BuildGameWindow::~BuildGameWindow()
    {
        if (m_Job)
        {
            m_Job->stop = true;
            if (m_Job->thread.joinable()) m_Job->thread.join();
        }
    }

    // ---------------------------------------------------------------- the settings
    void BuildGameWindow::SetProject(const std::string& root, const std::string& folder)
    {
        m_Root = root;
        m_Folder = folder;
        ReadProject();
    }

    void BuildGameWindow::ReadProject()
    {
        const Project::Opened opened = Project::Open(m_Root);
        m_File = opened.ok ? opened.file : std::filesystem::path();
        if (opened.ok) m_Info = opened.info;
        std::error_code ec;
        m_FileTime = opened.ok ? std::filesystem::last_write_time(m_File, ec) : std::filesystem::file_time_type{};
    }

    void BuildGameWindow::Keep()
    {
        m_Changed = false;
        if (m_File.empty()) return;
        if (const std::string error = Project::Save(m_File, m_Info); !error.empty()) { m_Message = error; m_MessageIsBad = true; if (m_Hooks.log) m_Hooks.log("build: " + error, true); }
        std::error_code ec;
        m_FileTime = std::filesystem::last_write_time(m_File, ec);
    }

    std::string BuildGameWindow::StartScene() const
    {
        return !m_Info.startScene.empty() ? m_Info.startScene : m_Hooks.openScene ? m_Hooks.openScene() : std::string();
    }

    void BuildGameWindow::LookAtScenes()
    {
        using namespace std::chrono_literals;
        const auto now = std::chrono::steady_clock::now();
        if (m_Looking.valid())
        {
            if (m_Looking.wait_for(0s) != std::future_status::ready) return;
            m_Scenes = m_Looking.get();
            m_Looked = now;
        }
        const std::string start = StartScene();
        if (start == m_ScenesOf && !m_Appearing && now - m_Looked < 3s) return;
        if (start != m_ScenesOf) m_Scenes.clear();
        m_ScenesOf = start;
        // (read again every few seconds while the window is open: a door may lead elsewhere since. In the background: a scene can be large.)
        m_Looking = std::async(std::launch::async, [start, root = m_Root]
        {
            return SceneFiles::From(start, [&root](const std::string& stored, std::string& text) { if (!SceneIO::ReadTextFile(AssetNames::FromStoredPath(stored, root), text).ok) return false; text = AssetIds(root).Read(text); return true; });
        });
    }

    // ---------------------------------------------------------------- the build
    bool BuildGameWindow::Build()
    {
        if (m_Job) return false;
        const auto no = [this](const std::string& why) { m_Message = why; m_MessageIsBad = true; return false; };
        if (m_Changed) Keep();
        if (m_Hooks.refuse)
            if (const std::string why = m_Hooks.refuse(); !why.empty())
            {
                if (m_Hooks.log) m_Hooks.log("build: " + why, true);         // (with what to type: it can be copied from there)
                return no(why);
            }
        if (m_Folder.empty()) return no("Choose the folder to build into.");
        if (m_Hooks.save && !m_Hooks.save()) return no("Save the scene first: the game is made of the saved files.");
        const std::string start = StartScene();
        if (start.empty()) return no("Choose the scene the game starts in.");

        GameBuild::Options options;
        if (m_Hooks.fill) m_Hooks.fill(options);
        if (options.executable.empty()) return no("Game.exe was not found (build the Game target first).");
        const ProjectInfo::Game& game = m_Info.game;
        options.output = m_Folder;
        options.projectRoot = m_Root;
        options.scene = AssetNames::FromStoredPath(start, m_Root);
        options.title = !game.title.empty() ? game.title : !m_Info.name.empty() ? m_Info.name : std::filesystem::path(start).stem().string();
        options.programName = options.title;
        if (!game.icon.empty()) options.icon = AssetNames::FromStoredPath(game.icon, m_Root);
        options.loadingPicture = game.loadingPicture;
        options.sound = game.sound;
        options.layers = game.layers;
        options.width = game.width;
        options.height = game.height;
        options.fullScreen = game.fullScreen;

        m_Message.clear();
        m_Job = std::make_unique<Job>();
        Job& job = *m_Job;
        job.folder = m_Folder;
        job.task = BusyWork::Start("Building the game");
        options.stop = &job.stop;
        options.progress = [&job](const std::string& what, uint64_t done, uint64_t total)
        {
            job.task->Progress(static_cast<size_t>(done >> 10), static_cast<size_t>(total >> 10));
            const std::lock_guard lock(job.mutex);
            job.what = what;
            job.at = done;
            job.total = total;
        };
        job.thread = std::thread([&job, options]
        {
            GameBuild::Result result;
            try { result = GameBuild::Build(options); }
            catch (const std::exception& e) { result.ok = false; result.error = e.what(); }      // (a disk that is pulled out, no memory)
            job.result = std::move(result);
            job.done = true;
        });
        return true;
    }

    void BuildGameWindow::Update()
    {
        if (!m_Job || !m_Job->done) return;
        m_Job->thread.join();
        const std::unique_ptr<Job> job = std::move(m_Job);
        m_Last = std::move(job->result);
        const auto log = [this](const std::string& line, bool warning) { if (m_Hooks.log) m_Hooks.log("build: " + line, warning); };
        for (const std::string& w : m_Last.warnings) log(w, true);
        m_MessageIsBad = !m_Last.ok;
        if (m_Last.stopped) m_Message = "The build was stopped. Building again goes on from there.";
        else if (!m_Last.ok) m_Message = "It did not work: " + m_Last.error;
        else
        {
            m_Message = "Built: " + Several(m_Last.scenes, "scene", "scenes") + ", " + Size(m_Last.bytes) + ". "
                      + (m_Last.written == 0 ? std::string("Nothing had changed") : Several(m_Last.written, "file was", "files were") + " new or changed (" + Size(m_Last.bytesWritten) + ")")
                      + (m_Last.removed.empty() ? "." : ", " + Several(m_Last.removed.size(), "is", "are") + " not needed any more and gone.");
            if (m_Hooks.built) m_Hooks.built(job->folder);
        }
        log(m_Message, !m_Last.ok);
        if (m_Hooks.notify)
            m_Hooks.notify(m_Last.ok ? "Game built in " + job->folder + (m_Last.warnings.empty() ? std::string() : "  (" + Several(m_Last.warnings.size(), "warning", "warnings") + ")") : "Build Game: " + m_Message);
    }

    // ---------------------------------------------------------------- the window
    void BuildGameWindow::OnImGui()
    {
        if (!m_Open) return;
        const float scale = EditorTheme::Scale();
        if (m_Appearing)
        {
            ReadProject();
            ImGui::SetNextWindowFocus();
        }
        else if (std::error_code ec; !m_Changed && !m_File.empty() && std::filesystem::last_write_time(m_File, ec) != m_FileTime && !ec)
            ReadProject();                                                    // (a scene or a picture it names was renamed)
        ImGui::SetNextWindowSize(ImVec2(520.0f * scale, 560.0f * scale), ImGuiCond_FirstUseEver);
        const ImGuiViewport* view = ImGui::GetMainViewport();
        ImGui::SetNextWindowPos(ImVec2(view->WorkPos.x + view->WorkSize.x * 0.5f, view->WorkPos.y + view->WorkSize.y * 0.5f), ImGuiCond_FirstUseEver, ImVec2(0.5f, 0.5f));
        if (ImGui::Begin(kWindowTitle, &m_Open, ImGuiWindowFlags_NoDocking))
        {
            LookAtScenes();
            m_Appearing = false;
            DrawSettings();
            DrawScenes();
            DrawBuild();
        }
        ImGui::End();
        if (m_Changed && (!ImGui::IsAnyItemActive() || !m_Open)) Keep();      // (not at every letter)
    }

    void BuildGameWindow::DrawSettings()
    {
        ProjectInfo::Game& game = m_Info.game;
        if (!PropertyGrid::Begin("build game")) return;
        m_Changed |= TextRow("Title", game.title, m_Info.name.c_str(), "On the window, and the name of the program");
        AssetPicker::Options scene;
        scene.kind = AssetPicker::Kind::Scene;
        scene.importFolder = "scenes";
        scene.tooltip = "Every scene that its Scene doors lead to goes along";
        const std::string open = m_Hooks.openScene ? m_Hooks.openScene() : std::string();
        const std::string emptyText = open.empty() ? "The open scene" : "The open one: " + std::filesystem::path(open).stem().string();
        scene.emptyText = emptyText.c_str();
        m_Changed |= AssetPicker::Row("Starts in", m_Info.startScene, scene);
        AssetPicker::Options picture;
        picture.tooltip = "Of the program, its window and the task bar. A square picture of 256 x 256 or more is best.";
        picture.emptyText = "The engine's";
        m_Changed |= AssetPicker::Row("Icon", game.icon, picture);
        picture.tooltip = "Shown while a scene is loaded, as large as fits. Without one the screen has the colour of the Scene door.";
        picture.emptyText = "None";
        m_Changed |= AssetPicker::Row("Loading picture", game.loadingPicture, picture);

        m_Changed |= PropertyGrid::Checkbox("Full screen", game.fullScreen, "The game starts on the whole screen. Alt + Enter changes it while it runs.");
        PropertyGrid::Label("Window", "How large the picture is in a window (never larger than the screen has room for)");
        int size[2] = { game.width, game.height };
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - ImGui::GetFrameHeight() - ImGui::GetStyle().ItemInnerSpacing.x);
        if (ImGui::InputInt2("##size", size)) { game.width = size[0]; game.height = size[1]; m_Changed = true; }
        if (ImGui::IsItemDeactivated())
        {
            game.width = std::clamp(game.width, GameProject::kLeastWidth, GameProject::kMostSize);
            game.height = std::clamp(game.height, GameProject::kLeastHeight, GameProject::kMostSize);
        }
        ImGui::SameLine(0.0f, ImGui::GetStyle().ItemInnerSpacing.x);
        if (ImGui::BeginCombo("##sizes", nullptr, ImGuiComboFlags_NoPreview | ImGuiComboFlags_PopupAlignLeft))
        {
            static constexpr int kSizes[][2] = { { 1280, 720 }, { 1366, 768 }, { 1600, 900 }, { 1920, 1080 }, { 2560, 1440 }, { 3840, 2160 } };
            for (const auto& s : kSizes)
            {
                char text[32];
                std::snprintf(text, sizeof text, "%d x %d", s[0], s[1]);
                if (ImGui::Selectable(text, game.width == s[0] && game.height == s[1])) { game.width = s[0]; game.height = s[1]; m_Changed = true; }
            }
            ImGui::EndCombo();
        }

        PropertyGrid::Label("Build into", "A folder of its own, outside the project. Building into it again writes only what changed.");
        const float browse = ImGui::CalcTextSize("Browse...").x + ImGui::GetStyle().FramePadding.x * 2.0f;
        char folder[512];
        std::snprintf(folder, sizeof folder, "%s", m_Folder.c_str());
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - browse - ImGui::GetStyle().ItemInnerSpacing.x);
        if (ImGui::InputTextWithHint("##folder", "A folder", folder, sizeof folder)) m_Folder = folder;
        ImGui::SameLine(0.0f, ImGui::GetStyle().ItemInnerSpacing.x);
        if (ImGui::Button("Browse...") && m_Hooks.pickFolder)
            if (const std::string chosen = m_Hooks.pickFolder(); !chosen.empty()) m_Folder = chosen;
        PropertyGrid::End();
    }

    void BuildGameWindow::DrawScenes()
    {
        ImGui::Spacing();
        const std::string start = StartScene();
        if (start.empty()) { ImGui::TextDisabled("Choose the scene the game starts in."); return; }
        if (m_Scenes.empty()) { ImGui::TextDisabled("Looking at the scenes..."); return; }
        const size_t found = static_cast<size_t>(std::count_if(m_Scenes.begin(), m_Scenes.end(), [](const SceneFiles::Reached& s) { return s.found; }));
        ImGui::TextUnformatted(found <= 1 ? "The scene in the game" : (std::to_string(found) + " scenes in the game").c_str());
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("The start scene, and every scene that Scene doors lead to from there");
        const float room = ImGui::GetContentRegionAvail().y - ImGui::GetFrameHeightWithSpacing() * 4.0f;
        if (ImGui::BeginChild("##scenes", ImVec2(0.0f, std::max(ImGui::GetTextLineHeightWithSpacing() * 4.0f, room)), ImGuiChildFlags_Borders))
            for (const SceneFiles::Reached& scene : m_Scenes)
            {
                if (scene.found) ImGui::TextUnformatted(scene.scene.c_str());
                else ImGui::TextColored(kBad, "%s  (not there)", scene.scene.c_str());
                ImGui::PushStyleColor(ImGuiCol_Text, kBad);
                for (const std::string& problem : scene.problems) { ImGui::Indent(); ImGui::TextWrapped("%s", problem.c_str()); ImGui::Unindent(); }
                ImGui::PopStyleColor();
            }
        ImGui::EndChild();
    }

    void BuildGameWindow::DrawBuild()
    {
        if (m_Job)
        {
            std::string what;
            uint64_t at = 0, total = 0;
            { const std::lock_guard lock(m_Job->mutex); what = m_Job->what; at = m_Job->at; total = m_Job->total; }
            const std::string text = total ? Size(at) + " of " + Size(total) : std::string("Looking for what the game needs");
            const float stop = ImGui::CalcTextSize("Stop").x + ImGui::GetStyle().FramePadding.x * 2.0f;
            const float done = total ? static_cast<float>(static_cast<double>(at) / static_cast<double>(total)) : -static_cast<float>(ImGui::GetTime());
            ImGui::ProgressBar(done, ImVec2(ImGui::GetContentRegionAvail().x - stop - ImGui::GetStyle().ItemSpacing.x, 0.0f), text.c_str());
            ImGui::SameLine();
            ImGui::BeginDisabled(m_Job->stop);
            if (ImGui::Button("Stop")) StopBuild();
            ImGui::EndDisabled();
            ImGui::TextDisabled("%s", what.c_str());
            return;
        }
        if (ImGui::Button("Build")) Build();
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Saves the open scene, then builds the game in the background");
        std::error_code ec;
        if (m_Last.ok && !m_Last.program.empty() && std::filesystem::exists(m_Last.program, ec))
        {
            ImGui::SameLine();
            if (ImGui::Button("Start the game") && m_Hooks.start) m_Hooks.start(m_Last.program.generic_string());
            ImGui::SameLine();
            if (ImGui::Button("Show in Explorer") && m_Hooks.showInExplorer) m_Hooks.showInExplorer(m_Last.program.generic_string());
        }
        if (!m_Message.empty())
        {
            if (m_MessageIsBad) ImGui::PushStyleColor(ImGuiCol_Text, kBad);
            ImGui::TextWrapped("%s", m_Message.c_str());
            if (m_MessageIsBad) ImGui::PopStyleColor();
        }
        ImGui::PushStyleColor(ImGuiCol_Text, kBad);
        for (const std::string& w : m_Last.warnings) ImGui::TextWrapped("%s", w.c_str());
        ImGui::PopStyleColor();
    }
}
