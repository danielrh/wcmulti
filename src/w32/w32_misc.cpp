/*
 *  The Win32 layer: ADVAPI32 (the registry), WINMM (wave output, the joystick)
 *  and mpeg2.dll's MPEG player (w32.h).
 */
#include "w32.h"
#include "joystick.h"
#include "regs.h"
#include "mixer.h"
#include <string.h>
#include <algorithm>

#define ARG(i) c.arg(i)

// ---------------------------------------------------------------- the registry

struct RegKey { std::string path; };
static std::map<std::string, std::map<std::string, std::string> > reg_values;   // key path -> name -> string value

static std::string upper(std::string s) { for (size_t i = 0; i < s.size(); i++) s[i] = (char)toupper((unsigned char)s[i]); return s; }

void W32_RegSet(const std::string &key, const std::string &name, const std::string &value) {
	reg_values[upper(key)][upper(name)] = value;
}

static void RegOpenKeyExA(W32Call &c) {
	Bit32u root = ARG(0);
	std::string sub = W32_ReadStr(ARG(1));
	std::string base = root == 0x80000002 ? "HKLM\\" : root == 0x80000001 ? "HKCU\\" : "";
	RegKey *k0 = (W32_HandleKind(root) == W32H_OTHER) ? (RegKey *)W32_HandleObj(root) : 0;
	if (k0) base = k0->path + "\\";
	std::string path = upper(base + sub);
	W32_Log("RegOpenKeyEx %s", path.c_str());
	if (!reg_values.count(path)) { c.ret = 2; return; }
	RegKey *k = new RegKey; k->path = path;
	mem_writed(ARG(4), W32_NewHandle(W32H_OTHER, k));
	c.ret = 0;
}
static void RegQueryValueExA(W32Call &c) {
	if (W32_HandleKind(ARG(0)) != W32H_OTHER) { c.ret = 6; return; }
	RegKey *k = (RegKey *)W32_HandleObj(ARG(0));
	std::string name = upper(W32_ReadStr(ARG(1)));
	std::map<std::string, std::string> &vals = reg_values[k->path];
	W32_Log("RegQueryValueEx %s\\%s", k->path.c_str(), name.c_str());
	if (!vals.count(name)) { c.ret = 2; return; }
	const std::string &v = vals[name];
	if (ARG(3)) mem_writed(ARG(3), 1);   // REG_SZ
	Bit32u cap = ARG(5) ? mem_readd(ARG(5)) : 0;
	if (ARG(5)) mem_writed(ARG(5), (Bit32u)v.size() + 1);
	if (ARG(4)) {
		if (cap < v.size() + 1) { c.ret = 234; return; }   // ERROR_MORE_DATA
		W32_WriteStr(ARG(4), v, cap);
	}
	c.ret = 0;
}
static void RegCloseKey(W32Call &c) {
	if (W32_HandleKind(ARG(0)) == W32H_OTHER) { delete (RegKey *)W32_HandleObj(ARG(0)); W32_CloseHandle(ARG(0)); }
	c.ret = 0;
}

void W32_RegisterAdvapi32() {
	W32_Register("ADVAPI32.DLL", "RegOpenKeyExA", 5, RegOpenKeyExA);
	W32_Register("ADVAPI32.DLL", "RegQueryValueExA", 6, RegQueryValueExA);
	W32_Register("ADVAPI32.DLL", "RegCloseKey", 1, RegCloseKey);
}

// ---------------------------------------------------------------- wave output

struct WaveOut {
	Bit32u handle, callback, instance, flags;
	int rate, channels, bits;
	MixerChannel *chan;
	std::deque<Bit32u> hdrs;     // queued WAVEHDRs
	Bit32u pos;                  // bytes played of the first
	bool paused, closed;
	Bit32u vol;
};
static std::vector<WaveOut *> waves;
static int wave_playing = -1;

static WaveOut *wave_of(Bit32u h) {
	for (size_t i = 0; i < waves.size(); i++) if (waves[i]->handle == h && !waves[i]->closed) return waves[i];
	return 0;
}

