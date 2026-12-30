#include "dxpch.h"
#include "ProjectPrograms.h"
#include <algorithm>
#include <array>
#include <fstream>

namespace DXEngine::ProjectPrograms
{
    namespace fs = std::filesystem;

    namespace
    {
        fs::path FromUtf8(std::string_view text) { return fs::path(std::u8string(text.begin(), text.end())); }

        std::string Text(const fs::path& path)
        {
            const std::u8string s = path.generic_u8string();
            return std::string(s.begin(), s.end());
        }

        std::wstring Key(const fs::path& path)
        {
            std::error_code ec;
            fs::path p = fs::absolute(path, ec).lexically_normal();
            if (!p.has_filename()) p = p.parent_path();
            std::wstring key = p.wstring();
            std::transform(key.begin(), key.end(), key.begin(), [](wchar_t c) { return static_cast<wchar_t>(towlower(c)); });
            return key;
        }

        bool IsThere(const fs::path& file)
        {
            std::error_code ec;
            return !file.empty() && fs::is_regular_file(file, ec);
        }

        // Nothing when there is no such file.
        std::optional<fs::file_time_type> TimeOf(const fs::path& file)
        {
            std::error_code ec;
            const fs::file_time_type time = file.empty() ? fs::file_time_type{} : fs::last_write_time(file, ec);
            return file.empty() || ec ? std::nullopt : std::optional(time);
        }

        std::string HowToBuild(const fs::path& project, const List& list, const Programs* own)
        {
            if (list.file.empty()) return "This editor does not know the build it came from: build the project's own editor from the engine's source (README, \"Code of a game's own\").";
            const std::string build = Text(list.BuildFolder()), configuration = list.Configuration();
            if (own) return "Tools > Code > Build code (Ctrl+B). Or by hand, build " + own->name + "Editor (" + configuration + "): cmake --build \"" + build + "\" --config " + configuration + " --target " + own->name + "Editor";
            return "Tools > Code > Build code (Ctrl+B). Or by hand: the build does not know the project yet, tell it once: cmake \"-DDXENGINE_ADD_PROJECT=" + Text(project) + "\" \"" + build
                 + "\"   and then build its editor (README, \"Code of a game's own\").";
        }
    }

    bool Same(const fs::path& a, const fs::path& b)
    {
        if (a.empty() || b.empty()) return false;
        if (Key(a) == Key(b)) return true;
        std::error_code ec;
        return fs::equivalent(a, b, ec) && !ec;                              // (by way of a link; false when one is not there)
    }

    // ---------------------------------------------------------------- the list
    std::string List::Configuration() const { return Text(file.stem()); }
    fs::path List::BuildFolder() const { return file.parent_path().parent_path(); }

    const Programs* List::Of(const fs::path& project) const
    {
        for (const Programs& p : programs) if (Same(p.project, project)) return &p;
        return nullptr;
    }

    const Programs* List::WithEditor(const fs::path& editor) const
    {
        for (const Programs& p : programs) if (Same(p.editor, editor)) return &p;
        return nullptr;
    }

    const Programs* List::Engine() const
    {
        for (const Programs& p : programs) if (p.project.empty()) return &p;
        return nullptr;
    }

    List Read(const fs::path& file)
    {
        List list;
        if (!IsThere(file)) return list;
        list.file = file;
        std::ifstream in(file, std::ios::binary);                            // UTF-8, as CMake writes it
        std::string line;
        while (std::getline(in, line))
        {
            while (!line.empty() && line.back() == '\r') line.pop_back();
            std::array<std::string, 4> part;                                 // (no | in a Windows path)
            size_t count = 0, at = 0;
            for (; count < part.size(); ++count)
            {
                const size_t end = line.find('|', at);
                part[count] = line.substr(at, end == std::string::npos ? end : end - at);
                if (end == std::string::npos) { ++count; break; }
                at = end + 1;
            }
            if (count != part.size() || part[1].empty() || part[2].empty()) continue;
            list.programs.push_back({ FromUtf8(part[0]), part[1], FromUtf8(part[2]), FromUtf8(part[3]) });
        }
        return list;
    }

    List Known()
    {
#ifdef DX_PROGRAM_LIST
        return Read(FromUtf8(DX_PROGRAM_LIST));                              // (Editor/CMakeLists.txt)
#else
        return {};
#endif
    }

