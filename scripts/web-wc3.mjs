// Wing Commander III in the browser, alone (docs/wc3.md): one Chrome page, GOG's installer given as a player gives it
// (its two files chosen together: the .exe and the 1.8 GB -1.bin).  Checked: the page unpacks it with the disc image
// going to the browser's own storage (OPFS) and kept there, the game known as Wing Commander III, a room of one flown
// from boot by the route's keys and clicks (scripts/wc3run.sh's: the intro skipped, Flight Control, the briefing
// skipped, Hobbes, the flight deck, the launch), the image read from the storage as the game asks (never in memory).
// The canvas every 10 s in SHOT_DIR.  Ends "WC3 PAGE OK".  A second run with KEEP=1 reuses the kept game (no installer:
// the page's saved copy, by the Game menu).
//
//   node scripts/web-wc3.mjs PAGE_URL SETUP.EXE SETUP-1.BIN [seconds] [extra key script]
//   env: PLAYWRIGHT_DIR, CHROME, SHOT_DIR, PAGE_ENV ("KEY=value ..." for the emulator), USER_DATA (a profile kept
//        between runs: the kept game), KEEP=1 (the profile's game used, no installer), ROUTE=0 (no route)
import { createRequire } from "node:module";
import path from "node:path";
import fs from "node:fs";

const [pageUrl, exe, bin, secondsArg = "150", extra] = process.argv.slice(2);
const route = "6:esc,10:esc,15:!mouse=0.5:0.9,16:!button=0:1,16.2:!button=0:0,27:!mouse=0.12:0.45,27.5:!button=0:1,"
  + "27.7:!button=0:0,32:esc,34:esc,37:!mouse=0.12:0.46,37.5:!button=0:1,37.7:!button=0:0,52:!mouse=0.96:0.5,"
  + "52.5:!button=0:1,52.7:!button=0:0,92:a";
const script = [process.env.ROUTE === "0" ? "" : route, extra || ""].filter(Boolean).join(",");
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
  if (/wc3|WC3|innoextract|storage|lazy|unpack|DATA\.DAT|could not|Aborted|RuntimeError|error|failed/i.test(t) && !/key script/.test(t)) {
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
u.searchParams.set("env.WCNET_LOG", "2");
for (const kv of (process.env.PAGE_ENV || "").split(/\s+/).filter(Boolean)) {
  const i = kv.indexOf("=");
  u.searchParams.set("env." + kv.slice(0, i), kv.slice(i + 1));
}
await page.goto(u.toString());
const t1 = Date.now();
if (process.env.KEEP !== "1") {
  await page.setInputFiles("#gamefile", [exe, bin]);
  await page.waitForFunction(() => document.getElementById("sourceStatus").dataset.state === "error"
    || (document.getElementById("sourceStatus").dataset.state === "ready" && document.getElementById("program").value === "wc3"),
    null, { timeout: 1800000, polling: 1000 }).catch(() => {});
} else {
  await page.waitForTimeout(3000);
  await page.selectOption("#program", "wc3").catch(() => {});
  await page.waitForTimeout(2000);
}
const st = await page.$eval("#sourceStatus", (el) => `${el.dataset.state}: ${el.textContent.slice(0, 200)}`);
check(await page.inputValue("#program") === "wc3", `the game ready as Wing Commander III in ${((Date.now() - t1) / 1000).toFixed(1)} s (${st})`);
const kept = await page.evaluate(async () => {
  try {
    const dir = await (await navigator.storage.getDirectory()).getDirectoryHandle("wc-big");
    const out = [];
    for await (const [name, h] of dir.entries()) out.push(`${name} ${(await h.getFile()).size}`);
    return out;
  } catch (e) { return [`none: ${e.message}`]; }
});
check(kept.some((k) => /DATA\.DAT 1862948864$/.test(k)), `DATA.DAT in the browser's own storage (${kept.join("; ")})`);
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
  await page.locator("#canvas").screenshot({ path: path.join(shotDir, `wc3-${t}.png`) }).catch(() => {});
}
const heap2 = await page.evaluate(() => performance.memory ? performance.memory.usedJSHeapSize : 0);
console.log(`${stamp()} JS heap ${(heap2 / 1048576).toFixed(0)} MB in flight`);
check(logs.some((l) => /read from this browser's storage as the game asks/.test(l)), "the image read from the browser's storage");
check(logs.some((l) => /wc3: Wing Commander III found/.test(l)), "WC3.EXE running and found by the hooks");
check(logs.some((l) => /wc3: room 16 entered/.test(l)), "the gameflow in Flight Control");
check(logs.some((l) => /wc3: launched/.test(l)), "launched from the bay into space");
fs.writeFileSync(path.join(shotDir, "wc3.log"), logs.join("\n") + "\n");
await context.close();
console.log(failed ? `WC3 PAGE FAILED (${failed})` : "WC3 PAGE OK");
process.exit(failed ? 1 : 0);
