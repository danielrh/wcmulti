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

## 6. Multiplayer: Wing Commander III's code, a table of places

The user's rule: one copy of the logic.  src/cpu/wcnet_wc3.cpp and wcnet_wc3_session.cpp are the multiplayer of both
games: every address and offset the logic uses is a field of a per-game table (`GameTable`: `wc3_table()`,
`wc4_table()`), the one of the game found when the program turns up (each table's code bytes and data string at fixed
places from the code segment's base: WC4's the CRT's entry 0x4A2E00 and its source path at 0x4B6E90, base 0 in the
Win32 layer's flat memory).  The logic keeps the names it always had (`kPlayerShip` is the table's field).  An address
0 is a place not found in that game yet: its hook is not watched and what needs it is off there (WC4: the gameflow's
rooms and clicks, collide, deaths, missiles, the autopilot, the campaign).

What differs besides the addresses is in the table too:

- conventions: WC3 is MetaWare's (arguments on the stack, the caller pops them); WC4's functions are MSVC's, a method
  thiscall (the object in ECX, the rest on the stack, the callee pops them).  The table lists each function not of the
  stack's kind (`convs`): the hooks read a function's arguments by that (`entry_arg`), a skipped function returns the
  way it would (`skip_function` pops a callee's arguments), the call queue (`run_calls`) puts the first in ECX;
- a world object's name: WC3's object is its name record (+0), WC4's a C++ object (its vtable at +0, the name at +4);
- the speed: WC3's at the ship (+0x5C), WC4's in the flight model (the ship's +0xD4, its +0x3C);
- the wingmen's names: WC3's begin the object's name (HOBBES), WC4's are inside it (a1maniac).

WC4's entries (all checked natively with `scripts/wc4net-duo.sh`, two machines over TCP, both from boot):

- Flying together: the player's ship [0x4BD1AC]; a ship's update 0x467120 (thiscall), its brain's think at 0x46777E
  (back at 0x467788 with 1, as WC3's), after its flight model 0x4678DB (ESI the ship in both); position +0x28,
  orientation +0x34 (WC3's).  On each machine Maniac's ship (a1maniac) is the other pilot's.
- Guns: WC3's records (name +0, kind +9, hardpoint +0x0C, ship +0x24, weapons +0x3C), the weapons system the ship's
  +0xD8, fire(gun) 0x42D250 (thiscall).
- Missiles: WC3's hardpoints, 0x38 apart from the weapons' +0x1C, as many as the weapons type's +0xC; launch(hp)
  0x438880, made by name with 0x42F850, references set with 0x482050; the missile: target +0x94, life +0x80, owner
  +0x74, weapons +0x84, side +0x70, kind +0xB8; its update 0x439C50, destructor 0x439840, its type's hits? 0x4398D0.
  Each machine's missiles are launched on the others' at the same target (the pirates by name, a pilot as @seat); a
  copy ends with its authority's.
- Hits: the frame's contacts 0x412090(a, b) (thiscall on [0x4C5238]; two objects whose shapes meet, either order) are
  WC3's collide: a pilot's ship is hit only on its own machine, the AI's only on the host, a missile's copy hits
  nothing, the CHEAT callsign's ship never.
- Deaths: a ship's +0x84 set (its update then makes the explosion and counts +0xCC down from 0x300): the host's AI
  ships blown up are blown up on the guests.  The player's own flag [0x4BD1F0] is set only at the end of its ship's
  spin (+0xC0 nonzero: out of control, its brain no longer called) as the flight ends with status 4: each machine
  tells its ship blown up then (Wc3Event 3), the others blow up their copy.
- The autopilot: the A key's command 0x404FA0(0) (stdcall; the camera AUTOPILT; at the last nav point with the
  mission done it ends the flight, [0x4B39C4] = 2): the host's told, a guest's made after it.  Both machines went
  through the same mid-flight scene (the Seether at the jump buoy) into the flight's next part together.
- The flight's end: [0x4B39C4] (WC3's status: 1 flying, 2 landed, 3 ejected, 4 blown up; 8 PLAY_MOVIE and others
  WC4's own): the host's leaving 1 lands the guests.
- The story: a room's code (a CODE chunk loaded at index 0, FACE0032 <room id>, the ids negative: the hangar -12) run
  from 0x454BF3; a hotspot's click (0x429AA0, the gump class's method: its id to register 6, execute(its code, -1))
  from 0x429B20; the room's event loop 0x49D930 asks 0x49D2B0 for each event: our calls into the game are made there.
  WC4's table follows every click of the host's (WC3 only the briefing, the wingman and the flight deck): a guest idle
  in that room runs the same code, its own clicks swallowed.  A scene (statement 0x2D n, or 0x13 n then 0x18) is
  played by 0x42B5F0 on 0x4C23D0, its choice back in EAX at 0x4198FD (put in register 0 for the 0x16 .. 0x17 blocks):
  the host's choices are sent in order (Wc3Choice) and a guest's are replaced by them; a guest there first waits (its
  thread asleep 40 ms at a time, W32_SleepAt), three minutes at most.  Checked: the opening's choices and those after
  the first flight the host's on the guest; the host's "Take shuttle to Confed HQ" in the hangar followed, both
  machines through the shuttle's scene into the same room at Confed HQ.
- The campaign: save(slot, description) 0x4515C0 and load(slot) 0x451D60 (cdecl, slots 0..104; the game's autosave
  is slot 102, the death screen's "Replay the Mission" loads 100), its files beside WC4DVD.EXE: WC3's way (a guest at
  another point of the story takes the host's save, slot 99).  Not yet tried in WC4.
- The built-in pad: the Win32 layer's joyGetDevCapsA / joyGetPosEx read DOSBox's joystick 1 (WC4 turns its joystick
  on by itself when joyGetDevCaps finds one, 0x46F1A2).
- A death (the user's rule, docs/wc3.md 5.8: one pilot's death and everybody replays the mission): WC4's death ends
  the flight (its flag [0x4BD1F0] gives status 4), the camera on the blast, then "Colonel Blair, you must now
  choose: Replay the Mission / Load Saved Game / Exit the Game" under a taunt; its lines take a click (keys only move
  the pointer; R does nothing).  Every machine tells its death (Wc3Event 3); the others blow up their copy and their
  own ship (the flag); each dead machine clicks Replay the Mission (the middle, 46.7% down: the table's
  replayClickX/Y) every 2 s from 6 s after the death until a flight begins again.  Checked natively with no CHEAT and
  the host's autopilot every 15 s: the pirates shot the host down three times, each time both machines replayed and
  flew the mission together again; in the browser (`scripts/web-wc4duo.mjs` DEATH=1): the guest's ship blown up, both
  replayed within 11 s, the guest's screen with the host's ship ahead in the replayed mission.

- A mission picked (the room's Mis menu: the user, 2026-12-03, "a dropdown mission that may not have a savegame
  associated. Like how wc1 and 2 work"): WC4 has a developer switch for it, `-m<name>` on its command line (allowed
  only with `-chicken`, the invulnerability, whose flag [0x4C441C] it checks; otherwise "Trying to cheat, eh?").  It
  puts the name at 0x4C4428 (9 bytes), 1 at 0x4C43C8 and 0x4C43DC and 0 in the story's mission number [0x4B516C]; the
  mission launch (0x4548E7: the autosave "Current Mission" in slot 102, the name from LOOKMISN for the number unless
  the override's there, the flight 0x41D590(name)) flies it.  The hooks write the name alone at that launch's entry,
  every launch (a replay's too; WC4MISSION=<name>).  (Writing -m's other values at the start took the game down its
  command line's way with no act given, "The value -1 for Script::act is not valid!", when the hooks found the game
  early: a guest in a gate.)  The names, from the running game's LOOKMISN for the numbers 0..38: missa1, missb1, missb2a,
  missb2b, missb3, missb4a, missb4b, missc1..3, missd1..3, misse1..2, missf1..3, missg1..3, missj1, missj2a,
  missj2b, misska_1, misskb1, misskc1, missk31, missk4a1, missk4a2, misk4b1a, misk4b1b, misslab, misslbb, misslcb,
  missl3b, missl4a, missl4b, missm1.  Nine fly from the start: A1, B1, B2a, B2b, B3, B4a, B4b, C1 and KA1 (the
  page's menu has those, by series; none picked, the story).  The others stop the game ("Application files could not
  be found on the local hard drive or on any CD ROM drive") for a capital ship's AI profile named after the mission's
  object, ..\..\DATA\PROFILE\C2LEXING.IFF, D2INTREP.IFF, E1INTREP.IFF (the MessageBox's research aid
  W32BOXSTRINGS=1 lists the stack's strings): not in any disc's archives (each disc's SPECIALn.TRE has about 200
  profiles; WC4.CDS lists a disc's archives, the -c<n> switch picks the disc at the start: tried 1..6 for C2) and not
  written to the disk by a mission flown before; where the story gets them is not known yet.
- The ship types (read from the missions' own ships): HELLCAT, VINDICAT, BANNEW (the Banshee), LONGBOW2, RAZOR
  (pirates), HELLCAM, GHOST, LEXINGTN, INTREPID, TRSHUT; the page offers the first five, each checked flown.
- The first two pilots' ships (the user: "two dropdowns that override the first two ships. They can be different.
  Like a hellcat and a vindicator"): WC4SHIPS=<type>,<type> (pilot 1, pilot 2).  The mission makes its ships with
  0x43FF30(type, name, ...); at its entry the hooks point the type at our own copy of the picked one (the Win32
  layer's scratch bytes, 0x12C000) for our ship (PLAYER) and the mission's first wingman's (the first other pilot's),
  each machine by its seat.  A type must be one the game has (an unknown name stops it: "Application files could not
  be found"): a ship's type is at its +0x24, the type's name at +0x3C.  The cockpit stays the mission's (its file names it).  Checked natively: mission C1, the host in a
  Hellcat, the guest in a Vindicator, each machine's copy of the other of the other's type.
- (The ship table at [0x4BC018], [0x4BBFF8] entries of 0x15C, index [0x4B33DC], is the ship choice screen's: the
  mission's own ship wins over it.)

WC3_BRAINLOG=1 logs the brains' results.  In the browser: `scripts/web-wc4duo.mjs` (two pages in one profile that
keeps the game, a room of a local lobby server; "WC4 DUO OK").

The Win32 layer charges a call's work in emulated time (W32_ChargeMs, cycles owed and taken from the CPU's next
slices): WC4's rooms redraw the window with a whole StretchDIBits in a loop with no clock of their own, which had
stopped the emulated clock (4 ms for 640x480 now).

## 7. Next

Rooms of three or four (the ship maker: WC3's makes a ship for each pilot past the wingman's); the campaign's
transfer tried in WC4; a mission with no Maniac (the other pilot needs a ship of the mission's).
