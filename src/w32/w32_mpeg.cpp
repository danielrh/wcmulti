/*
 *  The Win32 layer: mpeg2.dll's MPEG player (WC4's DVD movies, w32.h).  A movie
 *  is a DVD VOB (an MPEG-2 program stream: MPEG-2 video 704x480, AC-3 audio in
 *  private stream 1): read from the drive, the video decoded by libmpeg2 into
 *  the window's picture at the destination rectangle, the audio by liba52 (down
 *  to stereo) into a 48 kHz mixer channel; frames shown on the emulated clock.
 */
#include "w32.h"
#include "regs.h"
#include "mixer.h"
#include "dos_inc.h"
#include "dos_system.h"
#include <string.h>
#include <algorithm>
extern "C" {
#include <inttypes.h>
#include "../libs/mpeg2/mpeg2.h"
#include "../libs/a52/a52.h"
}

#define ARG(i) c.arg(i)

Bit32u *W32_GdiPixels(int &w, int &h);
void W32_GdiDirty();

struct Rect { Bit32s l, t, r, b; };

static struct Movie {
	W32Reader *f;
	std::string name;
	bool open, playing, eof, user_break, shown;
	mpeg2dec_t *dec;
	a52_state_t *a52;
	std::vector<Bit8u> pack, abuf;
	double start_ms, frame_ms;
	Bit32u shown_frames;
	Rect src, dst;
} mv;

static MixerChannel *mchan = 0;
static std::deque<Bit16s> maudio;        // stereo, interleaved
static const size_t MAUDIO_MAX = 48000 * 2 * 4;

static void movie_mix(Bitu len) {
	static std::vector<Bit16s> out;
	out.assign(len * 2, 0);
	Bitu n = std::min<Bitu>(len * 2, maudio.size());
	for (Bitu i = 0; i < n; i++) { out[i] = maudio.front(); maudio.pop_front(); }
	mchan->AddSamples_s16(len, &out[0]);
}

// ---------------------------------------------------------------- the stream

static bool read_pack() {
	if (!mv.f || mv.eof) return false;
	// (32 packs at a time: a read from the browser's storage is a round trip)
	static std::vector<Bit8u> chunk;
	static size_t at = 0;
	if (at >= chunk.size()) {
		chunk.resize(2048 * 32);
		Bit32u got = 0;
		if (!mv.f->Read(&chunk[0], (Bit32u)chunk.size(), &got) || !got) { mv.eof = true; chunk.clear(); at = 0; return false; }
		chunk.resize(got); at = 0;
	}
	size_t n = std::min<size_t>(2048, chunk.size() - at);
	mv.pack.assign(chunk.begin() + at, chunk.begin() + at + n);
	at += n;
	if (at >= chunk.size()) { chunk.clear(); at = 0; }
	return true;
}

static void audio_bytes(const Bit8u *p, size_t n) {
	mv.abuf.insert(mv.abuf.end(), p, p + n);
	size_t pos = 0;
	while (mv.abuf.size() - pos >= 7) {
		int flags, rate, bitrate;
		int len = a52_syncinfo(&mv.abuf[pos], &flags, &rate, &bitrate);
		if (!len) { pos++; continue; }
		if (mv.abuf.size() - pos < (size_t)len) break;
		flags = A52_STEREO | A52_ADJUST_LEVEL;
		sample_t level = 1, bias = 0;
		if (a52_frame(mv.a52, &mv.abuf[pos], &flags, &level, bias) == 0) {
			for (int b = 0; b < 6; b++) {
				if (a52_block(mv.a52)) break;
				sample_t *s = a52_samples(mv.a52);
				if (maudio.size() > MAUDIO_MAX) continue;
				for (int i = 0; i < 256; i++) {
					float l = s[i] * 32767.0f, r = s[256 + i] * 32767.0f;
					maudio.push_back((Bit16s)std::max(-32768.0f, std::min(32767.0f, l)));
					maudio.push_back((Bit16s)std::max(-32768.0f, std::min(32767.0f, r)));
				}
			}
		}
		pos += len;
	}
	mv.abuf.erase(mv.abuf.begin(), mv.abuf.begin() + pos);
}

// One pack's PES packets: video to libmpeg2, AC-3 (sub-stream 0x80) to liba52.
static void demux_pack() {
	const Bit8u *p = &mv.pack[0], *end = p + mv.pack.size();
	while (p + 6 <= end) {
		if (p[0] != 0 || p[1] != 0 || p[2] != 1) { p++; continue; }
		Bit8u id = p[3];
		if (id == 0xBA) {   // the pack header
			if ((p[4] & 0xC0) == 0x40) { if (p + 14 > end) break; p += 14 + (p[13] & 7); }
			else p += 12;
			continue;
		}
		if (id < 0xB9) { p += 4; continue; }
		Bit32u len = (p[4] << 8) | p[5];
		const Bit8u *pl = p + 6, *pe = std::min(end, pl + len);
		if (id == 0xE0 || id == 0xBD) {
			if (pl + 3 > pe) break;
			const Bit8u *data = pl + 3 + pl[2];
			if (id == 0xE0) {
				if (data < pe) mpeg2_buffer(mv.dec, (uint8_t *)data, (uint8_t *)pe);
			} else if (data + 4 <= pe && (data[0] & 0xF8) == 0x80) {
				audio_bytes(data + 4, pe - (data + 4));
			}
		}
		p = pe;
	}
}

