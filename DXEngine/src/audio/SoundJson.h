#pragma once
#include "SoundComponents.h"
#include "serialization/Json.h"

namespace DXEngine
{
    // A project's volumes as JSON. (The sound components are described: SoundDescriptions.cpp.)
    namespace SoundJson
    {
        // Only what is not 1; an empty object: everything is.
        Json::Value Write(const SoundMix& mix);
        SoundMix ReadMix(const Json::Value& from);
    }
}
