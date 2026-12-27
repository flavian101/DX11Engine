#pragma once
#include "SoundComponents.h"
#include "scene/ComponentSerialization.h"

namespace DXEngine
{
    // The two sound components, and a project's volumes, as JSON.
    namespace SoundJson
    {
        Json::Value Write(const SoundComponent& sound);
        SoundComponent ReadSound(ComponentLoadContext& ctx, const Json::Value& from);
        Json::Value Write(const SoundSpaceComponent& space);
        SoundSpaceComponent ReadSpace(ComponentLoadContext& ctx, const Json::Value& from);

        // Only what is not 1; an empty object: everything is.
        Json::Value Write(const SoundMix& mix);
        SoundMix ReadMix(const Json::Value& from);
    }
}
