# Wing Commander III: Heart of the Tiger, multiplayer

## 1. The brief

The user, 2026-12-02: "We have wing commander I and ii multiplayer. Can we make wing commander iii multiplayer in the
same way but also have the pilot to the briefing room when the host goes there. Use a similar design but target the 32
bit binary. We may need special handling for such a large data file in the browser."  And: "we will not need to uprez
and it's likely to have more active ship slots, etc, which should make it easier to support wingmen as multiplay".

## 2. The install

GOG's `setup_wing_commander_iii_1.4_cs_(76763).exe` + `-1.bin` (1.8 GB).  innoextract gives:

- `DATA.DAT`: ONE ISO 9660 image (1,862,948,864 bytes, volume `WC3_CD1`) holding all four CDs: `CD1MOVIE.TRE` ..
  `CD4MOVIE.TRE` (~400 MB each: 1.6 GB of movies), `CD1MISS.TRE` .. `CD4MISS.TRE`, `GAMEFLOW.TRE` (17.7 MB),
  `MISSIONS.TRE` (13 MB), `MOVIES.TRE` (108 MB), `OBJECTS.TRE` (8.8 MB), `WC3.EXE` (1.1 MB), `JEMM.OVL`, drivers.
- `WC3/WC3.CFG` (the setup), `WC3/WC3.CON` (each CD's TRE list: GOG's names the same image for all four), and
  `OBJECTS.TRE` (the same bytes as the ISO's) for C:.
- GOG's DOSBox conf: `mount C ..`, `imgmount D ..\DATA.DAT -t iso`, `d:`, `wc3.exe`; svga_s3, memsize 32, cycles
  150000, sb16 irq 5.

Natively: `scripts/wc3run.sh` (one machine), `scripts/wc3net-duo.sh` (two over TCP).  The game folder is
`../wc3game` beside the tree by default (`c/` with the hard-disk files, `DATA.DAT`).

## 3. The program

`WC3.EXE` is Origin's DPMI loader ("ORIGIN SYSTEMS DPMI LOADER", Blue Mu Productions, November 1994) with JEMM (its
own VCPI/EMS/DPMI host) and a Phar Lap "P3" flat image, MetaWare High C/C++.  The file's image is packed (a 2-byte
header per 32 KB block), so file offsets drift: read the program from memory.  In DOSBox (memsize 32) CS and DS share
the base 0x01000008, paging is on, and an EIP or a data address is the segment's offset, the same on every run.  The
code runs 0x1000..~0xE3000, data to ~0x112000, BSS and the stack (ESP ~0x129160) after, the heap above.  Calls are
MetaWare's: arguments on the stack (`mov [esp+n]`), the caller pops; EBX/ESI/EDI/EBP kept.  C++ objects carry their
vtable at +0 (the vtables' first word 0, the methods from +4).

The layer finds it (`wcnet_wc3.cpp`) by the code's first bytes at CS:1000 (`C3 90 90 90 55 8B EC 66 B8 02 09 CD 31`)
and "Wing Commander III -- Version" at 0x10FBCC.

### 3.1 The gameflow

A bytecode machine runs the rooms' scripts (`f:\wc3\src\gameflow\*.cpp`; its debug dump at 0x783CE names the state):

| what | where |
|---|---|
| act, scene, mission, suspended, halt, instruction index | 0xE9100, 0xE9104, 0xE9108, 0xE910C, 0xE9110, 0xE9114 |
| code (0x1200 dwords) | 0x11FD5C |
| flags (0x100 dwords) | 0x1247C4 |
| registers (0x60 dwords) | 0x124F34 |
| operand evaluator | 0x81550 |
| execute(index, -1) | 0x81680: statements 0xFACE0000 + n through the table at 0x82F08, 0xFACE7FFF ends |

A room's code begins `FACE0032 <room id>` (the hangar 7, Flight Control 16, the wingman's choice 9) and is entered from
0x845FC.  A hotspot (a gump) clicked: its handler puts the gump's id in register 6 and calls execute(its code index,
-1) (the handlers' returns: 0x75833, 0x76C7E, 0x796DA, 0x7982E, 0x79BBE, 0x79FB6, 0x7A8A3, 0x7AA3F, 0x7C5B8,
0x7D132).  Statements seen: 0x06 n = register 3 := n (the way out of a room: 3 Flight Control, 7 the wingman's
choice), 0x08 r v register := v, 0x07 f v flag := v, 0x2D n plays scene n (the first mission's briefing 0x1D),
0x37/0x38 show/hide a gump, 0x03 the act, 0x01 halt.  Register 3 := 3 and register 4 := 1 while a room is idle leaves
it for Flight Control.  0x863FC runs every frame of a room (the gumps' refresh): our calls into the game are made at its
entry.

The first mission's Flight Control: gump 4 "Attend BRIEFING" (code index 48), gump 19 "Go to FLIGHT DECK" (index 125);
the wingman's choice: Hobbes = gump 5 (index 27).  Flags after the briefing: 12, 146, 155, 191; Hobbes chosen: 177.

### 3.2 Space objects

The player's object: `[0x112F7C]` (its name record, "PLAYER").  An object (the name record R): R+0 name (8 bytes),
R+0x1C a positioned object's vtable (0x10B574), R+0x28 x, y, z (32-bit; y forward, z up; 240 units a second at 1 kps),
R+0x34 the orientation, 3 x 3 in 8.8 fixed (rows right, forward, up), R+0x5C the speed (24.8: 420 kps = 107520).
The first mission's objects: PLAYER, HOBBES, Vica1 (the Victory), tcruiser, tdestro2, tdestroy; the list (count at
0x3D6A94, nodes {object, next} from 0x3D6A98) is heap memory of that run.  The flight model's mover is 0x3799C (a
virtual; `[ebx+4]` the object): position += velocity at 0x3855D..0x38671; the orientation turned at 0x0A6949..,
orthonormalized at 0x0A5457...

