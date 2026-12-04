/*
 *  The Win32 layer: DirectSound (w32.h).  The program's sound buffers are
 *  emulated memory; every playing one is mixed (its rate, volume and pan) into
 *  one mixer channel of DOSBox's.
 */
#include "w32.h"
#include "regs.h"
#include "mixer.h"
#include <string.h>
#include <math.h>
#include <algorithm>

#define ARG(i) c.arg(i)

enum { DS_OK = 0, DSERR_INVALIDPARAM = 0x80070057, DSERR_GENERIC = 0x80004005, E_NOINTERFACE = 0x80004002 };

struct SBuf {
	bool used, primary, playing, looping;
	Bit32u mem, size;          // (a duplicate shares its original's memory)
	int rate, channels, bits;
	int freq;                  // SetFrequency (0: the format's)
	Bit32s volume, pan;        // hundredths of a dB
	double pos;                // bytes played (fractional: resampled)
	Bit32u refs, iface;
	int owner;                 // the buffer whose memory it is (itself unless duplicated)
	float gl, gr;              // gains from volume and pan
};
static std::vector<SBuf> bufs;
static Bit32u vt_ds = 0, vt_buf = 0, ds_iface = 0;
static MixerChannel *chan = 0;
static const int MIX_RATE = 22050;
static int primary_rate = 22050;

static int buf_of(Bit32u iface) {
	if (!iface || mem_readd(iface + 8) != 0x44535733) return -1;
	Bit32u i = mem_readd(iface + 4);
	return i < bufs.size() && bufs[i].used ? (int)i : -1;
}

static void gains(SBuf &b) {
	float v = b.volume <= -10000 ? 0.0f : powf(10.0f, b.volume / 2000.0f);
	float l = v, r = v;
	if (b.pan > 0) l *= b.pan >= 10000 ? 0.0f : powf(10.0f, -b.pan / 2000.0f);
	if (b.pan < 0) r *= b.pan <= -10000 ? 0.0f : powf(10.0f, b.pan / 2000.0f);
	b.gl = l; b.gr = r;
}

static int new_buf() {
	for (size_t i = 0; i < bufs.size(); i++) if (!bufs[i].used) { bufs[i] = SBuf(); bufs[i].used = true; return (int)i; }
	bufs.push_back(SBuf());
	bufs.back().used = true;
	return (int)bufs.size() - 1;
}

static Bit32u make_iface(int i) {
	Bit32u p = W32_HeapAlloc(16);
	mem_writed(p, vt_buf); mem_writed(p + 4, (Bit32u)i); mem_writed(p + 8, 0x44535733);
	bufs[i].iface = p;
	return p;
}

// ---------------------------------------------------------------- the mixer

static std::vector<Bit32s> acc;
static std::vector<Bit16s> out16;
static void mix(Bitu len) {
	acc.assign(len * 2, 0);
	for (size_t i = 0; i < bufs.size(); i++) {
		SBuf &b = bufs[i];
		if (!b.used || b.primary || !b.playing || !b.size) continue;
		int fb = b.channels * b.bits / 8;
		if (fb <= 0) continue;
		double step = (double)(b.freq ? b.freq : b.rate) / MIX_RATE * fb;
		Bit32u mem = bufs[b.owner].mem;
		Bit32u frames_total = b.size / fb;
		for (Bitu k = 0; k < len; k++) {
			Bit32u f = (Bit32u)(b.pos / fb);
			if (f >= frames_total) {
				if (b.looping) { b.pos -= (double)frames_total * fb; f = (Bit32u)(b.pos / fb); if (f >= frames_total) { b.pos = 0; f = 0; } }
				else { b.playing = false; b.pos = 0; break; }
			}
			Bit32u at = mem + f * fb;
			int l, r;
			if (b.bits == 16) { l = (Bit16s)mem_readw(at); r = b.channels == 2 ? (Bit16s)mem_readw(at + 2) : l; }
			else { l = ((int)mem_readb(at) - 128) << 8; r = b.channels == 2 ? ((int)mem_readb(at + 1) - 128) << 8 : l; }
			acc[k * 2] += (Bit32s)(l * b.gl);
			acc[k * 2 + 1] += (Bit32s)(r * b.gr);
			b.pos += step;
		}
	}
	out16.resize(len * 2);
	for (Bitu k = 0; k < len * 2; k++) out16[k] = (Bit16s)std::max(-32768, std::min(32767, acc[k]));
	chan->AddSamples_s16(len, &out16[0]);
}

// ---------------------------------------------------------------- IDirectSound

