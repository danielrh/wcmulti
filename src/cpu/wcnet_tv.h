/*
 *  Terminal Velocity (Terminal Reality / 3D Realms, 1995): GAME.EXE, a 32-bit flat program bound with the DOS/4G
 *  extender.  docs/terminalvelocity.md.
 *
 *  TV.EXE (the launcher) loads the sound driver and runs GAME.EXE, whose extender loads the LE image into extended
 *  memory: once DOS has started GAME.EXE, the layer looks for the program now and then (tv_tick) by the bytes of its
 *  code (scripts/tvsig.py's windows, wcnet_tv_sig.h), the same windows giving every data address it uses (read out
 *  of the code's own operands, as the loader relocated them): the shareware's build and any other whose code is the
 *  same but for where things are.  Found, it is watched at a few places through wc_net_watch32 (as TIE Fighter is);
 *  nothing of the Wing Commander layer applies to it (DS stays 0, g_game GAME_NONE, g_session NULL).
 */
#ifndef WCNET_TV_H_
#define WCNET_TV_H_

#include <string>
#include <vector>
#include "dosbox.h"

namespace wc {

// DOS loaded a program (its name without the path, upper case) for the process psp.
void tv_program_loaded(const char *name, Bit16u psp);

// The periodic tick (every 999 instructions): the search for the program while it is awaited, the session's.
void tv_tick();

// A watched EIP's low word came up (the dispatcher, for any 32-bit program): ours, if it is one of our places.
void tv_check_hooks(Bit32u eip);

// The program is in memory, and where (linear addresses).
bool tv_found();

// The page's Low detail (Shadows 486, Debris Off; off: Shadows Pentium, Debris Normal), written at the next frame's top.
void tv_set_low_detail(bool on);

// The next weapon with ammunition, chosen at the next frame (the page's split screen: the right pilot's R key).
void tv_next_weapon();

// The flight's facts (all 0 / false while not found).  Positions and angles are the game's: 32-bit world units,
// angles 16-bit (0x10000 a turn) kept in 32-bit words.
bool tv_in_flight();            // a level is being flown (frames seen within the last half second)
struct TvShip {
    Bit32s pos[3];              // x, y, z
    Bit32s ang[3];              // the three angles
    Bit32s vel[3];              // per second (16.16 seconds: the game's frame time)
    Bit32s spin[3];             // the angles' rates
    Bit32s shield;              // 0x10000 full
    Bit32s fuel;                // the afterburner's
};
bool tv_player(TvShip *out);
int tv_level();                 // the campaign's level index (-1: none)
int tv_space();                 // where in it: 0 outdoors, 1 + n in tunnel n
std::string tv_level_name();    // its file's name ("" none)
Bit32u tv_frames();             // frames of the level loop so far

// The level's objects (0xB4 bytes each, placed at its load, the same on every machine flying the level).
enum { kTvObjSize = 0xB4, kTvTypeSize = 0x244, kTvMaxObjects = 4096 };
int tv_object_count();
Bit32u tv_object_addr(int i);   // linear (0: none)
int tv_object_class(int i);     // its type's class (7 a craft, 9 an installation, 10 a ground vehicle, 33 a tree...)
std::string tv_object_name(int i);
Bit32u tv_object_type_addr(int i);   // its type's record (linear)

// The game's memory, by linear address (fault-free reads; 0 for a page not there).
Bit32u tv_r32(Bit32u lin);
void tv_w32(Bit32u lin, Bit32u v);

// A call into the program (its functions take their arguments on the stack, the caller cleaning up): made at the
// next safe place (the level loop's frame top or the remote-ship place, `where`), `args` pushed last first; with
// `scratch` (dwords) copied below the stack first, an argument TV_SCRATCH is its address.  `done` gets EAX.
enum { TV_AT_FRAME = 0, TV_AT_DRAW = 1 };
const Bit32u TV_SCRATCH = 0xFFFFFFF0u;
typedef void (*TvCallDone)(int tag, Bit32u eax);
void tv_queue_call(int where, Bit32u fn, const std::vector<Bit32u> &args, const std::vector<Bit32u> &scratch, TvCallDone done, int tag);
bool tv_in_call();              // one of ours is under way (its effects are not the player's)
enum TvFn { TV_FN_FIRE = 0, TV_FN_DRAW_MODEL = 1, TV_FN_HIT = 2, TV_FN_LOAD_MODEL = 3, TV_FN_DESTROY = 4, TV_FN_POD_LOOKUP = 5, TV_FN_MESSAGE = 6,
            TV_FN_TUNNEL_ENTER = 7, TV_FN_POD_LENGTH = 8 };
Bit32u tv_fn(TvFn f);           // the function's linear address (0: none)
Bit32u tv_data(int dataId);     // a tvsig::D_* address (0: none)

// Split screen (wcnet_tv_split.cpp, WCTVSPLIT=1): two pilots at this machine.
int tv_narrow_view();          // the narrow view (WCTVNARROW=1) in force: first column * 1000 + last, else 0
bool tv_split_on();
void tv_split_frame();          // at a frame's top
void tv_split_places(std::vector<Bit32u> &out);   // more places to watch (linear), once the program is found
bool tv_split_hook(Bit32u eip);  // one of them reached (true: nothing more to do there)
int tv_split_live();            // whose frame this is: 0 pilot 1, 1 pilot 2 (-1: no split)
void tv_split_key(int scan, bool down);
void tv_split_draw();
bool tv_split_ship(int pilot, TvShip *out);   // split screen: pilot 0's or 1's ship, whoever's frame this is
void tv_split_level();          // a level about to be flown
void tv_split_kill(int pilot);
void tv_split_fuel(int n);      // (a rig's: !tvsplitfuel=<n>)  // (a rig's: !tvsplitdie=<1|2>)
bool tv_split_key_filter(int kbdKey, bool pressed);
void tv_split_key_scan(int scan, bool pressed);
bool tv_split_mouse_button(int button, bool pressed);   // the mouse's buttons: true when ours (pilot 2's middle)
bool tv_split_mouse_motion(float xrel, float yrel);     // its motion: true when ours (a middle drag)    // the real keyboard's key (pilot 1's)   // a key of the keyboard: true when it was a pilot's of ours
bool tv_split_update(int obj);   // an object's update about to be made: true to skip it (the other pilot's frame flies it)           // at the remote ships' place: the other pilot's ship   // pilot 2's keys (the game's scan codes)

// Key-script aids (wcnet_hooks.cpp): "!tv..." items; true when the item was one of ours.
bool tv_script_item(const std::string &item, double t);

// The pixels drawn natively (wcnet_tv_span.cpp): the twins of the game's span routines and its cockpit copy checked
// against its code (codeDelta: linear - image for the code); at the polygon filler's call of a span routine (true:
// drawn, the call to be stepped over); at the cockpit copy's entry (its place; true: made, returned from); the check
// mode's return to the game's code after its own (WCNET_TV_SPANS=check: true if it was the one awaited).
void tv_span_reset();
void tv_span_map_arm(const std::string &name);  // !tvspanmap=<name>: the next frame's pixels by the twin that drew them
void tv_span_map_frame();                         // (at each frame's top)
bool tv_span_setup(Bit32u codeDelta, Bit32u codeLo, Bit32u codeHi);
bool tv_span_checking();
bool tv_span_call();
int tv_native_entry_places(Bit32u out[3]);     // the cockpit copy, the height lookup, the polygon filler (0: none)
bool tv_native_entry();
bool tv_span_returned(Bit32u eip);
Bit32u tv_span_spare();

// The places made in the core itself (no wait on anything, unlike the other hooks): the span calls, the cockpit
// copy, the frame cap's idle.  true: one of them (handled).  The browser's hook exit takes these first.
bool tv_fast_hook(Bit32u eip);

// The session (wcnet_tv_session.cpp).
void tv_session_tick();
void tv_session_frame();                            // the level loop's frame top
void tv_session_draw();                             // the remote-ship place: the others' ships into the draw list
bool tv_session_puppet(int obj);                    // an object another machine flies (its update skipped here)
void tv_session_fired(const Bit32u posmat[16], Bit32u weapon, Bit32u damage, Bit32u owner, Bit32u kind);  // a shot made here
                                                    // (owner 0 the player's; else an enemy's, of a craft flown here)
bool tv_session_hit(int obj, Bit32s damage, Bit32u projectile);   // a hit on an object about to be applied: true, apply it
void tv_session_updated(int obj);                   // an object's update made here this frame (not a puppet)
bool tv_session_spawn_begin(int spawner);           // a launcher about to make an object: true, let it (ours to make)
void tv_session_spawn_end();                        // a launcher's update's end: the object it made, told
bool tv_session_reinforce_begin();                  // the level's reinforcements about to put a craft near us: true, let it
int tv_session_reinforce_pilots();                  // the pilots our game reinforces for (1 alone; 0: another's game does)
bool tv_session_hard();                             // the room's Hard (WCTVHARD): as many reinforcements as for so many pilots
int tv_session_group_hostiles(int ours);            // the hostiles awake near any pilot of the group, `ours` the game's count about ours
void tv_session_level(int index, const std::string &name);  // a level about to be flown
// The campaign's call of a level: true, held (made again later); *index may be changed (the host's level).
bool tv_registered();           // the registered game's program (its campaign loop's shape), not the shareware's
bool tv_level_listed(const std::string &name);     // a level file among the campaign's table's now
bool tv_session_level_call(int *index);
void tv_session_level_end();                       // the campaign's level over (done, a death, a quit)
void tv_session_shutdown();
bool tv_session_active();
void tv_session_chat(const std::string &text);       // a line typed at the 0 key's prompt, to the room
bool tv_session_partner(TvShip *out);              // the nearest other pilot flying our level, carried on to now
// The other pilots marked on our picture (the emulator's overlay, sdlmain.cpp): where each is, in shares of the picture
// (on screen: a bracket of that size round the ship; off it, an arrow at the edge pointing its way), its callsign and
// distance.  Made at each frame of ours in the cockpit's view.
struct TvMarker { bool on; double x, y, size; bool onScreen; char label[48]; };
enum { kTvMarkers = 4 };
const TvMarker *tv_markers();

// The rigs' pilot (wcnet_tv_pilot.cpp): key-script items !tvfly= !tvfire= !tvburn=, run at the frame's top.
void tv_pilot_frame();
bool tv_pilot_item(const std::string &item, double t);

}  // namespace wc

#endif
