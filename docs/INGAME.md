# In-game menu and HUD

A small module that PS5-Tools loads into a PS5 game you enabled. It draws a HUD strip and a menu, can add generated pictures
(LSFG), and needs no per-game offsets. It is off by default: there is one global switch and one switch per game, both under **Games**.

It is for offline play. It changes a running game, has nothing that hides it, and must not be used online.

Everything here is checked on a PC only. The part marked "unproven" below has not run on a console yet.

## How it is loaded

The daemon waits for an enabled game to start and loads the module with the system's debugger calls, the way etaHEN's
11.00-13.60 port does it on running games. A game that has run for more than 20 seconds is left alone, because its picture
buffers are registered at the start.

1. Find one `eboot.bin` whose app record holds the title id. Remember its process number and start time. Both switches and
   the 20 seconds are checked again on every try. A sleep of the console in between ends the try for good.
2. Look up ten system functions in the game's own module list.
3. Read the data part of `eboot.bin` and look for 8-byte values equal to four of these functions: the import slots.
   One to four slots per function are accepted. None means that the game does it another way, or that another mod was
   there first.
4. Stop the game and pick a thread that was running the game's own code, not one inside a system call. If there is none,
   let the game go and try again half a second later, at most ten times. Suspend every other thread.
5. Have that thread call `getpid` once. Only a right answer leads to a write.
6. Map new memory with a page to spare on both sides of the code and unmap those pages. The protection of the code changes
   only when both gaps are really there, so it cannot reach memory of the game next to it. Run one instruction as a test.
7. Point the slots at the module, read them back and let the game go. The module starts switched off.
8. Save the session, then switch the module on. If saving fails, it stays off and saving is tried again every second.

Any failure restores the slots, unmaps the memory and gives a reason in the web interface. No code page of the game is
written. Nothing is put on the boot list. System processes are never opened. kstuff is not needed for any step.

### While the game is stopped

Registers are read, changed and put back on one thread, by its own number. Signals that arrive meanwhile are kept with the
thread they were for and sent again before the game goes on. The debugger's own trap never reaches the game. A step that
takes longer than a second is stopped, and its trace flag is cleared on that same thread before anything else happens.

Everything is bounded: one second per step, three seconds for the whole stop, ten seconds of tries to let the game go. If the
game dies, it is collected so that nothing is left behind. The log has the time of each stop and the longest one so far.
PS5-Tools waits for the game to be let go before it exits. It cannot do that if it crashes itself in that moment: the system
then ends the game.

### One lock for kernel access

The SDK reads and writes kernel memory through one pair of sockets without a lock, and swaps the rights of the whole
process for debugger calls. Every such call in PS5-Tools takes the same lock, for that call only and never while waiting. A
test reads the source and fails on a call without it. During a debugger call, other threads of PS5-Tools have the debugger's
rights too for some microseconds; that cannot be avoided from user space.

## What is hooked

| Function | Why |
| --- | --- |
| `sceAgcDcbSetFlip` | One call per picture, with the game's command buffer |
| `sceVideoOutRegisterBuffers2` | Address, size and format of the picture buffers |
| `scePadReadState`, `scePadRead` | Menu shortcut, and a neutral controller while the menu is open |

A game that flips with `sceVideoOutSubmitFlip`, or from another module than `eboot.bin`, is left alone. PS4 games are not
supported.

## How it draws

The flip is recorded before the GPU has made the picture, so drawing with the processor would be painted over. The module
instead adds a short compute pass to the game's command buffer in front of the flip: wait for the picture, blend the strip
and the menu, write a marker. The strip and the menu are drawn by the processor into the module's own memory, a few rows per
frame (at most 200,000 pixels), and the strip changes ten times a second.

Only the buffer the game is about to show is touched, so double and triple buffering need nothing special.

| Picture | Result |
| --- | --- |
| 8-bit RGBA or BGRA, tiled, 1280 × 720 to 3840 × 2160 | drawn |
| 10-bit HDR (PQ, BT.2020) | drawn, white at 203 nits |
| Compressed (DCC), another format, tiling or size | not drawn, with the reason and the format code |

It also stops for good when the marker does not move for 3 seconds, when the command buffer does not look as expected, or
when less than 64 MB of game memory would be left.

The pass is added only when it fits together with 256 words for the flip and what the game itself keeps free. Otherwise that
picture goes out without the HUD and is counted. After 60 such pictures in a row it stops. The module takes its memory when it
is first switched on, not before.

## Menu and controller

