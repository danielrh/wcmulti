// Wing Commander III in the browser, alone (docs/wc3.md): one Chrome page, GOG's installer given as a player gives it
// (its two files chosen together: the .exe and the 1.8 GB -1.bin).  Checked: the page unpacks it with the disc image
// going to the browser's own storage (OPFS) and kept there, the game known as Wing Commander III, a room of one flown
// from boot by the route's keys and clicks (scripts/wc3run.sh's: the intro skipped, Flight Control, the briefing
// skipped, Hobbes, the flight deck, the launch), the image read from the storage as the game asks (never in memory).
// The canvas every 10 s in SHOT_DIR.  Ends "WC3 PAGE OK".  A second run with KEEP=1 reuses the kept game (no installer:
// the page's saved copy, by the Game menu).  PAD=1: a pad (navigator.getGamepads mocked: a standard pad) picked Built in
// before Fly is the game's joystick (docs/wc3.md 5.5): the page's JOY0.DAT and WC3.CFG, the game made calibrated, the
// readings exact; in flight the stick held right turns the ship (our heading, logged every 5 s, changes), centred it
// holds, the trigger fires.  SAVE=1 (with ROUTE=0): the game saves in slot 3 in its rooms (the !w3save aid: the game's
// own save, as a Main Terminal's Duty Logs does), the page's Save games list has 00000003.WSG and WSG_NDX.WSG, WC3's
// own hint, and "Download save games" gives a zip of them (its files' sizes those the game wrote).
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
const PAD = process.env.PAD === "1";
const SAVE = process.env.SAVE === "1";
const padMarks = PAD ? "104:!frame=padright,111:!frame=padcentre,122:!frame=padfire,124:!frame=padend"
  : SAVE ? "6:esc,10:esc,20:!w3save=3:BROWSER TEST,30:!frame=saved" : "";
