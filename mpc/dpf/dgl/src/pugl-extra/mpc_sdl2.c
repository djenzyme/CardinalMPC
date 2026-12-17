// Pugl backend for the Akai MPC (and similar boards without X11): SDL2 + OpenGL ES 2.
// Copyright 2026 CardinalMPC contributors
// SPDX-License-Identifier: ISC
//
// Included by dgl/src/pugl.cpp (compiled as C++, inside the DGL namespace) when DGL_MPC_SDL2 is
// defined. SDL.h and the GL headers are included by pugl.cpp before the namespace opens.
//
// One full-screen window, drawn with SDL2's KMSDRM video driver straight to the display; every pugl
// view uses it and its GL context, and the one shown last is the one on the display. On top of
// plain SDL it adds (same scheme as the miRack MPC port):
//  - Rotation. The app always sees a landscape view. With a rotation of 90, 180 or 270 it draws into
//    an offscreen framebuffer that is copied, turned, onto the panel when a frame is finished. Touch
//    and mouse positions are turned the opposite way.
//  - Touch gestures. One finger acts as the left mouse button (press is sent once the finger moves,
//    or as a click when it is lifted); holding a finger still is a right click; two fingers scroll
//    (pan) and pinch (zoom, sent as Ctrl + scroll, which is how Rack zooms).
//
// Environment variables:
//  CARDINAL_MPC_ROTATION        0, 90, 180 or 270 (default 0). 270 suits the MPC Live III.
//  CARDINAL_MPC_TOUCH_ROTATION  rotation applied to touch input (default: same as above)
//  CARDINAL_MPC_LONG_PRESS_MS   finger held still this long = right click (default 600; 0 = off,
//                               then a still finger becomes a left press after CARDINAL_MPC_TAP_MS)
//  CARDINAL_MPC_TAP_MS          only with long press off (default 70)
//  CARDINAL_MPC_TOUCH_LOG       1 = log every finger down/up to stderr

#include "mpc_sdl2.h"

#include "../pugl-upstream/src/internal.h"
#include "../pugl-upstream/src/platform.h"
#include "../pugl-upstream/src/stub.h"

#include "pugl/gl.h"
#include "pugl/stub.h"

// --------------------------------------------------------------------------------------------------------------------
// global state (there is one display, so there is one window)

#define MPC_MAX_FINGERS 10

// Event flag on a left-button press made by a finger that started moving (a drag), as opposed to a
// tap. Apps may use it (Cardinal scrolls lists with it); value outside pugl's own flags.
#define PUGL_MPC_TOUCH_DRAG 0x10000U

static struct {
  // settings
  int    rotation;
  int    touchRotation;
  Uint32 longPressMs;
  Uint32 tapMs;
  bool   touchLog;

  // window and GL: one SDL window and one GL context, shared by every view (Cardinal also keeps a
  // hidden window for loading graphics); the view that was shown last owns the display and input
  bool          configured;
  SDL_Window*   window;
  SDL_GLContext context;
  int           users;  // realized views using the window
  PuglView*     view;   // the view on the display, or NULL
  int           panelW, panelH; // display, as scanned out
  int           w, h;           // what the app sees
  GLuint        fbo, fboTex, fboStencil;
  GLuint        blitProg, blitVbo;
  GLint         blitPosLoc, blitUvLoc, blitTexLoc;

  // pointer
  double   cursorX, cursorY;
  uint32_t buttonsDown; // bit per pugl button
} M;

static struct {
  SDL_FingerID id[MPC_MAX_FINGERS];
  double       x[MPC_MAX_FINGERS], y[MPC_MAX_FINGERS]; // view coordinates
  int          count;
  // primary finger, before it turns into a press, a click or a right click
  bool   pending;
  Uint32 downTime;
  double downX, downY;
  bool   pressed; // left button held because of a finger
  bool   consumed; // finger already used (right click); ignore until lifted
  // two or more fingers: no clicks until all are lifted
  bool   gesture;
  double lastCx, lastCy, lastDist, startDist;
  bool   zooming, moved;
} T;

static double
mpcNow(void)
{
  static Uint64 start = 0;
  const Uint64  now   = SDL_GetPerformanceCounter();
  if (start == 0) {
    start = now;
  }
  return (double)(now - start) / (double)SDL_GetPerformanceFrequency();
}

static int
mpcEnvInt(const char* const name, const int fallback)
{
  const char* const s = getenv(name);
  return (s != NULL && *s != '\0') ? atoi(s) : fallback;
}

// Map a point on the panel to view coordinates (continuous, top-left origin)
static void
mpcPanelToView(const int rotation, const double px, const double py, double* const x, double* const y)
{
  const double W = M.panelW;
  const double H = M.panelH;
  switch (rotation) {
  case 90:
    *x = py;
    *y = W - px;
    break;
  case 180:
    *x = W - px;
    *y = H - py;
    break;
  case 270:
    *x = H - py;
    *y = px;
    break;
  default:
    *x = px;
    *y = py;
    break;
  }
}

static PuglMods
mpcMods(void)
{
  const SDL_Keymod m     = SDL_GetModState();
  uint32_t         state = 0;
  if (m & KMOD_SHIFT) state |= PUGL_MOD_SHIFT;
  if (m & KMOD_CTRL) state |= PUGL_MOD_CTRL;
  if (m & KMOD_ALT) state |= PUGL_MOD_ALT;
  if (m & KMOD_GUI) state |= PUGL_MOD_SUPER;
  if (m & KMOD_NUM) state |= PUGL_MOD_NUM_LOCK;
  if (m & KMOD_CAPS) state |= PUGL_MOD_CAPS_LOCK;
  return (PuglMods)state;
}

// --------------------------------------------------------------------------------------------------------------------
// world and view internals

PuglWorldInternals*
puglInitWorldInternals(const PuglWorldType type, const PuglWorldFlags flags)
{
  PuglWorldInternals* const impl =
    (PuglWorldInternals*)calloc(1, sizeof(PuglWorldInternals));
  impl->scaleFactor = 1.0;
  return impl;

  // unused
  (void)type;
  (void)flags;
}

void*
puglGetNativeWorld(PuglWorld* const world)
{
  return NULL;

  // unused
  (void)world;
}

PuglInternals*
puglInitViewInternals(PuglWorld* const world)
{
  return (PuglInternals*)calloc(1, sizeof(PuglInternals));

  // unused
  (void)world;
}

PuglStatus
puglApplySizeHint(PuglView* const view, const PuglSizeHint hint)
{
  return PUGL_SUCCESS;

  // unused
  (void)view;
  (void)hint;
}

PuglPoint
puglGetAncestorCenter(const PuglView* const view)
{
  const PuglPoint center = {(PuglCoord)(M.w / 2), (PuglCoord)(M.h / 2)};
  return center;

  // unused
  (void)view;
}

