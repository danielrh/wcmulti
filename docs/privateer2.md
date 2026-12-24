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

**Flown by the keys** (the user, 2026-12-24: "Can we ensure full keyboard play (arorws to steer a button like space to
shoot) works...with the appropriate key ramp-up like WC1 how we added to priv").  The game has no keyboard's way to
fly: its control method (data 0x121D4E, DARK.CFG's `control method`) is the mouse's (0) or a joystick's (bits 0-1),
read in the player's script order 0x19 (0x402E1); in the mouse's way the arrows turn an outside camera (0x33D2C) and
the space bar does nothing (seen natively: no turn, no bolt).  The layer makes the arrows the stick where the game has
the pointer's place as one (0x4080C: S + 0x148 across, 240 the stop; S + 0x14A down, 220; 1/240 a unit the turn
wanted): Wing Commander's ramp, a ninth of the stop more every 37 ms and the stop in a third of a second, Shift the
stop at once; Down climbs (the options' orientation turns it over, as the mouse's); the space bar is the left button
for that frame's guns (S + 0x14C, put back at 0x408DA); `,` and `.` roll as in the game's joystick's way (4 a side).
From the first arrow the keys have the ship and the pointer's place is ignored, until the mouse is moved; an arrow
pressed in a flight does not reach the game.  Keypad 8 2 4 6 too.  WCP2KEYS=0: the game as it is.  Measured natively
(`!p2speed`'s stick): pointer off the middle 1 1; Right held 1 0, let go 0 0; Down 0 1; Up 0 -1; 22 bolts of ours in a
second of Space; the mouse moved, the mouse's again.  The cockpit's hand follows (it reads the ship's turning).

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
  ship's end whoever struck it.  A mission's ships wait in the objects' table at no place (+0x92 zero) until their
  pilot comes to their nav: only ships that are here are told.  Each pilot's missions are its own: two pilots with
  the same mission each have its ships.  Flown with wcnews's saved games (section 4a).
* **The scene.**  The game takes out what is over 2,048 units from its origin on an axis (0x349D4: a nav's traffic
  removed, the others hidden).  A ship of another pilot's further than 1,880 from ours (1,980 once it has a copy) is
  not in our flight; its copy is let go and comes back when it is within.  (Two pilots 4,700 apart at one nav: the
  copies were removed by the game and made again each frame, 15,810 in five minutes, before this.)
* **Who makes a nav's traffic is settled before it is told** each tick: back in flight after a mail or the nav map,
  at a nav another pilot's game has taken meanwhile, ours gives way quietly.
* **A hit told while our frames stand a moment** (the game loading a shape, a comm's picture) waits in the queue for
  the next frame, up to ten seconds; `!p2ships` counts the hits not taken by why.
* **The game's pilots, classic or breaking off,** are the room's: each pilot tells its page's choice (`P2State.ram`)
  and every game takes the lowest seat's.

## 4a. The saved games' battery (2026-12-22)

wcnews's PRIVATEER_2_SAVES.zip: 35 saved games (the plot's missions A to T, the films' missions of two chains).  Eight
load with a mission running: A-J/08 (I: in space at Kappa Labs, nav 139, David Hassan and his pursuers waiting at nav
140), K-T/02 (M), K-T/08 (S), Nelson Ramirez/02, Tamessa Ames/00, 01, 08, 09.  The rigs' aids for them: `!p2launch`
(off any planet), `!p2follow=1|2|3` (bound for another pilot's nav; for our mission's; for our mission's once another
pilot is with us: then J), `!p2zap=4` (the nearest hostile ship shot: a dozen bolts of our ship's strongest gun made by
the game's own maker 10 units from it, flying at it -- the game's collisions and damage do the rest, the user's idea;
the game refuses a jump with a hostile near), `!p2slots`, `!p2stop=1`; `priv2net-duo.sh HSAVE= GSAVE=`.

* **I (the holder) with M (the helper, its own mission running):** the helper flown from Bex to Kappa Labs, both to
  nav 140, the helper's bolts on the holder's eight mission ships: 220 hits told and 220 taken, 9 kills the helper's
  (its kills and the bounties), every end run in both games, the holder's mission gone on to Hassan's mail, the
  helper's own mission untouched, no hit lost.
* **Both pilots holding I:** each game has its Hassan and its pursuers; both missions go on to the mail.
* **Seven pairs, six minutes each, both pilots shooting** (M+I, S+M, Shondi+S, Ames+I, Banks+Ames, McCloud+Banks,
  Phillips+McCloud): no error of the layer's calls, no game stopped, 5 to 27 copies made a game; the holders'
  missions went on in five (M and S are escorts across several navs and were not finished in the time).
* Not done: the 27 saved games that need a talk on a planet before their mission starts.

## 5. The break-off (the default; `WCP2RAM=classic` the game's own)

The game's pilots fly their attack runs through their target.  Between a ship's strategy and its movement the layer
looks: a real ship with another ship ahead, within 100 units of its line, and within 230 units or 1.1 s at the closing
speed, has its turn orders replaced by a hard turn away from the side the other is on (yaw and pitch) for 450 ms, then
flies straight on until 1,100 ms are up, when its strategy has it again and comes round: Wing Commander's break.
Measured natively (a minute's joust, two pirates kept after our ship, ours aimed at them): classic 94 frames of
contact among the ships, a ship within 40 units of ours for 564 frames, the nearest 8; with the break-off no contact,
58 frames, the nearest 34, the pirates still at fighting distance and firing.

## 5a. The pilots' brains (the default with the break-off; `WCP2RAM=classic` the game's own)

The user (2026-12-23): "in the original priv 2 the enemies weren't fun to dogfight.  But wc1 and privateer 1 were both
excellent fun.  Can we see if we can make the brains mod like wc1 or priv 1.  We also don't want to make them too
easy.  The flinch to avoid collision might do that", "So we may need to make up in other maneuvers"; "Worried the run
will cause it to be undefeatable but still block jump.  Maybe the run timer is 1 minute and it can't run for 5"; "I
think the evading may be too strong.  Maybe we can do a rule that they only evade sometimes".

* **The game's pilots, read**: they run scripts, the 174 `FORM MAN_` chunks of SPACE.IFF (file 0x17F74C; loaded by
  0x3A09D, pointers at S + 0xE5C): an instruction is four words (opcode, a, b, c); an object's +0x48 is its script,
  +0x4A the next instruction, +0x4C its stack's depth (three stacks of ten at +0x4E loop counts, +0x62 scripts,
  +0x76 instructions), +0x8A its flag, +0x36 a wait.  The loop 0x3EC40 fetches at 0x3ECAB (handlers 0x3F380 ops
  0-6, 0x3F920 ops 7-24, 0x402AC ops 25-76).  Ops read: 0 yield, 1/2 loop, 3 goto, 4/5 gosub/return, 6 branch (a: 0
  always, 1 flag, 2 not), 8 has a target, 12 one chance in a, 13 nearer than c, 27 pitch/yaw/roll in hundredths, 29
  throttle in hundredths of the type's top, 32 fire the guns, 34 steer at the target (lead by its speed, gain 4),
  55 pick a target, 68 throttle toward the target, 72 a missile, 74/75 a random canned manoeuvre (156-158,
  162-166).  A fighter's types run 46 or 48: with a target, script 96 (half the time 154): throttle up, steer in,
  from 300 + 1.1 radii the firing pass (instructions 13-20: steer, throttle, gosub 106 = missile then guns) until
  50 + 1.1 radii -- THROUGH the target --, then a canned break (pitch and roll 40 frames), a weave, a dive, a
  straight run, by dice, looking at nothing.  The guns (op 32, 0x40D8A): no look at the aim at all: one frame in
  23 - 2 x L0 unless +0x106 bit 2 is set; L0..L4 are the row of the player's standing (d:0x121F38, 0..15) at
  d:0xA7C34 (L0 2 for a beginner, 10 from the sixth on).  Nothing reads its own shields or armour, who is on its
  tail, or who struck it (the turreted scripts 52-58 turn on a provoker).  A pilot's record d:0xA9E98 + 0xF0 x
  pilot scales the turn rates.  The scripts' parser: scratch ai/man.py (not kept in the tree).
* **The brain** (brain_move, between a ship's script and its movement, in the break-off's place): a fighter with
  a target is kept in its script's firing pass (an instruction past it is set back to 13, 14 in script 154, the
  stack's depth as it was in the pass: the game steers, its dice fire), and the layer has its say.  Skill 0.2..1
  = 0.2 + 0.6 x standing / 15 + up to 0.2 by the ship.  (1) Its guns are held (+0x106 bit 2, ours to give back)
  unless its nose is within 16 - 9 x skill degrees of the target inside 520; the standing's L0 is 3 better, 10 at
  most (a pilot that fires only when aimed throws the dice far less often).  (2) The collision's break comes
  later (150 - 60 x skill units, 0.75 - 0.25 x skill s; it was 230 and 1.1 s); after it a tight turn back (the
  throttle at 0.55) or an extension of 1.2-2.2 s and then round.  (3) Wing Commander's occasional dodge (its
  tables read in retrovega/tests/wc1/README.md: a pick only when the last manoeuvre has run out, "nothing new"
  the commonest entry of the hit and tailed rows): struck with its nose over 40 degrees off, or tailed (the
  target's nose within 14 degrees of it inside 450, its own over 50 off, for 0.9 - 0.6 x skill s), it throws
  once: nothing new (hit 0.80 - 0.35 x skill, tailed 0.52 - 0.25 x skill: after 0.75/0.45, 0.65/0.35 and 0.72/0.42, the last "perhaps decrease dodge percentage a bit too" -- the user: "Raise dodge odds a bit", then of a tenth "I'm worried the dodging is too much.  Maybe you can set it much closer to the previous values instead"), else a quarter-turn break, 1.5-2.5 s
  of jinks, a half loop, or with skill over 0.4 a kick-stop; flown to its end; the next throw 2.5-4 s after.
  (4) Behind its target (the target's nose over 100 degrees off it, its own within 30, inside 400) it matches
  the target's speed (+0xCC) and keeps 150 off.  (5) Its armour under 0.40 - 0.25 x skill of its best, it runs:
  a minute at most or 1,800 away, then back to the fight, and not again for five minutes; its target is kept.
* **VOID: the first test pilot never fired** (found 2026-12-24 with `!p2bolts`, the live bolts counted by shooter): in
  these rigs the space bar's key fires no gun; the left mouse button does.  What the fights below say was taken
  off the pirates was the nav's other ships' doing; the damage on our ship and the noses' shares stand.  The pilot
  since: the mouse button, its target kept and made the game's own (+0x30), the lead by the target's own speed
  over the bolt's 8.00 a frame (a bolt takes nothing of its ship's speed), its target's speed matched from behind,
  the afterburner past 700, `!p2bot=<seconds>:<type>:<skill>:<count>` (skill 0.5 a middling pilot; count 1 or 2 at
  a time).  Its first true fight: skill 0.5, one Ecantona of the new pilots, killed at 59 s, 720 on our ship.
  Our own bolts carry our ship's index (+8) as every ship's do: nothing amiss for the sessions' hits and kills.
* **Far encounters** (the user, 2026-12-24: "Can you add occasional Kilrathi encounters up to 15 jumps away from the
  current lanes but with decreasing chances down to 0.25%"): a jump = two navs under 6,000 apart (the nav table has
  positions only: nearest neighbours 2,500-5,800 off, the whole map joined at 6,000 and 24 jumps deep; `!p2kilhops`
  counts the navs by their jumps: 7 5 7 7 9 8 5 6 9 14 11 13 12 11 10 12 ...; Hermes is 8 out).  Arriving at a nav
  1 to 15 jumps from a lane's, a chance in 10,000 of 2000, 1462, 1069, 781, 571, 417, 305, 223, 163, 119, 87, 64,
  47, 34, 25 (0.73 a jump; the first figure is my choice) of a small patrol -- one or two Dralthi, or 15 times in
  100 a Krant --, never where a mission's ship is, no convoy, no derelict.  (Section 6a's lanes as they were.)
* **The test pilot** (`!p2bot=<seconds>[:<type>]`, scripts/priv2-botfights.sh; the user: "Can you write a smart bot
  that acts as players and tries to fight the new and the old ais"): our ship flown by its own turn orders at the
  lead point of the nearest pirate, its guns only when aimed.  A Straith against pairs of Ecantonas, 150 s, three
  fights each (our ship taking no damage, the calls summed): the game's own pilots 750, 990, 1,485 on us and 0, 60,
  484 off them, their noses on us 22-26% of the frames; the new 1,155, 765, 1,095 on us and 668, 216, 2,487 off
  them, 9-12%; no kill either way.  As dangerous, much easier to hit: the dodge's odds raised after it.
* **Measured natively** (the recorder `!p2brain=<name>`: ten lines a second a ship, a line a shot, a break, a
  hit on our ship; scratch ai/sum.py), two pirates set on our ship for a minute, one run each: our ship parked --
  the game with the break-off alone 11% of its bolts with the nose within 10 degrees of us (median 65), 0 damage
  calls on us, 86 breaks; the brain 84%, 28 calls, 26 breaks.  Our ship turned at the nearest pirate, guns held
  down -- the game as shipped 27%, 53 calls; the brain 73%, 21 calls.  The rig's aim has no lead: what it takes off
  the pirates (113 as shipped, 0 with the brain) says little.  Rig aids: `!p2brain`, `!p2spawnrel`, `!p2hunt`,
  `!p2aim`.

## 6. On the page (web/gamefiles.js `priv2`, tag PV2)

GOG's installer's two files dropped together; the films (122 .TGV, 1,459 MB) go to the browser's own storage as they
are unpacked and are read from there as the game plays them -- a DOS file of drive C kept that way is read through
the page (src/dos/drive_local.cpp: `Module.wcLazyOpen`/`wcLazyReadNow`/`wcLazyRead`, as a CD image's and the Win32
layer's are).  `prepare`: the ten save slots GOG keeps apart (26 bytes each, EMPTY) made if missing; MDI.INI made the
Sound Blaster's FM (SBPRO2.MDI).  `keep: VESA480.DLL` (the installer rule drops DLLs; without it "Missing or invalid
386FX driver").  Open rooms of up to 8.  The room's **Classic AI (rams)** box: unticked the pilots break off
(section 5); ticked `WCP2RAM=classic`; the lowest seat's word is every game's.  Tests: `scripts/web-priv2.mjs` (one
page from the installer: PRIV2 PAGE OK), `scripts/web-priv2duo.mjs` (two pages in an open room of a lobby, `CLASSIC=1`
the host's box: PRIV2 DUO OK).

## 6a. The ships' looks (WCP2SHIPS=classic: the game's own)

**The hardpoints.**  A ship type's places are a record of 19 points (228 bytes) from d:0xB10F0: eight missile
launchers, eight guns, the two engines' flames, one more; the types with records are listed at d:0xB10C8 (38: the
table is full), the record's number found by 0x2FC37 (S, type).  A type's loadout is 27 words from d:0xB59B0 + 54 a
type: the launchers' missiles from word 1, the guns from word 10.  A type's shape is the word at +2 of its record
(d:0xB32C8, 0x48 each); the shapes' table d:0xB75E4, 132 of 32 bytes (three files' names, the details' distances,
the details' count).  A model is loaded by 0x3A309 (WCP2_SHAPELOG=1 names each).

**The Skull and the delta** (the user: "every time there's a 'Skull' ship it looks like the priv_d1"): type 92 (shape 72
`skul_d1`) flies as shape 93 (`priv_d1`), type 124 as the skull; the Skull's record is made for the delta: launchers
under its wings and body, guns at its nose prongs' tips, flames at its tail's nozzles.

**The Kilrathi** (the user's choices from pictures: the Krant = ML1B "with the wings turned backwards", brown with red
paint; the Dralthi "K3" = ML03's two lobes flattened and rounded to half discs either side of an open channel, the
Krant's fuselage and canopy between; "the 3 gun hardpoints should be near the canopy in the front section... left
center right. missile hardpoints should be at the tips of the wings (raised)").

* The files are made on each machine from its own game (src/cpu/wcnet_p2_ships.cpp, at the program's finding):
  KILGEO.IFF = SPACEGEO.IFF and `krant_d1.iff`, `dralt_d1.iff`; KILTEX.IFF = SPACETEX.IFF and `kiltab.iff`, a shade
  table (brown by brightness, the donors' red, orange and yellow paint red).  The program's two archives' names are
  changed to those.  Every face is the tools' (scripts/p2ships: 234 and 452, compared).
* No room in the game's tables, so: types 125 and 128 (space labs' records no mission makes) take two fighters'
  records and loadouts (91 the Krant: four guns, six launchers; 93 the Dralthi: its fourth gun left out); shapes 86
  (a decoy's second shape, used by no type) and 110 (the twelfth debris shape: type 79 shows the eleventh's) are
  theirs; their files' names and their two hardpoint records are kept in the program's unused space debug screen
  (image 0x49744..0x49D79: no caller), the record's finder answered for the two types.
* Their pilot is the game's faceless one (0x70): no comm picture, no voice.
* **Kilrathi space**: nav points 196, 197, 198 and 221 to 224 (no mission's script names them; the far side of the
  map; the first is the game's emptiest lane).  Come to one, the game that makes the nav's traffic makes by chance
  (35 to 70 in 100) one to three Dralthi, a Krant with them 35 in 100, hostile, as traffic.
* Rig aids: `!p2kil=<dralthi>:<krant>` (a patrol now), `WCP2KILALL=1` (every nav a lane), `!p2hold=<type>:<distance>`
  (ships of a type held before the cockpit and turned).

## 6b. The missions' scripts and texts

A mission file (MISSIONM.IFF the plot's, MISSIONR.IFF the random encounters', MISSION0..9.IFF the booths' hundred
jobs) has for each mission four scripts (chunks nnnA..D) of dword commands, 41 kinds (the handlers' table d:0xA7B6C):
1 = at nav n, 3 = make a ship (type, strategy, ... nine arguments), 4 four arguments, 2 the end; and a TEXT chunk:
the tree's offset, the strings' count, each string's byte offset and used bits, a Huffman tree (a dword, the nodes'
top + 1, the root; a node's child for a 1 bit, then for a 0 bit; under 256 a character, 255 the end), the bits from
each byte's top (0x51332).  scripts/p2ships/missnav.py and p2text.py read them.  The scripts name about 104 of the
226 nav points for certain.

## 6c. The Kilrathi jobs

The user, 2026-12-22: "one of the near space port missions could give you a mission to eliminate kilrathi in that
area as part of the random mission selection"; "lets replace 2 generic pirate jobs. Ideally we increase the pool
size".  The pool is increased: the game's hundred jobs are as they were, jobs 100 and 101 are ours.

How a booth's board is filled (0x2874B, at a landing; nine entries of 92 bytes at d:0x122A08: +0 the kind -- 1 a
cargo ship's hire, 2 a wingman, 3 a mission --, +4 its number, +8 its state, +0x20 fifteen parameters): missions only
with a free mission slot and the pilot's level (d:0x121F38) 2 or more; a mission is `0x48 + 4 * (rand % 100)`
(0x28A5C), not one on the board already nor one done (the flags, bits from d:0x121098: number + 0xDC).  A job's nav is
not near the port: the parameters are three random nav points of the 226 (0x507D2), named by the script as
`0x7FFFFFFF, n` and by the text as `F9 80+n`.  A number's file is (number - 0x48) / 40 of the ten names at d:0xB0F74
(0x4F4D4 the starter, 0x50396 the texts: string 16 * job + n, 0 the offer, 1 the summary, 2 done, 3 failed); the
board's card reads d:0xB0ABC (twelve bytes a job: the reward shown, the picture, offered again once done).
The scripts' commands as far as used: 1 at nav, 34 the pay, 3 a ship (type, 17, strategy, x, y, z, ..., clan), 4
after a ship (1, 1, 1, -1: to be destroyed; 1, 1, 1, 3: paid by the kill; 6, 1, 1, -1 after a nav's ships: the nav
done), 7 the ship's label (a string of the file's DATA), 9 and 18/19 a ship arriving by the clock (18 has three
arguments), 2 the end.

Ours: `scripts/p2ships/mkjobs.py` writes KILJOBS.IFF (every byte ours: the texts under a full eight-level tree, so a
string is its own bytes) and `src/cpu/wcnet_p2_kiljobs.inc`, which the emulator writes on drive C.  Job 100, a
strike (after the game's job 91): three Dralthi at nav 197 to destroy, a Dralthi, a Krant and a Dralthi arriving by
the clock, 6000.  Job 101, a sweep (after job 81): navs 221 to 224, nine ships, 700 a kill.  The hooks
(wcnet_p2.cpp, jobs_hook): the pick answered by chance with one of ours at Leviatha (40 in 100), Hermes (25) and
Hades (10) -- the ports nearest the lanes --, never one on the board already, its done flag cleared; the file's name,
the reward and the picture answered for numbers past the hundred.  A Kilrathi ship made by anybody has the faceless
pilot (the maker's hook); a lane's own patrol is not made on top of a job's ships.  Rig aids: `!p2job=<0|1|-1>`
(every pick that job), `!p2board` (the board filled anew, in a flight).

## 6d. The transport, the convoys, the derelict

The user, 2026-12-22: "I really like the supply convoy. Ideally it would spawn pretty far away from the entry point
(eg the player could ignore it unlike other spawns) but once engaged it would block jumps.  I also like the idea of
the derelict"; the transport "mdre_d1 with some sharper angles ... and the brown texturing", "M4 ... modified so the
crates are still squarish", "M4, P1".

* **The transport**: `kiltr_d1.iff` in KILGEO.IFF (the stamp `kil-v2.iff`: older archives are made again), MDRE at 0.16,
  swept forward off the axis but the two port-side boxes, the bow drawn to a point (scripts/p2ships/transport.py =
  make_transport); its shade table `kiltab2` from `c-b-gr-y`, the table MDRE's textures are made for (the dim shades
  lifted: lift 0.7).  Type 132 (a capital ship's record no mission makes, no shape of its own) with a cargo ship's
  record (42: no guns), shape 109 (debris types 78 and 79 show the tenth piece's).
* **Names**: the game shows a ship's registration and the sessions know a ship by it, so every Kilrathi ship made
  here, a job's too, is named apart: DRALTHI, KRANT or TRANSPORT and three letters and figures (kil_names).
* **A convoy** (kil_convoy): at a lane's nav by chance (20 to 40 in 100), at the radar's rim (below): one transport (two, 30 in 100) in line, two Dralthi and by chance a Krant beside them, of clan 2 -- the game's
  jump rule counts every ship of a clan over 3 in the scene, however far (0x3AF06), so a convoy of the Kilrathi's own
  clan would hold the jump from the first moment.  It is flown by us (its ships' strategies passed by: a cargo
  ship's own takes it to another nav in half a minute, a fighter's brings it to the pilot): across the line to the
  pilot, level, the escort in its places.  **Engaged** when a pilot's ship (ours or another's shown
  here) is within 450 of one of them or one is hurt: all clan 4, the escort's strategies their own again and their
  target that pilot; the transports fly on.  A copy's clan follows its owner's, so the jump is held in every game.
* **Where a convoy is** (the user, later: "at the very edge of the players detect range ... so the player can notice it
  on radar"; "nonverbal lights if far.  Maybe a bright flashing red on the radar.  No text though"; "Bright red mark
  sounds good.  Can be added in post"; "with low probability (5%) the convoy can show up right in front of the player
  at 500 units so they have trouble not goring it"): the game's radar shows a ship within some 1,050 of ours, level
  distance (measured: one 1,000 and one 1,050 off at its rim, one 1,100 off not shown).  A convoy is made 1,040 off
  and passes 950 from where the pilot came in, at 10 a second: along the rim.  Five in a hundred are made dead ahead,
  the nearest of them 500 off, crossing the bow.  While a convoy is there and left alone, a red mark flashes at the
  radar's rim, the convoy's way from us: drawn over the picture by the emulator (sdlmain.cpp, wc_net_radar_mark;
  the cockpit's radar: its middle 320, 396 of 640 x 480, its rim 61 across and 41 up).
* **The derelict** (kil_derelict): at nav 198, a transport lying 620, -140, -760 from where a pilot comes in (the
  origin is the nav's own place in sixteens; arrival is 70 of them off on each axis), clan 1, no strategy, listing,
  a turn in five minutes; twelve of the game's cargo containers adrift about it.
* Rig aids: `!p2convoy=<transports>:<dralthi>:<krant>:<distance>`, `!p2derelict[=<x>:<y>:<z>]`.

## 6e. Two ships more to fly

The user (2026-12-22/23): "it would be nice if we could fly the papagod Ecantona and Military light fighters once we
get far enough on the campaign ... They would only be purchasable at the respective bases"; "price it 25% more";
"Ok to not be able to buy the donor ships at those two places if the campaign had advanced to that point"; "Maybe it
happens as soon as you team up with cis".

* **The dealer** (read): the player's ship is one of eighteen rows at d:0xA7E7C (0x54 each: +0 the name's text
  number -- the same table as the types' names, d:0x121208 --, +4 a tag KN01.., +16 the row's number, +20 the price,
  +24 and +28 speeds, +32 three shields, +44 the armour, then the bars' figures); the one owned d:0x121F40 (-1 none;
  the type flown = 19 + row, made at 0x29B39).  The list on sale is built at a landing (0x285FE: a row is on it with
  its flag 0x7E + row set and a 1 in the table d:0xA865C, 36 places a row, or if it is the one owned), kept at
  d:0x121D54 (a count, eighteen rows) and saved (the save's PSHI chunk, 80 bytes: its last word, d:0x121DA0, is
  nobody's).  The pictures are per row in BOOTH.IFF (FORM SHIP BUY_: SHP2..SHPJ, seventeen turned pictures each,
  RefPack).  The purchase stores the row at 0x1CF41.  The story's stage is d:0x122D44 (the save's LAND: 1 at the
  start, 30 at Hassan's rescue, 31 "Who is Hassan", 33 from the next mission on, 43 at Kronos).
* **A new ship is a variant of a row** (nothing has room for a nineteenth): the Military Light (type 112, ML1B) of the
  Heretic's row at Hades (place 3) from stage 32 -- the talk in Hassan's office done --, 162,500; the Ecantona (type
  108, PR2B) of the Skecis Mk II's row at Massanas (place 16) from stage 34, 187,500 (the stages, Massanas and the
  rows' figures are my choices).  There and then the row is the new ship's (name, price, figures) and on the list;
  bought, the save's spare word holds the row + 1; at a lift-off the player's ship is made of the new type (its
  shape, hardpoints and handling; the others are told that type), the cockpit, mounts and equipment the row's.  The
  word is cleared by any other purchase, a new game and the story's own gift of a ship (0x175B8).  A pilot who lands
  there in the PLAIN ship of that row sees it as it is (its own name and worth), and the new ship is sold in the
  OTHER donor's row (the user, 2026-12-22: "if I fly as a heretic then the Light Fighter takes the Skecis MkOO slot
  during purchasing at Hades? And likewise if I land in a Skecis Mk II at Massanas then it takes the Heretic slot,
  and we swap it right in post"): the Military Light in the Skecis Mk II's at Hades, the Ecantona in the Heretic's at
  Massanas (name, price, figures and pictures there; the row put on the list at the dealer's opening).  Bought
  there, at the purchase's store the ship owned is made the new ship's own donor's row (and the dealer's chosen
  row with it, the row we listed taken off again): the cockpit and mounts are the right donor's.  The places' numbers are the texts' order (GAMEFLOW.IFF, "Leave ..."): 0 Hermes, 1 Crius, 2 Anhur,
  3 Hades, 4 Hephaestus, 5 Bex, 6 Janus IV, 7 Karatikus, 8 Terrel, 9 Serca, 10 Petra, 11 Destinas, 12 Corinthias,
  13 Desolia, 14 Ostinia, 15 Athos, 16 Massanas, 17 Leviatha, 18 Kappa Labs, then the stations, 33 Kastagan, 34 Draknor.
* **The dealer's pictures** (the user: "the picture was still of the heretic in the military light purchase
  screen"): a row's are seventeen pictures, nose on to tail on, seen from above (a chunk "1.40", the count, a place
  each, then each picture: height 174 and width 224 as words, a zero, left, top, right, bottom, and for each row its
  items: 0 the row's end, 1 n = n clear, an odd c = (c - 1) / 2 colours, an even c = c / 2 of the next colour),
  read and unpacked by 0x51020 into its size + 0x2800 bytes.  A new ship's are drawn at the dealer from the player's
  own files (wcnet_p2_ships.cpp, p2_ship_pictures: the model of SPACEGEO.IFF, its textures and shade tables of
  SPACETEX.IFF, the flight's palette -- SPACE.IFF, the STD_ form's SHP1, 768 six-bit values 4448 bytes in --, flat
  shaded, no perspective), set in the nearest of the screen's colours and written over the row's own as they come
  back from the unpacker (0x1CD0A, 0x1D04E), as large as the room lets them be.  The bars, the small side view in
  the list and the equipment screen's plan stay the row's.
* Measured natively: both bought from a Straith (credits 500,000 -> 348,700 and 323,700 with the trade), the lift-off
  made types 112 and 108, guns fired; two machines, one in each: each saw the other's as that type; a save with the
  word set loads into the new ship.  The other row: a plain Heretic at Hades (the Military Light in the Skecis
  Mk II's place, bought: credits 500,000 -> 438,700, "Military Light" the current ship, type 112 at the lift-off)
  and a plain Skecis Mk II at Massanas (the Ecantona in the Heretic's, 393,700, type 108).  Rig aid `!p2variant=<row>[:<stage>]`.

## 6g. Cockpits (wcnet_p2_cockpit.cpp)

The user (2026-12-22): "there are a lot of cockpits in the retrovega source code that are all BSD licensed for our
use.  They have labels screens, manual controls, etc.  Can we select the most appropriate cockpit for each ship type
and borrow it right from the retrovega game.  This can be an option in launch, or ideally toggled with the ` key, so
that we can finally have cockpits in Privateer 2"; "We will need to recycle cockpits (maybe dye them different
colors)"; of the Heretic "it should have the pacifiers one"; "the center reticle is often below the bottom of the
cockpit.  Should we shift it down or change the viewport in this mode".

* **All of it is the emulator's**, on the finished 640 x 480 picture in true colour (src/gui/sdlmain.cpp calls
  p2_cockpit_draw at each picture's end); the game is not touched.  The game's picture is slid up 60 rows whole --
  world, gunsight, targets' boxes -- so the aim is the game's own and the gunsight stands in the glass; its own
  instruments are lifted out first and set on the cockpit's screens (the radar 256,352 128 x 88 on the scope; the
  velocity and its bars 236,4 168 x 56 on the left screen; the two bars under the radar 254,438 132 x 36 on the
  right), never enlarged, their lit points only; the convoy's red mark follows the radar to the scope.  While the
  cockpit is on every picture comes whole from the emulator (render.scale.clearCache).
* **The view** (p2_cockpit_view): a flight's frame within 0.4 s and the camera (object 29) where the player's ship is
  and looking its way: the left, right, back and ship views (F2..F5) and everything not a flight stay bare.  On
  unless `WCP2COCKPIT=0`; the ` key flips it.
* **The art**: scripts/p2cockpits.py makes src/cpu/wcnet_p2_cockpits.h from retrovega/art/cockpits (the base plate,
  the throttle and the joystick set in): the canopy's rows stretched to end at row 286, the dashboard's the rest
  (the Schroedinger's V, with no dashboard across the middle, stretched whole), 255 colours and a clear one, zlib,
  base64 (1.0 MB packed).  The game's view centre was looked for first: the game draws with BRender (the scene's
  begin 0x6D993: world, camera, colour buffer d:0x11386C, depth buffer; the viewport's middle is the buffer's half
  width and height, d:0x1395C4..D0) and its gunsight and targets' boxes are drawn apart -- moving the one without
  the other would have spoilt the aim, so the picture is slid instead.
* **The seats** (kSeats: eight plates for twenty ships, a maker's ships alike, dyed by turning the colours round the
  wheel, the screens' dark green left): Drakkar Redeemer; Danrik Lancelot; Duress Gawain; Heretic Pacifier (the
  user's); Faldari Goddard, Mk II dyed; Freij Progeny, Mk II dyed; Straith Franklin; Velacia Franklin dyed; Skecis
  Schroedinger, Mk II dyed; Kalrechi Lancelot dyed; Aurora Gawain dyed; rows 14..17 (the PR maker's) Franklin,
  Redeemer, Pacifier, Gawain dyed; the Military Light Pacifier dyed, the Ecantona Redeemer dyed.  All but the
  Heretic's are my choices.
* **The moving parts** (the user, 2026-12-23: "stick and throttle have to move.  The warning lams needs to work.
  The comm video needs to turn up in one of the displays"): the packer makes each a box of the plate's colours --
  the pilot's hand on the stick in its nine poses (art/cockpits/<ship>/stick, over the stick's socket), the throttle
  at eight settings (its foot stays, the handle leans: rvpack.py's throttle_lean), and the other state of the LOCK,
  master warning, COM, TARGET and afterburner lamps (retrovega/tools/panels.py's lamp_states on data/panels.json's
  controls).  cockpit_frame gathers their states at each of the flight's frames: the stick from the ship's turning
  (its nose's new way along its old right and old up; the game is steered by the mouse), the throttle from the
  speed (places a second; the dealer's speed figure x 0.111 is the top speed: a Straith's 350 = 39 a second =
  VELOCITY 200, its afterburner 76), LOCK while a ship has us for its target, the master warning with the armour
  under the flight's best or the shields under a quarter (blinking five seconds after the armour falls), TARGET
  with a target chosen, the afterburner past 1.15 of the top speed.  A comm (the game's box 8,6..112,126: title,
  picture 90 x 90 at 12,23, the caller's name) is known by its picture's lit points: lifted onto the right screen,
  solid, the bars then under the velocity on the left, the COM lamp lit, the game's own box blanked.
* **Its cost** (the user: "The browser needs to be optimized both with and without the cockpit being on"): the
  plate is kept in the window's own pixels with each row's covered stretches (a picture is a few hundred copies of
  rows), only the glass's rows are slid, and an instrument's copy on a screen is kept while the game's own points
  have not changed.  Measured on the page (headless Chrome, this machine): 48 flight frames a wall second on, 49
  off, the emulated time 100% of the wall's at the page's 35,000 cycles; at 200,000 cycles asked for (saturated: about
  80,000 a millisecond delivered) on 39-40%, off 41%.  A profile of a flight with the cockpit on: the core 36.5%,
  idle 26.5%, the instruments' copies 2.3%, the scaler 2.1%, the hooks' trips 1.9%.
* **The hooks' trips, cockpit or not**: the core's table of a 32-bit program's places is by an address's low word, and
  a flight ran other code with a place's low word 30,000 times a second (WCP2HOOKSTAT=1 with `!p2wallfps` counts
  each place's hits: c:3cd0a 11,700 a second, c:45d74 and the strategies' loop 6,800 each) -- each a trip out of
  the core in the browser.  Now the layer gives the core its places themselves (wc_net.h: wc_net_exact32, a hashed
  set; none while a `!p2watch` looks at every instruction), and the strategies' hook stands after the loop's test
  for an empty slot (0x3EE0E, not its top 0x3EDEF: 149 slots a frame, some thirty of them objects).
* Rig aids: `!frame` in Privateer 2 is the NEXT finished picture (the overlay on it); `!p2speed` (speed, stick,
  armour, shields, lock), `!p2hurt` (shields gone, a tenth of the armour), `!p2wallfps` (the flight's frames by the
  wall's clock between two calls), `WCP2COMMSHOT=<file>` (the picture kept as a comm comes on).  Seen natively:
  every seat; the views; ` off and on; the hand following the mouse four ways; LOCK and the master warning lit
  (Gawain); a comm on the Pacifier's right screen.  The Progeny has no master warning lamp; the damage plates and
  the many small displays are not used.

* **The look, the radar, the screens** (the user, 2026-12-23).  The look: the plates "look a bit cartoony but
  Privateer 2 is a bit gritty"; from contact sheets (~/dev/p2ships/cockpit-style-*.png) "the grittier one looks
  consistently better", the hand and stick with the "FMV effect ... Effect stronger is good and of course dimmed
  for the dark one", no tinted hand, the night one for "the two new ships", and "it will need to match with any
  painted-on damage effects".  The packer gives everything of a plate one look on the 640 x 480 (`look`: gritty =
  greyer, darker, cooler, grain, the lit lamps their own colours; night = nearly dark, only what glows; `film` for
  the hand: soft, low chroma, scan lines, grain), ten entries (the eight gritty, PACIFER-N and REDEEMR-N for the
  Military Light and the Ecantona); the hand has 40 colours of its own that take no dye.  The painted damage
  (art/cockpits/<ship>/damage, the plates clear of the three screens and of the controls, DAMAGE's order) comes
  plate by plate as the armour goes, all of it at three quarters gone.
  The radar: "the radar seems to fit in none of them. it gets cut off", "I think we gotta jam it into the round
  display somehow", "in front should be in the middle and behind should appear on the outer edge", "It needs to be
  perfectly cenetered in whatever artwork is there...the distance from the outside rim has to be exactly
  consistent".  The game's scope (a tilted disc with a stalk to each contact; the keys r, h, m did not change it,
  though the user's own picture shows a round one) is not lifted: the cockpit's is Wing Commander's, drawn from
  the objects (p2_cockpit_contacts: an enemy -- clan 4 or 8, or with us for its target -- red, another pilot
  cyan, a station white, a missile orange, the chosen one boxed, a convoy's flashing mark).  Its two lines are the
  packer's: the painted glass found in the art (the dark patch about the listed middle), the points 3 in from its
  rim all the way round and those halfway to its deepest point; a contact goes along its own ray's length (64
  rays).  A ship set above the nose shows above the middle, one to the left on the left (`!p2spawnrel`).
  The screens (the user's picture of a fight): the speed's number on a small window (panels.json's displays), the
  cockpit's own speed dial and bar driven by the speed (the dial's painted needle painted out; full at twice the
  top speed), our ship-and-shields picture on the survival display, the target's drawing and lines on the left
  large screen, a comm on the right; the bevelled bars float in the glass (the speed's two at the top, the two
  from under the radar under the gunsight).  The game's keys (the user's list): A / Z the next and the last target,
  W the nearest enemy, S the nearest friend, Alt+R the radar's kind, C comms, D damage, G guns, M missiles, B mines
  and decoys.  The game's windows down its right side (missiles 534,6; guns 534,126; mines 534,266; damage
  504,388 -- our ship's shields then at 388,384, else at 142,384), each known by its title's bar, go to the right
  large screen, the latest opened first (a comm's picture before them), the next to the left one when no target
  has it; the comms' lines (whom to call, what to answer) float at the glass's top left.  A piece made smaller
  keeps the brightest point of those it stands for (the user: "some kind of wireframe max filter"), and the
  target's lines stand at their own size where the screen has the room.  Seen natively: the target (W), each
  window, the comms' list.  The seats changed: the Straith, the starter, has the cramped Schroedinger ("Then the
  upgrades will feel fantastic"), the Velacia and row 14 it dyed, the Skecis and its Mk II the Franklin.
  V held (the user: "are there unused hotkeys we could have the users hold to read text or zoom in on it
  somehow"; the game has no I, K, L, P, U or V -- the keys' list at defkey.com): the target and what the right
  screen holds at the game's own size on a darkened ground at each side of the glass.  The page's keys say so.
  The game's own screens over a flight (Alt+H the hotkeys, Alt+D the diary, Alt+O the options, Alt+N the map; the
  user: "Let's fix d and other utility keys that make bring up displays or guides like checking the email") run
  no flight frames: the cockpit goes off them within half a second (it stood a second and a half), and they show
  whole (seen on the page: the hotkeys).  D is OUR ship's shields' picture (cyan, 388,384: the small screen's);
  the red one beside the target's box (142,384) is the TARGET's and stands beside its drawing on the left screen;
  the damage's list of lines comes only at times (not found what brings it).  The rigs' `!frame` gives a black
  picture of those screens (it is taken before they are drawn): `!shot` or the page's own picture shows them.
  The Schroedinger's plate "is considered looking a bit oily" (the user, who chose B of four on a sheet): what is
  brighter than 0.42 is pressed toward it (a third of the way kept), the lit lamps left (p2cockpits.py MATTE).
  The bars: all across the very top, the two from under the radar one each side of the speed's (the user: "center
  under the crosshairs is too distracting for play", "we can push all the bars across the very top").

## 6f. Not yet

* The 27 saved games whose missions start with a talk on a planet.  A pilot's own ship destroyed: the others see it
  vanish, not explode.  A destroyed ship's wreck is each game's own (a copy's end makes one more, told for a
  moment).  The others' ships move at the tellings' rate, not smoothed.  Pods and tractoring each game's own.
  Missiles between machines: not measured.

## 7. The rigs' aids

`WCP2MOVIES=0` (films ended at once), `WCP2_SPAWNLOG=1`, `WCP2FF=1`, `WCP2RAM=classic`, `WCP2SHIPS=classic`, `WCP2_SHAPELOG=1`, `WCP2KILALL=1`.  Key-script items: `!p2ships`
(the objects, the counters), `!p2spawn=<type>:<clan>:<dx>:<dy>:<dz>`, `!p2make=<type>:<dx>:<dy>:<dz>` (a copy),
`!p2aim=<type>:<s>`, `!p2hunt=<type>`, `!p2weak=<type>`, `!p2god=1`, `!p2stop=1`, `!p2steer=<type>:<c0>:<c4>:<c8>:<s>`,
`!p2nav=<n>` (then J), `!p2mission=<n>`, `!p2launch`, `!p2follow=<1|2|3>`, `!p2zap=<clan>`, `!p2slots`, `!p2variant=<row>[:<stage>]`, `!p2bp=<address>`, `!p2watch=<d|l>:<address>:<len>:<s>`, `!p2dump=`,
`!p2mem=`, `!p2r=`, `!p2w=`.  Clicks: `!mouse=<fx>:<fy>` is absolute (fractions of 640 x 480), `!button=0:1` the left
button; a hot spot wakes only on the pointer's motion.