static void ds_ok(W32Call &c) { c.ret = DS_OK; }
static void ds_AddRef(W32Call &c) { c.ret = 2; }
static void ds_Release(W32Call &c) { c.ret = 1; }
static void ds_QueryInterface(W32Call &c) { c.ret = E_NOINTERFACE; if (ARG(2)) mem_writed(ARG(2), 0); }
static void ds_GetCaps(W32Call &c) {
	Bit32u p = ARG(1);
	Bit32u size = mem_readd(p);
	if (size < 8 || size > 256) size = 96;
	for (Bit32u i = 4; i < size; i += 4) mem_writed(p + i, 0);
	mem_writed(p + 4, 0x1 | 0x2 | 0x4 | 0x8 | 0x400 | 0x800);   // PRIMARY/SECONDARY 8/16 bits, mono, stereo
	mem_writed(p + 8, 4000); mem_writed(p + 12, 48000);           // the secondary rates
	mem_writed(p + 16, 1);                                        // primary buffers
	mem_writed(p + 20, 32); mem_writed(p + 24, 32);               // max mixing buffers / static
	c.ret = DS_OK;
}

static void read_format(Bit32u fmt, SBuf &b) {
	b.channels = mem_readw(fmt + 2);
	b.rate = mem_readd(fmt + 4);
	b.bits = mem_readw(fmt + 14);
	if (b.channels < 1 || b.channels > 2) b.channels = 1;
	if (b.bits != 8 && b.bits != 16) b.bits = 8;
	if (b.rate < 1000 || b.rate > 100000) b.rate = 22050;
}

static void ds_CreateSoundBuffer(W32Call &c) {
	Bit32u d = ARG(1);
	Bit32u flags = mem_readd(d + 4), bytes = mem_readd(d + 8), fmt = mem_readd(d + 16);
	int i = new_buf();
	SBuf &b = bufs[i];
	b.primary = (flags & 1) != 0;
	b.playing = b.looping = false;
	b.rate = 22050; b.channels = 2; b.bits = 16;
	if (fmt) read_format(fmt, b);
	b.size = b.primary ? 65536 : bytes;
	b.mem = W32_AllocPages(b.size + 16);
	b.freq = 0; b.volume = 0; b.pan = 0; b.pos = 0; b.refs = 1; b.owner = i;
	gains(b);
	mem_writed(ARG(2), make_iface(i));
	c.ret = DS_OK;
	if (w32_log > 1 || b.primary) W32_Log("CreateSoundBuffer %s%u bytes %d Hz %d bits %d ch (flags %X)", b.primary ? "primary " : "", b.size, b.rate, b.bits, b.channels, flags);
}

static void ds_DuplicateSoundBuffer(W32Call &c) {
	int o = buf_of(ARG(1));
	if (o < 0) { c.ret = DSERR_INVALIDPARAM; return; }
	int i = new_buf();
	SBuf &b = bufs[i];
	b = bufs[o];
	b.used = true; b.playing = false; b.looping = false; b.pos = 0; b.refs = 1;
	b.owner = bufs[o].owner;
	b.volume = 0; b.pan = 0; b.freq = 0;
	gains(b);
	mem_writed(ARG(2), make_iface(i));
	c.ret = DS_OK;
}

static void ds_SetCooperativeLevel(W32Call &c) { c.ret = DS_OK; }

// ---------------------------------------------------------------- IDirectSoundBuffer

