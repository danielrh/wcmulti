/*
 *  The Win32 layer: KERNEL32 (w32.h).
 */
#include "w32.h"
#include "dos_inc.h"
#include "dos_system.h"
#include "regs.h"
#include <string.h>
#include <algorithm>

Bit32u W32_CommandLine();
Bit32u W32_Environment();
const std::string &W32_ExeDir();

#define ARG(i) c.arg(i)

enum { ERROR_FILE_NOT_FOUND = 2, ERROR_PATH_NOT_FOUND = 3, ERROR_ACCESS_DENIED = 5, ERROR_INVALID_HANDLE = 6,
       ERROR_NO_MORE_FILES = 18, ERROR_FILE_EXISTS = 80, ERROR_ALREADY_EXISTS = 183 };

// ---------------------------------------------------------------- files

struct W32File {
	DOS_File *f;        // a file opened for writing (and the console's: none)
	W32Reader *rd;      // a file opened for reading only
	std::string path;
	int console;    // 0 a file, 1 stdin, 2 stdout, 3 stderr
};

#ifdef EMSCRIPTEN
#include <emscripten.h>
EM_JS(int, w32_lazy_open_js, (const char *path), {
	return Module.wcLazyOpen ? Module.wcLazyOpen(UTF8ToString(path)) : -1;
});
EM_JS(int, w32_lazy_size_js, (int id), {
	return Module.wcLazySize(id);
});
EM_JS(int, w32_lazy_read_now_js, (int id, Bit8u *buffer, int at, int count), {
	const bytes = Module.wcLazyReadNow ? Module.wcLazyReadNow(id, at, count) : null;
	if (!bytes) return -1;
	HEAPU8.set(bytes, buffer);
	return bytes.length;
});
EM_ASYNC_JS(int, w32_lazy_read_js, (int id, Bit8u *buffer, int at, int count), {
	const bytes = await Module.wcLazyRead(id, at, count);
	HEAPU8.set(bytes, buffer);
	return bytes.length;
});
#endif

class DosReader : public W32Reader {
public:
	DOS_File *f;
	explicit DosReader(DOS_File *file) : f(file) {}
	bool Read(Bit8u *buf, Bit32u n, Bit32u *got) {
		*got = 0;
		while (*got < n) {
			Bit16u want = (Bit16u)std::min<Bit32u>(0xfff0, n - *got), have = want;
			if (!f->Read(buf + *got, &have)) return *got > 0;
			*got += have;
			if (have < want) break;
		}
		return true;
	}
	bool Seek(Bit32u *pos, Bit32u type) { return f->Seek(pos, type); }
	Bit32u Size() { Bit32u here = 0, end = 0; f->Seek(&here, DOS_SEEK_CUR); f->Seek(&end, DOS_SEEK_END); f->Seek(&here, DOS_SEEK_SET); return end; }
	bool Lazy() { return false; }
	~DosReader() { if (f->RemoveRef() <= 0) { f->Close(); delete f; } }
};

#ifdef EMSCRIPTEN
class LazyReader : public W32Reader {
public:
	int id; Bit32u pos, size;
	LazyReader(int i) : id(i), pos(0) { size = (Bit32u)w32_lazy_size_js(i); }
	bool Read(Bit8u *buf, Bit32u n, Bit32u *got) {
		*got = 0;
		if (pos >= size) return true;
		n = std::min(n, size - pos);
		int r = w32_lazy_read_now_js(id, buf, (int)pos, (int)n);
		if (r < 0) r = w32_lazy_read_js(id, buf, (int)pos, (int)n);
		if (r < 0) return false;
		*got = (Bit32u)r; pos += (Bit32u)r;
		return true;
	}
	bool Seek(Bit32u *p, Bit32u type) {
		Bit32s off = (Bit32s)*p;
		Bit64s np = type == DOS_SEEK_SET ? (Bit64s)(Bit32u)*p : type == DOS_SEEK_CUR ? (Bit64s)pos + off : (Bit64s)size + off;
		if (np < 0) np = 0;
		pos = (Bit32u)np; *p = pos;
		return true;
	}
	Bit32u Size() { return size; }
	bool Lazy() { return true; }
};
#endif

static bool dos_name(const std::string &win, char *full, Bit8u &drive);

W32Reader *W32Reader::Open(const std::string &winpath) {
	char full[DOS_PATHLENGTH]; Bit8u drive;
	if (!dos_name(winpath, full, drive) || !Drives[drive] || !Drives[drive]->FileExists(full)) return 0;
#ifdef EMSCRIPTEN
	std::string rel = full;
	for (size_t i = 0; i < rel.size(); i++) if (rel[i] == '\\') rel[i] = '/';
	int id = w32_lazy_open_js(rel.c_str());
	if (id >= 0) return new LazyReader(id);
#endif
	DOS_File *f = 0;
	if (!Drives[drive]->FileOpen(&f, full, OPEN_READ)) return 0;
	f->AddRef();
	f->SetDrive(drive);
	return new DosReader(f);
}
static Bit32u std_handles[3];

std::string W32_DosPath(const std::string &win) {
	std::string s = win;
	for (size_t i = 0; i < s.size(); i++) if (s[i] == '/') s[i] = '\\';
	// "\\?\" and doubled separators are not expected; "c:\vob\x" stays as it is
	return s;
}

static bool dos_name(const std::string &win, char *full, Bit8u &drive) {
	std::string p = W32_DosPath(win);
	return DOS_MakeName(p.c_str(), full, &drive);
}

static W32File *file_of(Bit32u h) {
	if (W32_HandleKind(h) != W32H_FILE && W32_HandleKind(h) != W32H_CONSOLE) return 0;
	return (W32File *)W32_HandleObj(h);
}

