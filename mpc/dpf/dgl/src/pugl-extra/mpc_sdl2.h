// Pugl backend for the Akai MPC (and similar boards without X11): SDL2 + OpenGL ES 2.
// Copyright 2026 CardinalMPC contributors
// SPDX-License-Identifier: ISC
//
// Included by dgl/src/pugl.cpp (inside the DGL namespace) when DGL_MPC_SDL2 is defined.

#ifndef PUGL_SRC_MPC_SDL2_H
#define PUGL_SRC_MPC_SDL2_H

#include "../pugl-upstream/src/types.h"

#include "pugl/pugl.h"

struct PuglTimer {
  PuglView* view;
  uintptr_t id;
  double    interval;
  double    next;
};

struct PuglWorldInternalsImpl {
  double scaleFactor;
  bool   sdlInitialized;
};

struct PuglInternalsImpl {
  bool              realized;
  bool              visible;
  bool              needsRepaint;
  bool              needsConfigure;
  uint32_t          numTimers;
  struct PuglTimer* timers;
  char*             clipboard;
  size_t            clipboardLen;
};

#endif // PUGL_SRC_MPC_SDL2_H