static void
mpcDispatchConfigure(PuglView* const view)
{
  view->impl->needsConfigure = false;

  PuglEvent event        = {{PUGL_CONFIGURE, 0}};
  event.configure.x      = 0;
  event.configure.y      = 0;
  event.configure.width  = (PuglSpan)M.w;
  event.configure.height = (PuglSpan)M.h;
  event.configure.style  = (PuglViewStyleFlags)(PUGL_VIEW_STYLE_MAPPED | PUGL_VIEW_STYLE_FULLSCREEN);
  puglDispatchEvent(view, &event);

  view->impl->needsRepaint = true;
}

PuglStatus
puglRealize(PuglView* const view)
{
  PuglStatus st = PUGL_SUCCESS;

  if ((st = puglPreRealize(view))) {
    return st;
  }

  if (view->parent) {
    fprintf(stderr, "pugl-mpc: embedded views are not supported\n");
    return PUGL_FAILURE;
  }

  if (!M.configured) {
    M.configured    = true;
    M.rotation      = mpcEnvInt("CARDINAL_MPC_ROTATION", 0);
    M.touchRotation = mpcEnvInt("CARDINAL_MPC_TOUCH_ROTATION", M.rotation);
    M.longPressMs   = (Uint32)mpcEnvInt("CARDINAL_MPC_LONG_PRESS_MS", 600);
    M.tapMs         = (Uint32)mpcEnvInt("CARDINAL_MPC_TAP_MS", 70);
    M.touchLog      = mpcEnvInt("CARDINAL_MPC_TOUCH_LOG", 0) != 0;

    // DPF handles SIGINT/SIGTERM itself; touch is turned into mouse events here, not by SDL
    SDL_SetHint(SDL_HINT_NO_SIGNAL_HANDLERS, "1");
    SDL_SetHint(SDL_HINT_TOUCH_MOUSE_EVENTS, "0");
    SDL_SetHint(SDL_HINT_MOUSE_TOUCH_EVENTS, "0");
    SDL_SetHint(SDL_HINT_VIDEO_DOUBLE_BUFFER, "1");
  }

  // SDL counts these, so every world can init and quit them
  PuglWorldInternals* const wimpl = view->world->impl;
  if (!wimpl->sdlInitialized) {
    if (SDL_InitSubSystem(SDL_INIT_VIDEO | SDL_INIT_EVENTS | SDL_INIT_TIMER) != 0) {
      fprintf(stderr, "pugl-mpc: SDL_Init failed: %s\n", SDL_GetError());
      return PUGL_CREATE_CONTEXT_FAILED;
    }
    wimpl->sdlInitialized = true;
    mpcNow();
  }

  // the first view creates the window and the context; the others share them
  if ((st = view->backend->configure(view))) {
    return st;
  }
  if (M.window == NULL) {
    if ((st = view->backend->create(view))) {
      view->backend->destroy(view);
      return st;
    }
    SDL_StartTextInput();
  }

  ++M.users;
  view->impl->realized = true;

  view->sizeHints[PUGL_CURRENT_SIZE].width  = (PuglSpan)M.w;
  view->sizeHints[PUGL_CURRENT_SIZE].height = (PuglSpan)M.h;

  puglDispatchSimpleEvent(view, PUGL_REALIZE);
  mpcDispatchConfigure(view);

  return PUGL_SUCCESS;
}

PuglStatus
puglUnrealize(PuglView* const view)
{
  PuglInternals* const impl = view->impl;
  if (!impl || !impl->realized) {
    return PUGL_FAILURE;
  }

  puglDispatchSimpleEvent(view, PUGL_UNREALIZE);

  if (M.view == view) {
    M.view = NULL;
  }

  // the window and context go with the last view that uses them
  --M.users;
  if (view->backend) {
    view->backend->destroy(view);
  }

  impl->realized = false;
  impl->visible  = false;
  memset(&view->lastConfigure, 0, sizeof(PuglConfigureEvent));

  return PUGL_SUCCESS;
}

PuglStatus
puglShow(PuglView* const view, const PuglShowCommand command)
{
  PuglStatus st = view->impl->realized ? PUGL_SUCCESS : puglRealize(view);

  if (!st) {
    view->impl->visible      = true;
    view->impl->needsRepaint = true;

    // the view shown last is the one on the display and gets the input
    if (M.view != view) {
      M.view = view;
      fprintf(stderr, "pugl-mpc: view %p on the display\n", (void*)view);

      PuglEvent focus  = {{PUGL_FOCUS_IN, 0}};
      focus.focus.mode = PUGL_CROSSING_NORMAL;
      puglDispatchEvent(view, &focus);
    }
  }

  return st;

  // unused
  (void)command;
}

PuglStatus
puglHide(PuglView* const view)
{
  view->impl->visible = false;
  if (M.view == view) {
    M.view = NULL;
  }
  return PUGL_SUCCESS;
}

void
puglFreeViewInternals(PuglView* const view)
{
  if (view && view->impl) {
    puglUnrealize(view);
    free(view->impl->clipboard);
    free(view->impl->timers);
    free(view->impl);
    view->impl = NULL;
  }
}

void
puglFreeWorldInternals(PuglWorld* const world)
{
  if (world->impl->sdlInitialized) {
    SDL_QuitSubSystem(SDL_INIT_VIDEO | SDL_INIT_EVENTS | SDL_INIT_TIMER);
  }
  free(world->impl);
}

PuglStatus
puglGrabFocus(PuglView* const view)
{
  return PUGL_SUCCESS;

  // unused
  (void)view;
}

bool
puglHasFocus(const PuglView* const view)
{
  return view->impl->realized;
}

double
puglGetScaleFactor(const PuglView* const view)
{
  return view->world->impl->scaleFactor;
}

double
puglGetTime(const PuglWorld* const world)
{
  return mpcNow();

  // unused
  (void)world;
}

PuglStatus
puglSetViewStyle(PuglView* const view, const PuglViewStyleFlags flags)
{
  return PUGL_SUCCESS;

  // unused
  (void)view;
  (void)flags;
}

PuglStatus
puglObscureView(PuglView* const view)
{
  view->impl->needsRepaint = true;
  return PUGL_SUCCESS;
}

PuglStatus
puglObscureRegion(PuglView* const view,
                  const int       x,
                  const int       y,
                  const unsigned  width,
                  const unsigned  height)
{
  if (!puglIsValidPosition(x, y) || !puglIsValidSize(width, height)) {
    return PUGL_BAD_PARAMETER;
  }

  view->impl->needsRepaint = true;
  return PUGL_SUCCESS;
}

PuglNativeView
puglGetNativeView(const PuglView* const view)
{
  return 0;

  // unused
  (void)view;
}

PuglStatus
puglApplyViewString(PuglView* const view, const PuglStringHint key, const char* const value)
{
  return PUGL_SUCCESS;

  // unused
  (void)view;
  (void)key;
  (void)value;
}

PuglStatus
puglSetWindowPosition(PuglView* const view, const int x, const int y)
{
  return PUGL_SUCCESS;

  // unused
  (void)view;
  (void)x;
  (void)y;
}

PuglStatus
puglSetWindowSize(PuglView* const view, const unsigned width, const unsigned height)
{
  // The window is always the whole display. Tell the app again (on the next update) so that it
  // keeps drawing at the real size.
  if (view->impl->realized) {
    view->impl->needsConfigure = true;
  }

  return PUGL_SUCCESS;

  // unused
  (void)width;
  (void)height;
}

