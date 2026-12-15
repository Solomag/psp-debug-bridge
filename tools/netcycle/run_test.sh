#!/usr/bin/env bash
# Run one netcycle variant on the PSP under load (ping / fps / ls in turn) and fetch both logs.
# Usage (Git Bash, from anywhere): bash tools/netcycle/run_test.sh NETLATE|NETQUICK|NETCYCLE SECONDS TAG
set -u
D=${1:?folder}; SECS=${2:?seconds}; TAG=${3:?tag}
cd "$(dirname "$0")/../../pc"
P="python -I -X utf8 psp.py"
OUT=../shots
$P rm ms0:/SEPLUGINS/RemoteControl/remotectrl.log >/dev/null
# the reply to run is sometimes lost while the program starts: then look for it with ping
if ! $P run "ms0:/PSP/GAME/$D/EBOOT.PBP"; then
    w=0; until timeout 15 $P ping 2>/dev/null | grep -q "game=$D "; do
        w=$((w+1)); [ $w -gt 6 ] && { echo "$D did not start"; exit 1; }; sleep 10
    done
fi
end=$((SECONDS+SECS)); i=0
while [ $SECONDS -lt $end ]; do
    i=$((i+1))
    case $((i%3)) in
        0) r=$(timeout 15 $P fps 1 2>&1 | head -1);;
        1) r=$(timeout 12 $P ping 2>&1 | head -1 | cut -c1-80);;
        2) r=$(timeout 12 $P ls "ms0:/PSP/GAME/$D" 2>&1 | head -1);;
    esac
    echo "$(date +%T) $r"
    sleep 3
done > "$OUT/${TAG}_load.txt"
w=0; until timeout 15 $P ping 2>/dev/null | grep -q "game=- "; do w=$((w+1)); [ $w -gt 30 ] && { echo "not back in the XMB"; exit 1; }; sleep 10; done
$P get "ms0:/PSP/GAME/$D/netcycle.log" "$OUT/${TAG}_netcycle.log"
$P get ms0:/SEPLUGINS/RemoteControl/remotectrl.log "$OUT/${TAG}_rc.log"
echo "load: $(grep -c '' "$OUT/${TAG}_load.txt") commands, $(awk 'NF<2' "$OUT/${TAG}_load.txt" | wc -l) without answer"
grep -E "done|term" "$OUT/${TAG}_netcycle.log" | tail -4
