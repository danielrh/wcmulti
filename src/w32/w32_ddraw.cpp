/*
 *  The Win32 layer: DirectDraw (w32.h).  Surfaces are emulated memory; the
 *  primary surface is shown by copying it into the emulated S3's memory in the
 *  VESA mode of its size (8 bits: the DAC holds the palette).
 */
#include "w32.h"
#include "regs.h"
#include "vga.h"
#include "inout.h"
#include "../ints/int10.h"
#include <string.h>
#include <algorithm>

#define ARG(i) c.arg(i)

enum { DD_OK = 0, DDERR_GENERIC = 0x80004005, E_NOINTERFACE = 0x80004002, DDERR_INVALIDPARAMS = 0x80070057,
       DDERR_NOTFOUND = 0x887600FF, DDERR_UNSUPPORTED = 0x80004001 };

enum Kind { K_DD, K_SURF, K_PAL, K_CLIP };
struct Obj {
	Kind kind;
	Bit32u refs;
	// surfaces
	int w, h, bpp, pitch;
	Bit32u mem, caps;
	int back;          // the attached back buffer's object
	int pal;           // its palette's object
	bool primary;
	Bit32u ckey_lo, ckey_hi; bool has_ckey;
	// palettes
	Bit32u entries[256];
	// the COM interfaces made for it (one per vtable)
	std::map<Bit32u, Bit32u> faces;
};
static std::vector<Obj> objs;
static int primary_obj = -1;
static int disp_w = 640, disp_h = 480, disp_bpp = 8;
static bool dirty = false;
static Bit32u vt_dd = 0, vt_dd2 = 0, vt_surf = 0, vt_surf2 = 0, vt_surf3 = 0, vt_pal = 0, vt_clip = 0;
static Bit32u com_next = W32_COM;
static bool exclusive = false;        // DDSCL_EXCLUSIVE: the primary surface is the screen, else the window (GDI)

// The window's picture (what GDI and the movies draw): 640x480, 0x00RRGGBB.
static const int GDI_W = 640, GDI_H = 480;
static std::vector<Bit32u> gdi_fb(GDI_W * GDI_H, 0);
static bool gdi_dirty = false;
Bit32u *W32_GdiPixels(int &w, int &h) { w = GDI_W; h = GDI_H; return &gdi_fb[0]; }
void W32_GdiDirty() { gdi_dirty = true; }
static bool gdi_mode = false;        // FlipToGDISurface: GDI's picture shows until the next Flip
bool W32_GdiShown() { return !exclusive || primary_obj < 0 || gdi_mode; }

static Bit32u com_alloc(Bit32u bytes) { Bit32u a = com_next; com_next += (bytes + 15) & ~15u; return a; }

static Bit32u face(int idx, Bit32u vt) {
	Obj &o = objs[idx];
	std::map<Bit32u, Bit32u>::iterator it = o.faces.find(vt);
	if (it != o.faces.end()) return it->second;
	Bit32u p = W32_HeapAlloc(16);
	mem_writed(p, vt); mem_writed(p + 4, (Bit32u)idx); mem_writed(p + 8, 0x44445733);
	o.faces[vt] = p;
	return p;
}
static int obj_of(Bit32u iface) {
	if (!iface || mem_readd(iface + 8) != 0x44445733) return -1;
	Bit32u i = mem_readd(iface + 4);
	return i < objs.size() ? (int)i : -1;
}
static int new_obj(Kind k) {
	Obj o; o.kind = k; o.refs = 1; o.w = o.h = o.bpp = o.pitch = 0; o.mem = 0; o.caps = 0; o.back = -1; o.pal = -1;
	o.primary = false; o.has_ckey = false; o.ckey_lo = o.ckey_hi = 0;
	for (int i = 0; i < 256; i++) o.entries[i] = 0;
	objs.push_back(o);
	return (int)objs.size() - 1;
}

// ---------------------------------------------------------------- the screen

static Bit16u vesa_mode(int w, int h, int bpp) {
	if (bpp == 8) {
		if (w == 320 && h == 200) return 0x13;
		if (w == 640 && h == 400) return 0x100;
		if (w == 640 && h == 480) return 0x101;
		if (w == 800 && h == 600) return 0x103;
		if (w == 1024 && h == 768) return 0x105;
	} else if (bpp == 16) {
		if (w == 320 && h == 200) return 0x10E;
		if (w == 640 && h == 480) return 0x111;
		if (w == 800 && h == 600) return 0x114;
	} else if (bpp == 32) {
		if (w == 640 && h == 480) return 0x112;
	}
	return 0;
}

static int cur_mode_w = 0, cur_mode_h = 0, cur_mode_bpp = 0;
static Bit32u dac_now[256];
static bool dac_valid = false;
void W32_ScreenSize(int w, int h);

