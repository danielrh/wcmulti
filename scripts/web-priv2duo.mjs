// Privateer 2 flown by two browser pages in an open room of a lobby server (docs/privateer2.md): both pages in one
// browser profile that already keeps the game and a saved game with a ship (scripts/web-priv2.mjs with USER_DATA and
// SAVEFILE made it), the room's code in the guest's address.  Each page loads the saved game and lifts off (the
// rig's !p2launch): the same nav point.  Checked: both in the room, each game shows the other's ship (a copy made),
// the nav's traffic made by one game and shown in the other.  CLASSIC=1: the host ticks the room's Classic AI box:
// both games' pilots fly as shipped.  The canvases every 10 s in SHOT_DIR.  Ends "PRIV2 DUO OK".
//
//   node scripts/web-priv2duo.mjs PAGE_URL LOBBY_URL ROOM [seconds]
//   env: PLAYWRIGHT_DIR, CHROME, SHOT_DIR, USER_DATA (the profile), HOST_EXTRA, GUEST_EXTRA, PAGE_ENV, CLASSIC=1
import { createRequire } from "node:module";
import path from "node:path";
import fs from "node:fs";

const [pageUrl, lobbyUrl, room, secondsArg = "120"] = process.argv.slice(2);
const click = (t, x, y) => `${(t - 0.3).toFixed(1)}:!mouse=${((x + 12) / 640).toFixed(4)}:${((y + 12) / 480).toFixed(4)},`
  + `${t.toFixed(1)}:!mouse=${(x / 640).toFixed(4)}:${(y / 480).toFixed(4)},${(t + 0.8).toFixed(1)}:!button=0:1,${(t + 1.1).toFixed(1)}:!button=0:0`;
const route = `${click(14, 340, 202)},${click(16, 451, 445)},26:!p2launch,27:!p2god=1,28:!p2stop=1,70:!p2ships,100:!p2ships`;
const sorted = (s) => s.split(",").sort((a, b) => parseFloat(a) - parseFloat(b)).join(",");
const require = createRequire(path.join(process.env.PLAYWRIGHT_DIR || process.cwd(), "package.json"));
const { chromium } = require("playwright");
const shotDir = process.env.SHOT_DIR || ".";
const context = await chromium.launchPersistentContext(process.env.USER_DATA || "/tmp/p2web/profile", {
  headless: true, executablePath: process.env.CHROME || "/usr/bin/google-chrome",
  args: ["--no-sandbox", "--autoplay-policy=no-user-gesture-required"], viewport: { width: 1280, height: 1100 } });
const t0 = Date.now();
const stamp = () => ((Date.now() - t0) / 1000).toFixed(1);
let failed = 0;
const check = (ok, what) => { console.log(`${stamp()} ${ok ? "OK  " : "FAIL"} ${what}`); if (!ok) failed++; };

async function openPage(who, script, callsign, makeRoom) {
  const page = await context.newPage();
  const logs = [];
  page.on("console", (m) => {
    const t = m.text();
    logs.push(t);
    if (/Privateer 2: |lobby:|could not|Aborted|RuntimeError|Fatal|Open failed/.test(t) && !/film '|' made|taken out|traffic's ship/.test(t)) {
      console.log(`${stamp()} [${who}] ${t.slice(0, 190)}`);
    }
  });
  page.on("pageerror", (e) => console.log(`${stamp()} [${who}] PAGE ERROR: ${e.message}`));
  page.on("crash", () => console.log(`${stamp()} [${who}] PAGE CRASHED`));
  const u = new URL(pageUrl);
  if (!makeRoom) u.searchParams.set("room", room);
  u.searchParams.set("server", lobbyUrl);
  u.searchParams.set("callsign", callsign);
  u.searchParams.set("env.WCNET_KEYSCRIPT", sorted(script));
  u.searchParams.set("env.WCNET_KEYSCRIPT_FROM", "boot");
  u.searchParams.set("env.WCNET_LOG", "2");
  u.searchParams.set("env.WCP2MOVIES", "0");
  for (const kv of (process.env.PAGE_ENV || "").split(/\s+/).filter(Boolean)) {
    const i = kv.indexOf("=");
    u.searchParams.set("env." + kv.slice(0, i), kv.slice(i + 1));
  }
  await page.goto(u.toString());
  await page.waitForTimeout(3000);
  if (await page.inputValue("#program") !== "priv2") await page.selectOption("#program", "priv2").catch(() => {});
  await page.waitForTimeout(2000);
  check(await page.inputValue("#program") === "priv2", `${who}: Privateer 2 from this browser's keeping`);
  if (makeRoom) {
    await page.fill("#room", room);
    await page.fill("#seats", String(makeRoom));
    await page.dispatchEvent("#seats", "change");
    await page.click("#join");
  }
  return { page, logs, who };
}

