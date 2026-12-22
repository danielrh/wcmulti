# Wing Commander Academy in the multiplayer layer: working notes

Wing Commander Academy (Origin, 1993; GOG's 1.01, `WCA.EXE` "1.06F Jun 16 1993") is
Wing Commander II's engine with a mission builder and the Gauntlet in the
story's place.  It is flown together through the same layer as Wing Commander
II (`src/cpu/wcnet_*`, `docs/wc2-port.md`, `docs/wcnet-multiplayer.md`): to
the code it is `GAME_WC2` with a build of its own, `BUILD_WCA`, and what is
not Wing Commander II's is in `src/cpu/wcnet_academy.cpp`.  Addresses are in
`scripts/wcexe.py -e wca/WCA.EXE` notation; `wca/` is the installed game (not
in the repository).

## 1. The program

`WCA.EXE` is a Borland C++ 1991 program like the others, but **linked without
overlays** and **compiled for the 386** (`push dword`, `imul bx,bx,0x3c`,
32-bit moves where WC2.EXE has two words).

* No `FBOV` block, so no linker's segment table in the file:
  `scripts/wcexe.py` takes the segments from the relocation table (every far
  call's and far pointer's segment; 153 of them, code below DGROUP at
  paragraph 33B9).  Every place is a root place; there are no stubs.
* `scripts/wcmap.py wc2/WC2.EXE wca/WCA.EXE` pairs some 900 functions, at
  lower scores than the Special Operations' (0.3 to 0.9: the 386 code).  Data
  offsets still vote clearly; `scripts/wcport.py wca --write` writes the
  build's column of `wcnet_ds.def`, with the ones no vote settles in its
  `MANUAL` table, each with how it was found, and what Academy has nothing of
  in `ABSENT`.
* The code places are written by hand, `load_wca_code` in
  `wcnet_game.cpp`, from the report's twins, each read against WC2.EXE's:

  | | WC2.EXE | WCA.EXE | |
  |---|---|---|---|
  | do_damage | `ovr114:1128` pascal | `seg018:1031` pascal | |
  | destroy | `ovr114:2B10` pascal | `seg018:27D4` pascal | |
  | fireGunFromShip | `ovr114:3847` pascal | `seg018:354E` pascal | |
  | AI set speed | `ovr114:0E5A` pascal | `seg018:0D9F` pascal | the speed a dword |
  | outerSpawnShipEntity | `ovr116:1CED` cdecl | `seg020:14EA` **pascal** | |
  | enterNavPoint | `ovr116:1511` cdecl | `seg020:0DDC` **pascal** | |
  | loadNavTypes | `ovr116:1298` cdecl | `seg020:0CF4` **pascal** | |
  | despawn | `seg006:1AB7` cdecl | `seg006:1769` **pascal** | |
  | entity AI | `ovr141:2CD3` | `seg036:274D` | |
  | far-ship tests | `ovr129:004E`, `036A` | `seg029:0049`, `02FC` | the same `cmp ax,3E80h` |
  | autoAnimation | `ovr107:0000` | `seg011:0008` | |
  | cloak, uncloak | `ovr133:0034`, `0085` | `seg032:0022`, `006A` | |
  | setView | `ovr141:0AC1` | `seg036:08D5` | |
  | clearFields | `ovr134:01B8` | `seg033:0181` | |
  | flight loop | `seg001:1BED` (top `1CA3`) | `seg001:193D` (top `1A0E`, tests `1A37`, `1A8F`) | |
  | autopilot key | `seg001:1079` | `seg001:0D61` | not in the Gauntlet |
  | pointer draw | `seg005:3600` | `seg005:2FB3` | |

  Not there: the barracks, the campaign loop, the scene player, the replay
  key, a nav point's intelligence-file step.
* **15 ship slots and 100 entity slots** (WC2.EXE: 10 and 70): the vectors
  are 100 x 12 bytes apart (`5EFA` positions, `63AA` velocities), the
  per-ship arrays 15 long (`curShield 7539`, `armorState 7575`).
  `GameParams`: a mission ship record is WC2's (0x3C bytes, type at +0x14,
  class word at +0x15, AI word at +0x35: 6 the player), a nav point record
  is 0x47 bytes (no name; its position at +1, twelve ship words at +0x2F).
* The drivers `GAMEDAT\TM.DRV` and `SUPERTM.DRV` are other builds than WC2's
  (half the size) with the same entry tables: the 640 x 400 picture
  (`wcnet_wch.cpp`) finds its nine places in them as it does in WC2's.  The
  cockpit's marker shapes are the far pointer at `dseg:B3FA` (0 the gunsight,
  4, 5), the target display's shield arcs `dseg:B3FE`.