static void b_AddRef(W32Call &c) { int i = buf_of(ARG(0)); c.ret = i >= 0 ? ++bufs[i].refs : 0; }
static void b_Release(W32Call &c) {
	int i = buf_of(ARG(0));
	if (i < 0) { c.ret = 0; return; }
	SBuf &b = bufs[i];
	if (--b.refs) { c.ret = b.refs; return; }
	b.playing = false;
	// memory freed when no duplicate uses it any more
	bool shared = false;
	for (size_t k = 0; k < bufs.size(); k++) if ((int)k != i && bufs[k].used && bufs[k].owner == b.owner) shared = true;
	if (b.owner == i && !shared) W32_FreePages(b.mem);
	else if (b.owner == i && shared) return;   // (kept until its duplicates go: marked unused only then)
	b.used = false;
	mem_writed(b.iface + 8, 0);
	c.ret = 0;
}
static void b_GetCaps(W32Call &c) {
	int i = buf_of(ARG(0));
	Bit32u p = ARG(1);
	mem_writed(p + 4, i >= 0 && bufs[i].primary ? 1 : 0x4);
	mem_writed(p + 8, i >= 0 ? bufs[i].size : 0);
	c.ret = DS_OK;
}
static void b_GetCurrentPosition(W32Call &c) {
	if (W32_SpinSleep(c)) return;
	int i = buf_of(ARG(0));
	if (i < 0) { c.ret = DSERR_INVALIDPARAM; return; }
	SBuf &b = bufs[i];
	int fb = b.channels * b.bits / 8;
	Bit32u play = b.primary ? 0 : ((Bit32u)b.pos / fb * fb) % (b.size ? b.size : 1);
	Bit32u write = (play + (Bit32u)((b.freq ? b.freq : b.rate) / 50) * fb) % (b.size ? b.size : 1);   // 20 ms ahead
	if (ARG(1)) mem_writed(ARG(1), play);
	if (ARG(2)) mem_writed(ARG(2), write);
	c.ret = DS_OK;
}
static void b_GetFormat(W32Call &c) {
	int i = buf_of(ARG(0));
	if (i < 0) { c.ret = DSERR_INVALIDPARAM; return; }
	SBuf &b = bufs[i];
	Bit32u p = ARG(1);
	if (p && ARG(2) >= 16) {
		mem_writew(p, 1); mem_writew(p + 2, (Bit16u)b.channels); mem_writed(p + 4, b.rate);
		mem_writed(p + 8, b.rate * b.channels * b.bits / 8); mem_writew(p + 12, (Bit16u)(b.channels * b.bits / 8)); mem_writew(p + 14, (Bit16u)b.bits);
		if (ARG(2) >= 18) mem_writew(p + 16, 0);
	}
	if (ARG(3)) mem_writed(ARG(3), 18);
	c.ret = DS_OK;
}
static void b_GetVolume(W32Call &c) { int i = buf_of(ARG(0)); if (ARG(1)) mem_writed(ARG(1), i >= 0 ? (Bit32u)bufs[i].volume : 0); c.ret = DS_OK; }
static void b_GetPan(W32Call &c) { int i = buf_of(ARG(0)); if (ARG(1)) mem_writed(ARG(1), i >= 0 ? (Bit32u)bufs[i].pan : 0); c.ret = DS_OK; }
static void b_GetFrequency(W32Call &c) { int i = buf_of(ARG(0)); if (ARG(1)) mem_writed(ARG(1), i >= 0 ? (Bit32u)(bufs[i].freq ? bufs[i].freq : bufs[i].rate) : 0); c.ret = DS_OK; }
static void b_GetStatus(W32Call &c) {
	int i = buf_of(ARG(0));
	Bit32u st = 0;
	if (i >= 0 && (bufs[i].playing || bufs[i].primary)) st = 1 | (bufs[i].looping || bufs[i].primary ? 4 : 0);
	if (ARG(1)) mem_writed(ARG(1), st);
	c.ret = DS_OK;
}
static void b_Lock(W32Call &c) {
	int i = buf_of(ARG(0));
	if (i < 0) { c.ret = DSERR_INVALIDPARAM; return; }
	SBuf &b = bufs[i];
	Bit32u off = ARG(1), n = ARG(2), flags = ARG(7);
	Bit32u size = b.size ? b.size : 1;
	if (flags & 2) { off = 0; n = b.size; }
	else if (flags & 1) {
		int fb = b.channels * b.bits / 8;
		off = (((Bit32u)b.pos / fb * fb) + (Bit32u)((b.freq ? b.freq : b.rate) / 50) * fb) % size;
	}
	off %= size;
	if (n > b.size) n = b.size;
	Bit32u n1 = std::min(n, b.size - off), n2 = n - n1;
	Bit32u mem = bufs[b.owner].mem;
	if (ARG(3)) mem_writed(ARG(3), mem + off);
	if (ARG(4)) mem_writed(ARG(4), n1);
	if (ARG(5)) mem_writed(ARG(5), n2 ? mem : 0);
	if (ARG(6)) mem_writed(ARG(6), n2);
	c.ret = DS_OK;
}
static void b_Unlock(W32Call &c) { c.ret = DS_OK; }
static void b_Play(W32Call &c) {
	int i = buf_of(ARG(0));
	if (i < 0) { c.ret = DSERR_INVALIDPARAM; return; }
	bufs[i].playing = true;
	bufs[i].looping = (ARG(3) & 1) != 0;
	c.ret = DS_OK;
}
static void b_Stop(W32Call &c) { int i = buf_of(ARG(0)); if (i >= 0) bufs[i].playing = false; c.ret = DS_OK; }
static void b_SetCurrentPosition(W32Call &c) { int i = buf_of(ARG(0)); if (i >= 0) bufs[i].pos = ARG(1); c.ret = DS_OK; }
static void b_SetFormat(W32Call &c) {
	int i = buf_of(ARG(0));
	if (i < 0 || !ARG(1)) { c.ret = DSERR_INVALIDPARAM; return; }
	read_format(ARG(1), bufs[i]);
	if (bufs[i].primary) primary_rate = bufs[i].rate;
	W32_Log("primary buffer format %d Hz %d bits %d channels", bufs[i].rate, bufs[i].bits, bufs[i].channels);
	c.ret = DS_OK;
}
static void b_SetVolume(W32Call &c) { int i = buf_of(ARG(0)); if (i >= 0) { bufs[i].volume = (Bit32s)ARG(1); gains(bufs[i]); } c.ret = DS_OK; }
static void b_SetPan(W32Call &c) { int i = buf_of(ARG(0)); if (i >= 0) { bufs[i].pan = (Bit32s)ARG(1); gains(bufs[i]); } c.ret = DS_OK; }
static void b_SetFrequency(W32Call &c) { int i = buf_of(ARG(0)); if (i >= 0) bufs[i].freq = (int)ARG(1); c.ret = DS_OK; }
static void b_Restore(W32Call &c) { c.ret = DS_OK; }