void W32_DisplayMode(int w, int h, int bpp) {
	if (w == cur_mode_w && h == cur_mode_h && bpp == cur_mode_bpp) return;
	Bit16u m = vesa_mode(w, h, bpp);
	if (!m) { W32_Log("no VESA mode for %dx%dx%d", w, h, bpp); return; }
	if (m < 0x100) INT10_SetVideoMode(m); else VESA_SetSVGAMode(m);
	dac_valid = false;   // (a mode set loads the BIOS's palette)
	cur_mode_w = w; cur_mode_h = h; cur_mode_bpp = bpp;
	W32_ScreenSize(w, h);
	W32_Log("display %dx%d %d bits (mode %X)", w, h, bpp, m);
}

// The palette through the DAC's ports, as a program sets it (VGA_DAC_SetEntry updates only the 16 attribute colours'
// translation: the 256-colour picture would keep the old ones).  6 bits a colour, as the VGA has them.
static void set_dac(const Bit32u *pal) {
	if (dac_valid && !memcmp(dac_now, pal, sizeof dac_now)) return;
	IO_WriteB(0x3c8, 0);
	for (int i = 0; i < 256; i++) {
		Bit32u e = pal[i];
		IO_WriteB(0x3c9, (Bit8u)((e & 0xff) >> 2));
		IO_WriteB(0x3c9, (Bit8u)(((e >> 8) & 0xff) >> 2));
		IO_WriteB(0x3c9, (Bit8u)(((e >> 16) & 0xff) >> 2));
	}
	memcpy(dac_now, pal, sizeof dac_now);
	dac_valid = true;
}

static void present() {
	if (primary_obj < 0 || !exclusive || gdi_mode) return;
	Obj &p = objs[primary_obj];
	W32_DisplayMode(p.w, p.h, p.bpp);
	if (p.bpp == 8 && p.pal >= 0) set_dac(objs[p.pal].entries);
	int bytes = p.w * (p.bpp / 8);
	Bit8u *dst = vga.mem.linear;
	Bit32u room = vga.vmemsize;
	for (int y = 0; y < p.h; y++) {
		Bit32u off = (Bit32u)(y * bytes);
		if (off + bytes > room) break;
		MEM_BlockRead(p.mem + (Bit32u)(y * p.pitch), dst + off, (Bitu)bytes);
	}
	dirty = false;
}

// The primary surface as a PPM file (the test aid's !shot).
bool W32_Screenshot(const std::string &path) {
	if (W32_GdiShown()) {
		FILE *f = fopen(path.c_str(), "wb");
		if (!f) return false;
		fprintf(f, "P6\n%d %d\n255\n", GDI_W, GDI_H);
		for (int i = 0; i < GDI_W * GDI_H; i++) { Bit32u v = gdi_fb[i]; fputc((v >> 16) & 255, f); fputc((v >> 8) & 255, f); fputc(v & 255, f); }
		fclose(f);
		return true;
	}
	Obj &p = objs[primary_obj];
	FILE *f = fopen(path.c_str(), "wb");
	if (!f) return false;
	fprintf(f, "P6\n%d %d\n255\n", p.w, p.h);
	for (int y = 0; y < p.h; y++) {
		for (int x = 0; x < p.w; x++) {
			Bit32u at = p.mem + (Bit32u)(y * p.pitch);
			Bit8u r, g, b;
			if (p.bpp == 8) {
				Bit32u e = p.pal >= 0 ? objs[p.pal].entries[mem_readb(at + x)] : 0;
				r = (Bit8u)e; g = (Bit8u)(e >> 8); b = (Bit8u)(e >> 16);
			} else if (p.bpp == 16) {
				Bit16u v = mem_readw(at + 2 * x);
				r = (Bit8u)(((v >> 11) & 31) * 255 / 31); g = (Bit8u)(((v >> 5) & 63) * 255 / 63); b = (Bit8u)((v & 31) * 255 / 31);
			} else {
				Bit32u v = mem_readd(at + 4 * x);
				r = (Bit8u)(v >> 16); g = (Bit8u)(v >> 8); b = (Bit8u)v;
			}
			fputc(r, f); fputc(g, f); fputc(b, f);
		}
	}
	fclose(f);
	return true;
}

static void present_gdi() {
	W32_DisplayMode(GDI_W, GDI_H, 32);
	Bit32u room = vga.vmemsize;
	if ((Bit32u)(GDI_W * GDI_H * 4) <= room) memcpy(vga.mem.linear, &gdi_fb[0], GDI_W * GDI_H * 4);
	gdi_dirty = false;
}

void W32_DisplayTick() {
	if (W32_GdiShown()) { if (gdi_dirty) present_gdi(); }
	else if (dirty) present();
}