static void wave_done(WaveOut *w, Bit32u hdr) {
	mem_writed(hdr + 16, (mem_readd(hdr + 16) & ~0x10u) | 0x1);   // not INQUEUE, DONE
	if ((w->flags & 0x70000) == 0x30000 && w->callback) {
		Bit32u a[5] = { w->handle, 0x3BD, w->instance, hdr, 0 };   // WOM_DONE
		W32_QueueAsync(w->callback, 5, a);
	} else if ((w->flags & 0x70000) == 0x10000 && w->callback) {
		W32_PostMessage(w->callback, 0x3BD, w->handle, hdr);       // MM_WOM_DONE
	}
}

// The mixer asks for len frames: taken from the queued buffers in order.
static std::vector<Bit16s> mixbuf;
static void wave_mix(Bitu len, WaveOut *w) {
	mixbuf.assign(len * 2, 0);
	Bitu got = 0;
	int fb = w->channels * w->bits / 8;
	while (got < len && !w->paused && !w->hdrs.empty()) {
		Bit32u h = w->hdrs.front();
		Bit32u data = mem_readd(h), size = mem_readd(h + 4);
		while (got < len && w->pos + fb <= size) {
			Bit32u at = data + w->pos;
			Bit16s l, r;
			if (w->bits == 16) { l = (Bit16s)mem_readw(at); r = w->channels == 2 ? (Bit16s)mem_readw(at + 2) : l; }
			else { l = (Bit16s)(((int)mem_readb(at) - 128) << 8); r = w->channels == 2 ? (Bit16s)(((int)mem_readb(at + 1) - 128) << 8) : l; }
			mixbuf[got * 2] = l; mixbuf[got * 2 + 1] = r;
			got++;
			w->pos += fb;
		}
		if (w->pos + fb > size) { w->hdrs.pop_front(); w->pos = 0; wave_done(w, h); }
	}
	w->chan->AddSamples_s16(len, &mixbuf[0]);
}

#define WAVE_HANDLER(n) static void wave_handler##n(Bitu len) { if (n < (int)waves.size() && !waves[n]->closed) wave_mix(len, waves[n]); else { mixbuf.assign(len * 2, 0); MIXER_FindChannel("W32WAVE" #n)->AddSamples_s16(len, &mixbuf[0]); } }
WAVE_HANDLER(0) WAVE_HANDLER(1) WAVE_HANDLER(2) WAVE_HANDLER(3) WAVE_HANDLER(4) WAVE_HANDLER(5) WAVE_HANDLER(6) WAVE_HANDLER(7)
static MIXER_Handler wave_handlers[8] = { wave_handler0, wave_handler1, wave_handler2, wave_handler3, wave_handler4, wave_handler5, wave_handler6, wave_handler7 };

static void waveOutGetDevCapsA(W32Call &c) {
	Bit32u p = ARG(1);
	for (Bit32u i = 0; i < ARG(2); i += 2) mem_writew(p + i, 0);
	mem_writew(p, 1); mem_writew(p + 2, 1); mem_writed(p + 4, 0x0400);
	W32_WriteStr(p + 8, "DOSBox Wave", 32);
	mem_writed(p + 40, 0xfff); mem_writew(p + 44, 2); mem_writed(p + 48, 0x4 | 0x8);
	c.ret = 0;
}