static void CreateFileA(W32Call &c) {
	std::string name = W32_ReadStr(ARG(0));
	Bit32u access = ARG(1), disp = ARG(4);
	char full[DOS_PATHLENGTH]; Bit8u drive;
	c.ret = 0xffffffff;
	if (name == "CONIN$" || name == "CONOUT$") { W32_SetLastError(ERROR_FILE_NOT_FOUND); return; }
	if (!dos_name(name, full, drive) || !Drives[drive]) { W32_SetLastError(ERROR_PATH_NOT_FOUND); if (w32_log) W32_Log("CreateFile %s: bad path", name.c_str()); return; }
	bool exists = Drives[drive]->FileExists(full);
	if (exists && !(access & 0x40000000) && (disp == 3 || disp == 4)) {
		W32Reader *rd = W32Reader::Open(name);
		if (rd) {
			W32File *wf = new W32File;
			wf->f = 0; wf->rd = rd; wf->path = name; wf->console = 0;
			c.ret = W32_NewHandle(W32H_FILE, wf);
			W32_SetLastError(0);
			if (w32_log) W32_Log("CreateFile %s -> %X%s", name.c_str(), c.ret, rd->Lazy() ? " (the browser's storage)" : "");
			return;
		}
	}
	DOS_File *f = 0;
	Bit32u mode = (access & 0x40000000) ? ((access & 0x80000000) ? OPEN_READWRITE : OPEN_WRITE) : OPEN_READ;
	switch (disp) {
	case 1:   // CREATE_NEW
		if (exists) { W32_SetLastError(ERROR_FILE_EXISTS); return; }
		if (!Drives[drive]->FileCreate(&f, full, 0)) f = 0;
		break;
	case 2:   // CREATE_ALWAYS
		if (!Drives[drive]->FileCreate(&f, full, 0)) f = 0;
		break;
	case 3:   // OPEN_EXISTING
		if (exists && !Drives[drive]->FileOpen(&f, full, mode)) f = 0;
		break;
	case 4:   // OPEN_ALWAYS
		if (exists) { if (!Drives[drive]->FileOpen(&f, full, mode)) f = 0; }
		else if (!Drives[drive]->FileCreate(&f, full, 0)) f = 0;
		break;
	case 5:   // TRUNCATE_EXISTING
		if (exists && !Drives[drive]->FileCreate(&f, full, 0)) f = 0;
		break;
	}
	if (!f) {
		W32_SetLastError(exists ? ERROR_ACCESS_DENIED : ERROR_FILE_NOT_FOUND);
		if (w32_log) W32_Log("CreateFile %s (%c:\\%s): fails", name.c_str(), 'A' + drive, full);
		return;
	}
	f->AddRef();
	f->SetDrive(drive);
	W32File *wf = new W32File;
	wf->f = f; wf->rd = 0; wf->path = name; wf->console = 0;
	c.ret = W32_NewHandle(W32H_FILE, wf);
	W32_SetLastError(exists && (disp == 2 || disp == 4) ? ERROR_ALREADY_EXISTS : 0);
	if (w32_log) W32_Log("CreateFile %s -> %X", name.c_str(), c.ret);
}

static void ReadFile(W32Call &c) {
	W32File *wf = file_of(ARG(0));
	Bit32u buf = ARG(1), n = ARG(2), pread = ARG(3);
	if (pread) mem_writed(pread, 0);
	if (!wf || (!wf->f && !wf->rd)) { W32_SetLastError(ERROR_INVALID_HANDLE); c.ret = 0; return; }
	static Bit8u tmp[0x40000];
	Bit32u done = 0;
	while (done < n) {
		Bit32u want = std::min<Bit32u>(wf->rd ? sizeof tmp : 0xfff0, n - done);
		Bit32u got = 0;
		if (wf->rd) { if (!wf->rd->Read(tmp, want, &got)) break; }
		else { Bit16u g = (Bit16u)want; if (!wf->f->Read(tmp, &g)) break; got = g; }
		MEM_BlockWrite(buf + done, tmp, got);
		done += got;
		if (got < want) break;
	}
	if (pread) mem_writed(pread, done);
	c.ret = 1;
}

static void WriteFile(W32Call &c) {
	W32File *wf = file_of(ARG(0));
	Bit32u buf = ARG(1), n = ARG(2), pw = ARG(3);
	if (pw) mem_writed(pw, 0);
	if (!wf) { W32_SetLastError(ERROR_INVALID_HANDLE); c.ret = 0; return; }
	if (wf->console) {
		std::string s;
		for (Bit32u i = 0; i < n && i < 2000; i++) s += (char)mem_readb(buf + i);
		W32_Log("console: %s", s.c_str());
		if (pw) mem_writed(pw, n);
		c.ret = 1; return;
	}
	static Bit8u tmp[0xfff0];
	Bit32u done = 0;
	while (done < n) {
		Bit16u want = (Bit16u)std::min<Bit32u>(sizeof tmp, n - done);
		MEM_BlockRead(buf + done, tmp, want);
		Bit16u put = want;
		if (!wf->f->Write(tmp, &put)) break;
		done += put;
		if (put < want) break;
	}
	if (pw) mem_writed(pw, done);
	c.ret = 1;
}

static void SetFilePointer(W32Call &c) {
	W32File *wf = file_of(ARG(0));
	if (!wf || (!wf->f && !wf->rd)) { c.ret = 0xffffffff; W32_SetLastError(ERROR_INVALID_HANDLE); return; }
	Bit32u pos = ARG(1), method = ARG(3);
	if (ARG(2)) mem_writed(ARG(2), 0);
	if (!(wf->rd ? wf->rd->Seek(&pos, method) : wf->f->Seek(&pos, method))) { c.ret = 0xffffffff; return; }
	c.ret = pos;
}

