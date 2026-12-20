import type { ScriptContext } from "@yunreal/sdk";

// Item 196 (Phase C3) headless route walker for the Upsilon v3 slice session: walks the character
// through props.route ([x, z, speed_mps] waypoints, eye height kept) facing its motion, then turns to
// props.endYaw / props.endPitch (degrees). Speeds pick the AI footstep class: < 1.0 sneak, < 2.6 walk,
// otherwise run. A new route is set by patching props_json (detected by its content).
type Leg = [number, number, number];
const s = { yaw: 0, pitch: 0, i: 0, key: "" };

export function onInit(ctx: ScriptContext): void {
    const tr = ctx.getTransform();
    s.yaw = tr.rotation_euler_deg[1];
    s.pitch = tr.rotation_euler_deg[0];
    s.i = 0;
}

export function onUpdate(ctx: ScriptContext, dt: number): void {
    const props = ctx.props as Record<string, unknown>;
    const route = (props.route ?? []) as Leg[];
    // A scene.patch of props_json keeps the module state (no new onInit): restart on a new route.
    const key = JSON.stringify(route);
    if (key !== s.key) {
        s.key = key;
        s.i = 0;
    }
    const tr = ctx.getTransform();
    let vx = 0;
    let vz = 0;
    while (s.i < route.length) {
        const [x, z, speed] = route[s.i];
        const dx = x - tr.position[0];
        const dz = z - tr.position[2];
        const d = Math.hypot(dx, dz);
        if (d < 0.12) {
            s.i += 1;
            continue;
        }
        const v = Math.min(speed, d / Math.max(dt, 1e-3));
        vx = (dx / d) * v;
        vz = (dz / d) * v;
        s.yaw = turn(s.yaw, (Math.atan2(-dx, -dz) * 180) / Math.PI, 240 * dt);
        s.pitch = turn(s.pitch, 0, 60 * dt);
        break;
    }
    if (s.i >= route.length) {
        s.yaw = turn(s.yaw, Number(props.endYaw ?? s.yaw), 180 * dt);
        s.pitch = turn(s.pitch, Number(props.endPitch ?? s.pitch), 90 * dt);
    }
    ctx.moveCharacter([vx, 0, vz]);
    const after = ctx.getTransform(); // the move may already be applied: keep its position
    after.rotation_euler_deg = [s.pitch, s.yaw, 0];
    ctx.setTransform(after);
}

function turn(from: number, to: number, maxStep: number): number {
    let d = ((to - from + 540) % 360) - 180;
    if (Math.abs(d) > maxStep) d = Math.sign(d) * maxStep;
    return from + d;
}
