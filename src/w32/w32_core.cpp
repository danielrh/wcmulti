/*
 *  The Win32 layer's core: W32.COM, the PE loader, the thunks, the threads and
 *  the memory (w32.h).
 */
#include "w32.h"
#include "callback.h"
#include "cpu.h"
#include "regs.h"
#include "paging.h"
#include "pic.h"
#include "timer.h"
#include "dos_inc.h"
#include "programs.h"
#include "fpu.h"
#include "setup.h"
#include "../cpu/lazyflags.h"
#include "../ints/int10.h"
#include <stdarg.h>
#include <string.h>
#include <algorithm>

int w32_log = 0;
static bool active = false;
static Bitu cb_api, cb_cont, cb_sys, cb_exc;

void W32_Log(const char *fmt, ...) {
	char buf[1024];
	va_list ap; va_start(ap, fmt); vsnprintf(buf, sizeof buf, fmt, ap); va_end(ap);
	LOG_MSG("W32: %s", buf);
}

bool W32_Active() { return active; }

// ---------------------------------------------------------------- strings

std::string W32_ReadStr(Bit32u addr, size_t max) {
	std::string s;
	if (!addr) return s;
	for (size_t i = 0; i < max; i++) {
		Bit8u ch = mem_readb(addr + i);
		if (!ch) break;
		s += (char)ch;
	}
	return s;
}
void W32_WriteStr(Bit32u addr, const std::string &s, size_t max) {
	if (!addr || !max) return;
	size_t n = std::min(s.size(), max - 1);
	for (size_t i = 0; i < n; i++) mem_writeb(addr + i, (Bit8u)s[i]);
	mem_writeb(addr + n, 0);
}
std::string W32_ReadWStr(Bit32u addr, size_t max) {
	std::string s;
	if (!addr) return s;
	for (size_t i = 0; i < max; i++) {
		Bit16u ch = mem_readw(addr + 2 * i);
		if (!ch) break;
		s += (char)(ch < 256 ? ch : '?');
	}
	return s;
}

// ---------------------------------------------------------------- memory

static Bit32u mem_top = 0;
static std::vector<Bit8u> page_used;           // one per 4 KB page from W32_POOL
static std::map<Bit32u, Bit32u> page_allocs;   // address -> pages

Bit32u W32_MemTop() { return mem_top; }

Bit32u W32_FreeBytes() {
	Bit32u n = 0;
	for (size_t i = 0; i < page_used.size(); i++) if (!page_used[i]) n++;
	return n * 4096;
}

Bit32u W32_AllocPages(Bit32u bytes, Bit32u at) {
	Bit32u pages = (bytes + 4095) / 4096;
	if (!pages) pages = 1;
	size_t total = page_used.size();
	if (at) {
		if (at < W32_POOL || (at & 0xfff)) return 0;
		size_t first = (at - W32_POOL) / 4096;
		if (first + pages > total) return 0;
		for (size_t i = first; i < first + pages; i++) if (page_used[i]) return 0;
		for (size_t i = first; i < first + pages; i++) page_used[i] = 1;
		page_allocs[at] = pages;
		for (Bit32u i = 0; i < pages * 4096; i += 4) mem_writed(at + i, 0);
		return at;
	}
	// 64 KB aligned like Windows' allocations, first fit
	for (size_t first = 0; first + pages <= total; first += 16) {
		size_t i = first;
		while (i < first + pages && !page_used[i]) i++;
		if (i == first + pages) {
			for (i = first; i < first + pages; i++) page_used[i] = 1;
			Bit32u addr = W32_POOL + (Bit32u)first * 4096;
			page_allocs[addr] = pages;
			for (Bit32u j = 0; j < pages * 4096; j += 4) mem_writed(addr + j, 0);
			return addr;
		}
	}
	W32_Log("out of memory: %u bytes asked, %u free", bytes, W32_FreeBytes());
	return 0;
}

void W32_FreePages(Bit32u addr) {
	std::map<Bit32u, Bit32u>::iterator it = page_allocs.find(addr);
	if (it == page_allocs.end()) return;
	size_t first = (addr - W32_POOL) / 4096;
	for (size_t i = first; i < first + it->second; i++) page_used[i] = 0;
	page_allocs.erase(it);
}

static void mark_pages(Bit32u addr, Bit32u bytes) {
	if (addr < W32_POOL) return;
	size_t first = (addr - W32_POOL) / 4096, n = (bytes + 4095) / 4096;
	for (size_t i = first; i < first + n && i < page_used.size(); i++) page_used[i] = 1;
}

// The heap: blocks in 256 KB chunks of pages, 16-byte header {size, magic}.
static std::map<Bit32u, Bit32u> heap_free;      // address -> bytes (headers included)
static std::map<Bit32u, Bit32u> heap_used;      // user address -> user bytes
static const Bit32u HEAP_CHUNK = 256 * 1024;

Bit32u W32_HeapAlloc(Bit32u bytes, bool zero) {
	Bit32u need = ((bytes + 15) & ~15u) + 16;
	for (std::map<Bit32u, Bit32u>::iterator it = heap_free.begin(); it != heap_free.end(); ++it) {
		if (it->second >= need) {
			Bit32u at = it->first, have = it->second;
			heap_free.erase(it);
			if (have - need >= 32) heap_free[at + need] = have - need; else need = have;
			mem_writed(at, need);
			mem_writed(at + 4, 0x48454150);
			heap_used[at + 16] = bytes;
			if (zero) for (Bit32u i = 0; i < ((bytes + 3) & ~3u); i += 4) mem_writed(at + 16 + i, 0);
			return at + 16;
		}
	}
	Bit32u chunk = std::max(HEAP_CHUNK, (need + 0xffff) & ~0xffffu);
	Bit32u mem = W32_AllocPages(chunk);
	if (!mem) return 0;
	heap_free[mem] = chunk;
	return W32_HeapAlloc(bytes, zero);
}

void W32_HeapFree(Bit32u addr) {
	std::map<Bit32u, Bit32u>::iterator u = heap_used.find(addr);
	if (u == heap_used.end()) return;
	heap_used.erase(u);
	Bit32u at = addr - 16, size = mem_readd(at);
	heap_free[at] = size;
	// merge with the next and the previous
	std::map<Bit32u, Bit32u>::iterator it = heap_free.find(at), nx = it; ++nx;
	if (nx != heap_free.end() && it->first + it->second == nx->first) { it->second += nx->second; heap_free.erase(nx); }
	if (it != heap_free.begin()) {
		std::map<Bit32u, Bit32u>::iterator pv = it; --pv;
		if (pv->first + pv->second == it->first) { pv->second += it->second; heap_free.erase(it); }
	}
}