static void SetEndOfFile(W32Call &c) {
	W32File *wf = file_of(ARG(0));
	if (!wf || !wf->f) { c.ret = 0; return; }
	Bit16u z = 0; Bit8u d = 0;
	wf->f->Write(&d, &z);
	c.ret = 1;
}

static void FlushFileBuffers(W32Call &c) { c.ret = 1; }

static void CloseHandle(W32Call &c) {
	Bit32u h = ARG(0);
	W32HandleKind k = W32_HandleKind(h);
	if (k == W32H_FILE) {
		W32File *wf = (W32File *)W32_HandleObj(h);
		if (wf->f) { if (wf->f->RemoveRef() <= 0) { wf->f->Close(); delete wf->f; } }
		delete wf->rd;
		delete wf;
		W32_CloseHandle(h);
	} else if (k == W32H_THREAD || k == W32H_MUTEX || k == W32H_OTHER) {
		W32_CloseHandle(h);
	}
	c.ret = k == W32H_NONE ? 0 : 1;
}

static void GetFileType(W32Call &c) {
	W32File *wf = file_of(ARG(0));
	c.ret = !wf ? 0 : wf->console ? 2 : 1;
}

static void GetStdHandle(W32Call &c) {
	Bit32u n = ARG(0);
	int i = n == 0xfffffff6 ? 0 : n == 0xfffffff5 ? 1 : n == 0xfffffff4 ? 2 : -1;
	if (i < 0) { c.ret = 0xffffffff; return; }
	if (!std_handles[i] || W32_HandleKind(std_handles[i]) != W32H_CONSOLE) {
		W32File *wf = new W32File; wf->f = 0; wf->rd = 0; wf->console = i + 1;
		std_handles[i] = W32_NewHandle(W32H_CONSOLE, wf);
	}
	c.ret = std_handles[i];
}
static void SetStdHandle(W32Call &c) { c.ret = 1; }
static void SetHandleCount(W32Call &c) { c.ret = ARG(0); }
static void GetConsoleMode(W32Call &c) { c.ret = 0; }
static void SetConsoleMode(W32Call &c) { c.ret = 0; }
static void ReadConsoleInputA(W32Call &c) { c.ret = 0; }
static void WriteConsoleA(W32Call &c) {
	std::string s;
	for (Bit32u i = 0; i < ARG(2) && i < 2000; i++) s += (char)mem_readb(ARG(1) + i);
	W32_Log("console: %s", s.c_str());
	if (ARG(3)) mem_writed(ARG(3), ARG(2));
	c.ret = 1;
}

static void DeleteFileA(W32Call &c) {
	std::string p = W32_DosPath(W32_ReadStr(ARG(0)));
	c.ret = DOS_UnlinkFile(p.c_str()) ? 1 : 0;
	if (!c.ret) W32_SetLastError(ERROR_FILE_NOT_FOUND);
}

static void GetFileAttributesA(W32Call &c) {
	std::string p = W32_DosPath(W32_ReadStr(ARG(0)));
	Bit16u attr;
	if (!DOS_GetFileAttr(p.c_str(), &attr)) {
		// the root of a drive
		if (p.size() == 3 && p[1] == ':' && p[2] == '\\' && Drives[toupper(p[0]) - 'A']) { c.ret = 0x10; return; }
		c.ret = 0xffffffff; W32_SetLastError(ERROR_FILE_NOT_FOUND);
		if (w32_log) W32_Log("GetFileAttributes %s: none", p.c_str());
		return;
	}
	c.ret = attr & 0x37;
	if (!c.ret) c.ret = 0x80;
	if (w32_log) W32_Log("GetFileAttributes %s = %X", p.c_str(), c.ret);
}

struct W32Find {
	struct Ent { std::string name; Bit32u size; Bit8u attr; Bit16u date, time; };
	std::vector<Ent> ents;
	size_t next;
};

static void fill_find(Bit32u fd, const W32Find::Ent &e) {
	for (Bit32u i = 0; i < 318; i += 2) mem_writew(fd + i, 0);
	mem_writed(fd + 0, (e.attr & 0x37) ? (e.attr & 0x37) : 0x80);
	mem_writed(fd + 28, 0);
	mem_writed(fd + 32, e.size);
	W32_WriteStr(fd + 44, e.name, 260);
	W32_WriteStr(fd + 304, e.name, 14);
}

static void FindFirstFileA(W32Call &c) {
	std::string p = W32_DosPath(W32_ReadStr(ARG(0)));
	RealPt save = dos.dta();
	dos.dta(dos.tables.tempdta);
	W32Find *f = new W32Find; f->next = 0;
	char pat[DOS_PATHLENGTH]; strncpy(pat, p.c_str(), sizeof pat - 1); pat[sizeof pat - 1] = 0;
	if (DOS_FindFirst(pat, 0x37)) {
		do {
			DOS_DTA dta(dos.dta());
			char name[DOS_NAMELENGTH_ASCII]; Bit32u size; Bit16u date, time; Bit8u attr;
			dta.GetResult(name, size, date, time, attr);
			W32Find::Ent e; e.name = name; e.size = size; e.attr = attr; e.date = date; e.time = time;
			f->ents.push_back(e);
		} while (DOS_FindNext());
	}
	dos.dta(save);
	if (w32_log) W32_Log("FindFirstFile %s: %u", p.c_str(), (unsigned)f->ents.size());
	if (f->ents.empty()) { delete f; c.ret = 0xffffffff; W32_SetLastError(ERROR_FILE_NOT_FOUND); return; }
	fill_find(ARG(1), f->ents[f->next++]);
	c.ret = W32_NewHandle(W32H_FIND, f);
}

