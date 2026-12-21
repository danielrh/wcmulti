# Wing Commander: Privateer in the multiplayer layer

The user's brief (2026-11-07):

> Many people yearn to play privateer multiplayer.  Unlike the other games privateer is very loosely coupled
> multiplayer.  Players need to be able to go wherever.  If they are somewhat near the same nav point, then they
> should spawn for each other.  We should allow up to 8 players in the same game.  We need to be sure not to break
> existing games like tie fighter retro vega or wing commander 1 or 2.  Since privateer operates so differently it
> will need to have the owner of the navpoint be a) someone who is present and b) of the present people someone with
> a mission objective at that nav point and host is the tie breaker.  That means if the host and 2 guests arrive at
> the nav point... the host's mission will fire first... once they all leave and if they all return then a guest
> will be chosen by order to own the nav point and simulate, and eventually all will have simulated the mission and
> the host will own it again.  If a player is on their own at a nav point, then it's all single player.  Basically
> whenever a player hits A or otherwise every 15 seconds players will broadcast their system and coordinates.  If
> they are close by they show up for each other and the lower player (or mission player if someone has a mission
> near by) will dictate the host.  The setup_wing_commander_privateer_1.01_cs_music_fix_(77119).exe is the file
> with all the privateer files -- people can purchase it from gog.com per usual.  It will need to extract and allow
> people to play together.  Privateer will also need a keyboard fix -- it didn't have the keyboard rampup that
> retrovega and wc1 and 2 did... so when you hit the key a bit it just hops over beyond the target, making it
> frustrating to aim possibly.  Note that if a player ejects cargo it should be tractorable by another character.
> Also note that if a steltek drone is following a player it should spawn but not more than 1.  And it should target
> the lowest player number in that region.
>
> Again it is imperative we do not disrupt the gameplay of other genres and types of games on this website since
> this one is pretty niche.

This document is the reference for what is built, what was found in the program, and the plan.  Status: the page
takes GOG's installer and runs Privateer and Righteous Fire, the arrow keys ramped (section 4), in rooms of up to 8
that say where everybody is (section 7), the pilots near each other seeing each other's ships (section 8); the nav
points' owners and the rest are the plan of section 6.  (Since 2026-11-27 rooms are open, of up to 32, pilots coming
and going: section 37; a computer put to sleep flies on in its room when woken: section 40.)

## 1. The game as installed

