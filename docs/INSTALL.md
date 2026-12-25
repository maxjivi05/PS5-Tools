# Installing PS5-Tools

You need a jailbroken PS5 with an ELF loader on port 9021 (Relapse, Y2JB or similar), or
[PS5 Payload Manager](https://github.com/itsPLK/ps5-payload-manager) running on port 8084.

## With the Android app

Install the PS5-Tools Remote APK from the [releases page](https://github.com/maxjivi05/PS5-Tools/releases), connect
your phone to the same Wi-Fi as the console and open the app. The first launch walks you through it: the app scans the
network, lists your console, and **Install** does the rest. You can run the scan again later from **On this network**.

What **Install** does:

1. Sends PS5-Tools to the ELF loader, or uploads and starts it through Payload Manager.
2. Copies it to `/data/homebrew/PS5-Tools/` so it also shows up in websrv.
3. Adds it to your autoload list so every jailbreak starts it. If your autoloader starts Payload Manager, it goes into
   Payload Manager's own list. Otherwise it goes into `ps5_autoloader/autoload.txt` on a USB drive if there is one, or
   `/data/ps5_autoloader/autoload.txt`. Lists kept for a single launcher (for example `ps5_autoloader_webkit`) get it
   too. Any list it changes is backed up first.

When the console runs an older version, the button says **Update** instead.

## With the Linux app

Download `PS5-Tools-Remote-<version>-x86_64.AppImage` from the
[releases page](https://github.com/maxjivi05/PS5-Tools/releases), make it executable and open it on a computer in the
same network as the console. **Install** and **Update** do the same as in the Android app, and a running console opens in
your browser. It needs glibc 2.35 or newer. If your system has no FUSE, start it with `--appimage-extract-and-run`.

To wake or jailbreak a console from the computer, pair it once: start PS5-Tools on it, open its menu (⋮) and choose
**Set up wake & jailbreak**. The pairing keys stay in `~/.config/ps5-tools-remote/settings.json`, which only your user can
read.

The same file works in a terminal:

| Option | What it does |
| --- | --- |
| `--scan` | Lists the consoles on this network |
| `--pair IP` | Pairs with a console that runs PS5-Tools |
| `--jailbreak IP` | Jailbreaks a paired console, then installs PS5-Tools if it didn't start by itself |
| `--wake IP` | Wakes a paired console |
| `--keys FILE` | With `--jailbreak` or `--wake`: uses the keys in a JSON file (`regist_key` and `rp_key`) |
| `--yes` | With `--jailbreak`: doesn't ask before the console goes to rest mode |

## With the Windows app

Download `PS5-Tools-Remote-<version>-x64.msi` from the [releases page](https://github.com/maxjivi05/PS5-Tools/releases)
and open it. It installs for your user and does the same as the Linux app. The pairing keys stay in
`%APPDATA%\PS5-Tools Remote\settings.json`. The app runs without administrator rights; only **Fix Disc Drive** asks for them,
and opens the Windows firewall for the console's requests while it runs.

## As a websrv app

Copy the `PS5-Tools/` folder from `PS5-Tools-homebrew-<version>.zip` to `/data/homebrew/` over FTP or USB. It then
appears in websrv, and opening it starts PS5-Tools.

## As a plain payload

Send `ps5-tools.elf` to the ELF loader:

```bash
nc -q0 <ps5-ip> 9021 < ps5-tools.elf
```

On macOS, leave out `-q0`. On Windows, use PowerShell:

```powershell
$c = New-Object Net.Sockets.TcpClient("<ps5-ip>", 9021)
$b = [IO.File]::ReadAllBytes("ps5-tools.elf"); $c.GetStream().Write($b, 0, $b.Length); $c.Close()
```

Then open `http://<ps5-ip>:8090` on your phone or computer, or `http://127.0.0.1:8090` in the PS5 browser.

## On an iPhone or iPad

Safari can't send a payload to port 9021, because browsers can't open that kind of connection. To start PS5-Tools the
first time, download `ps5-tools.elf` to the Files app, open PS5 Payload Manager at `http://<ps5-ip>:8084` in Safari,
upload the file and launch it. A terminal app that can send a file over the network, the Android app or a computer
works too. Then:

1. Join the same Wi-Fi as the PS5 and open `http://<ps5-ip>:8090` in Safari.
2. Tap **Share → Add to Home Screen → Add**. PS5-Tools gets its own icon and opens full screen.
3. To use it away from home, turn on **Servers → Remote access** in PS5-Tools, install
   [Tailscale](https://tailscale.com/download/ios) on the iPhone or iPad with the same account, and open
   `http://ps5-tools:8090` (or the device name you chose).

Remote Play needs the Android app; everything else works in Safari.

## Home screen app

**Payloads → Home screen app → Add** puts a PS5-Tools tile on the home screen under Media, the same way Payload
Manager adds its own. Adding it opens the console browser once so it can save a small launcher page for offline use.
The card says **Needs refresh** until that's done, and again after each PS5-Tools update.

After a restart, tapping the tile:

- opens PS5-Tools if it's already running;
- offers **Open** if the console is jailbroken but PS5-Tools isn't running;
- offers **Jailbreak** if the console isn't jailbroken yet. It runs a bundled Relapse jailbreak (firmware 3.00 to
  13.60) without any network, then starts PS5-Tools, which loads your `autoload.txt` the way the unified autoloader
  does. It skips anything already running and kernel payloads that were already sent this boot.

The launcher page is only served to the console itself, on `127.0.0.1:18190`. **Remove** takes the tile away.

## First steps

1. **Settings**: paste your Google client ID and secret. [How to get them](GOOGLE_DRIVE.md).
2. **Saves → Sign in with Google**: scan the QR code, enter the code and approve.
3. Turn on **Automatic backup** and pick how often and how many versions to keep.
4. **Payloads → Check for updates**, then download kstuff. **Add source** adds anything else: paste its GitHub link.
5. **Payloads → Relapse setup** makes kstuff and PS5-Tools load after every jailbreak. If you already have an
   autoload list, **Add PS5-Tools** only adds PS5-Tools to it.
