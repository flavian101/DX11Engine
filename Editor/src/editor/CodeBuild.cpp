#include "dxpch.h"
#include "CodeBuild.h"
#include "BackgroundProgram.h"
#include "CompilerOutput.h"
#include "project/Project.h"
#include "core/BusyWork.h"
#include "core/Log.h"
#include <algorithm>
#include <cctype>
#include <fstream>
#include <map>
#include <set>
#include <sstream>

namespace DXEngine
{
    namespace fs = std::filesystem;

    namespace
    {
        constexpr const char* kCategory = "Code";

        fs::path FromUtf8(std::string_view text) { return fs::path(std::u8string(text.begin(), text.end())); }

        std::string Text(const fs::path& path)
        {
            const std::u8string s = path.generic_u8string();
            return std::string(s.begin(), s.end());
        }

        bool IsFile(const fs::path& p) { std::error_code ec; return !p.empty() && fs::is_regular_file(p, ec); }

        // NAME:TYPE=value
        std::map<std::string, std::string> ReadCache(const fs::path& file)
        {
            std::map<std::string, std::string> values;
            std::ifstream in(file, std::ios::binary);
            std::string line;
            while (std::getline(in, line))
            {
                while (!line.empty() && line.back() == '\r') line.pop_back();
                if (line.empty() || line[0] == '#' || line[0] == '/') continue;
                const size_t is = line.find('='), type = line.find(':');
                if (is == std::string::npos || type == std::string::npos || type > is) continue;
                values[line.substr(0, type)] = line.substr(is + 1);
            }
            return values;
        }

        std::wstring Quoted(const fs::path& path) { return L"\"" + path.generic_wstring() + L"\""; }

        // Two editors must not build into one folder at the same time: the second is told so.
        struct OneAtATime
        {
            explicit OneAtATime(const fs::path& build)
            {
                std::wstring name = fs::absolute(build).lexically_normal().generic_wstring();
                std::transform(name.begin(), name.end(), name.begin(), [](wchar_t c) { return static_cast<wchar_t>(towlower(c)); });
                handle = CreateMutexW(nullptr, FALSE, (L"Local\\DXEngine-build-" + std::to_wstring(std::hash<std::wstring>()(name))).c_str());
                const DWORD wait = handle ? WaitForSingleObject(handle, 0) : WAIT_FAILED;
                mine = wait == WAIT_OBJECT_0 || wait == WAIT_ABANDONED;
            }
            ~OneAtATime() { if (mine) ReleaseMutex(handle); if (handle) CloseHandle(handle); }
            OneAtATime(const OneAtATime&) = delete;
            OneAtATime& operator=(const OneAtATime&) = delete;
            HANDLE handle = nullptr;
            bool mine = false;
        };

        // A program as it is before the build, to be put back after one that did not get through.
        struct Before
        {
            fs::path file;
            bool there = false;
            fs::file_time_type time{};
            uintmax_t size = 0;

            static bool Look(const fs::path& file, fs::file_time_type& time, uintmax_t& size)
            {
                std::error_code a, b;
                time = fs::last_write_time(file, a);
                size = fs::file_size(file, b);
                return !a && !b;
            }
            explicit Before(const fs::path& f) : file(f) { there = !f.empty() && Look(f, time, size); }

            // 'interrupted': what is there now may be half a program.
            void PutBack(bool interrupted) const
            {
                std::error_code ec;
                fs::file_time_type now{};
                uintmax_t nowSize = 0;
                const bool exists = !file.empty() && Look(file, now, nowSize);
                if (file.empty() || (exists && (!interrupted || (there && now == time && nowSize == size)))) return;
                if (exists) fs::remove(file, ec);                            // (the next build links it again)
                if (!there || ec) return;
                for (fs::directory_iterator it(file.parent_path(), ec), end; !ec && it != end; it.increment(ec))
                {
                    fs::file_time_type t{};
                    uintmax_t s = 0;
                    if (it->path().filename().wstring().rfind(file.filename().wstring() + L".old", 0) != 0) continue;
                    if (!Look(it->path(), t, s) || t != time || s != size) continue;
                    std::error_code failed;
                    fs::rename(it->path(), file, failed);                    // (also one that runs)
                    return;
                }
            }
        };
    }

