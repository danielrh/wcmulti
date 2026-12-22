# Privateer 2: The Darkening in the multiplayer layer

## 1. The briefs

The user, 2026-12-21: "Now we need to figure out how to add drop-in drop-out multiplayer to privateer 2. This should
hopefully be somewhat similar to privateer, but in privateer 2 the nav points really are separate places so you can know
for certain if players should connect to one another. The game itself is, like WC3, split into multiple pieces you need
to drag in, a exe and bin. they are in this directory from GOG--users will need to drag theirs in."

The user, 2026-12-22: "Ensure it works perfectly for multiple players even when one has a mission. Other players need
to be able to help out. Then once it is perfect we need a new mode (default instead of classic) where the ai rams you
less. This will have to use tactics like those from privateer 1 or wing commander to ensure the enemies don't crash.
The game felt too much like bumper cars when I played".

## 2. The game as installed

GOG's `setup_privateer_2_-_the_darkening_1.7.0e_gog_v2_(77070).exe` + `-1.bin` (1.5 GB).  innoextract gives plain
files (no disc image): `DARK.EXE` (an LE program, 17.0e "Buffalo Wings", Jan 31 1997, run under `DOS4GW.EXE`), the
data (`*.IFF`, `*.BIG`: some 70 MB), `MOVIES\` (123 `.TGV` films, 1.5 GB), the sound drivers and their settings
(`DIG.INI`: Sound Blaster 16; `MDI.INI`: General MIDI on an MPU-401).  The ten save slots `GAME00.IFF` ..
`GAME09.IFF` (26 bytes each, "EMPTY") are in `__support/save` and must be in the game's folder: without them the game
ends with "Open failed on file: GAME00.IFF".  A film whose file is missing is a fatal error too.  GOG's DOSBox:
svga_s3, memsize 16, cycles 35000, sb16 irq 7.

Natively: `scripts/priv2run.sh` (one machine; `COPY=1`, `SAVE=`), `scripts/priv2net-duo.sh` (two or more over TCP,
each loading the same saved game and lifting off).  The game folder is `../p2game` beside the tree.

## 3. The program in memory (src/cpu/wcnet_p2.cpp)

DOS4GW loads the LE flat (every selector's base 0, paging off): a code object (image 0x10000) and a data object (image
0xA0000), each wherever the extender puts it.  The layer finds the code by the first bytes of the game's (unused) space
debug screen (image 0x49744), whose `mov esi, <table>` gives the data object's place; every address below is the
image's (`scripts/tvexe.py ../p2game/DARK.EXE dis|func|callers|str|xref`).  Watcom register calls: eax, edx, ebx, ecx,
then the stack (the callee pops).

| what | where | notes |
|---|---|---|
| the space structure S | data 0xEB930 | static: the whole flight |
| the objects | S + 0x11E8, 0x95 of 0x3A0 | 0..0x1C the system's fixtures (stations, jump points), 0x1D.. the ships, missiles, effects; the player's index S + 0x2785C (30; 29 is the camera, type 135) |
| an object | | +0 type (0 none), +2 flags (bit 0 a bolt can strike it, bit 4 it bumps), +4 its registration (12 characters), +0x28 its 3D node, +0x2A pilot, +0x2E the object it came from, +0x30 target, +0x3A who struck it last, +0x48 strategy, +0x4A stage, +0x92 here, +0xB0 throttle wanted, +0xC0 pitch wanted (up positive), +0xC4 roll, +0xC8 yaw (left positive), +0xD0 the bumps' push (x, y, z), +0xF4 clan, +0xF6 four words of shields then four of armour, +0x106 flags (0x20 destroyed), +0x1CA its nav, +0x1CC the nav it is bound for, +0x1D0 its mission's words (the mission slot first, -1 none) |
| a 3D node | heap | +0x2C a 3 x 3 matrix of floats (the rows the ship's right, up and back: it flies along minus the third), +0x50 x, y, z, +0x5C its object |
| the origin | S + 0x278A4, x, y, z | the game re-centres on the player when it is 1024 out (0x34B61), 16 units a step: a place is 16 * origin + pos, the same in every game |
| the types | data 0xB32C8, 0x48 each | +0 name, +2 shape, +4 strategy (46..58 the ships', 76..80 the missiles'), +0x10 the bounty |
| the flight | 0x290C7 (S) | entered at a launch; its frame 0x2A56C; each frame's first part called at 0x2A9AD (the layer's frame place, ~43 a second) |
| make an object | 0x379DF (S, type, pilot or -1, clan; pushed: z, y, x, the object it comes from or -1) | eax its index, -1 none |
| take one out | 0x38273 (S, index) | |
| the strategies' loop | 0x3EC40 | the objects from 0x94 down: 0x3EDEF an object about to be looked at (0x3EDE6 skips it), 0x3EDDD its strategy done, its movement (0x42B1E) next |
| the traffic | 0x35552 (S, how; 0 none) | the ships that come and go at a nav: eight calls of the maker |
| the guns' bolts | S + 0x22E08, 200 of 0x1C | +0 type (0x39 + the gun), +4 node, +8 the shooter, +0xA life; made by 0x3D6A2 (S, shooter, type; pushed: the gun's place z, y, x); moved by 0x3D96D |
| collisions | 0x38717 | the bolts against the objects (a strike at 0x3884C: edi the bolt, esi the object, [esp+0x94] its index, [esp+0xA8] the side), the missiles (the damage's return 0x39089), the bumps (objects with bit 4: 15 damage a frame of contact to each, returns 0x392F2, 0x3933F) |
| damage | 0x3E400 (S, object, damage, side or -1) | nonzero: destroyed.  Its end: the mission told (0x4F0D0, whoever struck it), the bounty and the kill if the player struck it last (0x37928, the kills at data 0x121F34), strategy 0x90 (0x4323B) |
| missions | 0x4F455 (number * 4, slot, 0) | the board's are MISSIONM.IFF's in slot 1; the slots at data 0x12122C, 0x224 each; scripts of 41 commands (table data 0xA7B6C) |
| films | 0x52344 (name, ...) | the player's Esc is asked at 0x52F37 |
| the player's invulnerability | data 0x121D50 (byte) | the options' |

The flight's keys (0x31A7F): the left mouse button fires the guns, Enter a missile, J jumps (to the nav the object is
bound for), N the nav map, G the guns' panel, T targets.

## 4. Flown together (src/cpu/wcnet_p2_session.cpp)

A room of the lobby is an open one, as Privateer's is: every pilot linked to every other, nobody's game the room's,
pilots coming and going.  (A TCP room, for the rigs, is a star.)  Up to eight seats.  Each pilot's game is its own:
its save, its ship, its money, its missions.

* **Who sees whom.**  Each pilot tells its state twenty times a second in flight (`P2State`): whether it flies, its
  nav point, its game's origin, and every real ship of its game there (`P2Obj`: the registration, type, pilot, clan,
  place, shields and armour), its own first, then its hired wingman and cargo ships, its missions' ships, its traffic.
  Two pilots flying at the same nav point see each other: nowhere else.
* **Copies.**  Another game's ship is an object here made by the game's own maker, named as on its own machine, held
  out of the strategies' loop, out of the bumps (bit 4 cleared), and put where its machine says each frame (by our
  origin).  Not told for 0.7 s (a traffic's ship 2.1 s, a missile 0.25 s), it is taken out by the game's own routine.
  A pilot's own ships are known by its seat and their name (two pilots can hire the same wingman); a traffic's by
  the name alone.
* **A nav's traffic** is made by one game.  A pilot says whether its game makes it (`P2State.owner`; no clocks are
  compared): come to a nav where a pilot says so, ours makes none (the generator's argument zeroed) and what ours
  made is taken out; come to one where nobody does, ours does; of two that say so the higher seat stops; the maker
  gone, the lowest seat left says so at once and its game takes those ships over where they are (their strategies run
  again).
* **Guns.**  A real ship's shot is told (`P2Fire`) and made in the others' games by the game's own routine from their
  copy of the ship: seen, and ended at whatever it strikes there with nothing taken.  A real ship's bolt striking a
  copy is told to the copy's own machine (`P2Hit`), which takes the damage by the game's own routine: the shooter's
  game decides the hit, the struck ship's game what it does.  A pilot's guns on another pilot's own ship do nothing
  unless `WCP2FF=1`.
* **Missiles** are objects: told and shown as ships are.  A real missile of ours on a copy is told as a bolt's hit is;
  a missile's copy strikes nothing.  Any other damage about to be taken by a copy is left to its own machine's game.
* **A ship destroyed** on its own machine is told so (`P2Obj.dying`); each game lets its copy go and runs the game's
  own end on it.  Destroyed by another pilot's hit: that pilot is told (`P2Kill`) and takes the type's bounty and the
  kill as the game gives its own player's.
* **Missions.**  A mission's ships are real ships of the game of the pilot who holds it, tagged with its mission slot:
  the others see them, fight them, and their hits are taken in that game, whose damage routine tells the mission of a
  ship's end whoever struck it.  (Read from the code; not yet flown with a mission from the board: section 6.)

## 5. The break-off (the default; `WCP2RAM=classic` the game's own)

The game's pilots fly their attack runs through their target.  Between a ship's strategy and its movement the layer
looks: a real ship with another ship ahead, within 100 units of its line, and within 230 units or 1.1 s at the closing
speed, has its turn orders replaced by a hard turn away from the side the other is on (yaw and pitch) for 450 ms, then
flies straight on until 1,100 ms are up, when its strategy has it again and comes round: Wing Commander's break.
Measured natively (a minute's joust, two pirates kept after our ship, ours aimed at them): classic 94 frames of
contact among the ships, a ship within 40 units of ours for 564 frames, the nearest 8; with the break-off no contact,
58 frames, the nearest 34, the pirates still at fighting distance and firing.

## 6. Not yet

* A mission from the bulletin board flown with a helper (the Hermes board offers none at the game's start; the rig
  aid `!p2mission` starts one by the game's own starter, but its ships come at its own nav).
* The helper's bounty (`P2Kill`) seen paid: the rig's gunnery has not made a kill of its own yet.
* A pilot's own ship destroyed: the others see it vanish, not explode.  The others' ships move at the tellings' rate
  (20 a second), not smoothed.  Cargo pods, escape pods and tractoring are each game's own.
* The page: the game's registry entry (GOG's installer's two files dropped together, the films to the browser's own
  storage as Wing Commander III's image is, the ten empty save slots made, the music on the Sound Blaster's FM), the
  browser build, the rooms.  The emulator's part is on branch `priv2` only.

## 7. The rigs' aids

`WCP2MOVIES=0` (films ended at once), `WCP2_SPAWNLOG=1`, `WCP2FF=1`, `WCP2RAM=classic`.  Key-script items: `!p2ships`
(the objects, the counters), `!p2spawn=<type>:<clan>:<dx>:<dy>:<dz>`, `!p2make=<type>:<dx>:<dy>:<dz>` (a copy),
`!p2aim=<type>:<s>`, `!p2hunt=<type>`, `!p2weak=<type>`, `!p2god=1`, `!p2stop=1`, `!p2steer=<type>:<c0>:<c4>:<c8>:<s>`,
`!p2nav=<n>` (then J), `!p2mission=<n>`, `!p2bp=<address>`, `!p2watch=<d|l>:<address>:<len>:<s>`, `!p2dump=`,
`!p2mem=`, `!p2r=`, `!p2w=`.  Clicks: `!mouse=<fx>:<fy>` is absolute (fractions of 640 x 480), `!button=0:1` the left
button; a hot spot wakes only on the pointer's motion.
