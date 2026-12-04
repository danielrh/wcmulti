/*
 *  The Win32 layer: runs a Windows 95 program (a PE file) in DOSBox's CPU.
 *
 *  W32.COM <program.exe> loads the program and the DLLs it brings with it into
 *  memory above the first megabyte, puts the CPU in flat 32-bit protected mode
 *  (paging off: an address is the memory's own) and starts it.  Every function
 *  it imports from Windows (KERNEL32, USER32, GDI32, ADVAPI32, WINMM, DirectDraw)
 *  is ours: a 16-byte thunk in memory, a DOSBox callback followed by the
 *  function's return, and the handler here does the work.  Threads are the
 *  layer's own (a context switched on Sleep, a wait, or every few milliseconds),
 *  windows and messages too; the screen is the emulated S3's linear frame
 *  buffer, sound the mixer's, files DOSBox's drives.  docs/wc4.md.
 */
#ifndef DOSBOX_W32_H
#define DOSBOX_W32_H

#include "dosbox.h"
#include "mem.h"
#include <string>
#include <vector>
#include <deque>
#include <map>

// The layout of the first megabytes above DOS (linear = physical: paging off).
enum : Bit32u {
	W32_GDT      = 0x00110000,   // 512 descriptors
	W32_IDT      = 0x00111000,   // 256 gates
	W32_EXCSTUBS = 0x00111800,   // 32 x 8: push n, jmp common
	W32_SYSCODE  = 0x00112000,   // the start, thread exit, idle, callback-thread code
	W32_THUNKS   = 0x00114000,   // 16 bytes per function, 4096 of them
	W32_THUNKS_END = 0x00124000,
	W32_SYSDATA  = 0x00124000,   // PEB, command line, environment, module names, scratch
	W32_TEBS     = 0x00130000,   // 4 KB per thread
	W32_MAXTHREADS = 32,
	W32_COM      = 0x00150000,   // COM objects' vtables and bodies (64 KB)
	W32_POOL     = 0x00170000    // the page allocator's memory starts here
};

enum { W32_SEL_CODE = 0x08, W32_SEL_DATA = 0x10, W32_SEL_TEB0 = 0x18 };

// One call into an emulated function: [esp] is the caller's return address,
// the arguments above it.
struct W32Call {
	Bit32u esp;
	Bit32u ret;                 // EAX on return
	Bit32u ret_edx;
	bool   blocked;             // the thread waits: the call is made again when it runs
	bool   jumped;              // the handler sent the CPU elsewhere (a call into the program)
	Bit32u thunk;               // this function's thunk
	Bit32u arg(int i) const { return mem_readd(esp + 4 + 4 * i); }
};
typedef void (*W32Fn)(W32Call &c);

struct W32Api {
	std::string dll, name;
	int nargs;                  // stdcall: the thunk pops them; -1 = cdecl (the caller does)
	W32Fn fn, cont;
	Bit32u thunk;
	Bit32u calls;
};

void W32_Register(const char *dll, const char *name, int nargs, W32Fn fn, W32Fn cont = 0);
// A call's work in the emulated machine's time (milliseconds): taken from the CPU's next cycles (w32_core.cpp).
void W32_ChargeMs(double ms);
Bit32u W32_ThunkFor(const char *dll, const char *name);   // made on demand (logs an unknown one)
const W32Api *W32_ApiAt(Bit32u thunk);

// Calls into the program from a handler: the arguments pushed, the program's
// function called, and its return goes to this function's own return (ret N)
// or, with cont, to its continuation handler first.
void W32_CallGuest(W32Call &c, Bit32u target, int nargs, const Bit32u *args, bool cont);
// An asynchronous call (a wave buffer done, a timer's procedure): run on the
// layer's callback thread.
void W32_QueueAsync(Bit32u target, int nargs, const Bit32u *args);

// Strings in emulated memory.
std::string W32_ReadStr(Bit32u addr, size_t max = 4096);
void W32_WriteStr(Bit32u addr, const std::string &s, size_t max = 0x7fffffff);
std::string W32_ReadWStr(Bit32u addr, size_t max = 4096);

// Memory: pages for VirtualAlloc and the layer's own (stacks, TEBs' tables, surfaces).
Bit32u W32_AllocPages(Bit32u bytes, Bit32u at = 0);
void   W32_FreePages(Bit32u addr);
Bit32u W32_MemTop();
Bit32u W32_FreeBytes();
// A small heap (GlobalAlloc, LocalAlloc, the layer's structures in emulated memory).
Bit32u W32_HeapAlloc(Bit32u bytes, bool zero = true);
void   W32_HeapFree(Bit32u addr);
Bit32u W32_HeapSize(Bit32u addr);
Bit32u W32_HeapReAlloc(Bit32u addr, Bit32u bytes);

