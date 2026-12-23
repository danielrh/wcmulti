/*
 *  Public interface of the Wing Commander multiplayer layer.
 *
 *  The implementation lives in src/cpu/wcnet_*.cpp:
 *    wcnet_game       which executable is running, and its address tables
 *    wcnet_memory     data-segment map and typed accessors
 *    wcnet_code       code addresses (stubs, overlays, hook points)
 *    wcnet_vm         running game code (interception, trampoline)
 *    wcnet_transport  TCP framing and per-category message queues
 *    wcnet_entities   network id <-> local slot mapping
 *    wcnet_events     interception and replay of game events
 *    wcnet_session    server/client sessions and the per-frame exchange
 *    wcnet_hooks      the per-instruction dispatcher
 */
#ifndef WC_NET_H_
#define WC_NET_H_

#include <string>
#include "dosbox.h"
#include "net_config.h"

// The hooks watch every instruction the CPU cores run, and nearly every one
// is none of their business: the cores make this test in line and only call
// out for an instruction at a watched address, and once in a thousand for
// the periodic work (wc_net_countdown; 0 forces the call for the next one).
// A call per instruction costs the browser build about a seventh of its
// speed, more than anything else the hooks do.
extern bool wc_net_watch[0x10000];
extern bool wc_net_watch32[0x10000];   // the same for a 32-bit program's EIPs, by their low word (wcnet_tie.h)
// A watched IP's one code segment where the game gave it (wc::watch_at), 0 = any: other segments' code passing the
// same offset is sent on at once (in the browser before the trip out of the core, which is the cost).
extern Bit16u wc_net_watch_cs[0x10000];
// A 32-bit program's places themselves, when its layer gives them (wc_net_exact32_n > 0: a set of 1024, the hash
// below, empty slots 0): an address that only shares a place's low word is passed over here, in the core.  Privateer
// 2's flight ran 30,000 such addresses a second, each a trip out of the core in the browser (wcnet_p2.cpp).
extern Bit32u wc_net_exact32[1024];
extern int wc_net_exact32_n;
static inline bool wc_net_watch32_hit(Bit32u ip) {
    if (!wc_net_watch32[ip & 0xffff]) return false;
    if (!wc_net_exact32_n) return true;
    for (Bit32u h = (ip * 2654435761u) >> 22;; h = (h + 1) & 1023) {
        const Bit32u v = wc_net_exact32[h];
        if (v == ip) return true;
        if (!v) return false;
    }
}
extern Bit32s wc_net_countdown;
void wc_net_check_cpu_hooks();
#if defined(EMSCRIPTEN) && defined(EM_ASYNCIFY)
// In the browser the hooks run outside the CPU core: a hit makes the core
// return a callback number (wc_net_hook_exit) to the main loop, which runs
// the hooks from there (Normal_Loop -> CallBack_Handlers) and then comes back
// to the same instruction.  The hooks may wait for the network, which in the
// browser means unwinding the stack (Asyncify); with no hook ever on the
// core's stack the core itself needs no instrumentation, and
// -sASYNCIFY_REMOVE (src/Makefile.am, asyncify-remove.json) leaves it out:
// the emulator runs half again as fast.  The returned value: 0 go on with
// the instruction, else the callback for the core to return (it puts the
// cycle back and fills the flags first).
Bitu wc_net_hook_exit(Bit32u ip);
static inline Bitu wc_net_cpu_hook(Bit32u ip) {
    if (GCC_UNLIKELY(--wc_net_countdown < 0) || (ip < 0x10000 ? GCC_UNLIKELY(wc_net_watch[ip]) : GCC_UNLIKELY(wc_net_watch32_hit(ip)))) {
        return wc_net_hook_exit(ip);
    }
    return 0;
}
#else
// Natively the hooks are called in place (no Asyncify to spare the core).
static inline Bitu wc_net_cpu_hook(Bit32u ip) {
    if (GCC_UNLIKELY(--wc_net_countdown < 0) || (ip < 0x10000 ? GCC_UNLIKELY(wc_net_watch[ip]) : GCC_UNLIKELY(wc_net_watch32_hit(ip)))) {
        wc_net_check_cpu_hooks();
    }
    return 0;
}
#endif

// Called by DOS when it makes the Z: drive's programs: the layer's own (DOOMNET.COM, wcnet_doom.cpp).
void wc_net_dos_programs();

