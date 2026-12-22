# Sources

PS5-Tools talks to a lot of other PS5 homebrew, so it keeps reference copies of those projects in `upstream/`. They're
there to read when checking how a loader, autoloader or payload behaves. Only one is used in a build: the console build
takes the kernel addresses for each firmware from `upstream/ps5-payload-sdk`, so a new firmware needs that copy updated.

| Folder | Project |
| --- | --- |
| `upstream/elfldr` | [elfldr](https://github.com/ps5-payload-dev/elfldr) |
| `upstream/ftpsrv` | [ftpsrv](https://github.com/ps5-payload-dev/ftpsrv) |
| `upstream/websrv` | [websrv](https://github.com/ps5-payload-dev/websrv) |
| `upstream/ps5-payload-sdk` | [ps5-payload-sdk](https://github.com/ps5-payload-dev/sdk) |
| `upstream/kstuff-lite` | [kstuff-lite](https://github.com/EchoStretch/kstuff-lite) |
| `upstream/etaHEN` | [etaHEN](https://github.com/etaHEN/etaHEN) |
| `upstream/Relapse-Exploit` | [Relapse](https://github.com/ntfargo/Relapse-Exploit) |
| `upstream/Y2JB` | [Y2JB](https://github.com/Gezine/Y2JB) |
| `upstream/ps5-y2jb-autoloader` | [Y2JB Autoloader](https://github.com/itsPLK/ps5-y2jb-autoloader) |
| `upstream/ps5-unified-autoloader` | [Unified Autoloader](https://github.com/itsPLK/ps5-unified-autoloader) |
| `upstream/ps5-payload-manager` | [PS5 Payload Manager](https://github.com/itsPLK/ps5-payload-manager) |

You don't need the others to build. Fetch just the one you want with:

```bash
git submodule update --init upstream/<name>
```

## Keeping them current

`make upstream-status` shows each copy's pinned version next to the newest one available. `make upstream-update`
moves every pin forward and stages the change for you to review; `make upstream-update NAME=elfldr` moves just one.
A copy pinned to a release follows the project's latest GitHub release (this needs the `gh` CLI), and one pinned to a
commit follows its default branch.

## What's actually built in

The libraries in `third_party/` (curl, Mbed TLS, libarchive and others) are compiled into PS5-Tools. Update those by
hand and run the tests afterwards.

The home screen app also bundles a few jailbreak pieces so it can work offline: PS5 WebKit Remote Loader, Wobkot,
Relapse, kexp and elfldr. Every other payload is downloaded on the console from the sources you set up in **Payloads**.

## Research notes

How PS5 homebrew works, the firmware-specific findings, and why PS5-Tools does things the way it does are written up in
[RESEARCH.md](RESEARCH.md). Everyone whose work PS5-Tools uses is listed in [CREDITS.md](../CREDITS.md).
