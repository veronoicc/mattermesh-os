#!/usr/bin/env bash
# LTE + CoAP end to end on the Max, headless: a device with the legacy mmcell modem settings (modem on, network cell-only, APN) boots, the
# settings migrate to mmlte, the emulated modem registers and opens its bearer, and the serial "lte"/"coap" commands run over modem UDP sockets
# bridged to a local CoAP server (DNS, UDP probe, GET, block-wise GET and POST, observe, ping); then the network switches to Wi-Fi and a GET goes that way.
set -eu
cd "$(dirname "$0")/../.."
d=$(mktemp -d)
cleanup(){ kill $(jobs -p) 2>/dev/null||true;rm -rf "$d"; };trap cleanup EXIT
fail(){ echo "FAIL: $*";grep -a -E 'LTE_|COAP_|WIFI_STATUS|Guru|abort' "$d"/log*.txt 2>/dev/null|cut -c1-200|tail -40;exit 1; }
cp -r emu/profiles/configured-max/sd emu/profiles/configured-max/nvs.json "$d/"
printf 'N "mmcell"\nV "mmcell" "modem" 1 01\nV "mmcell" "net" 1 02\nV "mmcell" "apn" 8 %s00\n' "$(printf '%s' emu.apn|od -An -tx1|tr -d ' \n')" >> "$d/nvs.json"
p=$((5683+RANDOM%1000))
python3 emu/tools/coap_server.py $p > "$d/server.txt" 2>&1 &
for _ in $(seq 50);do grep -q 'COAP_SERVER ready' "$d/server.txt"&&break;sleep 0.1;done
grep -q 'COAP_SERVER ready' "$d/server.txt"||fail "server did not start"
u=coap://127.0.0.1:$p
# Wi-Fi joins early (the cell-only route ignores it): a join issued after a minute of failed boot-time reconnects stays paused.
cat > "$d/script.emu" <<S
3000 serial wifi on
3200 serial wifi join {"ssid":"EMU-WiFi","password":"meshcore"}
3500 serial lte settings
25000 serial lte status
26000 serial lte dns localhost
28000 serial lte udp probe 127.0.0.1 $p
38000 serial coap get $u/hello
42000 serial coap get $u/large
48000 serial coap post $u/echo *3000
55000 serial coap observe $u/obs 5
63000 serial coap ping $u
65000 serial lte set network wifi
74000 serial wifi status
75000 serial coap get $u/hello
80000 quit
S
timeout 120 artifacts/emu-max --headless --data "$d" --air off --script "$d/script.emu" < /dev/null > "$d/log1.txt" 2>&1||true
has(){ grep -aq -F -- "$1" "$d/log1.txt"||fail "$2"; }
has 'LTE_SETTINGS modem=1 network=cell' "legacy modem/network not migrated"
has 'apn=emu.apn' "legacy APN not migrated"
grep -a 'LTE_STATUS ' "$d/log1.txt"|grep -aF 'phase=registered data=online'|grep -aF 'udp=pkt'|grep -aqF 'imei=860000000000000'||fail "lte status"
has 'LTE_DNS ok=1 host=localhost ip=127.0.0.1' "dns"
has 'LTE_UDP_PROBE ok=1 udp=pkt received=2 sizes=4,4 merged=0' "udp probe"
has 'COAP_RESP ok=1 code=2.05 format=0 bytes=5 via=cell payload=hello' "GET over LTE"
grep -a 'COAP_RESP ok=1 code=2.05 format=-1 bytes=2500 via=cell' "$d/log1.txt"|grep -aq .||fail "block-wise GET"
grep -a 'COAP_RESP ok=1 code=2.04' "$d/log1.txt"|grep -aqF 'payload=got 3000 bytes'||fail "block-wise POST"
[ "$(grep -ac '^COAP_NOTIFY' "$d/log1.txt")" -ge 3 ]||fail "notifications"
n=$(grep -a '^COAP_OBSERVE_END notifications=' "$d/log1.txt"|sed 's/.*notifications=\([0-9]*\).*/\1/'|head -1)
[ "${n:-0}" -ge 3 ]||fail "observe end count"
has 'COAP_PING ok=1' "ping"
has 'via=wifi payload=hello' "GET over Wi-Fi"
python3 - "$d/nvs.json" <<'P'||fail "NVS migration"
import sys
rows=[l.split() for l in open(sys.argv[1]) if l.startswith('V ')]
has=lambda ns,k:any(r[1]=='"%s"'%ns and r[2]=='"%s"'%k for r in rows)
assert has("mmlte","apn"),rows
assert not has("mmcell","apn") and not has("mmcell","modem"),rows
P
grep -aE 'Guru|abort\(\)|Backtrace' "$d"/log*.txt&&fail "crash"
echo "PASS lte_coap_max"
