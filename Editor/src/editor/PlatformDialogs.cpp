#include "dxpch.h"
#include "PlatformDialogs.h"
#include <shellapi.h>
#include <algorithm>
#include "assets/AssetCatalog.h"
#include <commdlg.h>
#include <shobjidl.h>
#include <wrl/client.h>
#include <wrl/implements.h>
#include <filesystem>
#include <vector>

#ifdef _MSC_VER
#pragma comment(lib, "shell32.lib")     // ShellExecuteW (RevealInFileBrowser)
#endif

#ifdef _MSC_VER
#pragma comment(lib, "comdlg32.lib")
#endif

namespace DXEngine::PlatformDialogs
{
    namespace
    {
        std::wstring Widen(const std::string& s)
        {
            if (s.empty()) return {};
            const int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, nullptr, 0);
            std::wstring w(static_cast<size_t>(n), L'\0');
            MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, w.data(), n);
            if (!w.empty()) w.pop_back();                       // the terminator the call counted
            return w;
        }

        std::string Narrow(const std::wstring& w)
        {
            if (w.empty()) return {};
            const int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, nullptr, 0, nullptr, nullptr);
            std::string s(static_cast<size_t>(n), '\0');
            WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, s.data(), n, nullptr, nullptr);
            if (!s.empty()) s.pop_back();
            return s;
        }

        // Asked by the shell before each thing it deletes: what cannot go to the Recycle Bin (its drive has none) is not deleted.
        class OnlyToTheBin : public Microsoft::WRL::RuntimeClass<Microsoft::WRL::RuntimeClassFlags<Microsoft::WRL::ClassicCom>, IFileOperationProgressSink>
        {
        public:
            IFACEMETHODIMP PreDeleteItem(DWORD flags, IShellItem*) override { return (flags & TSF_DELETE_RECYCLE_IF_POSSIBLE) ? S_OK : E_ABORT; }

            IFACEMETHODIMP StartOperations() override { return S_OK; }
            IFACEMETHODIMP FinishOperations(HRESULT) override { return S_OK; }
            IFACEMETHODIMP PreRenameItem(DWORD, IShellItem*, LPCWSTR) override { return S_OK; }
            IFACEMETHODIMP PostRenameItem(DWORD, IShellItem*, LPCWSTR, HRESULT, IShellItem*) override { return S_OK; }
            IFACEMETHODIMP PreMoveItem(DWORD, IShellItem*, IShellItem*, LPCWSTR) override { return S_OK; }
            IFACEMETHODIMP PostMoveItem(DWORD, IShellItem*, IShellItem*, LPCWSTR, HRESULT, IShellItem*) override { return S_OK; }
            IFACEMETHODIMP PreCopyItem(DWORD, IShellItem*, IShellItem*, LPCWSTR) override { return S_OK; }
            IFACEMETHODIMP PostCopyItem(DWORD, IShellItem*, IShellItem*, LPCWSTR, HRESULT, IShellItem*) override { return S_OK; }
            IFACEMETHODIMP PostDeleteItem(DWORD, IShellItem*, HRESULT result, IShellItem* there) override { if (SUCCEEDED(result) && !there) destroyed = true; return S_OK; }
            bool destroyed = false;                              // (the user told the shell to: it was larger than the bin)
            IFACEMETHODIMP PreNewItem(DWORD, IShellItem*, LPCWSTR) override { return S_OK; }
            IFACEMETHODIMP PostNewItem(DWORD, IShellItem*, LPCWSTR, LPCWSTR, DWORD, HRESULT, IShellItem*) override { return S_OK; }
            IFACEMETHODIMP UpdateProgress(UINT, UINT) override { return S_OK; }
            IFACEMETHODIMP ResetTimer() override { return S_OK; }
            IFACEMETHODIMP PauseTimer() override { return S_OK; }
            IFACEMETHODIMP ResumeTimer() override { return S_OK; }
        };
    }

    namespace
    {
        // The dialog, for one file or for several. What it writes for several: the folder, then each name, with a NUL after each and one more at the end.
        std::vector<std::string> AskForFiles(const std::wstring& filter, const wchar_t* title, bool several)
        {
            std::vector<wchar_t> file(several ? 1u << 20 : 32768u, L'\0');
            OPENFILENAMEW ofn = {};
            ofn.lStructSize = sizeof(ofn);
            ofn.hwndOwner = GetActiveWindow();
            ofn.lpstrFilter = filter.c_str();
            ofn.lpstrFile = file.data();
            ofn.nMaxFile = static_cast<DWORD>(file.size());
            ofn.lpstrTitle = title;
            ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | OFN_HIDEREADONLY | (several ? OFN_ALLOWMULTISELECT | OFN_EXPLORER : 0u);
            if (!GetOpenFileNameW(&ofn)) return {};
            const std::wstring first = file.data();
            const wchar_t* at = file.data() + first.size() + 1;
            if (!several || !*at) return { Narrow(first) };
            std::vector<std::string> all;
            for (; *at; at += wcslen(at) + 1) all.push_back(Narrow(first + (first.back() == L'\\' ? L"" : L"\\") + at));
            return all;
        }

        std::string First(std::vector<std::string> files) { return files.empty() ? std::string() : std::move(files.front()); }
    }

    static std::vector<std::string> AskForModels(bool several);
    static std::vector<std::string> AskForImages(bool several);

    std::string OpenModelFile() { return First(AskForModels(false)); }
    std::vector<std::string> OpenModelFiles() { return AskForModels(true); }
    std::string OpenImageFile() { return First(AskForImages(false)); }
    std::vector<std::string> OpenImageFiles() { return AskForImages(true); }

    static std::vector<std::string> AskForModels(bool several)
    {
        // "Model files\0*.fbx;*.obj;...\0All files\0*.*\0\0"
        std::wstring patterns;
        for (const std::string& ext : Assets::ModelExtensions())
        {
            if (!patterns.empty()) patterns += L';';
            patterns += L"*" + Widen(ext);
        }
        std::wstring filter = L"Model files";
        filter.push_back(L'\0');
        filter += patterns;
        filter.push_back(L'\0');
        filter += L"All files";
        filter.push_back(L'\0');
        filter += L"*.*";
        filter.push_back(L'\0');

        return AskForFiles(filter, several ? L"Import models (Ctrl or Shift + click for several)" : L"Import model", several);
    }

    namespace
    {
        // A kind of file the dialogs offer: "Scene files (*.dxscene)", then "All files".
        struct FileKind
        {
            const wchar_t* description;     // "Scene files"
            const wchar_t* extension;       // "dxscene" (no dot)
            const wchar_t* openTitle;
            const wchar_t* saveTitle;
        };

        constexpr FileKind kScene   { L"Scene files", L"dxscene", L"Open scene", L"Save scene" };
        constexpr FileKind kFoliage { L"Foliage assets", L"dxfoliage", L"Use a foliage asset", L"" };
        constexpr FileKind kScatter { L"Scatter presets", L"dxscatter", L"Use a scatter preset", L"Save the items as a scatter preset" };
        constexpr FileKind kRock    { L"Rock files", L"dxrock", L"Use a rock file", L"Save the rock as a file" };

        constexpr FileKind kMaterial { L"Material files", L"dxmat", L"Use a material file", L"" };
        constexpr FileKind kFont { L"Fonts", L"ttf;*.otf", L"Use a font", L"" };
        constexpr FileKind kSound { L"Sounds", L"wav;*.mp3;*.flac;*.ogg", L"Use a sound", L"" };
        constexpr FileKind kMaterialGraph { L"Material graphs", L"dxgraph", L"Use a material graph", L"" };

        std::wstring Filter(const FileKind& kind)
        {
            std::wstring filter = kind.description;
            filter.push_back(L'\0');
            filter += L"*.";
            filter += kind.extension;
            filter.push_back(L'\0');
            filter += L"All files";
            filter.push_back(L'\0');
            filter += L"*.*";
            filter.push_back(L'\0');
            return filter;
        }

        std::string OpenFileOfKind(const FileKind& kind)
        {
            const std::wstring filter = Filter(kind);
            std::vector<wchar_t> file(32768, L'\0');
            OPENFILENAMEW ofn = {};
            ofn.lStructSize = sizeof(ofn);
            ofn.hwndOwner = GetActiveWindow();
            ofn.lpstrFilter = filter.c_str();
            ofn.lpstrFile = file.data();
            ofn.nMaxFile = static_cast<DWORD>(file.size());
            ofn.lpstrTitle = kind.openTitle;
            ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | OFN_HIDEREADONLY;
            if (!GetOpenFileNameW(&ofn))
                return {};
            return Narrow(file.data());
        }

        // 'suggested' pre-fills the dialog (a name, or a path whose folder it opens in); a name without an extension gets the kind's.
        std::string SaveFileOfKind(const FileKind& kind, const std::string& suggested)
        {
            const std::wstring filter = Filter(kind);
            // The dialog takes the folder and the name apart, in Windows' own spelling: given a whole path with '/' (as stored paths are
            // kept) it refuses the name and returns at once, without ever showing itself, so Save As did nothing.
            const std::filesystem::path given = std::filesystem::path(Widen(suggested)).make_preferred();
            const std::wstring folder = given.has_parent_path() ? given.parent_path().wstring() : std::wstring();
            const std::wstring name = given.filename().wstring();
            std::vector<wchar_t> file(32768, L'\0');
            for (size_t i = 0; i < name.size() && i + 1 < file.size(); ++i) file[i] = name[i];
            OPENFILENAMEW ofn = {};
            ofn.lStructSize = sizeof(ofn);
            ofn.hwndOwner = GetActiveWindow();
            ofn.lpstrFilter = filter.c_str();
            ofn.lpstrFile = file.data();
            ofn.nMaxFile = static_cast<DWORD>(file.size());
            ofn.lpstrInitialDir = folder.empty() ? nullptr : folder.c_str();
            ofn.lpstrDefExt = kind.extension;
            ofn.lpstrTitle = kind.saveTitle;
            ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | OFN_HIDEREADONLY;
            if (GetSaveFileNameW(&ofn))
                return Narrow(file.data());
            if (CommDlgExtendedError() == 0)
                return {};                                       // cancelled
            std::fill(file.begin(), file.end(), L'\0');          // the name was still refused: ask again with none rather than not at all
            ofn.lpstrInitialDir = nullptr;
            if (!GetSaveFileNameW(&ofn))
                return {};
            return Narrow(file.data());
        }
    }

    std::string OpenEnvironmentFile()
    {
        std::wstring filter = L"HDR environments";
        filter.push_back(L'\0');
        filter += L"*.hdr;*.exr;*.png;*.jpg;*.jpeg";
        filter.push_back(L'\0');
        filter += L"All files";
        filter.push_back(L'\0');
        filter += L"*.*";
        filter.push_back(L'\0');

        std::vector<wchar_t> file(32768, L'\0');
        OPENFILENAMEW ofn = {};
        ofn.lStructSize = sizeof(ofn);
        ofn.hwndOwner = GetActiveWindow();
        ofn.lpstrFilter = filter.c_str();
        ofn.lpstrFile = file.data();
        ofn.nMaxFile = static_cast<DWORD>(file.size());
        ofn.lpstrTitle = L"Load environment (equirectangular HDR)";
        ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | OFN_HIDEREADONLY;
        if (!GetOpenFileNameW(&ofn))
            return {};
        return Narrow(file.data());
    }

    std::string OpenSceneFile() { return OpenFileOfKind(kScene); }
    std::string SaveSceneFile(const std::string& suggested) { return SaveFileOfKind(kScene, suggested); }
    std::string OpenFoliageFile() { return OpenFileOfKind(kFoliage); }
    std::string OpenRockFile() { return OpenFileOfKind(kRock); }
    std::string OpenScatterFile() { return OpenFileOfKind(kScatter); }
    std::string OpenMaterialFile() { return OpenFileOfKind(kMaterial); }
    std::string OpenMaterialGraphFile() { return OpenFileOfKind(kMaterialGraph); }
    std::string OpenFontFile() { return OpenFileOfKind(kFont); }
    std::string OpenSoundFile() { return OpenFileOfKind(kSound); }

    std::string OpenHeightmapFile()
    {
        std::wstring filter = L"Heightmaps";
        filter.push_back(L'\0');
        filter += L"*.png;*.r16;*.raw";
        filter.push_back(L'\0');
        filter += L"All files";
        filter.push_back(L'\0');
        filter += L"*.*";
        filter.push_back(L'\0');

        std::vector<wchar_t> file(32768, L'\0');
        OPENFILENAMEW ofn = {};
        ofn.lStructSize = sizeof(ofn);
        ofn.hwndOwner = GetActiveWindow();
        ofn.lpstrFilter = filter.c_str();
        ofn.lpstrFile = file.data();
        ofn.nMaxFile = static_cast<DWORD>(file.size());
        ofn.lpstrTitle = L"Choose heightmap";
        ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | OFN_HIDEREADONLY;
        if (!GetOpenFileNameW(&ofn))
            return {};
        return Narrow(file.data());
    }

    std::string SaveHeightmapFile(const std::string& suggested)
    {
        std::wstring filter = L"PNG heightmap (16-bit)";
        filter.push_back(L'\0');
        filter += L"*.png";
        filter.push_back(L'\0');
        filter += L"Raw heightmap (16-bit, square grounds)";
        filter.push_back(L'\0');
        filter += L"*.r16";
        filter.push_back(L'\0');

        std::vector<wchar_t> file(32768, L'\0');
        const std::wstring initial = Widen(suggested);
        for (size_t i = 0; i < initial.size() && i + 1 < file.size(); ++i) file[i] = initial[i];
        OPENFILENAMEW ofn = {};
        ofn.lStructSize = sizeof(ofn);
        ofn.hwndOwner = GetActiveWindow();
        ofn.lpstrFilter = filter.c_str();
        ofn.lpstrFile = file.data();
        ofn.nMaxFile = static_cast<DWORD>(file.size());
        ofn.lpstrDefExt = L"png";
        ofn.lpstrTitle = L"Export heightmap";
        ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | OFN_HIDEREADONLY;
        if (!GetSaveFileNameW(&ofn))
            return {};
        return Narrow(file.data());
    }

    static std::vector<std::string> AskForImages(bool several)
    {
        std::wstring filter = L"Image files";
        filter.push_back(L'\0');
        filter += L"*.png;*.jpg;*.jpeg;*.tga;*.bmp;*.hdr";
        filter.push_back(L'\0');
        filter += L"All files";
        filter.push_back(L'\0');
        filter += L"*.*";
        filter.push_back(L'\0');

        return AskForFiles(filter, several ? L"Import pictures (Ctrl or Shift + click for several)" : L"Choose texture", several);
    }

    std::string OpenAnyFile(const std::string& title)
    {
        const std::wstring caption = Widen(title);
        std::vector<wchar_t> file(32768, L'\0');
        OPENFILENAMEW ofn = {};
        ofn.lStructSize = sizeof(ofn);
        ofn.hwndOwner = GetActiveWindow();
        ofn.lpstrFilter = L"All files\0*.*\0";
        ofn.lpstrFile = file.data();
        ofn.nMaxFile = static_cast<DWORD>(file.size());
        ofn.lpstrTitle = caption.c_str();
        ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | OFN_HIDEREADONLY;
        return GetOpenFileNameW(&ofn) ? Narrow(file.data()) : std::string();
    }

    bool MoveToRecycleBin(const std::string& path)
    {
        if (path.empty()) return false;
        std::wstring wide = std::filesystem::absolute(std::filesystem::path(Widen(path))).make_preferred().wstring();
        if (GetFileAttributesW(wide.c_str()) == INVALID_FILE_ATTRIBUTES) return false;
        const HRESULT init = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
        bool done = false;
        {
            Microsoft::WRL::ComPtr<IFileOperation> operation;
            Microsoft::WRL::ComPtr<IShellItem> item;
            const Microsoft::WRL::ComPtr<OnlyToTheBin> sink = Microsoft::WRL::Make<OnlyToTheBin>();
            BOOL aborted = FALSE;
            // (the shell itself asks before it destroys something all the same: a folder that is larger than the bin)
            done = sink && SUCCEEDED(CoCreateInstance(CLSID_FileOperation, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&operation)))
                && SUCCEEDED(operation->SetOperationFlags(FOF_NOCONFIRMATION | FOF_SILENT | FOF_NOERRORUI | FOF_WANTNUKEWARNING | FOFX_RECYCLEONDELETE | FOFX_EARLYFAILURE))
                && (operation->SetOwnerWindow(GetActiveWindow()), true)          // (its question stands before the editor)
                && SUCCEEDED(SHCreateItemFromParsingName(wide.c_str(), nullptr, IID_PPV_ARGS(&item)))
                && SUCCEEDED(operation->DeleteItem(item.Get(), sink.Get()))
                && SUCCEEDED(operation->PerformOperations())
                && SUCCEEDED(operation->GetAnyOperationsAborted(&aborted)) && !aborted && !sink->destroyed;
        }
        if (SUCCEEDED(init)) CoUninitialize();
        return done;
    }

    bool StartProgram(const std::string& path)
    {
        std::wstring wide = Widen(path);
        std::replace(wide.begin(), wide.end(), L'/', L'\\');
        const std::wstring folder = wide.substr(0, wide.find_last_of(L'\\'));
        return reinterpret_cast<INT_PTR>(ShellExecuteW(nullptr, L"open", wide.c_str(), nullptr, folder.c_str(), SW_SHOWNORMAL)) > 32;
    }

    void RevealInFileBrowser(const std::string& path)
    {
        if (path.empty()) return;
        const int wideLength = MultiByteToWideChar(CP_UTF8, 0, path.c_str(), -1, nullptr, 0);
        if (wideLength <= 1) return;
        std::wstring wide(static_cast<size_t>(wideLength), L'\0');
        MultiByteToWideChar(CP_UTF8, 0, path.c_str(), -1, wide.data(), wideLength);
        wide.resize(static_cast<size_t>(wideLength - 1));
        std::replace(wide.begin(), wide.end(), L'/', L'\\');                   // Explorer's /select wants backslashes

        const DWORD attributes = GetFileAttributesW(wide.c_str());
        if (attributes == INVALID_FILE_ATTRIBUTES) return;
        if (attributes & FILE_ATTRIBUTE_DIRECTORY)
            ShellExecuteW(nullptr, L"open", wide.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        else
            ShellExecuteW(nullptr, L"open", L"explorer.exe", (L"/select,\"" + wide + L"\"").c_str(), nullptr, SW_SHOWNORMAL);
    }

    std::string PickFolder(const std::string& title)
    {
        // the Vista "Select folder" dialog (IFileOpenDialog with FOS_PICKFOLDERS): COM, on this thread, for the dialog's lifetime
        const HRESULT init = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
        std::string chosen;
        IFileOpenDialog* dialog = nullptr;
        if (SUCCEEDED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog))))
        {
            DWORD options = 0;
            dialog->GetOptions(&options);
            dialog->SetOptions(options | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST | FOS_NOCHANGEDIR);
            const std::wstring caption = Widen(title);
            if (!caption.empty()) dialog->SetTitle(caption.c_str());
            if (SUCCEEDED(dialog->Show(GetActiveWindow())))
            {
                IShellItem* item = nullptr;
                if (SUCCEEDED(dialog->GetResult(&item)))
                {
                    PWSTR path = nullptr;
                    if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path)))
                    {
                        chosen = Narrow(path);
                        CoTaskMemFree(path);
                    }
                    item->Release();
                }
            }
            dialog->Release();
        }
        if (SUCCEEDED(init)) CoUninitialize();
        return chosen;
    }
}