### 3.3 One code for WC3 and WC4

The multiplayer here (wcnet_wc3.cpp, wcnet_wc3_session.cpp) is Wing Commander IV's too: the addresses and offsets
below are the fields of a per-game table (`wc3_table()`; WC4's `wc4_table()`), the game found choosing it; the
functions' conventions (WC3's MetaWare stack arguments, WC4's MSVC thiscall) are in the table as well.  A new address
for WC3 goes into `wc3_table()`; docs/wc4.md 6.

## 4. Following the host (`wcnet_wc3_session.cpp`)

The host's clicks on Flight Control's briefing and flight deck and any choice in the wingman's room go to the guests
(Wc3Follow: room, gump, code index, serial).  A guest whose gameflow is idle in that room runs the same code (register
6 the gump, execute(index, -1) at 0x863FC's entry); one elsewhere is sent to Flight Control first.  A guest's own clicks
there are swallowed.  Verified natively (`scripts/wc3net-duo.sh`): the guest, left in the hangar, walked to Flight
Control, saw the briefing, took Hobbes and went to the flight deck with the host.

## 5. Flying together (first stage)

Each space object is updated once a frame by 0x3315C (`[esp+4]` the object's name record; ESI after the prologue):
its brain (`[obj+0x94]`, the AI pilot: steering, guns) called at 0x3364F..0x33661 (its vtable at +0x64C, slot 1),
then the subsystems at +0x98, the flight model at +0x9C (0x3799C, the same for every ship: velocity into position),
+0xA0, +0xA4.  The layer catalogues the objects there, and on each machine the wingman's object (named after one of
the gameflow's wingmen: HOBBES, FLINT, VAGABOND, COBRA, MANIAC, VAQUERO, FLASH) is the other pilot's ship: its brain's
call skipped, its position, orientation and speed written after its flight model from the other pilot's report
(Wc3Pilot every frame, best effort; carried on along its nose between reports).  A guest still in the bay presses A
when the host has launched.  Verified natively: the host's turn and slowdown seen in the guest's Hobbes, the guest's
straight run in the host's (positions logged every 2 s, `WC3 flight:`).

### 5.1 Guns

A ship's weapons system is `[ship+0x9C]` (its update fires the guns; it returns at 0x33718, after the flight model
`[ship+0x98]`).  A gun is a record of its own (its weapon's name at +0, NEUTGUN for the Arrow's neutron guns; its
hardpoint, the offset on its ship, at +0x0C; its ship at +0x24; its weapons system at +0x3C); fire(gun) is 0x3E5A8: a
bolt from 0x31210 (a record like a ship's: its name, position +0x28, orientation +0x34, speed +0x58), aimed (towards
the weapons system's target within a cone, else along the ship's nose), placed at the hardpoint and put in the world
(0xC80F4 on the list at 0x11B098).  Our own gun firing (its ship ours) is told (Wc3Shot: the weapon's name and the
hardpoint, reliable); the other machines find that pilot's ship's guns (records within 64 KB of its weapons system whose
ship and weapons say so), take the one of that name at the nearest hardpoint and call fire(gun) through the trampoline
at 0x33718 just after the ship has been placed from its report.  Verified natively: the host's 48 shots made on the
guest, the bolts in the guest's memory leaving Hobbes's two hardpoints (x -184 and 112).  Test aid `!w3tail=<units>`
(our ship that far behind the wingman's).

### 5.2 The AI's ships, hits, deaths, the autopilot (host authoritative)

Every ship is known across the machines by its name and its order among the flight's ships of that name (`Darket#0`,
`Darket#1`: the mission scripts spawn the same ships in the same order on each machine).  The host reports its AI's
ships (everything but the pilots' ships) every other frame (Wc3World, best effort); on a guest every AI ship's brain is
skipped and the ship is placed from the host's report (carried on along its nose); one the host has not reported is
held.  The host's AI gunfire is told like a pilot's (Wc3Shot with the shooter's id) and made from the guest's copy; a
guest's copies never fire on their own.  A pilot's shot carries where its ship was when it fired, and the other machine
fires its copy from there (aim kept across the link's delay).

A ship is hit in collide(?, ship, other) (0x31EF0: shields 0x3AF04, then the damage system 0x44C28; a kill sets
+0x90 = 0x300 and +0x7D = 1, the player's death 0xE5274 = 1).  Only a ship's own machine runs it: a guest's game none
but its own ship's, the host's game none for the guest's ship (each the other's wingman).  So the guest's shots kill
the AI on the host (its copies of the guest's bolts, fired from the guest's pose), the host's death of an AI ship goes
to the guests (Wc3Dead: their copy blown up the game's way, at once or as it spawns), each pilot's own death in its
report (`dead`: the other's copy of its ship blown up).  The CHEAT callsign (Wing Commander 1's test aid: a callsign
with CHEAT in it takes no damage) skips collide for our own ship.

The autopilot (0x25458, called by the player's command handler 0x250A4 for commands 0xFEED00A5-A7; the bay's launch
is one too) is the host's: each of the host's counts (`Wc3Pilot.autopilots`), a guest presses A until its game has made
as many (once launched; its own presses are held: "the autopilot is the host's").  The flight's status 0xE4638 (1
flying, 2 landed: the landing's scene 0x24D44 sets it; 4 the player blown up): the host's leaving 1 ends the guests'
flights as landed (Wc3Event 2).  A guest's flight over: its reports stop and the host's wingman flies on as the AI.

Verified natively (two machines, CHEAT callsigns; test aids `!w3near=<id>:<units>`, `!w3face=<id>`, `!w3kill=<id>`):
the guest, 30 s behind, made the host's two autopilots and met the same two Darkets at nav 1; the host's kill of
Darket#0 blew up the guest's copy as it spawned; the guest's attack on Darket#1 killed it on the host and the guest
saw it blow up; each machine made the other's and the AI's shots (host 99, guest 183); the host blown up landed the
guest.  Not yet: missiles (fired locally only), the AI's ships' damage shown on a guest's targeting display.

### 5.3 The mission's end and the campaign

The flight's status 0xE4638 is 1 while flying; the landing (0x24D44: the LANDING scene, then 2) ends it as landed, the
player blown up as 4.  The host's flight leaving 1 lands every guest still flying (its status written 2: its own
landing's way out, the debriefing and the gameflow after it as the game has them).  A guest's flight over first: the
host's wingman flies on as the AI (the guest's reports stopped), blown up if the guest was.

The campaign is the host's.  The game's own saves: save(slot, description) 0x88224 writes C:\000000NN.WSG and the index
C:\WSG_NDX.WSG; load(slot) 0x88AE0 called at a room's frame starts the gameflow again where the save was made (no
other step needed).  Each state report carries the story flags' fingerprint (FNV-1a of the gameflow's 256 flags); a
guest idle in a room whose flags are not the host's for 3 s, with no follow of the host's left to take, makes the host
save its game in slot 99 ("MULTIPLAYER": the description put on the stack by the call trampoline) and send both files
(Wc3Save); the guest writes them to its C: (DOS's directory cache emptied) and loads slot 99.  A follow carries the
host's flags as the click found them: a guest at another point of the story drops its follows and takes the campaign
instead.  So a guest joining with a new game, or with its own saved game, or after a mission whose outcome differed,
ends up where the host is.  The page keeps `*.WSG` as WC3's saved games.

Verified natively: a guest started 60 s after the host (the host had had its briefing and chosen Hobbes) took the
host's campaign in the hangar, landed in Flight Control with the host's flags, followed the host to the flight deck,
launched, made the host's autopilot, met the same Darkets and landed when the host did.

### 5.3.1 Missiles

launch(hardpoint) at 0x3FFBC (the weapons system's update calls it for a launch and for each of a full salvo's): the
hardpoint (the weapons system's +0x18, 0x30 each, as many as its type's +8) has its missiles' name at +0 (IRMISS, ...),
how many at +0x10, its ship at +0x28 and the missile waiting on it at +0x2C, whose target (a reference, set with
0xC92B4(&reference, object)) is at +0x8C; the launch puts the waiting missile in the world at the hardpoint and makes the
next.  Missiles have their own class (the ship's update, 0x3315C, is the ship class's +0x24 method): they are never
catalogued as the flight's ships.  Shared like the guns: our own launch and the host's AI's are told (Wc3Missile: the
hardpoint's missiles and index, the target as "" none, "@pilot" the sender's ship, "@wingman" the sender's wingman, or a
ship's id; a pilot's pose); the other pilot's ship's own and a guest's AI ships' own are skipped; the copy is launched at
that ship's after-move from its hardpoint of those missiles (the same index; else another loaded one), its count kept
at least 2 (the sender's game counts them), the target set first.  When the ship here has none of those missiles (the
other pilot's ship here is the wingman's: Hobbes's rack has FFMISS where the player's Arrow has IRMISS; a torpedo must
stay a torpedo), a hardpoint is given them: its name and kind (+9, sent as `kind`) written, make(hardpoint) at 0x31210
(the game's own maker by name) makes the next missile, what launch sets on a next missile written (+0x80 the weapons
system, +0x70 the side, +0xA4 the kind; set(+0x74, ship)), the target set, the launch, and the displaced missile
destroyed by its destructor (its method table at +0x1C, +4: destructor(object, 2) frees it).  The calls after the make
take the object it made (a call's `before` fills its arguments; run_calls reads the call again after it).  Each
machine's copy homes by itself; hits are decided as for guns (the host's game for the AI's ships, each pilot's own ship
on its machine): a guest's IRMISS at Darket#1 hit it on the host and the kill came back; a pilot's missile fired at
nothing can hit the other pilot's ship (friendly fire, on that pilot's machine).  Aids: `!w3launch=<id>` launches our
next missile at that ship (no lock to wait for; told as a launch of ours is), WC3_MSLTRACE=1 follows each missile made
for 12 s (where, its target, how far, what it collides with).

### 5.3.2 Missiles agree: one game decides each

Each machine's missile homes by itself, so two screens could disagree (a hit on one, a miss on the other).  So each
shared missile has an id (the launching machine's seat and its serial there, Wc3Missile.serial) and an authority (the
seat whose game decides it: the pilot whose ship it was aimed at, else the host; Wc3Missile.authority).  The
authority's copy flies, hits and ends as the game has it; where it is goes to the others (Wc3MslState: the host's in
Wc3World, a guest's in its Wc3Pilot), and when it is taken out of the world (the missile's destructor at 0x413B4) a
Wc3MissileGone.  Everybody else's copy is put where those reports have it at its update (0x409DC; its life +0x7C kept
up), hits nothing (its type's "hits?" at 0x40754, the slot of a ship's collide, skipped; a ship's collide with it
skipped), and ends when told (its life set to 0: the game blows it up where it is at its next update; three seconds
without a report: ended too).  A launch the authority has not made yet is dropped when its gone comes first.  Checked
natively with WC3_MSLTRACE: a guest's IRMISS at Darket#1 flew on the guest where the host's was (the same positions)
and ended when the host's hit; the host's missile at nothing ran its twelve seconds on both, the guest's copy where the
host's was though its own homing had picked a Darket; a Darket's heat seeker at the guest (`!w3face=@1:Darket#0`,
`!w3launch=@1:Darket#0` on the host) hit the guest's ship on the guest's game and passed through it on the host's.

