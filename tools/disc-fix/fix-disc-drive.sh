#!/usr/bin/env bash
#
# fix-disc-drive.sh — restore a lost PS5 detachable-disc-drive pairing, fully offline.
#
# When a PS5 with the detachable Blu-ray drive is reset, it can lose its drive
# pairing. Sony's re-pair goes through PSN and forces a firmware update. This
# tool restores drive operation without any of that, on a console you own:
#
#   1. A pre-authentication DHCPv6 network exploit (Blu-Point) runs at the
#      early-boot disc-registration prompt and gives the console kernel
#      read/write plus an ELF loader on port 9021.
#   2. A small data-only payload (ps5-ddd-bypass) sets three ShellCore flags
#      that stop the drive being powered off and emulate a successful pairing.
#
# After that the drive powers on and discs mount. The flags live in memory and
# clear on a full power-off, so re-run this after each cold boot if needed.
#
# Requirements: a Linux/Windows(WSL)/macOS host with root, python3, and the
# host on the SAME network as the PS5. The PS5 network must be set to a MANUAL
# (static) IP first (see --help). Only ever aim this at a console you own.
#
# Credits: Blu-Point and ps5-ddd-bypass by Gl0ttis; relapse/kexp by ufm42;
# elfldr by ps5-payload-dev. See blu-point/README.md and CREDITS.md.

set -u

D=$(cd "$(dirname "$0")" && pwd)
BP="$D/blu-point"
BYPASS="$D/ps5-ddd-bypass/ps5-ddd-bypass.elf"
PY=${PYTHON:-python3}

IFACE=""
PS5_IP=""
PS5_MAC=""
FW="13.20"
S2WAIT=120

usage() {
    cat <<EOF
Restore a lost PS5 disc-drive pairing, offline.

Usage: sudo $0 --ps5-ip <ip> [options]

Required:
  --ps5-ip <ip>     The PS5's IPv4 address (the static IP you set below).

Options:
  --iface <name>    Host network interface to use (default: the one with the
                    default route; must be the same network as the PS5).
  --mac <aa:bb:..>  The PS5's Wi-Fi/LAN MAC. Auto-detected from the ARP table
                    when the PS5 is reachable; pass it if detection fails.
  --firmware <ver>  PS5 firmware (default: 13.20). Supported: see blu-point.
  --s2-wait <secs>  Stage-2 listen window (default: 120).
  -h, --help        This help.

One-time PS5 setup (do this once, with a controller at the console):
  Settings > Network > Settings > Set Up Internet Connection > your network >
  Options > Advanced Settings:
    IP Address Settings : Manual
    IP Address          : a fixed address on your LAN (use it as --ps5-ip)
    Subnet Mask         : your LAN mask (e.g. 255.255.255.0)
    Default Gateway     : your router (e.g. 192.168.1.1)
    DNS                 : leave as you have them
    MTU                 : Automatic     Proxy : Do Not Use
  The connection test may report the internet as failed — that is fine; the
  manual IP is still saved. A manual IP is required for the exploit to line up.

What this tool does, step by step:
  1. Prepares an IPv6 link-local address on --iface.
  2. Asks you to power the PS5 OFF, then ON, and catches the boot.
  3. Runs the exploit chain (kernel R/W + ELF loader on port 9021).
  4. Sends the disc-drive bypass payload.
  5. Asks you to dismiss the disc-registration dialog. The disc then mounts.
EOF
}

while [ $# -gt 0 ]; do
    case "$1" in
        --ps5-ip)   PS5_IP="${2:-}"; shift 2;;
        --iface)    IFACE="${2:-}"; shift 2;;
        --mac)      PS5_MAC="${2:-}"; shift 2;;
        --firmware) FW="${2:-}"; shift 2;;
        --s2-wait)  S2WAIT="${2:-}"; shift 2;;
        -h|--help)  usage; exit 0;;
        *) echo "Unknown argument: $1" >&2; usage; exit 2;;
    esac
done

[ "$(id -u)" = 0 ] || { echo "Please run as root (raw network access is required): sudo $0 ..." >&2; exit 1; }
[ -n "$PS5_IP" ] || { echo "Missing --ps5-ip. See --help." >&2; exit 2; }
[ -f "$BP/exploit.py" ] || { echo "Cannot find the exploit at $BP/exploit.py" >&2; exit 1; }
[ -f "$BYPASS" ] || { echo "Cannot find the payload at $BYPASS" >&2; exit 1; }
command -v "$PY" >/dev/null 2>&1 || { echo "python3 is required." >&2; exit 1; }
command -v nc  >/dev/null 2>&1 || { echo "nc (netcat) is required." >&2; exit 1; }

