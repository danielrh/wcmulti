// Headless test of a controller's stick in the browser build: one Chrome
// page with a simulated gamepad flies a mission and reads back what the game
// makes of the stick: the turn it is asked for (wc_web_steer).  Both games
// park their pointer in the middle of the cockpit's window, which is another
// in every ship, and a stick that rested anywhere else was a constant dive
// in every cockpit but the one it was measured in: at rest the turn must be
// none, and the same stick the same turn in every cockpit.  Driven by
// scripts/web-wc2.sh pad (Wing Commander II, from a zip of the game) and
// scripts/web-smoke.sh pad (Wing Commander, from the server's wc.tar.gz).
//
//   GAME_FILE=wc2.zip node scripts/web-pad.mjs PAGE_URL LOBBY_URL wc2
//   node scripts/web-pad.mjs PAGE_URL LOBBY_URL wc1
//
// PAD=usb: the pad is an Xbox 360-style one on a Mac, which the browser does
// not list, read by the page after "Scan for joysticks" (web/usbpad.js, the
// stand-in scripts/usbpad-mock.js): the same checks through its reports.
import { createRequire } from "node:module";
import path from "node:path";
import { fileURLToPath } from "node:url";
const [pageUrl, lobbyUrl, game = "wc2"] = process.argv.slice(2);
const require = createRequire(path.join(process.env.PLAYWRIGHT_DIR || process.cwd(), "package.json"));
const { chromium } = require("playwright");
const browser = await chromium.launch({ headless: true, executablePath: process.env.CHROME || "/usr/bin/google-chrome",
  args: ["--no-sandbox", "--autoplay-policy=no-user-gesture-required", "--use-fake-device-for-media-stream"] });
const results = [];
const check = (what, ok, detail) => { results.push(ok); console.log(`${ok ? "ok  " : "FAIL"} ${what}: ${JSON.stringify(detail)}`); };
const mockPad = () => {
  window.__pad = { id: "Mock Pad (STANDARD GAMEPAD)", index: 0, connected: true, mapping: "standard", timestamp: 0,
                   axes: [0, 0, 0, 0], buttons: Array.from({ length: 17 }, () => ({ pressed: false, touched: false, value: 0 })) };
  navigator.getGamepads = () => [window.__pad];
};
const USB = process.env.PAD === "usb";
// PADKIND=joystick: the mock pad's Stick response set to Joystick (the straight line, the dead zone and the curve box:
// every figure as before the gamepad's response was made); without it the pad is a gamepad, as the browser says
// (web/gamepad.js padShape: the soft centre, its own dead zone).
const JOYSTICK = process.env.PADKIND === "joystick";
const kind = async (page) => { if (JOYSTICK) await page.$eval("#padKind", (el) => { el.value = "joystick"; el.dispatchEvent(new Event("change")); }); };
const mock = USB ? { path: path.join(path.dirname(fileURLToPath(import.meta.url)), "usbpad-mock.js") } : mockPad;
const PADKEY = USB ? "4:Logitech Gamepad F310 (USB Vendor: 046d Product: c21d)" : "0:Mock Pad (STANDARD GAMEPAD)";
const PADNAME = USB ? "5: Logitech Gamepad F310" : "1: Mock Pad";
// (the stick and the buttons: the stand-in's report, or the Gamepad itself)
const controls = (page) => USB
  ? { axis: (i, v) => page.evaluate(([i, v]) => window.__usb.axis(i, v), [i, v]),
      button: (i, v) => page.evaluate(([i, v]) => window.__usb.button(i, v), [i, v]) }
  : { axis: (i, v) => page.evaluate(([i, v]) => { window.__pad.axes[i] = v; }, [i, v]),
      button: (i, v) => page.evaluate(([i, v]) => { window.__pad.buttons[i] = { pressed: v > 0.1, touched: v > 0, value: v }; }, [i, v]) };
const scan = async (page) => {
  if (!USB) return;
  await page.click("#padScan");
  await page.waitForFunction(() => !/^Scanning|^$/.test(document.getElementById("padScanState").textContent), null, { timeout: 10000 });
  console.log(`scan: ${await page.textContent("#padScanState")}`);
};

