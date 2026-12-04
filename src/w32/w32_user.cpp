/*
 *  The Win32 layer: USER32 and GDI32 (w32.h).  One message queue (the program's
 *  windows all belong to its main thread), timers, the keyboard and the mouse.
 */
#include "w32.h"
#include "regs.h"
#include "mem.h"
#include <string.h>
#include <algorithm>

#define ARG(i) c.arg(i)

Bit32u W32_FindResource(Bit32u hmod, Bit32u name, Bit32u type);
Bit32u W32_ResourceData(Bit32u hmod, Bit32u entry, Bit32u *size);

enum {
	WM_CREATE = 0x01, WM_DESTROY = 0x02, WM_SIZE = 0x05, WM_ACTIVATE = 0x06, WM_SETFOCUS = 0x07, WM_PAINT = 0x0F,
	WM_CLOSE = 0x10, WM_QUIT = 0x12, WM_ACTIVATEAPP = 0x1C, WM_SETCURSOR = 0x20,
	WM_KEYDOWN = 0x100, WM_KEYUP = 0x101, WM_CHAR = 0x102, WM_SYSKEYDOWN = 0x104, WM_SYSKEYUP = 0x105, WM_SYSCHAR = 0x106,
	WM_TIMER = 0x113, WM_MOUSEMOVE = 0x200, WM_LBUTTONDOWN = 0x201, WM_LBUTTONUP = 0x202,
	WM_RBUTTONDOWN = 0x204, WM_RBUTTONUP = 0x205, WM_MBUTTONDOWN = 0x207, WM_MBUTTONUP = 0x208
};

struct Wnd {
	Bit32u hwnd, proc, style, exstyle, userdata, x, y, w, h;
	bool visible, need_paint, shown_once;
	std::string cls, title;
};
struct WndClass { Bit32u proc, style, cursor; std::string name; };

static std::vector<Wnd> wnds;
static std::vector<WndClass> classes;
static std::deque<W32Msg> queue;
static Bit32u next_hwnd = 0x10010;
static bool quit_posted = false;
static Bit32u quit_code = 0;

struct Timer { Bit32u hwnd, id, proc; double every, next; bool pending; };
static std::vector<Timer> timers;
static Bit32u next_timer = 0x7000;

static int mouse_x = 320, mouse_y = 240, mouse_buttons = 0;
static int cursor_count = 0;
static Bit32u capture = 0;
static bool key_down[256];
static bool shift_l, shift_r, ctrl, alt, caps;

static Wnd *wnd_of(Bit32u h) {
	for (size_t i = 0; i < wnds.size(); i++) if (wnds[i].hwnd == h) return &wnds[i];
	return 0;
}
Bit32u W32_MainWindow() { return wnds.empty() ? 0 : wnds[0].hwnd; }
void W32_MousePos(int &x, int &y) { x = mouse_x; y = mouse_y; }

void W32_PostMessage(Bit32u hwnd, Bit32u msg, Bit32u wparam, Bit32u lparam) {
	if (queue.size() > 2000) return;
	if (msg == 6 || msg == 7 || msg == 8 || msg == 0x1C) W32_Log("post %X %X %X", msg, wparam, lparam);
	if (msg == WM_MOUSEMOVE && !queue.empty() && queue.back().msg == WM_MOUSEMOVE) {
		queue.back().wparam = wparam; queue.back().lparam = lparam; return;
	}
	W32Msg m;
	m.hwnd = hwnd; m.msg = msg; m.wparam = wparam; m.lparam = lparam;
	m.time = (Bit32u)(W32_Now() + 60000.0); m.x = mouse_x; m.y = mouse_y;
	queue.push_back(m);
}

static bool paint_due() {
	for (size_t i = 0; i < wnds.size(); i++) if (wnds[i].visible && wnds[i].need_paint) return true;
	return false;
}
bool W32_HaveMessage() { return !queue.empty() || quit_posted || paint_due(); }

static void write_msg(Bit32u p, const W32Msg &m) {
	mem_writed(p, m.hwnd); mem_writed(p + 4, m.msg); mem_writed(p + 8, m.wparam); mem_writed(p + 12, m.lparam);
	mem_writed(p + 16, m.time); mem_writed(p + 20, m.x); mem_writed(p + 24, m.y);
}

static bool in_range(Bit32u msg, Bit32u lo, Bit32u hi) { return (!lo && !hi) || (msg >= lo && msg <= hi); }

// Takes the next message for (hwnd, lo..hi); WM_QUIT and WM_PAINT when nothing else is there.
static bool take_message(W32Msg &out, Bit32u hwnd, Bit32u lo, Bit32u hi, bool remove) {
	for (std::deque<W32Msg>::iterator it = queue.begin(); it != queue.end(); ++it) {
		if (hwnd && it->hwnd != hwnd) continue;
		if (!in_range(it->msg, lo, hi)) continue;
		out = *it;
		if (remove) queue.erase(it);
		return true;
	}
	if (quit_posted && in_range(WM_QUIT, lo, hi)) {
		out.hwnd = 0; out.msg = WM_QUIT; out.wparam = quit_code; out.lparam = 0; out.time = (Bit32u)W32_Now(); out.x = mouse_x; out.y = mouse_y;
		if (remove) quit_posted = false;
		return true;
	}
	for (size_t i = 0; i < wnds.size(); i++) {
		if (wnds[i].visible && wnds[i].need_paint && in_range(WM_PAINT, lo, hi)) {
			out.hwnd = wnds[i].hwnd; out.msg = WM_PAINT; out.wparam = 0; out.lparam = 0; out.time = (Bit32u)W32_Now(); out.x = mouse_x; out.y = mouse_y;
			if (remove) wnds[i].need_paint = false;
			return true;
		}
	}
	return false;
}

