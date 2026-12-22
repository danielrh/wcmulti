// Headless test of Wing Commander Academy in the browser build (docs/academy.md): two Chrome pages meet in a
// lobbylink room (WCA-....), each loads the game from GOG's installer (or a .zip of its folder), and both walk from
// the opening to the simulator's console.
//
//   mission (the default): the host builds a mission (a ship placed at the first nav point) and clicks EXECUTE; the
//     guest clicks GAUNTLET at its own console and must follow the host into the built mission.
//   gauntlet: the host clicks GAUNTLET, the guest EXECUTE, and must follow the host into the Gauntlet.
//   turret: the host picks a Broadsword (PILOT SHIP) and LightSpeed (WINGMAN) and clicks GAUNTLET: the guest is its
//     gunner, starts in the rear turret, and its shots reach the host; no LightSpeed flies.
//   trio: three pages in a room of three, the Gauntlet: a ship made for each guest.
//
// Checked: the page's prepare step (the console starts blank), the guest flies by the host's records, its console's
// choice follows the host's, both reach the cockpit and frames flow on both, and the 640 x 400 picture is on (the box
// shown, ticked by default: level 1).  Driven by scripts/web-wca.sh.
//
//   GAME_FILE=setup_wing_commander_academy_....exe node scripts/web-wca.mjs PAGE_URL LOBBY_URL [mission|gauntlet|turret|trio]
import { createRequire } from "node:module";
import path from "node:path";
import fs from "node:fs";
const [pageUrl, lobbyUrl, what = "mission"] = process.argv.slice(2);
const require = createRequire(path.join(process.env.PLAYWRIGHT_DIR || process.cwd(), "package.json"));
const { chromium } = require("playwright");
const room = "WCA-" + Math.random().toString(36).slice(2, 8).toUpperCase();
const browser = await chromium.launch({ headless: true, executablePath: process.env.CHROME || "/usr/bin/google-chrome",
  args: ["--no-sandbox", "--autoplay-policy=no-user-gesture-required", "--use-fake-device-for-media-stream"] });
const logs = { host: [], wing: [], third: [] };
const trio = what === "trio";
const sleep = (s) => new Promise((r) => setTimeout(r, s * 1000));
const results = [];
const check = (name, ok, detail) => { results.push(ok); console.log(`${ok ? "ok  " : "FAIL"} ${name}: ${JSON.stringify(detail)}`); };
const has = (name, text) => logs[name].some((l) => l.includes(text));
const shotDir = process.env.SHOT_DIR || ".";
const shot = async (page, name) => { const c = await page.$("#canvas"); await c.screenshot({ path: path.join(shotDir, name + ".png") }); };
async function open(name, callsign) {
  const page = await browser.newPage();
  page.on("console", (m) => logs[name].push(m.text()));
  page.on("pageerror", (e) => console.log(`[${name}] PAGE ERROR: ${e.message}`));
  const u = new URL(pageUrl);
  const maker = trio && name === "host";
  for (const [k, v] of Object.entries({ room, server: lobbyUrl, callsign, "env.WCNET_LOG": "2" })) if (k !== "room" || !maker) u.searchParams.set(k, v);
  await page.goto(u.toString());
  if (maker) {
    // (a room of three is made for three: the count is read when the room is made, and a page opened by a room link
    // joins as soon as it loads, so the host types the code instead)
    await page.fill("#seats", "3");
    await page.fill("#room", room);
    await page.click("#join");
  }
  await page.setInputFiles("#gamefile", process.env.GAME_FILE);
  // (the page may be "ready" with another game it has -- the server's copy, a kept one -- before the dropped file is
  // unpacked: the room's program is what says the file is in)
  await page.waitForFunction(() => document.getElementById("program").value === "wca" && /^(ready|error)$/.test(document.getElementById("sourceStatus").dataset.state || ""), null, { timeout: 300000 }).catch(() => {});
  console.log(`[${name}] ` + (await page.$eval("#sourceStatus", (el) => `${el.dataset.state}: ${el.textContent || "plays " + document.getElementById("program").value}`)).slice(0, 200));
  check(`${name}: the file is Wing Commander Academy, the room's game`, (await page.$eval("#program", (el) => el.value)) === "wca", await page.$eval("#program", (el) => el.value));
  await page.waitForFunction(() => !document.getElementById("lobby").hidden && document.getElementById("roster").children.length > 0, null, { timeout: 60000 });
  return page;
}
const flying = (page) => page.evaluate(() => (window.DOSBox ? window.DOSBox._wc_web_in_flight() : -1));
// WCA.EXE dseg:A2F1, a word: 1 while the simulator room (and its console) has the mouse, 0 in the opening and in flight.
const inRoom = (page) => page.evaluate(() => (window.DOSBox ? window.DOSBox._wc_web_ds_byte(0xA2F1) : -1));
const click = async (page, x, y) => {
  await page.evaluate(([x, y]) => { const M = window.DOSBox; M._wc_web_pointer(x, y); setTimeout(() => M._wc_web_mouse_button(0, 1), 500); setTimeout(() => M._wc_web_mouse_button(0, 0), 800); }, [x, y]);
  await sleep(2.2);
};
// From the opening to the console: Esc until the room has the mouse, then the console's hot spot.
async function toConsole(page, name) {
  for (let i = 0; i < 90; i++) {
    if ((await inRoom(page)) === 1) break;
    if (has(name, "Sorry, an error")) return false;
    await page.evaluate(() => window.DOSBox && window.DOSBox._wc_web_tap_escape());
    await sleep(2);
  }
  if ((await inRoom(page)) !== 1) return false;
  await sleep(3);
  await click(page, 0.5, 0.65);
  await sleep(2);
  return true;
}
const GAUNTLET = [0.15, 0.22], EXECUTE = [0.895, 0.925];
async function waitFlight(page, name, seconds) {
  for (let i = 0; i < seconds / 2; i++) {
    if ((await flying(page)) === 1) return true;
    if (has(name, "lost the server") || has(name, "Sorry, an error")) return false;
    await sleep(2);
  }
  return false;
}

