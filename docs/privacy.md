---
title: Privacy policy
permalink: /privacy
---

# Privacy policy

Last updated: 11 December 2026

PS5-Tools is free, open-source software. It runs on your own PS5 and your own phone. There is no PS5-Tools server, and
nothing you do in PS5-Tools is sent to the developer.

## What PS5-Tools accesses

**Google Drive.** When you sign in with Google, PS5-Tools asks only for the `drive.file` permission. That lets it see
and change only the files and folders it creates itself (your save backups, in a folder called `PS5 Saves`). It can't
see anything else in your Drive. It uses this access only to upload, list, download and delete your own save backups
when you tell it to or on the schedule you set.

**GitHub.** If you sign in with GitHub, the sign-in is used only to check for and download payload releases and test
builds from the sources you add.

**Tailscale.** If you turn on remote access, your console and phone join your own Tailscale network so you can reach
the console away from home.

## Where your data is kept

Sign-in tokens for Google, GitHub and Tailscale are stored only on your PS5, in a private folder. Your save backups go
only to the places you choose: your Google Drive, a USB drive, or your own SMB, FTP or SFTP server. The Android app
keeps its settings on your phone.

PS5-Tools has no analytics, no tracking, no advertising and no crash reporting. The developer never receives your
data, tokens or saves.

## Sharing

PS5-Tools doesn't sell, share or transfer your data to anyone. Data goes only to the services you sign in to (Google,
GitHub, Tailscale) and the backup locations you set up, so that the features you use can work.

PS5-Tools' use and transfer of information received from Google APIs adheres to the
[Google API Services User Data Policy](https://developers.google.com/terms/api-services-user-data-policy), including
the Limited Use requirements.

## Removing your data

Signing out in PS5-Tools deletes the stored token from your console. You can also remove PS5-Tools' access at any
time from your [Google account permissions](https://myaccount.google.com/permissions). Your backups stay in your Drive
until you delete them, from PS5-Tools or from Drive itself.

## Contact

Questions about this policy: open an issue at
[github.com/maxjivi05/PS5-Tools/issues](https://github.com/maxjivi05/PS5-Tools/issues).
