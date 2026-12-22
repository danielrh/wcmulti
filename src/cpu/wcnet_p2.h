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
#include "dosbox.h"

namespace wc {

// The dispatcher's (wcnet_game.cpp, wcnet_hooks.cpp).
void p2_program_loaded(const char *name, Bit16u psp);      // DOS loaded a program (its name, upper case)
void p2_tick();                                             // every ~1000 instructions
void p2_check_hooks(Bit32u eip);                            // a watched EIP's low word came up
bool p2_found();
bool p2_script_item(const std::string &item, double t);     // key-script aids: !p2...

}  // namespace wc

#endif