PuglStatus
puglSetCursor(PuglView* const view, const PuglCursor cursor)
{
  return PUGL_SUCCESS;

  // unused
  (void)view;
  (void)cursor;
}

PuglStatus
puglSetTransientParent(PuglView* const view, const PuglNativeView parent)
{
  view->transientParent = parent;
  return PUGL_SUCCESS;
}

PuglStatus
puglSendEvent(PuglView* const view, const PuglEvent* const event)
{
  if (event->type == PUGL_CLIENT) {
    return puglDispatchEvent(view, event);
  }

  return PUGL_UNSUPPORTED;
}

// --------------------------------------------------------------------------------------------------------------------
// timers

PuglStatus
puglStartTimer(PuglView* const view, const uintptr_t id, const double timeout)
{
  PuglInternals* const impl = view->impl;

  for (uint32_t i = 0; i < impl->numTimers; ++i) {
    if (impl->timers[i].id == id) {
      impl->timers[i].interval = timeout;
      impl->timers[i].next     = mpcNow() + timeout;
      return PUGL_SUCCESS;
    }
  }

  PuglTimer* const timers =
    (PuglTimer*)realloc(impl->timers, sizeof(PuglTimer) * (impl->numTimers + 1));
  if (timers == NULL) {
    return PUGL_FAILURE;
  }

  impl->timers                   = timers;
  PuglTimer* const timer         = &impl->timers[impl->numTimers++];
  timer->view                    = view;
  timer->id                      = id;
  timer->interval                = timeout;
  timer->next                    = mpcNow() + timeout;
  return PUGL_SUCCESS;
}

PuglStatus
puglStopTimer(PuglView* const view, const uintptr_t id)
{
  PuglInternals* const impl = view->impl;

  for (uint32_t i = 0; i < impl->numTimers; ++i) {
    if (impl->timers[i].id == id) {
      memmove(impl->timers + i, impl->timers + i + 1, sizeof(PuglTimer) * (impl->numTimers - i - 1));
      --impl->numTimers;
      return PUGL_SUCCESS;
    }
  }

  return PUGL_FAILURE;
}

static void
mpcFireTimers(PuglView* const view)
{
  PuglInternals* const impl = view->impl;
  const double         now  = mpcNow();

  for (uint32_t i = 0; i < impl->numTimers; ++i) {
    if (impl->timers[i].next > now) {
      continue;
    }

    const uintptr_t id = impl->timers[i].id;
    impl->timers[i].next += impl->timers[i].interval;
    if (impl->timers[i].next < now) {
      impl->timers[i].next = now + impl->timers[i].interval;
    }

    PuglEvent event = {{PUGL_TIMER, 0}};
    event.timer.id  = id;
    puglDispatchEvent(view, &event);

    // the handler may have stopped timers
    if (i >= impl->numTimers || impl->timers[i].id != id) {
      i = (uint32_t)-1; // start over; handled timers are no longer due
    }
  }
}

static double
mpcNextTimerDue(PuglView* const view)
{
  PuglInternals* const impl = view->impl;
  double               next = -1.0;

  for (uint32_t i = 0; i < impl->numTimers; ++i) {
    if (next < 0.0 || impl->timers[i].next < next) {
      next = impl->timers[i].next;
    }
  }

  return next;
}

// --------------------------------------------------------------------------------------------------------------------
// clipboard (inside the app only)

PuglStatus
puglPaste(PuglView* const view)
{
  if (view->impl->clipboard == NULL) {
    return PUGL_FAILURE;
  }

  PuglEvent event   = {{PUGL_DATA_OFFER, 0}};
  event.offer.time  = mpcNow();
  puglDispatchEvent(view, &event);
  return PUGL_SUCCESS;
}

PuglStatus
puglAcceptOffer(PuglView* const view, const PuglDataOfferEvent* const offer, const uint32_t typeIndex)
{
  if (typeIndex != 0) {
    return PUGL_UNSUPPORTED;
  }

  PuglEvent event      = {{PUGL_DATA, 0}};
  event.data.time      = mpcNow();
  event.data.typeIndex = 0;
  puglDispatchEvent(view, &event);
  return PUGL_SUCCESS;

  // unused
  (void)offer;
}

uint32_t
puglGetNumClipboardTypes(const PuglView* const view)
{
  return view->impl->clipboard != NULL ? 1U : 0U;
}

const char*
puglGetClipboardType(const PuglView* const view, const uint32_t typeIndex)
{
  return (typeIndex == 0 && view->impl->clipboard != NULL) ? "text/plain" : NULL;
}

const void*
puglGetClipboard(PuglView* const view, const uint32_t typeIndex, size_t* const len)
{
  if (typeIndex != 0 || view->impl->clipboard == NULL) {
    *len = 0;
    return NULL;
  }

  *len = view->impl->clipboardLen;
  return view->impl->clipboard;
}

PuglStatus
puglSetClipboard(PuglView* const   view,
                 const char* const type,
                 const void* const data,
                 const size_t      len)
{
  if (type != NULL && strcmp(type, "text/plain") != 0) {
    return PUGL_UNSUPPORTED;
  }

  free(view->impl->clipboard);
  view->impl->clipboard    = NULL;
  view->impl->clipboardLen = 0;

  if (data != NULL) {
    view->impl->clipboard = (char*)malloc(len + 1);
    if (view->impl->clipboard == NULL) {
      return PUGL_FAILURE;
    }
    memcpy(view->impl->clipboard, data, len);
    view->impl->clipboard[len] = '\0';
    view->impl->clipboardLen   = len;
  }

  return PUGL_SUCCESS;
}

// --------------------------------------------------------------------------------------------------------------------
// pointer events

static void
mpcSendMotion(PuglView* const view, const double x, const double y)
{
  M.cursorX = x;
  M.cursorY = y;

  PuglEvent event    = {{PUGL_MOTION, 0}};
  event.motion.time  = mpcNow();
  event.motion.x     = x;
  event.motion.y     = y;
  event.motion.xRoot = x;
  event.motion.yRoot = y;
  event.motion.state = mpcMods();
  puglDispatchEvent(view, &event);
}

static void
mpcSendButtonFlags(PuglView* const view, const uint32_t button, const bool press, const uint32_t flags)
{
  if (button < 32) {
    if (press) {
      M.buttonsDown |= 1U << button;
    } else {
      M.buttonsDown &= ~(1U << button);
    }
  }

  PuglEvent event     = {{press ? PUGL_BUTTON_PRESS : PUGL_BUTTON_RELEASE, (PuglEventFlags)flags}};
  event.button.time   = mpcNow();
  event.button.x      = M.cursorX;
  event.button.y      = M.cursorY;
  event.button.xRoot  = M.cursorX;
  event.button.yRoot  = M.cursorY;
  event.button.state  = mpcMods();
  event.button.button = button;
  puglDispatchEvent(view, &event);
}