Bit32u W32_HeapSize(Bit32u addr) {
	std::map<Bit32u, Bit32u>::iterator u = heap_used.find(addr);
	return u == heap_used.end() ? 0 : u->second;
}

Bit32u W32_HeapReAlloc(Bit32u addr, Bit32u bytes) {
	if (!addr) return W32_HeapAlloc(bytes);
	Bit32u old = W32_HeapSize(addr);
	Bit32u n = W32_HeapAlloc(bytes);
	if (!n) return 0;
	for (Bit32u i = 0; i < std::min(old, bytes); i++) mem_writeb(n + i, mem_readb(addr + i));
	W32_HeapFree(addr);
	return n;
}

// ---------------------------------------------------------------- handles

struct HandleRec { W32HandleKind kind; void *obj; };
static std::map<Bit32u, HandleRec> handles;
static Bit32u next_handle = 0x100;

Bit32u W32_NewHandle(W32HandleKind kind, void *obj) {
	Bit32u h = next_handle; next_handle += 4;
	HandleRec r; r.kind = kind; r.obj = obj;
	handles[h] = r;
	return h;
}
W32HandleKind W32_HandleKind(Bit32u h) {
	std::map<Bit32u, HandleRec>::iterator it = handles.find(h);
	return it == handles.end() ? W32H_NONE : it->second.kind;
}
void *W32_HandleObj(Bit32u h) {
	std::map<Bit32u, HandleRec>::iterator it = handles.find(h);
	return it == handles.end() ? 0 : it->second.obj;
}
void W32_CloseHandle(Bit32u h) { handles.erase(h); }

// ---------------------------------------------------------------- the API table

static std::vector<W32Api> apis;
static std::map<std::string, size_t> api_index;   // "DLL!name"
static std::map<std::string, std::pair<int, W32Fn> > registered;   // before thunks exist
static std::map<std::string, W32Fn> registered_cont;

static std::string upper(std::string s) {
	for (size_t i = 0; i < s.size(); i++) s[i] = (char)toupper((unsigned char)s[i]);
	return s;
}

void W32_Register(const char *dll, const char *name, int nargs, W32Fn fn, W32Fn cont) {
	std::string key = upper(dll) + "!" + name;
	registered[key] = std::make_pair(nargs, fn);
	if (cont) registered_cont[key] = cont;
}

static void unknown_api(W32Call &c);
bool W32_Implemented(const W32Api *a) { return a && a->fn != unknown_api; }
static void unknown_api(W32Call &c) {
	const W32Api *a = W32_ApiAt(c.thunk);
	W32_Log("UNIMPLEMENTED %s!%s called from %08X; stopping", a ? a->dll.c_str() : "?", a ? a->name.c_str() : "?",
	        mem_readd(c.esp));
	W32_ExitProcess(0xdead);
	c.jumped = true;
}

static void write_thunk(size_t i) {
	W32Api &a = apis[i];
	Bit32u t = a.thunk;
	mem_writeb(t + 0, 0xFE); mem_writeb(t + 1, 0x38); mem_writew(t + 2, (Bit16u)cb_api);
	if (a.nargs > 0) { mem_writeb(t + 4, 0xC2); mem_writew(t + 5, (Bit16u)(a.nargs * 4)); }
	else { mem_writeb(t + 4, 0xC3); mem_writew(t + 5, 0x9090); }
	mem_writeb(t + 7, 0x90);
	mem_writeb(t + 8, 0xFE); mem_writeb(t + 9, 0x38); mem_writew(t + 10, (Bit16u)cb_cont);
	if (a.nargs > 0) { mem_writeb(t + 12, 0xC2); mem_writew(t + 13, (Bit16u)(a.nargs * 4)); }
	else { mem_writeb(t + 12, 0xC3); mem_writew(t + 13, 0x9090); }
	mem_writeb(t + 15, 0x90);
}

Bit32u W32_ThunkFor(const char *dll, const char *name) {
	std::string key = upper(dll) + "!" + name;
	std::map<std::string, size_t>::iterator it = api_index.find(key);
	if (it != api_index.end()) return apis[it->second].thunk;
	W32Api a;
	a.dll = upper(dll); a.name = name; a.calls = 0;
	std::map<std::string, std::pair<int, W32Fn> >::iterator r = registered.find(key);
	if (r != registered.end()) { a.nargs = r->second.first; a.fn = r->second.second; }
	else { a.nargs = 0; a.fn = unknown_api; if (w32_log) W32_Log("import %s has no implementation", key.c_str()); }
	std::map<std::string, W32Fn>::iterator rc = registered_cont.find(key);
	a.cont = rc != registered_cont.end() ? rc->second : 0;
	a.thunk = W32_THUNKS + (Bit32u)apis.size() * 16;
	if (a.thunk >= W32_THUNKS_END) E_Exit("W32: too many imports");
	apis.push_back(a);
	api_index[key] = apis.size() - 1;
	write_thunk(apis.size() - 1);
	return a.thunk;
}

const W32Api *W32_ApiAt(Bit32u thunk) {
	if (thunk < W32_THUNKS || thunk >= W32_THUNKS + apis.size() * 16) return 0;
	return &apis[(thunk - W32_THUNKS) / 16];
}

static std::string api_name(const W32Api &a) { return a.dll + "!" + a.name; }

Bit32u w32_api_serial = 0;

bool W32_SpinSleep(W32Call &c) {
	W32Thread *t = W32_Current();
	if (!t) return false;
	if (t->spin_serial + 1 == w32_api_serial) t->spin_streak++; else t->spin_streak = 0;
	t->spin_serial = w32_api_serial;
	if (t->spin_streak < 40) return false;
	t->spin_streak = 0;
	W32_Block(c, W32_SLEEP, 0, W32_Now() + 1);
	return c.blocked;
}

