# Wing Commander IV: The Price of Freedom

## 1. The brief

The user, 2026-12-03: "Wing Commander III multiplayer works. I need Wing Commander IV multiplayer to work. it has all
the same requirements as wing commander III and hopefully the engine is similar."  And, on the design: "hopefully we can
reuse the exact wc3 code with configurable tables rather than having two copies of the logic ... using the same code
with configurable tables seems ideal unless we notice massive bifurcation".

## 2. The install

GOG's `setup_wing_commandertm_4_the_price_of_freedom_3.0.1_(41433).exe` with `-1.bin` and `-2.bin` (6.9 GB) is the
1997 **DVD edition for Windows 95**, not the DOS game: `wc4dvd.exe` (a Win32 program, MSVC, base 0x400000, no
relocations), `XanLib.dll` (Origin's Xan movie and wave player), `mpeg2.dll` and `dxmci.dll` (the movies through
DirectShow), `dwrap.dll` (GOG's DirectDraw on OpenGL), the TRE files (GAMEFLOW, MISSIONS, OBJECTS, MOVIESn, SPECIALn,
MUSICn, LANGUAGE, INSTALL, WC4MISC: about 600 MB) and `vob\` with 278 DVD VOBs (6.5 GB: MPEG-2 704x480, AC-3 5.1).

Natively: `scripts/wc4run.sh` (the game folder `../wc4game/c` beside the tree: GOG's files, `COPY=1` a folder of
links per run, since the game writes WC4.CFG and its saves there and a leftover autosave makes it start at the Duty
Roster).

## 3. The Win32 layer (src/w32)

DOSBox runs DOS programs; this one is Windows'.  `W32.COM <program.exe>` (a program on Z:) runs it in DOSBox's own CPU:

- **Loading** (w32_core.cpp): the PE file and the DLLs it brings (XanLib, relocated) read from the drive into memory
  above the first megabyte (memsize 63), the CPU put in flat 32-bit protected mode (one code and one data descriptor,
  base 0, paging off: an address is the memory's own; FS each thread's TEB), the DLLs' entries then the program's run.
- **Windows' functions**: every import is a 16-byte thunk (a DOSBox callback, then `ret N`; a continuation callback
  after it for a function that calls back into the program, e.g. CreateWindowEx's WM_CREATE) and a handler of ours:
  KERNEL32 (files on DOSBox's drives, memory, threads, critical sections, the clock), USER32 (one message queue,
  windows, timers, the keyboard and mouse from DOSBox's own), GDI32 (text, fills and DIBs drawn on a 640x480 picture),
  ADVAPI32 (a registry of our own), WINMM (wave output, the joystick), DirectDraw (w32_ddraw.cpp), DirectSound
  (w32_dsound.cpp) and mpeg2.dll's MPEG player (w32_mpeg.cpp).  An import with no handler stops the program with
  its name in the log.
- **Threads** are the layer's own: a context (registers, flags, the FPU, FS) switched when one sleeps, waits for a
  message or a critical section, or has run 4 ms; idle, the CPU halts (`hlt`) and the emulator's own periodic work is
  still run every 10 ms.  A thread that reads the clock 40 times in a row with nothing between (WC4's frame limiter:
  QueryPerformanceCounter in a loop to hold 24 frames a second) sleeps a millisecond instead.  Asynchronous calls
  (a wave buffer done) run on the layer's callback thread.
- **The screen**: DirectDraw's surfaces are emulated memory; the primary one is shown by copying it into the emulated
  S3's memory in the VESA mode of its size (8 bits: the palette through the DAC's ports; 16 bits); GDI's picture (the
  movies, their choices, FlipToGDISurface's screens) in 640x480x32.
- **Sound**: DirectSound's buffers (WC4 loads dsound.dll itself: the fake module's DirectSoundCreate) mixed into one
  mixer channel at their rates, volumes and pans; waveOut too.
- **Movies**: the VOB read pack by pack, the video decoded by libmpeg2 (src/libs/mpeg2) into the window's picture at
  the game's rectangles, the AC-3 by liba52 (src/libs/a52, down to stereo, 48 kHz); a frame shown on the emulated
  clock, a message posted each (the game's movie loop waits in GetMessage); Esc or Space skips it.
- **Aids**: W32LOG=1 (calls), W32STAT=1 (threads and their return addresses, the most called functions, every 5 s),
  W32FPS=1 (flips a second), W32QPC=1 (who reads the clock), W32WATCH=<address>[:<bytes>] (who writes there, with the
  call stack); the key script's `!shot` writes the primary surface (or GDI's picture), `!frame` what the window shows.

## 4. The game

- The gameflow is WC3's bytecode machine: execute(index, count) at 0x419490 (cdecl), the code at 0x4BD878 (0x1200
  dwords), the flags at 0x4BD478 (0x100), the registers at 0x4C2418 (0x60), the operand evaluator 0x4192E0, the
  statements' table at 0x41B2CC (0xFACE0000 + n).
- Flight: a ship is a C++ object (the ship class's vtable 0x4AF070 at +0, its name at +4, 8 bytes: PLAYERA1, a1maniac,
  genpir1 in the simulator), position +0x28 (WC3's units: 240 a second at 1 kps), orientation +0x34 (3 x 3 8.8), a
  velocity vector at +0x58; components +0xD0 the brain (the player's vtable 0x4AE338, the AI's 0x4AD978), +0xD4 the
  flight model (its +0x3C the speed, 24.8 kps), +0xD8, +0xDC, +0xE0.  The player's ship: [0x4BD1AC].  A ship's update
  is the class's method 2, 0x467120 (thiscall: ECX the ship, ESI after its prologue); the brain's think is called at
  0x467786 (0x46777E..0x467788), the flight model at 0x4678D8 (its return 0x4678DB: the ship moved).
- The frame: the main loop 0x401A90, the limiter's spin 0x47865C (QueryPerformanceCounter's wrapper 0x4784A0; the
  frame's least time at 0x4C4D48, QPF / 24).
- The window procedure 0x4893E0: WM_SETFOCUS / WM_ACTIVATEAPP make the game active ([0x4B7784]); inactive, its
  message pump (0x489260) waits in GetMessage.
- The movies are `c:\vob\sc_NNNNx.vob` through MPEG::openMovie/playMovie; a choice after one is two lines drawn with
  DrawText on the window (format 0x121, the rectangle 0..704 wide): Up/Down pick, Enter says it.

## 5. In the browser

The registry's `wc4` entry: found by `WC4DVD.EXE` ("Wing Commander IV" in it), run as `w32 wc4dvd.exe` (WC4GO.BAT),
memsize 63 on the S3.  The installer's worker sends every `.VOB` and `.TRE` (the registry's `stream` patterns, applied
only when the installer holds that game) to the browser's own storage as innoextract unpacks them; `XanLib.dll` is kept
(a .dll is otherwise installer junk).  The Win32 layer reads such a file through the page's lazy files (web/lazyfile.js:
`wcLazyReadNow` when its blocks are read already, else `wcLazyRead`, awaited).  Measured in headless Chrome: the
installer unpacked in about 150 s, the flight 21 to 23.6 frames a second (the game's own 24).
`scripts/web-wc4.mjs PAGE SETUP.EXE SETUP-1.BIN SETUP-2.BIN` (one page, unpacked, flown from boot: "WC4 PAGE OK").

## 6. Next

Multiplayer, with WC3's code (src/cpu/wcnet_wc3*.cpp) made table-driven: its addresses and offsets, and each hooked
or called function's convention (WC3's MetaWare stack arguments, WC4's MSVC thiscall/stdcall), chosen when the
program is found.  Then the WC4 entries: flying together (the wingman's ship the other pilot's), guns, the host's AI,
hits and kills, missiles, the autopilot and landing, the movies' choices and the rooms led by the host, the campaign.