static void FindNextFileA(W32Call &c) {
	if (W32_HandleKind(ARG(0)) != W32H_FIND) { c.ret = 0; return; }
	W32Find *f = (W32Find *)W32_HandleObj(ARG(0));
	if (f->next >= f->ents.size()) { c.ret = 0; W32_SetLastError(ERROR_NO_MORE_FILES); return; }
	fill_find(ARG(1), f->ents[f->next++]);
	c.ret = 1;
}

static void FindClose(W32Call &c) {
	if (W32_HandleKind(ARG(0)) == W32H_FIND) { delete (W32Find *)W32_HandleObj(ARG(0)); W32_CloseHandle(ARG(0)); c.ret = 1; }
	else c.ret = 0;
}

static void GetDriveTypeA(W32Call &c) {
	std::string r = W32_ReadStr(ARG(0));
	int d = r.empty() ? DOS_GetDefaultDrive() : toupper(r[0]) - 'A';
	if (d < 0 || d >= DOS_DRIVES || !Drives[d]) { c.ret = 1; return; }
	const char *info = Drives[d]->GetInfo();
	c.ret = (info && (strstr(info, "CDRom") || strstr(info, "isoDrive"))) ? 5 : 3;
	if (w32_log) W32_Log("GetDriveType %s = %u", r.c_str(), c.ret);
}

static void GetLogicalDriveStringsA(W32Call &c) {
	std::string s;
	for (int d = 0; d < DOS_DRIVES; d++) {
		if (!Drives[d] || d == 25) continue;   // Z: is DOSBox's own
		s += (char)('A' + d); s += ":\\"; s += '\0';
	}
	Bit32u n = ARG(0), buf = ARG(1);
	if (s.size() + 1 > n) { c.ret = (Bit32u)s.size() + 1; return; }
	for (size_t i = 0; i < s.size(); i++) mem_writeb(buf + (Bit32u)i, (Bit8u)s[i]);
	mem_writeb(buf + (Bit32u)s.size(), 0);
	c.ret = (Bit32u)s.size();
}

static void GetDiskFreeSpaceA(W32Call &c) {
	if (ARG(1)) mem_writed(ARG(1), 8);
	if (ARG(2)) mem_writed(ARG(2), 512);
	if (ARG(3)) mem_writed(ARG(3), 250000);
	if (ARG(4)) mem_writed(ARG(4), 500000);
	c.ret = 1;
}

// ---------------------------------------------------------------- memory

static void VirtualAlloc(W32Call &c) {
	Bit32u addr = ARG(0), size = ARG(1), type = ARG(2);
	if (addr && !(type & 0x2000)) { c.ret = addr; return; }   // committing what was reserved
	c.ret = W32_AllocPages(size, addr & ~0xfffu);
	if (!c.ret && addr) c.ret = 0;
	if (w32_log > 1 || !c.ret) W32_Log("VirtualAlloc(%08X, %X, %X) = %08X", addr, size, type, c.ret);
}
static void VirtualFree(W32Call &c) {
	if (ARG(2) & 0x8000) W32_FreePages(ARG(0));
	c.ret = 1;
}
static void VirtualProtect(W32Call &c) { if (ARG(3)) mem_writed(ARG(3), 4); c.ret = 1; }
static void GlobalAlloc(W32Call &c) { c.ret = W32_HeapAlloc(ARG(1) ? ARG(1) : 1, (ARG(0) & 0x40) != 0); }
static void GlobalFree(W32Call &c) { W32_HeapFree(ARG(0)); c.ret = 0; }
static void LocalAlloc(W32Call &c) { c.ret = W32_HeapAlloc(ARG(1) ? ARG(1) : 1, (ARG(0) & 0x40) != 0); }
static void LocalFree(W32Call &c) { W32_HeapFree(ARG(0)); c.ret = 0; }
static void GlobalMemoryStatus(W32Call &c) {
	Bit32u m = ARG(0);
	Bit32u total = W32_MemTop(), avail = W32_FreeBytes();
	mem_writed(m + 0, 32);
	mem_writed(m + 4, 100 - (Bit32u)((Bit64u)avail * 100 / total));
	mem_writed(m + 8, total);
	mem_writed(m + 12, avail);
	mem_writed(m + 16, 0x8000000);
	mem_writed(m + 20, 0x7000000);
	mem_writed(m + 24, 0x7fe00000);
	mem_writed(m + 28, avail);
}
// (dwrap/mpeg2's own heaps are never loaded: these serve anything else that asks)
static void GetProcessHeap(W32Call &c) { c.ret = 0x00F00000; }
static void HeapAlloc(W32Call &c) { c.ret = W32_HeapAlloc(ARG(2) ? ARG(2) : 1, (ARG(1) & 8) != 0); }
static void HeapFree(W32Call &c) { W32_HeapFree(ARG(2)); c.ret = 1; }

// ---------------------------------------------------------------- threads and synchronisation

static void CreateThread(W32Call &c) {
	W32Thread *t = W32_NewThread(ARG(2), ARG(3), ARG(1), (ARG(4) & 4) != 0);
	if (!t) { c.ret = 0; return; }
	if (ARG(5)) mem_writed(ARG(5), t->id);
	c.ret = t->handle;
}

static void Sleep(W32Call &c) {
	W32Thread *t = W32_Current();
	if (!t) return;
	if (t->sleep_pending) {
		if (W32_Now() >= t->wake_at) { t->sleep_pending = false; return; }
		W32_Block(c, W32_SLEEP, 0, t->wake_at);
		return;
	}
	Bit32u ms = ARG(0);
	if (ms == 0) {
		// a yield: the call returns, another thread runs first if one can
		c.ret = 0;
		W32_Yield(&c);
		return;
	}
	t->sleep_pending = true;
	t->wake_at = W32_Now() + ms;
	W32_Block(c, W32_SLEEP, 0, t->wake_at);
}