    // ---------------------------------------------------------------- the tools
    CodeBuild::Tools CodeBuild::FindTools(const ProjectPrograms::List& list)
    {
        Tools t;
        if (list.file.empty())
        {
            t.why = "This editor is not where it was built, or its build folder is gone. Code is built with an editor that you build from the engine's source.";
            return t;
        }
        std::map<std::string, std::string> cache = ReadCache(list.BuildFolder() / "CMakeCache.txt");
        t.cmake = FromUtf8(cache["CMAKE_COMMAND"]);
        t.source = FromUtf8(cache["CMAKE_HOME_DIRECTORY"]);

        // Visual Studio's folder: it is named by its own generator, else the compiler is in it (<folder>/VC/Tools/MSVC/<version>/bin/...)
        const std::string compiler = cache["CMAKE_CXX_COMPILER"];
        const size_t vc = compiler.find("/VC/Tools/MSVC/");
        std::string studio = cache["CMAKE_GENERATOR_INSTANCE"];
        if (studio.empty() && vc != std::string::npos) studio = compiler.substr(0, vc);
        if (const fs::path ide = FromUtf8(studio) / "Common7/IDE/devenv.exe"; !studio.empty() && IsFile(ide)) t.studio = ide;

        const bool finds = cache["CMAKE_GENERATOR"].rfind("Visual Studio", 0) == 0;
        if (!finds && vc != std::string::npos)
        {
            t.environment = FromUtf8(compiler.substr(0, vc)) / "VC/Auxiliary/Build/vcvars64.bat";
            const size_t from = vc + std::strlen("/VC/Tools/MSVC/");
            t.toolset = compiler.substr(from, compiler.find('/', from) - from);
        }

        if (!IsFile(list.BuildFolder() / "CMakeCache.txt")) t.why = "The build folder that this editor came from is not one of CMake any more: " + Text(list.BuildFolder());
        else if (!IsFile(t.cmake)) t.why = "CMake is not there any more: " + Text(t.cmake);
        else if (!IsFile(t.source / "CMakeLists.txt")) t.why = "The engine's source is not there any more: " + Text(t.source);
        else if (!finds && vc != std::string::npos && !IsFile(FromUtf8(compiler))) t.why = "The compiler is not there any more: " + compiler + ". Configure the build folder again.";
        else if (!t.environment.empty() && !IsFile(t.environment)) t.why = "Visual Studio's vcvars64.bat is not there: " + Text(t.environment);
        else if (finds && !IsFile(FromUtf8(studio) / "VC/Auxiliary/Build/vcvars64.bat")) t.why = "Visual Studio's C++ compiler is not there: " + studio;
        return t;
    }

    // ---------------------------------------------------------------- a build
    CodeBuild::~CodeBuild()
    {
        m_Stop = true;
        if (m_Thread.joinable()) m_Thread.join();
    }

    std::string CodeBuild::Start(const fs::path& project, const ProjectPrograms::List& list, const Tools& tools)
    {
        if (m_Running) return "The code is being built already";
        if (!tools.Ready()) return tools.why;
        if (!ProjectPrograms::CodeChanged(project)) return "The project has no code of its own (no .cpp file in its folder code/)";
        if (m_Thread.joinable()) m_Thread.join();

        m_Stop = false;
        m_Running = true;
        m_Result.reset();
        std::shared_ptr<BusyWork::Task> shown = BusyWork::Start("Building the project's code", [this] { Stop(); });
        m_Thread = std::thread([this, project, file = list.file, tools, shown = std::move(shown)]() mutable
        {
            const Result result = Work(project, file, tools, *shown);
            shown.reset();
            const std::lock_guard<std::mutex> lock(m_Mutex);
            m_Result = result;
        });
        return {};
    }

    std::optional<CodeBuild::Result> CodeBuild::Update()
    {
        if (!m_Running) return std::nullopt;
        std::optional<Result> done;
        {
            const std::lock_guard<std::mutex> lock(m_Mutex);
            done.swap(m_Result);
        }
        if (!done) return std::nullopt;
        m_Thread.join();
        m_Running = false;
        return done;
    }