A hook at the entry of a function that our queued calls enter is not run (the core does not look again after a hook
moved EIP), so the launch aid's launch is told by its call's `before` (missile_launching, the hook's own code).

### 5.4 From Wing Commander 1's multiplayer

The 0 key's comms prompt in flight (the game's own 0 cycled the left VDU's screens, which keep their own keys S, W, C,
D): the line goes to the room (the transport's chat channel) and shows over the game on every machine; the page's
flight keys under the picture (the registry's `keys`); the CHEAT callsign (5.2); missiles (5.3.1).  Not ported: Wing Commander 1's
mission picker (WC3 has no mission jump) and its lockstep pacing (WC3's flights are each machine's, the host's AI the
guests'); a third pilot and missions without a wingman (the other pilot needs a ship of the mission's: a spawn of the
game's own, not yet found).

### 5.5 A controller as the game's joystick

A pad picked "Built in" under Controller (the registry's `joystick`, as for Wing Commander 1, Armada, Privateer) is
stick A of the game port.  WC3 times the port (read() at 0xBCA90: the PIT's channel 0 around each axis's bit, so its
readings grow with the emulator's speed) into x 0xF9A9C, y 0xF9AA0 (throttle, rudder after), the pressed buttons
0xF9AAC, and keeps the axes that answered in 0xF9AAD (a timed-out axis taken out; none: no reading at all).  The hook
at read() gives it exact readings instead (src/cpu/wcnet_wc3.cpp wc3_joy_reading: the centre 200, n of 16 steps of 10
half a step inside the n-th, as Armada's).  The calibration is 16 dwords at 0x124BF8 (C:\WC3\JOY0.DAT: x, y lowest;
centre; highest; the steps a side (16); each step's size, x above, x below, y above, y below; the dead band's top x, y;
its bottom x, y): a reading above the top makes ceil((reading - top) / step) steps, below the bottom floor((reading -
bottom) / step), none between; the game's own calibration makes the band 10% a side.  WC3.CFG's input device is the
dword at 0x48 (0 Joystick, 1 Thrustmaster, 2 Flightstick Pro, 3 Keyboard as GOG installs it, 4 Mouse).  The game never
turns a joystick on by itself: with Joystick chosen it reads nothing until the options' calibration has run in that
session (that marks x and y answered and fills the calibration; nothing at startup loads JOY0.DAT).  So with the pad
built in: the page writes WC3.CFG's device 0 and JOY0.DAT (the readings' numbers, no band of the game's: the page's
dead zone is the one), and the game is made calibrated with those numbers: the hooks' first exact reading marks x and y
answered, and the game's startup then loads JOY0.DAT itself (0xBDD8: load(stick 1) when both answered); if that first
reading came before the hooks found the game (natively), joy_ready writes the calibration and the axes (half a second
into each run, and again if undone).  The options' calibration still recalibrates (with the exact readings).  Without a built-in
pad nothing changes (a Joystick in WC3.CFG is set back to the Keyboard: no port).  Checked natively (scripts/wc3run.sh
JOY=1, the key script's !joystick=1 first): the stick turns the ship, centred it holds, button 1 fires; WC3_JOY=game
leaves the port to the game.

### 5.6 More pilots: ships made for them

Rooms of up to four (the registry's `maxSeats`; natively WCPLAYERS=3 on the host, scripts/wc3net-duo.sh GUESTS=2).
The other pilots are kept by seat (the host 0): each machine gives the first other pilot the mission's wingman's ship
(Hobbes in the first mission) and makes a ship for each of the others, and for all of them in a mission without a
wingman (WC3_NOWINGMAN=1 makes a flight behave so, for a test).  make(world 0xE461C, type, name, &position, &matrix,
pilot record) at 0x206F4 is the mission's own maker of its ships (type by name through make(name record) 0x31210; the
name copied into the object; put in the world at 0x206D4): called at our ship's after-move with the four buffers in
one block on the stack (a queued call's `blobRefs`), the type the pilot's own without the cockpit's P (HELLCATP:
HELLCAT, as the wingmen fly them; the full name on a second try), the name PILOTn, the pilot record 0 (no AI pilot's
settings), the side ours (+0x70).  A ship's pilot loads PROFILE\<its name>.IFF (the path formatted at 0x4F200 from
the ship's record: +0x5A4 of the pilot is its ship); the game quits to DOS on a name it does not know ("Open failed on
file: ..\..\DATA\PROFILE\PILOT4.IFF"), so a PILOTn ship's pilot gets the player's profile (PLAYER.IFF: a pilot
flown by a person).  Each pilot reports its ship's type (Wc3Pilot.ship_type, [ship+0x24]+0x29: a type record's name;
its class's methods at +0x34); a pilot's ship's brain is never run (the made ones have no AI pilot), it is flown from
the reports; shooters and missile targets are named by seat ("@n").  Checked natively with three machines: the host
and the first guest see each other in Hobbes's ship and the third pilot in a Hellcat made for it; the third pilot's
missile, launched from its made ship on the host, killed a Darket there, the kill on every machine.

### 5.7 Owners and smooth copies (the user's playtest, 2026-12-03)

The playtest: as the guest, the Darkets "wobbling all around due to network lag ... hard to hit except with
missiles", hits not shown on the guest's HUD, the ITTS "pretty random since the network would override its moves".
So, as in the TIE Fighter port: every AI ship has an owner, the seat whose game flies it (its brain), decides its hits
(collide), fires its guns and missiles for everyone and tells its death; the host's unless a guest owns it.  The host
decides: a guest gets the ship it targets (our target: the dword at 0xE4FA4; the guest's Wc3Pilot.want) unless the
host targets it, and gives it back two seconds after the guest stops wanting it; the map goes in Wc3World.own.  The
owner reports its ships every frame (the host in Wc3World, a guest in its Wc3Pilot.obj), each report stamped with the
sender's clock (Wc3Obj.t, Wc3Pilot.t).  So the ship a pilot chases is flown by its own game: exact, its hits at once
(its own bolts), its damage on its own HUD, the ITTS leading a ship that moves as the game moves it.  WC3 auto-targets
the nearest ship in view unless one is locked, so the owner follows what the pilot fights.

Everybody else's copy of a ship (another's AI ship, another pilot's ship) is drawn smoothly: the last twelve reports
kept, the ship drawn where they put it 100 ms before the newest, between the two around that moment (attitudes mixed
and made square again), the drawing's clock running on our frames and pulled a tenth of the way each frame to the
newest report less 100 ms.  Two machines' emulated clocks run at their own paces (a slower machine falls further behind
every second: ~7% measured), so no mapping of one clock to the other is needed.  Measured with WCNET_LAG=80
WCNET_JITTER=30, the host flying turns at 4,000 units a frame, the guest's drawing of it (WC3_TRACKLOG, the per-frame
change of its per-frame motion): before, median 658, 90% 3,726, 99% 7,989, worst 9,295 (reports carried along the nose,
each one a jump: WC3_NOSMOOTH=1 still does it); now 127 / 433 / 748 / 920 (the game's own path: 0 / 84 / 123 / 211).
Tried first and dropped: carrying reports on by the time between arrivals (bunched or late arrivals), and mapping the
sender's clock to ours by the quickest delivery (the clocks drift apart faster than it follows).

A guest's deaths are told too (wc3_session_dead was the host's alone: a Darket the guest owned and shot down died
only on the guest's screen).  The ship's destructor (0x347BC) drops a ship from the catalogue; it is not a death to tell
(an autopilot's jump unloads the nav point's ships through it).  Aids: `!w3target=<id>`, `@t` (our target) in
`!w3near`/`!w3face`/`!w3launch`, `!w3dump=<name>:<offset>:<length>` (made at a ship's update: a dump between
instructions can read another program's pages), WC3_TRACKLOG=<id> (that ship as drawn, every frame, and its copy's
state).

### 5.8 A death: everybody replays the mission (the user's rule, 2026-12-03)

The playtest: the guest crashed into a transport, chose Restart, was autopiloted through several nav points (the
host's autopilot count from the old flight) and ended where the host was not.  The user: "it might be simpler to just
destroy both players and have them restart the mission if one dies (option R)".  The player's death is its flag at
0xE5274 (set: the game's own death follows, the camera on the blast, then the REPLAY / CONTINUE box over space about 8
s on; a flight object's death countdown on the player's ship does nothing).  R (held: a tap is missed) at that box
replays the mission from the launch bay.  So: a pilot's own death is told once a flight (Wc3Event kind 3, as the WC4
session's branch has it: the receivers blow up that pilot's copy); a receiver still flying sets its own flag
(wc3_kill_self: its own death, the box), and every dead pilot's machine holds R every 2 s from 6 s after the death
until the mission starts again.  The host's death is no landing (no kind 2 on status 4), and a guest takes neither the
autopilot count nor the launch from a dead host's reports (they are the old flight's).  Checked natively: the guest's
death blew up the host's ship, both replayed, the host launched again and the guest followed it out, no autopilot
taken from the old flight.

## 6. In the browser

The installer is two files (`setup_..._(76763).exe`, 0.8 MB, and its `-1.bin`, 1.8 GB): the page takes them chosen or
dropped together (`handleFiles` in web/wc.js pairs an .exe with its `<name>-N.bin` slices) and the worker mounts each
under its own name (innoextract's `--gog` finds the slices by name).  The registry's `stream: ["DATA.DAT"]` sends that
file, as innoextract unpacks it, to the browser's own file storage (OPFS: `navigator.storage.getDirectory()`,
directory `wc-big`, a synchronous access handle in the worker; `FS.open` is patched so the file's writes go to the
handle, never to memory): the decompression is the same (LZMA: the whole stream once, ~78 s in headless Chrome here),
the memory not.  The game's record keeps `{ opfs: <name>, size }` for it (gamefiles.js `OpfsBytes` in a file's `data`:
the page's copies of file lists carry it along), and forgetting the game removes it.

At a launch the image is a placeholder in the emulator's file system (its size only, for `stat`), the OPFS file is
opened as a File, and DOSBox's CD image reader (src/dos/cdrom_image.cpp `BinaryFile`) asks the page for each read
(`Module.wcLazyOpen/Size/Read`, `EM_ASYNC_JS`: awaited through Asyncify; a DOS read runs from the main loop, never
inside the CPU core): web/lazyfile.js reads a megabyte at a time, keeps the last 64 and reads the next two ahead.
Measured in headless Chrome: JS heap 54 MB before the launch, ~110 MB in flight; the flight 24 frames a second (the
game's own rate, as natively) with the emulator at 100% of real time at ~48,000-52,000 automatic cycles (limit
60,000).  Web Workers and OPFS need no special headers (GitHub Pages serves none): only SharedArrayBuffer would.

The registry's `wc3` entry: detected by `WC3.CON` (a text file: `build: { plain }` makes it a game the hooks know),
`gather` puts DATA.DAT and OBJECTS.TRE beside it, `prepare` copies WC3.CFG and WC3.CON into `C:\WC3` (where the game
reads them) and writes `WC3GO.BAT` (`d:`, `wc3`), `image: "DATA.DAT"` mounted as D.  Rooms of two (`WC3-1234`).

Tests: `scripts/web-wc3.mjs PAGE SETUP.EXE SETUP-1.BIN` (one page: unpacked, kept, flown from boot to the launch; with
`USER_DATA=<profile>` the profile keeps the game, `KEEP=1` reuses it: "WC3 PAGE OK"); `scripts/web-wc3duo.mjs PAGE
LOBBY ROOM` (two pages in that profile, a room of a local lobby server: the guest led into the briefing, the wingman's
choice and the flight deck, launched with the host, each flying the other as its wingman: "WC3 DUO OK").

## 7. Next

Done: the briefing and the launch led by the host (2), flying together, guns, missiles, the host's AI ships, hits,
kills and deaths, the autopilot, landing together, the campaign the host's (5), the 1.86 GB image read on demand in the
browser (6), comms in flight and the page's keys (5.4), a controller as the game's joystick (5.5).

1. More pilots: a third seat, and missions without a wingman: the other pilot's ship made with the game's own maker
   (make(name record), 0x31210; the mission's ships are made by 0x206F4) instead of borrowed from the wingman.
2. Divergence: each machine's missiles home by themselves (the host's game decides the AI's ships, so a guest may see a
   missile hit that the host's missed); the guest's copies of the AI's ships are carried on between reports.