GOG's installer (152 MB, Inno Setup 5.6.2) unpacks to the game's own files and `GAME.GOG`, an ISO 9660 image of the
CD (157 MB: `PRIV.TRE` 89 MB and `RF.TRE` 73 MB, the two campaigns' data, plus fonts and a picture).  GOG runs it with
`imgmount d game.gog -t iso` and a menu that starts `priv.exe` (Privateer) or `priv r` (Righteous Fire)
(`__support/app/dosboxPRIV.conf`: machine svga_s3, memsize 16, cycles max, a Sound Blaster 16 on IRQ 5, EMS, XMS
and UMBs on).  `PRIV.CFG` names the archives (`=D:priv.tre`, `=D:rf.tre`); `SOUND.CFG` the sound card.

The programs: `PRIV.EXE` (8 KB) is Origin's loader: it always installs JEMM (`JEMM.OVL`, "ORIGIN EMS Driver" 4.31),
Origin's own EMS manager, as a VCPI client of DOSBox's EMS when there is one, and runs `PRCD.EXE` through DOS (this
said before that it used DOSBox's EMS: JEMM's protected-mode code at selector 18h is what runs; section 34).  `PRCD.EXE` (937,760 bytes) is the game: a
real-mode Borland C++ 1991 overlay program, as the Wing Commanders are (454 segments, 183 overlays, DGROUP at
paragraph 0x6E4D of the image), so `scripts/wcexe.py -e <game>/PRCD.EXE ...` disassembles it (`segs`, `dis`,
`refs`, `xref`, `str`).  It runs paged, in chained mode 13h (320x200, double-scanned to 400 lines, pixels 1.2 times as tall
as they are wide on the 4:3 monitors of its day; measured 2026-11-22, this said Mode X before; the key script's
`!frame=` is what the window showed).  Saved games are files named by the player: `<name>.SAV` (Privateer) and `<name>.PRS` (Righteous Fire).

The archives (`TRE`: a count, then entries of 74 bytes: a flag byte, a 65-byte path, offset, length) hold EA IFF
files: `DATA/SECTORS/QUADRANT.IFF` (the four quadrants, each system's name, position and bases),
`DATA/SECTORS/SECTORS.IFF` (per system: `SCTR` with its nav spheres `SPHR` and its encounter script `SCRP`, cast
and all), `DATA/MISSIONS/*.IFF` (the plot's missions, S0MA..S7MB), `DATA/TYPES/*.IFF` (every ship and object type:
`DRONTYPE.IFF` the Steltek drone, `CPODTYPE.IFF` the cargo pod).

## 2. The page

`web/gamefiles.js` registers `priv` (detected by `PRCD.EXE`, run as `priv`) and `privrf` (Righteous Fire, the same
directory, `priv r`), `image: "GAME.GOG"` (drive D), GOG's machine as `dosbox`, 30,000 cycles (natively 28 frames a
second in flight at that), single-player (`multiplayer: false`, `noFlight`) until there is a session.  Saved games:
`saves: ["*.SAV"]` (`*.PRS` for Righteous Fire): a registry `saves` entry may now be a pattern, and the page keeps
every matching file at the game directory's top (web/wc.js, `saveFiles`); games with plain names are as before.

## 3. The program in memory (src/cpu/wcnet_priv.cpp)

DOS loads `PRCD.EXE` for `PRIV.EXE`, so the layer knows where it is at once (`priv_program_loaded`): it checks
"Type PRIV to run Privateer" at DGROUP:0074 (the build GOG sells) and reads the command line for Righteous Fire.
Measured: loaded at 02A0, DGROUP 70ED, in our DOSBox with GOG's machine.  `g_game` stays `GAME_NONE` and the Wing
Commander layer's `DS` 0, as for TIE Fighter: nothing of Wing Commander's hooks applies; the dispatcher sends a hit
on a watched IP to `priv_check_hooks` while Privateer runs (wcnet_hooks.cpp), and `priv_watch_list` adds its places
to the table.  Its own test aids (key script): `!privds=<name>` (DGROUP to a file), `!privtrace=<name>:<seconds>`
(every instruction's CS:IP counted for that long: two traces, with and without a key held, found the controls).

What is known so far:

| place | what |
|---|---|
| seg226 (para 61E8) | the int 15h hook (AH=4Fh, the keyboard's scan codes): calls the far handler at dseg:4FDC |
| seg229:000E | that handler: the held-key table `dseg:69DE + scan code` (1 held), the key event queue (seg229:01E7 in, 023F out to dseg:6A45) |
| seg088:0B2E | the player's controls, once a frame (see section 4) |
| seg087:000D | clears the control record |
| dseg:13EF/13F0/13F1 | the control mode: joystick, mouse, keyboard |
| dseg:66B4 | the player's ship object (a near pointer: objects live in DGROUP's heap); 0 at a base |
| ship +0x00 | its vtable (0x20EF for the class of the player's and three others in Troy) |
| ship +0x06 | its type (a near pointer: "PLAYTYPE" for the player's) |
| ship +0x14 | its place: int32 x, y, z, world units (z up) |
| ship +0x21 | its attitude: 3x3 int32, 1.0 = 1 << 24 (an odd offset: the class is packed) |
| dseg:66B2 | the player's record in flight ("PLAYTYPE", "PLAYER"); 0 at a base |
| record +0x54 | a near pointer to the system's name (the game's copy: "Troy"), what the destination display shows |
| dseg:CA74 | the player's controller (vtable dseg:2A06, "PLAYPLAN"; its per-frame method seg088:0C62 calls the controls) |

Units: the world's are 256 to the game's metre (the destination display's "Range: 70515m" is the distance in world
units >> 8, by the game's own approximate magnitude, seg128:0296).  At 150 KPS the ship covers some 34,300 units a
second.  A nav sphere's radius in SECTORS.IFF is in metres (12,000 and 17,000 for nav points, 2,000 for a jump
point or a base).  The 19-byte `SPHR` records: an id, the system's id (QUADRANT.IFF's: Troy 0x3A), int32 x, y, z,
the radius (int16), then kind (2 a jump point, 1 a base or planet), what (a jump point's destination system),
the nav point's number.  Troy's Achilles is at 15,360,000, 0, -10,240,000, where a new pilot launches.

The world's objects live mostly in EMS (pages mapped at D000): the cockpit's gauges there are C++ objects in Origin's
own heap (paragraph blocks with a size and back link), "KPS" and "SET" with their numbers.

## 4. The arrow keys (src/cpu/wcnet_priv_controls.cpp)

The game reads its controls once a frame in seg088:0B2E: the control record (a far pointer at the controller's +2)
is cleared (pitch +0x06, roll +0x0A, yaw +0x0E, int32 each, 0x100 = the stick at its stop), then the mode's routine
fills it: the joystick's (seg088:0AEA), the mouse's (seg088:0B0C) or the keyboard's (seg088:0439).  The keyboard's
reads the held-key table and gives a held key the stop at once: Down +0x100 pitch, Up -0x100, Left +0x100 yaw, Right
-0x100, Home (keypad 7) -0x100 roll, PgUp (keypad 9) +0x100.  A tap turns at the full rate for its frames: the nose
jumps past the target.

The layer watches seg088:0BAD, the instruction after the keyboard routine's call (a root segment: a fixed place),
and writes the record again from the same table, ramped as Wing Commander's and RetroVega's arrows are: an axis held
builds from a ninth of the stop to the stop in a third of a second (a ninth more every 37 ms), Shift with it gives
the stop at once, the opposite key or letting go puts it to nothing.  Measured (28 frames a second): a held Right
gives -28, -28, -56, -85, ... -256 from the tenth frame on, where the game gave -256 from the first; a tap of 150 ms
-28, -28, -56, -85 (the game: four frames of -256).  Only the keyboard mode is touched (the mouse and joystick are
analog already).  `WCNET_PRIV_RAMP=0` leaves the game's own.

**A controller (2026-11-21).**  The user: "I tried using the joystick but I was given 3 bad options... if I selected
keyboard in the options menu the joystick was inert. If I select mouse, the joystick drove around the blue dot and so I
could press right for a bit and my ship would be truning right...but then to start turning left I would have to push my
joystick all the way past center to left...which was way too slow to steer. And if I selected "joystick" as the option
my ship was spinning around like absolute crazy--I think the joystick option is actually the right one but it wouldn't
let me control at all".  Why: the page never counted Privateer's flight as a flight (`wc_web_in_flight`), so a pad moved
the mouse as in a menu (the pointer keeps its place: the mouse mode turned until it was pushed back past the middle),
the keyboard mode reads no mouse, and the joystick mode read an empty game port: every reading timed out, the stick
read hard over (the record +131064 / -131064) and the ship spun.  The options' three buttons (seg037:0004, 0018,
002C) write the mode's three flags (ds:13EF joystick, 13F0 mouse, 13F1 keyboard) and nothing else.  Now the layer also
watches seg088:0BBD, where the modes' readings meet (not when ds:1142 or ds:23B6 is set: the frame then reads no
controls), and:
- a pad that is not built in (and a phone's touch stick) is a flight's stick (`wc_web_stick`, said every 16 ms, let go
  after 250 ms unsaid): it writes pitch and yaw, the stop being the stick at its end, in any mode; an axis an arrow is
  held on stays the arrow's (the keyboard's mode); its roll is the keypad's 7 (left) and 9 (right), ramped here in the
  mouse's mode, which reads no keys;
- the joystick mode with no stick on the port steers by the arrows, ramped (the spin gone);
- each pad is offered "Built in" too (the registry's `joystick`): the launch then puts stick A on the port
  (`joysticktype=none`, `timed=false`, as for Wing Commander), and when it comes onto the port the layer picks the
  options' JOYSTICK, as its button would; a mode picked later stays the pilot's.  The game reads it its own way: GOG's
  JOYA.DAT has it calibrated 0 / 64 / 128, the untimed port's readings, but with a dead band of 45..83 around the 64:
  measured (`!joy=x:0`, the record's yaw), nothing until 32% of the stick, then a jump, the stop at 80%.  So with a pad
  built in the page writes its own JOYA.DAT (`PRIV_JOYA` in web/gamefiles.js, `JOY=1 COPY=1 scripts/privrun.sh`): the
  band 64..64, 2 reads a step, and the emulator moves a stick off the centre by a read at least (`port_off_centre`,
  wcnet_hooks.cpp): the page's dead zone (4%) is the only one (the user, 2026-11-23: "we need to reduce the default
  deadzone in wing commander privateer and this to 4% --- I think 5% is too much dead air").  Measured: 5% of the
  stick turns 16 of the stop's 256, 10% 24, 20% 48, 40% 104, 60% 152, 80% 208, 100% 256.  Measured: button 1 the guns, both buttons a
  missile, button 2 with the stick sideways rolls and forward / back sets the speed (SET 150 -> 300); at a base the stick
  moves the game's pointer.
Measured natively (`!privstick=x:y`, the page's stick; `JOY=1 scripts/privrun.sh` and `!joy=`, the built-in pad; the
ship's matrix each second): half stick turns 40-47 degrees a second in the keyboard's, the mouse's and the empty
joystick's modes, built in 0.6 of the stick 46-52; at the middle each stops within the second; the arrows still steer
in the keyboard's and the empty joystick's.  The Pointer choice is now in the Controller list (the user: "the "Shown a
ring in flight" should just be Kbd + mouse (shown) (which is the default) and Keyboard + mouse instead of a whole
sepratae menu"): "Kbd + mouse (shown)" and "Keyboard + mouse" (the game's own: none), also changed while flying
(`wc_web_priv_pointer`).

## 5. The rigs

* `scripts/privnet.sh [seconds] [host's extra] [guests' extra]`: a host and guests (`PLAYERS=2..8`), each flown by
  privrun.sh's route, over TCP or a local lobby room (`LOBBY=1`, with build-lobby's emulator: `DOSBOX=`).
* `scripts/web-priv.sh`: the page's test (`ROOM=1`: a native host's room and the page its guest; `SEATS=8` with
  web-priv.mjs alone: the page hosting a room of that many, the lobby server's limit).
* `scripts/privrun.sh [seconds] [extra key script]`: one machine headless, booted, the opening skipped (Esc at 4 s),
  a new pilot (NEW at 0.14, 0.94; "joe" / "ace"), launched from Achilles's pad (the Tarsus at 0.45, 0.6, clicked at
  16 s): in flight in Troy at ~22 s.  `RF=1` Righteous Fire, `NOROUTE=1` from boot only, `PRIVDIR=` the game
  (default `privgame/`: the installer's top files and `GAME.GOG`).

## 6. The plan

The user's design, step by step; each step committed, tested and deployed as it is done, nothing of it reaching the
other games (Privateer's module is its own: `wcnet_priv*.cpp`, its messages its own, its page entry its own).

1. **Done:** the page runs it (installer, disc, saves), the arrows ramped.
2. **The map of the world in memory:** the player's system, position, attitude and speed; the nav points of the
   system and the one nearest; the objects in space (ships, cargo, missiles) and how the game makes and removes
   them; the player's missions and their nav points (the mission computer's list); the Steltek drone.
3. **Done (section 7) -- presence (rooms of up to 8):** a Privateer room; every player broadcasts its system, nav point and position
   when it engages the autopilot (A), jumps, launches or lands, and every 15 s otherwise; the overlay lists who is
   where ("ACE in Troy near Achilles, 4,000 km from you").
4. **Done (section 8) -- others in space:** a player in the same system within reach of another (the same nav point's sphere) appears
   as a ship of its own type in the other's game, flown by its own machine (place, attitude, speed sent many times a
   second while near, as RetroVega and TIE Fighter do).
5. **Nav point ownership:** the players present at a nav point have one owner, who simulates what happens there
   (the encounter, the mission's ships) and sends it; the others' games show it and do not make their own.  The
   owner: of those present, one with a mission objective at that nav point, the host first; when all have left and
   come back, the next of them by order, until each has had its mission there, then the host again.  Alone at a nav
   point, a player's game is single-player as it is.
6. **Shots and damage:** as TIE Fighter: the shooter's machine decides a hit, the owner of the ship hit applies it.
7. **Cargo:** a pod a player expels is in every present game, and the first to tractor it has it.
8. **The Steltek drone:** following a player, it is made at most once at a nav point (by its owner), and it goes
   for the lowest-numbered player there.

## 7. Presence (src/cpu/wcnet_priv_session.cpp)

A session of its own, as TIE Fighter's: the host is player 0 (the room's, or the TCP listener), a guest says hello
and is given its seat and the room's seats (`PrivHello`); the host relays a guest's messages to the other guests.
Where a pilot is (`PrivPresence`: flying, its system's name, its place, why) goes out when it engages the autopilot
(the A key in flight), jumps (the system's name changes), launches or lands (ds:66B4 set or cleared), and every
15 s.  The emulator's log (level 1; the overlay showed these until the user had it stopped, 2026-11-08: "it kinda
breaks immersion"; what the game shows is in section 11): "GUEST1 launched in Troy, 531 m from you (near)", "GUEST2 on autopilot in Troy, 680 m from
you", "GUEST1 is at a base", "GUEST1 jumped to Pyrenees", and every 15 s while somebody shares our system, "In Troy
with you: GUEST1 2,143 m, GUEST2 2,143 m".  Near = within 20,000 m.  The page: `maxSeats: 8` (the Players box
allows 8 for Privateer, 3 for every other game, as before), room codes PRV- and PRF-.  Measured: two native machines
over TCP, three in a local lobby room, a native host and a browser guest in a room of 8 (both ways, the page's
autopilot heard by the host), and on the live site a page hosting a room of 8 through the public lobby.

## 8. The others' ships (step 4)

How the game makes a ship, found by watching its calls (the key script's `PRIVWATCH=para:off,...` logs each call
of those places with its caller and arguments):

| place | what |
|---|---|
| seg099:0074 | `place(this, type far, cast near, appearance far, pos near, matrix near)`: spawn, the place and attitude set, the object added to the scene's list (`seg081:000E(ds:66CE, obj)`); returns the object.  Every ship at a launch and at a nav point comes through it (callers seg077:049C, the encounters; seg085:038D, the player's own) |
| seg111:07B1 | `spawn(scene ds:67F7, type far, appearance far, cast near)`: the type found or loaded (`seg111:0184`: `DATA/TYPES/<name>.IFF`), its factory (the type's second vtable, ds:2197: `seg053:064B`, a ship of 0x8F bytes), the appearance attached |
| seg053:064B | the ship's constructor: vtables at +2 (0x20EF) and +0x4C; what a near pointer to a ship points at is its +2 |
| ship +0x06 / +0x0E / +0x4C | its type / its cast name (8 bytes: "PLAYER", "MER_DP" a merchant, "MIL_DA" militia, "PIR_DA" a pirate: the AI's and side's file in DATA/AIDS) / its controller |
| vtable +0x8C | the attitude set from a matrix (copied to +0x23) |
| seg042:0944 | an AI controller's think (vtable 0x14A8), once a frame; returns AL 1 |
| player record +0x75 / +0x7E | the player's appearance ("CLUNKER") and type ("PLAYTYPE") |

The player ships: TARSTYPE / CLUNKER (Tarsus), ORIOTYPE / TUG (Orion), CENTTYPE / FIGHTER (Centurion), GLXYTYPE /
MERCHANT (Galaxy) -- the type an NPC of that ship is made as, and the appearance the player record names.

**Calls from the layer.**  At seg088:0B2E's entry (the player's controls: once a frame in flight, a root segment) the
registers are kept, the call's data put on the stack (SS is DGROUP there: the game passes stack addresses as near
pointers to seg099:0074 itself), the arguments pushed and a far return to that same entry, and the function
entered; back at the entry with the stack where it was left, its result is taken and everything given back
(TIE Fighter's way).  The cast name must outlive the call (the ship keeps a pointer to it): it is written into the
tail of the program's usage line at DGROUP:0074 ("..., or RF to run Righteous Fire.", which no flight reads).  Test
aids: `!privspawn=TARSTYPE:CLUNKER:MER_DP:dx:dy:dz` (a merchant's Tarsus beside us: the game made it, its target
display named it, its AI hailed "MAYBE WE CAN DO BUSINESS SOMETIME" and flew off), `!privpos=x:y:z`.

**Puppets** (src/cpu/wcnet_priv_session.cpp).  While another pilot shares our system within 60,000 m we send our
ship's state (`PrivState`: place, attitude, velocity from the last frames, appearance) at most 15 times a second,
best effort, relayed by the host.  A pilot whose state is fresh (5 s), in our system and within 30,000 m is a ship
in our game: made by `place` as the NPC type of its appearance, cast MER_DP, its AI held (its think returns at once),
its place and attitude written every frame from its last report carried on by its velocity (1 s at most).  Past
40,000 m or with its reports stopped it is parked far off (kept for its return); a new flight of ours (launch,
jump, load) forgets them all (the scene they were in is gone); a puppet the game destroyed is made again.  The
overlay says "GUEST1's Tarsus is in your space".  Measured: two native machines, the host stopped, the guest flying
out to 10 km and back: each saw the other's Tarsus, targeted as "Tarsus" at the right range throughout (3 minutes,
nothing amiss).  Open: shots between pilots (step 6), the cast (a merchant: shooting the other's ship counts against
the merchants for now), a jump with a puppet about (the starting Tarsus has no jump drive).

## 9. Nav point owners and the others' encounter ships (step 5)

**The owner.**  Every 500 ms the host looks at each nav point somebody flies at (a pilot's `nav` in its presence:
the sphere it is within, read at the frame from the system's sphere list, ds:66C2) and names its owner: of those
present, the ones with a mission there (their presence's `missions`, a bit a sphere: not yet filled, section 12),
else all present; of those, the lowest seat that has not owned the point this round; everyone having had it, a new
round.  The owner stays while it stays; a point left by all is vacant, and the next comers choose again.  The
decisions go out as `PrivOwners` (every 3 s, and at once on a change); a game that has no word yet spawns nothing
while another pilot is already there, the host's word first.  Alone, a game is single-player as it is.

**What an owner's game does.**  Its wings spawn as they would alone (seg077:0265, the encounter spawn, is let
through); a game that does not own the point returns from that spawn with nothing made ("nav 1's wings are pilot
1's to spawn, not ours").  Ten times a second the owner sends every ship in its scene list within 60,000 m of itself
that is not a puppet -- `PrivScene`: for each, the game's object address (its id), its type, appearance and cast
names, place, attitude, velocity (from its last two reports), alive, and its four armour quadrants -- to everybody,
best effort.

**The others' games** make each such ship as a puppet of its own kind (`spawn` with the owner's type, appearance
and cast, the AI held, placed every frame from the last report carried on by its velocity for a second at most),
12 at once at most (`kNpcCap`: a list has a cap), parked far off when 40,000 m away or when the reports stop for 3 s
(a parked ship of the same kind is taken over by the next one), killed by the game's own death (section 10) when
the owner says it is no longer alive, and forgotten at a new flight.  Measured natively, two machines, the host at
nav 1 first: the host owned it and its pirates came; the guest, arriving, made none of its own and saw the host's
("pilot 1's TALNWIMP (TALMIL, PIR_DA) is ds:9B4A here"), the pirate as the host flew it.

## 10. Shots and damage (step 6)

The shooter's game decides the hit (seg053:1206, the game's hit on a ship: the ship at [bp+0xA], the quadrant at
[bp+0xC], the damage at [bp-6]); when the ship hit is a puppet (another pilot's ship or one of its encounter ships)
the hit is sent to its owner (`PrivHit`: owner, id, quadrant, damage; the host relays), and the owner's game applies
it to the real ship by the game's own calls at its next frame (shields, then armour, then the display when the ship
is ours, then whether it is intact, then its death: a chain of calls each at a frame's entry, section 3).  The
puppet's armour follows the owner's reports (the scene's four quadrants, and the state's for a pilot's ship), so a
hit shows on both sides.  A ship's guns fired (seg120:0004, the weapons record's ship at +0xA) by a ship of an
owner's scene is reported (`PrivShot`, at most one a ship per 120 ms, best effort) and its puppet fires its guns in
the other games (the control record's fire bit, set for a frame), so that the others see the shots.  Ship-on-ship
bumps with a puppet do no damage (everybody launches from the same pad).  Measured: the guest's puppet of the host's
pirate killed the guest's Tarsus with hits forwarded to the host, 121 shots replicated.

## 11. Talking: the room's chat on the comm screen, and faces

A line typed at the 0 key's chat prompt (the layer's, as in every game) goes to the room (`Chat`); in a game where the
sender's ship is present it is said by that ship: the sender's callsign and the line written into the ship's own
copy of its cast (the cast's name at +0xA, 11 characters, and the text over the three RECV message sets' strings),
its pilot's line set to the first id of the neutral set with the timer at 0 and the hail's flags (`priv_ship_say`,
at the frame), and the ship's AI -- held, as a puppet's is -- let think for 60 frames (its guns kept quiet
meanwhile): the line is played only as the pilot's own think runs, and then the game's comm line under the cockpit
shows "GUEST1: HELLO FROM THE GUEST" for some 3 s (measured on two machines, both ways; with the think held nothing
showed though the sets were written).  Without the sender's ship about, the line goes to the emulator's chat line
as before.

The face is the pilot's choice: the page's Face box (Privateer only, remembered by the browser, changeable at every
launch; `WCPRIVFACE=<cast>:<head>`): a merchant (MER_DP), a militia pilot (MIL_AA), a Confed officer (CON_SA) or a
hunter (BOU_AA), each a woman (head 33 and over: the page sends 47 for the merchant, 33 for the others) or a man
(-1 or under 33); another machine's cast is taken only from those four.  A puppet is made with that cast.

**Where a line shows** (the user: "the lines of written text should go as text in the hud not in the vdu itself").
The game's comm line is one object, ds:67E4 (seg098): 01F9 takes a line (the speaker, the line, its kind), 03A0 runs
it every frame -- it makes the string "NAME: text" (02C8, +0xC) and its time (+0xF, 0x333) -- and the comm screen's
mode (ovr359) draws the speaker's face, copying the string to the cockpit's message bar under the screens.  The
speaker's comm record is its controller + 8 (seg042:0AA0): +2 the cast, +8 the face picture's frame, +0xA its voice.
The game picks the frame the first time the face is drawn (seg096:0168 -> seg097:007F): a random one of the cast's
frames (the cast's +2 first, +4 count; the last +6 of them the other head -- in all four casts the first a man, the
other a woman) and with it the voice, the cast's portrait id (+0xE, +0x21 for the other head).  With a voice, Sound
Blaster and SPEECH.PAK (the CD game's, ds:13EB and ds:6930 set) a line is played as the recorded speech of its kind,
another sentence than ours, the bar's text left out and the line ended when the speech does; and as the voice was
picked in the middle of our first line, that line ended at once (03A0 found a voice and no speech playing) and its
face never showed.  So `priv_ship_say` sets the frame itself (the first head, or the other's first frame for a woman)
and the voice to none (0xFF) before every line: from the first line on, the face on the comm screen and the text on
the message bar together for the line's 3-4 s (measured, one machine and two: "GUEST1: HELLO FROM GUEST ONE" under a
hunter's face, "HOST: HELLO FROM THE HOST" under a Confed officer's, both ways).  The text goes over the three RECV
sets' strings with their size kept (the rest spaces: a later, longer line is not cut to an earlier one's length;
measured 87/111/108 bytes, unchanged after "HI"); the bar shows a 48-character line whole.  Aids: `PRIVCOMMLOG=1`
(the comm object every change, the speaker's frame and voice), `PRIVSAYFACE=<head>` for `!privsay`,
`!privwatchctl=<offset>:<seconds>` (the instruction that changes a word of the last spawned ship's controller, with
the code trace; it found seg097:0126 writing the voice).

## 12. Limits: the game's near heap

The game's near heap is its own allocator (seg142:012B, not Borland's): a ring of free blocks from ds:3FF8 (a
block: its size at +0 with bit 0 for used, the block before at +2, the ring at +4/+6), first fit, nothing growing
it; a request with no block big enough is its error 1303 (seg050:0006, every code logged by the layer: "the game
reports error 1303"), and the program ends -- PRIV.EXE starts it again at its title.  `priv_near_heap` walks the
ring (free bytes, the largest block, the count; in the log's line every second).  Measured at Achilles: 17,284
bytes free as the flight begins, 15,202 once it settles; a Tarsus of ours with what its AI allocates some 850 bytes
(12 merchants spawned one by one, 16,966 to 6,698, the game running on at 13 ships with 6 KB free; 30 spawned 3 s
apart, the game ended at the tenth ship).  So a puppet -- a pilot's ship or an encounter ship of another's -- is
made only while the heap would keep 6 KB after it (`kNearReserve`, for the game's own wings, missiles and pods),
the pilots' ships first; what cannot be made is not shown ("no room in the game's memory for a pilot's ship ...:
not shown"), the mission going on with the ships that fit (the user: "It's ok if the limit is less than 8").  At
Achilles that is some nine ships of ours.  Nothing of ours is ever deleted: the game's own destructor (seg053:3540,
the vtable's second entry through the thunk 3BA7) on a ship of ours ended the game in every way tried (alone: its
error 0404; after the scene removal: the heap ring corrupted; with the owner word cleared: ended, no report), so a
ship out of reach is parked far off and reused by the next of its kind, and the test aid `!privdel=<mode>` stays
for another look.  The far heap (the EMS window: types, appearances, casts) has not been measured.

## 13. Cargo pods (step 7)

**The game's pod.**  X in flight expels the hold as one pod (seg036:0C90, from the hold's list: one pod a unit for
cargo of kind 0x29, else one pod of all; a ship's death makes pods the same way): type CDBRTYPE, appearance from the
commodity (RAWMAT for iron and uranium), name "CARGO" (dseg:13AA), vtable 0x1584; a ship's layout up to the alive
flag at +0x20 (the place at +0x14), then at +0x4B its cargo list -- a word, the first node (far) at +2, the last at +6;
a node {next far, record far}; a record 0x28 bytes at +0x10 of a 0x38-byte far block that begins with the commodity's
name ("Iron", 12 bytes), a word -3 and the block's own segment: the record's +0 points back at its block, +4 the
pod's type name, +0xD its appearance's, +0x16 the category, +0x17 the kind, +0x18 the units -- and at +0x56 the units
of all its records.  A pod drifts with the ship's velocity and a push, and lives some minutes (a counter at +2).  The
tractor beam (7,500 at the dealer's Repair and Upgrade; the new Tarsus's Shield Generator 1 sells for the same) is a
weapon of the W key's cycle ("W: Tractor beam", with the missiles; G cycles the guns alone) fired with Enter: held
on a pod 120 m ahead, the pod is drawn in within some seconds, its records into the hold, the pod deleted (measured
alone: the pod gone from the scene list; !privaim=120:1 had put the ship facing it, the matrix's second row being
"forward").

**Shared.**  Every pilot's `PrivScene` (the owner's with its encounter ships; anybody's with pods alone, nothing sent
when there is none) carries each pod of its scene within 60,000 m that is not a puppet and not taken: its id, type,
appearance, cast "CARGO", place and velocity, `pod`, every record's 0x38-byte block (`cargo`) and the `units`.  The
others make it by the game's own place as any encounter ship (within 30,000 m, the memory reserve kept at 256 bytes
a pod), then give it its cargo: for each record the game's far malloc (seg000:089D, a call for the block and one for
the node), the block written with its own address in the record's +0 and the word before it, the node at the list's
tail, the units at +0x56; placed every frame from the reports, no AI to hold, no armour, never killed: parked far off
when its owner stops reporting it (taken, expired, or the owner gone).  A pod puppet gone from our scene while it
was here and fresh -- our tractor beam took it (the game moved its records into our hold and deleted it) -- is told
to its owner (`PrivPodTaken`, reliable, relayed to the owner), who puts its own pod far off (never deleted: the game
lets it expire there) and reports it no more; the other pilots' puppets of it go stale and are parked.  So the first
to tractor a pod has it; two tractoring the same pod within the same instant would both have it (loose coupling).
Measured, two native machines: the guest's pod of 2 iron and 1 uranium made on the host with both records in the
host's own far heap ("Iron" 2, "Uranium" 1, 3 units), following the pod's drift.

**Base screens** (Achilles; the pad's "Main Concourse" at 0.93, 0.50): the concourse's Hangar (0.15, 0.45), Ship
Dealer (0.50, 0.45), Merchants' Guild (0.70, 0.35), Bar (0.70, 0.50), Mission Computer (0.80, 0.55), Mercenaries'
Guild (0.90, 0.30), Commodity Exchange (0.90, 0.50); a booth is left by a click at the screen's bottom (0.5, 0.96).
The exchange: BUY (0.24, 0.40) then the item picture (0.18, 0.22) a unit; SELL (0.12, 0.40); Next Item (0.39, 0.15),
Previous (0.39, 0.29); 2,000 credits to begin with, iron 46, uranium 403.  The dealer: Repair and Upgrade (0.60,
0.22), Purchase Orion / Centurion / Galaxy, Main Concourse (0.39, 0.08); its upgrade screen: SELL (0.15, 0.96), BUY
(0.30, 0.96), the next item (0.43, 0.80) and the previous (0.43, 0.68), the item picture (0.18, 0.72) buys or sells,
"Ship Dealer" (0.04, 0.29) leaves, the Software Booth (0.50, 0.25) sells maps.  For sale: Laser 1,000, Cargo
Expansion 5,000, ECM 3/2/1 30,000/15,000/5,000, Repair Droid 30,000, Jump Drive 10,000, Tractor Beam 7,500, Tungsten
Armor 1,500, Plasteel Armor 1,000, Afterburner 3,000, Engine Upgrade 1 10,000, Shield Generator 2/1 30,000/10,000, FF
Missile 100.  The new Tarsus sells its Laser for 750, Plasteel Armor 500, Shield Generator 1 7,500, 5 DF Missiles 10
each, Missile Launcher 7,500: a jump drive and a tractor beam are had for the shields and the launcher (the user's
recipe, "sell your mk2 iris and get a mk1 iris", read for this version).  Test aids: `!privscene` (every object of
the scene list: ships, pods with their records, the rest with their bytes), `!privaim=<metres>:<variant>` (our ship
put that far from the nearest pod, facing it), `!privkill`, `!privhold`.

**The video** (the user: "record the system in action to a video").  Two native machines recorded (`WCLAB=<dir>`
through privnet.sh's HOSTENV / GUESTENV), the host having sold its shields for a tractor beam, the guest having
bought three iron; both launch from Achilles, the guest's turn (left held 3 s) carries it across the host's nose at
some 100 m while its "HELLO THERE HOST" sits under the host's cockpit, the host's "WELCOME TO TROY" under the
guest's; the guest stops and expels the pod (X), the host turns to it (`!privturn=pod:40:24`), closes at 72 kps
(`equals` thrice) holding Enter, and the beam draws the pod in; the guest's game puts its own pod away.  Cut by
scripts/tfnet-video.py (1080x1920, the host above, the guest below, the two recordings lined up by their wall
clocks) into 28 s: `scratchpad/privateer-together.mp4`.  Frames of the game's comm line are found in a recording
with scratchpad/commline.py (the light box at the picture's bottom).

## 14. Mission objectives, the Steltek drone, the face (were open; section 16)

Mission objectives, the drone and the face on the comm screen were open here; they are done (section 16 for the
missions and the drone, section 11 for the face).  The search that came first: the Mission Computer (concourse 0.80,
0.55; the palm plate 0.72, 0.82; arrows 0.25 / 0.34, 0.82; Accept 0.47, 0.81; out at the bottom) gives missions such
as "ATTACK MISSION ... Retro ships at Nav 7" in Troy and rings the nav point in orange on the map; the sphere records
(ds:66C2) carry no mark of it -- the objectives are the accepted missions' own (section 16).

**A jump with puppets about** (the user's recipe read for this version: sell the Missile Launcher, 7,500, and the
Plasteel Armor, 500 -- not the laser or the shields, the launch point's encounter kills an unarmed Tarsus -- and buy
the Jump Drive, 10,000).  Found so far, alone and on two machines: the nav map (N) selects a nav point by its
numbered button at the bottom (the "1" button at 0.115, 0.95; a click on the map itself did not), Esc closes it, A
then flies the autopilot's cutscene and drops the ship 11 km from it ("Navpoint near"); the map's Nav 1 is sphere
id 0, where the jump object sits (JUMPTYPE, appearance JUMP, name "JMPPYRI", at 30,000, 40,000, 20,000 m in Troy);
the autopilot refuses while an encounter is about (`!privpeace`, a test aid, kills every ship of the scene but ours
and the puppets; the guest's puppets of them die with the owner's reports).  J pressed from 3-8 km out five times did
not jump: the ship flies past the point after the drop, so it must be steered into the sphere first (the next try:
`!privpos` beside it, world units = metres x 256).  On the two-machine run the host's flight ended of itself at
119 s, its heap at 16 KB and no error reported -- a death between frames, most likely (the jump point's own wing);
untested beyond that.

## 15. Stability: the game's memory, our calls, the limits (2026-11-08)

The user: "Highest priority is any stability issues.  We need to either solve them or limit the number of players such
that they won't happen."  Everything here was measured natively with rooms of up to 8 (scripts/privtests/).

**The game's near heap** is its own allocator (seg142:012B) in its 64 KB data segment: from the end of its static data
(`[0163]`, 6C04) to `0xFFF6 - _stklen` (`ds:620A` = 0x1000: the stack EFF6-FFF6), some 33.8 KB of which 17 KB are free
as a flight begins.  Nothing grows it, and a request no block can meet is its error 1303 and the end of the program.
More conventional or upper memory (fewer drivers, high memory) does not reach it -- it is inside the data segment --
and helps only the far heap and the overlays, which never ran short.  The only bytes that could be moved to it are
the stack's never-used bottom: painted at the program's load (`PRIVSTACK=1`), the stack never came within 956 bytes
of the heap's end through intro, menus, booths, conversations, autopilot, fights and deaths; ~500 of those (3% of the
heap) are not worth a silent corruption should a rare path go deeper, so it stays as it is.

**Watched** (every 1,000 instructions, the allocator's lock byte ds:4001 respected; the per-second log line): the
heap's free and its lowest this second and ever, the largest block, our puppets, the allocations (1,000-2,000 a
second in a fight, the largest 142 bytes, 1,593 once), the stack's headroom at each allocation (the game's own deepest
1,404 bytes over the heap's end; ours, inside our calls, never below 2,700), the scene's ships, the system; every
error the game reports (seg050:0006) with the heap's state; our own ship's death.

**Found and fixed:**
1. *Cargo multiplied.*  A ship dying in the owner's game died as a puppet in every other game too, each dropped its
   own pods and shared them: one death's cargo some N x N times in every game (the owner's heap went to 3,240).  A
   puppet's death now skips the game's cargo ejection (seg053:0C0B -> seg036:1692; the dying ship's allocation in DI,
   our pointer 2 bytes in): the owner's real pods are the only ones, shared.
2. *Puppets took local damage.*  A hit on another's ship was sent to its owner and applied here as well: under fire
   puppets died, exploded and were made again over and over.  A puppet takes no damage here; its owner's game
   decides.  A pilot's own destruction is told to the room (`PrivState.destroyed`, reliable) and its puppets die
   with it.
3. *Calls outliving their object.*  Each queued call of ours (spawns, the hit chain's calls with a ship's far damage
   model, a pod's cargo) carries a guard -- its ship or pod still of its kind, in the scene, its model the same --
   checked as it starts; a failed one is cancelled cleanly.  The queue is flushed at every flight change: a landing,
   a death, a new flight, a jump (a jump now forgets the puppets too: the game rebuilds the scene).
4. *More puppets than held AIs.*  The held-AI list had room for 16; 7 pilots and 12 encounter puppets need 19.  Now 32,
   and a puppet whose AI cannot be held is taken away again.

**The memory governor** (`govern_memory`, every frame).  A puppet is made only while the last 5 s' low stays 8,000
over its cost (600 a ship, 200 a pod), one at a time, 2 s apart, none within 10 s of a give-back; encounter ships
first (co-op: an enemy not shown still shoots).  Below 6,000 one puppet a second is given back (four a second below
4,500): moved far off, its AI let go, killed -- the game's own death path frees it, without cargo -- parked ones first,
then the other pilots, then encounter ships, the farthest first; pods are never chosen (a pod's death frees nothing).
And the game's own encounter first: when the owner's game is about to spawn one of its wings while our puppets have
squeezed its heap (the last 2 s' low under 9,000), the wing waits -- the game calls its spawn again every frame -- and
a puppet is given back; with none of ours left the wing spawns whatever the heap says, as alone.

**Measured** (8 players at Achilles' nav point, everyone firing guns and missiles at the nearest pirate; the owner
is the host).  Before the fixes, against 4 added pirates: guests 7,900-11,000 free at their lowest, the owner
3,240-4,760; the same fight with the owner alone: 6,672-7,714.  After:

| added to the natural encounter (3) | guests' lowest | the owner's lowest | the owner shows of the 7 others |
|---|---|---|---|
| 4 pirates (three runs) | 9,400-11,500 | 4,884-5,614 | 5-6 through the fight |
| 3 pirates, co-op | 10,250 | 5,302 | 2-7 |
| 5 pirates, co-op | 6,380 | 3,834 | none at the peak |
| 12 pirates, co-op | 6,650-8,570 | its game ran out (1303) | none |

The binding limit is the owner's game: a fighting AI ship costs it about 1 KB, a held puppet anywhere 450-850 bytes
(a ship type not yet loaded some 300 more, once).  With all 8 together the natural encounter and about 3 more ships
are safe, 5 more the edge; 12 more is more fighting AI than the game itself ever puts in one place, and its own heap
cannot hold them whatever we do.  Players spread over several nav points each have their own owner and encounter.
4 players: guests >= 11,160, the owner >= 5,276.  The game's own encounters (2-6 ships) are within this; anything
that adds enemies for a bigger room must keep under it.

**The jump test** (scripts/privtests/jump.sh).  Three pilots in Troy; one buys a jump drive (credits from the rig's
`!privcredits`, its laser kept), jumps Troy -> Pyrenees -> Troy 15 s after each arrival: 6 jumps, then J does nothing
(the fuel, the ship 163 m from the jump point); a second jumps with its third trip out and stays.  The host, 2 km
from the jump point, held at 17,830 bytes the whole time (the jumper's puppet parked and taken up again, never made
again); the jumper's heap at its arrivals 17,314 / 18,140 / 18,278 in Troy and 18,318 / 15,526 / 15,540 in Pyrenees
(the encounter it cleared there): no drift; the two in Pyrenees saw each other and its nav 0 passed to the second
when the first jumped home.  No error, no death, the program never restarted.  A jump is made from within 500 m of
the jump point (1,500 m: nothing); the jump points are scene objects (JUMPTYPE, named JMP<system>: Troy's JMPPYRI at
30,000, 40,000, 20,000 m; Pyrenees' JMPTROY at 25,000, 45,000, 15,000 m), and an arrival is beside the one back.

**The rigs' aids** (key scripts only, never the page): `!privcredits=N` (the credits, a 32-bit global at ds:655A),
`!privfind=V` (where a value lies in the data segment), `!privrelease`, `!privpeace`, `!privturn=pirate|ship|pod:
deg/s:secs`, `!privpos=x:y:z` (world units, 256 a metre), `!privscene`, `!privgonav=<sphere>|m<seat>[:<metres>]`
(into a nav sphere, or a pilot's first mission nav point), `!privarmor` (our damage model's words), `!privhit=<quadrant>:
<damage>` (a forwarded hit on ourselves), `!privsay=<name>:<text>` with `PRIVSAYFACE`, `!privwatchctl=<offset>:<secs>`;
`PRIVSTACK=1`, `PRIVCOMMLOG=1`, `PRIVMISSIONS=<sphere,...>`.  The tests: `scripts/privtests/load.sh` (PLAYERS,
PIRATES), `scripts/privtests/jump.sh`, `scripts/privtests/ships.sh` (PLAYERS: the four ships bought and outfitted) and
`scripts/privtests/mission.sh` (MODE=first|reserved: a mission's nav point with helpers), `scripts/privtests/escort.sh`
(the Oxford escort from a save, two machines).  More aids: `!privcredits` (read), `!privfollow=<cast>:<metres>:<secs>
[:<sphere>]`, `!privgopilot=<seat>:<metres>`, `!privkillhostile`; privrun.sh's `SAVE=<file>` (a save into the copied
game directory; the title's LOAD at 0.38, 0.94, the name at 0.31, 0.405, into the box at 0.31, 0.345, LOAD at 0.85,
0.345).  The per-second log's "pirates" counts every hostile cast (pirates, Kilrathi, Retros, hunters), as
`!privturn=pirate` turns on any of them; the missions line gives each objective's state byte.

**Cast names** (were open: every ship we spawned pointed its cast name at one shared scratch, so all read the last
written): now 16 slots of 9 bytes in a block taken from the game's own near heap at the program's load, a cast a slot,
the oldest slot taken over when all are used.

## 16. Co-op, missions, escorts, the drone, the four ships (2026-11-08)

The user: "See how many random encounters can spawn in addition to the 8 players.  This is mostly coop not PvP and
if no one can spawn when players are present then it may be boring"; "ensure that escort missions like Oxford
function with several helpers.  Also grant enough money for a test rig to buy each of the four ships and make sure
that the multiple players at the same nav works".

**The game asks once.**  A nav point's wings spawn as the player's ship enters its sphere: seg077:0265(wing far) once
a wing (measured: a refused wing is never asked for again on that visit).  So the owner is decided at that call by
every machine alike: the host's word when it has one, else the same rule (`choose_owner`) over who is there by
presences and fresh positions; `PrivOwners` carries each nav point's owner and who has had it this round (`done`).
The wing valve no longer refuses a wing for memory: our puppets are given back to make room (`make_room_for_wing`).

**Pilots flying together.**  A game deciding at the wing's call with no word from the host yet counts as present the
pilots inside the sphere by their fresh reports and, since 2026-11-09, those within 5 km of its own ship
(`pilots_with_us`): a formation crossing a sphere's edge together otherwise saw itself alone in every game and each
spawned the encounter (measured with four pilots arriving at Nav 4 together: the host's pirate wing and guest 3's).
After: four pilots gathered 4.5 km out and entering together -- every machine chose pilot 1, one wing.  (The nav
spheres' radii, now in the log: 12,000 m, the bases' 17,000 m.)

**Co-op extras** (more enemies for more pilots, made by the game itself).  As a hostile wing (cast PIR, KIL, RET, BOU)
is about to spawn in the owner's game, its ship array (wing +0x3B, near; the count at +0x53, 8 words at most) is
replaced by a larger one from the game's own allocator and the count raised: +1 for 2-3 pilots present or within
20 km of the sphere, +2 for 4-5, +3 for 6-8 (`extras_for`), as many as the heap affords (its last low minus 8,000,
1,200 bytes a ship).  The game then makes them as its own -- formation, orders, attack (measured: a pirate wing of
2 got 2 more and they attacked; at nav 6 the heap allowed 1); the old array is freed (seg000:03BA) at the next frame.
Ships placed by our layer instead (spawned and angered) only idled: no orders.

**Missions.**  The player record (ds:66B2) +0x5D holds 4 near pointers to the accepted missions; a mission's
objectives are at +0x2C (far, 5-byte entries: a far pointer and a byte; the count at +0x2E); an objective whose byte
2 is 9 names a nav point, byte 3 the map's Nav N (sphere N-1) -- read at the frame in flight (`missions_refresh`,
checked against the nav map's rings), sent in the presence (`missions`) whenever they change.  The owner rule prefers
a mission holder present.  Two more rules for missions (scripts/privtests/mission.sh):
- **Reserved:** a nav point that is a mission's of a pilot flying in the system is left to that pilot's game while
  it is not there (`kOwnerReserved`): a helper arriving first spawns nothing ("a mission's of a pilot not here yet"),
  since a mission's ships are made by its holder's game alone and a refused wing is lost.
- **The holder spawns:** at its own mission's nav point a holder's game spawns its wings even when another pilot
  owns it (its mission not yet known when that one came): the nav's own encounter may then stand twice, the lesser
  harm.
Measured, three machines (the holder's mission taken at the Mission Computer, PRIVMISSIONS=2 fixing the nav point:
the list is random): reserved -- the helper there first spawned nothing, the holder's wing (two merchants) came with
it and showed on the helper; first -- the host's own encounter and the holder's wings both, shown everywhere.

**Escorts: every game's own ships are shown.**  Every game now sends the others all of its own ships within 60 km of
it (not puppets), wherever it is -- not only the owner of a nav point its encounter.  A game that does not own the
nav point has no others there (its wings were refused; measured, a guest's scene was its puppets alone), so what it
sends is what came with it: an escort's ship, a mission's ship met at a nav point, pursuers.  The holder's game flies
them; the others show them as puppets and send their hits to it.  Measured: the holder's own merchant (an escort's
stand-in) shown on both helpers at Achilles, a nav point it did not own.  The Oxford escorts (the plot's third series,
S3MA / S3MC / S3MD: "Meet with ... at Oxford system, Nav 3 [or 1] and escort ... safely to Oxford") are reached only
late in the plot and were not flown; they are mission ships at a mission nav point, which these two rules cover.

**The Oxford escort, flown with a helper** (2026-11-09; the user's save OXFORD01.SAV with Masterson's series open,
loaded by both machines; scripts/privtests/escort.sh).  The holder takes S3MA from Masterson in Oxford's Library (the
pad's "Train to Oxford University" at 0.95, 0.45; the campus's Library at its top right, 0.88, 0.20; his lines skipped
with Esc, the hand's Accept): "Meet with Hunter Toth's ship at Oxford system, Nav 3 and escort him safely to Oxford",
objectives E0 (Nav 3), D5, D3 (Nav 4, Oxford; each entry's own byte turns 1 as it is reached).  The mission plays as
the user described it: at Nav 3 (sphere 2) the Drayman "toth" waits (the mission makes it itself: no wing call); the
talk is the comm (C), its list -- the base and the nearest ship -- "2" for Toth, and his menus in turn: "Hey, I'm no
Retro." / "Sir, I'm here to escort you to Oxford." / "Don't worry.  You're in good hands." (TOTH.IFF's PLOT sets);
"Of that I'm sure", and two Retros (talrelig, cast RETRO1) come ("Hunter Toth!  You are hereby sentenced to death for
your heresy!"); when they are gone, three more; then the autopilot home, Toth following at his own pace (some 165 m/s:
the autopilot leaves him 3 minutes behind), and the landing zone lands you.  Measured, two machines: the holder owned
Nav 3 (its mission's), the helper's game spawned nothing there; Toth and every Retro shown on the helper as the
holder's (its hostile count 2, 3, 0 with the holder's); the helper's hit on a Retro (175) applied in the holder's game;
Toth home, the holder landed, paid: 189,187 credits to 199,137 (10,000 less the landing's 50).  No error, no death.
The fight itself was the rig's weak part: its gunnery is a turn toward the nearest hostile and a held trigger, which
sprayed the helper (13 hits sent) and, left to it, the second wave killed Toth in 12 s and then the holder; so the
waves are ended by `!privkillhostile` (the game's own death for every hostile ship of the holder's game) after the
helper's real fight -- a won fight's stand-in.  Rig lessons: Oxford's own hostiles keep the autopilot from flying
(`!privpeace` first), a ship drifting into a base's landing zone cannot take the autopilot, the comm's list offers the
nearest ship only (with the helper beside the holder "2" was the helper: it joins after the talk, `!privgopilot`),
key names: `equals` for the throttle, W selects a missile, Enter fires it.  Two players who both take the mission each
get their own Toth and Retros (each game's mission makes its own; each is shown to the other): not flown.

**The Steltek drone.**  A drone (DRONTYPE, appearance DRONE, cast SDRONE) is shared by the game that runs it like any
own ship; one a place: a drone reported by a lower seat within 30 km of our own makes ours its puppet (`drone_adopt`).
Each second the game running it aims it at the lowest seat present within 30 km, by replacing the old target's ship
pointer and damage-model segment in its AI plan (far, the controller's +2; the words found in its maneuver records)
-- measured on pirates retargeted at the guest: hits on the guest 1 before, 51 after.

**The four ships** (scripts/privtests/ships.sh; 500,000 credits from the rig's `!privcredits`).  At Achilles' Ship
Dealer (concourse 0.50, 0.45) Purchase Orion (0.32, 0.71), Centurion (0.10, 0.35), Galaxy (0.67, 0.64): the
salesman's twelve-line pitch (Esc skips a line), then a hand, Accept (0.5, 0.9); the new ship waits on the pad.  A new
ship comes bare: no shields, no armour (its damage model all zero; the Tarsus 250 a quadrant), and the game's own rule
(seg053:1366 -> seg101:0C53: a quadrant's armour at 0 or less after a hit is death) kills it at the first hit through
-- measured, one forwarded hit of 20 killed a bare Orion; in a test of 8 bare ships 6 died at the launch's first
pirate.  So the rig outfits it as a pilot must: Repair and Upgrade (0.60, 0.22), the list's down arrow (0.43, 0.80)
to Tungsten Armor (the Orion's and Galaxy's item 8, the Centurion's 7) and then the best shield generator (the
Orion's 5, item 17; the Centurion's and Galaxy's 3, items 14 and 16), each bought by a click on its picture (0.18,
0.72); a gun needs a mount chosen (not bought).  The puppet of a pilot's ship is made by its appearance (TUG an
Orion, FIGHTER a Centurion, MERCHANT a Galaxy, CLUNKER a Tarsus).

Measured with the outfitted ships (no error, no death, the program never restarted anywhere):

| test | the owner's lowest free | the guests' lowest | shown |
|---|---|---|---|
| 4 pilots (Tarsus, Orion, Centurion, Galaxy), 3 pirates added | 7,540 | 11,734 | each the other three, as their kinds |
| 8 pilots (two of each), 3 pirates added | 6,434 | 9,924 | each machine all 7 others, as their kinds |
| load.sh again after "every game's own ships shown", 8 Tarsus, 3 pirates | 6,048 | 10,878 | 7 pilots and 6 encounter ships on every guest |

The last is no worse than before the change (section 15: the owner 5,302, guests 10,250): with nobody's escort about,
a game that does not own the nav point has nothing of its own to send.

**The video** (2026-11-09, `scratchpad/privateer-coop.mp4`, 44 s, cut by scripts/tfnet-video.py from the host's and
guest 1's recordings).  Four pilots from Achilles (faces: the host a Confed officer, woman; guest 1 a hunter, man):
guest 1's "HELLO FROM GUEST ONE" on the host's message bar under the hunter's face, the host's "WELCOME TO TROY
PILOTS" on guest 1's under the officer's; a Steltek drone made beside the group goes after pilot 1, the lowest seat
(the host's target screen, 1-4 km); the four gather outside Nav 1 and enter together, the host's game spawns its pirate
wing of 2 with 2 more for the four, and all fly it (the four Talons destroyed in 35 s).  The take's script:
scratchpad/vidtake.sh (`!privgonav` gather at 13.5 km, enter at 11 km, then 300 m; `!privturn=pirate`; the drone by
`!privspawn=DRONTYPE:DRONE:SDRONE`, removed by `!privpeace`).

## 17. Missions with several helpers; the page's fixes (2026-11-09)

The user: "now test with some of those defend nav point missions and a few other missions with multiple helpers"; on
the page: "I also don't see an option to select comm portrait", "0 also doesn't seem to do comms", "also zero music
here", "a random drayman I met had a male face but female voice".

**The same missions every run.**  The Mission Computer's offers come from the random numbers, seeded by the clock;
`WCNET_BOOTCLOCK=HH:MM:SS` (a rig's: src/ints/bios.cpp) boots at that time of 2026-01-01, and the lists are then the
same each run (measured twice, Oxford with the user's save and Achilles with a new pilot).  At 12:00:00 Oxford deals
2 ATTACK (CMF A), 3 CARGO (Troy), 4 DEFEND BASE ("Oxford in Oxford system seeks reinforcements ... strong Kilrathi
blockade", 3,890), 5 CARGO (Padre), 6 PATROL (Perry); Achilles deals 1 DEFEND BASE (Retros at Helen, 6,539), 2 DEFEND
BASE (Hector, 6,351), 3 and 4 CARGO (Newcastle), 5 ATTACK (Retros at Nav 5, 5,765), 6 SCOUT (Nav 7, 2,976).
Objectives (the missions line gives each entry's state byte, 1 when met): D0 a nav point to visit, D6 a nav point to
clear, E2/NN the base to land at for the pay (01 Achilles, 02 Oxford).  The Retros of these missions are cast COM_AF,
COM_DF, COM_SF ("This attitude not possible" but hostile): now hostile to the co-op extras and the rigs' aids too.

**Measured** (no error, no death unless said, the program never restarted):
- scripts/privtests/defend.sh: Oxford's defence, four machines from the user's save, the host the holder, three
  helpers.  The two Dralthi (KIL_AF) come with the launch, in the holder's game (its mission's nav point: the helpers'
  games refused their wings there and showed the holder's two, then their deaths); the attack ended (the rig's
  stand-in), every pilot docked: paid 189,187 -> 193,027 credits (3,890 less the landing's 50).
- scripts/privtests/missions.sh: two holders and two helpers, new pilots at Achilles: the host takes the scout and
  Helen's defence, guest 1 the attack at Nav 5; together to Nav 5, Nav 7, Helen.  Paid: the host 2,000 -> 11,465 (the
  scout 2,976 and the defence 6,539), guest 1 2,000 -> 7,715 (the attack 5,765); each nav point owned by its holder,
  the others' wings refused there; every mission ship, and its death, on all four machines; the helpers' hits (9 sent)
  applied in the holders' games.
- The escort (section 16) with one helper; the Oxford defence's helpers before the fix below, likewise.

**Found and fixed: dead ships kept alive in the others' games.**  A ship that died in its owner's game left the scene
before a report said it was dead, so the others kept its puppet: parked when the reports stopped, but alive and
hostile in their game for good.  Helen's defence ("when calm returns") was never met with another pilot's long-dead
Retro so kept in the holder's game (measured: the Helen Retro killed, the objective still 0; alone, met at once).  Now
a ship sent in the last 2 s and gone from its owner's scene is told dead (the receivers kill its puppet: "destroyed, as
its owner says"; a death told of a ship never shown makes nothing), and an encounter puppet with no word for 20 s is
given back (the game's own death, no cargo).  With the fix the defence was met (2,000 -> 11,465 above).

**The rigs' fighting.**  `!privturn=hunt` leads the nearest hostile by its speed, holds the guns when lined up within
2 km and nothing friendly is in the line, fires a missile every 4 s within 4 km and the afterburner beyond 1.5 km --
still no match for a Dralthi; `!privturn=stalk` puts the ship 350 m behind the nearest hostile (a test of what a hit
does), but by a base it carried helpers into the landing zone, which landed them (a defended base's attackers fight by
it: the holder hunting one landed too); so the fights are ended by `!privkillhostile` in the holder's game, after the
pilots' own shots.  At a base the autopilot will not fly ("Destination: Oxford"): the rigs dock by `!privgonav=<base
sphere>:0`.

**The page** (live): the Face box shows in a Privateer room (it sat in the room's row of choices, hidden for a game the
room does not fly); a TIE Fighter room code turns PRV when Privateer is picked (the codes' pattern lacked TF); the 0
key opens the chat prompt in flight (a Shift tap did too until 2026-11-10) (it opened only for Wing Commander's session; the room test types a
line and the native host hears it); the music plays (GOG's SOUND.CFG names music card 3, the "roland" driver: General
MIDI for Windows' synthesizer, none in the browser; the page's `prepare` makes it card 2, "adlib", the Sound Blaster's
OPL at 0x388: measured, the title's music at once); the help says how to talk.  Cast names: a slot is given to another
cast only when no ship of the scene points at it (a ship reads its cast's name again later: a slot taken from under it
gave it another cast's), else the puppet is not made.  The drayman the user met with a man's face and a woman's voice:
not one of our puppets with a chat line (those have no voice) nor a pilot's (those fly the four player ships); a ship
of the game's own, or another's encounter ship given another cast's name by the old slots.

## 18. A play test's batch (2026-11-20)

The user, after flying a room of two on the page: "the mouse cursor was black when I selected mouse play from the
alt-o options menu...it still steered the ship but was not available"; the guest's view of the host's fight (shields,
gunfire, missiles), ramming, enemies ignoring the guest, hits landing on the wrong ship, and friendly fire.  One commit
an item.

**The mouse's pointer.**  The game draws its own pointer (its shape blitter, seg191; DOSBox's mouse driver never draws
one): a cross with serifs in palette index 0x0F on an outline of 0.  0x0F is white on the bases' screens (58, 58, 59)
but nearly black on the options screen over a flight (Alt+O: 7, 6, 6), and in flight the game shows no pointer at all,
though the mouse flies the ship by where it is (seg088:02E5: the game's mouse x, ds:6A7E, 640 across, less the middle's
ds:3C5B = 320, over 10 is the turn; its y, ds:6A80, less ds:3C5D = 100, over 3 the pitch).  Measured by the video
memory and palette dumped on each screen (`!privvga=<name>`: DOSBox's chained 320 x 200, a pixel at
`linear[((a & ~3) << 2) + (a & 3)]`).  Now, by the page's Pointer choice (Privateer only, remembered by the browser,
`WCPRIVPOINTER=ring|game`; since 2026-11-21 the Controller list's "Kbd + mouse (shown)" and "Keyboard + mouse", section
4): "shown" (the default) draws TIE Fighter's amber ring where the mouse is while the flight
runs with the mouse flying (not over the options screen or the nav map: the frame stops there), and on a screen over a
flight where 0x0F is dark redraws the game's pointer white (its 0x0F pixels in the 7 x 7 round the cross's middle at
the mouse; the options screen's own 46 pixels of 0x0F, in its buttons' lettering, stay); "as the game has it" leaves
both as the game has them (the user: "if that's how the original has it then many purists may want it that way").
Measured, one machine each way: the options screen's pointer white over the grid, the MOUSE button and INVULNERABILITY
with "shown", black with "game"; in flight the ring at the mouse's place at (0.7, 0.3) and (0.3, 0.7) of the picture,
none with "game".

**Shields on the others' screens.**  A ship's damage model holds a quadrant's shield as an int32 at +0x31 + 6q, its
armour's int16 just after it (seg101:0CF0 takes a hit off the shield: the damage times the model's +0xA; 25,600 full on
a Talon and a Tarsus).  Only the armour went in the reports, and a pilot's ship sent neither, so a puppet's shields
stood full in every other game whatever its owner's game said (and a pilot's armour too): the target display showed the
guest a pirate untouched while the host's game had its rear shield down.  Now `PrivNpc.shield` and `PrivState.armor`,
`.shield` carry them, written on the puppet every frame (a report without them, an older build's, leaves the puppet's
own).  Measured, two machines, the host's pirate shot by the guest (scripts in the scratchpad: !privdmg, every live ship's
shields and armour at the next frame): the host's 25600 2734 25600 516 / armour 80 63 100 23, the guest's view of it
25600 2734 25600 962 / 80 63 100 23 (a report later); at the start 25600 x 4 / 80 80 100 90 on both.

**Explosions from nowhere** (the user: "sometimes I'd arrive at a nav point and get random explosions--I'm worried the
multiplayer somehow deleted craft that were overloading the system and treated them as explosions"; "one time when I
heard it though my pursuant was still following me").  The game's dead-ship handler, seg053:0A0B(this, scene, ship),
runs only for a ship whose alive byte is 0: its death begun (an explosion, the kill's credit at 0B6F when the pilot was
angry at us, its comm line stopped, the cargo) and, when its time is out, the explosion's sound -- 0x1B by seg246:089D
with no place given (0A5D) -- and its removal from the scene; a dead ship stays in the scene about a second (alive 0).
Measured with the sound recorded (WCLAB): a ship killed 50 km off is as loud as one 2 km off.  And the layer killed
ships far off: every puppet it gives back (the memory governor's, which also takes encounter ships near us when it
must; one with no word for 20 s; one whose AI cannot be held) is moved far off and killed so that the game frees it.
So when another pilot left (an autopilot, a jump, out of reach), 20 s later each of its ships we showed exploded
loudly in our game; and a ship left behind in its owner's game (its scene made anew at a jump) was reported dead and
exploded where we showed it.  Now:
- a puppet given back (`release_obj`: its object in the session's `quiet` list) dies without the sound (0A5D skipped
  to 0A73) and without a kill credited to us (0B6F to 0B9C);
- the owner's game notes its own ships' deaths (the dead-ship handler's entry, and a report of one not alive); a ship
  sent in the last 2 s and gone from its scene without one is reported `gone` (`PrivNpc.gone`), and the others give it
  back quietly; a dead one, as before, dies in place where it is shown (sound and all), or quietly where it was parked
  far off.
Measured, two machines (the guest's sound recorded): the guest's give-back of a puppet (!privrelease) silent; the
host out of reach (`!privgonav`), its two merchants given back on the guest 20 s later, silent (each a boom before);
one of the host's merchants taken out of its scene without a death (the test aid `!privunscene`, the dead-ship handler's
own removal) -- "gone from its owner's game: given back quietly" on the guest, silent; the host's pirate killed ten
seconds later -- "destroyed, as its owner says", the explosion heard.

**The shooter's game decides a hit; a copy's shot is harmless** (the user: the guest "didn't seem to take damage or
maybe took little"; "sometimes I got a very good attack on the enemy as the guest but the full whallop went to my
ally, almost as if the numbers were mixed up").  A ship of another machine's fires in our game when its owner says so
(`PrivShot`, section 10), so that we see its shots -- and those copies hit for real: in the host's game the guest's own
merchant's copied bolts struck the host's pirates on top of the hits the guest's game sent (measured, 32 a bolt
applied twice), and a copy can strike the host's own ship; in the guest's game the copies of the pirate's shots struck
the guest while the host's game sent its own hits on the guest's puppet.  The hit routine's hitter ([bp+0xE]) now gives
the ship behind each hit -- a ship itself in a bump, else its shooter by the game's own "who fired" (the vtable's
+0x14): a laser bolt's (vtable 0x2DE8) +0x25, the other bolt's (0x2F22) and a missile's (0x3160) +0x4C, the program's
only three projectile classes (a scan of its vtables) -- and `priv_session_hit` decides what our game keeps: a shot by
a puppet (a copy) nothing, and nothing is sent; a shot by our own ship or one of our game's ships on a puppet nothing
here, sent to its owner (`PrivHit.by_pilot` says whether our own ship fired it); anything else as the game has it.
Measured, two machines, the guest stalking the host's pirate (level 3 logs every hit with its shooter): the guest's
three missiles sent and applied in the host's game (the pirate destroyed by them), the host's militia's crossfire on
the guest's puppet (a missile and three bolts) sent to the guest and taken there once.

**Rams** (the user: "if the guest crashed into the ship it would take damage but the guest didn't seem to take damage
or maybe took little.  Moreover if the guest crashed into the host both would take damage but I thought the option was
that friend collisions were ignored or much reduced").  A bump with any puppet was nothing anywhere, so a guest ramming
the host's pirate came off free.  Now a ram is decided by the game whose pilot's ship it is (its own place is the true
one there): our ship and another machine's encounter ship -- ours takes its share here, the other's share goes to its
owner (the same pair in the owner's game, its ship and our puppet: nothing); two pilots' ships: nothing anywhere (the
pad they all launch from); our game's ships and another's encounter ships: nothing.  Measured, two machines (the test
aid `!privturn=ram`: our ship put 40 m ahead of the nearest hostile, nose to nose, every 2 s): three rams of the host's
pirate by the guest -- the guest's ship took 43+14, 46+17, 44+13 there, the pirate's 57+18, 61+23, 57+17 went to the
host's game and were applied (its rear shield 25,600 to 392, armour 100 to 63) and shown on the guest; then the guest
put 12 m from the host three times (`!privgopilot`): every bump between the two ships kept 0 on both machines, their
shields and armour full.  (No ram between pilots hurt before either; what the user saw was likely the copies' shots of
the previous item or the pirate's.)

**Enemies turn on the pilot who provokes them** (the user: "the enemy wouldn't really react to fire or comms from the
guest, so the guest was basically just pummeling the enemy without any risk to thsmelves").  The game angers a ship at
the player -- its pilot (the plan's +0x23) gets +0x19 bit 1 and +0x1A one more -- at a hit of the player's (seg053:1157)
and at a hostile line of the player's comm (measured: "Live or die.  Your choice." to a pirate, +0x19 FC to FE, +0x1A 0
to 1), in the guest's game on the guest's copy of the host's ship as on any ship; in the host's game, where the ship
flies, nothing of it happened.  Now every game watches the pilots of the ships it shows for others: a rise is told to
the ship's owner (`PrivHit.provoke`, damage 0, once in 2 s a ship), as is every hit of our own ship's
(`PrivHit.by_pilot`); the owner's game turns the ship on that pilot's ship (its AI's target replaced in its plan, as the
drone's is re-aimed: `turn_on_pilot`, once in 3 s a ship), and only from a target it has -- caught between maneuvers
with none, it is tried again each frame for 6 s; a ship after nobody (a merchant at peace) stays as it is, and its AI
may turn back later as it likes.  Measured, two machines (the guest a Confed officer's ship, so the host's pirate
starts on the host; `!privretargetpirates=1` makes sure): the guest's missile hit, "our PIR_DA turns on pilot 2's ship
(it was after ds:B924, the host): its pilot's shot", its AI's target word replaced; the pirate hit the guest's ship 0
times between the host's retarget (30 s) and the turn (39 s), 21 times after, each sent to the guest and taken there.
A taunt by the guest (comm, the pirate, "Live or die"): its anger 0 -> 257 on the guest, told, the host's game had it
("provoked by pilot 2") -- that pirate, spawned by a rig and without orders, held no target in its plan for the whole
time and was left as it was; an encounter's pirates on an attack run have one.

**Gunfire seen, within the game's memory** (the user: the guest "didn't see any gun fire at all in the arena from the
other ship"; then "I am worried we will overload the free slots with gun slots"; "the bolts should only be duplicated
when both players are in the same arena of sorts"; "a simpler rule could be that the weapons are only manifested on the
guest's computer if the one firing the laser had a ship that is on the guest's computer targeted.  I suspect the AI
always does that.  I suppose we should also fire for the actual player cannons"; "since players don't always target who
they mean").  Found: no copy ever fired.  A ship's guns fire in the game's weapons update, seg125:0158(weapons far,
scene, control record far): its AI branch (038A) makes the guns of the groups the record's +0x1E bits 3-6 name active
(each gun's +0x35) and, with bit 2, fires them through seg120:0004 (per gun: active, its group, its refire time, its
energy); an AI ship's think fills the record and calls the update, so a puppet (its think held) with the fire bit set
fired nothing (measured: a held pirate, 3 s, no bolt), and seg120:0004 called alone fired nothing (no gun active).  Now
a copy's shot is a call of the update for the puppet (its weapons record the ship's +0x4E, far; the scene ds:66C6; its
record the controller's +2) with the record's bits set for it -- fire and the groups the original fired -- and let go
after (measured: a held pirate, six calls, 36 bolts in the scene).  The shooter's game sends with each shot
(`PrivShot`) the groups its AI's record had (pirates fire 0x1C: groups 0 and 1; a pilot's ship sends none, and its copy
fires groups 0 and 1) and its target as the receivers know ships (`target_seat`, `target_id`: a pilot's ship, an
encounter ship by its owner and id; an AI's by its plan, a pilot's by its targeting system); a pilot's own guns are
sent too (id 0).  A receiver copies a shot when the shooter is within 3 km of its ship, and then: a pilot's always; an
AI ship's when its target is a ship shown here (ours, or one we show) -- its target not known, when its nose is within
20 degrees of a pilot's ship; and only while the copies' bolts alive in its scene are under 24 and its heap's last 2 s
stayed over 9,000.  A bolt is some 82-116 bytes of the near heap and lives a second or two.  Measured, two machines (the
host fighting its pirate, the guest 200 m off facing it): on the guest 71 copies fired, 9 left out; the copies' bolts
in its scene 5, 14, 20 (the host's ship's), 15 (the pirate's), never past 24; its heap's low 14,128 at the most bolts
(17,400 without); their hits on the pirate's puppet harmless there.

**Friendly fire, the host's choice** (the user: "I wonder if friendly fire off unless the guest and host had targeted
each other would be more friendly and easier to collaborate during a fight (could be an option similar to no damage from
friend collisions)").  The page's Friendly fire (Privateer, a room only, the host's counts as Collide's does; remembered
by the browser; `WCPRIVFF=targeted|always|never`, sent to the guests in the host's hello, `PrivHello.friendly_fire`):
a shot of our own ship's on a pilot's ship is sent to it (and hurts) only always, or -- the default -- when the two
pilots target each other.  The player's target is the targeting system's: a far object at the ship's +0x5A (its key
handler seg109:0A60 takes T, L, I), the ship targeted at its +0xC (its cheat key kills [+0xC]; measured: the host's
Tarsus there while the target display showed it); each pilot's state says whose ship it targets
(`PrivState.target_seat`).  The game targets the nearest ship by itself -- measured: two pilots launched together had
each other targeted at once, nobody pressing T -- so only a target taken with the T key counts (the one held within a
second of a T press, for as long as it stays on it).  Rams between pilots never hurt (above).  Measured, two machines,
the guest 350 m behind the host firing (the test aid `!privturn=stalkship`): before either pressed T, "our shot on pilot
1's ship does nothing (... not targeting each other)", the host whole; both pressed T at 40 s, each "on pilot N's ship",
the guest's missiles hit and were taken (the host's rear armour 250 to 202); with the host's "never", the guest's shots
did nothing even with both targeting.

**Found by the 8-pilot load test: the far heap broken by retargets (error 1407).**  With the batch above, the owner's
game reported error 1407 (seg143:0602: Origin's far heap check, seg143:054E, finding a block whose back link is not
the block before) and its flight ended, twice, seconds after its pirates were turned on pilots.  The retarget (the
drone's since 2026-11-08, `turn_on_pilot` now) scanned 1 KB from the controller's +2 and wrote every word equal to the
old target's ship or its model's segment -- but the controller's +2 is the control record, a 4-paragraph block (60
bytes of data: the stick, the fire bits, the pilot at +0x23; measured, its header FFFC), often the last block of its
heap region: the writes (measured at +740..+894) landed in the blocks after it and past the region's end marker,
headers' links among them.  Now the blocks after the record are walked as the heap's own walker does (the size at
seg:0000, negative in use; the next block's back link at +2 must be this one; free blocks stepped over; 1 KB at most),
and the target is a ship whose pointer and whose model's far pointer stand in one such block's data, written there
alone.  The controller and the pilot hold no pointer to the target, and the AI's data is not always after the record
(measured: the record the region's last block), so a ship often has no target found and is not turned: the enemy's
turn on a provoking pilot works only sometimes (the AI's own target field is still to be found in its think,
seg042:0944).  Also put back: the dead-ship handler's 0B6F block for a given-back puppet (a pilot angry at the player
taken out of the game's lists, seg026:0079 and seg013:0748; it was skipped as a kill's credit).  Measured after: the
8-pilot load test (8 Tarsus at Achilles' nav point, 3 pirates added, everyone firing) -- no error, death or restart on
any machine; the owner's lowest free 5,532 (as before), the guests' 7,738-8,660 (some 2-3 KB under before: the copied
gunfire), no guest gave anything back.  Test aid `!privplan` (the last spawned ship's AI blocks and the ships in them).

**No writes into the AI's memory** (the user, 2026-11-21: "This seems like a dangerous approach ... it's clearly caused
several bugs and who knows how many others"; "can we go with a simpler more minimal design ... within the games rules";
"I think we should still send it over the wire as proto"; "maybe rate limit it.  Perhaps only the first hit?").  Taken
back: the turn of an enemy on a provoking pilot and the Steltek drone's re-aim at the lowest pilot, both by writing the
AI's target (with the test aids that did it).  Every ship chooses its targets by the game's own rules, among all the
ships of its game, the other pilots' ships among them (as a merchant's, by the default face, pirates go for them:
measured, the host's pirate hit the guest's merchant-cast ship 25 times without any help).  What stays: a provocation
(our pilot's first hit or taunt of another's ship: its copy's pilot's anger rose here, read only) is told to the owner
(`PrivHit.provoke`), once a ship, and logged there ("pilot 2 angered our PIR_DA ... in its game").  The game's own
reaction to a hit is the player's alone (the anger code compares the shooter with ds:66B4), so a safe turn needs the
AI's own target field -- found in its think, seg042:0944, written only on a first provocation of a healthy ship by a
pilot whose ship is shown and whole: the next step.  (An AI ship firing at another AI ship, to see whether the game makes
it retaliate: not shown yet -- the trial's aim hit once in 22 s.)  Measured after: a two-machine fight, the guest's
missiles applied on the host, the pirate's hits on the guest taken there, the provocation logged on the host, no error.

**A provoked ship turned on the pilot, the game's own way** (the user: "lets do the safe target setting"; "only when a
guest specifically does something to a target and the target is in good health"; "Perhaps only the first hit?").  The
AI's think (seg042:0944) has its control record give it the pilot (near, the record's +0x23; the pilot's +0 its own
ship) and runs it (seg013:00AE); the pilot's +0x13 is its brain, whose +0x12 is the ship it is after -- copied each
think to ds:0E42 for the maneuvers (seg014:0B04) and chosen by the brain itself among the scene's ships (seg014:0538-
0760: candidates by distance and by its relation, seg014:1C83 -- to the player the pilot's own attitude, brain+0x6, which
the player's hits and taunts change; to any other ship the factions' table at ds:65B6 alone, 0 hostile, 2 neutral, 4 the
same faction).  It is always written through the game's setter of kept pointers, seg083:01AF(field, ship): the old
ship let go (seg083:0194), the new stored and the field registered in the game's list (ds:67FD: a count, a far array
of 200; full is its error 6281), cleared by the game when that ship is destroyed -- the bolts' shooters, the missiles',
the comm's speaker are kept the same way.  Measured: the player's hits on a merchant made its brain's +0x12 the
player's ship, the list's count 21 -> 22, and back to 0 / 21 when it gave up.  So a provocation (`PrivHit.provoke`, the
pilot's first hit or taunt of the ship there) is acted on at the owner's frame by calling that setter with the pilot's
ship (`turns_frame`), once a ship and pilot a flight, and only when our ship is an AI ship whose brain we can vouch for
(controller vtable 0x14A8, its pilot's +0 the ship), alive with every armour quadrant whole, the pilot's ship shown,
alive and within 5 km, the kept pointers under 180.  Per-ship anger exists for the player alone, so the brain chooses
again at its next think by the game's rules: a pirate stays on a pilot who is near and hostile to it by the factions,
and goes back to a nearer or angrier one (the host) otherwise; a ship friendly to the pilot's faction (militia to a
merchant's face) lets it go.  Measured, two machines: a guest's provocation from 2.5 km of the host's pirate (test aid
`!privprovoke`) -- "our PIR_DA turns on pilot 2's ship (... it was after PLAYER ...)", the brain's target the guest's
ship, then the host's again at its next look (the host beside it had shot it); the guest close, firing (copies of its
shots hitting the pirate in the host's game, harmless): the pirate's brain on the guest's ship from 42 s to the end,
its hits on the guest from 47 s (none before).  Test aid `!privbrains` (every AI ship's target and the kept pointers).

**A review of the batch before a showing (2026-11-21;** the user: "I'm very concerned that the crash was just papered
over and not fixed").  Read against the program: the scan that wrote the far heap is gone with every caller (no place
of the layer writes a block it found by searching; the writers left are fields at fixed offsets of objects checked by
their vtables), and the game's setter is what the commit says -- seg083:01AF(field, ship), near, the caller's stack
(its retf plain, as our call place needs): the old pointer let go (0194 -> 0121, the field's entry taken out of the
list), the new stored and the field's far address added (0073; the 201st is error 6281); a destroyed ship's fields
cleared by 00AD from seg030:0022.  The pilot has one kind of brain (seg013:00AE: none is the game's error 6021), so the
field is the same in every AI ship.  Three things of the copied gunfire put right:
- the shot's target sent with it was still `plan_target`, the walk of the far heap's blocks after the control record
  (read only, but up to a million reads for every gun an AI fired, and a target found only sometimes, so most AI shots
  fell to the aim cone): now the brain's target, the field the game keeps -- the user's rule as said;
- the weapons update launches a missile on the record's bit 1 (seg125:048C -> seg120:03E5, by lock state a held
  puppet does not keep), and the copy's write left that bit as it stood (a puppet let think for a comm line may leave
  it set): now cleared for the call, a copy fires guns alone;
- two more limits a copy leaves room in: the game's kept pointers (every bolt keeps its shooter there: no copy from
  140 of the 200) and our own queue of calls (16: no copy while 8 wait, so a hit to apply or a ship to make is never
  dropped behind a burst).
Measured after: the 8-pilot load test (3 pirates added) -- no error, death or restart on any machine, the owner's
lowest free 5,688, the guests' 7,844-8,514, five provoked pirates turned by the setter, the kept pointers at most 96
(the owner's), no call dropped for a full queue; two pilots and 5 pirates added -- no error, the kept pointers at most
108 (the owner's, its own ships' bolts).

**The bolt collector** (the user, 2026-11-21: "Could we have a garbage collector that cleared active gunshots randomly
if the limit exceeded 190? ... if we're already at 190 problems abound"; "favor other-machine bolts to remove and then
seconadrily non-player bolts ... but in the end the limit must be respected no matter whose bolt").  A bolt's update
(the laser's seg090:02EC, the other's seg091:0C27: the vtable's +0x24) keeps it while its age is within its type's life
and its alive byte (our pointer's +0x20) is set; the game clears that byte itself when a bolt hits (seg090:01D2) and
then takes it out and destroys it, its shooter let go of the kept pointers (seg090:035A).  So the collector only clears
the byte (`priv_bolts_retire`); nothing of ours frees or unlinks.  Each frame (`bolts_gc`), from 170 of the 200 kept
pointers on, enough bolts to come down to 160: other machines' copies first, then our game's other ships', our own
ship's last, at random within each; and the same when the near heap has under 4,000 free.  The marks are 170 and 4,000
(not the 190 first asked): they are read once a frame, and a frame of many guns adds entries before the next look (below).  Test settings: `WCPRIVBOLTGC=<n>|off` (the mark),
`WCPRIVCOPYSTRESS=1` (the copies' own caps lifted).  `scripts/privtests/bolts.sh`: PLAYERS (8) load the user's Oxford
save (a Centurion each), launch, are kept together and hold their guns, the copies' caps lifted.  Measured:
- the 8-pilot load test with the mark at 50: 3,700-5,900 bolts retired a machine, no error, the most kept 63;
- 8 Centurions, the collector off: no error, the most kept 159 -- the list is not what gives first: the near heap is
  (lows 4,300-5,300), and the memory governor then shows fewer pilots' ships (3 of 7), so fewer copies fire.  The
  200 were not reached by any fight tried; with the copies' real caps (24 bolts, none under 9,000 free) far less;
- 8 Centurions, the mark at 120: held at 126 at most on every machine, 445-667 bolts retired each (all copies);
- 8 Centurions and the 8-pilot load test as shipped (180): no error; the collector never ran in the load test.
- **the limit reached** (the user: "can you change refire rate and energy usage of laser for this test so we
  artificially get there"; "only have 4 centurions with rapid fire lasers just to test"): `WCPRIVGUNSTRESS=<n>` (the
  rig's GUNS=) divides every gun's refire delay (the gun's +0x2B; its guns a list at the weapons record's +0xE) and
  zeroes its energy (+0x33), and under WCPRIVCOPYSTRESS the memory governor gives no ship back.  4 Centurions, guns 6
  times as fast, the collector off: the host's game ended with error 6281 (the list 176 at the frame before, the heap
  622).  The same with the collector at 180 / 2,500: no error, but the heap down to 58 bytes; at 170 / 4,000, as
  shipped: no error, the list 175 at most, the heap's low 1,846, 1,623 bolts retired on the host (all copies).  None
  of the test settings is on unless its variable is set.
- **the soak** (the user: "The lowest free memory is kinda low.  Could our gc idea be leaving trash.  Should we run it
  20x as long and see"): `scripts/privtests/boltsoak.sh`, the rapid-fire stress for 22 minutes, the guns held in 20
  bursts of 40 s with 20 s of rest, the list and the heap read at each rest.  With the marks above and 8 bolts over the
  shortfall a run: no trash (the host back to 14 kept pointers and 17,276 free at every rest), but one guest's game
  ended at 10 minutes with error 1303 -- 800 bytes free, the largest block 134.  So the collector now reads the heap's
  largest free block too (under 1,500 counts as low) and, when low, retires enough bolts to come back to 6,500 free.
  Measured after, the same 22 minutes: no error on any of the 4 machines; the host at 14 kept pointers and 17,352
  free at each of its 20 rests; 24,600-29,100 bolts retired a machine (all copies); the worst second's free 1,182-
  1,910; the list 178 at most.  The 8-pilot load test as shipped: no error, the collector never ran (the owner's
  largest block never under 7,070).

## 19. The game's own frame rate (2026-11-22)

The user, on the high-resolution picture's plan: "we need the full framerate"; "I think it's 20 or 30 fps back then";
on what was found: "the joystick thing seems like a major waste--- probably setup incorrectly or something".

**The cap.**  The flight's loop (seg075:062B) starts a frame when more than 20 ticks of the game's 600 Hz clock
(ds:3636) have passed since the last: 21 ticks, 28.57 frames a second.  The frame's time (ds:277C ticks, ds:2768
seconds, both 24.8, at most 140 ticks) scales what moves, a gun's refire (seg125:00DE) and a bolt's life
(seg090:0300): a faster frame rate is no faster game.

**What kept it under the cap.**  Not the drawing (an eighth of a fight's frame): the game port.  Once a frame
seg108:0028 -> seg133:008E reads every input device, and the port's turn, seg133:0081, is the one reader that does
not first ask whether a stick is there (seg235:035C).  Without one the timeout stays at its uncalibrated 16,383
reads (seg235:037B; JOYA.DAT, which makes it 140, is loaded only for a stick found at the start: ovr397:0991): 704,000
of the 1,051,000 cycles a frame has at 30,000 a millisecond, every frame, whatever the controls.  It is the game's
and no setting's: GOG's own joystick section, joysticktype=none and a directory without JOYA.DAT all read 16,383
times (GOG's cycles=max hides it); with a stick, 140 times and 28.6 frames a second.

**The fix** (`empty_port_poll`): at seg133:0081, with no stick found at the start (ds:6A96 both 0), the call returns,
having made the copy of the reading that it makes (ds:6ABC, 6AC0; the reading itself, ds:6A8A, is the start's: an
empty port always reads the same).  With a stick nothing changes.  `WCPRIVEMPTYPORT=game` keeps the game's poll.

Measured at 30,000 cycles, natively:

| | the game's poll | fixed |
|---|---|---|
| one pilot, empty space | 28.6 | 28.6 |
| one pilot, a fight | 21.7 | 28.57 |
| eight pilots (load.sh) | 17.2-19.8 | 25.6-27.9 |
| the port's state in DGROUP | | the same, byte for byte |

Frame rate costs no near heap (the user: "it's just sleeping less-that should not consume additional memory"): one
fight at 13.9, 17.6, 22.3 and 28.6 frames a second averaged 14,077-14,586 bytes free with no trend; what a frame
allocates it frees.  load.sh both ways: no errors, the guests' lows 6,730-8,374 before and 8,210-8,694 after, the
host's 6,530 and 5,454.

## 20. The high-resolution picture (2026-11-22, off by default)

The user: "our audience wants an uprezzed version of privateer, selectable from the play menu (will be on by default
when it's ready but now a checkbox that's off by default) ... for things like 2d art this means drawing 2x2 pixels
instead of 1x1, but for the in-flight screen it gives an opportunity to draw larger versions of the sprites"; "the
ratio should be identical to what the original players of privateer saw"; "lets keep them blocky but use the highest
res art available in the game"; "backtick would be very useful"; "lasers at very high resolution ... Target brackets
and hud lines should also be uprezzed to only draw single pixel wide"; "the actual resolution of the cockpits can
remain low", their edge smooth.

**How the game draws a flight.**  Every pixel of the scene and the instruments goes into one buffer in memory through
the graphics library's routines; seg205:0002 then copies a list of spans (x, y, count; FFFF ends), the cockpit's
window and screens, to the screen; the cockpit was drawn to the screen once.  The game runs paged: linear A0000 is
memory of its own (that buffer is there, BBBE:0004), and the screen is linear 100000 (FFFF:0010), physical A0000.

| entry | what | arguments after the bitmap record |
|---|---|---|
| seg180:0008 | fill | x0, y0, x1, y1, colour |
| seg181:000A | clear to the clip | colour |
| seg182:0008 | copy (the source's record first) | the destination's record |
| seg183:0004 | ellipse | x, y, rx, ry, colour |
| seg184:0002 | line | x0, y0, x1, y1, colour |
| seg185:000A | pixel | x, y, colour |
| seg186:0000 | rectangle | x0, y0, x1, y1, colour |
| seg187:0004 | shape in one colour | x, y, shapes far, index, colour |
| seg188:0008 | shape | x, y, shapes far, index |
| seg189:0008 | shape scaled, translucent | x, y, shapes far, index, sx, sy, tables far, first colour, count |
| seg193:0006 | shape scaled | x, y, shapes far, index, sx, sy (8.8, negative mirrors) |
| seg202:0ECE | shape turned and scaled | x, y, shapes far, index, degrees, scale 8.8, flags (10h mirror x, 20h y) |
| seg116:000E | polygon through a table | corners, corners far (22 bytes each), table far |

A bitmap record is segment, row table, clip x0 y0 x1 y1.  A shape is mirrored first, then turned clockwise, in the
game's own pixels (no correction for their shape).

**The picture** (src/cpu/wcnet_priv_hires.cpp).  Each of those calls on the flight's buffer is drawn again at its
entry, from its arguments, at 640 x 480: the ships from their whole art sampled at the fine pixels (blocky close up),
the lasers' triangles from the corners the game computes to 1/256 of a pixel and then rounds (seg091:05D7, 0621),
lines, rectangles and the crosshair a fine pixel wide, the rest in blocks (a game pixel is 2 wide and 2 or 3 tall).
At the span copy that picture is frozen; at the VGA's frame it shows wherever the screen still holds what was copied,
with the spans' edge smoothed; everything else is the game's own pixel.  The game's memory is never written.  The
hooks run inside the CPU's core (wc_net_hook_exit in the browser): they read only by checked reads and never wait.

`WCPRIVHIRES=1` at the launch, `wc_web_priv_hires` while flying (the page's "High resolution (2x)"), the ` key flips.

**Where the game puts a turned or scaled shape (2026-11-30).**  The user, after WC1's "double hull": "Does priv suffer
from the double hull problem. I thought I caught it for a fraction of a sec".  Measured in flight (the buffer's change
over each call against H's drawing of it): the library turns, mirrors and scales as the picture does, but an unturned
mirrored shape comes out two game pixels further along each mirrored axis, and one at a right angle two and a half --
the same as WC1's SUPERTM.DRV, the library's older build (docs/wc-hires.md).  The picture never shows the game's
pixels beside its own, so no ship was drawn twice in a frame; but a ship whose view flipped between a mirrored one and
not hopped two pixels, off its target box by as much.  Now each turned or scaled shape is drawn into a canvas and put
into H once the game has drawn the call (its next call into the library, once returned: not one the routine makes
itself, found by the stack), where the game's pixels changed, when that is a game pixel or more from where it was
drawn (the middles, then the colours matched a fine pixel at a time; a haze's by the middles alone).  Nearer, it stays
where it was drawn: matching then only trembled a ship's place from frame to frame.  `WCPRIVPLACE=1` logs each move
and the time spent (natively 10-90 ms in 2,000 shapes).

**A VGA frame in the middle of the game's copy (2026-11-30).**  The "fraction of a sec": the picture is frozen at the
copy's start; a VGA frame that comes while the game is still copying (measured in WC1: 2-4 in 100 of a flight's) found
the rows not reached yet holding the frame before, and showed them as the game's own pixels next to the new picture's
-- the old ship blocky beside the new one, for a seventieth of a second.  The picture of the copy before is kept too
(the two swapped at each copy): a pixel still holding that copy's shows that copy's picture.

Still to do before it is the default: the landing and takeoff scenes' bases from the flight's larger art
(LTOBASES.PAK's small copies have it 1.6-2.5 times as large in APPEARNC for six of ten), the radar's rings as lines,
the other cockpits and views gone through by eye.

## 21. Fights at the full frame rate: native twins, the wait idled (2026-11-22)

The user: "we need the full framerate--this may require some routines that are hooked by dosbox just similarly to
retrovega has it"; "lets use that oxford savegame as a good stress test for a fight--I'm worried that's where we get
serious lag and need to optimize drawing routines".

**The Oxford stress** (the user's save, a Centurion at Oxford; scratch rigs: launch, Oxford's own traffic, 0-8 more
pirates, guns held, a missile every 3 s): at the page's 30,000 cycles a fight of five more fell to 19-21 frames a
second.  The profile of it (the emulated cycles by routine, 18 s): drawing a sixth; over half the collision tests' and
the AI's vector maths -- seg039:00D4 a pair's set-up, seg115:02DD a length (seg115:0133 / 0217 to bring a vector into
range, seg095:0247 its root, seg128:02F6 a 20-step bit-by-bit square root: 13% alone), seg095:02DC an absolute value,
seg128:0296 / 0390 / 0450, seg115:0962.  And in quiet space two thirds of the emulated CPU spun in the frame wait
(seg075:062B).

**The twins** (src/cpu/wcnet_priv_native.cpp): twelve routines -- those ten and the two plain copies, seg181:000A (a
bitmap's clip filled) and seg205:0002 (the spans to the screen).  At a routine's entry the twin works out everything
it would leave: what it writes, all its registers (the high halves too), and its own stack below the stack pointer --
its pushes, locals, return addresses and its callees' frames, because the game reads such stack later (poisoning that
stack after each call in a scratch build made a run diverge within 20 s; poisoning the flags did not: no caller reads
them, and they are not made).  It writes all that and returns as the routine's retf.  A routine whose code is not the
file's (DOS's relocations taken off), memory not mapped, operands overlapping, the game's own error, a loop that would
not end, more than the twin's caps: the game's own code runs.  WCPRIVTWINS=0 the game's code, =check the game's code
with the twin's answer compared at each return.  The wait: while its clock has not moved on, the slice's remaining
cycles are skipped, as a hlt's are (WCPRIVIDLE=0: the spin).

**How they were checked.**  Each twin against the executable's own bytes run by unicorn on random inputs and random
stack (scratch twindiff.py, in design/privateer-hires/research): every register, every byte written, the 128 bytes of
stack below the entry -- millions of calls, none differing; two bugs planted on purpose were each caught at once.  In
the game, the check: 15 million calls in Oxford fights compared, none differing.

**Measured**, natively at 30,000 cycles:

| | the game's code | the twins |
|---|---|---|
| Oxford, 5 pirates more, solo | 26.5 (19 the worst second) | 28.6 (28) |
| Oxford, 8 more, solo | 25.7 (18) | 28.6 (27) |
| Oxford, 7 more, a room of two (the host) | 26.9 (13) | 28.6 (28) |
| eight pilots, load.sh | 25.6-27.9 | 27.8-28.6, no errors |

**The near heap at the full rate.**  The user doubted that frames could cost memory ("it's just sleeping less").  An
ordinary fight's use does not change with the rate (section 19).  But with seven pirates more than the game itself
puts there, solo, the game's own code at the full rate -- given 60,000 cycles, no twins -- ran out (error 1303 at 51 s;
the same fight at 26 frames a second did not): the AI's shots are per frame, and a heap of 17 KB holds only so many
bolts.  In a room the bolt collector (section 18) holds it: the room of two above, its host's heap never under 3,100.
Solo is the game as it is (section on rooms of one): nothing more is done there, and the game alone never fields that
many.

## 22. Privateer as it was, and the picture's code unloaded (2026-11-22)

The user: "is there a way on the website to run privateer without high res code loaded at all in case it causes an
issue?"

* Until the high-resolution picture is first wanted (the page's box, WCPRIVHIRES=1, or the ` key) none of its code
  runs: its places are not watched at all.  The box ticked during a flight or the key pressed watches them from the
  next instruction, and the picture follows a frame later.
* `?privclassic=1` on the page (WCPRIVCLASSIC=1 natively): Privateer as it was before this day's work -- no
  high-resolution picture (the box greyed out, the ` key inert), no native twins, the frame wait spun and the empty
  game port polled as the game does.  The 4:3 shape stays (the page's).  Measured: an Oxford-type fight at 24 frames a
  second (the twins' 28.6), the picture 640 x 400, none of the picture's places watched.

## 23. The radar as line art, and every cockpit and view looked at (2026-11-22)

The plan's step 5 and 6.  The radar's art is one shape a frame, drawn by segment 0x13AE (the radar's: it draws that
shape, the blips as pixels and some lines, nothing else, in every probed frame).  In the high-resolution picture its
most common colour (the screen's black) stays in blocks and each other colour is line art: a pixel joined to its
same-coloured neighbours by one-pixel lines (the two-tone rings stay two rings; joining any colours made a mesh of
them, thinning the bitmap made combs), and a pixel in no chain of its own colour (the side gauge's two-tone bar, a
line's end) reaches halfway to each neighbour of another ink, so that bar is a line and not dots.

Looked at with the picture on and off (scratch rig views.sh: a new pilot buys the ship, outfits it, launches, two
pirates, guns fired, each view key, the nav map): the Tarsus, Orion, Centurion and Galaxy, F1-F4 (front, left, right,
rear), F7 (the missile camera's notice), F8 and F9 (outside cameras), the nav map.  The radar is the same art in all
four; the window's smoothed edge follows the Centurion's and Galaxy's curved canopies; the red flash of a hit (the
palette's colour 0) shows in the picture as in the game's (paired !shot / !frame every quarter second).

## 24. The landing and takeoff scenes' bases from the flight's art (2026-11-22)

The plan's step 7.  The scenes (MIDGAMES\LANDINGS.IFF, TAKEOFFS.IFF) do not go through the flight's frame: they draw
with the plain shape routine (seg188), unscaled, into a buffer of their own, and copy it to the screen with their own
code (a trace of a takeoff: 98% of the time in a wait loop, the drawing in seg188, no seg205 copy).  So in the
high-resolution picture they were the game's picture made twice as large.  Their base is one of LTOBASES.PAK's ten
small pictures; six are small copies of a base's flight art (APPEARNC\*.IFF, its SHAP: four quarters laid over each
other), 1.6 to 2.75 times as large there:

| LTOBASES | small | flight art |
|---|---|---|
| 1 | 132 x 79 | REFINE 219 x 132 |
| 2, 4 | 83 x 67 | ROIDBASE 209 x 184 (Achilles) |
| 3 | 84 x 70 | AGRIC 182 x 170 (Helen) |
| 6 | 89 x 72 | DETROIT 184 x 150 |
| 7 | 141 x 81 | DERLCT 225 x 128 |

(0 and 8 are other planets than the flight art's, 5 and 9 other stations: theirs stay the game's.  The pairs were
matched by eye with design/privateer-hires/research/bases.py; each size is checked as the files are read, a pair not as
known left out with a line saying so.)  The first time a scene draws a shape of a small base's size (the high-resolution
picture wanted), PRIV.TRE is read through the drive that has it (the CD image, drive D: DOSBox's own file objects, not
the game's handles): LTOBASES.PAK and the five APPEARNC files ("the landing and takeoff bases: 6 of 6 from the flight's
art").  A shape the scene draws is matched by its decoded pixels; its place is noted, and at the compose, if 90 in 100
of that small base's own pixels are on the screen where it was drawn, each of those pixels shows the flight's art over
the same box (nearest, blocky: the user's ruling), and anything else (the ship passing in front, the screen's edge)
stays the game's.  Measured: Achilles' takeoff and landing (ROIDBASE, also cut off by the screen's edge) and Helen's
landing (AGRIC) show the flight's art in place, colours right, the Tarsus in front of it.

shape_of's run-length decoding is now decode_rows, a template over the bytes it reads (the game's memory, or a file's).


## 25. The mouse's pitch, and the page's "Invert mouse" (2026-11-22)

The user: "The mouse is inverted.  Is there a way to change it back. An option or toggle".  The game's mouse flying
(the options' MOUSE, Alt+O) turns toward the pointer left and right but pitches as a flight stick: seg088:02E5 writes
the control record's yaw from -(x - ds:3C5B) / 10 (negated at 0327) and its pitch from (y - ds:3C5D) / 3, not negated
(0373..03C7), and +0x100 pitch climbs (the keyboard's Down).  So the pointer above the middle, the mouse pushed up,
dives.  The game has no setting for it (no "invert" among its strings).  With button 2 held the mouse's x rolls
(03CF) and its y changes the speed (seg088:0909, pushed up faster): neither is touched.

Now the page's "Invert mouse" box (Privateer only, beside High resolution, remembered by the browser, unticked by
default; `WCPRIVMOUSEINVERT=1` at the launch, `wc_web_priv_mouse_invert` while flying): unticked, at seg088:0BBD (where
the modes' readings meet, section 4) the mouse mode's pitch is turned the other way up, the record's +6 only, so the
pointer above the middle climbs and the ship steers toward the pointer both ways (the ring, section 18, is where the
nose goes); ticked, the game's own.  The page's stick (a pad, the touch stick) writes its own pitch over it as before.
The first flight frame says the choice in the log ("the mouse pushed up raises the nose" or "the mouse inverted, as the
game has it").  The rig aid `!privmode=keyboard|mouse|joystick` writes the options' three flags as its buttons do.

Measured, a Tarsus out of Achilles, the options' MOUSE, the pointer at the middle then 40 of 200 above it for two
seconds, then 40 below (the forward row's z from DGROUP each second): unticked the nose went -6 -> +10 degrees, then
down to -51; ticked (the game's own) +0 -> -77.

## 26. Even pixels, round rings, and the space alone (2026-11-22)

The user, after the first evening of it: "the radar is very bumpy and not circular. Same with the targeting reticle.
And the pixel art in the cockpit is not exactly 2:1 and there's some strange aliasing around"; then "it looks worse
because of the 4:3 stretch. We should keep pixel ratios"; "Can we have a third toggle mode where reticle and cockpit
are not high rez but sprites in space are?"; "Target boxes are but aiming and all other things are not in that third
mode".

**Square pixels, 2 x 2.**  Sections 20 to 25 drew H at 640 x 480: 200 rows over 480 made each game row 2 or 3 rows tall
in turn, an uneven staircase on every edge, and the page's 4:3 (section 20's `stretch`) did the same to the game's own
picture.  Now H is 640 x 400, every game pixel a block of 2 x 2 (`kSy` = 2 where 2.4 was: the sprites' scaling, the
lasers, the bases' overlay, the window's edge; `fine_y` = 2y + 1), and the page shows Privateer at 16:10 as the other
games, full screen contained.  The art was drawn for a 4:3 monitor's tall pixels (round bodies 1.22 times as wide as
tall): it shows as in any DOSBox without aspect correction.  The registry's `stretch` stays for a game that wants it.

**Round rings.**  The radar's rings and the crosshair's circle are fitted: each colour's pixels split into 8-connected
pieces; in each, the upright ellipse about the piece's middle that most of its pixels lie on (height to width 0.6 to
1.6, the band of 1.2 pixels holding the most), then fitted to the pixels near it by least squares (A du^2 + B dv^2 +
C du + D dv = 1, four rounds, the pixels within a pixel and then 0.8 of the last); a ring when its radius is 2.5 pixels
at least and points along it have its pixels within a pixel 80 times in 100.  (The ring's pixels' box was taken at
first: the crosshair's ticks lie on its axes, and the box made its circle of 9 an ellipse of 9 by 10 that most of its
pixels missed -- gaps and a wobble: the user, "The targeting reticle is still wobbly back and forth instead of a
beautiful circle like the radar"; "we need a better reticle or it looks like a cheap uprez".  Fitted, it is a circle of
8.95 about the art's middle.)  It is drawn one fine pixel wide along that ellipse, in order round it (an
L's corner left out), only where the game's ring has a pixel within one: its gaps stay, and where two rings touch a
shared pixel of the other's colour carries it over.  What is left of the piece is looked at again (the radar's inner
ring, then its middle ring), and the rest is joined as before.  Worked out once a shape (its hash), 16 kept.

**Three levels.**  0 off; 2 all of it; 1 the space alone: the scaled and turned shapes (the ships, bases, planets),
the lasers and the target box (its lines come from one place, para 0x2903: found by logging each drawing routine's
callers in a fight) at 640 x 400, and everything else the game's own pixels -- the crosshair and radar as blocks, every
other line and ellipse the game's pixels stepped as blocks (line_blocks), the cockpit window's edge block for block (no
smoothing).  The page: "High resolution (2x)" and beside it "Hi-res cockpit" (ticked by default, greyed while the first
is unticked; remembered); `WCPRIVHIRES=1` (all) or `=space`, `wc_web_priv_hires(level)` while flying.  The ` key cycles
all -> (since section 46) the space and the sights -> the space alone -> off -> all.  The nav map is drawn outside the flight's buffer: the game's own at every level.

Looked at (scratch levels.sh: the Tarsus, two pirates, one targeted, guns firing; the picture at each level and the nav
map): at the space alone the crosshair and radar are the game's blocks, the target box a fine pixel wide, the Talon
from its art; at all, the rings round, the radar's middle and side rings too.

## 27. A base's wait for a key idled (2026-11-22)

The user: "the sound was kind scratchy in the base"; asked to choose, "less emulated CPU at bases only--- maybe we can
do some optimizations if we need to for the base drawing"; "lets evaluate if animations can keep up"; "I remember they
were fairly low framerate to begin with"; and of a bigger sound buffer, "delay isn't good for realtime fighting".

**Measured first.**  `WCMIXERSTATS=1` (the mixer's callbacks: dropouts, stretched, overflows, clipped samples, the
peak; a measuring aid) in a headless Chrome at Achilles' concourse: dropouts 0 to 2 a minute with the high-resolution
picture on, off and `?privclassic=1` alike, nothing clipped (the base's music peaking near 5,000) -- but the page's main
thread busy 96 to 100 in 100 of the time in all three (Chrome's TaskDuration over each 5 s), `?privclassic=1` falling
behind (0.95 to 0.98 of real time): no room for a slower machine's hiccup, which starves the sound.  The screen there
changes on the game's clock: 10 times a second in the concourse, 5 to 6 in the bar, the same at 30,000, 15,000, 10,000
and 6,000 cycles (a scratch counter of changes of the VGA's 64,000 bytes).  A flat cut of the cycles outside flight
made a launch 2 s longer (7.2 s from the click at 10,000 against 5.0 at 30,000: the flight's load), so not that.

**The loop.**  Counted by vector (a scratch counter in CPU_Interrupt): at a base the game calls DOS's "flush the
keyboard's buffer" (INT 21h AH=0Ch) 62,000 times a second, each one of its protected mode's trips to DOS through its
memory manager (as many VCPI calls, INT 67h DE0x): the whole of the emulated CPU goes round that loop.  The menus wait
the same way.  Now DOS's handler tells the layer of each call (src/dos/dos.cpp -> priv_dos_keyboard_poll, Privateer
only, outside a flight): one within 0.1 ms of the last (the loop going round, not a key read in the middle of work)
ends the millisecond's slice, as a hlt does.  The loop goes round about twice a millisecond; the drawing between its
calls, a load and the timer's music keep all their cycles.  `WCPRIVIDLE=0` (as for the flight's wait) and the game as
it was leave the loop as it is.

Measured natively at the concourse and the bar: 25,400 of the 30,000 cycles a millisecond skipped, and the screen's
changes the same with and without it, second by second (8, 2, 7.8, 3.4, ... 9.6, 10.2, 7.2, 5, 7.6, 5.6, 6.4).

## 28. The user's font and the target's ship in straight lines (2026-11-22/23)

The user: "Can you (with the highest res option) also uprez the font letters etc. the shapes should be the same but not
as thick. Meaning a 5 should still trace like a led clock"; tries were rejected ("lets back these out: they do not meet
the quality bar") -- the game's letters joined thin, the X11 6x10 and 5x8 and the Unbroken font in the game's boxes, a
straight-line ship -- and then: "I hand made a font--can we try this with the uprezzed wireframes--but we need to
ensure the wireframes are symmetric exactly".

**The letters.**  The text in flight is one routine's (seg221, para 0x6108, fixed code): each letter a silhouette of
the game's 3 x 4 font whose index is its character.  The user's font (scripts/privfont/: its metrics, atlas, README,
REVISION; 70 characters, twice the game's, one-pixel strokes, each letter in the game's own box and advance) is written
into src/cpu/wcnet_priv_font.h by scripts/privfont.py, each entry with the game's glyph it was drawn from (checked: all
70 the game's, pixel for pixel).  With the cockpit in high resolution (level 2) a letter is drawn from it at twice the
game's place (the capitals' top 2 (y - 3), y the silhouette's anchor, its baseline row), in the game's colour -- only
when the game draws exactly that glyph; any other stays the game's blocks.

**The ship.**  The target display draws the ship in parts, each a 52 x 52 shape in the same frame: the hull's left and
right halves (one-sided, 112 pixels each), its middle (a mirror image of itself), each shield's arcs.  The routine is
in an overlay whose segment the overlay manager chooses (E613 in one run, elsewhere in the next), so its calls are known
by their place: the return's offset (039A, 043B, 04C2, 054A) and the code before it (`push word [bp-1Ch]; lea
ax,[bp-68h]; push ax; call far 0008:`).  A part is drawn in straight lines: each colour's pixels a graph (a diagonal
link only where no corner of the colour joins the pair), chains between ends and junctions simplified (Douglas and
Peucker within 0.75 of a pixel: a staircase of any slope one segment, a corner kept), drawn one fine pixel wide between
the pixels' middles; a pixel in a square of four of its colour a solid part, the game's block.  Symmetry, exactly: a
part all on the right of the frame's middle is drawn as its mirror image's drawing, mirrored back pixel for pixel (so
the hull's halves are mirrors whatever the lines' rounding did); a part that is a mirror image of itself has its left
half copied onto its right wherever the art is the same as its mirror about a pixel, the copy taking the art's colour
there.  Pictures (line_art: over 30 in 100 of the pixels in squares of four) and shapes over 64 x 64 stay the game's.

Measured (scratch comm.sh, levels.sh: a targeted Talon): every pixel of the drawn diagram has a mirror partner of its
colour about the frame's middle (1,084 with its shields down, 1,468 with them up; the hull's 628), in runs where the
overlay sat at different segments.

**Every ship, and straight lines through junctions (2026-11-23).**  The user: "the talon's leading edge wings are
straight, but the system drew it as a subtle curve. Can they be straight. Can you render all the high rez wireframes
from the game and see how they turn out and if others need fixing?"  The Talon's wing edge is a 45-degree staircase
met half-way by an inner stroke: the chains broke at that junction and each half took its own slope (2:3, then 7:8).
Now chains of a colour that meet at a pixel and together simplify to no corner there are joined, the straightest pair
first, until none is left; a chain ending where a joined line passes through ends on that line (its nearest point
within 1.5 pixels), and junction pixels are no longer dotted.  A scratch rig (ship1.sh: each type spawned ahead and
targeted, the display at both levels; GLXYTYPE:MERCHANT, ORIOTYPE:TUG -- GALAXY1 and SCOUT, wrong appearances, made the
game's own errors 6142 and 6482 with the high resolution off too) drew all sixteen.  Found and fixed: the Kilrathi
ships' frames are 69 wide (the size limit is now 96); the halves are not each other's mirrors (the drone's left half
carries the middle column, the Gothri's right), so the parts are now gathered into one picture as the game lays them
(wire_gather) and drawn whole at the next other drawing (wire_flush), each part's pixels judged line art on its own
(a part that is not -- a band of colours, a picture -- the game's blocks there); a line along a middle column is drawn
in both its fine columns (the one way it mirrors itself).  Measured: every ship's drawing has each pixel's mirror of its
colour, except where the game's own art has none (the Broadsword's one pixel, the Tarsus's offset cockpit).

**The user's notes on every ship (2026-11-23).**  "Paradign should have every pod be rounded / Gothri outside wings
should be rounded / Stilettos back engines should be flat and the front bright wing stabilizers should be at high res
too / Tarsis front cockpit should connect through the 2 weapon pods. There shouldn't be gaps / ... dralthi outer hull
should be smooth too and rounded".  Made, first in a scratch prototype on the dumped pictures (wire2.py), then here:
- no part is judged a picture any more: the Stiletto's stabilisers, the Dralthi's, Gladius's and Kamekh's bands are
  lines now;
- a piece of four pixels or fewer touching a solid part (orthogonally) is solid too: the Stiletto's engines, a yellow
  block with an orange row at its end, are flat blocks;
- a pod is a ring: for each colour, a region of other pixels (4-connected) that touches no edge, of 200 pixels at
  most; its loop the colour's pixels about it (a solid part's not counted); refused if two corners of the loop's
  bounding box are its own (a box: the Tarsus's cells stay square) or if it runs along a part kept as blocks; an
  upright ellipse fitted (least squares about the box's middle) with radii of 1.5 to 14 pixels and every loop pixel
  within 0.8 of it is drawn instead, its pixels no chain's;
- a line's end (a pixel with no more than one link of its colour) reaches half-way to each touching pixel of another
  colour (a diagonal one only where no corner pixel of a third colour comes between): the Tarsus's cockpit bar meets
  its weapon pods.
Curves through the Gothri's and the Dralthi's hull corners were tried (a bulge test, Catmull-Rom through the points)
and taken out: "the gothri and dralthi were acceptable before and this edit made it way worse, please revert".  The
Talon's front (its canopy and engines, one part of 94 pixels) stays the game's blocks: "I rather liked the blocky front
of the talon", "a special exemption for talon is fine--everything else is ok".  A part is known by its frame and its
lit pixels, not their colours (those are its damage): kWireBlockParts holds that part's FNV-1a hash (C7EFE729, the
same in both Talons).  Measured with ship1.sh, all sixteen: no game errors; every drawing's pixels have their mirror of
the colour (but the Broadsword's 4 and the Tarsus's offset cockpit, as the game's art); the thirteen ships the user saw
and passed are pixel for pixel as they saw them.  (The rig's lock sometimes takes another object -- a cargo pod at
4.9 km -- instead of the spawned Paradigm: its own picture with the resolution off shows the same; it is retried.)

**The letters a row higher, and the cockpits' lettering that is art (2026-11-23).**  The user: "A couple more displays
in the cockpit need the new font like AUTO and E for fuel.... ideally KPS would be shifted up by one pixel so it doesn't
get below the bevel / not sure hwo the other ship cockpits look--they may have their own quirks"; then "Can you shift
the font I provided up by the equivalent pixels then. That way it's a data change", "It was an accident I made them
lower".  The font's metrics say `"shift_up": 1` (scripts/privfont/font-replacement-metrics.json); privfont.py writes it
as kPrivGlyphShiftUp and every letter is drawn that many 2x rows above the game's letter's top (in the Tarsus's KPS box
a black row above the letters and one below, where the game's letters, and the user's at the game's place, met its
bevel; SET one above and three below).

AUTO and the gauges' letters are no text: each is part of a picture of its own, drawn by root code -- AUTO by 130E,
the energy gauge (its E) by 131A, the Centurion's fuel gauge (its F) by 1356 -- and its letters are the art's own, each
cockpit's different: the Tarsus's AUTO 16 x 4 (a round A and O), the Centurion's 20 x 4 (square letters), the Orion's
21 x 5, the Galaxy's 25 x 5 between red dashes; the E 3 x 5 in the Tarsus, Orion and Galaxy, 4 x 5 in the Centurion,
two blues (its corners the darker).  kArtWords lists them: the code, the letters' exact pattern ('#' the letters, of
one or two colours; '.' the panel, one colour; no letter colour just round it), the text, and the user's glyph row for
each fine row.  Found in a picture from that code, the pattern's pixels are drawn as the panel and the user's glyphs
over them, side by side with the font's two-pixel gaps, centred on the art's letters, in the colour of the art's
letter's stem; not found (another picture, a cockpit not seen), the game's blocks.  In a five-row letter the user's
eight-row capitals are centred (the A's slant kept whole), but for the E, whose two stems are drawn a row longer each.
AUTO, E and F are drawn in the space-alone level as the game's (hires_cockpit).  Measured with a scratch rig
(cockpit.sh: the Tarsus of a new game, the user's Centurion from OXFORD01.SAV, an Orion and a Galaxy bought at
Achilles as privtests/ships.sh buys them): every AUTO, E and F in the user's letters, the panel's red marks and dashes
as they were, no game errors.  (The Orion's and Galaxy's own-ship display, overlay code, stays the game's blocks.)

**Two floods cut short (2026-11-23).**  The ring finder grew each region of other pixels only to 201 and the small
pieces only to five, leaving the rest of a big region (the background) or of a long line unmarked; later starts inside
them made pieces of their own, so chance holes got rings (the Broadsword's side pods, a ring round the Centurion's
canopy) and chance bits of a line became solid blocks (canopies of the Gothri, Stiletto, Centurion), and a change
anywhere in a picture moved them: leaving the Centurion's nose pixels out took the ring off its canopy.  Both now grow
the whole region or piece (at most the picture) before judging it.  Thirteen ships drew differently (thin lines where
the chance blocks were); the user, shown them side by side with the live ones: "Take the fixes".  The Python prototype
(scratch wire2.py) had the same cut.

**The Centurion's nose (2026-11-23).**  The user: "centurion should have a smoother curve towards the front part of the
cockpit not a harsh triangle", "centurion just needs to pull the nose triangle towards the center so it's more sloped",
"so the slope starts at the wings I believe", "maybe as two slopes--one to the lower horizontal bar, then another one
to the corner of the wing that touches the body".  kWireEdits: a part (by its mask hash, as kWireBlockParts) drawn with
runs of its pixels left out (the left side's, mirrored about the art's middle) and the table's own straight lines in
their place, each side's in the colour of its own pixel at a sample place (one left out: its damage shows), drawn
before the mirror's copy.  The Centurion's middle part (92E829FB, 82 pixels: the nose and its tip) loses each side's
column 25 from row 25 to 34 and the steps below it to the tip, and gets two slopes: from the wing's corner (25, 24) to
the lower bar's end (27, 40), and from there to the tip (29, 46).  Shown with and without (scratch cent-nose2.png), the
user: "Yes, ship it".  With the floods whole, the edit changes the nose and nothing else.

**The Talon's front, hand-drawn (2026-11-23).**  The user: "Everyone sees the talon the [most]. Can you have custom
drawing code for the front ... keyed off the actual sprite map edges?"; of the choices shown (Scale2x keyed off the
sprite's edges, a hand-drawn 2x front, the blocks): a hand-drawn front, then "Thinner outline", "Make sure it is
symmetrical".  scripts/privtalon.py writes src/cpu/wcnet_priv_talon.h (kPrivPartArt): per part, its mask hash, the
game pixels it stands for ('x' drawn by the art, 'b' the game's block, '.' none of the part), three sample pixels for
its inks and the art at 2x.  The Talon's front: the bulb's outline a smooth curve (Catmull-Rom through the game
outline's middles: its flat top, out to the game's widest row, back into the engines; below them a U to the tip) and
the canopy's, each one fine pixel wide, laid half a pixel outward of the game pixels' middles so the shapes keep their
size, drawn on the left half and mirrored pixel for pixel; the canopy filled; the engines and exhausts the game's
blocks.  In wire_make, after the solid parts' blocks: when the part's pixels are exactly the pattern, its 'x' blocks
are cleared and the art drawn in the colours of the sprite's own pixels at (22, 29), (24, 32), (25, 34) (the bulb's
outline, the canopy's, its fill: damage shows); otherwise the blocks stay.  Measured (scratch ship1.sh): both Talons
drawn with every pixel mirrored, only the front differs from before, the Centurion and Gothri unchanged, no game
errors.
Then the user: "The top of the talon cockpit is one pixel too high which means the wings poke through ... Also the
bottom two pixels I believe are one too low and should be moved up by one pixel so they are next to their neighbors".
The wings' struts end at the middle of the bar's end pixel (fine row 59) and the bar had been laid half a pixel
outward, on row 58: the struts' last pixel sat inside the bulb.  The bulb's upper curve now moves outward only across
(and never rises above the top row's middles: the spline overshoots), so the bar is on row 59; the tip's lowest two
pixels are moved up to their neighbours' row (a flat bottom of four).

**The reticle and the radar exactly symmetric, the rings whole (2026-11-23; section 26's rings).**  The user: "The
centurion aiming reticle is not symmetric. Prefer the left side to the right. Also the radar bright circle has dots
instead of a line all round. Please make the circle connected at least with diagonals ... Make sure reticle are
symmetric".  The game's reticle art (27 x 27, the same in all four cockpits) is a mirror image of itself both ways;
the drawing was not, by a fine pixel: lines run between the game pixels' "middles", 2u + 1, the right and lower of each
block's two fine pixels.  Now the crosshair's and the radar's drawings (shape_lines, shape_radar: their rings and lines,
not the radar's ground blocks) are caught in a canvas of their own (plot() writes there while g_cap is on) and shown by
capture_show: the art's axis found (u + u' = S near its middle, the most pixels agreeing, colours too: the radar's rings
are centred at 30 of 56), a line on an axis through a column's middle drawn in both its fine columns (the ticks' stems,
two pixels: the one symmetric way), then the right half's pixels the left's mirrored (fine x and 2S + 1 - x) wherever
the art's 3 x 3 about the pixel is the same as about its mirror, then the bottom from the top likewise; a mark only on
one side (the radar's gauges, its corner marks) keeps its own drawing.  The dots: rings_draw dropped the corner of each
L of three judged against the ellipse's next point, so two corners in a row left a gap that the gap-filling did not
see; now judged against the pixels kept.  Measured (scratch cockpit.sh, symbox.py): all four cockpits' reticles 0
unmatched pixels across and up-down; the radars' rings whole, the pixels left unmatched only the art's one-sided marks.
Then the user: "the middle reticle is way better as long as you can mirror the one side to the other...the right one
is too thick ... The original reticle wasn't two pixels wide so we need to have it be 1 pixel wide (and that may mean
it's offset by half a pixel)".  The mirror is now about the middles the lines are drawn through (fine x and 2S + 2 - x:
2u + 1 and 2(S - u) + 1 are each other's), the axis column kept as drawn: every line one pixel wide, the drawing half a
game pixel right of (and below) the blocks.  And of the Centurion's radar: "the radar exterior is too complex. we need
those very simple quarter circles at different lengths--it drew a bunch of loops and unnecessary sketchy details that
doesn't make sense. Instead it should be 4 quarter circle pie slices with different radii and stopping at the inner
circle.  tarsus looks good".  Its art's exterior is two radii, 16 (top, bottom) and 19 (sides), meeting on the X's
diagonals in pixel loops.  kRadarArt (by the art's hash): the exterior colour's pixels between 12.5 and 21 from the
centre become the ground (the corner marks lie beyond 22), and four arcs between the diagonals (16, 19, 16, 19) and
four spokes on the diagonals from the bright circle (11) out to 19 are drawn instead (arc_fine: one pixel, an L's
corner dropped against the kept pixels), then mirrored with the rest.  Measured: all four cockpits' reticles 0
unmatched both ways, one pixel wide (the top tick's bars 9, 5, 9 about a one-pixel stem); the Centurion's radar four
slices; the others' radars as before.

**The mirror's cost (2026-11-23).**  The user, after the reticle and radar mirror went live: "I get lots more damage on
my hull when I upres than when I don't upres.... the game feels choppier too", "ya the damage is way higher with high
res--- probably somehow proportional to frame time", "I suspect they're all related to the same thing: lower framerate".
Measured with temporary per-part timers (native, a dogfight with five pirates in the user's Centurion): capture_show
cost 20-49 ms a second of play, more than the frame's whole composition (15-21): every frame it searched both axes over
17 candidates and compared the art's 3 x 3 with its mirror's for each of some 15,000 canvas pixels, for art that never
changes.  Now worked out once a picture and kept by its hash (8 kept): its axes and, for each of its pixels and a
margin of two, whether the art's 3 x 3 is the same as its mirror's; each frame only the copy with a lookup.  The same
dogfight: the mirror 4-6 ms a second, all the hooks 31 (from 75); the reticles pixel for pixel as before, the radars
too (the runs differ only where a blip is).
Then the user: "can we render those displays (radar, reticle) to an offscreen buffer and just blit them on instead of
drawing from scratch every time", "we won't need the mirror cache in that case right?".  So: the reticle's and the
radar's drawing (their rings, lines, the Centurion's pie slices, the mirror) is made once a picture into its canvas
and kept by the picture's hash (8 kept: the canvas's lit pixels, each (y << 16) | (x << 8) | colour); every frame
copies them (blit_cached), clipped as it copies -- while the canvas is drawn plot() writes into it unclipped.  The
drawing moves with the picture's place by whole fine pixels, so one canvas serves every place.  The mirror's own cache
is gone again (the mirror runs once a picture now).  The same dogfight: all the hooks 15 ms a second (75 with the
mirror every frame, 31 with its cache), the reticle and radar about nothing; the pictures pixel for pixel as before
(the runs differ only where a blip is).

**A damaged screen's static (2026-11-23).**  The user: "The black and white static when the vidscreen is broken also
doesn't work", "the VDU static only worked at raw 320x200", "the static resolution should probably be at the 320x200
level even with higher rez systems", "we don't want to up-rez the static"; then a save with the comm system damaged:
"Just hit t and it flashes".  With it, T in flight shows the static on the left screen for a few frames; at both
high-resolution levels it was missing.  A code trace with one screen pixel watched (scratch, dev only) found it: the
span copy (seg205) carries it from the flight's buffer, where seg201+A writes it -- a routine of the graphics library
none of the kPlaces was: (target, passes, colour), the target's clip filled with the colour or black by the bits of the
BIOS's ROM from a random place (an LCG at ss:4242), so H never had it.  Now it is a place (OP_SNOW): its rectangle is
noted (on the flight's buffer, 8 a frame) and at the span copy, the static in the buffer by then, those rectangles go
into H as the game's own pixels, 2 x 2.  Measured with the user's save (scratch dmg13, dmg14): the static at both
levels, 1,750-1,820 white pixels in its frames where the "NO TARGET" screen has 40-65, blocks of 2 x 2.

## 29. A planet in the window: the turned shape's runs and the rows' unpacking made natively (2026-11-23)

The user: "When I play privateer in the uprezzed way 640x400 in a browser I notice the framerate is not nearly as
smooth as with the native 320x200 when flying, especially when there are both ships and a planet occupying the screen.
Can you find the bottleneck and optimize it?"

**The bottleneck was not the high resolution.**  The scene (the user's Oxford save: turned round to the planet, flown
at it until it fills the window, five ships spawned round us) in headless Chrome, the three levels cycled with the `
key in one flight: the page's main thread 87 to 96 in 100 busy and the game at 17 to 23 frames a second at every level,
off too.  The high resolution's own work was 45 ms of each second (its hooks 25-35, the frame's composition 15-20);
the rest was the emulated CPU.  Its instructions sampled by routine (one in a thousand, natively): 53 in 100 in seg197,
the worker of seg202's turned and scaled shape -- the planet, turned by our roll, drawn by the game itself a pixel at a
time in a loop of six instructions.  Nearer 100 in 100 busy, the high resolution's 4 or 5 more are what tips the
emulator behind real time: hence worse with it than without.

**The runs** (src/cpu/wcnet_priv_native.cpp, `shape_run`).  seg197 draws a source row's run through one of sixteen near
routines (DGROUP:4222, by the turn's octant): ah pixels from ds:si to es:bx along a line stepped by two 8-bit
fractions (dl by cl a pixel, dh by ch a row of DGROUP:47F5 bytes).  Eight have no clip's count (the other eight jump
to them when the run cannot leave the clip): 0C15, 0D0D, 0E1B, 0F0E skip a source pixel that steps nowhere; 0C75,
0D6D, 0E7B, 0F6E read every one and fill a diagonal step's corner with the pixel before (the corner before or after
the pixel's step, by the octant).  Those eight are twins now: near routines (the table's `pop` 2), nothing on the
stack, registers al, ah, bx, dx, si, di.

**The rows' unpacking** (`row_decode`).  Every scaled or turned shape's packed row is first unpacked into DGROUP:47F8
by the same 39 bytes of loop, 22 copies in seg197 to seg204.  One twin for all, entered at the loop's first
instruction and left at the one after it (`pop` 0: no return).

**Checked.**  Against the executable's bytes run by unicorn on random registers and memory (design/privateer-hires/
research/twins: rundiff.py, 150,000 calls of each of the eight; rowdiff.py, 60,000 of each of the 22): none differing;
a bug planted on purpose caught at once.  In the game (WCPRIVTWINS=check, the planet scene): 5.6 million calls of all
the twins compared, none differing, none left to the game.

**Measured**, the same scene in headless Chrome at the page's 30,000 cycles:

| | before | now |
|---|---|---|
| frames a second, the scene's 55 s | 17 to 29 (24.6) | 28 to 29 (28.6) |
| the main thread busy | 87 to 96 in 100 | 60 to 65 |
| seg197's share of the emulated instructions | 53 in 100 | 11 (its row loop and set-up) |

Natively the same flight with all the twins off falls to 12 frames a second, with them holds 28 to 29.

**The frame's composition** went over the 256,000 fine pixels, each looking up its game pixel: now a game pixel at a
time (four fine pixels each), then the smoothed edge's fine pixels alone (537 with the Centurion's window) -- a third
of the time (7 ms a second natively where 17 to 22 were), the picture byte for byte the same over 800 frames compared.

**The stars.**  The user: "also the stars are 2x2 and is there any way they could be drawn equivalently as single
pixels?"  The star field's are shapes drawn from one place (caller para 0x47E5): one pixel each, and a few larger ones
(3 x 3, 5 x 5 pictures of a glint).  A star of one pixel is now one fine pixel, the middle of the game's (as the lines'
ends are), at both levels; the larger ones stay the game's pictures in blocks.

How it was found (all temporary, not kept): timers round each hook and the composition logged each second; the
emulated CPU's cs:ip noted at each periodic call (every 1,000 instructions under a key script) and totalled by
segment; Chrome's own profiler through CDP (the page's wasm has its functions' names).  A rig's trap: runs of one
scene differ by tens in 100 with where the planet ends up (the turn is a held key), so levels are compared within one
flight (the ` key), never between flights.

## 30. One ship, crewed: the guests in the host's turrets (2026-11-24)

The user: "Wc2 has the ability for a secondary pilot to fly in a turret. I would love to launch privateer in a different
mode where player two (for Orion) or three (for galaxy) flies in the turret of the associated ship. Since the turrets
don't have ai adding the second player adds real value to the pilot. And it makes the idea of a team working on a
galaxy palatable. In this mode the secondary player ideally visits the same planets as the main character. They can
talk to bartenders etc and have money they can spend. But they are effectively inert. Then when the player launches
they can also click launch to join as the turret. This clearly should have the same shared high Rez code but the net
code may look different. It needs to work across jump and landing and auto."  And: "Ideally a game mode set in the
lobby"; "if the turret has different gunnery (eg mass driver + tachyon) does the gunner get access and see that exact
complement of bolts" (yes: below).

**The room.**  A program of its own in the page's Game menu since 2026-11-30: "Wing Commander: Privateer - one ship,
crewed" (`privcrew`, room codes PRC-) and the same for Righteous Fire (`privrfcrew`, RFC-), beside Privateer's own
(sections 7-18, open rooms).  Before, it was the host's Ships menu in the lobby, remembered by the browser -- the user:
"the option seems sticky somehow and the player who selected it caused all the guests to start with that option. THe
game lobbies are so different I wonder if we can mkae it instead a different game Privateer and PrivateerCrew".  So:
the registry's `crew` (web/gamefiles.js), `WCPRIVCREW=1` for the emulator, whose hello tells the guests
(`PrivHello.crew`); the program's saved games are Privateer's (or Righteous Fire's: `savesOf`); a guest's page takes
the host's program as for any game's (followHost) or from the room's code; a crew program is never the pick the page
comes back to (wc.js keepsPick: neither `wc:game` nor `wc:program:priv` keeps it); its room is a host's with guests
(no open room), 2 to 6 seats, 3 by default (`minSeats`, `maxSeats`, `defaultSeats`).  The host is the pilot;
seat 1 mans turret 1 and seat 2 turret 2 (the game's F5 and F6: the Orion's and the Centurion's tail turret, the
Galaxy's two), six seats at most (three until 2026-11-26, when the user asked for 6: seats 3-5 are passengers).  A guest whose turret the ship does not have rides as a passenger (any view, no
guns).  Everybody keeps their own game: their own pilot, saved games, money, bases' screens.

**What the game has** (found for this: the turrets were never looked at before).

| place | what |
|---|---|
| ds:143C | the view: 0 forward, 1 and 2 the sides, 3 back, 4 and 5 turrets 1 and 2 (F1-F6; seg038) |
| ds:143D, ds:143F | the player's ship's two turrets (near pointers, 0 none): +4 its attitude within the ship (3x3 int32), +0x28 its place, +0x34 / +0x38 its yaw and pitch (256 a degree, limits at +0x3C..+0x48: 60 degrees each way on the Centurion's), +0x4C its turn rate (90 degrees a second), +0x4E it is there |
| ovr394:0295 | a turret turned from the control record's yaw and pitch while its view is on (the ship then does not answer the stick: measured, its attitude unchanged) |
| weapons +0x3F | the seat the ship's guns are fired from (seg125:024B, from the view by the ship's vtable +0x4C): 0 the pilot's, 1 and 2 the turrets' |
| a gun +0x20 / +0x22 / +0x35 | its group, its station (0, 1, 2), switched on (the G key, for the seat's guns): seg120:0004 fires a gun only when it is on and its station is the weapons' seat |
| ds:655E | the hull the player owns: 0 Tarsus, 1 Orion, 2 Centurion, 3 Galaxy (beside the credits at ds:655A) |
| ds:6556, ds:6557 | where the game is: the base and its system (QUADRANT.IFF's id), written by a landing, read by a launch |
| PLAYTYPE.IFF | the player's ship (an IFF FORM REAL: guns with their mounts, launchers, missiles, shields, armour, the hold, the credits, the jump drive, `TRRT` the turrets): written by the game at every launch, read back at once by the flight (seg111, the type "PLAYTYPE") |
| stub273:0020 -> ovr273:0000 | `(base ship near, hull, flight records far)`: the base's ship built -- from PLAYTYPE.IFF when the records are 0 (a new pilot, a loaded game: ovr269:4B05), from the ship just flown at a landing (ovr269:49F0: guns, shields, armour, hold and credits from the flight's objects; the file only opened) |

**A gunner's launch** (src/cpu/wcnet_priv_crew.cpp; DOS's file calls are followed for it, `priv_file_*` from
src/dos/dos_files.cpp).  The pilot's game tells its ship at every launch (`PrivCrewShip`: the file's bytes as the
game wrote them, and the hull byte) and where it is (`PrivPresence`: `base`, `base_system`, and `path`, the systems
flown through since the launch).  When a gunner clicks Launch while the pilot flies:
- as the game begins to write its own PLAYTYPE.IFF the hull byte becomes the pilot's (later -- at the flight's read of
  the file, or at the score's read before it -- is the game's error 6482) and the two bytes of where the game is
  become the pilot's base's (a new pilot's game at Achilles in Troy launched over Oxford with Oxford's two: measured);
- before the flight reads the file back, the gunner's own file is read and kept and the pilot's written over it.
So the flight is flown in the pilot's ship exactly -- its hull and cockpit, every gun on its mount (a turret of a mass
driver and a tachyon cannon: the gunner's game lists those two, fires both, and its hits arrive in the pilot's game as
26 and 50, measured), its shields, its jump drive and fuel -- from the pilot's base.
At the landing the game would make the base's ship from the ship just flown: the gunner would own a copy of the
pilot's ship, hold and credits.  At stub273:0020 the call is turned into the other kind: the gunner's own file
written back over PLAYTYPE.IFF, the hull argument and the hull byte its own, the records 0.  Measured: a new pilot's
Tarsus game flew the Centurion twice and had its Tarsus and its credits after each landing (2,000, 1,950, 1,900: the
landing fees), no error of the game's.  (Tried first and wrong: the hull byte or the file put back at the landing's
read of the file, the game's error 7022; the file alone, and the base had the Centurion, the pilot's 189,137
credits and its cargo.)

**In flight** (`gunner_frame`, once a frame before the session's): the gunner's copy of the ship is put where the
pilot's state says (`PrivState`, sent every frame while a gunner flies, carried on by its velocity for a quarter of a
second at most), with its shields and armour; its view is kept its turret's (F5 or F6 pressed for it; the other view
keys, the autopilot, the jump, the hold's ejection, the missiles and the afterburner are not a gunner's: its keys are
filtered, its record's launcher bit cleared); its turret's guns are on and every other gun off.  The turret is turned
and fired by the game itself, from the gunner's stick and trigger.  Nothing hits the copy (the pilot's game decides
what hits the ship); a gunner's game spawns no wings (`priv_session_allow_wing`): the world is the pilot's, shown by
the scene reports of section 9, and a gunner's hit on a ship of it goes to the pilot's game as any guest's (section
10).  Measured: the two games' places of the ship within 2-7 m (a frame at 250 kps); a pirate kept 250 m behind the
ship destroyed in the pilot's game by the gunner's neutron guns (62 a hit).
- **Autopilot:** the pilot's alone; the copy follows the pilot's state to the new place (both at Nav 0 within 2 m).
- **Jumps:** when the pilot's system is another, the gunner's ship is put at the jump point of its own system that
  leads to the next system of the pilot's way and J is pressed: the game's own jump (Oxford, Saxtogue, New Detroit:
  the gunner arrived some 4 s after the pilot each time).  The same way takes a gunner who launches late after a
  pilot already systems away.  (A jump point's destination is its own: the sphere record's byte written made no
  difference, which is why the launch begins at the pilot's base instead.)
- **Landing:** the pilot at a base, the gunner's ship is put at the nearest base and the game lands it.  Not before:
  a base's frame (seg106:030F, the base's vtable +0x24) lands the player's ship within 3,500 m of it at once
  (`[bp-4] < 0xDAC00`, ovr372:015B, no clearance asked) and runs the approach within 5,000 m; a crew member's copy goes
  where the pilot's state says, a link's delay ahead on its speed, so a pilot just outside the zone landed its gunner
  (the user, 2026-11-27, at a pirate asteroid base after the autopilot).  So while the pilot flies, a crew member's
  bases take the far branch (seg106:03B6 -> 0433: `priv_crew_hold_landing`).  Measured, two machines: the gunner's
  copy put 3,009 m from Oxford's base (the pilot at 3,600 m) stayed in flight ("its landing held"); the pilot then
  landed at 3,000 m and the gunner with it.  (The zone's edge, by the rig: 3,000 m landed, 4,000 m did not.)
- **The pilot's ship destroyed:** the gunner's is too (its game's own death).
- **The jump's moment (2026-11-30).**  The user: "the hero did a mission then flew to the jump point and hit j.... the
  jump animation played ... The two other ships were forcibly landed ... If they launch again they were put into
  turrets--and could fly the turrets with +/- to do speed but they couldn't steer the main ship".  A pilot out of
  flight was told to the room at once as a landing (WHY_LAND, `flying` false) -- the crew land where they are -- and
  the pilot's way since its launch was cleared whenever its game was out of flight, so the crew launching again had no
  way after it ("no way yet").  A jump that takes the player's ship away for a moment (ds:66B4 0 while the scene is
  made anew) would do both.  Now a landing is told once the ship has been gone `kFlightGapMs` (4 s; presences in the
  gap say flying, `flying_for_room`), the ship back within it is the flight going on (a jump when the system changed),
  and the way is cleared by the pilot's next launch.  (Measured natively, Oxford to Saxtogue and back, high resolution
  on and off: no such moment, the crew following each jump; the browser's ND to New Constantinople was not reproduced.)
- **A crew member's jump drive (2026-11-30).**  The user: "the 2 turrets keep getting put into the jump point and j
  pushed but for some reason they had one less fuel than the main guy ... the turrets need to elide the fuel check".
  The player's ship's jump drive is a far object of vtable 0x239D at the ship's +0x62 (made from PLAYTYPE.IFF's FORM
  JDRV), its +0xC the jumps left: 6 at a base, one less a jump (measured, `!privjdrv`).  A crew member's copy had its
  own count, and a jump fewer than the pilot's left it at the jump point, J pressed every 12 s.  Now the copy is given
  a jump when it has none before the crew's J (`priv_ship_jump_fuel_atleast`): the pilot's game, whose ship it is,
  decided the jump.  Measured: the gunner's drive emptied with `!privjdrv=0`, the pilot's jump to Saxtogue followed
  ("our copy's jump drive was empty: given a jump").  The gunner's own ship is its own again at the landing.
- **The crew's comm choices only (2026-11-30).**  A gunner's log: "our comm message 0 for the pilot's MIL_AA ... told
  to the pilot's game" 33 times in a row, then the militia's "This is your last run!".  A copy of the pilot's ship
  that has just said a line thinks for a while (`priv_let_think`), and its own AI writes its comm record too: it was
  taken for the crew member's choice and handed to the pilot's real militia ship, frame after frame.  Now a choice is
  told only within 3 s of a digit pressed by the crew member in flight (`priv_crew_comm_chosen`), the same one to the
  same ship not again within 3 s; the others are logged ("not ours ... not told").
- **Error 0404 after jumps (2026-11-30, not understood yet).**  The user, a crew's pilot jumping New Detroit <->
  New Constantinople six times (variable waits, the gunners following a little behind): "the game reports error 0404",
  then FFFE / FFFC and the program's end; 18 more jumps later without it, and none natively in 7 crew jumps and 12
  alone from the user's TURRET_1 save (high resolution on).  0404 is the game's memory manager (seg134: seven handlers
  at ds:687C, "handler %d attached with %ld bytes available"; seg134:0364 checks the one asked for: 0403 past 6, 0404
  not attached) -- a block whose handler byte is garbage being freed or used (the destructor at seg003:1342 frees six
  such blocks), so something had written over memory.  Not the turrets' pointers (ovr328 makes and frees them, ds:143D
  and ds:143F zeroed with them), not the player's ship (a jump keeps its object, weapons record and damage model:
  measured, "our ship's object made anew" never logged).  Done meanwhile: the game's errors are logged with their call
  chain (the far returns, as paragraphs from the load), and a queued call of ours checks the far records its arguments
  were read from before it runs (`guardArgs`: a gunner's volley and the tractor -- the ship's weapons record; an AI's new
  target -- the brain's field and the target still a ship of the scene; with the damage model's pointer as the hits'
  calls had), dropped when they changed.
- **Launching before the pilot flies** (the user, 2026-11-30: "when a player launched 2 seconds after the main hero
  hey "crashed into" the main hero and died which caused tons of damage--could we prevent launch until the system is
  in a godo state").  The launch clicked during the pilot's take-off was the gunner's own ship (the pilot not yet
  flying); its way back -- put at the base to be landed -- was held by the crew's landing hold while the pilot flew, so
  it sat inside the base and died of the bump.  Now (`priv_crew_launch_waits`): a gunner at a base (the base's ship
  built since its last flight: stub273) whose game creates PLAYTYPE.IFF -- a launch's first file call, no saved game
  open -- while its pilot has not flown `kPilotSettledMs` (3 s) with its ship told is held there: DOS's create
  (src/dos/dos.cpp, INT 21h AH=3Ch) made again, the callback's IP back 4, every register as it was, the slice given
  back (idle), the game waiting at the pad with "Waiting for your pilot to launch (Esc: stay at the base)" over it every
  5 s.  Once the pilot flies the launch goes on into its ship as before.  Esc (or 3 minutes) lets it go on as it is: the
  gunner's own ship, put back at the pilot's base and landed at once ("Your pilot has not launched"; the landing hold is
  not for a flight in our own ship any more).  So a gunner's Launch always takes it to its pilot: into the turret, or,
  asked, to the pilot's base.

**The gunner's fire in the pilot's game.**  The gunner tells its turret's angles and attitude and its volleys
(`PrivTurret`, 15 a second: `shots` counted by its own bolts appearing); the pilot's game turns that turret of its own
ship and, for every volley, calls the game's gun routine with the weapons' seat that turret's for the call, its guns
on, ready and free (`priv_fire_station`: the gunner's game took the energy from its copy).  Those bolts are pictures
(`priv_copy_bolt`: their hits do nothing); both turrets of the Galaxy in turn.  The bolts' way is the view's, not the
seat's: the player's bolt (seg057:0318) asks the ship's controller for its seat (ship vtable +0x4C -> the controller's
+0x18, seg038:0000: view 4 seat 1, view 5 seat 2, else 0) and flies along the ship (0) or that turret's attitude
(0x143D / 0x143F +4); so for the call the view (ds:143C) is the turret's too, put back after it (the user, 2026-11-27:
"The guest sees it fire backwards host forward" -- the pilot's cockpit view had sent the tail turret's bolts along the
nose).  Measured on two machines (a copied bolt's travel 3 frames on, less the ship's, on the ship's axes): before,
(0.00, 1.00, 0.00) -- the nose; after, (0.00, -1.00, 0.00) with the turret at rest and (0.43, -0.24, -0.87) with it
turned, as the gunner aimed.

**The gunner's bolts themselves** (the user, 2026-11-27: "Can the firing command include xyz and facing from the guest
otherwise the blasts might be lagged?").  The gunner's game decides what its shots hit, so the pilot's copies are put
on its bolts: a new bolt of the gunner's (its shooter our ship: the laser's +0x25, the other kind's +0x4C) is a volley,
told at once in `PrivTurret.volleys` (each bolt's place, +0x14, and velocity -- its motion record, the near pointer
just before its vtable, +4: three int32, world units a second; a neutron bolt 181,760, 710 m/s), and again in the
reports of the next 250 ms (a lost word's).  The pilot's game makes its copy as before (its sound, its flash) and then
puts each bolt on the gunner's, flown on for the volley's age: the pilot stamps its states (`PrivState.ms`, its
clock), a volley echoes the last stamp and how long the gunner had held it, and what is left of the pilot's clock
since is the round trip, half of it the way back.  Measured, two machines, the pilot turning at speed while the gunner
fired and turned the turret: the pilot's own bolts had been made 75 m on average from the gunner's (88-90 m at
times), the volleys 40 ms old here (the link 18-27 ms).

**The rig:** `scripts/privtests/crew.sh` (the host loads a saved game, the guests register new pilots in Troy and
launch after it; `PLAYERS=3 SAVE=<a Galaxy's>` for two gunners; `GUNNER_AT=30 PILOT_AT=75` the early launch).  Aids:
`!privguns` (every gun's station and state, the turrets), `!privtail=<m>:<s>` (the last spawned ship kept straight
behind ours: a tail turret's target), `!privjump[=<system>]`, `!privjdrv[=<jumps>]` (the jump drive's jumps left, shown or set), `!privkillme`, `!privr8` / `!privw8` / `!privfar`,
`PRIVFILELOG=1` (the game's files, with who opens PLAYTYPE.IFF), `PRIVCREWTYPE=<file>:<hull>` (one machine alone
flown in a ship file).  Saved games for it were made from the user's OXFORD01.SAV by bytes (the first record's hull
byte, the REAL form's GUNS and TRRT: a Galaxy with both turrets armed).

**The soak** (the user, 2026-12-03: a harness of three browsers, the pilot jumping six times with random waits of 0 to
90 s, the turrets spinning until they find a ship and shooting at it, friend or foe, over and over -- "the bug that has
been dogging the player base ... is rare for me but common for users"; and "gunners shouldn't start firing until after
the player autos to the jump area"): `scripts/web-priv-crewsoak.sh`, how to run it in PRIVTESTRIG.md.  Two aids carry
it: `!privsoakpilot=<jumps>:<wait>:<seed>[:tough]` (the nav map's pick is the key script's; A, then in the jump area
flown into the jump point by hand at 500 m/s, Backspace, J; ships near when A does nothing: Tab away from them for 15 s,
twice, else ABORT) and `!privsoakgunner` (the page's stick turns the turret, 10 degrees off = full stick; fire only
within 25 km of a jump point).  Measured: after a saved game's load the destination is NONE ("Select a destination")
and A does nothing; the map's button 1 (0.117, 0.94) picks Nav 1 and A then flies (Oxford: 4.8 s, dropped 11.7 km from
the jump to Saxtogue); a click on button 2 or 3, or a digit key, changed nothing on the map in the rig.  The stick's +x
turns a turret's yaw down (some 21,700 a second at full stick: 85 degrees), and turret 2 of the Galaxy stops at pitch 2560 (its
limit), so a ship above it cannot be reached.  Retros at Saxtogue's jump point took a quadrant's armour from 500 to
122 within 2 s, and while they fought, J did nothing three times in 75 s (the pilot inside the point, 136 m from its
middle): the loop leaves them to the gunners, J every 10 s, and gives the cycle up after two minutes.  `!privdsdump=<name>`: the data segment to WCNET_DUMP_DIR (the key script's `@name` dumps another
game's).

**In the browser** (`scripts/web-priv-crew.sh`: two pages of headless Chrome, a local lobby): the host's page keeps the
saved game, picks the crew's program (its saved games listed, the pick not kept) and makes a room of 2 (code PRC-); the
guest's page joins by the code and takes the crew's program; the host's Fly starts both; the guest's new pilot launches after the host from the
pilot's base in the pilot's Centurion, sits in its turret and fires, and lands with the pilot at Oxford -- the pilot's
Centurion and the guest's own Tarsus on the same pad (looked at on both screens).  A gunner who launched first was
taken to the pilot's base and set down, as natively.

**The Orion and Righteous Fire** (the user, 2026-11-25: "can you test the stock orion's tail turret and righteous fire
by importing thecenturion from the Priv1 oxford save").
- *The Orion* (`scripts/privtests/crewsave.py orion`: the ship file the game itself wrote for an Orion bought at the
  dealer with its Tail Turret mounted, given lasers on the type's own four mounts -- 2 and 3 in front, 5 and 7 in the
  turret -- and the type's shields; the dealer's own gun mounting needs a click on a hardpoint that no rig of ours
  makes yet): `SAVE=privsaves/ORION01.SAV scripts/privtests/crew.sh`.  The gunner's game listed the two turret lasers
  as its seat's (station 1, on) and the two in front off; a pirate kept 700 m behind was destroyed in the pilot's game
  by 16 hits of 20, the laser's; the volleys shown in the pilot's game; landed with the pilot at Oxford, its own
  Tarsus its own again.  (The rig's target at 250 m died of the Orion's own bumps before a shot: the two ships'
  collision reaches that far.)
- *Righteous Fire* (`RF=1 scripts/privtests/crew.sh`): the host's NEW answers "Load an old Privateer ship?" with y
  and picks OXFORD01 -- the Centurion with its 189,187 credits on Jolson's pad -- and launches; the guest registers a
  new Righteous Fire pilot (n) and launches after it: aboard in the tail turret, the pinned pirate destroyed in the
  pilot's game (six hits of 62), the pilot's jump to Oxford followed 6 s behind.  No error of the game's on either.
Seen on the way: a pilot sitting at the title screen tells a base of the title's own bytes (Righteous Fire's said base
0 of system 58 before the import): a gunner launching then would be taken there.  Not met in play (the pilot is in a
game by the time anybody launches); left.

**No turret** (the user, 2026-11-25: "what about a ship without a turret or without a bought turret. What happens? can
we give the user something meaningful to do like rebalancing shields in WC2"; "and what happens on the galaxy if there
is no turret purchased or the orion").  Measured (`crewsave.py turrets <in> <out> [ids]` makes the saved games): a
Tarsus, an Orion without its Tail Turret, a Galaxy with neither -- every guest rides as a passenger: in the pilot's
cockpit, the ship's own copy put where the pilot's is, the views F1-F4 its own to look through, every gun off (a gun on
a turret's mount stays off for everybody: no seat fires it), no missile, no error of the game's.  A Galaxy with one of
its two turrets: the ship's turrets that are there go to the gunners in order -- the first gunner mans it (whichever
of the two it is: the game makes it its first, F5), the second rides.
**What a crew member does for the ship besides shooting.**
- *The ship's power* (the user: the game's shield level from a crew seat, tried first, "is too destructive. Can we have
  toggle like s to rebalance shields to be more even and enter to draw shield energy to guns if guns energy are not
  full and tab can move gun energy back to shields if shields are not full.  Energy should be conserved").  From any
  crew seat S makes the four shield quadrants even (their sum kept), Enter moves 10 points from the shields (each
  quadrant its share) to the guns' energy as far as it has room, Tab 10 points from the guns' energy to the shields
  (the emptiest quadrant first, as far as they have room): `PrivCrewKey`, done in the pilot's game at its frame
  (`priv_ship_power`) and on the sender's copy.  Both are kept in the same units (256 to a point): the shields in the
  damage model (+0x31 + 6q now, +0x10 + 2q each quadrant's size), the guns' pool in the ship's energy object (far at
  the ship's +0x52, vtable 0x19FA: +0xC now, +0xA its size, 130 points on the Centurion against 300 a quadrant).
  Measured in the pilot's game, the whole the same before and after every move: a quadrant at 159 of 300 evened to
  264.8 each; four Enters while the pilot fired, 10 points each into the guns; Tab with the shields full, nothing;
  Tab with a quadrant down, 10 points into it.  The game's own S, Enter and Tab (its shield level, the missiles, the
  afterburner) stay the pilot's.
- *The comms* (the user: "Comms would also be very useful so that either pilot or secondary can run the comms").  The
  game's comm menu puts its choice, a number, in the target ship's comm record (its controller's +8: +6, 0xFFFF none)
  and that ship's pilot takes it at its next think (seg096:03FF) and answers (seg013:0951).  A crew member's game
  shows the pilot's ships as copies whose pilots are held, so the choice stays in the copy's record: taken out each
  frame and told to the pilot's game (`PrivCrewComm`), which puts it in the real ship's record -- the real pilot
  answers and acts on it there.  Every line on the pilot's comm, whoever asked, is told to the crew (`PrivCrewLine`),
  whose copy of that ship says it (`priv_ship_say`: the face on the comm screen, the text on the message bar).  The
  turret's cockpit has no comm screen: a gunner steps to the cockpit's forward view with F1 (its guns are off there,
  the stick does nothing) and back with its turret's key.  Measured: the gunner's F1, C, the merchant, message 1 --
  "a crew member's comm message 1 for ds:B338 (MER_DP): handed to it" in the pilot's game, the merchant's "Good to
  see a friendly ship." on both, with its face on the gunner's screen; the pilot's own talk with a merchant shown to
  the gunner the same way.  Not carried: a talk with the base (each game's base is its own object), and a line whose
  speaker is not shown in the crew member's game (a militia ship far off).
- *The tractor beam* (the user, 2026-11-27: "ensure in privateer turret mode that tractor works with cargo adding it to
  main inventory and power use is linked if that's how it's supposed to be"; "It needs to work end to end on the
  website so users can select turret mode").  The game's tractor is a launcher (kind 0x34, `BEAMTYPE` "TRACTOR")
  worked from the station it is mounted at: the user's Centurion has it at mount 6, station 1 -- the tail turret.  The
  launcher's button (Enter) runs seg120:03E5: from the pilot's seat the launcher picked with W, from a turret's seat
  (seg120:05F5..0669) the tractor whose station is that seat; it fires on the ship's target (ovr393:024C: the
  targeting system's +0xC -- in a turret's view the game keeps the turret's own choice, T picking among what that
  view sees) a beam object every other frame while held.  Measured alone in the tail turret: the pod behind targeted
  with T and Enter held, the 40-unit pod aboard within 2 s, 200 of the pool's 33,280 taken by the pull.
  So in a crew the turret's gunner works it.  Enter is the crew's power key, so the crew's tractor key is **B** (or
  a stick's launcher button), held in the turret's view with a pod targeted (T).  The gunner's game tells it in its
  `PrivTurret` (`tractor`, and `tractor_id`: the pod's id in the pilot's game, its copy here being the target), and
  the pilot's game runs seg120:03E5 for it each frame it is held (`priv_tractor_station`): the weapons' seat that
  turret's and the target that pod for the call, both put back after.  The beam is the game's own on the real ship
  and the real pod: the pod is drawn in where the pilot's game has it, its cargo goes into the pilot's hold by the
  game's own capture (the hold's size, the pilot's to keep at the landing), and the pull is paid from the pilot's
  energy.  The gunner's own game never pulls or claims a pod of the pilot's (its copies are pictures).  A pod of the
  pilot's gone from its scene is told to the crew (`PrivPodTaken` with `units`, `hold`, `room`): their copy is put
  away at once, and "Cargo aboard: 40 units into the hold (40 of 50)" shows on their screens.  B where it cannot work
  says why ("The tractor beam is the pilot's on this ship", "... is in the other turret", "Target a cargo pod (T)").
  Measured (`scripts/privtests/crew.sh` with `HOSTX`: X, `!privaim=150:1:b` -- the pod put behind -- and
  `GUESTX`: `!privtargetpod`, `+b`): "turret 1's tractor beam on our cargo pod", the pilot's pool 33,280 -> 33,080,
  "our cargo pod is gone (turret 1's beam on it): 40 units aboard (the hold 40 of 50)", the gunner's notice; the
  pilot's own target left as it was.  In two browser pages (`scripts/web-priv-crew.sh`: the lobby's Ships menu set to
  "one ship, crewed", the guest's B pressed on the page): "turret 1's tractor beam on our cargo pod", 10 units aboard
  the pilot's hold, "Cargo aboard: 10 units into the hold (10 of 50)" on the gunner's screen, then the landing as
  before -- CREW OK.  (The pod drifts off at some 40 m/s after X; the beam reaches some 350 m, the launcher's +0xB.)
- *The ship's energy, one pool* (the same request).  The game's turret guns draw on the ship's one pool, as its forward
  guns do.  Before, a gunner's volley was free in the pilot's game, and the gunner's copy had a pool of its own.  Now the
  pilot's game takes each shown volley's energy from its pool, at the game's rate (each gun's +0x33 x 256), never below 0.
  The call itself stays free, so the bolts always show.  The pilot's `PrivState` carries the pool (`energy`), and
  the gunner's copy is set to it as each state arrives, so the gunner fires from what the ship has.  Measured: the
  gunner's Space held 5 s, the pilot's pool 33,280 -> 28,172 -> 24,038 -> ..., the gunner's copy showing the same
  values as each report came.
Put to the user, not built: the missiles (select, lock and launch from the second seat), the targeting (T and L for
the pilot).

**Open:** the dealer's gun mounting by a rig (the hardpoint's click); the gunner's picture between the pilot's reports
(the attitude is not carried on: fine at 28 reports a second on one machine, to be looked at over a real link); the
gunner's copy of the pool is the pilot's as last told, a link's delay behind (a volley of the gunner's not yet paid
there is given back by the next report: over a slow link a few more shots than the pool allows, the pilot's pool
stopping at 0); the landing fee (50) of a gunner's bounce; Righteous Fire
flown as a crew (the same program: not yet run).

## 34. Slow frames: the per-frame probe, and what makes a fight's frames slow (2026-11-25)

The user: in multiplayer in Chrome from the Oxford save, "usually pegged at 29.8 fps but sometimes it drops down to
17 fps. On some of these the time is spent in JEMM, but other times is unclear ... can you log traces for any frame
longer than 47 ms"; then "I'm less concerned about the frame of ship appearances for the first time than the more
steady state fights that can last minutes and still have min frames".

**The probe.** `WCPRIVSLOW=<ms>` (on the page `?env.WCPRIVSLOW=47`) measures every flight frame, from one controls
entry (seg088:0B2E) to the next: wall and emulated time, the guest's instructions (its CS:IP sampled at every
periodic call, one per 1000 instructions), the host's time by the main loop's parts (`include/wc_fprof.h`: the core,
callbacks, timed events with the 640 x 400 retrace and the present, the ms ticks, the yields to the browser, the idle
sleeps, the frame hook itself), the software interrupts by number, AH and caller (the first call's stack and BP chain),
the DOS seeks and reads, DOSBox's TLB clears and refills.  A row a frame goes to `WCNET_DUMP_DIR/fprof.csv`; a frame
longer than the threshold on the wall clock is logged in three or four lines ("slow frame N ... host: core ...", its
interrupts, its reads, its code by segment).  `WCPRIVSLOW_HOOKS=1` also counts the core hooks by place and the TLB
clears by the guest's CS:IP (logged every 500 frames), `=2` times every hook call.

Measuring is not free in a browser: a clock read from wasm is about a microsecond, and the core leaves for the
layer's periodic call every 1000 instructions, so the main loop's slices (some thousands a frame) are timed one in 16
and counted 16 times; timing every slice took 3.5 ms a frame, timing every hook call 5 ms more.  Chrome's tracing makes
a third of the main thread "(program)", and starting or stopping its profiler holds a timer back 80 ms.

**The page's log.**  `log()` (web/wc.js) rewrote the whole text of `#log` (up to 200,000 characters, wrapped) for every
line and read the layout back for its scroll: about 15 ms a line, more with several, so every line the layer logged in
flight ("a hit", the nav points, comms) was a missed frame.  Lines now go to the page at most four times a second, each
batch a block of its own (only the new block laid out); "Copy log" takes what is pending first.

**What was measured** (headless Chrome on the dev machine, two pilots in a loose room at Oxford, five pirates spawned,
the two turning toward each other and firing for 60 s): 28 to 29 frames in every wall second, about 11 ms of a frame
to spare; with Chrome's CPU slowed down twice, 16 frames a second at the median and nearly every frame late on the
host (the guest's work fits its 35 emulated ms; the browser cannot run it in 35 real ones).  So a slower computer's
low frames are the frames with the most guest work.  What makes that work vary from frame to frame (share of the
variance of the instructions a frame): seg198, the magnified ship's columns (the loops round the column fills: 24% for
the host, 59% for the guest with the other pilot close and large), seg039 (collision tests and the AI's vector maths,
8-16%), JEMM (5-10%, some 44,000 instructions in every frame), seg000 (3-7%).

**JEMM's maps.**  seg145:05B3 turns an EMS address into a far pointer through a window of six of the large frame's
pages (physical pages 12h-17h, slot = logical page mod (7 - pages wanted)); when a slot's page changes it maps all
24 entries of its table at DS:68A4 at once (INT 67h AX=5000h CX=18h).  JEMM's map routine (live 0018:5C4C, JEMM.OVL
offset 394Dh: live = file + 22FFh) writes four page-table entries a pair, about 45 instructions, then reloads CR3: some
1,100 instructions a call, 70 or more calls a frame, 98% of JEMM's time in a fight.  JEMM's real-mode part (01A2)
also switches to protected mode through DOSBox's VCPI (INT 67h DE0Ch) some 60 times a frame: with CR3 and CR0 that is
some 420 clears of DOSBox's TLB and 2,300 pages looked up again a frame, but only 1 to 1.5% of the browser's time.

**First appearances.**  The first ship or weapon of a type in a flight is read from PRIV.TRE (`TYPES\TALNWIMP.IFF`,
`APPEARNC\GLADIUS.IFF`, `HEATSEEK.IFF` ...) and parsed through the EMS window: 1,300 to 3,000 maps, 100 to 190 ms in
one frame.

## 35. JEMM's map made natively (2026-11-26)

The routine of section 34 (live 0018:5C4C, JEMM.OVL 394Dh, FNV-1a 138440BF over its 112h bytes) is a twin now
(src/cpu/wcnet_priv_native.cpp, `jemm_*`): entered at its loop's top (5C83, `dec word [bp+0Ah]`), it does the pairs
in JEMM's order -- the pair's words from the caller's array through FS, the handle's record at EBX (+2 its pages,
+0Ch its entries), DS:0DAh and DS:0EEh (or 280h in the large frame), four entries copied (or 000A0007h four times for
a page unmapped) -- every read and write as JEMM's own, one after the other (a page-table write can change what a
later read finds, as in JEMM's own run), and leaves at 5D44 (`mov eax,cr3`: JEMM reloads CR3 and returns itself) with
JEMM's EAX, ECX, ESI, EDI and the flags of its last `dec` (the CF kept from the last `add`).  Every place a pair reads
or writes is tried before the pair is begun; a place that would fault, or a pair for JEMM's error path (a physical
page out of range: 8Bh; a logical page past the handle's: 8Ah), goes back to JEMM's own code at the loop's top with
nothing of that pair done.  The user: "we need some way to validate it and make sure we didn't cause other bugs.
JEMM is notoriously complex".

`WCPRIVJEMM`: unset or 1 the twin, 0 JEMM's own code, `check` JEMM's own code with the twin's result worked out at
the top (its writes kept aside, read back from there) and compared at 5D44: every byte written, EAX ECX ESI EDI and
the six condition flags; a count of the paths taken (pairs mapped and unmapped, the large frame or the 64 KB one).
Measured (natively, `check`): the Oxford fight in a room of two (40,000 maps a machine), the jump test (three pilots,
shops, a jump drive bought, Troy and Pyrenees, 95,000), the load test (four pilots, eight pirates, missiles, 75,000),
the crew test (a turret's launch and landing, 40,000) and Righteous Fire's crew (55,000): no map differed, none was
left to JEMM; 26,000 pairs unmapped among them (all at the start), every one in the large frame (the 64 KB frame's
and the "how" flag's paths were never taken: the twin does them as JEMM's code says, unchecked in a game).  With the
twin the same runs end the same way (no error, no death, the program never restarted, the same jumps).

Two runs of one script cannot be compared byte for byte: two runs with JEMM's own code already differ at the first
flight frame (DOSBox sets the BIOS clock from the host's), and a twin takes fewer emulated cycles, so everything
after it happens earlier.  JEMM's instructions in the solo Oxford fight: 33,700 a frame on average (546,000 at most)
with its own code, 9,200 (57,000) with the twin -- its entry and VCPI trips are left.

## 36. The twins' copies and fills written a page at a time (2026-11-26)

The browser's profile of a two-pilot fight (section 34) had a fifth of its busy time in the core hooks, half of it
in their own code: the twins' results applied a byte at a time.  A copy's or a fill's bytes are kept as (place,
value) pairs and were each written through `mem_writeb_checked`: some 117 KB a frame in a fight, seg181:000A clearing
the view (13 calls, 79 KB) and seg205:0002 showing the cockpit's window (37 KB).  Now a run of consecutive places in
one 4 KB page has its first byte written as before (the TLB filled as that write fills it, the page's dirty bit set
as it sets it) and, where the TLB then writes that page directly (memory), the rest of the run is copied at once --
what each byte's write would have done; a page with a handler (the VGA's: two thirds of the bytes are memory, a third
the VGA's) still gets every byte through its handler.  `WCPRIVTWINS_VERIFY=1` reads every run back through DOSBox's
own reads: 160 million bytes in a solo fight at Oxford, none differed; the crew test as before.

## 37. Open rooms: pilots come and go, up to 32 (2026-11-27)

The user's brief (2026-11-27):

> Privateer is a hit but right now the player list is too fixed. Since the multiplayer is decoupled we need people to
> be able to join a room code after it launches and leave, etc. This means we might have a large number of players
> (eg maybe even up to 32 or whatever lobbylink supports) come and go and able to use the loose multiplayer to deal
> with being in a similar system etc. For now we can assume that no more than 8 players will coordinate to be in the
> single nav at once, if that's a necessary requirement. But ideally it's just come and go--you know the room code
> then you can join in...later you can leave and come back--and it's all free play and the room limit is very high.
> This should be the default room limit (32). Of course players can reduce it to 1 (single player) or 2 or 3 or 4 if
> they need to ensure no one crowds in, but generally best is to just check that private button, so the default
> should be this kind of loose multiplayer where people come and go at will. Hopefully the ones that go time out
> eventually to leave room for others...but clearly they won't be saying "I'm at nav 3" if they've timed out--so it
> shouldn't affect scalability as long as we don't have universal sync points.

**What was fixed about the old room.**  The session was a star (section 7): the host (seat 0) the only link of every
guest, relaying every message to every other guest, deciding the nav points' owners, and its departure closed the
room for everybody ("(the host) is gone: the room is closed").  Seats were 8 at most (`kMaxSeats`, the page's
`maxSeats`), a guest's Fly waited for the host's, and the page made rooms whose seats only their own tab could take
back (`token-only`): a closed tab held its seat until the room died.

**An open room** (`wcnet_priv_session.cpp`, `PrivNet::mesh`; every lobby room but a crew's -- a crew's and TCP are the
star as before).  lobbylink already links every pair of a room's browsers (each client offers to every higher seat,
the browser's TypeScript client and the native Rust one alike), so:

- A pilot's seat is its room seat (`LobbyHub::self_id`, the stream's `room_seat`), up to 32 (`kMaxSeats`: the masks
  of seats are 32 bits).
- Every pilot links with every other: a link opened to each seat whose channel is up (`link_mesh`, every 250 ms,
  `peer_up` first so nothing waits), and one taken from the listener for each that speaks first; each side says its
  hello once on its link (`send_hello`: callsign, face, friendly fire, `mesh`, and `player` = the seat it is said to,
  which an older page's guest takes as its own).  A hello is answered with our presence and the owners' table.
- Nobody relays.  Presence and chat go to everybody (a few lines a minute each); a pilot's ship (15 a second), the
  ships it runs (10 a second) and its gunfire's copies go only to the pilots in its system within 60 km by their
  presence or their latest report (`wants_our_space`): the traffic is the pilots near each other's, not the room's.
- What the host decided, the lowest seat present decides (`decider_seat`, `deciding`): the nav points' owners
  (section 9).  A newcomer of a lower seat takes over once it has heard the table (who had each point this round),
  which every pilot sends it with the hello's answer, or after 4 s with nobody's.  The friendly fire rule is the
  lowest seat's heard (`ffSeat`).  The decisions are the only thing any one machine does for the room, and nobody
  waits for them: a wing's spawn with no word yet is decided by the same rule on the spot (section 9).
- A pilot leaving (its link closed: its page closed, crashed, or gone) is said in the log, its ship given back at the
  next frame (`Puppet::release`: its seat may be another's next), its encounter ships go stale as before; the room
  goes on, whoever left -- its maker too.  A pilot whose reports name another ship than ours of it (bought at a base,
  or another pilot in the seat) is made again (`Puppet::made`).
- A hub's answer (a hello from seat 0 with `player` and no `mesh`: a crew's room, or a host on an older page) makes us
  its guest as before (`become_hubs_guest`).

**The page** (`web/wc.js`, the registry's `openRooms: true, maxSeats: 32` for Privateer and Righteous Fire):

- The Players box starts at 32 for Privateer (no "beta" tag; a phone still starts at 1; a number the pilot typed is
  kept whatever the game), down to 1 (alone, as before) or anything between.  Private keeps the room out of the lobby.
- Nobody waits for anybody to fly (`guestWaits` is off in an open room); the host's Fly still starts the pages in the
  room that have not started (as before).
- An open room is made with `allowReplacement`, `token-or-claim-after-timeout`, `claimAfterMs` 120,000: a page says a
  line every 25 s (`roomBeat`, in flight too), so a seat silent two minutes is a pilot gone without leaving (a tab
  that crashed, a computer asleep), and a newcomer to a full room takes such a seat (`connectRoom`: claims four at a
  time).  A page closing (or reloading, or going elsewhere) in an open room leaves it (`pagehide`: the seat back at
  once, the others' links closed at once).
- A page coming into a room with pilots in it did not make it: its Ships choice is the room's ("own" until the
  maker's hello says "crew"), the box greyed even in seat 1 (a newcomer in the maker's seat).  Leaving gives the
  browser's own choice back.
- The roster of a big room lists who is in it and "N seats free", not every empty seat.

**Limits kept.**  At one nav point the game's near heap is the limit (section 15): the memory governor makes puppets
only while there is room and gives back the farthest first, and the co-op extras stop at +3 (6 pilots and more): the
user's "no more than 8 at a nav" is what was measured.  Every browser of a room holds a link to every other (31 in a
full room; STUN first, TURN only after a failure).

**Tests.**  `scripts/privtests/openroom.sh` (native, a build with lobbylink: configure's default, `build-lobby`): HOST
and GUEST1 fly, GUEST2 comes while they fly, HOST is killed (a crashed tab), HOST comes back as BACK2; checked: the
late comer sees both, GUEST1 hears HOST leave and decides, BACK2 and GUEST1 see each other ("OPEN ROOM OK").
`scripts/web-priv-open.sh` (three browser pages): ALPHA hosts with the page's 32, BRAVO comes while ALPHA flies, ALPHA's
page closed, CHARLIE comes in ALPHA's seat; pictures of both screens at each stage ("OPEN OK").  `web-priv.sh ROOM=1`
(the gate's): a native pilot's open room of 32 and the page in it.

## 38. The others' guns as they are: their own guns, at their own rate (2026-11-27)

The user (2026-11-27): "when a player flies around a tarsus say with a laser and a tachyon or twin lasers, the other
players see 2 mass drivers firing at rapid speed. I suspect the bolt type is not being sent with the fire command".

**Measured** (`!privguns=all`, a new aid: every ship's guns in the scene with their bytes): a new pilot's own Tarsus
(PLAYTYPE) has one LASER at mount 2; the others' copy of it -- made as the stock TARSTYPE (section 8) -- two MASS at
mounts 2 and 3, and a copied shot fires the copy's own guns (section 18).  And the rate: the shot was told from the
entry of the game's gun routine (seg120:0004), which runs every frame the fire bit is held, a gun ready or not; a
pilot holding Space sent one every 120 ms, each a volley on the copy -- a pilot whose guns were all off (a new
pilot's are until G) fired nothing while its copy fired 8 volleys a second.

**A gun** (0x3C bytes in the far heap, the weapons record's list at +0xE): +0 its bolt's speed (int32, world units:
a laser's 1,400 m/s), +4 870 in every gun, +8 its name, +0x11 its bolt's appearance ("Lasr"), +0x16 its bolt's type
("LASRTYPE"), +0x1F the gun's type (GUNS.IFF's id: 3 mass, 5 laser), +0x20 group, +0x21 mount, +0x22 station, +0x25
refire in ms, +0x29 damage, +0x2B refire delay, +0x2F the time since its shot, +0x33 a shot's energy, +0x35 on.
Nothing in it points anywhere: a gun fires a bolt of the type its name says.

**Now:** a pilot's game sends its guns (`PrivGuns`: each gun's first 0x36 bytes, the time since its shot zeroed) when
they change and every 5 s while a pilot is near (`wants_our_space`); the others give their copy of its ship those
guns at the frame (`priv_ship_set_guns`): the pilot's forward guns (station 0) onto the copy's forward guns in order,
everything but the copy's mount (its own type's hardpoints) and the time since its shot; a copy's stock gun beyond the
pilot's count goes to station 3, which no seat fires from; the guns switched on in group 0 (all of them when the
pilot's say none), and the copy fires group 0.  A turret's guns are left as they are.  And a shot is told only when a
gun of the ship fires now (switched on, of the station the ship is fired from, its refire done) -- for every ship, so
the pirates' copies fire at their own rate too.  Measured: the copy fires the pilot's LASER (its red streak, one
mount) at the laser's rate, 15 copies in the time the old build fired 36; the pilot's own scene 11 bolts in flight,
the copy's 10.  Open: a pilot with more forward guns than its ship's stock type shows only as many.

## 39. The others' afterburners lit (2026-11-27)

The user (2026-11-27): "the ability to see other players afterburner engines. Right now they never shine even when
players hit tab and buy the afterburners. The graphics are always zero".

**Found** (`!privshipdump`, a new aid: the player's ship object, each far object it points at, its controller and the
controller's control record, logged at the frame; OXFORD01.SAV's Centurion has an afterburner): with Tab held and let
go twice, the only byte of all of them that follows Tab is the control record's +0x1E bit 0 (the byte whose bit 2 is
the guns' fire, bit 1 the launcher, bits 3-6 the gun groups: section 18) -- the energy object's level aside, which the
burn drains.  A copy's AI is held (section 8): nothing ever sets the bit on it, and its engines never shone.

**Now:** `PrivState.afterburner` carries the pilot's bit (15 a second while near, `priv_ship_afterburner`), and the
copy's record gets it every frame (`priv_ship_set_afterburner`), out when the reports stop for a second; the copies'
own writes of that byte (a shot's fire bits) keep bit 0.  Measured, GUEST facing HOST's Centurion 640-850 m away while
HOST burns: its four engines glow blue on GUEST's screen, dark before the change and dark again once Tab is let go.

## 40. A computer asleep in an open room: the decider's handoff, the way back, and a move told at once (2026-11-27)

The user (2026-11-27), on section 37's open rooms:

> For the 2 minute: when they regain connectivity are they going to rejoin without returning to the menu.  Thats the
> ideal experience.  So they can sleep the laptop and then wake it and continue playing.  The 15s where I am has to
> also change if a player moves a bunch eg for pressing a.  Often there will be a group and someone autos in and
> spawns a bunch.  What happens during the low player handoff during that two minute disconnect dance if it's lowest
> player.  It's effectively single player until new just elected?  Then another 15 to establish who runs each nav?
> That seems ok but it must be robust.  Ensure the flames work at high Rez too at 640 crosshairs

**What it did before.**  A laptop put to sleep stops answering; its links fail at the others some 30 s later (ICE's
consent checks), its page's lobby connection is lost.  While a game ran, the page never made that connection again
(only a page in the room's menu did: section 37's `resumeRoom`), so the woken laptop flew alone until its pilot went
back to the menu.  If it was the lowest seat, the others went on taking it for the decider until its link failed:
no table for those 30 s, and a nav point it ran stayed its, so a pilot arriving there had its wing refused for a game
that would not make it.  The 2 minutes were never part of it: they are only how long a full room's seat is kept for
a pilot gone silent (`OPEN_CLAIM_MS`) before a newcomer may take it.

**A move told at once.**  A presence went out on A (with the place before the autopilot flies), a jump, a launch, a
landing, a nav point's sphere entered or left, and every 15 s.  Now also whenever we are more than 5 km
(`kMovedMetres`) from where our last presence said, at most once a second (`WHY_MOVED`, sent as a period's presence:
nothing for the others' comm lines): the autopilot's drop, an afterburner's run.  The pilots where a pilot arrives
hear of it within a second and send it their ships at once (`wants_our_space`); the nav point's owner is decided on
the spot as before (section 9: who is there by presences and the latest reports).

**The decider's handoff.**  The decider says its table every 3 s (`kOwnersEveryMs`).  One silent 8 s (`kQuietMs`)
since it became the decider or since its last table is passed over (`Peer::quiet`) until it speaks again: the next
seat decides from the copy of the table it holds (every pilot holds the decider's), so nobody plays alone in the
meantime -- each game runs its own ships and shows the others' as before; only the sleeper's ships go (20 s without
word, then its link's failure).  A table is taken only from the decider as we have it or a lower seat (no longer
anybody's: a seat passed over at one machine must not undo the next one's).  A pilot heard nothing from for 25 s
(`kSilentMs`; a presence comes every 15 s whatever it does) runs no nav point (`responsive`): its nav points go to the
pilots there at the next decision, a mission's nav point is no longer kept for it, and a wing call ignores a table
whose owner is silent (decided by the rule on the spot instead).  Measured (`scripts/privtests/sleep.sh`, the lowest
of three stopped 60 s): both others pass it over 8 s on, pilot 2 decides, pilot 3 takes pilot 2's word, the two see
each other throughout; the sleeper's encounter ships go from their screens 20 s on, its link fails a little later.

**The way back.**  The game knows it was away when the wall clock jumps more than 5 s between two of its polls
(`kAwayMs`; the emulated clock stood still): it says where it is at once and, before deciding again, listens for the
room's table (`listening`, up to 4 s) -- the others went on without it.  So does a pilot whose first link comes after
being alone (come in, or all its links made again).  The table it listens for is the one sent by the decider or by a
pilot that decided until a moment ago (`PrivOwners.decider`; the others' copies may be older): every pilot answers a
hello with the table, the decider even with an empty one.

The page (`web/wc.js`) of an open room joins the room again while its game flies (`rejoinsFlying`): when its
connection is lost or ended (but not superseded: another tab with our seat), and when it comes back from a sleep -- a
worker's clock ticks every 2 s, and a tick 10 s late (`WOKE_GAP_MS`) means the page was asleep or frozen, its links
most likely gone.  `resumeRoom` closes the old connection without the leave (`close()` says one, which would free the
seat), joins with the seat's token -- the same seat; if a newcomer to a full room took it (2 minutes of silence), the
lowest free one; a full room is tried again every 20 s while the game flies on alone -- and the game's transport
(`src/wclobby_web.js` `follow`, every 500 ms) takes the page's new connection: every link of the old one gone (a new
generation each: the game's streams close), its seat the new one's.  The others hear `player-rejoined` and make their
links to it again; the game makes its own as they come up (`link_mesh`), says its hello, listens, and decides again
if it is the lowest seat.  A game that finds itself in another seat (`LobbyHub::self_id` is now asked each time)
closes its links, takes the seat (the ship it showed for that seat's pilot before it given back) and goes on.  Never
the menu: the game runs on throughout.  The transport waits 15 s for the page's new connection after its old one
ended (`lobbyRejoins`), and only an open room's; other games are as before.

**The flames at 640 x 400.**  Section 39's afterburner, looked at with the hi-res picture on (WCPRIVHIRES=1, and
"space" -- the sprites alone): GUEST facing HOST's Centurion 640-650 m off, HOST on afterburner: its four engines glow
blue at every level, the reticle drawn fine at level 2, as at 320 x 200 (the copy's control record is the game's; the
hi-res picture draws what the game draws).

**Tests.**  `scripts/privtests/sleep.sh` (native, a build with lobbylink): three pilots, the lowest stopped 60 s
(SIGSTOP: a computer asleep), a pilot put 30 km off nav 0 (`!privgonav=0:30000`: in no sphere); checked: the move
told at once and heard, both others pass the sleeper over, the next decides, the two see each other, the sleeper
knows it was away and decides again once it has the room's table ("SLEEP OK").  A native machine has no page: its
links come back by lobbylink's own rebuild.  `scripts/web-priv-sleep.sh` (two browsers): ALPHA's Chrome stopped whole
for 60 s (every process of it); BRAVO passes ALPHA over and decides, ALPHA's ship goes from its space; ALPHA's page
wakes, joins again in the same seat while its game flies, the links come back, each sees the other's ship, ALPHA
decides again; pictures of both screens before, during and after ("SLEEP OK").

## 41. An open room told to the lobby's late comers by its lowest seat present (2026-11-27)

The user (2026-11-27): "the lowest player/ host if connected keeps answering open privateer games if it's public so
people loading the page late after game start still see PRV-1212 open messages in the associated main lobby chat".

**Before.**  A room is offered in the public lobby's chat (`hall.js`, WC-LOBBY) by its maker's line ("PRV-1212 ..., 31
seats free": Fly says it when the room is public with a seat free); a pilot coming into the lobby later is shown each
pilot's last line only while it is younger than 15 minutes (`REPLAY_AGE_MS`), and only from pilots still there.  So
15 minutes into a flight, or once the maker had left (an open room goes on without it), a page loaded late saw no
sign of the room in the chat (only "Join open game" found it).

**Now.**  A newcomer's link to a page in the lobby gets that page's standing offer (`opts.standingOffer`, sent as a
line said just now) before its last line: an open room's (`comeAndGo`), public, with a seat free, from the lowest seat
present in the room (the server's roster: occupied and connected) -- the maker until it leaves or its computer sleeps,
then the next.  One page of the room says it (a newcomer takes one replayed line a minute from a seat: the others'
pages would each add one), and only to the newcomer: nobody already in the lobby hears it again.  A page a link to the
room brought is not in the lobby (`hall.auto`: that pilot has somebody to fly with); when it is the one to answer it
goes in (the page's 2 s clock), unless its pilot left the lobby.

**Private stays private.**  A page knew a room was private only from seat 1's hello (lobby seat 0, `hostPrivate`); in
an open room the maker may be gone and a newcomer in its seat says its own box.  The maker's choice is now carried in
every page's hello with the time it was set (`roomPrivate`, `privAt`; the latest kept), so every page of the room keeps
it whoever leaves, and neither "Join open game" (`openRoom`) nor the standing offer gives a private room away.

**Test.**  `scripts/web-priv-open.sh`: after ALPHA's page is closed, BRAVO (its page brought by the room's link) goes
into the lobby; CHARLIE, a visitor loaded then, is shown BRAVO's line with the room's code and its free seats in the
lobby's chat, clicks the code and is in the room.

**The relay's ports** (asked the same day: "How do we up the server 100 port limit").  lobbylink's TURN server is
coturn with `min-port=49160`, `max-port=49260` (`deploy/turnserver.conf.template`; its setup scripts open that range):
101 relay ports, one per relayed side of a link.  Raised on the server by editing `/etc/turnserver.conf` (49152-65535,
coturn's own default), opening that UDP range in ufw and the provider's firewall, and `systemctl restart coturn`.

## 42. Added ships: the Stiletto (2026-11-27, branch `stiletto`)

The user: "I want it so you can purchase the stiletto in privateer after talking to admiral terrell after winning the
original campaign ... To do this we would need a new cockpit. It would look like a very cramped version of the
centurion cockpit with 2 VDUs instead of one, very much like the epee. I have the sample cockpit in ~/stiletto_cp but
it was made by hand and the style doesn't much match. That' show I want the dials to be...can you manufature at
runtime the actual cockpit from the centurion and orion pieces. It needs to be able to coexist with other players ...
Lets start by just making it flyable and hack a version of the oxford savegame ... The stiletto should have 2
configurable weapons. engine up to level 2 shield up to level 1 or 2. Cargo space should be about 10 or 20 or 30 ...
no turret obviuosly. Think extensibly since we may want a place to insert the demon as well ... Make sure to have this
on a branch in case it causes instability or people don't like it".

**Done in this step:** a saved game's pilot flies a Stiletto, alone or in a room; its cockpit is made at run time.
Nothing is merged or deployed.

Code: `src/cpu/wcnet_priv_ships.cpp` (the table `kShips`, the TRE, the hooks), `src/cpu/wcnet_priv_cockpit.cpp` and
`wcnet_priv_stiletto.h` (the cockpit), `scripts/privships/` (`privart.py` the art formats, `stilcock.py` the cockpit's
recipe, `stilsave.py` the saved game).  `WCPRIVSHIPS=0` runs the game's files as they are.

**An added ship is flown on one of the game's four hulls.**  The game knows hulls 0-3 (ds:655E) and answers by that
number in its own code in some twenty places (switches of four cases: the hold's size, the dealer's screens, the
sale).  A fifth number would be read as none of them.  So the Stiletto is hull 2, the Centurion's, and what makes it
a Stiletto is what the game reads by name:

| what | where the game takes it from | what the layer does |
|---|---|---|
| the ship in space, its gun mounts, speed, turning, afterburner | the appearance: `APPEARNC\STILETTO.IFF`, and by its SKEL number a record of `APPEARNC\SKELETON.IFF` (FORM GUNS / LNCH: a POSG per mount; FORM GUID SHIP: 500 kps, 1,400 on the afterburner) | nothing: the game's own data, as its Stilettos fly |
| which appearance and cockpit | `OPTIONS\APPRCOCK.IFF`, a row per HULL (appearance, cockpit: "FIGHTER", "FIGHTCK"), sought by the flight's set-up (ovr262:07AF) through the IFF reader's table seek seg214:03DF | a row per added ship after the four; the seek that returns to ovr262:0941 is given that row |
| the cockpit | `COCKPITS\<name>.IFF` and `.PAK` | new files STILCK.IFF / .PAK, made from the game's (below) |
| the weapons display's picture of the ship | the appearance's FORM MFDS chunk WEAP: only the four player ships have one, and a second VDU shows the display at once (without it the game's error 150E) | made from the Stiletto's own target-display drawing (TARG's first four parts as one shape, nose up, in the colour the Centurion's picture uses most) |
| the guns' marks on that display | SKELETON.IFF's POSG, its last two words | the Stiletto's two moved from +-20 to +-16 (the user: "pulled together too so they touch the stiletto wings") |
| the ship in the landing and takeoff scenes | `MIDGAMES\SHIP2CHR.IFF` (appearance -> a number; not found is the game's error 61F3) | a row: STILETTO -> 2, the Centurion's pictures for now |
| the hold's size | the game's code by the hull: ovr269:0AA5, 0B40, 0B89 set it, 173B writes it to the ship's file, 0BD2 tells the expansion from a file's size (the Centurion's 50 or 75, else its error 7024) | hooked by their code's bytes (they are in an overlay: no fixed segment): 20, and 30 with the expansion |
| what the dealers sell | `OPTIONS\LIMITS.IFF`: per hull the item numbers NOT sold | the Stiletto's owner reads a list with the tail turret, shield generator 3 and engine upgrade 3 added |

The user asked whether the game agrees with "2/2 Eng and shield": it does.  `TYPES\STILTYPE.IFF` carries the
generators of engine upgrade 2 (LIMITS.IFF's FORM ENGN: two of generator 1, one each of 3, 4, 5) and shield 0x60, 200 a
side, which is shield generator 2's strength (0x5B).  Measured at Achilles' Repair and Upgrade: a Stiletto's owner is
offered Engine Upgrade 1-2 and Shield Generator 1-2 and no turret; a Centurion's list is as before.

**The game's files are added to as it reads them, not on disk.**  The game finds a file by a binary search of
PRIV.TRE's directory ON DISK at every open (measured: a seek to entry 416, 208, ...), the count read from the file's
head each time, and the directory has room for 339 more entries before the first file's data (the head's second word:
86,688).  So DOS's read and seek of the TRE's handle are answered by the layer (`priv_tre_read`, `priv_tre_seek`, from
src/dos/dos_files.cpp): the directory with the added names in their sorted places, a replaced file's entry pointed
past the real end, and the bytes there.  Nothing of the game's memory is touched and RF.TRE is treated alike.  One
trap: the program's file buffer keeps what it read of the directory (a 65,472-byte read covers it all), so the
directory cannot change while the game runs -- a file that differs for a ship's owner (LIMITS.IFF) has ONE entry and
two contents of one length, chosen at the read.

**Whose ship it is** rides in the saved game: a saved game's first record begins with the hull as a word, the game
writes the high byte 0 (ovr262:0000) and reads only the low one (ovr262:0040); that byte is the added ship's id (1).
Read at stub262:01CE, written at ovr262:003D.  A game without this layer loads such a saved game as a Centurion with
two guns.  It is forgotten when the hull byte changes (the game writes it at a load and at the dealer's sale only).
`scripts/privships/stilsave.py <Centurion's.SAV> <out.SAV>` makes one: two guns on mounts 2 and 3 (the Stiletto's
only gun mounts: any other is the game's error 6482, a launcher's 6484), a launcher on mount 0, no turret, engine
upgrade 2, shield generator 2, the hold 20.  `WCPRIVSHIP=stiletto` (a rig's) makes any Centurion a Stiletto.

**The cockpit** (the user's rulings as they came, all on the first day): "cramped", two VDUs, the dials where the
sample has them; "The hoop might need to be stretched a bit taller to match the example file"; "shove the cockpit
down to obscure the keyboards to give us the better visibility", then "shift it up just a little bit actually. But
only 1/2 as much as you moved it down. Otherwise it looks a bit \" close\""; "The gray box around the speed readouts
looks a bit weird. Maybe let those readouts be floating directly against the background"; "The center needs a place
to put your legs. Before it had the dark regions"; "flip the console upside down exactly from what's there right
now.  After crop".  As it stands:
- the Centurion's hoop, every column slid down (24 rows in the middle, up to 26 more at the sides: its band keeps its
  thickness and its ends come down onto the VDUs' outer corners), the box under its top blank;
- the Centurion's VDU frame twice (four columns between its buttons left out: a screen of 74 x 64), their outer rims
  off the screen's sides;
- between them the same frame once more, made 142 wide (corners as they are, sides repeated), as a housing of three
  bays with a rib of its rim between: the fuel and energy bars upright (the Orion's fuel gauge, the Tarsus's energy
  gauge), the scope (48 x 36, the Tarsus's size), the shields (the Centurion's);
- over the housing, on the glass: the autopilot's light and the set and true speeds as the Centurion shows them;
- under it black, where the legs go, with the top of the Orion's console upside down between;
- the side and rear views are the Centurion's.
None of the game's art is in the repository or the emulator: `stilcock.py` holds the recipe -- a list of cuts
(which rectangle of which cockpit's forward view goes where: copied, put, a fill in a source pixel's colour, cleared)
and the instruments' places -- draws it from a PRIV.TRE for looking at (`stilcock.py <PRIV.TRE> out.png`), and
writes it as a table (`--header src/cpu/wcnet_priv_stiletto.h`); the emulator follows the table on the player's own
files.  The two sides' files are compared byte for byte (`stilcock.py --files <TRE> <dir>`; `WCPRIVCKDUMP=<dir>`
writes the emulator's): identical.  `WCPRIVCKDIR=<dir>` flies files from a directory (a recipe tried before it is
built in).

A cockpit file, as found (FORM COCK): a view (FRNT, RITE, BACK, LEFT; TUR1 and TUR2 a turret's) is SHAP, its picture,
and TPLT, its template: the spans of every row where the picture has NO pixel -- there the flight's picture shows:
space, and the instruments, which are drawn under the cockpit.  OFFS is the gunsight's rows above the screen's middle
(without it the sight sits at 92).  FORM CMFD has a FORM AMFD per VDU (box, the view, number and letter: 0x1A 'l',
0x1B 'r'); FORM CHUD the HUD (HINF a colour and a box per view; HSFT the speeds' texts, placed from the box's corner);
FORM DIAL the instruments (RADR a box only: the scope is drawn to its size; SHLD a box, eight bars' places and their
art; ENER and FUEL a FORM VIEW per view: box, the bar's direction and box, art; AUTO).  The PAK holds the damage
sparks' pictures (CDMG's places).  A shape: four words of extents, then stretches of rows (a word of pixels * 2, + 1
when packed; x; y; the pixels), packed as pieces of (count * 2 + 1, colour) or (count * 2, colours).

**In a room.**  The state tells which added ship a pilot flies (`PrivState.added_ship`); `appearance` stays the
hull's (FIGHTER), which is what a game without the added ships shows.  A game with them makes the pilot's ship as
the game's own type of it (STILTYPE: with a Tarsus's type, the old fallback, the Stiletto's appearance was the game's
error 6484).  Two Stilettos launched together from the saved game: each has the other on its target display,
"Stiletto 712m", no error on either.

**Tested** (native, the saved game at Oxford): launch, the takeoff scene, flight, 1,400 kps on the afterburner (the
Stiletto's), both guns' bolts either side of the gunsight, the engines' flames from outside (the appearance's own),
all four views, a landing at Oxford and the pad again, the hold 20 in the ship's file, both high-resolution levels
(640 x 400 all, and space only), two in a room.

**The sale** (the user, 2026-11-27: "He goes through his credits spiel and then I want an accept or reject where you
can buy the Stiletto for 500,000 credits.  You can go back and get the same situation", and "get the buy script and
story right clipping together Terrell and ship dealer words").

- *The rooms' script.*  `OPTIONS\GAMEFLOW.IFF` holds, per base kind and room, every sprite's EFCT: pairs of a command
  and a number, run by ovr281:11C3 (0x00 n plays conversation n of the file's own list -- FORM CONV, DATA: names of 8
  bytes --, 0x29 the tune, 0x21 n "if the plot's mission is n", 0x06 / 0x07 / 0x09 / 0x0A a room flag set, cleared,
  tested, 0x14 / 0x15 "if the last conversation was accepted / rejected", 0x1F else, 0x20 end, 0x1E n the dealer's
  sale of hull n).  A sprite's REQU says when it is there (0x00 n: flag n clear; 0x01 n: set; 0x03 n: the plot is not
  mission n).  Admiral Terrell's (Perry Naval Base, scene 0x20) plays "credint" and "credits" once the plot is at its
  last entry (PLOTMSNS.IFF's 23, "FFFFFFFF"): the layer adds `1E 12` after it -- the sale of (ship 1) * 16 + (hull
  2).  His office door (the concourse's region at 171-188, 110-125) opens with room flag 0x0B set, which his
  congratulations set.
- *The sale itself is the dealer's routine*, ovr286:0CC1(room, hull): "you fly one already" if the hull is owned;
  the old ship's value (ovr286:0C4F: the hull's price) and its extras' against the price; the conversation
  "buyfight" with its Accept / Reject -- or "toopoor", or "cargo" (ovr269:179F: what is aboard does not fit) -- and,
  accepted, the hull byte, the extras sold, the credits, the new ship (stub273:0025).  For an added ship
  (`priv_ships_hook`): the argument is made the hull; the four conversations' names in DGROUP (08F8, 0911, 0917,
  091F) are written over with the ship's own until the routine ends ("buyshp1", "crgo1", "poorsh1", "samesh1");
  the price is the table's; "the same" means the same SHIP, so a Centurion's owner is sold a Stiletto and a
  Stiletto's owner a Centurion (an added ship's trade-in is its price, as the game values its own); the hold asked
  about is the new ship's.  At the Accept the saved game's word becomes the ship's.  The new ship is as the game
  makes any: no guns, no shields, no armour.
- *The conversations* are made at run time (`wcnet_priv_convs.cpp`, the scripts in `wcnet_priv_convs.inc`).  A
  conversation is `CONV\<name>.PFC` -- records: 0 a line (speaker, mood, backdrop of 9 bytes each, four bytes, the
  text, a byte), 7 the Accept / Reject, 5 the end of what follows an Accept, 8 the end -- and `<name>.VPK`: per line
  a Creative Voice File (8 bits, 11,111 a second) under the game's LZW.  With speech on the game shows no text, so
  what is HEARD is the script: each line's speech is pieces (from-to in milliseconds) of the player's own files'
  lines -- Terrell's from S7MBC1/3/4 and CREDITS, the player's from S7MBC1/3, the ship dealer's from BUYFIGHT,
  BUYTUG, BUYMERCH, SAMEFGHT, CARGO, TOOPOOR.  The words and their times come from a speech recogniser over those
  files (`scripts/privships/convwords.py`, faster-whisper); the dealer's spoken lines carry no numbers ("I'll use
  your old ship as a trade-in, including any extras"), so they serve any price.  Nobody in the game says
  "Stiletto": the name is in the text only.  The salesman's LINES are said by the face that makes the offer (a
  talk's `dealerAs`: Terrell's, the bartender's): first they were the Merchants' Guild's clerk's ("merchguy" at
  "mrchcu"; the dealer's own "rand_npc" is one of a dealer's room's people and the game's error 70C8 elsewhere), and
  the user: "the face of terrell changes to the ship dealer during the conversation.  Can we keep the audio as is
  but keep the face terrell the whole way? ... we can't have another guy's face in there".  At Tuck's the salesman's
  lines are also filtered (`voice_rasp`: the lows thinned, an uneven 55-86 Hz growl, a soft clip) -- the user: "The
  barman went from normal man to ship dealer ... make it sound more raspy or sharp than the rounded voice of the
  ship dealer trying to make a sleazy deal"; a recogniser still reads every word of it.
- *The story:* Terrell, after the credits: "And that's not all." -- "Then what exactly do you want from me?" --
  "You're an insubordinate smart ass...and one of the best pilots I've ever seen." "...and the Confederation needs
  your help." "And if you ever change your mind about serving..." "To sweeten the deal, we'll throw in..." -- the
  salesman: "Hell of a ship." "Beautiful, eh?  Look at those hard edges, the aerodynamic sleekness..." "She has
  racks for two guns, a weapon." "Did I mention she's a fast ship?" "And it's a steal." the trade-in, the credits
  left -- Terrell: "So...what'll it be?"  Accept: "Deal me in." / the ship on the pad, the payment / "I wish you
  good luck anyway."  Reject: "I'll take my chances on my own." / "As I said, I won't force you to do this." /
  "Call me if you change your mind."
- *Tested* (a saved game made for it: base 0x29, the plot "FFFFFFFF", room flag 0x0B, the hold's iron cut to fit):
  the game's sound recorded (WCLAB) and read back by the recogniser, word for word the script; Accept: 189,187
  credits and a Centurion with extras -> 127,712 and a Stiletto; the cargo and too-poor variants at a dealer with
  `WCPRIVSALE=stiletto` (a rig's: every dealer's Centurion is that ship).

**The upgrade bay** offers what is in hand every place of the HULL's bay (ovr287:13E1: a record a place, [BP+0E]
the item, [BP-0B] whether the place will do; one chosen in ovr287:1133, mounted by stub273:0034).  For an added
ship a place it has not will not do (ovr287:14BA), and when none is left the purchase returns the game's own "no
room" (ovr287:1F8D -> 1FB6, 31E7 -> 31CD): a Stiletto takes two guns, on the inner mounts, and one launcher.  The
launcher's mount is renumbered for that (the skeleton's and the type file's: the Stiletto's 0 -> 2, the Demon's 1
and 4 -> 2 and 3), as the bay mounts launchers on 2 and 3 only.

**The jump drive** is not the ship's: "NO ROOM ON SHIP" for it means one is fitted ([ship+0xCC], ovr287:3631), and
the dealer's sale leaves it fitted through a trade-in (it is on no SELL list either).  A Stiletto bought by a pilot
who had one jumped (a rig's `!privjump`: Troy to the next system); one bought without can buy it as any ship.  (The
bay's place rule applies to guns and launchers only: for anything else the game never asks for a place.)

**Other tables an added ship needs a row in:** `MIDGAMES\DEATHAPR.IFF` (the player's death by appearance: without
it the game's error 6150 when the ship is destroyed).

**The Demon** (id 2; `stilsave.py ... ship=2` makes privsaves/DEMON.SAV): DEMNTYPE / DEMON on hull 2, four guns
(the game's own mounts 2, 3, 1, 4), two launchers, hold 25.  Its skeleton's gun POSGs are the short kind (9 bytes,
no marks): the record is written again with the long kind (`skel_chunks`), the table of offsets moved.  It flies
(225 kps set, its own weapons picture from its target drawing, the four marks).

*Its cockpit* (the user: "lets make the demon's own cockpit"; the places from their sample ~/demon_cp: a tall
hoop with a box at its top, the dashboard's line at the screen's middle, a big VDU in each lower corner, a round
scope in the middle with a square display either side).  `scripts/privships/demcock.py` -> `wcnet_priv_demon.h`
(`kDemonCuts`, `kDemonLayout`), followed by the same `recipe_cockpit` as the Stiletto's: the Centurion's hoop at
its own height with its own energy gauge in the box at the top (a layout's energy box of no size means "the Centurion's, where it is").
Then the user: "make an interesting cockpit that has a bit less visibility than the stiletto by moving the cockpit
up a bit revealing more keyboard and adding some vertical hull blockers on the left and right edge of the screen
for the two pylons to the left and right of the ship.  Similar to the z95 below fuselage" -- the dashboard 20 rows
higher than the Centurion's (VDUs at y 93, the housing at 96: shields, scope, the Orion's upright fuel bar), under
it the Orion's keyboards (its bottom 20 rows) and more of its console between the legs; the two pylons are the
Tarsus's window post (its 24 x 72 corner), three lengths from the screen's top to the dashboard, the right one
turned over (a cut's op 4: a copy turned left to right); the gunsight 36 rows above the middle.

*Its sale* (the user, 2026-11-27: "Maybe you can get the demon from a Barman in Sherwood?  The price can be 350,000
less than stiletto" -- read as 350,000 credits; the other reading is 150,000, a number in `kShips`).  The Sherwood
system's base is Tuck's (BASES.IFF's 0x36, a pirate base); in GAMEFLOW.IFF its bar is scene 0x25 and the bartender
one of three sprites (0xD7-0xD9, each "play the room's rumour"): the sale is added at the end of each one's EFCT
(`soldBase`, `soldSprite`..`soldSpriteLast`), so it follows his rumour every time.  The script: the bartender (the
pirate bars' rumours, PIRRUM4-6): "Hey mister, have a seat, the first one's on me." "There's a lot of loot just
floating around out there waiting to be salvaged." -- the salesman: "Hell of a ship." "Note the racks for four
guns, two weapons" (the dealer's Centurion line, cut before the turret: it fits a Demon as it is) "Did I mention
she's a fast ship?" "And it's a steal." the trade-in, the credits left -- the bartender: "So, what'll it be?"
Accept: "Deal me in." / the pad, the payment / "Just remember me when it's time to tip."  Reject: "I'll take my
chances on my own." / "No big deal."  Tested with a saved game set at base 0x36 (the pad's concourse at 0.93,
0.50; the bar 0.93, 0.67; the bartender 0.88, 0.50; the Accept taken once the prompt is up -- the rumour's length
varies): heard as written, 189,187 credits and a Centurion -> 277,712 and a Demon.

**The ships' pictures** (the user: "want size to fill the screen mostly", then "Both ships should be a tiny bit
smaller and more centered at Perry").  The only art of these ships is their appearance's 37 flight views (VSHP: a
pack a view, in the flight's palette; the Stiletto's 126 x 101 at most), so every picture is one of those, redrawn
at run time (`wcnet_priv_cockpit.cpp`) in the nearest of the colours the hull's own picture uses there, by that
scene's palette; each is a file the ship's owner reads in the place of the game's (one entry, a content per ship).
- *The upgrade bay* (`priv_ship_bay`): `OPTIONS\SHIPART.IFF`, FORM <hull> / FORM APPR / SHAP.  View 10 turned left
  to right (the Stiletto's 34 pixels right of the room's middle: the user, "Stiletto needs to be more to the right
  in the upgrade bay"; its view 16 after "rotate to camera by one picture" -- 9 -- and "pitched up by one tick": the
  views are a top one, five rings of seven turns from above to below, a bottom one), twice the size the pixel-art way (a corner takes its two neighbours' colour where they agree: edges stay
  edges); the palette is OPTPALS.PAK's 18th (the bay scene's PALT).  The guns' pictures (drawn where the hull's ship
  has its mounts) are emptied: a mounted gun is not drawn.
- *The landing pads* (`priv_ship_pads`): `OPTIONS\OPTIONS.IFF` is a table of offsets and a record a scene (a length
  and FORM SCEN: regions, FORM BACK with PALT -- the scene's palette's number in OPTPALS.PAK --, and on the ten pads
  FORM SHIP: INFO a hull per picture, SHAP a pack of the ship standing there).  The same view, as wide as the hull's
  ship and standing where it stands; at Perry (palette 0x1F) 0.86 of that and 16 left, 7 up, on the hatch.  The file
  is written again whole (the records move, the table with them).
- *The takeoff and landing scenes* (`priv_ship_scene`): `MIDGAMES\TAKEOFFS.PAK` / `LANDINGS.PAK`: the palette, a
  small picture, and per scene ship (SHIP2CHR's number; entries 2-5) 30 frames of it flying past.  The ship turns
  as the game's own do (the user, 2026-11-28: "The ship should rotate as it lands or launches like the others do"):
  views 9-13 of the ring from above (front quarter, side, rear quarter) by the frame's place in the scene -- taking
  off 10, 4, 5, 4 and 7 frames of them, landing (turned over) 9 of the side, 5 and 16 of the rear ones; as wide as
  the hull's ship in each frame, but never more than a quarter larger than painted.  `WCPRIVCKDUMP=<dir>` writes
  what was made (`<Ship>-TAKEOFFS.PAK`, `-LANDINGS.PAK`).

**Changes of 2026-11-28** (the user's, after playing the deployed build).
- *Terrell's offer is in his own voice, and a second click.*  "People don't like Terrell offering with the ship
  dealer voice.  Most people esc through the credits then get an accept reject thing...that will be weird.  maybe
  if you click on him again after the credits played once."  The room's script (`gameflow_chunks`): the run the
  credits are in (`00 57 29 0a 00 58 29 06 24 17`, in both branches of the plot) becomes `09 41 <run> 06 41 1F 00
  1E 12 20 00` -- with room flag 0x41 clear the credits play and set it; set, the click is the sale.  (0x09 n: what
  follows runs if flag n is CLEAR; 0x0A n: if set; 0x06 n sets, 0x07 n clears; a byte each at the room's +0x8B, 256
  of them, in the saved game's record 4 from +0x0C; the game's rooms use 0x00-0x0B.  An added ship's is 0x40 + its
  id.)  A saved game from before plays the credits once more first.
- *The script* is the user's: Burrows "What exactly do you want from me?"; Terrell "I have an armed ship for you.
  It's the best ship in the fleet.  Three hundred thousand.  So... what'll it be?" -- the price is 300,000 now.
  Words he never says are built of sounds of his (`wcnet_priv_convs.inc`: a piece's gap below 0 cross-fades it into
  the next): "ship" = sh of "shot" + i of "kick" + p of "help" (the "keep" the user named ends unreleased before
  "running": a recogniser heard "chick"); "three" = thr of "throw" + ee of "we"; "hundred" = h of "help" + un of
  "Nav one" + dr of "drew" + ed of "suspected".  "armed" needs 90 ms of quiet before "ship" (else "arm chip").  The
  cuts were found on spectrograms and tried through faster-whisper until each line was heard as written; then heard
  the same from the game's own output (WCLAB): the offer, Accept ("Deal me in." / "Excellent."), Reject, and the
  cargo's ("And...my cargo?" / "Then think fast." / "Now if you would leave me alone...").  Too poor ("You don't
  have three hundred thousand") was heard from the cut alone: at this price any ship's trade-in but a Tarsus's
  covers it.
- *The lead-in* ("Can we lead in with the insubordinate but excellent pilot line.  It's a fun way to introduce a
  ship"): the offer opens with his "You're an insubordinate smart ass...and one of the best pilots I've ever seen."
- *Righteous Fire* (tested): its "Load an old Privateer ship?" takes a saved game with a Stiletto as a Stiletto (on
  the pad, in flight, its cockpit) and one with flag 0x41 set as any other; no error of the game's.  No ship is
  SOLD in Righteous Fire (RF.TRE has not the conversations the offers are cut from: "no ship is offered").
- *The Stiletto's speeds* are two numbers in the box under the hoop's top ("just 2 numbers would be fine"): SSPD's
  and ASPD's words ("SET ", "KPS ") made empty, the box open -- the HUD's texts and the DIAL's pictures are drawn
  UNDER the cockpit's picture, so a readout shows only where the picture has no pixel.  The autopilot's light is
  on the console between the legs, in an opening of its own size.
- *The Stiletto's view behind* ("it shouldn't have a door... another arch only and just space", "shouldn't have
  engines ... control panels below ... the illusion you're looking at high 6 o clock"): the Centurion's BACK with
  everything inside its hoop and outside it cleared but the two side consoles, drawn 30 rows lower
  (`kStilettoBack`, made by stilcock.py from a circle and two polygons).

**Open.**
- What the Demon's dealers sell it (the Stiletto's list for now: engine 2, shield 2, no turret).
- A crew's room with an added ship as the pilot's ship (the gunner's game would fly it as a Centurion: unguarded).
- The weapons picture sits a little low over the display's text.
- The Demon costs 350,000, more than the Stiletto's new 300,000 (the user's earlier "350,000 less than stiletto"): theirs to rule.
- The Demon's sale's conversation names nothing by voice; the new ship's lack of armour is the game's way but a surprise
  at a base with pirates about.

## 43. Waves: easy, medium, hard (2026-12-06)

The user, 2026-12-06: "an option for privateer on the webpage that is easy mode whereupon the wave count is *not*
incremented by the player count and the mission wave numbers are used as the source of truth"; then "can this be the
default (medium) then we have have hard the way it was before where all ships spawn with the mission ship's owner as it
was...and easy as it was with no extra ships...that way 3 options"; "maybe hard should double the number of ships in a
wave instead of just adding one".

The page's **Waves** menu (beside Friendly fire; Privateer in a room of more than one; remembered as `wc:privWaves`, a
ticked Easy box of the first day's page, `wc:privEasy`, taken for easy) gives the game `WCPRIVWAVES=easy|medium|hard`.
It is the room's rule as Friendly fire is: the host's in a star room (its hello's reply), the lowest seat's heard in an
open room; `PrivHello.waves` (field 8, `easy` for a day with the same 0/1 meanings), an older page's none = medium.
- **Easy:** `extras_for` gives 0: every wing -- an encounter's, a mission's -- with the count the game's data gives it.
- **Medium** (the default): the co-op extras of section 16 (+1 for 2-3 pilots present or coming, +2 for 4-5, +3 for 6
  or more, at most that many a nav point a flight), each made by the game of the pilot it goes after (section 44).
- **Hard:** every hostile wing doubled -- at least the medium's extras, as many as the wing's own -- each wing its own
  (no per-nav cap but the game's memory: the owner's heap over the create floor, 1,200 bytes a ship; 8 a wing), all of
  it in the nav point owner's wing as the extras were before section 44.
Measured (3 pilots, `WCPRIVEXTRASANY=1`): easy -- none added; hard -- Troy Nav 3's wing of 2 merchants got 2 more of
its own in the owner's game.  A launch's encounter is never extended (the larger arrays are taken from the game's heap
at a flight's frames, after it: "not extended: no array ready"), as before; its shares (medium) are made.

## 44. The co-op extras made by the pilots they go after (2026-12-06)

The user: "set extra ships to target the allies but the original mission ships behavior should be unchanged"; then "I
wonder if it could assign ownership of those extras to the associated player so they get lag free experiences they
can easily taunt for those extra wingmen"; an extra may go after the owner "if no other option exists in the sphere".

**Re-aiming tried first, measured, dropped.**  The owner's extras' brains set on another pilot's ship by the game's
setter (seg083:01AF, as a provoked ship's), again every 2 s: in 15 dumps over 90 s neither was ever found on the
helper -- the brain picks anew at every think (merchants, militia, the owner).

**Built: the shares.**  As a hostile wing is about to spawn in the nav owner's game (medium), its extras are dealt to
the other pilots present or coming (`priv_session_wing_extras`: the lowest seat first, in turn) whose presence says
`own_extras` (an older page's does not: its turn stays in the owner's wing, extended as before); none there: the
owner's wing, as before.  The owner's wing is not extended for the shares.  Once the wing's first ship is made (the
next frames, `shares_frame` in wcnet_priv.cpp), its type, appearance and cast names go to each pilot in `PrivExtras`
(the hub relays it in a star room).  That pilot's game (`take_extras`: flying in that system, a hostile cast, 1-3, six
waiting at most, within 20 s) makes them one at a time as its memory allows (`room_for_a_ship`, 1,200 bytes), 5 km
ahead of its ship and 400 m apart, facing it, by the game's own place, and angers them at its player
(`priv_ship_anger`).  They are that game's ships: its AI goes after its own player as the game's does (no re-aiming),
its hits and the pilot's taunts are local, and every other game shows them as its encounter ships (section 16's
sharing).  Kill and objectives: they are not in the owner's wing, so a mission's own ships are its objectives alone.
Pilots coming are counted by their presence too (sent every 15 s and on a move): a pilot flying while we were at a
base has sent us no states; and at a launch the spheres are not read yet, so our place stands for the base sphere's
centre (17,000 m).
Measured (3 pilots, open room and star room alike; the guests waiting 25 km out from Achilles, the host launching):
"3 pilots at nav 1; the wing's (2 MER_DP) 1 more made by the others' games (pilot 2 1)"; pilot 2's game made the
Drayman 5 km ahead, its brain after pilot 2's ship in every dump (`B14A(MER_DP)->B91C(PLAYER)`), pilot 2's shields
hit; the host and pilot 3 showed it as pilot 2's ship.  Test knob (env only): `WCPRIVEXTRASANY=1` takes any wing for a
hostile one (the rigs' launch encounters are a merchant's and the militia's).

## 45. Damage with nothing to see, and the others' fire drawn to 8 km (2026-12-18)

The user, of a room of two at Oxford: in Toth's escort pilot 2 "jumped in during the toth mission intro before enemies
and suddenly took huge damage that removed the shield generator entirely"; later, chasing a Talon firing at the
Drayman, "suddenly the drayman blew up--it's possible it was tons of missiles"; in the next mission (S3MB, "the pirate
ship Rhombus": a Galaxy, cast `rhombus`, with eight PIR_3B Talons) "the shields on all sides started going down evenly".

**What the code says.**  The shooter's game decides a hit (section 10) and our game applies what comes, whatever we see.
What we see of another machine's ships is less than what they do: (1) their missiles are never shown -- a missile is no
ship of the scene list (vtable 0x3160), so not in `PrivScene`, and a copy fires guns alone (the launcher's bit taken
off, section 18); (2) their gunfire was copied only from a shooter within 3 km of our ship (`kShotArenaMetres`), and
only while the copies' bolts and the heap allow; (3) their ships themselves come one every 2 s at most and only above
the governor's floor (section 15), so a fresh wave -- the Retros and their co-op extra -- can be shooting at our puppet
in its owner's game before our game has made them; (4) a Galaxy's turrets are not copied (section 38: "A turret's guns
are left as they are").  Each is a hit with no shooter to see.  Rams with another machine's encounter ship (Toth's
Drayman) do hurt our ship (section 18), but the run below put the guest 5 km from Toth at its arrival, no ram.

**Measured** (scratch toth.sh: the holder at Nav 3 for the talk, the guest's own autopilot arriving during it; level 3
logs every hit with its shooter): the guest arrived 1.1 km from the holder and 5 km from Toth's copy, no hit taken there;
the bumps between the two pilots' ships at the launch kept 0 on both.  The talk did not go on (the comm's "2" was the
guest, as in section 16), so the waves were not reached in that run.

**Now:** while the room is plentiful -- the heap's low of the last 2 s 12,000 or more (`kShotFarFloor`), under 18 of
the copies' bolts alive (`kShotFarBolts`, of the 24), the kept pointers under 110, the calls' queue under 4 -- a shot
is copied from a shooter out to 8 km of ours (`kShotFarArenaMetres`); otherwise the 3 km as before.  The sender tells
its shots while a pilot is within 11.5 km (8 km and the 3.5 km reach).  Measured (scratch far.sh: the host holding its
two Tachyons, the guest kept 5,500 m beside it): 114 of the host's 261 shots drawn on the guest (none before: beyond
3 km), the arena 8 km half the time and 3 km while the copies' bolts were 18 or more, the guest's heap low 16,636,
kept pointers 28 at most, no error on either machine.  At 1,500 m the same as before.

**The others' missiles drawn** (the user: "take on missiles if possible.  It may be ok to draw them as dumbfires since
for a lot of these scenarios they can simply proceed ahead as long as they explode at the right times").  The game's
launcher routine (seg120:03E5, the launcher's button from the pilot's seat) launches the chosen missile (the weapons'
+0x30 node; the launcher's at +0x2C) when the launcher is whole (seg068:01E0), passes its reliability roll (01FB), its
refire is done (+0x13 against +0xF) and a missile is left (the missile's +0x25) or ds:13ED is set (the game's own "never
run out"); it launches on the ship's target (its targeting system's +0xC), and without a lock flies straight ahead,
725 m/s (measured): a dumbfire.  `priv_ship_launch_missile` runs it on a copy, the seat the pilot's, the target ours of
the original's, ds:13ED set and the refire counted done for the call, all put back after: the copy's own stock launcher
and missile (a pirate Talon's DumbFire, a pilot's copy's ImageRec), nothing taken from it.  The missile is the game's
own (vtable 0x3160, made by seg092:0329), its shooter the copy (+0x4C), so whatever it strikes takes nothing.

`PrivMissile` (NetworkMessage field 55): the game that launched a missile tells it -- launched, then its place, velocity
and attitude ten times a second (best effort), then its end, with the ship it hit as the receivers know ships (from the
game's hit routine, the hitter a missile) or none when spent; its id the missile's address and a count (the game gives a
new missile a gone one's address).  A receiver's copy of the shooter launches one (within the arena, 8 km while
plentiful, else 3 km; the heap's low over 9,000, the kept pointers under 140, 6 at once); the reports fly it, carried
on by its velocity between them; at the end it is put on our copy of the ship hit, where the game's own collision
bursts it, else (spent, or that ship gone: a kill's own explosion is there) taken out by its alive byte, as the bolt
collector takes out a bolt.  `!privmisstest[=<s>]` (a test aid): the nearest copy launches at our ship, and every
missile of the scene is logged for that long.

Measured (scratch miss.sh, two pilots, the host's two pirates): the host's three missiles (its own and both pirates')
flown on the guest and taken out as they were spent; the host 350 m behind a pirate firing a missile every 4 s, each
hit killing it, the copies taken out with it; the host stalking the guest, a missile every 4 s (friendly fire off: no
damage, the hit still told): 10 copies flown, 7 burst on the guest's ship as the host's hit it, the rest a moment
earlier there (each "a copy's shot hit ... harmless"); no error, no restart, the guests' heap low 15,648 and 17,748 in
flight.  A copy can burst on something its original passed (our place differs from our puppet's in its owner's game by
the lag): harmless, as a copy's bolt.

**Turrets: nothing missing for AI ships.**  An AI ship fires its turrets never: a hostile Galaxy (GLXYTYPE, cast PIR_3B,
its six guns two Mesons on turret 1, two Mass Drivers on turret 2 and two in the nose) angered at us fired 59 bolts in
65 s, every one along its nose at the Mass Driver's ~1,200 m/s (`!privmisstest` now logs each new bolt's way against
its shooter's nose), and the game's gun routine was entered for it from the pilot's seat alone (seat 0: the level-3
"guns fired" line now gives the seat).  So the Rhombus's turrets fired in no game; its drain was its nose guns and its
eight Talons'.  What is still drawn wrong: a pilot firing from its own turret's view in an open room -- the others'
copy fires its forward guns (section 38).

## 46. A fourth level: the space and the sights (2026-12-20)

The user: "Can we have a fourth mode in between where the sprites and targeting boxes and crosshair and itts are high
resolution but everything else is low resolution? I'm hoping that one is a lot faster than all high res since fonts
don't need to be high rez (also high res graphics needs high res itts)".

**The ITTS's cross.**  Found by logging each drawing routine's callers with a target locked: the crosshair's place
(para 0x2897, return 00D6: one object's draw method, the shape at the object's +10h, +12h) draws two shapes a frame,
the crosshair (27 x 27 at 160, 75) and a cross of 11 x 11 with its anchor at 5, 5 -- the ITTS's.  The cross's own
update (para 0x28B6:0049) reads the lead point from the player's record (the word at DS:66B2, +18h: three longs) and
puts the cross at 0, 0, behind the cockpit, while that is (100h, 100h, 100h): no lead.  The radar's routine reads the
same point.  So the cross was already line art at level 2 (the crosshair's caller), and blocks at level 1.

**Level 3** (`hires_sights`): level 1 with that caller's shapes drawn as at level 2 (`shape_lines`: one fine pixel,
the crosshair's ring fitted, both mirrored about their middles).  The text, the radar, the target display's ship, the
cockpit's lettering, every line but the target box's and the window's edge are the game's own pixels, as at level 1.
`WCPRIVHIRES=sights`, `wc_web_priv_hires(3)`; the page's third box, "Hi-res sights" (ticked by default, remembered,
greyed while "Hi-res cockpit" is ticked, which has them anyway): cockpit unticked and sights ticked is level 3, both
unticked level 1.  The ` key: all -> the space and the sights -> the space alone -> off -> all.

**Looked at** (the Centurion of OXFORD01.SAV, a pirate targeted and locked, each level): at level 3 the crosshair and
the target box a fine pixel wide, the letters, AUTO, the target's ship and the radar blocks.  The rig's L and I did
not bring the cross out (it stayed at 0, 0 with every targeting computer, 60-68 in the save's TARGETNG): its drawing
was looked at by putting it at 190, 60 in a test build -- thin, symmetric.  Not seen with a real lead.

**Speed, measured natively** (two pirates, guns held, 60 s of fight, the emulator's CPU time for the 120 s run): off
45.5 s, the space alone 49.6, the space and the sights 49.9, all 47.2 -- the levels are within the runs' spread (the
fights differ); nothing here shows level 3 faster than all.  Not measured on the page.

## 47. The opening's and the screens' waits idled (2026-12-20)

The user: "I notice the music stalls a bit in bases sometimes and during the intro cutscene. can we improve the
performance during non-flight times?"

**Measured on the page** (scratch sound.mjs: headless Chrome, `WCMIXERSTATS=1`, the opening left to play 45 s, then a
new pilot and the base; Chrome's TaskDuration for the busy share; the CPU slowed two times by the debugger to stand
for a slower machine).  As it was: the opening 72 in 100 busy and no dropout at full speed, but slowed two times 100
in 100 busy, the opening at 0.7 of real time and 190 of 836 sound blocks silent (one every 0.2 s); the new pilot's
name screen the same (24 silent blocks in 2 s); the base itself 35 in 100 busy and none (section 27's idling).

**Where the cycles went** (`!privtrace`, natively).  The opening: 96 in 100 of its instructions in four, the timer
object's "until this timer's time is up" (seg 0x6310:0220: `mov eax,[si] / add eax,[si+4] / cmp eax,[5493] / jae`,
2.1 million rounds in 0.3 s; DS:5493 the clock the timer's interrupt moves); the same segment's "for this long" at
0203.  The name screen: the game's keyboard-buffer emptier (seg 0x61E8:0084, INT 16h AH=01h until no key) called
round a loop, 86,000 a second, each a trip through the memory manager.  The title, the pad, the concourse, the bar
and the commodity exchange were idle already (the emulator's CPU time a second the same in each).

**Now** (wcnet_priv_native.cpp, outside a flight, `WCPRIVIDLE=0` and the game as it was leave them): the two clock
loops, known by their bytes, end the slice as a hlt does while they would go round again (`clock_wait`); the BIOS's
check that finds no key within 0.1 ms of the last such does the same (`priv_bios_keyboard_poll`, from
src/ints/bios_keyboard.cpp).  The slice ends at the next event, the timer's interrupt among them, so no wait is longer.

**Measured after.**  Natively: the window's picture the same at every half second of the opening with and without
(80 frames, 5 to 44.5 s); the emulator's CPU time for 62 s of opening, title, name and base 9.7 s where it was 40.5.
On the page slowed two times: the opening 29 in 100 busy, 1 silent block of 836, in real time; the name screen none;
the base 35 in 100, 2 of 968 (at the game's load).  At full speed: 28 in 100 busy in the opening, no dropout.
What is left at a base is the load between screens, which uses all its cycles for its moment.

## 48. An enemy held on the pilot who provokes it (2026-12-20)

The user: "in a mission such as the Basra missions when player one is being attacked as the mission owner and player 2
is there and starts shooting at the enemy craft they ignore player two and keep firing at player one.  Ideally they
would react and permanently change targets.  At least for 60 seconds to the other player.  Can we make this work
somehow?  Without endangering the game to crash"; and, mid-work: "Host should be able to reprovoke of course".

**Why they ignored the helper.**  The brain's choice of a target (seg014:0531, each think that its maneuver's state,
brain+0x20, is 0): a missile on it first (ds:0E3C); else a hostile ship bearing on it within its guns' range
(ds:0E3E, found by the scan seg014:0191 -- hostile by seg014:1C83: the player by the brain's own attitude, brain+6,
any other ship by the factions' table alone); else its orders' ship (ds:0E40); else, with no target, **the player
outright when its attitude to the player is 0** (0661: no scan), the nearest hostile ship otherwise.  A mission's
enemy is hostile to its own game's player and often neutral to the helper's face by the factions, so section 18's
one call of the setter was undone at the next choice.

**The hold.**  A provocation (`PrivHit.provoke`: the helper's hit or taunt of the ship's copy there, now told once
in 5 s a ship, not once a ship) of a ship whose brain's attitude to our player is 0 or 1 makes a line of ours alone
(`Hold`, wcnet_priv_session.cpp: the ship, its model, the seat; 32 at most).  The choice itself is hooked at two
places in its own segment (`watch_at`: other code passes these offsets 2,200 times a second): 05B4, the hostile-ship
case, and 066C, the player's ship just fetched -- a held ship's brain is given the pilot's ship here **in AX** and
the game goes on to store it by its own setter of kept pointers, as it would its own find.  Nothing of the game's
memory is written and no routine of the game's is called by us.  It is answered only while the pilot's ship is shown,
alive, in the scene and within 12 km, and the kept pointers are under 180; otherwise the game's own rules.  It stands
while the ship lives (dropped at its death, at a flight's end, or if another ship has its object).  The latest to
provoke has it: another pilot's provocation passes it on, our own player's hit or taunt (the pilot's anger at the
player rising, read at the frame) takes it back -- each only once the line is 10 s old, so two pilots firing at one
ship do not swing it at every shot.  Ships not hostile to our player (a merchant, the militia, an escort) keep
section 18's single turn: a stray shot must not set a mission's friend on a helper for good.

**Measured** (two machines; a militia Talon angered at the host, the guest with the militia's face, so nothing but
the hold draws it; `!privbrains` every 3 s): on the host's player for the 8 samples before; "held on pilot 2's ship"
at 60 s and on it at the next sample; over the 65 s to the host's own provocation 17 of 21 samples on the guest (the
others the game's own close-quarters case, the nearest ship, the host's); "taken back ... our own player provoked
it", 9 samples on the host; the guest's next provocation, held again, 6 of 6; the guest's ship hit 27 times.  With
two such ships the one not provoked stayed on the host.  The load test (5 pilots, 3 pirates, everyone firing, 145
s): no error, no restart on any machine; five holds made, passed between pilots, dropped at the ships' deaths.

## 49. The Bolt Reflector: an Orion's upgrade of ours (2026-12-20)

The user: "a special Upgrade only available on the Orion with shield 5 that is called bolt reflector.  When shield 5
has more than half life it recreates incoming bolts with the reverse vector as if they were fired.  If bolt type is
too hard to ascertain then you can make it laser.  Should cost 275000"; "For hard mode it should not be purchasable";
"Hopefully this mechanism will be client side so the game logic need not change"; "When purchased without shield
level five should somehow say need shield level 5 in the ship dealer like when no room on ship happens".

Code: `wcnet_priv_ships.cpp` (the item, the sale, the saved game), `wcnet_priv.cpp` (the flight).
`WCPRIVREFLECTOR=0`: neither sold nor working; `=1` (a rig's): an Orion has one whatever its saved game says.

**The item.**  The upgrade bay's items are `OPTIONS\SHIPSTUF.IFF`'s FORM GUNTs (INFO: the item's number and a second
byte; LABL, at most 0x18 bytes; COST: the price and a sale's, two dwords; SHAP), read whole by ovr294:05A7 into a list
of records (+0 the kind the bay places it by: 0 a gun for numbers to 0x0A, 4 a missile 0x0B-0x10, 3 a launcher
0x15-0x18, 5 a turret 0x2A-0x2C, else 6; +1 the number; +3 the name; +0x1E the price).  `OPTIONS\LIMITS.IFF` (read at
every entry of the bay, ovr294:030C from ovr287:0D5E) lists per hull the numbers NOT sold: CLNK the Tarsus's (hull 0),
TUGS the Orion's (1), FIGH the Centurion's (2), MRCH the Galaxy's (3).  The purchase is ovr287:3186(the item's node,
room): the price against the credits (answer 1, "INSUFFICIENT CREDIT"), a place for a gun or a launcher, then a jump
by the number (ovr287:366E, numbers 0x0B-0x49) to the item's own fitting, each "is one fitted?" (answer 2, "NO ROOM
ON SHIP") or fitted and paid for (0, "Thank You").  The ship as the bases keep it is ds:6561 (near): +0xC0 its shield
generator's kind (0x5A-0x5E generators 1-5, 0xFF none), +0xC3 whether one is fitted (ovr269:1964).

The reflector is one more FORM GUNT in the file as the game reads it (the virtual TRE of section 42; nothing on disk):
number 0x1C -- used by no item of PRIV.TRE or RF.TRE, kind 6 (no place asked for), and one the game's jump does
nothing for -- named "Bolt Reflector", 275,000, with shield generator 5's picture (the player's own file's; no art of
ours), next to it in the list.  LIMITS.IFF has the number added to all four hulls' lists; an Orion's owner outside a
hard room (`WCPRIVWAVES=hard`, the room's rule: section 43) reads the file as it was -- one entry, two contents, chosen
at the read as an added ship's is.  So: listed for every Orion, never for another ship, never in a hard room.

**The purchase** is ours (`kShipsBayBuy`, ovr287:3194, told by its code's bytes): for the reflector the routine is
left through its own answers -- 2 when one is fitted; 2 when the ship has no shield generator 5 (or better: Righteous
Fire's), and for that one the words "NO ROOM ON SHIP" in the program's memory (SHIPMTXT.IFF's, found by a search: two
places) are written over with "NEED SHIELD LEVEL 5" until the next purchase begins (the text runs four bytes into the
next string, "ORDNANCE LOADED", which only a later purchase shows); 1 when the credits are short; else the price
taken and 0.  Nothing of the ship as the game keeps it changes: no item of the game's is fitted, nothing is on a SELL
list.

**Kept in the saved game** beside the added ship's id: the first record's word's high byte (the game writes 0 and
reads the low byte alone), bit 7.  It goes with the ship: taken only for an Orion's record, cleared at a dealer's
sale of a ship.  A game without this layer, or an older build of it, loads such a game as an Orion without one.
Selling shield generator 5 leaves the reflector aboard, idle until one is fitted again.

**In flight** all of it happens in the owner's own game, to the bolt that struck its ship; no message of the room's
and no rule of it changes.  At the hit routine (seg053:1206, section 10's place: the ship, the quadrant, the thing
that hit), for a bolt (vtable 0x2DE8 or 0x2F22; not a missile, not our own) on our ship whose shield of that quadrant
is generator 5's size (500 points) and above half of it: the hit lands as it would -- the shields pay, so under fire
they fall to half and the reflecting stops until they are back -- and the bolt is marked.  The game then ends a bolt
that hit something in the bolt's own handler (the laser kind's seg090:00E3, the other's seg091:01C8: the same routine
twice; each returns at once when the thing hit is the bolt's own shooter, then makes the flash, then clears the alive
byte, seg090:01D2 / seg091:02B7).  There the marked bolt is kept: the two instructions skipped, its velocity (the
motion record's) negated, its age 0 (+0x27, the other kind's +0x48: a whole life to fly), its shooter our ship (+0x25
/ +0x4C).  The same object, so its type, picture and damage are the bolt's own, the game's heap gives nothing, and
the flash of the hit shows where it turned.  The shooter is a kept pointer (seg083: a list of the fields' far
addresses, a dying ship's fields zeroed and dropped by value): the field is in the list already and takes the new
value as it is; one whose shooter had died is put back in the list (under 180 of its 200) or the bolt is let go.
From then on it is a shot of ours as any other: the game leaves a bolt's own shooter alone, and whose hit it is the
room decides by the shooter as for our guns (a hit on another's ship goes to its owner; friendly fire's rule holds).
A copy of another game's bolt (a picture, harmless) that strikes us is turned the same and is a real shot of ours
after.  The others do not see the turned bolts (their copies of our ship fire its guns, and these are none).

"Half" is half of the generator's size, half of the cockpit's bar -- what a shield HOLDS is another matter: it is fed
from the ship's energy (the recharge, seg101:0517, multiplies), and the rig's Orion (privsaves/ORION01.SAV: generator
5, no guns, a small engine, its energy bar empty) holds 202 of 500 points a quadrant: under half, and it reflects
nothing, as its bars say.  A rig fills them (`!privshields`: our shields to their size, at the next frame).

**Measured** (native; saved games made from ORION01.SAV with the base 0, Achilles): the bay lists "Bolt Reflector,
Cost: 275000" after Shield Generator 5; bought: "Thank You", 836,300 -> 561,300 credits; again: "NO ROOM ON SHIP";
with generator 3 fitted: "NEED SHIELD LEVEL 5", nothing paid; `WCPRIVWAVES=hard`: not in the list; saved by the
game's own SAVE (the Personal Computer: C, S, a name): the new file's first word 01 80, and loaded: "has one fitted".  In flight (the
saved game's word 0x80, two pirate Talons, the shields filled every 2 s): 5 bolts sent back (both kinds, 1,220 and
1,548 m/s), 5 hits on the pirates "shot by PLAYER" where a run without had none; shields under half: none sent back;
no error of the game's (the heap's low 8,576, the fight's own).

**Open.**  No picture of a turned bolt yet (the rig's pirates shoot from behind, and an Orion's view aft is a
wall).  A crew's gunner has none (the pilot's game has the ship).  Its price in Righteous Fire is the same; no test
there yet.  (Its picture and the others' games: section 50.)

## 50. The Bolt Reflector's picture, and its bolts in the others' games (2026-12-20)

The user: "can you make art for it? can you make other player see the turned bolts as if they were fired, right?";
"Use a combination of righteous fire speed enhancer and shield generator".

**The picture** (`priv_item_picture`, wcnet_priv_cockpit.cpp) is made as the game reads its archive, of the player's
own files' two pictures: shield generator 5's (item 0x31) with Righteous Fire's Speed Enhancer (item 0x46) laid over
its middle, each about its own origin -- the enhancer's body between the generator's two dishes.  The enhancer's
picture is a filled rectangle (82 x 65, its ground colour 95, black in the bay's palette, OPTPALS.PAK's 18th): the
ground joined to its corners is left out.  The enhancer is in the archive's own SHIPSTUF.IFF when the game is
Righteous Fire; for Privateer it is read from RF.TRE beside PRIV.TRE, on the drive of the file the game opened
(`sibling_file`: through DOS, our own reads).  No RF.TRE, or pictures not as known: shield generator 5's, as before.

**In the others' games** nothing is made either.  The owner's game tells that it turned a bolt (`PrivReflect`, field
56: the seat and how many since the last told; best effort, one message in 100 ms at most, relayed by the host as
a shot is).  A receiver owes its copy of that pilot's ship as many turned bolts (8 at most, for 1.5 s), and pays one
with each bolt that strikes the copy in its own game: where the game would end that bolt it is kept, its velocity
negated, its age 0, its shooter the copy -- the owner's mechanism with another ship.  A copy's shot is harmless
here whatever it strikes (section 38): the owner's game, whose turned bolt is its own shot, decides the hits.  So
the picture is of the bolt the receiver saw strike, not the owner's very bolt: a bolt that struck the copy before
the message came is gone, and the debt is paid by the next; a receiver that draws no fire on the copy (out of the
arena) shows none.  A crew's room sends and shows none.

**Measured** (native): the bay shows the new picture, "Thank You" and "NO ROOM ON SHIP" over it as before.  Two
machines (both ORIONREF.SAV from Achilles, the reflector off on the guest, two pirate Talons made by the host, its
shields filled every 2 s, 130 s): the host sent 49 bolts back, the guest's game saw 62 bolts strike its copy of the
host's ship and told "pilot 1's sent a bolt back: shown here" (its log tells the first five and each fiftieth: 5
to 49 shown); no error of either game.  No picture of one from the guest's seat yet.

## 51. The Bolt Reflector: shield 4, the Galaxy, its Steltek picture, Righteous Fire (2026-12-20)

The user: "can you test on righteous fire: you may need to import the savegame you have from privateer. also the
combination sprite for the bolt deflector doesn't look right. I think we should go with the speed enhancer but the
sides of the shield rotated a bit on front and back...and coloration should be strictly steltek meaning glowey green
and smooth metal"; "actually make it work with shield level 4 as well so that the galaxy can eventually afford it in
righteous fire"; "can we make it not appear unless the player already has purchased shield 4 or 5 already".  This
replaces what sections 49 and 50 say of the same things.

**The rules now.**  Its ships: the Orion, and the Galaxy where the game lets a Galaxy have shield generator 4 at all
(LIMITS.IFF's MRCH list without item 0x30: Righteous Fire's bars 6 and 7, Privateer's 4 and 5 -- so in Privateer
still the Orion alone).  It needs generator 4 or better (the base ship's kind 0x5D up: 4, 5, Righteous Fire's 6 and
7); in flight the quadrant's size 400 or more (4: 400, 5: 500, 6: 575/600, 7: 650/700) and its shield above half
of that.  It is not in the dealer's list at all until such a generator is fitted (the list is made at each entry of
the bay: fitted in this visit, listed from the next); the notice, now "NEED SHIELD LEVEL 4", is left for a
generator sold in the same visit.  Hard rooms, the price, the saved game's bit: as before.

**The picture** (`priv_item_picture`): the Speed Enhancer is the body; the shield generator's two dishes (its
picture's left and right 17 columns) are turned to the body's long axis (from its pixels: -32 degrees) and set 2
pixels inside its two ends, the far one behind the body, the near one over it with its dark inside left open.  Two
ramps of the bay's palette (OPTPALS.PAK's 18th) and nothing else: the body's saturated patches (5 of a pixel's 9
neighbours: no specks) green 97-109 by their brightness, a green spot at each dish's hub, the rest grey 161-191 by
its brightness evened with its four neighbours'.  Raised 5 pixels, clear of the "Cost" line.

**Righteous Fire, measured** (native, `RF=1`).  Its NEW asks "Load an old Privateer ship?": Y, the Privateer save
(ORIONSH4.SAV: ORIONACH.SAV with generator 4, byte 647 0x5D) picked and loaded -- the Orion at Jolson; saved by the
game (C, S, a name) as a .PRS (835 bytes; record 0 as Privateer's: hull, our byte, the base -- 0x12 Jolson, set 0
for Achilles: privsaves/RFACH.PRS).  At Achilles' dealer the list has "Bolt Reflector" between Shield Generator 6
and 5 (26 clicks of "previous" from the Laser), the picture made from RF.TRE's own SHIPSTUF.IFF; bought: "Thank
You", 836,300 -> 561,300; again: "NO ROOM ON SHIP".  A .PRS with the bit (RFREF.PRS) loaded: "has one fitted";
saved by the game: 01 80.  In flight (RFACH.PRS, WCPRIVREFLECTOR=1, two pirate Talons, shields filled every 2 s,
70 s): 33 bolts sent back, 20 hits on the pirates "shot by PLAYER" (the Orion has no guns), no error of the game's;
frames 0.4 s apart show two red bolts come in at the nose, strike, and fly out ahead (rf8 f640-f652).
Privateer: generator 3 (ORIONSH3.SAV): not in the list (17 clicks reach Shield Generator 5); generator 4: listed,
bought.

**Open.**  No Galaxy with generator 4 flown or taken to a dealer (the hull's rule is read from the list alone).
