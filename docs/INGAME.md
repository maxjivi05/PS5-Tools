# In-game menu and HUD

A small module that PS5-Tools loads into a PS5 game you enabled. It draws a HUD strip and a menu and needs no per-game
offsets. It is off by default: there is one global switch and one switch per game, both under **Games**.

It is for offline play. It changes a running game, has nothing that hides it, and must not be used online.

The loading part below is new and has not run on a console yet. What was measured on one is marked as such.

## How it is loaded

The way in follows ps5-fgng: a small piece of code in unused space of the game's program, called by the game itself through an
import that is changed while the game is stopped by a signal. No debugger call, no remote system call, no thread of the game is
moved. ps5-fgng has fixed addresses for one game. Here they come from the system's record of the game, for any game.

**1. Look**

- Find one `eboot.bin` whose app record holds the title id. Remember its process number and start time. A game that has run for
  more than 20 seconds is left alone.
- Stop the game for a moment and read its module list once: the addresses of the system functions, and the four sections of
  `eboot.bin`, which are code, constants, imports and data.
- Look for 8-byte values equal to the hooked functions: the import slots. The import section is searched first, the data
  section only when something is missing there, on every tenth try. One to four slots per function are accepted, and one of the
  two controller functions is enough. More than four slots, or none, is a reason to leave the game alone.

**2. Second stop: change one import**

- Send `SIGSTOP` and wait until the process record says stopped three times in a row, 1 ms apart. A game that was stopped
  already is not touched. The system gives no records of single threads on 13.20 (`ENOENT`), so the state of the process is all
  there is. Nothing depends on more: the code goes to a place where no thread can be, and an import changes in one 8-byte
  write from one valid function to another.
- Read the last 16 KB page of the code section and take the longest run of zeros in it. The code goes to the end of that run,
  64 bytes away from anything that is not zero. No room, or a page that cannot be read, is a reason to leave the game alone.
- Look for an address range where the game has nothing.
- Write the code (`ig_stub.c`, about 700 bytes, addresses filled in), read it back, then point the slots of
  `sceVideoOutRegisterBuffers2` at it. Let the game go.

**3. The game calls the import**

This runs on the game's own thread, when it registers its picture buffers:

- Take memory for the module from the system and map it at the chosen address. The address is a wish, not a demand: if the
  system gives another one, the memory goes back and the call goes on.
- Clear it, write a number that only this try knows, and wait in 1 ms steps: at most 300 steps for PS5-Tools to answer, at most
  700 in all.
- PS5-Tools finds the number, answers, and writes the module, its first settings and the addresses it needs. The game runs
  meanwhile.

**4. Third stop: let the module in**

- Check that the call is still waiting and that the system's map entry covers the module's code and nothing else. Only then make
  it executable. It stays readable and writable as well: the module's constants are in it, and this is what ps5-fgng does.
- Point all slots at the module, read them back, give the word, and let the game go. The waiting call goes on in the module.

The module starts switched off. The session is saved, then it is switched on. If saving fails, it stays off and saving is tried
again every second.

### When something goes wrong

| What | Result |
| --- | --- |
| A write or a check fails | All slots get their old value, the memory goes back, the reason is shown |
| PS5-Tools is gone while the game waits | The game waits 0.3 s, or 0.7 s if PS5-Tools had answered, then goes on without the module |
| PS5-Tools crashes while the game is stopped | A handler lets the game go first. After a kill, the next start of PS5-Tools does it |
| Several threads register at once | One gets the address, the others pass their call on |
| No buffers are registered within 30 seconds | The import is put back |
| The console sleeps | The game counts steps, not time. PS5-Tools puts the import back and leaves this start alone |
| Switched off, or PS5-Tools ends | The import is put back |

Two things can stay behind until the game closes: the 700 bytes of code, which nothing calls any more, because a thread could
still be in them; and the module's memory, if PS5-Tools went away or was too slow after it had answered.

The code passes every register on as it came, also those that are not arguments, and jumps to the real function. It cannot read
itself, so it holds no data: every address is part of an instruction. The build fails if that is not so.

A stop that has lasted 150 ms leads to no further change. The log has every stop with its time.

### Reading and writing

The system's debugger copy (`mdbg`) comes first. If it refuses, the SDK's way through the page tables is used in pieces of at
most 4 KB: for reads only while the game is stopped, for writes also into the running game, which ps5-fgng found necessary on
firmware 11.60. Before that, the game must be alive and the kernel's process record must be the current one. Every write is read
back. The log counts the pieces that took this way. PS5-Tools no longer takes a debugger's rights for itself; the SDK still does
for the time of one `mdbg` call.

### One lock for kernel access

The SDK reads and writes kernel memory through one pair of sockets without a lock, and swaps the rights of the whole
process for debugger calls. Every such call in PS5-Tools takes the same lock, for that call only and never while waiting. A
test reads the source and fails on a call without it. During such a call, other threads of PS5-Tools have the debugger's
rights too for some microseconds; that cannot be avoided from user space.

