# Guides

Walkthroughs for the trickier things PS5-Tools can do.

## Fix an unpaired disc drive (offline)

When a PS5 loses the pairing with its detachable disc drive, it powers the drive off and asks to register it with Sony
online. The **Disc Drive** page gets the drive working again without internet, in three guided steps.

It doesn't write a new pairing to the console. It makes the running system accept the drive, in memory only, so
**a full power-off clears it** and you run the fix again after the next cold start.

### Where it runs

| Device | Disc Drive page |
| --- | --- |
| Linux desktop or laptop | Yes, with PS5-Tools built from source |
| Windows | Not yet |
| Android, iPhone, iPad | No. Phone apps can't send the raw network packets the fix needs |
| PS5 | No. The fix has to run from another device while the console starts |

The page isn't in the downloads yet, including the Linux AppImage. It appears only when PS5-Tools itself runs on the
computer, not when you open the console's address in a browser.

### What you need

- A Linux computer on the same network as the PS5, and its administrator password.
- `python3`, `nc` (netcat), `pkexec`, and the build tools: `git`, `make`, `cmake` and a C compiler.
- A PS5 with the detachable disc drive on firmware **13.20**. The page always uses 13.20 and doesn't detect the
  firmware. For another version, use the [command line tool](../tools/disc-fix/README.md) with `--firmware`. Only 13.20
  has been tested on a console.

No internet connection on the PS5 and no PSN account are needed.

### Start PS5-Tools on the computer

```bash
git clone https://github.com/maxjivi05/PS5-Tools.git
```

```bash
cd PS5-Tools && git submodule update --init --recursive third_party && make TARGET=host
```

```bash
PS5T_ROOT="$HOME/ps5-tools-pc" build/host/ps5-tools
```

Then open **`http://127.0.0.1:8090`** on the computer and choose **Disc Drive**.

### Steps

1. **Network.** With the PS5 on, enter its IP address and choose **Check**. On the PS5, set the connection to a manual IP
   with the values shown and leave DNS as it is. Tick the box and choose **Continue**.
2. **Run.** Power the PS5 off completely, choose **Start** and enter the computer's password if asked. Then turn the PS5
   on and leave it on the first screen.
3. **Finish.** When the page says it's done, dismiss the message on the PS5 with the controller and insert a disc.

If it fails, power the PS5 off completely and run it again.

### Video

[Watch the walkthrough](fix-disc-drive-tutorial.mp4). It shows each screen of the page and ends with a summary of the
log from a run on a real PS5 on firmware 13.20.