static void pay_cycle_debt();
static Bitu api_entry() {
	Bit32u t = reg_eip - 4;
	if (t < W32_THUNKS || t >= W32_THUNKS + apis.size() * 16) { W32_Log("bad api entry at %08X", reg_eip); return CBRET_NONE; }
	W32Api &a = apis[(t - W32_THUNKS) / 16];
	a.calls++;
	w32_api_serial++;
	W32Call c;
	c.esp = reg_esp; c.ret = 0; c.ret_edx = reg_edx; c.blocked = false; c.jumped = false; c.thunk = t;
	if (w32_log && (w32_log > 2 || a.calls <= 20)) {
		W32_Log("[%u] %s(%08X %08X %08X %08X) from %08X", W32_Current() ? W32_Current()->id : 0, api_name(a).c_str(),
		        c.arg(0), c.arg(1), c.arg(2), c.arg(3), mem_readd(c.esp));
	}
	a.fn(c);
	if (!c.blocked && !c.jumped) {
		reg_eax = c.ret;
		reg_edx = c.ret_edx;
		if (w32_log > 1 && a.calls <= 20) W32_Log("  -> %08X", c.ret);
	}
	pay_cycle_debt();
	return CBRET_NONE;
}

// The time a call takes on the machine the program was made for: emulated cycles owed, taken from the CPU's slices as
// the calls come (a handler's work is otherwise nearly free in emulated time: a program that draws in a loop with no
// clock of its own, WC4's rooms with a whole-window StretchDIBits each time round, would stop the emulated clock).
static double cycle_debt = 0;
void W32_ChargeMs(double ms) {
	cycle_debt += ms * (double)CPU_CycleMax;
	const double cap = 50.0 * (double)CPU_CycleMax;          // (at most 50 ms owed)
	if (cycle_debt > cap) cycle_debt = cap;
}
static void pay_cycle_debt() {
	if (cycle_debt < 1) return;
	Bit32s take = CPU_Cycles > 0 ? (Bit32s)std::min<double>(cycle_debt, (double)CPU_Cycles) : 0;
	CPU_Cycles -= take;
	cycle_debt -= take;
	if (cycle_debt >= 1 && CPU_CycleLeft > 0) {
		take = (Bit32s)std::min<double>(cycle_debt, (double)CPU_CycleLeft);
		CPU_CycleLeft -= take;
		cycle_debt -= take;
	}
}

static Bitu api_cont() {
	Bit32u t = reg_eip - 12;
	if (t < W32_THUNKS || t >= W32_THUNKS + apis.size() * 16) { W32_Log("bad api continuation at %08X", reg_eip); return CBRET_NONE; }
	W32Api &a = apis[(t - W32_THUNKS) / 16];
	W32Call c;
	c.esp = reg_esp; c.ret = reg_eax; c.ret_edx = reg_edx; c.blocked = false; c.jumped = false; c.thunk = t;
	if (a.cont) a.cont(c);
	if (!c.blocked && !c.jumped) { reg_eax = c.ret; reg_edx = c.ret_edx; }
	return CBRET_NONE;
}

void W32_CallGuest(W32Call &c, Bit32u target, int nargs, const Bit32u *args, bool cont) {
	Bit32u sp = reg_esp;
	for (int i = nargs - 1; i >= 0; i--) { sp -= 4; mem_writed(sp, args[i]); }
	sp -= 4; mem_writed(sp, c.thunk + (cont ? 8 : 4));
	reg_esp = sp;
	reg_eip = target;
	c.jumped = true;
}

// ---------------------------------------------------------------- modules

static std::vector<W32Module> modules;
static std::string exe_dir;   // "C:\" style, with the backslash

W32Module *W32_FindModule(const std::string &name) {
	std::string n = upper(name);
	size_t s = n.find_last_of("\\/:");
	if (s != std::string::npos) n = n.substr(s + 1);
	if (n.find('.') == std::string::npos) n += ".DLL";
	for (size_t i = 0; i < modules.size(); i++) if (modules[i].name == n) return &modules[i];
	return 0;
}
W32Module *W32_ModuleAt(Bit32u addr) {
	for (size_t i = 0; i < modules.size(); i++)
		if (addr >= modules[i].base && addr < modules[i].base + modules[i].size) return &modules[i];
	return 0;
}
W32Module *W32_MainModule() {
	for (size_t i = 0; i < modules.size(); i++) if (modules[i].is_exe) return &modules[i];
	return 0;
}

// The DLLs whose functions are all the layer's.
static bool emulated_dll(const std::string &n) {
	static const char *names[] = { "KERNEL32.DLL", "USER32.DLL", "GDI32.DLL", "ADVAPI32.DLL", "WINMM.DLL",
		"DWRAP.DLL", "DDRAW.DLL", "MPEG2.DLL", "OLE32.DLL", "COMDLG32.DLL", "DSOUND.DLL", 0 };
	for (int i = 0; names[i]; i++) if (n == names[i]) return true;
	return false;
}

static bool read_dos_file(const std::string &path, std::vector<Bit8u> &out) {
	Bit16u h;
	if (!DOS_OpenFile(path.c_str(), OPEN_READ, &h)) return false;
	Bit32u pos = 0; DOS_SeekFile(h, &pos, DOS_SEEK_END);
	Bit32u size = pos; pos = 0; DOS_SeekFile(h, &pos, DOS_SEEK_SET);
	out.resize(size);
	Bit32u done = 0;
	while (done < size) {
		Bit16u n = (Bit16u)std::min<Bit32u>(0x8000, size - done);
		if (!DOS_ReadFile(h, &out[done], &n) || !n) break;
		done += n;
	}
	DOS_CloseFile(h);
	return done == size;
}

static Bit32u rd32(const std::vector<Bit8u> &d, size_t o) { return o + 4 <= d.size() ? d[o] | (d[o+1] << 8) | (d[o+2] << 16) | ((Bit32u)d[o+3] << 24) : 0; }
static Bit16u rd16(const std::vector<Bit8u> &d, size_t o) { return o + 2 <= d.size() ? (Bit16u)(d[o] | (d[o+1] << 8)) : 0; }

static bool load_module(const std::string &dospath, bool is_exe, W32Module **out);

static bool resolve_imports(W32Module &m) {
	Bit32u base = m.base;
	Bit32u pe = base + mem_readd(base + 0x3c);
	Bit32u opt = pe + 24;
	Bit32u imp = mem_readd(opt + 104);   // data directory 1
	if (!imp) return true;
	for (Bit32u d = base + imp; ; d += 20) {
		Bit32u ilt = mem_readd(d), name = mem_readd(d + 12), iat = mem_readd(d + 16);
		if (!name) break;
		std::string dll = upper(W32_ReadStr(base + name));
		if (!emulated_dll(dll) && !W32_FindModule(dll)) {
			W32Module *dm = 0;
			if (!load_module(exe_dir + dll, false, &dm)) { W32_Log("cannot load %s (needed by %s)", dll.c_str(), m.name.c_str()); return false; }
		}
		W32Module *dm = emulated_dll(dll) ? 0 : W32_FindModule(dll);
		Bit32u q = base + (ilt ? ilt : iat), a = base + iat;
		for (;; q += 4, a += 4) {
			Bit32u v = mem_readd(q);
			if (!v) break;
			std::string fn;
			if (v & 0x80000000) { char b[16]; sprintf(b, "#%u", v & 0xffff); fn = b; }
			else fn = W32_ReadStr(base + v + 2);
			Bit32u addr;
			if (dm) {
				addr = W32_GetProcAddress(dm->base, fn);
				if (!addr) { W32_Log("%s: %s!%s not exported", m.name.c_str(), dll.c_str(), fn.c_str()); addr = W32_ThunkFor(dll.c_str(), fn.c_str()); }
			} else addr = W32_ThunkFor(dll == "DDRAW.DLL" ? "DWRAP.DLL" : dll.c_str(), fn.c_str());
			mem_writed(a, addr);
		}
	}
	return true;
}

