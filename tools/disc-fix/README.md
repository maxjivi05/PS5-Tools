# Disc-drive pairing fix (offline)

Restore a PS5's detachable Blu-ray drive after it has lost its pairing, without
PSN and without a firmware update, on a console you own.

When a PS5 with the detachable disc drive is reset, it can drop into a state
where the drive reports as unpaired and the system powers it off at every boot
("Can't use your disc drive. To use it, restart your PS5."). Sony's only
supported recovery re-registers the drive through PSN, which forces the console
onto the latest firmware. This tool restores drive operation entirely offline.

## How it works

1. **Blu-Point** — a pre-authentication DHCPv6 network exploit — runs against the
   console at the early-boot disc-registration prompt and gives it kernel
   read/write and an ELF loader listening on port 9021.
2. **ps5-ddd-bypass** — a small, data-only payload — writes three ShellCore
   flags: one stops `shutdownDdd()`, one stops the pairing-cancel handler from
   powering the drive off, and one makes the pairing check return success. No
   code is patched and nothing is written to flash.

The drive then powers on and discs mount. The flags live in memory only, so
they clear on a full power-off; re-run the tool after a cold boot if you need the
drive again.

This is for the **detachable-drive** power/pairing lock. Whether a specific disc
then *plays* depends on the disc and the normal media pipeline (for example, a
burned disc never plays on a PS5, and the movie player may expect a one-time
online activation). A disc that mounts but shows a content error (e.g.
`CE-110552-4`) confirms the drive itself is working.

## Requirements

- A **Linux** or **Windows** host on the **same network** as the PS5. It does not run on macOS.
- **root** or administrator (the exploit needs raw IPv6/DHCPv6 sockets). On an unrooted Android
  phone this cannot run — raw sockets are not available to normal apps.
- `python3` on the host.
- The PS5 set to a **manual (static) IP** (the tool explains the one-time setup).

## Usage

```
sudo ./fix-disc-drive.sh --ps5-ip 192.168.1.50
```

On Windows, run `python fix-disc-drive.py` with the same options in an administrator
PowerShell.

Run `./fix-disc-drive.sh --help` for the full one-time PS5 manual-IP setup and
all options (`--iface`, `--mac`, `--firmware`, `--s2-wait`). The tool walks you
through powering the console off and on, runs the chain, sends the payload, and
tells you to dismiss the on-screen dialog.

## Supported firmware

Blu-Point supports PS5 system software roughly 2.00–13.60 (patched in 14.42);
ps5-ddd-bypass covers 7.00–13.60. Pass `--firmware` to match your console
(default `13.20`).

## Credits and licence

This tool bundles two open-source projects, unmodified except for exploit
delivery tuning:

- **Blu-Point** (`blu-point/`) — DHCPv6 pre-auth exploit by
  [Gl0ttis](https://github.com/Gl0ttis/ps5-blu-point). The relapse/AIO-UAF
  kernel technique and `kexp` are by [ufm42](https://github.com/ufm42); the ELF
  loader is [elfldr by ps5-payload-dev](https://github.com/ps5-payload-dev/elfldr).
- **ps5-ddd-bypass** (`ps5-ddd-bypass/`) — disc-drive bypass payload by
  [Gl0ttis](https://github.com/Gl0ttis/ps5-ddd-bypass), MIT licence (see
  `ps5-ddd-bypass/LICENSE`).

Use only on hardware you own.