static void ExitProcess(W32Call &c) { W32_ExitProcess(ARG(0)); c.jumped = true; }
static void TerminateProcess(W32Call &c) { W32_ExitProcess(ARG(1)); c.jumped = true; }
static void ExitThread(W32Call &c) { W32_ExitThread(ARG(0)); c.jumped = true; }
static void GetCurrentProcess(W32Call &c) { c.ret = 0xffffffff; }
static void GetCurrentThreadId(W32Call &c) { c.ret = W32_Current() ? W32_Current()->id : 0; }
static void GetCurrentProcessId(W32Call &c) { c.ret = 0x10; }
static void SetPriorityClass(W32Call &c) { c.ret = 1; }

static std::map<std::string, Bit32u> mutexes;
static void CreateMutexA(W32Call &c) {
	std::string n = W32_ReadStr(ARG(2));
	if (!n.empty() && mutexes.count(n)) { c.ret = mutexes[n]; W32_SetLastError(ERROR_ALREADY_EXISTS); return; }
	c.ret = W32_NewHandle(W32H_MUTEX, 0);
	if (!n.empty()) mutexes[n] = c.ret;
	W32_SetLastError(0);
}

static void InitializeCriticalSection(W32Call &c) {
	Bit32u cs = ARG(0);
	for (int i = 0; i < 24; i += 4) mem_writed(cs + i, 0);
	mem_writed(cs + 4, 0xffffffff);
}
static void DeleteCriticalSection(W32Call &c) { (void)c; }
static void EnterCriticalSection(W32Call &c) {
	Bit32u cs = ARG(0);
	W32Thread *t = W32_Current();
	Bit32u me = t ? t->id : 1;
	Bit32u owner = mem_readd(cs + 12);
	if (owner == 0) { mem_writed(cs + 12, me); mem_writed(cs + 8, 1); mem_writed(cs + 4, 0); return; }
	if (owner == me) { mem_writed(cs + 8, mem_readd(cs + 8) + 1); return; }
	W32_Block(c, W32_WAITCS, cs, 0);
}
static void LeaveCriticalSection(W32Call &c) {
	Bit32u cs = ARG(0);
	Bit32u n = mem_readd(cs + 8);
	if (n > 1) { mem_writed(cs + 8, n - 1); return; }
	mem_writed(cs + 8, 0); mem_writed(cs + 12, 0); mem_writed(cs + 4, 0xffffffff);
}

static void GetLastError(W32Call &c) { c.ret = W32_Current() ? W32_Current()->last_error : 0; }
static void SetLastError(W32Call &c) { W32_SetLastError(ARG(0)); }

// ---------------------------------------------------------------- time

static void GetTickCount(W32Call &c) { if (W32_SpinSleep(c)) return; c.ret = (Bit32u)(W32_Now() + 60000.0); }
static void QueryPerformanceFrequency(W32Call &c) { mem_writed(ARG(0), 1193182); mem_writed(ARG(0) + 4, 0); c.ret = 1; }
std::map<Bit32u, Bit32u> w32_qpc_callers;
static void QueryPerformanceCounter(W32Call &c) {
	static int prof = -1; if (prof < 0) { const char *e = getenv("W32QPC"); prof = e && e[0] == '1'; }
	if (prof) w32_qpc_callers[mem_readd(c.esp + 8)]++;
	if (W32_SpinSleep(c)) return;
	Bit64u v = (Bit64u)(W32_Now() * 1193.182);
	mem_writed(ARG(0), (Bit32u)v); mem_writed(ARG(0) + 4, (Bit32u)(v >> 32));
	c.ret = 1;
}

// ---------------------------------------------------------------- the process and modules

static void GetVersion(W32Call &c) { c.ret = 0xC3B60004; }   // Windows 95
static void GetCommandLineA(W32Call &c) { c.ret = W32_CommandLine(); }
static void GetStartupInfoA(W32Call &c) {
	for (int i = 0; i < 68; i += 4) mem_writed(ARG(0) + i, 0);
	mem_writed(ARG(0), 68);
}
static void GetEnvironmentStrings(W32Call &c) { c.ret = W32_Environment(); }
static void GetEnvironmentStringsW(W32Call &c) { c.ret = 0; }
static void FreeEnvironmentStrings(W32Call &c) { c.ret = 1; }

static void GetModuleHandleA(W32Call &c) {
	if (!ARG(0)) { c.ret = W32_MainModule()->base; return; }
	std::string n = W32_ReadStr(ARG(0));
	W32Module *m = W32_FindModule(n);
	c.ret = m ? m->base : W32_LoadLibrary(n);
	if (w32_log) W32_Log("GetModuleHandle %s = %08X", n.c_str(), c.ret);
}
static void GetModuleFileNameA(W32Call &c) {
	W32Module *m = ARG(0) ? W32_ModuleAt(ARG(0)) : W32_MainModule();
	if (!m) m = W32_MainModule();
	W32_WriteStr(ARG(1), m->path, ARG(2));
	c.ret = (Bit32u)std::min<size_t>(m->path.size(), ARG(2) ? ARG(2) - 1 : 0);
}

