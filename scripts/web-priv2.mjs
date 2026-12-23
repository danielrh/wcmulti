// Privateer 2: The Darkening in the browser, alone (docs/privateer2.md): one Chrome page, GOG's installer given as a
// player gives it (its two files chosen together: the .exe and the 1.5 GB -1.bin).  Checked: the page unpacks it with
// the films (.TGV) going to the browser's own storage, the game known as Privateer 2, the ten save slots and the FM
// music setting made, a room of one started, DARK.EXE found in memory by the hooks.  With SAVEFILE (a saved game with
// a ship at a planet, named GAME00.IFF: restored through the page's own "Restore from a file"): the load screen's
// first slot loaded and the lift-off (the rig's !p2launch): a flight begins.  CLASSIC=1: the room's Classic AI box
// ticked before Fly: the game's pilots as shipped.  The canvas every 10 s in SHOT_DIR.  Ends "PRIV2 PAGE OK".
//
//   node scripts/web-priv2.mjs PAGE_URL SETUP.EXE SETUP-1.BIN [seconds] [extra key script]
//   env: PLAYWRIGHT_DIR, CHROME, SHOT_DIR, PAGE_ENV ("KEY=value ..."), USER_DATA (a profile kept between runs),
//        KEEP=1 (the profile's game used, no installer), SAVEFILE, CLASSIC=1, STAY=1 (the save loaded, no lift-off:
//        the extra key script does the rest, at the planet)
import { createRequire } from "node:module";
import path from "node:path";
import fs from "node:fs";

const [pageUrl, exe, bin, secondsArg = "90", extra] = process.argv.slice(2);
const SAVEFILE = process.env.SAVEFILE || "";
const click = (t, x, y) => `${(t - 0.3).toFixed(1)}:!mouse=${((x + 12) / 640).toFixed(4)}:${((y + 12) / 480).toFixed(4)},`
  + `${t.toFixed(1)}:!mouse=${(x / 640).toFixed(4)}:${(y / 480).toFixed(4)},${(t + 0.8).toFixed(1)}:!button=0:1,${(t + 1.1).toFixed(1)}:!button=0:0`;