// ---------------------------------------------------------------- DirectSoundCreate

static void DirectSoundCreate(W32Call &c) {
	if (!chan) chan = MIXER_AddChannel(mix, MIX_RATE, "W32DSOUND");
	chan->Enable(true);
	if (!ds_iface) {
		ds_iface = W32_HeapAlloc(16);
		mem_writed(ds_iface, vt_ds); mem_writed(ds_iface + 4, 0); mem_writed(ds_iface + 8, 0x44535734);
	}
	mem_writed(ARG(1), ds_iface);
	c.ret = DS_OK;
	W32_Log("DirectSoundCreate");
}

struct DMethod { const char *name; int nargs; W32Fn fn; };
static Bit32u vtable(const char *iface, const DMethod *m, int n) {
	Bit32u vt = W32_HeapAlloc(4 * (Bit32u)n + 4);
	std::string dll = std::string("DSOUND.") + iface;
	for (int i = 0; i < n; i++) {
		W32_Register(dll.c_str(), m[i].name, m[i].nargs, m[i].fn ? m[i].fn : ds_ok);
		mem_writed(vt + 4 * i, W32_ThunkFor(dll.c_str(), m[i].name));
	}
	return vt;
}

void W32_DSoundSetup() {
	for (size_t i = 0; i < bufs.size(); i++) bufs[i].used = false;
	bufs.clear();
	ds_iface = 0;
	if (chan) chan->Enable(false);
	static const DMethod ds[] = {
		{"QueryInterface",3,ds_QueryInterface}, {"AddRef",1,ds_AddRef}, {"Release",1,ds_Release},
		{"CreateSoundBuffer",4,ds_CreateSoundBuffer}, {"GetCaps",2,ds_GetCaps}, {"DuplicateSoundBuffer",3,ds_DuplicateSoundBuffer},
		{"SetCooperativeLevel",3,ds_SetCooperativeLevel}, {"Compact",1,ds_ok}, {"GetSpeakerConfig",2,0},
		{"SetSpeakerConfig",2,0}, {"Initialize",2,0},
	};
	vt_ds = vtable("IDirectSound", ds, sizeof ds / sizeof ds[0]);
	static const DMethod b[] = {
		{"QueryInterface",3,ds_QueryInterface}, {"AddRef",1,b_AddRef}, {"Release",1,b_Release}, {"GetCaps",2,b_GetCaps},
		{"GetCurrentPosition",3,b_GetCurrentPosition}, {"GetFormat",4,b_GetFormat}, {"GetVolume",2,b_GetVolume},
		{"GetPan",2,b_GetPan}, {"GetFrequency",2,b_GetFrequency}, {"GetStatus",2,b_GetStatus}, {"Initialize",3,0},
		{"Lock",8,b_Lock}, {"Play",4,b_Play}, {"SetCurrentPosition",2,b_SetCurrentPosition}, {"SetFormat",2,b_SetFormat},
		{"SetVolume",2,b_SetVolume}, {"SetPan",2,b_SetPan}, {"SetFrequency",2,b_SetFrequency}, {"Stop",1,b_Stop},
		{"Unlock",5,b_Unlock}, {"Restore",1,b_Restore},
	};
	vt_buf = vtable("IDirectSoundBuffer", b, sizeof b / sizeof b[0]);
}

void W32_DSoundStop() {
	for (size_t i = 0; i < bufs.size(); i++) bufs[i].playing = false;
	if (chan) chan->Enable(false);
}

void W32_RegisterDSound() {
	W32_Register("DSOUND.DLL", "DirectSoundCreate", 3, DirectSoundCreate);
}