static void
mpcSendButton(PuglView* const view, const uint32_t button, const bool press)
{
  mpcSendButtonFlags(view, button, press, 0);
}

static void
mpcSendScroll(PuglView* const view, const double dx, const double dy, const uint32_t extraMods)
{
  PuglEvent event        = {{PUGL_SCROLL, 0}};
  event.scroll.time      = mpcNow();
  event.scroll.x         = M.cursorX;
  event.scroll.y         = M.cursorY;
  event.scroll.xRoot     = M.cursorX;
  event.scroll.yRoot     = M.cursorY;
  event.scroll.state     = (PuglMods)(mpcMods() | extraMods);
  event.scroll.direction = PUGL_SCROLL_SMOOTH;
  event.scroll.dx        = dx;
  event.scroll.dy        = dy;
  puglDispatchEvent(view, &event);
}

// --------------------------------------------------------------------------------------------------------------------
// touch

static int
mpcFindFinger(const SDL_FingerID id)
{
  for (int i = 0; i < T.count; ++i) {
    if (T.id[i] == id) {
      return i;
    }
  }
  return -1;
}

static void
mpcCentroid(double* const cx, double* const cy, double* const dist)
{
  double x = 0.0, y = 0.0;
  for (int i = 0; i < T.count; ++i) {
    x += T.x[i];
    y += T.y[i];
  }
  x /= T.count;
  y /= T.count;
  *cx   = x;
  *cy   = y;
  *dist = T.count >= 2 ? hypot(T.x[0] - T.x[1], T.y[0] - T.y[1]) : 0.0;
}

static void
mpcReleaseTouchPress(PuglView* const view)
{
  if (T.pressed) {
    mpcSendButton(view, 0, false);
    T.pressed = false;
  }
}

static void
mpcFlushPendingPress(PuglView* const view, const bool drag = false)
{
  if (T.pending) {
    T.pending = false;
    mpcSendMotion(view, T.downX, T.downY);
    mpcSendButtonFlags(view, 0, true, drag ? PUGL_MPC_TOUCH_DRAG : 0);
    T.pressed = true;
  }
}

static void
mpcBeginGesture(PuglView* const view)
{
  mpcReleaseTouchPress(view);
  T.pending  = false;
  T.consumed = false;
  T.gesture  = true;
  T.zooming  = false;
  T.moved    = false;
  mpcCentroid(&T.lastCx, &T.lastCy, &T.lastDist);
  T.startDist = T.lastDist;
  mpcSendMotion(view, T.lastCx, T.lastCy);
}

// Forget all fingers. Used when our count disagrees with SDL's: a lost "finger up" would otherwise
// make every later touch look like a two-finger gesture.
static void
mpcResetTouch(PuglView* const view)
{
  fprintf(stderr, "pugl-mpc: touch resync (tracked %d finger(s))\n", T.count);
  mpcReleaseTouchPress(view);
  T.count    = 0;
  T.pending  = false;
  T.consumed = false;
  T.gesture  = false;
  T.zooming  = false;
  T.moved    = false;
}

static void
mpcHandleFinger(PuglView* const view, const SDL_TouchFingerEvent* const e)
{
  double x, y;
  mpcPanelToView(M.touchRotation, e->x * M.panelW, e->y * M.panelH, &x, &y);

  if (M.touchLog && e->type != SDL_FINGERMOTION) {
    fprintf(stderr, "pugl-mpc: finger %lld %s at %.0f,%.0f (tracked %d, SDL %d)\n",
            (long long)e->fingerId, e->type == SDL_FINGERDOWN ? "down" : "up", x, y,
            T.count, SDL_GetNumTouchFingers(e->touchId));
  }

  if (e->type == SDL_FINGERDOWN) {
    // SDL's own finger list is the truth: if it holds only this finger, nothing else is down
    if (T.count > 0 && SDL_GetNumTouchFingers(e->touchId) <= 1) {
      mpcResetTouch(view);
    }

    const int existing = mpcFindFinger(e->fingerId);
    if (existing >= 0) {
      T.x[existing] = x;
      T.y[existing] = y;
      return;
    }

    if (T.count < MPC_MAX_FINGERS) {
      T.id[T.count] = e->fingerId;
      T.x[T.count]  = x;
      T.y[T.count]  = y;
      ++T.count;
    }

    if (T.count == 1) {
      T.gesture  = false;
      T.consumed = false;
      T.pending  = true;
      T.downTime = SDL_GetTicks();
      T.downX    = x;
      T.downY    = y;
      mpcSendMotion(view, x, y);
    } else if (!T.gesture) {
      mpcBeginGesture(view);
    }
    return;
  }

  const int i = mpcFindFinger(e->fingerId);
  if (i < 0) {
    return;
  }

  if (e->type == SDL_FINGERMOTION) {
    T.x[i] = x;
    T.y[i] = y;
    if (T.gesture) {
      T.moved = true; // handled once per batch of events, in mpcProcessGesture()
    } else if (i == 0 && !T.consumed) {
      if (T.pending && hypot(x - T.downX, y - T.downY) > 8.0) {
        mpcFlushPendingPress(view, true);
      }
      if (!T.pending) {
        mpcSendMotion(view, x, y);
      }
    }
    return;
  }

  // SDL_FINGERUP
  if (SDL_GetNumTouchFingers(e->touchId) == 0 && T.count > 1) {
    // SDL says the screen is clear but we still track others: we missed their "up"
    mpcResetTouch(view);
    return;
  }

  for (int j = i; j < T.count - 1; ++j) {
    T.id[j] = T.id[j + 1];
    T.x[j]  = T.x[j + 1];
    T.y[j]  = T.y[j + 1];
  }
  --T.count;

  if (T.gesture) {
    if (T.count == 0) {
      T.gesture = false;
    } else {
      mpcCentroid(&T.lastCx, &T.lastCy, &T.lastDist);
      T.startDist = T.lastDist;
      T.zooming   = false;
    }
    return;
  }

  if (T.consumed) {
    T.consumed = false;
    return;
  }

  // single finger lifted: a quick tap sends press and release together
  mpcFlushPendingPress(view);
  if (T.pressed) {
    mpcSendMotion(view, x, y);
    mpcReleaseTouchPress(view);
  }
}

// Two-finger gesture, once per batch of touch events (fingers report one at a time, so handling
// each event on its own would see the spread wobble during a plain pan)
static void
mpcProcessGesture(PuglView* const view)
{
  if (!T.gesture || !T.moved) {
    return;
  }
  T.moved = false;

  double cx, cy, dist;
  mpcCentroid(&cx, &cy, &dist);

  const double scale = view->world->impl->scaleFactor > 0.0 ? view->world->impl->scaleFactor : 1.0;
  const double dx    = cx - T.lastCx;
  const double dy    = cy - T.lastCy;

  mpcSendMotion(view, cx, cy);

  // Cardinal turns a scroll of 1 into 50 UI units; pugl's x axis is the opposite of GLFW's
  if (dx != 0.0 || dy != 0.0) {
    mpcSendScroll(view, -dx / (50.0 * scale), dy / (50.0 * scale), 0);
  }

  if (T.count >= 2 && !T.zooming && T.startDist > 20.0 && fabs(dist / T.startDist - 1.0) > 0.08) {
    T.zooming = true;
  }

  // Rack zooms by 2^(dy / 4) for Ctrl + scroll
  if (T.zooming && T.lastDist > 20.0 && dist > 20.0 && dist != T.lastDist) {
    mpcSendScroll(view, 0.0, 4.0 * log2(dist / T.lastDist), PUGL_MOD_CTRL);
  }

  T.lastCx   = cx;
  T.lastCy   = cy;
  T.lastDist = dist;
}

