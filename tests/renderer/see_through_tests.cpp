// see_through_tests: in which order glass, water and blended things are drawn, and when the picture is copied for them. Pure logic, no GPU.
#include "renderer/Core/SeeThrough.h"
#include <algorithm>
#include <cstdio>
#include <string>

using namespace DXEngine;
using namespace DirectX;
using SeeThrough::Copy;
using SeeThrough::Drawn;
using SeeThrough::Place;
using SeeThrough::Rect;

static int fails = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); ++fails; } } while (0)

struct Named { char name; Place place; };
static Named Thing(char name, XMFLOAT3 at, XMFLOAT3 half = { 0.5f, 0.5f, 0.5f }) { Named n{ name, {} }; n.place.box = { at, half }; return n; }
static Named Glass(char name, XMFLOAT3 at, XMFLOAT3 half = { 0.5f, 0.5f, 0.5f }) { Named n = Thing(name, at, half); n.place.glass = true; return n; }
static Named Water(char name, XMFLOAT3 at, XMFLOAT3 half = { 300, 0, 300 }) { Named n = Thing(name, at, half); n.place.water = true; return n; }
static Named Fall(char name, XMFLOAT3 at, XMFLOAT3 half = { 0.5f, 0.5f, 0.5f }) { Named n = Thing(name, at, half); n.place.fall = true; return n; }

// the names in the order they are drawn, whatever order they came in
static std::string Order(std::vector<Named> things, XMFLOAT3 eye)
{
    std::string first;
    const auto less = [](const Named& a, const Named& b) { return a.name < b.name; };
    std::sort(things.begin(), things.end(), less);
    int tries = 0;
    do
    {
        std::vector<Named> t = things;
        std::vector<Place*> places;
        for (Named& n : t) places.push_back(&n.place);
        SeeThrough::Rank(places, eye);
        std::stable_sort(t.begin(), t.end(), [](const Named& a, const Named& b) { return SeeThrough::Before(a.place, b.place); });
        std::string order;
        for (const Named& n : t) order += n.name;
        if (first.empty()) first = order;
        CHECK(order == first);
    } while (std::next_permutation(things.begin(), things.end(), less) && ++tries < 200);
    return first;
}

static std::string Plan(const std::vector<Drawn>& things, size_t most = SeeThrough::kMostCopies)
{
    std::string out;
    for (const Copy c : SeeThrough::PlanCopies(things, most)) out += c == Copy::No ? '.' : c == Copy::Picture ? 'P' : 'B';
    return out;
}

