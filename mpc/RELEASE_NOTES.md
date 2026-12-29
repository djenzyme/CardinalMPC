Cardinal 26.02 for the Akai MPC Live III, started from the MPC's Launchers menu (MPC 3.11 or later,
Enhancements on). About 1400 modules, sound on the main outs 1/2, MIDI from the pads and connected
controllers, touch control.

**Install:** copy `Launchers/Cardinal/` from the zip to the top of the MPC's SD card (exFAT), enable
Enhancements (Preferences > Enhancements), save your MPC project, then start CARDINAL from the
Launchers page of the mode menu. When updating, your patches and settings in
`Launchers/Cardinal/user/` are kept; `run.sh` is replaced.

**Touch:** tap = click; drag = turn knobs, move modules, patch cables; hold still 0.6 s = right click;
two fingers = move around the rack; pinch = zoom. Menus taller than the screen and the module
browser scroll with a one-finger drag. Tap an entry with an arrow to open its submenu.

**Quit:** File > Quit, hold STOP 1 s, or hold three fingers 2 s (5 s more force-quits). The patch on
screen is saved on quit and is back at the next start.

**Settings** at the top of `Launchers/Cardinal/run.sh`: `SCALE`, `BLOCK` (512 for more CPU headroom),
`FAST_CORES`, `LOGS=1` for troubleshooting logs (a crash is reported in them). View > Dark Mode and View > Update
rate limit inside Cardinal.

**Not available on the MPC:** plugin hosting modules (Carla, Ildaeil), glBars, MPC audio inputs,
the Help menu (online links).

Changes in v1.2: Cardinal now runs on the MPC's four fast cores only (`FAST_CORES=1` in `run.sh`; 0 = all
eight, as before). Until now it could end up on one of the four slow ones. In our test on a Live III this
lowered the CPU use by over 40%.

Changes in v1.1: the MPC's pads play in order, pad 1 (bottom left) = note 37 to pad 16 (top right)
= note 52 (the MPC sends them out of order, with the bottom right pad far higher); the controller
0/1 messages that come with pad hits are dropped (CC 1 moved the mod wheel).

Changes in v1.0 (since v0.6): real-time audio priority, if turned on, now stays below the system's driver
threads (above them it made touch unreliable); the setting is marked as not recommended.

Unofficial port; not made or supported by Akai/inMusic or the Cardinal developers. Cardinal is
GPL-3.0-or-later; source and the MPC changes: https://github.com/djenzyme/CardinalMPC
