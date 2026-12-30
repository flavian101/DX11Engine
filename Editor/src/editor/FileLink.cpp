#include "dxpch.h"
#include "FileLink.h"
#include "core/Log.h"
#include <algorithm>
#include <cwctype>
#include <oleauto.h>
#include <shellapi.h>
#include <thread>
#include <wrl/client.h>

#pragma comment(lib, "oleaut32.lib")
#pragma comment(lib, "ole32.lib")

namespace DXEngine
{
    namespace fs = std::filesystem;
    using Microsoft::WRL::ComPtr;

    namespace
    {
        bool Digit(char c) { return c >= '0' && c <= '9'; }

        // ---- a running Visual Studio, over its automation (EnvDTE), by name: no header of it is needed
        struct Value
        {
            VARIANT v;
            Value() { VariantInit(&v); }
            explicit Value(const std::wstring& s) { VariantInit(&v); v.vt = VT_BSTR; v.bstrVal = SysAllocString(s.c_str()); }
            explicit Value(long n) { VariantInit(&v); v.vt = VT_I4; v.lVal = n; }
            ~Value() { VariantClear(&v); }
            Value(const Value&) = delete;
            Value& operator=(const Value&) = delete;
            IDispatch* Object() const { return v.vt == VT_DISPATCH ? v.pdispVal : nullptr; }
        };

        // Visual Studio refuses calls while it is busy (a dialog, a solution that loads): asked again for a while.
        bool Call(IDispatch* on, const wchar_t* name, WORD how, Value* argument, Value& result)
        {
            if (!on) return false;
            for (int attempt = 0; attempt < 40; ++attempt)
            {
                DISPID id = 0;
                LPOLESTR text = const_cast<LPOLESTR>(name);
                HRESULT hr = on->GetIDsOfNames(IID_NULL, &text, 1, LOCALE_USER_DEFAULT, &id);
                if (SUCCEEDED(hr))
                {
                    DISPPARAMS arguments{ argument ? &argument->v : nullptr, nullptr, argument ? 1u : 0u, 0 };
                    VariantClear(&result.v);
                    hr = on->Invoke(id, IID_NULL, LOCALE_USER_DEFAULT, how, &arguments, &result.v, nullptr, nullptr);
                }
                if (hr != RPC_E_CALL_REJECTED && hr != RPC_E_SERVERCALL_RETRYLATER) return SUCCEEDED(hr);
                Sleep(250);
            }
            return false;
        }

        bool OpenIn(IDispatch* studio, const std::wstring& file, int line)
        {
            Value operations, opened, document, selection, window, none;
            Value name(file), number(static_cast<long>(line));
            if (!Call(studio, L"ItemOperations", DISPATCH_PROPERTYGET, nullptr, operations)) return false;
            if (!Call(operations.Object(), L"OpenFile", DISPATCH_METHOD, &name, opened)) return false;
            if (line > 0 && Call(studio, L"ActiveDocument", DISPATCH_PROPERTYGET, nullptr, document)
                         && Call(document.Object(), L"Selection", DISPATCH_PROPERTYGET, nullptr, selection))
                Call(selection.Object(), L"GotoLine", DISPATCH_METHOD, &number, none);
            if (Call(studio, L"MainWindow", DISPATCH_PROPERTYGET, nullptr, window)) Call(window.Object(), L"Activate", DISPATCH_METHOD, nullptr, none);
            return true;
        }

