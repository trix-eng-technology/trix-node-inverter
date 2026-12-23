#!/bin/sh
# Upload a firmware.bin to one gateway through its web page (login + admin unlock).
#
#   DEYE_WEB_PW=... DEYE_ADMIN_PW=... scripts/web_ota.sh 192.168.1.50 [firmware.bin]
#
# Passwords come from the environment only, never from a file in Drive or git.
# For fleets use TRIX OTA instead; this is for a single board on the LAN.
set -eu
HOST=${1:?usage: web_ota.sh <host> [firmware.bin]}
BIN=${2:-$HOME/.pio-ws/deye-gateway/build/esp32s3/firmware.bin}
: "${DEYE_WEB_PW:?set DEYE_WEB_PW}" "${DEYE_ADMIN_PW:?set DEYE_ADMIN_PW}"
JAR=$(mktemp)
trap 'rm -f "$JAR"' EXIT

json() { python3 -c 'import json,sys; print(json.dumps({"password": sys.argv[1]}))' "$1"; }
post() { curl -sf -m 10 -b "$JAR" -c "$JAR" -H 'Content-Type: application/json' -d "$2" "http://$HOST$1"; }

echo "login";   post /api/auth/login "$(json "$DEYE_WEB_PW")" >/dev/null
echo "unlock";  post /api/auth/elevate "$(json "$DEYE_ADMIN_PW")" >/dev/null
echo "upload $(wc -c <"$BIN" | tr -d ' ') bytes"
curl -sf -m 180 -b "$JAR" -F "firmware=@$BIN;type=application/octet-stream" "http://$HOST/api/system/firmware"
echo
echo "waiting for reboot"
sleep 15
for _ in 1 2 3 4 5 6 7 8 9 10; do
  if curl -sf -m 3 "http://$HOST/api/auth"; then echo; exit 0; fi
  sleep 3
done
echo "gateway did not come back within 45 s" >&2
exit 1
