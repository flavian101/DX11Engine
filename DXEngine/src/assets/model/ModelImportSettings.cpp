#include "ModelImportSettings.h"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace DXEngine
{
    namespace
    {
        struct UnitInfo { ModelImportSettings::Unit unit; const char* key; const char* display; float metres; };
        constexpr UnitInfo kUnits[] = {
            { ModelImportSettings::Unit::File,        "file",   "As the file says", 0.0f },
            { ModelImportSettings::Unit::Metres,      "m",      "Metres",           1.0f },
            { ModelImportSettings::Unit::Centimetres, "cm",     "Centimetres",      0.01f },
            { ModelImportSettings::Unit::Millimetres, "mm",     "Millimetres",      0.001f },
            { ModelImportSettings::Unit::Inches,      "in",     "Inches",           0.0254f },
            { ModelImportSettings::Unit::Feet,        "ft",     "Feet",             0.3048f },
            { ModelImportSettings::Unit::Custom,      "custom", "Custom",           0.0f },
        };

        const UnitInfo& Info(ModelImportSettings::Unit unit)
        {
            for (const UnitInfo& u : kUnits) if (u.unit == unit) return u;
            return kUnits[0];
        }

        std::string Trim(const std::string& s)
        {
            size_t a = 0, b = s.size();
            while (a < b && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
            while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
            return s.substr(a, b - a);
        }

        bool ParseFloat(const std::string& s, float& out)
        {
            try
            {
                size_t used = 0;
                const float v = std::stof(s, &used);
                if (used != s.size() || !std::isfinite(v)) return false;
                out = v;
                return true;
            }
            catch (...) { return false; }
        }
    }

    const char* ToString(ModelImportSettings::Unit unit) { return Info(unit).key; }
    const char* DisplayName(ModelImportSettings::Unit unit) { return Info(unit).display; }
    const char* ToString(ModelImportSettings::UpAxis up)
    {
        switch (up)
        {
        case ModelImportSettings::UpAxis::Y: return "y";
        case ModelImportSettings::UpAxis::Z: return "z";
        default:                             return "file";
        }
    }

    const char* ToString(VertexColorUse use)
    {
        switch (use)
        {
        case VertexColorUse::On:  return "on";
        case VertexColorUse::Off: return "off";
        default:                  return "auto";
        }
    }

    float ModelImportSettings::MetresPerUnit() const
    {
        if (unit == Unit::Custom) return customScale;
        return Info(unit).metres;
    }

    ModelLoadOptions ModelImportSettings::ToLoadOptions(ModelLoadOptions base) const
    {
        if (unit != Unit::File)
        {
            base.useFileUnit = false;          // the file's numbers are taken as the chosen unit, whatever the file says
            base.globalScale *= MetresPerUnit();
        }
        if (up == UpAxis::Z) base.zUp = true;
        base.maxTextureSize = maxTextureSize;
        base.lodLevels = lodLevels;
        base.lodReduction = lodReduction;
        base.fileLods = fileLods;
        base.keepParts = keepParts;
        base.vertexColors = vertexColors;
        base.loadLights = lights;
        base.lightStrength = lightStrength;
        base.loadEffects = effects;
        base.collisionByName = collision;
        return base;
    }

    std::string ModelImportSettings::Format() const
    {
        std::ostringstream out;
        out << "# Somnium Engine model import settings (written by the editor; see ModelImportSettings.h)\n";
        out << "unit=" << ToString(unit) << "\n";
        if (unit == Unit::Custom) out << "scale=" << customScale << "\n";
        out << "up=" << ToString(up) << "\n";
        out << "max_texture=" << maxTextureSize << "\n";
        out << "lod_levels=" << lodLevels << "\n";
        out << "lod_reduction=" << lodReduction << "\n";
        out << "file_lods=" << (fileLods ? 1 : 0) << "\n";
        out << "keep_parts=" << (keepParts ? 1 : 0) << "\n";
        out << "vertex_colors=" << ToString(vertexColors) << "\n";
        out << "lights=" << (lights ? 1 : 0) << "\n";
        out << "light_strength=" << lightStrength << "\n";
        out << "effects=" << (effects ? 1 : 0) << "\n";
        out << "collision=" << (collision ? 1 : 0) << "\n";
        return out.str();
    }

    ModelImportSettings ModelImportSettings::Parse(const std::string& text, std::vector<std::string>* problems)
    {
        ModelImportSettings s;
        auto problem = [&](const std::string& line) { if (problems) problems->push_back(line); };

        std::istringstream in(text);
        std::string line;
        int number = 0;
        while (std::getline(in, line))
        {
            ++number;
            line = Trim(line);
            if (line.empty() || line[0] == '#') continue;
            const size_t eq = line.find('=');
            if (eq == std::string::npos) { problem("line " + std::to_string(number) + ": no '=' in '" + line + "'"); continue; }
            const std::string key = Trim(line.substr(0, eq));
            const std::string value = Trim(line.substr(eq + 1));

            if (key == "unit")
            {
                const UnitInfo* found = nullptr;
                for (const UnitInfo& u : kUnits) if (value == u.key) found = &u;
                if (found) s.unit = found->unit;
                else problem("line " + std::to_string(number) + ": unknown unit '" + value + "'");
            }
            else if (key == "scale")
            {
                float v = 0.0f;
                if (ParseFloat(value, v) && v > 0.0f) s.customScale = v;
                else problem("line " + std::to_string(number) + ": the scale must be a number above 0, not '" + value + "'");
            }
            else if (key == "up")
            {
                if (value == "file") s.up = UpAxis::File;
                else if (value == "y") s.up = UpAxis::Y;
                else if (value == "z") s.up = UpAxis::Z;
                else problem("line " + std::to_string(number) + ": the up axis must be file, y or z, not '" + value + "'");
            }
            else if (key == "max_texture")
            {
                float v = 0.0f;
                const bool known = ParseFloat(value, v) &&
                    std::find(std::begin(kTextureSizes), std::end(kTextureSizes), static_cast<uint32_t>(v)) != std::end(kTextureSizes) &&
                    v == std::floor(v);
                if (known) s.maxTextureSize = static_cast<uint32_t>(v);
                else problem("line " + std::to_string(number) + ": max_texture must be 0, 256, 512, 1024, 2048 or 4096, not '" + value + "'");
            }
            else if (key == "lod_levels")
            {
                float v = 0.0f;
                if (ParseFloat(value, v) && v >= 0.0f && v <= float(kMaxLodLevels) && v == std::floor(v)) s.lodLevels = static_cast<uint32_t>(v);
                else problem("line " + std::to_string(number) + ": lod_levels must be a whole number from 0 to " + std::to_string(kMaxLodLevels) + ", not '" + value + "'");
            }
            else if (key == "lod_reduction")
            {
                float v = 0.0f;
                if (ParseFloat(value, v) && v >= 0.1f && v <= 0.9f) s.lodReduction = v;
                else problem("line " + std::to_string(number) + ": lod_reduction must be a number from 0.1 to 0.9, not '" + value + "'");
            }
            else if (key == "file_lods" || key == "keep_parts" || key == "lights" || key == "effects" || key == "collision")
            {
                bool& target = key == "file_lods" ? s.fileLods : key == "keep_parts" ? s.keepParts : key == "lights" ? s.lights : key == "effects" ? s.effects : s.collision;
                if (value == "0" || value == "1") target = value == "1";
                else problem("line " + std::to_string(number) + ": " + key + " must be 0 or 1, not '" + value + "'");
            }
            else if (key == "vertex_colors")
            {
                if (value == "auto") s.vertexColors = VertexColorUse::Auto;
                else if (value == "on") s.vertexColors = VertexColorUse::On;
                else if (value == "off") s.vertexColors = VertexColorUse::Off;
                else problem("line " + std::to_string(number) + ": vertex_colors must be auto, on or off, not '" + value + "'");
            }
            else if (key == "light_strength")
            {
                float v = 0.0f;
                if (ParseFloat(value, v) && v > 0.0f) s.lightStrength = v;
                else problem("line " + std::to_string(number) + ": the light strength must be a number above 0, not '" + value + "'");
            }
            else
                problem("line " + std::to_string(number) + ": unknown setting '" + key + "'");
        }
        return s;
    }

    std::string ModelImportSettings::FileFor(const std::string& modelPath) { return modelPath + ".import"; }

    ModelImportSettings ModelImportSettings::LoadFor(const std::string& modelPath, std::vector<std::string>* problems)
    {
        std::ifstream file(std::filesystem::path(FileFor(modelPath)), std::ios::binary);
        if (!file) return {};
        std::ostringstream text;
        text << file.rdbuf();
        return Parse(text.str(), problems);
    }

    bool ModelImportSettings::SaveFor(const std::string& modelPath, const ModelImportSettings& settings, std::string* error)
    {
        const std::filesystem::path path = std::filesystem::path(FileFor(modelPath));
        std::error_code ec;
        if (settings.IsDefault())
        {
            std::filesystem::remove(path, ec);              // the defaults need no file
            if (ec && error) *error = "could not remove '" + path.string() + "': " + ec.message();
            return !ec;
        }
        std::ofstream file(path, std::ios::binary | std::ios::trunc);
        if (!file) { if (error) *error = "could not write '" + path.string() + "'"; return false; }
        file << settings.Format();
        file.close();
        if (!file) { if (error) *error = "could not finish writing '" + path.string() + "'"; return false; }
        return true;
    }
}
