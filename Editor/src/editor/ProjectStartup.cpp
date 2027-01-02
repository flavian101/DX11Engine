#include "dxpch.h"
#include "ProjectStartup.h"
#include "ProjectPrograms.h"
#include "assets/EngineRoot.h"
#include "assets/AssetNames.h"
#include "project/Project.h"
#include "core/Log.h"
#include <algorithm>
#include <fstream>
#include <shellapi.h>
#include <shlobj.h>

namespace DXEngine::ProjectStartup
{
    namespace fs = std::filesystem;

    namespace
    {
        fs::path g_Current;

        fs::path KnownFolder(REFKNOWNFOLDERID id)
        {
            PWSTR path = nullptr;
            fs::path result;
            if (SUCCEEDED(SHGetKnownFolderPath(id, KF_FLAG_DEFAULT, nullptr, &path)) && path) result = path;
            CoTaskMemFree(path);
            return result;
        }

        // One spelling per folder: absolute, normal, no trailing separator; compared without case (Windows paths).
        fs::path Normal(const fs::path& folder)
        {
            std::error_code ec;
            fs::path p = fs::absolute(folder, ec).lexically_normal();
            if (!p.has_filename()) p = p.parent_path();
            return p;
        }

        std::wstring Key(const fs::path& folder)
        {
            std::wstring k = Normal(folder).wstring();
            std::transform(k.begin(), k.end(), k.begin(), [](wchar_t c) { return static_cast<wchar_t>(towlower(c)); });
            return k;
        }

        // The process may be gone already, and then there is nothing to wait for. One that hangs as it closes is not waited for for ever.
        void WaitFor(unsigned long process)
        {
            if (process == 0) return;
            if (const HANDLE old = OpenProcess(SYNCHRONIZE, FALSE, process))
            {
                if (WaitForSingleObject(old, 30000) != WAIT_OBJECT_0) Log::Warning("Project", "the editor before this one has not closed yet: its last settings may be missing");
                CloseHandle(old);
            }
        }

        bool Start(const fs::path& editor, const fs::path& project, unsigned long after, std::string* error)
        {
            std::wstring commandLine = CommandLine(editor, project, after);
            const std::wstring folder = editor.parent_path().wstring();
            STARTUPINFOW si{};
            si.cb = sizeof(si);
            PROCESS_INFORMATION pi{};
            if (!CreateProcessW(editor.c_str(), commandLine.data(), nullptr, nullptr, FALSE, 0, nullptr, folder.c_str(), &si, &pi))
            {
                if (error) *error = "the editor could not be started (error " + std::to_string(GetLastError()) + ")";
                return false;
            }
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
            return true;
        }
    }

    bool StayArgument(const std::vector<std::wstring>& args)
    {
        return std::find(args.begin() + (args.empty() ? 0 : 1), args.end(), L"--stay") != args.end();
    }

    unsigned long AfterArgument(const std::vector<std::wstring>& args)
    {
        for (size_t i = 1; i + 1 < args.size(); ++i)
            if (args[i] == L"--after") return std::wcstoul(args[i + 1].c_str(), nullptr, 10);
        return 0;
    }

    std::wstring CommandLine(const fs::path& editor, const fs::path& project, unsigned long after)
    {
        // (forward slashes: a \ before the closing quote, as in "D:\", would take the quote into the name)
        return L"\"" + editor.wstring() + L"\" --project \"" + Normal(project).generic_wstring() + L"\" --stay" + (after ? L" --after " + std::to_wstring(after) : std::wstring());
    }

    fs::path ProjectArgument(const std::vector<std::wstring>& args)
    {
        for (size_t i = 1; i < args.size(); ++i)
        {
            if (args[i] == L"--project" || args[i] == L"-project") return i + 1 < args.size() ? fs::path(args[i + 1]) : fs::path();
            if (args[i] == L"--after") { ++i; continue; }
            const fs::path p(args[i]);
            std::wstring ext = p.extension().wstring();
            std::transform(ext.begin(), ext.end(), ext.begin(), [](wchar_t c) { return static_cast<wchar_t>(towlower(c)); });
            if (ext == L".dxproject") return p;
            if (!args[i].empty() && args[i][0] != L'-') return p;           // a folder, as a shortcut may name it
        }
        return {};
    }

    fs::path RecentFile()
    {
        const fs::path local = KnownFolder(FOLDERID_LocalAppData);
        return local.empty() ? fs::path() : local / "Somnium Engine" / "recent_projects.txt";
    }

    fs::path OldRecentFile()
    {
        const fs::path local = KnownFolder(FOLDERID_LocalAppData);
        return local.empty() ? fs::path() : local / "DXEngine" / "recent_projects.txt";
    }

    std::vector<fs::path> LoadRecent(const fs::path& file)
    {
        std::vector<fs::path> folders;
        std::ifstream in(file, std::ios::binary);                         // UTF-8, as SaveRecent writes it
        std::string line;
        while (std::getline(in, line))
        {
            while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
            if (!line.empty()) folders.push_back(fs::path(std::u8string(line.begin(), line.end())));
            if (folders.size() == kMaxRecent) break;
        }
        return folders;
    }

    bool SaveRecent(const fs::path& file, const std::vector<fs::path>& folders)
    {
        if (file.empty()) return false;
        std::error_code ec;
        fs::create_directories(file.parent_path(), ec);
        std::ofstream out(file, std::ios::binary | std::ios::trunc);       // UTF-8, one folder per line
        for (const fs::path& f : folders)
        {
            const std::u8string text = f.generic_u8string();
            out << std::string(text.begin(), text.end()) << "\n";
        }
        return static_cast<bool>(out);
    }

