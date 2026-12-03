// Big files the browser cannot hold in memory (Wing Commander III's disc image: 1.86 GB, its four CDs in one), kept in
// the browser's own file storage (the origin private file system, OPFS) and read by the emulator as the game asks for
// them (src/dos/cdrom_image.cpp: Module.wcLazyOpen / wcLazySize / wcLazyRead).  The installer's worker writes them
// there as innoextract unpacks them (web/inno-worker.js); the game's record keeps their names (gamefiles.js:
// OpfsBytes); at a launch each is opened as a File and read a megabyte at a time, the last 64 MB read kept, the next
// megabytes read ahead (a movie streams at some 300 KB a second).

const DIR = "wc-big";
const BLOCK = 1 << 20;
const CACHE_BLOCKS = 64;
const AHEAD = 2;

// A file of the game's kept in OPFS: in a game's file list in the place of its bytes (only its name and size).
export class OpfsBytes {
  constructor(name, size) { this.opfs = name; this.length = size; this.byteLength = size; }
}
export const isOpfs = (data) => data instanceof OpfsBytes;
export const opfsAvailable = () => typeof navigator !== "undefined" && !!(navigator.storage && navigator.storage.getDirectory);

export async function opfsDir() {
  const root = await navigator.storage.getDirectory();
  return root.getDirectoryHandle(DIR, { create: true });
}
export async function opfsFile(name) {
  const dir = await opfsDir();
  return (await dir.getFileHandle(name)).getFile();
}
export async function opfsRemove(name) {
  try { await (await opfsDir()).removeEntry(name); } catch (e) { /* gone already */ }
}

// The emulator's way to the files: entries [{ path (as the emulator is told it, e.g. "/game/DATA.DAT"), file (a
// File) }].  Returns the statistics object (reads, misses, bytes, ms waited).
export function attachLazy(Module, entries) {
  const norm = (p) => p.replace(/\\/g, "/").replace(/\/+/g, "/").toUpperCase();
  const files = entries.map((e) => ({ path: norm(e.path), base: norm(e.path).replace(/^.*\//, ""), file: e.file }));
  const cache = new Map();          // "<id>:<block>" -> Uint8Array (insertion order = age)
  const pending = new Map();        // "<id>:<block>" -> Promise<Uint8Array>
  const stats = { reads: 0, misses: 0, bytes: 0, waitMs: 0 };
  const fetchBlock = (id, n) => {
    const key = id + ":" + n;
    if (cache.has(key)) return Promise.resolve(cache.get(key));
    if (pending.has(key)) return pending.get(key);
    const f = files[id].file;
    const p = f.slice(n * BLOCK, Math.min(f.size, (n + 1) * BLOCK)).arrayBuffer().then((buf) => {
      const bytes = new Uint8Array(buf);
      pending.delete(key);
      cache.set(key, bytes);
      while (cache.size > CACHE_BLOCKS) cache.delete(cache.keys().next().value);
      return bytes;
    }, (e) => { pending.delete(key); throw e; });
    pending.set(key, p);
    return p;
  };
  const block = (id, n) => {
    const key = id + ":" + n;
    const b = cache.get(key);
    if (b) { cache.delete(key); cache.set(key, b); }    // (used: the youngest again)
    return b;
  };
  Module.wcLazyOpen = (path) => {
    const p = norm(path);
    let id = files.findIndex((f) => f.path === p);
    if (id < 0) id = files.findIndex((f) => p.endsWith("/" + f.base) || p === f.base);
    if (id >= 0) console.log(`lazy file ${path}: ${files[id].file.size} bytes from the browser's storage`);
    return id;
  };
  Module.wcLazySize = (id) => files[id].file.size;
  // (the same without waiting: the bytes if every block of them is read already, else null; the Win32 layer's many
  // small reads of the TRE files take this way and only wait, through wcLazyRead, for a block not there yet)
  Module.wcLazyReadNow = (id, at, len) => {
    const f = files[id].file;
    const end = Math.min(f.size, at + len);
    const first = Math.floor(at / BLOCK), last = Math.floor(Math.max(at, end - 1) / BLOCK);
    for (let n = first; n <= last && end > at; n++) if (!cache.has(id + ":" + n)) return null;
    stats.reads++;
    stats.bytes += len;
    const out = new Uint8Array(Math.max(0, end - at));
    for (let n = first; n <= last && end > at; n++) {
      const b = block(id, n);
      const from = Math.max(at, n * BLOCK), to = Math.min(end, (n + 1) * BLOCK);
      out.set(b.subarray(from - n * BLOCK, to - n * BLOCK), from - at);
    }
    for (let n = last + 1; n <= last + AHEAD && n * BLOCK < f.size; n++) {
      if (!cache.has(id + ":" + n)) fetchBlock(id, n).catch(() => {});
    }
    return out;
  };
  Module.wcLazyRead = async (id, at, len) => {
    const f = files[id].file;
    stats.reads++;
    stats.bytes += len;
    const end = Math.min(f.size, at + len);
    const out = new Uint8Array(Math.max(0, end - at));
    const first = Math.floor(at / BLOCK), last = Math.floor(Math.max(at, end - 1) / BLOCK);
    for (let n = first; n <= last && end > at; n++) {
      let b = block(id, n);
      if (!b) {
        stats.misses++;
        const t = performance.now();
        b = await fetchBlock(id, n);
        stats.waitMs += performance.now() - t;
      }
      const from = Math.max(at, n * BLOCK), to = Math.min(end, (n + 1) * BLOCK);
      out.set(b.subarray(from - n * BLOCK, to - n * BLOCK), from - at);
    }
    // (the next megabytes read ahead, unawaited: a movie's stream finds them there)
    for (let n = last + 1; n <= last + AHEAD && n * BLOCK < f.size; n++) {
      if (!cache.has(id + ":" + n)) fetchBlock(id, n).catch(() => {});
    }
    return out;
  };
  return stats;
}
