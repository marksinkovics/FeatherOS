#!/usr/bin/env bash
# Serves a test file for "speedtest" on a FeatherOS machine, until Ctrl+C.
#   tools/speedtest_server.sh [size_mib] [port]   defaults 200 and 8000
set -euo pipefail

size="${1:-200}"
port="${2:-8000}"

address=""
for interface in en0 en1 en2 en3 en4 en5; do
    address="$(ipconfig getifaddr "$interface" 2> /dev/null || true)"
    [ -z "$address" ] || break
done
[ -n "$address" ] || address="$(hostname -I 2> /dev/null | awk '{ print $1 }')"
[ -n "$address" ] || {
    echo "speedtest_server: no network address found" >&2
    exit 1
}

directory="$(mktemp -d)"
trap 'rm -rf "$directory"' EXIT
dd if=/dev/zero of="$directory/big" bs=1048576 count="$size" 2> /dev/null

echo "On FeatherOS:  speedtest -t 20 http://$address:$port/big"
echo "Anyone on this network can read the test file until you press Ctrl+C."
python3 -m http.server "$port" --bind "$address" --directory "$directory"
