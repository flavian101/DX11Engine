#include "TextureNames.h"
#include <algorithm>
#include <cctype>
#include <initializer_list>

namespace DXEngine
{
    namespace
    {
        std::string BareName(const std::string& file)
        {
            const size_t slash = file.find_last_of("/\\");
            std::string name = slash == std::string::npos ? file : file.substr(slash + 1);
            const size_t dot = name.find_last_of('.');
            if (dot != std::string::npos) name.resize(dot);
            return name;
        }

        // lower case, split at every character that is no letter or digit
        std::vector<std::string> Tokens(const std::string& file)
        {
            std::vector<std::string> tokens;
            std::string current;
            for (const char c : BareName(file))
            {
                if (std::isalnum(static_cast<unsigned char>(c))) current.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
                else if (!current.empty()) { tokens.push_back(current); current.clear(); }
            }
            if (!current.empty()) tokens.push_back(current);
            return tokens;
        }

        using Words = std::initializer_list<const char*>;
        bool Is(const std::string& token, Words words) { return std::any_of(words.begin(), words.end(), [&](const char* w) { return token == w; }); }
        bool HasToken(const std::string& file, Words words)
        {
            const std::vector<std::string> tokens = Tokens(file);
            return std::any_of(tokens.begin(), tokens.end(), [&](const std::string& t) { return Is(t, words); });
        }

        bool IsGloss(const std::string& t)     { return Is(t, { "gloss", "glossiness", "glossy", "smoothness", "smooth" }); }
        bool IsRoughness(const std::string& t) { return Is(t, { "rough", "roughness", "rgh" }); }
        bool IsMetallic(const std::string& t)  { return Is(t, { "metal", "metallic", "metalness", "metalic" }); }
        bool IsOcclusion(const std::string& t) { return Is(t, { "ao", "occlusion", "ambientocclusion", "occ" }); }
        bool IsNormal(const std::string& t)    { return Is(t, { "normal", "normals", "nor", "nrm", "norm", "nrml", "normalgl", "normalogl", "normalopengl", "normaldx", "normaldirectx" }); }

        enum Layout { ORM, RMA, MRA, GltfPair, UnityMask, UnityMetallic, None };

        Layout LayoutOfToken(const std::string& t)
        {
            if (Is(t, { "orm", "arm", "aorm", "occlusionroughnessmetallic", "aoroughnessmetallic", "occlusionroughmetal", "occlusionroughnessmetal" })) return ORM;
            if (Is(t, { "rma", "rmo", "roughnessmetallicao", "roughnessmetallicocclusion" })) return RMA;
            if (Is(t, { "mra", "mro", "mrao", "metallicroughnessao", "metallicroughnessocclusion" })) return MRA;
            if (Is(t, { "metallicroughness", "metalroughness", "metalrough", "metalnessroughness", "roughnessmetallic", "roughnessmetalness", "roughmetal" })) return GltfPair;
            if (Is(t, { "maskmap" })) return UnityMask;
            if (Is(t, { "metallicsmoothness", "metalsmoothness", "metallicgloss" })) return UnityMetallic;
            return None;
        }

        // The slot of one word; Count: it says nothing.
        TextureSlot SlotOf(const std::string& t)
        {
            if (Is(t, { "diffuse", "diff", "albedo", "alb", "color", "colour", "col", "basecolor", "basecolour", "basemap", "basecolormap", "albedotransparency", "basecoloropacity" })) return TextureSlot::Diffuse;
            if (IsNormal(t)) return TextureSlot::Normal;
            if (IsRoughness(t) || IsGloss(t)) return TextureSlot::Roughness;
            if (IsMetallic(t)) return TextureSlot::Metallic;
            if (IsOcclusion(t)) return TextureSlot::AmbientOcclusion;
            if (Is(t, { "height", "displacement", "disp" })) return TextureSlot::Height;
            if (Is(t, { "emissive", "emission", "emit", "glow" })) return TextureSlot::Emissive;
            if (Is(t, { "opacity", "alpha" })) return TextureSlot::Opacity;
            return TextureSlot::Count;
        }

        bool IsAmbiguous(const std::string& t) { return Is(t, { "metal", "metallic", "rough", "smooth", "glossy", "arm" }); }

        // "smooth_concrete", "rusty_metal_plate", "arm_diffuse": words that also say what a thing is made of speak of a map only where nothing but a size, a number
        // or a convention comes after them ("plate_metal_2k").
        bool SpeaksOfAMap(const std::vector<std::string>& tokens, size_t i)
        {
            if (!IsAmbiguous(tokens[i])) return true;
            return std::all_of(tokens.begin() + static_cast<std::ptrdiff_t>(i) + 1, tokens.end(), [](const std::string& t)
            {
                return std::isdigit(static_cast<unsigned char>(t[0])) || (t.size() > 1 && t[0] == 'v' && std::isdigit(static_cast<unsigned char>(t[1]))) || Is(t, { "map", "tex", "texture", "gl", "ogl", "opengl", "dx", "directx", "d3d", "raw", "linear" });
            });
        }

