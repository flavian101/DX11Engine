#include "dxpch.h"
#include "ScreenDescriptions.h"
#include "ScreenComponents.h"
#include "input/InputKeys.h"
#include "scene/ComponentFields.h"
#include <cfloat>

namespace DXEngine
{
    namespace
    {
        void SaveKey(const ScreenMenuComponent& m, Json::Value& out) { out.Set("key", InputKeys::NameOf(m.key)); }

        void LoadKey(ComponentLoadContext& ctx, ScreenMenuComponent& m, const Json::Value& in)
        {
            if (!in.Has("key")) return;
            const std::string& key = in["key"].AsString();
            m.key = InputKeys::Parse(key);
            if (InputKeys::IsMouse(m.key)) m.key = 0;             // (it clicks the menu's buttons)
            if (m.key == 0 && !key.empty()) ctx.Warn(ctx.who + ": the screen menu's key '" + key + "' is not one it can have, it has none");
        }
    }

    void DescribeScreen(ComponentRegistry& registry)
    {
        // which Trigger one waits for, and which menu a button opens, are each linked copy's own
        using R = ScreenRectComponent;
        Describe<R>(registry, "Screen rect", "screenRect")
            .Vector("anchor", &R::anchor, "Place").Step(0.01).Hint("The point of the screen (or of what it is in) it keeps to, whatever the window's shape: 0 0 its top left corner, 1 1 its bottom right")
            .Vector("pivot", &R::pivot, "Its own point").Step(0.01).Hint("The point of its own that is put there")
            .Vector("offset", &R::offset, "Distance").Step(1.0).Unit("%.0f").Hint("From that place, to the right and down. The screen is 1080 high.").Keyed("screen.offset", "Screen: offset")
            .Vector("size", &R::size, "Size").Within(0.0, FLT_MAX).Step(1.0).Unit("%.0f").Hint("Wide and high. The screen is 1080 high.").Keyed("screen.size", "Screen: size")
            .YesNo("fillWidth", &R::fillWidth, "Full width").Hint("As wide as the screen (or what it is in), less the margin")
            .YesNo("fillHeight", &R::fillHeight, "Full height").Hint("As high as the screen (or what it is in), less the margin")
            .Number("margin", &R::margin, "Margin", -10000.0, 10000.0).Step(1.0).Unit("%.0f")
            .Number("opacity", &R::opacity, "Opacity", 0.0, 1.0).Usual(0.0, 1.0).Hint("Of it and of all that is in it")
                .Keyed("screen.opacity", "Screen: opacity", "Of it and all that is in it. A black image over the whole screen that goes from 0 to 1 is a fade to black.")
            .Whole("order", &R::order, "Order", -10000, 10000).Step(0.1).Hint("The higher one is over the lower one")
            .YesNo("visible", &R::visible, "Visible").Keyed("screen.visible", "Screen: visible")
            .Entity("trigger", &R::trigger, "Waits for", LinkTo::Trigger).OrItsOwn().OwnPerCopy().Hint("It is seen while somebody is in this Trigger. Nothing: its own; without one it is seen from the start.")
            .Number("delay", &R::delay, "After", 0.0, 3600.0).IfChanged().Step(0.02).Unit("%.2f s").Hint("Seconds later")
            .Number("fadeIn", &R::fadeIn, "Fade in", 0.0, 60.0).IfChanged().Step(0.02).Unit("%.2f s")
            .Number("fadeOut", &R::fadeOut, "Fade out", 0.0, 60.0).IfChanged().Step(0.02).Unit("%.2f s")
            .Number("seconds", &R::seconds, "For", 0.0, 3600.0).IfChanged().Step(0.05).Unit("%.2f s").Hint("Gone again after so many seconds. 0: it stays (with a Trigger: as long as somebody is there)")
            .YesNo("once", &R::once, "Only once").IfChanged().Hint("Only the first time somebody goes in. With no end (For: 0) it then stays.");

        using T = ScreenTextComponent;
        Describe<T>(registry, "Screen text", "screenText")
            .Text("text", &T::text, "Text").IfMissing("")
            .File("font", &T::font, "Font", FieldFile::Font).Hint("A .ttf or .otf file. Build Game takes it along.")
            .Colour("colour", &T::colour, "Colour").Keyed("text.colour", "Text: colour")
            .Choice("align", &T::align, "Across", { { TextAlign::Left, "left", "Left" }, { TextAlign::Centre, "centre", "Centre" }, { TextAlign::Right, "right", "Right" } }).Hint("Where in its rect the lines stand")
            .Choice("place", &T::place, "Down", { { TextPlace::Top, "top", "Top" }, { TextPlace::Middle, "middle", "Middle" }, { TextPlace::Bottom, "bottom", "Bottom" } }).Hint("Where in its rect the text stands")
            .YesNo("wrap", &T::wrap, "Wrap").Hint("Words that do not fit go on in the next line")
            .Number("size", &T::size, "Size", 1.0, 1000.0).Step(0.25).Unit("%.1f").Hint("The screen is 1080 high").Keyed("text.size", "Text: size")
            .Number("lineSpacing", &T::lineSpacing, "Between lines", 0.1f, 10.0).Step(0.01).Unit("x %.2f")
            .Number("letterSpacing", &T::letterSpacing, "Between letters", -1.0, 10.0).Step(0.002).Unit("%.3f").Hint("In parts of the size: wide apart for the name of a place")
            .Number("outline", &T::outline, "Outline", 0.0, 0.12f).Usual(0.0, 0.12f).Unit("%.3f").Hint("How thick, in parts of the size")
            .Number("shadow", &T::shadow, "Shadow", 0.0, 1.0).Usual(0.0, 1.0).Hint("Behind the letters, so they can be read over anything")
            .Number("lettersPerSecond", &T::lettersPerSecond, "Letters a second", 0.0, 1000.0).Step(0.2).Unit("%.0f").Hint("It appears letter by letter while the game runs. 0: all at once.")
            .Colour("outlineColour", &T::outlineColour, "Outline colour");

        using I = ScreenImageComponent;
        Describe<I>(registry, "Screen image", "screenImage")
            .File("picture", &I::picture, "Picture", FieldFile::Picture).Hint("Drawn over the scene as it is, without any light. Build Game takes it along.")
            .Colour("colour", &I::colour, "Colour").Keyed("image.colour", "Image: colour")
            .Choice("fit", &I::fit, "Fit", { { ImageFit::Stretch, "stretch", "Stretch" }, { ImageFit::Whole, "whole", "All of it" }, { ImageFit::Cover, "cover", "Fill" } })
                .Hint("Stretch: to the rect.  All of it: as large as fits, keeping its shape.  Fill: the rect is full of it, and what is too much is cut off")
            .Number("border", &I::border, "Frame", 0.0, 4096.0).Step(0.25).Unit("%.0f px")
                .Hint("So many of the picture's pixels at each edge keep their size, and only the middle stretches: a frame for panels of any size")
            .Number("rounding", &I::rounding, "Rounding", 0.0, 4096.0).Step(0.25).Unit("%.0f").Hint("Of the corners")
            .Number("amount", &I::amount, "Amount", 0.0, 1.0).Usual(0.0, 1.0).Hint("How much of it is there: a bar. Keyframes can move it.")
                .Keyed("image.amount", "Image: how much of it", "A bar: 0 is empty, 1 is full.")
            .Choice("from", &I::from, "Fills from", { { FillFrom::Left, "left", "The left" }, { FillFrom::Right, "right", "The right" }, { FillFrom::Bottom, "bottom", "The bottom" }, { FillFrom::Top, "top", "The top" } });

        using B = ScreenButtonComponent;
        Describe<B>(registry, "Screen button", "screenButton")
            .Choice("does", &B::does, "Clicked", { { ButtonDoes::Nothing, "nothing", "Nothing" }, { ButtonDoes::GoToScene, "goToScene", "Goes to a scene" }, { ButtonDoes::CloseMenu, "closeMenu", "Closes the menu" },
                { ButtonDoes::OpenMenu, "openMenu", "Opens a menu" }, { ButtonDoes::Quit, "quit", "Quits the game" } }).Hint("What it does")
            .File("scene", &B::scene, "Scene", FieldFile::Scene).Hint("Build Game takes it along")
            .Text("arriveAt", &B::arriveAt, "Arrives at").Hint("The name of an object there. Nothing: where that scene's character stands.")
            .Entity("menu", &B::menu, "Menu", LinkTo::Menu).OwnPerCopy().Hint("The object with the Screen Menu that opens. The one this button is in closes.")
            .Colour("idle", &B::idle, "Colour")
            .Colour("chosen", &B::chosen, "Chosen");

        using M = ScreenMenuComponent;
        Describe<M>(registry, "Screen menu", "screenMenu")
            .Own("key", "Key", SaveKey, LoadKey).Hint("Opens it, and closes it")
            .YesNo("openAtStart", &M::openAtStart, "Open at the start").Hint("A title screen")
            .YesNo("pause", &M::pause, "The game waits").Hint("It stands still while the menu is open");
    }
}
