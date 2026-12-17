#!/bin/bash
# Build Cardinal for the MPC Live III (64-bit ARM) and package it as a launcher folder.
# Run from the repository root inside debian:bookworm on 64-bit ARM (see .github/workflows/build-mpc.yml),
# after the submodules are checked out.
# usage: mpc/ci/build.sh <output dir>
#   -> <output dir>/Launchers/Cardinal/{launcher.json, button.png, run.sh, README.txt, app/...}
set -euo pipefail
OUT=$(realpath -m "${1:-out}")
ROOT=$(pwd)
JOBS=${JOBS:-$(nproc)}
SRC=$(mktemp -d)
SDL_TAG=release-2.30.10
SDL_PREFIX=${SDL_PREFIX:-$ROOT/mpc/build/sdl}

step() { echo; echo "=== $*  ($(date +%H:%M:%S))"; }

# MPC Live III: RK3588-class CPU (Cortex-A76 + A55), both ARMv8.2-A
export CFLAGS="${CFLAGS:-} -march=armv8.2-a -mtune=cortex-a76"
export CXXFLAGS="${CXXFLAGS:-} -march=armv8.2-a -mtune=cortex-a76"

step "MPC changes to DPF"
sh mpc/prepare.sh

step "SDL2 ($SDL_TAG): KMSDRM + OpenGL ES, using the MPC's own GPU libraries at run time"
if [ ! -f "$SDL_PREFIX/lib/libSDL2-2.0.so.0" ]; then
	git clone -q --depth 1 --branch "$SDL_TAG" https://github.com/libsdl-org/SDL "$SRC/SDL"
	cmake -S "$SRC/SDL" -B "$SRC/SDL/build" -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX="$SDL_PREFIX" \
		-DSDL_X11=OFF -DSDL_WAYLAND=OFF -DSDL_VULKAN=OFF -DSDL_OPENGL=OFF -DSDL_OPENGLES=ON \
		-DSDL_KMSDRM=ON -DSDL_KMSDRM_SHARED=ON -DSDL_LIBUDEV=ON \
		-DSDL_AUDIO=OFF -DSDL_PULSEAUDIO=OFF -DSDL_PIPEWIRE=OFF -DSDL_JACK=OFF -DSDL_SNDIO=OFF -DSDL_ALSA=OFF \
		-DSDL_DBUS=OFF -DSDL_IBUS=OFF -DSDL_STATIC=OFF -DSDL_TEST=OFF > "$SRC/sdl-cmake.log"
	grep -E "SDL_KMSDRM|OPENGLES" "$SRC/sdl-cmake.log" || true
	cmake --build "$SRC/SDL/build" -j "$JOBS" > /dev/null
	cmake --install "$SRC/SDL/build" > /dev/null
fi
export PKG_CONFIG_PATH="$SDL_PREFIX/lib/pkgconfig${PKG_CONFIG_PATH:+:$PKG_CONFIG_PATH}"
pkg-config --modversion sdl2

MAKE_ARGS=(MPC=true USE_GLES2=true UI_TYPE=gles2 CIBUILD=true SKIP_STRIPPING=true)

step "build features"
make "${MAKE_ARGS[@]}" features

step "Cardinal (native standalone, all modules)"
make "${MAKE_ARGS[@]}" -j "$JOBS" native

step "exit button helper"
gcc -O2 -Wall -o "$SRC/mpc-exit-button" mpc/mpc-exit-button.c -lasound

