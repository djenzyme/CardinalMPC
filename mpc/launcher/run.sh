#!/bin/sh
# Cardinal launcher for the MPC Live III (MPC 3.11+, Launchers enhancement on).
# Stops the MPC software, runs Cardinal full screen, and restarts the MPC software when Cardinal
# closes (File > Quit, hold STOP for 1 s, or hold three fingers on the screen for 2 s; keep holding
# 5 s longer to force-quit a hung Cardinal).
#
# Card layout (this folder = Launchers/Cardinal/ on the SD card):
#   app/bin/        Cardinal program and the exit helper
#   app/lib/        libraries the MPC does not have (SDL2)
#   app/resources/  module graphics, presets, samples, example patches
#   user/           settings (config/), your patches (Documents/Cardinal/patches/) and the last
#                   session (Documents/Cardinal/mpc-session.vcv); created on first run
# Recordings and other files modules write go to "Cardinal Recordings" at the top of the card.

# ---- settings -----------------------------------------------------------------------------------
ROTATION=270        # MPC Live III panel is portrait; 270 shows landscape the right way up
SCALE=1.5           # size of everything on screen (1 = smallest); zoom the rack inside Cardinal
LONG_PRESS_MS=600   # hold a finger still this long for a right click (0 = off)
EXIT_NOTE=0x51      # STOP button
EXIT_HOLD_MS=1000
FAST_CORES=1        # 1 = run only on the MPC Live III's four fast cores (4-7); 0 = on all eight
BLOCK=256           # audio block size in frames: 512 gives more CPU headroom, with more delay
RT=0                # 1 = audio at real-time priority. Not recommended: in tests it made touch less
                    # reliable and did not help; kept for experiments
LOGS=0              # 1 = write launch-log.txt and user/cardinal-log.txt (troubleshooting); 0 = no
                    # logs, to spare the SD card
# -------------------------------------------------------------------------------------------------

D="${AZ0X_SCRIPT_SRCDIR:-$(cd "$(dirname "$0")" && pwd)}"
CARD="$(dirname "$(dirname "$D")")"          # .../Launchers/Cardinal -> top of the card
RECORDINGS="$CARD/Cardinal Recordings"
T=/tmp/cardinal
if [ "$LOGS" = 1 ]; then
	LOG="$D/launch-log.txt"; APPLOG="$D/user/cardinal-log.txt"
	mkdir -p "$D/user"
	# keep the previous run's logs (…-previous.txt), so a crash is not lost by starting again
	[ -f "$LOG" ] && mv -f "$LOG" "$D/launch-log-previous.txt"
	[ -f "$APPLOG" ] && mv -f "$APPLOG" "$D/user/cardinal-log-previous.txt"
	: > "$LOG"
else
	LOG=/dev/null; APPLOG=/dev/null
fi
exec >> "$LOG" 2>&1   # append mode: the exit helper writes to the same log
echo "Cardinal launch $(date)"

# one instance only
if ! mkdir /tmp/cardinal.lock 2>/dev/null; then
	echo "already running"; exit 0
fi

restart_mpc() {
	rm -rf /tmp/cardinal.lock
	echo "restarting MPC software"
	systemctl start acvs
}
trap restart_mpc EXIT

# The SD card and USB drives are mounted noexec, so the program and libraries run from RAM.
# Resources are only read, so they stay on the card.
sync
systemctl stop acvs
rm -rf "$T"
mkdir -p "$T/lib" "$D/user/config" "$RECORDINGS"
cp "$D/app/bin/CardinalNative" "$D/app/bin/mpc-exit-button" "$T/" && cp -a "$D/app/lib/." "$T/lib/" \
	|| { echo "copy failed"; exit 1; }
chmod 755 "$T/CardinalNative" "$T/mpc-exit-button"
ln -s "$D/app/resources" "$T/resources"
echo "copied to RAM"

export LD_LIBRARY_PATH="$T/lib"
export HOME="$D/user"
export XDG_CONFIG_HOME="$D/user/config"
export SDL_VIDEODRIVER=kmsdrm
export DPF_SCALE_FACTOR="$SCALE"
export CARDINAL_MPC_ROTATION="$ROTATION"
export CARDINAL_MPC_LONG_PRESS_MS="$LONG_PRESS_MS"
export CARDINAL_MPC_BLOCK="$BLOCK"
export CARDINAL_MPC_RT="$RT"
export CARDINAL_MPC_CARD="$CARD"
[ "$LOGS" = 1 ] && export CARDINAL_MPC_TOUCH_LOG=1

cd "$RECORDINGS"
PIN=
if [ "$FAST_CORES" = 1 ] && [ "$(cat /sys/devices/system/cpu/cpu4/cpu_capacity 2>/dev/null)" = 1024 ] \
	&& taskset -c 4-7 true 2>/dev/null; then
	PIN="taskset -c 4-7"
fi
echo "cores: ${PIN:-all}"
$PIN "$T/CardinalNative" > "$APPLOG" 2>&1 &
PID=$!
echo "Cardinal pid $PID"
"$T/mpc-exit-button" "$PID" "$EXIT_NOTE" "$EXIT_HOLD_MS" "$LOG" /dev/input/event2 &
wait "$PID"
status=$?
case $status in
	0) echo "Cardinal exited normally";;
	13[2-9]|1[4-5][0-9]) echo "Cardinal CRASHED (status $status = signal $((status - 128))); see user/cardinal-log.txt";;
	*) echo "Cardinal exited with status $status";;
esac
sync