Holding the shortcut opens the menu. Short presses reach the game. While the menu is open the game gets a neutral
controller; after it closes, a button that is still held stays hidden until it is released. The menu opens only while
pictures are being drawn and closes by itself when they stop for half a second. It does not pause the game.

The game also sees the shortcut's buttons during the hold. Hiding them would delay every normal press of L3 or R3 until it is
clear that it is no hold, and a game that uses both together would break. Pick another shortcut if it gets in the way.

## Rest mode

A gap of more than a second between two flips closes the menu, resets the numbers and draws nothing for 120 pictures. The
daemon waits ten seconds after it notices the same gap. A clock that goes back by more than a millisecond counts as such a
gap, and every stored time starts again.

## Settings

The daemon owns `ingame.json`. The module holds a copy and a revision number. Each side writes its own block with a checksum,
so a half-written block is ignored. A change in the menu raises the revision, and the daemon saves it as that game's own
settings. A change in the web interface does the same the other way. The menu wins a tie.

Switching off makes the hooks pass everything through. The module itself leaves with the game. If PS5-Tools restarts, it finds
the loaded module again and does not load a second one.

If PS5-Tools is gone for ten seconds, the module draws nothing, closes the menu and gives the controller back to the game. It
carries on when PS5-Tools returns.

## Readings

| Reading | Source |
| --- | --- |
| Frame rate, frame time graph, 1% low | Time between the game's flips |
| CPU load | `sceKernelGetCpuUsage`, idle threads of the eight cores |
| CPU and SoC temperature | `sceKernelGetCpuTemperature`, `sceKernelGetSocSensorTemperature` |
| GPU clock | `sceKernelGetSocClock`, entry 20 |
| Power | `sceKernelGetSocPowerConsumption`, sum of eight lanes |
| Fan speed | `sceKernelGetCurrentFanDuty` |
| Free game memory | `sceKernelAvailableDirectMemorySize`, largest free block |

The console calls are the ones ps5-fgng uses. CPU clock, GPU load and total memory use have no proven source and are not
offered.

## Unproven until it runs on a console

- The whole loading chain without kstuff on firmware 13.20, and how many games keep their slots in `eboot.bin`
- The module's own shader, and whether an engine relies on compute state across a flip
- Free command buffer space and memory in a given game
- Whether the console's debugger calls take a thread number the way FreeBSD 11 does, and how long a game is stopped
- What a game with garbage collection does when its threads are stopped and it uses signals for that itself
- Whether the clock goes on, jumps or goes back over rest mode

## Test builds

For the first runs there are builds that stop early. They are for tests only; `make dist` refuses them.

| Build | What it does |
| --- | --- |
| `make homebrew INGAME_STAGE=attach` | Stops the game once, picks a thread, lets it go, logs the time |
| `make homebrew INGAME_STAGE=step` | The same, and one `getpid` in between; nothing is written to the game |
| `make homebrew INGAME_STAGE=hooks` | Loads the module with its hooks but never switches it on |
| `buffers`, `jump`, `copy`, `generate` | See Frame generation |
| `make homebrew` | Everything |

The first two then show "test build, passed" as the reason why the game was left alone.

## First test on a console

Use a game that does not save at its start, with a spare save. Stop at the first thing that cannot be explained and keep the
log.

1. Back up the saves. No other payload or mod is running. The console is offline, automatic rest mode is off, and the log is
   kept somewhere else than on the console.
2. Everything off, five minutes of play. Then only the global switch on, five minutes.
3. `attach` build, ten game starts. Look at the time of each stop, at the sound and at online or trophy messages.
4. `step` build, ten game starts.
5. `hooks` build, five minutes of play. Then close the game and watch that closing does not hang.
6. Full build with the strip only. Then the menu in a paused game. Then the settings from a phone.
7. Switch off while the menu is open. Restart PS5-Tools while the module is loaded. Stop PS5-Tools for a minute with the menu
   open: the controller must return to the game after ten seconds. Close the game while it loads, and switch off while it loads.
8. Start the game a second time. Then a game with garbage collection, such as a Unity game. Then two controllers.
9. 4K without HDR, then HDR.
10. Rest mode last: with the game closed, with everything off and the game open, with the strip on, and during loading.
11. Turn the console off with the game open.

## Frame generation

Off by default and set per game. It runs LSFG 3.1 Fast, 3.1 or 4 from a pack that was made from the user's own Lossless
Scaling file. Nothing of Lossless Scaling is part of PS5-Tools.

### Packs

| Path | Used for |
| --- | --- |
| `/data/ps5-tools/lossless/<width>x<height>-<model>.ngp`, model `3.1-fast`, `3.1` or `4` | that model at exactly that size |
| `/data/ps5-fg-ng/lsfg4.ngp` | the same, when its size fits. A pack does not name its model: two states count as LSFG 4, others as 3.1 |

