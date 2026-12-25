<p align="center">
  <img src="art/banner.png" alt="PS5-Tools" width="880">
</p>

<p align="center">
  <b>The all-in-one companion for a jailbroken PS5.</b><br>
  Back up your saves, keep your payloads current, manage files and play remotely, from the PS5 browser, your phone,
  your tablet or your computer.
</p>

<p align="center">
  <a href="https://github.com/maxjivi05/PS5-Tools/releases/latest"><img alt="Latest release" src="https://img.shields.io/github/v/release/maxjivi05/PS5-Tools?style=for-the-badge&color=2f6bff&label=release"></a>
  <a href="https://github.com/maxjivi05/PS5-Tools/releases"><img alt="Downloads" src="https://img.shields.io/github/downloads/maxjivi05/PS5-Tools/total?style=for-the-badge&color=1fae6b"></a>
  <a href="LICENSE"><img alt="Licence GPL-3.0" src="https://img.shields.io/github/license/maxjivi05/PS5-Tools?style=for-the-badge&color=8a5cf6"></a>
  <img alt="Works on PS5, Android, iPhone, iPad, Windows, macOS and Linux" src="https://img.shields.io/badge/works%20on-PS5%20%C2%B7%20Android%20%C2%B7%20iOS%20%C2%B7%20PC-ffb020?style=for-the-badge">
</p>

<p align="center">
  <a href="#-get-started">Get started</a> ·
  <a href="#-features">Features</a> ·
  <a href="#-install-guides">Install guides</a> ·
  <a href="#-firmware-support">Firmware support</a> ·
  <a href="#-experimental-builds">Experimental builds</a> ·
  <a href="#-screenshots">Screenshots</a> ·
  <a href="#-credits">Credits</a>
</p>

<p align="center">
  <img src="docs/media/1.3.0/hero.png" alt="PS5-Tools 1.3.0: disc drive repair, Windows app and frame generation in GTA VI" width="880">
</p>

---

## ✨ Features

- ☁️ **Save backups**: automatic backups to Google Drive, USB, SMB, FTP or SFTP, on a schedule or while you play.
  Restore any version with one tap.
- 🧩 **Payload manager**: kstuff, etaHEN, elfldr and more, straight from GitHub. Updates load properly, with rollback
  and an autoload list set up for you.
- 🏠 **Home screen app**: a PS5-Tools tile that jailbreaks offline after a restart, then starts PS5-Tools and your
  autoload list.
- 🎯 **Guided setup**: choose what you want to run and get the right kstuff and game mounter for your firmware, in the
  right order.
- 🚀 **Frame generation in games**: LSFG shows a 30 FPS game at 60 on a 60 Hz TV. It needs a file from your own copy of
  Lossless Scaling. [How it works and its limits](docs/INGAME.md).
- 📊 **HUD and in-game menu**: FPS, CPU load and temperatures while you play. Hold **L3 + R3** in a game to change
  everything. For offline play, on firmware below 14.00.
- 🔓 **One-tap jailbreak**: the Android, Linux and Windows apps wake a paired console, start the PS5-Tools tile and jailbreak it, on
  firmware 3.00 to 13.60.
