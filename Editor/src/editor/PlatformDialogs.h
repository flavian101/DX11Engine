#pragma once
#include <string>

namespace DXEngine::PlatformDialogs
{
    // The system "Open file" dialog for a model (the formats the importer reads). Returns the chosen path (UTF-8), or an
    // empty string when the user cancelled. Blocks until the dialog closes. The current directory is left as it was
    // (the editor finds its assets relative to it).
    std::string OpenModelFile();
    // ... several at once (Ctrl or Shift + click, Ctrl + A in the dialog). Empty when cancelled.
    std::vector<std::string> OpenModelFiles();

    // The system "Open file" dialog for an image (a material texture). Same contract as OpenModelFile: the chosen path
    // (UTF-8) or an empty string when cancelled; the current directory is left as it was.
    std::string OpenImageFile();
    std::vector<std::string> OpenImageFiles();

    // The system "Open file" dialog for an HDR environment image (*.hdr, *.exr, or an ordinary image): an equirectangular sky.
    // Same contract as OpenImageFile: the chosen path (UTF-8) or an empty string when cancelled; the current directory is left as it was.
    std::string OpenEnvironmentFile();

    // The system "Open file" dialog for a heightmap: a 16-bit PNG, or a raw .r16 / .raw. Same contract as OpenImageFile.
    std::string OpenHeightmapFile();

    // Moves a file (or folder) to the Recycle Bin, so a delete can still be taken back there. False when it is not there or could not be moved;
    // what cannot go to the Recycle Bin (its drive has none) is left where it is.
    // False and gone: it was larger than the bin, and the user told Windows to delete it for good.
    bool MoveToRecycleBin(const std::string& path);

    // Shows the file in the system's file browser (Explorer: the file selected); a folder is opened. Does nothing for a path that does not exist.
    void RevealInFileBrowser(const std::string& path);

    // Starts a program, in its own folder. False when Windows could not.
    bool StartProgram(const std::string& path);

    // The system dialogs for a scene file (*.dxscene). OpenSceneFile: the chosen path (UTF-8) or "" when cancelled.
    // SaveSceneFile: the chosen path or "" when cancelled; 'suggested' is a file name or path that pre-fills the dialog; an
    // existing file asks for confirmation (the system does) and a name without an extension gets ".dxscene". Same contract as the
    // others: blocks until closed, the current directory is left as it was.
    // The system "Save as" dialog for a heightmap: *.png (16-bit) or *.r16. Same contract as SaveSceneFile.
    std::string SaveHeightmapFile(const std::string& suggested);

    std::string OpenSceneFile();
    std::string SaveSceneFile(const std::string& suggested);

    // The same for a foliage asset (*.dxfoliage, FoliageAsset).
    std::string OpenFoliageFile();
    // A rock file (*.dxrock, RockAsset): one made in Rock mode.
    std::string OpenRockFile();
    // A scatter preset (*.dxscatter, ScatterPreset).
    std::string OpenScatterFile();
    // A material file (*.dxmat, MaterialLibrary).
    std::string OpenMaterialFile();
    std::string OpenMaterialGraphFile();
    std::string OpenFontFile();
    std::string OpenSoundFile();

    // Any file, for a kind that has no dialog of its own. 'title' is the dialog's caption.
    std::string OpenAnyFile(const std::string& title);

    // The system "Select folder" dialog (File > Build Game). The chosen folder (UTF-8) or "" when cancelled; 'title' is the dialog's
    // caption. Same contract as the others.
    std::string PickFolder(const std::string& title);
}