// A finger held still turns into a right click (or, with long press off, into a held left press)
static void
mpcCheckTouchTimeouts(PuglView* const view)
{
  if (!T.pending || T.gesture) {
    return;
  }

  const Uint32 held = SDL_GetTicks() - T.downTime;

  if (M.longPressMs == 0) {
    if (held >= M.tapMs) {
      mpcFlushPendingPress(view);
    }
    return;
  }

  if (held >= M.longPressMs) {
    T.pending  = false;
    T.consumed = true;
    mpcSendMotion(view, T.downX, T.downY);
    mpcSendButton(view, 1, true);
    mpcSendButton(view, 1, false);
  }
}

static double
mpcTouchDeadline(void)
{
  if (!T.pending || T.gesture) {
    return -1.0;
  }

  const Uint32 limit = M.longPressMs != 0 ? M.longPressMs : M.tapMs;
  const Uint32 held  = SDL_GetTicks() - T.downTime;
  return held >= limit ? 0.0 : (double)(limit - held) / 1000.0;
}

// --------------------------------------------------------------------------------------------------------------------
// keyboard

static uint32_t
mpcTranslateKey(const SDL_Keycode sym)
{
  if (sym >= 0x20 && sym < 0x7f) {
    return (uint32_t)sym;
  }

  switch (sym) {
  case SDLK_BACKSPACE: return PUGL_KEY_BACKSPACE;
  case SDLK_TAB: return PUGL_KEY_TAB;
  case SDLK_RETURN: return PUGL_KEY_ENTER;
  case SDLK_ESCAPE: return PUGL_KEY_ESCAPE;
  case SDLK_DELETE: return PUGL_KEY_DELETE;
  case SDLK_F1: return PUGL_KEY_F1;
  case SDLK_F2: return PUGL_KEY_F2;
  case SDLK_F3: return PUGL_KEY_F3;
  case SDLK_F4: return PUGL_KEY_F4;
  case SDLK_F5: return PUGL_KEY_F5;
  case SDLK_F6: return PUGL_KEY_F6;
  case SDLK_F7: return PUGL_KEY_F7;
  case SDLK_F8: return PUGL_KEY_F8;
  case SDLK_F9: return PUGL_KEY_F9;
  case SDLK_F10: return PUGL_KEY_F10;
  case SDLK_F11: return PUGL_KEY_F11;
  case SDLK_F12: return PUGL_KEY_F12;
  case SDLK_PAGEUP: return PUGL_KEY_PAGE_UP;
  case SDLK_PAGEDOWN: return PUGL_KEY_PAGE_DOWN;
  case SDLK_END: return PUGL_KEY_END;
  case SDLK_HOME: return PUGL_KEY_HOME;
  case SDLK_LEFT: return PUGL_KEY_LEFT;
  case SDLK_UP: return PUGL_KEY_UP;
  case SDLK_RIGHT: return PUGL_KEY_RIGHT;
  case SDLK_DOWN: return PUGL_KEY_DOWN;
  case SDLK_PRINTSCREEN: return PUGL_KEY_PRINT_SCREEN;
  case SDLK_INSERT: return PUGL_KEY_INSERT;
  case SDLK_PAUSE: return PUGL_KEY_PAUSE;
  case SDLK_MENU: return PUGL_KEY_MENU;
  case SDLK_NUMLOCKCLEAR: return PUGL_KEY_NUM_LOCK;
  case SDLK_SCROLLLOCK: return PUGL_KEY_SCROLL_LOCK;
  case SDLK_CAPSLOCK: return PUGL_KEY_CAPS_LOCK;
  case SDLK_LSHIFT: return PUGL_KEY_SHIFT_L;
  case SDLK_RSHIFT: return PUGL_KEY_SHIFT_R;
  case SDLK_LCTRL: return PUGL_KEY_CTRL_L;
  case SDLK_RCTRL: return PUGL_KEY_CTRL_R;
  case SDLK_LALT: return PUGL_KEY_ALT_L;
  case SDLK_RALT: return PUGL_KEY_ALT_R;
  case SDLK_LGUI: return PUGL_KEY_SUPER_L;
  case SDLK_RGUI: return PUGL_KEY_SUPER_R;
  case SDLK_KP_0: return PUGL_KEY_PAD_0;
  case SDLK_KP_1: return PUGL_KEY_PAD_1;
  case SDLK_KP_2: return PUGL_KEY_PAD_2;
  case SDLK_KP_3: return PUGL_KEY_PAD_3;
  case SDLK_KP_4: return PUGL_KEY_PAD_4;
  case SDLK_KP_5: return PUGL_KEY_PAD_5;
  case SDLK_KP_6: return PUGL_KEY_PAD_6;
  case SDLK_KP_7: return PUGL_KEY_PAD_7;
  case SDLK_KP_8: return PUGL_KEY_PAD_8;
  case SDLK_KP_9: return PUGL_KEY_PAD_9;
  case SDLK_KP_ENTER: return PUGL_KEY_PAD_ENTER;
  case SDLK_KP_EQUALS: return PUGL_KEY_PAD_EQUAL;
  case SDLK_KP_MULTIPLY: return PUGL_KEY_PAD_MULTIPLY;
  case SDLK_KP_PLUS: return PUGL_KEY_PAD_ADD;
  case SDLK_KP_MINUS: return PUGL_KEY_PAD_SUBTRACT;
  case SDLK_KP_PERIOD: return PUGL_KEY_PAD_DECIMAL;
  case SDLK_KP_DIVIDE: return PUGL_KEY_PAD_DIVIDE;
  default: return PUGL_KEY_NONE;
  }
}

static void
mpcSendKey(PuglView* const view, const SDL_KeyboardEvent* const e)
{
  const uint32_t key = mpcTranslateKey(e->keysym.sym);
  if (key == PUGL_KEY_NONE) {
    return;
  }

  PuglEvent event     = {{e->type == SDL_KEYDOWN ? PUGL_KEY_PRESS : PUGL_KEY_RELEASE, 0}};
  event.key.time      = mpcNow();
  event.key.x         = M.cursorX;
  event.key.y         = M.cursorY;
  event.key.xRoot     = M.cursorX;
  event.key.yRoot     = M.cursorY;
  event.key.state     = puglFilterMods(mpcMods(), (PuglKey)key);
  event.key.keycode   = (uint32_t)e->keysym.scancode;
  event.key.key       = key;
  puglDispatchEvent(view, &event);
}

