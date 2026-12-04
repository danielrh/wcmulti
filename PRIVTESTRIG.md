# The Privateer crew soak rig

A test rig that plays Privateer's "one ship, crewed" mode in three browser pages, over and over. It is meant to bring
out the crash players meet after jumps: the game's error 0404 and "Reboot requested", the black screen, and gunners
landed or left behind.

## What one cycle does

1. **The pilot's page** keeps a saved game with a two-turret ship (`SAVE`). It picks *Wing Commander: Privateer - one
   ship, crewed* in the Game menu, makes a room of three and clicks Fly.
2. **Two gunner pages** join by the room's code, register new pilots and click their ship on the pad (58 s into
   their game). The launch gate holds each of them until the pilot has flown 3 s.
3. **The pilot's game** loads the save and launches. It opens the nav map (N), picks the nav point on button `NAV` and
   closes the map. Then the emulator's `!privsoakpilot` aid takes over:
   - **A** (the game's own autopilot) to the jump area, within 25 km of a jump point.
   - If ships keep the autopilot from flying, it turns away from them, holds the afterburner (Tab) for 15 s and
     presses A again. After two such escapes the cycle is given up ("aborted").
   - It flies into the jump point on the afterburner (Tab held while more than 2.5 km off, then Backspace), waits for
     the ship to slow under 40 m/s and presses **J**.
   - On arrival it stops and waits a random 0 to `MAXWAIT` seconds. Hostile ships closing in (after us, within 3 km)
     end the wait at once: J, the way a player gets away from Retros.
   - During a wait it talks now and then: **C**, a ship of the comm's list (mostly 2), message **4**.
   - A J that does nothing (in a long fight the jump drive gets shot away: the armour is kept, the systems are not)
     presses **D**, so the damage report is in the picture, and J is tried again every 10 s; after two minutes with
     hostile ships near, or after three tries once the armour has been hit this flight, the cycle is given up
     ("aborted"); with no hit taken it is a finding.
   - After the wait it presses J again; if the ship has drifted out of the point, it flies back in first.
   - It does this `JUMPS` times (default 6), back and forth between two systems.
4. **Each gunner's game** runs `!privsoakgunner`. It turns its turret with the stick, round and round with the sight
   sweeping up and down, until a ship within 10 km comes within 25 degrees of the sight. It holds the sight on that
   ship and leads it, friend or foe.
   - **T** every 3 to 6 s, as a player cycling targets.
   - **When it fires:** only once the ship is in the jump area, so no enemies are made at the launch. Then it fires
     random bursts (0.5 to 2 s) while searching, and
     whenever the ship is within 3 degrees of the sight and 8 km. Ships about a jump point mostly pass 4 to 7 km
     out, so most bolts fall short until a ship comes closer.
   - **When it lets go:** when the ship dies, goes past 12 km or 90 degrees, or the turret cannot reach it (4 s more
     than 20 degrees off). A ship it cannot reach is left alone for 15 s.
5. After the last jump (or an abort, or the pilot's death), the pages are closed and a new cycle starts with a new
   room. The game files stay unpacked in each page's browser storage, so only the first cycle unpacks the installer.

With `TOUGH=1` (the default), the pilot's armour and shields are topped up from the launch's values twice a second
(armour under 3/4, shields under 1/2). This keeps the cycles jumping instead of dying. Use `TOUGH=0` to fly as players
do.

## Running it

From the repository's root, with the page built (`scripts/build-web.sh`, which also makes
`build-web/p2p-lobby-server`):

```
scripts/web-priv-crewsoak.sh
```

In the dev sandbox, run it under the reaper, which collects Chrome's orphaned processes:

```
python3 retrovega/tests/release/reap.py 30000 scripts/web-priv-crewsoak.sh
```

As many jumps as possible in 90 minutes (short waits, the jump drive kept from empty, 50 jumps a cycle):

```
HOURS=1.5 JUMPS=50 FUEL=1 MAXWAIT=12 CYCLE_MIN=45 scripts/web-priv-crewsoak-bg.sh /home/sandbox/dev/dosbox3d/reports
```

A run of a few cycles, waits up to 30 s, a worse link, and the gunners' computers three times slower:

```
CYCLES=5 MAXWAIT=30 LAG=50-250 JITTER=0-80 THROTTLE=3 OUT=/tmp/soak1 scripts/web-priv-crewsoak.sh
```

To leave it running on its own for hours, detached from the terminal (it carries on if the terminal or session that
started it goes away), with a report you can read as it goes:

```
HOURS=4 scripts/web-priv-crewsoak-bg.sh /home/sandbox/dev/dosbox3d/reports
```

That makes `reports/crewsoak-<UTC date-time>/` and prints how to stop it: `scripts/web-priv-crewsoak-stop.sh <its folder>` (the report then says "stopped"). Its defaults differ from
the plain script's: findings are counted and the soak goes on (`STOP=0`), and each cycle gets a player's link (`LAG=20-250`,
`JITTER=0-100`; set `LAG= JITTER=` for none).

To soak the site as players have it, once the aids are deployed:

```
PAGE_URL=https://fireflyk64.github.io/dosbox/ scripts/web-priv-crewsoak.sh
```

### What it needs

| | |
|---|---|
| Chrome | `/usr/bin/google-chrome`, or `CHROME=` |
| Playwright | a folder with `node_modules/playwright`: `PLAYWRIGHT_DIR=` (default `/home/sandbox/dev/beauty`) |
| The game | GOG's Privateer installer, `setup_wing_commander_privateer*.exe` in the repo's root, or `GAME_FILE=` |
| A save | a ship with two turrets: `SAVE=` (default `privsaves/GALAXY01.SAV`, a Galaxy at Oxford; `scripts/privtests/crewsave.py galaxy` makes one from a Centurion's save) |
| The lobby | `build-web/p2p-lobby-server` (made by the web build), or `LOBBYSERVER=` |

It uses about three cores, one per game.

### Options (environment)

| Name | Default | Meaning |
|---|---|---|
| `SAVE` | `privsaves/GALAXY01.SAV` | the pilot's saved game |
| `PAD` | `0.60:0.72` | where the ship sits on the base's screen, as fractions x:y (Oxford's; New Detroit's is `0.35:0.40`) |
| `NAV` | `1` | the nav map's button (0-9) picked before the autopilot; it should be a jump point's nav (Oxford's Nav 1 is the jump to Saxtogue) |
| `JUMPS` | `6` | jumps a cycle (a jump drive holds 6) |
| `MAXWAIT` | `90` | the longest wait at a jump point, in seconds (each wait is random, `MINWAIT` to this) |
| `MINWAIT` | `0` | the shortest wait |
| `FUEL` | `0` | `1`: the pilot's jump drive topped up before each J, so a cycle can make more than its 6 jumps |
| `TOUGH` | `1` | the pilot's armour and shields kept up |
| `GUNNERS` | `2` | gunner pages |
| `CYCLES` | `0` | cycles to run; 0 = until `HOURS` |
| `HOURS` | `8` | the longest run |
| `STOP` | `1` | stop at the first finding; `0` keeps going and counts them |
| `LAG`, `JITTER` | none | each cycle's one-way delay and jitter in ms, picked at random in a range such as `50-250` (the emulator's `WCNET_LAG`/`WCNET_JITTER`) |
| `DROP` | none | lost messages, in % (a range too) |
| `THROTTLE` | none | slow the pages' CPU: `3` the gunners', `3:pilot`, `3:all` |
| `PAGE_ENV` | none | more emulator environment for every page, `K=V,K=V` |
| `BLACK_S` | `25` | seconds of a black picture that count as a finding |
| `FROZEN_S` | `150` | seconds of an unchanged picture that count as a finding |
| `FOLLOW_S` | `60` | (unused since the lag check: a gunner 3 jumps or more behind the pilot for 2 minutes) |
| `CYCLE_MIN` | `30` | minutes a cycle may take |
| `SEED` | the clock | the run's random seed (each cycle's seed is in the summary) |
| `PORT`, `LOBBY_PORT` | `8895`, `8896` | the page's and the lobby's ports |
| `PAGE_URL` | this tree's `web/dist` | another page to test |
| `OUT` | `/tmp/web-priv-crewsoak` | where everything is written |

Using another save: load it once by hand and note where your ship is on the base's screen (`PAD`). Then open the nav
map in flight and find a nav button whose nav point is a jump point (`NAV`).

## What it writes

- `OUT/REPORT.md`: the run at a glance, rewritten after every cycle and once a minute during one: its state, the
  tally, the settings and the build, the findings first (each with links to its pages' pictures and logs, and the
  game's own lines that matter), then a table of every cycle. If `OUT` is inside a folder named `reports`, that folder's
  `README.md` lists every run with its tally.

- `OUT/run.log`: the run as it went: each cycle's start, the jumps, findings and a tally.
- `OUT/summary.tsv`: a line a cycle: its result, the jumps made, minutes, seed, link settings, and a note.
- `OUT/cycle-NNN/`:
  - `PILOT.log`, `GUNNER1.log`, `GUNNER2.log`: each page's whole console: the emulator's log at level 2, the page's own
    lines.
  - `monitor.tsv`: every 5 s, for each page: the share of the picture that is not black, the frames a second in flight,
    and a hash of the picture.
  - `end-*.png` or `finding-*.png`: each page's picture at the end, and `*-pagelog.txt`, the page's log box.
  - `jNN-pressed-PILOT.png`, `jNN-nojump-PILOT.png`: the pilot's screen soon after each J and when a J has done nothing
    (the emulator's log then has a `soak: no jump` line: the jump drive, the ships within 20 km, the comm).
  - `FINDING.txt`: what was found.

## Results

| Result | Meaning |
|---|---|
| `ok` | all the jumps made |
| `ended` | the run's `HOURS` were up during the cycle |
| `aborted` | ships kept the autopilot from flying (two escapes failed), or hostile ships kept J from jumping for two minutes; not a bug, a new cycle starts |
| `died` | the pilot's ship was destroyed; a new cycle starts |
| `FINDING` | something worth a look (below) |
| `harness` | the rig's own trouble (a page that did not come up, the browser gone); after three in a row the browser is started anew |

What counts as a finding:

- **The game's own error**: `the game reports error 0404 (... from ...)`. The "from" paragraphs are the call chain; map
  them to code with `python3 scripts/wcexe.py -e priv-install/PRCD.EXE`.
- **The game asked for a reboot**: "Reboot requested", the program ended, or the emulator stopped.
- **A page problem**: a page error or crash.
- **A black picture** for `BLACK_S` seconds, or **a frozen picture** for `FROZEN_S` seconds.
- **A gunner landed** while the pilot flies.
- **A gunner left behind**: 3 jumps or more behind the pilot for 2 minutes (its jumps counted by its presence after
  each, as the pilot's game hears it).
- **A freeze**: the emulator's stall watcher saw no flight frame for 8 s in flight (`STALL` lines: where the CPU is,
  registers, code, each frame's arguments and locals, the stack). The soak's gunner lets go of its trigger when its
  frames stop: held through a jump, the game waits for the release on a dark picture.
- **The pilot stuck at a jump**: three tries at J came to nothing with no hostile ship near and no hit taken.
- **A cycle past `CYCLE_MIN` minutes.**

## Without a browser

The same aids run in the native rig, three emulators on one machine, which is faster to iterate on:

```
PLAYERS=3 SAVE=privsaves/GALAXY01.SAV OUT=/tmp/soak HOSTENV=WCPRIVHIRES=1 GUESTENV=WCPRIVHIRES=1 \
  HOSTX="59:n,61.5:!mouse=0.117:0.94,62:!button=0:1,62.3:!button=0:0,63.5:esc,65:!privsoakpilot=6:90:1:tough" \
  GUESTX="20:!privsoakgunner" scripts/privtests/crew.sh 900
```

Look in `/tmp/soak/{host,guest1,guest2}/run.err` for `soak:` lines.

## The aids (key script items)

- `!privsoakpilot=<jumps>:<most seconds of a wait>:<seed>[:tough][:to=<system id>]`: the pilot's loop. `to=` prefers
  the jump point to that system on the first leg. It logs `soak: ...` lines:
  - `A pressed`, `in the jump area`, `inside the jump point`, `J pressed`, `jump N of M made`, `all M jumps made`;
  - `ABORT ...` and `STUCK ...` when it gives up.
- `!privsoakgunner[=off]`: the gunner's bot. Every 5 s it logs `soak: turret N ...`: its target, how far off the
  sight is, the stick, the turret's angles, the volleys. It also logs each ship found and each one given up on.
- `!privdsdump=<name>`: the game's data segment to `WCNET_DUMP_DIR/<name>.ds`, for finding a byte by diffs.
