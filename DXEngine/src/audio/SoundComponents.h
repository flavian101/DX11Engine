#pragma once
// ============================================================================
// What a scene sounds like. Two components, each on any object, neither there unless somebody adds it:
//
//   Sound         something that is heard: from where the object is, or everywhere (music). From the start, while somebody is in a Trigger, or when it is
//                 asked for: a footstep (animation events), a blow (contact events), a Screen button, a game's code:  entity.Runtime<SoundComponent>().Ask();
//   Sound space   a place with an echo of its own, and with less of what is outside: a cave, a hall, a hut in the rain
//
// game/SoundHost plays them, in the game and in the editor's Play.
// ============================================================================
#include "core/Uuid.h"
#include <DirectXMath.h>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace DXEngine
{
    // What a sound belongs to: each has a volume of its own (SoundMix), and what a menu holds is held by it.
    enum class SoundGroup : uint8_t { Effects, Ambience, Voices, Music, Menus };       // Music and Menus go on while a menu holds the game
    constexpr size_t kSoundGroupCount = 5;
    const char* SoundGroupName(SoundGroup group);

    // How loud the groups are to each other, and all of it. Of the project (.dxproject, game.json), not of a scene.
    struct SoundMix
    {
        float all = 1.0f;
        float groups[kSoundGroupCount]{ 1.0f, 1.0f, 1.0f, 1.0f, 1.0f };
        float Of(SoundGroup group) const { return all * groups[static_cast<size_t>(group)]; }
        bool operator==(const SoundMix&) const = default;
    };

    enum class SoundPlays : uint8_t { FromTheStart, InTrigger, WhenAsked };

    // Never saved; a copy starts anew. What is heard right now is SoundHost's.
    struct SoundRuntime
    {
        uint32_t asked = 0;                              // how often since the last frame
        float loud = 1.0f;                               // the loudest of those: 0..1 of the Sound's volume
        std::optional<DirectX::XMFLOAT3> at;             // ... and where that one is, in the world (none: where the object is)
        float behind = 0.0f;                             // 0..1: something solid is between it and who listens (GameSystems)
        bool  blocked = false;                           // ... where 'behind' is going

        // It is heard in the next frame; asked for several times in one frame, once: the loudest. 'how' loud: a light knock is quieter than a hard one.
        // 'where': a floor is heard where something fell on it, not in its middle. It stays there while the object goes on.
        void Ask(float how = 1.0f, const std::optional<DirectX::XMFLOAT3>& where = {})
        {
            if (asked++ == 0 || how > loud) { loud = how; at = where; }
        }
    };

    struct SoundComponent
    {
        using Runtime = SoundRuntime;

        std::vector<std::string> files;                  // one of them, another one each time (never the same twice in a row)
        bool  on = true;                                 // turned on again: from its start
        float volume = 1.0f;                             // 0..2
        float pitch = 1.0f;                              // 0.25..4
        float volumeVaries = 0.0f, pitchVaries = 0.0f;   // 0..1: each time it is up to this much quieter; higher or lower
        SoundGroup group = SoundGroup::Effects;

        // ---- when
        SoundPlays plays = SoundPlays::FromTheStart;
        Uuid  trigger;                                   // InTrigger: none = the one on the object itself
        bool  once = false;                              // InTrigger: only the first time
        bool  repeats = false;                           // again and again (InTrigger: while somebody is there), else one time
        float pauseLeast = 0.0f, pauseMost = 0.0f;       // seconds between two; both 0: round and round without a gap
        float fadeIn = 0.0f, fadeOut = 0.0f;             // seconds; fadeOut: when it is made to stop

        // ---- where
        bool  inWorld = true;                            // false: everywhere the same, as it is in the file (music)
        float nearest = 2.0f;                            // metres: as loud as it gets
        float farthest = 30.0f;                          // no longer heard
        bool  walls = false;                             // what is solid between it and who listens makes it dull
        float doppler = 0.0f;                            // 0..1: higher when it comes nearer, lower when it goes

        bool Gapless() const { return repeats && pauseMost <= 0.0f; }

        static constexpr float kLoudest = 2.0f, kLowest = 0.25f, kHighest = 4.0f, kFarthest = 10000.0f;
    };

    struct SoundSpaceComponent
    {
        // where: in a Trigger's shape (whoever listens has to be in it), the one on the object itself, or everywhere when there is none
        Uuid  trigger;
        float echo = 0.4f;                               // 0..1
        float seconds = 1.5f;                            // until it is gone
        float dull = 0.4f;                               // 0..1: wood and cloth 0.8, stone 0.2
        float shutsOut = 0.0f;                           // 0..1: how much less is heard of what is outside
        float fade = 0.5f;                               // seconds to come in or go

        static constexpr float kLongest = 10.0f;
    };
}
