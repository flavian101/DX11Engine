#pragma once
#include <cstdint>

namespace DXEngine
{
    // ==================================================================
    // GameClock: how late it is in the game. There is one (GameLoop's), it is told once a frame how long the frame before took, and everything that moves in
    // the world goes by it: the gameplay, animations, particles, the waves of the water, clouds, what a material does over time. So a menu that holds the
    // game holds all of it, and a boat never lies beside the wave it floats on.
    //
    //     clock.BeginFrame(seconds)         the program's frame begins
    //     clock.Hold()                      the game stands still in this frame: a menu is open, another scene is there but not seen yet
    //     clock.Step(), clock.Now()         what the world goes on by, and to
    //     clock.Real()                      what goes on all the same: menus, fades, music, the eye that gets used to the light
    // ==================================================================
    class GameClock
    {
    public:
        // The most the game goes on in one frame. After a hitch (a scene that loads, a dragged window) it goes on where it was instead of leaping: nobody
        // falls through a lift that rose a metre at once. A computer that draws less than ten pictures a second has a slower game.
        static constexpr float kLongestStep = 0.1f;          // seconds

        void BeginFrame(float realSeconds);
        void Hold() { m_Step = 0.0f; m_Held = true; }

        float  Real() const { return m_Real; }               // seconds since the frame before, however many
        float  Step() const { return m_Step; }               // seconds the game goes on in this frame: 0 .. kLongestStep
        double Now() const { return m_Before + m_Step; }     // seconds the game has gone on, with this frame. It never goes back; what counts is the difference
        bool   Held() const { return m_Held; }

    private:
        double m_Before = 0.0;                               // up to the frame before
        float  m_Real = 0.0f, m_Step = 0.0f;
        bool   m_Held = false;
    };
}
