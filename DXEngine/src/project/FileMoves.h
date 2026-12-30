#pragma once
// ============================================================================
// FileMoves: files and folders of a project get another name or another place, and everything that names them says so: every scene, prefab, preset and
// the project's start scene. All of it is done, or none.
//
//     const FileMoves::Plan plan = FileMoves::Look(root, { { "assets/oak.glb", "assets/trees/oak.glb" } });     // who uses it, what stands in the way
//     if (plan.Can()) const FileMoves::Result r = FileMoves::Do(plan);          // r.renamed: the same for what is open (RenamedFiles)
//
// A model's import settings go with it. So do the files it needs from its own folder (an .obj's .mtl and pictures) when it goes to another one; what
// others use too is copied. What a model names in its own file cannot be changed there: a picture it would not find any more keeps its name and place,
// and the plan says why.
//
// LookAtDeleting says who uses what is to be deleted, and which files only it needed. (Deleting is the editor's: it has the Recycle Bin.)
// The file system only, no scene, no window. Look and LookAtDeleting: any thread.
// ============================================================================
#include "project/FileUsers.h"
#include "assets/RenamedFiles.h"
#include <atomic>
#include <map>
#include <string>
#include <vector>

namespace DXEngine::FileMoves
{
    struct Move { std::string from, to; };                           // seen from the project's folder; a file or a folder

    struct Plan
    {
        std::string root;
        std::vector<Move> asked;
        std::vector<Move> files;                                     // every file that gets another name by that: those in a folder, import settings
        std::vector<Move> along;                                     // what a model needs, and goes with it
        std::vector<Move> copies;                                    // ... and is copied: others need it where it is
        std::vector<FileUsers::User> users;                          // the documents that name them: they are changed
        std::vector<std::string> unreadable;                         // documents that may name them, but cannot be read: they stay as they are
        std::vector<std::string> problems;                           // why it cannot be done
        struct Check { std::string model; std::vector<std::string> needs; };
        std::vector<Check> checks;                                   // what these models must find afterwards
        std::map<std::string, std::pair<uint64_t, int64_t>> read;    // the documents that were looked at: size and time (Do reads the others again)
        std::vector<Move> unneeded;                                  // of 'copies' given to Look: what no model that stays needs
        bool stopped = false;
        bool Can() const { return problems.empty() && !stopped && !asked.empty(); }
    };
    // 'copies': what a move that is taken back had copied (Result::copied); see RemoveCopies.
    Plan Look(const std::string& root, const std::vector<Move>& asked, const std::atomic<bool>* stop = nullptr, const std::vector<Move>& copies = {});

    struct Result
    {
        bool ok = false;
        std::string error;                                           // everything is as it was
        RenamedFiles renamed;
        std::vector<std::string> changed;                            // the documents that were written, by their names of now
        std::vector<std::string> unreadable;                         // documents that may name them and stay as they are
        std::vector<Move> back;                                      // asking for these takes it back ...
        std::vector<Move> copied;                                    // ... and these copies, that are then not needed any more (RemoveCopies)
    };
    Result Do(const Plan& plan);
    // Takes away the copies (Plan::unneeded) that are still the same as what they were made of, but none that a document names by now, nor 'openScene'
    // (the text of what is not saved yet).
    void RemoveCopies(const std::string& root, const std::vector<Move>& copied, const std::string* openScene = nullptr);

    struct Deletion
    {
        std::string root;
        std::vector<std::string> asked;                              // files and folders
        std::vector<std::string> files;                              // every file that goes with them (import settings too)
        std::vector<std::string> along;                              // files only the models among them need
        std::vector<FileUsers::User> users;                          // who names them and stays; models too
        std::vector<std::string> unreadable;
        uint64_t bytes = 0, alongBytes = 0;
        bool stopped = false;
    };
    Deletion LookAtDeleting(const std::string& root, const std::vector<std::string>& asked, const std::atomic<bool>* stop = nullptr);
    // Folders in 'files' folders that have nothing in them any more, up to 'above' (that one stays).
    void RemoveEmptied(const std::string& root, const std::vector<std::string>& files, const std::string& above);
}