// ---------------------------------------------------------------- IDirectDraw

static void fill_pixfmt(Bit32u p, int bpp) {
	for (int i = 0; i < 32; i += 4) mem_writed(p + i, 0);
	mem_writed(p, 32);
	if (bpp == 8) { mem_writed(p + 4, 0x40 | 0x20); mem_writed(p + 12, 8); }   // RGB | PALETTEINDEXED8
	else {
		mem_writed(p + 4, 0x40); mem_writed(p + 12, bpp);
		if (bpp == 16) { mem_writed(p + 16, 0xF800); mem_writed(p + 20, 0x07E0); mem_writed(p + 24, 0x001F); }
		else { mem_writed(p + 16, 0xFF0000); mem_writed(p + 20, 0xFF00); mem_writed(p + 24, 0xFF); }
	}
}

static void fill_desc(Bit32u d, const Obj &s) {
	Bit32u size = mem_readd(d);
	if (size < 108) size = 108;
	for (Bit32u i = 0; i < size; i += 4) mem_writed(d + i, 0);
	mem_writed(d, size);
	mem_writed(d + 4, 0x1 | 0x2 | 0x4 | 0x8 | 0x1000 | 0x800);
	mem_writed(d + 8, s.h); mem_writed(d + 12, s.w); mem_writed(d + 16, s.pitch);
	mem_writed(d + 20, s.back >= 0 ? 1 : 0);
	mem_writed(d + 36, s.mem);
	fill_pixfmt(d + 72, s.bpp);
	mem_writed(d + 104, s.caps);
}

static void dd_QueryInterface(W32Call &c) {
	int o = obj_of(ARG(0));
	Bit32u iid = mem_readd(ARG(1));
	if (o < 0) { c.ret = E_NOINTERFACE; return; }
	Bit32u vt = 0;
	if (objs[o].kind == K_DD) vt = iid == 0xB3A6F3E0 ? vt_dd2 : iid == 0x6C14DB80 ? vt_dd : 0;
	else if (objs[o].kind == K_SURF) vt = iid == 0x57805885 ? vt_surf2 : iid == 0xDA044E00 ? vt_surf3 : iid == 0x6C14DB81 ? vt_surf : 0;
	if (!vt) { W32_Log("QueryInterface %08X: none", iid); c.ret = E_NOINTERFACE; mem_writed(ARG(2), 0); return; }
	objs[o].refs++;
	mem_writed(ARG(2), face(o, vt));
	c.ret = DD_OK;
}
static void com_AddRef(W32Call &c) { int o = obj_of(ARG(0)); c.ret = o >= 0 ? ++objs[o].refs : 0; }
static void com_Release(W32Call &c) {
	int o = obj_of(ARG(0));
	if (o < 0) { c.ret = 0; return; }
	if (objs[o].refs) objs[o].refs--;
	c.ret = objs[o].refs;
	if (!objs[o].refs && objs[o].kind == K_SURF && objs[o].mem) {
		if (o == primary_obj) primary_obj = -1;
		W32_FreePages(objs[o].mem); objs[o].mem = 0;
	}
}
static void dd_ok(W32Call &c) { c.ret = DD_OK; }
static void dd_unsupported(W32Call &c) { c.ret = DDERR_UNSUPPORTED; }

static void dd_SetCooperativeLevel(W32Call &c) {
	exclusive = (ARG(2) & 0x10) != 0;
	if (!exclusive) gdi_dirty = true;
	c.ret = DD_OK;
}
static void dd_SetDisplayMode(W32Call &c) {
	disp_w = ARG(1); disp_h = ARG(2); disp_bpp = ARG(3);
	W32_Log("SetDisplayMode %dx%dx%d", disp_w, disp_h, disp_bpp);
	W32_DisplayMode(disp_w, disp_h, disp_bpp);
	c.ret = vesa_mode(disp_w, disp_h, disp_bpp) ? DD_OK : DDERR_UNSUPPORTED;
}
static void dd_RestoreDisplayMode(W32Call &c) { c.ret = DD_OK; }
static void dd_GetDisplayMode(W32Call &c) {
	Obj s; s.w = disp_w; s.h = disp_h; s.bpp = disp_bpp; s.pitch = disp_w * disp_bpp / 8; s.mem = 0; s.back = -1; s.caps = 0;
	fill_desc(ARG(1), s);
	c.ret = DD_OK;
}
static void dd_GetCaps(W32Call &c) {
	for (int k = 1; k <= 2; k++) {
		Bit32u p = ARG(k);
		if (!p) continue;
		Bit32u size = mem_readd(p);
		if (size < 4 || size > 1024) size = 316;
		for (Bit32u i = 4; i < size; i += 4) mem_writed(p + i, 0);
		mem_writed(p + 4, 0x40 | 0x400 | 0x4000000);        // BLT, COLORKEY, BLTCOLORFILL
		mem_writed(p + 8, 0x1);                                // CAPS2: CERTIFIED
		mem_writed(p + 0x3c, 4 * 1024 * 1024);                 // vidmem total
		mem_writed(p + 0x40, 4 * 1024 * 1024);                 // vidmem free
	}
	c.ret = DD_OK;
}
static void dd_GetAvailableVidMem(W32Call &c) {
	if (ARG(2)) mem_writed(ARG(2), 4 * 1024 * 1024);
	if (ARG(3)) mem_writed(ARG(3), 4 * 1024 * 1024);
	c.ret = DD_OK;
}
static void dd_WaitForVerticalBlank(W32Call &c) { c.ret = DD_OK; }
static void dd_GetVerticalBlankStatus(W32Call &c) { if (ARG(1)) mem_writed(ARG(1), 1); c.ret = DD_OK; }
static void dd_GetScanLine(W32Call &c) { if (ARG(1)) mem_writed(ARG(1), 0); c.ret = DD_OK; }
static void dd_GetMonitorFrequency(W32Call &c) { if (ARG(1)) mem_writed(ARG(1), 60); c.ret = DD_OK; }
static void dd_FlipToGDISurface(W32Call &c) { if (!gdi_mode) gdi_dirty = true; gdi_mode = true; c.ret = DD_OK; }

