#pragma once
// ============================================================================
// TextureStreaming: only as much of each picture on the graphics card as the view needs.
//
// A picture seen from far away is drawn from its small levels (mips) alone; the large ones, which are nearly all of its memory, are only
// read when something close asks for them. So a picture begins with its small levels ('startSize'), read from the end of its cooked file
// (TextureCache). Every few frames each view says how finely it draws each picture (TextureNeeds, from the meshes' texture coordinates and
// the distance), and what is missing is read on worker threads and put in place between two frames (ITexture::TakeLevels): whoever has the
// texture just sees it get sharper. The levels asked for are the ones the card would pick, so once they are there the picture is the same.
//
// Nothing is thrown away until memory runs short: then first what has not been seen for longest, then what is finer than its view needs;
// if even that is not enough, the levels stay as they are: a little soft instead of a card that swaps memory, which stutters.
//
// Off by default (every picture is then loaded whole, as ever): the Editor and the Game turn it on. Only pictures loaded for materials and
// models take part (ImageLoader, 'streams'), and only from a cooked file. A material graph may use a picture in any size, and a terrain and
// a sky look at theirs in ways of their own: those ask for all of it.
//
// It also knows every picture that is loaded, so one can be read again from its file, in place, whatever uses it (ReadAgain: its settings
// changed). That works with streaming off as well.
//
// Add from any thread; everything else from the thread that draws.
// ============================================================================
#include "PreparedImage.h"
#include <cstdint>
#include <memory>
#include <string>

namespace DXEngine
{
    namespace RHI { class IGraphicsDevice; class ITexture; }

    namespace TextureStreaming
    {
        struct Settings
        {
            bool     enabled = false;
            uint32_t startSize = 256;         // the largest side of what is always there
            uint64_t memory = 0;              // bytes these pictures may take; 0 = what the card has left beside everything else
        };
        void SetSettings(const Settings& settings);
        Settings GetSettings();
        inline bool Enabled() { return GetSettings().enabled; }

        // ---- the loader's side: 'texture' was just made from 'image' (its pixels may be gone).
        void Add(const std::shared_ptr<RHI::ITexture>& texture, const PreparedImage& image);

        // ---- the views' side
        // Do the views say what they need this frame? (Every few frames: it is not worth it more often.)
        bool Asking();
        // 'texture' is drawn so that one repeat of it covers this many pixels at most. Unknown textures are ignored. kWhole: all of it.
        constexpr float kWhole = 1.0e30f;
        void Need(const RHI::ITexture* texture, float pixelsPerRepeat);
        // A view was drawn and has said all it needs. Also when that was nothing: a scene without pictures has everything it wants, which
        // is not the same as a scene nobody has drawn yet.
        void Told();

        // ---- between two frames (Renderer::Present)
        // Puts in place what was read, and sends for what is missing.
        void Update(const std::shared_ptr<RHI::IGraphicsDevice>& device);

        // Something else is looked at now (another scene): Settled is false until its views have told what they need, and have it.
        void Expect();
        bool Settled();

        // The graphics card was reset (IGraphicsDevice::Renew): every picture is read again, at least as fine as it began; the views then ask for
        // the rest. Returns when they are there. Those that were being loaded meanwhile follow with the next Update.
        void Refill(const std::shared_ptr<RHI::IGraphicsDevice>& device);

        // The file at 'path' has other settings, or is another picture: every texture made from it is read again. Returns how many are.
        size_t ReadAgain(const std::shared_ptr<RHI::IGraphicsDevice>& device, const std::string& path);

        // Waits until nothing is on its way, and puts it in place (tests).
        void Finish(const std::shared_ptr<RHI::IGraphicsDevice>& device);
        // Before the device goes: waits, and forgets every texture.
        void Shutdown();

        struct Stats
        {
            uint32_t pictures = 0;            // that take part
            uint32_t whole = 0;               // of those, there in full
            uint32_t loading = 0;             // on their way now
            uint64_t held = 0;                // bytes on the card
            uint64_t all = 0;                 // what they would take in full
            uint64_t limit = 0;               // what they may take (0: not known, no limit)
            uint32_t tooCoarse = 0;           // that are less fine than the views want
        };
        Stats GetStats();
    }
}
