// N pages of /tv in one room, fighting, WCMIXERSTATS on: the sound buffer's dropouts, each page's speed, long tasks.
// docs/terminalvelocity.md, "Why the sound chattered".  Run by scripts/web-tv-sound.sh: PAGE LOBBY N SECONDS [QUERY] [SLOWER]
import { createRequire } from "node:module";
import fs from "node:fs";
const { chromium } = createRequire(process.env.PLAYWRIGHT_DIR + "/")("playwright");
const [pageUrl, lobby, nArg, secArg, extra = "", thr = "1"] = process.argv.slice(2);
const N = Number(nArg), SEC = Number(secArg), out = process.env.OUT;
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const b = await chromium.launch({ headless: true, executablePath: "/usr/bin/google-chrome",
  args: ["--no-sandbox", "--autoplay-policy=no-user-gesture-required", "--disable-renderer-backgrounding", "--disable-background-timer-throttling", "--disable-backgrounding-occluded-windows"] });
const ps = [];
for (let i = 0; i < N; i++) {
  const ctx = await b.newContext({ viewport: { width: 1280, height: 900 } });
  const page = await ctx.newPage(); const logs = [];
  page.on("console", (m) => logs.push([Date.now(), m.text()]));
  page.on("pageerror", (e) => logs.push([Date.now(), "PAGE ERROR " + e.message]));
  await page.addInitScript(() => {
    window.__long = [];
    new PerformanceObserver((l) => { for (const e of l.getEntries()) window.__long.push([Math.round(e.startTime), Math.round(e.duration)]); }).observe({ type: "longtask", buffered: true });
  });
  const u = new URL(pageUrl);
  u.searchParams.set("server", lobby);
  u.searchParams.set("env.WCNET_LOG", "2"); u.searchParams.set("env.WCMIXERSTATS", "1");
  const fly = i === 0 ? "26:!tvfly=near:7:900,26.5:!tvfire=1" : `26:!tvfly=partner:${i % 2 ? 6 : -6}:1:8,26.5:!tvfire=hold`;
  u.searchParams.set("env.WCNET_KEYSCRIPT", `1:!tvgod=1,${fly}`); u.searchParams.set("env.WCNET_KEYSCRIPT_FROM", "boot");
  for (const kv of extra.split("&").filter(Boolean)) { const [k, v] = kv.split("="); u.searchParams.set(k, v); }
  await page.goto(u.toString());
  await page.waitForFunction(() => !document.getElementById("qPlay").disabled, null, { timeout: 60000 });
  await page.fill("#qCallsign", ["Alpha", "Bravo", "Charlie", "Delta"][i]);
  ps.push({ page, logs, i });
}
for (const p of ps) { await p.page.click("#qPlay"); await sleep(p.i === 0 ? 4000 : 600); }
if (N === 1) await ps[0].page.click("#qNow");
await sleep(35000);
const from = Date.now();
if (Number(thr) > 1) for (const p of ps) { const c = await p.page.context().newCDPSession(p.page); await c.send("Emulation.setCPUThrottlingRate", { rate: Number(thr) }); }
for (const p of ps) p.l0 = await p.page.evaluate(() => performance.now());
await sleep(SEC * 1000);
for (const p of ps) {
  const L = p.logs.filter(([t]) => t >= from).map(([t, s]) => [t, s]);
  let cb = 0, drop = 0, str = 0, least = 1e9;
  for (const [, s] of L) { const m = /mixer: (\d+) callbacks of (\d+) samples: (\d+) dropouts, (\d+) stretched, (\d+) overflows; the buffer at least (\d+)/.exec(s); if (m) { cb += +m[1]; drop += +m[3]; str += +m[4]; least = Math.min(least, +m[6]); p.blk = m[2]; } }
  const F = L.map(([t, s]) => { const m = /Terminal Velocity: ([0-9.]+)s: (\d+) frames, flying/.exec(s); return m && [t, +m[1], +m[2]]; }).filter(Boolean);
  const sp = F.length > 2 ? 100000 * (F.at(-1)[1] - F[0][1]) / (F.at(-1)[0] - F[0][0]) : 0;
  const lt = (await p.page.evaluate(() => window.__long)).filter(([s]) => s >= p.l0);
  console.log(`pilot ${p.i + 1}/${N}: dropouts ${drop} of ${cb} blocks (${p.blk}), stretched ${str}, least ${least}; speed ${sp.toFixed(0)}%, game fps ${(F.reduce((a, x) => a + x[2], 0) / F.length).toFixed(0)}; long tasks ${lt.length}, >60ms ${lt.filter((x) => x[1] > 60).length}, max ${Math.max(0, ...lt.map((x) => x[1]))}`);
  fs.writeFileSync(`${out}-p${p.i + 1}.log`, p.logs.map(([t, s]) => `${t - from} ${s}`).join("\n"));
  fs.writeFileSync(`${out}-p${p.i + 1}.long`, JSON.stringify(lt.map(([s, d]) => [Math.round(s - p.l0), d])));
}
await b.close();