static int make_surface(int w, int h, int bpp, Bit32u caps) {
	int o = new_obj(K_SURF);
	Obj &s = objs[o];
	s.w = w; s.h = h; s.bpp = bpp; s.pitch = ((w * bpp / 8) + 3) & ~3; s.caps = caps;
	s.mem = W32_AllocPages((Bit32u)(s.pitch * h) + 64);
	return o;
}

static void dd_CreateSurface(W32Call &c) {
	Bit32u d = ARG(1);
	Bit32u flags = mem_readd(d + 4), caps = (flags & 1) ? mem_readd(d + 104) : 0;
	int w = (flags & 4) ? (int)mem_readd(d + 12) : disp_w, h = (flags & 2) ? (int)mem_readd(d + 8) : disp_h;
	int bpp = disp_bpp;
	if (flags & 0x1000) { Bit32u pf = d + 72; if (mem_readd(pf + 4) & 0x20) bpp = 8; else bpp = mem_readd(pf + 12); }
	if (caps & 0x200) { w = disp_w; h = disp_h; bpp = disp_bpp; }
	int o = make_surface(w, h, bpp, caps | ((caps & 0x200) ? 0x20 | 0x4000 : 0x800));
	if (caps & 0x200) {
		objs[o].primary = true;
		primary_obj = o;
		Bit32u nb = (flags & 0x20) ? mem_readd(d + 20) : 0;
		if (nb) {
			int b = make_surface(w, h, bpp, 0x4 | 0x4000 | (caps & ~0x200u));
			objs[o].back = b;
		}
	}
	mem_writed(ARG(2), face(o, vt_surf));
	c.ret = DD_OK;
	W32_Log("CreateSurface %dx%d %d bits caps %08X%s -> %08X", w, h, bpp, caps, objs[o].back >= 0 ? " +back" : "", objs[o].mem);
}

static void dd_CreatePalette(W32Call &c) {
	int o = new_obj(K_PAL);
	Bit32u e = ARG(2);
	if (e) for (int i = 0; i < 256; i++) objs[o].entries[i] = mem_readd(e + 4 * i);
	mem_writed(ARG(3), face(o, vt_pal));
	c.ret = DD_OK;
}
static void dd_CreateClipper(W32Call &c) {
	int o = new_obj(K_CLIP);
	mem_writed(ARG(2), face(o, vt_clip));
	c.ret = DD_OK;
}

// EnumDisplayModes: one callback per mode, from the continuation.
static const int modes[][3] = { {320,200,8}, {640,400,8}, {640,480,8}, {800,600,8}, {640,480,16}, {800,600,16} };
static void enum_next(W32Call &c, Bit32u i) {
	const int nmodes = sizeof modes / sizeof modes[0];
	if (i >= (Bit32u)nmodes) { c.ret = DD_OK; return; }
	static Bit32u desc = 0;
	if (!desc) desc = W32_HeapAlloc(108);
	mem_writed(desc, 108);
	Obj s; s.w = modes[i][0]; s.h = modes[i][1]; s.bpp = modes[i][2]; s.pitch = s.w * s.bpp / 8; s.mem = 0; s.back = -1; s.caps = 0;
	fill_desc(desc, s);
	mem_writed(desc + 4, 0x1 | 0x2 | 0x4 | 0x8 | 0x1000);
	W32_Current()->cont.push_back(i + 1);
	Bit32u a[2] = { desc, ARG(3) };
	W32_CallGuest(c, ARG(4), 2, a, true);
}
static void dd_EnumDisplayModes(W32Call &c) { enum_next(c, 0); }
static void dd_EnumDisplayModes_cont(W32Call &c) {
	Bit32u i = W32_Current()->cont.back(); W32_Current()->cont.pop_back();
	if (c.ret == 0) { c.ret = DD_OK; return; }
	enum_next(c, i);
}

