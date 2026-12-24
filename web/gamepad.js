// Game controllers for the browser build.
//
// A controller is presented to the game as its mouse and its keyboard: the
// sticks set the pointer (Wing Commander steers by how far the pointer is
// from a neutral point of the cockpit view), the buttons press keys.  The
// page picks one controller per window, so two windows side by side can each
// take their own (or one a controller and the other the keyboard and mouse).
//
// The mapping is a table of game actions, each bound to a button (or an axis
// used as a button), plus four analog inputs each bound to an axis that can
// be inverted.  It defaults to the standard gamepad layout and is kept in
// local storage; the choice of controller is per window (session storage).
//
// The emulator side is four exports (src/cpu/wcnet_hooks.cpp): wc_web_key,
// wc_web_pointer, wc_web_mouse_button and wc_web_in_flight.
//
// A game that reads a joystick itself (the registry's `joystick`) is offered
// each pad "built in" as well: the pad is then the game port's joystick,
// which the game makes sense of its own way (Wing Commander: button 1 the
// guns, both buttons a missile, button 2 with the stick rolls and changes
// speed, a double click of it the afterburner), and the buttons bound to
// other actions still press their keys.  The game looks for a joystick once,
// when it starts, so the page puts the port in the launch's configuration
// only when a built-in pad is chosen then (host.joystickPort); otherwise the
// port stays empty and a pad picked "built in" later flies as the mouse and
// keyboard until the next launch.  Two more exports: wc_web_joystick (the
// stick on or off the port) and wc_web_joy (where it is, its buttons).

import { usbScanOffered, usbPads, scanUsbPads } from "./usbpad.js";

// DOSBox's KBD_KEYS numbering (include/keyboard.h; a static_assert next to
// wc_web_key checks the order).
export const KEY = (() => {
  const k = {};
  let n = 1;
  for (const c of "1234567890" + "qwertyuiop" + "asdfghjklz" + "xcvbnm") k[c] = n++;
  for (let i = 1; i <= 12; i++) k["f" + i] = n++;
  for (const name of ["esc", "tab", "backspace", "enter", "space", "leftalt", "rightalt", "leftctrl", "rightctrl",
                      "leftshift", "rightshift", "capslock", "scrolllock", "numlock", "grave", "minus", "equals",
                      "backslash", "leftbracket", "rightbracket", "semicolon", "quote", "period", "comma", "slash",
                      "extra_lt_gt", "printscreen", "pause", "insert", "home", "pageup", "delete", "end", "pagedown",
                      "left", "up", "down", "right",
                      // (then the keypad, in keyboard.h's order)
                      "kp1", "kp2", "kp3", "kp4", "kp5", "kp6", "kp7", "kp8", "kp9", "kp0",
                      "kpdivide", "kpmultiply", "kpminus", "kpplus", "kpenter", "kpperiod"]) k[name] = n++;
  return k;
})();

// What a button can do: the keys it holds down, and whether it is also the
// pointer's click outside flight (menus, the barracks).
export const ACTIONS = [
  // (A built-in pad's game-port buttons, which the game makes sense of; an
  // action bound to the same button is not pressed with them.)
  { id: "joy1", label: "Joystick button 1 (built in)", keys: [], port: 1, bind: { button: 0 } },
  { id: "joy2", label: "Joystick button 2 (built in)", keys: [], port: 2, bind: { button: 1 } },
  { id: "guns", label: "Fire guns", keys: ["space"], click: true, bind: { button: 0 } },
  { id: "missile", label: "Fire missile", keys: ["enter"], bind: { button: 1 } },
  { id: "target", label: "Change target", keys: ["t"], bind: { button: 2 } },
  { id: "weapon", label: "Change weapon", keys: ["w"], bind: { button: 3 } },
  { id: "faster", label: "Speed up", keys: ["equals"], bind: { button: 4 } },
  { id: "slower", label: "Slow down", keys: ["minus"], bind: { button: 5 } },
  { id: "burner", label: "Afterburner", keys: ["tab"], bind: { button: 6 }, analog: true },
  { id: "nav", label: "Navigation map", keys: ["n"], bind: { button: 8 } },
  { id: "auto", label: "Autopilot", keys: ["a"], bind: { button: 9 } },
  // (A drone riding behind the leader is the leader's copilot: the Up and
  // Down keys shift the leader's shields, Fire guns puts shields into the
  // guns, Fire missile guns into the weakest shield, Speed up and Slow down
  // set the cruising speed.  For a pilot the two arrows are the keyboard's
  // nose up and down.)
  { id: "up", label: "Up (copilot: shields to the rear)", keys: ["up"], bind: { button: 12 } },
  { id: "down", label: "Down (copilot: shields to the front)", keys: ["down"], bind: { button: 13 } },
  { id: "gunsel", label: "Change guns", keys: ["g"], bind: null },
  { id: "lock", label: "Lock target", keys: ["l"], bind: null },
  { id: "comms", label: "Communications", keys: ["c"], bind: null },
  { id: "esc", label: "Esc (skip a scene)", keys: ["esc"], bind: null },
  // (No key: the page's own action, voice push to talk, through host.onAction.)
  { id: "ptt", label: "Push to talk (voice)", keys: [], bind: { button: 10 } },
];
// Analog inputs.  Not inverted means: stick right turns and rolls right, and
// pushing the stick up raises the nose; pitch is inverted by default, the
// way a flight stick works (pull back to climb).
export const AXES = [
  { id: "yaw", label: "Turn left / right", bind: { axis: 0, invert: false } },
  { id: "pitch", label: "Pitch", bind: { axis: 1, invert: true } },
  { id: "pitch2", label: "Pitch, second stick", bind: { axis: 3, invert: true } },
  { id: "roll", label: "Roll", bind: { axis: 2, invert: false } },
];
const ROLL_KEYS = { left: "comma", right: "period" };
// (a game that rolls on other keys says so: host.rollKeys(), TIE Fighter's the keypad's Ins and Del)
const rollKeysOf = (host) => (host.rollKeys && host.rollKeys()) || ROLL_KEYS;
// (and a game whose keys mean other things: host.actionKeys(id) and host.actionLabel(id), TIE Fighter's)
const actionKeysOf = (host, a) => (host.actionKeys && host.actionKeys(a.id)) || a.keys;
const actionLabelOf = (host, a) => (host.actionLabel && host.actionLabel(a.id)) || a.label;
const BUTTON_NAMES = ["A", "B", "X", "Y", "L1", "R1", "L2 (left trigger)", "R2 (right trigger)", "Back", "Start",
                      "L3 (left stick)", "R3 (right stick)", "D-pad up", "D-pad down", "D-pad left", "D-pad right", "Home"];
