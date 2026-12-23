/*
 *  Privateer 2: the Kilrathi ships' files, made from the game's own on the player's drive C (docs/privateer2.md).
 *
 *  The user, 2026-12-22: "figure out how to reassemble the shipped ships to make Kilrathi ships"; the Krant is ML1B
 *  "with the wings turned backwards", "earthy brown and some red painted highlights"; the Dralthi the one called K3:
 *  ML03's two lobes flattened and rounded to half discs either side of an open channel ("the wings have to leave a
 *  solid line of sight"), the Krant's fuselage and canopy between them, flattened, its nose pulled back ("the cockpit
 *  needs to be near the engine in the middle").
 *
 *  SPACEGEO.IFF and SPACETEX.IFF are archives (BIGF: a size, a count, the index's size, all big-endian, then for
 *  each file its place, its size and its name).  A model is a FORM BR3D: 3VTS and 3FCS the counts, VERS 40 bytes a
 *  vertex (x, y, z, u, v, two zeros, the normal), FACS 36 a face (three vertices, three edges, a zero dword, 0xFFFF,
 *  a zero word, the normal, the plane's distance), FMTS a 32-byte material name a face, then a FORM BMAT a material
 *  (MNAM its name, MINF, MSNM its shade table, MCMP its picture); the three big chunks are "Def!", the size, the
 *  packed size, a zlib stream.  KILGEO.IFF is SPACEGEO.IFF and krant_d1.iff and dralt_d1.iff; KILTEX.IFF is
 *  SPACETEX.IFF and kiltab.iff, a shade table (256 wide, 64 shades) that turns the donors' pictures brown by their
 *  brightness and their red, orange and yellow paint red (made from the flight's palette by scripts/p2ships/tex.py:
 *  the table is here packed, wcnet_p2_kiltab.inc).  Nothing of the game's is in this file: the two models are made
 *  again on every machine from that machine's own game.
 */
#include <math.h>
#include <string.h>
#include <string>
#include <vector>
#include <map>
#include <algorithm>
#include "wcnet_p2.h"
#include "wcnet_log.h"
#include "dos_inc.h"

