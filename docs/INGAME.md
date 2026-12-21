# In-game menu and HUD

A small module that PS5-Tools loads into a PS5 game you enabled. It draws a HUD strip and a menu and needs no per-game
offsets. It is off by default: there is one global switch and one switch per game, both under **Games**.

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

## Later: frame generation

The next stage is LSFG with adaptive targets. The hook already sees every flip and measures the game's own rate, the
picture buffers are known, and the GPU marker tells when a picture is done. These parts have to change first:

- **Command space.** The pass uses under 200 words of the game's buffer. LSFG needs about 22,000, more than a game often has
  free, so its passes need a buffer of their own that the game's buffer jumps to.
- **Flips.** The hook passes one flip on. Added pictures need buffers of their own, registered with the game's, and extra
  flips. Pictures at any phase and time need a present thread that calls `sceVideoOutSubmitFlip`; the module has no thread.
- **Memory.** 26 to 62 MB more, taken at buffer registration, beside the 64 MB left to the game.
- **Order.** The HUD has to go on after generation, on every picture shown, with both rates.

ps5-fgng shows 90 Hz only on a VRR screen, by spacing three flips 11.1 ms apart at 30 fps. On a fixed 120 Hz output a flip
lands on a multiple of 8.3 ms, so 90 is uneven there; 40, 60 and 120 divide evenly. On a fixed 60 Hz output 60 is the limit.
