#include "dxpch.h"
#include "ScreenJson.h"
#include "input/InputKeys.h"
#include <algorithm>
#include <cmath>

namespace DXEngine::ScreenJson
{
    using Json::Value;
    using namespace SceneJson;

    namespace
    {
        const EnumName<TextAlign> kAligns[] = { { TextAlign::Left, "left" }, { TextAlign::Centre, "centre" }, { TextAlign::Right, "right" } };
        const EnumName<TextPlace> kPlaces[] = { { TextPlace::Top, "top" }, { TextPlace::Middle, "middle" }, { TextPlace::Bottom, "bottom" } };
        const EnumName<ImageFit> kFits[] = { { ImageFit::Stretch, "stretch" }, { ImageFit::Whole, "whole" }, { ImageFit::Cover, "cover" } };
        const EnumName<FillFrom> kFroms[] = { { FillFrom::Left, "left" }, { FillFrom::Right, "right" }, { FillFrom::Bottom, "bottom" }, { FillFrom::Top, "top" } };
        const EnumName<ButtonDoes> kDoes[] = { { ButtonDoes::Nothing, "nothing" }, { ButtonDoes::GoToScene, "goToScene" }, { ButtonDoes::CloseMenu, "closeMenu" },
            { ButtonDoes::OpenMenu, "openMenu" }, { ButtonDoes::Quit, "quit" } };

        const NumberField<ScreenRectComponent> kRectFields[] = {
            { "margin", &ScreenRectComponent::margin, -10000.0f, 10000.0f }, { "opacity", &ScreenRectComponent::opacity, 0.0f, 1.0f } };
        const NumberField<ScreenRectComponent> kTimes[] = {                         // (written when they are not 0)
            { "delay", &ScreenRectComponent::delay, 0.0f, 3600.0f }, { "fadeIn", &ScreenRectComponent::fadeIn, 0.0f, 60.0f },
            { "fadeOut", &ScreenRectComponent::fadeOut, 0.0f, 60.0f }, { "seconds", &ScreenRectComponent::seconds, 0.0f, 3600.0f } };
        const NumberField<ScreenTextComponent> kTextFields[] = {
            { "size", &ScreenTextComponent::size, 1.0f, 1000.0f }, { "lineSpacing", &ScreenTextComponent::lineSpacing, 0.1f, 10.0f },
            { "letterSpacing", &ScreenTextComponent::letterSpacing, -1.0f, 10.0f }, { "outline", &ScreenTextComponent::outline, 0.0f, 0.12f },
            { "shadow", &ScreenTextComponent::shadow, 0.0f, 1.0f }, { "lettersPerSecond", &ScreenTextComponent::lettersPerSecond, 0.0f, 1000.0f } };
        const NumberField<ScreenImageComponent> kImageFields[] = {
            { "border", &ScreenImageComponent::border, 0.0f, 4096.0f }, { "rounding", &ScreenImageComponent::rounding, 0.0f, 4096.0f },
            { "amount", &ScreenImageComponent::amount, 0.0f, 1.0f } };

        template<class T, size_t N> void ReadNumbers(ComponentLoadContext& ctx, const Value& from, const char* what, const NumberField<T> (&fields)[N], T& to)
        {
            for (const auto& f : fields) ReadClamped(ctx, from, what, f.key, to.*f.field, f.lowest, f.highest);
        }
        void ReadSeveral(ComponentLoadContext& ctx, const Value& from, const char* what, const char* key, float* to, size_t n)
        {
            if (from.Has(key) && !ReadFloats(from[key], to, n)) ctx.Warn(ctx.who + ": " + what + " '" + key + "' is not " + std::to_string(n) + " numbers, kept the default");
        }
        template<class E, size_t N> void ReadChoice(ComponentLoadContext& ctx, const Value& from, const char* what, const char* key, const EnumName<E> (&names)[N], E& to)
        {
            if (from.Has(key) && !ParseEnum(names, from[key].AsString(), to)) ctx.Warn(ctx.who + ": " + what + " '" + key + "' cannot be '" + from[key].AsString() + "', kept the default");
        }
        void ReadId(ComponentLoadContext& ctx, const Value& from, const char* what, const char* key, Uuid& to)
        {
            if (from.Has(key) && !Uuid::Parse(from[key].AsString(), to)) ctx.Warn(ctx.who + ": " + what + " '" + key + "' is not an id, it has none");
        }
    }

    Value Write(const ScreenRectComponent& r)
    {
        Value o = Value::MakeObject();
        o.Set("anchor", Floats(&r.anchor.x, 2)).Set("pivot", Floats(&r.pivot.x, 2)).Set("offset", Floats(&r.offset.x, 2)).Set("size", Floats(&r.size.x, 2));
        o.Set("fillWidth", r.fillWidth).Set("fillHeight", r.fillHeight);
        for (const auto& f : kRectFields) o.Set(f.key, r.*f.field);
        o.Set("order", static_cast<double>(r.order)).Set("visible", r.visible);
        if (r.trigger) o.Set("trigger", r.trigger.ToString());
        for (const auto& f : kTimes) if (r.*f.field != 0.0f) o.Set(f.key, r.*f.field);
        if (r.once) o.Set("once", true);
        return o;
    }