// Called by DOS when it has loaded a program (its path, the first paragraph
// of the image, its PSP) and when a process ends: the hooks only apply to
// the executables they know, wherever DOS put them.
void wc_net_program_loaded(const char *path, Bit16u loadSeg, Bit16u psp);
void wc_net_program_ended(Bit16u psp);

// Start a server (WCHOST unset) or connect to one (WCHOST set); with WCROOM
// set, meet the others in a lobbylink room instead.  See NetConfig.
bool init_network();
void uninit_network();

// GUI queries (src/gui/sdlmain.cpp) and the WCNET command.
bool is_wc_connected();
// "server", "client" or "" when not connected.
const char *wc_net_role();
// Something worth telling the player about the connection, or "".
const char *wc_net_status_note();
bool in_space();
// Chat lines and notices go on the emulator's overlay: outside flight, and in
// flight when the game has no comms display the hooks can write to (WC2).
bool wc_net_overlay_chat();
// What a wait of the link's is for ("Waiting for GUEST to launch..."), across the middle of the picture while it
// lasts; "" none.
const char *wc_net_wait_note();
// Test aid (sdlmain.cpp): the picture as last shown, as a PPM; false when there is none to write.
bool GFX_DumpLastFrame(const char *path);
void GFX_RedrawOverlay(void);  // (include/video.h)
extern bool within_briefed_mission;
void wcnetSendChatMessage(const std::string &msg);
// Asteroid and mine fields: 1 on (the default), 0 off (WCROCKS=0), 2 soft
// (WCROCKS=soft: a rock that hits a player's own ship does a small fraction
// of the game's damage, so one collision is survivable).  The host's choice
// goes to every player; "/rocks on", "/rocks soft" and "/rocks off" in the
// comms prompt do the same.
// Called by the keyboard before a key reaches the game: true takes the key
// (a drone's copilot keys go to the server instead; wcnet_hooks.cpp).
bool wc_net_key_filter(int kbdKey, bool pressed);
// A key the keyboard sends the machine (its scan code, past the filter above): Terminal Velocity's split screen
// tells the real keyboard's keys from the game's own writes to its key table.
void wc_net_key_scan(int scan, bool pressed);
// The host mouse's motion taken from the game (TIE Fighter's pointer mode: wcnet_tie_controls.cpp), and the pointer
// the overlay draws for it (-1..1 from the middle of the picture).
bool wc_net_mouse_divert(float xrel, float yrel);
// A mouse button press or release: true when the layer takes it from the game (TIE Fighter's guest launch held).
bool wc_net_mouse_button(int button, bool pressed);
// The mouse's wheel (up > 0): true when the layer takes it (Armada's strategy map: wcnet_armada_hires.cpp).
bool wc_net_mouse_wheel(int dy);
bool wc_net_steer_marker(double *x, double *y);
// A game's own pointer to redraw white (Privateer's options screen draws it nearly black): a 16 x 16 box of its
// 320 x 200 picture from x0, y0, a bit a pixel (bit 15 the leftmost).
bool wc_net_pointer_pixels(int *x0, int *y0, Bit16u rows[16]);
// A drone riding behind the leader: its dashboard, from that line of the
// game's 200 down, is to go dark (src/gui/sdlmain.cpp).
bool wc_net_cockpit_dim(int *dashboardTop);
// True while the comm display shows a line from the leader's ship on a
// wingman's machine; vduOrigin: the left and top of that display's picture.
bool wc_net_helmet_name(int *vduOrigin);
void wc_net_set_rocks(int mode);
int wc_net_rocks();
// Collisions between the humans' ships (WingBumps in wcnet_events.h: 1 harmless, 0 the game's).
void wc_net_set_wing_bumps(int mode);
int wc_net_wing_bumps();
// The exchange mode (ExchangeMode in wcnet_session.h): the setting, 0 auto
// (the default: the host's game decides from the link it measures), 1 low
// latency, 2 high latency (WCNET_MODE=auto|low|high; the host's lobby option;
// "/latency auto", "/latency low", "/latency high" in the comms prompt), the
// mode in force, and the round trip to the other side in ms (-1: unknown).
void wc_net_set_mode(int setting);
int wc_net_mode_setting();
int wc_net_mode();
double wc_net_rtt_ms();

#endif
