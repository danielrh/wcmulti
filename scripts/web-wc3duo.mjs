// Wing Commander III flown by two browser pages in a room of a lobby server (docs/wc3.md): both pages in one browser
// profile that already keeps the game (scripts/web-wc3.mjs with USER_DATA made it: the disc image in the profile's
// own file storage), the room's code in each page's address.  The host's key script flies the route from boot (the
// intro skipped, Flight Control, the briefing, Hobbes, the flight deck, the launch); the guest's skips the intro and
// its briefing and is led by the host.  Checked: the guest joined, the guest followed the host into the briefing, the
// wingman's choice and the flight deck, launched when the host did, each flies the other as its wingman (positions
// from reports).  Voice (VOICE=0: not): both pages opt in before Fly (Chrome's fake microphone) and, the games
// flying, the voice links are up both ways with sound coming in.  PAGES=3: a third pilot too (a ship made for it on
// each of the others' games, docs/wc3.md 5.6).  The canvases every 10 s in SHOT_DIR.  Ends "WC3 DUO OK".
//
//   node scripts/web-wc3duo.mjs PAGE_URL LOBBY_URL ROOM [seconds]
//   env: PLAYWRIGHT_DIR, CHROME, SHOT_DIR, USER_DATA (the profile), HOST_EXTRA, GUEST_EXTRA, PAGE_ENV
import { createRequire } from "node:module";
import path from "node:path";
import fs from "node:fs";

const [pageUrl, lobbyUrl, room, secondsArg = "290"] = process.argv.slice(2);
const route = "6:esc,10:esc,15:!mouse=0.5:0.9,16:!button=0:1,16.2:!button=0:0,27:!mouse=0.12:0.45,27.5:!button=0:1,"
  + "27.7:!button=0:0,32:esc,34:esc,37:!mouse=0.12:0.46,37.5:!button=0:1,37.7:!button=0:0,52:!mouse=0.96:0.5,"
  + "52.5:!button=0:1,52.7:!button=0:0,92:a";
const hostScript = [route, process.env.HOST_EXTRA || "115:a,130:!say=Form_on_me,200:!w3status=2"].filter(Boolean).join(",");
const guestScript = ["6:esc,10:esc,44:esc,46:esc", process.env.GUEST_EXTRA || "170:!w3near=Darket#1:20000,172:!w3launch=Darket#1,180:!w3launch=Darket#1"].filter(Boolean).join(",");
const require = createRequire(path.join(process.env.PLAYWRIGHT_DIR || process.cwd(), "package.json"));
const { chromium } = require("playwright");
const shotDir = process.env.SHOT_DIR || ".";
const context = await chromium.launchPersistentContext(process.env.USER_DATA || "/tmp/wc3web-profile", {
  headless: true, executablePath: process.env.CHROME || "/usr/bin/google-chrome",
  args: ["--no-sandbox", "--autoplay-policy=no-user-gesture-required", "--use-fake-device-for-media-stream", "--use-fake-ui-for-media-stream"],
  viewport: { width: 1280, height: 1100 } });
const VOICE = process.env.VOICE !== "0";
const PAGES = Number(process.env.PAGES || "2");
const t0 = Date.now();
const stamp = () => ((Date.now() - t0) / 1000).toFixed(1);
let failed = 0;
const check = (ok, what) => { console.log(`${stamp()} ${ok ? "OK  " : "FAIL"} ${what}`); if (!ok) failed++; };