static void
mpcSendText(PuglView* const view, const char* const text)
{
  const uint8_t* p = (const uint8_t*)text;

  while (*p != 0) {
    int n = 1;
    if ((*p & 0xe0) == 0xc0) n = 2;
    else if ((*p & 0xf0) == 0xe0) n = 3;
    else if ((*p & 0xf8) == 0xf0) n = 4;

    int valid = 1;
    while (valid < n && (p[valid] & 0xc0) == 0x80) {
      ++valid;
    }
    n = valid;

    PuglEvent event       = {{PUGL_TEXT, 0}};
    event.text.time       = mpcNow();
    event.text.x          = M.cursorX;
    event.text.y          = M.cursorY;
    event.text.xRoot      = M.cursorX;
    event.text.yRoot      = M.cursorY;
    event.text.state      = mpcMods();
    event.text.character  = puglDecodeUTF8(p);
    memcpy(event.text.string, p, (size_t)n);
    event.text.string[n]  = '\0';
    puglDispatchEvent(view, &event);

    p += n;
  }
}

// --------------------------------------------------------------------------------------------------------------------
// event loop

static uint32_t
mpcSdlButton(const Uint8 b)
{
  switch (b) {
  case SDL_BUTTON_LEFT: return 0;
  case SDL_BUTTON_RIGHT: return 1;
  case SDL_BUTTON_MIDDLE: return 2;
  case SDL_BUTTON_X1: return 3;
  case SDL_BUTTON_X2: return 4;
  default: return 32;
  }
}

static void
mpcHandleEvent(PuglView* const view, const SDL_Event* const e)
{
  switch (e->type) {
  case SDL_QUIT:
    puglDispatchSimpleEvent(view, PUGL_CLOSE);
    break;

  case SDL_WINDOWEVENT:
    switch (e->window.event) {
    case SDL_WINDOWEVENT_SHOWN:
    case SDL_WINDOWEVENT_EXPOSED:
    case SDL_WINDOWEVENT_RESTORED:
      view->impl->needsRepaint = true;
      break;
    default:
      break;
    }
    break;

  case SDL_KEYDOWN:
  case SDL_KEYUP:
    mpcSendKey(view, &e->key);
    break;

  case SDL_TEXTINPUT:
    mpcSendText(view, e->text.text);
    break;

  case SDL_MOUSEMOTION:
    if (e->motion.which != SDL_TOUCH_MOUSEID) {
      double x, y;
      mpcPanelToView(M.rotation, e->motion.x, e->motion.y, &x, &y);
      SDL_ShowCursor(SDL_ENABLE);
      mpcSendMotion(view, x, y);
    }
    break;

  case SDL_MOUSEBUTTONDOWN:
  case SDL_MOUSEBUTTONUP:
    if (e->button.which != SDL_TOUCH_MOUSEID) {
      const uint32_t b = mpcSdlButton(e->button.button);
      if (b < 32) {
        mpcSendButton(view, b, e->type == SDL_MOUSEBUTTONDOWN);
      }
    }
    break;

  case SDL_MOUSEWHEEL:
    if (e->wheel.which != SDL_TOUCH_MOUSEID) {
      double dx = e->wheel.preciseX, dy = e->wheel.preciseY;
      if (e->wheel.direction == SDL_MOUSEWHEEL_FLIPPED) {
        dx = -dx;
        dy = -dy;
      }
      mpcSendScroll(view, dx, dy, 0);
    }
    break;

  case SDL_FINGERDOWN:
  case SDL_FINGERMOTION:
  case SDL_FINGERUP:
    mpcHandleFinger(view, &e->tfinger);
    break;

  default:
    break;
  }
}

PuglStatus
puglUpdate(PuglWorld* const world, const double timeout)
{
  // Input and drawing belong to the view on the display. Another world (such as Cardinal's hidden
  // window) only gets its timers, and must not take events from SDL's queue.
  PuglView* const view = (M.view != NULL && M.view->world == world) ? M.view : NULL;

  const PuglWorldState startState = world->state;
  world->state                    = PUGL_WORLD_UPDATING;

  if (view != NULL && view->impl->needsConfigure) {
    mpcDispatchConfigure(view);
  }

  // How long to wait for input: not at all if a frame is due, and no longer than the next timer
  // or touch decision.
  double wait = timeout;
  if (view != NULL && view->impl->visible && view->impl->needsRepaint) {
    wait = 0.0;
  }

  for (size_t i = 0; i < world->numViews; ++i) {
    PuglView* const v = world->views[i];
    if (v->impl == NULL || !v->impl->realized) {
      continue;
    }
    const double timerDue = mpcNextTimerDue(v);
    if (timerDue >= 0.0) {
      const double left = timerDue - mpcNow();
      if (wait < 0.0 || left < wait) {
        wait = left > 0.0 ? left : 0.0;
      }
    }
  }

  if (view != NULL) {
    const double touchDue = mpcTouchDeadline();
    if (touchDue >= 0.0 && (wait < 0.0 || touchDue < wait)) {
      wait = touchDue;
    }

    SDL_Event e;
    int       got;
    if (wait < 0.0) {
      got = SDL_WaitEventTimeout(&e, 100);
    } else if (wait > 0.0) {
      const int ms = (int)(wait * 1000.0 + 0.5);
      got          = SDL_WaitEventTimeout(&e, ms > 0 ? ms : 1);
    } else {
      got = SDL_PollEvent(&e);
    }

    while (got) {
      mpcHandleEvent(view, &e);
      got = SDL_PollEvent(&e);
    }

    mpcProcessGesture(view);
    mpcCheckTouchTimeouts(view);
  } else if (wait > 0.0) {
    SDL_Delay((Uint32)(wait > 0.1 ? 100 : wait * 1000.0 + 0.5));
  } else if (wait < 0.0) {
    SDL_Delay(100);
  }

  for (size_t i = 0; i < world->numViews; ++i) {
    PuglView* const v = world->views[i];
    if (v->impl != NULL && v->impl->realized) {
      mpcFireTimers(v);
    }
  }

  if (view != NULL && M.view == view && view->impl->visible && view->stage == PUGL_VIEW_STAGE_CONFIGURED) {
    puglDispatchSimpleEvent(view, PUGL_UPDATE);

    if (view->impl->needsRepaint) {
      view->impl->needsRepaint = false;

      PuglEvent event     = {{PUGL_EXPOSE, 0}};
      event.expose.x      = 0;
      event.expose.y      = 0;
      event.expose.width  = (PuglSpan)M.w;
      event.expose.height = (PuglSpan)M.h;

      // diagnostics: very slow frames, and long gaps without any frame
      static double lastFrameEnd = 0.0;
      const double  frameStart   = mpcNow();
      if (lastFrameEnd > 0.0 && frameStart - lastFrameEnd > 2.0) {
        fprintf(stderr, "pugl-mpc: no frame drawn for %.1f s\n", frameStart - lastFrameEnd);
      }
      puglDispatchEvent(view, &event);
      lastFrameEnd = mpcNow();
      if (lastFrameEnd - frameStart > 1.0) {
        fprintf(stderr, "pugl-mpc: one frame took %.1f s to draw\n", lastFrameEnd - frameStart);
      }
    }
  }

  world->state = startState;
  return PUGL_SUCCESS;
}