    const Running& ThisEditor()
    {
        static const Running running = []
        {
            Running r;
            wchar_t exe[MAX_PATH];
            const DWORD length = GetModuleFileNameW(nullptr, exe, MAX_PATH);
            if (length > 0 && length < MAX_PATH) r.editor = exe;
            r.built = TimeOf(r.editor).value_or(fs::file_time_type{});
            return r;
        }();
        return running;
    }

    // ---------------------------------------------------------------- the answers
    std::optional<fs::file_time_type> CodeChanged(const fs::path& project)
    {
        std::error_code ec;
        std::optional<fs::file_time_type> newest;
        bool any = false;
        for (fs::recursive_directory_iterator it(project / "code", fs::directory_options::skip_permission_denied, ec), end; !ec && it != end; it.increment(ec))
        {
            std::wstring extension = it->path().extension().wstring();
            std::transform(extension.begin(), extension.end(), extension.begin(), [](wchar_t c) { return static_cast<wchar_t>(towlower(c)); });
            if (extension != L".cpp" && extension != L".h") continue;
            std::error_code none;
            if (!it->is_regular_file(none)) continue;
            any |= extension == L".cpp";
            const fs::file_time_type time = it->last_write_time(none);
            if (!none && (!newest || time > *newest)) newest = time;
        }
        return any ? newest : std::nullopt;
    }

    fs::path EditorFor(const fs::path& project, const List& list, const Running& running)
    {
        const Programs* own = CodeChanged(project) ? list.Of(project) : nullptr;
        if (own && IsThere(own->editor)) return own->editor;
        // the engine's, unless that one is running already; an editor with the code of (another) project in it is for that one only
        const Programs* mine = list.WithEditor(running.editor);
        const bool foreign = mine && !mine->project.empty() && mine != own;
        if (const Programs* engine = list.Engine(); foreign && engine && IsThere(engine->editor)) return engine->editor;
        return running.editor;
    }

    State Look(const fs::path& project, const List& list, const Running& running)
    {
        State s;
        const Programs* mine = list.WithEditor(running.editor);
        const std::optional<fs::file_time_type> changed = CodeChanged(project);
        s.hasCode = changed.has_value();
        if (!s.hasCode)
        {
            if (!mine || mine->project.empty() || Same(mine->project, project)) return s;
            s.sign = "Another project's code";
            s.what = "This editor has the code of another project in it (" + mine->name + ")";
            s.todo = "Open the project with File > Open Project, or with the engine's own editor.";
            return s;
        }

        const Programs* own = list.Of(project);
        if (!own || !Same(own->editor, running.editor))
        {
            s.current = false;
            const std::optional<fs::file_time_type> there = own ? TimeOf(own->editor) : std::nullopt;
            s.restart = there && *there >= *changed;
            s.sign = "Code missing";
            s.what = "This editor does not have the project's own code: its components and systems are missing";
            s.todo = s.restart ? "Tools > Code > Restart with the new code. The editor that has it: " + Text(own->editor) + ". To debug it, start " + own->name + "Editor from Visual Studio."
                                                 : HowToBuild(project, list, own);
            return s;
        }
        if (*changed <= running.built) return s;
        s.current = false;
        s.sign = "Old code";
        if (const std::optional<fs::file_time_type> there = TimeOf(own->editor); there && *there >= *changed)
        {
            s.what = "The project's code was built after this editor started: it still runs the old code";
            s.restart = true;
            s.todo = "Tools > Code > Restart with the new code, or close the editor and start it again.";
            return s;
        }
        s.what = "The project's code was changed after this editor was built: it runs the old code";
        s.todo = HowToBuild(project, list, own);
        return s;
    }

    Game GameFor(const fs::path& project, const List& list, const Running& running)
    {
        if (const std::optional<fs::file_time_type> changed = CodeChanged(project))
        {
            const Programs* own = list.Of(project);
            const std::optional<fs::file_time_type> built = own ? TimeOf(own->game) : std::nullopt;
            if (!built) return { {}, "The project has code of its own, and no Game.exe has it yet. " + HowToBuild(project, list, own) };
            if (*built < *changed) return { {}, "The project's code was changed after its Game.exe was built. " + HowToBuild(project, list, own) };
            return { own->game, {} };
        }

        // No code: the engine's. Beside this editor, unless that one is another project's; else where the build has it.
        const Programs* mine = list.WithEditor(running.editor);
        const fs::path beside = running.editor.parent_path() / "Game.exe";
        if ((!mine || mine->project.empty()) && IsThere(beside)) return { beside, {} };
        if (const Programs* engine = list.Engine(); engine && IsThere(engine->game)) return { engine->game, {} };
        return { {}, "Game.exe was not found (build the Game target first)." };
    }
}
