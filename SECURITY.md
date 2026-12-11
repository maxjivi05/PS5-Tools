# Security

## Reporting a vulnerability

Please report security problems privately through GitHub's **Report a vulnerability** button on this repository
(Security tab). Do not open a public issue. You should get an answer within a week.

## What PS5-Tools stores and exposes

* **Google token.** After sign-in, a refresh token is stored in `/data/ps5-tools/secure/gdrive.json` (folder mode
  0700, file mode 0600). The web API never returns it. It grants access only to files PS5-Tools created in your Drive
  (`drive.file`). Anyone with file-system access to the console (FTP, other payloads) can read it, because a jailbroken
  console has no stronger protection to offer. Sign out in **Saves** to revoke it at Google and delete it.
* **Client secret.** The Google client secret is kept in `/data/ps5-tools/config.json` and is never returned by the
  API. Google considers secrets of installed-app clients non-confidential.
* **Web UI.** The UI listens on port 8090 on all interfaces so a phone can reach it. There is no password; keep the
  console on a trusted local network and never forward the port to the Internet. All state-changing requests require a
  custom `X-PS5T` header, which stops other websites from triggering actions through your browser.
* **Payload downloads.** Only https sources are accepted. Each download is hashed with SHA-256 and compared with
  GitHub's published digest when available. You decide which sources to trust.
* **Restore.** Archives are unpacked only into the save folders of the selected title. Absolute paths, `..`
  components, links and other file types are rejected.

## Supported versions

Only the latest release receives fixes.
