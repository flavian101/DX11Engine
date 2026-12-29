#include "dxpch.h"
#include "CollisionImport.h"
#include <algorithm>
#include <cctype>

namespace DXEngine
{
    SolidName ParseSolidName(const std::string& name)
    {
        for (const char* wrap : { "UCX_", "UBX_", "USP_", "UCP_" })
            if (name.rfind(wrap, 0) == 0) return { ModelSolid::Wrap, false };
        if (name.rfind("COL_", 0) == 0) return { ModelSolid::Exact, false };

        std::string plain = name;
        const size_t digits = plain.find_last_not_of("0123456789");
        if (digits != std::string::npos && plain[digits] == '.' && digits + 1 < plain.size()) plain.resize(digits);
        std::transform(plain.begin(), plain.end(), plain.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        const auto ends = [&](const std::string& with) { return plain.size() > with.size() && plain.compare(plain.size() - with.size(), with.size(), with) == 0; };
        if (ends("-convcolonly")) return { ModelSolid::Wrap, false };
        if (ends("-colonly"))     return { ModelSolid::Exact, false };
        if (ends("-convcol"))     return { ModelSolid::Wrap, true };
        if (ends("-col"))         return { ModelSolid::Exact, true };
        return {};
    }
}