        // The first one that runs and takes the file (they are listed as "!VisualStudio.DTE.18.0:<process>").
        bool OpenInRunning(const std::wstring& file, int line)
        {
            ComPtr<IRunningObjectTable> table;
            ComPtr<IEnumMoniker> all;
            ComPtr<IBindCtx> context;
            if (FAILED(GetRunningObjectTable(0, &table)) || FAILED(table->EnumRunning(&all)) || FAILED(CreateBindCtx(0, &context))) return false;
            for (ComPtr<IMoniker> one; all->Next(1, one.ReleaseAndGetAddressOf(), nullptr) == S_OK;)
            {
                LPOLESTR name = nullptr;
                if (FAILED(one->GetDisplayName(context.Get(), nullptr, &name)) || !name) continue;
                const bool studio = std::wstring_view(name).starts_with(L"!VisualStudio.DTE.");
                CoTaskMemFree(name);
                ComPtr<IUnknown> object;
                ComPtr<IDispatch> dispatch;
                if (studio && SUCCEEDED(table->GetObject(one.Get(), &object)) && SUCCEEDED(object.As(&dispatch)) && OpenIn(dispatch.Get(), file, line)) return true;
            }
            return false;
        }

        bool StartStudio(const fs::path& studio, const std::wstring& file, int line)
        {
            std::wstring command = L"\"" + studio.wstring() + L"\" \"" + file + L"\" /command \"Edit.GoTo " + std::to_wstring(std::max(1, line)) + L"\"";
            STARTUPINFOW si{};
            si.cb = sizeof si;
            PROCESS_INFORMATION pi{};
            if (!CreateProcessW(studio.c_str(), command.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) return false;
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
            return true;
        }
    }

    std::optional<FileLink> FileLink::Find(const std::string& text, const fs::path& root)
    {
        for (size_t start = 0; start < text.size();)
        {
            const size_t end = std::min(text.find('\n', start), text.size());
            const std::string line = text.substr(start, end - start);
            start = end + 1;
            for (size_t open = line.find('('); open != std::string::npos; open = line.find('(', open + 1))
            {
                size_t at = open + 1;
                int number = 0;
                while (at < line.size() && Digit(line[at]) && number < 10000000) number = number * 10 + (line[at++] - '0');
                if (open == 0 || number == 0 || at >= line.size() || (line[at] != ')' && line[at] != ',')) continue;

                // where its name begins: at the drive, else at the start of the line or after what was said before it ("does not compile: x.hlsl(3)")
                std::string name = line.substr(0, open);
                if (const size_t drive = name.rfind(":/"), other = name.rfind(":\\"); drive != std::string::npos || other != std::string::npos)
                {
                    const size_t colon = drive == std::string::npos ? other : other == std::string::npos ? drive : std::max(drive, other);
                    if (colon == 0) continue;
                    name.erase(0, colon - 1);
                }
                else if (const size_t before = name.rfind(": "); before != std::string::npos) name.erase(0, before + 2);
                while (!name.empty() && (name.front() == ' ' || name.front() == '\'' || name.front() == '"')) name.erase(0, 1);
                if (name.empty()) continue;

                fs::path file(std::u8string(name.begin(), name.end()));
                if (file.is_relative()) file = root / file;
                std::error_code ec;
                if (fs::is_regular_file(file, ec)) return FileLink{ fs::absolute(file, ec).lexically_normal(), number, name };
            }
        }
        return std::nullopt;
    }

    void FileLink::Open(const fs::path& studio) const
    {
        std::wstring name = file.wstring();
        std::replace(name.begin(), name.end(), L'/', L'\\');
        std::thread([name, studio, line = line]
        {
            const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
            bool opened = OpenInRunning(name, line);
            if (!opened && !studio.empty()) opened = StartStudio(studio, name, line);
            if (!opened) opened = reinterpret_cast<INT_PTR>(ShellExecuteW(nullptr, nullptr, name.c_str(), nullptr, nullptr, SW_SHOWNORMAL)) > 32;
            if (!opened) opened = reinterpret_cast<INT_PTR>(ShellExecuteW(nullptr, L"open", L"notepad.exe", (L"\"" + name + L"\"").c_str(), nullptr, SW_SHOWNORMAL)) > 32;
            if (!opened) Log::Warning("Editor", "The file could not be opened: no program took it");
            if (SUCCEEDED(com)) CoUninitialize();
        }).detach();
    }
}
