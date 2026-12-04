// Privateer's crew soaked in three browser pages (PRIVTESTRIG.md; scripts/web-priv-crewsoak.sh serves the page and a
// local lobby): the crash players meet after jumps, hunted (the user, 2026-12-03: "a harness that launches the game
// with 2 other browsers and runs privateer in crewed mode.  The host should launch and fly inside a jump point then stop
// and hit j and then wait for 0 to 90 seconds randomly and then hit j again ... for a total of 6 jumps.  In the
// meanwhile each turret should spin until they find a target and aim at the target to try to hit ... friend or foe.
// Once 6 jumps have happened the rig should start over and repeat again").
//
// A cycle: the pilot's page keeps the saved game (SAVE, a ship with two turrets), picks "Privateer - one ship, crewed",
// makes a room of 3 and flies: its key script loads the save, launches, picks the nav point (the map's button NAV),
// and hands over to the emulator's !privsoakpilot (the autopilot to the jump area -- the afterburner away from ships
// that keep it from flying, the cycle given up if that fails -- in, stopped, J; a random wait; J again ... JUMPS jumps).
// The gunners' pages join by the room's code, register new pilots, launch (held at the pad until the pilot flies) and
// run !privsoakgunner (the turret spun until a ship comes into its sight, held on it, fired at once the ship is in the
// jump area).  Each page's console, a canvas sample every 5 s and the end are written to OUT/cycle-NNN/.
//
// A cycle ends: "ok" (all the jumps made), "aborted" (ships kept the autopilot from flying), "died" (the pilot's ship
// destroyed), or a FINDING: the game's error ("reports error", 0404 ...), "Reboot requested", the program ending, the
// emulator stopping, a page error or crash, a black canvas (BLACK_S seconds), a picture frozen (FROZEN_S), a gunner
// landed while the pilot flies, a gunner not following a jump (FOLLOW_S), the pilot stuck at a jump, a cycle past
// CYCLE_MIN minutes.  A finding keeps the pages' pictures and the page's log box; STOP=1 (default) ends the soak there.
//
//   PLAYWRIGHT_DIR=... OUT=... SAVE=<file.SAV> node web-priv-crewsoak.mjs PAGE_URL LOBBY_URL INSTALLER
import { createRequire } from "node:module";
import path from "node:path";
import fs from "node:fs";

const [pageUrl, lobbyUrl, installer] = process.argv.slice(2);
const require = createRequire(path.join(process.env.PLAYWRIGHT_DIR || process.cwd(), "package.json"));
const { chromium } = require("playwright");
const env = (k, d) => (process.env[k] === undefined || process.env[k] === "" ? d : process.env[k]);
const OUT = env("OUT", "/tmp/web-priv-crewsoak");
const SAVE = env("SAVE", "");
const save = fs.readFileSync(SAVE);
const saveName = path.basename(SAVE).toUpperCase();
const PAD = env("PAD", "0.60:0.72").split(":").map(Number);          // the pad's ship on the save's base
const NAV = Number(env("NAV", "1"));                                  // the nav map's button (0-9) picked before A
const JUMPS = Number(env("JUMPS", "6"));
const MAXWAIT = Number(env("MAXWAIT", "90"));
const TOUGH = env("TOUGH", "1") !== "0";
const FUEL = env("FUEL", "0") !== "0";                                // the jump drive kept from empty: JUMPS past 6 a cycle
const MINWAIT = Number(env("MINWAIT", "0"));
const CYCLES = Number(env("CYCLES", "0"));                            // 0: until HOURS
const HOURS = Number(env("HOURS", "8"));
const STOP = env("STOP", "1") !== "0";
const GUNNERS = Number(env("GUNNERS", "2"));
const LAG = env("LAG", "");                                           // "a-b": each cycle's one-way delay (ms), at random
const JITTER = env("JITTER", "");
const DROP = env("DROP", "");
const THROTTLE = env("THROTTLE", "");                                 // "<rate>" or "<rate>:pilot|gunners|all" (CPU slowed)
const BLACK_S = Number(env("BLACK_S", "25"));
const FROZEN_S = Number(env("FROZEN_S", "150"));
const FOLLOW_S = Number(env("FOLLOW_S", "60"));
const CYCLE_MIN = Number(env("CYCLE_MIN", "30"));
const SEED0 = Number(env("SEED", String(Date.now() % 100000)));
const EXTRA_ENV = env("PAGE_ENV", "");                                // "K=V,K=V": more of the emulator's environment
fs.mkdirSync(OUT, { recursive: true });
fs.writeFileSync(path.join(OUT, "node.pid"), String(process.pid));     // (scripts/web-priv-crewsoak-stop.sh: TERM here first)