void W32_UserTick() {
	double now = W32_Now();
	for (size_t i = 0; i < timers.size(); i++) {
		Timer &t = timers[i];
		if (now >= t.next) {
			t.next = now + t.every;
			bool queued = false;
			for (size_t k = 0; k < queue.size(); k++) if (queue[k].msg == WM_TIMER && queue[k].wparam == t.id && queue[k].hwnd == t.hwnd) queued = true;
			if (!queued) W32_PostMessage(t.hwnd, WM_TIMER, t.id, t.proc);
		}
	}
}

// ---------------------------------------------------------------- windows

static void RegisterClassA(W32Call &c) {
	Bit32u p = ARG(0);
	WndClass k;
	k.style = mem_readd(p); k.proc = mem_readd(p + 4); k.cursor = mem_readd(p + 24);
	k.name = W32_ReadStr(mem_readd(p + 36));
	classes.push_back(k);
	c.ret = 0xC000 + (Bit32u)classes.size();
	if (w32_log) W32_Log("RegisterClass %s proc %08X", k.name.c_str(), k.proc);
}

static void CreateWindowExA(W32Call &c) {
	std::string cls = ARG(1) >= 0x10000 ? W32_ReadStr(ARG(1)) : std::string("#atom");
	Wnd w;
	w.hwnd = next_hwnd; next_hwnd += 0x10;
	w.proc = 0;
	for (size_t i = 0; i < classes.size(); i++) if (strcasecmp(classes[i].name.c_str(), cls.c_str()) == 0 || 0xC001 + i == ARG(1)) w.proc = classes[i].proc;
	w.exstyle = ARG(0); w.style = ARG(3); w.userdata = 0;
	w.x = ARG(4); w.y = ARG(5); w.w = ARG(6); w.h = ARG(7);
	w.visible = (w.style & 0x10000000) != 0; w.need_paint = true; w.shown_once = false;
	w.cls = cls; w.title = W32_ReadStr(ARG(2));
	wnds.push_back(w);
	W32_Log("CreateWindowEx %s \"%s\" style %08X -> %X (proc %08X)", cls.c_str(), w.title.c_str(), w.style, w.hwnd, w.proc);
	if (!w.proc) { c.ret = w.hwnd; return; }
	// WM_CREATE with a CREATESTRUCT
	static Bit32u cs = 0;
	if (!cs) cs = W32_HeapAlloc(48);
	mem_writed(cs + 0, ARG(11)); mem_writed(cs + 4, ARG(10)); mem_writed(cs + 8, ARG(9)); mem_writed(cs + 12, ARG(8));
	mem_writed(cs + 16, ARG(7)); mem_writed(cs + 20, ARG(6)); mem_writed(cs + 24, ARG(5)); mem_writed(cs + 28, ARG(4));
	mem_writed(cs + 32, ARG(3)); mem_writed(cs + 36, ARG(2)); mem_writed(cs + 40, ARG(1)); mem_writed(cs + 44, ARG(0));
	W32_Current()->cont.push_back(w.hwnd);
	Bit32u a[4] = { w.hwnd, WM_CREATE, 0, cs };
	W32_CallGuest(c, w.proc, 4, a, true);
}
static void CreateWindowExA_cont(W32Call &c) {
	Bit32u h = W32_Current()->cont.back(); W32_Current()->cont.pop_back();
	c.ret = (Bit32s)c.ret == -1 ? 0 : h;
}

