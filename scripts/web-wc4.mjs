// Wing Commander IV in the browser, alone (docs/wc4.md): one Chrome page, GOG's installer given as a player gives it
// (its three files chosen together: the .exe, the -1.bin and the -2.bin, 6.9 GB).  Checked: the page unpacks it with
// the movies and the TRE files going to the browser's own storage (OPFS) and kept there, the game known as Wing
// Commander IV, a room of one flown from boot (Esc through the movies, Up and Enter at their choices: the intro's
// lines into the first flight, the simulator with Maniac), the files read from the storage as the game asks, a
// movie decoded, the flight's 256-colour screen.  The canvas every 10 s in SHOT_DIR.  Ends "WC4 PAGE OK".  KEEP=1
// reuses the kept game (USER_DATA's profile).
//
//   node scripts/web-wc4.mjs PAGE_URL SETUP.EXE SETUP-1.BIN SETUP-2.BIN [seconds] [extra key script]
//   env: PLAYWRIGHT_DIR, CHROME, SHOT_DIR, PAGE_ENV ("KEY=value ..." for the emulator), USER_DATA (a profile kept
//        between runs: the kept game), KEEP=1 (the profile's game used, no installer), ROUTE=0 (no route)
import { createRequire } from "node:module";
import path from "node:path";
import fs from "node:fs";

const [pageUrl, exe, bin1, bin2, secondsArg = "150", extra] = process.argv.slice(2);
// (every 3 s: Esc skips a movie, Up picks a choice's line, Enter says it)
const steps = [];
for (let t = 6; t <= 120; t += 3) steps.push(`${t}:esc`, `${t + 1}:up`, `${t + 2}:enter`);
const route = steps.join(",");
const script = [process.env.ROUTE === "0" ? "" : route, extra || ""].filter(Boolean).join(",")
  .split(",").sort((a, b) => parseFloat(a) - parseFloat(b)).join(",");
const require = createRequire(path.join(process.env.PLAYWRIGHT_DIR || process.cwd(), "package.json"));
const { chromium } = require("playwright");
const shotDir = process.env.SHOT_DIR || ".";
const opts = { headless: true, executablePath: process.env.CHROME || "/usr/bin/google-chrome",
  args: ["--no-sandbox", "--autoplay-policy=no-user-gesture-required"], viewport: { width: 1280, height: 1100 } };
const context = process.env.USER_DATA ? await chromium.launchPersistentContext(process.env.USER_DATA, opts)
  : await (await chromium.launch(opts)).newContext({ viewport: opts.viewport });
const t0 = Date.now();
const stamp = () => ((Date.now() - t0) / 1000).toFixed(1);
let failed = 0;
const check = (ok, what) => { console.log(`${stamp()} ${ok ? "OK  " : "FAIL"} ${what}`); if (!ok) failed++; };
const page = await context.newPage();
const logs = [];
page.on("console", (m) => {
  const t = m.text();
  logs.push(t);
  if (/W32: (loaded|starting|display|MPEG|UNIMPL|EXCEPTION|the program ends|DirectSound|primary)|innoextract|storage|unpack|could not|Aborted|RuntimeError|error|failed/i.test(t)
      && !/key script|lazy file/.test(t)) {
    console.log(`${stamp()} ${t.slice(0, 240)}`);
  }
});
page.on("pageerror", (e) => console.log(`${stamp()} PAGE ERROR: ${e.message}`));
const u = new URL(pageUrl);
u.searchParams.set("lobby", "off");
if (script) {
  u.searchParams.set("env.WCNET_KEYSCRIPT", script);
  u.searchParams.set("env.WCNET_KEYSCRIPT_FROM", "boot");
}
u.searchParams.set("env.WCNET_LOG", "1");
u.searchParams.set("env.W32FPS", "1");
for (const kv of (process.env.PAGE_ENV || "").split(/\s+/).filter(Boolean)) {
  const i = kv.indexOf("=");
  u.searchParams.set("env." + kv.slice(0, i), kv.slice(i + 1));
}
await page.goto(u.toString());
const t1 = Date.now();
if (process.env.KEEP !== "1") {
  await page.setInputFiles("#gamefile", [exe, bin1, bin2]);
  await page.waitForFunction(() => document.getElementById("sourceStatus").dataset.state === "error"
    || (document.getElementById("sourceStatus").dataset.state === "ready" && document.getElementById("program").value === "wc4"),
    null, { timeout: 3600000, polling: 1000 }).catch(() => {});
} else {
  await page.waitForTimeout(3000);
  await page.selectOption("#program", "wc4").catch(() => {});
  await page.waitForTimeout(2000);
}
const st = await page.$eval("#sourceStatus", (el) => `${el.dataset.state}: ${el.textContent.slice(0, 200)}`);
check(await page.inputValue("#program") === "wc4", `the game ready as Wing Commander IV in ${((Date.now() - t1) / 1000).toFixed(1)} s (${st})`);
const kept = await page.evaluate(async () => {
  try {
    const dir = await (await navigator.storage.getDirectory()).getDirectoryHandle("wc-big");
    const out = [];
    for await (const [name, h] of dir.entries()) out.push(`${name} ${(await h.getFile()).size}`);
    return out;
  } catch (e) { return [`none: ${e.message}`]; }
});
const vobs = kept.filter((k) => /\.vob \d+$/i.test(k)).length, tres = kept.filter((k) => /\.tre \d+$/i.test(k)).length;
check(vobs >= 278 && tres >= 20, `the movies and TRE files in the browser's own storage (${vobs} VOBs, ${tres} TREs of ${kept.length} files)`);
const heap = await page.evaluate(() => performance.memory ? performance.memory.usedJSHeapSize : 0);
console.log(`${stamp()} JS heap ${(heap / 1048576).toFixed(0)} MB before the launch`);
await page.fill("#seats", "1").catch(() => {});
await page.dispatchEvent("#seats", "change").catch(() => {});
await page.click("#join").catch(() => {});
await page.waitForTimeout(1500);
await page.click("#fly");
const seconds = Number(secondsArg);
for (let t = 10; t <= seconds; t += 10) {
  await page.waitForTimeout(10000);
  await page.locator("#canvas").screenshot({ path: path.join(shotDir, `wc4-${t}.png`) }).catch(() => {});
}
const heap2 = await page.evaluate(() => performance.memory ? performance.memory.usedJSHeapSize : 0);
console.log(`${stamp()} JS heap ${(heap2 / 1048576).toFixed(0)} MB at the end`);
const fps = logs.filter((l) => /frames a second/.test(l)).map((l) => l.replace(/^.*W32: /, ""));
console.log(`${stamp()} ${fps.slice(-6).join(" | ")}`);
check(logs.some((l) => /read from this browser's storage as the game asks/.test(l)), "the files read from the browser's storage");
check(logs.some((l) => /W32: starting WC4DVD\.EXE/.test(l)), "wc4dvd.exe started by the Win32 layer");
check(logs.some((l) => /W32: MPEG .* ends after \d+ frames|W32: MPEG .* skipped/.test(l)), "a movie played");
check(logs.some((l) => /W32: display 640x480 8 bits/.test(l)), "the flight's screen (640x480, 256 colours)");
check(!logs.some((l) => /W32: (UNIMPLEMENTED|EXCEPTION)/.test(l)), "nothing missing, no exception");
fs.writeFileSync(path.join(shotDir, "wc4.log"), logs.join("\n") + "\n");
await context.close();
console.log(failed ? `WC4 PAGE FAILED (${failed})` : "WC4 PAGE OK");
process.exit(failed ? 1 : 0);