const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const t0 = Date.now();
const clock = () => ((Date.now() - t0) / 1000).toFixed(0).padStart(6);
const say = (s) => console.log(`${clock()} ${s}`);
let rng = SEED0 >>> 0 || 1;
const rand = () => { rng = (Math.imul(rng, 1103515245) + 12345) >>> 0; return (rng >>> 8) / 16777216; };
const pickRange = (spec) => {
  if (!spec) return "";
  const [a, b] = spec.split("-").map(Number);
  return String(Math.round(b === undefined || isNaN(b) ? a : a + (b - a) * rand()));
};
const summary = path.join(OUT, "summary.tsv");
const BUILD = env("BUILD", "");
const runStarted = new Date();
const done = [];            // the cycles so far, for REPORT.md
let nowStatus = "starting";
const md = (x) => String(x).replace(/\|/g, "\\|").replace(/\n/g, " ");
// REPORT.md in OUT, rewritten after every cycle and once a minute during one (a run that ends without us still leaves it
// whole); and, when OUT sits in a folder called reports, that folder's README.md: every run's report and its tally
function writeReport(state) {
  try {
    const tally = {};
    let jumps = 0;
    for (const c of done) { tally[c.result] = (tally[c.result] || 0) + 1; jumps += c.jumps; }
    const hrs = ((Date.now() - t0) / 3600000).toFixed(2);
    const L = [];
    L.push(`# Privateer crew soak: ${runStarted.toISOString().slice(0, 16).replace("T", " ")} UTC`);
    L.push("");
    L.push(`**State:** ${state} (${hrs} of ${HOURS} hours; updated ${new Date().toISOString().slice(0, 19).replace("T", " ")} UTC)`);
    L.push("");
    L.push(`**Tally:** ${done.length} cycles, ${jumps} jumps; ${Object.entries(tally).map(([k, v]) => `${k} ${v}`).join(", ") || "none yet"}`);
    L.push("");
    L.push(`**Settings:** ${JUMPS} jumps a cycle${FUEL ? " (the jump drive kept from empty)" : ""}, waits ${MINWAIT}-${MAXWAIT} s, armour kept ${TOUGH ? "on" : "off"}, ${GUNNERS} gunners; link: lag ${LAG || "0"} ms, jitter ${JITTER || "0"} ms, drop ${DROP || "0"}%; CPU slowed: ${THROTTLE || "no"}; save ${saveName}; page ${pageUrl}${BUILD ? `; build ${BUILD}` : ""}`);
    L.push("");
    L.push("What the results mean: PRIVTESTRIG.md in the repository (ok: all jumps made; ended: the run's time was up during the cycle; aborted: ships kept the autopilot or J from working, not a bug; died: the pilot's ship destroyed; FINDING: worth a look -- its folder has the three pages' logs and pictures).");
    L.push("");
    const finds = done.filter((c) => c.result === "FINDING");
    L.push(`## Findings (${finds.length})`);
    L.push("");
    if (!finds.length) L.push("None yet.");
    for (const c of finds) {
      L.push(`- **Cycle ${c.n}** (${c.started.slice(11, 16)} UTC, ${c.jumps} jumps, lag ${c.lag || 0} ms, jitter ${c.jitter || 0} ms): ${md(c.note)}`);
      L.push(`  - folder: [${c.dir}](${c.dir}/) -- pictures ${["PILOT", ...names.slice(1)].map((n) => `[${n}](${c.dir}/finding-${n}.png)`).join(" ")}, logs ${names.map((n) => `[${n}](${c.dir}/${n}.log)`).join(" ")}`);
      for (const x of c.extra || []) L.push(`  - ${md(x)}`);
    }
    L.push("");
    L.push("## Cycles");
    L.push("");
    L.push("| # | started (UTC) | result | jumps | minutes | lag ms | jitter ms | gunners' volleys | note |");
    L.push("|---|---|---|---|---|---|---|---|---|");
    for (const c of done) {
      L.push(`| [${c.n}](${c.dir}/) | ${c.started.slice(11, 16)} | ${c.result} | ${c.jumps} | ${c.minutes} | ${c.lag || 0} | ${c.jitter || 0} | ${c.volleys} | ${md(c.note).slice(0, 160)} |`);
    }
    L.push("");
    fs.writeFileSync(path.join(OUT, "REPORT.md.tmp"), L.join("\n"));
    fs.renameSync(path.join(OUT, "REPORT.md.tmp"), path.join(OUT, "REPORT.md"));
    const parent = path.dirname(path.resolve(OUT));
    if (path.basename(parent) === "reports") {
      const I = ["# Soak reports", "", "Each folder is one run of scripts/web-priv-crewsoak.sh (PRIVTESTRIG.md); its REPORT.md has the findings and every cycle.", ""];
      for (const d of fs.readdirSync(parent).sort()) {
        const r = path.join(parent, d, "REPORT.md");
        if (!fs.existsSync(r)) continue;
        const text = fs.readFileSync(r, "utf8");
        const st = (/\*\*State:\*\* (.*)/.exec(text) || [])[1] || "";
        const ta = (/\*\*Tally:\*\* (.*)/.exec(text) || [])[1] || "";
        I.push(`- [${d}](${d}/REPORT.md): ${ta} -- ${st}`);
      }
      fs.writeFileSync(path.join(parent, "README.md"), I.join("\n") + "\n");
    }
  } catch (e) {
    console.log(`(the report could not be written: ${e.message})`);
  }
}
if (!fs.existsSync(summary)) fs.writeFileSync(summary, "cycle\tstarted\tresult\tjumps\tminutes\tseed\tlag\tjitter\tdrop\tnote\n");