static void ShowWindow(W32Call &c) {
	Wnd *w = wnd_of(ARG(0));
	if (!w) { c.ret = 0; return; }
	c.ret = w->visible ? 1 : 0;
	w->visible = ARG(1) != 0;
	if (w->visible && !w->shown_once) {
		w->shown_once = true;
		W32_PostMessage(w->hwnd, WM_ACTIVATEAPP, 1, 0);
		W32_PostMessage(w->hwnd, WM_ACTIVATE, 1, 0);
		W32_PostMessage(w->hwnd, WM_SETFOCUS, 0, 0);
		w->need_paint = true;
	}
}
static void SetWindowPos(W32Call &c) { c.ret = 1; }
static void GetWindowLongA(W32Call &c) {
	Wnd *w = wnd_of(ARG(0));
	if (!w) { c.ret = 0; return; }
	switch ((Bit32s)ARG(1)) {
	case -16: c.ret = w->style; break;
	case -20: c.ret = w->exstyle; break;
	case -4: c.ret = w->proc; break;
	case -21: c.ret = w->userdata; break;
	default: c.ret = 0;
	}
}
static void SetWindowLongA(W32Call &c) {
	Wnd *w = wnd_of(ARG(0));
	if (!w) { c.ret = 0; return; }
	Bit32u v = ARG(2);
	switch ((Bit32s)ARG(1)) {
	case -16: c.ret = w->style; w->style = v; break;
	case -20: c.ret = w->exstyle; w->exstyle = v; break;
	case -4: c.ret = w->proc; w->proc = v; break;
	case -21: c.ret = w->userdata; w->userdata = v; break;
	default: c.ret = 0;
	}
}
static void GetWindowPlacement(W32Call &c) {
	Bit32u p = ARG(1);
	mem_writed(p, 44); mem_writed(p + 4, 0); mem_writed(p + 8, 1);
	for (int i = 12; i < 44; i += 4) mem_writed(p + i, 0);
	mem_writed(p + 36, 640); mem_writed(p + 40, 480);
	c.ret = 1;
}
static void GetSystemMetrics(W32Call &c) {
	switch (ARG(0)) { case 0: c.ret = 640; break; case 1: c.ret = 480; break; case 19: c.ret = 1; break; default: c.ret = 0; }
}
static void ClientToScreen(W32Call &c) { c.ret = 1; }
static void InvalidateRect(W32Call &c) { Wnd *w = wnd_of(ARG(0)); if (w) w->need_paint = true; else for (size_t i = 0; i < wnds.size(); i++) wnds[i].need_paint = true; c.ret = 1; }
static void ValidateRect(W32Call &c) { Wnd *w = wnd_of(ARG(0)); if (w) w->need_paint = false; c.ret = 1; }
static void GetDC(W32Call &c) { c.ret = 0xDC000000 | (ARG(0) & 0xffffff); }
static void ReleaseDC(W32Call &c) { c.ret = 1; }
static void FillRect(W32Call &c);
static void DrawTextA(W32Call &c);
std::string W32_Backtrace(int max);
static void MessageBoxA(W32Call &c) {
	W32_Log("MessageBox [%s] %s (from %s)", W32_ReadStr(ARG(2)).c_str(), W32_ReadStr(ARG(1)).c_str(), W32_Backtrace(10).c_str());
	if (getenv("W32BOXSTRINGS")) {
		// (research: the strings the stack points to, a file's name among them)
		std::string seen;
		for (Bit32u a = c.esp; a < c.esp + 0x2000 && seen.size() < 600; a += 4) {
			const Bit32u p = mem_readd(a);
			if (p < 0x100000 || p > 0x3F00000) continue;
			std::string t;
			for (Bit32u k = 0; k < 64; k++) { const Bit8u ch = mem_readb(p + k); if (!ch) break; if (ch < 32 || ch > 126) { t.clear(); break; } t += (char)ch; }
			if (t.size() >= 4 && (t.find('.') != std::string::npos || t.find('\\') != std::string::npos)) seen += " [" + t + "]";
		}
		W32_Log("  strings on the stack:%s", seen.c_str());
	}
	c.ret = (ARG(3) & 0xf) == 4 ? 6 : 1;   // Yes for Yes/No, else OK
}
static void LoadIconA(W32Call &c) { c.ret = 0x1C0; }
static void LoadCursorA(W32Call &c) { c.ret = 0x1C4; }
static void LoadAcceleratorsA(W32Call &c) { c.ret = 0x1C8; }
static void TranslateAcceleratorA(W32Call &c) { c.ret = 0; }
static void LoadStringA(W32Call &c) {
	Bit32u id = ARG(1), buf = ARG(2), max = ARG(3);
	Bit32u e = W32_FindResource(ARG(0), (id >> 4) + 1, 6);
	if (!e || !max) { if (max) mem_writeb(buf, 0); c.ret = 0; return; }
	Bit32u p = W32_ResourceData(ARG(0), e, 0);
	for (Bit32u i = 0; i < (id & 15); i++) p += 2 + 2 * mem_readw(p);
	Bit16u len = mem_readw(p);
	Bit32u n = std::min<Bit32u>(len, max - 1);
	for (Bit32u i = 0; i < n; i++) mem_writeb(buf + i, (Bit8u)mem_readw(p + 2 + 2 * i));
	mem_writeb(buf + n, 0);
	c.ret = n;
}
static void ShowCursor(W32Call &c) { cursor_count += ARG(0) ? 1 : -1; c.ret = (Bit32u)cursor_count; }
int W32_CursorCount() { return cursor_count; }
static void SetCursorPos(W32Call &c) {
	mouse_x = (Bit32s)ARG(0); mouse_y = (Bit32s)ARG(1);
	c.ret = 1;
}
static void SetCapture(W32Call &c) { c.ret = capture; capture = ARG(0); }
static void EnableMenuItem(W32Call &c) { c.ret = 0; }

static void PostMessageA(W32Call &c) {
	W32_PostMessage(ARG(0), ARG(1), ARG(2), ARG(3));
	c.ret = 1;
}
static void SendMessageA(W32Call &c) {
	if (ARG(1) == 6 || ARG(1) == 7 || ARG(1) == 8 || ARG(1) == 0x1C) W32_Log("SendMessage %X %X %X from %08X", ARG(1), ARG(2), ARG(3), mem_readd(c.esp));
	Wnd *w = wnd_of(ARG(0));
	if (!w || !w->proc) { c.ret = 0; return; }
	Bit32u a[4] = { ARG(0), ARG(1), ARG(2), ARG(3) };
	W32_CallGuest(c, w->proc, 4, a, false);
}
static void PostQuitMessage(W32Call &c) { quit_posted = true; quit_code = ARG(0); }

static char key_char(Bit32u vk);
static void TranslateMessage(W32Call &c) {
	Bit32u p = ARG(0);
	Bit32u msg = mem_readd(p + 4);
	c.ret = 0;
	if (msg == WM_KEYDOWN || msg == WM_SYSKEYDOWN) {
		char ch = key_char(mem_readd(p + 8));
		if (ch) {
			// before anything else queued: it follows its key
			W32Msg m; m.hwnd = mem_readd(p); m.msg = msg == WM_KEYDOWN ? WM_CHAR : WM_SYSCHAR; m.wparam = (Bit8u)ch;
			m.lparam = mem_readd(p + 12); m.time = mem_readd(p + 16); m.x = mouse_x; m.y = mouse_y;
			queue.push_front(m);
			c.ret = 1;
		}
	}
}

static void GetMessageA(W32Call &c) {
	W32Msg m;
	if (take_message(m, ARG(1), ARG(2), ARG(3), true)) {
		write_msg(ARG(0), m);
		c.ret = m.msg == WM_QUIT ? 0 : 1;
		return;
	}
	// nothing: wait for a message or the next timer
	double next = 0;
	for (size_t i = 0; i < timers.size(); i++) if (!next || timers[i].next < next) next = timers[i].next;
	W32_Block(c, W32_WAITMSG, 0, next);
}

