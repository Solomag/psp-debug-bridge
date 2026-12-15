#!/usr/bin/env bash
# ARK launcher FTP with the plugin's own network, no hands: start FTP, use it
# (FTP listing + plugin commands), stop it, wait for the plugin's own network.
# The launcher must be open on Network Tools (FTP stopped).
#   bash tools/netcycle/ark_ftp_test.sh CYCLES TAG
set -u
N=${1:-3}; TAG=${2:-ark}
cd "$(dirname "$0")/../../pc"
P="python -I -X utf8 psp.py"
IP=$($P ping | sed -n 's/.* ip=\([0-9.]*\) .*/\1/p')
ftp_list() {
    python -I -X utf8 - "$IP" <<'EOF'
import ftplib, sys
f = ftplib.FTP(sys.argv[1], timeout=15); f.login(); f.cwd('/PSP/GAME')
print("ftp:", len(f.nlst()), "entries"); f.close()
EOF
}
for c in $(seq 1 "$N"); do
    echo "== cycle $c"
    $P press cross --ms 100 >/dev/null
    sleep 14
    $P ping
    ftp_list || echo "ftp: FAILED"
    $P fps
    $P ls ms0:/PSP/GAME | head -1
    $P press circle --ms 100 >/dev/null 2>&1
    ok=0
    for i in $(seq 1 24); do
        sleep 5
        r=$(timeout 10 $P ping 2>/dev/null) && echo "$r" | grep -q "net=own" && { echo "$((i*5)) s: $r"; ok=1; break; }
    done
    [ $ok = 1 ] || echo "own network NOT back"
    $P shot "../shots/${TAG}_$c.png" >/dev/null
done
$P get ms0:/SEPLUGINS/RemoteControl/remotectrl.log "../shots/${TAG}_rc.log" >/dev/null
grep -E "hand over|handed|init again|kept|answered|refused" "../shots/${TAG}_rc.log"
