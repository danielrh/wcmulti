/*
 *  Wing Commander Academy (WCA.EXE) in the multiplayer layer: what is not
 *  Wing Commander II's.  docs/academy.md.
 *
 *  Academy has no campaign.  A flight is one nav point of a mission built at
 *  the simulator's console, or one wave of the Gauntlet: the game's mission
 *  compiler (seg021:000F) makes the flight's records -- two nav points,
 *  twelve mission ships, the player's wing -- from the console's nav point
 *  file or the wave's table, with the C library's random numbers, and the
 *  flight loop flies them.  The host's records go to the guests with the
 *  briefing, taken at the compiler's end (code::missionStartingDirect), and
 *  a guest's game flies by them instead of its own.
 */
#ifndef WCNET_ACADEMY_H_
#define WCNET_ACADEMY_H_

#include <string>

namespace wc {

// The flight the host's game has just compiled, as bytes for the briefing;
// empty when the running game is not Academy.
std::string academy_read_flight();
// A guest: the host's flight written over our own.  False (and nothing
// written) when the bytes are not a flight of this build's.
bool academy_write_flight(const std::string &flight);
// The flight last taken from the host, written again: a guest that met the
// host at its console (before its own compiler ran) puts the host's records
// over its own at the compiler's end.
bool academy_rewrite_flight();
// How many flights were taken from the host so far, and whether the last was
// a wave of the Gauntlet.
unsigned academy_flights_taken();
bool academy_last_flight_gauntlet();
// The gunner's seat (the user, 2026-12-22: "For the broadsword and Sabre gauntlet it would be nice for the second
// player to be in the turret", "Any broadsword and Sabre mission should have the turret rule", "May as well also
// include the crossbow with turret gunner as ally", "Can we hook it into the wingman.  Selection menu.  That one of
// the wingman choices does the turret thing", "Maybe one of the academy only wingmen").  LightSpeed, the wingman
// only Academy has, chosen at the host's console with a ship that has turrets (Broadsword, Sabre, Crossbow) is the
// gunner: the guests man the host's turrets, and LightSpeed's own ship does not fly.
bool academy_gunner_chosen();
// The host, at its compiler's end, flying with others: the flight's wingman is taken out of its records when
// LightSpeed is the gunner.  True when it did.
bool academy_gunner_flight();
// A guest that followed the host into the Gauntlet from its console: its game starts at level 1 wave 1 and would
// announce that; the host's level and wave, from the flight that came at the console, are put there before the
// first wave is read (code::academyWave), once.
void academy_follow_gauntlet();
void academy_take_host_wave();
// One line for the log: the flight's kind, nav point or wave, ships.  The
// kind is the running game's (-1), or as given (1 the Gauntlet, 0 a built
// mission: a guest's own word for it can differ from the records it took).
std::string academy_flight_line(int gauntlet = -1);

}  // namespace wc

#endif