static std::map<Bit32u, std::string> fake_modules;
static void LoadLibraryA(W32Call &c) {
	std::string n = W32_ReadStr(ARG(0));
	c.ret = W32_LoadLibrary(n);
	if (c.ret >= 0x7f000000) {
		std::string u = n;
		for (size_t i = 0; i < u.size(); i++) u[i] = (char)toupper((unsigned char)u[i]);
		size_t sl = u.find_last_of("\\/:"); if (sl != std::string::npos) u = u.substr(sl + 1);
		if (u.find('.') == std::string::npos) u += ".DLL";
		fake_modules[c.ret] = u;
	}
	W32_Log("LoadLibrary %s = %08X", n.c_str(), c.ret);
}
static void FreeLibrary(W32Call &c) { c.ret = 1; }
static void GetProcAddress(W32Call &c) {
	Bit32u h = ARG(0), p = ARG(1);
	std::string fn;
	if (p < 0x10000) { char b[16]; sprintf(b, "#%u", p); fn = b; } else fn = W32_ReadStr(p);
	if (fake_modules.count(h)) {
		const std::string &dll = fake_modules[h];
		c.ret = W32_ThunkFor(dll == "DDRAW.DLL" ? "DWRAP.DLL" : dll.c_str(), fn.c_str());
		// one with no implementation: not there (the program can do without it)
		const W32Api *a = W32_ApiAt(c.ret);
		extern bool W32_Implemented(const W32Api *a);
		if (a && !W32_Implemented(a)) c.ret = 0;
	} else c.ret = W32_GetProcAddress(h, fn);
	W32_Log("GetProcAddress %08X %s = %08X", h, fn.c_str(), c.ret);
}

// Resources: type, name, language.
static Bit32u res_find_entry(Bit32u rsrc, Bit32u dir, Bit32u id, const std::string &name, bool first) {
	Bit16u nnamed = mem_readw(dir + 12), nid = mem_readw(dir + 14);
	for (Bit32u i = 0; i < (Bit32u)nnamed + nid; i++) {
		Bit32u e = dir + 16 + 8 * i;
		Bit32u n = mem_readd(e), off = mem_readd(e + 4);
		bool match = first;
		if (!match) {
			if (n & 0x80000000) {
				if (!name.empty()) {
					Bit32u s = rsrc + (n & 0x7fffffff);
					Bit16u len = mem_readw(s);
					std::string str;
					for (Bit16u k = 0; k < len; k++) str += (char)toupper(mem_readw(s + 2 + 2 * k) & 0xff);
					match = str == name;
				}
			} else match = name.empty() && n == id;
		}
		if (match) return off;
	}
	return 0xffffffff;
}

static Bit32u find_resource(Bit32u hmod, Bit32u name, Bit32u type) {
	W32Module *m = hmod ? W32_ModuleAt(hmod) : W32_MainModule();
	if (!m || !m->rsrc) return 0;
	Bit32u r = m->rsrc;
	std::string tname, nname;
	Bit32u tid = 0, nid = 0;
	if (type >= 0x10000) { tname = W32_ReadStr(type); if (!tname.empty() && tname[0] == '#') { tid = atoi(tname.c_str() + 1); tname.clear(); } else for (size_t i = 0; i < tname.size(); i++) tname[i] = (char)toupper((unsigned char)tname[i]); } else tid = type;
	if (name >= 0x10000) { nname = W32_ReadStr(name); if (!nname.empty() && nname[0] == '#') { nid = atoi(nname.c_str() + 1); nname.clear(); } else for (size_t i = 0; i < nname.size(); i++) nname[i] = (char)toupper((unsigned char)nname[i]); } else nid = name;
	Bit32u o = res_find_entry(r, r, tid, tname, false);
	if (o == 0xffffffff || !(o & 0x80000000)) return 0;
	Bit32u d2 = r + (o & 0x7fffffff);
	o = res_find_entry(r, d2, nid, nname, false);
	if (o == 0xffffffff || !(o & 0x80000000)) return 0;
	Bit32u d3 = r + (o & 0x7fffffff);
	o = res_find_entry(r, d3, 0, "", true);
	if (o == 0xffffffff || (o & 0x80000000)) return 0;
	return r + o;   // the data entry
}
Bit32u W32_FindResource(Bit32u hmod, Bit32u name, Bit32u type) { return find_resource(hmod, name, type); }
Bit32u W32_ResourceData(Bit32u hmod, Bit32u entry, Bit32u *size) {
	W32Module *m = hmod ? W32_ModuleAt(hmod) : W32_MainModule();
	if (!m || !entry) return 0;
	if (size) *size = mem_readd(entry + 4);
	return m->base + mem_readd(entry);
}

static void FindResourceA(W32Call &c) {
	c.ret = find_resource(ARG(0), ARG(1), ARG(2));
	if (w32_log) W32_Log("FindResource %X %X = %08X", ARG(1), ARG(2), c.ret);
}
static void LoadResource(W32Call &c) { c.ret = W32_ResourceData(ARG(0), ARG(1), 0); }
static void LockResource(W32Call &c) { c.ret = ARG(0); }

// ---------------------------------------------------------------- characters