if [ -z "$IFACE" ]; then
    IFACE=$(ip route show default 2>/dev/null | awk '/default/{print $5; exit}')
    [ -n "$IFACE" ] || { echo "Could not determine a network interface; pass --iface." >&2; exit 1; }
fi

if [ -z "$PS5_MAC" ]; then
    ping -c1 -W1 "$PS5_IP" >/dev/null 2>&1
    PS5_MAC=$(ip neigh show "$PS5_IP" 2>/dev/null | awk '{for(i=1;i<=NF;i++) if($i=="lladdr"){print $(i+1); exit}}')
fi
[ -n "$PS5_MAC" ] || { echo "Could not detect the PS5 MAC. Turn the PS5 on, or pass --mac (Settings > System > Console Information)." >&2; exit 1; }

ll_from_mac() {
    local mac="${1//-/:}" a b c d e f
    IFS=: read -r a b c d e f <<<"$mac"
    a=$(printf '%02x' $(( 0x$a ^ 0x02 )))
    printf 'fe80::%s%s:%sff:fe%s:%s%s' "$a" "$b" "$c" "$d" "$e" "$f"
}
PS5_LL=$(ll_from_mac "$PS5_MAC")

echo "Interface : $IFACE"
echo "PS5       : $PS5_IP  ($PS5_MAC)"
echo "PS5 IPv6  : $PS5_LL"
echo "Firmware  : $FW"
echo

declare -A SV
SV[disable_ipv6]=$(cat /proc/sys/net/ipv6/conf/$IFACE/disable_ipv6 2>/dev/null || echo 0)
for k in accept_ra autoconf dad_transmits accept_dad; do
    SV[$k]=$(cat /proc/sys/net/ipv6/conf/$IFACE/$k 2>/dev/null || echo 1)
done
restored=0
restore() {
    [ "$restored" = 1 ] && return; restored=1
    ip -6 addr del fe80::1/64 dev "$IFACE" scope link 2>/dev/null
    for k in accept_ra autoconf dad_transmits accept_dad disable_ipv6; do
        sysctl -q net.ipv6.conf.$IFACE.$k="${SV[$k]}" 2>/dev/null
    done
    echo "Restored IPv6 settings on $IFACE."
}
trap restore EXIT
trap 'exit 130' INT
trap 'exit 143' TERM

sysctl -q net.ipv6.conf.$IFACE.accept_ra=0 net.ipv6.conf.$IFACE.autoconf=0 \
    net.ipv6.conf.$IFACE.dad_transmits=0 net.ipv6.conf.$IFACE.accept_dad=0 \
    net.ipv6.conf.$IFACE.disable_ipv6=0
ip -6 addr del fe80::1/64 dev "$IFACE" scope link 2>/dev/null
ip -6 addr add fe80::1/64 dev "$IFACE" scope link nodad 2>/dev/null
ip -6 addr show dev "$IFACE" scope link | grep -q inet6 || { echo "No IPv6 link-local on $IFACE." >&2; exit 1; }

echo "Make sure the PS5 network is set to a MANUAL IP (see --help). This is required."
echo
echo "Now POWER OFF the PS5 completely (hold the power button until it beeps off,"
echo "or choose Turn Off PS5). When it is fully off, press Enter here."
read -r _

echo
echo ">>> POWER ON the PS5 now. <<<"
echo "Catching the boot and running the exploit (this takes under a minute once it boots)..."
echo
"$PY" -u "$BP/exploit.py" --iface "$IFACE" --target-ip "$PS5_IP" --firmware "$FW" \
    --payload relapse --s2-wait "$S2WAIT" --skip-stage1-reply --fire-on-request \
    --ra-dest "$PS5_LL" --ra-dest-mac "$PS5_MAC"
rc=$?
if [ $rc -ne 0 ]; then
    echo
    echo "The exploit did not complete (exit $rc). The console was not modified in a"
    echo "lasting way; power it off and on and try again. Check that the PS5 is on a"
    echo "MANUAL IP and that --firmware matches your console." >&2
    exit 1
fi

echo
echo "Jailbreak complete. Waiting for the ELF loader on port 9021..."
up=0
for _ in $(seq 20); do
    if nc -z -w1 "$PS5_IP" 9021 2>/dev/null; then up=1; break; fi
    sleep 0.5
done
[ "$up" = 1 ] || { echo "The ELF loader did not come up on port 9021." >&2; exit 1; }

echo "Sending the disc-drive bypass payload..."
if ! cat "$BYPASS" | nc -w 8 "$PS5_IP" 9021; then
    echo "Failed to send the payload to port 9021." >&2
    exit 1
fi

echo
echo "============================================================"
echo "  Bypass sent. On the PS5, DISMISS the disc-registration"
echo "  dialog with your controller. The disc should then mount."
echo "============================================================"
echo
echo "If you power the PS5 fully off, the bypass clears; just run this again."
