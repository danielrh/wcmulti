#ifndef WCNET_LOG_H_
#define WCNET_LOG_H_

#include <stddef.h>
#include <string>

// Multiplayer logging.  Level 0 = errors, 1 = lifecycle (default),
// 2 = per-event, 3 = per-frame chatter.  Set WCNET_LOG=<n> to change.
void wclog(int level, const char *fmt, ...);
int wclog_level();

// Another player's text as it is kept, shown and logged (a callsign, a chat line): its printable characters
// (0x20..0x7e), the first `most` of them.  Any bytes arrive, of any length; a newline in a callsign wrote log lines
// of its own.
enum { kWcCallsignMost = 31, kWcChatMost = 256 };
std::string wc_shown_text(const std::string &text, size_t most);

#endif