## 2. How Academy flies

The simulator room is `seg040:0002` (its hot spots: EXIT TO DOS, CONFIGURE,
CREATE MISSION: the console).  The console is `seg040:1D29`, run by
`seg040:1C80`, which acts on what it returns: 0 go on, 1 leave, **2 fly the
mission built** (EXECUTE), **0x50 the Gauntlet** (the button under MISSION
NAME, which says GAUNTLET).

* **The mission built** is the console's state at `dseg:CF31` (0x5BB bytes:
  the name, the pilot's ship `CF40`, the wingman `CF42`, -1 none) and four nav
  point files `GAMEDAT\AS.0` .. `AS.3` (360 bytes each: ten ship types, their
  places and attitudes), the nav point shown in memory at `dseg:D4EC`.  The
  state is kept in `GAMEDAT\WCATMP` between runs; SAVE and LOAD copy all of
  it to and from `MISSIONS\MISSION.001` .. `.024`.
* **A flight is one nav point.**  `seg028:0063` flies a built mission: for
  each nav point with ships (`[C2B6]` up to `[D56E]`) it compiles the nav
  point, runs the flight loop and looks at how it ended.  The autopilot
  (`seg011:015C`) flies its fly-by and **ends the flight** with missionStatus
  1; the next nav point is another run of the loop, the pilot's ship as it
  was (`seg047:000F` saves it, `seg047:00B5` puts it back).
* **The Gauntlet** is `seg047:013E`: level `[D5CC]` 1.., wave `[D5CA]` 1..3;
  each wave is read from `WAVEINFO.DAT`, announced, compiled and flown.  In
  the flight loop `[9FDE]` is nonzero and fifty frames without an enemy end
  the flight with **missionStatus 6**, the wave cleared.
* **The mission compiler** is `seg021:000F(nav point, mode)`, called from
  `seg020:0088` before every flight: it reads the nav point's file (a built
  mission) and writes the flight's records -- two nav point records at
  `dseg:8568`, twelve mission ship records at `85F6` (0 the station, 1 the
  player, 2.. the nav point's ships, 10 the wingman), the player's wing at
  `BF0C` -- with the C library's random numbers (`seg000:0FC9`) for a wave's
  places and a random nav point.

## 3. Flown together

* **The host's flight goes with the briefing.**  At the compiler's end
  (`seg021:0A62`, `code::missionStartingDirect`) the host's session starts a
  "mission" as Wing Commander II's mission test does, and the briefing
  carries `academy_flight` (`src/wc.proto`): every byte the compiler wrote
  and the words that say which flight it is (`wcnet_academy.cpp`, `kFlight`).
  A guest's game, at the same place, takes the host's and writes it over its
  own; everything after (the ship types loaded, the spawns, the cockpit) is
  the guest's game working from the host's records.  The layer's "series" and
  "mission" are the Gauntlet's level and wave.
* **Every nav point and every wave is a flight of its own** to the session:
  it ends for everybody when the host's flight loop returns
  (`seg001:1B50`), and the next begins at the next compile.  The Gauntlet's
  6 is a shared ending (`last_shared_end`), and the host's alone: a guest's
  own count of fifty empty frames is put back to 0
  (`ClientSession::check_mission_status`), the wave is over when the host's
  game says so.  The autopilot is the host's (a guest's key does nothing);
  its fly-by is replayed on the guests and its end is the flight's.
* **A guest flies what the host flies.**  At the console's return
  (`seg040:1C93`, `code::academyConsole`) a guest that chose to fly, either
  way, meets the host as Wing Commander II's guest does at "Fly mission",
  waits for the host's flight, and its choice becomes the host's (AX: 2 or
  0x50), so that its game runs the same loop as the host's and ends its
  flights the same way.  The host's records then go over the guest's at the
  guest's own compile.  So one pilot builds a mission and the others fly it;
  a guest's own built mission stays in its console.