// ---------------------------------------------------------------- IDirectDrawSurface

static void s_GetAttachedSurface(W32Call &c) {
	int o = obj_of(ARG(0));
	if (o < 0 || objs[o].back < 0) { c.ret = DDERR_NOTFOUND; return; }
	objs[objs[o].back].refs++;
	Bit32u vt = mem_readd(ARG(0));
	mem_writed(ARG(2), face(objs[o].back, vt));
	c.ret = DD_OK;
}

static void s_Lock(W32Call &c) {
	int o = obj_of(ARG(0));
	if (o < 0 || !objs[o].mem) { c.ret = DDERR_GENERIC; return; }
	Obj &s = objs[o];
	Bit32u d = ARG(2);
	fill_desc(d, s);
	Bit32u r = ARG(1);
	if (r) {
		Bit32s x = (Bit32s)mem_readd(r), y = (Bit32s)mem_readd(r + 4);
		mem_writed(d + 36, s.mem + (Bit32u)(y * s.pitch + x * (s.bpp / 8)));
	}
	c.ret = DD_OK;
}
static void s_Unlock(W32Call &c) {
	int o = obj_of(ARG(0));
	if (o >= 0 && o == primary_obj) dirty = true;
	c.ret = DD_OK;
}
static void s_Flip(W32Call &c) {
	int o = obj_of(ARG(0));
	if (o < 0 || objs[o].back < 0) { c.ret = DDERR_GENERIC; return; }
	Obj &p = objs[o], &b = objs[p.back];
	std::swap(p.mem, b.mem);
	gdi_mode = false;
	present();
	// W32FPS=1: the flips a second, every five seconds
	static int fps_on = -1; static double since = 0; static int flips = 0;
	if (fps_on < 0) { const char *e = getenv("W32FPS"); fps_on = e && e[0] == '1'; }
	if (fps_on) {
		flips++;
		double now = W32_Now();
		if (now - since >= 5000) { W32_Log("%.1f frames a second (%.0f s)", flips * 1000.0 / (now - since), now / 1000); since = now; flips = 0; }
	}
	c.ret = DD_OK;
}

static Bit32u read_px(Bit32u at, int bytes) {
	return bytes == 1 ? mem_readb(at) : bytes == 2 ? mem_readw(at) : mem_readd(at);
}

// Blt and BltFast: colour fill, copies (stretched by nearest), the source's colour key.
static void blt(int dsti, Bit32s dx, Bit32s dy, Bit32s dw, Bit32s dh, int srci, Bit32s sx, Bit32s sy, Bit32s sw, Bit32s sh,
                bool fill, Bit32u color, bool keysrc) {
	Obj &d = objs[dsti];
	int bpp = d.bpp / 8;
	if (fill) {
		for (Bit32s y = std::max(0, dy); y < std::min<Bit32s>(dy + dh, d.h); y++) {
			Bit32u row = d.mem + (Bit32u)(y * d.pitch);
			for (Bit32s x = std::max(0, dx); x < std::min<Bit32s>(dx + dw, d.w); x++) {
				if (bpp == 1) mem_writeb(row + x, (Bit8u)color); else if (bpp == 2) mem_writew(row + 2 * x, (Bit16u)color); else mem_writed(row + 4 * x, color);
			}
		}
	} else {
		Obj &s = objs[srci];
		bool stretch = sw != dw || sh != dh;
		static std::vector<Bit8u> line;
		for (Bit32s y = 0; y < dh; y++) {
			Bit32s ty = dy + y;
			if (ty < 0 || ty >= d.h) continue;
			Bit32s fy = sy + (stretch ? (Bit32s)((Bit64s)y * sh / dh) : y);
			if (fy < 0 || fy >= s.h) continue;
			Bit32u srow = s.mem + (Bit32u)(fy * s.pitch), drow = d.mem + (Bit32u)(ty * d.pitch);
			if (!stretch && !keysrc && bpp == s.bpp / 8) {
				Bit32s x0 = std::max<Bit32s>(0, dx), x1 = std::min<Bit32s>(dx + dw, d.w);
				Bit32s sx0 = sx + (x0 - dx);
				if (x1 > x0 && sx0 >= 0 && sx0 + (x1 - x0) <= s.w) {
					line.resize((size_t)(x1 - x0) * bpp);
					MEM_BlockRead(srow + (Bit32u)(sx0 * bpp), &line[0], line.size());
					MEM_BlockWrite(drow + (Bit32u)(x0 * bpp), &line[0], line.size());
					continue;
				}
			}
			for (Bit32s x = 0; x < dw; x++) {
				Bit32s tx = dx + x;
				if (tx < 0 || tx >= d.w) continue;
				Bit32s fx = sx + (stretch ? (Bit32s)((Bit64s)x * sw / dw) : x);
				if (fx < 0 || fx >= s.w) continue;
				Bit32u v = read_px(srow + (Bit32u)(fx * bpp), bpp);
				if (keysrc && s.has_ckey && v >= s.ckey_lo && v <= s.ckey_hi) continue;
				if (bpp == 1) mem_writeb(drow + tx, (Bit8u)v); else if (bpp == 2) mem_writew(drow + 2 * tx, (Bit16u)v); else mem_writed(drow + 4 * tx, v);
			}
		}
	}
	if (dsti == primary_obj) dirty = true;
}

