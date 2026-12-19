// Phase B1 소크 테스트(오너: "일정 시간 실행 시 게임이 꺼짐"): 실게임 모드(--bg-input, MCP 아님)로
// 플레이어를 띄워 순간이동(1~6)·드론 투어(g)·달리기/회전·시간대 넘김(T)을 반복하며 N분 연속 실행한다.
// 10초마다 OS 지표(작업 집합/전용 바이트/핸들/스레드/GPU 프로세스 전용 메모리)와 엔진 [soak] 로그
// (YR_RESOURCE_LOG_FRAMES: VK_EXT_memory_budget VRAM, 살아 있는 RHI 텍스처/버퍼/PSO/AS, 바인딩셋 캐시)를 모은다.
// node soak_game.mjs --project <JejuOlle 루트> --minutes 12 --out <디렉터리> [--validation] [--engine-root <엔진 루트>]
import { spawn } from "node:child_process";
import fs from "node:fs";
import path from "node:path";
import { parseArgs } from "node:util";
import { fileURLToPath } from "node:url";
const HERE = path.dirname(fileURLToPath(import.meta.url));
const { values: a } = parseArgs({ options: {
  project: { type: "string" }, minutes: { type: "string", default: "12" }, out: { type: "string" },
  validation: { type: "boolean", default: false }, "log-frames": { type: "string", default: "600" },
  "engine-root": { type: "string" } } }); // 비교용 다른 엔진 체크아웃(예: 수정 전 커밋)
const J = path.resolve(a.project);
const OUT = path.resolve(a.out); fs.mkdirSync(OUT, { recursive: true });
const { playerEnv, resolvePlayer, resolveVulkanSdk } = await import(`file:///${J}/tools/vlm_director/engine.mjs`);
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const { exe, engineRoot } = resolvePlayer(J, { engineRoot: a["engine-root"] });
const logFile = path.join(OUT, "soak_player.log");
const logFd = fs.openSync(logFile, "w");
const env = { ...playerEnv(resolveVulkanSdk()), YR_USER_DATA_DIR: path.join(OUT, "userdata"), YR_RESOURCE_LOG_FRAMES: a["log-frames"] };
const args = ["--project", J, "--bg-input", ...(a.validation ? [] : ["--no-validation"])];
const t0 = Date.now();
const child = spawn(exe, args, { cwd: engineRoot, env, stdio: ["ignore", logFd, logFd], windowsHide: false });
let exitInfo = null;
const exited = new Promise((r) => child.on("close", (code, sig) => { exitInfo = { code, sig, at_s: (Date.now() - t0) / 1000 }; r(); }));
const readLog = () => fs.readFileSync(logFile, "utf8");
const ps = (file, extra) => spawn("powershell", ["-NoProfile", "-ExecutionPolicy", "Bypass", "-File", path.join(HERE, file), "-ProcessId", String(child.pid), ...extra], { stdio: ["pipe", "pipe", "ignore"] });

const samples = [];
const sampler = ps("soak_sampler.ps1", ["-IntervalSec", "10"]);
sampler.stdout.setEncoding("utf8");
let sbuf = "";
sampler.stdout.on("data", (c) => { sbuf += c; let i; while ((i = sbuf.indexOf("\n")) >= 0) { const l = sbuf.slice(0, i).trim(); sbuf = sbuf.slice(i + 1); try { const s = JSON.parse(l); s.t_s = (s.t - t0) / 1000; samples.push(s); } catch {} } });

const inj = ps("soak_inject.ps1", []);
inj.stdout.setEncoding("utf8");
const waiters = []; let ibuf = "";
inj.stdout.on("data", (c) => { ibuf += c; let i; while ((i = ibuf.indexOf("\n")) >= 0) { ibuf = ibuf.slice(i + 1); waiters.shift()?.(); } });
const injReady = new Promise((r) => waiters.push(r));
const send = (line) => new Promise((r) => { waiters.push(r); inj.stdin.write(line + "\n"); });
const vk = (k) => ({ shift: 0x10, space: 0x20 })[k] ?? k.toUpperCase().charCodeAt(0);
const hold = async (ks, ms) => { ks = [].concat(ks); for (const k of ks) await send(`k ${vk(k)} 1`); await sleep(ms); for (const k of ks) await send(`k ${vk(k)} 0`); };
const tap = (k) => hold(k, 120);

