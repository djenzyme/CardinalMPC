Cardinal for the Akai MPC Live III
==================================

Cardinal (the free, self-contained version of VCV Rack 2, with about 1300 modules built in)
running full screen on the MPC Live III, started from the MPC's Launchers menu (MPC 3.11 or
later). This is an unofficial port; it is not made or supported by Akai/inMusic or by the
Cardinal developers.

Install
-------
1. Copy the `Launchers/Cardinal/` folder to the top of the MPC's SD card (exFAT), merging with
   an existing `Launchers` folder. A USB stick does not work for this.
2. On the MPC: Preferences > Enhancements: turn on Enable Enhancements (Launchers is on).
3. Save your MPC project first: the launcher stops the MPC software while Cardinal runs.
4. Open the mode menu, go to the page after the last page of modes, and press CARDINAL.
   Starting takes a few seconds (Cardinal is copied into memory first).

Using it
--------
- One finger: tap to click, drag to turn knobs, move modules and patch cables. On a menu that
  is taller than the screen, drag up or down to scroll it.
- Menus: tap an entry with an arrow to open its submenu, then tap in the submenu.
- Module browser and other lists: drag with one finger to scroll; tap a module to add it.
- Hold a finger still for 0.6 s: right click (module menus, cable colours, etc.).
- Two fingers: move around the rack. Pinch: zoom.
- A USB keyboard and mouse work too.
- Sound comes out of the MPC's main outs 1/2. Pads and other MIDI controllers (not the MPC's
  own buttons) reach the MIDI modules. The pads play notes 37 (bottom left) to 52 (top right) on
  channel 10, in order.
- File > Open shows the folders and patch files as a list; File > Save as asks for a name with
  a numbered one filled in, so you can just press Ok.
- View > Dark Mode switches between the light (default) and dark look.
- The screen is redrawn about 30 times a second to leave CPU for the sound. View > Update rate
  limit: "None" for smoother drawing, "4x" for even less CPU.

Quit
----
File > Quit, or hold STOP for 1 second, or hold three fingers on the screen for 2 seconds.
Keep holding 5 seconds longer to force-quit if Cardinal does not respond. The MPC software then
starts again.

The patch on screen is kept: it is saved when Cardinal quits and is there again next time.
(A force-quit does not save.)

Files on the card
-----------------
- `Launchers/Cardinal/user/Documents/Cardinal/patches/`: your saved patches
- `Launchers/Cardinal/user/Documents/Cardinal/mpc-session.vcv`: the last session
- `Launchers/Cardinal/user/config/Cardinal/`: settings
- `Cardinal Recordings/` (top of the card): files that modules write (recordings)

Settings
--------
At the top of `Launchers/Cardinal/run.sh` (a plain text file):
`SCALE` (size of everything on screen; 1.25 makes menus shorter), `ROTATION`, `LONG_PRESS_MS`,
`BLOCK` (audio block size; 512 for more CPU headroom), `RT` (real-time audio priority; leave off),
`FAST_CORES` (1 = run only on the four fast cores; 0 = all eight),
`EXIT_NOTE`, `EXIT_HOLD_MS`, and `LOGS=1` to write log files for troubleshooting (off by default,
to spare the SD card).

Not available on the MPC
------------------------
- Modules that host other plugins (Carla, Ildaeil) have no plugins to load.
- The glBars module (needs desktop OpenGL).
- Audio inputs (MPC inputs 1/2) are not connected yet.

Licences
--------
Cardinal is GPL-3.0-or-later (see LICENSE.txt); each module collection keeps its own licence.
Source code, including the MPC changes: https://github.com/djenzyme/CardinalMPC
