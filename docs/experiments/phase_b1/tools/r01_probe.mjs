// ECR-R01 재현/이분 탐색: 한 프로세스에서 변형 씬을 순서대로 scene.load + render.profile_frame.
// node r01_probe.mjs --seq scene,off_interior,scene,off_interior --views hut_front,choga --frames 200 [--validation] [--player exe]
import fs from "node:fs";
import path from "node:path";
import { parseArgs } from "node:util";
const J = process.env.JEJU_ROOT; // JejuOlle 체크아웃(읽기 전용 사본) 루트
if (!J) throw new Error("JEJU_ROOT 환경 변수에 JejuOlle 루트를 지정하세요");
const { defaultViews } = await import(`file:///${J}/tools/capture_views.mjs`);
const { withPoseCameras } = await import(`file:///${J}/tools/asset_factory/lib.mjs`);
const { playerEnv, resolvePlayer, resolveVulkanSdk } = await import(`file:///${J}/tools/vlm_director/engine.mjs`);
const { McpClient } = await import(`file:///${J}/tools/vlm_director/mcp_client.mjs`);
const { values: a } = parseArgs({ options: {
  seq: { type: "string" }, views: { type: "string", default: "hut_front,hut_wall_close,choga,orchard,spawn" },
  frames: { type: "string", default: "200" }, warm: { type: "string", default: "120" },
  validation: { type: "boolean", default: false }, player: { type: "string" }, log: { type: "string" },
  extra: { type: "string", default: "" }, width: { type: "string", default: "1920" }, height: { type: "string", default: "1080" },
  scene: { type: "string", default: `${J}/scenes/main.yun.scene.json` } } });
const readJson = (f) => JSON.parse(fs.readFileSync(f, "utf8").replace(/^\uFEFF/, ""));
const variants = readJson(`${J}/docs/experiments/engine_integration_2026/variants.json`);
const extraDefs = a.extra ? readJson(a.extra) : {};
Object.assign(variants, extraDefs);
function patch(doc, tag) {
  if (tag === "scene") return doc;
  for (const t of tag.split("+")) {
    const p = variants[t]; if (!p) throw new Error(`variant ${t}`);
    for (const [id, comps] of Object.entries(p)) {
      if (id.startsWith("__remove_tag:")) { const tg = id.slice(13); doc.entities = doc.entities.filter((e) => !(e.tags ?? []).includes(tg)); continue; }
      const e = doc.entities.find((x) => x.id === id); if (!e) throw new Error(`entity ${id}`);
      for (const [c, fields] of Object.entries(comps)) {
        if (fields === null) { delete e.components[c]; continue; }
        e.components[c] = { ...(e.components[c] ?? {}), ...fields };
      }
    }
  }
  return doc;
}
const env = readJson(`${J}/assets/meshes/jeju_environment.gltf`);
const scene = readJson(a.scene);
const camera = scene.entities.find((e) => e.id === "main_camera");
const views = defaultViews(env, camera).filter((v) => a.views.split(",").includes(v.name));
const { scene: posed, ids } = withPoseCameras(scene, views.map((v) => v.pose), "main_camera");
const files = {};
for (const tag of new Set(a.seq.split(","))) {
  const f = path.join(path.dirname(a.scene), `r01_${tag.replace(/[^a-z0-9]/gi, "")}.tmp.yun.scene.json`);
  fs.writeFileSync(f, JSON.stringify(patch(structuredClone(posed), tag), null, 1));
  files[tag] = f;
}
const { exe, engineRoot } = resolvePlayer(J, { player: a.player });
const sdk = resolveVulkanSdk();
const args = ["--project", J, "--mcp", "--width", a.width, "--height", a.height];
if (!a.validation) args.push("--no-validation");
const logf = fs.createWriteStream(a.log ?? `${J}/out/r01_probe.log`);
const t0 = Date.now();
const client = new McpClient(exe, args, { cwd: engineRoot, env: playerEnv(sdk), onLog: (l) => { if (!l.includes("[Vulkan Loader]")) logf.write(`${((Date.now() - t0) / 1000).toFixed(1)} ${l}\n`); } });
let ok = true;
try {
  await client.request("initialize", { protocolVersion: "2024-11-05", capabilities: {}, clientInfo: { name: "r01", version: "1" } });
  for (const [step, tag] of a.seq.split(",").entries()) {
    await client.call("scene.load", { scene_path: files[tag] });
    logf.write(`### step ${step} loaded ${tag}\n`);
    await client.call("render.profile_frame", { frames: Number(a.warm), camera_entity: ids[0] });
    for (const [i, v] of views.entries()) {
      const r = await client.call("render.profile_frame", { frames: Number(a.frames), camera_entity: ids[i] });
      console.log(`step ${step} ${tag} ${v.name} p50=${r.p50_ms?.toFixed(2)} gpu=${r.total_gpu_ms?.toFixed(2)}`);
    }
  }
} catch (e) { ok = false; console.log(`FAIL ${e.message}`); }
finally { await client.close().catch(() => {}); logf.end(); for (const f of Object.values(files)) fs.rmSync(f, { force: true }); }
console.log(ok ? "RESULT PASS" : "RESULT FAIL");