namespace wc {
namespace {

typedef std::vector<Bit8u> Bytes;

// ---- inflate (RFC 1951) and a stored zlib stream ----------------------------------------------------------------
struct Bits {
    const Bit8u *p; size_t n, at; Bit32u hold; int have; bool bad;
    Bits(const Bit8u *d, size_t len) : p(d), n(len), at(0), hold(0), have(0), bad(false) {}
    Bit32u get(int count) {
        while (have < count) {
            if (at >= n) { bad = true; return 0; }
            hold |= (Bit32u)p[at++] << have; have += 8;
        }
        const Bit32u v = hold & ((1u << count) - 1);
        hold >>= count; have -= count;
        return count ? v : 0;
    }
};
struct Huff {
    Bit16u count[16], symbol[288];
    void build(const Bit8u *lengths, int n) {
        memset(count, 0, sizeof count);
        for (int i = 0; i < n; i++) count[lengths[i]]++;
        count[0] = 0;
        Bit16u offs[16]; offs[1] = 0;
        for (int i = 1; i < 15; i++) offs[i + 1] = (Bit16u)(offs[i] + count[i]);
        for (int i = 0; i < n; i++) if (lengths[i]) symbol[offs[lengths[i]]++] = (Bit16u)i;
    }
    int decode(Bits &b) const {
        int code = 0, first = 0, index = 0;
        for (int len = 1; len <= 15; len++) {
            code |= (int)b.get(1);
            if (b.bad) return -1;
            const int c = count[len];
            if (code - c < first) return symbol[index + (code - first)];
            index += c; first += c; first <<= 1; code <<= 1;
        }
        return -1;
    }
};
bool inflate_raw(const Bit8u *in, size_t n, Bytes &out, size_t limit) {
    static const Bit16u lbase[29] = { 3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,51,59,67,83,99,115,131,163,195,227,258 };
    static const Bit8u lext[29] = { 0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,3,3,3,3,4,4,4,4,5,5,5,5,0 };
    static const Bit16u dbase[30] = { 1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,257,385,513,769,1025,1537,2049,3073,4097,6145,8193,12289,16385,24577 };
    static const Bit8u dext[30] = { 0,0,0,0,1,1,2,2,3,3,4,4,5,5,6,6,7,7,8,8,9,9,10,10,11,11,12,12,13,13 };
    static const Bit8u order[19] = { 16,17,18,0,8,7,9,6,10,5,11,4,12,3,13,2,14,1,15 };
    Bits b(in, n);
    for (;;) {
        const int last = (int)b.get(1), type = (int)b.get(2);
        if (b.bad) return false;
        if (type == 0) {
            b.hold = 0; b.have = 0;
            if (b.at + 4 > n) return false;
            const size_t len = in[b.at] | (in[b.at + 1] << 8);
            b.at += 4;
            if (b.at + len > n || out.size() + len > limit) return false;
            out.insert(out.end(), in + b.at, in + b.at + len);
            b.at += len;
        } else if (type == 1 || type == 2) {
            Huff lit, dist;
            Bit8u lengths[320];
            if (type == 1) {
                for (int i = 0; i < 144; i++) lengths[i] = 8;
                for (int i = 144; i < 256; i++) lengths[i] = 9;
                for (int i = 256; i < 280; i++) lengths[i] = 7;
                for (int i = 280; i < 288; i++) lengths[i] = 8;
                lit.build(lengths, 288);
                for (int i = 0; i < 30; i++) lengths[i] = 5;
                dist.build(lengths, 30);
            } else {
                const int nlen = (int)b.get(5) + 257, ndist = (int)b.get(5) + 1, ncode = (int)b.get(4) + 4;
                if (b.bad || nlen > 286 || ndist > 30) return false;
                memset(lengths, 0, sizeof lengths);
                for (int i = 0; i < ncode; i++) lengths[order[i]] = (Bit8u)b.get(3);
                Huff cl; cl.build(lengths, 19);
                int i = 0;
                Bit8u all[320]; memset(all, 0, sizeof all);
                while (i < nlen + ndist) {
                    const int sym = cl.decode(b);
                    if (sym < 0) return false;
                    if (sym < 16) all[i++] = (Bit8u)sym;
                    else {
                        int rep, val = 0;
                        if (sym == 16) { if (!i) return false; val = all[i - 1]; rep = 3 + (int)b.get(2); }
                        else if (sym == 17) rep = 3 + (int)b.get(3);
                        else rep = 11 + (int)b.get(7);
                        if (i + rep > nlen + ndist) return false;
                        while (rep--) all[i++] = (Bit8u)val;
                    }
                }
                lit.build(all, nlen);
                dist.build(all + nlen, ndist);
            }
            for (;;) {
                const int sym = lit.decode(b);
                if (sym < 0 || b.bad) return false;
                if (sym < 256) { if (out.size() >= limit) return false; out.push_back((Bit8u)sym); }
                else if (sym == 256) break;
                else {
                    if (sym - 257 >= 29) return false;
                    const int len = lbase[sym - 257] + (int)b.get(lext[sym - 257]);
                    const int ds = dist.decode(b);
                    if (ds < 0 || ds >= 30) return false;
                    const size_t back = dbase[ds] + b.get(dext[ds]);
                    if (back > out.size() || out.size() + len > limit) return false;
                    for (int k = 0; k < len; k++) out.push_back(out[out.size() - back]);
                }
            }
        } else return false;
        if (last) return !b.bad;
    }
}
bool unzlib(const Bit8u *in, size_t n, Bytes &out, size_t limit) {
    out.clear();
    return n > 6 && inflate_raw(in + 2, n - 2, out, limit);
}
void zlib_stored(const Bytes &in, Bytes &out) {
    out.push_back(0x78); out.push_back(0x01);
    size_t at = 0;
    do {
        const size_t len = std::min<size_t>(0xFFFF, in.size() - at);
        out.push_back(at + len == in.size() ? 1 : 0);
        out.push_back((Bit8u)len); out.push_back((Bit8u)(len >> 8));
        out.push_back((Bit8u)~len); out.push_back((Bit8u)(~len >> 8));
        out.insert(out.end(), in.begin() + at, in.begin() + at + len);
        at += len;
    } while (at < in.size());
    Bit32u a = 1, c = 0;
    for (size_t i = 0; i < in.size(); i++) { a = (a + in[i]) % 65521; c = (c + a) % 65521; }
    const Bit32u adler = (c << 16) | a;
    for (int k = 3; k >= 0; k--) out.push_back((Bit8u)(adler >> (8 * k)));
}

// ---- bytes ------------------------------------------------------------------------------------------------------
Bit32u be32(const Bit8u *p) { return ((Bit32u)p[0] << 24) | (p[1] << 16) | (p[2] << 8) | p[3]; }
Bit32u le32(const Bit8u *p) { return p[0] | (p[1] << 8) | (p[2] << 16) | ((Bit32u)p[3] << 24); }
void put_be32(Bytes &o, Bit32u v) { for (int k = 3; k >= 0; k--) o.push_back((Bit8u)(v >> (8 * k))); }
void put_le32(Bytes &o, Bit32u v) { for (int k = 0; k < 4; k++) o.push_back((Bit8u)(v >> (8 * k))); }
void put_le16(Bytes &o, Bit16u v) { o.push_back((Bit8u)v); o.push_back((Bit8u)(v >> 8)); }
void put_f(Bytes &o, float f) { Bit32u v; memcpy(&v, &f, 4); put_le32(o, v); }
float get_f(const Bit8u *p) { Bit32u v = le32(p); float f; memcpy(&f, &v, 4); return f; }
void chunk(Bytes &o, const char *tag, const Bytes &body) {
    o.insert(o.end(), tag, tag + 4);
    put_be32(o, (Bit32u)body.size());
    o.insert(o.end(), body.begin(), body.end());
    if (body.size() & 1) o.push_back(0);
}
Bytes deflated(const Bytes &body) {
    Bytes z, o;
    zlib_stored(body, z);
    o.insert(o.end(), "Def!", "Def!" + 4);
    put_le32(o, (Bit32u)body.size());
    put_le32(o, (Bit32u)z.size());
    o.insert(o.end(), z.begin(), z.end());
    return o;
}
bool undef(const Bit8u *p, size_t n, Bytes &out) {
    if (n < 12 || memcmp(p, "Def!", 4)) return false;
    const Bit32u size = le32(p + 4), packed = le32(p + 8);
    if (size > (4u << 20) || packed > n - 12) return false;
    return unzlib(p + 12, packed, out, size) && out.size() == size;
}

// ---- an archive -------------------------------------------------------------------------------------------------
struct BigFile { std::string name; Bit32u at, size; };
bool big_index(const Bytes &d, std::vector<BigFile> &files) {
    if (d.size() < 16 || memcmp(&d[0], "BIGF", 4)) return false;
    const Bit32u count = be32(&d[8]);
    size_t a = 16;
    for (Bit32u i = 0; i < count && i < 4096; i++) {
        if (a + 9 > d.size()) return false;
        BigFile f; f.at = be32(&d[a]); f.size = be32(&d[a + 4]);
        a += 8;
        while (a < d.size() && d[a]) f.name += (char)d[a++];
        a++;
        if ((size_t)f.at + f.size > d.size()) return false;
        files.push_back(f);
    }
    return files.size() == count;
}
// (the archive again, with files more at its end)
void big_with(const Bytes &d, const std::vector<BigFile> &files, const std::vector<std::pair<std::string, Bytes> > &more, Bytes &out) {
    size_t head = 16;
    for (size_t i = 0; i < files.size(); i++) head += 8 + files[i].name.size() + 1;
    for (size_t i = 0; i < more.size(); i++) head += 8 + more[i].first.size() + 1;
    Bytes index, data;
    Bit32u off = (Bit32u)head;
    for (size_t i = 0; i < files.size() + more.size(); i++) {
        const bool old = i < files.size();
        const std::string &name = old ? files[i].name : more[i - files.size()].first;
        const Bit32u size = old ? files[i].size : (Bit32u)more[i - files.size()].second.size();
        put_be32(index, off); put_be32(index, size);
        index.insert(index.end(), name.begin(), name.end()); index.push_back(0);
        if (old) data.insert(data.end(), d.begin() + files[i].at, d.begin() + files[i].at + size);
        else data.insert(data.end(), more[i - files.size()].second.begin(), more[i - files.size()].second.end());
        off += size;
    }
    out.clear();
    out.insert(out.end(), "BIGF", "BIGF" + 4);
    put_be32(out, off);
    put_be32(out, (Bit32u)(files.size() + more.size()));
    put_be32(out, (Bit32u)head);
    out.insert(out.end(), index.begin(), index.end());
    out.insert(out.end(), data.begin(), data.end());
}

// ---- a model ----------------------------------------------------------------------------------------------------
struct Material { std::string name; Bytes minf, msnm, mcmp; };
struct Model {
    std::vector<float> pos, uv;         // x, y, z a vertex; u, v
    std::vector<int> tri;               // three a face
    std::vector<int> fmat;              // a face's material (of mats)
    std::vector<Material> mats;
};
bool load_model(const Bit8u *d, size_t n, Model &m) {
    if (n < 12 || memcmp(d, "FORM", 4) || memcmp(d + 8, "BR3D", 4)) return false;
    size_t a = 12;
    unsigned nv = 0, nf = 0;
    Bytes vers, facs, fmts;
    while (a + 8 <= n) {
        const Bit32u size = be32(d + a + 4);
        const Bit8u *b = d + a + 8;
        if (a + 8 + size > n) return false;
        if (!memcmp(d + a, "3VTS", 4)) nv = b[0] | (b[1] << 8);
        else if (!memcmp(d + a, "3FCS", 4)) nf = b[0] | (b[1] << 8);
        else if (!memcmp(d + a, "VERS", 4)) { if (!undef(b, size, vers)) return false; }
        else if (!memcmp(d + a, "FACS", 4)) { if (!undef(b, size, facs)) return false; }
        else if (!memcmp(d + a, "FMTS", 4)) { if (!undef(b, size, fmts)) return false; }
        else if (!memcmp(d + a, "FORM", 4) && size >= 4 && !memcmp(b, "BMAT", 4)) {
            Material mat;
            size_t c = 4;
            while (c + 8 <= size) {
                const Bit32u s2 = be32(b + c + 4);
                if (c + 8 + s2 > size) return false;
                const Bytes body(b + c + 8, b + c + 8 + s2);
                if (!memcmp(b + c, "MNAM", 4)) mat.name = std::string((const char *)&body[0], strnlen((const char *)&body[0], body.size()));
                else if (!memcmp(b + c, "MINF", 4)) mat.minf = body;
                else if (!memcmp(b + c, "MSNM", 4)) mat.msnm = body;
                else if (!memcmp(b + c, "MCMP", 4)) mat.mcmp = body;
                c += 8 + s2 + (s2 & 1);
            }
            m.mats.push_back(mat);
        }
        a += 8 + size + (size & 1);
    }
    if (!nv || !nf || vers.size() != nv * 40u || facs.size() != nf * 36u || fmts.size() != nf * 32u) return false;
    for (unsigned i = 0; i < nv; i++) {
        for (int k = 0; k < 3; k++) m.pos.push_back(get_f(&vers[40 * i + 4 * k]));
        for (int k = 0; k < 2; k++) m.uv.push_back(get_f(&vers[40 * i + 12 + 4 * k]));
    }
    for (unsigned i = 0; i < nf; i++) {
        for (int k = 0; k < 3; k++) {
            const unsigned v = facs[36 * i + 2 * k] | (facs[36 * i + 2 * k + 1] << 8);
            if (v >= nv) return false;
            m.tri.push_back((int)v);
        }
        const std::string name((const char *)&fmts[32 * i], strnlen((const char *)&fmts[32 * i], 32));
        int found = -1;
        for (size_t k = 0; k < m.mats.size() && found < 0; k++) if (m.mats[k].name == name) found = (int)k;
        if (found < 0) return false;
        m.fmat.push_back(found);
    }
    return true;
}
float centre(const Model &m, int face, int axis) {
    return (m.pos[3 * m.tri[3 * face] + axis] + m.pos[3 * m.tri[3 * face + 1] + axis] + m.pos[3 * m.tri[3 * face + 2] + axis]) / 3.f;
}
// A piece: some faces of a donor, with their own copies of the vertices (as scripts/p2ships/kit.py's piece)
struct Piece {
    std::vector<float> pos, uv;
    std::vector<int> tri, fmat;
    const Model *donor;
    char prefix;
};
template <class Test> Piece take(const Model &m, char prefix, Test test) {
    Piece p; p.donor = &m; p.prefix = prefix;
    std::vector<int> remap(m.pos.size() / 3, -1);
    for (size_t f = 0; f < m.tri.size() / 3; f++) {
        const float c[3] = { centre(m, (int)f, 0), centre(m, (int)f, 1), centre(m, (int)f, 2) };
        if (!test(c)) continue;
        for (int k = 0; k < 3; k++) {
            const int v = m.tri[3 * f + k];
            if (remap[v] < 0) {
                remap[v] = (int)(p.pos.size() / 3);
                p.pos.insert(p.pos.end(), m.pos.begin() + 3 * v, m.pos.begin() + 3 * v + 3);
                p.uv.insert(p.uv.end(), m.uv.begin() + 2 * v, m.uv.begin() + 2 * v + 2);
            }
            p.tri.push_back(remap[v]);
        }
        p.fmat.push_back(m.fmat[f]);
    }
    return p;
}
void reverse_faces(Piece &p) { for (size_t f = 0; f < p.tri.size() / 3; f++) std::swap(p.tri[3 * f], p.tri[3 * f + 2]); }
void write_model(const std::vector<Piece> &pieces, const char *name, const char *tab, Bytes &out) {
    std::vector<double> P;
    std::vector<float> UV;
    std::vector<int> T;
    std::vector<std::string> fnames;
    std::vector<std::pair<std::string, const Material *> > mats;
    for (size_t i = 0; i < pieces.size(); i++) {
        const Piece &p = pieces[i];
        const int base = (int)(P.size() / 3);
        P.insert(P.end(), p.pos.begin(), p.pos.end());
        UV.insert(UV.end(), p.uv.begin(), p.uv.end());
        for (size_t k = 0; k < p.tri.size(); k++) T.push_back(base + p.tri[k]);
        for (size_t f = 0; f < p.fmat.size(); f++) {
            const Material *src = &p.donor->mats[p.fmat[f]];
            const std::string nm = (std::string(1, p.prefix) + src->name).substr(0, 31);
            bool have = false;
            for (size_t k = 0; k < mats.size() && !have; k++) have = mats[k].first == nm;
            if (!have) mats.push_back(std::make_pair(nm, src));
            fnames.push_back(nm);
        }
    }
    const size_t nv = P.size() / 3, nf = T.size() / 3;
    // (the faces' normals, and the vertices' from them: the pieces were turned and warped)
    std::vector<double> fn(3 * nf), vn(3 * nv, 0.0);
    for (size_t f = 0; f < nf; f++) {
        const double *a = &P[3 * T[3 * f]], *b = &P[3 * T[3 * f + 1]], *c = &P[3 * T[3 * f + 2]];
        const double u[3] = { b[0] - a[0], b[1] - a[1], b[2] - a[2] }, v[3] = { c[0] - a[0], c[1] - a[1], c[2] - a[2] };
        fn[3 * f] = u[1] * v[2] - u[2] * v[1]; fn[3 * f + 1] = u[2] * v[0] - u[0] * v[2]; fn[3 * f + 2] = u[0] * v[1] - u[1] * v[0];
        for (int k = 0; k < 3; k++) for (int c2 = 0; c2 < 3; c2++) vn[3 * T[3 * f + k] + c2] += fn[3 * f + c2];
    }
    Bytes V, F, M;
    for (size_t i = 0; i < nv; i++) {
        double l = sqrt(vn[3 * i] * vn[3 * i] + vn[3 * i + 1] * vn[3 * i + 1] + vn[3 * i + 2] * vn[3 * i + 2]);
        if (l < 1e-12) l = 1;
        for (int k = 0; k < 3; k++) put_f(V, (float)P[3 * i + k]);
        put_f(V, UV[2 * i]); put_f(V, UV[2 * i + 1]); put_f(V, 0); put_f(V, 0);
        for (int k = 0; k < 3; k++) put_f(V, (float)(vn[3 * i + k] / l));
    }
    std::map<std::pair<int, int>, int> edges;
    for (size_t f = 0; f < nf; f++) {
        const int v[3] = { T[3 * f], T[3 * f + 1], T[3 * f + 2] };
        for (int k = 0; k < 3; k++) put_le16(F, (Bit16u)v[k]);
        for (int k = 0; k < 3; k++) {
            const std::pair<int, int> key(std::min(v[k], v[(k + 1) % 3]), std::max(v[k], v[(k + 1) % 3]));
            std::map<std::pair<int, int>, int>::iterator it = edges.find(key);
            if (it == edges.end()) it = edges.insert(std::make_pair(key, (int)edges.size())).first;
            put_le16(F, (Bit16u)it->second);
        }
        put_le32(F, 0); put_le16(F, 0xFFFF); put_le16(F, 0);
        double n[3] = { fn[3 * f], fn[3 * f + 1], fn[3 * f + 2] }, l = sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
        if (l < 1e-12) { n[0] = 0; n[1] = 1; n[2] = 0; l = 1; }
        for (int k = 0; k < 3; k++) n[k] /= l;
        for (int k = 0; k < 3; k++) put_f(F, (float)n[k]);
        put_f(F, (float)(n[0] * P[3 * v[0]] + n[1] * P[3 * v[0] + 1] + n[2] * P[3 * v[0] + 2]));
        Bytes nm(32, 0);
        memcpy(&nm[0], fnames[f].c_str(), fnames[f].size());
        M.insert(M.end(), nm.begin(), nm.end());
    }
    Bytes body, b;
    body.insert(body.end(), "BR3D", "BR3D" + 4);
    b.assign(14, 0); memcpy(&b[0], name, std::min<size_t>(13, strlen(name))); chunk(body, "3DNM", b);
    b.assign(12, 0); chunk(body, "3PVT", b);
    b.clear(); put_le16(b, (Bit16u)nv); chunk(body, "3VTS", b);
    b.clear(); put_le16(b, (Bit16u)nf); chunk(body, "3FCS", b);
    b.clear(); put_le16(b, 0); chunk(body, "3FLG", b);
    chunk(body, "VERS", deflated(V)); chunk(body, "FACS", deflated(F)); chunk(body, "FMTS", deflated(M));
    b.clear(); put_le32(b, (Bit32u)mats.size()); chunk(body, "MATS", b);
    for (size_t i = 0; i < mats.size(); i++) {
        Bytes mb, nm(32, 0), tb(14, 0);
        mb.insert(mb.end(), "BMAT", "BMAT" + 4);
        memcpy(&nm[0], mats[i].first.c_str(), mats[i].first.size());
        memcpy(&tb[0], tab, std::min<size_t>(13, strlen(tab)));
        chunk(mb, "MNAM", nm); chunk(mb, "MINF", mats[i].second->minf); chunk(mb, "MSNM", tb); chunk(mb, "MCMP", mats[i].second->mcmp);
        chunk(body, "FORM", mb);
    }
    out.clear();
    out.insert(out.end(), "FORM", "FORM" + 4);
    put_be32(out, (Bit32u)body.size());
    out.insert(out.end(), body.begin(), body.end());
}

// ---- the two ships ----------------------------------------------------------------------------------------------
struct IsWing { bool operator()(const float *c) const { return fabsf(c[0]) > 1.2f && c[2] > 0.2f; } };
struct NotWing { bool operator()(const float *c) const { return !IsWing()(c); } };
struct BodyAft { bool operator()(const float *c) const { return !IsWing()(c) && c[2] >= -1.6f; } };
struct BodyNose { bool operator()(const float *c) const { return !IsWing()(c) && c[2] < -1.6f; } };
struct Lobe { bool operator()(const float *c) const { return c[0] > 0.80f; } };

// The Krant: ML1B, its wings turned fore and aft about z = 1.3
void make_krant(const Model &ml1b, Bytes &out) {
    std::vector<Piece> pieces;
    pieces.push_back(take(ml1b, 'K', NotWing()));
    Piece wings = take(ml1b, 'K', IsWing());
    for (size_t i = 0; i < wings.pos.size() / 3; i++) wings.pos[3 * i + 2] = 2 * 1.3f - wings.pos[3 * i + 2];
    reverse_faces(wings);
    pieces.push_back(wings);
    write_model(pieces, "krant_d1", "kiltab.tab", out);
}
// The Dralthi (K3): ML1B's fuselage and canopy 80% wide, 70% tall and long, the nose ahead of the canopy pulled back to
// 60%, set 1.1 aft and 0.12 down; ML03's lobe 42% as thick, its plan pulled to a half disc of radius 3.3 about
// z = 0.3 whose straight edge is 1.0 from the middle (the channel), and its mirror image
void make_dralthi(const Model &ml1b, const Model &ml03, Bytes &out) {
    std::vector<Piece> pieces;
    Piece aft = take(ml1b, 'D', BodyAft()), nose = take(ml1b, 'D', BodyNose());
    for (size_t i = 0; i < nose.pos.size() / 3; i++) nose.pos[3 * i + 2] = -1.6f + (nose.pos[3 * i + 2] + 1.6f) * 0.6f;
    Piece *body[2] = { &aft, &nose };
    for (int b = 0; b < 2; b++) {
        for (size_t i = 0; i < body[b]->pos.size() / 3; i++) {
            float *p = &body[b]->pos[3 * i];
            p[0] = p[0] * 0.8f; p[1] = p[1] * 0.7f - 0.12f; p[2] = p[2] * 0.7f + 1.1f;
        }
        pieces.push_back(*body[b]);
    }
    Piece lobe = take(ml03, 'D', Lobe());
    const size_t n = lobe.pos.size() / 3;
    if (n) {
        const float gap = 1.0f, R = 3.3f, zc = 0.3f, thick = 0.42f;
        float x0 = 1e30f, z0 = 1e30f, z1 = -1e30f;
        for (size_t i = 0; i < n; i++) { x0 = std::min(x0, lobe.pos[3 * i]); z0 = std::min(z0, lobe.pos[3 * i + 2]); z1 = std::max(z1, lobe.pos[3 * i + 2]); }
        // (the lobe's width along its length, in ten parts)
        float w[10];
        for (int b = 0; b < 10; b++) {
            const float lo = b / 10.f - 0.06f, hi = (b + 1) / 10.f + 0.06f;
            w[b] = 0.2f;
            for (size_t i = 0; i < n; i++) {
                const float t = (lobe.pos[3 * i + 2] - z0) / (z1 - z0);
                if (t >= lo && t <= hi) w[b] = std::max(w[b], lobe.pos[3 * i] - x0);
            }
        }
        for (size_t i = 0; i < n; i++) {
            float *p = &lobe.pos[3 * i];
            const float t = (p[2] - z0) / (z1 - z0);
            float f = (t - 0.05f) / 0.1f, wz;
            if (f <= 0) wz = w[0];
            else if (f >= 9) wz = w[9];
            else { const int k = (int)f; wz = w[k] + (w[k + 1] - w[k]) * (f - k); }
            const float zz = zc + (t * 2 - 1) * R;
            const float target = sqrtf(std::max(R * R - (zz - zc) * (zz - zc), (0.15f * R) * (0.15f * R)));
            p[0] = gap + std::min((p[0] - x0) / wz, 1.0f) * target;
            p[2] = zz;
            p[1] *= thick;
        }
    }
    pieces.push_back(lobe);
    Piece other = lobe;
    for (size_t i = 0; i < n; i++) other.pos[3 * i] = -other.pos[3 * i];
    reverse_faces(other);
    pieces.push_back(other);
    write_model(pieces, "dralt_d1", "kiltab.tab", out);
}

// The transport (the user's "M4 ... modified so the crates are still squarish", scripts/p2ships/transport.py): MDRE at
// 0.16 about its middle, the bow's front 35% drawn to a point (15% as wide at the tip, drawn out ahead), everything
// off the axis swept forward but the two boxes at the port side
struct AllFaces { bool operator()(const float *) const { return true; } };
void make_transport(const Model &mdre, Bytes &out) {
    Piece p = take(mdre, 'T', AllFaces());
    const size_t n = p.pos.size() / 3;
    float lo[3] = { 1e30f, 1e30f, 1e30f }, hi[3] = { -1e30f, -1e30f, -1e30f };
    for (size_t i = 0; i < n; i++) for (int k = 0; k < 3; k++) {
        p.pos[3 * i + k] *= 0.16f;
        lo[k] = std::min(lo[k], p.pos[3 * i + k]); hi[k] = std::max(hi[k], p.pos[3 * i + k]);
    }
    for (size_t i = 0; i < n; i++) for (int k = 0; k < 3; k++) p.pos[3 * i + k] -= (lo[k] + hi[k]) / 2;
    const float z0 = lo[2] - (lo[2] + hi[2]) / 2, z1 = hi[2] - (lo[2] + hi[2]) / 2, zt = z0 + 0.35f * (z1 - z0);
    for (size_t i = 0; i < n; i++) {
        float *v = &p.pos[3 * i];
        const float t = std::min(1.f, std::max(0.f, (zt - v[2]) / (zt - z0))), f = 1 - 0.85f * t;
        v[0] *= f; v[1] *= f; v[2] -= 0.25f * (z1 - z0) * 0.35f * t * t;
        const bool box = v[0] < -1.6f && v[2] > -9 && v[2] < 10;
        if (!box) v[2] += -0.7f * fabsf(v[0]) - 0.3f * fabsf(v[1]);
    }
    std::vector<Piece> pieces(1, p);
    write_model(pieces, "kiltr_d1", "kiltab2.tab", out);
}

static const Bit8u kKilTab2[] = {
#include "wcnet_p2_kiltab2.inc"
};
static const Bit8u kKilTab[] = {
#include "wcnet_p2_kiltab.inc"
};

// ---- drive C ----------------------------------------------------------------------------------------------------
bool read_file(const char *name, Bytes &out) {
    Bit16u h;
    if (!DOS_OpenFile(name, 0, &h)) return false;
    out.clear();
    for (;;) {
        Bit8u buf[0x4000];
        Bit16u got = sizeof buf;
        if (!DOS_ReadFile(h, buf, &got) || !got) break;
        out.insert(out.end(), buf, buf + got);
        if (out.size() > (16u << 20)) break;
    }
    DOS_CloseFile(h);
    return !out.empty();
}
bool write_file(const char *name, const Bytes &d) {
    Bit16u h;
    if (!DOS_CreateFile(name, 0, &h)) return false;
    size_t at = 0;
    bool ok = true;
    while (at < d.size() && ok) {
        Bit16u n = (Bit16u)std::min<size_t>(0x4000, d.size() - at);
        const Bit16u want = n;
        ok = DOS_WriteFile(h, const_cast<Bit8u *>(&d[at]), &n) && n == want;
        at += n;
    }
    DOS_CloseFile(h);
    return ok;
}
const BigFile *find(const std::vector<BigFile> &files, const char *name) {
    for (size_t i = 0; i < files.size(); i++) if (!strcasecmp(files[i].name.c_str(), name)) return &files[i];
    return NULL;
}
const char kStamp[] = "kil-v2.iff";     // (a file of the archive: which making this is; another name, made again)

}   // namespace

bool p2_unzlib(const Bit8u *in, size_t n, std::vector<Bit8u> &out, size_t limit) { return unzlib(in, n, out, limit); }

static const Bit8u kKilJobs[] = {
#include "wcnet_p2_kiljobs.inc"
};

// The Kilrathi jobs' mission file on drive C (scripts/p2ships/mkjobs.py made its bytes: all ours), written if it is
// not there or is another making's.  True: it is there.
bool p2_jobs_file() {
    Bytes have;
    if (read_file("C:\\KILJOBS.IFF", have) && have.size() == sizeof kKilJobs && !memcmp(&have[0], kKilJobs, sizeof kKilJobs)) return true;
    return write_file("C:\\KILJOBS.IFF", Bytes(kKilJobs, kKilJobs + sizeof kKilJobs));
}

// ---- a ship's pictures for the dealer ---------------------------------------------------------------------------
// The dealer shows a ship as seventeen pictures of it, turned from nose on to tail on and seen from above (BOOTH.IFF,
// FORM SHIP BUY_, a chunk a row).  A new ship's are drawn here from the player's own game: the model (SPACEGEO.IFF),
// its textures and their shade tables (SPACETEX.IFF), the flight's palette (SPACE.IFF, the STD_ form's SHP1 chunk,
// 768 six-bit values 4448 bytes in).  Flat shaded by the face, no perspective, 224 x 174 a picture: 0 = clear,
// else 0xFF000000 | red << 16 | green << 8 | blue.
struct Pixmap { int w, h; Bytes px; };
static bool load_pixmap(const Bytes &tex, const std::vector<BigFile> &tf, const Bytes &named, Pixmap &pm) {
    std::string name;
    for (size_t i = 0; i < named.size() && named[i] && named[i] != '.'; i++) name += (char)tolower(named[i]);
    if (name.empty()) return false;
    name += ".iff";
    const BigFile *f = find(tf, name.c_str());
    if (!f || f->size < 12) return false;
    Bytes pmif;
    pm.px.clear();
    for (size_t c = 12; c + 8 <= f->size;) {
        const Bit8u *q = &tex[f->at + c];
        const Bit32u size = be32(q + 4);
        if (c + 8 + size > f->size) return false;
        if (!memcmp(q, "PMIF", 4)) pmif.assign(q + 8, q + 8 + size);
        else if (!memcmp(q, "PMDT", 4)) { if (!undef(q + 8, size, pm.px)) return false; }
        c += 8 + size + (size & 1);
    }
    if (pmif.size() < 10 || pm.px.empty()) return false;
    pm.h = pmif[8] | (pmif[9] << 8);
    if (pm.h <= 0 || pm.px.size() % (size_t)pm.h) return false;
    pm.w = (int)(pm.px.size() / (size_t)pm.h);
    return pm.w > 0;
}
bool p2_ship_pictures(const char *file, float size, std::vector<Bit32u> &out) {
    enum { W = 224, H = 174, N = 17 };
    Bytes geo, tex, space;
    if (!read_file("C:\\SPACEGEO.IFF", geo) || !read_file("C:\\SPACETEX.IFF", tex) || !read_file("C:\\SPACE.IFF", space)) return false;
    std::vector<BigFile> gf, tf;
    if (!big_index(geo, gf) || !big_index(tex, tf)) return false;
    const BigFile *mf = find(gf, file);
    Model m;
    if (!mf || !load_model(&geo[mf->at], mf->size, m)) return false;
    // (the palette)
    Bytes shp;
    if (space.size() < 0x30 || memcmp(&space[0x18], "SHP1", 4) || !undef(&space[0x20], std::min<size_t>(be32(&space[0x1C]), space.size() - 0x20), shp)
        || shp.size() < 4448 + 768) return false;
    Bit32u pal[256];
    for (int i = 0; i < 256; i++) {
        const Bit8u *c = &shp[4448 + 3 * i];
        if (c[0] > 63 || c[1] > 63 || c[2] > 63) return false;
        pal[i] = ((Bit32u)(c[0] * 255 / 63) << 16) | ((Bit32u)(c[1] * 255 / 63) << 8) | (Bit32u)(c[2] * 255 / 63);
    }
    std::vector<Pixmap> pix(m.mats.size()), tab(m.mats.size());
    std::vector<char> hasPix(m.mats.size()), hasTab(m.mats.size());
    for (size_t k = 0; k < m.mats.size(); k++) {
        hasPix[k] = load_pixmap(tex, tf, m.mats[k].mcmp, pix[k]);
        hasTab[k] = load_pixmap(tex, tf, m.mats[k].msnm, tab[k]) && tab[k].w == 256;
    }
    const size_t nv = m.pos.size() / 3, nf = m.tri.size() / 3;
    float lo[3] = { 1e30f, 1e30f, 1e30f }, hi[3] = { -1e30f, -1e30f, -1e30f };
    for (size_t i = 0; i < nv; i++) for (int k = 0; k < 3; k++) lo[k] = std::min(lo[k], m.pos[3 * i + k]), hi[k] = std::max(hi[k], m.pos[3 * i + k]);
    const float mid[3] = { (lo[0] + hi[0]) / 2, (lo[1] + hi[1]) / 2, (lo[2] + hi[2]) / 2 };
    float rad = 1e-6f;
    for (size_t i = 0; i < nv; i++) {
        float d = 0;
        for (int k = 0; k < 3; k++) d += (m.pos[3 * i + k] - mid[k]) * (m.pos[3 * i + k] - mid[k]);
        rad = std::max(rad, sqrtf(d));
    }
    const float scale = size / rad, el = 0.66f, ce = cosf(el), se = sinf(el);
    const float light[3] = { -0.35f, -0.55f, 0.76f };      // (in the picture's own space: x right, y down, z to the eye)
    out.assign((size_t)N * W * H, 0);
    std::vector<float> zb((size_t)W * H), sx(nv), sy(nv), sz(nv);
    for (int fr = 0; fr < N; fr++) {
        const float a = (float)fr * 3.14159265f / (N - 1), ca = cosf(a), sa = sinf(a);
        for (size_t i = 0; i < nv; i++) {
            const float x = m.pos[3 * i] - mid[0], y = m.pos[3 * i + 1] - mid[1], z = m.pos[3 * i + 2] - mid[2];
            const float x1 = -(x * ca + z * sa), z1 = -x * sa + z * ca;
            sx[i] = 108.f + scale * x1;
            sy[i] = 87.f + scale * (-z1 * se - y * ce);
            sz[i] = scale * (-z1 * ce + y * se);
        }
        std::fill(zb.begin(), zb.end(), -1e30f);
        Bit32u *img = &out[(size_t)fr * W * H];
        for (size_t f = 0; f < nf; f++) {
            const int i0 = m.tri[3 * f], i1 = m.tri[3 * f + 1], i2 = m.tri[3 * f + 2];
            const float ux = sx[i1] - sx[i0], uy = sy[i1] - sy[i0], uz = sz[i1] - sz[i0], vx = sx[i2] - sx[i0], vy = sy[i2] - sy[i0], vz = sz[i2] - sz[i0];
            const float nx = uy * vz - uz * vy, ny = uz * vx - ux * vz, nz = ux * vy - uy * vx, nl = sqrtf(nx * nx + ny * ny + nz * nz);
            if (nl < 1e-9f) continue;
            const float shade = 0.34f + 0.66f * fabsf((nx * light[0] + ny * light[1] + nz * light[2]) / nl);
            const int mat = m.fmat[f];
            const Pixmap &pm = pix[mat], &tb = tab[mat];
            const Bit8u *row = hasTab[mat] ? &tb.px[(size_t)std::min(tb.h - 1, (int)(shade * (float)(tb.h - 1))) * 256] : NULL;
            const float den = (sy[i1] - sy[i2]) * (sx[i0] - sx[i2]) + (sx[i2] - sx[i1]) * (sy[i0] - sy[i2]);
            if (fabsf(den) < 1e-9f) continue;
            const int x0 = std::max(0, (int)floorf(std::min(sx[i0], std::min(sx[i1], sx[i2])))), x1 = std::min(W - 1, (int)ceilf(std::max(sx[i0], std::max(sx[i1], sx[i2]))));
            const int y0 = std::max(0, (int)floorf(std::min(sy[i0], std::min(sy[i1], sy[i2])))), y1 = std::min(H - 1, (int)ceilf(std::max(sy[i0], std::max(sy[i1], sy[i2]))));
            for (int y = y0; y <= y1; y++) for (int x = x0; x <= x1; x++) {
                const float gx = (float)x + 0.5f, gy = (float)y + 0.5f;
                const float w0 = ((sy[i1] - sy[i2]) * (gx - sx[i2]) + (sx[i2] - sx[i1]) * (gy - sy[i2])) / den;
                const float w1 = ((sy[i2] - sy[i0]) * (gx - sx[i2]) + (sx[i0] - sx[i2]) * (gy - sy[i2])) / den, w2 = 1 - w0 - w1;
                if (w0 < 0 || w1 < 0 || w2 < 0) continue;
                const float z = w0 * sz[i0] + w1 * sz[i1] + w2 * sz[i2];
                if (z <= zb[(size_t)y * W + x]) continue;
                Bit32u rgb;
                if (hasPix[mat]) {
                    float u = w0 * m.uv[2 * i0] + w1 * m.uv[2 * i1] + w2 * m.uv[2 * i2], v = w0 * m.uv[2 * i0 + 1] + w1 * m.uv[2 * i1 + 1] + w2 * m.uv[2 * i2 + 1];
                    u -= floorf(u); v -= floorf(v);
                    const Bit8u texel = pm.px[(size_t)std::min(pm.h - 1, (int)(v * (float)(pm.h - 1))) * pm.w + std::min(pm.w - 1, (int)(u * (float)(pm.w - 1)))];
                    rgb = pal[row ? row[texel] : texel];
                    if (!row) rgb = ((Bit32u)((float)((rgb >> 16) & 255) * shade) << 16) | ((Bit32u)((float)((rgb >> 8) & 255) * shade) << 8) | (Bit32u)((float)(rgb & 255) * shade);
                } else {
                    const Bit32u g = (Bit32u)(150.f * shade);
                    rgb = (g << 16) | (g << 8) | g;
                }
                zb[(size_t)y * W + x] = z;
                img[(size_t)y * W + x] = 0xFF000000u | rgb;
            }
        }
    }
    wclog(1, "Privateer 2: %s drawn for the dealer (%u faces, %u materials, %.0f pixels from its middle to its farthest point)", file, (unsigned)nf, (unsigned)m.mats.size(), size);
    return true;
}

// The two archives on drive C, made if they are not there (or are an older making's).  True: both are there.
bool p2_ships_files() {
    Bytes geo, tex;
    if (read_file("C:\\KILGEO.IFF", geo) && DOS_FileExists("C:\\KILTEX.IFF")) {
        std::vector<BigFile> have;
        if (big_index(geo, have) && find(have, kStamp)) return true;
    }
    if (!read_file("C:\\SPACEGEO.IFF", geo) || !read_file("C:\\SPACETEX.IFF", tex)) return false;
    std::vector<BigFile> gf, tf;
    if (!big_index(geo, gf) || !big_index(tex, tf)) { wclog(1, "Privateer 2: SPACEGEO.IFF or SPACETEX.IFF is not the archive it should be: no Kilrathi"); return false; }
    const BigFile *a = find(gf, "ml1b_d1.iff"), *b = find(gf, "ml03_d1.iff"), *g = find(tf, "game.iff"), *c = find(gf, "mdre_d1.iff"),
                  *g2 = find(tf, "c-b-gr-y.iff");
    Model ml1b, ml03, mdre;
    if (!a || !b || !c || !g || !g2 || !load_model(&geo[a->at], a->size, ml1b) || !load_model(&geo[b->at], b->size, ml03)
        || !load_model(&geo[c->at], c->size, mdre)) {
        wclog(1, "Privateer 2: the donors' models (ml1b_d1, ml03_d1, mdre_d1) are not read: no Kilrathi");
        return false;
    }
    std::vector<std::pair<std::string, Bytes> > more(4);
    more[3].first = "kiltr_d1.iff"; make_transport(mdre, more[3].second);
    more[0].first = "krant_d1.iff"; make_krant(ml1b, more[0].second);
    more[1].first = "dralt_d1.iff"; make_dralthi(ml1b, ml03, more[1].second);
    more[2].first = kStamp; more[2].second.assign(4, 0);
    Bytes out;
    big_with(geo, gf, more, out);
    if (!write_file("C:\\KILGEO.IFF", out)) return false;
    // (the shade tables: the donor table's own header, our 256 x 64 values -- the fighters' from the table `game`, the
    // transport's from `c-b-gr-y`, which MDRE's textures are made for)
    std::vector<std::pair<std::string, Bytes> > tmore(2);
    for (int k = 0; k < 2; k++) {
        const BigFile *src = k ? g2 : g;
        Bytes table;
        if (!unzlib(k ? kKilTab2 : kKilTab, k ? sizeof kKilTab2 : sizeof kKilTab, table, 16384) || table.size() != 16384) return false;
        Bytes pmif;
        for (size_t c = 12; c + 8 <= src->size;) {
            const Bit8u *p = &tex[src->at + c];
            const Bit32u size = be32(p + 4);
            if (!memcmp(p, "PMIF", 4) && c + 8 + size <= src->size) pmif.assign(p + 8, p + 8 + size);
            c += 8 + size + (size & 1);
        }
        if (pmif.empty()) return false;
        Bytes body, form;
        body.insert(body.end(), "BRPM", "BRPM" + 4);
        chunk(body, "PMIF", pmif);
        chunk(body, "PMDT", deflated(table));
        form.insert(form.end(), "FORM", "FORM" + 4);
        put_be32(form, (Bit32u)body.size());
        form.insert(form.end(), body.begin(), body.end());
        tmore[k].first = k ? "kiltab2.iff" : "kiltab.iff"; tmore[k].second = form;
    }
    big_with(tex, tf, tmore, out);
    if (!write_file("C:\\KILTEX.IFF", out)) return false;
    wclog(1, "Privateer 2: the Kilrathi ships' files made on drive C from the game's own: KILGEO.IFF (the Krant %u bytes, the Dralthi %u, the transport %u), KILTEX.IFF",
          (unsigned)more[0].second.size(), (unsigned)more[1].second.size(), (unsigned)more[3].second.size());
    return true;
}

}   // namespace wc
