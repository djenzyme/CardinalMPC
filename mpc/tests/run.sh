#!/bin/sh
# Build and run the touch gesture test against the backend (copied into dpf/ by mpc/prepare.sh).
# Needs SDL2 (pkg-config sdl2) and GL headers (GL/gl.h, GL/glext.h). Extra flags: CXXFLAGS, LDFLAGS.
set -e
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
OUT=${TMPDIR:-/tmp}/cardinal-mpc-test_touch
sh "$ROOT/mpc/prepare.sh"
${CXX:-g++} -std=gnu++11 -Wall -Wno-unused-function -Wno-unused-parameter $CXXFLAGS \
	-I"$ROOT/dpf/dgl/src" -I"$ROOT/dpf/dgl/src/pugl-upstream/include" \
	$(pkg-config --cflags sdl2) "$ROOT/mpc/tests/test_touch.cpp" -o "$OUT" \
	$LDFLAGS $(pkg-config --libs sdl2) -lGLESv2 -lm
"$OUT"