### Following the kernel's pointers

A wrong address in a kernel read can take the console down, so PS5-Tools has its own small reader (`ig_kernel.c`) for everything
about the game's process. The SDK's functions for it follow a list without a check and without an end.

- Every pointer must be in the kernel's half of the address space. Records must also be at a multiple of 8. If not, nothing is
  read and the try ends.
- Every list ends at a fixed number: 2048 processes, 512 modules, 4096 steps in the memory map. Tables have a size limit.
- The game's module list is read once for each start of a game, while the game is stopped: the sections and all functions in one
  go. If it fails, it is read again after half a second, at most ten times together with the other stops. Once it worked, it is
  never read again. The start of the list and every record used are looked at a second time.
- The process record is searched once for each stop and used only during it. Before and after, the process number, the start time
  and the name must be the same. The memory map and the page tables are read only while the game is stopped, except for a write
  into the running game that `mdbg` refused.
- The module's memory becomes executable only if one map entry covers exactly the module's code.

What this cannot rule out: a pointer in the right range to memory that the kernel has just given back. The list of processes is
the one list that others change while it is read. The SDK's `mdbg` calls read the record of PS5-Tools itself, whose address does
not change, and the sensors read the module list of PS5-Tools itself once.

### Measured on a console

PS5 Slim, firmware 13.20, 2026-12-21, with Split Fiction (Unreal) unless another game is named:

- Attaching and detaching a debugger within 1 ms during the first seconds freezes the game for good, every time. Its threads stay
  in `apr wait` or `req msg`: 18 instead of 59. `SIGSTOP`, 7 ms, `SIGCONT` at the same moment does no harm.
- At the title screen ten attaches do no harm, but the picture buffers are registered long before that.
- 1 thread at the start, 2 after 110 ms, 15 to 18 after 500 ms, 26 to 38 after 1.5 s, 52 after 2.7 s, 59 after 6.5 s. The splash
  screen goes away after about 4 s. All imports are found within the first second.
- The debugger's own copy call (`PT_IO`) cannot read program code.
- GTA VI has 74,736 KB from its import section to the end of its data and one slot per import. It has none for `scePadRead`.
- ps5-fgng got into GTA VI on this console without a debugger attach.

### The end of the code

The number at `+0xa8` of the module record looked like the length of the code, and is not. In GTA VI it is `0x8f664f6`, but the
code segment is `0x8f692dc` bytes long according to ps5-mvfg: 11,750 bytes of code come after it. In all three modules seen it is
6 more than a multiple of 16, as the first entry of the import jump table would be. It is not used.

What holds: a code section is its segment rounded up to 16 KB. So the end of the code is always in the last page, and the rest
of that page is zeros. Five decrypted system files, two of them programs, and the length known for GTA VI agree. The free space is measured
on the console each time, not derived. A game whose last page is almost full is left alone; by chance that is one in twenty.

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

- Whether the last code page can be read and written with the game stopped, and how often a game has no room there
- Whether the system follows the wish for an address when it maps the module's memory
- Whether a game has memory left for the module at that moment (it needs its size and 16 KB)
- Whether the import section of every engine can be written, and how many games keep their slots in `eboot.bin`
- That no thread is left running in the system during a stop. Only the change of the map entry, one byte, depends on it
- The module's own shader, and whether an engine relies on compute state across a flip
- Free command buffer space and memory in a given game
- What a game with garbage collection does when it is stopped
- Whether the clock goes on, jumps or goes back over rest mode

## Test builds

For the first runs there are builds that stop early. They are for tests only; `make dist` refuses them.

| Build | What it does |
| --- | --- |
| `make homebrew INGAME_STAGE=stop` | Reads the module list, finds the imports, stops the game twice; nothing is written |
| `make homebrew INGAME_STAGE=space` | The same, and looks at the free code space and addresses; nothing is written |
| `make homebrew INGAME_STAGE=pass` | The import points at the small code for ten seconds, which only passes calls on |
| `make homebrew INGAME_STAGE=meet` | The small code takes the memory at the game's call and gives it back |
| `make homebrew INGAME_STAGE=hooks` | Loads the module with its hooks but never switches it on |
| `make homebrew` | Everything |

The first four then show "test build, passed" as the reason why the game was left alone. Every test build also writes the game's
number of threads, state and memory to the log once a second for 40 seconds.

## First test on a console

Use a game that does not save at its start, with a spare save. Stop at the first thing that cannot be explained and keep the
log.

1. Back up the saves. No other payload or mod is running. The console is offline, automatic rest mode is off, and the log is
   kept somewhere else than on the console.
2. Everything off, five minutes of play. Then only the global switch on, five minutes.
3. `stop` build, three game starts, then `space`, `pass` and `meet`, three each. Look at the time of each stop, and whether the
   number of threads goes on growing as without PS5-Tools.
4. The same four with a second game.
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
