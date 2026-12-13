# Google Drive setup

There are two ways to sign in:

- **Any browser** (the PS5 itself, an iPhone, a PC or an Android phone): **Saves → Sign in with Google** shows a QR code
  and a short code. Scan it or open google.com/device on any phone or computer, enter the code and approve. This uses
  Google's device flow for TVs and limited input devices, so it needs a "TVs and Limited Input devices" OAuth client.
  Release builds include one when it is configured for the build; otherwise add your own once, as described below.
- **PS5-Tools Remote on Android**: one tap with the Google account already on the phone.

## Your own Google client

1. Open the [Google Cloud console](https://console.cloud.google.com/), create a project and enable the **Google Drive
   API** for it.
2. Configure the OAuth consent screen (External, add the scope `https://www.googleapis.com/auth/drive.file`), then
   set its publishing status to **In production**. Google does not need to verify the app for personal use. If the
   status stays on **Testing**, Google expires the sign-in after 7 days and backups stop until you sign in again.
3. Create credentials: **OAuth client ID** with application type **TVs and Limited Input devices**.
4. In PS5-Tools open **Settings**, paste the client ID and client secret, and save. Doing this from your phone's browser
   is easiest.
5. Open **Saves** and choose **Sign in with Google**. Scan the QR code with your phone (or open google.com/device),
   enter the code shown on the console and approve.

The `drive.file` scope only lets PS5-Tools see files and folders it created itself. Backups land in
`PS5 Saves/<user>/<title>/` in your Drive.

For self-built releases you can bake a client into the binary with
`make GDRIVE_CLIENT_ID=... GDRIVE_CLIENT_SECRET=...` or the repository secrets of the same names in GitHub Actions.
Baking in a "TVs and Limited Input devices" client is what lets every user sign in from a browser without a phone app.
Google treats the secret of an installed-app client as non-confidential; it still should not be posted publicly.

Restoring works on the console and user account a save came from. PS5 save files are encrypted for that console and
account, so a backup from one console cannot be restored onto another.

To sign out, use **Saves → Sign out**. The token is revoked at Google and deleted from the console. Backups already in
Drive stay there.
