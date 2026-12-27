#pragma once
// ============================================================================
// TextureSettings: the choices made for ONE picture, kept next to it as "<file>.import" (bark.png -> bark.png.import), as a model's are
// (ModelImportSettings), so whatever reads the picture gets it the same way: a material, a model, the ground, in the editor and in the game.
//
// The file is lines of key=value ('#' starts a comment); unknown keys and bad values are reported and skipped. A picture whose settings are
// all the defaults has no file. No GPU here (tested).
// ============================================================================
#include <cstdint>
#include <string>
#include <vector>

namespace DXEngine
{
    struct TextureSettings
    {
        uint32_t maxSize = 0;                  // the largest side it keeps, one of kSizes; 0 = as in the file

        static constexpr uint32_t kSizes[] = { 0, 128, 256, 512, 1024, 2048, 4096 };

        bool operator==(const TextureSettings&) const = default;
        bool IsDefault() const { return *this == TextureSettings{}; }

        std::string Format() const;
        // Reads what it can; each line it cannot use is added to 'problems' (when given) and skipped.
        static TextureSettings Parse(const std::string& text, std::vector<std::string>* problems = nullptr);

        static std::string FileFor(const std::string& picture);        // "<picture>.import"
        static TextureSettings LoadFor(const std::string& picture, std::vector<std::string>* problems = nullptr);
        // Writes the file (or removes it when 'settings' are the defaults). False with 'error' when it could not.
        static bool SaveFor(const std::string& picture, const TextureSettings& settings, std::string* error = nullptr);

        // The smaller of two limits, 0 being none: a model's import settings may limit its pictures as well.
        static uint32_t Smaller(uint32_t a, uint32_t b) { return a == 0 ? b : b == 0 ? a : (a < b ? a : b); }
    };
}