// Cockpits with windows of different heights: WC2's series 1 is flown in a
// Ferret and series 2 mission 0 in a Broadsword (the mission test, cockpit
// within seconds); Wing Commander's Enyo 1 in a Hornet and Gimle 2 in a
// Rapier (the forced mission, after the briefing).
const COCKPITS = {
  wc2: [["Ferret", { cmd: "loadfix -34 wc2 Origin -k l s1 m0" }], ["Broadsword", { cmd: "loadfix -34 wc2 Origin -k l s2 m0" }]],
  wc1: [["Hornet", { "env.MIS": "0", "env.SERIES": "1" }], ["Rapier", { "env.MIS": "1", "env.SERIES": "4" }]],
};
for (const [ship, how] of COCKPITS[game]) {
  const context = await browser.newContext();
  await context.addInitScript(mock);
  const page = await context.newPage();
  page.on("pageerror", (e) => console.log(`PAGE ERROR: ${e.message}`));
  const u = new URL(pageUrl);
  // (An empty WCROOM: the game runs without a session, so nobody is waited for.)
  // (WC1's own ship is made invulnerable for the test, the briefing is tapped through, and no missile is fired.)
  const wc1 = game === "wc1" ? { "env.WCNET_AUTOKEYS": "1", "env.WCNET_KEYSCRIPT": "0.5:!poke=00BA:00" } : {};
  for (const [k, v] of Object.entries({ room: "PAD-" + Math.random().toString(36).slice(2, 8).toUpperCase(), server: lobbyUrl, callsign: "HOST",
                                        "env.WCROOM": "", ...how, ...wc1 })) u.searchParams.set(k, v);
  await page.goto(u.toString());
  const { axis, button } = controls(page);
  if (process.env.GAME_FILE) await page.setInputFiles("#gamefile", process.env.GAME_FILE);
  await page.waitForFunction(() => /^(ready|error)$/.test(document.getElementById("sourceStatus").dataset.state || ""), null, { timeout: 300000 });
  await scan(page);
  await button(0, 1); await page.waitForTimeout(300); await button(0, 0);
  check(`${ship}: ${USB ? "the scan" : "a button press"} picks the controller up`, (await page.inputValue("#padSelect")) === PADKEY, await page.inputValue("#padSelect"));
  await kind(page);
  check(`${ship}: the stick's response is the ${JOYSTICK ? "joystick's" : "gamepad's"}, the joystick's curve ${JOYSTICK ? "its own" : "greyed"}, the dead zone the slider's`,
        (await page.$eval("#padDeadzone", (el) => el.disabled)) === false && (await page.$eval("#padCurve", (el) => el.disabled)) === !JOYSTICK, JOYSTICK);
  await page.waitForFunction(() => !document.getElementById("lobby").hidden && !document.getElementById("fly").disabled, null, { timeout: 60000 });
  await page.click("#fly");
  await page.waitForFunction(() => window.DOSBox && window.DOSBox._wc_web_in_flight && window.DOSBox._wc_web_in_flight() === 1, null, { timeout: 240000 });
  await page.waitForTimeout(4000);
  const view = await page.evaluate(() => [0, 1, 2, 3].map((i) => window.DOSBox._wc_web_steer(0, i)));
  const turn = () => page.evaluate(() => [window.DOSBox._wc_web_steer(4, 0), window.DOSBox._wc_web_steer(4, 1)]);
  // What the game asks for with the stick held there (across, down), and at rest again.
  const held = async (a, v) => { await axis(a, v); await page.waitForTimeout(700); const t = await turn(); await axis(a, 0); await page.waitForTimeout(500); return t; };
  console.log(`${ship}: the view is ${view.join(",")} of 640x200`);

  let t = await turn();
  check(`${ship}: the stick at rest asks for no turn`, t[0] === 0 && t[1] === 0, t);
  // (The default layout has the pitch inverted: pulling back raises the nose,
  // and the game's "down" is then negative.  At the default sensitivity of
  // 100% full stick is the game's fastest turn, the view's edge.)
  const back = await held(1, 1), forward = await held(1, -1), right = await held(0, 1), left = await held(0, -1);
  check(`${ship}: full stick back and forward are the fastest turn up and down`, back[1] === -8 && forward[1] === 8 && back[0] === 0 && forward[0] === 0, [back, forward]);
  check(`${ship}: full stick right and left are the fastest turn`, right[0] === 8 && left[0] === -8 && right[1] === 0 && left[1] === 0, [right, left]);
  const half = await held(0, 0.5), little = await held(1, 0.25);
  check(`${ship}: less stick is less turn`, half[0] >= (JOYSTICK ? 2 : 1) && half[0] <= (JOYSTICK ? 5 : 2) && little[1] <= -1 && little[1] >= -2, [half, little]);
  // (The page's dead zone is 4%; just past it is the game's first step.)
  const tiny = await held(0, 0.1);
  check(`${ship}: just past the dead zone is step 1`, tiny[0] === 1 && tiny[1] === 0, tiny);
  t = await turn();
  check(`${ship}: and let go it is none again`, t[0] === 0 && t[1] === 0, t);
  // At 70% the stick stops at step 5 where the window has room for it (a
  // window too short for steps 4 and 5, the Rapier's, has only the edge
  // beyond step 3, and full stick goes there).
  await page.$eval("#padSensitivity", (el) => { el.value = "70"; el.dispatchEvent(new Event("input")); el.dispatchEvent(new Event("change")); });
  const r70 = await held(0, 1), u70 = await held(1, 1);
  check(`${ship}: at 70% full stick is step 5 (or the edge in a short window)`, r70[0] === 5 && (u70[1] === -5 || u70[1] === -8), [r70, u70]);
  // The crosshair the game steers by with a mouse is not drawn for a pilot
  // with a controller (the emulator steps over the cockpit's call that draws
  // it), unless the pilot ticks the box; with keyboard and mouse it is.
  const pointerOff = () => page.evaluate(() => window.DOSBox._wc_web_pointer_off(-1));
  const tick = async (on) => { await page.$eval("#padPointer", (el, on) => { el.checked = on; el.dispatchEvent(new Event("change")); }, on); await page.waitForTimeout(200); };
  const off1 = await pointerOff();
  await tick(true);
  const off2 = await pointerOff();
  await tick(false);
  const off3 = await pointerOff();
  await page.selectOption("#padSelect", "none");
  await page.waitForTimeout(200);
  const off4 = await pointerOff();
  check(`${ship}: with a controller the cockpit's crosshair is off, the box brings it back, and keyboard and mouse have it`, off1 === 1 && off2 === 0 && off3 === 1 && off4 === 0, [off1, off2, off3, off4]);
  // Picked "built in" after the launch, a pad is the game's mouse and
  // keyboard until the next one: the game port was never put in.
  {
    await page.selectOption("#padSelect", "joy|" + PADKEY);
  await kind(page);
    await page.waitForTimeout(300);
    const hint = await page.textContent("#padHint");
    check(`${ship}: built in after the launch waits for the next one, the port untouched`,
          /next launch/.test(hint) && (await page.evaluate(() => window.DOSBox._wc_web_joystick(-1))) === 0, hint);
  }
  await context.close();
}

