#!/bin/bash
set -euo pipefail

root=$(cd "$(dirname "$0")/.." && pwd)
cd "$root"
user=maxtest
pass=correct-horse-9

make TARGET=host -j8 >/dev/null
make -C tests -j8 ../build/cloud_net/test_cloud_net >/dev/null

tmpbase=${TMPDIR:-/tmp}
[ -d "$tmpbase" ] || tmpbase=/tmp
tmp=$(mktemp -d "$tmpbase/ps5t-cloudnet.XXXXXX")
server=
cleanup() {
    if [ -n "$server" ]; then
        kill "$server" 2>/dev/null || true
        wait "$server" 2>/dev/null || true
    fi
    case "$tmp" in
    */ps5t-cloudnet.??????) rm -rf -- "$tmp" ;;
    esac
}
trap cleanup EXIT

read -r http_port ftp_port ssh_port closed_port < <(python3 -I -c '
import socket
socks = [socket.socket() for _ in range(4)]
for s in socks:
    s.bind(("127.0.0.1", 0))
print(*[s.getsockname()[1] for s in socks])
')

python3 -I - "$tmp/root" "$user" "$pass" "$http_port" "$ftp_port" "$ssh_port" <<'PY'
import hashlib, json, os, sys
root, user, pw, http_port, ftp_port, ssh_port = sys.argv[1:]
sec = os.path.join(root, "data", "ps5-tools", "secure")
os.makedirs(sec, mode=0o700)
salt = os.urandom(16)
h = hashlib.pbkdf2_hmac("sha256", pw.encode(), salt, 2000, 32)
with open(os.path.join(sec, "auth.json"), "w") as f:
    json.dump({"user": user, "iterations": 2000, "salt": salt.hex(), "hash": h.hex()}, f)
with open(os.path.join(root, "data", "ps5-tools", "config.json"), "w") as f:
    json.dump({"http_port": int(http_port), "language": "en", "ftp_enabled": True, "ftp_port": int(ftp_port),
               "ssh_enabled": True, "ssh_port": int(ssh_port)}, f)
os.makedirs(os.path.join(root, "data", "homebrew", "PS5-Tools"))
with open(os.path.join(root, "data", "homebrew", "PS5-Tools", "eboot.elf"), "wb") as f:
    f.write(b"\x7fELF self")
os.makedirs(os.path.join(root, "user", "home"))
os.makedirs(os.path.join(root, "cloudnet"))
PY
mkdir -p "$tmp/work"

PS5T_ROOT="$tmp/root" build/host/ps5-tools >"$tmp/server.log" 2>&1 &
server=$!

for port in "$ftp_port" "$ssh_port"; do
    for _ in $(seq 150); do
        (exec 3<>"/dev/tcp/127.0.0.1/$port") 2>/dev/null && break
        sleep 0.1
    done
done

status=0
build/cloud_net/test_cloud_net ftp 127.0.0.1 "$ftp_port" "$user" "$pass" "/cloudnet/ftp base" "$tmp/work" "$closed_port" || status=1
build/cloud_net/test_cloud_net sftp 127.0.0.1 "$ssh_port" "$user" "$pass" "/cloudnet/sftp base" "$tmp/work" "$closed_port" || status=1
if [ "$status" -ne 0 ]; then
    tail -n 40 "$tmp/server.log"
fi
exit "$status"