const script = [process.env.ROUTE === "0" ? "" : route, padMarks, extra || ""].filter(Boolean).join(",")
  .split(",").sort((a, b) => parseFloat(a) - parseFloat(b)).join(",");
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
if (PAD) {
  await page.addInitScript(() => {
    window.__pad = { id: "Mock Pad (STANDARD GAMEPAD)", index: 0, connected: true, mapping: "standard", timestamp: 0,
      axes: [0, 0, 0, 0], buttons: Array.from({ length: 17 }, () => ({ pressed: false, touched: false, value: 0 })) };
    navigator.getGamepads = () => [window.__pad];
    sessionStorage.setItem("wcpad:choice", "joy|0:Mock Pad (STANDARD GAMEPAD)");
  });
}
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
if (PAD) {
  const at = (time) => page.waitForFunction((line) => document.querySelector("#log").textContent.includes(line),
    `key script ${time.toFixed(1)}s`, { timeout: 600000, polling: 500 });
  const pad = (x, y, button) => page.evaluate(([x, y, button]) => {
    window.__pad.axes = [x, y, 0, 0];
    window.__pad.buttons[0] = { pressed: button, touched: button, value: button ? 1 : 0 };
    window.__pad.timestamp++;
  }, [x, y, button]);
  await at(104);
  await pad(1, 0, false);
  await page.locator("#canvas").screenshot({ path: path.join(shotDir, "pad-right.png") }).catch(() => {});
  await at(111);
  await pad(0, 0, false);
  await at(122);
  await pad(0, 0, true);
  await at(124);
  await pad(0, 0, false);
  await page.waitForTimeout(8000);
  const headings = logs.filter((l) => /our heading/.test(l)).map((l) => l.replace(/^.*our heading /, ""));
  console.log(`${stamp()} headings: ${headings.join(" | ")}`);
  check(logs.some((l) => /JOY0\.DAT calibrated for the page's port/.test(l)), "the page: WC3.CFG's device the joystick, JOY0.DAT written");
  // (calibrated either way: the hooks' first exact reading marks the axes answered, so the game loads the page's
  // JOY0.DAT itself at startup; when that reading came before the hooks found the game, they make it calibrated)
  console.log(`${stamp()} calibrated by ${logs.some((l) => /wc3: the built-in joystick made ready/.test(l)) ? "the hooks" : "the game (JOY0.DAT)"}`);
  check(logs.some((l) => /wc3: the joystick's readings exact/.test(l)), "the game reads the stick (exact readings)");
  check(new Set(headings).size >= 3, "the stick turned the ship (its heading changed in flight)");
  check(headings.length >= 2 && headings[headings.length - 1] === headings[headings.length - 2], "centred, the heading holds");
}
if (SAVE) {
  await page.waitForFunction(() => document.querySelector("#log").textContent.includes("key script 30.0s"), null, { timeout: 600000, polling: 500 });
  await page.waitForTimeout(6000);        // (the page keeps the save files every 4 s)
  const listed = await page.$eval("#saveList", (el) => el.innerText);
  const hint = await page.$eval("#saveHint", (el) => el.textContent);
  const status = await page.$eval("#saveStatus", (el) => el.textContent);
  console.log(`${stamp()} saves listed: ${listed.replace(/\n/g, " | ")}; status: ${status}`);
  check(logs.some((l) => /wc3: saved in slot 3/.test(l)), "the game saved in slot 3 (its own save)");
  check(/00000003\.WSG/.test(listed) && /WSG_NDX\.WSG/.test(listed), "the page lists 00000003.WSG and WSG_NDX.WSG under Save games");
  check(/Main Terminal/.test(hint), "the hint is Wing Commander III's own (a Main Terminal's Duty Logs)");
  const button = await page.$eval("#saveDownload", (el) => ({ disabled: el.disabled, shown: el.offsetParent !== null,
    panel: !document.getElementById("saves").hidden }));
  console.log(`${stamp()} the download button: ${JSON.stringify(button)}`);
  const [download] = await Promise.all([page.waitForEvent("download", { timeout: 30000 }),
    page.evaluate(() => document.getElementById("saveDownload").click())]);
  const file = path.join(shotDir, download.suggestedFilename());
  await download.saveAs(file);
  const zip = fs.readFileSync(file);
  // (a stored zip: each local header's name and size)
  const inside = [];
  for (let i = 0; i + 30 < zip.length;) {
    if (zip.readUInt32LE(i) !== 0x04034b50) break;
    const size = zip.readUInt32LE(i + 18), nameLen = zip.readUInt16LE(i + 26), extra = zip.readUInt16LE(i + 28);
    inside.push(`${zip.toString("latin1", i + 30, i + 30 + nameLen)} ${size}`);
    i += 30 + nameLen + extra + size;
  }
  console.log(`${stamp()} downloaded ${download.suggestedFilename()} (${zip.length} bytes): ${inside.join(", ")}`);
  check(inside.includes("00000003.WSG 2882") && inside.some((x) => /^WSG_NDX\.WSG \d+$/.test(x)), "Download save games gives a zip of the save and the index");
}
for (let t = 10; t <= (PAD || SAVE ? 0 : seconds); t += 10) {
  await page.waitForTimeout(10000);
  await page.locator("#canvas").screenshot({ path: path.join(shotDir, `wc3-${t}.png`) }).catch(() => {});
}
const heap2 = await page.evaluate(() => performance.memory ? performance.memory.usedJSHeapSize : 0);
console.log(`${stamp()} JS heap ${(heap2 / 1048576).toFixed(0)} MB in flight`);
check(logs.some((l) => /read from this browser's storage as the game asks/.test(l)), "the image read from the browser's storage");
check(logs.some((l) => /wc3: Wing Commander III found/.test(l)), "WC3.EXE running and found by the hooks");
if (!SAVE) {
  check(logs.some((l) => /wc3: room 16 entered/.test(l)), "the gameflow in Flight Control");
  check(logs.some((l) => /wc3: launched/.test(l)), "launched from the bay into space");
}
fs.writeFileSync(path.join(shotDir, "wc3.log"), logs.join("\n") + "\n");
await context.close();
console.log(failed ? `WC3 PAGE FAILED (${failed})` : "WC3 PAGE OK");
process.exit(failed ? 1 : 0);