// ---------------------------------------------------------------- pictures

static inline Bit8u clamp8(int v) { return (Bit8u)(v < 0 ? 0 : v > 255 ? 255 : v); }

static void show_picture(const mpeg2_info_t *info) {
	const mpeg2_sequence_t *seq = info->sequence;
	const mpeg2_fbuf_t *fb = info->display_fbuf;
	if (!seq || !fb) return;
	int fw, fh;
	Bit32u *pix = W32_GdiPixels(fw, fh);
	int sw = seq->width, sh = seq->height, cw = seq->chroma_width;
	int sx0 = std::max(0, (int)mv.src.l), sy0 = std::max(0, (int)mv.src.t);
	int sx1 = std::min(sw, (int)(mv.src.r > mv.src.l ? mv.src.r : sw)), sy1 = std::min(sh, (int)(mv.src.b > mv.src.t ? mv.src.b : sh));
	int dx0 = mv.dst.l, dy0 = mv.dst.t, dx1 = mv.dst.r > mv.dst.l ? mv.dst.r : fw, dy1 = mv.dst.b > mv.dst.t ? mv.dst.b : fh;
	int dw = dx1 - dx0, dh = dy1 - dy0;
	if (dw <= 0 || dh <= 0) return;
	for (int y = 0; y < dh; y++) {
		int ty = dy0 + y;
		if (ty < 0 || ty >= fh) continue;
		int syy = sy0 + (int)((Bit64s)y * (sy1 - sy0) / dh);
		const Bit8u *Y = fb->buf[0] + syy * sw, *U = fb->buf[1] + (syy >> 1) * cw, *V = fb->buf[2] + (syy >> 1) * cw;
		Bit32u *row = pix + ty * fw;
		for (int x = 0; x < dw; x++) {
			int tx = dx0 + x;
			if (tx < 0 || tx >= fw) continue;
			int sxx = sx0 + (int)((Bit64s)x * (sx1 - sx0) / dw);
			int c = (Y[sxx] - 16) * 298, d = U[sxx >> 1] - 128, e = V[sxx >> 1] - 128;
			int r = (c + 409 * e + 128) >> 8, g = (c - 100 * d - 208 * e + 128) >> 8, b = (c + 516 * d + 128) >> 8;
			row[tx] = ((Bit32u)clamp8(r) << 16) | ((Bit32u)clamp8(g) << 8) | clamp8(b);
		}
	}
	W32_GdiDirty();
}

// Decodes until the next picture to show (false: the stream is over).
static bool next_picture(bool show) {
	for (int guard = 0; guard < 100000; guard++) {
		mpeg2_state_t st = mpeg2_parse(mv.dec);
		const mpeg2_info_t *info = mpeg2_info(mv.dec);
		switch (st) {
		case STATE_BUFFER:
			if (!read_pack()) return false;
			demux_pack();
			break;
		case STATE_SEQUENCE:
			if (info->sequence && info->sequence->frame_period) mv.frame_ms = info->sequence->frame_period / 27000.0;
			break;
		case STATE_SLICE:
		case STATE_END:
		case STATE_INVALID_END:
			if (info->display_fbuf) { if (show) show_picture(info); return true; }
			break;
		default:
			break;
		}
	}
	return false;
}

static void movie_close() {
	if (mv.dec) { mpeg2_close(mv.dec); mv.dec = 0; }
	if (mv.a52) { a52_free(mv.a52); mv.a52 = 0; }
	if (mv.f) { delete mv.f; mv.f = 0; }
	mv.open = mv.playing = false;
	maudio.clear();
}

void W32_MovieTick() {
	if (!mv.playing) return;
	double now = W32_Now();
	Bit32u due = (Bit32u)((now - mv.start_ms) / mv.frame_ms) + 1;
	if (due <= mv.shown_frames) return;
	// late by more than a frame: the ones between decoded, not drawn
	while (mv.shown_frames + 1 < due) {
		if (!next_picture(false)) { mv.playing = false; break; }
		mv.shown_frames++;
	}
	if (mv.playing) {
		if (!next_picture(true)) mv.playing = false;
		else mv.shown_frames++;
	}
	// the game's movie loop waits in GetMessage and asks isPlaying after each message
	W32_PostMessage(W32_MainWindow(), 0, 0, 0);
	if (!mv.playing) W32_Log("MPEG %s ends after %u frames", mv.name.c_str(), mv.shown_frames);
}