const host = await openPage("host", [route, process.env.HOST_EXTRA || ""].filter(Boolean).join(","), "HOST", 4);
await host.page.waitForFunction(() => !document.getElementById("lobby").hidden && document.getElementById("roster").children.length > 0, null, { timeout: 60000 })
  .catch(() => console.log(`${stamp()} host: no roster`));
await new Promise((r) => setTimeout(r, 2000));
const guest = await openPage("guest", [route, process.env.GUEST_EXTRA || ""].filter(Boolean).join(","), "GUEST", 0);
const pages = [host, guest];
for (const p of pages) await p.page.waitForFunction(() => document.getElementById("roster").children.length >= 2, null, { timeout: 60000 }).catch(() => {});
check(await guest.page.$eval("#roster", (el) => el.children.length) >= 2, "both pilots in the room's roster");
if (process.env.CLASSIC === "1") {
  const state = await host.page.evaluate(() => {
    const out = []; let el = document.getElementById("p2ClassicLabel");
    while (el && el !== document.body) { out.push(`${el.tagName}#${el.id}${el.hidden ? " HIDDEN" : ""}${getComputedStyle(el).display === "none" ? " display:none" : ""}`); el = el.parentElement; }
    return out.join(" < ");
  });
  console.log(`${stamp()} the Classic AI box on the host's page: ${state}`);
  check(await host.page.isVisible("#p2Classic"), "the Classic AI box is on the host's page, to be seen");
  await host.page.check("#p2Classic");
}
for (const p of pages) if (await p.page.$eval("#fly", (b) => !b.disabled)) { await p.page.click("#fly"); await new Promise((r) => setTimeout(r, 2000)); }
const seconds = Number(secondsArg);
for (let t = 10; t <= seconds; t += 10) {
  await new Promise((r) => setTimeout(r, 10000));
  for (const p of pages) await p.page.locator("#canvas").screenshot({ path: path.join(shotDir, `${p.who}-${t}.png`) }).catch(() => {});
}
for (const p of pages) {
  const other = p === host ? "GUEST" : "HOST";
  check(p.logs.some((l) => /Privateer 2: flight 1 begins/.test(l)), `${p.who}: its saved game loaded and lifted off`);
  check(p.logs.some((l) => new RegExp(`Privateer 2: ${other} is here: its ships in our flight`).test(l)), `${p.who}: ${other} is at its nav point`);
  check(p.logs.some((l) => /Privateer 2: pilot \d's ship '.*' made: object/.test(l)), `${p.who}: a copy of the other's ship made in its game`);
  check(!p.logs.some((l) => /left the stack|Fatal Error|RuntimeError|Aborted/.test(l)), `${p.who}: no error`);
  fs.writeFileSync(path.join(shotDir, `${p.who}.log`), p.logs.join("\n") + "\n");
}
const makers = pages.map((p) => p.logs.filter((l) => /P2 objects/.test(l)).pop() || "");
check(makers.filter((l) => /traffic ours/.test(l)).length === 1 && makers.filter((l) => /traffic another's/.test(l)).length === 1,
  `the nav's traffic is one game's (${makers.map((l) => (l.match(/traffic [a-z']+/) || ["?"])[0]).join(" / ")})`);
if (process.env.CLASSIC === "1") {
  check(pages.every((p) => p.logs.some((l) => /break-offs \d+ \(classic\)/.test(l))), "the host's Classic AI box: both games' pilots fly as shipped");
} else {
  check(pages.every((p) => p.logs.some((l) => /break-offs \d+ \(on\)/.test(l))), "the game's pilots break off in both games (the default)");
}
await context.close();
console.log(failed ? `PRIV2 DUO FAILED (${failed})` : "PRIV2 DUO OK");
process.exit(failed ? 1 : 0);
