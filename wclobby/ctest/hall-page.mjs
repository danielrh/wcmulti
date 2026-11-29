// The native lobby client (wclobby_hall_*, driven through ctest/hall_test)
// and the browser page in one lobby: each sees the other, chat goes both
// ways under the page's rules, the native pilot's offer is a link on the
// page, the page's "Join open game" joins the native pilot's room, and the
// native pilot's question finds the page's.
//
//   node hall-page.mjs PAGE_URL LOBBY_URL HALL [NATIVE_ORIGIN]
//
// LOBBY_URL "" leaves the page on its own lobby server and gives the native
// pilot the public one.  HALL is the lobby's code on both sides (a private
// one: never the public WC-LOBBY).  GAME_FILE is the game for the page
// (the GOG installer), PLAYWRIGHT_DIR a directory with playwright, CHROME
// the browser.
import { spawn } from "node:child_process";
import { createRequire } from "node:module";
import path from "node:path";
import readline from "node:readline";
import { fileURLToPath } from "node:url";

const [pageUrl, lobbyArg, hall, nativeOrigin = "-"] = process.argv.slice(2);
if (!pageUrl || lobbyArg === undefined || !hall || /^WC-LOBBY/i.test(hall)) {
  console.error("usage: node hall-page.mjs PAGE_URL LOBBY_URL HALL [NATIVE_ORIGIN] (HALL not the public lobby)");
  process.exit(2);
}
const lobbyUrl = lobbyArg || "https://pqrstuvw.xyz/lobbylink";
const here = path.dirname(fileURLToPath(import.meta.url));
const require = createRequire(path.join(process.env.PLAYWRIGHT_DIR || process.cwd(), "package.json"));
const { chromium } = require("playwright");

const results = [];
const check = (what, ok, detail) => {
  results.push(!!ok);
  console.log(`${ok ? "ok  " : "FAIL"} ${what}${detail === undefined ? "" : ": " + JSON.stringify(detail)}`);
};
const sleep = (s) => new Promise((r) => setTimeout(r, s * 1000));

// -- the native pilot ------------------------------------------------------------
const native = spawn(path.join(here, "hall_test"), [lobbyUrl, nativeOrigin, hall, "NATIVE"], { stdio: ["pipe", "pipe", "inherit"] });
const events = [];
const waiters = [];
readline.createInterface({ input: native.stdout }).on("line", (l) => {
  events.push(l);
  console.log(`  [native] ${l}`);
  for (const w of [...waiters]) if (w.re.test(l)) { waiters.splice(waiters.indexOf(w), 1); w.resolve(l); }
});
const tell = (cmd) => native.stdin.write(cmd + "\n");
// The first event matching re from `from` on (an index into events).
const event = (re, from = 0, ms = 15000) => {
  const had = events.slice(from).find((l) => re.test(l));
  if (had) return Promise.resolve(had);
  return new Promise((resolve) => {
    const w = { re, resolve };
    waiters.push(w);
    setTimeout(() => { const i = waiters.indexOf(w); if (i >= 0) { waiters.splice(i, 1); resolve(null); } }, ms);
  });
};
const ask = async (cmd, re) => { const from = events.length; tell(cmd); return event(re, from); };

