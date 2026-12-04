// Wing Commander IV flown by two browser pages in a room of a lobby server (docs/wc4.md): both pages in one browser
// profile that already keeps the game (scripts/web-wc4.mjs with USER_DATA made it: the movies and TRE files in the
// profile's own file storage), the room's code in each page's address.  Both key scripts go through the opening (Esc
// through the movies, Up and Enter at their choices, 1 to Maniac's first question): the guest's choices are the
// host's.  In the first flight the host fires a missile at one pirate and blows the other up, the guest fires one at
// that other (alive till then: the host's missile may end the first before a later one is fired);
// the host ends the flight (the guest lands), then clicks "Take shuttle to Confed HQ" in the hangar: the guest follows.
// Checked: the guest joined; its scenes' choices the host's; each flies the other as Maniac's ship (positions from
// reports); each one's missile launched on the other's game at the same pirate; the host's kill made on the guest's;
// the guest landed when the host's flight ended; the guest followed the host's click in the hangar.  The profile's
// WC4 saves are forgotten first (KEEP_SAVES=1: kept), so both games start from the opening.  Voice (VOICE=1):
// both pages opt in before Fly, the links up both ways with sound while the games fly.  The canvases every 10 s in
// SHOT_DIR.  Ends "WC4 DUO OK".
// DEATH=1: the death rule instead (the user's: one pilot's death and everybody replays the mission): the guest's ship
// blown up in the first flight (its player's flag); checked: the host's copy of it blown up, the host's own ship too,
// both machines clicked the death screen's Replay the Mission, the mission started again on both and each flies the
// other in Maniac's ship again (Space every 10 s: the objectives screen accepted).
// PICK=1: the room's mission menu instead (the user's: a mission with no saved game, the first two ships picked): the
// host's page picks mission C1, a Hellcat for pilot 1 and a Vindicator for pilot 2 (each presses a key at the mission's
// objectives, as a player does); checked: the guest's page shows the
// host's picks, both games flew C1 from the start, each machine's own ship and its copy of the other pilot's of the
// picked types.
//
//   node scripts/web-wc4duo.mjs PAGE_URL LOBBY_URL ROOM [seconds]
//   env: PLAYWRIGHT_DIR, CHROME, SHOT_DIR, USER_DATA (the profile), HOST_EXTRA, GUEST_EXTRA, PAGE_ENV, VOICE=1
import { createRequire } from "node:module";
import path from "node:path";
import fs from "node:fs";

const [pageUrl, lobbyUrl, room, secondsArg = "330"] = process.argv.slice(2);
const opening = [];
for (let t = 6; t <= 42; t += 3) opening.push(`${t}:esc`, `${t + 1}:up`, `${t + 2}:enter`);
opening.push("50:1");
// (after the flight: the hangar's "Take shuttle" for the host; both through the scenes after it)
const after = (from, to, shift) => {
  const s = [];
  for (let t = from; t <= to; t += 6) s.push(`${t + shift}:esc`, `${t + shift + 2}:up`, `${t + shift + 3}:enter`);
  return s;
};
const sorted = (parts) => parts.filter(Boolean).join(",").split(",").filter(Boolean)
  .sort((a, b) => parseFloat(a) - parseFloat(b)).join(",");
const DEATH = process.env.DEATH === "1";
const PICK = process.env.PICK === "1";
const pickRoute = "6:esc,7:up,8:enter,9:esc,10:up,11:enter,12:esc,13:up,14:enter,15:esc";
const spaces = (shift) => { const s = []; for (let t = 100; t <= 300; t += 10) s.push(`${t + shift}:space`); return s.join(","); };
const hostScript = PICK ? sorted([pickRoute, "45:a,45.2:-a", process.env.HOST_EXTRA || ""]) : DEATH ? sorted([opening.join(","), spaces(0.5), process.env.HOST_EXTRA || ""]) : sorted([opening.join(","), process.env.HOST_EXTRA ||
  "150:!w3launch=genpir1#0,160:!w3kill=genpir2#0,180:!w3status=2,196:!mouse=0.15:0.5,197:!button=0:1,197.2:!button=0:0",
  after(206, 280, 0).join(",")]);
const guestScript = PICK ? sorted([pickRoute, "30:space,40:space,50:space", process.env.GUEST_EXTRA || ""]) : DEATH ? sorted([opening.join(","), spaces(0.7), process.env.GUEST_EXTRA || "140:!w3poke=4bd1f0:1"])
  : sorted([opening.join(","), process.env.GUEST_EXTRA || "153:!w3launch=genpir2#0",
  after(186, 280, 1).join(",")]);
