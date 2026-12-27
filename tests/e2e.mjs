// Drives the finished page in a real browser. Needs Playwright with Chromium;
// `make test` does not depend on it. Usage: node tests/e2e.mjs [page.html]
import { createRequire } from "node:module";
import assert from "node:assert/strict";
import { fileURLToPath } from "node:url";

const require = createRequire(import.meta.url);
const { chromium } = require("playwright");
const page_url = "file://" + (process.argv[2] || fileURLToPath(new URL("../dist/index.html", import.meta.url)));
const browser = await chromium.launch();

async function open(options = {}) {
  const page = await browser.newPage({ viewport: { width: 1280, height: 900 }, ...options });
  page.problems = [];
  page.on("pageerror", (e) => page.problems.push(String(e)));
  await page.route(/fonts\.(googleapis|gstatic)\.com/, (r) => r.abort());     // must work offline
  await page.goto(page_url);
  await page.waitForFunction(() => document.getElementById("timeLabel").textContent !== "");
  return page;
}
const check = async (name, fn) => { await fn(); console.log("  ok   " + name); };
const hits = async (p) => Number(/, (\d+) bits/.exec(await p.textContent("#timeLabel"))[1]);

await check("opening flight: left is lost, right lands", async () => {
  const p = await open();
  await p.selectOption("#speed", "10");
  await p.waitForFunction(() => document.getElementById("verdict1").textContent !== "", null, { timeout: 30000 });
  assert.equal(await p.textContent("#verdict0"), "Lost");
  assert.equal(await p.textContent("#verdict1"), "Landed safely");
  assert.equal(await p.textContent("#play"), "Fly again");
  assert.match(await p.textContent("#log0"), /Computer halted/);
  assert.deepEqual(p.problems, []);
  await p.close();
});
await check("clicking a memory bit flips it, ECC repairs it", async () => {
  const p = await open({ reducedMotion: "reduce" });                          // starts paused
  assert.equal(await p.textContent("#play"), "Play");
  await p.locator("#rate").fill("0");
  await p.locator("#time").fill("2");                                         // booting would erase the flip
  const before = await hits(p);
  await p.locator("#memory").scrollIntoViewIfNeeded();
  const box = await p.locator("#memory").boundingBox();
  await p.mouse.move(box.x + box.width * 0.2, box.y + box.height * 0.27);
  assert.match(await p.textContent("#probe"), /Address 0x21/);
  await p.mouse.down(); await p.mouse.up();
  assert.equal(await hits(p), before + 1);
  await p.selectOption("#speed", "10");
  await p.click("#play");
  await p.waitForFunction(() => /corrected ×1/.test(document.getElementById("log1").textContent), null, { timeout: 20000 });
  assert.deepEqual(p.problems, []);
  await p.close();
});
await check("rewind, profile change, single step and new run", async () => {
  const p = await open({ reducedMotion: "reduce" });
  await p.locator("#time").fill("12");
  assert.match(await p.textContent("#timeLabel"), /^Time 12\.0 s/);
  const later = await hits(p);
  await p.locator("#time").fill("3");
  assert.match(await p.textContent("#timeLabel"), /^Time 3\.0 s/);
  assert.ok(await hits(p) < later);
  await p.click("#cycle");
  await p.selectOption("#profile0", "watchdog");
  assert.match(await p.textContent("#timeLabel"), /^Time 0\.0 s/);
  assert.match(await p.textContent("#look0"), /Watchdog/);
  await p.click("#fresh");
  await p.waitForFunction(() => !/^Time 0\.0/.test(document.getElementById("timeLabel").textContent));
  assert.equal(await p.locator("#opening").isVisible(), false);
  assert.deepEqual(p.problems, []);
  await p.close();
});
await check("Thai interface", async () => {
  const p = await open({ reducedMotion: "reduce" });
  await p.click("#lang");
  assert.equal(await p.evaluate(() => document.documentElement.lang), "th");
  const untranslated = await p.evaluate(() => {
    const gaps = [];
    const walk = (a, b, at) => { for (const k in a) if (typeof a[k] === "object") walk(a[k], b[k] || {}, at + k + "."); else if (b[k] === undefined) gaps.push(at + k); };
    walk(TEXT.en, TEXT.th, ""); walk(TEXT.th, TEXT.en, "th:");
    return gaps;
  });
  assert.deepEqual(untranslated, []);
  assert.deepEqual(p.problems, []);
  await p.close();
});
await check("no sideways scrolling from phone to desktop, light and dark", async () => {
  for (const width of [360, 768, 1280])
    for (const colorScheme of ["light", "dark"]) {
      const p = await open({ viewport: { width, height: 800 }, colorScheme, reducedMotion: "reduce" });
      assert.ok(await p.evaluate(() => document.documentElement.scrollWidth <= innerWidth), `${width}px ${colorScheme}`);
      assert.deepEqual(p.problems, []);
      await p.close();
    }
});
await browser.close();