static void waveOutOpen(W32Call &c) {
	Bit32u fmt = ARG(2), flags = ARG(5);
	int tag = mem_readw(fmt), ch = mem_readw(fmt + 2), rate = mem_readd(fmt + 4), bits = mem_readw(fmt + 14);
	if (tag != 1 || (bits != 8 && bits != 16) || ch < 1 || ch > 2) { c.ret = 32; return; }   // WAVERR_BADFORMAT
	if (flags & 1) { c.ret = 0; return; }   // WAVE_FORMAT_QUERY
	int slot = -1;
	for (size_t i = 0; i < waves.size(); i++) if (waves[i]->closed) { slot = (int)i; break; }
	if (slot < 0) {
		if (waves.size() >= 8) { c.ret = 4; return; }   // MMSYSERR_ALLOCATED
		waves.push_back(new WaveOut());
		slot = (int)waves.size() - 1;
		char name[16]; sprintf(name, "W32WAVE%d", slot);
		waves[slot]->chan = MIXER_AddChannel(wave_handlers[slot], rate, strdup(name));
	}
	WaveOut *w = waves[slot];
	w->handle = 0x5700 + (Bit32u)slot * 4 + 1; w->callback = ARG(3); w->instance = ARG(4); w->flags = flags;
	w->rate = rate; w->channels = ch; w->bits = bits;
	w->hdrs.clear(); w->pos = 0; w->paused = false; w->closed = false; w->vol = 0xffffffff;
	w->chan->SetFreq(rate);
	w->chan->Enable(true);
	mem_writed(ARG(0), w->handle);
	if ((flags & 0x70000) == 0x30000) {
		Bit32u a[5] = { w->handle, 0x3BB, w->instance, 0, 0 };   // WOM_OPEN
		W32_QueueAsync(w->callback, 5, a);
	}
	W32_Log("waveOutOpen %d Hz %d bits %d channels, callback %08X (%X)", rate, bits, ch, w->callback, flags);
	c.ret = 0;
}
static void waveOutClose(W32Call &c) {
	WaveOut *w = wave_of(ARG(0));
	if (!w) { c.ret = 5; return; }
	if (!w->hdrs.empty()) { c.ret = 33; return; }   // WAVERR_STILLPLAYING
	w->closed = true;
	w->chan->Enable(false);
	if ((w->flags & 0x70000) == 0x30000) {
		Bit32u a[5] = { w->handle, 0x3BC, w->instance, 0, 0 };   // WOM_CLOSE
		W32_QueueAsync(w->callback, 5, a);
	}
	c.ret = 0;
}
static void waveOutPrepareHeader(W32Call &c) { mem_writed(ARG(1) + 16, mem_readd(ARG(1) + 16) | 2); c.ret = 0; }
static void waveOutUnprepareHeader(W32Call &c) {
	if (mem_readd(ARG(1) + 16) & 0x10) { c.ret = 33; return; }
	mem_writed(ARG(1) + 16, mem_readd(ARG(1) + 16) & ~2u); c.ret = 0;
}
static void waveOutWrite(W32Call &c) {
	WaveOut *w = wave_of(ARG(0));
	if (!w) { c.ret = 5; return; }
	Bit32u h = ARG(1);
	mem_writed(h + 16, (mem_readd(h + 16) & ~1u) | 0x10);
	w->hdrs.push_back(h);
	c.ret = 0;
}
static void waveOutReset(W32Call &c) {
	WaveOut *w = wave_of(ARG(0));
	if (!w) { c.ret = 5; return; }
	while (!w->hdrs.empty()) { Bit32u h = w->hdrs.front(); w->hdrs.pop_front(); wave_done(w, h); }
	w->pos = 0; w->paused = false;
	c.ret = 0;
}
static void waveOutPause(W32Call &c) { WaveOut *w = wave_of(ARG(0)); if (w) w->paused = true; c.ret = w ? 0 : 5; }
static void waveOutRestart(W32Call &c) { WaveOut *w = wave_of(ARG(0)); if (w) w->paused = false; c.ret = w ? 0 : 5; }
static void waveOutGetVolume(W32Call &c) { WaveOut *w = wave_of(ARG(0)); if (ARG(1)) mem_writed(ARG(1), w ? w->vol : 0xffffffff); c.ret = 0; }
static void waveOutSetVolume(W32Call &c) {
	WaveOut *w = wave_of(ARG(0));
	if (w) { w->vol = ARG(1); w->chan->SetVolume((w->vol & 0xffff) / 65535.0f, (w->vol >> 16) / 65535.0f); }
	c.ret = 0;
}
static void DefDriverProc(W32Call &c) { c.ret = 0; }

void W32_WinmmTick() {}

// ---------------------------------------------------------------- the joystick