    void PushRecent(std::vector<fs::path>& folders, const fs::path& folder)
    {
        const std::wstring key = Key(folder);
        folders.erase(std::remove_if(folders.begin(), folders.end(), [&](const fs::path& f) { return Key(f) == key; }), folders.end());
        folders.insert(folders.begin(), Normal(folder));
        if (folders.size() > kMaxRecent) folders.resize(kMaxRecent);
    }

    fs::path DefaultProjectFolder()
    {
        fs::path documents = KnownFolder(FOLDERID_Documents);
        if (documents.empty()) documents = fs::temp_directory_path();
        const fs::path folder = documents / "Somnium Engine Projects" / "My Project", old = documents / "DXEngine Projects" / "My Project";
        return !Project::IsProject(folder) && Project::IsProject(old) ? old : folder;
    }

    Choice Choose(const fs::path& argument, const std::vector<fs::path>& recent, const fs::path& fallback)
    {
        Choice c;
        if (!argument.empty())
        {
            if (const std::optional<fs::path> folder = Project::FolderOf(argument))
            {
                c.folder = *folder;
                c.why = "named on the command line";
                return c;
            }
            c.error = "'" + argument.generic_string() + "' is not a project (no " + Project::kExtension + " file there)";
        }
        for (const fs::path& f : recent)
            if (Project::IsProject(f)) { c.folder = Normal(f); c.why = "the last project"; return c; }

        if (fallback.empty()) return c;
        if (Project::IsProject(fallback)) { c.folder = Normal(fallback); c.why = "the default project"; return c; }
        const Project::Opened made = Project::Create(fallback, "My Project");
        if (!made.ok)
        {
            c.error += (c.error.empty() ? "" : "; ") + std::string("the default project could not be made: ") + made.error;
            return c;
        }
        c.folder = made.folder;
        c.created = true;
        c.why = "a new project";
        return c;
    }

    void CarryOverEditorState(const fs::path& engineRoot, const fs::path& project, const std::vector<std::string>& files)
    {
        std::error_code ec;
        const fs::path state = project / kStateFolder;
        fs::create_directories(state, ec);
        if (Normal(engineRoot) == Normal(project)) return;               // the engine's folder itself: its files are where they are
        for (const std::string& name : files)
            if (!fs::exists(state / name, ec) && fs::is_regular_file(engineRoot / name, ec))
                fs::copy_file(engineRoot / name, state / name, ec);
    }

    bool EnterAtStartup()
    {
        const ProjectPrograms::Running& running = ProjectPrograms::ThisEditor();     // (now: a build may put a new file in its place later)
        std::vector<std::wstring> args;
        int count = 0;
        if (LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &count))
        {
            for (int i = 0; i < count; ++i) args.emplace_back(argv[i]);
            LocalFree(argv);
        }

        WaitFor(AfterArgument(args));
        const fs::path recentFile = RecentFile();
        std::error_code ec;
        std::vector<fs::path> recent = LoadRecent(fs::exists(recentFile, ec) ? recentFile : OldRecentFile());
        const Choice choice = Choose(ProjectArgument(args), recent, DefaultProjectFolder());
        if (!choice.error.empty()) Log::Warning("Project", choice.error);
        if (!choice.folder.empty() && !StayArgument(args) && !IsDebuggerPresent())
        {
            const fs::path editor = ProjectPrograms::EditorFor(choice.folder, ProjectPrograms::Known(), running);
            std::string error;
            if (!editor.empty() && !ProjectPrograms::Same(editor, running.editor))
            {
                if (Start(editor, choice.folder, 0, &error)) return false;
                Log::Warning("Project", "'" + editor.generic_string() + "' should open this project: " + error);
            }
        }
        if (choice.folder.empty() || !Project::Enter(choice.folder))
        {
            Log::Error("Project", "no project could be opened: the editor works in the engine's folder (" + EngineRoot::Get().generic_string() + ")");
            g_Current.clear();
            return true;
        }

        g_Current = choice.folder;
        PushRecent(recent, choice.folder);
        SaveRecent(recentFile, recent);
        CarryOverEditorState(EngineRoot::Get(), choice.folder, { "editor_layout_v3.ini", "editor_prefs.ini", "editor_views.ini" });
        Log::Info("Project", "opened '" + choice.folder.generic_string() + "' (" + choice.why + ")");
        return true;
    }

    std::string StartingScene(const fs::path& project, const std::string& lastScene)
    {
        const auto there = [&](const std::string& stored)
        {
            std::error_code ec;
            return !stored.empty() && fs::is_regular_file(AssetNames::FromStoredPath(stored, project.generic_string()), ec);
        };
        if (there(lastScene)) return lastScene;
        const Project::Opened opened = Project::Open(project);
        return opened.ok && there(opened.info.startScene) ? opened.info.startScene : std::string();
    }

    const fs::path& Current() { return g_Current; }

    bool Relaunch(const fs::path& project, std::string* error)
    {
        const fs::path editor = ProjectPrograms::EditorFor(project, ProjectPrograms::Known(), ProjectPrograms::ThisEditor());
        if (editor.empty()) { if (error) *error = "the editor's own path is not known"; return false; }
        return Start(editor, project, GetCurrentProcessId(), error);
    }
}
