#pragma once
// ============================================================================
// OfferBar: something the editor offers to do, in a small window at the bottom, where the loading bar is: a sentence and its buttons. It waits for an
// answer without being in the way: everything else goes on.
//
//     offers.Offer("The new code is built.", { { "Restart now", [..] { .. } }, { "Later", {} } });
//
// Several wait for each other. One with the same key takes the place of the older one (a second build of the same code).
// ============================================================================
#include <deque>
#include <functional>
#include <string>
#include <vector>

namespace DXEngine
{
    class OfferBar
    {
    public:
        struct Button
        {
            std::string label;
            std::function<void()> act;                        // may be empty: the offer only goes away
        };

        void Offer(const std::string& key, const std::string& text, std::vector<Button> buttons);
        void Withdraw(const std::string& key);
        // Once a frame, inside the editor's ImGui frame. An answer is carried out here, after the window is done.
        void Draw();

        bool IsWaiting() const { return !m_Offers.empty(); }
        const std::string& Text() const;                      // of the one that is seen; "" when there is none
        void Answer(size_t button);                           // what a click does

        static constexpr const char* kWindowTitle = "##offer";

    private:
        struct One { std::string key, text; std::vector<Button> buttons; };
        std::deque<One> m_Offers;
    };
}