const AXIS_NAMES = ["Left stick, sideways", "Left stick, up/down", "Right stick, sideways", "Right stick, up/down"];
const CONFIG_KEY = "wcpad:config";
const CHOICE_KEY = "wcpad:choice";
const NONE = "none";
// A built-in pad's choice is its key after this.
const BUILT_IN = "joy|";
const isBuiltIn = (choice) => !!choice && choice.startsWith(BUILT_IN);
const padOf = (choice) => (isBuiltIn(choice) ? choice.slice(BUILT_IN.length) : choice);

// The stick's sensitivity is the share of the game's full turn that full
// stick asks for: 100%, the stick being analog anyway (it was 70%, which
// stopped at step 5 of the game's 8).  Version 2 of the saved settings:
// a sensitivity saved by version 1 was the old default, not a choice.
// The dead zone is 4% (it was 15%, then 5%: the user, 2026-11-23, "I think
// 5% is too much dead air"): the system has one of its own before the browser
// sees the stick (Linux: a sixteenth of the axis for most USB sticks), and the
// two add up.  Version 3: a dead zone of 15% saved by an earlier version was
// the old default; version 4: so was 5% saved by version 3.
export function defaultConfig() {
  // (pointer: the game's own crosshair stays on the screen in flight.  It
  // is what a mouse steers by; a stick moves it too, for nothing.  curve:
  // the stick's travel past the dead zone squared, half stick a quarter of
  // the full turn: more of the travel for the slow turns.)
  const cfg = { version: 4, buttons: {}, axes: {}, deadzone: 0.04, burner: 0.9, sensitivity: 1.0, pointer: false, curve: false, kinds: {} };
  for (const a of ACTIONS) cfg.buttons[a.id] = a.bind ? { ...a.bind } : null;
  for (const a of AXES) cfg.axes[a.id] = { ...a.bind };
  return cfg;
}
function loadConfig() {
  const cfg = defaultConfig();
  try {
    const saved = JSON.parse(localStorage.getItem(CONFIG_KEY) || "null");
    if (saved && saved.version >= 1 && saved.version <= 4) {
      for (const a of ACTIONS) if (a.id in (saved.buttons || {})) cfg.buttons[a.id] = saved.buttons[a.id];
      for (const a of AXES) if (saved.axes && saved.axes[a.id]) cfg.axes[a.id] = saved.axes[a.id];
      for (const k of saved.version === 1 ? ["deadzone", "burner"] : ["deadzone", "burner", "sensitivity"]) if (typeof saved[k] === "number") cfg[k] = saved[k];
      if ((saved.version < 3 && saved.deadzone === 0.15) || (saved.version === 3 && saved.deadzone === 0.05)) cfg.deadzone = defaultConfig().deadzone;
      for (const k of ["pointer", "curve"]) if (typeof saved[k] === "boolean") cfg[k] = saved[k];
      if (saved.kinds && typeof saved.kinds === "object") cfg.kinds = { ...saved.kinds };
    }
  } catch (e) { /* defaults */ }
  return cfg;
}
function saveConfig(cfg) {
  try { localStorage.setItem(CONFIG_KEY, JSON.stringify(cfg)); } catch (e) { /* not kept, still used */ }
}