        // "Hull_Occlusion_Roughness_Metallic": the maps one after the other, from the word 'i' on. 'last' is the last of them.
        Layout LayoutOfWords(const std::vector<std::string>& tokens, size_t i, size_t& last)
        {
            const auto is = [&](size_t at, bool (*what)(const std::string&)) { return at < tokens.size() && what(tokens[at]); };
            const auto ends = [&](size_t at) { last = at; return SpeaksOfAMap(tokens, at); };
            // (the first one a word for maps only: "gun_metal_roughness" is the roughness of gun metal, "gun_metallic_roughness" is both)
            const bool rough = is(i, IsRoughness) && tokens[i] != "rough", metal = is(i, IsMetallic) && tokens[i] != "metal";
            if (is(i, IsOcclusion) && is(i + 1, IsRoughness) && is(i + 2, IsMetallic) && ends(i + 2)) return ORM;
            if (rough && is(i + 1, IsMetallic) && is(i + 2, IsOcclusion) && ends(i + 2)) return RMA;
            if (metal && is(i + 1, IsRoughness) && is(i + 2, IsOcclusion) && ends(i + 2)) return MRA;
            if (rough && is(i + 1, IsMetallic) && ends(i + 1)) return GltfPair;
            if (metal && is(i + 1, IsRoughness) && ends(i + 1)) return GltfPair;
            if (metal && is(i + 1, IsGloss) && ends(i + 1)) return UnityMetallic;
            return None;
        }

        // The layout a name speaks of, and which of its tokens say so ([first, last]).
        Layout LayoutOf(const std::string& file, const std::vector<std::string>& tokens, size_t& first, size_t& last)
        {
            Layout found = None;
            bool single = false;                               // a word for one map comes after it: "robot_arm_roughness" is the roughness of an arm
            for (size_t i = 0; i < tokens.size(); ++i)
            {
                if (const Layout one = LayoutOfToken(tokens[i]); one != None && SpeaksOfAMap(tokens, i)) { found = one; first = last = i; single = false; continue; }
                size_t end = i;
                if (const Layout words = LayoutOfWords(tokens, i, end); words != None)
                {
                    found = words;
                    first = i; last = i = end;
                    single = false;
                    continue;
                }
                single = single || ((SlotOf(tokens[i]) != TextureSlot::Count || Is(tokens[i], { "specular", "spec" })) && SpeaksOfAMap(tokens, i));
            }
            if (found != None) return single ? None : found;
            // "RockORM": the letters stand at the end, without anything between
            const std::string name = BareName(file);
            if (name.size() > 3 && !std::isupper(static_cast<unsigned char>(name[name.size() - 4])) && std::isalnum(static_cast<unsigned char>(name[name.size() - 4])))
            {
                const std::string end = name.substr(name.size() - 3);
                first = last = tokens.size() - 1;
                if (end == "ORM" || end == "ARM") return ORM;
                if (end == "RMA") return RMA;
                if (end == "MRA") return MRA;
            }
            return None;
        }

    }

    namespace PackedLayouts
    {
        const std::vector<PackedLayout>& All()
        {
            constexpr int none = PackedLayout::kNone;
            static const std::vector<PackedLayout> kLayouts = {              // in the order of Layout above
                //  name                                             occlusion roughness metallic smoothness
                { "ORM / ARM: occlusion, roughness, metallic",           0,    1,    2,    false },
                { "RMA: roughness, metallic, occlusion",                 2,    0,    1,    false },
                { "MRA: metallic, roughness, occlusion",                 2,    1,    0,    false },
                { "glTF: roughness in G, metallic in B",                 none, 1,    2,    false },
                { "Unity mask map: metallic, occlusion, smoothness in A", 1,   3,    0,    true  },
                { "Unity metallic: smoothness in A",                     none, 3,    0,    true  },
            };
            return kLayouts;
        }

        const PackedLayout* FromName(const std::string& file)
        {
            size_t first = 0, last = 0;
            const Layout layout = LayoutOf(file, Tokens(file), first, last);
            return layout == None ? nullptr : &All()[static_cast<size_t>(layout)];
        }

        const PackedLayout* Find(int occlusion, int roughness, int metallic, bool smoothness)
        {
            for (const PackedLayout& l : All())
                if (l.occlusion == occlusion && l.roughness == roughness && l.metallic == metallic && l.smoothness == smoothness) return &l;
            return nullptr;
        }
    }

    bool NameHintsPackedData(const std::string& file) { return PackedLayouts::FromName(file) != nullptr; }
    bool NameHintsGloss(const std::string& file)
    {
        const std::vector<std::string> tokens = Tokens(file);
        for (size_t i = tokens.size(); i-- > 0;) if (IsGloss(tokens[i]) || IsRoughness(tokens[i])) return IsGloss(tokens[i]) && SpeaksOfAMap(tokens, i);      // (the last one counts: "rough_wood_gloss")
        return false;
    }
    bool NameHintsRoughness(const std::string& file)
    {
        const std::vector<std::string> tokens = Tokens(file);
        for (size_t i = tokens.size(); i-- > 0;) if (IsGloss(tokens[i]) || IsRoughness(tokens[i])) return IsRoughness(tokens[i]);
        return false;
    }
    bool NameHintsDirectX(const std::string& file)    { return HasToken(file, { "dx", "directx", "d3d", "normaldx", "normaldirectx" }); }
    bool NameHintsNormal(const std::string& file)     { const std::vector<std::string> tokens = Tokens(file); return std::any_of(tokens.begin(), tokens.end(), IsNormal); }

