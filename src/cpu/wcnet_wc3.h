/*
 *  Wing Commander III: Heart of the Tiger (Origin, 1994): WC3.EXE, a 32-bit flat program (MetaWare High C/C++)
 *  loaded by Origin's own DPMI loader over JEMM, with paging on.  docs/wc3.md.
 *
 *  The program's segment (CS and DS share a base, 0x01000008 in DOSBox with memsize 32) holds the Phar Lap "P3"
 *  image from offset 0x1000 (unpacked by the loader: the file's image is packed): an EIP and a data address are
 *  segment offsets, the same on every run (heap objects above the image's BSS).  The layer looks for the program now and then (wc3_tick)
 *  by the image's first bytes at CS:1000 and a string of its; found, it is watched at a few EIPs.  Nothing of the
 *  Wing Commander 1/2 layer applies to it (DS stays 0, g_game GAME_NONE, g_session NULL).
 */
#ifndef WCNET_WC3_H_
#define WCNET_WC3_H_

#include <string>
#include <vector>
#include "dosbox.h"

namespace wc {

// The periodic tick (every 999 instructions): the search for the program, its session's tick.
void wc3_tick();

// A watched EIP came up (the dispatcher, for a 32-bit program's EIPs): ours, if it is one of our places.
void wc3_check_hooks(Bit32u eip);

// The program is in memory: its segment's base (linear).
bool wc3_found();
Bit32u wc3_base();

// The game's memory by segment offset (fault-free: 0 for a page not there).
Bit8u wc3_r8(Bit32u off);
Bit16u wc3_r16(Bit32u off);
Bit32u wc3_r32(Bit32u off);
void wc3_w8(Bit32u off, Bit8u v);
void wc3_w16(Bit32u off, Bit16u v);
void wc3_w32(Bit32u off, Bit32u v);

// A call of the game's function (MetaWare: arguments on the stack) at the next hook place where calls are made; done
// is told the function's EAX.  At most 32 waiting.
void wc3_queue_call(Bit32u fn, int nargs, const Bit32u *args, bool (*before)(int tag), void (*done)(int tag, Bit32u eax), int tag);
// ... made at that hook place instead (a flight's: kAtAfterMove)
void wc3_queue_call_at(Bit32u place, Bit32u fn, int nargs, const Bit32u *args, bool (*before)(int tag), void (*done)(int tag, Bit32u eax), int tag);
bool wc3_in_call();

// The gameflow (the Victory's rooms and the scripts behind them).
enum {
    kWc3RoomHangar = 7, kWc3RoomWingman = 9, kWc3RoomFlightControl = 16,    // rooms' ids (their code's first words)
    kWc3GumpBriefing = 4, kWc3GumpFlightDeck = 19,                          // Flight Control's hotspots
};
int wc3_room();                     // the room the gameflow last entered (-1 none yet)
bool wc3_room_idle();
bool wc3_follow_all();              // (WC4) every click of the host's in a room followed, the guests' own swallowed               // the gameflow idle in that room (its frames running, no scene or movie)
int wc3_gameflow_act();
int wc3_gameflow_scene();
bool wc3_in_flight();
void wc3_set_gump_register(int gump);
// a gump's code run as a click would run it (in the room's frame: wc3_queue_call's way); before may decline
void wc3_run_gump_code(Bit32u index, bool (*before)(int tag), void (*done)(int tag, Bit32u eax), int tag);
void wc3_go_flight_control();       // (idle in a room) the gameflow leaves it for Flight Control

// Flight.  A ship as the game has it: position (32-bit units, 240 a second at 1 kps; y forward, z up at rest),
// orientation 3 x 3 8.8 fixed (rows right, forward, up), speed 24.8 kps.
struct Wc3Ship {
    Bit32s pos[3];
    Bit32s mat[9];
    Bit32s speed;
    bool launched;              // (ours: moved since the flight began)
};
bool wc3_flying();                  // space objects updated within the last half second
Bit32u wc3_flight_frames();         // our ship's updates since the flight began
bool wc3_local_ship(Wc3Ship *out);  // our own (false: not flying)
// The other pilots, by seat (the host 0): each one's ship here is the mission's wingman's for the first of them and a
// ship made for it (the game's own maker, its type as its pilot flies it) for the others, or for all of them in a
// mission without a wingman.
enum { kWc3Seats = 4 };
bool wc3_pilot_ship(int seat, Wc3Ship *out);   // that pilot's ship as it is here (false: none yet)
void wc3_set_pilot(int seat, const Wc3Ship &in, const std::string &type, double sentAt);   // its latest report (`type`
                                    // its ship's; `sentAt` the sender's clock then, its emulated ms)
void wc3_pilots_reset();            // (out of the flight: the reports forgotten)
std::string wc3_local_type();       // our ship's type ("HELLCATP": the maker's name, the cockpit's P)
// Another machine's gun fired: fired here too.  `shooter` "@<seat>": that pilot's (its ship here; `pose` where it was
// when it fired), else the host's AI ship of that id ("name#ordinal").
void wc3_remote_shot(const std::string &shooter, const std::string &gun, const Bit32s at[3], const Wc3Ship *pose);
// (the host's) the AI's ships now, at most cap
struct Wc3AiShip { std::string name; int ordinal; Wc3Ship s; };
int wc3_ai_ships(std::vector<Wc3AiShip> &out, int cap);
// Another's AI ship as its owner reports it; one its owner told dead (docs/wc3.md 5.7).
void wc3_remote_ship(const std::string &name, int ordinal, const Wc3Ship &s, double sentAt);
void wc3_remote_dead(const std::string &name, int ordinal);
// Owners: (the host's) a guest's claim (its target's id); the owners' map as the host has it (guest-owned ids only),
// taken by a guest; our own target's id ("" none, or not an AI's ship).
void wc3_set_claim(int seat, const std::string &id);
void wc3_get_owners(std::vector<std::pair<std::string, int> > &out);
void wc3_set_owners(const std::vector<std::pair<std::string, int> > &owners);
std::string wc3_target_id();
void wc3_pilot_dead(int seat);      // that pilot's ship blown up: ours of it too
bool wc3_local_dead();              // our ship blown up
void wc3_kill_self();               // our ship blown up the game's way (another pilot died: everybody replays)
bool wc3_death_replays();           // (the game's death box takes R: WC3)
bool wc3_replay_click(double *fx, double *fy);  // (WC4) the game's Replay a click there once the flight is over
int wc3_flight_status();            // 1 flying, 2 landed, others ended
void wc3_land();                    // our flight ended as landed (the host's ended)
void wc3_allow_autopilot();         // (a guest's) the host engaged it: ours let through
void wc3_shot_counts(unsigned *sent, unsigned *made);
// The joystick (a built-in pad): the hooks give the game its readings; web/gamefiles.js WC3_JOY0 calibrates them (the
// same numbers: 40 to 360, the centre 200, 16 steps of 10 a side, no band of the game's).
enum { kWc3JoyCentre = 200, kWc3JoyStep = 10, kWc3JoySteps = 16 };
// (JOY0.DAT's 16 dwords: x, y lowest; centre; highest; the steps a side; each step, x above, x below, y above, y below;
// the band's top x, y; its bottom x, y)
const Bit32s kWc3JoyCalibration[16] = { 40, 40, 200, 200, 360, 360, 16, 16, 10, 10, 10, 10, 201, 201, 199, 199 };
Bit32u wc3_joy_reading(float v);
// another machine's missile: launched from that ship's hardpoint of it (`shooter` as for shots), at `target` ("" none,
// "@<seat>" that pilot's ship, else a ship's id)
// (`seat`/`serial` its id, `authority` the seat whose game decides it: docs/wc3.md 5.3.2)
void wc3_remote_missile(const std::string &shooter, const std::string &type, int kind, int hardpoint, const std::string &target, const Wc3Ship *pose,
                        int seat, Bit32u serial, int authority);
// The shared missiles ours to decide, where they are now (at most cap); another's report of one of its own; one gone.
struct Wc3MissileState { int seat; Bit32u serial; Bit32s pos[3]; Bit32s mat[9]; };
int wc3_missile_states(std::vector<Wc3MissileState> &out, int cap);
void wc3_missile_state(const Wc3MissileState &st);
void wc3_missile_gone(int seat, Bit32u serial);
void wc3_missile_counts(unsigned *sent, unsigned *made);

// The campaign: the story flags' fingerprint; the host's game saved in slot 99 (done: the save's and the index's bytes,
// read from C:); a guest's game loading the host's (the files written to C:, load(99) at the room's frame).
Bit32u wc3_flags_hash();
void wc3_save_campaign(void (*done)(bool ok, const std::string &save, const std::string &index));
bool wc3_load_campaign(const std::string &save, const std::string &index);

// The session's (wcnet_wc3_session.cpp).
void wc3_session_tick();
void wc3_session_shutdown();
bool wc3_session_active();          // in a room with somebody
bool wc3_session_host();
int wc3_session_self();             // our seat (-1: none yet)
bool wc3_session_has_seat(int seat);    // another pilot in that seat now
bool wc3_cheat();                   // (a test aid) a callsign with CHEAT in it: our ship takes no damage
// A click ran a gump's code in a room: told to the guests (the host's) or swallowed (true: a guest's own)
bool wc3_session_gump(int room, int gump, Bit32u index);
// A scene's choice made here (WC4): the host's sent; a guest's replaced by the host's (true: not come yet, wait)
bool wc3_session_choice(int *value);
// a gun fired: ours (`shooter` "") or the host's AI's
void wc3_session_shot(const std::string &shooter, int ordinal, const std::string &gun, const Bit32s at[3], const Wc3Ship *pose);
// a missile launched: ours (`shooter` "") or the host's AI's
void wc3_session_missile(const std::string &shooter, int ordinal, const std::string &type, int kind, int hardpoint, const std::string &target, const Wc3Ship *pose,
                         Bit32u serial, int authority);
void wc3_session_missile_gone(int seat, Bit32u serial);    // (a missile ours to decide is gone)
void wc3_session_dead(const std::string &name, int ordinal);       // an AI ship we own began to die
void wc3_session_chat(const std::string &text);                     // a line typed at the 0 key's prompt, to the room
void wc3_session_event(int kind, int status);                       // 1 autopilot, 2 the flight ended
void wc3_session_notice_autopilot();                                // (a guest's own autopilot held)
void wc3_session_autopilot_made();                                  // (a guest's) ours made after the host's

// Research aids: every instruction comes here while one is on (a write watch, the EIP profile).
bool wc3_tracing();
void wc3_trace_step();

// The key script's items of ours ("!w3..."): true when taken.
bool wc3_script_item(const std::string &item, double t);

}  // namespace wc

#endif
