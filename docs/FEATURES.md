# Features

## Save backups

- Sign in to Google Drive by scanning a QR code on the console. PS5-Tools only asks for access to the files it creates.
- Backups run on the console on a schedule you pick (every 5 minutes up to once a day). No PC or phone needs to be on.
  **Back up now** and **Restore** are one tap each.
- It backs up PS5 saves and PS4 saves for every user on the console, and only uploads saves that changed.
- A game that's running can still be backed up: once its save has sat untouched for 3 minutes, PS5-Tools copies it.
  If the save changes while it's being read, that copy is thrown away and tried again later. Turn off
  **Back up during play** if you'd rather wait until the game is closed.
- Backups are tar files in `PS5 Saves/<user>/<title>/` on your Drive. You choose how many versions to keep.
- Before a restore, PS5-Tools makes a local copy of the current save and puts it back if anything goes wrong.
- A backup made by another user, for example before the console was reset and the profile was recreated, restores
  after you confirm. Backups are listed under the profile name, so recreate the profile with the same name. For PS5
  saves, PS5-Tools changes the user ID in the save's `.sfo` files (`PARAMS`, offset 4) to the new user's ID. Game data
  and `ACCOUNT_ID` are left as they are. PS4 saves keep their `.sfo` inside the encrypted image, so they are restored
  unchanged.
- **Include homebrew apps** also backs up each app folder in `/data/homebrew` the same way, to
  `PS5 Saves/Homebrew apps/<folder>/`. Retail game dumps there are skipped. Restoring an app keeps the replaced folder
  in `/data/homebrew/.ps5t-safety/`.
- A save that doesn't fit on the console as a temporary copy is sent straight to the destination.
- **Recent backups** shows every upload, including the ones that failed and why.
- You can also back up to a USB drive, an SMB share, or an FTP or SFTP server, instead of or as well as Google Drive.
  Add them under **Saves → Backup destinations → Add destination** (also in Settings). For SMB, the server field takes
  `192.168.1.20`, `\\NAS\Backups\PS5` or `smb://nas/Backups/PS5`, and the user name can be `DOMAIN\user`. You don't need
  to sign in to Google to use the others. For a USB drive, leave the folder empty or enter one such as `PS5 backups`.
  `/mnt/usb0` or `/mnt/usb1/PS5 backups` picks a drive when several are plugged in. Google Drive is only used once you sign in to it, and each destination can be
  switched off on its own.

## Payloads

- Keeps kstuff, etaHEN and other payloads up to date. Each source follows its newest release, and you can pin or roll
  back to any older version.
- PS5-Tools updates itself automatically by default, including its home screen app and the copy in your autoload list,
  and restarts into the new version when nothing else is running.
- Sources can be GitHub releases, GitHub Actions test builds, or a plain download link. Test builds need a GitHub
  sign-in (QR code or a personal access token).
- Archives (zip, 7z, rar, tar and so on) are unpacked for you. A source can also drop files into a folder, for example
  the Y2JB autoloader's `download0.dat`.
- Every download shows its SHA-256, and it's checked against GitHub's digest when GitHub publishes one.
- A built-in catalog has the common community payloads (elfldr, websrv, ftpsrv, Payload Manager, ShadowMountPlus and
  more). Nothing is downloaded until you pick it.
- Each card shows whether the payload is running, its release notes, and what an update brings. Background services can
  be stopped from their card.
- **Relapse setup** writes an `autoload.txt` so kstuff and PS5-Tools load by themselves after every jailbreak. An
  existing file is backed up first.
- Each payload card has an **Autoload** switch that adds it to, or removes it from, the autoload list your console uses.
  Kernel payloads such as kstuff go first, and switching to another kstuff build swaps it in place.
- Updating a payload also updates the copy your autoload list loads. A running background service is stopped and started
  again on the new version straight away. A kernel payload such as kstuff can't be swapped while it is loaded, so the
  app asks you to restart the console, and keeps asking until you do.