async function openPage(who, script, callsign, makeRoom = 0) {
  const page = await context.newPage();
  const logs = [];
  page.on("console", (m) => {
    const t = m.text();
    logs.push(t);
    if (/WC3:|wc3: (launched|room|a flight|the flight|object .* Darket|@\d's .* missile|our .* missile|hardpoint|pilot \d|missile \d)|wc3 launch|lobby:|could not|Aborted|RuntimeError/.test(t) && !/WC3 flight/.test(t)) {
      console.log(`${stamp()} [${who}] ${t.slice(0, 190)}`);
    }
  });
  page.on("pageerror", (e) => console.log(`${stamp()} [${who}] PAGE ERROR: ${e.message}`));
  page.on("crash", () => console.log(`${stamp()} [${who}] PAGE CRASHED`));
  const u = new URL(pageUrl);
  if (!makeRoom) u.searchParams.set("room", room);
  u.searchParams.set("server", lobbyUrl);
  u.searchParams.set("callsign", callsign);
  u.searchParams.set("env.WCNET_KEYSCRIPT", script);
  u.searchParams.set("env.WCNET_KEYSCRIPT_FROM", "boot");
  u.searchParams.set("env.WCNET_LOG", "2");
  for (const kv of (process.env.PAGE_ENV || "").split(/\s+/).filter(Boolean)) {
    const i = kv.indexOf("=");
    u.searchParams.set("env." + kv.slice(0, i), kv.slice(i + 1));
  }
  await page.goto(u.toString());
  await page.waitForTimeout(3000);
  if (await page.inputValue("#program") !== "wc3") await page.selectOption("#program", "wc3").catch(() => {});
  await page.waitForTimeout(2000);
  check(await page.inputValue("#program") === "wc3", `${who}: Wing Commander III from this browser's keeping`);
  if (makeRoom) {
    // (a room of more than two: made by the host's page, its Players box)
    await page.fill("#room", room);
    await page.fill("#seats", String(makeRoom));
    await page.dispatchEvent("#seats", "change");
    await page.click("#join");
  }
  return { page, logs, who };
}

const host = await openPage("host", hostScript, "HOSTCHEAT", PAGES > 2 ? PAGES : 0);
await host.page.waitForFunction(() => !document.getElementById("lobby").hidden && document.getElementById("roster").children.length > 0, null, { timeout: 60000 })
  .catch(() => console.log(`${stamp()} host: no roster`));
await new Promise((r) => setTimeout(r, 2000));
const guest = await openPage("guest", guestScript, "GUESTCHEAT");
const third = PAGES >= 3 ? await openPage("third", ["6:esc,10:esc,44:esc,46:esc", process.env.THIRD_EXTRA || ""].filter(Boolean).join(","), "THIRDCHEAT") : null;
const pages = [host, guest, third].filter(Boolean);
for (const p of pages) {
  await p.page.waitForFunction((n) => document.getElementById("roster").children.length >= n, PAGES, { timeout: 60000 }).catch(() => {});
}
for (const p of pages) {
  await p.page.evaluate(() => { const b = document.getElementById("fullStart"); if (b && b.checked) b.click(); });
  if (VOICE) await p.page.selectOption("#voice", "on").catch((e) => console.log(`${stamp()} [${p.who}] no voice control: ${e.message}`));
}
await host.page.click("#fly");
await new Promise((r) => setTimeout(r, 2000));
for (const p of pages.slice(1)) if (await p.page.$eval("#fly", (b) => !b.disabled)) await p.page.click("#fly");
const seconds = Number(secondsArg);
let voiceSeen = null;
for (let t = 10; t <= seconds; t += 10) {
  await new Promise((r) => setTimeout(r, 10000));
  for (const p of pages) await p.page.locator("#canvas").screenshot({ path: path.join(shotDir, `duo-${p.who}-${t}.png`) }).catch(() => {});
  // (the voice, once both games fly: the links up both ways, sound coming in)
  if (VOICE && !voiceSeen && t >= 150) {
    const seen = [];
    for (const p of pages) {
      const links = await p.page.evaluate(() => window.__wcVoiceLinks()).catch(() => ({}));
      const report = await p.page.evaluate(() => window.__wcVoiceReport()).catch(() => ({ peers: [] }));
      const up = Object.values(links).filter((l) => l.state === "connected").length;
      const sound = report.peers.filter((x) => x.receivedEnergy > 0 && x.playback === "playing").length;
      const flying = p.logs.some((l) => /wc3: launched/.test(l));
      seen.push({ who: p.who, up, sound, flying });
    }
    voiceSeen = seen;
    console.log(`${stamp()} voice: ${JSON.stringify(seen)}`);
  }
}
const has = (p, re) => p.logs.some((l) => re.test(l));
check(has(host, /WC3: HOST at room/), "host: the room's host");
check(has(host, /GUESTCHEAT joined as pilot \d/), "host: the guest joined");
check(has(guest, /WC3: following the host: gump 4's code/), "guest: followed the host into the briefing");
check(has(guest, /WC3: following the host: gump 5's code/), "guest: took the wingman the host chose");
check(has(guest, /WC3: following the host: gump 19's code/), "guest: followed the host to the flight deck");
check(has(host, /wc3: launched/) && has(guest, /wc3: launched/), "both launched");
check(has(guest, /HOSTCHEAT launched: launching/), "guest: launched when the host did");
check(has(guest, /WC3: our autopilot \(2 of the host's 2\)/), "guest: made the host's autopilot (the launch and nav 1)");
check(has(guest, /wc3: object [0-9a-f]+ Darket#1/) && has(host, /wc3: object [0-9a-f]+ Darket#1/), "both: the same two Darkets at nav 1");
check(has(guest, /WC3: HOSTCHEAT: Form on me/), "guest: the host's line on its screen (the comms prompt's channel)");
check(has(guest, /wc3: our IRMISS missile at Darket#1: told/) && has(host, /wc3: @\d's IRMISS missile launched here at Darket#1/),
  "host: the guest's missile launched from its ship there, at the same Darket (an IRMISS: the hardpoint given them)");
check(has(guest, /wc3: the flight ended as landed/), "guest: landed when the host did");
const flights = (p) => p.logs.filter((l) => /WC3 flight:/.test(l));
check(flights(host).length > 3 && flights(guest).length > 3, `both: each other's ship flown from reports (${flights(host).length} / ${flights(guest).length} lines)`);
if (VOICE) {
  check(!!voiceSeen && voiceSeen.every((v) => v.up >= PAGES - 1 && v.sound >= PAGES - 1 && v.flying),
    `voice: every page's links up with sound coming in while the games fly (${JSON.stringify(voiceSeen)})`);
}
if (third) {
  // (the guests' seats are whichever page joined first: 2 and 3 either way)
  const seatOf = (re) => { const l = host.logs.find((x) => re.test(x)); return l ? Number(/pilot (\d)/.exec(l)[1]) : 0; };
  const guestSeat = seatOf(/GUESTCHEAT joined as pilot \d/), thirdSeat = seatOf(/THIRDCHEAT joined as pilot \d/);
  check(thirdSeat >= 2 && guestSeat >= 2 && thirdSeat !== guestSeat, `host: the third pilot joined (pilot ${thirdSeat}; the guest pilot ${guestSeat})`);
  check(has(third, /wc3: launched/), "third: launched");
  const made = (p, n) => has(p, new RegExp(`wc3: pilot ${n}'s ship made here`));
  const wing = (p, n) => has(p, new RegExp(`wc3: pilot ${n} flies the wingman's ship here`));
  // (the first other pilot by seat flies the wingman's ship; the other one gets a ship made)
  check(made(host, 3) && wing(host, 2), "host: the guest of seat 2 in the wingman's ship, a ship made for seat 3");
  check(made(guest, guestSeat === 2 ? 3 : 2) && wing(guest, 1) && made(third, thirdSeat === 2 ? 3 : 2) && wing(third, 1),
    "guests: the host in the wingman's ship, a ship made for the other guest");
}
for (const p of pages) {
  console.log(`${stamp()} [${p.who}] ${flights(p).slice(-2).map((l) => l.replace(/^.*WC3 flight: /, "")).join(" || ")}`);
  fs.writeFileSync(path.join(shotDir, `duo-${p.who}.log`), p.logs.join("\n") + "\n");
}
await context.close();
console.log(failed ? `WC3 DUO FAILED (${failed})` : "WC3 DUO OK");
process.exit(failed ? 1 : 0);