// Joystick 1 is DOSBox's own (the page's built-in pad, or a host's stick): two axes and four buttons, read when the
// game asks; none enabled, unplugged (JOYERR_UNPLUGGED).
static bool joy_there(Bit32u id) { return id == 0 && JOYSTICK_IsEnabled(0); }
static Bit32u joy_axis(float v) {
	if (v < -1.0f) v = -1.0f;
	if (v > 1.0f) v = 1.0f;
	return (Bit32u)((v + 1.0f) * 32767.5f);
}
static void joyGetDevCapsA(W32Call &c) {
	const Bit32u id = c.arg(0), caps = c.arg(1), size = c.arg(2);
	if (!joy_there(id)) { c.ret = 167; return; }
	if (!caps || size < 404) { c.ret = 165; return; }      // (JOYERR_PARMS)
	for (Bit32u i = 0; i < 404; i++) mem_writeb(caps + i, 0);
	mem_writew(caps + 0, 1);                                // wMid, wPid
	mem_writew(caps + 2, 1);
	const char *name = "Game port joystick";
	for (Bit32u i = 0; name[i]; i++) mem_writeb(caps + 4 + i, (Bit8u)name[i]);
	mem_writed(caps + 40, 65535);                           // wXmax (wXmin 0)
	mem_writed(caps + 48, 65535);                           // wYmax
	mem_writed(caps + 56, 65535);                           // wZmax
	mem_writed(caps + 60, 4);                               // wNumButtons
	mem_writed(caps + 64, 10);                              // wPeriodMin, wPeriodMax
	mem_writed(caps + 68, 1000);
	mem_writed(caps + 100, 2);                              // wMaxAxes, wNumAxes, wMaxButtons
	mem_writed(caps + 104, 2);
	mem_writed(caps + 108, 4);
	c.ret = 0;
}
static void joyGetPosEx(W32Call &c) {
	const Bit32u id = c.arg(0), ji = c.arg(1);
	if (!joy_there(id)) { c.ret = 167; return; }
	if (!ji || mem_readd(ji) < 0x34) { c.ret = 165; return; }
	mem_writed(ji + 8, joy_axis(JOYSTICK_GetMove_X(0)));    // dwXpos, dwYpos
	mem_writed(ji + 12, joy_axis(JOYSTICK_GetMove_Y(0)));
	mem_writed(ji + 16, 32767);                             // dwZpos, dwRpos, dwUpos, dwVpos: centred
	mem_writed(ji + 20, 32767);
	mem_writed(ji + 24, 32767);
	mem_writed(ji + 28, 32767);
	Bit32u buttons = 0, count = 0;
	for (Bit32u b = 0; b < 4; b++) if (JOYSTICK_GetButton(b >> 1, b & 1)) { buttons |= 1u << b; count++; }
	mem_writed(ji + 32, buttons);                           // dwButtons, dwButtonNumber
	mem_writed(ji + 36, count);
	mem_writed(ji + 40, 0xFFFF);                            // dwPOV: JOY_POVCENTERED
	c.ret = 0;
}

void W32_RegisterWinmm() {
	const char *W = "WINMM.DLL";
	W32_Register(W, "waveOutGetDevCapsA", 3, waveOutGetDevCapsA);
	W32_Register(W, "waveOutOpen", 6, waveOutOpen);
	W32_Register(W, "waveOutClose", 1, waveOutClose);
	W32_Register(W, "waveOutPrepareHeader", 3, waveOutPrepareHeader);
	W32_Register(W, "waveOutUnprepareHeader", 3, waveOutUnprepareHeader);
	W32_Register(W, "waveOutWrite", 3, waveOutWrite);
	W32_Register(W, "waveOutReset", 1, waveOutReset);
	W32_Register(W, "waveOutPause", 1, waveOutPause);
	W32_Register(W, "waveOutRestart", 1, waveOutRestart);
	W32_Register(W, "waveOutGetVolume", 2, waveOutGetVolume);
	W32_Register(W, "waveOutSetVolume", 2, waveOutSetVolume);
	W32_Register(W, "DefDriverProc", 5, DefDriverProc);
	W32_Register(W, "joyGetDevCapsA", 3, joyGetDevCapsA);
	W32_Register(W, "joyGetPosEx", 2, joyGetPosEx);
}

void W32_WaveReset() {
	for (size_t i = 0; i < waves.size(); i++) { waves[i]->closed = true; waves[i]->hdrs.clear(); if (waves[i]->chan) waves[i]->chan->Enable(false); }
}