static bool load_module(const std::string &dospath, bool is_exe, W32Module **out) {
	std::vector<Bit8u> f;
	if (!read_dos_file(dospath, f)) { W32_Log("cannot read %s", dospath.c_str()); return false; }
	if (f.size() < 0x40 || f[0] != 'M' || f[1] != 'Z') { W32_Log("%s: not a program", dospath.c_str()); return false; }
	Bit32u pe = rd32(f, 0x3c);
	if (rd32(f, pe) != 0x4550) { W32_Log("%s: no PE header", dospath.c_str()); return false; }
	Bit16u nsec = rd16(f, pe + 6), optsize = rd16(f, pe + 20);
	Bit32u opt = pe + 24;
	Bit32u entry = rd32(f, opt + 16), pref = rd32(f, opt + 28), sizeimg = rd32(f, opt + 56), hdrsize = rd32(f, opt + 60);
	Bit32u base = pref;
	if (base < W32_POOL || base + sizeimg > mem_top || !W32_AllocPages(sizeimg, base)) {
		base = W32_AllocPages(sizeimg);
		if (!base) { W32_Log("%s: no room for %u bytes", dospath.c_str(), sizeimg); return false; }
	}
	for (Bit32u i = 0; i < hdrsize && i < f.size(); i++) mem_writeb(base + i, f[i]);
	for (Bit16u s = 0; s < nsec; s++) {
		Bit32u sh = opt + optsize + 40 * s;
		Bit32u vsize = rd32(f, sh + 8), va = rd32(f, sh + 12), rsize = rd32(f, sh + 16), roff = rd32(f, sh + 20);
		Bit32u n = std::min(rsize, vsize ? vsize : rsize);
		for (Bit32u i = 0; i < n && roff + i < f.size(); i++) mem_writeb(base + va + i, f[roff + i]);
	}
	if (base != pref) {
		Bit32u delta = base - pref;
		Bit32u rel = rd32(f, opt + 96 + 5 * 8), relsize = rd32(f, opt + 96 + 5 * 8 + 4);
		if (!rel) { W32_Log("%s: cannot move it (no relocations)", dospath.c_str()); return false; }
		for (Bit32u p = base + rel; p < base + rel + relsize; ) {
			Bit32u page = mem_readd(p), size = mem_readd(p + 4);
			if (!size) break;
			for (Bit32u e = 8; e < size; e += 2) {
				Bit16u v = mem_readw(p + e);
				if ((v >> 12) == 3) { Bit32u at = base + page + (v & 0xfff); mem_writed(at, mem_readd(at) + delta); }
			}
			p += size;
		}
	}
	W32Module m;
	std::string n = upper(dospath);
	size_t sl = n.find_last_of("\\/:");
	m.name = sl == std::string::npos ? n : n.substr(sl + 1);
	m.path = dospath;
	m.base = base; m.size = sizeimg; m.entry = entry ? base + entry : 0;
	m.rsrc = rd32(f, opt + 96 + 2 * 8) ? base + rd32(f, opt + 96 + 2 * 8) : 0;
	m.rsrc_size = rd32(f, opt + 96 + 2 * 8 + 4);
	m.is_exe = is_exe; m.inited = is_exe;
	modules.push_back(m);
	W32_Log("loaded %s at %08X (%u bytes, entry %08X)", m.name.c_str(), base, sizeimg, m.entry);
	size_t idx = modules.size() - 1;
	if (!resolve_imports(modules[idx])) return false;
	if (out) *out = &modules[idx];
	return true;
}

Bit32u W32_GetProcAddress(Bit32u hmod, const std::string &name) {
	W32Module *m = W32_ModuleAt(hmod);
	if (!m) return 0;
	Bit32u base = m->base;
	Bit32u pe = base + mem_readd(base + 0x3c);
	Bit32u exp = mem_readd(pe + 24 + 96);
	if (!exp) return 0;
	Bit32u e = base + exp;
	Bit32u ordbase = mem_readd(e + 16), nfun = mem_readd(e + 20), nnames = mem_readd(e + 24);
	Bit32u funs = base + mem_readd(e + 28), names = base + mem_readd(e + 32), ords = base + mem_readd(e + 36);
	if (!name.empty() && name[0] == '#') {
		Bit32u o = atoi(name.c_str() + 1) - ordbase;
		return o < nfun ? base + mem_readd(funs + 4 * o) : 0;
	}
	for (Bit32u i = 0; i < nnames; i++) {
		if (W32_ReadStr(base + mem_readd(names + 4 * i)) == name) {
			Bit16u o = mem_readw(ords + 2 * i);
			return base + mem_readd(funs + 4 * o);
		}
	}
	return 0;
}

static std::vector<Bit32u> pending_dll_inits;

Bit32u W32_LoadLibrary(const std::string &name) {
	std::string n = upper(name);
	size_t sl = n.find_last_of("\\/:");
	std::string file = sl == std::string::npos ? n : n.substr(sl + 1);
	if (file.find('.') == std::string::npos) file += ".DLL";
	W32Module *m = W32_FindModule(file);
	if (m) return m->base;
	if (emulated_dll(file)) {
		// a module of ours: a handle that GetProcAddress answers with thunks
		return 0x7f000000 | (Bit32u)(std::hash<std::string>()(file) & 0xfff000);
	}
	if (!load_module(sl == std::string::npos ? exe_dir + file : name, false, &m)) return 0;
	return m->base;
}

// ---------------------------------------------------------------- threads

static std::vector<W32Thread *> threads;
static int cur = -1;                 // -1: the idle loop
static Bit32u next_tid = 0x40;
static double start_ms = 0;
static std::deque<std::vector<Bit32u> > async_calls;   // target, args...
static const double SLICE_MS = 4;

