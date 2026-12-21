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
  <a href="#-screenshots">Screenshots</a> ·
  <a href="#-credits">Credits</a>
</p>

<p align="center">
  <img src="docs/media/readme/showcase.png" alt="PS5-Tools on a computer and on a phone" width="880">
</p>

---

## ✨ Features

<table>
  <tr>
    <td width="33%" valign="top">
      <h3>☁️ Save backups</h3>
      Automatic backups to Google Drive, USB, SMB, FTP or SFTP, on a schedule or while you play. Restore any version
      with one tap.
    </td>
    <td width="33%" valign="top">
      <h3>🧩 Payload manager</h3>
      kstuff, etaHEN, elfldr and more, straight from GitHub. Updates load properly, with rollback and an autoload list
      set up for you.
    </td>
    <td width="33%" valign="top">
      <h3>🏠 Home screen app</h3>
      A PS5-Tools tile that jailbreaks offline after a restart, then starts PS5-Tools and your autoload list.
    </td>
  </tr>
  <tr>
    <td valign="top">
      <h3>🎮 Games</h3>
      See what's installed on every drive, with sizes and artwork, and uninstall what you don't need.
    </td>
    <td valign="top">
      <h3>🗂️ Toolbox</h3>
      A file manager in the browser, plus FTP and SSH/SFTP servers you can turn on when you need them.
    </td>
    <td valign="top">
      <h3>🌍 Remote access</h3>
      Reach your console from anywhere over your own Tailscale network. No port forwarding, no Tailscale app on the PS5.
    </td>
  </tr>
  <tr>
    <td valign="top">
      <h3>📱 PS5-Tools Remote</h3>
      The Android app installs PS5-Tools in one tap and does Remote Play at home or away, with a real or on-screen
      controller.
    </td>
    <td valign="top">
      <h3>🍎 iPhone and iPad</h3>
      Open PS5-Tools in Safari and add it to your home screen. It opens full screen, like an app.
    </td>
    <td valign="top">
      <h3>🌐 Made for every screen</h3>
      English, German, Spanish, French and Japanese, with controller navigation on the PS5 and touch everywhere else.
    </td>
  </tr>
</table>

The full list is in [docs/FEATURES.md](docs/FEATURES.md).

---

## 🚀 Get started

