// proc:leaves 오프라인 렌더(audio.preview_procedural) → WAV. node render_leaves.mjs <tag> [player]
import fs from "node:fs";
const J = process.env.JEJU_ROOT; // JejuOlle 체크아웃(읽기 전용 사본) 루트
if (!J) throw new Error("JEJU_ROOT 환경 변수에 JejuOlle 루트를 지정하세요");
const { playerEnv, resolvePlayer, resolveVulkanSdk } = await import(`file:///${J}/tools/vlm_director/engine.mjs`);
const { McpClient } = await import(`file:///${J}/tools/vlm_director/mcp_client.mjs`);
const tag = process.argv[2];
const { exe, engineRoot } = resolvePlayer(J, { player: process.argv[3] });
const client = new McpClient(exe, ["--project", J, "--mcp", "--no-validation", "--width", "320", "--height", "180"], { cwd: engineRoot, env: playerEnv(resolveVulkanSdk()) });
const cases = [["calm", "proc:leaves?strength=0.4&density=0.6"], ["breeze", "proc:leaves?strength=1.0&density=0.6"], ["windy", "proc:leaves?strength=2.0&density=0.6"]];
const out = {};
try {
  await client.request("initialize", { protocolVersion: "2024-11-05", capabilities: {}, clientInfo: { name: "leaves", version: "1" } });
  for (const [name, clip] of cases) {
    const r = await client.call("audio.preview_procedural", { clip, seconds: 12, output_path: `out/audio/leaves_${tag}_${name}.wav` });
    out[name] = r; console.log(name, JSON.stringify(r));
  }
} finally { await client.close().catch(() => {}); }
fs.writeFileSync(`${J}/out/audio/leaves_${tag}.json`, JSON.stringify(out, null, 1));