// A gamepad's thumbstick (the user, 2026-12-24: "Gamepads are not fun in the game, so I have written a calibration
// profile for each. it should not change keyboard or normal joystick input but if it's a gamepad it should use these
// calibrations"; their handoff and two measured profiles, a Logitech F310 in Chrome: left-right and up-down, both
// flown with the final values).  The games are tuned for a stick-and-rudder joystick: a thumbstick's short travel
// slams the ship over.  The response: nothing inside the dead zone, then the travel up to `reach` as u in 0..1 and
// (1 - expo) u + expo u^3 of the full turn -- a soft centre, the full turn still at the rim.  The two axes steer
// together, so it is the distance from the centre that is shaped and the direction kept (the handoff: each axis
// alone distorts the diagonals).  The dead zone is the page's own, the Dead zone slider's 4% (the profiles measured
// 5.7% across and 3.1% along; the user, 2026-12-24: "I do think we want our deadzone to remain at 3-4%").  max is 1, not the profiles' 0.8: these games' turn rates are part of their design
// (the handoff's rule), so full stick stays the game's own full turn; the Stick sensitivity slider is after it as
// before.  No ramp (ramp_s 0 in both).  Only a gamepad's flying goes through it (isGamepad below): a joystick, the
// keyboard, the menus' pointer and the games flown by arrow keys are as they were.
export const PAD_PROFILE = { dead: 0.04, reach: 0.98, expo: 0.7, max: 1 };
export function padShape(x, y, p = PAD_PROFILE) {
  const r = Math.hypot(x, y);
  if (!(r > 0)) return { x: 0, y: 0 };
  const cx = x / r, cy = y / r;
  const d = Math.min(p.dead, p.reach - 0.01);
  if (r <= d) return { x: 0, y: 0 };
  const u = Math.min(1, (r - d) / (p.reach - d));
  const out = p.max * ((1 - p.expo) * u + p.expo * u * u * u);
  return { x: cx * out, y: cy * out };
}
// Which response a controller gets, decided per controller (a gamepad and a flight stick may both be plugged in):
// the player's choice for it if they made one, else the browser's standard layout says gamepad; anything else keeps
// the joystick's straight line.
// (the user, 2026-12-24: "for the saitek and other normal stick and rudder controls it shouldn't be affected by the
// gamepad curves I mesaured on the logitech gamepad": a flight stick has no standard layout in the browsers, and one
// that names itself a stick, a HOTAS, a throttle, pedals or a wheel, or is a flight-stick maker's, is a joystick
// whatever the layout says)
const STICK_NAME = /saitek|thrustmaster|\bch products|virpil|vkb|winwing|turtle beach velocity|joystick|flight|hotas|throttle|rudder|pedal|wheel|yoke|\bstick\b|extreme 3d|wingman|sidewinder|t\.?16000|x5[256]|x-?5[256]|warthog/i;
export function isGamepad(pad, kinds) {
  const k = kinds && kinds[pad.id];
  return k === "gamepad" ? true : k === "joystick" ? false : pad.mapping === "standard" && !STICK_NAME.test(pad.id || "");
}

const padKey = (pad) => `${pad.index}:${pad.id}`;
const clamp = (v, lo, hi) => (v < lo ? lo : v > hi ? hi : v);
function pads() {
  let list = [];
  try { list = Array.from(navigator.getGamepads ? navigator.getGamepads() : []).filter((p) => p && p.connected); }
  catch (e) { /* none of the browser's */ }
  // (and the pads the page reads itself over USB, after a scan: usbpad.js)
  return list.concat(usbPads());
}

// Wing Commander II turns in steps by how far the pointer is from the middle
// of its view: step 1, 2, ... begins at steps[0], steps[1], ... and the last
// and fastest, worth `top`, is the view's edge (`reach` from the middle,
// taken from `edge` before it; a small view has no room for the later
// steps).  The stick asks for a share v (-1..1) of the full turn and gets
// the step nearest to it, with the pointer in the middle of that step's
// band: a stick at rest is no turn at all in any cockpit, and the same
// stick is the same turn in a cockpit with a large window and a small one.
// A stick that is not at rest is step 1 at least: the dead zone before it
// is the page's (the nearest step alone made another of half a step).
export function stepped(v, steps, reach, edge, top) {
  const inside = steps.filter((from) => from < reach - edge).length;
  const worth = (n) => (n > inside ? top : n);     // 0: no turn, 1..inside, inside + 1: the edge
  const want = Math.abs(v) * top;
  let best = 0;
  for (let n = 1; n <= inside + 1; n++) if (Math.abs(worth(n) - want) < Math.abs(worth(best) - want)) best = n;
  if (best === 0) {
    if (v === 0) return 0;
    best = 1;
  }
  if (best > inside) return Math.sign(v) * reach;
  const from = steps[best - 1];
  const to = Math.min(reach - edge, best < steps.length ? steps[best] : from + 2 * (from - (steps[best - 2] || 0)));
  return Math.sign(v) * (from + to) / 2;
}

