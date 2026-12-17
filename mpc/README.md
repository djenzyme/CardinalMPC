# CardinalMPC: Cardinal on the Akai MPC Live III

This fork builds Cardinal's native standalone (`CardinalNative`) for the MPC Live III and packages
it as an MPC 3.11 launcher. User documentation: [README-MPC.md](README-MPC.md) (shipped as
`README.txt` in the launcher folder).

## How the port works

| Part | Files | What it does |
| --- | --- | --- |
| Window, drawing, input | `mpc/dpf/dgl/src/pugl-extra/mpc_sdl2.{h,c}` | A pugl backend on SDL2 (KMSDRM video, evdev input) with OpenGL ES 2, in place of X11. One full-screen view; with a rotation it draws into an offscreen framebuffer that is copied, turned, onto the portrait panel. Touch: tap = click, drag = press + move, hold still = right click, two fingers = scroll, pinch = Ctrl + scroll (Rack's zoom). Real USB mouse and keyboard pass through. |
| Audio and MIDI | `mpc/dpf/distrho/src/jackbridge/MpcAlsaBridge.hpp` | DPF native-audio bridge: one fixed ALSA device (`plughw:0,0`, 44.1 kHz, opened without blocking, no probing), its own thread; ALSA sequencer MIDI input from every source except the MPC's "Private" port (its own buttons), including devices plugged in later. If the device can't be opened Cardinal still runs, silently. |
| DPF changes | `mpc/patches/dpf.patch` | `MPC=true` in `Makefile.base.mk` (no X11/DBus/Cairo, GLES2 + SDL2 flags, ALSA bridge only); `pugl.cpp` includes the backend; `JackBridge.cpp` uses the ALSA bridge first. |
| Cardinal changes | `Makefile`, `Makefile.base.mk`, `src/CardinalCommon.cpp`, `src/CardinalPlugin.cpp`, `plugins/Cardinal/src/EmbedWidget.cpp` | `CARDINAL_MPC` define; Carla built without UI; touch file picker for Open/Save and module file dialogs (no desktop file dialog on the MPC); light theme by default; the patch is saved on quit and restored on start (`mpc-session.vcv`). |
| Launcher | `mpc/launcher/`, `mpc/mpc-exit-button.c` | `run.sh` stops `acvs`, copies the program and libraries to `/tmp` (the card is noexec), links the resources, sets the environment, starts Cardinal and the exit helper (hold STOP / three fingers), restarts `acvs` on exit. |
| Build | `mpc/prepare.sh`, `mpc/ci/build.sh`, `.github/workflows/build-mpc.yml` | Applies the DPF changes, builds SDL2 2.30.10 (KMSDRM + GLES), then `make MPC=true USE_GLES2=true UI_TYPE=gles2 native` in Debian bookworm on 64-bit ARM (glibc 2.36 < MPC's 2.39), packages `Launchers/Cardinal/`, checks libraries and file names. |
| Tests | `mpc/tests/` | `run.sh` builds and runs a touch gesture test of the backend (no display needed). |

The upstream workflows (`build.yml`, `irc.yml`) only run by hand in this fork.

## Building

On GitHub: push to `mpc` or `main`, or run the workflow by hand. The artifact
`Cardinal-MPC-Launcher` holds `Launchers/Cardinal/`. A release is published when `mpc/VERSION`
holds a version with no release yet.

By hand, on a 64-bit ARM Debian bookworm machine with the packages listed in the workflow:

```sh
git submodule update --init --recursive
bash mpc/ci/build.sh out
```

## Environment variables (set by run.sh)

| Variable | Default | Meaning |
| --- | --- | --- |
| `CARDINAL_MPC_ROTATION` | 0 (run.sh: 270) | Display rotation: 0, 90, 180, 270 |
| `CARDINAL_MPC_TOUCH_ROTATION` | same | Rotation applied to touch input |
| `CARDINAL_MPC_LONG_PRESS_MS` | 600 | Hold time for a right click; 0 = off (a still finger becomes a held left press after `CARDINAL_MPC_TAP_MS`, 70) |
| `CARDINAL_MPC_TOUCH_LOG` | 0 | Log finger down/up |
| `CARDINAL_MPC_AUDIO_DEVICE` | `plughw:0,0` | ALSA playback device |
| `CARDINAL_MPC_SAMPLE_RATE` | 44100 | |
| `CARDINAL_MPC_BLOCK` | 256 | Frames per audio block |
| `CARDINAL_MPC_RT` | 0 | 1 = real-time priority 40 for the audio thread (below interrupt threads; not recommended) |
| `CARDINAL_MPC_MIDI` | 1 | 0 = no MIDI input |
| `CARDINAL_MPC_PAD_NOTES` | | `raw` = the MPC's pad notes as sent (out of order); default: pads remapped to notes 37–52 in order, and the pads' CC 0/1 dropped |
| `CARDINAL_MPC_CARD` | | Top of the SD card, for the file picker's "SD card" shortcut |
| `DPF_SCALE_FACTOR` | (run.sh: 1.5) | UI scale |