    CodeBuild::Result CodeBuild::Work(const fs::path& project, const fs::path& listFile, const Tools& tools, BusyWork::Task& shown)
    {
        Result result;
        ProjectPrograms::List list = ProjectPrograms::Read(listFile);
        const fs::path build = listFile.parent_path().parent_path();
        const OneAtATime turn(build);
        if (!turn.mine) { result.why = "Another editor is building in the same folder"; return result; }
        const std::optional<fs::file_time_type> code = ProjectPrograms::CodeChanged(project);

        // where a problem is: as the project says it ("code/Lamp.cpp"), and in full outside of it
        const auto place = [&](const std::string& said)
        {
            fs::path file = FromUtf8(said);
            if (file.is_relative()) file = build / file;
            file = file.lexically_normal();
            const fs::path within = file.lexically_relative(fs::absolute(project).lexically_normal());
            return Text(within.empty() || *within.begin() == ".." ? file : within);
        };
        std::set<std::string> known;                                         // over both runs
        const auto run = [&](const std::wstring& what, const char* label)
        {
            shown.Say(label, 0, 0);
            CompilerOutput output([&](const CompilerOutput::Problem& p)
            {
                std::string text = p.file.empty() ? p.text : place(p.file) + "(" + std::to_string(p.line) + "): " + p.text;
                for (const std::string& note : p.notes) text += "\n" + note;
                if (known.insert(text).second) Log::Write(p.error ? LogLevel::Error : LogLevel::Warning, kCategory, text);
            });

            BackgroundProgram::Command command;
            command.line = Quoted(tools.cmake) + L" " + what;
            if (!tools.environment.empty())
            {
                const std::wstring version = tools.toolset.empty() ? L"" : L" -vcvars_ver=" + std::wstring(tools.toolset.begin(), tools.toolset.end());
                command.line = L"cmd.exe /d /s /c \"call \"" + fs::path(tools.environment).make_preferred().wstring() + L"\"" + version + L" >nul && " + command.line + L"\"";
            }
            command.folder = build;
            command.environment = {
                { L"MSBUILDDISABLENODEREUSE", L"1" },                                              // its helpers would stay for the next build ...
                { L"_MSPDBSRV_ENDPOINT_", L"DXEngine" + std::to_wstring(GetCurrentProcessId()) },  // ... and the compiler's is our own: it ends with the build, not somebody else's
                { L"VSCMD_SKIP_SENDTELEMETRY", L"1" } };
            if (!tools.environment.empty())                                  // vcvars64.bat asks a tool of the installer that is in no PATH
            {
                std::wstring path(32768, L'\0'), installer(1024, L'\0');
                path.resize(std::min<size_t>(path.size(), GetEnvironmentVariableW(L"PATH", path.data(), static_cast<DWORD>(path.size()))));
                installer.resize(std::min<size_t>(installer.size(), GetEnvironmentVariableW(L"ProgramFiles(x86)", installer.data(), static_cast<DWORD>(installer.size()))));
                command.environment.push_back({ L"PATH", path + L";" + installer + L"\\Microsoft Visual Studio\\Installer" });
            }
            const BackgroundProgram::Result r = BackgroundProgram::Run(command, [&](const std::string& line)
            {
                if (!line.empty()) Log::Trace(kCategory, line);
                output.Take(line);
                if (output.Total() > 0) shown.Progress(output.Done(), output.Total());
            }, m_Stop);
            output.End();
            result.errors += output.Errors();
            result.warnings += output.Warnings();
            result.stopped = r.stopped;
            if (!r.started) result.why = "CMake could not be started: " + r.error;
            else if (!r.Ok() && !r.stopped && output.Errors() == 0)
            {
                std::string text = "The build failed (" + std::to_string(r.exitCode) + ") and said at the end:";
                for (const std::string& line : output.Tail()) text += "\n" + line;
                Log::Error(kCategory, text);
                ++result.errors;
            }
            return r.Ok();
        };

        if (!list.Of(project))                                               // the build folder does not know it yet
        {
            if (!run(L"\"-DDXENGINE_ADD_PROJECT=" + project.generic_wstring() + L"\" " + Quoted(build), "Making the project known to the build")) return result;
            list = ProjectPrograms::Read(listFile);
        }
        const ProjectPrograms::Programs* own = list.Of(project);
        if (!own) { result.why = "The build left the project out (its folder is not one that CMake can build)"; return result; }

        const Before editor(own->editor), game(own->game);
        const std::string target = own->name + "Editor", configuration = list.Configuration();
        result.ok = run(L"--build " + Quoted(build) + L" --config " + std::wstring(configuration.begin(), configuration.end())
                      + L" --target " + std::wstring(target.begin(), target.end()) + L" --parallel", "Building the project's code");
        if (!result.ok) { editor.PutBack(result.stopped); game.PutBack(result.stopped); }
        result.changedMeanwhile = ProjectPrograms::CodeChanged(project) != code;
        return result;
    }

    // ---------------------------------------------------------------- the first file
    std::string CodeBuild::KeyName(const std::string& project)
    {
        std::string name;
        bool word = false;
        for (const char c : project)
        {
            if (!std::isalnum(static_cast<unsigned char>(c))) { word = !name.empty(); continue; }       // (also what is not ASCII)
            if (name.empty() && std::isdigit(static_cast<unsigned char>(c))) continue;
            name += static_cast<char>(name.empty() ? std::tolower(c) : word ? std::toupper(c) : c);
            word = false;
        }
        return name.empty() ? "myGame" : name;
    }

    std::string CodeBuild::AddCode(const fs::path& project, const Tools& tools)
    {
        if (ProjectPrograms::CodeChanged(project)) return "The project has code already";
        const Project::Opened opened = Project::Open(project);
        if (!opened.ok) return opened.error;

        const fs::path from = tools.source / "cmake" / "templates" / "GameCode.cpp", to = project / "code" / "GameCode.cpp";
        std::ifstream in(from, std::ios::binary);
        std::stringstream all;
        all << in.rdbuf();
        std::string text = all.str();
        if (!in || text.empty()) return "The code to begin with is not there: " + Text(from);
        const std::string mark = "myGame.", key = KeyName(opened.info.name) + ".";
        for (size_t at = text.find(mark); at != std::string::npos; at = text.find(mark, at + key.size())) text.replace(at, mark.size(), key);

        std::error_code ec;
        fs::create_directories(to.parent_path(), ec);
        std::ofstream out(to, std::ios::binary | std::ios::trunc);
        out << text;
        out.close();
        return out ? std::string() : "It could not be written: " + Text(to);
    }
}