- A kernel payload update that hasn't stayed up for 5 minutes on this console isn't put on the autoload list by itself.
  The list keeps the previous version and the card says so. Load the update by hand once and it takes over after 5
  minutes, or choose **Use the update now** and confirm.
- **Keep console awake** (Settings) stops rest mode during transfers by default. Choose **Always** to never let the
  console sleep, or **Off**.

### Guided setup

- On the Payloads page (and on Home while nothing is set up) you choose what you want to run: installed homebrew apps and
  FPKGs, game folders, disc images and backports, or just PS5-Tools. It lists what will be installed for your firmware,
  downloads it, and puts it on the autoload list in the right order. If a download fails, no list or setting changes.
- The kstuff it picks:

  | Firmware | kstuff | Autoload |
  | --- | --- | --- |
  | up to 11.60 | kstuff-lite | on |
  | 12.00 to 13.60 | Kstuff NG, not proven stable yet | off, load it by hand |
  | 14.00 and 14.10 | Kstuff NG no-TF test build | off, not selected |
  | 14.20 and later, or anything else | none, so FPKGs won't start | |

  On 12.00 to 13.60 a kstuff-lite dr or Kstuff NG p2k that is already on your autoload list is kept. Neither is proven
  stable there yet, and neither is recommended.

- On 14.00 and later it sets up Kraken Mount. ShadowMountPlus registers games through ShellCore addresses, and it only
  knows those of 14.00 to 14.42 since 1.7beta13. With that version or a newer one installed, guided setup keeps
  ShadowMountPlus on 14.x; an older one finds games there but can't add them to the home screen. 1.7beta13 is a
  pre-release: open the version list of ShadowMountPlus on the Payloads page to install it. We haven't tested it on 14.x.
  Game folders with Kraken Mount are not proven on 14.x yet. The two can't run together, so guided setup offers to stop
  the other one. Kraken Mount's page is on port 8097 without a login; its own setting `web_ui = "loopback"` limits it to
  the console. PS5-Tools never passes that page on over Tailscale.
- PS5-Tools stops Kraken Mount through its own shutdown request, so it can unmount first. It refuses while a game runs.
- The 14.x kstuff is mja00's own build of their open source branch, still a test build: some games start, some don't, and
  some freeze the console. See [KSTUFF-14X.md](KSTUFF-14X.md).
- ShadowMountPlus loads 3 seconds before kstuff, the order its author documents. It waits for kstuff by itself, and it
  has to be there first to stop kstuff-lite from mounting the same folders.
- It finds a second kstuff on the autoload list, and BackPork next to ShadowMountPlus, and offers to fix both. The list
  Payload Manager keeps for itself isn't checked for these.
- The same card then shows what is ready and what is missing.
- ShadowMountPlus has a web page on port 10101 without a login that can delete games. Guided setup can limit it to the
  console (`bind_address = 127.0.0.1` in `/data/shadowmount/config.ini`). That is on for new installs and only an offer
  when you already have a settings file; the rest of the file is kept and a backup is made. The page then opens from
  PS5-Tools on port 10102, behind the PS5-Tools password. Without a password this protects nothing on your own network;
  guided setup says so and lets you set one. Uploading packages from the browser may not work there, because
  ShadowMountPlus uses a separate connection for it.

### Crash guard

- Before a kernel payload is loaded, PS5-Tools writes down which one. If the console restarts within 5 minutes without
  shutting down or entering rest mode, that exact version is taken off every autoload list, with a backup, and a notice
  offers to put it back. The file stays, and a newer version counts as new.
- A kernel payload that hasn't stayed up for 5 minutes on this console asks before it goes on the autoload list. Lists
  you already have keep working.
- Unplugging the console or holding the power button within those 5 minutes looks the same as a crash. So does a crash
  caused by something else. Use **Put back** in that case.
- An autoloader outside PS5-Tools can load kstuff before PS5-Tools runs. If the console goes down before that, there is
  only the console's own log to go by, and a failed jailbreak looks the same. PS5-Tools then asks instead of changing
  the list.

## Games

