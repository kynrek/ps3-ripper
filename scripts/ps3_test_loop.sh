#!/bin/bash
# One autonomous hardware test of the probe build, with no one at the console
# (user-authorised 2026-12-01: "keep iterating and running and testing on your
# own"). Builds with a unique tag, replaces OUR OWN installed app's EBOOT.BIN
# over FTP (/dev_hdd0/game/PS3RPROBE/USRDIR), launches it through webMAN's
# /play.ps3?PS3RPROBE, waits for it to finish and prints this run's logs.
#
# Safety: it only launches when webMAN's status page says the console is at
# the XMB (never over a running game). If the run does not finish it asks
# webMAN to exit to the XMB (/xmb.ps3$exit). It never reboots the console.
# The status page also contains console IDs: it is only grepped, never saved.
#
# Usage: bash scripts/ps3_test_loop.sh [timeout-seconds]   (run via: wsl -- bash ...)
set -u
IP=${PS3_IP:-192.168.1.239}
P=/home/kynrek/projects/ps3-ripper
TITLE=PS3RPROBE
GAMEDIR=/dev_hdd0/game/$TITLE/USRDIR
TIMEOUT=${1:-240}
OUT=/tmp/ps3loop
mkdir -p "$OUT"
cd "$P" || exit 2

at_xmb() { curl -s -m 8 "http://$IP/cpursx.ps3" 2>/dev/null | grep -q '(XMB)'; }

# ---- build
TAG=$(date +%Y%m%d-%H%M%S)
printf '#define BUILD_TAG "%s"\n' "$TAG" > include/build_tag.h
rm -rf build_probe ps3_probe.elf ps3_probe.self ps3_probe.fake.self ps3_probe.pkg ps3_probe.gnpdrm.pkg
if ! make probe-pkg > "$OUT/build.log" 2>&1; then
    echo "BUILD FAILED"; grep -E "error|Error" "$OUT/build.log"; exit 2
fi
grep -E "warning" "$OUT/build.log" && echo "(build warnings above)"
EBOOT=$P/build_probe/pkg/USRDIR/EBOOT.BIN
[ -f "$EBOOT" ] || { echo "no EBOOT.BIN built"; exit 2; }

# ---- console must be idle at the XMB
if ! at_xmb; then
    echo "Console is not at the XMB (a game may be running, or webMAN is unreachable); not launching"
    exit 4
fi

# ---- install: replace our app's EBOOT and verify
curl -s -m 60 -T "$EBOOT" "ftp://$IP$GAMEDIR/EBOOT.BIN" || { echo "EBOOT upload failed"; exit 3; }
l=$(sha256sum < "$EBOOT" | cut -c1-64)
r=$(curl -s -m 60 "ftp://$IP$GAMEDIR/EBOOT.BIN" | sha256sum | cut -c1-64)
[ "$l" = "$r" ] || { echo "EBOOT verify failed ($l vs $r)"; exit 3; }
echo "[$(date +%T)] build $TAG installed (EBOOT sha256 ${l:0:16}...)"

# ---- launch and watch
rm -f "$OUT/udp.log" "$OUT/boot.txt"
(timeout $((TIMEOUT + 30)) nc -klu 5555 > "$OUT/udp.log" 2>&1 &)
curl -s -m 10 -o /dev/null "http://$IP/play.ps3?$TITLE"
echo "[$(date +%T)] launched via webMAN"
start=$(date +%s); state=not-started; now=0
while [ "$now" -lt "$TIMEOUT" ]; do
    sleep 5
    now=$(( $(date +%s) - start ))
    curl -s -m 8 "ftp://$IP/dev_hdd0/tmp/ps3ripper_boot.txt" > "$OUT/boot.txt" 2>/dev/null
    if grep -q "build $TAG" "$OUT/boot.txt"; then
        state=running
        if grep -q "returning from main" "$OUT/boot.txt"; then state=finished; break; fi
    fi
done
echo "[$(date +%T)] state: $state after ${now}s"
echo "===== boot checkpoints:"
cat "$OUT/boot.txt"
echo "===== ripper.log (this run):"
curl -s -m 10 "ftp://$IP/dev_hdd0/PS3RIPPER/ripper.log" |
    awk '/\[MAIN\] Network up/ { buf = "" } { buf = buf $0 "\n" } END { printf "%s", buf }'

# ---- get back to the XMB for the next run
if [ "$state" != finished ]; then
    echo "[$(date +%T)] run did not finish; asking webMAN to exit to the XMB"
    curl -s -m 10 -o /dev/null "http://$IP/xmb.ps3\$exit"
fi
for i in $(seq 1 18); do
    sleep 5
    if at_xmb; then echo "[$(date +%T)] console back at the XMB"; exit 0; fi
done
echo "[$(date +%T)] CONSOLE NOT BACK AT THE XMB after 90 s"
exit 5
