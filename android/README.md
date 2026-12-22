# PS5-Tools Remote (Android)

Opens the PS5-Tools web interface, and Orbit Store's when it runs, on a PS5 at home or from anywhere. Remote access uses the same small Tailscale client in C as PS5Upload ("tailnet", `third_party/ps5upload/tailnet`), built into the app. The Tailscale app is not needed.

## Build

Needs JDK 17, the Android SDK (platform 36, build-tools, CMake 3.22.1) and NDK 27.3.13750724, plus the submodules:

```sh
git submodule update --init --recursive third_party/ps5upload third_party/mbedtls
cd android
./gradlew --no-daemon assembleDebug
```

The APK is `app/build/outputs/apk/debug/app-debug.apk` (arm64-v8a and x86_64). CMake compiles tailnet, BearSSL, lwIP, Monocypher and Mbed TLS straight from the submodules; nothing is copied. The NDK's `glslc` compiles the frame generation shaders. Unit tests: `./gradlew --no-daemon testDebugUnitTest`.

## LAN

Tap **Add by IP** and enter the console's address (`192.168.1.20`, or `192.168.1.20:8090` for another port). The app asks `GET /api/discover` and saves the console. Opening it loads `http://<ip>:<http_port>/`; the Orbit Store tab loads `http://<ip>:34177/`.

## Remote access

1. Turn on **Remote access**. The app starts its tailnet node (state in `files/tailnet`, never backed up) and a foreground service that keeps it running while the app is open.
2. On first use Tailscale issues a sign-in link; it opens in the browser. Sign in with the same Tailscale account (tailnet) the console uses. **Sign in with Tailscale** reopens the link.
3. Once connected, the app lists the tailnet's devices. For each online one it maps a local port to `<peer>:8090` and asks `/api/discover`; PS5-Tools consoles are tagged and can be opened. A console also learns its Tailscale address from `/api/discover` on the LAN.

When a console is opened, the app tries its LAN address first and uses the tailnet when that does not answer: it maps `127.0.0.1:<port>` to the console and loads `http://127.0.0.1:<port>/`. Orbit Store only accepts `127.0.0.1:34177`, so its mapping always uses local port 34177; if another app holds that port the tab shows an error.

The node pauses when the phone has no network and resumes (new control session, new paths) when a network comes back or changes. Turning remote access off stops the node and keeps the sign-in. **Sign out** stops it and deletes the keys in `files/tailnet`; the old machine stays listed in the Tailscale admin console until it is removed there.

## One-tap jailbreak

**Jailbreak** shows for a console that answers discovery, awake or in rest mode, with neither port 8090 nor 9021 open. It runs by itself only on a paired console with firmware 3.00 to 13.60; the range is read at build time from `METHODS` in `tools/gen_launcher.py`, without the experimental methods. An unpaired console gets a short explanation, and firmware 14.00 and later is sent to the tile on the console.

`JailbreakRun` holds the steps, `ScreenMatch`, `Png` and `YuvPicture` the picture check. They and `Jailbreak`, `Power` and `NativeButton` use no Android code, so another JVM app can compile them. `ConsolePilot` does the network, video and controller work on Android:

1. In rest mode, wake the console and wait 20 seconds: one that was rested while jailbroken comes back by itself.
2. Open a silent 720p Remote Play stream into an `ImageReader`. If nobody is signed in, ask, send the rest command, wake the console and connect again.
3. Hold PS for the home screen, open the Media tab and move along the row until the selected tile looks like `art/icon0.png`.
4. Press Cross on it, wait for the launcher page with its icon and blue button, press Cross again and wait for port 8090 or 9021.

Cross is only pressed after `ScreenMatch` recognises the tile or the launcher page. The stream is closed at the end, on errors and on cancel. The steps and the picture check have unit tests. The whole run was tested from a cold start on a PS5 Slim with firmware 13.20.

## Frame generation

**Frame generation** in the Remote Play touch control editor offers a target: 60, 90 or 120 frames per second, plus other rates the screen has. It is off by default, only listed on phones with Vulkan 1.3, and needs the user's own Lossless Scaling file: `Lossless.dll` (LSFG 3.1, and LSFG 4 from version 3.3) or `lsfg-vk.dll` 3.3 (LSFG 4). **About > Lossless Scaling file** imports it, checks it as untrusted input and keeps only a private shader cache that is left out of backups. The app never keeps, bundles, logs or uploads the file; on a tap it sends it to a paired console on the same network through `PUT /api/lossless`.

LSFG 4 is used when its shaders are there and the GPU runs them, otherwise LSFG 3.1. The decoder renders to an `AImageReader`, the game's real rate is measured from the frames that differ, and every display slot gets the picture for its own time between two real frames. At most three frames are generated per real one; when the target is out of reach, the best even rate below it is shown, for example 45 of 90 at 20. Nothing is generated while the game meets the target. A GPU that is late gets fewer generated frames and is tried again later. Errors, severe heat or a GPU that is never in time send the video straight to the screen. The `ps5t-framegen` log tag gives the model and the reason.

`tools/lsfg` builds the file reader on a PC without Android.

## Licence

GPL-3.0. Credits for every bundled component are in the app under About.