const require = createRequire(path.join(process.env.PLAYWRIGHT_DIR || process.cwd(), "package.json"));
const { chromium } = require("playwright");
const shotDir = process.env.SHOT_DIR || ".";
const context = await chromium.launchPersistentContext(process.env.USER_DATA || "/tmp/wc4web-profile", {
  headless: true, executablePath: process.env.CHROME || "/usr/bin/google-chrome",
  args: ["--no-sandbox", "--autoplay-policy=no-user-gesture-required", "--use-fake-device-for-media-stream", "--use-fake-ui-for-media-stream"],
  viewport: { width: 1280, height: 1100 } });
const VOICE = process.env.VOICE === "1";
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
    if (/WC3:|wc3: (launched|room|a flight|the flight|object .* genpir|@\d's .* missile|our .* missile|pilot \d|missile \d)|wc3 launch|lobby:|could not|Aborted|RuntimeError|W32: (EXCEPTION|UNIMPL)/.test(t)
        && !/WC3 flight/.test(t)) {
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
  u.searchParams.set("env.WCNET_LOG", "1");
  for (const kv of (process.env.PAGE_ENV || "").split(/\s+/).filter(Boolean)) {
    const i = kv.indexOf("=");
    u.searchParams.set("env." + kv.slice(0, i), kv.slice(i + 1));
  }
  await page.goto(u.toString());
  await page.waitForTimeout(3000);
  if (await page.inputValue("#program") !== "wc4") await page.selectOption("#program", "wc4").catch(() => {});
  await page.waitForTimeout(2000);
  check(await page.inputValue("#program") === "wc4", `${who}: Wing Commander IV from this browser's keeping`);
  return { page, logs, who };
}

const host = await openPage("host", hostScript, "HOSTCHEAT");
await host.page.waitForFunction(() => !document.getElementById("lobby").hidden && document.getElementById("roster").children.length > 0, null, { timeout: 60000 })
  .catch(() => console.log(`${stamp()} host: no roster`));
await new Promise((r) => setTimeout(r, 2000));
const guest = await openPage("guest", guestScript, "GUESTCHEAT");
const pages = [host, guest];
for (const p of pages) {
  await p.page.waitForFunction(() => document.getElementById("roster").children.length >= 2, null, { timeout: 60000 }).catch(() => {});
}
// (a kept autosave would start both games at the Duty Roster: the page's saves of WC4 forgotten first, KEEP_SAVES=1 not)
if (process.env.KEEP_SAVES !== "1") {
  const gone = await host.page.evaluate(() => {
    const keys = Object.keys(localStorage).filter((k) => k.startsWith("wcsave:wc4:"));
    for (const k of keys) localStorage.removeItem(k);
    return keys.length;
  });
  console.log(`${stamp()} the profile's WC4 saves forgotten (${gone})`);
}
if (PICK) {
  // (the host's page: mission C1 and the two ships, as a player picks them; the guest's page shows them)
  await host.page.selectOption("#mission", { label: "Mission C1" }).catch((e) => console.log(`${stamp()} no mission C1: ${e.message}`));
  await host.page.waitForTimeout(500);
  await host.page.selectOption("#shipPick1", "HELLCAT").catch((e) => console.log(`${stamp()} no Ship 1: ${e.message}`));
  await host.page.selectOption("#shipPick2", "VINDICAT").catch((e) => console.log(`${stamp()} no Ship 2: ${e.message}`));
  await guest.page.waitForTimeout(4000);
  const seen = await guest.page.evaluate(() => [document.getElementById("mission").selectedOptions[0]?.textContent,
    document.getElementById("shipPick1").value, document.getElementById("shipPick2").value]);
  check(seen[0] === "Mission C1" && seen[1] === "HELLCAT" && seen[2] === "VINDICAT", `guest's page: the host's picks shown (${seen.join(", ")})`);
}
for (const p of pages) {
  await p.page.evaluate(() => { const b = document.getElementById("fullStart"); if (b && b.checked) b.click(); });
  if (VOICE) await p.page.selectOption("#voice", "on").catch((e) => console.log(`${stamp()} [${p.who}] no voice control: ${e.message}`));
}
await host.page.click("#fly");
await new Promise((r) => setTimeout(r, 2000));
if (await guest.page.$eval("#fly", (b) => !b.disabled)) await guest.page.click("#fly");
const seconds = Number(secondsArg);
let voiceSeen = null;
for (let t = 10; t <= seconds; t += 10) {
  await new Promise((r) => setTimeout(r, 10000));
  for (const p of pages) await p.page.locator("#canvas").screenshot({ path: path.join(shotDir, `duo-${p.who}-${t}.png`) }).catch(() => {});
  if (VOICE && !voiceSeen && pages.every((p) => p.logs.some((l) => /wc3: launched/.test(l)))) {
    const seen = [];
    for (const p of pages) {
      const links = await p.page.evaluate(() => window.__wcVoiceLinks()).catch(() => ({}));
      const report = await p.page.evaluate(() => window.__wcVoiceReport()).catch(() => ({ peers: [] }));
      const up = Object.values(links).filter((l) => l.state === "connected").length;
      const sound = report.peers.filter((x) => x.receivedEnergy > 0 && x.playback === "playing").length;
      seen.push({ who: p.who, up, sound });
    }
    voiceSeen = seen;
    console.log(`${stamp()} voice: ${JSON.stringify(seen)}`);
  }
}
const has = (p, re) => p.logs.some((l) => re.test(l));
check(has(host, /WC3: HOST at room/), "host: the room's host");
check(has(host, /GUESTCHEAT joined as pilot 2/), "host: the guest joined");
if (!PICK) check(has(guest, /WC3: choice \d+: the host's/), "guest: its scenes' choices the host's");
const count = (p, re) => p.logs.filter((l) => re.test(l)).length;
if (PICK) {
  check(has(host, /wc3: the mission picked: missc1/) && has(guest, /wc3: the mission picked: missc1/), "both: mission C1 picked");
  // (the wingman: "maniac" or "maniac2", as the opening's choices had the story)
  check(has(host, /PLAYER made a HELLCAT/) && has(host, /maniac\w* made a VINDICAT/), "host: its own ship a Hellcat, the guest's a Vindicator");
  check(has(guest, /PLAYER made a VINDICAT/) && has(guest, /maniac\w* made a HELLCAT/), "guest: its own ship a Vindicator, the host's a Hellcat");
  check(has(host, /wc3: object [0-9a-f]+ c1lexing#0/) && has(guest, /wc3: object [0-9a-f]+ c1lexing#0/), "both: flying C1 (its Lexington)");
  check(has(host, /pilot 2 flies the wingman's ship here \(maniac\w*\)/) && has(guest, /pilot 1 flies the wingman's ship here \(maniac\w*\)/), "both: the other pilot in the wingman's ship");
}
if (DEATH) {
  check(has(guest, /WC3: our ship blown up: told/), "guest: its ship blown up, told");
  check(has(host, /wc3: pilot 2's ship blown up/), "host: the guest's ship blown up there");
  check(has(host, /GUESTCHEAT was shot down: everybody replays the mission/), "host: its own ship blown up too (everybody replays)");
  check(has(host, /WC3: Replay \(clicked\)/) && has(guest, /WC3: Replay \(clicked\)/), "both: the death screen's Replay the Mission clicked");
  check(has(host, /WC3: the mission replayed/) && has(guest, /WC3: the mission replayed/), "both: the mission started again");
  check(count(host, /pilot 2 flies the wingman's ship here \(a1maniac\)/) >= 2 && count(guest, /pilot 1 flies the wingman's ship here \(a1maniac\)/) >= 2,
    "both: flying the replayed mission together (the other pilot in Maniac's ship again)");
}
if (!DEATH && !PICK) {
  check(has(host, /wc3: launched/) && has(guest, /wc3: launched/), "both flew");
  check(has(host, /pilot 2 flies the wingman's ship here \(a1maniac\)/) && has(guest, /pilot 1 flies the wingman's ship here \(a1maniac\)/),
    "both: the other pilot in Maniac's ship");
  check(has(guest, /wc3: @0's \w+ missile launched here at genpir1#0/), "guest: the host's missile launched from its ship there, at the same pirate");
  check(has(host, /wc3: @1's \w+ missile launched here at genpir2#0/), "host: the guest's missile launched from its ship there, at the same pirate");
  check(has(guest, /wc3: genpir2#0 blown up \((the host's|its owner's)\)/), "guest: the pirate the host blew up blown up there");
  check(has(guest, /flight is over: landing|landed: landing with the host/), "guest: landed when the host's flight ended");
  check(has(guest, /WC3: following the host: gump \d+'s code \(index \d+\) in room -12/), "guest: followed the host's click in the hangar");
}
const flights = (p) => p.logs.filter((l) => /WC3 flight:/.test(l));
check(flights(host).length > 3 && flights(guest).length > 3, `both: each other's ship flown from reports (${flights(host).length} / ${flights(guest).length} lines)`);
check(!pages.some((p) => has(p, /W32: (UNIMPLEMENTED|EXCEPTION)/)), "nothing missing, no exception");
if (VOICE) {
  check(!!voiceSeen && voiceSeen.every((v) => v.up >= 1 && v.sound >= 1), `voice: the links up with sound coming in while the games fly (${JSON.stringify(voiceSeen)})`);
}
for (const p of pages) {
  console.log(`${stamp()} [${p.who}] ${flights(p).slice(-2).map((l) => l.replace(/^.*WC3 flight: /, "")).join(" || ")}`);
  fs.writeFileSync(path.join(shotDir, `duo-${p.who}.log`), p.logs.join("\n") + "\n");
}
await context.close();
console.log(failed ? `WC4 DUO FAILED (${failed})` : "WC4 DUO OK");
process.exit(failed ? 1 : 0);