- 💿 **Fix an unpaired disc drive**: gets a detachable drive that lost its pairing working again without internet, until the
  next full power-off. In the Linux and Windows apps (untested on Windows); not on Android or iOS.
  [Guide and video](guides/README.md#fix-an-unpaired-disc-drive-offline).
- 🎮 **Games**: see what's installed on every drive, with sizes and artwork, and uninstall what you don't need.
- 📦 **Install and move games**: install packages from your phone or computer, and move games to a folder on a Linux or
  Windows computer and back instead of downloading them again. Saves stay on the PS5.
- 🗂️ **Toolbox**: a file manager in the browser, plus FTP and SSH/SFTP servers you can turn on when you need them.
- 🔔 **Notifications you choose**: percent, size, speed and time left for downloads and transfers, on the PS5 and on your
  phone, with a switch for each type.
- 🩺 **Debug logs**: record what the console does, even up to a crash, and share it as one zip.
  [How to share your logs](docs/FEATURES.md#debug-logs).
- 🌍 **Remote access**: reach your console from anywhere over your own Tailscale network. No port forwarding, no
  Tailscale app on the PS5.
- 📱 **PS5-Tools Remote**: the Android app installs PS5-Tools in one tap and does Remote Play at home or away, with a
  real or on-screen controller.
- 🐧 **PS5-Tools Remote for Linux and Windows**: finds your consoles, installs and updates PS5-Tools, wakes a paired console and starts
  the one-tap jailbreak from your desktop.
- 🍎 **iPhone and iPad**: open PS5-Tools in Safari and add it to your home screen. It opens full screen, like an app.
- 🌐 **Made for every screen**: English, German, Spanish, French and Japanese, with controller navigation on the PS5
  and touch everywhere else.

The full list is in [docs/FEATURES.md](docs/FEATURES.md).

---

## 🚀 Get started

You need a jailbroken PS5 with an ELF loader on port 9021 (Relapse, Y2JB, Kraken or similar), or
[PS5 Payload Manager](https://github.com/itsPLK/ps5-payload-manager). Pick the device you have:

- 🤖 **Android**: install with one tap in the PS5-Tools Remote app, then use the app or any browser.
- 🍎 **iPhone / iPad**: upload it through PS5 Payload Manager in Safari, then use Safari, added to the home screen.
- 🐧 **Linux**: install with one click in the PS5-Tools Remote AppImage, then use any browser.
- 🪟 **Windows**: install with one click in PS5-Tools Remote for Windows, then use any browser.
- 💻 **macOS, or any computer without the app**: send the ELF or copy the websrv folder, then use any browser.
- 🎮 **PS5**: use the home screen tile or your autoload list, then the PS5 browser.

Downloads are on the [releases page](https://github.com/maxjivi05/PS5-Tools/releases/latest):

| File | What it is |
| --- | --- |
| `PS5-Tools-Remote-<version>.apk` | The Android app |
| `PS5-Tools-Remote-<version>-x86_64.AppImage` | The Linux app |
| `PS5-Tools-Remote-<version>-x64.msi` | The Windows app |
| `ps5-tools.elf` | The payload, for sending to port 9021 |
| `PS5-Tools-homebrew-<version>.zip` | A websrv app folder for `/data/homebrew/` |
| `SHA256SUMS` | Checksums for every file |

Once PS5-Tools runs, it lives at **`http://<console-ip>:8090`** on your network and at **`http://127.0.0.1:8090`** in
the PS5 browser. The console's IP address is under **Settings → Network → Connection Status → View Connection Status** on the PS5.

---

## 📖 Install guides

<details open>
<summary><b>🤖 Android</b></summary>

<br>

1. Download `PS5-Tools-Remote-<version>.apk` from the
   [releases page](https://github.com/maxjivi05/PS5-Tools/releases/latest) and install it. Allow installs from your
   browser if Android asks.
2. Connect your phone to the same Wi-Fi as the jailbroken PS5 and open the app.
3. The app scans your network and lists the console. Tap **Install**.

The app sends PS5-Tools to the console, keeps a copy in `/data/homebrew/PS5-Tools/` and adds it to your autoload list,
so it starts after every jailbreak. When the console runs an older version, the button says **Update**.

**One-tap jailbreak**: on firmware 3.00 to 13.60, a console that isn't jailbroken shows **Jailbreak** in the app. It needs a paired console (hold the console in the list, then **Set up wake &
Remote Play**) and the PS5-Tools tile, so run the jailbreak yourself the first time.

From then on, the app opens PS5-Tools, Orbit Store and payload web pages as tabs, and does Remote Play, at home or away
over Tailscale.

</details>

<details>
<summary><b>🐧 Linux</b></summary>

<br>

1. Download `PS5-Tools-Remote-<version>-x86_64.AppImage` from the
   [releases page](https://github.com/maxjivi05/PS5-Tools/releases/latest). It needs a 64-bit PC with glibc 2.35 or
   newer, for example Ubuntu 22.04.
2. Allow it to run and open it:

   ```bash
   chmod +x PS5-Tools-Remote-*-x86_64.AppImage && ./PS5-Tools-Remote-*-x86_64.AppImage
   ```

3. The app scans your network and lists the console. Choose **Install**. PS5-Tools then opens in your browser.

**One-tap jailbreak** works as in the Android app: while PS5-Tools
runs, open the console's menu (⋮) and choose **Set up wake & jailbreak** once. After that, the app shows **Jailbreak** when
the console isn't jailbroken.

Remote Play and Tailscale are in the Android app only. The commands for a terminal are in
[docs/INSTALL.md](docs/INSTALL.md#with-the-linux-app).

</details>

<details>
<summary><b>🪟 Windows</b></summary>

<br>

1. Download `PS5-Tools-Remote-<version>-x64.msi` from the
   [releases page](https://github.com/maxjivi05/PS5-Tools/releases/latest) and open it. It needs 64-bit Windows 10 or 11.
   The installer isn't signed, so Windows may warn about an unknown publisher.
2. Open **PS5-Tools Remote** from the Start menu. If Windows asks, allow it on your private network.
3. The app scans your network and lists the console. Choose **Install**. PS5-Tools then opens in your browser.

**One-tap jailbreak** and **Fix Disc Drive** work as in the Linux app.

</details>

<details>
<summary><b>🍎 iPhone and iPad</b></summary>

<br>

**Install it**

Safari can't send a payload to port 9021 the way a computer does, because browsers can't open that kind of
connection. Use one of these instead:

- **PS5 Payload Manager** (if your jailbreak starts it): download `ps5-tools.elf` from the
  [releases page](https://github.com/maxjivi05/PS5-Tools/releases/latest) to the Files app, open
  `http://<console-ip>:8084` in Safari, upload the file and launch it.
- **A terminal app** from the App Store that can send a file over the network, with the same command as on a Mac
  (see the computer guide below).
- **Another device**: the Android app or a computer, once.

After the first start, PS5-Tools adds itself to your autoload list, so it starts with every jailbreak.

**Open it**

1. Connect your iPhone or iPad to the same Wi-Fi as the PS5.
2. Open **Safari** and go to **`http://<console-ip>:8090`**, for example `http://192.168.1.50:8090`.

**Add it to your home screen**

1. In Safari, tap **Share**, then **Add to Home Screen**.
2. Tap **Add**. PS5-Tools gets its own icon and opens full screen, without Safari's bars.

**Use it away from home**

1. In PS5-Tools, open **Servers → Remote access**, turn it on and sign in with Tailscale.
2. Install [Tailscale](https://tailscale.com/download/ios) on your iPhone or iPad and sign in with the
   same account.
3. Open **`http://ps5-tools:8090`**. If you picked another device name in PS5-Tools, use that name instead.

Remote Play is in the Android app only. Everything else works in Safari.

</details>

<details>
<summary><b>💻 Any computer, without the app</b></summary>

<br>

**Send the payload**

Download `ps5-tools.elf`, then send it to the console's ELF loader on port 9021.

Windows (PowerShell):

```powershell
$c = New-Object Net.Sockets.TcpClient("<console-ip>", 9021)
$b = [IO.File]::ReadAllBytes("ps5-tools.elf"); $c.GetStream().Write($b, 0, $b.Length); $c.Close()
```

macOS (Terminal):

```bash
nc <console-ip> 9021 < ps5-tools.elf
```

Linux:

```bash
nc -q0 <console-ip> 9021 < ps5-tools.elf
```

**Or install it as a websrv app**

Unzip `PS5-Tools-homebrew-<version>.zip` and copy the `PS5-Tools/` folder to `/data/homebrew/` over FTP or USB. It
then appears in websrv, and opening it starts PS5-Tools.

**Open it**

Go to **`http://<console-ip>:8090`** in Chrome, Edge, Firefox or Safari and bookmark it. Away from home, install
[Tailscale](https://tailscale.com/download) on the computer, sign in with the same account and open
`http://ps5-tools:8090`.

</details>

<details>
<summary><b>🎮 On the PS5 itself</b></summary>

<br>

- Open **`http://127.0.0.1:8090`** in the PS5 browser and use it with the controller.
- **Payloads → Home screen app → Add** puts a PS5-Tools tile on the home screen under Media. After a restart, the tile
  opens PS5-Tools if it's running, starts it if the console is jailbroken, or runs the bundled jailbreak first if it
  isn't. No network or computer is needed.
- **Payloads → Relapse setup** writes an `autoload.txt`, so kstuff and PS5-Tools load after every jailbreak.

</details>

<details>
<summary><b>✅ First steps after installing</b></summary>

<br>

1. **Saves → Sign in with Google**: scan the QR code, enter the code and approve.
   [Setting up Google Drive](docs/GOOGLE_DRIVE.md) explains the client ID and secret.
2. Turn on **Automatic backup** and choose how often and how many versions to keep.
3. **Payloads → Check for updates**, then download kstuff. **Add source** adds anything else: paste its GitHub link.
4. **Payloads → Relapse setup**, or **Add PS5-Tools** if you already have an autoload list.
5. Optional: **Servers → Web interface → Require sign-in** asks for a password before anyone on your network can open
   PS5-Tools.

[docs/INSTALL.md](docs/INSTALL.md) has every detail.

</details>

---

## 🧭 Firmware support

| Firmware | Jailbreak in the home screen app | Status |
| --- | --- | --- |
| **3.00 – 13.60** | Relapse | Stable |
| **14.00** | Kraken | Experimental |
| **14.10** | Kraken, or TLG's chain | Experimental |
| **14.20, 14.22, 14.23, 14.40, 14.42** | ElNino | Experimental, not tested by us |

PS5-Tools itself starts on firmware up to 14.42 from an ELF loader you already have running. 14.20 and later are
untested: their addresses come from the official ps5-payload-sdk, no owner has reported on them yet, and there is no
kstuff for them, so FPKGs won't start. On 14.x, Kraken reports that some consoles end up in Safe
Mode after a power cut, where a reset erases all user data. **Back up your saves before trying a 14.x jailbreak**, turn
the console off from its menu, and avoid rest mode. If the jailbreak keeps failing on 14.x, try it from a guest profile:
one user reported that it worked there after days of failures.

On 14.20, 14.22, 14.23, 14.40 and 14.42 the home screen app uses [ElNino](https://github.com/BreadJS/elnino) (BreadJS, Ascend,
GK1899). **We have not run it on a console.** Some owners of the original report success, others that it fails again and
again and needs a restart each time. PS5-Tools bundles it for offline use and starts itself afterwards instead of
ElNino's Payload Manager.

---

## 🧪 Experimental builds

Test builds of the next version, made between releases. They can crash a game or the console, so back up your saves first.

**Get them on the PS5**

1. In PS5-Tools, sign in to GitHub under **Settings**.
2. Open **Payloads**, open the **PS5-Tools** card and turn on **Experimental builds**.
3. Choose **Update**, then restart PS5-Tools.

**Or download them**: sign in to GitHub, open the newest green run of the
[Build workflow](https://github.com/maxjivi05/PS5-Tools/actions/workflows/build.yml) and download the file under
**Artifacts**. It has the payload, the websrv package, the Android app and the Linux app. The Windows app
is in the artifacts of the **Windows app** workflow.

**Go back**: turn **Experimental builds** off, then pick the latest release under **Versions**.

---

## 📸 Screenshots

<p align="center">
  <img src="docs/media/1.3.0/gta-framegen.gif" alt="GTA VI with frame generation from 30 to 60 FPS" width="720">
  <br><b>Frame generation</b>: GTA VI runs at 30 FPS and is shown at 60
</p>

<p align="center">
  <img src="docs/media/1.3.0/disc-fix.gif" alt="Fix Disc Drive, step by step" width="720">
  <br><b>Fix Disc Drive</b> in the Linux and Windows apps
</p>

<p align="center">
  <img src="docs/media/readme/showcase.png" alt="PS5-Tools on a computer and on a phone" width="98%">
  <br><b>Everywhere</b>: the PS5 browser, your computer and your phone
</p>

<p align="center">
  <img src="docs/media/1.2.0/hud.png" alt="HUD with frame generation from 30 to 60 FPS" width="49%">
  <img src="docs/media/1.2.0/menu.png" alt="In-game menu" width="49%">
  <br><b>In a game</b>: frame generation from 30 to 60 FPS, the HUD and the menu
</p>

<p align="center">
  <img src="docs/media/1.2.0/jailbreak.png" alt="One-tap jailbreak in the Android app" width="98%">
  <br><b>One-tap jailbreak</b> in the Android app
</p>

<p align="center">
  <img src="docs/media/1.1.0/home.png" alt="Home" width="49%">
  <img src="docs/media/1.1.0/saves.png" alt="Saves" width="49%">
  <br><b>Home</b> and <b>Saves</b>: backups, payloads and the toolbox at a glance
</p>

<p align="center">
  <img src="docs/media/1.1.0/games.png" alt="Games" width="49%">
  <img src="docs/media/1.1.0/settings.png" alt="Settings" width="49%">
  <br><b>Games</b> and <b>Settings</b>: every drive, plus language, updates and sign-in
</p>

<p align="center">
  <img src="docs/media/1.1.0/home-phone.png" alt="Home on a phone" width="24%">
  <img src="docs/media/1.1.0/saves-phone.png" alt="Saves on a phone" width="24%">
  <img src="docs/media/1.1.0/home-tablet.png" alt="Home on a tablet" width="49%">
  <br><b>Phone</b> and <b>tablet</b>: Android, iPhone and iPad
</p>

<p align="center">
  <img src="docs/media/1.1.0/live-updates.gif" alt="Live updates" width="49%">
  <img src="docs/media/1.1.0/tablet-pages.gif" alt="Moving between pages on a tablet" width="49%">
</p>

---

## 📚 Documentation

- [Features](docs/FEATURES.md): everything PS5-Tools does
- [Guides](guides/README.md): step-by-step walkthroughs, like fixing an unpaired disc drive offline
- [Installing](docs/INSTALL.md): every install method in detail
- [Google Drive](docs/GOOGLE_DRIVE.md): setting up save backups
- [Building and testing](docs/BUILDING.md): building from source
- [Sources](docs/SOURCES.md): the PS5 projects PS5-Tools works with
- [Research notes](docs/RESEARCH.md): firmware, jailbreak and payload findings
- [Contributing](CONTRIBUTING.md) and [security](SECURITY.md): helping out and reporting issues
- [Privacy](docs/privacy.md) and [terms](docs/terms.md): how your data is handled

---

## 🙏 Credits

PS5-Tools stands on the work of the PS5 homebrew community. Special thanks to:

- **Jailbreaks**: [Relapse](https://github.com/ntfargo/Relapse-Exploit) (ntfargo, Sonic_Iso, ufm42),
  [Y2JB](https://github.com/Gezine/Y2JB) (Gezine), [Kraken](https://github.com/MotoSquid/PS5-Kraken-Jailbreak)
  (MotoSquid, Andrew-dll), [Kraken Mount](https://github.com/quer3q/kraken-mount) (quer3q), [TLG's Jailbreak](https://github.com/thelogicalgate/PS5-TLG-Jailbreak) (thelogicalgate) and [ElNino](https://github.com/BreadJS/elnino) (BreadJS, Ascend, GK1899)
- **Loaders and launchers**: [elfldr, websrv and the payload SDK](https://github.com/ps5-payload-dev) (ps5-payload-dev),
  [PS5 WebKit Remote Loader, Payload Manager and the autoloaders](https://github.com/itsPLK) (itsPLK), Wobkot and kexp
  (ufm42)
- **kstuff**: sleirsgoevy's original kstuff, [kstuff-lite](https://github.com/EchoStretch/kstuff-lite) (EchoStretch,
  drakmor), [kstuff-ng](https://github.com/EchoStretch/kstuff-ng) (EchoStretch, Drakmor, Pharaoh2k, ArkSama, Fuuko) and
  its [no-TF 14.x branch](https://github.com/mja00/kstuff-ng/tree/feat/14.00-no-tf) (mja00)
- **Package installs**: how the PS5's installer is called comes from [PS5Upload](https://github.com/phantomptr/ps5upload)
  (phantomptr)
- **Remote access and Remote Play**: [PS5Upload](https://github.com/phantomptr/ps5upload) (phantomptr),
  [chiaki-ng](https://github.com/streetpea/chiaki-ng), playactor, Tailscale and WireGuard
- **And** etaHEN, Orbit Store, Garlic Save Manager, PS5 Save UID Migrator, DroidDeck and the open-source libraries
  listed in full in [CREDITS.md](CREDITS.md)

---

## ☕ Support

If PS5-Tools saves you some time, you can [buy me a coffee through PayPal](https://paypal.me/MaxJividen).

## ⚖️ Licence

PS5-Tools is free software under the [GNU General Public License v3.0](LICENSE).

PS5-Tools isn't affiliated with or endorsed by Sony Interactive Entertainment. Only use it on consoles you own.