// (the load screen's first slot, LOAD, then off the planet; the ships told at 60 s)
const route = SAVEFILE ? `${click(14, 340, 202)},${click(16, 451, 445)}` + (process.env.STAY ? "" : ",26:!p2launch,60:!p2ships") : "";
const script = [route, extra || ""].filter(Boolean).join(",").split(",").sort((a, b) => parseFloat(a) - parseFloat(b)).join(",");
const require = createRequire(path.join(process.env.PLAYWRIGHT_DIR || process.cwd(), "package.json"));
const { chromium } = require("playwright");
const shotDir = process.env.SHOT_DIR || ".";
const opts = { headless: true, executablePath: process.env.CHROME || "/usr/bin/google-chrome",
  args: ["--no-sandbox", "--autoplay-policy=no-user-gesture-required"], viewport: { width: 1280, height: 1100 }, acceptDownloads: true };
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
  if (/Privateer 2|innoextract|storage|unpack|GAME0|MDI\.INI|could not|Aborted|RuntimeError|error|failed|Open failed/i.test(t) && !/key script|film '/.test(t)) {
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
u.searchParams.set("env.WCP2MOVIES", "0");
for (const kv of (process.env.PAGE_ENV || "").split(/\s+/).filter(Boolean)) {
  const i = kv.indexOf("=");
  u.searchParams.set("env." + kv.slice(0, i), kv.slice(i + 1));
}
await page.goto(u.toString());
const t1 = Date.now();
if (process.env.KEEP !== "1") {
  await page.setInputFiles("#gamefile", [exe, bin]);
  await page.waitForFunction(() => document.getElementById("sourceStatus").dataset.state === "error"
    || (document.getElementById("sourceStatus").dataset.state === "ready" && document.getElementById("program").value === "priv2"),
    null, { timeout: 1800000, polling: 1000 }).catch(() => {});
} else {
  await page.waitForTimeout(3000);
  await page.selectOption("#program", "priv2").catch(() => {});
  await page.waitForTimeout(2000);
}
const st = await page.$eval("#sourceStatus", (el) => `${el.dataset.state}: ${el.textContent.slice(0, 200)}`);
check(await page.inputValue("#program") === "priv2", `the game ready as Privateer 2 in ${((Date.now() - t1) / 1000).toFixed(1)} s (${st})`);
const kept = await page.evaluate(async () => {
  try {
    const dir = await (await navigator.storage.getDirectory()).getDirectoryHandle("wc-big");
    let n = 0, bytes = 0;
    for await (const [name, h] of dir.entries()) { if (/\.TGV$/i.test(name)) { n++; bytes += (await h.getFile()).size; } }
    return { n, bytes };
  } catch (e) { return { n: 0, bytes: 0, error: e.message }; }
});
check(kept.n >= 100, `the films in the browser's own storage (${kept.n} .TGV, ${(kept.bytes / 1048576).toFixed(0)} MB${kept.error ? ", " + kept.error : ""})`);
if (SAVEFILE) {
  await page.setInputFiles("#saveFile", [SAVEFILE]);
  await page.waitForTimeout(2000);
  console.log(`${stamp()} restore: ${await page.$eval("#saveStatus", (el) => el.textContent)}`);
}
await page.fill("#seats", "1").catch(() => {});
await page.dispatchEvent("#seats", "change").catch(() => {});
await page.click("#join").catch(() => {});
await page.waitForTimeout(1500);
const box = { shown: await page.isVisible("#p2Classic"), checked: await page.isChecked("#p2Classic") };
// (unticked in a fresh browser; a kept profile remembers the last choice)
check(box.shown && (process.env.KEEP === "1" || !box.checked), `the room's Classic AI box is shown${process.env.KEEP === "1" ? "" : ", unticked"} (${JSON.stringify(box)})`);
if (process.env.CLASSIC === "1") await page.check("#p2Classic");
await page.click("#fly");
const seconds = Number(secondsArg);
// PROFILE_AT=<seconds>: Chrome's CPU profile of eight seconds from then (the page's main thread), its top by self time
const profileAt = Number(process.env.PROFILE_AT || 0);
for (let t = 10; t <= seconds; t += 10) {
  if (profileAt && t - 10 <= profileAt && profileAt < t) {
    await page.waitForTimeout(Math.max(0, (profileAt - (t - 10)) * 1000));
    const cdp = await context.newCDPSession(page);
    await cdp.send("Profiler.enable");
    await cdp.send("Profiler.setSamplingInterval", { interval: 500 });
    await cdp.send("Profiler.start");
    await page.waitForTimeout(8000);
    const { profile } = await cdp.send("Profiler.stop");
    const self = new Map(), byId = new Map(profile.nodes.map((n) => [n.id, n]));
    let total = 0;
    profile.samples.forEach((id, k) => {
      const dt = (profile.timeDeltas[k] || 0) / 1000;
      const f = byId.get(id).callFrame, name = f.functionName || `(${f.url.split("/").pop()})`;
      self.set(name, (self.get(name) || 0) + dt);
      total += dt;
    });
    const top = [...self.entries()].sort((a, b) => b[1] - a[1]);
    console.log(`profile at ${profileAt} s: ` + top.slice(0, 22).map(([n, ms]) => `${n} ${(100 * ms / total).toFixed(1)}%`).join(", "));
    await page.waitForTimeout(Math.max(0, 10000 - 8000 - (profileAt - (t - 10)) * 1000));
    continue;
  }
  await page.waitForTimeout(10000);
  await page.locator("#canvas").screenshot({ path: path.join(shotDir, `priv2-${t}.png`) }).catch(() => {});
}
check(logs.some((l) => /empty save slots? made|MDI\.INI/.test(l)), "the page's own settings (save slots, the music's driver) said in the log");
check(logs.some((l) => /Privateer 2: the program's code at/.test(l)), "DARK.EXE running and found by the hooks");
check(!logs.some((l) => /Open failed on file/.test(l)), "no file missing");
if (process.env.CLASSIC === "1") check(logs.some((l) => /break-offs \d+ \(classic\)/.test(l)) || logs.some((l) => /fly as shipped/.test(l)), "the game's pilots as shipped (classic)");
if (SAVEFILE) check(logs.some((l) => /Privateer 2: flight 1 begins/.test(l)), "the saved game loaded and lifted off: a flight begins");
fs.writeFileSync(path.join(shotDir, "priv2.log"), logs.join("\n") + "\n");
await context.close();
console.log(failed ? `PRIV2 PAGE FAILED (${failed})` : "PRIV2 PAGE OK");
process.exit(failed ? 1 : 0);