static void PeekMessageA(W32Call &c) {
	W32Msg m;
	if (take_message(m, ARG(1), ARG(2), ARG(3), (ARG(4) & 1) != 0)) {
		write_msg(ARG(0), m);
		c.ret = 1;
		return;
	}
	c.ret = 0;
	// (a program that only peeks spins: give the other threads their turn now and then)
	static int spins = 0;
	if (++spins >= 8) { spins = 0; W32_Yield(&c); }
}

static void DispatchMessageA(W32Call &c) {
	Bit32u p = ARG(0);
	Bit32u hwnd = mem_readd(p), msg = mem_readd(p + 4), wp = mem_readd(p + 8), lp = mem_readd(p + 12);
	if (msg == WM_TIMER && lp) {
		Bit32u a[4] = { hwnd, msg, wp, mem_readd(p + 16) };
		W32_CallGuest(c, lp, 4, a, false);
		return;
	}
	Wnd *w = wnd_of(hwnd);
	if (!w || !w->proc) { c.ret = 0; return; }
	Bit32u a[4] = { hwnd, msg, wp, lp };
	W32_CallGuest(c, w->proc, 4, a, false);
}

static void DefWindowProcA(W32Call &c) {
	Bit32u msg = ARG(1);
	c.ret = 0;
	if (msg == WM_CLOSE) {
		Wnd *w = wnd_of(ARG(0));
		if (w && w->proc) { Bit32u a[4] = { ARG(0), WM_DESTROY, 0, 0 }; W32_CallGuest(c, w->proc, 4, a, false); }
	} else if (msg == WM_PAINT) {
		Wnd *w = wnd_of(ARG(0)); if (w) w->need_paint = false;
	} else if (msg == WM_SETCURSOR) c.ret = 1;
}

static void SetTimer(W32Call &c) {
	Timer t;
	t.hwnd = ARG(0); t.id = ARG(0) ? ARG(1) : next_timer++; t.proc = ARG(3);
	t.every = ARG(2) ? ARG(2) : 1; t.next = W32_Now() + t.every; t.pending = false;
	for (size_t i = 0; i < timers.size(); i++) if (timers[i].hwnd == t.hwnd && timers[i].id == t.id) { timers[i] = t; c.ret = t.id; return; }
	timers.push_back(t);
	c.ret = t.id;
	if (w32_log) W32_Log("SetTimer %X id %X every %u ms", t.hwnd, t.id, ARG(2));
}
static void KillTimer(W32Call &c) {
	for (size_t i = 0; i < timers.size(); i++) if (timers[i].hwnd == ARG(0) && timers[i].id == ARG(1)) { timers.erase(timers.begin() + i); c.ret = 1; return; }
	c.ret = 0;
}

// ---------------------------------------------------------------- the keyboard

// Set 1 scan codes to virtual keys (extended ones after 0x80).
static Bit8u vk_of(int sc, bool ext) {
	static const Bit8u base[0x59] = {
		0, 0x1B, '1', '2', '3', '4', '5', '6', '7', '8', '9', '0', 0xBD, 0xBB, 0x08, 0x09,
		'Q', 'W', 'E', 'R', 'T', 'Y', 'U', 'I', 'O', 'P', 0xDB, 0xDD, 0x0D, 0x11, 'A', 'S',
		'D', 'F', 'G', 'H', 'J', 'K', 'L', 0xBA, 0xDE, 0xC0, 0x10, 0xDC, 'Z', 'X', 'C', 'V',
		'B', 'N', 'M', 0xBC, 0xBE, 0xBF, 0x10, 0x6A, 0x12, 0x20, 0x14, 0x70, 0x71, 0x72, 0x73, 0x74,
		0x75, 0x76, 0x77, 0x78, 0x79, 0x90, 0x91, 0x67, 0x68, 0x69, 0x6D, 0x64, 0x65, 0x66, 0x6B, 0x61,
		0x62, 0x63, 0x60, 0x6E, 0, 0, 0xE2, 0x7A, 0x7B };
	if (ext) {
		switch (sc) {
		case 0x1C: return 0x0D; case 0x1D: return 0x11; case 0x35: return 0x6F; case 0x38: return 0x12;
		case 0x47: return 0x24; case 0x48: return 0x26; case 0x49: return 0x21; case 0x4B: return 0x25;
		case 0x4D: return 0x27; case 0x4F: return 0x23; case 0x50: return 0x28; case 0x51: return 0x22;
		case 0x52: return 0x2D; case 0x53: return 0x2E;
		}
		return 0;
	}
	return sc < 0x59 ? base[sc] : 0;
}

static char key_char(Bit32u vk) {
	bool shift = shift_l || shift_r;
	if (ctrl && !alt) return 0;
	if (vk >= 'A' && vk <= 'Z') { bool up = shift != caps; return (char)(up ? vk : vk + 32); }
	if (vk >= '0' && vk <= '9') { static const char s[] = ")!@#$%^&*("; return shift ? s[vk - '0'] : (char)vk; }
	if (vk >= 0x60 && vk <= 0x69) return (char)('0' + vk - 0x60);
	switch (vk) {
	case 0x20: return ' '; case 0x0D: return '\r'; case 0x08: return 8; case 0x1B: return 27; case 0x09: return 9;
	case 0xBD: return shift ? '_' : '-'; case 0xBB: return shift ? '+' : '=';
	case 0xDB: return shift ? '{' : '['; case 0xDD: return shift ? '}' : ']';
	case 0xBA: return shift ? ':' : ';'; case 0xDE: return shift ? '"' : '\'';
	case 0xC0: return shift ? '~' : '`'; case 0xDC: return shift ? '|' : '\\';
	case 0xBC: return shift ? '<' : ','; case 0xBE: return shift ? '>' : '.'; case 0xBF: return shift ? '?' : '/';
	case 0x6A: return '*'; case 0x6B: return '+'; case 0x6D: return '-'; case 0x6E: return '.'; case 0x6F: return '/';
	}
	return 0;
}

