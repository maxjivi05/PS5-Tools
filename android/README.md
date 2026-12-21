# PS5-Tools Remote (Android)

Opens the PS5-Tools web interface, and Orbit Store's when it runs, on a PS5 at home or from anywhere. Remote access uses the same small Tailscale client in C as PS5Upload ("tailnet", `third_party/ps5upload/tailnet`), built into the app. The Tailscale app is not needed.

## Build

Needs JDK 17, the Android SDK (platform 36, build-tools, CMake 3.22.1) and NDK 27.3.13750724, plus the submodules:

```sh
git submodule update --init --recursive third_party/ps5upload third_party/mbedtls third_party/zerofg
cd android
./gradlew --no-daemon assembleDebug
```

The APK is `app/build/outputs/apk/debug/app-debug.apk` (arm64-v8a and x86_64). CMake compiles tailnet, BearSSL, lwIP, Monocypher, Mbed TLS and ZeroFG straight from the submodules; nothing is copied. The NDK's `glslc` compiles the frame generation shaders. Unit tests: `./gradlew --no-daemon testDebugUnitTest`.

## LAN

Tap **Add by IP** and enter the console's address (`192.168.1.20`, or `192.168.1.20:8090` for another port). The app asks `GET /api/discover` and saves the console. Opening it loads `http://<ip>:<http_port>/`; the Orbit Store tab loads `http://<ip>:34177/`.

## Remote access

1. Turn on **Remote access**. The app starts its tailnet node (state in `files/tailnet`, never backed up) and a foreground service that keeps it running while the app is open.
2. On first use Tailscale issues a sign-in link; it opens in the browser. Sign in with the same Tailscale account (tailnet) the console uses. **Sign in with Tailscale** reopens the link.
3. Once connected, the app lists the tailnet's devices. For each online one it maps a local port to `<peer>:8090` and asks `/api/discover`; PS5-Tools consoles are tagged and can be opened. A console also learns its Tailscale address from `/api/discover` on the LAN.

When a console is opened, the app tries its LAN address first and uses the tailnet when that does not answer: it maps `127.0.0.1:<port>` to the console and loads `http://127.0.0.1:<port>/`. Orbit Store only accepts `127.0.0.1:34177`, so its mapping always uses local port 34177; if another app holds that port the tab shows an error.

The node pauses when the phone has no network and resumes (new control session, new paths) when a network comes back or changes. Turning remote access off stops the node and keeps the sign-in. **Sign out** stops it and deletes the keys in `files/tailnet`; the old machine stays listed in the Tailscale admin console until it is removed there.

## Frame generation

**Frame generation** in the Remote Play touch control editor is off by default and only listed on phones with Vulkan 1.3. When on, the decoder renders to an `AImageReader`, ZeroFG draws the frame between two real ones, and a FIFO swapchain on the same surface shows them on their own display refreshes: 60 to 120 on a 120 Hz screen, 30 to 60 on a 60 Hz one. Errors, severe heat or a GPU that is late for half of the frames send the video straight to the screen again. The `ps5t-framegen` log tag gives the reason.

## Licence

GPL-3.0. Credits for every bundled component are in the app under About.