let browser;
try {
  check("the native pilot is in the lobby", await event(/^IN 1$|^IN \d+$/, 0, 30000), events.at(-1));

  // -- the page --------------------------------------------------------------------
  browser = await chromium.launch({ headless: true, executablePath: process.env.CHROME || "/usr/bin/google-chrome", args: ["--no-sandbox"] });
  const page = await browser.newPage();
  const logs = [];
  page.on("console", (m) => logs.push(m.text()));
  page.on("pageerror", (e) => console.log(`  [page] PAGE ERROR: ${e.message}`));
  const u = new URL(pageUrl);
  for (const [k, v] of Object.entries({ hall, callsign: "PAGEPILOT", advertise: "off", ...(lobbyArg ? { server: lobbyArg } : {}) })) u.searchParams.set(k, v);
  await page.goto(u.toString());
  await page.setInputFiles("#gamefile", process.env.GAME_FILE);
  await page.waitForFunction(() => /^(ready|error)$/.test(document.getElementById("sourceStatus").dataset.state || ""), null, { timeout: 300000 });
  console.log(`  [page] ${(await page.$eval("#sourceStatus", (el) => el.textContent)).slice(0, 120)}`);
  const text = (id) => page.$eval("#" + id, (el) => el.innerText);
  const until = (fn, arg, ms = 30000) => page.waitForFunction(fn, arg, { timeout: ms }).then(() => true, () => false);
  const lobbyAt = () => page.evaluate(() => (window.__wcHall.test.net() || {}).code || "");
  check("the page is in the lobby", await until(() => !document.getElementById("hallBody").hidden), await text("hallState"));
  check("the same lobby", (await lobbyAt()) === hall, await lobbyAt());

  // -- each sees the other ---------------------------------------------------------------
  check("the page lists the native pilot, with its game", await until(() => /^2 in the lobby/.test(document.getElementById("hallRoster").textContent) && /NATIVE\s*WC1/.test(document.getElementById("hallRoster").textContent)), await text("hallRoster"));
  check("the native pilot counts two", await event(/^PILOTS 2$/), events.filter((l) => /^PILOTS/.test(l)));
  check("and is told who came", await event(/^LINE PAGEPILOT \((WC1|RV)\) entered the lobby$/), null);

  // -- chat ------------------------------------------------------------------------------
  check("a native line is sent", (await ask("say hello from the native port", /^SAID/)) === "SAID 0", null);
  check("and shows on the page under its callsign and game", await until(() => /NATIVE\s*WC1\s*: hello from the native port/.test(document.getElementById("hallLog").innerText)), await text("hallLog"));
  await page.fill("#hallInput", "hello from the page");
  await page.press("#hallInput", "Enter");
  check("a line from the page reaches the native pilot", await event(/^LINE PAGEPILOT: hello from the page$/), null);
  check("the native pilot's build counts as the page's own", !/newer version/.test(await text("hallLog")), null);
  check("profanity is refused natively", (await ask("say what the fuck", /^SAID/)) === "SAID -3", null);
  check("so is a link", (await ask("say cheap ships at example.com", /^SAID/)) === "SAID -3", null);
  check("and a line over 60 characters", (await ask("say " + "y".repeat(61), /^SAID/)) === "SAID -3", null);
  await sleep(2.2);
  const burst = [await ask("say rate one", /^SAID/), await ask("say rate two", /^SAID/), await ask("say rate three", /^SAID/)];
  check("two lines at once, and the third has to wait", burst.join() === "SAID 0,SAID 0,SAID -2", burst);
  await sleep(2);
  const log = await text("hallLog");
  check("the page has the two and nothing refused", /rate one/.test(log) && /rate two/.test(log) && !/rate three|fuck|example|yyyy/.test(log), log.slice(-300));

  // -- the native pilot's room -------------------------------------------------------------
  const code = "WC1-HT" + String(Math.floor(Math.random() * 1e6)).padStart(6, "0");
  check("the native pilot hosts a room of two", (await ask(`host ${code} 2`, /^HOSTING|^ERROR/)) === `HOSTING ${code} 0`, null);
  tell(`room ${code} wc1 1`);
  await sleep(1.2);
  check("and offers it", (await ask(`say ${code} campaign, 1 seat free`, /^SAID/)) === "SAID 0", null);
  check("the offer's code is a link on the page", await until((c) => Array.from(document.querySelectorAll("#hallLog a.roomcode")).some((a) => a.textContent === c && a.href.includes("room=" + c)), code),
    await page.$$eval("#hallLog a.roomcode", (as) => as.map((a) => `${a.textContent} ${a.href}`)));
  check("the top button says Join open game", (await page.$eval("#topAction", (el) => el.textContent)) === "Join open game", null);
  await page.click("#topAction");
  await until(() => !/Asking the pilots/.test(document.getElementById("status").textContent), null, 40000);
  check("the page's question got the native pilot's answer", logs.some((l) => /lobby: asked 1 pilots for an open game: 1 answered, 1 room with a free seat/.test(l)), logs.filter((l) => /asked/.test(l)));
  check("and joined its room", await until((c) => new RegExp(`player 2 of 2 in room ${c}`).test(document.getElementById("chatLog").textContent), code), await text("status"));
  check("as player 1 of the native room", await event(/^GUEST 1 2$/, 0, 20000), events.filter((l) => /^GUEST/.test(l)));
  check("whose page says hello there", await event(/^PAGE 1 .*"t":"hello"/, 0, 20000), null);
  tell("room -");

  // -- the page's room -----------------------------------------------------------------------
  await page.click("#leave");
  await until(() => document.getElementById("lobby").hidden);
  await page.click("#join");
  check("the page hosts a room of its own", await until(() => !document.getElementById("lobby").hidden), await text("status"));
  const pageCode = await page.$eval("#room", (el) => el.value);
  await sleep(1);
  const from = events.length;
  tell("ask");
  const over = await event(/^ROOMS OVER$/, from, 15000);
  const rooms = events.slice(from).filter((l) => /^ROOM /.test(l));
  check("the native pilot's question finds it", over && rooms.length === 1 && rooms[0] === `ROOM ${pageCode} wc1 1`, rooms);

  // -- leaving -------------------------------------------------------------------------------
  tell("quit");
  check("the native pilot leaves", await event(/^LEFT$/, 0, 15000), null);
  check("and the page has the lobby to itself", await until(() => /^1 in the lobby/.test(document.getElementById("hallRoster").textContent)), await text("hallRoster"));
} finally {
  native.kill();
  if (browser) await browser.close();
}
const failed = results.filter((r) => !r).length;
console.log(failed ? `${failed} of ${results.length} FAILED` : `HALL OK (${results.length} checks)`);
process.exit(failed ? 1 : 0);