void W32_KeyEvent(int sc, bool ext, bool pressed) {
	Bit8u vk = vk_of(sc & 0x7f, ext);
	if (!vk) return;
	if (sc == 0x2A) shift_l = pressed;
	if (sc == 0x36) shift_r = pressed;
	if (vk == 0x11) ctrl = pressed;
	if (vk == 0x12) alt = pressed;
	if (vk == 0x14 && pressed) caps = !caps;
	bool repeat = pressed && key_down[vk];
	key_down[vk] = pressed;
	Bit32u lp = 1 | ((Bit32u)(sc & 0x7f) << 16) | (ext ? 1u << 24 : 0) | (repeat ? 1u << 30 : 0) | (pressed ? 0 : (3u << 30));
	bool sys = alt || vk == 0x79;
	Bit32u msg = pressed ? (sys ? WM_SYSKEYDOWN : WM_KEYDOWN) : (sys ? WM_SYSKEYUP : WM_KEYUP);
	W32_PostMessage(W32_MainWindow(), msg, vk, lp);
}
bool W32_KeyDown(int vk) { return vk >= 0 && vk < 256 && key_down[vk]; }

// ---------------------------------------------------------------- the mouse

static Bit32u mk_flags() {
	return (mouse_buttons & 1 ? 1 : 0) | (mouse_buttons & 2 ? 2 : 0) | (mouse_buttons & 4 ? 0x10 : 0) |
	       ((shift_l || shift_r) ? 4 : 0) | (ctrl ? 8 : 0);
}
static int screen_w = 640, screen_h = 480;
void W32_ScreenSize(int w, int h) { screen_w = w; screen_h = h; }

void W32_MouseMove(float xrel, float yrel, float x, float y, bool emulate) {
	if (!emulate && x >= 0 && y >= 0 && x <= 1 && y <= 1) {
		mouse_x = (int)(x * screen_w); mouse_y = (int)(y * screen_h);
	} else {
		static float fx = 0, fy = 0;
		fx += xrel; fy += yrel;
		int dx = (int)fx, dy = (int)fy;
		fx -= dx; fy -= dy;
		mouse_x += dx; mouse_y += dy;
	}
	if (mouse_x < 0) mouse_x = 0;
	if (mouse_y < 0) mouse_y = 0;
	if (mouse_x >= screen_w) mouse_x = screen_w - 1;
	if (mouse_y >= screen_h) mouse_y = screen_h - 1;
	W32_PostMessage(capture ? capture : W32_MainWindow(), WM_MOUSEMOVE, mk_flags(), ((Bit32u)mouse_y << 16) | (Bit32u)(mouse_x & 0xffff));
}

void W32_MouseButton(int button, bool pressed) {
	if (button < 0 || button > 2) return;
	if (pressed) mouse_buttons |= 1 << button; else mouse_buttons &= ~(1 << button);
	static const Bit32u down[3] = { WM_LBUTTONDOWN, WM_RBUTTONDOWN, WM_MBUTTONDOWN };
	static const Bit32u up[3] = { WM_LBUTTONUP, WM_RBUTTONUP, WM_MBUTTONUP };
	W32_PostMessage(capture ? capture : W32_MainWindow(), pressed ? down[button] : up[button], mk_flags(),
	                ((Bit32u)mouse_y << 16) | (Bit32u)(mouse_x & 0xffff));
}

struct Dib { Bit32u bits, w, h, bpp, pitch; };

// ---------------------------------------------------------------- GDI

// Everything draws into the window's picture (w32_ddraw.cpp shows it when DirectDraw does not own the screen).
Bit32u *W32_GdiPixels(int &w, int &h);
void W32_GdiDirty();

struct DCState { Bit32u font, text, bk; int bkmode; };
struct Font { int h, w, weight; };
static std::map<Bit32u, DCState> dcs;
static std::map<Bit32u, Font> fonts;
static std::map<Bit32u, Bit32u> brushes;   // handle -> COLORREF
static Bit32u next_gdi = 0x0B100000;

static DCState &dc_of(Bit32u hdc) {
	if (!dcs.count(hdc)) { DCState d; d.font = 0; d.text = 0; d.bk = 0xffffff; d.bkmode = 2; dcs[hdc] = d; }
	return dcs[hdc];
}
static Bit32u rgb_of(Bit32u colorref) { return ((colorref & 0xff) << 16) | (colorref & 0xff00) | ((colorref >> 16) & 0xff); }

static void gdi_fill(int x0, int y0, int x1, int y1, Bit32u rgb) {
	int w, h; Bit32u *fb = W32_GdiPixels(w, h);
	x0 = std::max(0, x0); y0 = std::max(0, y0); x1 = std::min(w, x1); y1 = std::min(h, y1);
	for (int y = y0; y < y1; y++) for (int x = x0; x < x1; x++) fb[y * w + x] = rgb;
	W32_GdiDirty();
}

