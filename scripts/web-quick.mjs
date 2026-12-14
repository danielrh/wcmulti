// The site's one-game pages (scripts/make-quick-pages.py: /raptor, /tv, /vega; docs/quickplay.md), two browser pages
// against a local lobby server (scripts/web-quick.sh): each types a call sign and presses Play, as a visitor does.
// The first finds nobody and hosts (its room offered in the lobby); the second finds that room and joins it; the
// host's game starts by itself once both are in, the guest's with it; with the game's quick start (Raptor) both are
// in the first wave together under the call signs typed.  RACE=1: both press Play at once, both host, and the pages
// must end in one room (the lone hosts' merge) and fly together.  Screenshots in SHOT_DIR.  Ends "QUICK PAGE OK".
//
//   node web-quick.mjs PAGE_URL LOBBY_URL [seconds]
//   env: PLAYWRIGHT_DIR, CHROME, SHOT_DIR, GAME (rap: the default; tv; rv), RACE, PHONE (the guest a phone's viewport),
//   STUCK (a room whose lowest seat never starts: Start alone after 30 s), PAD (GAME=tv: the second page's controller,
//   a standard pad not picked "Built in": its D-pad, sticks and the right stick's roll turn the ship),
//   HALL (a lobby of the test's own: the live site against the public server)
import { createRequire } from "node:module";
import path from "node:path";
import fs from "node:fs";

const [pageUrl, lobbyUrl, secondsArg = "60"] = process.argv.slice(2);
if (!pageUrl || !lobbyUrl) { console.error("usage: node web-quick.mjs PAGE_URL LOBBY_URL [seconds]"); process.exit(2); }
const require = createRequire(path.join(process.env.PLAYWRIGHT_DIR || process.cwd(), "package.json"));
const { chromium, devices } = require("playwright");
const shotDir = process.env.SHOT_DIR || ".";
const GAME = process.env.GAME || "rap";
const browser = await chromium.launch({ headless: true, executablePath: process.env.CHROME || "/usr/bin/google-chrome",
  args: ["--no-sandbox", "--autoplay-policy=no-user-gesture-required"] });
const t0 = Date.now();
const stamp = () => ((Date.now() - t0) / 1000).toFixed(1);
let failed = 0;
const check = (ok, what) => { console.log(`${stamp()} ${ok ? "OK  " : "FAIL"} ${what}`); if (!ok) failed++; };
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const shot = (p, name) => p.page.screenshot({ path: path.join(shotDir, name), fullPage: true }).catch((e) => console.log(`${stamp()} (no screenshot ${name}: ${String(e.message).split("\n")[0]})`));

