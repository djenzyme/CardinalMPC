// Unit test for the touch gestures of the MPC pugl backend (mpc_sdl2.c), without a display.
// Feeds synthetic SDL finger events and checks the pugl events that come out.
// Build and run: sh mpc/tests/run.sh   (needs SDL2 and GL headers; see run.sh)

#include <SDL.h>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#define GL_GLEXT_PROTOTYPES
#include <GL/gl.h>
#include <GL/glext.h>

// fake clock and finger count, so the test controls time and SDL's own finger list
static Uint32 fakeTicks = 1000;
static int fakeFingers = 0;
#define SDL_GetTicks() (fakeTicks)
#define SDL_GetNumTouchFingers(id) (fakeFingers)

#include "pugl-upstream/src/common.c"
#include "pugl-upstream/src/internal.c"
#include "pugl-extra/mpc_sdl2.c"

static std::vector<std::string> events;

static PuglStatus onEvent(PuglView*, const PuglEvent* const e)
{
    char buf[128];
    switch (e->type)
    {
    case PUGL_BUTTON_PRESS:
    case PUGL_BUTTON_RELEASE:
        std::snprintf(buf, sizeof(buf), "%s%u@%.0f,%.0f", e->type == PUGL_BUTTON_PRESS ? "press" : "release",
                      e->button.button, e->button.x, e->button.y);
        events.push_back(buf);
        break;
    case PUGL_MOTION:
        std::snprintf(buf, sizeof(buf), "move@%.0f,%.0f", e->motion.x, e->motion.y);
        events.push_back(buf);
        break;
    case PUGL_SCROLL:
        std::snprintf(buf, sizeof(buf), "scroll%s %.3f,%.3f", (e->scroll.state & PUGL_MOD_CTRL) ? "+ctrl" : "",
                      e->scroll.dx, e->scroll.dy);
        events.push_back(buf);
        break;
    default:
        break;
    }
    return PUGL_SUCCESS;
}

// a finger at landscape view position (vx, vy); the panel is portrait, rotated 270
static void finger(PuglView* const view, const Uint32 type, const SDL_FingerID id, const double vx, const double vy)
{
    // inverse of mpcPanelToView for 270: x = H - py, y = px  ->  px = y, py = H - x
    SDL_TouchFingerEvent e;
    std::memset(&e, 0, sizeof(e));
    e.type = type;
    e.touchId = 1;
    e.fingerId = id;
    e.x = (float)(vy / M.panelW);
    e.y = (float)((M.panelH - vx) / M.panelH);
    if (type == SDL_FINGERDOWN) ++fakeFingers;
    if (type == SDL_FINGERUP) --fakeFingers;
    mpcHandleFinger(view, &e);
}

static void batch(PuglView* const view)
{
    mpcProcessGesture(view);
    mpcCheckTouchTimeouts(view);
}

static int failures = 0;

static bool has(const char* const prefix)
{
    for (const std::string& s : events)
        if (s.compare(0, std::strlen(prefix), prefix) == 0)
            return true;
    return false;
}

static void check(const char* const name, const bool ok)
{
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", name);
    if (!ok)
    {
        ++failures;
        for (const std::string& s : events)
            std::printf("      %s\n", s.c_str());
    }
}

static void reset()
{
    events.clear();
    fakeFingers = 0;
    std::memset(&T, 0, sizeof(T));
}

