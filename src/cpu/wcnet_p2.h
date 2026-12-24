/*
 *  Privateer 2: The Darkening (Origin / EA, 1996): DARK.EXE, a 32-bit flat program (Watcom C, register calls) run
 *  under DOS4GW.EXE.  docs/privateer2.md.
 *
 *  A module of its own, as Terminal Velocity's and Raptor's are: once DOS has started DARK.EXE the program is looked
 *  for in memory by a window of its code; the code object's and the data object's places (linear - image) are read
 *  off it, and every address below is the LE image's (scripts/tvexe.py DARK.EXE), moved by them.  One build is
 *  known: 17.0e ("Buffalo Wings", Jan 31 1997), GOG's.
 */
#ifndef WCNET_P2_H_
#define WCNET_P2_H_

#include <string>
#include <vector>
#include "dosbox.h"

namespace wc {

// The dispatcher's (wcnet_game.cpp, wcnet_hooks.cpp).
void p2_program_loaded(const char *name, Bit16u psp);      // DOS loaded a program (its name, upper case)
void p2_tick();                                             // every ~1000 instructions
void p2_check_hooks(Bit32u eip);                            // a watched EIP's low word came up
bool p2_found();
bool p2_script_item(const std::string &item, double t);     // key-script aids: !p2...

// The game, for the session (wcnet_p2_session.cpp).
struct P2Local {
    bool flying;                // the flight's frames going
    int nav;                    // the nav point our ship is at
    int type;                   // its type
    Bit32u flight;              // our flights so far
    float pos[3], mat[9];       // its 3D node's
};
bool p2_local(P2Local *out);
enum { kP2Seats = 8 };
// A ship as the pilots tell each other: its registration (12 characters: its name on every machine), what it is,
// where it is.
struct P2Obj {
    std::string reg;
    int type, pilot, clan, kind;
    bool self;                  // the teller's own ship
    bool traffic;               // made by the teller's game's traffic
    float pos[3], mat[9];       // its 3D node's: the place counted from its machine's origin
    int origin[3];              // ... that origin (the game re-centres on its player: a place is 16 * origin + pos)
    Bit16u hull[8];             // its shields and armour (the object's words at +0xF6)
    bool dying;                 // destroyed: its end running
};
struct P2KillEv {               // a ship of ours destroyed by seat's hit
    int seat, type;
};
void p2_take_kills(std::vector<P2KillEv> &out);
// A hit of ours destroyed a ship on its own machine: the kill ours (the type's bounty, our count of kills).
void p2_kill_credit(int type);
struct P2ShotEv {               // a gun fired: the ship, the bolt's type, the gun's place on the ship
    std::string reg;
    int type;
    float off[3];
};
struct P2HitEv {                // a bolt of a real ship of ours struck a ship of seat's
    int seat;
    std::string target, shooter;
    int damage, side;
};
// The guns our game's real ships fired, and the hits of their bolts on the others' ships, since last asked.
void p2_take_shots(std::vector<P2ShotEv> &out);
void p2_take_hits(std::vector<P2HitEv> &out);
// Another machine's ship fired (a bolt made here from our copy of it: seen, hurting nothing); another machine's bolt
// struck a real ship of ours (the damage taken by the game's own routine).
void p2_fire(int seat, const P2ShotEv &shot);
void p2_hit(int seat, const std::string &target, const std::string &shooter, int damage, int side);
// Our game's real ships (ours first): what we tell.
void p2_own_objects(std::vector<P2Obj> &out);
// A pilot's ships in our flight, asked for again and again while they should be here (every tick): each made by the
// game's own maker when first wanted, held out of its strategies, put where it is said to be each frame; not asked for
// for most of a second, taken out.
void p2_show(int seat, const std::vector<P2Obj> &objs);
// Our nav's traffic: our game's (on) or another pilot's (off: our game makes none, and what it made is taken out).
void p2_set_traffic(bool on);
// The nav's traffic ours now: the traffic's ships shown here (that pilot's; -1: anybody's) become our game's own (how many).
int p2_adopt(int seat);

// The session's.
// The game's pilots: as shipped (they fly through their target) or breaking off (the default).  The page's own choice
// (WCP2RAM=classic) alone; in a room the lowest seat's, told by the session.
// The Kilrathi ships' archives on drive C (KILGEO.IFF, KILTEX.IFF), made from the game's own if they are not there
// (wcnet_p2_ships.cpp).  True: both are there.
bool p2_ships_files();
// The Kilrathi jobs' mission file on drive C (KILJOBS.IFF: the booths' 101st and 102nd jobs).  True: it is there.
bool p2_jobs_file();
// A ship's seventeen pictures for the dealer (224 x 174 each: 0 clear, else 0xFF000000 | rgb), drawn from the game's files
bool p2_ship_pictures(const char *file, float size, std::vector<Bit32u> &out);   // size: pixels from the middle to the farthest point
// A convoy passing, left alone: a red mark at the radar's rim, its way from us (shares of the picture); flashing.
bool p2_radar_mark(double *x, double *y);
// The cockpits (wcnet_p2_cockpit.cpp): RetroVega's, drawn by the emulator over the flight's picture.  The view: true
// in a flight seen from the pilot's seat with the cockpits on; the ship = the dealer's row (18, 19 the new ships).
// The stick: -1, 0, 1 each way (x right, y back); the throttle 0..1; the lamps' states.
// (speed: of the ship's top speed; over 1 the afterburner)
struct P2CockpitState { int ship, stickX, stickY; float throttle, damage, speed; bool lock, warn, warnNew, target, burner; };
// The radar's contacts as Wing Commander's scope has them: dead ahead its middle, dead astern its rim (x right, y up,
// within the unit circle); kind 0 a ship, 1 an enemy, 2 another pilot, 3 a station or jump point, 4 a missile,
// 5 a convoy passing far off (flashing); target: the one chosen.
struct P2Contact { float x, y; unsigned char kind, target; };
int p2_cockpit_contacts(P2Contact *out, int max);
bool p2_cockpit_view(P2CockpitState *st);
double p2_cockpit_ms();
bool p2_fly_key(int kbdKey, bool pressed);   // (the arrows, the space bar: the ship flown by the keys; true: not the game's)
void p2_cockpit_flip();         // (the ` key)
void p2_cockpit_read(bool held);  // (the V key held: the large screens' pictures at the game's own size, to be read)
bool p2_cockpit_draw(Bit8u *pixels, int pitch, int w, int h, int step, int ri, int gi, int bi);
bool p2_cockpit_radar(double *x, double *y);
bool p2_unzlib(const Bit8u *in, size_t n, std::vector<Bit8u> &out, size_t limit);
bool p2_own_classic();
void p2_set_classic(bool classic);
void p2_session_tick();
void p2_session_shutdown();
int p2_session_follow_nav();     // (the rigs': the nav the first other pilot flies at, -1 none)
bool p2_session_active();       // in a room with somebody

}  // namespace wc

#endif
