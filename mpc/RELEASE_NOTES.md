Test build of Cardinal 26.02 for the Akai MPC Live III (MPC 3.11 Launchers enhancement).

**New in v0.6**
- Crash reports: with `LOGS=1`, a crash writes the signal and a backtrace to
  `user/cardinal-log.txt`, and `launch-log.txt` says CRASHED. The previous run's logs are kept as
  `launch-log-previous.txt` and `user/cardinal-log-previous.txt`, so starting again does not wipe them.

**v0.5**
- One-finger scrolling in the module browser and other lists: drag to scroll, tap a module to add it.
- More in the log (with `LOGS=1`): sound overload and underruns, slow or missing screen frames,
  to track down freezes.

**v0.4**
- Tapping a menu entry that opens a submenu keeps the submenu open, so you can tap into it.
- No Help menu (its links need a web browser).

**v0.3**
- Less CPU: the screen is redrawn about 30 times a second instead of 60 (View > Update rate limit
  changes it for the session).
- Menus taller than the screen scroll with a one-finger drag, and no longer get stuck.
- `run.sh` settings: `BLOCK=512` for more CPU headroom, `RT=1` for real-time audio priority
  (experimental).

**v0.2:** fixed the black screen (Cardinal's hidden helper window took the display).

**Install:** copy `Launchers/Cardinal/` from the zip to the top of the MPC's SD card (exFAT), enable
Enhancements, save your MPC project, then start CARDINAL from the Launchers page of the mode menu.
Your patches and settings in `Launchers/Cardinal/user/` are kept; `run.sh` is replaced (logs off).

**Quit:** File > Quit, hold STOP 1 s, or hold three fingers 2 s (5 s more force-quits).

**Touch:** tap = click, drag = turn/move/patch, hold still 0.6 s = right click, two fingers = move
around, pinch = zoom.