int main()
{
    PuglWorld* const world = puglNewWorld(PUGL_PROGRAM, 0);
    PuglView* const view = puglNewView(world);
    puglSetEventFunc(view, onEvent);

    M.panelW = 800;
    M.panelH = 1280;
    M.rotation = M.touchRotation = 270;
    M.w = 1280;
    M.h = 800;
    M.longPressMs = 600;
    M.tapMs = 70;
    world->impl->scaleFactor = 1.0;

    // tap: press and release together, at the tap position
    reset();
    finger(view, SDL_FINGERDOWN, 1, 100, 200);
    fakeTicks += 50; batch(view);
    finger(view, SDL_FINGERUP, 1, 100, 200);
    check("tap is a left click at the finger", has("press0@100,200") && has("release0@100,200") && !has("press1"));

    // drag: press at the start position once the finger moves, then motion
    reset();
    finger(view, SDL_FINGERDOWN, 1, 300, 300);
    finger(view, SDL_FINGERMOTION, 1, 320, 300);
    finger(view, SDL_FINGERMOTION, 1, 400, 350);
    finger(view, SDL_FINGERUP, 1, 400, 350);
    check("drag presses at the start, moves, releases at the end",
          events.size() >= 4 && has("press0@300,300") && has("move@400,350") && has("release0@400,350"));

    // small jitter is still a tap
    reset();
    finger(view, SDL_FINGERDOWN, 1, 500, 500);
    finger(view, SDL_FINGERMOTION, 1, 503, 502);
    finger(view, SDL_FINGERUP, 1, 503, 502);
    check("jitter under 8 px is a tap", has("press0@500,500") && has("release0"));

    // long press: right click, nothing else when lifted
    reset();
    finger(view, SDL_FINGERDOWN, 1, 640, 400);
    fakeTicks += 700; batch(view);
    finger(view, SDL_FINGERUP, 1, 640, 400);
    check("long press is a right click only", has("press1@640,400") && has("release1@640,400") && !has("press0"));

    // two-finger pan: scroll, no clicks
    reset();
    finger(view, SDL_FINGERDOWN, 1, 400, 400);
    finger(view, SDL_FINGERDOWN, 2, 600, 400);
    finger(view, SDL_FINGERMOTION, 1, 450, 400);
    finger(view, SDL_FINGERMOTION, 2, 650, 400);
    batch(view);
    finger(view, SDL_FINGERUP, 1, 450, 400);
    finger(view, SDL_FINGERUP, 2, 650, 400);
    // centroid moved +50 x: pugl dx = -50/50 = -1
    check("two-finger pan scrolls, no click", has("scroll -1.000,0.000") && !has("press"));

    // pinch: zoom as ctrl+scroll
    reset();
    finger(view, SDL_FINGERDOWN, 1, 500, 400);
    finger(view, SDL_FINGERDOWN, 2, 700, 400);
    finger(view, SDL_FINGERMOTION, 1, 400, 400);
    finger(view, SDL_FINGERMOTION, 2, 800, 400);
    batch(view);
    finger(view, SDL_FINGERUP, 1, 400, 400);
    finger(view, SDL_FINGERUP, 2, 800, 400);
    // spread 200 -> 400: zoom x2 = 4 * log2(2) = 4
    check("pinch out zooms in (ctrl+scroll 4)", has("scroll+ctrl 0.000,4.000") && !has("press"));

    // lost finger-up: next touch still works as a tap
    reset();
    finger(view, SDL_FINGERDOWN, 1, 100, 100);
    finger(view, SDL_FINGERDOWN, 2, 200, 100);
    fakeFingers = 0; // SDL lost both "up" events
    events.clear();
    finger(view, SDL_FINGERDOWN, 3, 300, 300);
    finger(view, SDL_FINGERUP, 3, 300, 300);
    check("resync after lost finger-ups", has("press0@300,300") && has("release0@300,300"));

    // long press off: a still finger becomes a held press after the tap time
    reset();
    M.longPressMs = 0;
    finger(view, SDL_FINGERDOWN, 1, 50, 60);
    fakeTicks += 100; batch(view);
    check("long press off: held press after tap time", has("press0@50,60") && !has("release0"));
    finger(view, SDL_FINGERUP, 1, 50, 60);
    check("long press off: release on lift", has("release0@50,60"));

    std::printf(failures ? "%d FAILED\n" : "all passed\n", failures);
    return failures ? 1 : 0;
}
