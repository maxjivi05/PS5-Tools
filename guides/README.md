# Guides

Walkthroughs for the trickier things PS5-Tools can do.

## Fix an unpaired disc drive (offline)

When a PS5 loses the pairing with its detachable disc drive, it powers the drive off and asks to register it with Sony
online. **Fix Disc Drive** gets the drive working again without internet, in three guided steps.

It doesn't write a new pairing to the console. It makes the running system accept the drive, in memory only, so
**a full power-off clears it** and you run the fix again after the next cold start.

### Where it runs

| Device | Fix Disc Drive |
| --- | --- |
| Linux desktop or laptop | Yes, in the PS5-Tools Remote AppImage, 1.3.0 or newer |
| Windows desktop or laptop | Yes, in PS5-Tools Remote for Windows, 1.3.0 or newer |
| Android, iPhone, iPad | No. Phone apps can't send the raw network packets the fix needs |
| PS5 | No. The fix has to run from another device while the console starts |

### What you need

- A Linux or Windows computer on the same network as the PS5.
- Administrator rights on it. The app checks this first, and the computer asks when you choose **Start**.
- On Linux, `python3` and `pkexec`. Most desktop distributions include both.
- A PS5 with the detachable disc drive on firmware 7.00 to 13.20, or 13.60. Only **13.20** has been tested on a console.
  The app detects the firmware; if it can't, choose it from the list.

The repair has only been run on a console from Linux. **On Windows it is untested**: the app and its network code are tested
on Windows, but not a full repair.

No internet connection on the PS5 and no PSN account are needed.

### Open it

In the PS5-Tools Remote app, open the menu (⋮) and choose **Fix Disc Drive**. There is also a
[command line tool](../tools/disc-fix/README.md).

### Steps

![Fix Disc Drive, step by step](../docs/media/1.3.0/disc-fix.gif)

1. **Network.** With the PS5 on, enter its IP address and choose **Check**. On the PS5, set the connection to a manual IP
   with the values shown and leave DNS as it is. Tick the box and choose **Continue**.
2. **Run.** Power the PS5 off completely, choose **Start** and allow it when the computer asks. Then turn the PS5
   on and leave it on the first screen.
3. **Finish.** When the app says it's done, dismiss the message on the PS5 with the controller and insert a disc.

If it fails, power the PS5 off completely and run it again.

### Video

[Watch the walkthrough](fix-disc-drive-tutorial.mp4). It shows the same steps on the PS5-Tools web page and ends with a summary of the
log from a run on a real PS5 on firmware 13.20.
