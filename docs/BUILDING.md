# Building PS5-Tools

## Getting the code

```bash
git clone https://github.com/maxjivi05/PS5-Tools.git
```

```bash
cd PS5-Tools && git submodule update --init --recursive third_party upstream/ps5-payload-sdk
```

## The console payload

You need [ps5-payload-sdk](https://github.com/ps5-payload-dev/sdk) and clang/lld 18:

```bash
sudo apt-get install clang-18 lld-18 python3 zip
```

```bash
export PS5_PAYLOAD_SDK=/opt/ps5-payload-sdk
```

```bash
make dist
```

`dist/` then holds `ps5-tools.elf`, the websrv zip and `SHA256SUMS`. `make send PS5_HOST=<ip>` sends the ELF to a
console.

## Tests

The same code also builds for the desktop, with a folder standing in for the console's file system. That's what the
tests run against:

```bash
make test
```

This runs the C unit tests under AddressSanitizer, then end-to-end tests against local stand-ins for Google Drive,
GitHub and the ELF loader. `make check` checks the translations and the no-comments rule.

## The Android app

The app bundles the console payload, so build that first with `make homebrew`. You need JDK 17 and the Android SDK
and NDK.

```bash
cd android && ./gradlew :app:assembleRelease
```

## The Linux app

The Linux app is the `:desktop` module next to the Android app and compiles the same source files. It needs JDK 17, CMake,
a C compiler and, because both modules share one Gradle build, the Android SDK. This builds the payload and the AppImage
in `dist/`:

```bash
make linux-app
```

`tools/build_h264.sh` builds the H.264 decoder of FFmpeg from its release archive, as shared libraries under LGPL-2.1.
`tools/fetch.sh` checks the SHA-256 of every file it downloads. `cd android && ./gradlew :desktop:test` runs the unit tests,
and `tests/e2e_linux_app.py <AppImage>` starts the AppImage under Xvfb against local stand-ins for a console.

## The Windows app

It is the same `:desktop` module. The native library, the H.264 decoder and Python for Windows are prepared on Linux with
`tools/build_windows_native.sh`, which needs `gcc-mingw-w64-x86-64-posix`. The installer is then built on Windows with
`gradlew :desktop:packageMsi`. The **Windows app** workflow does both, installs the result and runs
`tests/e2e_windows_app.py`.

## Experimental builds

The **Build** workflow builds the payload, the websrv package and, when started by hand, the signed Android app and
the Linux app. Run it from
**Actions → Build → Run workflow** on the branch to test. It publishes no release. The files are kept as one build artifact,
and consoles with **Experimental builds** switched on for PS5-Tools take the newest one from any branch of this repository.
Builds from forks are ignored.

## Releases

The **Release** workflow builds the payload, the websrv package, the signed Android app, the Linux app and the Windows app, and publishes them as
release `v<VERSION>`. Run it from **Actions → Release → Run workflow**, or push a `v<VERSION>` tag. Untick
**Publish a GitHub release** to only get the files as a build artifact. The app is signed with the repository secrets
`ANDROID_KEYSTORE_BASE64`, `ANDROID_KEYSTORE_PASSWORD` and `ANDROID_KEY_ALIAS`.

## Where things are

```
web/            the web interface, built into the ELF
src/core        config, background jobs, JSON, tar, SHA-256, logging, translations
src/net         web server and HTTPS client (curl with Mbed TLS)
src/cloud       backup destinations: Google Drive, SMB, FTP, SFTP
src/features    saves, backups, payloads, autoload, games, home screen app
src/ingame      the module loaded into a game: HUD, menu and hooks (see INGAME.md)
src/platform    console-specific code and its desktop stand-ins
launcher/       the offline home screen launcher page
android/app     PS5-Tools Remote for Android
android/desktop PS5-Tools Remote for Linux and Windows
third_party/    libraries built into the payload
upstream/       reference copies of related PS5 projects, never built (see SOURCES.md)
```

Anything slow (uploads, downloads, sign-in, scans) runs as a background job, so the web server never waits on it. The
UI starts jobs and polls their progress.

A new backup destination implements `cloud_provider` from `src/cloud/cloud.h` and is registered in
`src/cloud/registry.c`.
