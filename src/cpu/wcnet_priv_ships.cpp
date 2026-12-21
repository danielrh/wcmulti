/*
 *  Privateer's added ships (wcnet_priv.h, docs/privateer.md section 42): ships the player can fly that the game never
 *  let a player fly -- the Stiletto first (the user, 2026-11-27: "you can purchase the stiletto in privateer ... we
 *  would need a new cockpit ... manufacture at runtime the actual cockpit from the centurion and orion pieces ...
 *  Think extensibly since we may want a place to insert the demon as well").
 *
 *  The game knows four hulls (ds:655E, 0-3) and answers many questions by that number in its own code (the hold's
 *  size, the dealer's screens).  An added ship is therefore flown ON one of the four (its `hull`: the Stiletto on the
 *  Centurion), and what makes it itself is data the game reads by NAME, which the layer adds to:
 *
 *  - OPTIONS\APPRCOCK.IFF has a row per hull: the ship's appearance ("FIGHTER") and its cockpit ("FIGHTCK").  It gets
 *    a row per added ship ("STILETTO", "STILCK"), and the flight's set-up, which seeks the hull's row (ovr262:07AF,
 *    through the IFF reader's seg214:03DF), is given the added ship's row.  The appearance is the ship as every
 *    view and every other player sees it, and by SKELETON.IFF its gun mounts and flight numbers too;
 *  - MIDGAMES\SHIP2CHR.IFF names an appearance's ship in the landing and takeoff scenes: a row for the added ship;
 *  - the cockpit itself (COCKPITS\<name>.IFF and .PAK) is a new file, made here from the game's own cockpits.
 *
 *  The files are added to PRIV.TRE as the game reads it, not on the disk: the game finds a file by a binary search of
 *  the TRE's directory ON DISK at every open (measured: seeks to the middle entry, the quarter, ...), and the
 *  directory has room for 339 more entries before the first file's data.  So the layer answers the program's reads of
 *  the directory with its own (the real entries and the added ones, sorted by name as the search needs; a replaced
 *  file's entry pointed at the new bytes), and reads past the real file's end with the added files' bytes.  Nothing
 *  of the game's memory or files is changed for it, and RF.TRE (Righteous Fire) is treated the same way.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <string>
#include <vector>
#include <map>
#include <algorithm>
#include "wcnet_priv.h"
#include "wcnet_priv_ships.h"
#include "wcnet_log.h"
#include "dos_inc.h"
#include "regs.h"
#include "mem.h"

namespace wc {

namespace {

// ---- The added ships ------------------------------------------------------------------------------------------------

const PrivAddedShip kShips[] = {
    // id  name        appearance   type        cockpit    hull  scene ship  hold  more
    { 1,  "Stiletto", "STILETTO",  "STILTYPE", "STILCK",   2,    2,          20,   10, { { 2, -16, -2 }, { 3, 16, -2 }, { -1, 0, 0 } },
      { { 0, 2 }, { -1, 0 } },
      { 0x2C, 0x2F, 0x3E, 0 },        // (the game's own Stiletto: the generators of engine upgrade 2, shield generator 2's 200)
      300000, "credits", -1, -1, -1, 16, 1, 34, 10, 8 },    // (the user: "Stiletto needs to be more to the right in the upgrade bay", then "should rotate to camera by one picture so the tip of the nose isn't obscured": view 9, not 10; then "pitched up by one tick": 16, the same turn a ring of views lower)    // (the user: "you can buy the Stiletto for 500,000 credits", from Admiral Terrell)
    // The Demon (the user: "we may want a place to insert the demon as well ... then let's move onto the demon"): the
    // game's own has four guns (mounts 2 and 3 by the nose, 1 and 4 on the wings), two missile launchers (1 and 4)
    // and a torpedo launcher (0), the Stiletto's generators and shields, 650 kps.  Sold by the bartender of Tuck's (the user: "Maybe you can get the demon from a Barman in
    // Sherwood?  The price can be 350,000 less than stiletto" -- read as 350,000, which is less than the Stiletto's).
    { 2,  "Demon",    "DEMON",     "DEMNTYPE", "DEMNCK",   2,    2,          25,   10,
      { { 2, -6, -10 }, { 3, 6, -10 }, { 1, -18, 0 }, { 4, 18, 0 }, { -1, 0, 0 } },
      { { 1, 2 }, { 4, 3 }, { -1, 0 } },
      { 0x2C, 0x2F, 0x3E, 0 },
      350000, 0, 0x36, 0xD7, 0xD9, 10, 1, 0, 10, 8 },
};
const int kShipCount = (int)(sizeof(kShips) / sizeof(kShips[0]));

int g_ship = 0;             // the added ship the player owns (its id; 0: one of the game's four)
bool g_reflector = false;   // the Bolt Reflector is fitted (the saved game's word's bit 7, below)
int g_gameRows = 4;         // APPRCOCK.IFF's rows of the game's own hulls: the added ships' follow
int g_hullHeld = -1;        // the hull byte's own value while it is hidden from the hold's routines (-1: not)
int g_shipEnv = -1;         // WCPRIVSHIP=<name>: the player's ship is that one whatever the game says (a rig's)
// A sale of the dealer's routine while it runs (ovr286:0CC1 to its end)
struct Sale {
    bool active, accepted, renamed;
    int ship;               // the added ship sold (its id; 0: one of the game's four)
    int owner;              // the added ship owned when it began
    int prices;             // the price routine's calls so far: the old ship's, the new one's, and after an Accept again
    Bit8u kept[4][9];       // the dealer's own conversations' names, written over meanwhile
    Sale() : active(false), accepted(false), renamed(false), ship(0), owner(0), prices(0) {}
};
Sale g_sale;

const PrivAddedShip *ship_by_id(int id) {
    for (int i = 0; i < kShipCount; i++) if (kShips[i].id == id) return &kShips[i];
    return 0;
}

// ---- IFF, as much as the tables need --------------------------------------------------------------------------------

void put32be(std::vector<Bit8u> &v, Bit32u x) { v.push_back((Bit8u)(x >> 24)); v.push_back((Bit8u)(x >> 16)); v.push_back((Bit8u)(x >> 8)); v.push_back((Bit8u)x); }
void put32le(std::vector<Bit8u> &v, Bit32u x) { v.push_back((Bit8u)x); v.push_back((Bit8u)(x >> 8)); v.push_back((Bit8u)(x >> 16)); v.push_back((Bit8u)(x >> 24)); }
Bit32u get32be(const Bit8u *p) { return ((Bit32u)p[0] << 24) | ((Bit32u)p[1] << 16) | ((Bit32u)p[2] << 8) | p[3]; }
Bit32u get32le(const Bit8u *p) { return ((Bit32u)p[3] << 24) | ((Bit32u)p[2] << 16) | ((Bit32u)p[1] << 8) | p[0]; }
void put_name8(std::vector<Bit8u> &v, const char *s) { for (int i = 0; i < 8; i++) { v.push_back(*s ? (Bit8u)*s : 0); if (*s) s++; } }

// OPTIONS\APPRCOCK.IFF: FORM SHIP { TABL: an offset per row; then per row a length (24, little-endian) and a chunk
// ASHP of the appearance's and the cockpit's names, 8 bytes each }.  The added ships' rows after the game's.
bool apprcock_with_rows(const std::vector<Bit8u> &in, std::vector<Bit8u> *out) {
    if (in.size() < 20 || memcmp(&in[0], "FORM", 4) || memcmp(&in[8], "SHIPTABL", 8)) return false;
    const Bit32u rows = get32be(&in[16]) / 4;
    if (in.size() != 20 + rows * 4 + rows * 28) return false;
    std::vector<Bit8u> body;                // the rows: 16 bytes each
    for (Bit32u i = 0; i < rows; i++) {
        const Bit8u *r = &in[20 + rows * 4 + i * 28];
        if (get32le(r) != 24 || memcmp(r + 4, "ASHP", 4) || get32be(r + 8) != 16) return false;
        body.insert(body.end(), r + 12, r + 28);
    }
    for (int i = 0; i < kShipCount; i++) { put_name8(body, kShips[i].appearance); put_name8(body, kShips[i].cockpit); }
    const Bit32u n = (Bit32u)(body.size() / 16);
    g_gameRows = (int)rows;
    out->clear();
    out->insert(out->end(), (const Bit8u *)"FORM", (const Bit8u *)"FORM" + 4);
    put32be(*out, 4 + 8 + n * 4 + n * 28);
    out->insert(out->end(), (const Bit8u *)"SHIPTABL", (const Bit8u *)"SHIPTABL" + 8);
    put32be(*out, n * 4);
    for (Bit32u i = 0; i < n; i++) put32le(*out, 20 + n * 4 + i * 28);
    for (Bit32u i = 0; i < n; i++) {
        put32le(*out, 24);
        out->insert(out->end(), (const Bit8u *)"ASHP", (const Bit8u *)"ASHP" + 4);
        put32be(*out, 16);
        out->insert(out->end(), body.begin() + i * 16, body.begin() + i * 16 + 16);
    }
    return true;
}

// MIDGAMES\SHIP2CHR.IFF: FORM MIDG { INFO: rows of an appearance's name (8 bytes) and its ship in the landing and
// takeoff scenes (a word) }.
bool ship2chr_with_rows(const std::vector<Bit8u> &in, std::vector<Bit8u> *out) {
    if (in.size() < 20 || memcmp(&in[0], "FORM", 4) || memcmp(&in[8], "MIDGINFO", 8)) return false;
    const Bit32u len = get32be(&in[16]);
    if (len % 10 || in.size() != 20 + len) return false;
    out->assign(in.begin(), in.end());
    for (int i = 0; i < kShipCount; i++) {
        put_name8(*out, kShips[i].appearance);
        out->push_back((Bit8u)kShips[i].sceneShip);
        out->push_back(0);
    }
    const Bit32u now = (Bit32u)out->size() - 20;
    (*out)[4] = (Bit8u)((now + 12) >> 24); (*out)[5] = (Bit8u)((now + 12) >> 16); (*out)[6] = (Bit8u)((now + 12) >> 8); (*out)[7] = (Bit8u)(now + 12);
    (*out)[16] = (Bit8u)(now >> 24); (*out)[17] = (Bit8u)(now >> 16); (*out)[18] = (Bit8u)(now >> 8); (*out)[19] = (Bit8u)now;
    return true;
}

// MIDGAMES\DEATHAPR.IFF: FORM DETH { INFO: rows of an appearance's name (8 bytes) and the appearance of the player's
// death in it (8) }.  Without a row the player's death is the game's error 6150.  An added ship dies as its hull's
// ship does.
bool deathapr_with_rows(const std::vector<Bit8u> &in, std::vector<Bit8u> *out) {
    if (in.size() < 20 || memcmp(&in[0], "FORM", 4) || memcmp(&in[8], "DETHINFO", 8)) return false;
    const Bit32u len = get32be(&in[16]);
    if (len % 16 || in.size() != 20 + len) return false;
    out->assign(in.begin(), in.end());
    for (int i = 0; i < kShipCount; i++) {
        const char *hull = priv_hull_appearance(kShips[i].hull);
        Bit32u row = 0;
        while (row < len && strncmp((const char *)&in[20 + row], hull, 8)) row += 16;
        if (row >= len) return false;
        put_name8(*out, kShips[i].appearance);
        out->insert(out->end(), in.begin() + 20 + row + 8, in.begin() + 20 + row + 16);
    }
    const Bit32u now = (Bit32u)out->size() - 20;
    (*out)[4] = (Bit8u)((now + 12) >> 24); (*out)[5] = (Bit8u)((now + 12) >> 16); (*out)[6] = (Bit8u)((now + 12) >> 8); (*out)[7] = (Bit8u)(now + 12);
    (*out)[16] = (Bit8u)(now >> 24); (*out)[17] = (Bit8u)(now >> 16); (*out)[18] = (Bit8u)(now >> 8); (*out)[19] = (Bit8u)now;
    return true;
}

// OPTIONS\LIMITS.IFF: FORM SHIP { FIGH, MRCH, CLNK, TUGS: per hull (the Centurion's, the Galaxy's, the Tarsus's, the
// Orion's) the item numbers its dealers do not sell; PRIC ... }.  The added ship's own list: its hull's and its own.
bool limits_for_ship(const PrivAddedShip &ship, const std::vector<Bit8u> &in, std::vector<Bit8u> *out) {
    static const char *const tags[4] = { "CLNK", "TUGS", "FIGH", "MRCH" };
    if (ship.hull < 0 || ship.hull > 3 || in.size() < 20 || memcmp(&in[0], "FORM", 4) || memcmp(&in[8], "SHIP", 4)) return false;
    size_t at = 12;
    while (at + 8 <= in.size()) {
        const Bit32u n = get32be(&in[at + 4]);
        if (n > in.size() - at - 8) return false;
        if (!memcmp(&in[at], tags[ship.hull], 4)) {
            std::vector<Bit8u> list(in.begin() + at + 8, in.begin() + at + 8 + n);
            for (int i = 0; i < 8 && ship.notSold[i]; i++) {
                if (std::find(list.begin(), list.end(), ship.notSold[i]) == list.end()) list.push_back(ship.notSold[i]);
            }
            out->assign(in.begin(), in.begin() + at + 4);
            put32be(*out, (Bit32u)list.size());
            out->insert(out->end(), list.begin(), list.end());
            if (list.size() & 1) out->push_back(0);
            out->insert(out->end(), in.begin() + at + 8 + n + (n & 1), in.end());
            const Bit32u total = (Bit32u)out->size() - 8;
            (*out)[4] = (Bit8u)(total >> 24); (*out)[5] = (Bit8u)(total >> 16); (*out)[6] = (Bit8u)(total >> 8); (*out)[7] = (Bit8u)total;
            return true;
        }
        at += 8 + n + (n & 1);
    }
    return false;
}

// APPEARNC\SKELETON.IFF: a table of offsets (from byte 20), each record a length and a FORM SKEL whose FORM WEAP has
// FORM GUNS and FORM LNCH, a POSG per mount: the mount, its place on the ship (three words), a word, and -- in the
// skeletons of the ships a player flies and of some others (the Stiletto's) -- its mark's place on the weapons
// display (two words: 13 bytes, not 9).  The added ship's skeleton (the number in its appearance's SKEL chunk) is
// written again: its guns' POSGs with the marks of the ship's table, its launchers' mounts renumbered; the records
// after it move, and the table with them.
bool skel_chunks(const PrivAddedShip &ship, const Bit8u *d, size_t n, int in, std::vector<Bit8u> *out) {
    size_t off = 0;
    while (off + 8 <= n) {
        const Bit32u size = get32be(d + off + 4);
        if (size > n - off - 8) return false;
        const Bit8u *body = d + off + 8;
        out->insert(out->end(), d + off, d + off + 4);
        const size_t sizeAt = out->size();
        put32be(*out, 0);
        if (!memcmp(d + off, "FORM", 4)) {
            if (size < 4) return false;
            out->insert(out->end(), body, body + 4);
            const int kind = !memcmp(body, "GUNS", 4) ? 1 : !memcmp(body, "LNCH", 4) ? 2 : 0;
            if (!skel_chunks(ship, body + 4, size - 4, kind, out)) return false;
        } else if (!memcmp(d + off, "POSG", 4) && in == 1 && (size == 9 || size == 13)) {
            out->insert(out->end(), body, body + 9);
            int x = size == 13 ? (Bit16s)(body[9] | (body[10] << 8)) : 0, y = size == 13 ? (Bit16s)(body[11] | (body[12] << 8)) : 0;
            for (int k = 0; k < 5 && ship.marks[k].mount >= 0; k++) if (ship.marks[k].mount == body[0]) { x = ship.marks[k].x; y = ship.marks[k].y; }
            out->push_back((Bit8u)x); out->push_back((Bit8u)(x >> 8)); out->push_back((Bit8u)y); out->push_back((Bit8u)(y >> 8));
        } else if (!memcmp(d + off, "POSG", 4) && in == 2 && size >= 1) {
            out->insert(out->end(), body, body + size);
            for (int k = 0; k < 3 && ship.launchers[k].was >= 0; k++) {
                if (body[0] == ship.launchers[k].was) { (*out)[out->size() - size] = (Bit8u)ship.launchers[k].now; break; }
            }
        } else {
            out->insert(out->end(), body, body + size);
        }
        const Bit32u now = (Bit32u)(out->size() - sizeAt - 4);
        (*out)[sizeAt] = (Bit8u)(now >> 24); (*out)[sizeAt + 1] = (Bit8u)(now >> 16); (*out)[sizeAt + 2] = (Bit8u)(now >> 8); (*out)[sizeAt + 3] = (Bit8u)now;
        if (now & 1) out->push_back(0);
        off += 8 + size + (size & 1);
    }
    return true;
}

bool skeleton_with_marks(const PrivAddedShip &ship, const std::vector<Bit8u> &appearance, std::vector<Bit8u> *skel) {
    int id = -1;
    static const Bit8u tag[] = { 'S', 'K', 'E', 'L', 0, 0, 0, 1 };
    for (size_t i = appearance.size() >= 9 ? appearance.size() - 9 : 0; i > 12; i--) {
        if (!memcmp(&appearance[i], tag, 8)) { id = appearance[i + 8]; break; }
    }
    std::vector<Bit8u> &d = *skel;
    if (id < 0 || d.size() < 24 || memcmp(&d[0], "FORM", 4) || memcmp(&d[12], "TABL", 4)) return false;
    const Bit32u rows = get32be(&d[16]) / 4;
    if ((Bit32u)id >= rows || 20 + rows * 4 > d.size()) return false;
    const Bit32u at = get32le(&d[20 + id * 4]);
    if (at + 4 > d.size()) return false;
    const Bit32u len = get32le(&d[at]);
    if (len > d.size() - at - 4) return false;
    std::vector<Bit8u> record;
    if (!skel_chunks(ship, &d[at + 4], len, 0, &record)) return false;
    const Bit32s grown = (Bit32s)record.size() - (Bit32s)len;
    std::vector<Bit8u> out(d.begin(), d.begin() + at);
    put32le(out, (Bit32u)record.size());
    out.insert(out.end(), record.begin(), record.end());
    out.insert(out.end(), d.begin() + at + 4 + len, d.end());
    for (Bit32u r = 0; r < rows; r++) {
        const Bit32u o = get32le(&out[20 + r * 4]);
        if (o > at) { const Bit32u m = (Bit32u)((Bit32s)o + grown); out[20 + r * 4] = (Bit8u)m; out[21 + r * 4] = (Bit8u)(m >> 8); out[22 + r * 4] = (Bit8u)(m >> 16); out[23 + r * 4] = (Bit8u)(m >> 24); }
    }
    const Bit32u total = (Bit32u)out.size() - 8;
    out[4] = (Bit8u)(total >> 24); out[5] = (Bit8u)(total >> 16); out[6] = (Bit8u)(total >> 8); out[7] = (Bit8u)total;
    d.swap(out);
    return true;
}

// TYPES\<type>.IFF, the game's own ship of the appearance: its launchers (FORM WEAP's LNCH: a kind, a mount, two
// zeros each) on the renumbered mount, as the skeleton now has it.
bool type_with_launcher(const PrivAddedShip &ship, std::vector<Bit8u> *type) {
    std::vector<Bit8u> &d = *type;
    bool any = false;
    for (size_t i = 12; i + 8 <= d.size(); i++) {
        if (memcmp(&d[i], "LNCH", 4)) continue;
        const Bit32u n = get32be(&d[i + 4]);
        if (n > d.size() - i - 8 || (n & 3)) return false;
        for (Bit32u k = 0; k < n; k += 4) {
            for (int r = 0; r < 3 && ship.launchers[r].was >= 0; r++) {
                if (d[i + 8 + k + 1] == ship.launchers[r].was) { d[i + 8 + k + 1] = (Bit8u)ship.launchers[r].now; any = true; break; }
            }
        }
        break;
    }
    return any;
}

// ---- The TRE as the game reads it -----------------------------------------------------------------------------------

// OPTIONS\GAMEFLOW.IFF: every room's sprites with what a click on each does (EFCT: pairs of a command and its
// number, run by ovr281:11C3).  Command 0x00 plays conversation n of the file's own list (FORM CONV, DATA: names of
// 8 bytes), 0x29 changes the tune, 0x1E n is the dealer's sale of hull n (ovr286:0CC1).  An added ship is offered
// by the one whose conversation `soldAfter` is (Admiral Terrell's "credits", which the game plays once the campaign
// is won, every time he is talked to): that conversation plays once more, and from then on a click on him is the
// sale of (the ship's id * 16 + its hull), which priv_ships_hook takes for that ship's (the user: "Most people esc
// through the credits then get an accept reject thing...that will be weird. maybe if you click on him again after
// the credits played once").  A room flag remembers it (0x09 n: what follows runs with flag n clear; 0x06 n sets
// it; the flags are in the saved game).  Or it ends the click on a sprite of one base (the Demon: the bartender of Tuck's, after his rumour).  WCPRIVSALE=<ship> (a rig's) makes every dealer's Centurion that ship instead.
enum { kSaleFlag = 0x40 };              // (+ the ship's id: a room flag no room of the game's uses -- they use 0x00-0x0B of 256, all saved)
struct FlowEdit {
    std::map<int, int> after;           // a conversation's number -> the sale that follows it
    int rigSale;                        // WCPRIVSALE's sale in the place of every dealer's of that hull (0: none)
    int base, sprite, edits;            // where the walk is: the MISS's base, the SPRT's number
    FlowEdit() : rigSale(0), base(-1), sprite(-1), edits(0) {}
};
bool gameflow_chunks(const Bit8u *d, size_t n, FlowEdit &e, const char *in, std::vector<Bit8u> *out) {
    size_t off = 0;
    while (off + 8 <= n) {
        const Bit32u size = get32be(d + off + 4);
        if (size > n - off - 8) return false;
        const Bit8u *body = d + off + 8;
        out->insert(out->end(), d + off, d + off + 4);
        const size_t sizeAt = out->size();
        put32be(*out, 0);
        if (!memcmp(d + off, "FORM", 4)) {
            if (size < 4) return false;
            out->insert(out->end(), body, body + 4);
            if (!memcmp(body, "MISS", 4)) e.base = -1;
            if (!memcmp(body, "SPRT", 4)) e.sprite = -1;
            if (!gameflow_chunks(body + 4, size - 4, e, (const char *)body, out)) return false;
            if (!memcmp(body, "SPRT", 4)) e.sprite = -1;
        } else if (!memcmp(d + off, "INFO", 4) && size >= 1 && in && (!memcmp(in, "MISS", 4) || !memcmp(in, "SPRT", 4))) {
            if (!memcmp(in, "MISS", 4)) e.base = body[0]; else e.sprite = body[0];
            out->insert(out->end(), body, body + size);
        } else if (!memcmp(d + off, "EFCT", 4) && !(size & 1)) {
            // (a conversation with a sale after it: the run it is in -- the conversations and tunes before it, the
            // tunes and the plot's step after it -- is played while the sale's room flag is clear, and sets it; with
            // the flag set the click is the sale alone)
            Bit32u runFrom = size, runTo = size;
            int sale = 0;
            for (Bit32u i = 0; i < size && !sale; i += 2) {
                if (body[i] != 0x00 || !e.after.count(body[i + 1])) continue;
                sale = e.after.find(body[i + 1])->second;
                runFrom = i; runTo = i + 2;
                while (runFrom >= 2 && (body[runFrom - 2] == 0x00 || body[runFrom - 2] == 0x29)) runFrom -= 2;
                while (runTo < size && (body[runTo] == 0x29 || body[runTo] == 0x24)) runTo += 2;
            }
            for (Bit32u i = 0; i < size; i += 2) {
                Bit8u op = body[i], arg = body[i + 1];
                if (op == 0x1E && e.rigSale && arg == (e.rigSale & 15)) { arg = (Bit8u)e.rigSale; e.edits++; }
                if (sale && i == runFrom) { out->push_back(0x09); out->push_back((Bit8u)(kSaleFlag + (sale >> 4))); }
                out->push_back(op); out->push_back(arg);
                if (!sale || i + 2 != runTo) continue;
                out->push_back(0x06); out->push_back((Bit8u)(kSaleFlag + (sale >> 4)));
                out->push_back(0x1F); out->push_back(0);
                out->push_back(0x1E); out->push_back((Bit8u)sale);
                out->push_back(0x20); out->push_back(0);
                e.edits++;
                // (the same run again later in this EFCT: the plot's other branch)
                sale = 0;
                for (Bit32u k = runTo; k < size && !sale; k += 2) {
                    if (body[k] != 0x00 || !e.after.count(body[k + 1])) continue;
                    sale = e.after.find(body[k + 1])->second;
                    runFrom = k; runTo = k + 2;
                    while (runFrom >= i + 4 && (body[runFrom - 2] == 0x00 || body[runFrom - 2] == 0x29)) runFrom -= 2;
                    while (runTo < size && (body[runTo] == 0x29 || body[runTo] == 0x24)) runTo += 2;
                }
            }
            for (int k = 0; k < kShipCount; k++) {
                if (kShips[k].soldBase < 0 || kShips[k].soldBase != e.base || e.sprite < kShips[k].soldSprite || e.sprite > kShips[k].soldSpriteLast) continue;
                out->push_back(0x1E); out->push_back((Bit8u)(kShips[k].id * 16 + kShips[k].hull));
                e.edits++;
            }
        } else {
            out->insert(out->end(), body, body + size);
        }
        const Bit32u now = (Bit32u)(out->size() - sizeAt - 4);
        (*out)[sizeAt] = (Bit8u)(now >> 24); (*out)[sizeAt + 1] = (Bit8u)(now >> 16); (*out)[sizeAt + 2] = (Bit8u)(now >> 8); (*out)[sizeAt + 3] = (Bit8u)now;
        if (now & 1) out->push_back(0);
        off += 8 + size + (size & 1);
    }
    return off == n || off == n + 1;
}

bool gameflow_with_sales(const std::vector<Bit8u> &in, std::vector<Bit8u> *out) {
    static const char mark[] = "CONVDATA";
    size_t at = 0;
    for (; at + 12 <= in.size(); at++) if (!memcmp(&in[at], mark, 8)) break;
    if (at + 12 > in.size()) return false;
    const Bit32u size = get32be(&in[at + 8]);
    if (size > in.size() - at - 12) return false;
    FlowEdit e;
    bool any = false;
    const char *rig = getenv("WCPRIVSALE");
    for (int i = 0; i < kShipCount; i++) {
        if (rig && !strcasecmp(rig, kShips[i].name)) e.rigSale = kShips[i].id * 16 + kShips[i].hull;
        if (kShips[i].soldBase >= 0) any = true;
        if (!kShips[i].soldAfter) continue;
        for (Bit32u k = 0; k + 8 <= size && k / 8 < 256; k += 8) {
            if (!strncmp((const char *)&in[at + 12 + k], kShips[i].soldAfter, 8)) e.after[(int)(k / 8)] = kShips[i].id * 16 + kShips[i].hull;
        }
    }
    if (e.after.empty() && !e.rigSale && !any) return false;
    out->clear();
    if (!gameflow_chunks(&in[0], in.size(), e, 0, out) || !e.edits) return false;
    const int edits = e.edits;
    wclog(1, "Privateer: added ships: GAMEFLOW.IFF given %d sale%s", edits, edits == 1 ? "" : "s");
    return true;
}

// ---- The Bolt Reflector (docs/privateer.md section 49) --------------------------------------------------------------
// The user, 2026-12-20: "a special Upgrade only available on the Orion with shield 5 that is called bolt reflector.
// When shield 5 has more than half life it recreates incoming bolts with the reverse vector as if they were fired
// ... Should cost 275000"; "For hard mode it should not be purchasable"; "When purchased without shield level five
// should somehow say need shield level 5 in the ship dealer like when no room on ship happens".
//
// OPTIONS\SHIPSTUF.IFF: FORM SHPM { FORM GUNT { INFO (the item's number, a second byte), LABL, COST (two dwords:
// the price, what a sale gives), SHAP } ... FORM SOFT ... }: the upgrade bay's items (ovr294:05A7 reads them all).
// The reflector is one more, number 0x1C -- no item's in PRIV.TRE or RF.TRE, of the kind the bay asks no place for
// (not a gun's 0-0x0A, a missile's 0x0B-0x10, a launcher's 0x15-0x18, a turret's 0x2A-0x2C), and one the game's
// purchase (ovr287:3186: a jump by the number) does nothing for -- with shield generator 5's picture (the player's
// own file's: no art of ours), put after it in the list.
enum { kItemReflector = 0x1C, kItemShield5 = 0x31, kItemSpeedEnhancer = 0x46, kReflectorPrice = 275000, kReflectorKey = 0x80 };
const char kReflectorName[] = "Bolt Reflector";

// An item's picture in a SHIPSTUF.IFF (its FORM GUNT's SHAP), by the item's number.
bool shipstuf_shape(const std::vector<Bit8u> &in, int item, std::vector<Bit8u> *shap) {
    if (in.size() < 12 || memcmp(&in[0], "FORM", 4) || memcmp(&in[8], "SHPM", 4)) return false;
    size_t at = 12;
    while (at + 8 <= in.size()) {
        const Bit32u n = get32be(&in[at + 4]);
        if (n > in.size() - at - 8) return false;
        if (!memcmp(&in[at], "FORM", 4) && n >= 4 && !memcmp(&in[at + 8], "GUNT", 4)) {
            int id = -1;
            size_t k = at + 12, sAt = 0, sLen = 0;
            const size_t end = at + 8 + n;
            while (k + 8 <= end) {
                const Bit32u m = get32be(&in[k + 4]);
                if (m > end - k - 8) return false;
                if (!memcmp(&in[k], "INFO", 4) && m >= 1) id = in[k + 8];
                if (!memcmp(&in[k], "SHAP", 4)) { sAt = k + 8; sLen = m; }
                k += 8 + m + (m & 1);
            }
            if (id == item && sLen) { shap->assign(in.begin() + sAt, in.begin() + sAt + sLen); return true; }
        }
        at += 8 + n + (n & 1);
    }
    return false;
}

// (picture: the item's, when one could be made -- else shield generator 5's)
bool shipstuf_with_reflector(const std::vector<Bit8u> &in, const std::vector<Bit8u> &picture, std::vector<Bit8u> *out) {
    if (in.size() < 12 || memcmp(&in[0], "FORM", 4) || memcmp(&in[8], "SHPM", 4)) return false;
    size_t at = 12, after = 0;
    std::vector<Bit8u> shape;
    while (at + 8 <= in.size()) {
        const Bit32u n = get32be(&in[at + 4]);
        if (n > in.size() - at - 8) return false;
        if (!memcmp(&in[at], "FORM", 4) && n >= 4 && !memcmp(&in[at + 8], "GUNT", 4)) {
            int id = -1;
            std::vector<Bit8u> shap;
            size_t k = at + 12;
            const size_t end = at + 8 + n;
            while (k + 8 <= end) {
                const Bit32u m = get32be(&in[k + 4]);
                if (m > end - k - 8) return false;
                if (!memcmp(&in[k], "INFO", 4) && m >= 1) id = in[k + 8];
                if (!memcmp(&in[k], "SHAP", 4)) shap.assign(in.begin() + k + 8, in.begin() + k + 8 + m);
                k += 8 + m + (m & 1);
            }
            if (id == kItemReflector) return false;         // (a file that has the number already: left as it is)
            if (id == kItemShield5 && !shap.empty()) { shape = shap; after = at + 8 + n + (n & 1); }
        }
        at += 8 + n + (n & 1);
    }
    if (!after) return false;
    if (!picture.empty()) shape = picture;
    std::vector<Bit8u> item;
    item.insert(item.end(), "GUNT", "GUNT" + 4);
    item.insert(item.end(), "INFO", "INFO" + 4); put32be(item, 2); item.push_back(kItemReflector); item.push_back(0);
    const Bit32u nameLen = (Bit32u)sizeof(kReflectorName);                  // (with its 0; the game takes 0x18 at most)
    item.insert(item.end(), "LABL", "LABL" + 4); put32be(item, nameLen);
    item.insert(item.end(), kReflectorName, kReflectorName + nameLen);
    if (nameLen & 1) item.push_back(0);
    item.insert(item.end(), "COST", "COST" + 4); put32be(item, 8);
    for (int i = 0; i < 4; i++) item.push_back((Bit8u)((Bit32u)kReflectorPrice >> (8 * i)));
    for (int i = 0; i < 4; i++) item.push_back(0);
    item.insert(item.end(), "SHAP", "SHAP" + 4); put32be(item, (Bit32u)shape.size());
    item.insert(item.end(), shape.begin(), shape.end());
    if (shape.size() & 1) item.push_back(0);
    out->assign(in.begin(), in.begin() + after);
    out->insert(out->end(), "FORM", "FORM" + 4); put32be(*out, (Bit32u)item.size());
    out->insert(out->end(), item.begin(), item.end());
    out->insert(out->end(), in.begin() + after, in.end());
    const Bit32u total = (Bit32u)out->size() - 8;
    (*out)[4] = (Bit8u)(total >> 24); (*out)[5] = (Bit8u)(total >> 16); (*out)[6] = (Bit8u)(total >> 8); (*out)[7] = (Bit8u)total;
    return true;
}

// OPTIONS\LIMITS.IFF with an item number added to every hull's list of what its dealers do not sell.
bool limits_without(const std::vector<Bit8u> &in, Bit8u item, std::vector<Bit8u> *out) {
    static const char *const tags[4] = { "CLNK", "TUGS", "FIGH", "MRCH" };
    if (in.size() < 20 || memcmp(&in[0], "FORM", 4) || memcmp(&in[8], "SHIP", 4)) return false;
    out->assign(in.begin(), in.begin() + 12);
    size_t at = 12;
    int done = 0;
    while (at + 8 <= in.size()) {
        const Bit32u n = get32be(&in[at + 4]);
        if (n > in.size() - at - 8) return false;
        bool hull = false;
        for (int h = 0; h < 4; h++) if (!memcmp(&in[at], tags[h], 4)) hull = true;
        if (hull) {
            out->insert(out->end(), in.begin() + at, in.begin() + at + 4);
            put32be(*out, n + 1);
            out->insert(out->end(), in.begin() + at + 8, in.begin() + at + 8 + n);
            out->push_back(item);
            if ((n + 1) & 1) out->push_back(0);
            done++;
        } else {
            out->insert(out->end(), in.begin() + at, in.begin() + std::min(in.size(), at + 8 + n + (n & 1)));
        }
        at += 8 + n + (n & 1);
    }
    const Bit32u total = (Bit32u)out->size() - 8;
    (*out)[4] = (Bit8u)(total >> 24); (*out)[5] = (Bit8u)(total >> 16); (*out)[6] = (Bit8u)(total >> 8); (*out)[7] = (Bit8u)total;
    return done == 4;
}

bool g_reflectorGalaxy = false;
bool reflector_hull(int hull) { return hull == 1 || (hull == 3 && g_reflectorGalaxy); }
bool g_reflectorSold = false;       // the TRE read has the item (else nothing offers it)
bool reflector_offered();

enum { kTreEntry = 74, kTreName = 65 };

struct TreAdded {
    std::string name; std::vector<Bit8u> data; Bit32u at;
    // A file that differs for an added ship's owner: `data` is the game's own (for everybody else), `own` that
    // ship's, both filled with zeros to one length -- the directory cannot differ (the program keeps what it read of
    // it in its file buffer), only what a read of the file returns.
    std::map<int, std::vector<Bit8u> > owns;      // (by the ship's id)
};

struct VTre {
    int entry;                      // DOS's handle entry (-1: none open)
    std::string file;               // its name ("PRIV.TRE")
    bool on;                        // the layer answers for it (false: the game reads the file as it is)
    Bit32u realSize, size;          // the file's length; with the added files
    Bit32u pos;                     // the program's place in it
    std::vector<Bit8u> head;        // the count and the directory as the program shall read them (from offset 0)
    std::vector<TreAdded> added;    // the files past the real end
    std::vector<Bit8u> realDir;     // the file's own header and directory
    VTre() : entry(-1), on(false), realSize(0), size(0), pos(0) {}
};
VTre g_tre;
bool g_inside = false;              // our own reads of the file go through DOS untouched
int g_treLog = -1;
bool tre_log() { if (g_treLog < 0) { const char *e = getenv("PRIVTRELOG"); g_treLog = e && atoi(e) ? 1 : 0; } return g_treLog == 1; }

struct Inside { Inside() { g_inside = true; } ~Inside() { g_inside = false; } };

bool real_read(Bit32u at, Bit8u *to, Bit32u n) {
    Inside in;
    Bit32u p = at;
    if (!DOS_SeekFile((Bit16u)g_tre.entry, &p, DOS_SEEK_SET)) return false;
    while (n) {
        Bit16u part = (Bit16u)(n > 0x8000 ? 0x8000 : n);
        const Bit16u want = part;
        if (!DOS_ReadFile((Bit16u)g_tre.entry, to, &part) || part != want) return false;
        to += part; n -= part;
    }
    return true;
}

std::string tre_name(const char *leaf_dir, const char *leaf) { return std::string("..\\..\\DATA\\") + leaf_dir + "\\" + leaf; }

// A file of the real TRE by its name there (false: none).
bool real_file(const std::string &name, std::vector<Bit8u> *out) {
    const Bit32u count = get32le(&g_tre.realDir[0]);
    for (Bit32u i = 0; i < count; i++) {
        const Bit8u *e = &g_tre.realDir[8 + i * kTreEntry];
        if (strncmp((const char *)e + 1, name.c_str(), kTreName) != 0) continue;
        const Bit32u at = get32le(e + 66), size = get32le(e + 70);
        if (at > g_tre.realSize || size > g_tre.realSize - at) return false;
        out->resize(size);
        return size == 0 || real_read(at, &(*out)[0], size);
    }
    return false;
}

void tre_add(const std::string &name, const std::vector<Bit8u> &data, int forShip = 0, const std::vector<Bit8u> *own = 0) {
    // (a file that differs for more than one ship's owner: one entry, a content per ship, all of one length)
    for (size_t k = 0; own && k < g_tre.added.size(); k++) {
        TreAdded &was = g_tre.added[k];
        if (was.name != name || was.owns.empty()) continue;
        was.owns[forShip] = *own;
        size_t n = was.data.size();
        for (std::map<int, std::vector<Bit8u> >::iterator it = was.owns.begin(); it != was.owns.end(); ++it) if (it->second.size() > n) n = it->second.size();
        was.data.resize(n, 0);
        for (std::map<int, std::vector<Bit8u> >::iterator it = was.owns.begin(); it != was.owns.end(); ++it) it->second.resize(n, 0);
        return;
    }
    TreAdded a;
    a.name = name; a.data = data; a.at = 0;
    if (own) {
        a.owns[forShip] = *own;
        const size_t n = own->size() > a.data.size() ? own->size() : a.data.size();
        a.owns[forShip].resize(n, 0); a.data.resize(n, 0);
    }
    g_tre.added.push_back(a);
}

struct DirLess {
    bool operator()(const std::vector<Bit8u> &a, const std::vector<Bit8u> &b) const { return strncmp((const char *)&a[1], (const char *)&b[1], kTreName) < 0; }
};

// The TRE just opened: its directory read, the added ships' files made from the game's own, the directory the program
// shall see built.  Anything amiss (another TRE's layout, a file missing, no room): the game reads the file as it is.
// Whether a hull's list of LIMITS.IFF (FORM SHIP: FIGH, MRCH, CLNK, TUGS -- the items NOT sold for it) has an item.
bool limits_bars(const std::vector<Bit8u> &in, const char *hull, int item) {
    for (size_t at = 12; at + 8 <= in.size();) {
        const Bit32u n = get32be(&in[at + 4]);
        if (n > in.size() - at - 8) break;
        if (!memcmp(&in[at], hull, 4)) {
            for (Bit32u i = 0; i < n; i++) if (in[at + 8 + i] == item) return true;
            return false;
        }
        if (!memcmp(&in[at], "FORM", 4)) break;
        at += 8 + n + (n & 1);
    }
    return true;        // (no list: not ours to offer)
}

// The Bolt Reflector's picture from the player's own files: shield generator 5's and Righteous Fire's Speed Enhancer's
// (item 0x46: in this TRE's SHIPSTUF.IFF when the game is Righteous Fire, else RF.TRE's beside it); empty: none made.
std::vector<Bit8u> reflector_picture(const std::vector<Bit8u> &stuf);
// A file of another TRE beside the game's own (RF.TRE beside PRIV.TRE), read through DOS; false: none.
bool sibling_file(const char *tre, const std::string &name, std::vector<Bit8u> *out) {
    std::string path = g_tre.file;
    const size_t cut = path.find_last_of("\\/:");
    path = (cut == std::string::npos ? std::string() : path.substr(0, cut + 1)) + tre;
    if (!strcasecmp(path.c_str(), g_tre.file.c_str())) return false;
    // (the name DOS gave us is its drive's own: the drive from the open file itself)
    const Bit8u real = g_tre.entry >= 0 ? RealHandle((Bit16u)g_tre.entry) : 0xFF;
    if (real >= DOS_FILES || !Files[real] || Files[real]->GetDrive() >= DOS_DRIVES) return false;
    path = std::string(1, (char)('A' + Files[real]->GetDrive())) + ":\\" + path;
    Inside in;
    Bit16u entry = 0;
    if (!DOS_OpenFile(path.c_str(), OPEN_READ, &entry)) return false;
    bool ok = false;
    Bit8u h[8];
    Bit16u got = 8;
    std::vector<Bit8u> dir;
    if (DOS_ReadFile(entry, h, &got) && got == 8) {
        const Bit32u count = get32le(h), dataStart = get32le(h + 4);
        if (count && count <= 4000 && dataStart >= 8 + count * kTreEntry && dataStart <= (1u << 20)) {
            dir.resize(dataStart - 8);
            Bit32u left = dataStart - 8, at = 0;
            bool read = true;
            while (left && read) {
                Bit16u part = (Bit16u)(left > 0x8000 ? 0x8000 : left);
                const Bit16u want = part;
                read = DOS_ReadFile(entry, &dir[at], &part) && part == want;
                at += part; left -= part;
            }
            for (Bit32u i = 0; read && i < count && !ok; i++) {
                const Bit8u *e = &dir[i * kTreEntry];
                if (strncmp((const char *)e + 1, name.c_str(), kTreName) != 0) continue;
                Bit32u p = get32le(e + 66), size = get32le(e + 70);
                if (!size || size > (4u << 20) || !DOS_SeekFile(entry, &p, DOS_SEEK_SET)) break;
                out->resize(size);
                Bit32u done = 0;
                ok = true;
                while (done < size && ok) {
                    Bit16u part = (Bit16u)(size - done > 0x8000 ? 0x8000 : size - done);
                    const Bit16u want = part;
                    ok = DOS_ReadFile(entry, &(*out)[done], &part) && part == want;
                    done += part;
                }
            }
        }
    }
    DOS_CloseFile(entry);
    return ok;
}

std::vector<Bit8u> reflector_picture(const std::vector<Bit8u> &stuf) {
    std::vector<Bit8u> shield, enhancer, rf, made;
    if (!shipstuf_shape(stuf, kItemShield5, &shield)) return made;
    const char *where = g_tre.file.c_str();
    if (!shipstuf_shape(stuf, kItemSpeedEnhancer, &enhancer)) {
        where = "RF.TRE beside it";
        if (!sibling_file("RF.TRE", tre_name("OPTIONS", "SHIPSTUF.IFF"), &rf) || !shipstuf_shape(rf, kItemSpeedEnhancer, &enhancer)) {
            wclog(1, "Privateer: bolt reflector: no Righteous Fire Speed Enhancer's picture found: shown with shield generator 5's");
            return made;
        }
    }
    if (!priv_item_picture(real_file, shield, enhancer, &made)) {
        made.clear();
        wclog(1, "Privateer: bolt reflector: its picture could not be made: shown with shield generator 5's");
    } else {
        wclog(1, "Privateer: bolt reflector: its picture made of the Speed Enhancer's and shield generator 5's (%s), %u bytes", where, (unsigned)made.size());
    }
    return made;
}

void tre_build() {
    VTre &t = g_tre;
    t.on = false; t.added.clear(); t.head.clear(); t.pos = 0;
    {
        Inside in;
        Bit32u end = 0;
        if (!DOS_SeekFile((Bit16u)t.entry, &end, DOS_SEEK_END)) return;
        t.realSize = end;
        Bit32u zero = 0;
        DOS_SeekFile((Bit16u)t.entry, &zero, DOS_SEEK_SET);
    }
    Bit8u h[8];
    if (t.realSize < 8 || !real_read(0, h, 8)) return;
    const Bit32u count = get32le(h), dataStart = get32le(h + 4);
    if (count == 0 || count > 4000 || dataStart < 8 + count * kTreEntry || dataStart > t.realSize || dataStart > (1u << 20)) {
        wclog(1, "Privateer: added ships: %s is not a TRE we know (%u files, data at %u): left as it is", t.file.c_str(), count, dataStart);
        return;
    }
    t.realDir.resize(dataStart);
    if (!real_read(0, &t.realDir[0], dataStart)) return;

    std::vector<Bit8u> in, out, pak, skel;
    bool skelChanged = false;
    if (real_file(tre_name("OPTIONS", "APPRCOCK.IFF"), &in) && apprcock_with_rows(in, &out)) tre_add(tre_name("OPTIONS", "APPRCOCK.IFF"), out);
    else { wclog(1, "Privateer: added ships: %s's APPRCOCK.IFF not as expected: left as it is", t.file.c_str()); t.added.clear(); return; }
    if (real_file(tre_name("MIDGAMES", "SHIP2CHR.IFF"), &in) && ship2chr_with_rows(in, &out)) tre_add(tre_name("MIDGAMES", "SHIP2CHR.IFF"), out);
    else { wclog(1, "Privateer: added ships: %s's SHIP2CHR.IFF not as expected: left as it is", t.file.c_str()); t.added.clear(); return; }
    if (real_file(tre_name("MIDGAMES", "DEATHAPR.IFF"), &in) && deathapr_with_rows(in, &out)) tre_add(tre_name("MIDGAMES", "DEATHAPR.IFF"), out);
    else { wclog(1, "Privateer: added ships: %s's DEATHAPR.IFF not as expected: left as it is", t.file.c_str()); t.added.clear(); return; }
    // The Bolt Reflector: the item, and every hull's dealers told not to sell it -- but an Orion's owner outside a
    // hard room reads the list as it was (one entry, two contents: reflector_offered at the read).
    std::vector<Bit8u> limits, limitsOwn;
    g_reflectorSold = false;
    real_file(tre_name("OPTIONS", "LIMITS.IFF"), &limits);
    {
        const char *off = getenv("WCPRIVREFLECTOR");
        if (!(off && !strcmp(off, "0")) && !limits.empty() && real_file(tre_name("OPTIONS", "SHIPSTUF.IFF"), &in) && shipstuf_with_reflector(in, reflector_picture(in), &out) &&
            limits_without(limits, kItemReflector, &pak)) {
            tre_add(tre_name("OPTIONS", "SHIPSTUF.IFF"), out);
            limitsOwn = limits;
            limits = pak;
            g_reflectorSold = true;
            g_reflectorGalaxy = !limits_bars(limitsOwn, "MRCH", 0x30);
        } else if (!(off && !strcmp(off, "0"))) {
            wclog(1, "Privateer: bolt reflector: %s's SHIPSTUF.IFF or LIMITS.IFF not as expected: not sold", t.file.c_str());
        }
    }
    for (int i = 0; i < kShipCount; i++) {
        if (!priv_ship_cockpit(kShips[i], real_file, &out, &pak)) {
            wclog(1, "Privateer: added ships: the %s's cockpit could not be made from %s: left as it is", kShips[i].name, t.file.c_str());
            t.added.clear();
            return;
        }
        tre_add(tre_name("COCKPITS", (std::string(kShips[i].cockpit) + ".IFF").c_str()), out);
        tre_add(tre_name("COCKPITS", (std::string(kShips[i].cockpit) + ".PAK").c_str()), pak);
        if (priv_ship_appearance(kShips[i], real_file, &out)) tre_add(tre_name("APPEARNC", (std::string(kShips[i].appearance) + ".IFF").c_str()), out);
        else real_file(tre_name("APPEARNC", (std::string(kShips[i].appearance) + ".IFF").c_str()), &out);
        if (!limits.empty() && limits_for_ship(kShips[i], limits, &pak)) tre_add(tre_name("OPTIONS", "LIMITS.IFF"), limits, kShips[i].id, &pak);
        if (real_file(tre_name("TYPES", (std::string(kShips[i].type) + ".IFF").c_str()), &in) && type_with_launcher(kShips[i], &in)) tre_add(tre_name("TYPES", (std::string(kShips[i].type) + ".IFF").c_str()), in);
        if (real_file(tre_name("OPTIONS", "SHIPART.IFF"), &in) && priv_ship_bay(kShips[i], real_file, in, &pak)) tre_add(tre_name("OPTIONS", "SHIPART.IFF"), in, kShips[i].id, &pak);
        if (real_file(tre_name("MIDGAMES", "TAKEOFFS.PAK"), &in) && priv_ship_scene(kShips[i], real_file, in, false, &pak)) tre_add(tre_name("MIDGAMES", "TAKEOFFS.PAK"), in, kShips[i].id, &pak);
        if (real_file(tre_name("MIDGAMES", "LANDINGS.PAK"), &in) && priv_ship_scene(kShips[i], real_file, in, true, &pak)) tre_add(tre_name("MIDGAMES", "LANDINGS.PAK"), in, kShips[i].id, &pak);
        if (real_file(tre_name("OPTIONS", "OPTIONS.IFF"), &in) && priv_ship_pads(kShips[i], real_file, in, &pak)) tre_add(tre_name("OPTIONS", "OPTIONS.IFF"), in, kShips[i].id, &pak);
        if (skel.empty()) real_file(tre_name("APPEARNC", "SKELETON.IFF"), &skel);
        if (!skel.empty() && skeleton_with_marks(kShips[i], out, &skel)) skelChanged = true;
    }

    if (g_reflectorSold) tre_add(tre_name("OPTIONS", "LIMITS.IFF"), limits, kReflectorKey, &limitsOwn);
    if (skelChanged) tre_add(tre_name("APPEARNC", "SKELETON.IFF"), skel);
    // the sales: the conversations, and the rooms' script that runs them (neither there: the ships are flown all the
    // same, from a saved game)
    {
        std::vector<std::pair<std::string, std::vector<Bit8u> > > convs;
        bool all = true;
        for (int i = 0; i < kShipCount && all; i++) {
            if ((kShips[i].soldAfter || kShips[i].soldBase >= 0) && !priv_ship_convs(kShips[i], real_file, &convs)) all = false;
        }
        if (all && real_file(tre_name("OPTIONS", "GAMEFLOW.IFF"), &in) && gameflow_with_sales(in, &out)) {
            for (size_t i = 0; i < convs.size(); i++) tre_add(tre_name("CONV", convs[i].first.c_str()), convs[i].second);
            tre_add(tre_name("OPTIONS", "GAMEFLOW.IFF"), out);
        } else {
            wclog(1, "Privateer: added ships: the sales could not be made from %s: no ship is offered", t.file.c_str());
        }
    }

    // the directory: the real entries (a replaced file's pointed at ours), the new ones, sorted by name
    std::vector<std::vector<Bit8u> > dir;
    for (Bit32u i = 0; i < count; i++) dir.push_back(std::vector<Bit8u>(t.realDir.begin() + 8 + i * kTreEntry, t.realDir.begin() + 8 + (i + 1) * kTreEntry));
    Bit32u at = t.realSize;
    for (size_t k = 0; k < t.added.size(); k++) {
        TreAdded &a = t.added[k];
        a.at = at; at += (Bit32u)a.data.size();
        std::vector<Bit8u> e(kTreEntry, 0);
        e[0] = 1;
        strncpy((char *)&e[1], a.name.c_str(), kTreName - 1);
        e[66] = (Bit8u)a.at; e[67] = (Bit8u)(a.at >> 8); e[68] = (Bit8u)(a.at >> 16); e[69] = (Bit8u)(a.at >> 24);
        const Bit32u n = (Bit32u)a.data.size();
        e[70] = (Bit8u)n; e[71] = (Bit8u)(n >> 8); e[72] = (Bit8u)(n >> 16); e[73] = (Bit8u)(n >> 24);
        bool replaced = false;
        for (size_t i = 0; i < dir.size() && !replaced; i++) {
            if (strncmp((const char *)&dir[i][1], a.name.c_str(), kTreName) == 0) { dir[i] = e; replaced = true; }
        }
        if (!replaced) dir.push_back(e);
    }
    if (8 + dir.size() * kTreEntry > dataStart) {
        wclog(1, "Privateer: added ships: no room in %s's directory (%u entries): left as it is", t.file.c_str(), (unsigned)dir.size());
        t.added.clear();
        return;
    }
    std::stable_sort(dir.begin(), dir.end(), DirLess());
    t.head.assign(t.realDir.begin(), t.realDir.end());
    const Bit32u n = (Bit32u)dir.size();
    t.head[0] = (Bit8u)n; t.head[1] = (Bit8u)(n >> 8); t.head[2] = (Bit8u)(n >> 16); t.head[3] = (Bit8u)(n >> 24);
    for (size_t i = 0; i < dir.size(); i++) {
        memcpy(&t.head[8 + i * kTreEntry], &dir[i][0], kTreEntry);
    }
    t.size = at;
    t.on = true;
    wclog(1, "Privateer: added ships: %s read with %u files of ours (%u entries, was %u; %u bytes past its end)", t.file.c_str(),
          (unsigned)t.added.size(), n, count, t.size - t.realSize);
}

}   // namespace

// ---- DOS's side (src/dos/dos_files.cpp) -----------------------------------------------------------------------------

void priv_ships_file_opened(const char *fullname, Bit16u entry) {
    const size_t n = strlen(fullname);
    if (n < 4 || strcasecmp(fullname + n - 4, ".TRE") != 0 || g_inside) return;
    const char *off = getenv("WCPRIVSHIPS");
    if (off && !strcmp(off, "0")) return;               // (WCPRIVSHIPS=0: the game's files as they are)
    g_tre.entry = entry;
    g_tre.file = fullname;
    tre_build();
    if (!g_tre.on) g_tre.entry = -1;
}

void priv_ships_file_closed(Bit16u entry) {
    if ((int)entry == g_tre.entry && !g_inside) { g_tre.entry = -1; g_tre.on = false; }
}

bool priv_tre_is(Bit16u entry) { return g_tre.on && (int)entry == g_tre.entry && !g_inside; }

bool priv_tre_seek(Bit16u entry, Bit32u *pos, Bit32u type) {
    (void)entry;
    VTre &t = g_tre;
    Bit32s move = (Bit32s)*pos;
    Bit32u to;
    if (type == DOS_SEEK_SET) to = *pos;
    else if (type == DOS_SEEK_CUR) to = (Bit32u)((Bit32s)t.pos + move);
    else if (type == DOS_SEEK_END) to = (Bit32u)((Bit32s)t.size + move);
    else return false;
    t.pos = to;
    *pos = to;
    return true;
}

bool priv_tre_read(Bit16u entry, Bit8u *data, Bit16u *amount) {
    (void)entry;
    VTre &t = g_tre;
    Bit32u want = *amount, done = 0;
    if (t.pos >= t.size) want = 0;
    else if (want > t.size - t.pos) want = t.size - t.pos;
    while (done < want) {
        const Bit32u p = t.pos + done;
        Bit32u n = want - done;
        if (p < t.head.size()) {
            if (n > t.head.size() - p) n = (Bit32u)t.head.size() - p;
            memcpy(data + done, &t.head[p], n);
        } else if (p < t.realSize) {
            if (n > t.realSize - p) n = t.realSize - p;
            if (!real_read(p, data + done, n)) { DOS_SetError(DOSERR_ACCESS_DENIED); return false; }
        } else {
            size_t k = 0;
            while (k < t.added.size() && p >= t.added[k].at + t.added[k].data.size()) k++;
            if (k == t.added.size()) break;
            const TreAdded &a = t.added[k];
            const Bit32u in = p - a.at;
            if (n > a.data.size() - in) n = (Bit32u)a.data.size() - in;
            const PrivAddedShip *owner = a.owns.empty() ? 0 : priv_added_ship();
            const std::vector<Bit8u> *from = &a.data;
            if (owner && a.owns.count(owner->id)) from = &a.owns.find(owner->id)->second;
            else if (a.owns.count(kReflectorKey) && reflector_offered()) from = &a.owns.find(kReflectorKey)->second;
            if (!a.owns.empty() && in == 0 && getenv("PRIVSHIPLOG")) wclog(1, "Privateer: added ships: %s read as %s", a.name.c_str(), from == &a.data ? "the game's" : owner ? owner->name : "an Orion's (the Bolt Reflector sold)");
            memcpy(data + done, &(*from)[in], n);
        }
        done += n;
    }
    t.pos += done;
    *amount = (Bit16u)done;
    if (tre_log()) wclog(1, "Privateer: TRE read %u at %u", done, t.pos - done);
    return true;
}

// ---- The player's ship ----------------------------------------------------------------------------------------------

enum { kHullByte = 0x655E };

const PrivAddedShip *priv_added_ship_by_id(int id) { return g_tre.on ? ship_by_id(id) : 0; }

const char *priv_hull_appearance(int hull) {
    static const char *const names[4] = { "CLUNKER", "TUG", "FIGHTER", "MERCHANT" };
    return hull >= 0 && hull < 4 ? names[hull] : "CLUNKER";
}

// The ship the player owns, if an added one.  Which: the saved game's word (below), kept while the game's hull byte
// is that ship's hull -- the game writes the byte at a load and at the dealer's sale only, so a ship of the game's
// bought on another hull ends it.
const PrivAddedShip *priv_added_ship() {
    if (g_shipEnv < 0) {
        g_shipEnv = 0;
        const char *e = getenv("WCPRIVSHIP");       // (a rig's: that ship whatever the saved game says)
        for (int i = 0; e && i < kShipCount; i++) if (!strcasecmp(e, kShips[i].name)) g_shipEnv = kShips[i].id;
    }
    const PrivAddedShip *s = ship_by_id(g_shipEnv ? g_shipEnv : g_ship);
    if (!s || !g_tre.on) return 0;
    if (g_hullHeld < 0 && priv_r8(kHullByte) != s->hull) {
        if (g_ship && !g_shipEnv) {
            wclog(1, "Privateer: added ships: the hull is %u now: the %s is no longer the player's ship", priv_r8(kHullByte), s->name);
            g_ship = 0;
        }
        return 0;
    }
    return s;
}

// The reflector's ships (the user, 2026-12-20: "make it work with shield level 4 as well so that the galaxy can
// eventually afford it in righteous fire"): the Orion (hull 1), and the Galaxy (hull 3) where the game lets a Galaxy
// have shield generator 4 at all -- Righteous Fire's LIMITS.IFF does (MRCH bars 6 and 7), Privateer's does not (4 and
// 5): g_reflectorGalaxy (above), from the list as the archive is read.

// The Bolt Reflector fitted: bought (the saved game's word's bit 7) and the ship still an Orion.  WCPRIVREFLECTOR=1
// (a rig's): fitted whatever the saved game says; =0: neither sold nor working.
bool priv_reflector_fitted() {
    static int env = -2;
    if (env == -2) { const char *e = getenv("WCPRIVREFLECTOR"); env = e ? atoi(e) : -1; }
    if (env == 0) return false;
    const int hull = g_hullHeld >= 0 ? g_hullHeld : priv_r8(kHullByte);
    return reflector_hull(hull) && (g_reflector || env == 1);
}

namespace {

bool code_is(const Bit8u *want, size_t n) {
    const PhysPt at = SegPhys(cs) + reg_ip;
    for (size_t i = 0; i < n; i++) if (mem_readb(at + i) != want[i]) return false;
    return true;
}

bool base_shield4();
// The dealers offer the reflector to the owner of one of its ships, not in a hard room (the user: "For hard mode it
// should not be purchasable"), and only with shield generator 4 or better fitted already ("can we make it not appear
// unless the player already has purchased shield 4 or 5 already"): fitted in this visit, it is listed from the next.
// Asked when the bay reads LIMITS.IFF, at every entry (ovr287:0D5E).
bool reflector_offered() {
    return g_reflectorSold && reflector_hull(priv_r8(kHullByte)) && !priv_session_waves_hard() && base_shield4();
}

// The ship as the bases keep it (ds:6561, near): +0xC0 its shield generator's kind (0x5A-0x5E generators 1-5,
// Righteous Fire's 6 and 7 0x65 and 0x66, 0xFF none; ovr269:1964 fits one), +0xC3 whether one is fitted.
bool base_shield4() {
    const Bit16u ship = priv_r16(0x6561);
    if (!ship) return false;
    const int kind = priv_r8((Bit16u)(ship + 0xC0));
    return priv_r8((Bit16u)(ship + 0xC3)) && kind >= 0x5D && kind != 0xFF;
}

// The dealer's notice.  A purchase refused for want of room (the purchase's answer 2) shows SHIPMTXT.IFF's "NO ROOM
// ON SHIP"; for the reflector without shield generator 5 the words in the program's memory are written over until
// the next purchase begins (the user: "should somehow say need shield level 5 in the ship dealer like when no room
// on ship happens").  The text is longer than the one it covers: its end lies on the next string's start
// ("ORDNANCE LOADED": a purchase's own notice, shown only after the next purchase began).
struct Notice { PhysPt at[4]; int places, n; Bit8u was[4][32]; };
Notice g_notice = { { 0, 0, 0, 0 }, 0, 0, { { 0 } } };
const char kNoRoom[] = "NO ROOM ON SHIP";
const char kNeedShield[] = "NEED SHIELD LEVEL 4";

void notice_restore() {
    for (int k = 0; k < g_notice.places; k++) {
        bool ours = true;
        for (int i = 0; i < g_notice.n; i++) if (mem_readb(g_notice.at[k] + i) != (Bit8u)kNeedShield[i]) ours = false;
        for (int i = 0; ours && i < g_notice.n; i++) mem_writeb(g_notice.at[k] + i, g_notice.was[k][i]);
    }
    g_notice.places = 0;
}

void notice_put() {
    notice_restore();
    const int want = (int)sizeof(kNoRoom), n = (int)sizeof(kNeedShield);
    g_notice.n = n;
    for (PhysPt p = 0x600; p + 32 < 0x100000 && g_notice.places < 4; p++) {
        if (mem_readb(p) != 'N' || mem_readb(p + 1) != 'O' || mem_readb(p + 2) != ' ') continue;
        bool is = true;
        for (int i = 3; is && i < want; i++) if (mem_readb(p + i) != (Bit8u)kNoRoom[i]) is = false;
        if (!is) continue;
        const int k = g_notice.places++;
        g_notice.at[k] = p;
        for (int i = 0; i < n; i++) { g_notice.was[k][i] = mem_readb(p + i); mem_writeb(p + i, (Bit8u)kNeedShield[i]); }
    }
    wclog(1, "Privateer: bolt reflector: the dealer's notice written at %d place%s", g_notice.places, g_notice.places == 1 ? "" : "s");
}

// The hold's size.  The game sets it by the hull in its own code (ovr269:0AA5, 0B40, 0B89: 50 for the Centurion, 75
// with the expansion), and leaves it alone for a hull that is none of the four: an added ship's is written here, and
// the routine given no hull (0AA5's is an argument; the other two read the hull byte, which is put back at their
// ends).
void hold_hook(int which) {
    const PrivAddedShip *s = priv_added_ship();
    if (getenv("PRIVSHIPLOG")) wclog(1, "Privateer: added ships: hold routine %d, ship %s, hull byte %u, arg %u", which, s ? s->name : "none", priv_r8(kHullByte), mem_readb(SegPhys(ss) + reg_sp + 6));
    if (!s) return;
    const PhysPt stack = SegPhys(ss) + reg_sp;
    const Bit16u hold = mem_readw(stack + 4);
    const PhysPt h = SegPhys(ds) + hold;
    if (which == 0) {
        if (mem_readb(stack + 6) != s->hull) return;
        mem_writew(h + 0xC, (Bit16u)(s->hold + (mem_readb(h + 0xA) ? s->holdMore : 0)));
        mem_writeb(stack + 6, 0xFF);
        return;
    }
    if (g_hullHeld >= 0 || priv_r8(kHullByte) != s->hull) return;
    mem_writew(h + 0xC, (Bit16u)(s->hold + (which == 2 ? s->holdMore : 0)));
    g_hullHeld = s->hull;
    priv_w8(kHullByte, 0xFF);
}

void hold_end() {
    if (g_hullHeld < 0) return;
    priv_w8(kHullByte, (Bit8u)g_hullHeld);
    g_hullHeld = -1;
}

// The sale.  The dealer's routine ovr286:0CC1(room, hull) does all of it: "you fly one already" if the hull is the
// player's, else the old ship's and its extras' value against the price (ovr286:0C4F, by the hull), the offer's
// conversation with its Accept and Reject -- or "too poor", or "your cargo will not fit" (ovr269:179F) -- and, accepted,
// the hull byte, the extras sold, the credits, and the new ship made (stub273:0025).  The rooms' script calls it for an
// added ship with (id * 16 + hull): here the argument is made the hull, the four conversations' names (DGROUP:08F8
// "buyfight", 0911 "cargo", 0917 "toopoor", 091F "samefght", the Centurion's) are written over with the ship's own
// until the routine's end, the price is the ship's, and "the same" means the same SHIP: a Centurion's owner is sold a
// Stiletto, a Stiletto's owner a Centurion (its value is its price, as the game values its own).
bool g_bayFull = false;     // the upgrade bay found no place of the added ship for what was picked up
enum { kItemLauncher = 0x32, kItemTractor = 0x34 };     // (the dealer's item numbers: guns below, the launchers and the tractor beam)
const Bit16u kSaleNames[4] = { 0x08F8, 0x0911, 0x0917, 0x091F };
const char *const kSaleOwn[4] = { "buyfight", "cargo", "toopoor", "samefght" };

void sale_begin() {
    const PhysPt stack = SegPhys(ss) + reg_sp;
    const Bit8u arg = mem_readb(stack + 6);
    const PrivAddedShip *owner = priv_added_ship();
    g_sale = Sale();
    g_sale.active = true;
    g_sale.owner = owner && g_ship == owner->id ? owner->id : 0;
    if (!(arg & 0xF0)) return;
    const PrivAddedShip *s = g_tre.on ? ship_by_id(arg >> 4) : 0;
    bool ok = s != 0;
    for (int k = 0; k < 4 && ok; k++) {
        for (size_t i = 0; i <= strlen(kSaleOwn[k]); i++) if (priv_r8((Bit16u)(kSaleNames[k] + i)) != (Bit8u)kSaleOwn[k][i]) ok = false;
    }
    if (!ok) {
        // (not a ship of ours, or another program's data: the routine is told the hull owned, and says so)
        wclog(1, "Privateer: added ships: a sale of %u could not be made", arg);
        mem_writeb(stack + 6, priv_r8(kHullByte));
        g_sale.ship = g_sale.owner;
        return;
    }
    char names[4][9];
    priv_ship_sale_names(*s, names);
    for (int k = 0; k < 4; k++) {
        for (int i = 0; i < 9; i++) g_sale.kept[k][i] = priv_r8((Bit16u)(kSaleNames[k] + i));
        for (size_t i = 0; i <= strlen(names[k]); i++) priv_w8((Bit16u)(kSaleNames[k] + i), (Bit8u)names[k][i]);
    }
    g_sale.renamed = true;
    g_sale.ship = s->id;
    mem_writeb(stack + 6, (Bit8u)s->hull);
    wclog(1, "Privateer: added ships: the %s is offered (%ld credits)", s->name, s->price);
}

void sale_end() {
    if (g_sale.renamed) {
        for (int k = 0; k < 4; k++) for (size_t i = 0; i <= strlen(kSaleOwn[k]); i++) priv_w8((Bit16u)(kSaleNames[k] + i), g_sale.kept[k][i]);
    }
    g_sale = Sale();
}

}   // namespace

void priv_ship_sale_names(const PrivAddedShip &ship, char names[4][9]) {
    snprintf(names[0], 9, "buyshp%d", ship.id % 100);       // (for "buyfight")
    snprintf(names[1], 9, "crgo%d", ship.id % 10);          // ("cargo": five letters)
    snprintf(names[2], 9, "poorsh%d", ship.id % 10);        // ("toopoor": seven)
    snprintf(names[3], 9, "samesh%d", ship.id % 100);       // ("samefght")
}

// The saved game's word.  A saved game's first record begins with the hull as a word, and the game writes the high
// byte 0 and reads only the low one (ovr262:0000 and 0040): that byte is the added ship's id.  The game without this
// layer (or with WCPRIVSHIPS=0) loads such a game as the hull's own ship with what the added ship carried.
bool priv_ships_hook(Bit16u ip, Bit16u codeSeg, Bit16u loadSeg) {
    enum { kStub262 = 0x69E2 };
    const PhysPt stack = SegPhys(ss) + reg_sp;
    switch (ip) {
    case kShipsRecordLoad:
        if (codeSeg != (Bit16u)(loadSeg + kStub262)) return false;
        {
            // (the word's high byte: the added ship's id, and bit 7 the Bolt Reflector on an Orion)
            const int word = mem_readb(SegPhys(ds) + (Bit16u)(mem_readw(stack + 4) + 1));
            const int id = word & 0x7F;
            const bool reflector = (word & 0x80) && reflector_hull(mem_readb(SegPhys(ds) + mem_readw(stack + 4)));
            if (reflector != g_reflector) wclog(1, "Privateer: bolt reflector: the game loaded has %s", reflector ? "one fitted" : "none");
            g_reflector = reflector;
            const PrivAddedShip *s = ship_by_id(id);
            hold_end();
            if (s && mem_readb(SegPhys(ds) + mem_readw(stack + 4)) != s->hull) s = 0;
            if ((s ? s->id : 0) != g_ship) wclog(1, "Privateer: added ships: the game loaded is %s%s", s ? "a " : "one of the game's own ships", s ? s->name : "");
            g_ship = g_tre.on && s ? s->id : 0;
        }
        return true;
    case kShipsRecordStored: {
        // (mov al,[6560] / mov [si+8],al / pop si / pop bp / retf)
        static const Bit8u code[] = { 0x5E, 0x5D, 0xCB };
        static const Bit8u before[] = { 0xA0, 0x60, 0x65, 0x88, 0x44, 0x08 };
        if (!code_is(code, sizeof(code))) return false;
        for (size_t i = 0; i < sizeof(before); i++) if (mem_readb(SegPhys(cs) + reg_ip - sizeof(before) + i) != before[i]) return false;
        const PrivAddedShip *s = priv_added_ship();
        const Bit8u word = (Bit8u)((s && g_ship == s->id ? s->id : 0) | (g_reflector && reflector_hull(mem_readb(SegPhys(ds) + reg_si)) ? 0x80 : 0));
        if (word) mem_writeb(SegPhys(ds) + (Bit16u)(reg_si + 1), word);
        if (word & 0x80) wclog(1, "Privateer: bolt reflector: told in the game's record (its word's high byte %02X)", word);
        return true;
    }
    case kShipsHoldSet: {
        static const Bit8u code[] = { 0x55, 0x8B, 0xEC, 0x56, 0x8B, 0x76, 0x06, 0x8A, 0x46, 0x08, 0xB4, 0x00, 0x8B, 0xD8, 0x83, 0xFB, 0x03 };
        if (!code_is(code, sizeof(code))) return false;
        hold_hook(0);
        return true;
    }
    case kShipsHoldPlain:
    case kShipsHoldMore: {
        static const Bit8u code[] = { 0x55, 0x8B, 0xEC, 0x56, 0x8B, 0x76, 0x06, 0xC6, 0x44, 0x0A };
        if (!code_is(code, sizeof(code)) || mem_readb(SegPhys(cs) + reg_ip + 10) != (ip == kShipsHoldMore ? 1 : 0)) return false;
        hold_hook(ip == kShipsHoldMore ? 2 : 1);
        return true;
    }
    case kShipsHoldRead: {
        // (the game knows the Centurion's 50 and 75 only -- anything else is its error 7024: ours are told as those)
        static const Bit8u code[] = { 0x55, 0x8B, 0xEC, 0x56, 0x57, 0x8B, 0x76, 0x06, 0x8B, 0x7E, 0x08, 0x8A, 0x46, 0x0A };
        if (!code_is(code, sizeof(code))) return false;
        const PrivAddedShip *s = priv_added_ship();
        if (s && mem_readb(stack + 8) == s->hull && s->hull == 2) {
            const Bit16u size = mem_readw(stack + 6);
            if (size == s->hold) mem_writew(stack + 6, 50);
            else if (size == s->hold + s->holdMore) mem_writew(stack + 6, 75);
        }
        return true;
    }
    case kShipsHoldSize: {
        static const Bit8u code[] = { 0x8B, 0xC2, 0x5E, 0x5D, 0xCB };
        if (!code_is(code, sizeof(code))) return false;
        // (a sale asks what the ship it sells holds, before it is anybody's)
        const PrivAddedShip *s = g_sale.active && !g_sale.accepted ? ship_by_id(g_sale.ship) : priv_added_ship();
        if (s && mem_readb(SegPhys(ss) + reg_bp + 8) == s->hull) {
            reg_dx = (Bit16u)(s->hold + (mem_readb(SegPhys(ds) + (Bit16u)(reg_si + 0x28)) ? s->holdMore : 0));
        }
        return true;
    }
    case kShipsSaleEntry: {
        static const Bit8u code[] = { 0x55, 0x8B, 0xEC, 0x81, 0xEC, 0x86, 0x00, 0x56, 0x57, 0x8B, 0x76, 0x06, 0xC7, 0x46, 0xFE, 0x00, 0x00 };
        if (!code_is(code, sizeof(code))) return false;
        sale_begin();
        return true;
    }
    case kShipsSaleSame: {
        // (cmp al,[bp+8] / jnz +3 / jmp ...: the same hull is "you fly one already")
        static const Bit8u code[] = { 0x3A, 0x46, 0x08, 0x75, 0x03, 0xE9 };
        if (!g_sale.active || !code_is(code, sizeof(code))) return false;
        if (reg_al == mem_readb(SegPhys(ss) + reg_bp + 8) && g_sale.owner != g_sale.ship) reg_al = 0xFF;    // (the same hull, another ship)
        return true;
    }
    case kShipsSalePrice: {
        static const Bit8u code[] = { 0x66, 0x8B, 0x46, 0xFC, 0x66, 0x0F, 0xA4, 0xC2, 0x10, 0xC9, 0xCB };
        if (!g_sale.active || !code_is(code, sizeof(code))) return false;
        const PrivAddedShip *s = ship_by_id((++g_sale.prices & 1) ? g_sale.owner : g_sale.ship);
        if (s && mem_readb(SegPhys(ss) + reg_bp + 6) == s->hull) mem_writed(SegPhys(ss) + (Bit16u)(reg_bp - 4), (Bit32u)s->price);
        return true;
    }
    case kShipsSaleAccept: {
        static const Bit8u code[] = { 0xA0, 0x5E, 0x65, 0x88, 0x46, 0xF0, 0x8A, 0x46, 0x08, 0xA2, 0x5E, 0x65 };
        if (!g_sale.active || !code_is(code, sizeof(code))) return false;
        const PrivAddedShip *s = ship_by_id(g_sale.ship);
        g_sale.accepted = true;
        hold_end();
        g_ship = s ? s->id : 0;
        if (g_reflector) wclog(1, "Privateer: bolt reflector: traded in with the ship");
        g_reflector = false;                    // (an extra of the ship traded in)
        wclog(1, "Privateer: added ships: bought, %s%s", s ? "a " : "one of the game's own ships", s ? s->name : "");
        return true;
    }
    case kShipsSaleEnd: {
        static const Bit8u code[] = { 0x5F, 0x5E, 0xC9, 0xCB };
        if (!g_sale.active || !code_is(code, sizeof(code))) return false;
        sale_end();
        return true;
    }
    case kShipsBayPlace: {
        // The upgrade bay (ovr287:13E1) offers what is in hand every place of the HULL's bay: a record each (the
        // mount, what is on it, buying or selling), [BP+0E] the item in hand and [BP-0B] whether this place will do (the turret's
        // places need the turret).  A Stiletto would be offered the Centurion's four gun mounts and both its
        // launcher mounts, and a gun on a mount the ship has not is the game's error 6482 at the next launch.  At
        // the test (cmp byte [bp-0B],0 / jnz): a place the added ship has not will not do.
        static const Bit8u code[] = { 0x80, 0x7E, 0xF5, 0x00, 0x75, 0x03, 0xE9 };
        if (!code_is(code, sizeof(code))) return false;
        const PrivAddedShip *s = priv_added_ship();
        if (!s) return true;
        const PhysPt ss_ = SegPhys(ss), ds_ = SegPhys(ds);
        const Bit16u rec = mem_readw(ds_ + (Bit16u)(mem_readw(ss_ + (Bit16u)(reg_bp - 2)) + 2));
        const int mount = mem_readb(ds_ + rec), item = mem_readb(ss_ + (Bit16u)(reg_bp + 0x0E));
        bool has = true;
        if (item < kItemLauncher) {                     // (a gun)
            has = false;
            for (int m = 0; m < 5 && s->marks[m].mount >= 0; m++) if (s->marks[m].mount == mount) has = true;
        } else if (item <= kItemTractor) {              // (a missile or torpedo launcher, a tractor beam)
            has = false;
            for (int r = 0; r < 3 && s->launchers[r].was >= 0; r++) if (s->launchers[r].now == mount) has = true;
        }
        if (getenv("PRIVSHIPLOG")) wclog(1, "Privateer: added ships: the bay's place: mount %d kind %d for item %02X (args %02X %02X %02X), will do %d: %s", mount, mem_readb(ds_ + (Bit16u)(rec + 1)), item,
                                         mem_readb(ss_ + (Bit16u)(reg_bp + 8)), mem_readb(ss_ + (Bit16u)(reg_bp + 0x0A)), mem_readb(ss_ + (Bit16u)(reg_bp + 0x0C)),
                                         mem_readb(ss_ + (Bit16u)(reg_bp - 0x0B)), has ? "the ship's" : "not the ship's");
        if (!has) mem_writeb(ss_ + (Bit16u)(reg_bp - 0x0B), 0);
        return true;
    }
    case kShipsBayCount: {
        // No place left (the game itself asked only whether the HULL had room, ovr287:28A1): the mounting is left the
        // way a cancelled one is (ovr287:1FB6), and the purchase told so below.
        static const Bit8u code[] = { 0x80, 0x3E, 0xA4, 0x09, 0x01, 0x76 };
        if (!code_is(code, sizeof(code))) return false;
        g_bayFull = false;
        if (!priv_added_ship() || priv_r8(0x09A4) != 0) return true;
        static const Bit8u cancel[] = { 0xFF, 0x76, 0x08, 0x0E, 0xE8 };            // (push [bp+8] / push cs / call ovr287:1880)
        for (size_t i = 0; i < sizeof(cancel); i++) if (mem_readb(SegPhys(cs) + 0x1FB6 + i) != cancel[i]) return true;
        g_bayFull = true;
        reg_ip = 0x1FB6;
        return true;
    }
    case kShipsBayDone: {
        // ... and the purchase returns what it does when the hull has no room (2: the dealer's "NO ROOM ON SHIP")
        static const Bit8u code[] = { 0x88, 0x46, 0xFF, 0x80, 0x7E, 0xFF, 0x00, 0x75 };
        static const Bit8u full[] = { 0xB0, 0x02, 0x5F, 0x5E, 0xC9, 0xCB };         // (ovr287:31CD: mov al,2 / pop di / pop si / leave / retf)
        if (!g_bayFull || !code_is(code, sizeof(code))) return false;
        g_bayFull = false;
        for (size_t i = 0; i < sizeof(full); i++) if (mem_readb(SegPhys(cs) + 0x31CD + i) != full[i]) return true;
        reg_ip = 0x31CD;
        return true;
    }
    case kShipsBayBuy: {
        // The purchase (ovr287:3186(item's node, room)), its frame made: the item's record is [[SI+4]+1] (+1 its
        // number, +0x1E the price).  The game's own answers: 0 bought ("Thank You"), 1 "INSUFFICIENT CREDIT", 2 "NO
        // ROOM ON SHIP" -- each a mov al / pop di / pop si / leave / retf of the routine, gone to from here.
        static const Bit8u code[] = { 0xC6, 0x46, 0xFE, 0x00, 0xC7, 0x46, 0xFC, 0x00, 0x00, 0x8B, 0x5C, 0x04 };
        if (!code_is(code, sizeof(code))) return false;
        notice_restore();
        const PhysPt ds_ = SegPhys(ds);
        const Bit16u rec = mem_readw(ds_ + (Bit16u)(mem_readw(ds_ + (Bit16u)(reg_si + 4)) + 1));
        if (mem_readb(ds_ + (Bit16u)(rec + 1)) != kItemReflector) return true;
        const Bit32s price = (Bit32s)mem_readd(ds_ + (Bit16u)(rec + 0x1E)), credits = (Bit32s)priv_r32(0x655A);
        int answer = 0;
        const char *why = "bought";
        if (g_reflector) { answer = 2; why = "one is fitted"; }
        else if (!base_shield4()) { answer = 2; why = "no shield generator 4 or better"; }
        else if (!reflector_offered()) { answer = 2; why = "not this ship's, or a hard room"; }
        else if (price > credits) { answer = 1; why = "too dear"; }
        static const Bit16u to[3] = { 0x3664, 0x31AE, 0x31CD };
        const Bit8u ret[] = { 0xB0, (Bit8u)answer, 0x5F, 0x5E, 0xC9, 0xCB };
        for (size_t i = 0; i < sizeof(ret); i++) {
            if (mem_readb(SegPhys(cs) + to[answer] + i) != ret[i]) {
                wclog(1, "Privateer: bolt reflector: the purchase's code is not as expected: left to the game");
                return true;
            }
        }
        if (answer == 0) {
            mem_writed(ds_ + 0x655A, (Bit32u)(credits - price));
            g_reflector = true;
        } else if (answer == 2 && !g_reflector && reflector_offered()) {
            notice_put();
        }
        wclog(1, "Privateer: bolt reflector: asked for at %d credits with %d in hand: %s", price, credits, why);
        reg_ip = to[answer];
        return true;
    }
    case kShipsHoldPlainEnd:
    case kShipsHoldMoreEnd: {
        static const Bit8u code[] = { 0x5E, 0x5D, 0xCB };
        if (g_hullHeld < 0 || !code_is(code, sizeof(code))) return false;
        hold_end();
        return true;
    }
    }
    return false;
}

// At seg214:03DF, the IFF reader's (reader near, index dword): a table's row sought.  The flight's set-up
// (ovr262:07AF) reads the player's ship's appearance and cockpit from APPRCOCK.IFF's row of the HULL (the call that
// returns to ovr262:0941, told by the bytes there: add sp,6 / push 1 / push 'ASHP').  For an added ship the row is
// its own: the appearance (the ship in space, its mounts and flight numbers by SKELETON.IFF) and the cockpit follow.
void priv_ships_table_seek() {
    const PhysPt stack = SegPhys(ss) + reg_sp;
    if (mem_readw(stack) != 0x0941) return;
    static const Bit8u after[] = { 0x83, 0xC4, 0x06, 0x6A, 0x01, 0x66, 0x68, 'A', 'S', 'H', 'P' };
    const PhysPt ret = ((PhysPt)mem_readw(stack + 2) << 4) + 0x0941;
    for (size_t i = 0; i < sizeof(after); i++) if (mem_readb(ret + i) != after[i]) return;
    const PrivAddedShip *s = priv_added_ship();
    if (!s || !g_tre.on) return;
    const Bit32u row = mem_readd(stack + 6);
    if ((int)row != s->hull) {
        wclog(1, "Privateer: added ships: the flight asks for hull %u's cockpit, not the %s's hull %d: left alone", row, s->name, s->hull);
        return;
    }
    mem_writed(stack + 6, (Bit32u)(g_gameRows + (int)(s - kShips)));
    wclog(1, "Privateer: added ships: the flight's ship is the %s (APPRCOCK.IFF's row %d, not the hull's %u)", s->name, g_gameRows + (int)(s - kShips), row);
}

}