static void GetACP(W32Call &c) { c.ret = 1252; }
static void GetOEMCP(W32Call &c) { c.ret = 437; }
static void GetCPInfo(W32Call &c) {
	Bit32u p = ARG(1);
	for (int i = 0; i < 20; i += 4) mem_writed(p + i, 0);
	mem_writed(p, 1);
	mem_writeb(p + 4, '?');
	c.ret = 1;
}
static void MultiByteToWideChar(W32Call &c) {
	Bit32u src = ARG(2), dst = ARG(4);
	Bits len = (Bit32s)ARG(3), cap = (Bit32s)ARG(5);
	if (len < 0) len = (Bits)W32_ReadStr(src, 0x100000).size() + 1;
	if (!cap) { c.ret = (Bit32u)len; return; }
	Bits n = std::min(len, cap);
	for (Bits i = 0; i < n; i++) mem_writew(dst + 2 * (Bit32u)i, mem_readb(src + (Bit32u)i));
	c.ret = (Bit32u)n;
}
static void WideCharToMultiByte(W32Call &c) {
	Bit32u src = ARG(2), dst = ARG(4);
	Bits len = (Bit32s)ARG(3), cap = (Bit32s)ARG(5);
	if (len < 0) { len = 0; while (mem_readw(src + 2 * (Bit32u)len)) len++; len++; }
	if (!cap) { c.ret = (Bit32u)len; return; }
	Bits n = std::min(len, cap);
	for (Bits i = 0; i < n; i++) { Bit16u ch = mem_readw(src + 2 * (Bit32u)i); mem_writeb(dst + (Bit32u)i, ch < 256 ? (Bit8u)ch : '?'); }
	if (ARG(7)) mem_writed(ARG(7), 0);
	c.ret = (Bit32u)n;
}
static Bit16u ctype1(Bit16u ch) {
	Bit16u t = 0;
	if (ch < 256) {
		if (isupper(ch)) t |= 1 | 0x100;
		if (islower(ch)) t |= 2 | 0x100;
		if (isdigit(ch)) t |= 4;
		if (isspace(ch)) t |= 8;
		if (ispunct(ch)) t |= 0x10;
		if (iscntrl(ch)) t |= 0x20;
		if (ch == ' ' || ch == '\t') t |= 0x40;
		if (isxdigit(ch)) t |= 0x80;
		if (ch >= 0xc0 && ch != 0xd7 && ch != 0xf7) t |= 0x100 | (ch < 0xe0 ? 1 : 2);
	}
	return t;
}
static void GetStringTypeA(W32Call &c) {
	Bit32u src = ARG(2), out = ARG(4);
	Bits len = (Bit32s)ARG(3);
	if (len < 0) len = (Bits)W32_ReadStr(src, 0x100000).size() + 1;
	for (Bits i = 0; i < len; i++) mem_writew(out + 2 * (Bit32u)i, ctype1(mem_readb(src + (Bit32u)i)));
	c.ret = 1;
}
static void GetStringTypeW(W32Call &c) {
	Bit32u src = ARG(1), out = ARG(3);
	Bits len = (Bit32s)ARG(2);
	if (len < 0) { len = 0; while (mem_readw(src + 2 * (Bit32u)len)) len++; len++; }
	for (Bits i = 0; i < len; i++) mem_writew(out + 2 * (Bit32u)i, ctype1(mem_readw(src + 2 * (Bit32u)i)));
	c.ret = 1;
}
static void LCMapStringA(W32Call &c) {
	Bit32u flags = ARG(1), src = ARG(2), dst = ARG(4);
	Bits len = (Bit32s)ARG(3), cap = (Bit32s)ARG(5);
	if (len < 0) len = (Bits)W32_ReadStr(src, 0x100000).size() + 1;
	if (!cap) { c.ret = (Bit32u)len; return; }
	Bits n = std::min(len, cap);
	for (Bits i = 0; i < n; i++) {
		Bit8u ch = mem_readb(src + (Bit32u)i);
		if (flags & 0x100) ch = (Bit8u)tolower(ch);
		if (flags & 0x200) ch = (Bit8u)toupper(ch);
		mem_writeb(dst + (Bit32u)i, ch);
	}
	c.ret = (Bit32u)n;
}
static void LCMapStringW(W32Call &c) {
	Bit32u flags = ARG(1), src = ARG(2), dst = ARG(4);
	Bits len = (Bit32s)ARG(3), cap = (Bit32s)ARG(5);
	if (len < 0) { len = 0; while (mem_readw(src + 2 * (Bit32u)len)) len++; len++; }
	if (!cap) { c.ret = (Bit32u)len; return; }
	Bits n = std::min(len, cap);
	for (Bits i = 0; i < n; i++) {
		Bit16u ch = mem_readw(src + 2 * (Bit32u)i);
		if (ch < 256) { if (flags & 0x100) ch = (Bit16u)tolower(ch); if (flags & 0x200) ch = (Bit16u)toupper(ch); }
		mem_writew(dst + 2 * (Bit32u)i, ch);
	}
	c.ret = (Bit32u)n;
}

// ---------------------------------------------------------------- exceptions

static void RaiseException(W32Call &c) {
	W32_Log("RaiseException %08X (flags %X) from %08X: stopping", ARG(0), ARG(1), mem_readd(c.esp));
	W32_ExitProcess(ARG(0));
	c.jumped = true;
}
static void RtlUnwind(W32Call &c) {
	// unwinds the SEH chain to the frame given (handlers' unwind calls are not made)
	W32Thread *t = W32_Current();
	if (t && ARG(0)) mem_writed(t->teb, ARG(0));
	c.ret = ARG(3);
	if (w32_log) W32_Log("RtlUnwind to %08X", ARG(0));
}
static void UnhandledExceptionFilter(W32Call &c) { c.ret = 1; }

