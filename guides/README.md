# Guides

Walkthroughs for the trickier things PS5-Tools can do.

## Fix an unpaired disc drive (offline)

When a PS5 no longer recognises its own disc drive, it normally wants to phone Sony's
pairing server to re-pair. If that server is unreachable, the drive stays unusable. The
**Disc Drive** page restores pairing entirely offline, over your Wi-Fi, in three guided
steps: enter (or confirm) the console's IP, put the PS5 on a static address, then power-cycle
it while the fix runs. It takes about a minute once the console boots.

The fix runs in memory, so it leaves nothing on the console and clears on a full power-off;
just run it again whenever you need it.

### Video walkthrough

https://github.com/maxjivi05/PS5-Tools/raw/main/guides/fix-disc-drive-tutorial.mp4

The clip above shows the whole flow and ends with a real console log from a live run
(firmware 13.20): the exploit completing, the bypass taking effect, and the disc mounting.

### What you need

- The PS5 and the computer running PS5-Tools on the same Wi-Fi.
- The console's firmware (the wizard detects it; 13.20 is confirmed working).
- Nothing else — no internet, no account, no cable.
