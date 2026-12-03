// Wing Commander III flown by two browser pages in a room of a lobby server (docs/wc3.md): both pages in one browser
// profile that already keeps the game (scripts/web-wc3.mjs with USER_DATA made it: the disc image in the profile's
// own file storage), the room's code in each page's address.  The host's key script flies the route from boot (the
// intro skipped, Flight Control, the briefing, Hobbes, the flight deck, the launch); the guest's skips the intro and
// its briefing and is led by the host.  Checked: the guest joined, the guest followed the host into the briefing, the
// wingman's choice and the flight deck, launched when the host did, each flies the other as its wingman (positions
// from reports).  The canvases every 10 s in SHOT_DIR.  Ends "WC3 DUO OK".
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
  args: ["--no-sandbox", "--autoplay-policy=no-user-gesture-required"], viewport: { width: 1280, height: 1100 } });
const t0 = Date.now();
const stamp = () => ((Date.now() - t0) / 1000).toFixed(1);
let failed = 0;
const check = (ok, what) => { console.log(`${stamp()} ${ok ? "OK  " : "FAIL"} ${what}`); if (!ok) failed++; };

async function openPage(who, script, callsign) {
  const page = await context.newPage();
  const logs = [];
  page.on("console", (m) => {
    const t = m.text();
    logs.push(t);
    if (/WC3:|wc3: (launched|room|a flight|the flight|object .* Darket|the other pilot's .* missile|hardpoint)|wc3 launch|lobby:|could not|Aborted|RuntimeError/.test(t) && !/WC3 flight/.test(t)) {
      console.log(`${stamp()} [${who}] ${t.slice(0, 190)}`);
    }
  });
  page.on("pageerror", (e) => console.log(`${stamp()} [${who}] PAGE ERROR: ${e.message}`));
  page.on("crash", () => console.log(`${stamp()} [${who}] PAGE CRASHED`));
  const u = new URL(pageUrl);
  u.searchParams.set("room", room);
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
  return { page, logs, who };
}

const host = await openPage("host", hostScript, "HOSTCHEAT");
await host.page.waitForFunction(() => !document.getElementById("lobby").hidden && document.getElementById("roster").children.length > 0, null, { timeout: 60000 })
  .catch(() => console.log(`${stamp()} host: no roster`));
await new Promise((r) => setTimeout(r, 2000));
const guest = await openPage("guest", guestScript, "GUESTCHEAT");
await guest.page.waitForFunction(() => document.getElementById("roster").children.length > 1, null, { timeout: 60000 }).catch(() => {});
await host.page.waitForFunction(() => document.getElementById("roster").children.length > 1, null, { timeout: 60000 }).catch(() => {});
for (const p of [host, guest]) {
  await p.page.evaluate(() => { const b = document.getElementById("fullStart"); if (b && b.checked) b.click(); });
}
await host.page.click("#fly");
await new Promise((r) => setTimeout(r, 2000));
if (await guest.page.$eval("#fly", (b) => !b.disabled)) await guest.page.click("#fly");
const seconds = Number(secondsArg);
for (let t = 10; t <= seconds; t += 10) {
  await new Promise((r) => setTimeout(r, 10000));
  for (const p of [host, guest]) await p.page.locator("#canvas").screenshot({ path: path.join(shotDir, `duo-${p.who}-${t}.png`) }).catch(() => {});
}
const has = (p, re) => p.logs.some((l) => re.test(l));
check(has(host, /WC3: HOST at room/), "host: the room's host");
check(has(host, /GUESTCHEAT joined as pilot 2/), "host: the guest joined");
check(has(guest, /WC3: following the host: gump 4's code/), "guest: followed the host into the briefing");
check(has(guest, /WC3: following the host: gump 5's code/), "guest: took the wingman the host chose");
check(has(guest, /WC3: following the host: gump 19's code/), "guest: followed the host to the flight deck");
check(has(host, /wc3: launched/) && has(guest, /wc3: launched/), "both launched");
check(has(guest, /HOSTCHEAT launched: launching/), "guest: launched when the host did");
check(has(guest, /WC3: our autopilot \(2 of the host's 2\)/), "guest: made the host's autopilot (the launch and nav 1)");
check(has(guest, /wc3: object [0-9a-f]+ Darket#1/) && has(host, /wc3: object [0-9a-f]+ Darket#1/), "both: the same two Darkets at nav 1");
check(has(guest, /WC3: HOSTCHEAT: Form on me/), "guest: the host's line on its screen (the comms prompt's channel)");
check(has(guest, /wc3: our IRMISS missile at Darket#1: told|wc3 launch IRMISS at Darket#1 \(there\)/) && has(host, /wc3: the other pilot's IRMISS missile launched here at Darket#1/),
  "host: the guest's missile launched from its ship there, at the same Darket (an IRMISS: the hardpoint given them)");
check(has(guest, /wc3: the flight ended as landed/), "guest: landed when the host did");
const flights = (p) => p.logs.filter((l) => /WC3 flight:/.test(l));
check(flights(host).length > 3 && flights(guest).length > 3, `both: each other's ship flown from reports (${flights(host).length} / ${flights(guest).length} lines)`);
for (const p of [host, guest]) {
  console.log(`${stamp()} [${p.who}] ${flights(p).slice(-2).map((l) => l.replace(/^.*WC3 flight: /, "")).join(" || ")}`);
  fs.writeFileSync(path.join(shotDir, `duo-${p.who}.log`), p.logs.join("\n") + "\n");
}
await context.close();
console.log(failed ? `WC3 DUO FAILED (${failed})` : "WC3 DUO OK");
process.exit(failed ? 1 : 0);