You need a jailbroken PS5 with an ELF loader on port 9021 (Relapse, Y2JB, Kraken or similar), or
[PS5 Payload Manager](https://github.com/itsPLK/ps5-payload-manager). Pick the device you have:

| Device | Install PS5-Tools on the console | Use PS5-Tools |
| --- | --- | --- |
| 🤖 **Android** | One tap in the PS5-Tools Remote app | The app, or any browser |
| 🍎 **iPhone / iPad** | From a computer, an Android phone or the PS5 itself | Safari, added to the home screen |
| 💻 **Windows / macOS / Linux** | Send the ELF, or copy the websrv folder | Any browser |
| 🎮 **PS5** | The home screen tile, or your autoload list | The PS5 browser |

Downloads are on the [releases page](https://github.com/maxjivi05/PS5-Tools/releases/latest):

| File | What it is |
| --- | --- |
| `PS5-Tools-Remote-<version>.apk` | The Android app |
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

From then on, the app opens PS5-Tools, Orbit Store and payload web pages as tabs, and does Remote Play, at home or away
over Tailscale.

</details>

<details>
<summary><b>🍎 iPhone and iPad</b></summary>

<br>

iOS can't send a payload to the console, so PS5-Tools has to be started once from somewhere else: the Android app, a
computer (see below), or the PS5's own home screen tile. After that it starts with every jailbreak.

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
<summary><b>💻 Windows, macOS and Linux</b></summary>

<br>

**Send the payload**

Download `ps5-tools.elf`, then send it to the console's ELF loader on port 9021.

<table>
  <tr><th>Windows (PowerShell)</th></tr>
  <tr><td>

```powershell
$c = New-Object Net.Sockets.TcpClient("<console-ip>", 9021)
$b = [IO.File]::ReadAllBytes("ps5-tools.elf"); $c.GetStream().Write($b, 0, $b.Length); $c.Close()
```

  </td></tr>
  <tr><th>macOS (Terminal)</th></tr>
  <tr><td>

```bash
nc <console-ip> 9021 < ps5-tools.elf
```

  </td></tr>
  <tr><th>Linux</th></tr>
  <tr><td>

```bash
nc -q0 <console-ip> 9021 < ps5-tools.elf
```

  </td></tr>
</table>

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
3. **Payloads → Check for updates**, then download kstuff. **Add source** adds anything else.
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

PS5-Tools itself runs on any firmware with an ELF loader. On 14.x, Kraken reports that some consoles end up in Safe
Mode after a power cut, where a reset erases all user data. **Back up your saves before trying a 14.x jailbreak.**

---

## 📸 Screenshots

<table>
  <tr>
    <td width="50%"><img src="docs/media/1.1.0/home.png" alt="Home"></td>
    <td width="50%"><img src="docs/media/1.1.0/saves.png" alt="Saves"></td>
  </tr>
  <tr>
    <td align="center"><b>Home</b>: backups, payloads and the toolbox at a glance</td>
    <td align="center"><b>Saves</b>: schedules, versions and destinations</td>
  </tr>
  <tr>
    <td><img src="docs/media/1.1.0/games.png" alt="Games"></td>
    <td><img src="docs/media/1.1.0/settings.png" alt="Settings"></td>
  </tr>
  <tr>
    <td align="center"><b>Games</b>: every drive, with sizes and artwork</td>
    <td align="center"><b>Settings</b>: language, updates and sign-in</td>
  </tr>
</table>

<table>
  <tr>
    <td width="25%"><img src="docs/media/1.1.0/home-phone.png" alt="Home on a phone"></td>
    <td width="25%"><img src="docs/media/1.1.0/saves-phone.png" alt="Saves on a phone"></td>
    <td width="50%"><img src="docs/media/1.1.0/home-tablet.png" alt="Home on a tablet"></td>
  </tr>
  <tr>
    <td align="center" colspan="2"><b>Phone</b>: Android or iPhone</td>
    <td align="center"><b>Tablet</b>: Android tablet or iPad</td>
  </tr>
</table>

<p align="center">
  <img src="docs/media/1.1.0/live-updates.gif" alt="Live updates" width="430">
  <img src="docs/media/1.1.0/tablet-pages.gif" alt="Moving between pages on a tablet" width="430">
</p>

---

## 📚 Documentation

| | |
| --- | --- |
| [Features](docs/FEATURES.md) | Everything PS5-Tools does |
| [Installing](docs/INSTALL.md) | Every install method in detail |
| [Google Drive](docs/GOOGLE_DRIVE.md) | Setting up save backups |
| [Building and testing](docs/BUILDING.md) | Building from source |
| [Sources](docs/SOURCES.md) | The PS5 projects PS5-Tools works with |
| [Research notes](docs/RESEARCH.md) | Firmware, jailbreak and payload findings |
| [Contributing](CONTRIBUTING.md) · [Security](SECURITY.md) | Helping out and reporting issues |
| [Privacy](docs/privacy.md) · [Terms](docs/terms.md) | How your data is handled |

---

## 🙏 Credits

PS5-Tools stands on the work of the PS5 homebrew community. Special thanks to:

- **Jailbreaks**: [Relapse](https://github.com/ntfargo/Relapse-Exploit) (ntfargo, Sonic_Iso, ufm42),
  [Y2JB](https://github.com/Gezine/Y2JB) (Gezine), [Kraken](https://github.com/MotoSquid/PS5-Kraken-Jailbreak)
  (MotoSquid, Andrew-dll) and [TLG's Jailbreak](https://github.com/thelogicalgate/PS5-TLG-Jailbreak) (thelogicalgate)
- **Loaders and launchers**: [elfldr, websrv and the payload SDK](https://github.com/ps5-payload-dev) (ps5-payload-dev),
  [PS5 WebKit Remote Loader, Payload Manager and the autoloaders](https://github.com/itsPLK) (itsPLK), Wobkot and kexp
  (ufm42)
- **kstuff**: sleirsgoevy's original kstuff, [kstuff-lite](https://github.com/EchoStretch/kstuff-lite) (EchoStretch,
  drakmor), [kstuff-ng](https://github.com/EchoStretch/kstuff-ng) (EchoStretch, Drakmor, Pharaoh2k, ArkSama, Fuuko) and
  its [no-TF 14.x branch](https://github.com/mja00/kstuff-ng/tree/feat/14.00-no-tf) (mja00)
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