static void rect_or_all(Bit32u r, const Obj &o, Bit32s &x, Bit32s &y, Bit32s &w, Bit32s &h) {
	if (!r) { x = 0; y = 0; w = o.w; h = o.h; return; }
	x = (Bit32s)mem_readd(r); y = (Bit32s)mem_readd(r + 4);
	w = (Bit32s)mem_readd(r + 8) - x; h = (Bit32s)mem_readd(r + 12) - y;
}

static void s_Blt(W32Call &c) {
	int d = obj_of(ARG(0));
	if (d < 0) { c.ret = DDERR_INVALIDPARAMS; return; }
	Bit32u flags = ARG(4), fx = ARG(5);
	Bit32s dx, dy, dw, dh;
	rect_or_all(ARG(1), objs[d], dx, dy, dw, dh);
	if (flags & 0x400) {   // COLORFILL
		blt(d, dx, dy, dw, dh, -1, 0, 0, 0, 0, true, fx ? mem_readd(fx + 80) : 0, false);
		c.ret = DD_OK; return;
	}
	int s = obj_of(ARG(2));
	if (s < 0) { c.ret = DD_OK; return; }
	Bit32s sx, sy, sw, sh;
	rect_or_all(ARG(3), objs[s], sx, sy, sw, sh);
	blt(d, dx, dy, dw, dh, s, sx, sy, sw, sh, false, 0, (flags & 0x8000) != 0);
	c.ret = DD_OK;
}
static void s_BltFast(W32Call &c) {
	int d = obj_of(ARG(0)), s = obj_of(ARG(3));
	if (d < 0 || s < 0) { c.ret = DDERR_INVALIDPARAMS; return; }
	Bit32s sx, sy, sw, sh;
	rect_or_all(ARG(4), objs[s], sx, sy, sw, sh);
	blt(d, (Bit32s)ARG(1), (Bit32s)ARG(2), sw, sh, s, sx, sy, sw, sh, false, 0, (ARG(5) & 1) != 0);
	c.ret = DD_OK;
}
static void s_GetSurfaceDesc(W32Call &c) {
	int o = obj_of(ARG(0));
	if (o < 0) { c.ret = DDERR_INVALIDPARAMS; return; }
	fill_desc(ARG(1), objs[o]);
	c.ret = DD_OK;
}
static void s_GetCaps(W32Call &c) { int o = obj_of(ARG(0)); mem_writed(ARG(1), o >= 0 ? objs[o].caps : 0); c.ret = DD_OK; }
static void s_GetPixelFormat(W32Call &c) { int o = obj_of(ARG(0)); fill_pixfmt(ARG(1), o >= 0 ? objs[o].bpp : 8); c.ret = DD_OK; }
static void s_SetPalette(W32Call &c) {
	int o = obj_of(ARG(0)), p = obj_of(ARG(1));
	if (o >= 0) { objs[o].pal = p; if (o == primary_obj) dirty = true; }
	c.ret = DD_OK;
}
static void s_GetPalette(W32Call &c) {
	int o = obj_of(ARG(0));
	if (o < 0 || objs[o].pal < 0) { c.ret = 0x88760083; return; }   // DDERR_NOPALETTEATTACHED
	mem_writed(ARG(1), face(objs[o].pal, vt_pal));
	c.ret = DD_OK;
}
static void s_SetColorKey(W32Call &c) {
	int o = obj_of(ARG(0));
	if (o >= 0 && ARG(2)) { objs[o].has_ckey = true; objs[o].ckey_lo = mem_readd(ARG(2)); objs[o].ckey_hi = mem_readd(ARG(2) + 4); }
	c.ret = DD_OK;
}
static void s_GetColorKey(W32Call &c) {
	int o = obj_of(ARG(0));
	if (o < 0 || !objs[o].has_ckey) { c.ret = 0x88760095; return; }
	mem_writed(ARG(2), objs[o].ckey_lo); mem_writed(ARG(2) + 4, objs[o].ckey_hi);
	c.ret = DD_OK;
}
static void s_IsLost(W32Call &c) { c.ret = DD_OK; }
static void s_Restore(W32Call &c) { c.ret = DD_OK; }
static void s_GetFlipStatus(W32Call &c) { c.ret = DD_OK; }
static void s_GetBltStatus(W32Call &c) { c.ret = DD_OK; }
static void s_GetDC(W32Call &c) { mem_writed(ARG(1), 0xDC0D0000); c.ret = DD_OK; }
static void s_ReleaseDC(W32Call &c) { c.ret = DD_OK; }
static void s_GetDDInterface(W32Call &c) { mem_writed(ARG(1), 0); c.ret = DD_OK; }