PS5-Tools reads and checks the file, and writes it into the module's memory when the module asks for it. The game never opens a
file. The module checks it again. There is no scaling: a game that shows 3840 × 2160 needs a pack for that size, and one that shows
2560 × 1440 on a 4K output needs a pack for 2560 × 1440.

### Memory and buffers

Everything is taken once, at the game's first `sceVideoOutRegisterBuffers2`, all or nothing, with 64 MB left to the game and 24 MB to the menu.
The switch must be on before the game starts. The module's buffers go behind the game's in the same call. If the system refuses
that, the game's own call goes through unchanged.

A game with N buffers needs N sets of added pictures: when it draws again into a buffer, the added picture of N - 1 frames
ago may still be on the screen. On top come one clean copy of the last picture and the pack's work images.

| 3840 × 2160, three buffers, 50 % flow | One added picture |
| --- | --- |
| LSFG 3.1 Fast | about 156 MB |
| LSFG 3.1 | about 173 MB |
| LSFG 4 | about 182 MB |

Each further added picture costs another 96 MB there. With too little room the module takes fewer added pictures, then none.
1920 × 1080 needs about a quarter for the pictures.

### One frame

The game's command buffer gets four words: a call to a buffer of the module's own, in the form that the system's
`sceAgcDcbJump` writes. In there: wait for the picture, the LSFG passes, copy the clean picture, HUD and menu on every
picture that will be shown, marker. Then the flips of the added pictures and the game's own flip, last. Added flips carry the
game's own flip argument.

| Screen | Flips |
| --- | --- |
| Fixed 60 or 120 Hz | In the command buffer. `sceVideoOutSetFlipRate` holds each for an equal number of refreshes |
| VRR | The first in the command buffer, the others from a thread with `sceVideoOutSubmitFlip`, evenly spaced |

VRR is assumed when the output is set to 119.88 Hz but the refresh counter does not run at 120.

The game's rate is measured over 32 pictures and must be steady. Only whole multiples are used:

| Game | 60 Hz | 120 Hz | VRR |
| --- | --- | --- | --- |
| 30 fps | 60 | 60, 120 | 60, 90, 120 |
| 40 fps | - | 120 | 80, 120 |
| 45 fps | - | - | 90 |
| 60 fps | - | 120 | 120 |

The game's own flip rate cannot be read. When generation stops, the module sets the rate that fits the game's measured pace. If
the game was seen running faster before, it stops for about a second now and then to see whether the game could.

### When it stops

The game's flips go on without added pictures from the next picture on: switched off, unsteady rate, a pause of more than a
second, PS5-Tools gone for ten seconds, four frames waiting for the graphics chip, no room in the command buffer,
another picture size. When the marker does not move for 3 seconds, the whole module stops for good.

There is no detection of scene cuts: the one picture between two scenes is a mix of both.

### Unproven until it runs on a console

- The call into the module's own buffer. Three other projects wrote this packet by hand with other bits and had faults. The
  form used here matches what the system library writes, but a game whose own buffer is already called from another one may
  not allow one more level: the graphics chip would hang.
- Whether a game grants this much memory at registration, and whether it still has enough later
- Games that register a second set of buffers behind the first: the module's indexes are in the way and the game's call fails
- Games that read the index on the screen and use it for their own list
- Whether the refresh counter behaves as assumed with VRR, and the order of flips from the thread
- What a game does when its flip rate changes

It cannot work in games that flip with `sceVideoOutSubmitFlip` or from another module than `eboot.bin`, that use compressed
picture buffers, or that keep more than eight buffers.

### Test builds

Frame generation must be switched on for the game. Go on to the next build only when the one before ran for ten minutes.

| Build | What it does | What to look at |
| --- | --- | --- |
| `INGAME_STAGE=buffers` | Takes the memory and registers the buffers, nothing else | The log has `waiting` and the MB. The game must start, load and play as always |
| `INGAME_STAGE=jump` | Each picture calls a buffer that holds only a marker and the HUD | `frame generation on`; `the graphics chip did not answer` means that the call does not work |
| `INGAME_STAGE=copy` | Shows the module's own copy instead of the game's buffer | A normal picture with HUD, no flicker, no old pictures |
| `INGAME_STAGE=generate` | Runs LSFG but does not show the result | Frame rate against before: that is the cost |
| `make homebrew` | Everything, start with 2x and LSFG 3.1 Fast | `x2`, and shown twice the game's rate |

The first three need no pack.