// One context a player for the whole soak: the game's files unpacked once stay in its storage; the browser started
// again (and the contexts with it) if it goes away
const names = ["PILOT", ...Array.from({ length: GUNNERS }, (_, i) => `GUNNER${i + 1}`)];
let browser = null, browserGone = true;
const contexts = {};
let unpacked = {};
async function ensureBrowser() {
  if (browser && !browserGone) return;
  if (browser) { say("the browser went away: started again"); try { await browser.close(); } catch (e) { /* gone */ } }
  browser = await chromium.launch({ headless: true, executablePath: process.env.CHROME || "/usr/bin/google-chrome",
    args: ["--no-sandbox", "--autoplay-policy=no-user-gesture-required", "--disable-background-timer-throttling",
           "--disable-renderer-backgrounding", "--disable-backgrounding-occluded-windows",
           // (a page from the site talking to the local lobby: a public page to a private address)
           "--disable-features=BlockInsecurePrivateNetworkRequests,PrivateNetworkAccessSendPreflights,LocalNetworkAccessChecks"] });
  browserGone = false;
  browser.on("disconnected", () => { browserGone = true; });
  for (const n of names) contexts[n] = await browser.newContext({ viewport: { width: 1280, height: 1000 } });
  unpacked = {};
}

// the key scripts (the emulator's clock from the program's start)
const PILOT_LOAD = "4:esc,7:!mouse=0.38:0.94,7.5:!button=0:1,7.8:!button=0:0,10:!mouse=0.31:0.405,10.5:!button=0:1,10.8:!button=0:0,"
  + "12:!mouse=0.31:0.345,12.5:!button=0:1,12.8:!button=0:0,15:!mouse=0.85:0.345,15.5:!button=0:1,15.8:!button=0:0";