    namespace TextureNames
    {
        Meaning Of(const std::string& file)
        {
            const std::vector<std::string> tokens = Tokens(file);
            Meaning meaning;
            for (const std::string& t : tokens) meaning.whole += (meaning.whole.empty() ? "" : "_") + t;
            size_t first = tokens.size(), last = 0;
            if (LayoutOf(file, tokens, first, last) != None)
            {
                meaning.slot = TextureSlot::Specular;                                                      // (the slot for packed data)
                meaning.perhaps = tokens[first] == "arm";                                                  // ("robot_arm.png")
            }
            else
                for (size_t i = tokens.size(); i-- > 0 && meaning.slot == TextureSlot::Count;)          // (the last word that says something: "metal_door_normal")
                    if (const TextureSlot slot = SlotOf(tokens[i]); slot != TextureSlot::Count && SpeaksOfAMap(tokens, i)) { meaning.slot = slot; meaning.perhaps = IsAmbiguous(tokens[i]); first = i; }
            if (meaning.slot == TextureSlot::Count) first = tokens.size();
            if (first < tokens.size() && first > 0 && tokens[first] == "color" && tokens[first - 1] == "base") --first;      // "base_color"
            if (first < tokens.size() && first > 0 && tokens[first] == "occlusion" && tokens[first - 1] == "ambient") --first;
            for (size_t i = 0; i < first; ++i) meaning.subject += (i ? "_" : "") + tokens[i];
            if (first == 0 && !tokens.empty() && meaning.slot == TextureSlot::Specular && !BareName(file).empty())
            {   // "RockORM": one token, the subject is what stands before the letters
                std::string whole = tokens[0];
                if (whole.size() > 3 && LayoutOfToken(whole) == None) meaning.subject = whole.substr(0, whole.size() - 3);
            }
            return meaning;
        }

        bool SameSubject(const Meaning& a, const Meaning& b)
        {
            const auto of = [](const Meaning& picture, const Meaning& map) { return (picture.perhaps || picture.slot == TextureSlot::Count) && map.slot != TextureSlot::Count && picture.whole == map.subject; };
            if (of(a, b) || of(b, a)) return true;
            return a.slot != TextureSlot::Count && b.slot != TextureSlot::Count && a.subject == b.subject;
        }

        std::vector<std::pair<TextureSlot, std::string>> Sort(const std::vector<std::string>& files, const std::string& given)
        {
            std::string colour;
            std::vector<Meaning> all;
            for (const std::string& file : files) all.push_back(Of(file));
            if (std::none_of(all.begin(), all.end(), [](const Meaning& m) { return m.slot == TextureSlot::Diffuse; }))
            {
                for (size_t i = 0; i < files.size() && colour.empty(); ++i)
                    if ((all[i].perhaps || all[i].slot == TextureSlot::Count)
                        && std::any_of(all.begin(), all.end(), [&](const Meaning& m) { return m.slot != TextureSlot::Count && m.subject == all[i].whole; })) colour = files[i];
                if (colour.empty()) colour = given;
                if (colour.empty() && files.size() == 1 && all[0].perhaps && all[0].slot != TextureSlot::Specular) colour = files[0];      // ("rock_arm_2k.jpg" is packed)
            }

            std::vector<std::pair<TextureSlot, std::string>> sorted;
            const auto of = [&](TextureSlot slot) { return std::find_if(sorted.begin(), sorted.end(), [&](const auto& s) { return s.first == slot; }); };
            for (const std::string& file : files)
            {
                const TextureSlot slot = Of(file).slot;
                if (slot == TextureSlot::Count || file == colour) continue;
                const auto there = of(slot);
                if (there == sorted.end()) sorted.push_back({ slot, file });
                else if (slot == TextureSlot::Normal && NameHintsDirectX(there->second) && !NameHintsDirectX(file)) there->second = file;
            }
            if (const auto packed = of(TextureSlot::Specular); packed != sorted.end())      // it has them all: the single ones would be there twice
            {
                const PackedLayout* layout = PackedLayouts::FromName(packed->second);
                const bool occlusion = layout && layout->occlusion != PackedLayout::kNone;
                std::erase_if(sorted, [&](const auto& s) { return s.first == TextureSlot::Roughness || s.first == TextureSlot::Metallic || (occlusion && s.first == TextureSlot::AmbientOcclusion); });
            }
            if (!colour.empty()) sorted.push_back({ TextureSlot::Diffuse, colour });
            std::sort(sorted.begin(), sorted.end());
            return sorted;
        }
    }
}