// Threads.
enum W32Wait { W32_RUN, W32_SLEEP, W32_WAITMSG, W32_WAITCS, W32_WAITCB, W32_DEAD, W32_WAITOBJ };
struct W32Thread {
	Bit32u id, handle;
	Bit32u teb, stack_lo, stack_hi;
	Bit16u fs;
	W32Wait wait;
	double wake_at;             // Sleep's end, emulated ms
	Bit32u wait_on;             // a critical section's address, an object's handle
	bool   sleep_pending;
	bool   is_cb_thread;
	// the saved context
	Bit32u regs[8], eip, flags;
	unsigned char fpu[1024];
	bool   fpu_saved;
	std::vector<Bit32u> cont;   // continuations' data
	Bit32u exit_code;
	double ran_since;
	Bit32u last_error;
	Bit32u spin_serial, spin_streak;   // the same clock read again and again with nothing between: a busy wait
};
extern Bit32u w32_api_serial;           // calls made so far
// A busy wait on the clock (QueryPerformanceCounter, GetTickCount, GetCurrentPosition): after 40 reads in a row the
// thread sleeps a millisecond (true: blocked; the call is made again then).
bool W32_SpinSleep(W32Call &c);
W32Thread *W32_Current();
W32Thread *W32_ThreadById(Bit32u id);
W32Thread *W32_NewThread(Bit32u start, Bit32u param, Bit32u stack_bytes, bool suspended);
void W32_Block(W32Call &c, W32Wait why, Bit32u on = 0, double until = 0);
void W32_Yield(W32Call *c = 0);   // (from a call: its result set first, the thread resumed after it)
void W32_ExitThread(Bit32u code);
void W32_ExitProcess(Bit32u code);
void W32_Wake(W32Wait why, Bit32u on);
bool W32_Active();
double W32_Now();               // emulated milliseconds since the program started
void W32_SetLastError(Bit32u e);

// Modules.
struct W32Module {
	std::string name;           // upper case, "WC4DVD.EXE"
	std::string path;           // the DOS path it was loaded from
	Bit32u base, size, entry;
	Bit32u rsrc, rsrc_size;     // the resource directory
	bool is_exe, inited;
};
W32Module *W32_FindModule(const std::string &name);
W32Module *W32_ModuleAt(Bit32u addr);
W32Module *W32_MainModule();
Bit32u W32_GetProcAddress(Bit32u hmod, const std::string &name);
Bit32u W32_LoadLibrary(const std::string &name);

// Handles (files, finds, threads, mutexes, events, GDI objects: one table).
enum W32HandleKind { W32H_NONE, W32H_FILE, W32H_FIND, W32H_THREAD, W32H_MUTEX, W32H_CONSOLE, W32H_GDI, W32H_OTHER };
Bit32u W32_NewHandle(W32HandleKind kind, void *obj);
W32HandleKind W32_HandleKind(Bit32u h);
void *W32_HandleObj(Bit32u h);
void W32_CloseHandle(Bit32u h);

// Messages and windows (w32_user.cpp).
struct W32Msg { Bit32u hwnd, msg, wparam, lparam, time, x, y; };
void W32_PostMessage(Bit32u hwnd, Bit32u msg, Bit32u wparam, Bit32u lparam);
bool W32_HaveMessage();
void W32_UserTick();
void W32_KeyEvent(int scancode, bool extended, bool pressed);
void W32_MouseMove(float xrel, float yrel, float x, float y, bool absolute);
void W32_MouseButton(int button, bool pressed);
Bit32u W32_MainWindow();

// The screen (w32_ddraw.cpp).
void W32_DisplayMode(int w, int h, int bpp);
void W32_Present8(Bit32u src, int pitch, int w, int h, const Bit32u *pal);
void W32_Present16(Bit32u src, int pitch, int w, int h);
void W32_DisplayTick();

// Sound (w32_winmm.cpp).
void W32_WinmmTick();

// Files: a DOS path made from a Windows one.
std::string W32_DosPath(const std::string &win);
// A file the layer reads: a drive's, or (in the browser) one the page keeps in its own storage (OPFS, web/lazyfile.js)
// and hands over as it is read.
class W32Reader {
public:
	static W32Reader *Open(const std::string &winpath);   // 0: no such file
	virtual bool Read(Bit8u *buf, Bit32u n, Bit32u *got) = 0;
	virtual bool Seek(Bit32u *pos, Bit32u type) = 0;      // DOS_SEEK_SET/CUR/END; *pos the new position
	virtual Bit32u Size() = 0;
	virtual bool Lazy() = 0;
	virtual ~W32Reader() {}
};

// Logging: W32LOG=1 every call, W32LOG=2 also returns.
extern int w32_log;
void W32_Log(const char *fmt, ...);

// Per-DLL registration.
void W32_RegisterKernel32();
void W32_RegisterUser32();
void W32_RegisterGdi32();
void W32_RegisterAdvapi32();
void W32_RegisterWinmm();
void W32_RegisterDDraw();
void W32_RegisterMpeg();

void W32_Init(Section *sec);

#endif
