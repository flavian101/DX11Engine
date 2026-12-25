#pragma once
// ============================================================================
// RenamedFiles: files of a project that have other names now, and what says so wherever the old names stand: a stored name, a path, a whole
// document (a scene, a prefab, an undo state). FileMoves makes one; the files on the disk and the open editor are changed with the same one.
//
// Two ways to write one file are one (capitals, whole or from the project's folder). Pure, but for the current folder. One thread at a time.
// ============================================================================
#include "assets/AssetReferences.h"
#include <functional>
#include <map>
#include <string>
#include <unordered_map>

namespace DXEngine
{
    class RenamedFiles
    {
    public:
        RenamedFiles() = default;
        explicit RenamedFiles(std::string projectRoot) : m_Root(std::move(projectRoot)) {}

        void Add(const std::string& from, const std::string& to);
        bool Empty() const { return m_Now.empty(); }
        size_t Count() const { return m_Now.size(); }
        // Each file: what told it from others (KeyOf), and its stored name of now.
        void ForEach(const std::function<void(const std::string& was, const std::string& now)>& visit) const { for (const auto& [was, now] : m_Now) visit(was, now); }
        const std::string& Root() const { return m_Root; }

        // The name a file has now, as a project stores names; one of a file that has the name it had is answered as it was given.
        std::string Now(const std::string& name) const;
        bool Has(const std::string& name) const { return Now(name) != name; }
        // The same for a path the program uses (whole, or from the current folder, which is the project's): a whole one stays whole.
        std::string Path(const std::string& path) const;
        std::string operator()(const AssetReferences::Reference& r) const { return r.ground ? r.file : Now(r.file); }

        // A document with the names of now. One that names none of the files, or is no JSON, is answered as it was given, to the last byte.
        std::string In(const std::string& text) const;

        // Prefab files whose text was changed with the names: the version each text had -> the one it has now (PrefabLibrary; undo states say which
        // version of each prefab they were made with).
        std::map<std::string, std::string> versions;

        // What tells one file from another, whichever way its name is written.
        static std::string KeyOf(const std::string& name, const std::string& root);

    private:

        std::string m_Root;
        std::map<std::string, std::string> m_Now;                                 // a file's key -> its stored name
        mutable std::unordered_map<std::string, std::string> m_Answered;          // (thousands of objects name a few files)
    };
}