double W32_Now() { return PIC_FullIndex() - start_ms; }
W32Thread *W32_Current() { return cur >= 0 ? threads[cur] : 0; }
W32Thread *W32_ThreadById(Bit32u id) {
	for (size_t i = 0; i < threads.size(); i++) if (threads[i]->id == id || threads[i]->handle == id) return threads[i];
	return 0;
}
void W32_SetLastError(Bit32u e) { if (cur >= 0) threads[cur]->last_error = e; }

static void set_desc(int idx, Bit32u base, Bit32u limit, Bit8u access, Bit8u flags) {
	Bit32u lo = (limit & 0xffff) | ((base & 0xffff) << 16);
	Bit32u hi = ((base >> 16) & 0xff) | ((Bit32u)access << 8) | (limit & 0xf0000) | ((Bit32u)(flags & 0xf) << 20) | (base & 0xff000000);
	mem_writed(W32_GDT + idx * 8, lo);
	mem_writed(W32_GDT + idx * 8 + 4, hi);
}

static void save_ctx(W32Thread *t) {
	FillFlags();
	for (int i = 0; i < 8; i++) t->regs[i] = cpu_regs.regs[i].dword[0];
	t->eip = reg_eip;
	t->flags = reg_flags;
	memcpy(t->fpu, &fpu, sizeof(fpu) <= sizeof(t->fpu) ? sizeof(fpu) : sizeof(t->fpu));
	t->fpu_saved = true;
}

static void load_ctx(W32Thread *t) {
	for (int i = 0; i < 8; i++) cpu_regs.regs[i].dword[0] = t->regs[i];
	reg_eip = t->eip;
	reg_flags = t->flags;
	lflags.type = t_UNKNOWN;
	if (t->fpu_saved) memcpy(&fpu, t->fpu, sizeof(fpu) <= sizeof(t->fpu) ? sizeof(fpu) : sizeof(t->fpu));
	CPU_SetSegGeneral(fs, t->fs);
}

enum { SYS_START = 0x00, SYS_THREADEXIT = 0x10, SYS_PROCEXIT = 0x20, SYS_IDLE = 0x30, SYS_CBLOOP = 0x40, SYS_EXC = 0x50 };
static const Bit32u IDLE_STACK = W32_SYSDATA + 0xbff0;

static bool runnable(W32Thread *t) {
	double now = W32_Now();
	switch (t->wait) {
	case W32_RUN: return true;
	case W32_SLEEP: return now >= t->wake_at;
	case W32_WAITMSG: return W32_HaveMessage() || (t->wake_at > 0 && now >= t->wake_at);
	case W32_WAITCS: return mem_readd(t->wait_on + 12) == 0;
	case W32_WAITCB: return !async_calls.empty();
	case W32_WAITOBJ: return (t->wake_at > 0 && now >= t->wake_at);
	default: return false;
	}
}

static int pick_next(int from) {
	int n = (int)threads.size();
	for (int k = 1; k <= n; k++) {
		int i = ((from < 0 ? -1 : from) + k) % n;
		if (i < 0) i += n;
		if (runnable(threads[i])) return i;
	}
	return -1;
}

static void switch_to(int next) {
	if (next == cur) return;
	if (cur >= 0) save_ctx(threads[cur]);
	cur = next;
	if (cur >= 0) {
		W32Thread *t = threads[cur];
		if (t->wait != W32_RUN) { t->wait = W32_RUN; }
		load_ctx(t);
		t->ran_since = W32_Now();
	} else {
		reg_esp = IDLE_STACK;
		reg_eip = W32_SYSCODE + SYS_IDLE;
	}
}

static void block_at(Bit32u eip, W32Wait why, Bit32u on, double until) {
	W32Thread *t = W32_Current();
	if (!t) return;
	reg_eip = eip;
	t->wait = why; t->wait_on = on; t->wake_at = until;
	int n = pick_next(cur);
	if (n == cur) { t->wait = W32_RUN; return; }   // (only it could run: it is not blocked after all)
	switch_to(n);
}

void W32_Block(W32Call &c, W32Wait why, Bit32u on, double until) {
	c.blocked = true;
	block_at(c.thunk, why, on, until);
	// the same thread picked again: run the call again at once
}

// From a hook (not a call): the current thread asleep `ms` emulated milliseconds, then resumed at `eip` with its
// registers as they are (a multiplayer wait: WC4's guest waiting for the host's choice).
void W32_SleepAt(Bit32u eip, double ms) {
	if (!W32_Current()) return;
	block_at(eip, W32_SLEEP, 0, W32_Now() + ms);
}

void W32_Yield(W32Call *c) {
	int n = pick_next(cur);
	if (n < 0 || n == cur) return;
	if (c) {   // the call's result in the registers saved with the thread (api_entry writes nothing more)
		reg_eax = c->ret; reg_edx = c->ret_edx;
		c->jumped = true;
	}
	switch_to(n);
}

void W32_Wake(W32Wait why, Bit32u on) { (void)why; (void)on; /* runnable() looks at the condition itself */ }