const host = await open("host", "HOSTCHEAT");
const wing = await open("wing", "WINGCHEAT");
const third = trio ? await open("third", "THIRDCHEAT") : null;
await wing.waitForFunction(() => /HOSTCHEAT is in the room/.test(document.getElementById("chatLog").textContent), null, { timeout: 30000 });
check("the 640 x 400 boxes are shown for Academy", !(await host.$eval("#wcHiresLabel", (el) => el.hidden)), null);
await host.waitForFunction(() => !document.getElementById("fly").disabled, null, { timeout: 30000 });
await host.click("#fly");               // starts the guest's page too
await sleep(10);
check("the guest's page started with the host's", await wing.evaluate(() => !!window.DOSBox), null);
const [hc, wc, tc] = await Promise.all([toConsole(host, "host"), toConsole(wing, "wing"), third ? toConsole(third, "third") : true]);
check("everybody reached the simulator's console", hc && wc && tc, [hc, wc, tc]);
check("the page's prepare step ran (the console starts blank)", has("host", "the console starts blank") && has("wing", "the console starts blank"), logs.host.filter((l) => l.includes("Academy")).slice(0, 3));
await shot(host, "host-console"); await shot(wing, "wing-console");
if (what === "turret") {
  await click(host, 0.895, 0.215);        // PILOT SHIP
  await click(host, 0.46, 0.195);         // BROADSWORD
  await click(host, 0.675, 0.465);        // SELECT
  await click(host, 0.895, 0.33);         // WINGMAN
  await click(host, 0.41, 0.405);         // LIGHTSPEED
  await click(host, 0.44, 0.485);         // ACCEPT
  await shot(host, "host-built");
  await click(host, ...GAUNTLET);
  await sleep(3);
  await click(wing, ...EXECUTE);
} else if (what === "gauntlet" || trio) {
  await click(host, ...GAUNTLET);
  await sleep(3);
  await click(wing, ...EXECUTE);
  if (third) await click(third, ...GAUNTLET);
} else {
  await click(host, 0.367, 0.667);        // the first ship type (a Sartha)
  await click(host, 0.54, 0.2);           // on the scope, ahead
  await shot(host, "host-built");
  await click(host, ...EXECUTE);
  await sleep(3);
  await click(wing, ...GAUNTLET);
}
const [hf, wf, tf] = await Promise.all([waitFlight(host, "host", 150), waitFlight(wing, "wing", 150), third ? waitFlight(third, "third", 150) : true]);
check("everybody reached the cockpit", hf && wf && tf, [hf, wf, tf]);
await sleep(8);
await shot(host, "host-flight"); await shot(wing, "wing-flight");
const gauntlet = what !== "mission";
const kind = gauntlet ? "the Gauntlet, level 1 wave 1" : "a built mission, nav point 1 of 1";
check(`the host flies ${kind}`, has("host", `Academy: ${kind}`), logs.host.filter((l) => l.includes("Academy:")).slice(-2));
check("the guest flies by the host's records", has("wing", `flying by the host's records: ${kind}`), logs.wing.filter((l) => l.includes("Academy:")).slice(-3));
check("the guest's console choice followed the host's", has("wing", gauntlet ? "our console's choice (our own mission) follows it" : "our console's choice (the Gauntlet) follows it"), null);
check("the host seated the guest", has("host", "sending mission start state"), logs.host.filter((l) => l.includes("takes slot") || l.includes("seat")).slice(-3));
if (gauntlet) check("the guest's Gauntlet begins at the host's level and wave", has("wing", "our Gauntlet begins at the host's level 1 wave 1"), null);
if (what === "turret") {
  check("LightSpeed in a Broadsword is the gunner's seat: no wingman flies", has("host", "LightSpeed chosen in a ship with turrets") && !has("host", "spawn mission ship 10"), null);
  check("the host seats the guest as the gunner", has("host", "(the gunner,"), logs.host.filter((l) => l.includes("mission start state")));
  check("the guest's game knows it is the gunner", has("wing", "(the gunner)"), logs.wing.filter((l) => l.includes("we are player")));
  await wing.evaluate(() => document.fullscreenElement ? document.exitFullscreen() : null);
  await wing.click("#canvas");
  // (WCA.EXE: dseg:9813 is 4 while the player sits in a turret, dseg:C6B0 the turret: 0 the rear one)
  const seat = await wing.evaluate(() => [window.DOSBox._wc_web_ds_byte(0x9813), window.DOSBox._wc_web_ds_byte(0xC6B0)]);
  check("the gunner starts in the rear turret without a key", seat[0] === 4 && seat[1] === 0, seat);
  await shot(wing, "wing-turret");
  await wing.keyboard.down("Space"); await sleep(4);
  await shot(wing, "wing-firing"); await shot(host, "host-firing");
  await wing.keyboard.up("Space");
  check("the gunner's turret shots reach the host", has("host", "the gunner fires a turret"), logs.host.filter((l) => l.includes("gunner fires")).length);
}
if (trio) {
  check("the host made a seat for each guest", logs.host.filter((l) => l.includes("sending mission start state")).length >= 2, logs.host.filter((l) => l.includes("takes slot")));
  check("the third pilot flies by the host's records in a ship of its own", has("third", `flying by the host's records: ${kind}`) && has("third", "we are player"), logs.third.filter((l) => l.includes("we are player")));
  await shot(third, "third-flight");
}
for (const [name, page] of [["host", host], ["wing", wing], ...(third ? [["third", third]] : [])]) {
  const lv = await page.evaluate(() => window.DOSBox._wc_web_wc_hires(-1));
  const canvas = await page.evaluate(() => { const c = document.querySelector("canvas#canvas") || document.querySelector("canvas"); return [c.width, c.height]; });
  check(`${name}: Academy at 640 x 400 (the 2x box's level)`, lv >= 1 && canvas[0] === 640 && canvas[1] === 400, [lv, canvas]);
}
const frames = (name) => logs[name].reduce((m, l) => { const f = /frame (\d+): own health/.exec(l); return f ? Math.max(m, Number(f[1])) : m; }, 0);
const flow = () => frames("host") >= 301 && frames("wing") >= 301 && (!third || frames("third") >= 301);
for (let i = 0; i < 60 && !flow(); i++) await sleep(2);
console.log(`frames: host ${frames("host")}, guest ${frames("wing")}${third ? `, third ${frames("third")}` : ""}`);
check("frames flow on everybody's", flow(), [frames("host"), frames("wing"), third ? frames("third") : null]);
await shot(host, "host-end"); await shot(wing, "wing-end");
for (const [name, page] of [["host", host], ["wing", wing], ...(third ? [["third", third]] : [])]) {
  console.log(`${name} chat log: ` + (await page.$eval("#chatLog", (el) => el.innerText.replace(/\n+/g, " | "))).slice(0, 400));
  fs.writeFileSync(path.join(shotDir, name + ".log"), logs[name].join("\n") + "\n");
}
await browser.close();
console.log(results.every(Boolean) ? "WCA OK" : "WCA FAILED");
process.exit(results.every(Boolean) ? 0 : 1);