const alive = () => exitInfo === null;
let started = false;
for (let i = 0; i < 360 && alive(); i++) { if (/시작:/.test(readLog())) { started = true; break; } await sleep(500); }
await Promise.race([injReady, sleep(20000)]);
const tStart = (Date.now() - t0) / 1000;
const deadline = Date.now() + Number(a.minutes) * 60000;
let actions = 0;
// 한 바퀴(약 70초): 순간이동 6곳 각각에서 달리며 둘러보기(+시간대 넘김 T) + 드론 투어 한 번.
while (alive() && Date.now() < deadline) {
  for (let k = 1; k <= 6 && alive() && Date.now() < deadline; k++) {
    await tap(String(k)); await sleep(5000);
    await hold(["w", "shift"], 2500); await hold("q", 900); await hold("w", 1500); await hold("e", 1800);
    await tap("t"); // 다음 시간대: 낮·노을·밤 조명/창 발광/하늘 전환을 짧은 실행에서도 여러 번 거친다
    actions += 6;
  }
  if (!alive() || Date.now() >= deadline) break;
  await tap("g"); await sleep(15000); await tap("g"); await sleep(6000); actions += 2;
}
const ranOk = alive();
try { inj.stdin.end(); inj.kill(); } catch {}
if (ranOk) { child.kill(); }
await Promise.race([exited, sleep(15000)]);
try { sampler.kill(); } catch {}

const log = readLog();
const soak = [...log.matchAll(/\[soak\] (.*)/g)].map((m) => Object.fromEntries(m[1].trim().split(/\s+/).map((kv) => kv.split("=")).map(([k, v]) => [k, Number(v)])));
const lines = log.split(/\r?\n/);
const errors = lines.filter((l) => /\[error\]|\[critical\]|Unhandled|DeviceLost|DEVICE_LOST|device lost/i.test(l));
const slope = (xs, key) => { // 후반 절반의 분당 증가량(선형 회귀): 누수면 양수로 남는다.
  const pts = xs.filter((s) => Number.isFinite(s[key]) && Number.isFinite(s.t_s)); const h = pts.slice(Math.floor(pts.length / 2));
  if (h.length < 3) return null; const mx = h.reduce((s, p) => s + p.t_s, 0) / h.length, my = h.reduce((s, p) => s + p[key], 0) / h.length;
  const num = h.reduce((s, p) => s + (p.t_s - mx) * (p[key] - my), 0), den = h.reduce((s, p) => s + (p.t_s - mx) ** 2, 0);
  return den > 0 ? +(num / den * 60).toFixed(3) : null; };
const first = samples.find((s) => s.t_s >= tStart + 60) ?? samples[0], last = samples.at(-1);
const summary = {
  started, crashed_or_exited_early: !ranOk, exit: exitInfo, minutes_requested: Number(a.minutes), driven_s: +(((ranOk ? Date.now() : t0 + exitInfo.at_s * 1000) - t0) / 1000 - tStart).toFixed(1),
  actions, os_samples: samples.length, engine_samples: soak.length, error_lines: errors.length, error_sample: errors.slice(0, 8),
  os_first_after_60s: first, os_last: last, engine_first: soak[1] ?? soak[0], engine_last: soak.at(-1),
  slope_per_min_second_half: { ws_mb: slope(samples, "ws_mb"), private_mb: slope(samples, "private_mb"), handles: slope(samples, "handles"), gpu_dedicated_mb: slope(samples, "gpu_dedicated_mb") },
};
fs.writeFileSync(path.join(OUT, "soak_os.csv"), "t_s,ws_mb,private_mb,handles,threads,gpu_dedicated_mb\n" + samples.map((s) => [s.t_s.toFixed(1), s.ws_mb, s.private_mb, s.handles, s.threads, s.gpu_dedicated_mb].join(",")).join("\n") + "\n");
const keys = ["frame", "vram_mb", "budget_mb", "textures", "buffers", "pipelines", "accel", "binding_sets", "cpu_ms", "gpu_ms"];
fs.writeFileSync(path.join(OUT, "soak_engine.csv"), keys.join(",") + "\n" + soak.map((s) => keys.map((k) => s[k]).join(",")).join("\n") + "\n");
fs.writeFileSync(path.join(OUT, "soak_summary.json"), JSON.stringify(summary, null, 2));
console.log(JSON.stringify(summary, null, 2));
process.exit(0);
