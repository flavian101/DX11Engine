#include "dxpch.h"
#include "SoundDescriptions.h"
#include "SoundComponents.h"
#include "scene/ComponentFields.h"
#include <algorithm>

namespace DXEngine
{
    namespace
    {
        void SaveFiles(const SoundComponent& s, Json::Value& out)
        {
            Json::Value files = Json::Value::MakeArray();
            for (const std::string& f : s.files) files.Push(f);
            out.Set("files", std::move(files));
        }

        void LoadFiles(ComponentLoadContext& ctx, SoundComponent& s, const Json::Value& in)
        {
            const Json::Value& files = in["files"];
            for (size_t i = 0; i < files.Size(); ++i)
            {
                if (const std::string& file = files.At(i).AsString(); !file.empty()) s.files.push_back(file);
                else ctx.Warn(ctx.who + ": one of the sound's files has no name, left out");
            }
        }
    }

    void DescribeSounds(ComponentRegistry& registry)
    {
        using S = SoundComponent;
        Describe<S>(registry, "Sound", "sound")
            .Own("files", "Files", SaveFiles, LoadFiles).Hint("A .wav, .mp3, .flac or .ogg file. Several: another one each time, never the same twice in a row.")
            .Number("volume", &S::volume, "Volume", 0.0, S::kLoudest).Usual(0.0, S::kLoudest).Hint("1: as it is in the file").Keyed("sound.volume", "Sound: volume")
            .Number("pitch", &S::pitch, "Pitch", S::kLowest, S::kHighest).Usual(S::kLowest, S::kHighest).Hint("2: an octave higher, and twice as quick").Keyed("sound.pitch", "Sound: pitch")
            .Number("nearest", &S::nearest, "Loudest within", 0.0, S::kFarthest).Step(0.05).Unit("%.2f m").Hint("The inner circle in the viewport")
            .Number("farthest", &S::farthest, "Heard up to", 0.0, S::kFarthest).Step(0.1).Unit("%.1f m").Hint("The outer circle in the viewport")
            .Choice("group", &S::group, "Belongs to", { { SoundGroup::Effects, "effects", "Effects" }, { SoundGroup::Ambience, "ambience", "Ambience" }, { SoundGroup::Voices, "voices", "Voices" },
                { SoundGroup::Music, "music", "Music" }, { SoundGroup::Menus, "menus", "Menus" } }).Hint("Each has a volume of its own (View > Sound volumes). Music and Menus go on while a menu is open.")
            .Choice("plays", &S::plays, "Plays", { { SoundPlays::FromTheStart, "start", "From the start" }, { SoundPlays::InTrigger, "trigger", "While somebody is in a Trigger" },
                { SoundPlays::WhenAsked, "asked", "When it is asked for" } }).Hint("Asked for: by an Animation event (a footstep), by the Screen button it is on, or by a game's code")
            .YesNo("inWorld", &S::inWorld, "From here").Hint("It is heard from where the object is: louder nearby, from its side. Off: everywhere the same (music, wind).")
            .Entity("trigger", &S::trigger, "Waits for", LinkTo::Trigger).OrItsOwn().InUseIf([](const S& s) { return s.plays == SoundPlays::InTrigger; }).OwnPerCopy()
                .Hint("It is heard while somebody is in this Trigger. Nothing: its own.")
            .YesNo("on", &S::on, "On").IfChanged().Hint("Keyframes can turn it on and off")
                .Keyed("sound.on", "Sound: on", "Turned on, it is heard from its start: one moment on a Timeline.")
            .YesNo("once", &S::once, "Only once").IfChanged().Hint("Only the first time somebody goes in")
            .YesNo("repeats", &S::repeats, "Again and again").IfChanged().Hint("Else it is played one time")
            .YesNo("walls", &S::walls, "Walls").IfChanged().Hint("Something solid between it and who listens makes it dull and less loud")
            .Number("volumeVaries", &S::volumeVaries, "Volume by", 0.0, 1.0).IfChanged().Usual(0.0, 1.0).Hint("Up to this much quieter")
            .Number("pitchVaries", &S::pitchVaries, "Pitch by", 0.0, 1.0).IfChanged().Usual(0.0, 1.0).Hint("Up to this much higher or lower. A footstep: 0.05 to 0.1.")
            .Number("pauseLeast", &S::pauseLeast, "Pause", 0.0, 3600.0).IfChanged().Step(0.05).Unit("%.1f s").Hint("Seconds between two, at least. With none at all it goes round without a gap.")
            .Number("pauseMost", &S::pauseMost, "Pause at most", 0.0, 3600.0).IfChanged().Step(0.05).Unit("%.1f s").Hint("Longer than the one above: another pause each time (a bird, a drop)")
            .Number("fadeIn", &S::fadeIn, "Fade in", 0.0, 60.0).IfChanged().Step(0.02).Unit("%.2f s")
            .Number("fadeOut", &S::fadeOut, "Fade out", 0.0, 60.0).IfChanged().Step(0.02).Unit("%.2f s").Hint("When it is made to stop: turned off, or nobody is there any more")
            .Number("doppler", &S::doppler, "Doppler", 0.0, 1.0).IfChanged().Usual(0.0, 1.0).Hint("Higher while it comes nearer, lower when it goes away. 1: as it is in the world.")
            .Repair([](ComponentLoadContext&, S& s) { s.pauseMost = std::max(s.pauseMost, s.pauseLeast); });

        using P = SoundSpaceComponent;
        Describe<P>(registry, "Sound space", "soundSpace")
            .Number("echo", &P::echo, "Echo", 0.0, 1.0).Usual(0.0, 1.0).Hint("How loud it is")
            .Number("seconds", &P::seconds, "Dies away in", 0.1f, P::kLongest).Usual(0.1, P::kLongest).Unit("%.1f s")
            .Number("dull", &P::dull, "Dull", 0.0, 1.0).Usual(0.0, 1.0).Hint("How soon the high tones are gone: stone 0.2, wood and cloth 0.8")
            .Number("shutsOut", &P::shutsOut, "Shuts out", 0.0, 1.0).Usual(0.0, 1.0).Hint("How much less is heard of what is outside: the rain in a hut")
            .Number("fade", &P::fade, "Change", 0.0, 60.0).Step(0.02).Unit("%.2f s").Hint("Seconds to come in or go, when somebody walks in or out")
            .Entity("trigger", &P::trigger, "Shape", LinkTo::Trigger).OrItsOwn().OwnPerCopy().Hint("Its shape is the place: it counts while who listens (the camera) is in it. Nothing: its own, or the whole scene.");
    }
}