* **Seats.**  The second pilot flies the wingman the host chose at the
  console (mission ship 10), or with no wingman a ship made of the host's
  own record beside it (`plan_seat`, `GameTraits.seatsInRoomOfTwo`; no
  drone's seat).  The seat is made again with every flight.
* **The gunner's seat is a wingman choice** (the user, 2026-12-22: "For the
  broadsword and Sabre gauntlet it would be nice for the second player to be
  in the turret", "Any broadsword and Sabre mission should have the turret
  rule", "May as well also include the crossbow", "Can we hook it into the
  wingman.  Selection menu", "Maybe one of the academy only wingmen").
  **LightSpeed**, the wingman only Academy has (`[CF42]` = 3), chosen with a
  Broadsword, a Sabre or a Crossbow as the pilot's ship (`[CF40]` = 1, 3, 6),
  in a built mission or the Gauntlet: the guests man the host's turrets, the
  rear one first (`academy_gunner_chosen`, before any ship of their own), and
  LightSpeed's own ship does not fly -- the host, flying with others, takes
  mission ship 10 out of the nav point's ship words and the player's wing at
  its compiler's end (`academy_gunner_flight`).  Any other wingman, or none,
  is as above in those ships too; alone, LightSpeed is the game's own
  wingman.  The turret code is WC2's overlay 136 at `seg034`: fire
  `04BC`, the shot allowed `04DD`, the automatic turrets' loop `07B4` (the
  ship in DI, where WC2.EXE has SI) and its skip `0ED0`; the manned turret
  `dseg:C6B0`, the camera mode `9813` (4 in a turret).
* Each machine keeps its own pilot's ship between nav points and waves, and
  its own Gauntlet score.
* **A pilot down ends the flight for everybody**, the layer's rule for Wing
  Commander (missionStatus 4 from the host: "player 2 died; ending the
  mission for everyone"): a built mission is over, and so is the Gauntlet, as
  when it is flown alone.  A guest who comes to its console while the host
  flies joins the flight in progress.

## 4. The page

Registry entry `wca` (`web/gamefiles.js`): room codes `WCA-....`, the Wing
Commander series for "Join open", the 640 x 400 boxes, the site's `/wca`.
GOG's installer holds a console state (`WCATMP`) without nav point files
(it adds empty `AS.1` .. `AS.3` in a folder the page leaves out): the game
then makes none, and every nav point repeats the first, or it stops with
"Error in PreFlight".  `academyPrepare` removes the state when there is no
whole `AS.0`, so the game makes its own blank ones (`seg040:05F6`).  Kept by
the browser: `HISCORE`, the console's state and nav points, the 24 mission
slots.

## 5. Running and testing

    scripts/wcanet-duo.sh OUT 100 gauntlet       # two native instances, the Gauntlet (the host clears each wave)
    scripts/wcanet-duo.sh OUT 130 mission        # the host builds two nav points, the guest clicks the Gauntlet and follows
    scripts/wcanet-duo.sh OUT 110 turret         # a Broadsword with LightSpeed in the Gauntlet: the guest its gunner
    GAME_FILE=<GOG installer> scripts/web-wca.sh [mission|gauntlet|turret|trio]   # browser pages through a local lobby

Console clicks, as fractions of the mouse range: the console in the room
0.5,0.65; GAUNTLET 0.15,0.22; EXECUTE 0.895,0.925; the first ship type
0.367,0.667; the scope's middle 0.54,0.317; the next nav point 0.24,0.36;
WINGMAN 0.895,0.33 (HOBBES 0.41,0.285, LIGHTSPEED 0.41,0.405, ACCEPT
0.44,0.485); PILOT SHIP 0.895,0.215 (BROADSWORD 0.46,0.195, SABRE
0.46,0.235, CROSSBOW 0.46,0.275, SELECT 0.675,0.465).  Esc skips the
opening.  A callsign with CHEAT in it takes no damage; `!killfoes` clears a
wave on the host, `a` is the autopilot.

Measured natively, two machines over TCP (2026-12-22): the Gauntlet through
level 1's three waves into level 2, the guest in its seat each wave; a
mission of two nav points built by the host, flown by a guest who had
clicked the Gauntlet (its guns' hits reported and applied, the fly-by on
both, both back at the console); a mission with Hobbes, the guest in his
ship; three machines through the Gauntlet's first level; a guest shot down
in the Gauntlet (the flight over on both).  In the browser, two pages
through a local lobby from GOG's installer: `scripts/web-wca.sh` (WCA OK).

## 6. Not done yet

* The Gauntlet's score is each pilot's own kills.
* A pilot down ends the flight for everybody (section 3): the layer's rule.

Checked on 2026-12-22 after the first deploy (the user: "confirm all the
gaps and ensure they work"): a guest's Gauntlet now begins at the host's
level and wave (`code::academyWave`, `seg047:0166`: its game would announce
level 1 wave 1 whatever the host flew); a Sartha close up at 640 x 400 is
drawn from its art at twice the detail, the target's brackets, the gunsight
and the ITTS in thin lines; the built-in joystick (`WCJOY=1`, `[joystick]
timed=false`) is found by the game at its start, steers and fires; three
pilots in the browser (`scripts/web-wca.sh trio`).