// --------------------------------------------------------------------------------------------------------------------
// OpenGL ES 2 backend: offscreen framebuffer and rotated copy

static GLuint
mpcCompileShader(const GLenum type, const char* const src)
{
  const GLuint s = glCreateShader(type);
  glShaderSource(s, 1, &src, NULL);
  glCompileShader(s);

  GLint ok = 0;
  glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
  if (!ok) {
    char log[512];
    glGetShaderInfoLog(s, sizeof(log), NULL, log);
    fprintf(stderr, "pugl-mpc: shader error: %s\n", log);
  }

  return s;
}

static bool
mpcSetupRotation(void)
{
  glGenTextures(1, &M.fboTex);
  glBindTexture(GL_TEXTURE_2D, M.fboTex);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, M.w, M.h, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  glBindTexture(GL_TEXTURE_2D, 0);

  // NanoVG needs a stencil buffer for concave fills
  glGenRenderbuffers(1, &M.fboStencil);
  glBindRenderbuffer(GL_RENDERBUFFER, M.fboStencil);
  glRenderbufferStorage(GL_RENDERBUFFER, GL_STENCIL_INDEX8, M.w, M.h);
  glBindRenderbuffer(GL_RENDERBUFFER, 0);

  glGenFramebuffers(1, &M.fbo);
  glBindFramebuffer(GL_FRAMEBUFFER, M.fbo);
  glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, M.fboTex, 0);
  glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_STENCIL_ATTACHMENT, GL_RENDERBUFFER, M.fboStencil);

  const GLenum status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
  if (status != GL_FRAMEBUFFER_COMPLETE) {
    fprintf(stderr, "pugl-mpc: offscreen framebuffer incomplete (0x%x)\n", status);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glDeleteFramebuffers(1, &M.fbo);
    glDeleteRenderbuffers(1, &M.fboStencil);
    glDeleteTextures(1, &M.fboTex);
    M.fbo = M.fboStencil = M.fboTex = 0;
    return false;
  }

  const char* const vs = "attribute vec2 aPos;\n"
                         "attribute vec2 aUv;\n"
                         "varying vec2 vUv;\n"
                         "void main() { vUv = aUv; gl_Position = vec4(aPos, 0.0, 1.0); }\n";
  const char* const fs = "precision mediump float;\n"
                         "varying vec2 vUv;\n"
                         "uniform sampler2D uTex;\n"
                         "void main() { gl_FragColor = vec4(texture2D(uTex, vUv).rgb, 1.0); }\n";

  M.blitProg = glCreateProgram();
  glAttachShader(M.blitProg, mpcCompileShader(GL_VERTEX_SHADER, vs));
  glAttachShader(M.blitProg, mpcCompileShader(GL_FRAGMENT_SHADER, fs));
  glLinkProgram(M.blitProg);
  M.blitPosLoc = glGetAttribLocation(M.blitProg, "aPos");
  M.blitUvLoc  = glGetAttribLocation(M.blitProg, "aUv");
  M.blitTexLoc = glGetUniformLocation(M.blitProg, "uTex");

  // Quad over the whole panel. For each corner, find which point of the app's picture belongs
  // there and turn it into a texture coordinate (texture v = 1 is the top of the picture).
  const double cornerPx[4][2]  = {{0, 0}, {(double)M.panelW, 0}, {0, (double)M.panelH}, {(double)M.panelW, (double)M.panelH}};
  const float  cornerNdc[4][2] = {{-1, 1}, {1, 1}, {-1, -1}, {1, -1}};
  float        verts[16];

  for (int i = 0; i < 4; ++i) {
    double X, Y;
    mpcPanelToView(M.rotation, cornerPx[i][0], cornerPx[i][1], &X, &Y);
    verts[i * 4 + 0] = cornerNdc[i][0];
    verts[i * 4 + 1] = cornerNdc[i][1];
    verts[i * 4 + 2] = (float)(X / M.w);
    verts[i * 4 + 3] = (float)(1.0 - Y / M.h);
  }

  glGenBuffers(1, &M.blitVbo);
  glBindBuffer(GL_ARRAY_BUFFER, M.blitVbo);
  glBufferData(GL_ARRAY_BUFFER, sizeof(verts), verts, GL_STATIC_DRAW);
  glBindBuffer(GL_ARRAY_BUFFER, 0);

  glBindFramebuffer(GL_FRAMEBUFFER, M.fbo);
  return true;
}

static void
mpcPresent(void)
{
  if (M.fbo == 0) {
    SDL_GL_SwapWindow(M.window);
    return;
  }

  // Save the state the app may rely on, copy the picture turned onto the panel, restore.
  GLint     program = 0, arrayBuffer = 0, texture = 0, activeTexture = 0;
  GLboolean blend   = glIsEnabled(GL_BLEND);
  GLboolean scissor = glIsEnabled(GL_SCISSOR_TEST);
  GLboolean stencil = glIsEnabled(GL_STENCIL_TEST);
  GLboolean cull    = glIsEnabled(GL_CULL_FACE);
  GLboolean depth   = glIsEnabled(GL_DEPTH_TEST);
  GLint     viewport[4];
  glGetIntegerv(GL_CURRENT_PROGRAM, &program);
  glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &arrayBuffer);
  glGetIntegerv(GL_ACTIVE_TEXTURE, &activeTexture);
  glActiveTexture(GL_TEXTURE0);
  glGetIntegerv(GL_TEXTURE_BINDING_2D, &texture);
  glGetIntegerv(GL_VIEWPORT, viewport);

  glBindFramebuffer(GL_FRAMEBUFFER, 0);
  glViewport(0, 0, M.panelW, M.panelH);
  glDisable(GL_BLEND);
  glDisable(GL_SCISSOR_TEST);
  glDisable(GL_STENCIL_TEST);
  glDisable(GL_DEPTH_TEST);
  glDisable(GL_CULL_FACE);
  glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);

  glUseProgram(M.blitProg);
  glBindTexture(GL_TEXTURE_2D, M.fboTex);
  glUniform1i(M.blitTexLoc, 0);
  glBindBuffer(GL_ARRAY_BUFFER, M.blitVbo);
  glEnableVertexAttribArray((GLuint)M.blitPosLoc);
  glEnableVertexAttribArray((GLuint)M.blitUvLoc);
  glVertexAttribPointer((GLuint)M.blitPosLoc, 2, GL_FLOAT, GL_FALSE, 16, (void*)0);
  glVertexAttribPointer((GLuint)M.blitUvLoc, 2, GL_FLOAT, GL_FALSE, 16, (void*)8);
  glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
  glDisableVertexAttribArray((GLuint)M.blitPosLoc);
  glDisableVertexAttribArray((GLuint)M.blitUvLoc);

  SDL_GL_SwapWindow(M.window);

  // back to the offscreen target for the next frame
  glBindFramebuffer(GL_FRAMEBUFFER, M.fbo);
  glUseProgram((GLuint)program);
  glBindBuffer(GL_ARRAY_BUFFER, (GLuint)arrayBuffer);
  glBindTexture(GL_TEXTURE_2D, (GLuint)texture);
  glActiveTexture((GLenum)activeTexture);
  glViewport(viewport[0], viewport[1], viewport[2], viewport[3]);
  if (blend) glEnable(GL_BLEND);
  if (scissor) glEnable(GL_SCISSOR_TEST);
  if (stencil) glEnable(GL_STENCIL_TEST);
  if (cull) glEnable(GL_CULL_FACE);
  if (depth) glEnable(GL_DEPTH_TEST);
}

