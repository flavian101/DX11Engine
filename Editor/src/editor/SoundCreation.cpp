#include "dxpch.h"
#include "SoundCreation.h"
#include "SceneEditing.h"
#include "assets/AssetCatalog.h"
#include "physics/TriggerComponent.h"

namespace DXEngine
{
    const char* SoundCreation::Name(Kind kind)
    {
        switch (kind)
        {
        case Kind::Here:         return "Sound";
        case Kind::Ambience:     return "Ambience";
        case Kind::Music:        return "Music";
        case Kind::WalkingIn:    return "Sound of a place";
        case Kind::WhenAsked:    return "Footsteps";
        case Kind::Button:       return "Click";
        case Kind::EchoOfAPlace: return "Echo";
        }
        return "";
    }

    SoundComponent SoundCreation::Settings(Kind kind)
    {
        SoundComponent s;
        switch (kind)
        {
        case Kind::Here:      s.repeats = true; break;
        case Kind::Ambience:  s.repeats = true; s.inWorld = false; s.group = SoundGroup::Ambience; s.fadeIn = s.fadeOut = 1.0f; break;
        case Kind::Music:     s.repeats = true; s.inWorld = false; s.group = SoundGroup::Music; s.fadeIn = 1.0f; s.fadeOut = 2.0f; break;
        case Kind::WalkingIn: s.plays = SoundPlays::InTrigger; break;
        case Kind::WhenAsked: s.plays = SoundPlays::WhenAsked; s.volumeVaries = 0.2f; s.pitchVaries = 0.08f; break;
        case Kind::Button:    s.plays = SoundPlays::WhenAsked; s.inWorld = false; s.group = SoundGroup::Menus; break;
        case Kind::EchoOfAPlace: break;
        }
        return s;
    }

    Entity SoundCreation::Create(Scene& scene, Kind kind, Entity parent, Entity trigger, const std::string& file)
    {
        const std::string name = file.empty() ? Name(kind) : Assets::FileStem(file);
        Entity e = SceneEditing::CreateEmpty(scene, name.c_str(), parent);
        Uuid waits;
        if (kind == Kind::WalkingIn || kind == Kind::EchoOfAPlace)
        {
            if (trigger.IsValid() && trigger.Has<TriggerComponent>()) waits = scene.GetUuid(trigger);
            else e.Add<TriggerComponent>();
        }
        if (kind == Kind::EchoOfAPlace)
        {
            e.Add<SoundSpaceComponent>().trigger = waits;
            return e;
        }
        SoundComponent s = Settings(kind);
        s.trigger = waits;
        if (!file.empty()) s.files = { file };
        e.Add<SoundComponent>(s);
        return e;
    }
}