step "package"
L="$OUT/Launchers/Cardinal"
rm -rf "$L"
mkdir -p "$L/app/bin" "$L/app/lib" "$L/app/resources"
cp mpc/launcher/launcher.json mpc/launcher/button.png mpc/launcher/run.sh "$L/"
cp mpc/README-MPC.md "$L/README.txt"
strip -o "$L/app/bin/CardinalNative" bin/CardinalNative
# the unstripped program, to read crash backtraces (uploaded as a separate artifact)
DEBUG_OUT="${DEBUG_OUT:-$OUT-debug}"
mkdir -p "$DEBUG_OUT" && cp bin/CardinalNative "$DEBUG_OUT/" && gzip -f "$DEBUG_OUT/CardinalNative"
cp "$SRC/mpc-exit-button" "$L/app/bin/"
cp -L "$SDL_PREFIX/lib/libSDL2-2.0.so.0" "$L/app/lib/"

# Resources, as in Cardinal's plugin bundles: module resources and plugin manifests, plus the Rack
# core graphics and fonts and the example patches. Links are copied as files (exFAT has none).
cp -rL bin/Cardinal.lv2/resources/. "$L/app/resources/"
mkdir -p "$L/app/resources/ComponentLibrary" "$L/app/resources/fonts"
cp -L src/Rack/res/ComponentLibrary/*.svg "$L/app/resources/ComponentLibrary/"
cp -L src/Rack/res/fonts/*.ttf "$L/app/resources/fonts/"
rm -rf "$L/app/resources/patches"
cp -rL patches "$L/app/resources/patches"
cp LICENSE "$L/LICENSE.txt"

step "libraries the MPC does not have: bundle them"
# The MPC has glibc 2.39, libstdc++ (GLIBCXX 3.4.32), ALSA and Mesa's OpenGL ES; everything else
# that is not in app/lib is copied there.
bundle() {
	local f=$1 lib path
	for lib in $(readelf -d "$f" | sed -n 's/.*(NEEDED).*\[\(.*\)\]/\1/p'); do
		case "$lib" in
			libc.so.*|libm.so.*|libdl.so.*|libpthread.so.*|librt.so.*|ld-linux*|libstdc++.so.*|libgcc_s.so.*) ;;
			libasound.so.*|libGLESv2.so.*|libEGL.so.*|libSDL2-2.0.so.*) ;;
			*)
				if [ ! -f "$L/app/lib/$lib" ]; then
					path=$(ldconfig -p | awk -v l="$lib" '$1 == l { print $NF; exit }')
					if [ -n "$path" ]; then
						echo "   bundling $lib ($path)"
						cp -L "$path" "$L/app/lib/"
						bundle "$L/app/lib/$lib"
					else
						echo "   WARNING: $lib not found to bundle"
					fi
				fi;;
		esac
	done
}
for f in "$L/app/bin/"* "$L/app/lib/"*; do bundle "$f"; done

step "dependency check"
fail=0
for f in "$L/app/bin/"* "$L/app/lib/"*; do
	echo "-- $(basename "$f") ($(du -h "$f" | cut -f1))"
	readelf -d "$f" | grep NEEDED | sed 's/.*\[\(.*\)\]/   needs \1/'
	newest=$(objdump -T "$f" | grep -o 'GLIBC_[0-9.]*' | sort -Vu | tail -1)
	echo "   newest glibc symbol: $newest"
	if [ -n "$newest" ] && [ "$(printf '%s\nGLIBC_2.39\n' "$newest" | sort -V | tail -1)" != GLIBC_2.39 ]; then
		echo "   ERROR: needs a newer glibc than the MPC's 2.39"; fail=1
	fi
	readelf -h "$f" | grep -q AArch64 || { echo "   ERROR: not 64-bit ARM"; fail=1; }
done
[ $fail = 0 ] || exit 1

step "file names the SD card (exFAT) cannot hold"
bad=$(cd "$L" && find . -name '*[:*?"<>|\\]*' | head -20)
if [ -n "$bad" ]; then
	echo "WARNING: these names are not allowed on exFAT and will fail to copy:"
	echo "$bad"
fi

echo
du -sh "$L" "$L/app/bin" "$L/app/resources"
echo "resource files: $(find "$L/app/resources" -type f | wc -l)"
rm -rf "$SRC"
echo "Launcher folder: $L"
