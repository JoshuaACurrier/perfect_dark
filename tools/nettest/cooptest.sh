#!/usr/bin/env bash
# cooptest.sh [-a] [-g] STAGE SECS NCLIENTS: a co-op mission (or with -a counter-op) from the
# start with NCLIENTS scripted buddies. Prints trouble lines per copy and a desync summary.
# -g runs the host under gdb and prints its backtrace if it crashes.
# -j SECS: the host starts alone and the buddies join SECS seconds later (join in progress).
# env: HOSTX / CLIENTX = extra flags, LINES_EACH, DESYNC_LINES
# NETPORT (default 27150, not the game's 27100, so a test runs while someone plays here)
# example: HOSTX="--net-bondkill 12" tools/nettest/cooptest.sh 0x30 80 1
NETPORT=${NETPORT:-27150}
set -u
MODE=--net-coop; GDB=0; JOINAT=0
while getopts "agj:" opt; do case "$opt" in a) MODE=--net-anti ;; g) GDB=1 ;; j) JOINAT="$OPTARG" ;; *) exit 1 ;; esac; done
shift $((OPTIND - 1))
STAGE="${1:-0x30}"; SECS="${2:-70}"; NC="${3:-1}"
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
D="$(cygpath -m "${PD_DATA:-$ROOT/../pd-data}")"
O=$D/nettest
export PATH=/c/msys64/mingw64/bin:$PATH
EXE=$ROOT/build/pd.x86_64.exe
run() {
	local name="$1"; shift
	mkdir -p "$O/$name"
	rm -f "$O/$name/pd.log" "$O/$name/dump.csv"
	if [ "$name" = host ] && [ $GDB = 1 ]; then
		gdb -batch -ex run -ex bt -ex "info locals" -ex "up" -ex "info locals" -ex "up" -ex "info locals" --args "$EXE" --basedir "$D" --savedir "$O/$name" --logfile "$O/$name/pd.log" --no-sound --net-dump "$O/$name/dump.csv" "$@" > "$O/gdb-host.txt" 2>&1 &
	else
		"$EXE" --basedir "$D" --savedir "$O/$name" --logfile "$O/$name/pd.log" --no-sound --net-dump "$O/$name/dump.csv" "$@" > "$O/$name/stdout.txt" 2>&1 &
	fi
}
AUTOSTART=$((NC + 1)); [ "$JOINAT" -gt 0 ] && AUTOSTART=1
run host --host --port $NETPORT --net-name Host --net-autostart $AUTOSTART $MODE $STAGE --net-autopilot 3 --net-autoquit $SECS ${HOSTX:-}
/usr/bin/sleep $((5 + JOINAT))
for i in $(seq 1 $NC); do
	run client$i --connect 127.0.0.1:$NETPORT --net-name Buddy$i --net-autopilot $((6 + i)) --net-autoquit $((SECS - 4 - JOINAT)) ${CLIENTX:-}
	/usr/bin/sleep 1
done
/usr/bin/sleep $((SECS + 14 - JOINAT))
# only the test copies (their save dirs are under nettest), never a game being played from elsewhere
powershell -NoProfile -Command "Get-CimInstance Win32_Process -Filter \"name='pd.x86_64.exe' or name='gdb.exe'\" | Where-Object { \$_.CommandLine -like '*nettest*' } | ForEach-Object { Stop-Process -Id \$_.ProcessId -Force }" > /dev/null 2>&1
for d in host $(seq -f "client%g" 1 $NC); do
	if grep -q -a FATAL "$O/$d/pd.log" 2>/dev/null; then
		mkdir -p "$D/crashlogs"; cp "$O/$d/pd.log" "$D/crashlogs/test-$d-$(date +%m%d-%H%M%S).log"
		echo "CRASH in $d: log kept in pd-data/crashlogs"
	fi
	echo "===== $d"
	grep -a -E "FATAL|ERROR|crash|WARNING|counter-op|SVC_STAGE|player [0-9] died|bondkill|antikill|autoquit|objectives|STAGE_END" "$O/$d/pd.log" | grep -v "loading segment" | cut -c1-200 | tail -${LINES_EACH:-25}
	tail -2 "$O/$d/pd.log" | cut -c1-160
done
if [ $GDB = 1 ]; then grep -v "Thread\|loading segment" "$O/gdb-host.txt" | sed -n '/signal\|SIG/,$p' | head -80; fi
for i in $(seq 1 $NC); do
	python3.14.exe -I "$ROOT/tools/nettest/desync.py" "$O/host/dump.csv" "$O/client$i/dump.csv" | tail -${DESYNC_LINES:-6}
done