- Lists installed PS5 and PS4 games on internal storage, M.2 and USB, with sizes and free space per drive.
- **Install a package** sends PS4 and PS5 packages from the phone or computer you have the page open on straight into the
  PS5's own installer. Nothing is stored on the console first. Tested with a PS4 package on 13.20 at about 29 MB/s on
  Wi-Fi; PS5 packages are not tested on a console yet.
- **Move to computer** copies a game into a folder you choose under **Game folders** in the Linux or Windows app, and
  **Install** brings it back. The console copy is deleted only after every file on the computer has been checked, and
  saves stay on the console. Tested from Linux on 13.20 with a PS5 game in a homebrew folder; Windows is not tested yet.
- A game in a homebrew folder needs ShadowMountPlus and kstuff running before its tile comes back.
- Uninstalls through the console's own installer. A running game can't be removed.
- **Frame generation** on a supported game downloads and starts the open-source mod made for it. Each mod works with one
  game at one exact version, so there is no mode that covers every game:

  | Mod | Game | Version | Consoles |
  | --- | --- | --- | --- |
  | [FGNG + LSFG 4.0](https://github.com/Swordpdf/ps5-fgng/blob/lsfg4/docs/LSFG4.md) | Grand Theft Auto VI (PPSA38500) | 01.002.001 | PS5, PS5 Pro |
  | [FGNG](https://github.com/Swordpdf/ps5-fgng) | Grand Theft Auto VI (PPSA38500) | 01.002.001 | PS5, PS5 Pro |
  | [PBZ-FG](https://github.com/newHeath/pbz-fg) | Phantom Blade Zero (PPSA34579) | 01.304.642 | PS5 |

  Before a mod starts, PS5-Tools checks that the game is installed at that version and closed, that the mod supports
  the console, and that no other known frame generation mod is running. If something doesn't fit, it says what and
  doesn't start the mod. Whether the game can read `/data` only shows while the game runs, and is reported as unknown
  until then. Nothing is downloaded or added to autoload unless you choose it.
- **Lossless Scaling file** on the Games page imports files from your own copy of Lossless Scaling. PS5-Tools ships and
  downloads none of them. Import from a PC or phone, or open the file in Files on the console and choose **Import for
  frame generation**:
  - `Lossless.dll` and `lsfg-vk.dll` (up to 64 MB each) are recognised by their content, checked and stored in
    `/data/ps5-tools/lossless`. After the import PS5-Tools converts the file on the console and stores the pack FGNG's
    LSFG build loads as `/data/ps5-fg-ng/lsfg4.ngp`, for 3840x2160 output. The default is LSFG 3.1 (fast) at 50 % flow
    scale. **Model** and **Flow scale** on the card change it later. LSFG 4 needs `lsfg-vk.dll`.
  - The conversion runs in a separate program, [lsfg-convert](https://github.com/maxjivi05/lsfg-convert) (13 MB). It is
    downloaded on the first conversion only, runs only if its SHA-256 is the one PS5-Tools knows, and exits when it is
    done. Without a network, copy that exact `lsfg-convert.elf` to `/data/ps5-tools/`. Removing the files removes it too.
  - `lsfg4.ngp` can still be imported directly if you made one on a PC, for example with
    [FGNG's kit](https://github.com/Swordpdf/ps5-fgng/blob/lsfg4/docs/LSFG4.md). An import doesn't replace it.

  These files can be replaced or removed, but not opened, downloaded, copied or archived through the website, FTP or
  SSH. For the same reason the folder `/data/ps5-fg-ng` can't be copied, archived or deleted as a whole.
- An optional HUD strip and in-game menu for PS5 games (hold **L3 + R3**), off by default and switched on per game. For
  offline play only. The HUD has run in six games on one PS5 Slim (13.20). The menu can also switch on frame generation
  (LSFG) for games below 60 frames per second, proven in Peppa Pig and GTA VI (01.002.001). It needs your own Lossless Scaling
  file. It stays off on firmware 14.00 and later. See [INGAME.md](INGAME.md).

## Toolbox

- File manager: browse every drive, upload and download (resumable), copy, move, rename, delete, edit text files, unpack
  and create archives, and send an ELF straight to the loader.
- System folders such as `/system` and `/preinst` are read-only everywhere in PS5-Tools, and device files are never
  opened. See [stability notes](RESEARCH.md#6-stability).
- FTP server on port 2121 and SSH/SFTP with a shell on port 2222, both behind a username and password you set.
- Optional password for the web interface itself.

## Home screen app

A PS5-Tools tile under Media that works after a restart, even before you've jailbroken. See
[Home screen app](INSTALL.md#home-screen-app).

- On firmware 3.00 to 13.60 it jailbreaks with Relapse. On 14.00 and 14.10 it uses the Kraken chain, and on 14.10 you
  can also pick TLG's chain. On 14.20, 14.22, 14.23, 14.40 and 14.42 it uses ElNino, which we have not run on a console. All
  14.x chains are experimental: Kraken reports that some 14.x consoles end up in Safe Mode after a power cut, and a
  reset there erases all user data. Back up your saves first.
- **Kstuff NG no-TF** is a kstuff test build for 14.00 and 14.10. Some fake packages start with it, others don't yet.

## Remote access

- Reach the console from anywhere over your own Tailscale network. There's no Tailscale app on the PS5: turn it on in
  **Servers**, scan the code and sign in.
- Only the web interface, SSH (if on), Remote Play, Orbit Store and the web pages of running payloads are reachable.

## PS5-Tools Remote (Android)

- Finds consoles on your Wi-Fi and installs PS5-Tools with one tap.
- Opens PS5-Tools, Orbit Store and payload web pages as tabs, at home or away over Tailscale. If the console can't be
  reached, the app says why and offers the fix.
- Remote Play at home or away over Tailscale, with an on-screen DualSense-style controller or a real one. Pairing happens once on the same Wi-Fi.
  Optional frame generation on phones with Vulkan 1.3, off by default and not proven on a real phone yet.
- Notifications show downloads, installs, game moves, file copies and save backups with percent, size, speed and time
  left, and a Remote Play session while it's connected. **About** has a switch for each type.
- Puts a paired console into rest mode at home, and wakes it again.
- **Jailbreak** in one tap on firmware 3.00 to 13.60, for a paired console with the PS5-Tools tile. The app connects with
  Remote Play, finds the tile, starts the jailbreak and then installs or opens PS5-Tools. If nobody is signed in on the
  console, it asks first, then puts it into rest mode and wakes it.
- On firmware 14.00 and later the app never starts the jailbreak. Use the tile on the console.

## Pop-ups on the PS5

- Installs, game moves and long file copies show percent, size, speed and time left at the start and at every quarter,
  then the result with the average speed.
- **Settings** has a switch for each type: installs and transfers, save backups, payloads, Remote Play, and PS5-Tools and
  accounts.

## Debug logs

For when something goes wrong and you want help.

1. Turn on **Settings > Debug logs > Record debug logs** and make the problem happen again.
2. Choose **Share logs**. The Android app opens the share sheet and a browser downloads a zip. On the PS5 itself you get
   a QR code that opens the page on your phone.
3. Attach the zip to a [bug report](https://github.com/maxjivi05/PS5-Tools/issues/new?template=bug_report.yml).

- The log is saved to the console's drive several times a second, so it's still there after a crash. It has PS5-Tools'
  own log, the PS5's kernel log, the running game and the temperatures.
- The console keeps the last 5 recordings, at most about 8 MB each. Older ones are deleted by themselves.
- The zip leaves out email addresses, sign-in keys, public IP addresses and user names. Game names stay in. Look through
  the files before you post them.
- Recording is off until you turn it on. Nothing is sent anywhere by itself.

## Everywhere

- Works with the controller in the PS5 browser: D-pad or left stick to move, Cross to select, Circle to go back, L1 and
  R1 to switch tabs.
- Works on phones and tablets on the same network.
- English, Deutsch, Español, Français and 日本語.