// initControls wires the controller picker and the mapping table (elements
// by id, see index.html) and starts polling.  `host` supplies:
//   module():  the running emulator's Module, or null
//   pointer(): the game's steering pointer {x, y, rx, ry} as fractions of the
//              mouse range (neutral point and reach), or null for the centre;
//              with stepsX / stepsY / edgeX / edgeY / top for a game that
//              turns in steps (see stepped below)
//   log(line)
//   onAction(id, down): an action of the page's own (no key), such as voice
//              push to talk, pressed or released (optional)
//   directStick(): the emulator steers the game itself and takes the stick as it is (wc_web_stick: TIE Fighter)
//   rollKeys(): the game's roll keys, { left, right } (KEY names), when not , and .
//   actionKeys(id), actionLabel(id): an action's keys and its name in the game, when not ACTIONS' (null: those)
//   fireByMouse(): the guns are the mouse's left button in flight
//   stickKeys(): a game flown by its arrow keys, { left, right, up, down } (KEY names) and `at`, the share of the
//              stick's travel that presses them: the stick presses them in flight and the D-pad everywhere (null: none)
//              (the stick only when the pad is not on the game port, the D-pad always), `roll` true when the roll
//              axis still presses host.rollKeys() (Terminal Velocity's Home and PgUp; Raptor has none)
//   inFlight(M): whether the game is in flight, for a game the emulator's Wing Commander hook does not see
//   builtIn(): whether the game reads a joystick itself (pads are offered
//              "built in" too)
//   builtInHint(): what a built-in pad does in this game, when not Wing Commander's (null: WC's)
//   noneChoices(): the entries for no controller, [{ value, label, picked, title? }], when not the one "Keyboard + mouse"
//              (Privateer's two: its pointer shown or not; Wing Commander 1's: its turns as the arrows say, or its own keyboard);
//              pickNone(value): one of them picked
//   joystickPort(): null before the launch, then whether it put the game
//              port in (a built-in pad was chosen then)
export function initControls(host) {
  const $ = (id) => document.getElementById(id);
  let cfg = loadConfig();
  let choice = null;            // padKey of this window's controller, NONE, or null (nothing chosen yet)
  // (host.storageSuffix: the split screen's two games share their tab's sessionStorage, each its own choice)
  const choiceKey = CHOICE_KEY + (host.storageSuffix || "");
  try { choice = sessionStorage.getItem(choiceKey); } catch (e) { /* per page load then */ }
  let capture = null;           // { kind: "button" | "axis", id, axes: [...], down: Set } while remapping
  let listed = "";              // the controllers the picker currently shows
  const held = new Map();       // action id -> true while its keys are down
  const heldKeys = new Map();   // action id -> the keys pressed for it (let go as they were pressed)
  let rollHeld = null;          // "left" | "right" | null
  const stickHeld = new Set();  // the arrow keys the stick or the D-pad holds down (host.stickKeys)
  let clickHeld = false;
  let fireClickHeld = false;    // (the guns held as the mouse's button: host.fireByMouse)
  let lastPointer = { x: -1, y: -1, at: 0 };
  let lastJoy = { x: 0, y: 0, b: 0, at: 0 };  // what the game port's stick was last told
  let menu = { x: 0.5, y: 0.5, wasFlight: false, at: 0 };
  const others = new Map();     // padKey -> time another window last claimed it
  let channel = null;
  try {
    channel = new BroadcastChannel("wcpad");
    channel.onmessage = (ev) => {
      const m = ev.data || {};
      if (m.t === "claim" && m.key) others.set(m.key, Date.now());
      else if (m.t === "release" && m.key) others.delete(m.key);
    };
  } catch (e) { /* no coordination between windows */ }
  let lastClaim = 0;
  let told = { M: null, off: false, joyM: null, joy: false };   // what the emulator was last told: the crosshair, the port

  const selected = () => (choice && choice !== NONE ? pads().find((p) => padKey(p) === padOf(choice)) || null : null);
  // (no controller: one entry, or a game's several, which differ in something else: Privateer's pointer)
  const noneChoices = () => (host.noneChoices && host.noneChoices()) || [{ value: NONE, label: "Keyboard + mouse", picked: true }];
  const offered = () => !!(host.builtIn && host.builtIn());
  // Built in, and the port is there: the pad is the game's joystick.
  const onPort = () => isBuiltIn(choice) && offered() && !!host.joystickPort && host.joystickPort() === true;
  const usedElsewhere = (key) => (Date.now() - (others.get(key) || 0)) < 5000;

  function choose(key, how) {
    if (key === choice) return;
    if (choice && choice !== NONE && channel && padOf(choice) !== padOf(key)) channel.postMessage({ t: "release", key: padOf(choice) });
    releaseAll();
    choice = key;
    try { if (key) sessionStorage.setItem(choiceKey, key); else sessionStorage.removeItem(choiceKey); } catch (e) { /* fine */ }
    capture = null;
    lastClaim = 0;
    listed = "";
    if (key && key !== NONE) host.log(`controller: ${padOf(key).slice(padOf(key).indexOf(":") + 1)}${isBuiltIn(key) ? " (built in)" : ""} ${how}`);
    render();
  }

  // -- the picker and the mapping table ----------------------------------------

  function bindingText(b) {
    if (!b) return "not set";
    if (b.button !== undefined) return `${BUTTON_NAMES[b.button] || "Button " + b.button}`;
    return `${AXIS_NAMES[b.axis] || "Axis " + b.axis} ${b.dir < 0 ? "−" : "+"}`;
  }
  const signatureOf = (list) => list.map(padKey).join("|") + "/" + choice + "/" + offered() + "/" + list.map((p) => usedElsewhere(padKey(p))).join("") +
    "/" + noneChoices().map((c) => c.value + (c.picked ? "*" : "")).join(",");
  const sameBind = (a, b) => !!a && !!b && (a.button !== undefined ? a.button === b.button : a.axis === b.axis && a.dir === b.dir);
  function render() {
    const sel = $("padSelect");
    const list = pads();
    const signature = signatureOf(list);
    if (signature !== listed) {
      listed = signature;
      sel.innerHTML = "";
      const add = (value, text, title) => { const o = document.createElement("option"); o.value = value; o.textContent = text; if (title) o.title = title; sel.appendChild(o); };
      for (const c of noneChoices()) add(c.value, c.label, c.title);
      for (const p of list) {
        const busy = usedElsewhere(padKey(p)) ? " (in use in another window)" : "";
        add(padKey(p), `${p.index + 1}: ${p.id}${busy}`);
        if (offered()) add(BUILT_IN + padKey(p), `Built in: ${p.index + 1}: ${p.id}${busy}`);
      }
      // (A pad picked built in for a game that has no joystick of its own
      // is that game's mouse and keyboard.)
      const shown = isBuiltIn(choice) && !offered() ? padOf(choice) : choice;
      if (shown && shown !== NONE && !list.some((p) => padKey(p) === padOf(shown))) {
        add(shown, `${isBuiltIn(shown) ? "Built in: " : ""}${padOf(shown).slice(padOf(shown).indexOf(":") + 1)} (not connected)`);
      }
      const none = noneChoices().find((c) => c.picked) || noneChoices()[0];
      sel.value = shown && shown !== NONE ? shown : none.value;
    }
    const pad = selected();
    const builtIn = isBuiltIn(choice) && offered();
    $("padHint").textContent = pad
      ? (builtIn && host.joystickPort && host.joystickPort() === false
          ? "Built in: the game looks for a joystick when it starts, so this pad is its joystick from the next launch; until then it is its mouse and keyboard."
          : builtIn
          ? (host.builtInHint && host.builtInHint()) || "Built in: the game reads this pad as the joystick on its game port, its own way: button 1 fires the guns, both buttons a missile; hold button 2 and move the stick to roll and change speed, double-click it for the afterburner. The other buttons still press their keys."
          : pad.mapping === "standard" ? "Using the standard gamepad layout; change any button or axis below."
                                       : "This controller does not report the standard layout: check the buttons and axes below.")
      : (list.length ? "Pick a controller, or press one of its buttons while this window has the focus."
                     : "No controller seen yet: plug one in and press one of its buttons." +
                       (usbScanOffered() ? " One that still does not show (an Xbox 360-style pad, such as a Logitech with its switch on X): Scan for joysticks." : ""));

    const rows = [];
    for (const a of AXES) {
      const b = cfg.axes[a.id];
      const busy = capture && capture.kind === "axis" && capture.id === a.id;
      rows.push(`<tr><td>${a.label}</td><td>${busy ? "move that stick…" : (AXIS_NAMES[b.axis] || "Axis " + b.axis)}</td>` +
                `<td><label class="check"><input type="checkbox" data-invert="${a.id}"${b.invert ? " checked" : ""}> invert</label></td>` +
                `<td><button type="button" class="secondary" data-axis="${a.id}">${busy ? "Cancel" : "Change"}</button></td></tr>`);
    }
    for (const a of ACTIONS) {
      const b = cfg.buttons[a.id];
      const busy = capture && capture.kind === "button" && capture.id === a.id;
      // Greyed: the joystick's buttons but for a built-in pad, and with
      // one, an action on the same button (the game has it).
      const off = a.port ? !builtIn : builtIn && !a.port && [cfg.buttons.joy1, cfg.buttons.joy2].some((j) => sameBind(j, b));
      const why = a.port ? "Only for a pad picked built in" : "The joystick's button here: the game has it";
      const dis = a.port && off ? " disabled" : "";
      rows.push(`<tr${off ? ` class="off" title="${why}"` : ""}><td>${actionLabelOf(host, a)}</td><td>${busy ? "press a button…" : bindingText(b)}</td><td></td>` +
                `<td><button type="button" class="secondary" data-button="${a.id}"${dis}>${busy ? "Cancel" : "Change"}</button>` +
                (b && !busy ? ` <button type="button" class="secondary" data-clear="${a.id}"${dis}>Clear</button>` : "") + `</td></tr>`);
    }
    $("padRows").innerHTML = rows.join("");
    for (const [id, key, scale] of [["padSensitivity", "sensitivity", 100], ["padDeadzone", "deadzone", 100], ["padBurner", "burner", 100]]) {
      $(id).value = String(Math.round(cfg[key] * scale));
      $(id + "Value").textContent = `${Math.round(cfg[key] * scale)}%`;
    }
    $("padPointer").checked = cfg.pointer;
    $("padCurve").checked = cfg.curve;
    // (a gamepad's response has its own curve: the joystick's is not added to it; the dead zone is the slider's for both)
    const kindSel = $("padKind");
    if (kindSel) {
      const p = selected();
      kindSel.disabled = !p;
      kindSel.value = (p && cfg.kinds[p.id]) || "auto";
      const auto = kindSel.querySelector('option[value="auto"]');
      if (auto) auto.textContent = p ? `Auto (${isGamepad(p, {}) ? "gamepad" : "joystick"})` : "Auto";
      const gp = !!p && isGamepad(p, cfg.kinds);
      $("padCurve").disabled = gp;
    }
  }

  $("padSelect").addEventListener("change", (e) => {
    const v = e.target.value;
    if (noneChoices().some((c) => c.value === v)) {
      if (host.pickNone) host.pickNone(v);
      choose(NONE, "selected");
      listed = "";
      render();
    } else choose(v, "selected");
  });
  $("padRows").addEventListener("click", (e) => {
    const t = e.target;
    if (!(t instanceof HTMLElement)) return;
    const start = (kind, id) => {
      const pad = selected();
      if (capture && capture.kind === kind && capture.id === id) capture = null;
      else if (pad) capture = { kind, id, axes: Array.from(pad.axes), down: new Set(pad.buttons.map((b, i) => (b.pressed ? i : -1)).filter((i) => i >= 0)) };
      render();
    };
    if (t.dataset.axis) start("axis", t.dataset.axis);
    else if (t.dataset.button) start("button", t.dataset.button);
    else if (t.dataset.clear) { cfg.buttons[t.dataset.clear] = null; saveConfig(cfg); releaseAll(); render(); }
  });
  $("padRows").addEventListener("change", (e) => {
    const t = e.target;
    if (t instanceof HTMLInputElement && t.dataset.invert) { cfg.axes[t.dataset.invert].invert = t.checked; saveConfig(cfg); }
  });
  for (const [id, key] of [["padSensitivity", "sensitivity"], ["padDeadzone", "deadzone"], ["padBurner", "burner"]]) {
    $(id).addEventListener("input", (e) => { cfg[key] = Number(e.target.value) / 100; $(id + "Value").textContent = `${e.target.value}%`; saveConfig(cfg); });
  }
  $("padPointer").addEventListener("change", (e) => { cfg.pointer = e.target.checked; saveConfig(cfg); });
  $("padCurve").addEventListener("change", (e) => { cfg.curve = e.target.checked; saveConfig(cfg); });
  if ($("padKind")) $("padKind").addEventListener("change", (e) => {
    const p = selected();
    if (!p) return;
    if (e.target.value === "auto") delete cfg.kinds[p.id]; else cfg.kinds[p.id] = e.target.value;
    saveConfig(cfg);
    host.log(`controller: ${p.id} flies as a ${isGamepad(p, cfg.kinds) ? "gamepad (soft centre)" : "joystick (straight line)"}`);
    render();
  });
  $("padReset").addEventListener("click", () => { cfg = defaultConfig(); saveConfig(cfg); capture = null; releaseAll(); render(); });
  // Scan for joysticks: offered only where the browser leaves some pads out (a
  // Mac: usbpad.js), and nothing of it runs until it is pressed.  A pad it
  // finds becomes this window's controller unless one that is there is chosen.
  const scan = $("padScan");
  if (scan) {
    scan.hidden = !usbScanOffered();
    scan.addEventListener("click", async () => {
      const state = $("padScanState");
      scan.disabled = true;
      state.textContent = "Scanning…";
      let r;
      try { r = await scanUsbPads(); } catch (e) { r = { added: [], message: `The scan failed: ${(e && e.message) || e}` }; }
      scan.disabled = false;
      state.textContent = r.message;
      host.log(`controller scan: ${r.message}`);
      listed = "";
      const found = usbPads().find((p) => r.added.includes(p.id));
      if (found && !selected()) choose(padKey(found), "found by the scan");
      else render();
    });
  }

  // -- reading the controller ---------------------------------------------------

  const shaped = (v) => {                      // dead zone, then the rest of the travel rescaled to 0..1 (and squared)
    const d = cfg.deadzone;
    const m = Math.abs(v);
    if (m <= d) return 0;
    const r = Math.min(1, (m - d) / (1 - d));
    return Math.sign(v) * (cfg.curve ? r * r : r);
  };
  const axisValue = (pad, id) => {
    const b = cfg.axes[id];
    const v = shaped(pad.axes[b.axis] || 0);
    return b.invert ? -v : v;
  };
  function buttonValue(pad, b) {              // 0..1: how far the bound button (or axis) is pressed
    if (!b) return 0;
    if (b.button !== undefined) { const x = pad.buttons[b.button]; return x ? (x.value || (x.pressed ? 1 : 0)) : 0; }
    return Math.max(0, (pad.axes[b.axis] || 0) * (b.dir < 0 ? -1 : 1));
  }

  function sendKeys(M, names, down) { for (const n of names) M._wc_web_key(KEY[n], down ? 1 : 0); }
  function releaseAll() {
    const M = host.module();
    if (M && M._wc_web_key) {
      for (const a of ACTIONS) if (held.get(a.id)) sendKeys(M, heldKeys.get(a.id) || actionKeysOf(host, a), false);
      if (rollHeld) sendKeys(M, [rollKeysOf(host)[rollHeld]], false);
      if (clickHeld) M._wc_web_mouse_button(0, 0);
      if (fireClickHeld) M._wc_web_mouse_button(0, 0);
      if (stickHeld.size) sendKeys(M, Array.from(stickHeld), false);
    }
    held.clear(); rollHeld = null; clickHeld = false; fireClickHeld = false; stickHeld.clear();
    lastJoy = { x: 0, y: 0, b: 0, at: 0 };
  }

  function capturing(pad) {
    if (capture.kind === "button") {
      const i = pad.buttons.findIndex((b, n) => b.pressed && !capture.down.has(n));
      if (i >= 0) cfg.buttons[capture.id] = { button: i };
      else {
        const a = pad.axes.findIndex((v, n) => Math.abs(v - (capture.axes[n] || 0)) > 0.6);
        if (a < 0) { for (const n of Array.from(capture.down)) if (!pad.buttons[n] || !pad.buttons[n].pressed) capture.down.delete(n); return; }
        cfg.buttons[capture.id] = { axis: a, dir: pad.axes[a] - (capture.axes[a] || 0) < 0 ? -1 : 1 };
      }
    } else {
      const a = pad.axes.findIndex((v, n) => Math.abs(v - (capture.axes[n] || 0)) > 0.6);
      if (a < 0) return;
      cfg.axes[capture.id].axis = a;
    }
    capture = null;
    saveConfig(cfg);
    render();
  }

  function drive(pad, M, now) {
    // (a game whose flight the emulator's Wing Commander hook does not see says so: host.inFlight, Terminal Velocity's)
    const flying = host.inFlight ? !!host.inFlight(M) : M._wc_web_in_flight() !== 0;
    const port = onPort() && !!M._wc_web_joy;
    let yaw = axisValue(pad, "yaw");
    // Pitch: positive raises the nose.  The game turns towards its pointer,
    // so the nose comes up when the pointer is above the neutral point
    // (checked on screen against the carrier, not just in the game's vectors).
    const pitchOf = (id) => { const b = cfg.axes[id]; const v = shaped(pad.axes[b.axis] || 0); return b.invert ? v : -v; };
    let pitch = clamp(pitchOf("pitch") + pitchOf("pitch2"), -1, 1);
    if (isGamepad(pad, cfg.kinds)) {
      // (a gamepad's thumbstick: its own response, the two axes together -- padShape above; the dead zone the
      // slider's, the joystick's curve not in it)
      const raw = (id, sign) => { const b = cfg.axes[id]; return (pad.axes[b.axis] || 0) * (b.invert ? -sign : sign); };
      const s = padShape(clamp(raw("yaw", 1), -1, 1), clamp(raw("pitch", -1) + raw("pitch2", -1), -1, 1), { ...PAD_PROFILE, dead: cfg.deadzone });
      yaw = s.x; pitch = s.y;
    }
    const roll = axisValue(pad, "roll");
    // (the arrows of a game flown by them: the stick's only off the game port, the D-pad's also on it)
    const skAll = host.stickKeys ? host.stickKeys() : null;
    const sk = port ? null : skAll;
    let x, y, refresh;
    if (port) {
      // The game port's stick, -1..1: right, and back (towards the pilot),
      // which raises the nose, are positive.  The game reads it everywhere,
      // the menus too (its pointer), so the page leaves the mouse alone.
      const jx = clamp(yaw * cfg.sensitivity, -1, 1);
      const jy = clamp(pitch * cfg.sensitivity, -1, 1);
      const jb = (buttonValue(pad, cfg.buttons.joy1) >= 0.5 ? 1 : 0) | (buttonValue(pad, cfg.buttons.joy2) >= 0.5 ? 2 : 0);
      if (Math.abs(jx - lastJoy.x) > 0.001 || Math.abs(jy - lastJoy.y) > 0.001 || jb !== lastJoy.b || now - lastJoy.at > 200) {
        M._wc_web_joy(jx, jy, jb);
        lastJoy = { x: jx, y: jy, b: jb, at: now };
      }
    } else if (flying && host.directStick && host.directStick() && M._wc_web_stick) {
      // A game the emulator steers itself (TIE Fighter: wcnet_tie_controls.cpp): the stick as it is, right and
      // climbing positive, said every frame (the emulator lets a stick that stops saying go back to the middle).
      M._wc_web_stick(clamp(yaw * cfg.sensitivity, -1, 1), clamp(pitch * cfg.sensitivity, -1, 1));
      refresh = 1e9;
      x = lastPointer.x; y = lastPointer.y;
      menu.wasFlight = true;
    } else if (flying && sk) {
      // (a game flown by its arrows: the stick presses them, below; the pointer stays)
      x = lastPointer.x; y = lastPointer.y; refresh = 1e9;
      menu.wasFlight = true;
    } else if (flying) {
      const p = host.pointer() || { x: 0.5, y: 0.5, rx: 0.5, ry: 0.5 };
      if (p.stepsX) {
        x = p.x + stepped(yaw * cfg.sensitivity, p.stepsX, p.rx, p.edgeX, p.top);
        y = p.y - stepped(pitch * cfg.sensitivity, p.stepsY, p.ry, p.edgeY, p.top);
      } else {
        x = p.x + yaw * p.rx * cfg.sensitivity;
        y = p.y - pitch * p.ry * cfg.sensitivity;
      }
      refresh = 200;             // the game re-centres the pointer by itself now and then
      menu.wasFlight = true;
    } else {
      // Menus and the barracks: the stick moves the pointer like a mouse.
      if (menu.wasFlight) { menu.x = 0.5; menu.y = 0.5; menu.wasFlight = false; }
      const dt = Math.min(0.1, (now - (menu.at || now)) / 1000);
      const rawX = shaped(pad.axes[cfg.axes.yaw.axis] || 0);
      const rawY = clamp(shaped(pad.axes[cfg.axes.pitch.axis] || 0) + shaped(pad.axes[cfg.axes.pitch2.axis] || 0), -1, 1);
      menu.x = clamp(menu.x + rawX * 0.6 * dt, 0, 1);
      menu.y = clamp(menu.y + rawY * 0.6 * dt, 0, 1);
      x = menu.x; y = menu.y; refresh = 1e9;
    }
    menu.at = now;
    if (!port && (Math.abs(x - lastPointer.x) > 0.001 || Math.abs(y - lastPointer.y) > 0.001 || now - lastPointer.at > refresh)) {
      M._wc_web_pointer(x, y);
      lastPointer = { x, y, at: now };
    }
    // A game flown by its arrow keys (host.stickKeys: Raptor): in flight the stick holds them down past `at` of its
    // travel (right and down the screen positive, as in the menus), the D-pad (the standard layout's 12-15) everywhere.
    const arrows = new Set();
    if (skAll) {
      const dpad = (i) => !!(pad.buttons[i] && pad.buttons[i].pressed);
      const sx = flying && sk ? axisValue(pad, "yaw") : 0;
      const sy = flying && sk ? clamp(shaped(pad.axes[cfg.axes.pitch.axis] || 0) + shaped(pad.axes[cfg.axes.pitch2.axis] || 0), -1, 1) : 0;
      if (sx < -skAll.at || dpad(14)) arrows.add(skAll.left); else if (sx > skAll.at || dpad(15)) arrows.add(skAll.right);
      if (sy < -skAll.at || dpad(12)) arrows.add(skAll.up); else if (sy > skAll.at || dpad(13)) arrows.add(skAll.down);
    }
    for (const k of Array.from(stickHeld)) if (!arrows.has(k)) { sendKeys(M, [k], false); stickHeld.delete(k); }
    for (const k of arrows) if (!stickHeld.has(k)) { sendKeys(M, [k], true); stickHeld.add(k); }
    const wantRoll = flying && (!skAll || skAll.roll) && Math.abs(roll) > 0.5 ? (roll < 0 ? "left" : "right") : null;
    if (wantRoll !== rollHeld) {
      if (rollHeld) sendKeys(M, [rollKeysOf(host)[rollHeld]], false);
      if (wantRoll) sendKeys(M, [rollKeysOf(host)[wantRoll]], true);
      rollHeld = wantRoll;
    }
    const joyButtons = port ? [cfg.buttons.joy1, cfg.buttons.joy2] : [];
    for (const a of ACTIONS) {
      if (a.port) continue;
      const v = joyButtons.some((j) => sameBind(j, cfg.buttons[a.id])) ? 0 : buttonValue(pad, cfg.buttons[a.id]);
      // An analog trigger has to be nearly all the way down (the afterburner
      // drinks fuel); letting go needs a little less, so it does not flutter.
      const on = a.analog ? cfg.burner : 0.5;
      const down = held.get(a.id) ? v > on - 0.1 : v >= on;
      if (down !== !!held.get(a.id)) {
        if (a.id === "guns" && host.fireByMouse && host.fireByMouse() && (flying || fireClickHeld)) {
          // (a game whose guns are the mouse's button in flight: TIE Fighter)
          M._wc_web_mouse_button(0, down ? 1 : 0);
          fireClickHeld = down;
        } else {
          const keys = (!down && heldKeys.get(a.id)) || actionKeysOf(host, a);
          if (keys.length) sendKeys(M, keys, down); else if (host.onAction) host.onAction(a.id, down);
          if (down) heldKeys.set(a.id, keys); else heldKeys.delete(a.id);
        }
        held.set(a.id, down);
      }
      if (a.click) {
        const click = down && !flying && !port;
        if (click !== clickHeld) { M._wc_web_mouse_button(0, click ? 1 : 0); clickHeld = click; }
      }
    }
  }

  function tick() {
    const now = performance.now();
    const list = pads();
    // The page says which controller is this window's (the split screen's two games: the first pad the left
    // pilot's, the second the right's -- host.autoPad), or nothing chosen in this window yet: the first controller
    // that presses a button while the window has the focus becomes its controller.
    const wanted = host.autoPad ? host.autoPad(list) : undefined;
    if (wanted !== undefined) {
      if (wanted !== choice) choose(wanted, "the split screen's");
    } else if (choice === null && document.hasFocus()) {
      const p = list.find((q) => !usedElsewhere(padKey(q)) && q.buttons.some((b) => b.pressed));
      if (p) choose(padKey(p), "picked up from its button press");
    }
    const pad = selected();
    if (channel && choice && choice !== NONE && pad && now - lastClaim > 2000) { channel.postMessage({ t: "claim", key: padOf(choice) }); lastClaim = now; }
    const M = host.module();
    // With a controller chosen in this window the cockpit's crosshair is not
    // drawn (src/cpu/wcnet_hooks.cpp, pointer_off), unless the pilot wants it.
    const off = !!choice && choice !== NONE && !cfg.pointer;
    if (M && M._wc_web_pointer_off && (told.M !== M || told.off !== off)) { M._wc_web_pointer_off(off ? 1 : 0); told = { M, off }; }
    // The game port's stick: only when the launch put the port in (a
    // built-in pad was chosen then), on while that pad is chosen and there.
    if (M && M._wc_web_joystick && host.joystickPort && host.joystickPort() === true) {
      const want = !!pad && onPort();
      if (told.joyM !== M || told.joy !== want) { M._wc_web_joystick(want ? 1 : 0); told.joyM = M; told.joy = want; lastJoy.at = 0; }
    }
    if (pad && capture) capturing(pad);
    else if (pad && M && M._wc_web_key && !capture) drive(pad, M, now);
    else if (held.size || rollHeld || clickHeld) releaseAll();
    if (signatureOf(list) !== listed) render();
  }
  window.addEventListener("gamepadconnected", () => render());
  window.addEventListener("gamepaddisconnected", () => { releaseAll(); render(); });
  window.addEventListener("pagehide", () => { if (channel && choice && choice !== NONE) channel.postMessage({ t: "release", key: padOf(choice) }); });
  render();
  // A timer rather than animation frames: a window that is visible but not
  // focused (the other half of a split screen) must keep reading its controller.
  setInterval(tick, 16);
  // builtIn(): a built-in pad is chosen for a game with a joystick of its
  // own (the launch then puts the game port in); render(): after the game
  // changes, which changes what is offered.
  return { config: () => cfg, choice: () => choice, builtIn: () => isBuiltIn(choice) && offered(), render };
}
