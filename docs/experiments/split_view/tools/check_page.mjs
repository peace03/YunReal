// Drives the exported comparison page in headless Chrome (CDP, no window): divider positions, drag, keys, network.
//   node check_page.mjs <chrome.exe> <page.html> <output folder>
import { spawn } from "node:child_process";
import { mkdtempSync, mkdirSync, rmSync, writeFileSync } from "node:fs";
import { tmpdir } from "node:os";
import { join, resolve } from "node:path";
import { pathToFileURL } from "node:url";

const [chrome, page, out] = process.argv.slice(2);
const profile = mkdtempSync(join(tmpdir(), "yr_page_"));
mkdirSync(out, { recursive: true });
const proc = spawn(chrome, ["--headless=new", "--no-first-run", "--remote-debugging-port=0", `--user-data-dir=${profile}`, "about:blank"], { windowsHide: true });
const endpoint = await new Promise((ok) => {
  let text = "";
  proc.stderr.on("data", (d) => { text += d; const m = /ws:\/\/\S+/.exec(text); if (m) ok(m[0]); });
});
const ws = new WebSocket(endpoint);
await new Promise((ok) => (ws.onopen = ok));
let id = 0, session;
const waiting = new Map(), requests = [], errors = [];
ws.onmessage = ({ data }) => {
  const m = JSON.parse(data);
  if (m.id) { m.error ? waiting.get(m.id)[1](new Error(m.error.message)) : waiting.get(m.id)[0](m.result); }
  if (m.method === "Network.requestWillBeSent" && !/^(data|file):/.test(m.params.request.url)) requests.push(m.params.request.url);
  if (m.method === "Runtime.exceptionThrown" || m.method === "Log.entryAdded") errors.push(JSON.stringify(m.params).slice(0, 300));
};
const send = (method, params = {}) => new Promise((ok, no) => {
  waiting.set(++id, [ok, no]);
  ws.send(JSON.stringify({ id, method, params, sessionId: session }));
});
const run = async (expression) => (await send("Runtime.evaluate", { expression, awaitPromise: true, returnByValue: true })).result.value;
const shot = async (name) => writeFileSync(join(out, name + ".png"), Buffer.from((await send("Page.captureScreenshot")).data, "base64"));
const size = (width, height) => send("Emulation.setDeviceMetricsOverride", { width, height, deviceScaleFactor: 1, mobile: false });
const key = async (k, modifiers = 0) => { for (const type of ["keyDown", "keyUp"]) await send("Input.dispatchKeyEvent", { type, key: k, code: k, modifiers }); };
let failed = 0;
const check = (what, ok, got) => { failed += ok ? 0 : 1; console.log(ok ? "ok  " : "FAIL", what, got); };
try {
  const { targetId } = await send("Target.createTarget", { url: "about:blank" });
  session = (await send("Target.attachToTarget", { targetId, flatten: true })).sessionId;
  for (const d of ["Page", "Network", "Runtime", "Log"]) await send(d + ".enable");
  await size(1280, 720);
  await send("Page.navigate", { url: pathToFileURL(resolve(page)).href });
  await run("new Promise(r => document.readyState === 'complete' ? r() : addEventListener('load', r)).then(() => document.fonts.ready).then(() => 1)");
  check("bundled font is used", await run("[...document.fonts].some(f => f.family.includes('YunReal') && f.status === 'loaded')"), "");
  for (const p of [0, 25, 50, 75, 100]) {
    await run(`location.hash = "pos=${p}"; new Promise(r => setTimeout(r, 50))`);
    const got = await run("document.getElementById('handle').getAttribute('aria-valuenow')");
    check(`#pos=${p}`, got === String(p), got);
    await shot(`page_1280x720_${p}`);
  }
  const box = await run("(r => ({x: r.x, y: r.y, w: r.width, h: r.height}))(document.getElementById('stage').getBoundingClientRect())");
  const mouse = (type, share, buttons) => send("Input.dispatchMouseEvent", { type, x: box.x + box.w * share, y: box.y + box.h * 0.3, button: buttons || type === "mouseReleased" ? "left" : "none", buttons, clickCount: 1 });
  await mouse("mousePressed", 0.5, 1);
  await mouse("mouseMoved", 0.2, 1);
  await mouse("mouseReleased", 0.2, 0);
  await mouse("mouseMoved", 0.9, 0);
  check("drag to 20 % and release", Math.abs((await run("pos")) - 20) < 0.2, await run("pos"));
  await key("ArrowRight");
  await key("ArrowRight", 8);
  check("arrow and Shift+arrow", Math.abs((await run("pos")) - 31) < 0.2, await run("pos"));
  check("focus ring after a key", (await run("getComputedStyle(document.getElementById('knob')).outlineStyle")) === "solid", "");
  await shot("page_focus");
  await key("End");
  check("End", (await run("pos")) === 100, await run("pos"));
  await run("document.getElementById('center').click()");
  check("center button", (await run("pos")) === 50, await run("pos"));
  for (const [w, h] of [[1920, 1080], [2560, 1080], [600, 800], [360, 740]]) {
    await size(w, h);
    await run("new Promise(r => requestAnimationFrame(() => requestAnimationFrame(r))).then(() => 1)");
    const over = await run("[document.documentElement.scrollWidth - innerWidth, document.documentElement.scrollHeight - innerHeight]");
    check(`no overflow at ${w}x${h}`, over[0] <= 0 && over[1] <= 0, JSON.stringify(over));
    await shot(`page_${w}x${h}`);
  }
  await size(1280, 720);
  await run("document.getElementById('actual').click()");
  check("actual size", (await run("document.getElementById('stage').clientWidth")) === (await run("document.getElementById('right').naturalWidth")), "");
  check("no network requests", requests.length === 0, requests.join(" "));
  check("no script or CSP errors", errors.length === 0, errors.join(" "));
} finally {
  await send("Browser.close").catch(() => {});
  await new Promise((ok) => (proc.exitCode === null ? proc.on("exit", ok) : ok()));
  rmSync(profile, { recursive: true, force: true, maxRetries: 10, retryDelay: 200 });
}
process.exit(failed ? 1 : 0);
