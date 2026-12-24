// The gamepad's stick response (web/gamepad.js padShape, isGamepad): the handoff's acceptance, and a joystick left alone.
//   node scripts/pad-shape-test.mjs
globalThis.localStorage = { getItem: () => null, setItem() {} };
const { padShape, PAD_PROFILE: P, isGamepad } = await import("../web/gamepad.js");
let bad = 0;
const ok = (c, what) => { if (!c) { bad++; console.log("FAIL " + what); } };
const near = (a, b) => Math.abs(a - b) < 1e-9;
ok(padShape(0, 0).x === 0 && padShape(0, 0).y === 0, "shape(0) is 0");
ok(near(padShape(P.reach, 0).x, P.max) && near(padShape(0, P.reach).y, P.max), "shape(reach) is max");
ok(near(padShape(1, 0).x, P.max), "past the reach is max");
ok(P.dead === 0.04 && padShape(P.dead, 0).x === 0 && padShape(0, P.dead).y === 0 && padShape(0, P.dead + 0.01).y > 0 && padShape(P.dead + 0.01, 0).x > 0
   && padShape(0.07, 0, { ...P, dead: 0.1 }).x === 0, "the dead zone: 4%, a circle, the slider's");
for (const a of [0, 0.3, 0.785, 1.2, 2.5]) {
  let last = 0;
  for (let r = 0; r <= 1.0001; r += 0.001) {
    const s = padShape(r * Math.cos(a), r * Math.sin(a)), t = padShape(-r * Math.cos(a), -r * Math.sin(a));
    const m = Math.hypot(s.x, s.y);
    ok(m >= last - 1e-12, `never falls as the push grows (angle ${a}, ${r})`);
    ok(near(s.x, -t.x) && near(s.y, -t.y), "odd");
    if (m > 0) ok(Math.abs(Math.atan2(s.y, s.x) - Math.atan2(Math.sin(a), Math.cos(a))) < 1e-9, "the direction kept");
    last = m;
  }
}
// (half the travel: the soft centre -- under a quarter of the full turn)
ok(padShape(0.5, 0).x < 0.25 && padShape(0.5, 0).x > 0.1, "half stick " + padShape(0.5, 0).x);
ok(isGamepad({ id: "a", mapping: "standard" }, {}) && !isGamepad({ id: "a", mapping: "" }, {}), "auto by the standard layout");
ok(!isGamepad({ id: "a", mapping: "standard" }, { a: "joystick" }) && isGamepad({ id: "b", mapping: "" }, { b: "gamepad" })
   && isGamepad({ id: "b", mapping: "standard" }, { a: "joystick" }), "the player's choice, per controller");
for (const id of ["Saitek X52 Flight Control System (Vendor: 06a3 Product: 075c)", "Saitek Pro Flight Rudder Pedals", "Thrustmaster T.16000M", "Logitech Extreme 3D pro (Vendor: 046d Product: c215)", "CH PRODUCTS CH FIGHTERSTICK USB", "Generic USB Joystick"])
  ok(!isGamepad({ id, mapping: "standard" }, {}) && !isGamepad({ id, mapping: "" }, {}), "a flight stick is a joystick whatever its layout: " + id);
for (const id of ["Logitech Gamepad F310 (STANDARD GAMEPAD Vendor: 046d Product: c21d)", "Xbox 360 Controller (XInput STANDARD GAMEPAD)", "DualSense Wireless Controller (STANDARD GAMEPAD Vendor: 054c Product: 0ce6)", "Mock Pad (STANDARD GAMEPAD)"])
  ok(isGamepad({ id, mapping: "standard" }, {}), "a gamepad: " + id);
console.log(bad ? `PAD SHAPE: ${bad} FAILED` : "PAD SHAPE OK");
process.exit(bad ? 1 : 0);
