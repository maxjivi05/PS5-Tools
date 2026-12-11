# Google Drive setup

PS5-Tools signs in with Google's device flow for TVs and limited input devices. You need your own OAuth client once.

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
Google treats the secret of an installed-app client as non-confidential; it still should not be posted publicly.

Restoring works on the console and user account a save came from. PS5 save files are encrypted for that console and
account, so a backup from one console cannot be restored onto another.

To sign out, use **Saves → Sign out**. The token is revoked at Google and deleted from the console. Backups already in
Drive stay there.