// ---------------------------------------------------------------- IDirectDrawPalette

static void p_SetEntries(W32Call &c) {
	int o = obj_of(ARG(0));
	if (o < 0) { c.ret = DDERR_INVALIDPARAMS; return; }
	Bit32u start = ARG(2), n = ARG(3), e = ARG(4);
	for (Bit32u i = 0; i < n && start + i < 256; i++) objs[o].entries[start + i] = mem_readd(e + 4 * i);
	if (primary_obj >= 0 && objs[primary_obj].pal == o) {
		set_dac(objs[o].entries);
	}
	c.ret = DD_OK;
}
static void p_GetEntries(W32Call &c) {
	int o = obj_of(ARG(0));
	if (o < 0) { c.ret = DDERR_INVALIDPARAMS; return; }
	Bit32u start = ARG(2), n = ARG(3), e = ARG(4);
	for (Bit32u i = 0; i < n && start + i < 256; i++) mem_writed(e + 4 * i, objs[o].entries[start + i]);
	c.ret = DD_OK;
}
static void p_GetCaps(W32Call &c) { mem_writed(ARG(1), 0x4 | 0x40); c.ret = DD_OK; }

// ---------------------------------------------------------------- DirectDrawCreate

static void DirectDrawCreate(W32Call &c) {
	int o = new_obj(K_DD);
	mem_writed(ARG(1), face(o, vt_dd));
	c.ret = DD_OK;
	W32_Log("DirectDrawCreate");
}
static void DirectDrawEnumerateA(W32Call &c) { c.ret = DD_OK; }

// ---------------------------------------------------------------- the vtables

struct Method { const char *name; int nargs; W32Fn fn; W32Fn cont; };

static Bit32u make_vtable(const char *iface, const Method *m, int n) {
	Bit32u vt = com_alloc(4 * (Bit32u)n + 4);
	std::string dll = std::string("DDRAW.") + iface;
	for (int i = 0; i < n; i++) {
		W32_Register(dll.c_str(), m[i].name, m[i].nargs, m[i].fn ? m[i].fn : dd_unsupported, m[i].cont);
		mem_writed(vt + 4 * i, W32_ThunkFor(dll.c_str(), m[i].name));
	}
	return vt;
}

