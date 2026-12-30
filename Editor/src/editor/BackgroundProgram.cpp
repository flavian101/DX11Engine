#include "dxpch.h"
#include "BackgroundProgram.h"
#include <algorithm>
#include <cwctype>
#include <memory>
#include <thread>

namespace DXEngine::BackgroundProgram
{
    namespace
    {
        struct CloseIt { void operator()(HANDLE h) const { if (h && h != INVALID_HANDLE_VALUE) CloseHandle(h); } };
        using Handle = std::unique_ptr<void, CloseIt>;

        std::string LastError(const char* what)
        {
            return std::string(what) + " (error " + std::to_string(GetLastError()) + ")";
        }

        // The editor's environment with 'changes' in it, the way CreateProcess wants it: name=value, each with its 0, and one more at the end.
        std::wstring Environment(const std::vector<std::pair<std::wstring, std::wstring>>& changes)
        {
            std::wstring block;
            if (wchar_t* all = GetEnvironmentStringsW())
            {
                for (const wchar_t* one = all; *one; one += wcslen(one) + 1)
                {
                    const std::wstring entry(one);
                    const bool changed = std::any_of(changes.begin(), changes.end(), [&](const auto& c)
                        { return entry.size() > c.first.size() && entry[c.first.size()] == L'=' && _wcsnicmp(entry.c_str(), c.first.c_str(), c.first.size()) == 0; });
                    if (!changed) block.append(entry).push_back(L'\0');
                }
                FreeEnvironmentStringsW(all);
            }
            for (const auto& [name, value] : changes) block.append(name + L"=" + value).push_back(L'\0');
            block.push_back(L'\0');
            return block;
        }

        // Programs of the console speak its code page, newer ones UTF-8.
        std::string ToUtf8(const std::string& text)
        {
            if (std::all_of(text.begin(), text.end(), [](char c) { return static_cast<unsigned char>(c) < 0x80; })) return text;
            const int size = static_cast<int>(text.size());
            if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), size, nullptr, 0) > 0) return text;
            std::wstring wide(static_cast<size_t>(std::max(0, MultiByteToWideChar(CP_OEMCP, 0, text.data(), size, nullptr, 0))), L'\0');
            MultiByteToWideChar(CP_OEMCP, 0, text.data(), size, wide.data(), static_cast<int>(wide.size()));
            std::string out(static_cast<size_t>(std::max(0, WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), nullptr, 0, nullptr, nullptr))), '\0');
            WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), out.data(), static_cast<int>(out.size()), nullptr, nullptr);
            return out;
        }

        void ReadLines(HANDLE from, const std::function<void(const std::string&)>& said)
        {
            std::string line;
            char part[4096];
            DWORD count = 0;
            const auto end = [&]
            {
                while (!line.empty() && line.back() == '\r') line.pop_back();
                if (said) said(ToUtf8(line));
                line.clear();
            };
            while (ReadFile(from, part, sizeof part, &count, nullptr) && count > 0)
                for (DWORD i = 0; i < count; ++i)
                    if (part[i] == '\n') end(); else line.push_back(part[i]);
            if (!line.empty()) end();
        }
    }

    Result Run(const Command& command, const std::function<void(const std::string&)>& said, const std::atomic<bool>& stop)
    {
        Result result;
        SECURITY_ATTRIBUTES inherited{ sizeof(inherited), nullptr, TRUE };
        HANDLE readEnd = nullptr, writeEnd = nullptr;
        if (!CreatePipe(&readEnd, &writeEnd, &inherited, 0)) { result.error = LastError("no pipe could be made"); return result; }
        const Handle out(readEnd);
        Handle in(writeEnd);
        SetHandleInformation(out.get(), HANDLE_FLAG_INHERIT, 0);
        Handle nothing(CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &inherited, OPEN_EXISTING, 0, nullptr));

        // all that it starts goes into this job, and ends with it (also when the editor is gone: then its last handle closes)
        const Handle job(CreateJobObjectW(nullptr, nullptr));
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
        limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        if (!job || !SetInformationJobObject(job.get(), JobObjectExtendedLimitInformation, &limits, sizeof limits)) { result.error = LastError("no job could be made"); return result; }

        // it is given these two handles and none of the editor's others
        HANDLE given[] = { in.get(), nothing.get() };
        SIZE_T size = 0;
        InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
        std::vector<std::byte> memory(size);
        const auto attributes = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(memory.data());
        if (!InitializeProcThreadAttributeList(attributes, 1, 0, &size)) { result.error = LastError("it could not be prepared"); return result; }
        UpdateProcThreadAttribute(attributes, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, given, sizeof given, nullptr, nullptr);

        STARTUPINFOEXW si{};
        si.StartupInfo.cb = sizeof si;
        si.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
        si.StartupInfo.hStdInput = nothing.get();
        si.StartupInfo.hStdOutput = si.StartupInfo.hStdError = in.get();
        si.lpAttributeList = attributes;
        PROCESS_INFORMATION pi{};
        std::wstring line = command.line;                                    // (CreateProcess may write into it)
        std::wstring environment = Environment(command.environment);
        const BOOL made = CreateProcessW(nullptr, line.data(), nullptr, nullptr, TRUE,
            CREATE_NO_WINDOW | CREATE_SUSPENDED | CREATE_UNICODE_ENVIRONMENT | EXTENDED_STARTUPINFO_PRESENT | BELOW_NORMAL_PRIORITY_CLASS,
            environment.data(), command.folder.empty() ? nullptr : command.folder.c_str(), &si.StartupInfo, &pi);
        if (!made) result.error = LastError("it could not be started");
        DeleteProcThreadAttributeList(attributes);
        if (!made) return result;

        const Handle process(pi.hProcess), thread(pi.hThread);
        if (!AssignProcessToJobObject(job.get(), process.get()))
        {
            result.error = LastError("it could not be put into a job");
            TerminateProcess(process.get(), 1);
            return result;
        }
        result.started = true;
        ResumeThread(thread.get());
        in.reset();                                                          // only they have it now: the output ends when the last of them does
        std::thread reader([&] { ReadLines(out.get(), said); });

        while (WaitForSingleObject(process.get(), 50) == WAIT_TIMEOUT)
            if (stop) { result.stopped = true; break; }
        if (!result.stopped) GetExitCodeProcess(process.get(), &result.exitCode);
        TerminateJobObject(job.get(), 1);                                    // what it said is in the pipe and is still read
        reader.join();
        return result;
    }
}
