#pragma once
#include "ScreenComponents.h"
#include "scene/ComponentSerialization.h"

namespace DXEngine
{
    // The Screen components as they stand in a scene file. Reading never fails: what is wrong is said in ctx.warnings and left at its default.
    namespace ScreenJson
    {
        Json::Value Write(const ScreenRectComponent& rect);
        Json::Value Write(const ScreenTextComponent& text);
        Json::Value Write(const ScreenImageComponent& image);
        Json::Value Write(const ScreenButtonComponent& button);
        Json::Value Write(const ScreenMenuComponent& menu);
        ScreenRectComponent   ReadRect(ComponentLoadContext& ctx, const Json::Value& from);
        ScreenTextComponent   ReadText(ComponentLoadContext& ctx, const Json::Value& from);
        ScreenImageComponent  ReadImage(ComponentLoadContext& ctx, const Json::Value& from);
        ScreenButtonComponent ReadButton(ComponentLoadContext& ctx, const Json::Value& from);
        ScreenMenuComponent   ReadMenu(ComponentLoadContext& ctx, const Json::Value& from);
    }
}