const mockPad = () => {
  window.__pad = { id: "Mock Pad (STANDARD GAMEPAD)", index: 0, connected: true, mapping: "standard", timestamp: 0,
                   axes: [0, 0, 0, 0], buttons: Array.from({ length: 17 }, () => ({ pressed: false, touched: false, value: 0 })) };
  navigator.getGamepads = () => [window.__pad];
};
async function openPage(who, callsign, phone = false, hostNow = false, script = "") {
  const ctx = await browser.newContext(phone ? { ...devices["Pixel 7"] } : { viewport: { width: 1280, height: 900 } });
  const page = await ctx.newPage();
  if (process.env.PAD && who === "second") await page.addInitScript(mockPad);
  const logs = [];
  page.on("console", (m) => {
    const t = m.text();
    logs.push(t);
    if (/quick|Raptor: (HOST|GUEST|In |.*joined|everybody|the host's wave|the wave begins|Waiting)|lobby: (joined|player|asked)|could not|Aborted|RuntimeError|not a build|failed|about to be flown|the level done|level is done|past the farthest|level \d+ \(\S+\) flown, not/.test(t)) {
      console.log(`${stamp()} [${who}] ${t.slice(0, 190)}`);
    }
  });
  page.on("pageerror", (e) => { console.log(`${stamp()} [${who}] PAGE ERROR: ${e.message}`); logs.push("PAGE ERROR " + e.message); });
  const u = new URL(pageUrl);
  u.searchParams.set("server", lobbyUrl);
  u.searchParams.set("env.WCNET_LOG", "2");
  if (hostNow) u.searchParams.set("quickhost", "1");
  if (script) { u.searchParams.set("env.WCNET_KEYSCRIPT", script); u.searchParams.set("env.WCNET_KEYSCRIPT_FROM", "boot"); }
  // (HALL=: a lobby of the test's own on the public server: no visitor's Play lands in the test's rooms)
  if (process.env.HALL) u.searchParams.set("hall", process.env.HALL);
  await page.goto(u.toString());
  await page.waitForFunction(() => !document.getElementById("qPlay").disabled, null, { timeout: 60000 }).catch(() => {});
  check(!(await page.$eval("#qPlay", (b) => b.disabled)), `${who}: Play is offered`);
  await page.fill("#qCallsign", callsign);
  return { page, logs, who, callsign };
}
const all = (p, re) => p.logs.filter((l) => re.test(l));
const state = (p) => p.page.$eval("#qState", (el) => el.textContent);

// DROPIN=1 (Raptor's open rooms): the first flies alone (Start now); the second comes 30 s later and is caught up with
// it; the first's page is closed and the second flies on; a third comes into the second's room and is caught up with it
// (the words each game's log says them in: Raptor's, or Terminal Velocity's)
const W = GAME === "tv"
  ? { joined: (n) => new RegExp(`Joining \\S+ with .*${n}`), caught: /Terminal Velocity: [0-9.]+s: \d+ frames, flying, level 0/,
      script: "1:!tvgod=1", frames: /Terminal Velocity: [0-9.]+s: (\d+) frames, flying/, hits: /./,
      drawn: /Terminal Velocity: seat \d+ \S+: flying level 0/ }
  : { joined: (n) => new RegExp(`Joining ${n}'s wave`), caught: /level with the others/, script: "1:!rapgod=1",
      frames: /Raptor: [0-9.]+s: (\d+) frames, in a wave/, hits: /the run's \d+ hits so far taken/, drawn: null };
if (process.env.DROPIN) {
  const a1 = await openPage("first", "Alpha", false, false, W.script);
  await a1.page.click("#qPlay");
  await a1.page.waitForFunction(() => !document.getElementById("qNow").hidden, null, { timeout: 90000 }).catch(() => {});
  await a1.page.click("#qNow");
  await sleep(30000);
  const b1 = await openPage("second", "Bravo", !!process.env.PHONE, false, W.script);
  await b1.page.click("#qPlay");
  for (let n = 0; n < 150 && !all(b1, W.caught).length; n++) await sleep(1000);
  check(all(b1, W.joined("Alpha")).length > 0, `second: joined the first (${(all(b1, W.joined("Alpha"))[0] || "").slice(0, 120)})`);
  check(all(b1, W.caught).length > 0 && (GAME === "tv" || all(b1, /fast-forwarding/).length > 0), `second: in it with the first (${(all(b1, /behind .*fast-forwarding/)[0] || "").slice(0, 80)})`);
  await sleep(10000);
  const drawnB = () => GAME === "tv" ? all(b1, W.drawn).length : all(b1, /Raptor: [0-9.]+s: .* run [1-9]/).slice(-5).reduce((s, l) => s + Number((/ships drawn (\d+)/.exec(l) || [0, 0])[1]), 0);
  check(drawnB() > (GAME === "tv" ? 0 : 50), `second: the first's ship seen while flying together (${drawnB()})`);
  await shot(a1, "dropin-first.png"); await shot(b1, "dropin-second.png");
  // the first goes (its page closed, as a phone's does)
  const roomB = await b1.page.evaluate(() => (document.getElementById("qState").textContent.match(/room (\S+?)\./) || [])[1] || "");
  await a1.page.context().close();
  await sleep(15000);
  const framesB = () => all(b1, W.frames).slice(-5).reduce((s, l) => s + Number((W.frames.exec(l) || [0, 0])[1]), 0);
  check(all(b1, /Alpha left the room/).length > 0, "second: told the first left");
  check(framesB() > 80, `second: flies on alone after the first left (${framesB()} frames in 5 s)`);
  const c1 = await openPage("third", "Charlie", false, false, W.script);
  await c1.page.click("#qPlay");
  for (let n = 0; n < 150 && !all(c1, W.caught).length; n++) {
    await sleep(1000);
    if (n % 10 === 0) console.log(`${stamp()} third: ${await c1.page.evaluate(() => document.getElementById("status").textContent + " | " + document.getElementById("qState").textContent)}`);
  }
  const roomC = await c1.page.evaluate(() => (document.getElementById("qState").textContent.match(/room (\S+?)\./) || [])[1] || "");
  check(roomC && roomC === roomB, `third: in the second's room after the first left (${roomB}, ${roomC})`);
  check(all(c1, W.joined("Bravo")).length > 0 && all(c1, W.caught).length > 0, "third: joined the second, in it with it");
  check(all(c1, W.hits).length > 0, "third: the run's hits so far taken");
  await sleep(10000);
  await shot(b1, "dropin-second-2.png"); await shot(c1, "dropin-third.png");
  const drawnC = GAME === "tv" ? all(c1, W.drawn).length : all(c1, /Raptor: [0-9.]+s: .* run [1-9]/).slice(-5).reduce((s, l) => s + Number((/ships drawn (\d+)/.exec(l) || [0, 0])[1]), 0);
  check(drawnC > (GAME === "tv" ? 0 : 50), `third: the second's ship seen (${drawnC})`);
  for (const p of [b1, c1]) check(!all(p, /PAGE ERROR/).length, `${p.who}: no page errors`);
  for (const p of [a1, b1, c1]) fs.writeFileSync(path.join(shotDir, `quick-${p.who}.log`), p.logs.join("\n") + "\n");
  await browser.close();
  console.log(failed ? `QUICK PAGE FAILED (${failed})` : "QUICK PAGE OK");
  process.exit(failed ? 1 : 0);
}
// STUCK=1: a room whose lowest seat never starts the game: the first presses Play and hosts; the second presses Play
// and joins that room, and the first's page stops as it comes in (below); the second waits.  For QUICK_ALONE_MS (30 s)
// nothing is offered; then Start alone, which flies the second's game.
if (process.env.STUCK) {
  const a1 = await openPage("first", "Alpha", false, false, W.script);
  await a1.page.click("#qPlay");
  await a1.page.waitForFunction(() => /Waiting for other players/.test(document.getElementById("qState").textContent), null, { timeout: 90000 }).catch(() => {});
  const roomA = (/room (\S+?)\)/.exec(await state(a1)) || [])[1] || "";
  const cdp = await a1.page.context().newCDPSession(a1.page);
  await cdp.send("Debugger.enable");
  const b1 = await openPage("second", "Bravo", !!process.env.PHONE, false, W.script);
  await b1.page.click("#qPlay");
  // (the first's script stopped in the debugger the moment the second is in its room, before its 2 s settle ends:
  // its connections stay open, so its seat does, but it starts nothing -- as a phone's tab put in the background then,
  // or a /dosbox/ host who never presses Fly.  Page.setWebLifecycleState "frozen" did not hold headless: it went on)
  for (let n = 0; n < 900 && !all(b1, /lobby: joined room/).length; n++) await sleep(100);
  await cdp.send("Debugger.pause");
  console.log(`${stamp()} first: in room ${roomA}, its page stopped as the second came in (${(all(b1, /lobby: joined room/)[0] || "").slice(0, 60)})`);
  const joinedAt = Date.now();
  console.log(`${stamp()} second: ${await state(b1)}`);
  await sleep(15000);
  const early = await b1.page.evaluate(() => ({ now: !document.getElementById("qNow").hidden, flying: document.body.classList.contains("flying"), state: document.getElementById("qState").textContent }));
  check(!early.flying && !early.now, `second: 15 s in the first's room: not started, nothing offered yet (${early.state})`);
  for (const p of [a1, b1]) fs.writeFileSync(path.join(shotDir, `quick-${p.who}.log`), p.logs.join("\n") + "\n");
  await b1.page.waitForFunction(() => !document.getElementById("qNow").hidden, null, { timeout: 60000 }).catch(() => {});
  const offered = await b1.page.evaluate(() => ({ now: !document.getElementById("qNow").hidden, label: document.getElementById("qNow").textContent, state: document.getElementById("qState").textContent }));
  const after = (Date.now() - joinedAt) / 1000;
  check(offered.now && offered.label === "Start alone" && after >= 25, `second: Start alone offered ${after.toFixed(0)} s after joining (${offered.state})`);
  await shot(b1, "stuck-offered.png");
  await b1.page.click("#qNow");
  for (let n = 0; n < 120 && !all(b1, W.frames).length; n++) await sleep(1000);
  await sleep(8000);
  const frames = all(b1, W.frames).slice(-4).reduce((t, l) => t + Number((W.frames.exec(l) || [0, 0])[1]), 0);
  check(frames > 60, `second: flying after Start alone (${frames} frames in its last 4 s of log)`);
  await shot(b1, "stuck-flying.png");
  check(!all(b1, /PAGE ERROR/).length, "second: no page errors");
  for (const p of [a1, b1]) fs.writeFileSync(path.join(shotDir, `quick-${p.who}.log`), p.logs.join("\n") + "\n");
  await browser.close();
  console.log(failed ? `QUICK PAGE FAILED (${failed})` : "QUICK PAGE OK");
  process.exit(failed ? 1 : 0);
}
// SHOTDOWN=one|all (Raptor): the room's rule for a pilot shot down.  Both press Play and fly the first wave; the first (the
// room's lowest seat, whose word counts: its page's "Shot down" menu set to OUT) is blown up 70 s after its game's boot.
// one: the second flies on, told; the first's game makes a new pilot and joins the second's wave again, caught up.
// all: the second is blown up with it.
if (process.env.SHOTDOWN) {
  const rule = process.env.SHOTDOWN;
  const a1 = await openPage("first", "Alpha", false, false, "1:!rapgod=1,70:!rapgod=0,70.5:!rapenergy=0");
  await a1.page.selectOption("#qOut", rule === "all" ? "all" : "one");
  const b1 = await openPage("second", "Bravo", false, false, "1:!rapgod=1");
  await b1.page.selectOption("#qOut", rule === "all" ? "one" : "all");     // (the other word: the lowest seat's counts)
  await a1.page.click("#qPlay");
  await a1.page.waitForFunction(() => /Waiting for other players/.test(document.getElementById("qState").textContent), null, { timeout: 90000 }).catch(() => {});
  await b1.page.click("#qPlay");
  for (let n = 0; n < 150 && !all(a1, /our ship blown up/).length; n++) await sleep(1000);
  check(all(a1, /Raptor: OPEN ROOM .*shot down: (only that pilot out|everybody out)/).some((l) => rule === "all" ? /everybody out/.test(l) : /only that pilot/.test(l)), `first: its word on the rule is ${rule}`);
  check(all(a1, /our ship blown up/).length > 0, `first: blown up (${(all(a1, /our ship blown up/)[0] || "").slice(0, 120)})`);
  await sleep(8000);
  const framesB = () => all(b1, W.frames).slice(-4).reduce((s, l) => s + Number((W.frames.exec(l) || [0, 0])[1]), 0);
  if (rule === "all") {
    check(all(b1, /Alpha was shot down: the wave is over for everybody/).length > 0, "second: told the wave is over for everybody");
    check(all(b1, /our wave is over/).length > 0, "second: its wave over too");
  } else {
    check(all(b1, /Alpha was shot down: the others fly on/).length > 0, "second: told the first was shot down, flying on");
    check(!all(b1, /our wave is over/).length && framesB() > 60, `second: flies on in its wave (${framesB()} frames in 4 s)`);
    const after = () => a1.logs.slice(a1.logs.findIndex((l) => /our ship blown up/.test(l)));
    for (let n = 0; n < 180 && !after().some((l) => /level with the others/.test(l)); n++) await sleep(1000);
    check(after().some((l) => /quick start: pilot ALPHA/.test(l)), "first: a new pilot made after its death");
    check(after().some((l) => /Joining Bravo's wave/.test(l)) && after().some((l) => /level with the others/.test(l)), `first: back in the second's wave, caught up (${(after().find((l) => /behind .*fast-forwarding/.test(l)) || "").slice(0, 80)})`);
    await shot(a1, "out-first.png"); await shot(b1, "out-second.png");
  }
  for (const p of [a1, b1]) check(!all(p, /PAGE ERROR/).length, `${p.who}: no page errors`);
  for (const p of [a1, b1]) fs.writeFileSync(path.join(shotDir, `quick-${p.who}.log`), p.logs.join("\n") + "\n");
  await browser.close();
  console.log(failed ? `QUICK PAGE FAILED (${failed})` : "QUICK PAGE OK");
  process.exit(failed ? 1 : 0);
}
// DOSBOX=1: a game started on the one-game page is /dosbox/'s lobby's too.  The first presses Play and Start now; a
// /dosbox/ page (a plain visit: the game it opens with is its own pick) comes into the lobby, is told of the room in
// its chat, clicks the room's code there, is in the room with Fly offered, flies, and is in the first's wave with it.
// (That page's game started past its menus, env.WCQUICK=1, as the one-game page's is, for the test's sake: a /dosbox/
// pilot flies Raptor's menus.)
if (process.env.DOSBOX) {
  const tag = GAME === "tv" ? "TV" : "RAP";
  const a1 = await openPage("quick", "Alpha", false, false, W.script);
  await a1.page.click("#qPlay");
  await a1.page.waitForFunction(() => !document.getElementById("qNow").hidden, null, { timeout: 90000 }).catch(() => {});
  await a1.page.click("#qNow");
  await a1.page.waitForFunction(() => document.body.classList.contains("flying"), null, { timeout: 60000 }).catch(() => {});
  const code = await a1.page.evaluate(() => (document.getElementById("qState").textContent.match(/room (\S+?)\./) || [])[1] || "");
  check(code.startsWith(tag + "-"), `quick: flying in room ${code}`);
  await sleep(15000);
  // the /dosbox/ page: a plain visit
  const ctx = await browser.newContext({ viewport: { width: 1280, height: 900 } });
  const page = await ctx.newPage();
  const d1 = { page, logs: [], who: "dosbox", callsign: "Delta" };
  page.on("console", (m) => { const t = m.text(); d1.logs.push(t); if (/lobby: (joined|player|asked)|Joining|level with|OPEN ROOM|could not|failed|Aborted/.test(t)) console.log(`${stamp()} [dosbox] ${t.slice(0, 190)}`); });
  page.on("pageerror", (e) => { console.log(`${stamp()} [dosbox] PAGE ERROR: ${e.message}`); d1.logs.push("PAGE ERROR " + e.message); });
  const u = new URL(process.env.DOSBOX_URL || (/\/quick\//.test(pageUrl) ? "../../" : "../dosbox/"), pageUrl);
  u.searchParams.set("server", lobbyUrl);
  u.searchParams.set("env.WCNET_LOG", "2");
  u.searchParams.set("env.WCQUICK", "1");
  if (W.script) { u.searchParams.set("env.WCNET_KEYSCRIPT", W.script); u.searchParams.set("env.WCNET_KEYSCRIPT_FROM", "boot"); }
  if (process.env.HALL) u.searchParams.set("hall", process.env.HALL);
  console.log(`${stamp()} dosbox: ${u}`);
  await page.goto(u.toString());
  await page.evaluate(() => { const c = document.getElementById("callsign"); c.value = "Delta"; c.dispatchEvent(new Event("change")); });
  check(!(await page.evaluate(() => document.body.dataset.quick || "")), "dosbox: the multiplayer page itself (no one-game panel)");
  const link = `#hallLog a.roomcode:text("${code}")`;
  await page.waitForSelector(link, { timeout: 90000 }).catch(() => {});
  const told = await page.$$eval("#hallLog div", (ds) => ds.map((d) => d.textContent));
  const line = told.find((t) => t.includes(code)) || "";
  check(!!line, `dosbox: its lobby chat tells of the room (${line.slice(0, 120) || told.slice(-3).join(" | ").slice(0, 160)})`);
  await page.click(link).catch((e) => console.log(`${stamp()} dosbox: no link to click: ${String(e.message).split("\n")[0]}`));
  await page.waitForFunction(() => !document.getElementById("fly").disabled, null, { timeout: 120000 }).catch(() => {});
  // (who flies: said once that pilot's hello is in, a moment after the join)
  await page.waitForFunction(() => /Alpha is flying/.test(document.getElementById("status").textContent), null, { timeout: 15000 }).catch(() => {});
  const st = await page.$eval("#status", (el) => el.textContent);
  check(!(await page.$eval("#fly", (b) => b.disabled)), `dosbox: in the room, Fly offered (${st.slice(0, 140)})`);
  check(/Alpha/.test(st) && /fly/i.test(st), "dosbox: told who is flying, and to press Fly");
  await page.click("#fly");
  for (let n = 0; n < 150 && !all(d1, W.caught).length; n++) await sleep(1000);
  check(all(d1, W.joined("Alpha")).length > 0 && all(d1, W.caught).length > 0, `dosbox: in the quick page's ${GAME === "tv" ? "level" : "wave"} with it (${(all(d1, W.joined("Alpha"))[0] || "").slice(0, 100)})`);
  await sleep(10000);
  await shot(a1, "dosbox-quick.png"); await shot(d1, "dosbox-dosbox.png");
  const drawnA = GAME === "tv" ? all(a1, W.drawn).length : all(a1, /Raptor: [0-9.]+s: .* run [1-9]/).slice(-5).reduce((s, l) => s + Number((/ships drawn (\d+)/.exec(l) || [0, 0])[1]), 0);
  check(drawnA > (GAME === "tv" ? 0 : 50), `quick: the /dosbox/ pilot's ship seen (${drawnA})`);
  for (const p of [a1, d1]) check(!all(p, /PAGE ERROR/).length, `${p.who}: no page errors`);
  for (const p of [a1, d1]) fs.writeFileSync(path.join(shotDir, `quick-${p.who}.log`), p.logs.join("\n") + "\n");
  await browser.close();
  console.log(failed ? `QUICK PAGE FAILED (${failed})` : "QUICK PAGE OK");
  process.exit(failed ? 1 : 0);
}
// (NEXT=1, Terminal Velocity: the first's level done -- its exit, !tvdone -- 90 s after its boot: both must fly the
// campaign's next level, not the first again)
// (Space, each game's own key script, passes the level's end screen, its stats: Enter does nothing there, and the page's
// keys do not reach a headless page's game)
const NEXT_SPACE = [100, 104, 108, 112, 116, 120].map((t) => `${t}:space`).join(",");
const a = await openPage("first", "Alpha", false, false, process.env.NEXT && GAME === "tv" ? `1:!tvgod=1,90:!tvdone,${NEXT_SPACE}` : "");
// (/dosbox/'s own panels are not shown on a one-game page; its picture is not until the game runs)
const shown = await a.page.evaluate(() => ["top", "deck", "pilotBar", "saves"].filter((id) => document.getElementById(id).offsetParent !== null));
check(shown.length === 0, `first: the multiplayer page's own panels are not shown (${shown.join(", ") || "none"})`);
check(await a.page.$eval("#qMore", (el) => /dosbox\/?$|\/$/.test(el.href) && el.offsetParent !== null), "first: the link to the other games is shown");
await shot(a, "quick-start.png");
if (process.env.HARD && GAME === "tv") await a.page.click("#qHard");
let b;
if (process.env.RACE) {
  // (the second hosts without looking: two lone hosts, as two pilots pressing Play at the same moment can be)
  b = await openPage("second", "Bravo", !!process.env.PHONE, true);
  await Promise.all([a.page.click("#qPlay"), b.page.click("#qPlay")]);
} else {
  await a.page.click("#qPlay");
  await a.page.waitForFunction(() => /Waiting for other players/.test(document.getElementById("qState").textContent), null, { timeout: 90000 }).catch(() => {});
  console.log(`${stamp()} first: ${await state(a)}`);
  check(/Waiting for other players/.test(await state(a)), "first: nobody to join: hosting, waiting for another pilot");
  check(await a.page.$eval("#qNow", (el) => !el.hidden), "first: Start now offered while alone");
  await shot(a, "quick-waiting.png");
  b = await openPage("second", "Bravo", !!process.env.PHONE, false, process.env.NEXT && GAME === "tv" ? `1:!tvgod=1,${NEXT_SPACE}` : "");
  await b.page.click("#qPlay");
}
// both pages' games start by themselves
for (const p of [a, b]) {
  await p.page.waitForFunction(() => document.body.classList.contains("flying"), null, { timeout: 120000 }).catch(() => {});
  check(await p.page.evaluate(() => document.body.classList.contains("flying")), `${p.who}: the game started by itself (${await state(p)})`);
}
const rooms = await Promise.all([a, b].map((p) => p.page.evaluate(() => (document.getElementById("qState").textContent.match(/room (\S+?)\./) || [])[1] || "")));
check(rooms[0] && rooms[0] === rooms[1], `both pages fly in one room (${rooms.join(", ")})`);
if (process.env.RACE) check(all(a, /quick: room .* left for/).length + all(b, /quick: room .* left for/).length > 0, "a lone host moved into the other's room");
const seconds = Number(secondsArg);
for (let t = 15; t <= seconds; t += 15) {
  await sleep(15000);
  for (const p of [a, b]) await shot(p, `quick-${p.who}-${t}.png`);
}
if (GAME === "rap") {
  for (const p of [a, b]) check(all(p, new RegExp(`quick start: pilot ${p.callsign.toUpperCase()}`)).length > 0, `${p.who}: the quick start made pilot ${p.callsign.toUpperCase()}`);
  for (const p of [a, b]) check(all(p, /the wave begins/).length > 0 && all(p, /Joining .*wave|one run, theirs|our own run/).length > 0, `${p.who}: the first wave flown together`);
  const sum = (p, re) => all(p, /Raptor: [0-9.]+s: .* run [1-9]/).reduce((s, l) => s + Number((re.exec(l) || [0, 0])[1]), 0);
  for (const p of [a, b]) check(sum(p, /ships drawn (\d+)/) > 100, `${p.who}: the other's ship drawn (${sum(p, /ships drawn (\d+)/)} frames)`);
}
// NEXT=1 (TV): after the first's level done, both games fly the campaign's second level (index 1), neither the first again
if (process.env.NEXT && GAME === "tv") {
  for (let i = 0; i < 60 && !all(a, /the level done/).length; i++) await sleep(1000);
  console.log(`${stamp()} next: ${all(a, /the level done/).length ? "the first's level done" : "the first's level NOT done"}`);
  for (let i = 0; i < 25; i++) {
    await sleep(2000);
    if ([a, b].every((p) => all(p, /Terminal Velocity: level 1 \(/).length)) break;
  }
  await sleep(5000);
  for (const p of [a, b]) {
    const lv = all(p, /Terminal Velocity: level \d+ \(\S+\) about to be flown/).map((l) => /level (\d+)/.exec(l)[1]);
    check(lv.length >= 2 && lv[lv.length - 1] === "1" && !lv.slice(lv.indexOf("1")).includes("0"),
          `next: ${p.who} flew the second level after the first (levels flown: ${lv.join(", ")})`);
  }
}
// LOW=1 (TV): the first page's Low detail box ticked in flight, then cleared: the game's two settings written each way
// (src/cpu/wcnet_tv.cpp's tv_set_low_detail), the choice kept in the browser
if (process.env.LOW && GAME === "tv") {
  const g = a.page;
  check(await g.evaluate(() => { const x = document.getElementById("qLow"); return !!x && x.offsetParent !== null && !x.checked; }), "low: the Low detail box shown in flight, clear");
  await g.click("#qLow");
  await sleep(3000);
  check(all(a, /low detail: shadows 1, debris 0/).length > 0, `low: ticked, the game's shadows 486 and debris off (${(all(a, /low detail:/).pop() || "nothing said").slice(0, 90)})`);
  await shot(a, "quick-first-low.png");
  await g.click("#qLow");
  await sleep(3000);
  check(all(a, /the page's detail again: shadows 2, debris 1/).length > 0, "low: cleared, the page's shadows Pentium and debris normal again");
  check(await g.evaluate(() => localStorage.getItem("wcTvLowDetail")) === "0", "low: the choice kept in the browser");
}
// HARD=1 (TV): the first page's Hard box ticked before Play (below, where the pages are opened): its game told so, its word
// the room's; the second's not.  (Without HARD: neither game asks for it.)
if (GAME === "tv") {
  const asked = (p) => all(p, /Hard asked: reinforcements as for every pilot/).length > 0;
  check(asked(a) === !!process.env.HARD, `hard: the first game ${process.env.HARD ? "asks" : "does not ask"} for more reinforcements`);
  check(!asked(b), "hard: the second game does not (its box clear)");
  check(await a.page.evaluate(() => { const x = document.getElementById("qHard"); return !!x && x.offsetParent === null; }), "hard: the box not shown in flight");
}
// PHONE=1 (Raptor): the second page's touch controls in the wave: Raptor's buttons, the pad its arrows, Fire its Ctrl
if (process.env.PHONE && GAME === "rap") {
  const g = b.page;
  const shownButtons = await g.evaluate(() => [...document.querySelectorAll("#touchFlight button, #touchFire")].filter((x) => !x.hidden && x.offsetParent !== null).map((x) => x.textContent.trim()));
  check(["Fire", "Special", "Next special", "Mega bomb"].every((n) => shownButtons.includes(n)) && !shownButtons.includes("Auto") && !shownButtons.includes("Nav")
        && !shownButtons.some((n) => /Roll/.test(n)),
        `phone: Raptor's touch buttons (${shownButtons.join(", ")})`);
  const ship = () => {
    const l = all(b, /Raptor: [0-9.]+s: .* run [1-9]/).pop();
    const m = l && /ship at (-?\d+) (-?\d+)/.exec(l);
    return m ? [Number(m[1]), Number(m[2])] : [NaN, NaN];
  };
  const touchAt = (id, type, dx, dy) => g.evaluate(([id, type, dx, dy]) => {
    const el = document.getElementById(id), r = el.getBoundingClientRect();
    el.dispatchEvent(new PointerEvent(type, { pointerId: 7, pointerType: "touch", isPrimary: true, button: 0, buttons: type === "pointerup" ? 0 : 1, bubbles: true, cancelable: true,
      clientX: r.left + r.width / 2 + dx * r.width / 2, clientY: r.top + r.height / 2 + dy * r.height / 2 }));
  }, [id, type, dx, dy]);
  const before = ship();
  await touchAt("touchStick", "pointerdown", -0.9, 0); await sleep(2500); await touchAt("touchStick", "pointerup", -0.9, 0); await sleep(1500);
  const after = ship();
  console.log(`${stamp()} phone: the ship ${before} -> pad left ${after}`);
  check(after[0] < before[0] - 30, "phone: the touch pad to the left flew the ship left");
  const told = () => all(b, /Raptor: [0-9.]+s: .* run [1-9]/).reduce((n, l) => n + Number((/damage told (\d+)/.exec(l) || [0, 0])[1]), 0);
  // (back to the middle, where the wave's enemies come, then Fire held a while)
  await touchAt("touchStick", "pointerdown", 0.9, 0); await sleep(1200); await touchAt("touchStick", "pointerup", 0.9, 0); await sleep(500);
  const was = told();
  await touchAt("touchFire", "pointerdown", 0, 0); await sleep(10000); await touchAt("touchFire", "pointerup", 0, 0); await sleep(1500);
  check(told() > was, `phone: Fire held fired (damage told ${was} -> ${told()})`);
}
if (GAME === "tv") {
  for (const p of [a, b]) check(all(p, new RegExp(`quick start: pilot ${p.callsign}`)).length > 0, `${p.who}: the quick start made pilot ${p.callsign}`);
  for (const p of [a, b]) check(all(p, /Terminal Velocity: [0-9.]+s: \d+ frames, flying, level 0/).length > 5, `${p.who}: flying the first level`);
}
// PHONE=1 (Terminal Velocity): its touch buttons in flight, the pad steering by the arrows
if (process.env.PHONE && GAME === "tv") {
  const g = b.page;
  const shownButtons = await g.evaluate(() => [...document.querySelectorAll("#touchFlight button, #touchFire, #touchInvert")].filter((x) => !x.hidden && x.offsetParent !== null).map((x) => x.textContent.trim()));
  check(["Fire", "Boost", "Speed −", "Speed +", "Weapon", "↺ Roll", "Roll ↻", "Invert"].every((n) => shownButtons.includes(n)) && !shownButtons.includes("Nav") && !shownButtons.includes("View"),
        `phone: Terminal Velocity's touch buttons (${shownButtons.join(", ")})`);
  const heading = () => {
    const l = all(b, /Terminal Velocity: [0-9.]+s: \d+ frames, flying/).pop();
    const m = l && /ang (-?\d+) (-?\d+) (-?\d+)/.exec(l);
    return m ? [Number(m[1]), Number(m[2]), Number(m[3])] : [NaN, NaN, NaN];
  };
  const touchAt = (id, type, dx, dy) => g.evaluate(([id, type, dx, dy]) => {
    const el = document.getElementById(id), r = el.getBoundingClientRect();
    el.dispatchEvent(new PointerEvent(type, { pointerId: 7, pointerType: "touch", isPrimary: true, button: 0, buttons: type === "pointerup" ? 0 : 1, bubbles: true, cancelable: true,
      clientX: r.left + r.width / 2 + dx * r.width / 2, clientY: r.top + r.height / 2 + dy * r.height / 2 }));
  }, [id, type, dx, dy]);
  const before = heading();
  await touchAt("touchStick", "pointerdown", -0.9, 0); await sleep(3000); await touchAt("touchStick", "pointerup", -0.9, 0); await sleep(1500);
  const after = heading();
  console.log(`${stamp()} phone: the ship's angles ${before} -> pad left ${after}`);
  check(before.some((v, i) => Math.abs(v - after[i]) > 2000), "phone: the touch pad turned the ship");
  // the roll buttons (Home, PgUp): held, the ship rolls; the angles over the same time untouched first, so a roll is
  // told from the ship's own drift (wrapped: the angles are 16-bit)
  const moved = (p, q) => Math.max(...p.map((v, i) => { const d = Math.abs(v - q[i]) % 65536; return Math.min(d, 65536 - d); }));
  await sleep(2500); const rest0 = heading(); await sleep(2500); const rest1 = heading();
  for (const id of ["touchRollLeft", "touchRollRight"]) {
    const r0 = heading();
    await touchAt(id, "pointerdown", 0, 0); await sleep(2500); await touchAt(id, "pointerup", 0, 0); await sleep(1500);
    const r1 = heading();
    console.log(`${stamp()} phone: ${id}: ${r0} -> ${r1} (untouched: ${rest0} -> ${rest1})`);
    check(moved(r0, r1) > Math.max(3000, 2 * moved(rest0, rest1)), `phone: holding ${id} rolled the ship`);
  }
  // Invert (the user, "mobile should have a button to invert the virutla stick too"): the pad held up pitches one way,
  // inverted the other (the first angle, the pitch, wrapped)
  const pitchBy = async () => {
    const p0 = heading();
    await touchAt("touchStick", "pointerdown", 0, -0.9); await sleep(1500); await touchAt("touchStick", "pointerup", 0, -0.9); await sleep(1500);
    const d = (heading()[0] - p0[0] + 98304) % 65536 - 32768;
    return d;
  };
  const plain = await pitchBy();
  await g.click("#touchInvert");
  const flipped = await pitchBy();
  const pressed = await g.$eval("#touchInvert", (x) => x.getAttribute("aria-pressed"));
  await g.click("#touchInvert");
  console.log(`${stamp()} phone: the pad held up pitched ${plain}, inverted ${flipped} (aria-pressed ${pressed})`);
  check(pressed === "true" && Math.abs(plain) > 1500 && Math.abs(flipped) > 1500 && Math.sign(plain) !== Math.sign(flipped), "phone: Invert flips the pad's up and down");
}
// PAD=1 (Terminal Velocity): the second page's controller, Wing Commander's mapping until 2026-12-07 (the D-pad's left
// and right nothing, the sticks a mouse the game does not read): each of the D-pad's left and right, the left stick
// both ways and the right stick sideways (the rolls) held, the ship's angles against its own drift
if (process.env.PAD && GAME === "tv") {
  const g = b.page;
  const angles = () => {
    const l = all(b, /Terminal Velocity: [0-9.]+s: \d+ frames, flying/).pop();
    const m = l && /ang (-?\d+) (-?\d+) (-?\d+)/.exec(l);
    return m ? [Number(m[1]), Number(m[2]), Number(m[3])] : [NaN, NaN, NaN];
  };
  const moved = (p, q) => Math.max(...p.map((v, i) => { const d = Math.abs(v - q[i]) % 65536; return Math.min(d, 65536 - d); }));
  const axis = (i, v) => g.evaluate(([i, v]) => { window.__pad.axes[i] = v; }, [i, v]);
  const button = (i, v) => g.evaluate(([i, v]) => { window.__pad.buttons[i] = { pressed: v > 0.1, touched: v > 0, value: v }; }, [i, v]);
  // (the pad becomes the page's when one of its buttons is pressed: X, which is nothing in Terminal Velocity)
  await g.bringToFront(); await g.focus("#canvas").catch(() => {});
  for (let i = 0; i < 2; i++) { await button(2, 1); await sleep(300); await button(2, 0); await sleep(700); }
  check(await g.evaluate(() => document.getElementById("padSelect").value !== "none"), "pad: the page took the controller");
  await sleep(2000); const rest0 = angles(); await sleep(2500); const rest1 = angles();
  const drift = moved(rest0, rest1);
  for (const [what, on, off] of [["the D-pad's left", () => button(14, 1), () => button(14, 0)], ["the D-pad's right", () => button(15, 1), () => button(15, 0)],
                                 ["the left stick left", () => axis(0, -1), () => axis(0, 0)], ["the left stick right", () => axis(0, 1), () => axis(0, 0)],
                                 ["the right stick left (roll)", () => axis(2, -1), () => axis(2, 0)], ["the right stick right (roll)", () => axis(2, 1), () => axis(2, 0)]]) {
    const r0 = angles();
    await on(); await sleep(2500); await off(); await sleep(1500);
    const r1 = angles();
    console.log(`${stamp()} pad: ${what}: ${r0} -> ${r1} (untouched: ${rest0} -> ${rest1})`);
    check(moved(r0, r1) > Math.max(3000, 2 * drift), `pad: ${what} turned the ship`);
  }
}
for (const p of [a, b]) check(!all(p, /PAGE ERROR/).length, `${p.who}: no page errors`);
for (const p of [a, b]) fs.writeFileSync(path.join(shotDir, `quick-${p.who}.log`), p.logs.join("\n") + "\n");
await browser.close();
console.log(failed ? `QUICK PAGE FAILED (${failed})` : "QUICK PAGE OK");
process.exit(failed ? 1 : 0);
