import type { ScriptContext } from "@yunreal/sdk";

// First-person walker (path A walker + position log for the windowed WASD check of path D).
// WASD / arrows move, mouse looks (locked unless props.noMouseLock), Shift runs, Space jumps, Q / E turn.
// The CharacterController capsule owns the position; this script only feeds velocity and the view rotation.
// props.autoWalkSec > 0: walk forward that long without input (headless playtest of movement/collision).
// Every 0.5 s while a key is held (and once when it is released) it logs "walk t=.. keys=.. pos=x,y,z".
const s = { yaw: 0, pitch: 0, t: 0, nextLog: 0, wasMoving: false };

export function onInit(ctx: ScriptContext): void {
    const tr = ctx.getTransform();
    s.yaw = tr.rotation_euler_deg[1];
    s.pitch = tr.rotation_euler_deg[0];
    const noLock = Boolean((ctx.props as Record<string, unknown>).noMouseLock ?? false);
    ctx.setMouseLocked(!noLock);
    ctx.log(`walk init pos=${tr.position.map((v) => v.toFixed(2)).join(",")} yaw=${s.yaw.toFixed(1)}`);
}

export function onUpdate(ctx: ScriptContext, dt: number): void {
    const m = ctx.getMouse();
    s.yaw -= m.dx * 0.12;
    s.pitch = Math.max(-80, Math.min(80, s.pitch - m.dy * 0.12));
    if (ctx.isKeyDown("q")) s.yaw += 90 * dt;
    if (ctx.isKeyDown("e")) s.yaw -= 90 * dt;

    let fwd = 0;
    let right = 0;
    let keys = "";
    if (ctx.isKeyDown("w") || ctx.isKeyDown("up")) { fwd += 1; keys += "W"; }
    if (ctx.isKeyDown("s") || ctx.isKeyDown("down")) { fwd -= 1; keys += "S"; }
    if (ctx.isKeyDown("d") || ctx.isKeyDown("right")) { right += 1; keys += "D"; }
    if (ctx.isKeyDown("a") || ctx.isKeyDown("left")) { right -= 1; keys += "A"; }
    s.t += dt;
    const auto = Number((ctx.props as Record<string, unknown>).autoWalkSec ?? 0);
    if (auto > 0 && s.t < auto) fwd = 1;
    const len = Math.hypot(fwd, right);
    const speed = ctx.isKeyDown("shift") ? 5.5 : 2.2;
    const y = (s.yaw * Math.PI) / 180;
    // yaw 0 looks toward -Z; +yaw turns left (counter-clockwise seen from above)
    const fx = -Math.sin(y);
    const fz = -Math.cos(y);
    const rx = Math.cos(y);
    const rz = -Math.sin(y);
    let vx = 0;
    let vz = 0;
    if (len > 0) {
        vx = ((fx * fwd + rx * right) / len) * speed;
        vz = ((fz * fwd + rz * right) / len) * speed;
    }
    const st = ctx.getCharacterState();
    const jump = ctx.isKeyDown("space") && st !== undefined && st.grounded ? 4.0 : 0;
    ctx.moveCharacter([vx, 0, vz], jump > 0 ? { jump } : undefined);

    const tr = ctx.getTransform();
    tr.rotation_euler_deg = [s.pitch, s.yaw, 0];
    ctx.setTransform(tr);

    const moving = len > 0;
    if (moving && keys.length === 0) keys = "auto";
    if ((moving && s.t >= s.nextLog) || (!moving && s.wasMoving)) {
        const p = tr.position.map((v) => v.toFixed(2)).join(",");
        ctx.log(`walk t=${s.t.toFixed(2)} keys=${moving ? keys : "-"} pos=${p} grounded=${st?.grounded ?? "?"}`);
        s.nextLog = s.t + 0.5;
    }
    s.wasMoving = moving;
}
