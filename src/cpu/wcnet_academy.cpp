#include <stdio.h>
#include <string.h>
#include <string>
#include "wcnet_academy.h"
#include "wcnet_game.h"
#include "wcnet_log.h"
#include "wcnet_memory.h"

namespace wc {

namespace {

// What the mission compiler writes (every store of seg021:000F and of
// seg021:0B66, its random nav point), and the words around it that say which
// flight it is.  Offsets in WCA.EXE's data segment.
struct Region {
    Bit16u off, len;
    const char *what;
};
const Region kFlight[] = {
    { 0x8568, 0x035E, "the two nav point records (0x47 each) and the twelve mission ship records (0x3C each)" },
    { 0xBF04, 0x0018, "the nav point flown, the player's record and the player's wing (eight words)" },
    { 0xBEE4, 0x0010, "the flight's eight words of settings" },
    { 0xD4EC, 0x0082, "the console's nav point as the compiler left it (a random one filled in)" },
    { 0xCF40, 0x0004, "the pilot's ship and the wingman chosen at the console" },
    { 0xC2B4, 0x0004, "the wingman is alive; the nav point's number" },
    { 0xD56E, 0x0002, "the mission's last nav point" },
    { 0xD5CA, 0x0004, "the Gauntlet's wave and level" },
};
const char kMagic[4] = { 'W', 'C', 'A', '1' };
enum { kGauntlet = 0x9FDE };    // word: the flight is a wave of the Gauntlet (seg047:0142)

std::string g_lastFlight;      // a guest: the host's flight as it came last
bool g_wavePending = false;    // ... and its level and wave are owed to our Gauntlet's first announcement
unsigned g_flightsTaken = 0;

size_t flight_size() {
    size_t n = sizeof(kMagic) + 2;
    for (size_t i = 0; i < sizeof(kFlight) / sizeof(kFlight[0]); i++) {
        n += kFlight[i].len;
    }
    return n;
}

}  // namespace

std::string academy_read_flight() {
    std::string out;
    if (!g_traits.academy || DS == 0) {
        return out;
    }
    out.append(kMagic, sizeof(kMagic));
    Bit16u gauntlet = rd16(kGauntlet);
    out.push_back((char)(gauntlet & 0xff));
    out.push_back((char)(gauntlet >> 8));
    for (size_t i = 0; i < sizeof(kFlight) / sizeof(kFlight[0]); i++) {
        for (Bit16u k = 0; k < kFlight[i].len; k++) {
            out.push_back((char)rd8((Bit16u)(kFlight[i].off + k)));
        }
    }
    return out;
}

bool academy_flight_is_gauntlet(const std::string &flight) {
    return flight.size() >= sizeof(kMagic) + 2 && (flight[4] || flight[5]);
}

bool academy_write_flight(const std::string &flight) {
    if (!g_traits.academy || DS == 0) {
        return false;
    }
    if (flight.size() != flight_size() || memcmp(flight.data(), kMagic, sizeof(kMagic)) != 0) {
        wclog(0, "Academy: the host's flight is %u bytes, ours %u: not taken", (unsigned)flight.size(), (unsigned)flight_size());
        return false;
    }
    g_lastFlight = flight;
    g_flightsTaken++;
    const bool theirs = academy_flight_is_gauntlet(flight), ours = rd16(kGauntlet) != 0;
    if (theirs != ours) {
        // (The console's hook sends a guest the host's way, so this is a
        // game that was not at its console when the host flew.)
        wclog(2, "Academy: the host flies %s and our game is set for %s (a guest at its console follows the host; elsewhere the flights' ends differ)",
              theirs ? "the Gauntlet" : "a built mission", ours ? "the Gauntlet" : "a built mission");
    }
    size_t at = sizeof(kMagic) + 2;
    for (size_t i = 0; i < sizeof(kFlight) / sizeof(kFlight[0]); i++) {
        for (Bit16u k = 0; k < kFlight[i].len; k++) {
            wr8((Bit16u)(kFlight[i].off + k), (Bit8u)flight[at++]);
        }
    }
    wclog(1, "Academy: flying by the host's records: %s", academy_flight_line(theirs ? 1 : 0).c_str());
    return true;
}

bool academy_gunner_chosen() {
    // The console's wingman (dseg:CF42: -1 none, 0 Hobbes, 1 Angel, 2 Maniac, 3 LightSpeed) and the pilot's ship
    // (dseg:CF40, the SELECT SHIP list's order: 0 Rapier, 1 Broadsword, 2 Epee, 3 Sabre, 4 Morningstar, 5 Ferret,
    // 6 Crossbow, 7 Wraith, 8 Jrathek: seg021:03D3 makes the ship types 1, 2, 3, 4, 0x29, 0, 0x0F, 0x32, 0x33 of them).
    enum { kLightSpeed = 3, kBroadsword = 1, kSabre = 3, kCrossbow = 6 };
    if (!g_traits.academy || DS == 0 || (Bit16s)rd16(0xCF42) != kLightSpeed) {
        return false;
    }
    const Bit16u ship = rd16(0xCF40);
    return ship == kBroadsword || ship == kSabre || ship == kCrossbow;
}

bool academy_gunner_flight() {
    if (!academy_gunner_chosen()) {
        return false;
    }
    // The wingman is mission ship 10: the first nav point's eleventh ship word (seg021:029E) and the player's
    // wing's first (seg021:009A).  Without them the game spawns no wingman and nothing flies on the wing.
    wr16((Bit16u)(0x8568 + 0x2f + 2 * 10), 0xffff);
    wr16(0xBF0C, 0xffff);
    wclog(1, "Academy: LightSpeed chosen in a ship with turrets: the others man its turrets, LightSpeed's own ship stays home");
    return true;
}

bool academy_rewrite_flight() {
    if (g_lastFlight.empty()) {
        return false;
    }
    std::string flight = g_lastFlight;
    bool ok = academy_write_flight(flight);
    g_flightsTaken--;       // (the same flight again)
    return ok;
}

unsigned academy_flights_taken() {
    return g_flightsTaken;
}

bool academy_last_flight_gauntlet() {
    return academy_flight_is_gauntlet(g_lastFlight);
}

void academy_follow_gauntlet() {
    g_wavePending = academy_flight_is_gauntlet(g_lastFlight);
}

void academy_take_host_wave() {
    if (!g_wavePending || g_lastFlight.size() != flight_size()) {
        return;
    }
    g_wavePending = false;
    // (the wave and the level are the flight's last four bytes: kFlight's last region, dseg:D5CA)
    const size_t at = g_lastFlight.size() - 4;
    for (int k = 0; k < 4; k++) {
        wr8((Bit16u)(0xD5CA + k), (Bit8u)g_lastFlight[at + k]);
    }
    wclog(1, "Academy: our Gauntlet begins at the host's level %u wave %u", rd16(0xD5CC), rd16(0xD5CA));
}

std::string academy_flight_line(int gauntlet) {
    if (!g_traits.academy || DS == 0) {
        return "";
    }
    char buf[200];
    int ships = 0;
    for (int i = 0; i < 12; i++) {
        // (a nav point's twelve ship words, 0xffff: none)
        if (rd16((Bit16u)(0x8568 + 0x2f + 2 * i)) != 0xffff) {
            ships++;
        }
    }
    if (gauntlet < 0 ? rd16(kGauntlet) != 0 : gauntlet != 0) {
        snprintf(buf, sizeof(buf), "the Gauntlet, level %u wave %u, %d ship(s), pilot's ship %u", rd16(0xD5CC), rd16(0xD5CA), ships, rd16(0xCF40));
    } else {
        snprintf(buf, sizeof(buf), "a built mission, nav point %u of %u, %d ship(s), pilot's ship %u, wingman %d", rd16(0xC2B6) + 1,
                 rd16(0xD56E) + 1, ships, rd16(0xCF40), (int)(Bit16s)rd16(0xCF42));
    }
    return buf;
}

}  // namespace wc