W32Thread *W32_NewThread(Bit32u start, Bit32u param, Bit32u stack_bytes, bool suspended) {
	int slot = -1;
	for (int i = 0; i < W32_MAXTHREADS; i++) {
		bool used = false;
		for (size_t j = 0; j < threads.size(); j++) if (threads[j]->teb == W32_TEBS + 0x1000u * i) used = true;
		if (!used) { slot = i; break; }
	}
	if (slot < 0) { W32_Log("too many threads"); return 0; }
	if (stack_bytes < 64 * 1024) stack_bytes = 256 * 1024;
	if (stack_bytes > 1024 * 1024) stack_bytes = 1024 * 1024;
	W32Thread *t = new W32Thread();
	t->id = next_tid; next_tid += 4;
	t->stack_lo = W32_AllocPages(stack_bytes);
	if (!t->stack_lo) { delete t; return 0; }
	t->stack_hi = t->stack_lo + stack_bytes;
	t->teb = W32_TEBS + 0x1000u * slot;
	t->fs = (Bit16u)(W32_SEL_TEB0 + 8 * slot);
	set_desc(W32_SEL_TEB0 / 8 + slot, t->teb, 0xfff, 0x92, 0x4);
	for (Bit32u i = 0; i < 0x1000; i += 4) mem_writed(t->teb + i, 0);
	mem_writed(t->teb + 0x00, 0xffffffff);
	mem_writed(t->teb + 0x04, t->stack_hi);
	mem_writed(t->teb + 0x08, t->stack_lo);
	mem_writed(t->teb + 0x18, t->teb);
	mem_writed(t->teb + 0x20, 0x10);
	mem_writed(t->teb + 0x24, t->id);
	mem_writed(t->teb + 0x2c, t->teb + 0xe10);
	mem_writed(t->teb + 0x30, W32_SYSDATA);
	t->wait = suspended ? W32_DEAD : W32_RUN;
	t->wake_at = 0; t->wait_on = 0; t->sleep_pending = false; t->is_cb_thread = false;
	for (int i = 0; i < 8; i++) t->regs[i] = 0;
	Bit32u sp = t->stack_hi - 16;
	sp -= 4; mem_writed(sp, param);
	sp -= 4; mem_writed(sp, W32_SYSCODE + SYS_THREADEXIT);
	t->regs[REGI_SP] = sp;
	t->eip = start;
	t->flags = 0x202 & ~FLAG_IF;   // interrupts stay off: the layer has none
	t->flags = 0x2;
	t->fpu_saved = false;
	t->exit_code = 0x103;
	t->ran_since = 0;
	t->last_error = 0;
	t->spin_serial = 0; t->spin_streak = 0;
	t->handle = W32_NewHandle(W32H_THREAD, t);
	threads.push_back(t);
	if (w32_log) W32_Log("thread %X at %08X (%08X), stack %08X-%08X", t->id, start, param, t->stack_lo, t->stack_hi);
	return t;
}

void W32_ExitThread(Bit32u code) {
	W32Thread *t = W32_Current();
	if (!t) return;
	if (w32_log) W32_Log("thread %X ends (%u)", t->id, code);
	t->wait = W32_DEAD;
	t->exit_code = code;
	int n = pick_next(cur);
	// the stack stays: the thread's handle can still be asked about
	cur = -1;   // nothing to save
	if (n >= 0) switch_to(n);
	else { reg_esp = IDLE_STACK; reg_eip = W32_SYSCODE + SYS_IDLE; }
}

void W32_QueueAsync(Bit32u target, int nargs, const Bit32u *args) {
	std::vector<Bit32u> v;
	v.push_back(target);
	for (int i = 0; i < nargs; i++) v.push_back(args[i]);
	async_calls.push_back(v);
}

// ---------------------------------------------------------------- the process

struct RealState {
	Bit16u cs, ds, es, ss, fs, gs;
	Bit32u eip, esp, flags, cr0, idt_base, idt_limit, gdt_base, gdt_limit;
	Bit32u regs[8];
};
static RealState rs;
static size_t init_next = 0;

static void w32_tick();

void W32_ExitProcess(Bit32u code) {
	if (!active) return;
	W32_Log("the program ends (%u)", code);
	active = false;
	TIMER_DelTickHandler(w32_tick);
	CPU_SET_CRX(0, rs.cr0 & ~1u);
	CPU_LIDT(rs.idt_limit, rs.idt_base);
	CPU_LGDT(rs.gdt_limit, rs.gdt_base);
	Segs.val[cs] = rs.cs; Segs.phys[cs] = rs.cs << 4; cpu.code.big = false;
	CPU_SetSegGeneral(ss, rs.ss);
	CPU_SetSegGeneral(ds, rs.ds); CPU_SetSegGeneral(es, rs.es);
	CPU_SetSegGeneral(fs, rs.fs); CPU_SetSegGeneral(gs, rs.gs);
	for (int i = 0; i < 8; i++) cpu_regs.regs[i].dword[0] = rs.regs[i];
	reg_eip = rs.eip;
	reg_flags = rs.flags; lflags.type = t_UNKNOWN;
	reg_eax = code;
	INT10_SetVideoMode(3);
	extern void W32_WaveReset(); W32_WaveReset();
	extern void W32_DSoundStop(); W32_DSoundStop();
	extern void W32_MovieStop(); W32_MovieStop();
	for (size_t i = 0; i < threads.size(); i++) delete threads[i];
	threads.clear();
	cur = -1;
}

static Bitu sys_entry() {
	Bit32u op = reg_eip - 4 - W32_SYSCODE;
	switch (op) {
	case SYS_START: {
		// the DLLs' entries (DllMain(base, DLL_PROCESS_ATTACH, 0)), then the program's
		while (init_next < modules.size() && (modules[init_next].is_exe || !modules[init_next].entry)) init_next++;
		if (init_next < modules.size()) {
			W32Module &m = modules[init_next++];
			if (w32_log) W32_Log("DllMain of %s", m.name.c_str());
			Bit32u sp = reg_esp;
			sp -= 4; mem_writed(sp, 0);
			sp -= 4; mem_writed(sp, 1);
			sp -= 4; mem_writed(sp, m.base);
			sp -= 4; mem_writed(sp, W32_SYSCODE + SYS_START);
			reg_esp = sp; reg_eip = m.entry;
		} else {
			W32Module *m = W32_MainModule();
			Bit32u sp = reg_esp;
			sp -= 4; mem_writed(sp, W32_SYSCODE + SYS_PROCEXIT);
			reg_esp = sp; reg_eip = m->entry;
			W32_Log("starting %s at %08X", m->name.c_str(), m->entry);
		}
		break;
	}
	case SYS_THREADEXIT:
		W32_ExitThread(reg_eax);
		break;
	case SYS_PROCEXIT:
		W32_ExitProcess(reg_eax);
		break;
	case SYS_CBLOOP:
		if (!async_calls.empty()) {
			std::vector<Bit32u> v = async_calls.front(); async_calls.pop_front();
			Bit32u sp = reg_esp;
			for (size_t i = v.size() - 1; i >= 1; i--) { sp -= 4; mem_writed(sp, v[i]); }
			sp -= 4; mem_writed(sp, W32_SYSCODE + SYS_CBLOOP);
			reg_esp = sp; reg_eip = v[0];
		} else block_at(W32_SYSCODE + SYS_CBLOOP, W32_WAITCB, 0, 0);
		break;
	case SYS_EXC: {
		Bit32u n = mem_readd(reg_esp);
		bool err = n == 8 || (n >= 10 && n <= 14) || n == 17;
		Bit32u fr = reg_esp + 4 + (err ? 4 : 0);
		W32_Log("EXCEPTION %u (error %X) at %04X:%08X in thread %X; eax=%08X ebx=%08X ecx=%08X edx=%08X esi=%08X edi=%08X ebp=%08X esp=%08X",
		        n, err ? mem_readd(reg_esp + 4) : 0, mem_readd(fr + 4), mem_readd(fr), W32_Current() ? W32_Current()->id : 0,
		        reg_eax, reg_ebx, reg_ecx, reg_edx, reg_esi, reg_edi, reg_ebp, fr + 12);
		W32_ExitProcess(0xC0000000 | n);
		break;
	}
	default:
		W32_Log("bad system call %X", op);
	}
	return CBRET_NONE;
}