void W32_RegisterKernel32() {
	const char *K = "KERNEL32.DLL";
	W32_Register(K, "CreateFileA", 7, CreateFileA);
	W32_Register(K, "ReadFile", 5, ReadFile);
	W32_Register(K, "WriteFile", 5, WriteFile);
	W32_Register(K, "SetFilePointer", 4, SetFilePointer);
	W32_Register(K, "SetEndOfFile", 1, SetEndOfFile);
	W32_Register(K, "FlushFileBuffers", 1, FlushFileBuffers);
	W32_Register(K, "CloseHandle", 1, CloseHandle);
	W32_Register(K, "GetFileType", 1, GetFileType);
	W32_Register(K, "GetStdHandle", 1, GetStdHandle);
	W32_Register(K, "SetStdHandle", 2, SetStdHandle);
	W32_Register(K, "SetHandleCount", 1, SetHandleCount);
	W32_Register(K, "GetConsoleMode", 2, GetConsoleMode);
	W32_Register(K, "SetConsoleMode", 2, SetConsoleMode);
	W32_Register(K, "ReadConsoleInputA", 4, ReadConsoleInputA);
	W32_Register(K, "WriteConsoleA", 5, WriteConsoleA);
	W32_Register(K, "DeleteFileA", 1, DeleteFileA);
	W32_Register(K, "GetFileAttributesA", 1, GetFileAttributesA);
	W32_Register(K, "FindFirstFileA", 2, FindFirstFileA);
	W32_Register(K, "FindNextFileA", 2, FindNextFileA);
	W32_Register(K, "FindClose", 1, FindClose);
	W32_Register(K, "GetDriveTypeA", 1, GetDriveTypeA);
	W32_Register(K, "GetLogicalDriveStringsA", 2, GetLogicalDriveStringsA);
	W32_Register(K, "GetDiskFreeSpaceA", 5, GetDiskFreeSpaceA);
	W32_Register(K, "VirtualAlloc", 4, VirtualAlloc);
	W32_Register(K, "VirtualFree", 3, VirtualFree);
	W32_Register(K, "VirtualProtect", 4, VirtualProtect);
	W32_Register(K, "GlobalAlloc", 2, GlobalAlloc);
	W32_Register(K, "GlobalFree", 1, GlobalFree);
	W32_Register(K, "LocalAlloc", 2, LocalAlloc);
	W32_Register(K, "LocalFree", 1, LocalFree);
	W32_Register(K, "GlobalMemoryStatus", 1, GlobalMemoryStatus);
	W32_Register(K, "GetProcessHeap", 0, GetProcessHeap);
	W32_Register(K, "HeapAlloc", 3, HeapAlloc);
	W32_Register(K, "HeapFree", 3, HeapFree);
	W32_Register(K, "CreateThread", 6, CreateThread);
	W32_Register(K, "Sleep", 1, Sleep);
	W32_Register(K, "ExitProcess", 1, ExitProcess);
	W32_Register(K, "TerminateProcess", 2, TerminateProcess);
	W32_Register(K, "ExitThread", 1, ExitThread);
	W32_Register(K, "GetCurrentProcess", 0, GetCurrentProcess);
	W32_Register(K, "GetCurrentThreadId", 0, GetCurrentThreadId);
	W32_Register(K, "GetCurrentProcessId", 0, GetCurrentProcessId);
	W32_Register(K, "SetPriorityClass", 2, SetPriorityClass);
	W32_Register(K, "CreateMutexA", 3, CreateMutexA);
	W32_Register(K, "InitializeCriticalSection", 1, InitializeCriticalSection);
	W32_Register(K, "DeleteCriticalSection", 1, DeleteCriticalSection);
	W32_Register(K, "EnterCriticalSection", 1, EnterCriticalSection);
	W32_Register(K, "LeaveCriticalSection", 1, LeaveCriticalSection);
	W32_Register(K, "GetLastError", 0, GetLastError);
	W32_Register(K, "SetLastError", 1, SetLastError);
	W32_Register(K, "GetTickCount", 0, GetTickCount);
	W32_Register(K, "QueryPerformanceFrequency", 1, QueryPerformanceFrequency);
	W32_Register(K, "QueryPerformanceCounter", 1, QueryPerformanceCounter);
	W32_Register(K, "GetVersion", 0, GetVersion);
	W32_Register(K, "GetCommandLineA", 0, GetCommandLineA);
	W32_Register(K, "GetStartupInfoA", 1, GetStartupInfoA);
	W32_Register(K, "GetEnvironmentStrings", 0, GetEnvironmentStrings);
	W32_Register(K, "GetEnvironmentStringsW", 0, GetEnvironmentStringsW);
	W32_Register(K, "FreeEnvironmentStringsA", 1, FreeEnvironmentStrings);
	W32_Register(K, "FreeEnvironmentStringsW", 1, FreeEnvironmentStrings);
	W32_Register(K, "GetModuleHandleA", 1, GetModuleHandleA);
	W32_Register(K, "GetModuleFileNameA", 3, GetModuleFileNameA);
	W32_Register(K, "LoadLibraryA", 1, LoadLibraryA);
	W32_Register(K, "FreeLibrary", 1, FreeLibrary);
	W32_Register(K, "GetProcAddress", 2, GetProcAddress);
	W32_Register(K, "FindResourceA", 3, FindResourceA);
	W32_Register(K, "LoadResource", 2, LoadResource);
	W32_Register(K, "LockResource", 1, LockResource);
	W32_Register(K, "GetACP", 0, GetACP);
	W32_Register(K, "GetOEMCP", 0, GetOEMCP);
	W32_Register(K, "GetCPInfo", 2, GetCPInfo);
	W32_Register(K, "MultiByteToWideChar", 6, MultiByteToWideChar);
	W32_Register(K, "WideCharToMultiByte", 8, WideCharToMultiByte);
	W32_Register(K, "GetStringTypeA", 5, GetStringTypeA);
	W32_Register(K, "GetStringTypeW", 4, GetStringTypeW);
	W32_Register(K, "LCMapStringA", 6, LCMapStringA);
	W32_Register(K, "LCMapStringW", 6, LCMapStringW);
	W32_Register(K, "RaiseException", 4, RaiseException);
	W32_Register(K, "RtlUnwind", 4, RtlUnwind);
	W32_Register(K, "UnhandledExceptionFilter", 1, UnhandledExceptionFilter);
}
