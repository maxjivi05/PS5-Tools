# Research notes

Collected on 2026-11-27 before writing PS5-Tools. Sources are public README files, release listings, issues and press
coverage. Items that could not be confirmed are marked **unverified**. Nothing here reproduces exploit code.

## 1. How PS5 homebrew works

### Payload ELFs and the SDK

* Homebrew for a jailbroken PS5 is a FreeBSD-style ELF built with
  [ps5-payload-sdk](https://github.com/ps5-payload-dev/sdk) (GPL-3.0-or-later, `include/freebsd` is BSD).
* Install: download `ps5-payload-sdk.zip` from the SDK's latest release and unzip it to `/opt`, then
  `export PS5_PAYLOAD_SDK=/opt/ps5-payload-sdk`. Host packages on Debian/Ubuntu: `clang-18 lld-18 wget` (the toolchain
  probes `llvm-config` 15 to 23).
* A project Makefile includes `$(PS5_PAYLOAD_SDK)/toolchain/prospero.mk`, which sets `CC` and `PS5_DEPLOY`. System
  libraries are linked as `-lSceXxx` (for example `-lSceUserService`).
* The SDK ships **link stubs only**. Headers for Sony libraries (`sceUserService*`, `sceKernel*`) are not included, so
  a payload declares its own prototypes. The `notify_debug` sample gives the verified notification struct and call.
* HTTPS does not go through `libSceHttp2`. The `http2_get` sample only fetches plain `http://`, and no public homebrew
  was found that proves TLS through it. etaHEN, which runs on real consoles, links a static libcurl instead.
  PS5-Tools builds curl 8.18 with Mbed TLS 3.6 from `third_party/` (the same versions the upstream `pacbrew-repo`
  builds against this SDK) and verifies certificates against the Mozilla CA list in `src/net/cacert.pem`, embedded at
  build time. Mbed TLS takes entropy from `sysctl KERN_ARND`. The desktop build links the identical stack, so the test
  suite and a live check against GitHub, Google and bad-certificate hosts exercise the code the console runs.
* Notifications: `sceKernelSendNotificationRequest(int, notify_request_t *, size_t, int)` with
  `struct { char useless1[45]; char message[3075]; }` (SDK `notify_debug` sample, libkernel).

### elfldr (port 9021)

* [elfldr](https://github.com/ps5-payload-dev/elfldr) (GPL-3.0) listens on TCP 9021. An ELF is sent as a raw byte
  stream, for example `nc -q0 $PS5_HOST 9021 < payload.elf`.
* The Y2JB autoloader ships a custom elfldr that only accepts connections from the console itself. PS5-Tools therefore
  sends to `127.0.0.1:9021` by default.

### websrv homebrew layout

* [websrv](https://github.com/ps5-payload-dev/websrv) (GPL-3.0) serves a launcher on port 8080 and scans
  `/data/homebrew`, `/mnt/usb%d/homebrew` and `/mnt/ext%d/homebrew`.
* Each app is a folder: `<App>/eboot.elf`, `<App>/sce_sys/icon0.png` and an optional `<App>/homebrew.js`.
* `homebrew.js` defines `async function main()`, which must return within about 5 seconds and returns an object with
  optional `mainText`, `secondaryText`, `imgPath`, `onclick` and `options`. The host provides `window.workingDir`,
  `ApiClient.launchApp(path)` and file pickers. How websrv passes arguments to the eboot is **unverified**.

## 2. Relapse (user level)

* Relapse by ntfargo and ufm42 ([repo](https://github.com/ntfargo/Relapse-Exploit), MIT, archived) is a jailbreak for
  firmware 7.00 to 13.60, PS5 Pro included (14.00 is not supported). It is not persistent and must be run again after
  every reboot.
* Entry: the user opens it through the console's browser, or through the Y2JB YouTube-app route
  ([Y2JB](https://github.com/Gezine/Y2JB) and the [Y2JB autoloader](https://github.com/itsPLK/ps5-y2jb-autoloader)).
* It needs an active network interface (Wi-Fi or Ethernet to a local network, Internet not required). On 7.00 to 10.01
  it falls back to Lapse when no interface is up; on 10.20 to 13.60 the interface is mandatory.
* After it runs, an ELF loader listens on port 9021 and payloads such as kstuff (fake PKG support) or etaHEN are sent
  to it.
* **Autoload:** the unified autoloader reads `autoload.txt` from the first match of
  `/mnt/usb[0-7]/ps5_autoloader_<app>/`, `/data/ps5_autoloader_<app>/`, `/mnt/usb[0-7]/ps5_autoloader/`,
  `/data/ps5_autoloader/`. Each line is a file name next to `autoload.txt` (or an absolute path), `!<ms>` waits,
  `#` starts a comment and `@sync` is a directive. It waits up to 10 s for port 9021. If `autoload.txt` exists, the
  bundled Payload Manager is not started.
  PS5-Tools writes `/data/ps5_autoloader/`, the last of these, so the Jailbreak page names the first
  `autoload.txt` found in any earlier location (`<app>` is any title ID or `bdjb`).

## 3. FW 13.20 and kstuff 1.15

* Published kstuff builds:
  * [EchoStretch/kstuff-lite](https://github.com/EchoStretch/kstuff-lite) releases v1.00 to v1.11, single asset
    `kstuff.elf`. v1.11 (2026-09-20) claims firmware 1.00 to 13.60 and lists FPKG up to 11.40 plus a fix for 11.60.
  * [drakmor/kstuff-lite](https://github.com/drakmor/kstuff-lite) (fork) releases `1.1-dr*` and `1.2-dr-test*`, asset
    `kstuff.elf`, up to 12.70 in the notes.
  * Original kstuff comes from [sleirsgoevy/ps4jb2](https://github.com/sleirsgoevy/ps4jb2). No license is stated in
    any of these repositories.
* **kstuff 1.15-dr test builds** (for example `kstuff-1.15-dr-test3-stable.elf`) appear only in issues
  [#114](https://github.com/EchoStretch/kstuff-lite/issues/114) and
  [#115](https://github.com/EchoStretch/kstuff-lite/issues/115) filed on 2026-11-27. No GitHub release hosts them; they
  are most likely shared outside GitHub. The claim of FPKG on 12.xx to 13.60 and a 13.20 port comes from secondary
  coverage and is **unverified**. PS5-Tools can still load these builds through a "Direct link" source.
* Known issues reported so far:
  * Rest mode never completes on 13.42 after a PS4 FPKG ran in the session; the console must be power-cycled and loses
    the jailbreak (#110).
  * Hard crash about 1 s after a PS4 FPKG starts on 13.42 (#102).
  * 1.15 test3 on 13.00: FPKG titles crash with `GPU_FAULT ILLEGAL_INST`, ShellUI restarts (#115).
  * 1.15 dr beta test 3 on 10.20: a title fails to mount with PFS error 28 (#114).
  * FPKG broken on 11.60 (#100), kernel panic on 2.26 (#101).
  * "Freezes on some 12.xx firmwares" was not found in the issues read (**unverified**).
* etaHEN: [etaHEN/etaHEN](https://github.com/etaHEN/etaHEN), GPL-3.0, latest release `2.5B` with asset
  `etaHEN-2.5B.bin`.

Because test builds change daily and are not always on GitHub, PS5-Tools treats every payload as a configurable source
(GitHub release with a file pattern, or a direct https link), shows the SHA-256 of what was downloaded, checks it
against GitHub's published digest when one exists, and keeps the previous version for one-tap rollback.

## 3b. Galberik (14.00 / 14.10)

* [Andrew-dll/galberik-userland](https://github.com/Andrew-dll/galberik-userland) (MIT, one commit on 2026-11-20) is a
  WebKit use-after-free (`CSSFontFace` lifetime, WebKit bug 312202) reached through the console's User's Guide page.
  The PC runs `host.py`: a fake DNS server on port 53 that points `manuals.playstation.net` at the PC, and an HTTPS
  server on 443 with a self-signed certificate. The console's DNS is set to the PC.
* It stops at **userland code execution inside the sandboxed WebContent process (uid 1)**. Its own README says it has no
  kernel exploit, no privilege escalation and no ELF loader. The included proof calls `getpid` and shows a notification.
* Only 13.60 is validated on retail hardware. 14.00 and 14.10 have offsets derived from dumps, but the heap calibration
  has to be tuned per console before the chain is reliable (README "TODO: calibrate 14.00 and 14.10").
* The code matches the README: no third-party hosts are contacted, beacons and dumps go only to the PC running
  `host.py`.
* **Consequence for PS5-Tools:** it is not a jailbreak and cannot be offered as one. Without kernel access and an ELF
  loader on port 9021, kstuff, etaHEN and PS5-Tools itself cannot run. On a console that is already jailbroken it adds
  nothing. PS5-Tools also cannot host it for the next boot, because the DNS and HTTPS servers must already be running
  before any jailbreak, and PS5-Tools only runs after one. It becomes relevant only if a kernel exploit for 14.x is
  published that starts from this userland foothold.

## 3c. Uninstalling and moving games

* **Uninstall** is a public, stable call: `sceAppInstUtilInitialize()` then `sceAppInstUtilAppUnInstall(title_id)` from
  `libSceAppInstUtil`. The official ps5-payload-dev ftpsrv installer and the playden title-remover use exactly this.
  PS5-Tools runs it as a job, refuses NPXS system apps and running titles, and checks the app folder is gone.
* Installed apps live in `/user/app/<TITLEID>` (console), `/mnt/ext1/user/app` (M.2, BFS) and `/mnt/ext0/user/app`
  (Sony-formatted USB extended storage, UFS on a `.crypt` device). Plain `/mnt/usbN` exFAT drives are not app storage.
  Names come from `/system_data/priv/appmeta/<TITLEID>/param.json` (PS5) or `param.sfo` (PS4).
* **Moving** games is not offered. The only public work,
  [rdiol12/PS5Library](https://github.com/rdiol12/PS5Library), reverse-engineered
  `sceAppInstUtilAppRequestMoveApps(dest, ids, len)` and `sceAppInstUtilGetAppMoveProgressInfo` on firmware 4.50/4.51
  but never submitted a move on hardware. A wrong argument layout on 13.x could leave a game half-moved, and PS5 games
  cannot run from USB extended storage anyway (error 0x80A40092). The console's own Settings > Storage does moves.

## 4. PS5Upload

* [phantomptr/ps5upload](https://github.com/phantomptr/ps5upload), GPL-3.0 (chiaki-ng parts AGPL-3.0).
* Architecture: Tauri 2 desktop and mobile client (React/TypeScript), a Rust engine (tokio, axum) exposing an HTTP API
  on port 19113, and a C payload on the console built with the payload SDK.
* AVA1 on TCP 9120: one encrypted connection (Noise XX handshake, ChaCha20-Poly1305, BLAKE3 verification) with
  resumable verified uploads. The frame layout is documented in a separate repository that was not found.
* "Minion" is a controller-friendly page on port 9180 for the console's own browser.
* Save data: automatic backups to a folder or server, "Back up now", "Restore…", copy to another user and export.
  Backups are `.zip` files whose comment records the source console and user, so a restore can refuse a mismatching
  backup. Restore writes beside the target and renames over it. Raw copy rather than decrypting is likely but
  **unverified**.
* [Issue #674](https://github.com/phantomptr/ps5upload/issues/674) proposed a payload-side Google Drive backup:
  OAuth device flow with a QR code, the user's own "TVs and Limited Input" client ID, scope `drive.file`, token in
  `/data/ps5upload/gdrive` blocked from web and PC file access, uploads as tar archives to `PS5 Saves/<user>/<title>/`,
  10 versions in Drive and 3 on the console, changed-save detection every 15 minutes to 6 hours, TLS via mbedTLS 3.6.2.
  The maintainer closed it as not planned because PS5Upload does not want to store user credentials on the console and
  suggested backing up to a PC folder synced by Google Drive.

## 5. Decisions taken for PS5-Tools

| Topic | Decision | Why |
| --- | --- | --- |
| HTTPS | curl 8.23 + Mbed TLS 3.6.8, Mozilla CA list embedded | Same stack on console and desktop, so the tests cover it. etaHEN also ships a static curl. No public homebrew was found doing HTTPS through `libSceHttp2` |
| Sign-in | Google device flow, scope `drive.file`, QR of `verification_url` plus the short code | `drive.file` is on Google's allow-list for the device flow and only exposes files the app created |
| Token | `/data/ps5-tools/secure/gdrive.json`, directory 0700, file 0600, never returned by the API | Addresses the credential-storage concern raised in #674 as far as the console allows; see SECURITY.md |
| Archive | ustar with GNU long names, one archive per user and title, manifest inside | Simple to stream, readable with any `tar` |
| Layout | `PS5 Saves/<user>/<TITLEID>/<TITLEID>_<UTC stamp>.tar`, keep last N | Matches the requested layout; names sort by time |
| Running game | Skip when `/mnt/sandbox/<TITLEID>_NNN` exists, retry once it is gone | No private API needed; restore is refused while the title runs |
| Change detection | SHA-256 over path, size and mtime of every file | Auto backup only uploads changed saves |
| Restore | Download, safety copy of current data, replace, roll back on failure | A failed restore never leaves a half-written save |
| Payloads | Sources are data (GitHub release pattern or https link), current and previous kept, sent to 9021 | kstuff test builds move fast and live in different places |
| Relapse setup | Copy ELFs into `/data/ps5_autoloader/`, write `autoload.txt` with `!ms` lines, back up the old file | Format confirmed from the autoloader README |

## 6. Stability

Audit of everything that could crash the payload, hang it, or take the console down (2026-11-28). Items marked
**unverified** still need a check on a console.

### Threads and stacks

* PlayStation's libkernel gives a new pthread a **64 KiB** stack when no size is set, against 2 MiB for the main
  thread ([WebKit bug 195439](https://bugs.webkit.org/show_bug.cgi?id=195439), which raised WebKit's PlayStation
  default to 512 KiB). The SDK's `libpthread.a` is an empty stub; `pthread_create` resolves to libkernel.
* Worst-case frames were measured with `gcc -fcallgraph-info=su` over `src/`: power 3 KiB, backup scheduler 5 KiB,
  payload monitor 2 KiB plus `getaddrinfo`, accept loops under 1 KiB, HTTP handlers up to 68 KiB
  (`send_elf`, now heap-buffered), save backup/restore 80 KiB (tar 64 KiB buffers), SSH shell 30 KiB plus wolfSSH.
* Every thread now gets an explicit size through `thread_spawn()`: 256 KiB for accept loops, monitor, scheduler and
  power, 256 KiB per HTTP connection, 512 KiB per FTP/SSH session, 1 MiB per job worker. Recursive walks are bounded:
  copy and compress 64 levels, delete 512 (one shared path buffer), save tar 64 (was unbounded, about 3 KiB a level).

### Filesystem policy (`src/core/fspolicy.c`, `fs_open_regular()` in `util.c`)

* Opening a character device runs the driver's `open` routine with our escalated credentials. ftpsrv deliberately
  raises its authid so it can read devices such as `/dev/sflash0`
  ([ftpsrv main-prospero.c](https://github.com/ps5-payload-dev/ftpsrv/blob/master/main-prospero.c)); a file manager
  has no reason to. Writes to flash or disk nodes can brick the console, and reading a FIFO or some character devices
  blocks forever.
* `fs_open_regular()` stats the path first and refuses anything that is not a regular file **before** `open()`, opens
  with `O_NONBLOCK`, re-checks with `fstat` (same inode), then clears `O_NONBLOCK` and applies `O_TRUNC`. Web
  download and read, archive listing and extract, copy, compress, save tar, FTP `RETR`/`STOR`, SFTP `open`, shell
  `cat`/`cp`, `fs_read_all` and sending ELFs all go through it.
* Recursive copy, compress and delete never cross a mount point (`st_dev` check), so `/dev`, sandbox nullfs mounts
  and USB/M.2 drives below the starting folder are skipped. Copy counts them as skipped, and a move with skipped
  entries is refused.
* Read-only system trees: `/dev`, `/preinst`, `/preinst2`, `/system`, `/system_ex`, `/system_data`, `/system_tmp`,
  `/mnt/sandbox`, `/mnt/pfs`, `/mnt/disc`, `/hostapp`. Nothing below them can be written, created, renamed or
  deleted from the web UI, FTP, SFTP or the shell (ftpsrv's `MTRW` can remount `/system` read-write, so read-only
  mounts are not relied on). PS5-Tools' own save restore and uninstall code does not go through this policy.
* Locked folders, which cannot be deleted or renamed but whose contents can: `/`, `/data`, `/user`, `/mnt`, `/update`,
  `/usr`, `/eap_user`, `/eap_vsh`, every `/mnt/<name>` (drives, sandbox), every `/user/<name>` (`app`, `patch`,
  `home`, `download`, ...) and every `/user/home/<id>` profile.
* Known risk left open: ftpsrv's README reports that on some firmwares below 4.00 reading certain SELF files stalls
  the `read` syscall. A stalled read cannot be interrupted from user space; it ties up one HTTP connection, FTP session
  or job lane until the console reboots. **Unverified** on the firmwares PS5-Tools targets.

### Processes, memory and limits

* elfldr runs every payload in its own process ([elfldr README](https://github.com/ps5-payload-dev/elfldr)), so a
  crash in PS5-Tools ends PS5-Tools and not the loader or the console. Signal dispositions (`SIGPIPE` ignored) only
  affect this process.
* Caps: 16 HTTP connections (1 MiB bodies), 8 FTP and 4 SSH sessions, 32 job slots, 5000 directory entries per
  listing, 512 MiB per payload download and per ELF sent to the loader. Large tables (`GAMES_MAX`, about 170 KiB;
  `SAVE_MAX_TITLES`, about 360 KiB) are heap-allocated and failures are reported, not dereferenced. Peak heap with
  every slot busy stays well under 100 MiB. How the kernel reacts when a payload process exhausts its memory budget
  (process kill or system OOM) is **unverified**.
* The open-file soft limit is raised to 1024 when the hard limit allows it.
* The log file rotates to `ps5-tools.log.1` at 1 MiB so a fault loop cannot fill `/data`.

### Sony APIs

* `sceKernelSendNotificationRequest(0, &req, sizeof req, 0)` with `char useless1[45]; char message[3075]` matches the
  SDK `hello_world` and `notify_debug` samples. Text is now copied with `str_copy_utf8()`, which never cuts a
  multi-byte character and replaces invalid bytes and control characters, so a translated message cannot hand the
  shell malformed UTF-8.
* `sceUserServiceInitialize(NULL)` runs once on the main thread at start (the SDK `browser` sample does the same in a
  constructor); `sceUserServiceGetUserName(id, buf, 64)`. `sceAppInstUtilInitialize()` runs once, lazily, on the
  single local job lane before `sceAppInstUtilAppUnInstall(title_id)`. Uninstall is refused for NPXS apps, titles
  that are not in an app folder, and titles with a `/mnt/sandbox/<ID>_NNN` folder (running or suspended). Behaviour
  for a title removed between the check and the call is **unverified**; the job reports the Sony error code.
* Reboot is requested only after the HTTP, FTP and SSH servers, the scheduler, the payload monitor and the job
  workers have stopped and the log is flushed. It uses `sceSystemServiceRequestReboot(void)`, the ShellCore-mediated
  restart that the PS5 payload [ps5-y2jb-installer](https://github.com/jamesst20/ps5-y2jb-installer/blob/main/src/device/power.c)
  calls, and falls back to `sceSystemStateMgrReboot()` (declared `int sceSystemStateMgrReboot();` in the
  OpenOrbis PS4 toolchain) only if the request is refused. Both are exported by the SDK's `libSceSystemService` stub.

### Lifecycle, clocks and sockets

* Restart: the new instance is handed to elfldr first, the old one stops 1.2 s later without waiting for jobs
  (they are cancelled), and the new one now retries its port for 20 s (was 8 s). FTP and SSH ports that are still
  busy are retried every 5 s for 2 minutes instead of staying off until the next settings change.
* A second copy started by hand gives up after 20 s with the "already running" notification.
* Shutdown no longer returns through `exit()`: it drains HTTP connections for up to 5 s and ends with `_exit()`, so
  no detached thread can run into torn-down globals.
* The HTTP accept loop now polls with a timeout. On FreeBSD-derived kernels `shutdown()` on a listening socket is not
  guaranteed to wake a thread blocked in `accept()`, which could hang shutdown and with it restart and reboot.
* FTP/SSH accept errors such as `EMFILE` back off for 200 ms instead of spinning at 100 % CPU.
* Rest mode and clock changes: every interval and deadline (backup schedule, update checks, elfldr probe, web
  sessions, login lockouts, FTP/SSH idle and login timers, condition-variable waits) now uses `CLOCK_MONOTONIC`.
  Wall-clock jumps backwards could previously freeze the scheduler or keep sessions alive for the size of the jump.
  Whether `CLOCK_MONOTONIC` advances during rest mode on the PS5 is **unverified**; either way timers stay bounded.
* The ELF hand-off to elfldr now has a 3 s connect timeout and 10 s send and receive timeouts, so a wedged loader no
  longer blocks a job (or the restart request) forever.


## 7. Lessons from PS5Upload and Orbit Store

Both are GPL-3.0 PS5 projects with years of hardware reports behind them. No code was copied; the fixes below follow
what their source and changelogs show.
Sources: [PS5Upload](https://github.com/phantomptr/ps5upload) v13.0.3 (`payload/include/cross_device.h`,
`atomic_file.h`, `power_phase.h`, `timed_init.h`, `sony_api_lock.h`, `unregister_outcome.h`, `path_policy.c`,
`statvfs_avail.h`, `CHANGELOG.md`) and the [Orbit Store](https://github.com/saawant12/orbit-store-ps5) 1.9.7
source bundle (`backend/files.c`, `storage.c`, `library.c`, `package_platform.c`).

* **`rename()` across drives panics the kernel.** On the PS5 it does not fail with `EXDEV`; a USB to internal move
  takes the console down (PS5Upload 3.3.21 and 5.3.0). `fs_rename()` now checks the source, its parent, the target's
  parent and any existing target are on one device, refuses with `EXDEV` otherwise (or when it cannot tell), and every
  user-driven rename (Files, FTP `RNTO`, SFTP rename, shell `mv`) goes through it. Files moves fall back to copy and
  delete only on `EXDEV`.
* **fsync before rename.** Files copies, uploads, `fs_copy` and restored save files are now fsynced before they are
  renamed into place and their folder is synced afterwards, so a crash cannot leave empty files after a move has
  deleted the source. A source that changes size or mtime during a copy fails the copy.
* **Temporary names never clobber.** Copies and uploads stage under a random `.ps5t-<hex>.tmp` name opened with
  `O_EXCL`, so an unrelated `name.part` or `name.tmp` is never truncated.
* **Free space.** `f_bavail` is signed and can be negative inside the root reserve; free space is clamped to 0.
  Uploads, copies and cross-drive moves check space first, keeping 512 MiB free on `/data`, `/user` and
  `/system_data` and 16 MiB elsewhere.
* **Unmounted drives.** `/mnt/usbN` and `/mnt/extN` count as drives only when they are mount points; writes and
  deletes under an unmounted one are refused instead of landing on the internal disk, and Files and Games hide it.
* **Mount points are never deleted through.** `fs_remove_tree()` refuses a target whose device differs from its
  parent's (deleting a nullfs or ShadowMount folder would delete the source files), and rescans a folder up to four
  times when some filesystems skip names during a delete.
* **Game folders.** `/mnt/shadowmnt` is a system path, and Files, FTP and SFTP can no longer delete inside
  `*/user/app` or `*/user/patch` (it orphans `app.db` entries); Games > Uninstall is the way. A game whose app folder
  is a mount point (ShadowMount) is shown as mounted and refused: uninstalling it would be undone by ShadowMount's
  next scan. Orbit confirms that the console's own uninstall keeps saved data.
* **Uninstall outcome and hangs.** On FW 13.60 `sceAppInstUtilAppUnInstall` can return 0 without removing anything,
  so a game that is still there after 10 s is now a failure. `sceAppInstUtilInitialize` can hang on some firmware:
  it runs once on a worker with a 10 s wait, and installer calls are serialised with a 200 ms pause.
* **Rest mode.** Before rest, socket calls fail with errno 163 for 25 to 80 s. The HTTP, FTP and SSH accept loops no
  longer exit or spin on errors; after 5 s of continuous errors they close and re-bind their port.
* **Unknown means busy.** If `/mnt/sandbox` cannot be read, every title counts as running, so backup, restore and
  uninstall never act on a game that may be open.
* **Private data aliases.** `/data` is a nullfs view of `/user/data`, and some consoles show `/user` as
  `/original_user`; the token folder is now private under all three names, compared case-insensitively.
* **Game names** are also read from `<drive>/user/appmeta`, `/user/appmeta`, `/user/appmeta/external` and the
  game's own `sce_sys`, so titles on extended storage show their names.
* **Case-only renames** on exFAT (`game` to `Game`) are allowed when both names are the same file.

Not done yet, needs a decision or hardware: an `authid` swap if uninstall is refused on 9.60+ firmware (PS5Upload
needs one); loading `libSceAppInstUtil.sprx` at runtime instead of link stubs (Orbit); a version check so restart
never starts an older saved copy (Orbit 1.8.2).