extern Bit8u int10_font_16[256 * 16];
static void gdi_glyph(int x0, int y0, Bit8u ch, int gw, int gh, Bit32u rgb, bool bold) {
	int w, h; Bit32u *fb = W32_GdiPixels(w, h);
	for (int y = 0; y < gh; y++) {
		int ty = y0 + y;
		if (ty < 0 || ty >= h) continue;
		Bit8u row = int10_font_16[ch * 16 + y * 16 / gh];
		for (int x = 0; x < gw; x++) {
			int fx = x * 8 / gw;
			bool on = (row & (0x80 >> fx)) != 0 || (bold && fx > 0 && (row & (0x80 >> (fx - 1))));
			int tx = x0 + x;
			if (on && tx >= 0 && tx < w) fb[ty * w + tx] = rgb;
		}
	}
}

static void GetStockObject(W32Call &c) { c.ret = 0x0B000000 | ARG(0); }
static void CreateSolidBrush(W32Call &c) { c.ret = next_gdi++; brushes[c.ret] = ARG(0); }
static void CreatePalette(W32Call &c) { c.ret = next_gdi++; }
static void CreateFontA(W32Call &c) {
	Font f; f.h = abs((Bit32s)ARG(0)); f.w = abs((Bit32s)ARG(1)); f.weight = ARG(4);
	if (!f.h) f.h = 16;
	if (!f.w) f.w = f.h / 2;
	c.ret = next_gdi++;
	fonts[c.ret] = f;
	if (w32_log) W32_Log("CreateFont %d x %d weight %d \"%s\"", f.h, f.w, f.weight, W32_ReadStr(ARG(13)).c_str());
}
static void SelectObject(W32Call &c) {
	DCState &d = dc_of(ARG(0));
	if (fonts.count(ARG(1))) { c.ret = d.font ? d.font : 0x0B00000D; d.font = ARG(1); }
	else c.ret = 0x0B000000;
}
static void SelectPalette(W32Call &c) { c.ret = 0x0B00000F; }
static void RealizePalette(W32Call &c) { c.ret = 0; }
static void SetTextColor(W32Call &c) { DCState &d = dc_of(ARG(0)); c.ret = d.text; d.text = ARG(1); }
static void SetBkMode(W32Call &c) { DCState &d = dc_of(ARG(0)); c.ret = d.bkmode; d.bkmode = ARG(1); }
static void DeleteObject(W32Call &c) {
	if (W32_HandleKind(ARG(0)) == W32H_GDI) {
		Dib *d = (Dib *)W32_HandleObj(ARG(0));
		if (d) { W32_FreePages(d->bits); delete d; }
		W32_CloseHandle(ARG(0));
	}
	fonts.erase(ARG(0)); brushes.erase(ARG(0));
	c.ret = 1;
}
static void GetDeviceCaps(W32Call &c) {
	switch (ARG(1)) {
	case 8: c.ret = 640; break;     // HORZRES
	case 10: c.ret = 480; break;    // VERTRES
	case 12: c.ret = 16; break;     // BITSPIXEL
	case 14: c.ret = 1; break;      // PLANES
	case 24: c.ret = 0xffffffff; break;   // NUMCOLORS
	case 38: c.ret = 0x7e99; break; // RASTERCAPS (no palette)
	case 104: c.ret = 0; break;     // SIZEPALETTE
	default: c.ret = 0;
	}
	if (w32_log) W32_Log("GetDeviceCaps %u = %u", ARG(1), c.ret);
}
static void LPtoDP(W32Call &c) { c.ret = 1; }

static void FillRect(W32Call &c) {
	Bit32u r = ARG(1), b = ARG(2);
	Bit32u color = 0;
	if (brushes.count(b)) color = brushes[b];
	else if ((b & 0xffffff00) == 0x0B000000) { static const Bit32u stock[] = { 0xffffff, 0xc0c0c0, 0x808080, 0x404040, 0, 0 }; if ((b & 0xff) == 5) { c.ret = 1; return; } color = stock[std::min<Bit32u>(b & 0xff, 5)]; }
	gdi_fill((Bit32s)mem_readd(r), (Bit32s)mem_readd(r + 4), (Bit32s)mem_readd(r + 8), (Bit32s)mem_readd(r + 12), rgb_of(color));
	c.ret = 1;
}

static void DrawTextA(W32Call &c) {
	std::string s = W32_ReadStr(ARG(1));
	if ((Bit32s)ARG(2) >= 0) s = s.substr(0, ARG(2));
	Bit32u r = ARG(3), fmt = ARG(4);
	DCState &d = dc_of(ARG(0));
	Font f; f.h = 16; f.w = 8; f.weight = 400;
	if (fonts.count(d.font)) f = fonts[d.font];
	int gw = std::max(4, f.w), gh = std::max(6, f.h);
	Bit32s l = (Bit32s)mem_readd(r), t = (Bit32s)mem_readd(r + 4), rr = (Bit32s)mem_readd(r + 8), b = (Bit32s)mem_readd(r + 12);
	// lines: the text's own breaks, and words wrapped at the rectangle's width with DT_WORDBREAK
	std::vector<std::string> lines;
	if (fmt & 0x20) lines.push_back(s);
	else {
		std::string cur;
		size_t i = 0;
		while (i <= s.size()) {
			if (i == s.size() || s[i] == '\n') { lines.push_back(cur); cur.clear(); i++; continue; }
			if (s[i] == '\r') { i++; continue; }
			if ((fmt & 0x10) && s[i] == ' ' && rr > l) {
				size_t nx = s.find_first_of(" \n", i + 1); if (nx == std::string::npos) nx = s.size();
				if ((Bit32s)((cur.size() + (nx - i)) * gw) > rr - l) { lines.push_back(cur); cur.clear(); i++; continue; }
			}
			cur += s[i++];
		}
	}
	Bit32s maxw = 0;
	for (size_t i = 0; i < lines.size(); i++) maxw = std::max<Bit32s>(maxw, (Bit32s)lines[i].size() * gw);
	Bit32s total = (Bit32s)lines.size() * gh;
	if (fmt & 0x400) {   // DT_CALCRECT
		mem_writed(r + 8, l + maxw); mem_writed(r + 12, t + total);
		c.ret = total; return;
	}
	Bit32s y = t;
	if ((fmt & 0x20) && (fmt & 4)) y = t + (b - t - gh) / 2;
	else if ((fmt & 0x20) && (fmt & 8)) y = b - gh;
	for (size_t i = 0; i < lines.size(); i++, y += gh) {
		Bit32s tw = (Bit32s)lines[i].size() * gw;
		Bit32s x = (fmt & 1) ? l + (rr - l - tw) / 2 : (fmt & 2) ? rr - tw : l;
		if (d.bkmode == 2) gdi_fill(x, y, x + tw, y + gh, rgb_of(d.bk));
		for (size_t k = 0; k < lines[i].size(); k++)
			gdi_glyph(x + (Bit32s)k * gw, y, (Bit8u)lines[i][k], gw, gh, rgb_of(d.text), f.weight >= 600);
	}
	W32_GdiDirty();
	if (w32_log) W32_Log("DrawText \"%s\" at %d,%d-%d,%d fmt %X color %06X", s.c_str(), l, t, rr, b, fmt, d.text);
	c.ret = total;
}