    ScreenRectComponent ReadRect(ComponentLoadContext& ctx, const Value& j)
    {
        ScreenRectComponent r;
        const char* what = "screen rect";
        ReadSeveral(ctx, j, what, "anchor", &r.anchor.x, 2);
        ReadSeveral(ctx, j, what, "pivot", &r.pivot.x, 2);
        ReadSeveral(ctx, j, what, "offset", &r.offset.x, 2);
        ReadSeveral(ctx, j, what, "size", &r.size.x, 2);
        r.size.x = std::max(r.size.x, 0.0f);
        r.size.y = std::max(r.size.y, 0.0f);
        r.fillWidth = j["fillWidth"].AsBool(false);
        r.fillHeight = j["fillHeight"].AsBool(false);
        ReadNumbers(ctx, j, what, kRectFields, r);
        r.order = std::clamp(j["order"].AsInt(0), -10000, 10000);
        r.visible = j["visible"].AsBool(true);
        ReadId(ctx, j, what, "trigger", r.trigger);
        ReadNumbers(ctx, j, what, kTimes, r);
        r.once = j["once"].AsBool(false);
        return r;
    }

    Value Write(const ScreenTextComponent& t)
    {
        Value o = Value::MakeObject();
        o.Set("text", t.text).Set("font", t.font).Set("colour", Floats(&t.colour.x, 4)).Set("align", NameOf(kAligns, t.align)).Set("place", NameOf(kPlaces, t.place)).Set("wrap", t.wrap);
        for (const auto& f : kTextFields) o.Set(f.key, t.*f.field);
        o.Set("outlineColour", Floats(&t.outlineColour.x, 3));
        return o;
    }

    ScreenTextComponent ReadText(ComponentLoadContext& ctx, const Value& j)
    {
        ScreenTextComponent t;
        const char* what = "screen text";
        t.text = j["text"].AsString();
        t.font = j["font"].AsString();
        ReadSeveral(ctx, j, what, "colour", &t.colour.x, 4);
        ReadChoice(ctx, j, what, "align", kAligns, t.align);
        ReadChoice(ctx, j, what, "place", kPlaces, t.place);
        t.wrap = j["wrap"].AsBool(true);
        ReadNumbers(ctx, j, what, kTextFields, t);
        ReadSeveral(ctx, j, what, "outlineColour", &t.outlineColour.x, 3);
        return t;
    }

    Value Write(const ScreenImageComponent& i)
    {
        Value o = Value::MakeObject();
        o.Set("picture", i.picture).Set("colour", Floats(&i.colour.x, 4)).Set("fit", NameOf(kFits, i.fit));
        for (const auto& f : kImageFields) o.Set(f.key, i.*f.field);
        o.Set("from", NameOf(kFroms, i.from));
        return o;
    }

    ScreenImageComponent ReadImage(ComponentLoadContext& ctx, const Value& j)
    {
        ScreenImageComponent i;
        const char* what = "screen image";
        i.picture = j["picture"].AsString();
        ReadSeveral(ctx, j, what, "colour", &i.colour.x, 4);
        ReadChoice(ctx, j, what, "fit", kFits, i.fit);
        ReadNumbers(ctx, j, what, kImageFields, i);
        ReadChoice(ctx, j, what, "from", kFroms, i.from);
        return i;
    }

    Value Write(const ScreenButtonComponent& b)
    {
        Value o = Value::MakeObject();
        o.Set("does", NameOf(kDoes, b.does)).Set("scene", b.scene).Set("arriveAt", b.arriveAt);
        if (b.menu) o.Set("menu", b.menu.ToString());
        o.Set("idle", Floats(&b.idle.x, 3)).Set("chosen", Floats(&b.chosen.x, 3));
        return o;
    }

    ScreenButtonComponent ReadButton(ComponentLoadContext& ctx, const Value& j)
    {
        ScreenButtonComponent b;
        const char* what = "screen button";
        ReadChoice(ctx, j, what, "does", kDoes, b.does);
        b.scene = j["scene"].AsString();
        b.arriveAt = j["arriveAt"].AsString();
        ReadId(ctx, j, what, "menu", b.menu);
        ReadSeveral(ctx, j, what, "idle", &b.idle.x, 3);
        ReadSeveral(ctx, j, what, "chosen", &b.chosen.x, 3);
        return b;
    }

    Value Write(const ScreenMenuComponent& m)
    {
        Value o = Value::MakeObject();
        o.Set("key", InputKeys::NameOf(m.key)).Set("openAtStart", m.openAtStart).Set("pause", m.pause);
        return o;
    }

    ScreenMenuComponent ReadMenu(ComponentLoadContext& ctx, const Value& j)
    {
        ScreenMenuComponent m;
        if (j.Has("key"))
        {
            const std::string key = j["key"].AsString();
            m.key = InputKeys::Parse(key);
            if (InputKeys::IsMouse(m.key)) m.key = 0;             // (it clicks the menu's buttons)
            if (m.key == 0 && !key.empty()) ctx.Warn(ctx.who + ": the screen menu's key '" + key + "' is not one it can have, it has none");
        }
        m.openAtStart = j["openAtStart"].AsBool(false);
        m.pause = j["pause"].AsBool(true);
        return m;
    }
}