static Bitu exc_entry() { return sys_entry(); }

extern Bit32s wc_net_countdown;
// The current thread's return addresses into the program's code (a test aid's backtrace).
std::string W32_Backtrace(int max) {
	std::string out;
	W32Thread *t = W32_Current();
	W32Module *m = W32_MainModule();
	if (!t || !m) return out;
	int n = 0;
	for (Bit32u k = 0; k < 512 && n < max && reg_esp + 4 * k < t->stack_hi; k++) {
		Bit32u v = mem_readd(reg_esp + 4 * k);
		if (v > m->base + 0x1000 && v < m->base + 0xad000 && (mem_readb(v - 5) == 0xE8 || mem_readb(v - 2) == 0xFF || mem_readb(v - 3) == 0xFF || mem_readb(v - 6) == 0xFF)) {
			char b[16]; snprintf(b, sizeof b, " <%08X", v); out += b; n++;
		}
	}
	return out;
}

static void w32_status() {
	static int on = -1; static double next = 0;
	if (on < 0) { const char *e = getenv("W32STAT"); on = e && e[0] == '1'; }
	if (!on || W32_Now() < next) return;
	next = W32_Now() + 5000;
	static const char *why[] = { "run", "sleep", "msg", "cs", "cb", "dead", "obj" };
	std::string line;
	for (size_t i = 0; i < threads.size(); i++) {
		W32Thread *t = threads[i];
		char b[128];
		Bit32u eip = (int)i == cur ? reg_eip : t->eip;
		snprintf(b, sizeof b, " [%X %s%s eip %08X on %08X", t->id, (int)i == cur ? "*" : "", why[t->wait], eip, t->wait_on);
		line += b;
		// the return addresses on its stack (the main module's code)
		W32Module *m = W32_MainModule();
		Bit32u sp = (int)i == cur ? reg_esp : t->regs[REGI_SP];
		int n = 0;
		for (Bit32u k = 0; k < 256 && n < 8 && sp + 4 * k < t->stack_hi; k++) {
			Bit32u v = mem_readd(sp + 4 * k);
			if (m && v > m->base + 0x1000 && v < m->base + 0xad000 && mem_readb(v - 5) == 0xE8) { snprintf(b, sizeof b, " <%08X", v); line += b; n++; }
		}
		line += "]";
	}
	W32_Log("%.0f s:%s", W32_Now() / 1000, line.c_str());
	// the functions called most since the last report
	static std::vector<Bit32u> last;
	last.resize(apis.size(), 0);
	std::vector<std::pair<Bit32u, size_t> > d;
	for (size_t i = 0; i < apis.size(); i++) { if (apis[i].calls > last[i]) d.push_back(std::make_pair(apis[i].calls - last[i], i)); last[i] = apis[i].calls; }
	std::sort(d.rbegin(), d.rend());
	line.clear();
	for (size_t i = 0; i < d.size() && i < 10; i++) { char b[96]; snprintf(b, sizeof b, " %s %u", apis[d[i].second].name.c_str(), d[i].first); line += b; }
	W32_Log("  calls:%s", line.c_str());
	extern std::map<Bit32u, Bit32u> w32_qpc_callers;
	if (!w32_qpc_callers.empty()) {
		std::vector<std::pair<Bit32u, Bit32u> > q;
		for (std::map<Bit32u, Bit32u>::iterator it = w32_qpc_callers.begin(); it != w32_qpc_callers.end(); ++it) q.push_back(std::make_pair(it->second, it->first));
		std::sort(q.rbegin(), q.rend());
		line.clear();
		for (size_t i = 0; i < q.size() && i < 6; i++) { char b[48]; snprintf(b, sizeof b, " %08X:%u", q[i].second, q[i].first); line += b; }
		W32_Log("  QPC from:%s", line.c_str());
		w32_qpc_callers.clear();
	}
}

static void w32_tick() {
	if (!active) return;
	w32_status();
	W32_UserTick();
	W32_WinmmTick();
	extern void W32_MovieTick(); W32_MovieTick();
	W32_DisplayTick();
	if (cur < 0) {
		int n = pick_next(-1);
		if (n >= 0) switch_to(n);
		else {
			// halted: the emulator's own periodic work (its hooks, a test's key script) runs once in ten ticks
			static int idle_ticks = 0;
			if (++idle_ticks >= 10) { idle_ticks = 0; wc_net_countdown = 0; reg_eip = W32_SYSCODE + SYS_IDLE + 1; }   // (the jmp after the hlt: a new place ends the halt)
		}
	} else if (W32_Now() - threads[cur]->ran_since >= SLICE_MS) {
		int n = pick_next(cur);
		if (n >= 0 && n != cur) switch_to(n);
		else threads[cur]->ran_since = W32_Now();
	}
}

static void write_syscode() {
	Bit32u s = W32_SYSCODE;
	Bit32u ops[] = { SYS_START, SYS_THREADEXIT, SYS_PROCEXIT, SYS_CBLOOP, SYS_EXC };
	for (size_t i = 0; i < sizeof ops / sizeof ops[0]; i++) {
		mem_writeb(s + ops[i], 0xFE); mem_writeb(s + ops[i] + 1, 0x38); mem_writew(s + ops[i] + 2, (Bit16u)cb_sys);
		mem_writeb(s + ops[i] + 4, 0xEB); mem_writeb(s + ops[i] + 5, 0xFA);   // jmp back to the callback
	}
	mem_writeb(s + SYS_IDLE, 0xF4);                                         // hlt
	mem_writeb(s + SYS_IDLE + 1, 0xEB); mem_writeb(s + SYS_IDLE + 2, 0xFD); // jmp hlt
	// exceptions: push n; jmp SYS_EXC
	for (int n = 0; n < 32; n++) {
		Bit32u st = W32_EXCSTUBS + 8 * n;
		mem_writeb(st, 0x6A); mem_writeb(st + 1, (Bit8u)n);
		mem_writeb(st + 2, 0xE9); mem_writed(st + 3, (s + SYS_EXC) - (st + 7));
		mem_writeb(st + 7, 0x90);
		Bit32u gate = W32_IDT + 8 * n;
		mem_writed(gate, (st & 0xffff) | (W32_SEL_CODE << 16));
		mem_writed(gate + 4, (st & 0xffff0000) | 0x8E00);
	}
}