static void CreateDIBSection(W32Call &c) {
	Bit32u bmi = ARG(1);
	Dib *d = new Dib;
	d->w = mem_readd(bmi + 4);
	Bit32s h = (Bit32s)mem_readd(bmi + 8);
	d->h = h < 0 ? -h : h;
	d->bpp = mem_readw(bmi + 14);
	d->pitch = ((d->w * d->bpp + 31) / 32) * 4;
	d->bits = W32_AllocPages(d->pitch * d->h + 16);
	if (ARG(3)) mem_writed(ARG(3), d->bits);
	c.ret = W32_NewHandle(W32H_GDI, d);
	W32_Log("CreateDIBSection %ux%d %u bpp -> %08X", d->w, h, d->bpp, d->bits);
}

// StretchDIBits: a DIB (8 bits with its colours, 16 bits 5-5-5 or by its masks, 24, 32) into the window's picture.
static void StretchDIBits(W32Call &c) {
	Bit32s xd = (Bit32s)ARG(1), yd = (Bit32s)ARG(2), wd = (Bit32s)ARG(3), hd = (Bit32s)ARG(4);
	Bit32s xs = (Bit32s)ARG(5), ys = (Bit32s)ARG(6), ws = (Bit32s)ARG(7), hs = (Bit32s)ARG(8);
	Bit32u bits = ARG(9), bmi = ARG(10);
	Bit32s bw = (Bit32s)mem_readd(bmi + 4), bh = (Bit32s)mem_readd(bmi + 8);
	int bpp = mem_readw(bmi + 14);
	Bit32u comp = mem_readd(bmi + 16);
	bool topdown = bh < 0; if (bh < 0) bh = -bh;
	Bit32u pitch = ((Bit32u)(bw * bpp + 31) / 32) * 4;
	Bit32u pal[256];
	Bit32u hsize = mem_readd(bmi);
	if (bpp <= 8) for (int i = 0; i < 256; i++) { Bit32u q = mem_readd(bmi + hsize + 4 * i); pal[i] = q & 0xffffff; }
	Bit32u rm = 0x7c00, gm = 0x03e0, bm = 0x001f;
	if (bpp == 16 && comp == 3) { rm = mem_readd(bmi + hsize); gm = mem_readd(bmi + hsize + 4); bm = mem_readd(bmi + hsize + 8); }
	int fw, fh; Bit32u *fb = W32_GdiPixels(fw, fh);
	if (wd == 0 || hd == 0 || ws == 0 || hs == 0) { c.ret = 0; return; }
	// (a whole window's 640x480 took a few milliseconds through GDI then: 4 ms for 307200 pixels)
	W32_ChargeMs(4.0 * (double)((Bit64s)(wd < 0 ? -wd : wd) * (hd < 0 ? -hd : hd)) / 307200.0);
	const Bit64u memTop = (Bit64u)MEM_TotalPages() * 4096;
	if (bpp == 8 && wd == ws && hd == hs && wd > 0 && hd > 0) {
		// one to one (WC4's rooms): rows straight from memory through the palette
		for (Bit32s y = 0; y < hd; y++) {
			const Bit32s ty = yd + y, sy = ys + y;
			if (ty < 0 || ty >= fh || sy < 0 || sy >= bh) continue;
			const Bit32s row = topdown ? sy : bh - 1 - sy;
			const Bit32u src = bits + (Bit32u)row * pitch;
			Bit32s x0 = 0, x1 = wd;
			if (xd + x0 < 0) x0 = -xd;
			if (xs + x0 < 0) x0 = -xs;
			if (xd + x1 > fw) x1 = fw - xd;
			if (xs + x1 > bw) x1 = bw - xs;
			if (x1 <= x0 || (Bit64u)src + (Bit64u)(xs + x1) > memTop) continue;
			const Bit8u *in = (const Bit8u *)MemBase + src + xs;
			Bit32u *out = fb + ty * fw + xd;
			for (Bit32s x = x0; x < x1; x++) out[x] = pal[in[x]];
		}
		W32_GdiDirty();
		c.ret = (Bit32u)hs;
		return;
	}
	int rs = 0, gs = 0, bs = 0;
	{ Bit32u t; for (t = rm; t && !(t & 1); t >>= 1) rs++; for (t = gm; t && !(t & 1); t >>= 1) gs++; for (t = bm; t && !(t & 1); t >>= 1) bs++; }
	const Bit32u rmax = (rm >> rs) ? (rm >> rs) : 1, gmax = (gm >> gs) ? (gm >> gs) : 1, bmax = (bm >> bs) ? (bm >> bs) : 1;
	for (Bit32s y = 0; y < (hd < 0 ? -hd : hd); y++) {
		Bit32s ty = yd + y;
		if (ty < 0 || ty >= fh) continue;
		Bit32s sy = ys + (Bit32s)((Bit64s)y * hs / (hd < 0 ? -hd : hd));
		if (sy < 0 || sy >= bh) continue;
		Bit32s row = topdown ? sy : bh - 1 - sy;
		Bit32u src = bits + (Bit32u)row * pitch;
		for (Bit32s x = 0; x < wd; x++) {
			Bit32s tx = xd + x;
			if (tx < 0 || tx >= fw) continue;
			Bit32s sx = xs + (Bit32s)((Bit64s)x * ws / wd);
			if (sx < 0 || sx >= bw) continue;
			Bit32u v;
			if (bpp == 8) v = pal[mem_readb(src + sx)];
			else if (bpp == 16) {
				Bit32u p = mem_readw(src + 2 * sx);
				Bit32u r = ((p & rm) >> rs) * 255 / rmax, g = ((p & gm) >> gs) * 255 / gmax, b = ((p & bm) >> bs) * 255 / bmax;
				v = (r << 16) | (g << 8) | b;
			} else if (bpp == 24) v = mem_readb(src + 3 * sx) | (mem_readb(src + 3 * sx + 1) << 8) | (mem_readb(src + 3 * sx + 2) << 16);
			else v = mem_readd(src + 4 * sx) & 0xffffff;
			fb[ty * fw + tx] = v;
		}
	}
	W32_GdiDirty();
	c.ret = (Bit32u)hs;
}
void W32_RegisterUser32() {
	const char *U = "USER32.DLL";
	W32_Register(U, "RegisterClassA", 1, RegisterClassA);
	W32_Register(U, "CreateWindowExA", 12, CreateWindowExA, CreateWindowExA_cont);
	W32_Register(U, "ShowWindow", 2, ShowWindow);
	W32_Register(U, "SetWindowPos", 7, SetWindowPos);
	W32_Register(U, "GetWindowLongA", 2, GetWindowLongA);
	W32_Register(U, "SetWindowLongA", 3, SetWindowLongA);
	W32_Register(U, "GetWindowPlacement", 2, GetWindowPlacement);
	W32_Register(U, "GetSystemMetrics", 1, GetSystemMetrics);
	W32_Register(U, "ClientToScreen", 2, ClientToScreen);
	W32_Register(U, "InvalidateRect", 3, InvalidateRect);
	W32_Register(U, "ValidateRect", 2, ValidateRect);
	W32_Register(U, "GetDC", 1, GetDC);
	W32_Register(U, "ReleaseDC", 2, ReleaseDC);
	W32_Register(U, "FillRect", 3, FillRect);
	W32_Register(U, "DrawTextA", 5, DrawTextA);
	W32_Register(U, "MessageBoxA", 4, MessageBoxA);
	W32_Register(U, "LoadIconA", 2, LoadIconA);
	W32_Register(U, "LoadCursorA", 2, LoadCursorA);
	W32_Register(U, "LoadAcceleratorsA", 2, LoadAcceleratorsA);
	W32_Register(U, "TranslateAcceleratorA", 3, TranslateAcceleratorA);
	W32_Register(U, "LoadStringA", 4, LoadStringA);
	W32_Register(U, "ShowCursor", 1, ShowCursor);
	W32_Register(U, "SetCursorPos", 2, SetCursorPos);
	W32_Register(U, "SetCapture", 1, SetCapture);
	W32_Register(U, "EnableMenuItem", 3, EnableMenuItem);
	W32_Register(U, "PostMessageA", 4, PostMessageA);
	W32_Register(U, "SendMessageA", 4, SendMessageA);
	W32_Register(U, "PostQuitMessage", 1, PostQuitMessage);
	W32_Register(U, "TranslateMessage", 1, TranslateMessage);
	W32_Register(U, "GetMessageA", 4, GetMessageA);
	W32_Register(U, "PeekMessageA", 5, PeekMessageA);
	W32_Register(U, "DispatchMessageA", 1, DispatchMessageA);
	W32_Register(U, "DefWindowProcA", 4, DefWindowProcA);
	W32_Register(U, "SetTimer", 4, SetTimer);
	W32_Register(U, "KillTimer", 2, KillTimer);
}

void W32_RegisterGdi32() {
	const char *G = "GDI32.DLL";
	W32_Register(G, "GetStockObject", 1, GetStockObject);
	W32_Register(G, "CreateSolidBrush", 1, CreateSolidBrush);
	W32_Register(G, "CreatePalette", 1, CreatePalette);
	W32_Register(G, "CreateFontA", 14, CreateFontA);
	W32_Register(G, "SelectObject", 2, SelectObject);
	W32_Register(G, "SelectPalette", 3, SelectPalette);
	W32_Register(G, "RealizePalette", 1, RealizePalette);
	W32_Register(G, "SetTextColor", 2, SetTextColor);
	W32_Register(G, "SetBkMode", 2, SetBkMode);
	W32_Register(G, "DeleteObject", 1, DeleteObject);
	W32_Register(G, "GetDeviceCaps", 2, GetDeviceCaps);
	W32_Register(G, "LPtoDP", 3, LPtoDP);
	W32_Register(G, "CreateDIBSection", 6, CreateDIBSection);
	W32_Register(G, "StretchDIBits", 13, StretchDIBits);
}