int main()
{
    // far to near
    CHECK(Order({ Thing('a', { 0, 0, -5 }), Thing('b', { 0, 0, -9 }), Glass('c', { 0, 0, -7 }) }, { 0, 0, 0 }) == "bca");
    // a glass around something: what is inside comes first, though its middle is nearer
    CHECK(Order({ Glass('o', { 0, 0, -5 }, { 1, 2, 1 }), Glass('i', { 0, 0, -4.6f }, { 0.5f, 0.5f, 0.5f }) }, { 0, 0, 0 }) == "io");
    // ... and with the eye inside both
    CHECK(Order({ Glass('o', { 0, 0, 0 }, { 3, 3, 3 }), Glass('i', { 0, 0, 0 }, { 2, 2, 2 }) }, { 0, 0, 0 }) == "io");

    // water: what is under it first, what is above it last, wherever its middle is; seen from below the other way round
    const std::vector<Named> lake = { Water('w', { 0, 0, 40 }), Thing('u', { 0, -1, -2 }), Thing('v', { 0, -1, -90 }), Glass('a', { 0, 1, -60 }), Thing('b', { 0, 2, -3 }) };
    CHECK(Order(lake, { 0, 3, 0 }) == "vuwab");
    CHECK(Order(lake, { 0, -3, 0 }) == "abwvu");
    // two lakes at different heights, a thing under each and one above both
    CHECK(Order({ Water('l', { 0, 0, 0 }), Water('h', { 100, 5, 0 }, { 200, 0, 200 }), Thing('u', { 0, -1, 0 }), Thing('m', { 0, 2, 0 }), Thing('t', { 0, 7, 0 }) }, { 0, 10, 0 }) == "ulmht");
    // a pond the eye does not look through says nothing: a bottle on a low table on dry ground, a window behind it
    CHECK(Order({ Water('w', { 30, 1, 0 }, { 5, 0, 5 }), Glass('b', { 0, 0.8f, -2 }, { 0.1f, 0.1f, 0.1f }), Glass('f', { 0, 1.5f, -10 }) }, { 0, 1.7f, 0 }) == "wfb");
    // two pieces of one lake are one water
    CHECK(Order({ Water('v', { 0, 0, 0 }), Water('w', { 1, 0, 0 }), Thing('u', { 0, -1, -3 }), Water('h', { 0, 1, 0 }), Thing('t', { 0, 0.5f, -3 }) }, { 0, 3, 0 }).back() == 'h');
    // a river runs downhill: only its distance counts
    CHECK(Order({ Water('r', { 0, 0, -20 }, { 5, 4, 30 }), Thing('n', { 0, -3, -5 }), Thing('f', { 0, 3, -30 }) }, { 0, 5, 0 }) == "frn");
    // a waterfall is blended over the water it stands in: after its river, whose box it has, and after the lake it lands in, from above and from below ...
    const std::vector<Named> cliff = { Water('r', { 0, 5, -20 }, { 5, 6, 30 }), Fall('f', { 0, 5, -20 }, { 5, 6, 30 }), Water('l', { 0, -1, 0 }, { 60, 0, 60 }), Thing('t', { 0, 6, -3 }) };
    CHECK(Order(cliff, { 0, 9, 10 }) == "lrft" || Order(cliff, { 0, 9, 10 }) == "rlft");
    CHECK(Order(cliff, { 0, 3, 40 }).find('f') > Order(cliff, { 0, 3, 40 }).find('r') && Order(cliff, { 0, 3, 40 }).find('f') > Order(cliff, { 0, 3, 40 }).find('l'));
    // ... and a window nearer than all of it after the fall
    CHECK(Order({ Water('r', { 0, 5, -20 }, { 5, 6, 30 }), Fall('f', { 0, 5, -20 }, { 5, 6, 30 }), Glass('w', { 0, 5, 14 }) }, { 0, 5, 16 }) == "rfw");
    // the eye under the lake sees river and fall through its surface: both before it
    CHECK(Order({ Water('r', { 0, 6, -20 }, { 5, 6, 30 }), Fall('f', { 0, 6, -20 }, { 5, 6, 30 }), Water('l', { 0, 1, 0 }, { 60, 0, 60 }) }, { 0, -2, 10 }) == "rfl");
    // two rivers side by side, a fall in each: the far one's first, whichever was made first
    CHECK(Order({ Water('a', { 0, 5, -40 }, { 9, 6, 30 }), Fall('f', { 0, 5, -40 }, { 9, 6, 30 }), Water('b', { 4, 5, -20 }, { 9, 6, 30 }), Fall('g', { 4, 5, -20 }, { 9, 6, 30 }) }, { 0, 5, 20 }) == "abfg");
    CHECK(Order({ Fall('f', { 0, 0, -5 }), Thing('a', { 0, 0, -9 }), Water('w', { 90, 0, 0 }, { 5, 0, 5 }) }, { 0, 0, 0 }) == "waf");      // water it does not reach says nothing

    // where a box is on the screen
    XMFLOAT4X4 m;
    XMStoreFloat4x4(&m, XMMatrixPerspectiveFovLH(XM_PIDIV2, 1.0f, 0.1f, 100.0f));      // looking down +z, 45 degrees to each side
    Rect r = SeeThrough::OnScreen({ { 0, 0, 11 }, { 1, 1, 1 } }, m);
    CHECK(std::abs(r.x0 - 0.45f) < 1e-3f && std::abs(r.x1 - 0.55f) < 1e-3f && std::abs(r.y0 - 0.45f) < 1e-3f && std::abs(r.y1 - 0.55f) < 1e-3f);
    r = SeeThrough::OnScreen({ { 5, 5, 11 }, { 1, 1, 1 } }, m);
    CHECK(r.x0 > 0.65f && r.y1 < 0.35f);                                          // to the right, and up
    r = SeeThrough::OnScreen({ { 0, -1, 0 }, { 50, 0, 50 } }, m);                 // reaches behind the eye
    CHECK(r.x0 == 0.0f && r.y0 == 0.0f && r.x1 == 1.0f && r.y1 == 1.0f);
    r = SeeThrough::OnScreen({ { 90, 0, 11 }, { 1, 1, 1 } }, m);                  // off the screen: overlaps nothing on it
    CHECK(!r.Overlaps(Rect{}));

    // the copies
    const Rect left{ 0.0f, 0.0f, 0.4f, 1.0f }, right{ 0.6f, 0.0f, 1.0f, 1.0f }, all{};
    const Drawn blend{ left, false, false }, glassL{ left, true, false }, glassR{ right, true, false }, roughL{ left, true, true }, roughR{ right, true, true }, sea{ all, true, false };
    CHECK(Plan({}) == "" && Plan({ blend, blend }) == "..");
    CHECK(Plan({ blend, glassR }) == ".P");                                       // the first always
    CHECK(Plan({ glassL, glassR }) == "P." && Plan({ glassL, glassL }) == "PP");  // a second one only for what stands before something
    CHECK(Plan({ glassR, blend, glassR, glassL }) == "P.P.");
    CHECK(Plan({ sea, roughL, glassR }) == "PB." && Plan({ sea, glassL, roughR }) == "PB.");      // blurred when anything that reads that copy is rough
    CHECK(Plan({ roughL, glassL, glassL }) == "BPP");
    CHECK(Plan({ glassL, glassL, glassL, glassL, glassL, glassL }) == "P..PPP");  // too many: the nearest get theirs
    CHECK(Plan({ glassL, glassL, roughL, glassL }, 2) == "B..P" && Plan({ glassL, glassL, glassL }, 1) == "P.." && Plan({ glassL, glassL }, 0) == "P.");

    if (fails) { std::printf("%d check(s) failed\n", fails); return 1; }
    std::printf("see-through tests passed\n");
    return 0;
}