// ---------------------------------------------------------------- the MPEG class's functions

static void m_openMovie(W32Call &c) {
	movie_close();
	mv.name = W32_ReadStr(ARG(1));
	mv.f = W32Reader::Open(mv.name);
	mv.user_break = false; mv.eof = false;
	mv.abuf.clear();
	if (!mv.f) { W32_Log("MPEG openMovie %s: no such file", mv.name.c_str()); c.ret = 0; return; }
	mv.dec = mpeg2_init();
	mv.a52 = a52_init(0);
	mv.open = true;
	mv.frame_ms = 1000.0 / 29.97;
	if (!mchan) mchan = MIXER_AddChannel(movie_mix, 48000, "W32MOVIE");
	W32_Log("MPEG openMovie %s", mv.name.c_str());
	c.ret = 1;
}
static void m_playMovie(W32Call &c) {
	if (!mv.open) { W32_PostMessage(W32_MainWindow(), 0, 0, 0); c.ret = 0; return; }
	mv.playing = true;
	mv.shown_frames = 0;
	mv.start_ms = W32_Now();
	maudio.clear();
	mchan->Enable(true);
	W32_PostMessage(W32_MainWindow(), 0, 0, 0);
	c.ret = 0;
}
static void m_isPlaying(W32Call &c) { c.ret = mv.playing ? 1 : 0; }
static void m_closeMovie(W32Call &c) { movie_close(); c.ret = 0; }
static void m_userBreak(W32Call &c) { c.ret = mv.user_break ? 1 : 0; }
static void m_usesWaveDevice(W32Call &c) { c.ret = 0; }
static void m_getDriverID(W32Call &c) { c.ret = 0; }
static void m_showWindow(W32Call &c) { mv.shown = ARG(0) != 0; c.ret = 0; }
static Rect rect_arg(W32Call &c) { Rect r; r.l = (Bit32s)ARG(0); r.t = (Bit32s)ARG(1); r.r = (Bit32s)ARG(2); r.b = (Bit32s)ARG(3); return r; }
static void m_setSourceRect(W32Call &c) { mv.src = rect_arg(c); c.ret = 0; }
static void m_setDestRect(W32Call &c) { mv.dst = rect_arg(c); c.ret = 0; }
static void m_setClientRect(W32Call &c) { c.ret = 0; }
static void m_getMovieWnd(W32Call &c) { c.ret = 0; }
// The window procedure passes its messages here: Esc skips the movie.
static void m_winHandleMessages(W32Call &c) {
	c.ret = 0;
	if (mv.playing && ARG(1) == 0x100 && (ARG(2) == 0x1B || ARG(2) == 0x20)) {
		mv.user_break = true;
		mv.playing = false;
		maudio.clear();
		W32_Log("MPEG %s skipped", mv.name.c_str());
	}
}

void W32_MovieStop() { movie_close(); if (mchan) mchan->Enable(false); }

void W32_RegisterMpeg() {
	const char *M = "MPEG2.DLL";
	mv.f = 0; mv.dec = 0; mv.a52 = 0; mv.open = mv.playing = false;
	mv.src.l = mv.src.t = 0; mv.src.r = 704; mv.src.b = 480;
	mv.dst.l = mv.dst.t = 0; mv.dst.r = 640; mv.dst.b = 480;
	W32_Register(M, "?openMovie@MPEG@@SA_NPAXPAD@Z", -1, m_openMovie);
	W32_Register(M, "?playMovie@MPEG@@SAXPAXJ@Z", -1, m_playMovie);
	W32_Register(M, "?isPlaying@MPEG@@SA_NXZ", -1, m_isPlaying);
	W32_Register(M, "?closeMovie@MPEG@@SAXXZ", -1, m_closeMovie);
	W32_Register(M, "?userBreak@MPEG@@SA_NXZ", -1, m_userBreak);
	W32_Register(M, "?usesWaveDevice@MPEG@@SA_NXZ", -1, m_usesWaveDevice);
	W32_Register(M, "?getDriverID@MPEG@@SAJXZ", -1, m_getDriverID);
	W32_Register(M, "?showWindow@MPEG@@SAXH@Z", -1, m_showWindow);
	W32_Register(M, "?setClientRect@MPEG@@SAXUtagRECT@@@Z", -1, m_setClientRect);
	W32_Register(M, "?setDestRect@MPEG@@SAXUtagRECT@@@Z", -1, m_setDestRect);
	W32_Register(M, "?setSourceRect@MPEG@@SAXUtagRECT@@@Z", -1, m_setSourceRect);
	W32_Register(M, "?getMovieWnd@MPEG@@SAPAXXZ", -1, m_getMovieWnd);
	W32_Register(M, "?winHandleMessages@MPEG@@SAHPAXIIJ@Z", -1, m_winHandleMessages);
}