static void setup_sysdata(const std::string &cmdline) {
	// the PEB is mostly zeros; the command line and the environment follow it
	for (Bit32u i = 0; i < 0x1000; i += 4) mem_writed(W32_SYSDATA + i, 0);
	W32_WriteStr(W32_SYSDATA + 0x1000, cmdline);
	// the environment: "A=B\0C=D\0\0"
	Bit32u e = W32_SYSDATA + 0x2000;
	const char *env[] = { "PATH=C:\\", "COMSPEC=C:\\COMMAND.COM", "WINDIR=C:\\WINDOWS", 0 };
	for (int i = 0; env[i]; i++) { W32_WriteStr(e, env[i]); e += (Bit32u)strlen(env[i]) + 1; }
	mem_writeb(e, 0); mem_writeb(e + 1, 0);
}
Bit32u W32_CommandLine() { return W32_SYSDATA + 0x1000; }
Bit32u W32_Environment() { return W32_SYSDATA + 0x2000; }
const std::string &W32_ExeDir() { return exe_dir; }

static bool start_program(const std::string &dospath, const std::string &args) {
	mem_top = (Bit32u)MEM_TotalPages() * 4096;
	page_used.assign((mem_top - W32_POOL) / 4096, 0);
	page_allocs.clear(); heap_free.clear(); heap_used.clear(); handles.clear();
	modules.clear(); apis.clear(); api_index.clear(); threads.clear(); async_calls.clear();
	cur = -1; init_next = 0;
	MEM_A20_Enable(true);
	for (Bit32u a = W32_GDT; a < W32_POOL; a += 4) mem_writed(a, 0);

	W32_RegisterKernel32(); W32_RegisterUser32(); W32_RegisterGdi32(); W32_RegisterAdvapi32();
	W32_RegisterWinmm(); W32_RegisterDDraw(); W32_RegisterMpeg();
	extern void W32_DDrawSetup(); W32_DDrawSetup();
	extern void W32_RegisterDSound(); W32_RegisterDSound();
	extern void W32_DSoundSetup(); W32_DSoundSetup();

	size_t sl = dospath.find_last_of('\\');
	exe_dir = sl == std::string::npos ? std::string("") : dospath.substr(0, sl + 1);
	std::string exe = upper(dospath);
	setup_sysdata("\"" + exe + "\"" + (args.empty() ? "" : " " + args));
	W32Module *m = 0;
	if (!load_module(exe, true, &m)) return false;
	write_syscode();
	set_desc(1, 0, 0xfffff, 0x9A, 0xC);
	set_desc(2, 0, 0xfffff, 0x92, 0xC);

	// the callback thread (asynchronous calls), then the main thread (made last: it runs first)
	W32Thread *cbt = W32_NewThread(W32_SYSCODE + SYS_CBLOOP, 0, 64 * 1024, false);
	cbt->is_cb_thread = true;
	Bit32u pe = m->base + mem_readd(m->base + 0x3c);
	Bit32u stack = mem_readd(pe + 24 + 72);
	W32Thread *mt = W32_NewThread(W32_SYSCODE + SYS_START, 0, stack ? stack : 1024 * 1024, false);
	mt->regs[REGI_SP] += 8;   // no parameter, no return: the start code calls the program's entry itself

	// to protected mode
	rs.cs = SegValue(cs); rs.ds = SegValue(ds); rs.es = SegValue(es); rs.ss = SegValue(ss);
	rs.fs = SegValue(fs); rs.gs = SegValue(gs);
	rs.eip = reg_eip; rs.esp = reg_esp; FillFlags(); rs.flags = reg_flags; rs.cr0 = cpu.cr0;
	rs.idt_base = CPU_SIDT_base(); rs.idt_limit = CPU_SIDT_limit();
	rs.gdt_base = CPU_SGDT_base(); rs.gdt_limit = CPU_SGDT_limit();
	for (int i = 0; i < 8; i++) rs.regs[i] = cpu_regs.regs[i].dword[0];

	CPU_LGDT(512 * 8 - 1, W32_GDT);
	CPU_LIDT(256 * 8 - 1, W32_IDT);
	CPU_SET_CRX(0, cpu.cr0 | CR0_PROTECTION);
	CPU_JMP(true, W32_SEL_CODE, W32_SYSCODE + SYS_START, reg_eip);
	CPU_SetSegGeneral(ds, W32_SEL_DATA);
	CPU_SetSegGeneral(es, W32_SEL_DATA);
	CPU_SetSegGeneral(ss, W32_SEL_DATA);
	CPU_SetSegGeneral(gs, W32_SEL_DATA);
	CPU_SetSegGeneral(fs, mt->fs);
	active = true;
	start_ms = PIC_FullIndex();
	cur = -1;
	switch_to((int)threads.size() - 1);
	TIMER_AddTickHandler(w32_tick);
	return true;
}

class W32PROG : public Program {
public:
	void Run(void) {
		std::string file;
		if (!cmd->FindCommand(1, file)) { WriteOut("W32 program.exe [arguments]: runs a Windows 95 program\n"); return; }
		std::string args, a;
		for (unsigned int i = 2; cmd->FindCommand(i, a); i++) { if (!args.empty()) args += " "; args += a; }
		char full[DOS_PATHLENGTH]; Bit8u drive;
		if (!DOS_MakeName(file.c_str(), full, &drive)) { WriteOut("W32: no such file %s\n", file.c_str()); return; }
		std::string path = std::string(1, (char)('A' + drive)) + ":\\" + full;
		const char *lv = getenv("W32LOG");
		w32_log = lv ? atoi(lv) : 0;
		if (!start_program(path, args)) WriteOut("W32: cannot start %s\n", path.c_str());
	}
};

static void W32_ProgramStart(Program **make) { *make = new W32PROG; }

void W32_Init(Section *sec) {
	(void)sec;
	cb_api = CALLBACK_Allocate(); CallBack_Handlers[cb_api] = api_entry;
	cb_cont = CALLBACK_Allocate(); CallBack_Handlers[cb_cont] = api_cont;
	cb_sys = CALLBACK_Allocate(); CallBack_Handlers[cb_sys] = sys_entry;
	cb_exc = CALLBACK_Allocate(); CallBack_Handlers[cb_exc] = exc_entry;
	PROGRAMS_MakeFile("W32.COM", W32_ProgramStart);
}