// "Built in": picked before the launch, the pad is the game port's
// joystick, which the game reads itself: steps of -9..9 in Wing Commander
// (its joy_init(9, 9, 1, 1)), -8..8 in Wing Commander II, button 1 the guns
// (the gun energy, dseg:BE3A and dseg:66F8).  The game's own dead zone
// (dseg:76EE, dseg:A8EC) is taken out, so a little stick is step 1, and
// "Gentler near the centre" makes half stick a smaller step.  Taken away
// in flight it is dropped without a lurch, and given back it is the game's
// again.
{
  const ship = "Built in";
  const { steps, guns: gunsAt, dead, how } = {
    wc1: { steps: 9, guns: 0xBE3A, dead: 0x76EE, how: { "env.MIS": "0", "env.SERIES": "1", "env.WCNET_AUTOKEYS": "1", "env.WCNET_KEYSCRIPT": "0.5:!poke=00BA:00" } },
    wc2: { steps: 8, guns: 0x66F8, dead: 0xA8EC, how: { cmd: "loadfix -34 wc2 Origin -k l s1 m0" } },
  }[game];
  const context = await browser.newContext();
  await context.addInitScript(mock);
  const page = await context.newPage();
  page.on("pageerror", (e) => console.log(`PAGE ERROR: ${e.message}`));
  const u = new URL(pageUrl);
  for (const [k, v] of Object.entries({ room: "PAD-" + Math.random().toString(36).slice(2, 8).toUpperCase(), server: lobbyUrl, callsign: "HOST",
                                        "env.WCROOM": "", ...how })) u.searchParams.set(k, v);
  await page.goto(u.toString());
  const { axis, button } = controls(page);
  if (process.env.GAME_FILE) await page.setInputFiles("#gamefile", process.env.GAME_FILE);
  await page.waitForFunction(() => /^(ready|error)$/.test(document.getElementById("sourceStatus").dataset.state || ""), null, { timeout: 300000 });
  await scan(page);
  await page.waitForFunction(() => Array.from(document.querySelectorAll("#padSelect option")).some((o) => o.value.startsWith("joy|")), null, { timeout: 10000 });
  const options = await page.$$eval("#padSelect option", (os) => os.map((o) => o.textContent));
  check(`${ship}: the pad is offered built in too`, options.some((t) => t.startsWith("Built in: " + PADNAME)), options);
  await page.selectOption("#padSelect", "joy|" + PADKEY);
  await kind(page);
  const greyed = await page.$$eval("#padRows tr", (rows) => rows.filter((r) => r.classList.contains("off")).map((r) => r.cells[0].textContent));
  check(`${ship}: the actions on the joystick's two buttons are greyed`, greyed.includes("Fire guns") && greyed.includes("Fire missile") && !greyed.some((t) => /Joystick button/.test(t)), greyed);
  await page.waitForFunction(() => !document.getElementById("lobby").hidden && !document.getElementById("fly").disabled, null, { timeout: 60000 });
  await page.click("#fly");
  await page.waitForFunction(() => window.DOSBox && window.DOSBox._wc_web_in_flight && window.DOSBox._wc_web_in_flight() === 1, null, { timeout: 240000 });
  await page.waitForTimeout(4000);
  const state = () => page.evaluate(() => window.DOSBox._wc_web_joystick(-1));
  const turn = () => page.evaluate(() => [window.DOSBox._wc_web_steer(4, 0), window.DOSBox._wc_web_steer(4, 1)]);
  const held = async (a, v) => { await axis(a, v); await page.waitForTimeout(400); const t = await turn(); await axis(a, 0); await page.waitForTimeout(500); return t; };
  check(`${ship}: the game reads the joystick`, (await state()) === 2, await state());
  let t = await turn();
  check(`${ship}: at rest no turn`, t[0] === 0 && t[1] === 0, t);
  const back = await held(1, 1), right = await held(0, 1), half = await held(0, 0.5);
  check(`${ship}: stick back raises the nose, right turns right, the game's full step ${steps}`, back[1] === -steps && back[0] === 0 && right[0] === steps && right[1] === 0, [back, right]);
  check(`${ship}: half stick is a smaller step`, JOYSTICK ? half[0] >= 3 && half[0] <= 6 : half[0] >= 1 && half[0] <= 3, half);
  const deadZone = await page.evaluate((at) => [window.DOSBox._wc_web_ds_byte(at), window.DOSBox._wc_web_ds_byte(at + 2)], dead);
  const little = await held(0, 0.1);
  check(`${ship}: the game's dead zone is out, a little stick is step 1`, deadZone[0] === 0 && deadZone[1] === 0 && little[0] === 1, [deadZone, little]);
  const curve = (on) => page.$eval("#padCurve", (el, on) => { el.checked = on; el.dispatchEvent(new Event("change")); }, on);
  if (JOYSTICK) await curve(true);
  const gentle = JOYSTICK ? await held(0, 0.5) : [1], gentleFull = await held(0, 1);
  if (JOYSTICK) await curve(false);
  if (JOYSTICK) check(`${ship}: gentler near the centre, half stick is less and full stick still the full step`, gentle[0] >= 1 && gentle[0] < half[0] && gentleFull[0] === steps, [gentle, half, gentleFull]);
  const guns = () => page.evaluate((at) => window.DOSBox._wc_web_ds_byte(at), gunsAt);
  const g0 = await guns();
  await button(0, 1); await page.waitForTimeout(250); const g1 = await guns(); await button(0, 0);
  check(`${ship}: button 1 fires the guns`, g0 === 100 && g1 < 100, [g0, g1]);
  await page.waitForTimeout(1500);
  await page.selectOption("#padSelect", "none");
  await page.waitForTimeout(600);
  const s0 = await state(); t = await turn();
  check(`${ship}: keyboard + mouse takes the stick off the port without a turn`, s0 === 0 && t[0] === 0 && t[1] === 0, [s0, t]);
  await page.selectOption("#padSelect", "joy|" + PADKEY);
  await kind(page);
  await page.waitForTimeout(600);
  const s1 = await state(), again = await held(0, -1);
  check(`${ship}: picked built in again it is the game's joystick again`, s1 === 2 && again[0] === -steps, [s1, again]);
  await context.close();
}
await browser.close();
console.log(results.every(Boolean) ? `${game.toUpperCase()} PAD OK` : `${game.toUpperCase()} PAD FAILED`);
process.exit(results.every(Boolean) ? 0 : 1);