const navX = (0.067 + 0.0488 * NAV).toFixed(3);
const pilotScript = (seed) => `${PILOT_LOAD},50:!mouse=${PAD[0]}:${PAD[1]},50.5:!button=0:1,50.8:!button=0:0,`
  + `59:n,61.5:!mouse=${navX}:0.94,62:!button=0:1,62.3:!button=0:0,63.5:esc,`
  + `65:!privsoakpilot=${JUMPS}:${MAXWAIT}:${seed}${TOUGH ? ":tough" : ""}${FUEL ? ":fuel" : ""}${MINWAIT ? `:min=${MINWAIT}` : ""}`;
const gunnerScript = "4:esc,8:!mouse=0.14:0.94,8.3:!button=0:1,8.6:!button=0:0,10:j,10.3:o,10.6:e,11:enter,11.5:a,11.8:c,12.1:e,12.5:enter,"
  + "20:!privsoakgunner,57:!mouse=0.45:0.6,58:!button=0:1,58.3:!button=0:0";     // (held at the pad until the pilot has flown 3 s)

// What ends a cycle as a finding, read in any page's console
const FINDINGS = [
  [/reports error/i, "the game's error"],
  [/Reboot requested/i, "Reboot requested"],
  [/PRCD\.EXE ended/, "the program ended"],
  [/emulator stopped|Aborted\(|RuntimeError|unreachable|out of memory/i, "the emulator stopped"],
  [/soak: STUCK/, "the pilot stuck at a jump"],
  [/Privateer: STALL \d+:/, "the game stopped making frames in flight (a freeze)"],
];

async function openPage(name, script, room, envs, seedSave) {
  const ctx = contexts[name];
  const page = await ctx.newPage();
  const p = { name, page, logs: [], file: null, ended: false };
  page.on("console", (m) => {
    const line = `${((Date.now() - t0) / 1000).toFixed(1)} ${m.text()}`;
    p.logs.push(line);
    if (p.file) fs.appendFileSync(p.file, line + "\n");
    if (/soak: (jump \d+ of|all \d+ jumps|ABORT|STUCK|in the jump area|the autopilot would not)|reports error|Reboot|PRCD\.EXE (loaded|ended)|crew: (we are|aboard)|cannot|destroyed/i.test(m.text())) {
      say(`[${name}] ${m.text().replace(/^wcnet: (Privateer: )?/, "").slice(0, 170)}`);
    }
  });
  page.on("pageerror", (e) => { p.logs.push(`PAGE ERROR: ${e.message}`); say(`[${name}] PAGE ERROR: ${e.message.slice(0, 160)}`); });
  page.on("crash", () => { p.logs.push("PAGE CRASHED"); say(`[${name}] PAGE CRASHED`); });
  if (seedSave) {
    await page.addInitScript(([n, b64]) => {
      localStorage.setItem(`wcsave:priv:${n}`, JSON.stringify({ when: Date.now(), b64 }));
    }, [saveName, save.toString("base64")]);
  }
  const u = new URL(pageUrl);
  u.searchParams.set("server", lobbyUrl);
  u.searchParams.set("hall", "SOAKHALL");
  u.searchParams.set("callsign", name);
  if (room) u.searchParams.set("room", room);
  u.searchParams.set("env.WCNET_KEYSCRIPT", script);
  u.searchParams.set("env.WCNET_KEYSCRIPT_FROM", "boot");
  u.searchParams.set("env.WCNET_LOG", "2");
  for (const [k, v] of Object.entries(envs)) if (v !== "") u.searchParams.set(`env.${k}`, v);
  await page.goto(u.toString());
  // the game's files: unpacked from the installer the first time, kept by the page after
  const ready = () => page.evaluate(() => { const s = document.getElementById("sourceStatus"); return s ? s.dataset.state : ""; });
  const progOk = () => page.evaluate(() => /^priv/.test(document.getElementById("program").value));
  let until = Date.now() + 45000;
  while (Date.now() < until && !(await ready() === "ready" && await progOk())) await sleep(500);
  if (!(await ready() === "ready" && await progOk())) {
    if (unpacked[name]) say(`[${name}] the page did not keep the game's files: the installer again`);
    await page.setInputFiles("#gamefile", installer);
    await page.waitForFunction(() => document.getElementById("sourceStatus").dataset.state === "error"
      || (document.getElementById("sourceStatus").dataset.state === "ready" && /^priv/.test(document.getElementById("program").value)), null, { timeout: 900000 });
    unpacked[name] = true;
  }
  if (THROTTLE) {
    const [rate, who = "gunners"] = THROTTLE.split(":");
    if (who === "all" || (who === "pilot") === (name === "PILOT")) {
      const cdp = await ctx.newCDPSession(page);
      await cdp.send("Emulation.setCPUThrottlingRate", { rate: Number(rate) });
      say(`[${name}] the CPU slowed ${rate}x`);
    }
  }
  return p;
}

// a picture's sample: the share of pixels not black, and a hash (a frozen picture), from a small copy of the canvas
async function sample(p) {
  try {
    return await p.page.evaluate(() => {
      const c = document.getElementById("canvas");
      if (!c || !c.width) return null;
      const w = 80, h = 50;
      let s = window.__soakCanvas;
      if (!s) { s = window.__soakCanvas = document.createElement("canvas"); s.width = w; s.height = h; }
      const g = s.getContext("2d", { willReadFrequently: true });
      g.drawImage(c, 0, 0, w, h);
      const d = g.getImageData(0, 0, w, h).data;
      let lit = 0, hash = 0;
      for (let i = 0; i < d.length; i += 4) {
        const v = d[i] + d[i + 1] + d[i + 2];
        if (v > 30) lit++;
        hash = (Math.imul(hash, 31) + (d[i] >> 3) * 1024 + (d[i + 1] >> 3) * 32 + (d[i + 2] >> 3)) | 0;
      }
      const M = window.DOSBox;
      const fps = M && M._wc_web_perf && M._wc_web_in_flight && M._wc_web_in_flight() ? M._wc_web_perf(0) : -1;
      return { lit: lit / (w * h), hash, fps };
    });
  } catch (e) {
    return null;
  }
}

async function shotAll(dir, tag, pages) {
  for (const p of pages) {
    try {
      const box = await p.page.$eval("#canvas", (c) => { const b = c.getBoundingClientRect(); return { x: b.x, y: b.y, width: b.width, height: b.height }; });
      if (box.width > 0) await p.page.screenshot({ path: path.join(dir, `${tag}-${p.name}.png`), clip: box, timeout: 15000 });
      const box2 = await p.page.evaluate(() => (document.getElementById("log") || {}).textContent || "");
      fs.writeFileSync(path.join(dir, `${tag}-${p.name}-pagelog.txt`), box2);
    } catch (e) {
      say(`[${p.name}] no picture: ${e.message.slice(0, 100)}`);
    }
  }
}

async function cycle(n) {
  const dir = path.join(OUT, `cycle-${String(n).padStart(3, "0")}`);
  fs.mkdirSync(dir, { recursive: true });
  const seed = 1 + Math.floor(rand() * 1e6);
  const lag = pickRange(LAG), jitter = pickRange(JITTER), drop = DROP ? pickRange(DROP) : "";
  const envs = { WCNET_LAG: lag, WCNET_JITTER: jitter, WCNET_DROP: drop };
  for (const kv of EXTRA_ENV.split(",").filter(Boolean)) { const i = kv.indexOf("="); envs[kv.slice(0, i)] = kv.slice(i + 1); }
  const started = new Date().toISOString();
  const tc = Date.now();
  say(`== cycle ${n}: seed ${seed}${lag ? `, lag ${lag} ms` : ""}${jitter ? `, jitter ${jitter} ms` : ""}${drop ? `, drop ${drop}%` : ""}`);
  const pages = [];
  let result = "", note = "";
  const finish = (r, why) => { if (!result) { result = r; note = why; } };
  try {
    const pilot = await openPage("PILOT", pilotScript(seed), "", envs, true);
    pilot.file = path.join(dir, "PILOT.log");
    fs.writeFileSync(pilot.file, pilot.logs.join("\n") + "\n");
    pages.push(pilot);
    await pilot.page.selectOption("#program", "privcrew");
    await pilot.page.waitForFunction(() => document.getElementById("program").value === "privcrew", null, { timeout: 30000 });
    await sleep(1000);
    await pilot.page.fill("#seats", String(GUNNERS + 1));
    await pilot.page.dispatchEvent("#seats", "change");
    await pilot.page.click("#join");
    await pilot.page.waitForFunction(() => !document.getElementById("lobby").hidden && !document.getElementById("fly").disabled, null, { timeout: 60000 });
    const code = await pilot.page.evaluate(() => document.getElementById("room").value);
    say(`the room ${code}`);
    for (let g = 1; g <= GUNNERS; g++) {
      const gp = await openPage(`GUNNER${g}`, gunnerScript, code, envs, false);
      gp.file = path.join(dir, `GUNNER${g}.log`);
      fs.writeFileSync(gp.file, gp.logs.join("\n") + "\n");
      pages.push(gp);
      await gp.page.waitForFunction(() => !document.getElementById("lobby").hidden, null, { timeout: 60000 });
    }
    await sleep(3000);
    for (const p of pages) await p.page.evaluate(() => { const f = document.getElementById("fullStart"); if (f) f.checked = false; });
    await pilot.page.click("#fly");
    await sleep(8000);
    for (const p of pages.slice(1)) {
      if (!p.logs.some((l) => /PRCD\.EXE loaded/.test(l))) {
        const can = await p.page.evaluate(() => { const f = document.getElementById("fly"); return !!f && !f.disabled && f.offsetParent !== null; });
        if (can) await p.page.click("#fly");
      }
    }
    // watching
    const watch = {};
    for (const p of pages) watch[p.name] = { blackSince: -1, hash: 0, sameSince: Date.now(), lastSample: null, seen: 0 };
    let jumpsMade = 0, jShots = 0;
    const gunnerJumps = {}, lagSince = {};
    const mon = path.join(dir, "monitor.tsv");
    fs.writeFileSync(mon, "t\tpage\tlit\tfps\thash\n");
    const scanned = {};
    for (const p of pages) scanned[p.name] = 0;
    let reportAt = Date.now();
    while (!result) {
      await sleep(5000);
      const now = Date.now();
      if (now - reportAt > 60000) {
        reportAt = now;
        writeReport(`running: cycle ${n}, ${jumpsMade} jumps so far, ${((now - tc) / 60000).toFixed(1)} min into it`);
      }
      if (now - tc > CYCLE_MIN * 60000) { finish("FINDING", `the cycle took over ${CYCLE_MIN} minutes`); break; }
      if (now - tc > 300000 && !pages[0].logs.some((l) => /in flight from/.test(l))) { finish("FINDING", "the pilot not in flight 5 minutes into the cycle"); break; }
      for (const p of pages.slice(1)) {
        if (now - tc > 420000 && !p.logs.some((l) => /crew: aboard the pilot's ship/.test(l))) finish("FINDING", `${p.name}: not aboard 7 minutes into the cycle`);
      }
      for (const p of pages) {
        const fresh = p.logs.slice(scanned[p.name]);
        scanned[p.name] = p.logs.length;
        for (const l of fresh) {
          for (const [re, what] of FINDINGS) if (re.test(l)) finish("FINDING", `${p.name}: ${what}: ${l.replace(/^[\d.]+ /, "").slice(0, 200)}`);
          if (/PAGE ERROR|PAGE CRASHED/.test(l)) finish("FINDING", `${p.name}: ${l.slice(0, 200)}`);
          if (p.name === "PILOT") {
            let m;
            // (the pilot's screen as J is pressed and when J has done nothing: what the game said -- the user, 2026-12-04:
            // "j should still work near a jump point ... when I fly and retros chase me I can get away with j at the jump point")
            if (/soak: (J pressed|no jump in system)/.test(l)) {
              jShots++;
              const tag = /J pressed/.test(l) ? "pressed" : "nojump";
              try {
                const box = await p.page.$eval("#canvas", (c) => { const b = c.getBoundingClientRect(); return { x: b.x, y: b.y, width: b.width, height: b.height }; });
                await p.page.screenshot({ path: path.join(dir, `j${String(jShots).padStart(2, "0")}-${tag}-PILOT.png`), clip: box, timeout: 10000 });
              } catch (e) { /* (no picture) */ }
            }
            if ((m = /soak: jump (\d+) of \d+ made: system (\d+) -> (\d+)/.exec(l))) {
              jumpsMade = Number(m[1]);
            }
            if ((m = /Privateer: (GUNNER\d+) \(pilot \d+\) flying in .* \(why 2\)/.exec(l))) {
              // (a gunner's presence after its own jump, as we hear it, wherever it arrived)
              gunnerJumps[m[1]] = (gunnerJumps[m[1]] || 0) + 1;
            }
            if (/soak: all \d+ jumps made/.test(l)) finish("ok", `${jumpsMade} jumps`);
            if (/soak: ABORT/.test(l)) finish("aborted", l.replace(/^.*soak: /, "").slice(0, 160));
            if (/our ship was destroyed/.test(l)) finish("died", l.replace(/^[\d.]+ /, "").slice(0, 160));
          } else {
            if (/crew: put at the base of sphere \d+ to land/.test(l)) {
              finish("FINDING", `${p.name}: landed while the pilot flies: ${l.replace(/^[\d.]+ /, "").slice(0, 160)}`);
            }
          }
        }
        // the picture
        const s = await sample(p);
        const w = watch[p.name];
        if (s) {
          fs.appendFileSync(mon, `${((now - t0) / 1000).toFixed(0)}\t${p.name}\t${s.lit.toFixed(4)}\t${s.fps.toFixed(1)}\t${s.hash}\n`);
          const started = p.logs.some((l) => /PRCD\.EXE loaded/.test(l)) && now - tc > 60000;
          if (started && s.lit < 0.003) {
            if (w.blackSince < 0) w.blackSince = now;
            else if (now - w.blackSince > BLACK_S * 1000) finish("FINDING", `${p.name}: the picture black for ${Math.round((now - w.blackSince) / 1000)} s`);
          } else {
            w.blackSince = -1;
          }
          if (s.hash !== w.hash) { w.hash = s.hash; w.sameSince = now; }
          else if (started && now - w.sameSince > FROZEN_S * 1000) finish("FINDING", `${p.name}: the picture unchanged for ${Math.round((now - w.sameSince) / 1000)} s`);
        }
      }
      // a gunner kept 3 jumps or more behind the pilot for 2 minutes (its jumps counted by its presences after them,
      // as the pilot hears them: a little lag is the scenario -- the user's six-jump repro had "the turrets a bit behind")
      for (const p of pages.slice(1)) {
        const lag = jumpsMade - (gunnerJumps[p.name] || 0);
        if (lag >= 3) {
          if (!(p.name in lagSince)) lagSince[p.name] = now;
          else if (now - lagSince[p.name] > 120000) finish("FINDING", `${p.name}: ${lag} jumps behind the pilot for 2 minutes (the pilot made ${jumpsMade}, it ${gunnerJumps[p.name] || 0})`);
        } else {
          delete lagSince[p.name];
        }
      }
      if ((now - t0) / 3600000 > HOURS) finish("ended", `the run's ${HOURS} hours were up (${jumpsMade} jumps this cycle)`);
    }
    if (result === "ok") await sleep(5000);
  } catch (e) {
    // (the harness's own trouble -- a page that did not come up, the browser gone -- unless a page crashed)
    const crashed = pages.some((p) => p.logs.some((l) => /PAGE CRASHED/.test(l)));
    finish(crashed ? "FINDING" : "harness", `${crashed ? "a page crashed; " : ""}the harness: ${e.message.split("\n")[0].slice(0, 200)}`);
  }
  const minutes = ((Date.now() - tc) / 60000).toFixed(1);
  const jumps = (pages[0] ? pages[0].logs.filter((l) => /soak: jump \d+ of/.test(l)).length : 0);
  if (result === "FINDING") {
    say(`!! FINDING in cycle ${n}: ${note}`);
    await shotAll(dir, "finding", pages);
    fs.writeFileSync(path.join(dir, "FINDING.txt"), `${note}\n`);
  } else {
    await shotAll(dir, "end", pages);
  }
  fs.appendFileSync(summary, `${n}\t${started}\t${result}\t${jumps}\t${minutes}\t${seed}\t${lag}\t${jitter}\t${drop}\t${note.replace(/\t/g, " ")}\n`);
  // (for the report: each gunner's volleys as its bot last said, the pilot's J that did nothing and why, the game's errors)
  const volleys = pages.slice(1).map((p) => {
    const l = p.logs.filter((x) => /soak: turret \d+ .*volleys \d+/.test(x)).pop();
    return l ? (/volleys (\d+)/.exec(l) || [])[1] : "-";
  }).join(" / ");
  const extra = [];
  for (const p of pages) {
    for (const l of p.logs.filter((x) => /soak: no jump|soak: J did not jump|reports error|Reboot requested|PAGE ERROR|PAGE CRASHED/.test(x)).slice(0, 4)) {
      extra.push(`${p.name}: ${l.replace(/^[\d.]+ (wcnet: )?(Privateer: )?/, "").slice(0, 300)}`);
    }
  }
  done.push({ n, dir: path.basename(dir), started, result, jumps, minutes, seed, lag, jitter, drop, note, volleys: volleys || "-", extra });
  writeReport("running");
  say(`== cycle ${n}: ${result} (${jumps} jumps, ${minutes} min)${note ? ": " + note.slice(0, 150) : ""}`);
  for (const p of pages) { try { await p.page.close(); } catch (e) { /* gone */ } }
  return result;
}

const tally = {};
let findings = 0, harnessRow = 0;
const over = (state) => { writeReport(state); };
for (const sig of ["SIGTERM", "SIGINT", "SIGHUP"]) {
  process.on(sig, () => { over(`stopped (${sig}) after ${done.length} cycles`); process.exit(2); });
}
writeReport("running: starting");
for (let n = 1; CYCLES === 0 || n <= CYCLES; n++) {
  if ((Date.now() - t0) / 3600000 > HOURS) break;
  try {
    await ensureBrowser();
  } catch (e) {
    say(`the browser would not start: ${e.message.slice(0, 120)}; again in a minute`);
    await sleep(60000);
    n--;
    continue;
  }
  const r = await cycle(n);
  tally[r] = (tally[r] || 0) + 1;
  if (r === "FINDING") { findings++; if (STOP) break; }
  if (r === "harness") {
    // (the harness's own trouble three times running: the browser started anew after a pause)
    if (++harnessRow >= 3) { say("three cycles of the harness's own trouble: the browser started anew in 2 minutes"); browserGone = true; harnessRow = 0; await sleep(120000); }
  } else {
    harnessRow = 0;
  }
  say(`tally: ${Object.entries(tally).map(([k, v]) => `${k} ${v}`).join(", ")}`);
}
say(`SOAK OVER: ${Object.entries(tally).map(([k, v]) => `${k} ${v}`).join(", ")}; ${OUT}/summary.tsv`);
over(`over after ${done.length} cycles`);
try { await browser.close(); } catch (e) { /* gone */ }
process.exit(findings ? 1 : 0);
