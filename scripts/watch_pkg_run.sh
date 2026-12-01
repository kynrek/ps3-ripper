#!/bin/bash
# Wait for a run of the installed pkg (no PS3LOAD involved): listen for the UDP
# log and poll the boot checkpoint file over FTP until the run finishes.
# A run counts as new once the checkpoint file contains MARK, a line that only
# the build under test writes (default: "screen: after configure", run 7 on).
# Usage: scripts/watch_pkg_run.sh [wait-seconds] [mark]
WAIT=${1:-3600}
MARK=${2:-"screen: after configure"}
IPS="192.168.1.239 192.168.1.241 192.168.1.100"
OUT=/tmp/ps3run
mkdir -p "$OUT"; rm -f "$OUT/udp_pkg.log" "$OUT/boot.txt"
(timeout "$WAIT" nc -klu 5555 > "$OUT/udp_pkg.log" 2>&1 &)

echo "[$(date +%T)] waiting up to ${WAIT}s for a pkg run"
seen=0
for ((t = 0; t < WAIT; t += 10)); do
    for ip in $IPS; do
        nc -z -w1 "$ip" 21 2>/dev/null || continue
        curl -s --max-time 10 "ftp://$ip/dev_hdd0/tmp/ps3ripper_boot.txt" > "$OUT/boot.txt" 2>/dev/null || continue
        if grep -q "$MARK" "$OUT/boot.txt"; then
            [ $seen -eq 0 ] && { echo "[$(date +%T)] run started on $ip"; seen=$t; }
            if grep -q "returning from main" "$OUT/boot.txt" || [ $((t - seen)) -ge 120 ]; then
                echo "===== boot checkpoints ($ip):"; cat "$OUT/boot.txt"
                echo "===== ripper.log:"; curl -s --max-time 10 "ftp://$ip/dev_hdd0/PS3RIPPER/ripper.log"
                echo "===== UDP lines received: $(wc -l < "$OUT/udp_pkg.log")"; cat "$OUT/udp_pkg.log"
                exit 0
            fi
        fi
        break
    done
    sleep 10
done
echo "no new run seen"; exit 1