static PuglStatus
puglMpcGlConfigure(PuglView* const view)
{
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 2);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0);
  SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
  SDL_GL_SetAttribute(SDL_GL_RED_SIZE, 8);
  SDL_GL_SetAttribute(SDL_GL_GREEN_SIZE, 8);
  SDL_GL_SetAttribute(SDL_GL_BLUE_SIZE, 8);
  SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 0);
  SDL_GL_SetAttribute(SDL_GL_STENCIL_SIZE, 8);

  view->hints[PUGL_RED_BITS]      = 8;
  view->hints[PUGL_GREEN_BITS]    = 8;
  view->hints[PUGL_BLUE_BITS]     = 8;
  view->hints[PUGL_DEPTH_BITS]    = 0;
  view->hints[PUGL_STENCIL_BITS]  = 8;
  view->hints[PUGL_DOUBLE_BUFFER] = 1;
  return PUGL_SUCCESS;
}

static PuglStatus
puglMpcGlCreate(PuglView* const view)
{
  const char* const title = view->strings[PUGL_WINDOW_TITLE];

  // full screen; give the display's size too, for drivers that need it (X11 without a window manager)
  SDL_DisplayMode mode;
  if (SDL_GetDesktopDisplayMode(0, &mode) != 0) {
    mode.w = 0;
    mode.h = 0;
  }

  M.window = SDL_CreateWindow(title != NULL ? title : "Cardinal",
                              0, 0, mode.w, mode.h,
                              SDL_WINDOW_OPENGL | SDL_WINDOW_FULLSCREEN_DESKTOP | SDL_WINDOW_SHOWN);
  if (M.window == NULL) {
    fprintf(stderr, "pugl-mpc: SDL_CreateWindow failed: %s\n", SDL_GetError());
    return PUGL_REALIZE_FAILED;
  }

  M.context = SDL_GL_CreateContext(M.window);
  if (M.context == NULL) {
    fprintf(stderr, "pugl-mpc: SDL_GL_CreateContext failed: %s\n", SDL_GetError());
    return PUGL_CREATE_CONTEXT_FAILED;
  }

  SDL_GL_MakeCurrent(M.window, M.context);
  SDL_GL_SetSwapInterval(1);
  SDL_GL_GetDrawableSize(M.window, &M.panelW, &M.panelH);

  const bool rotated = M.rotation == 90 || M.rotation == 270;
  M.w = rotated ? M.panelH : M.panelW;
  M.h = rotated ? M.panelW : M.panelH;

  fprintf(stderr, "pugl-mpc: video driver %s, panel %dx%d, rotation %d, view %dx%d\n",
          SDL_GetCurrentVideoDriver(), M.panelW, M.panelH, M.rotation, M.w, M.h);
  fprintf(stderr, "pugl-mpc: GL_RENDERER %s, GL_VERSION %s\n",
          (const char*)glGetString(GL_RENDERER), (const char*)glGetString(GL_VERSION));

  if (M.rotation == 90 || M.rotation == 180 || M.rotation == 270) {
    if (!mpcSetupRotation()) {
      fprintf(stderr, "pugl-mpc: rotation unavailable, drawing unrotated\n");
      M.rotation = 0;
      M.w        = M.panelW;
      M.h        = M.panelH;
    }
  }

  // hide the pointer until a real mouse moves
  SDL_ShowCursor(SDL_DISABLE);

  glViewport(0, 0, M.w, M.h);
  glClearColor(0.f, 0.f, 0.f, 1.f);
  glClear(GL_COLOR_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
  return PUGL_SUCCESS;
}

static void
puglMpcGlDestroy(PuglView* const view)
{
  // still used by other views
  if (M.users > 0) {
    return;
  }

  SDL_StopTextInput();

  if (M.context != NULL) {
    SDL_GL_MakeCurrent(M.window, M.context);
    if (M.fbo != 0) {
      glBindFramebuffer(GL_FRAMEBUFFER, 0);
      glDeleteFramebuffers(1, &M.fbo);
      glDeleteRenderbuffers(1, &M.fboStencil);
      glDeleteTextures(1, &M.fboTex);
      glDeleteBuffers(1, &M.blitVbo);
      glDeleteProgram(M.blitProg);
      M.fbo = M.fboStencil = M.fboTex = M.blitVbo = M.blitProg = 0;
    }
    SDL_GL_DeleteContext(M.context);
    M.context = NULL;
  }

  if (M.window != NULL) {
    SDL_DestroyWindow(M.window);
    M.window = NULL;
  }

  // unused
  (void)view;
}

static PuglStatus
puglMpcGlEnter(PuglView* const view, const PuglExposeEvent* const expose)
{
  if (M.context == NULL) {
    return PUGL_FAILURE;
  }

  // one context, always current; the offscreen target stays bound outside of mpcPresent()
  if (SDL_GL_GetCurrentContext() != M.context) {
    SDL_GL_MakeCurrent(M.window, M.context);
    glBindFramebuffer(GL_FRAMEBUFFER, M.fbo);
  }

  if (expose != NULL) {
    glViewport(0, 0, M.w, M.h);
  }

  return PUGL_SUCCESS;

  // unused
  (void)view;
}

static PuglStatus
puglMpcGlLeave(PuglView* const view, const PuglExposeEvent* const expose)
{
  if (expose != NULL) {
    mpcPresent();
  }

  return PUGL_SUCCESS;

  // unused
  (void)view;
}

const PuglBackend*
puglGlBackend(void)
{
  static const PuglBackend backend = {puglMpcGlConfigure,
                                      puglMpcGlCreate,
                                      puglMpcGlDestroy,
                                      puglMpcGlEnter,
                                      puglMpcGlLeave,
                                      puglStubGetContext};
  return &backend;
}

const PuglBackend*
puglStubBackend(void)
{
  static const PuglBackend backend = {puglStubConfigure,
                                      puglStubCreate,
                                      puglStubDestroy,
                                      puglStubEnter,
                                      puglStubLeave,
                                      puglStubGetContext};
  return &backend;
}

PuglGlFunc
puglGetProcAddress(const char* const name)
{
  return (PuglGlFunc)SDL_GL_GetProcAddress(name);
}

PuglStatus
puglEnterContext(PuglView* const view)
{
  return view->backend->enter(view, NULL);
}

PuglStatus
puglLeaveContext(PuglView* const view)
{
  return view->backend->leave(view, NULL);
}