void W32_DDrawSetup() {
	objs.clear(); primary_obj = -1; com_next = W32_COM; cur_mode_w = cur_mode_h = cur_mode_bpp = 0; exclusive = false;
	std::fill(gdi_fb.begin(), gdi_fb.end(), 0); gdi_dirty = false;
	disp_w = 640; disp_h = 480; disp_bpp = 8; gdi_mode = false;
	static const Method dd[] = {
		{"QueryInterface",3,dd_QueryInterface,0}, {"AddRef",1,com_AddRef,0}, {"Release",1,com_Release,0},
		{"Compact",1,dd_ok,0}, {"CreateClipper",4,dd_CreateClipper,0}, {"CreatePalette",5,dd_CreatePalette,0},
		{"CreateSurface",4,dd_CreateSurface,0}, {"DuplicateSurface",3,0,0}, {"EnumDisplayModes",5,dd_EnumDisplayModes,dd_EnumDisplayModes_cont},
		{"EnumSurfaces",5,0,0}, {"FlipToGDISurface",1,dd_FlipToGDISurface,0}, {"GetCaps",3,dd_GetCaps,0},
		{"GetDisplayMode",2,dd_GetDisplayMode,0}, {"GetFourCCCodes",3,0,0}, {"GetGDISurface",2,0,0},
		{"GetMonitorFrequency",2,dd_GetMonitorFrequency,0}, {"GetScanLine",2,dd_GetScanLine,0},
		{"GetVerticalBlankStatus",2,dd_GetVerticalBlankStatus,0}, {"Initialize",2,dd_ok,0},
		{"RestoreDisplayMode",1,dd_RestoreDisplayMode,0}, {"SetCooperativeLevel",3,dd_SetCooperativeLevel,0},
		{"SetDisplayMode",4,dd_SetDisplayMode,0}, {"WaitForVerticalBlank",3,dd_WaitForVerticalBlank,0},
	};
	vt_dd = make_vtable("IDirectDraw", dd, sizeof dd / sizeof dd[0]);
	Method dd2[sizeof dd / sizeof dd[0] + 1];
	for (size_t i = 0; i < sizeof dd / sizeof dd[0]; i++) dd2[i] = dd[i];
	dd2[21].nargs = 6;
	Method gav = {"GetAvailableVidMem",4,dd_GetAvailableVidMem,0};
	dd2[sizeof dd / sizeof dd[0]] = gav;
	vt_dd2 = make_vtable("IDirectDraw2", dd2, sizeof dd2 / sizeof dd2[0]);

	static const Method sf[] = {
		{"QueryInterface",3,dd_QueryInterface,0}, {"AddRef",1,com_AddRef,0}, {"Release",1,com_Release,0},
		{"AddAttachedSurface",2,dd_ok,0}, {"AddOverlayDirtyRect",2,0,0}, {"Blt",6,s_Blt,0}, {"BltBatch",4,0,0},
		{"BltFast",6,s_BltFast,0}, {"DeleteAttachedSurface",3,dd_ok,0}, {"EnumAttachedSurfaces",3,0,0},
		{"EnumOverlayZOrders",4,0,0}, {"Flip",3,s_Flip,0}, {"GetAttachedSurface",3,s_GetAttachedSurface,0},
		{"GetBltStatus",2,s_GetBltStatus,0}, {"GetCaps",2,s_GetCaps,0}, {"GetClipper",2,0,0},
		{"GetColorKey",3,s_GetColorKey,0}, {"GetDC",2,s_GetDC,0}, {"GetFlipStatus",2,s_GetFlipStatus,0},
		{"GetOverlayPosition",3,0,0}, {"GetPalette",2,s_GetPalette,0}, {"GetPixelFormat",2,s_GetPixelFormat,0},
		{"GetSurfaceDesc",2,s_GetSurfaceDesc,0}, {"Initialize",3,dd_ok,0}, {"IsLost",1,s_IsLost,0},
		{"Lock",5,s_Lock,0}, {"ReleaseDC",2,s_ReleaseDC,0}, {"Restore",1,s_Restore,0}, {"SetClipper",2,dd_ok,0},
		{"SetColorKey",3,s_SetColorKey,0}, {"SetOverlayPosition",3,0,0}, {"SetPalette",2,s_SetPalette,0},
		{"Unlock",2,s_Unlock,0}, {"UpdateOverlay",6,0,0}, {"UpdateOverlayDisplay",2,0,0}, {"UpdateOverlayZOrder",3,0,0},
		{"GetDDInterface",2,s_GetDDInterface,0}, {"PageLock",2,dd_ok,0}, {"PageUnlock",2,dd_ok,0},
		{"SetSurfaceDesc",3,0,0},
	};
	vt_surf = make_vtable("IDirectDrawSurface", sf, 36);
	vt_surf2 = make_vtable("IDirectDrawSurface2", sf, 39);
	vt_surf3 = make_vtable("IDirectDrawSurface3", sf, 40);
	static const Method pl[] = {
		{"QueryInterface",3,0,0}, {"AddRef",1,com_AddRef,0}, {"Release",1,com_Release,0}, {"GetCaps",2,p_GetCaps,0},
		{"GetEntries",5,p_GetEntries,0}, {"Initialize",4,dd_ok,0}, {"SetEntries",5,p_SetEntries,0},
	};
	vt_pal = make_vtable("IDirectDrawPalette", pl, sizeof pl / sizeof pl[0]);
	static const Method cl[] = {
		{"QueryInterface",3,0,0}, {"AddRef",1,com_AddRef,0}, {"Release",1,com_Release,0}, {"GetClipList",4,0,0},
		{"GetHWnd",2,0,0}, {"Initialize",3,dd_ok,0}, {"IsClipListChanged",2,0,0}, {"SetClipList",3,dd_ok,0}, {"SetHWnd",3,dd_ok,0},
	};
	vt_clip = make_vtable("IDirectDrawClipper", cl, sizeof cl / sizeof cl[0]);
}

void W32_RegisterDDraw() {
	W32_Register("DWRAP.DLL", "DirectDrawCreate", 3, DirectDrawCreate);
	W32_Register("DWRAP.DLL", "DirectDrawEnumerateA", 2, DirectDrawEnumerateA);
}
